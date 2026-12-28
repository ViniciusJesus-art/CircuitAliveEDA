/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <sim/programmable_runtime.h>
#include <sim/memory_image.h>
#include <sim/esp_firmware.h>
#include <sim/esp_virtual_network.h>
#include <sim/host_bridge_uart.h>
#include <sim/host_bridge_access.h>
#include <sim/programmable_pipeline.h>
#include <sim/arduino_socket.h>
#include <circuitalive/simulation_model.h>
#include <circuitalive/circuit_snapshot.h>
#include <sim/interactive_sim_session.h>
#include <sim/platform_runtime.h>
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <cstdlib>
#include <cmath>
using namespace CIRCUITALIVE;
namespace
{
PROGRAMMABLE_DEVICE_CONFIG Esp( const std::string& chip, const std::string& id = "U1" )
{
    const auto                 root = std::filesystem::path( CIRCUITALIVE_TEST_STM32_DATA )
                                              .parent_path()
                                              .parent_path()
                                              .parent_path()
                                              .parent_path();
    PROGRAMMABLE_DEVICE_CONFIG config;
    config.id = id;
    config.device = chip;
    config.clockHz = chip == "esp32" ? 240000000 : 80000000;
    config.autonomousWindowSeconds = .001;
    config.pins = { "VCC", "GND", "EN", "RESET", "GPIO0", "GPIO1", "GPIO2", "GPIO3", "GPIO4" };
    config.optionsJson = nlohmann::json{ { "staticInputs", config.pins } }.dump();
    std::ifstream script( root / "simulation/runtime/esp.js" );
    config.source = { std::istreambuf_iterator<char>( script ), {} };
    auto image = EmptyMemory( chip == "esp32" ? 4194304 : 1048576, 255 );
    LoadMemoryImage(
            image, std::filesystem::path( CIRCUITALIVE_TEST_STM32_DATA ).parent_path() / "esp" / ( chip + "-gpio.bin" ),
            "bin" );
    config.firmware = std::move( image.data );
    return config;
}
std::vector<PROGRAMMABLE_PIN_INPUT> Inputs( const PROGRAMMABLE_DEVICE_CONFIG& d, bool enabled = true )
{
    return { { d.id, "VCC", 3.3 },
             { d.id, "GND", 0 },
             { d.id, "EN", enabled ? 3.3 : 0 },
             { d.id, "RESET", 3.3 },
             { d.id, "GPIO0", 3.3 } };
}
bool High( const PROGRAMMABLE_RUNTIME& runtime, const std::string& id )
{
    for( const auto& state : runtime.States() )
        if( state.device == id && state.pin == "GPIO2" )
            return state.drive == PROGRAMMABLE_DRIVE::HIGH;
    return false;
}
void Run( PROGRAMMABLE_RUNTIME& runtime, double target, const std::vector<PROGRAMMABLE_PIN_INPUT>& inputs )
{
    unsigned calls = 0;
    while( runtime.Time() < target )
    {
        const auto before = runtime.Time();
        const auto events = runtime.AdvanceTo( target, inputs );
        BOOST_REQUIRE_GT( runtime.Time(), before );
        for( const auto& event : events )
            BOOST_REQUIRE_LE( event.time, runtime.Time() );
        BOOST_REQUIRE_LT( ++calls, 100000u );
    }
}
} // namespace
BOOST_AUTO_TEST_CASE( Esp8266ExecutesOriginalXtensaFirmwareAndResetsThroughEn )
{
    const auto           config = Esp( "esp8266" );
    PROGRAMMABLE_RUNTIME runtime;
    runtime.Configure( { config } );
    Run( runtime, .02, Inputs( config ) );
    BOOST_CHECK( High( runtime, config.id ) );
    Run( runtime, .021, Inputs( config, false ) );
    BOOST_CHECK( !High( runtime, config.id ) );
    Run( runtime, .04, Inputs( config ) );
    BOOST_CHECK( High( runtime, config.id ) );
}
BOOST_AUTO_TEST_CASE( Esp8266InstancesHaveIndependentCpuAndElectricalState )
{
    const auto first = Esp( "esp8266", "U1" ), second = Esp( "esp8266", "U2" );
    auto       inputs = Inputs( first );
    const auto held = Inputs( second, false );
    inputs.insert( inputs.end(), held.begin(), held.end() );
    PROGRAMMABLE_RUNTIME runtime;
    runtime.Configure( { first, second }, 2 );
    Run( runtime, .02, inputs );
    BOOST_CHECK( High( runtime, "U1" ) );
    BOOST_CHECK( !High( runtime, "U2" ) );
}
BOOST_AUTO_TEST_CASE( EspDynamicPadsKeepTheElectricalSamplingBound )
{
    auto config = Esp( "esp8266" );
    config.optionsJson = "{}";
    config.quantumSeconds = 2e-6;
    PROGRAMMABLE_RUNTIME runtime;
    runtime.Configure( { config } );
    for( unsigned i = 0; i < 20; ++i )
    {
        const double from = runtime.Time();
        runtime.AdvanceTo( .01, Inputs( config ) );
        BOOST_CHECK_LE( runtime.Time() - from, 2.000001e-6 );
    }
}
BOOST_AUTO_TEST_CASE( EspCatalogProfilesAndFlashLoaderMatchPhysicalModules )
{
    MODEL_REPOSITORY repository;
    for( const auto& [symbol, pins] :
         std::vector<std::pair<std::string, unsigned>>{ { "MCU_Espressif:ESP8266EX", 33 },
                                                        { "RF_Module:ESP-01", 8 },
                                                        { "RF_Module:ESP-12E", 22 },
                                                        { "RF_Module:ESP-12F", 22 },
                                                        { "RF_Module:WEMOS_D1_mini", 16 },
                                                        { "RF_Module:ESP32-WROOM-32", 39 } } )
    {
        CIRCUIT_COMPONENT component;
        component.reference = "U1";
        component.libraryId = symbol;
        const auto model = repository.SelectModel( component );
        BOOST_REQUIRE( model.runtime );
        BOOST_CHECK_EQUAL( model.pins.size(), pins );
        for( const auto& pin : model.pins )
            component.pins[pin.defaultPin] = "";
        component.resources["firmware"] = { PathUtf8(
                                                    std::filesystem::path( CIRCUITALIVE_TEST_STM32_DATA ).parent_path()
                                                    / "esp" / ( model.runtime->device + "-gpio.bin" ) ),
                                            "bin", 0 };
        const auto config = InitialModelRuntime( component, repository.Resolve( component ) );
        BOOST_CHECK_EQUAL( config.device, model.runtime->device );
        BOOST_CHECK_EQUAL( config.firmware.size(), symbol == "RF_Module:ESP-01" ? 1048576 : 4194304 );
    }
    std::string options = "{}";
    BOOST_CHECK_THROW( LoadEspFirmware( std::filesystem::path( CIRCUITALIVE_TEST_STM32_DATA ) / "f103-hal.elf", "elf",
                                        0, "esp8266", 1048576, options ),
                       std::runtime_error );
}
BOOST_AUTO_TEST_CASE( EspFirmwareBundleRejectsMismatchedMetadataAtomically )
{
    const auto fixture = std::filesystem::path( CIRCUITALIVE_TEST_STM32_DATA ).parent_path() / "esp/esp8266-gpio.caesp";
    std::ifstream input( fixture );
    const auto    original = nlohmann::json::parse( input );
    const auto    path =
            std::filesystem::temp_directory_path() / ( "ca-esp-bundle-" + std::to_string( ProcessId() ) + ".caesp" );
    struct REMOVE
    {
        std::filesystem::path path;
        ~REMOVE()
        {
            std::error_code e;
            std::filesystem::remove( path, e );
        }
    } cleanup{ path };
    const std::string initial =
            R"({"hostWifiAttached":true,"networkSdk":"stale","networkSymbols":{"old":1},"networkImageBytes":1})";
    for( const auto* field : { "sha256", "chip", "flash_bytes" } )
    {
        auto altered = original;
        altered[field] =
                field == std::string( "flash_bytes" ) ? nlohmann::json( 4194304 ) : nlohmann::json( "incorrect" );
        {
            std::ofstream output( path );
            output << altered.dump();
        }
        auto options = initial;
        BOOST_CHECK_THROW( LoadEspFirmware( path, "caesp", 0, "esp8266", 1048576, options ), std::runtime_error );
        BOOST_CHECK_EQUAL( options, initial );
    }
    auto       options = initial;
    const auto data = LoadEspFirmware( fixture, "caesp", 0, "esp8266", 1048576, options );
    BOOST_CHECK_EQUAL( data.size(), 1048576 );
    const auto parsed = nlohmann::json::parse( options );
    BOOST_CHECK( parsed.at( "hostWifiAttached" ).get<bool>() );
    BOOST_CHECK( !parsed.contains( "networkSymbols" ) );
}
BOOST_AUTO_TEST_CASE( Esp8266AndStm32CommunicateThroughTheAnalogWorker )
{
    MODEL_REPOSITORY  repository;
    CIRCUIT_COMPONENT esp, stm;
    esp.reference = "U1";
    esp.libraryId = "RF_Module:ESP-01";
    for( const auto& pin : repository.SelectModel( esp ).pins )
        esp.pins[pin.defaultPin] = "";
    esp.resources["firmware"] = { PathUtf8( std::filesystem::path( CIRCUITALIVE_TEST_STM32_DATA ).parent_path()
                                            / "esp/esp8266-gpio.bin" ),
                                  "bin", 0 };
    for( const auto& [pin, node] : std::map<std::string, std::string>{
                 { "1", "0" }, { "2", "esp_output" }, { "6", "supply" }, { "7", "supply" }, { "8", "supply" } } )
        esp.pins[pin] = node;
    stm.reference = "U2";
    stm.libraryId = "MCU_ST_STM32F1:STM32F103C8Tx";
    stm.resources["firmware"] = { PathUtf8( std::filesystem::path( CIRCUITALIVE_TEST_STM32_DATA ) / "f103-hal.elf" ),
                                  "elf", 0 };
    for( const auto& pin : repository.SelectModel( stm ).pins )
    {
        stm.pins[pin.defaultPin] = "";
        if( pin.label == "VDD" || pin.label == "VDDA" || pin.label == "VBAT" || pin.label == "~{NRST}" )
            stm.pins[pin.defaultPin] = "supply";
        if( pin.label == "VSS" || pin.label == "VSSA" || pin.label == "BOOT0" )
            stm.pins[pin.defaultPin] = "0";
        if( pin.label == "PA0" )
            stm.pins[pin.defaultPin] = "esp_output";
        if( pin.label == "PB5" )
            stm.pins[pin.defaultPin] = "stm_output";
    }
    const auto circuit =
            BuildCircuitSnapshot( { { "V1", "Simulation_SPICE:VDC", "3.3", { { "1", "supply" }, { "2", "0" } } },
                                    esp,
                                    stm,
                                    { "Rload", "Device:R", "10k", { { "1", "esp_output" }, { "2", "0" } } },
                                    { "Rstm", "Device:R", "10k", { { "1", "stm_output" }, { "2", "0" } } } } );
    const auto& device = circuit.config.programmableDevices.at( 1 );
    const auto  binding = std::find_if( device.bindings.begin(), device.bindings.end(),
                                        []( const auto& p )
                                        {
                                           return p.id == "PB5";
                                        } );
    BOOST_REQUIRE( binding != device.bindings.end() );
    const auto found = std::find( circuit.config.signals.begin(), circuit.config.signals.end(), binding->signal );
    BOOST_REQUIRE( found != circuit.config.signals.end() );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config );
    for( unsigned i = 1; i <= 10; ++i )
        session.AdvanceTo( i * .0001 );
    BOOST_CHECK_GT( session.Snapshot().latest.values[found - circuit.config.signals.begin()], 3. );
}
BOOST_AUTO_TEST_CASE( Esp32BootsOriginalRomAndDrivesCircuitGpio )
{
    if( !std::filesystem::is_regular_file( std::filesystem::u8path( CIRCUITALIVE_TEST_ESP32_LIBRARY ) )
        && !std::getenv( "CIRCUITALIVE_ESP32_QEMU_LIBRARY" ) )
    {
        BOOST_TEST_MESSAGE( "ESP32 source backend not installed; run tools/circuitalive/build_esp32_backend.py" );
        return;
    }
    const auto           config = Esp( "esp32" );
    PROGRAMMABLE_RUNTIME runtime;
    runtime.Configure( { config } );
    Run( runtime, .5, Inputs( config ) );
    BOOST_CHECK( High( runtime, config.id ) );
}
BOOST_AUTO_TEST_CASE( EspLocalBackendReportsMeasuredThroughput, *boost::unit_test::disabled() )
{
    const char*          chip = std::getenv( "CIRCUITALIVE_ESP_BENCH_CHIP" );
    const auto           config = Esp( chip ? chip : "esp8266" );
    PROGRAMMABLE_RUNTIME runtime;
    runtime.Configure( { config } );
    Run( runtime, .5, Inputs( config ) );
    const auto start = std::chrono::steady_clock::now();
    Run( runtime, 1.5, Inputs( config ) );
    const double wall = std::chrono::duration<double>( std::chrono::steady_clock::now() - start ).count();
    BOOST_TEST_MESSAGE( config.device << " accepted runtime seconds / wall seconds: " << 1 / wall );
}
BOOST_AUTO_TEST_CASE( EspLocalVirtualNetworkKeepsDhcpAndPeersOnSimulatedTime )
{
    auto                first = Esp( "esp32", "U1" ), second = Esp( "esp32", "U2" );
    ESP_VIRTUAL_NETWORK network;
    BOOST_CHECK( std::isinf( network.Deadline() ) );
    network.Configure( { first, second } );
    BOOST_CHECK_EQUAL( network.Deadline(), ESP_VIRTUAL_NETWORK::QUANTUM );
    HOST_NETWORK_FRAME discover;
    discover.bytes.assign( 14 + 20 + 8 + 244, 0 );
    auto& b = discover.bytes;
    std::fill_n( b.begin(), 6, 255 );
    b[6] = 2;
    b[11] = 1;
    b[12] = 8;
    b[14] = 0x45;
    b[23] = 17;
    const unsigned total = b.size() - 14;
    b[16] = total >> 8;
    b[17] = total;
    b[34] = 0;
    b[35] = 68;
    b[36] = 0;
    b[37] = 67;
    b[38] = 0;
    b[39] = 252;
    b[42] = 1;
    b[43] = 1;
    b[44] = 6;
    b[46] = 0x12;
    b[47] = 0x34;
    b[70] = 2;
    b[75] = 1;
    b[278] = 99;
    b[279] = 130;
    b[280] = 83;
    b[281] = 99;
    b[282] = 53;
    b[283] = 1;
    b[284] = 1;
    b[285] = 255;
    bool                                                   sent = false;
    std::map<std::string, std::vector<HOST_NETWORK_FRAME>> received;
    auto exchange = [&]( const auto& id, const auto& frames, const auto& link )
    {
        BOOST_CHECK( link.connected );
        received[id].insert( received[id].end(), frames.begin(), frames.end() );
        if( id == "U1" && !sent )
        {
            sent = true;
            return std::vector<HOST_NETWORK_FRAME>{ discover };
        }
        return std::vector<HOST_NETWORK_FRAME>{};
    };
    network.Pump(
            0,
            []( const auto& )
            {
                return true;
            },
            exchange );
    BOOST_CHECK( received["U1"].empty() );
    network.Pump( ESP_VIRTUAL_NETWORK::QUANTUM / 2,
                  []( const auto& ) { return true; }, exchange );
    BOOST_CHECK( received["U1"].empty() );
    BOOST_CHECK_EQUAL( network.Deadline(), ESP_VIRTUAL_NETWORK::QUANTUM );
    network.Pump(
            ESP_VIRTUAL_NETWORK::QUANTUM,
            []( const auto& )
            {
                return true;
            },
            exchange );
    BOOST_REQUIRE_EQUAL( received["U1"].size(), 1 );
    BOOST_REQUIRE_EQUAL( received["U2"].size(), 1 );
    const auto& offer = received["U1"][0];
    BOOST_REQUIRE_GE( offer.bytes.size(), 300 );
    BOOST_CHECK_EQUAL( offer.acceptedTime, 0 );
    BOOST_CHECK_EQUAL( offer.bytes[58], 10 );
    BOOST_CHECK_EQUAL( offer.bytes[61], 15 );
    BOOST_CHECK_EQUAL( offer.bytes[284], 2 );
    BOOST_CHECK( received["U2"][0].bytes == discover.bytes );
    BOOST_CHECK_EQUAL( network.Deadline(), 2 * ESP_VIRTUAL_NETWORK::QUANTUM );
}
BOOST_AUTO_TEST_CASE( EspLocalVirtualNetworkBoundsPrivatePeerWindowsAtDeliveryBarriers )
{
    auto first = Esp( "esp32", "U1" );
    first.source = R"JS(
        globalThis.createDevice = config=>{
            let now=0;
            const exchanges=[];
            function advance(to) {
                if(config.id==='U2')to=Math.min(to,now+37e-6);
                now=to;return {time:now,events:[],needsInputs:true};
            }
            return {prepareWindow:advance,advanceTo:t=>advance(t).events,
                nextEventTime:()=>Infinity,networkExchange:()=>{exchanges.push(now);return [];},
                presentation:()=>({exchanges})};
        };
    )JS";
    auto second = first; second.id = "U2";
    PROGRAMMABLE_RUNTIME runtime;
    runtime.Configure( { first, second } );
    Run( runtime, .02, {} );
    for( const auto& [id, text] : runtime.Presentation() )
    {
        const auto exchanges = nlohmann::json::parse( text ).at( "exchanges" );
        BOOST_REQUIRE_GE( exchanges.size(), 19u );
        // The first exchange can wait for a previously retained peer window.
        double previous = exchanges.front();
        BOOST_CHECK_LE( previous, 2 * ESP_VIRTUAL_NETWORK::QUANTUM );
        for( const double time : exchanges )
        {
            BOOST_CHECK_LE( time - previous, ESP_VIRTUAL_NETWORK::QUANTUM + 1e-15 );
            previous = time;
        }
    }
}
BOOST_AUTO_TEST_CASE( EspFirmwareUsesLocalVirtualWifiWithoutHostEndpoints, *boost::unit_test::disabled() )
{
    const char* bundle = std::getenv( "CIRCUITALIVE_ESP_NETWORK_BUNDLE" );
    BOOST_REQUIRE( bundle );
    const char* chip = std::getenv( "CIRCUITALIVE_ESP_NETWORK_CHIP" );
    auto        mcu = Esp( chip ? chip : "esp8266" );
    mcu.firmware =
            LoadEspFirmware( std::filesystem::u8path( bundle ), "caesp", 0, mcu.device, 4194304, mcu.optionsJson );
    BOOST_CHECK( HostConnectionRequests( { mcu } ).empty() );
    PROGRAMMABLE_RUNTIME runtime;
    runtime.Configure( { mcu } );
    bool joined = false;
    while( runtime.Time() < 2 && !joined )
        for( const auto& event : runtime.AdvanceTo( 2, Inputs( mcu ) ) )
            if( event.pin == "GPIO4" && event.drive == PROGRAMMABLE_DRIVE::HIGH )
                joined = true;
    BOOST_CHECK( joined );
    BOOST_TEST_MESSAGE( mcu.device << " local DHCP ready at " << runtime.Time() );
}
BOOST_AUTO_TEST_CASE( EspFirmwarePeersExchangeUdpOnLocalVirtualWifi, *boost::unit_test::disabled() )
{
    const auto* first = std::getenv( "CIRCUITALIVE_ESP_PEER_8266" );
    const auto* second = std::getenv( "CIRCUITALIVE_ESP_PEER_32" );
    BOOST_REQUIRE( first );
    BOOST_REQUIRE( second );
    auto a = Esp( "esp8266", "U1" ), b = Esp( "esp32", "U2" );
    a.firmware = LoadEspFirmware( std::filesystem::u8path( first ), "caesp", 0, a.device, 4194304, a.optionsJson );
    b.firmware = LoadEspFirmware( std::filesystem::u8path( second ), "caesp", 0, b.device, 4194304, b.optionsJson );
    auto       inputs = Inputs( a );
    const auto other = Inputs( b );
    inputs.insert( inputs.end(), other.begin(), other.end() );
    PROGRAMMABLE_RUNTIME runtime;
    runtime.Configure( { a, b }, 2 );
    while( runtime.Time() < 3 && !( High( runtime, "U1" ) && High( runtime, "U2" ) ) )
        runtime.AdvanceTo( 3, inputs );
    BOOST_CHECK( High( runtime, "U1" ) );
    BOOST_CHECK( High( runtime, "U2" ) );
    BOOST_TEST_MESSAGE( "Local ESP8266 / ESP32 UDP exchange at " << runtime.Time() );
}
BOOST_AUTO_TEST_CASE( EspFirmwareUsesElectricalSpiI2cAndUart, *boost::unit_test::disabled() )
{
    const auto* bundle = std::getenv( "CIRCUITALIVE_ESP_IO_BUNDLE" );
    const auto* selected = std::getenv( "CIRCUITALIVE_ESP_NETWORK_CHIP" );
    BOOST_REQUIRE( bundle );
    auto config = Esp( selected ? selected : "esp8266" );
    for( const auto* pin :
         { "GPIO5", "GPIO12", "GPIO13", "GPIO14", "GPIO15", "GPIO18", "GPIO19", "GPIO21", "GPIO22", "GPIO23" } )
        config.pins.push_back( pin );
    config.optionsJson = nlohmann::json{ { "staticInputs", config.pins } }.dump();
    config.firmware =
            LoadEspFirmware( std::filesystem::u8path( bundle ), "bin", 0, config.device, 4194304, config.optionsJson );
    std::map<std::string, double> base{ { "VCC", 3.3 },    { "GND", 0 },     { "EN", 3.3 },    { "RESET", 3.3 },
                                        { "GPIO0", 3.3 },  { "GPIO3", 3.3 }, { "GPIO4", 3.3 }, { "GPIO5", 3.3 },
                                        { "GPIO21", 3.3 }, { "GPIO22", 3.3 } };
    const bool                    small = config.device == "esp8266";
    const std::string             mosi = small ? "GPIO13" : "GPIO23", miso = small ? "GPIO12" : "GPIO19";
    PROGRAMMABLE_RUNTIME          runtime;
    runtime.Configure( { config } );
    std::vector<PROGRAMMABLE_PIN_STATE> serial;
    double                              marker = INFINITY;
    while( runtime.Time() < std::min( 1.2, marker + .025 ) )
    {
        auto values = base;
        for( const auto& state : runtime.States() )
            if( state.pin.starts_with( "GPIO" ) )
            {
                if( state.drive == PROGRAMMABLE_DRIVE::LOW || state.drive == PROGRAMMABLE_DRIVE::PULL_DOWN )
                    values[state.pin] = 0;
                if( state.drive == PROGRAMMABLE_DRIVE::HIGH || state.drive == PROGRAMMABLE_DRIVE::PULL_UP )
                    values[state.pin] = 3.3;
            }
        values[miso] = values[mosi];
        std::vector<PROGRAMMABLE_PIN_INPUT> inputs;
        for( const auto& [pin, value] : values )
            inputs.push_back( { config.id, pin, value } );
        for( const auto& event : runtime.AdvanceTo( std::min( 1.2, marker + .025 ), inputs ) )
        {
            if( event.pin == "GPIO2" && event.drive == PROGRAMMABLE_DRIVE::HIGH )
                marker = std::min( marker, event.time );
            if( event.pin == "GPIO1" )
                serial.push_back( event );
        }
    }
    BOOST_REQUIRE_MESSAGE( std::isfinite( marker ), "SPI loopback or missing I2C peer result failed" );
    // Startup logging may still be queued when setup raises its result pad.
    // Find and decode the complete application message on the electrical wire.
    const std::string expected = "CA_IO_OK";
    bool              matched = false;
    for( auto start = serial.begin(); start != serial.end() && !matched; ++start )
    {
        if( start->time < marker || start->drive != PROGRAMMABLE_DRIVE::LOW )
            continue;
        auto        sample = start;
        auto        mode = start->drive;
        std::string decoded;
        for( unsigned character = 0; character < expected.size(); ++character )
        {
            unsigned byte = 0;
            bool     valid = true;
            for( unsigned bit = 0; bit < 9; ++bit )
            {
                const double at = start->time + ( character * 10 + 1.5 + bit ) / 115200;
                while( sample != serial.end() && sample->time <= at )
                {
                    mode = sample->drive;
                    ++sample;
                }
                if( mode != PROGRAMMABLE_DRIVE::HIGH && mode != PROGRAMMABLE_DRIVE::LOW )
                    valid = false;
                if( bit < 8 && mode == PROGRAMMABLE_DRIVE::HIGH )
                    byte |= 1u << bit;
                if( bit == 8 && mode != PROGRAMMABLE_DRIVE::HIGH )
                    valid = false;
            }
            if( !valid )
                break;
            decoded.push_back( char( byte ) );
        }
        matched = decoded == expected;
    }
    BOOST_CHECK_MESSAGE( matched, "UART did not carry the application message as 115200 8N1" );
    BOOST_TEST_MESSAGE( config.device << " SPI loopback, I2C NACK and UART at " << marker );
}
BOOST_AUTO_TEST_CASE( EspFirmwareServesHttpThroughHostBridge, *boost::unit_test::disabled() )
{
    const char* bundle = std::getenv( "CIRCUITALIVE_ESP_NETWORK_BUNDLE" );
    BOOST_REQUIRE( bundle );
    const char*       requested = std::getenv( "CIRCUITALIVE_ESP_NETWORK_CHIP" );
    const std::string chip = requested ? requested : "esp8266";
    auto              mcu = Esp( chip );
    auto              options = nlohmann::json::parse( mcu.optionsJson );
    options["hostWifiAttached"] = true;
    mcu.optionsJson = options.dump();
    mcu.firmware = LoadEspFirmware( std::filesystem::u8path( bundle ), "caesp", 0, chip, 4194304, mcu.optionsJson );
    unsigned port = 0;
    auto     listener = ARDUINO_IO::Listen( port );
    ARDUINO_IO::Close( listener );
    PROGRAMMABLE_DEVICE_CONFIG host;
    host.id = "H1";
    host.engine = "native";
    host.device = "host_wifi";
    host.optionsJson = nlohmann::json{ { "attachment", "wifi-station" },
                                       { "firmwareTarget", "U1" },
                                       { "transport", "nat" },
                                       { "port", port },
                                       { "localPort", 80 },
                                       { "guestIp", "10.0.2.15" },
                                       { "outbound", 0 } }
                               .dump();
    host.bindings = { { "VCC", "v(supply)" }, { "GND", "v(ground)" } };
    const std::vector<PROGRAMMABLE_DEVICE_CONFIG> devices{ mcu, host };
    const auto                                    requests = HostConnectionRequests( devices );
    BOOST_REQUIRE_EQUAL( requests.size(), 1 );
    HOST_INTERFACE_RUNTIME bridge;
    bridge.Configure( devices, { "v(supply)", "v(ground)" }, HostAccessGrantsFor( requests ) );
    PROGRAMMABLE_PIPELINE pipeline;
    pipeline.Configure( { mcu } );
    auto        peer = ARDUINO_IO::INVALID;
    bool        ready = false;
    std::string response;
    double      time = 0;
    const auto  deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 60 );
    try
    {
        while( time < 5 && response.find( "CircuitAlive ESP OK\n" ) == std::string::npos )
        {
            BOOST_REQUIRE( std::chrono::steady_clock::now() < deadline );
            for( const auto& event : pipeline.AdvanceTo( time + .001, Inputs( mcu ) ) )
                if( event.pin == "GPIO4" && event.drive == PROGRAMMABLE_DRIVE::HIGH )
                    ready = true;
            time = pipeline.Time();
            bridge.Observe( time, { 3.3, 0 } );
            bridge.ExchangeNetwork( pipeline, time );
            if( ready && peer == ARDUINO_IO::INVALID )
            {
                peer = ARDUINO_IO::Connect( "127.0.0.1:" + std::to_string( port ) );
                const std::string request = "GET / HTTP/1.0\r\n\r\n";
                BOOST_REQUIRE_EQUAL( ARDUINO_IO::Send( peer, reinterpret_cast<const std::uint8_t*>( request.data() ),
                                                       request.size() ),
                                     int( request.size() ) );
            }
            if( peer != ARDUINO_IO::INVALID )
            {
                std::uint8_t data[4096];
                const auto   n = ARDUINO_IO::Receive( peer, data, sizeof( data ) );
                if( n > 0 )
                    response.append( reinterpret_cast<char*>( data ), n );
            }
        }
        BOOST_TEST_MESSAGE( chip << " HTTP at " << time << " s: " << response << " / "
                                 << nlohmann::json( bridge.Presentation() ).dump() );
        BOOST_CHECK_MESSAGE( response.starts_with( "HTTP/1.0 200 OK\r\n" ), response );
        BOOST_CHECK_MESSAGE( response.find( "CircuitAlive ESP OK\n" ) != std::string::npos, response );
    }
    catch( ... )
    {
        ARDUINO_IO::Close( peer );
        throw;
    }
    ARDUINO_IO::Close( peer );
}
