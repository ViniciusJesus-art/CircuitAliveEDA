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

std::vector<HOST_CONNECTION_CONFIG> HostConnectionRequests(
        const std::vector<PROGRAMMABLE_DEVICE_CONFIG>& devices )
{
    std::vector<HOST_CONNECTION_CONFIG> requests;
    std::set<std::string> ids;
    std::set<std::string> programmers;
    for( const auto& device : devices )
    {
        if( !UsesHostBridge( device ) ) continue;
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
                                        : device.device == "host_wifi" ? "wifi" : "pty" );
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
        if(device.device=="host_ethernet"&&(c.transport!="nat"&&c.transport!="tap"))
            throw std::runtime_error("Host Ethernet requires a frame transport: NAT or TAP");
        if(c.transport=="nat"&&device.device!="host_ethernet")
            throw std::runtime_error("NAT requires a Host Ethernet frame interface");
        if(device.device=="host_ethernet"&&integer("phyAddress",0)>31)
            throw std::runtime_error("Invalid Ethernet PHY address");
        c.endpoint = options.value( "endpoint", "" );
        c.address = options.value( "address", "127.0.0.1" );
        c.port = integer( "port", device.device == "host_usb" ? 3240 : 0 );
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
        c.contextJson = nlohmann::json{ { "device", device.device }, { "options", options } }.dump();
        c.autoOpen = options.value( "protocol", "transparent" ) != "esp-at";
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
