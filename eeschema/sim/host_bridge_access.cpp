/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "host_bridge_access.h"
#include "arduino_firmware.h"
#include "arduino_board.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

namespace CIRCUITALIVE
{
bool UsesHostBridge( const PROGRAMMABLE_DEVICE_CONFIG& device )
{
    return device.engine == "native" && device.device.starts_with( "host_" );
}

HOST_CONTROLLER_ATTACHMENT HostControllerAttachment(
        const PROGRAMMABLE_DEVICE_CONFIG& device,
        const std::vector<PROGRAMMABLE_DEVICE_CONFIG>& devices )
{
    HOST_CONTROLLER_ATTACHMENT result;
    if(device.device=="host_wifi")
    {
        const auto options=nlohmann::json::parse(device.optionsJson);
        const auto target=options.value("firmwareTarget","");
        if(target.empty())return result;
        const auto selected=std::find_if(devices.begin(),devices.end(),[&](const auto& item){return item.id==target;});
        if(selected==devices.end()||(selected->device!="esp8266"&&selected->device!="esp32"))throw std::runtime_error("Host Wi-Fi target must name an ESP8266 or classic ESP32 instance");
        if(selected->device=="esp8266"){
            const auto config=nlohmann::json::parse(selected->optionsJson);
            if(!config.contains("networkSymbols")&&config.value("espIde",0.)!=1)
                throw std::runtime_error("ESP8266 Host Wi-Fi requires a recognized Arduino 3.1.2 image or an IDE upload connection");
        }
        result.controller=target;return result;
    }
    if( device.device != "host_usb" && device.device != "host_ethernet" ) return result;
    auto net = []( const auto& d, const std::string& pin )
    {
        const auto options = nlohmann::json::parse( d.optionsJson );
        const auto nodes = options.value( "interfaceNodes", nlohmann::json::object() );
        if( nodes.contains( pin ) ) return nodes.at( pin ).template get<std::string>();
        const auto it = std::find_if( d.bindings.begin(), d.bindings.end(),
                                    [&]( const auto& b ) { return b.id == pin; } );
        return it == d.bindings.end() ? std::string{} : it->signal;
    };
    const bool usb = device.device == "host_usb";
    const std::vector<std::pair<std::string, std::string>> roles = usb
            ? std::vector<std::pair<std::string, std::string>>{ { "dp", "DP" }, { "dm", "DM" } }
            : std::vector<std::pair<std::string, std::string>>{
                {"refclk","REF_CLK"},{"mdio","MDIO"},{"mdc","MDC"},{"crsdv","CRS_DV"},
                {"rxd0","RXD0"},{"rxd1","RXD1"},{"txen","TX_EN"},{"txd0","TXD0"},{"txd1","TXD1"}};
    for( const auto& firmware : devices )
    {
        if( UsesHostBridge( firmware ) ) continue;
        const auto options = nlohmann::json::parse( firmware.optionsJson, nullptr, false );
        if( !options.is_object() ) continue;
        const auto key = usb ? "usb" : "ethernet";
        if( !options.contains( key ) ) continue;
        const auto& contract = options.at( key );
        bool match = true;
        std::set<std::string> used;
        std::map<std::string, std::string> mapped;
        for( const auto& [role, hostPin] : roles )
        {
            const auto signal = net( device, hostPin );
            const auto candidates = usb ? nlohmann::json::array( { contract.at( role ) } )
                                        : contract.at( role );
            if( !candidates.is_array() || candidates.empty() || candidates.size() > 16 )
                throw std::runtime_error( "Invalid controller interface pin contract" );
            bool connected = false;
            for( const auto& item : candidates )
            {
                const auto pin = item.get<std::string>();
                if( pin.empty() || pin.size() > 256 )
                    throw std::runtime_error( "Invalid controller interface pin ID" );
                if( !signal.empty() && net( firmware, pin ) == signal )
                {
                    if( connected ) throw std::runtime_error( "Ambiguous controller alternate pins on one signal" );
                    connected = true; mapped[role] = pin;
                }
            }
            match &= connected && used.insert( signal ).second;
        }
        const auto hostOptions = nlohmann::json::parse( device.optionsJson );
        if( hostOptions.contains( "attachment" ) && net( device, "GND" ) != net( firmware, "GND" ) )
            match = false;
        if( !match ) continue;
        if( !result.controller.empty() )
            throw std::runtime_error( "Multiple controllers share one external connection: " + device.id );
        result.controller = firmware.id;
        result.pins = std::move( mapped );
    }
    return result;
}

bool HostConnectionEnabled( const PROGRAMMABLE_DEVICE_CONFIG& device,
                            const std::vector<PROGRAMMABLE_DEVICE_CONFIG>& devices )
{
    if( !UsesHostBridge( device ) ) return false;
    const auto options = nlohmann::json::parse( device.optionsJson );
    const double connected = options.value( "hostConnected", 1. );
    if( connected != 0 && connected != 1 )
        throw std::runtime_error( "Host cable connection must be 0 or 1" );
    if( connected == 0 ) return false;
    const auto attachment = options.value( "attachment", "" );
    if( attachment.empty() ) return true;
    if( ( attachment == "usb-device" && device.device == "host_usb" )
        || ( attachment == "ethernet-rmii" && device.device == "host_ethernet" )
        || ( attachment == "wifi-station" && device.device == "host_wifi" ) )
        return !HostControllerAttachment( device, devices ).controller.empty();
    throw std::runtime_error( "Unsupported component host attachment" );
}

std::vector<HOST_CONNECTION_CONFIG> HostConnectionRequests(
        const std::vector<PROGRAMMABLE_DEVICE_CONFIG>& devices )
{
    std::vector<HOST_CONNECTION_CONFIG> requests;
    std::set<std::string> ids;
    std::set<std::string> programmers;
    std::set<std::string> controllers;
    std::set<unsigned> ports;
    for( const auto& device : devices )
        if( UsesHostBridge( device ) )
        {
            const auto options = nlohmann::json::parse( device.optionsJson );
            const auto port = options.value( "port", 0. );
            if( std::isfinite( port ) && port >= 1 && port <= 65535 ) ports.insert( unsigned( port ) );
        }
    for( const auto& device : devices )
    {
        if(device.engine=="javascript"&&device.device.starts_with("stm32"))
        {
            // Host planning does not own validation of ordinary MCU options.
            // Only a well-formed, explicit debug opt-in requests an OS endpoint.
            const auto options=nlohmann::json::parse(device.optionsJson,nullptr,false);
            if(!options.is_object())continue;
            const double enabled=options.value("gdbEnabled",0.);
            if(enabled!=0&&enabled!=1)throw std::runtime_error("GDB enabled must be 0 or 1");
            if(enabled==1)
            {
                const double port=options.value("gdbPort",3333.);
                if(!std::isfinite(port)||port<1||port>65535||std::floor(port)!=port)
                    throw std::runtime_error("Invalid GDB localhost port");
                if(!ports.insert(unsigned(port)).second)throw std::runtime_error("GDB port conflicts with another host interface");
                HOST_CONNECTION_CONFIG c;c.id=device.id+":gdb";c.transport="gdb";c.port=unsigned(port);
                if(!ids.insert(c.id).second)throw std::runtime_error("Duplicate host connection ID");
                c.contextJson=nlohmann::json{{"device",device.device},{"target",device.id},
                    {"options",{{"gdbEnabled",1},{"gdbPort",port}}}}.dump();
                HOST_BRIDGE::Validate(c);requests.push_back(std::move(c));
            }
        }
        if( !HostConnectionEnabled( device, devices ) ) continue;
        if( device.device != "host_uart" && device.device != "host_usb"
                && device.device != "host_wifi" && device.device != "host_ethernet" )
            throw std::runtime_error( "Unknown Host Interface device" );
        if( !ids.insert( device.id ).second )
            throw std::runtime_error( "Duplicate host connection ID" );
        const auto options = nlohmann::json::parse( device.optionsJson );
        if( !options.is_object() ) throw std::runtime_error( "Invalid Host Bridge options" );
        auto integer = [&]( const char* name, unsigned fallback )
        {
            const double value = options.value( name, double( fallback ) );
            if( !std::isfinite( value ) || value < 0 || value > 4294967295.
                    || std::floor( value ) != value )
                throw std::runtime_error( "Host option must be an integer: " + std::string( name ) );
            return unsigned( value );
        };
        HOST_CONNECTION_CONFIG c;
        c.id = device.id;
        c.transport = options.value( "transport", device.device == "host_usb" ? "usb"
                                        : device.device == "host_wifi" ? "nat" : "pty" );
        if(c.transport=="arduino")
        {
            ValidateArduinoFirmwarePath(std::filesystem::u8path(options.value("uploadFirmwarePath","")));
            const auto* board=ArduinoBoard(options.value("arduinoBoard",""));
            const auto target=options.value("programmerTarget","");
            if(!programmers.insert(target).second)throw std::runtime_error("A simulated MCU can have only one board programmer");
            const auto firmware=std::find_if(devices.begin(),devices.end(),[&](const auto& d){return d.id==target;});
            if(device.device!="host_uart"||!board||firmware==devices.end()
                ||firmware->engine!="javascript"||firmware->device!=board->device)
                throw std::runtime_error("Invalid Arduino programming target");
            const auto fwOptions=nlohmann::json::parse(firmware->optionsJson);
            if(fwOptions.value("arduinoBoard","")!=board->id||fwOptions.value("arduinoIde",0.)!=1)
                throw std::runtime_error("Arduino IDE programming is not enabled for this target");
        }
        if(c.transport=="esp")
        {
            ValidateArduinoFirmwarePath(std::filesystem::u8path(options.value("uploadFirmwarePath","")));
            const auto target=options.value("programmerTarget","");
            const auto firmware=std::find_if(devices.begin(),devices.end(),[&](const auto& d){return d.id==target;});
            if(device.device!="host_uart"||firmware==devices.end()||firmware->engine!="javascript"
                ||(firmware->device!="esp8266"&&firmware->device!="esp32")
                ||firmware->device!=options.value("espChip","")||!programmers.insert(target).second)
                throw std::runtime_error("Invalid ESP programming target");
            const auto fwOptions=nlohmann::json::parse(firmware->optionsJson);
            if(fwOptions.value("espIde",0.)!=1||firmware->firmware.size()!=options.value("flashBytes",0u))
                throw std::runtime_error("ESP IDE connection is not enabled for this target");
        }
        if(device.device=="host_ethernet"&&(c.transport!="nat"&&c.transport!="tap"))
            throw std::runtime_error("Host Ethernet requires a frame transport: NAT or TAP");
        if(c.transport=="nat"&&device.device!="host_ethernet"&&device.device!="host_wifi")
            throw std::runtime_error("NAT requires a firmware Ethernet or ESP Wi-Fi frame interface");
        if(device.device=="host_wifi"&&(c.transport!="nat"&&c.transport!="tap"))
            throw std::runtime_error("ESP Host Wi-Fi requires a frame transport: NAT or TAP");
        if(device.device=="host_ethernet"&&integer("phyAddress",0)>31)
            throw std::runtime_error("Invalid Ethernet PHY address");
        c.endpoint = options.value( "endpoint", "" );
        c.address = options.value( "address", "127.0.0.1" );
        c.port = integer( "port", device.device == "host_usb" ? 3240 : 0 );
        if( options.contains( "attachment" ) && c.port == 0 )
        {
            c.port = device.device == "host_usb" ? 3240 : 8080;
            while( ports.contains( c.port ) && c.port < 65535 ) ++c.port;
            if( ports.contains( c.port ) ) throw std::runtime_error( "No local port available for component" );
            ports.insert( c.port );
        }
        if( device.device == "host_usb" || device.device == "host_ethernet" || device.device == "host_wifi" )
        {
            const auto target = HostControllerAttachment( device, devices ).controller;
            if( !target.empty() && !controllers.insert( target + ":" + device.device ).second )
                throw std::runtime_error( "A controller cannot attach to two host connections: " + target );
        }
        c.localPort = integer( "localPort", 0 );
        c.baud = integer( "baud", 115200 );
        c.dataBits = integer( "dataBits", 8 );
        c.stopBits = options.value( "stopBits", 1. );
        c.parity = options.value( "parity", "none" );
        c.flow = options.value( "flow", "none" );
        const auto reconnect = integer( "reconnect", 1 );
        if( reconnect > 1 ) throw std::runtime_error( "Host reconnect must be 0 or 1" );
        c.reconnect = reconnect;
        c.queueBytes = integer( "queueBytes", 65536 );
        auto context = nlohmann::json{ { "device", device.device }, { "options", options } };
        if( device.device == "host_usb" || device.device == "host_ethernet" || device.device == "host_wifi" )
        {
            const auto attachment = HostControllerAttachment( device, devices );
            context["controller"] = attachment.controller;
            context["controllerPins"] = attachment.pins;
        }
        c.contextJson = context.dump();
        c.autoOpen = options.value( "protocol", "transparent" ) != "esp-at"
                && !options.contains( "attachment" );
        HOST_BRIDGE::Validate( c );
        requests.push_back( std::move( c ) );
    }
    if( requests.size() > 32 ) throw std::runtime_error( "At most 32 host connections per solver" );
    return requests;
}

std::vector<std::string> HostAccessGrantsFor( const std::vector<HOST_CONNECTION_CONFIG>& requests )
{
    std::vector<std::string> grants;
    for( const auto& request : requests ) grants.push_back( HOST_BRIDGE::AccessKey( request ) );
    return grants;
}

void ValidateHostAccess( const std::vector<HOST_CONNECTION_CONFIG>& requests,
                         const std::vector<std::string>& grants )
{
    if( grants.size() > 32 ) throw std::runtime_error( "Invalid host access grants" );
    for( const auto& grant : grants )
        if( grant.size() > 32768 ) throw std::runtime_error( "Invalid host access grants" );
    const std::set<std::string> allowed( grants.begin(), grants.end() );
    for( const auto& request : requests )
        if( !allowed.contains( HOST_BRIDGE::AccessKey( request ) ) )
            throw std::runtime_error( "External connection requires authorization: " + request.id );
}
}
