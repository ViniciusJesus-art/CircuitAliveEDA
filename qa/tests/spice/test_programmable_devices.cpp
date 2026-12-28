/* Copyright (C) 2026 CircuitAliveEDA contributors. SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <circuitalive/circuit_snapshot.h>
#include <circuitalive/simulation_model.h>
#include <circuitalive/session_runner.h>
#include <circuitalive/analog_partition.h>
#include <sim/platform_runtime.h>
#include <sim/memory_image.h>
#include <sim/programmable_runtime.h>
#include <sim/programmable_pipeline.h>
#include <sim/interactive_sim_protocol.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <nlohmann/json.hpp>

using namespace CIRCUITALIVE;
namespace fs = std::filesystem;

BOOST_AUTO_TEST_CASE(AuditSavedAvrRuntimeThroughput,*boost::unit_test::disabled())
{
    const char* path=std::getenv("CIRCUITALIVE_AVR_AUDIT_CONFIG");BOOST_REQUIRE(path);
    std::ifstream input(path);const auto json=nlohmann::json::parse(input);
    const auto selected=std::find_if(json.at("devices").begin(),json.at("devices").end(),
        [](const auto& d){return d.at("device")=="atmega328p";});
    BOOST_REQUIRE(selected!=json.at("devices").end());auto device=PROTOCOL::DeserializeProgrammableDevice(*selected);
    PROGRAMMABLE_RUNTIME runtime;runtime.Configure({device});
    std::vector<PROGRAMMABLE_PIN_INPUT> pins;
    for(const auto& pin:device.pins)pins.push_back({device.id,pin,pin=="VCC"||pin=="AVCC"||pin=="AREF"||pin=="RESET"?5.:0.});
    const auto begin=std::chrono::steady_clock::now();
    unsigned events=0;while(runtime.Time()<.1)events+=runtime.AdvanceTo(.1,pins).size();
    const double wall=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();
    BOOST_TEST_MESSAGE("AVR runtime: speed="<<.1/wall<<" windows="<<runtime.Statistics().windows<<" events="<<events);
}

namespace
{
struct PROGRAM_FILES
{
    fs::path directory = fs::temp_directory_path()
                         / ( fs::path( u8"ca programmable-ç" ) / std::to_string( ProcessId() ) );
    PROGRAM_FILES() { fs::create_directories( directory ); }
    ~PROGRAM_FILES() { std::error_code error; fs::remove_all( directory, error ); }

    fs::path Firmware( const std::string& name, const std::vector<std::uint16_t>& words,
                       bool hex = true )
    {
        std::vector<std::uint8_t> bytes;
        for( auto word : words )
        {
            bytes.push_back( word & 255 );
            bytes.push_back( word >> 8 );
        }
        auto path = directory / ( name + ( hex ? ".hex" : ".bin" ) );
        if( !hex )
        {
            std::ofstream output( path, std::ios::binary );
            output.write( reinterpret_cast<const char*>( bytes.data() ), bytes.size() );
        }
        else
        {
            // Generate independent Intel HEX records, including their checksums.
            std::ofstream output( path );
            output << std::hex << std::uppercase << std::setfill( '0' );
            for( std::size_t address = 0; address < bytes.size(); address += 16 )
            {
                const auto count = std::min<std::size_t>( 16, bytes.size() - address );
                unsigned sum = count + ( address >> 8 ) + ( address & 255 );
                output << ':' << std::setw( 2 ) << count << std::setw( 4 ) << address << "00";
                for( std::size_t i = 0; i < count; ++i )
                {
                    output << std::setw( 2 ) << unsigned( bytes[address + i] );
                    sum += bytes[address + i];
                }
                output << std::setw( 2 ) << ( ( -sum ) & 255 ) << '\n';
            }
            output << ":00000001FF\n";
        }
        return path;
    }
};

// These are real AVR instructions, avoiding an AVR toolchain test dependency.
std::uint16_t Ldi( unsigned reg, unsigned value )
{
    return 0xe000 | ( ( value & 0xf0 ) << 4 ) | ( ( reg - 16 ) << 4 ) | ( value & 15 );
}
std::uint16_t Out( unsigned io, unsigned reg )
{
    return 0xb800 | ( ( io & 0x30 ) << 5 ) | ( reg << 4 ) | ( io & 15 );
}
std::uint16_t Rjmp( int displacement ) { return 0xc000 | ( displacement & 0xfff ); }
std::uint16_t Sts( unsigned reg ) { return 0x9200 | (reg<<4); }
std::uint16_t Sbi( unsigned io, unsigned bit ) { return 0x9a00 | ( io << 3 ) | bit; }
std::uint16_t Cbi( unsigned io, unsigned bit ) { return 0x9800 | ( io << 3 ) | bit; }
std::vector<std::uint16_t> DigitalOutput( bool high )
{
    // DDRB.PB5 = output; PORTB.PB5 = selected level; loop forever.
    return { Ldi( 16, 0x20 ), Out( 0x04, 16 ), Ldi( 16, high ? 0x20 : 0 ),
             Out( 0x05, 16 ), Rjmp( -1 ) };
}
std::vector<std::uint16_t> BlinkOutput()
{
    // Toggle PB5 every ~192 us, with real software delay loops.
    return { Ldi( 16, 0x20 ), Out( 0x04, 16 ), Sbi( 0x05, 5 ),
             Ldi( 17, 4 ), Ldi( 18, 255 ), 0x952a, 0xf7f1, 0x951a, 0xf7d9,
             Cbi( 0x05, 5 ), Ldi( 17, 4 ), Ldi( 18, 255 ), 0x952a, 0xf7f1,
             0x951a, 0xf7d9, Rjmp( -15 ) };
}
std::vector<std::uint16_t> InputToOutput()
{
    // Enable PD2 input pull-up; mirror PIND.PD2 onto PB5.
    return { Ldi( 16, 0x20 ), Out( 0x04, 16 ), Ldi( 16, 0x04 ), Out( 0x0b, 16 ),
             std::uint16_t( 0x9900 | ( 0x09 << 3 ) | 2 ), Rjmp( 2 ),
             Cbi( 0x05, 5 ), Rjmp( -4 ), Sbi( 0x05, 5 ), Rjmp( -6 ) };
}
std::vector<std::uint16_t> PwmOutput()
{
    // Fast PWM Timer0, OC0A/PD6, 50%, clock /64 (976.5625 Hz at 16 MHz).
    return { Ldi( 16, 0x40 ), Out( 0x0a, 16 ), Ldi( 16, 0x83 ), Out( 0x24, 16 ),
             Ldi( 16, 128 ), Out( 0x27, 16 ), Ldi( 16, 3 ), Out( 0x25, 16 ), Rjmp( -1 ) };
}

std::vector<std::uint16_t> TimerFlagPollingOutput()
{
    // Poll Timer0 overflow with SBIS, clear it with OUT, then toggle PB5.
    // Reads can run natively; writes and overflow events must retain their cycles.
    return { Ldi(16,0x20), Out(0x04,16), Ldi(16,1), Out(0x25,16),
             std::uint16_t(0x9b00 | (0x15 << 3)), Rjmp(-2),
             Out(0x15,16), Ldi(17,0x20), Out(0x03,17), Rjmp(-6) };
}

std::vector<std::uint16_t> TimerInterruptOutput()
{
    // ATmega328P vector 16 at word 32: Timer0 overflow. Toggle PINB.PB5
    // from the ISR, like a timed Blink; main remains in an interruptible loop.
    std::vector<std::uint16_t> program( 34, 0 );
    program[0] = Rjmp( 33 ); program[32] = Rjmp( 16 );
    const std::vector<std::uint16_t> code = {
        Ldi( 16, 255 ), Out( 0x3d, 16 ), Ldi( 16, 8 ), Out( 0x3e, 16 ),
        Ldi( 16, 0x20 ), Out( 0x04, 16 ), Ldi( 16, 0 ), Out( 0x24, 16 ),
        Ldi( 16, 1 ), 0x9300, 0x006e, Ldi( 16, 3 ), Out( 0x25, 16 ),
        0x9478, Rjmp( -1 ), Ldi( 16, 0x20 ), Out( 0x03, 16 ), 0x9518 };
    program.insert( program.end(), code.begin(), code.end() );
    return program;
}
std::vector<std::uint16_t> AdcToOutput()
{
    // ADC0 with AVCC reference, /128 ADC clock; PB5 = ADC0 >= half-scale.
    return { Ldi( 16, 0x20 ), Out( 0x04, 16 ), Ldi( 16, 0x40 ), 0x9300, 0x007c,
             Ldi( 16, 0xc7 ), 0x9300, 0x007a, 0x9100, 0x007a,
             0xfd06, Rjmp( -4 ), 0x9110, 0x0078, 0x9100, 0x0079,
             0xff01, Rjmp( 2 ), Sbi( 0x05, 5 ), Rjmp( -15 ),
             Cbi( 0x05, 5 ), Rjmp( -17 ) };
}

std::vector<std::uint16_t> UartTransmit()
{
    // USART0, 9600 baud / 8N1, send 0x55 once. Polling stays in an idle loop.
    std::vector<std::uint16_t> program = { Ldi(16,103), 0x9300, 0x00c4, Ldi(16,6), 0x9300, 0x00c2,
             Ldi(16,8), 0x9300, 0x00c1, Ldi(16,0x55), 0x9300, 0x00c6, Rjmp(-1) };
    // Hold idle long enough for the peer to enable RX and sample the line.
    program.insert( program.begin()+9, 64, 0 );
    return program;
}

std::vector<std::uint16_t> UartReceive()
{
    // Wait for RXC0, read the byte, then copy its bit 0 to PB5.
    return { Ldi(16,0x20), Out(0x04,16), Ldi(16,103), 0x9300, 0x00c4,
             Ldi(16,6), 0x9300, 0x00c2, Ldi(16,16), 0x9300, 0x00c1,
             0x9100, 0x00c0, 0xff07, Rjmp(-4), 0x9100, 0x00c6,
             0xff00, Rjmp(2), Sbi(0x05,5), Rjmp(-1), Cbi(0x05,5), Rjmp(-1) };
}

std::vector<std::uint16_t> ExternalInterruptOutput()
{
    std::vector<std::uint16_t> program( 34, 0 );
    program[0] = Rjmp(33);
    program[2] = Rjmp(44); // INT0 ISR at word 47.
    const std::vector<std::uint16_t> code = { Ldi(16,255), Out(0x3d,16), Ldi(16,8), Out(0x3e,16),
            Ldi(16,0x20), Out(0x04,16), Ldi(16,3), 0x9300, 0x0069,
            Ldi(16,1), Out(0x1d,16), 0x9478, Rjmp(-1), Sbi(0x05,5), 0x9518 };
    program.insert( program.end(), code.begin(), code.end() );
    return program;
}

std::vector<std::uint16_t> PicDigitalOutput( bool high )
{
    // Select bank 1, configure RB0 output, then set its bank-0 output latch.
    return { 0x1683, 0x1006, 0x1283, std::uint16_t( high ? 0x1406 : 0x1006 ), 0x2804 };
}

std::vector<std::uint16_t> PicInputToOutput()
{
    // TRISB = 2; OPTION.RBPU = 0; continuously mirror RB1 input onto RB0.
    return { 0x1683, 0x3002, 0x0086, 0x1381, 0x1283,
             0x1886, 0x2809, 0x1006, 0x2805, 0x1406, 0x2805 };
}

std::vector<std::uint16_t> PicBlinkOutput()
{
    // DECFSZ/GOTO delay; XORWF toggles RB0 every approximately 197 instruction cycles.
    return { 0x1683, 0x0186, 0x1283, 0x1006, 0x3040, 0x00a0,
             0x0ba0, 0x2806, 0x3001, 0x0686, 0x2804 };
}

std::vector<std::uint16_t> PicTimerOutput()
{
    // Timer0 internal Fosc/4, no prescaler. Poll T0IF; toggle RB0 using CALL/RETURN.
    return { 0x1683, 0x0186, 0x3088, 0x0081, 0x1283, 0x0186, 0x0181,
             0x1d0b, 0x2807, 0x110b, 0x200e, 0x2807, 0x0000, 0x0000,
             0x3001, 0x0686, 0x0008 };
}

std::vector<std::uint16_t> PicArithmeticOutput()
{
    // A subroutine computes ((7-3)+2)^3 = 5, driving RB0/RB2 high and RB1 low.
    return { 0x1683, 0x0186, 0x1283, 0x2006, 0x0086, 0x2805,
             0x3007, 0x00a0, 0x3003, 0x0220, 0x3e02, 0x3a03, 0x0008 };
}

CIRCUIT_COMPONENT Supply( std::string reference, std::string node, const std::string& value )
{
    return { std::move( reference ), "Simulation_SPICE:VDC", value,
             { { "1", std::move( node ) }, { "2", "0" } } };
}

std::string Text( const fs::path& file )
{
    std::ifstream input( file );
    if( !input ) throw std::runtime_error( "Missing test runtime: " + file.string() );
    return std::string( std::istreambuf_iterator<char>( input ), {} );
}

PROGRAMMABLE_DEVICE_CONFIG AvrConfig( const fs::path& firmware,
                                     const std::string& device = "atmega328p" )
{
    PROGRAMMABLE_DEVICE_CONFIG config;
    config.id = "U1";
    config.device = device;
    config.source = Text( CIRCUITALIVE_TEST_AVR_RUNTIME );
    config.pins = { "PB5", "PC0", "PD0", "PD1", "PD2", "PD6", "VCC", "AVCC", "GND", "AREF", "RESET" };
    auto image = EmptyMemory( device == "atmega48p" ? 4096 : device == "atmega88p" ? 8192
                                    : device == "atmega168p" ? 16384 : 32768, 255 );
    LoadMemoryImage( image, firmware );
    config.firmware = image.data;
    return config;
}

PROGRAMMABLE_DEVICE_CONFIG PicConfig( const fs::path& firmware )
{
    PROGRAMMABLE_DEVICE_CONFIG config;
    config.id = "U1"; config.device = "pic16f84a"; config.clockHz = 4e6;
    config.source = Text( CIRCUITALIVE_TEST_PIC_RUNTIME );
    config.pins = { "RA0", "RA4", "RB0", "RB1", "RB2", "VCC", "GND", "RESET" };
    auto image = EmptyMemory( 0x4280, 255 ); LoadMemoryImage( image, firmware );
    config.firmware = std::move( image.data );
    return config;
}

std::vector<PROGRAMMABLE_PIN_INPUT> PicInputs( double input = 5 )
{
    return { { "U1", "VCC", 5 }, { "U1", "GND", 0 }, { "U1", "RESET", 5 },
             { "U1", "RB1", input } };
}

std::vector<PROGRAMMABLE_PIN_INPUT> AvrInputs( const std::string& id = "U1", double input = 5 )
{
    return { { id, "VCC", 5 }, { id, "AVCC", 5 }, { id, "GND", 0 }, { id, "AREF", 5 },
             { id, "RESET", 5 }, { id, "PD0", 5 }, { id, "PD2", input }, { id, "PC0", input } };
}

PROGRAMMABLE_DRIVE PinDrive( const PROGRAMMABLE_RUNTIME& runtime, const std::string& pin,
                              const std::string& device = "U1" )
{
    const auto states = runtime.States();
    auto it = std::find_if( states.begin(), states.end(), [&]( const auto& state )
                           { return state.device == device && state.pin == pin; } );
    BOOST_REQUIRE_MESSAGE( it != states.end(), "Missing runtime pin state: " + device + ":" + pin );
    return it->drive;
}

CIRCUIT_COMPONENT WithOpenPins( CIRCUIT_COMPONENT component )
{
    for( const auto& pin : MODEL_REPOSITORY().SelectModel( component ).pins )
        component.pins.try_emplace( pin.defaultPin, "" );
    return component;
}

CIRCUIT_COMPONENT AvrSymbol( const fs::path& firmware, const std::string& reference = "U1" )
{
    CIRCUIT_COMPONENT u{ reference, "MCU_Microchip_ATmega:ATmega328P-P", "ATmega328P-P",
                        { { "7", "vcc" }, { "20", "vcc" }, { "8", "0" }, { "22", "0" },
                          { "1", "reset" }, { "21", "vcc" }, { "19", "out" },
                          { "4", "input" }, { "23", "analog" }, { "12", "pwm" } } };
    u.modelFile = "builtin:mcu_atmega328p_p";
    if( !firmware.empty() ) u.resources["firmware"] = { PathUtf8( firmware ), "auto", 0 };
    return WithOpenPins( std::move( u ) );
}

void SelectSignals( CIRCUIT_SNAPSHOT& circuit, std::vector<std::string> signals )
{
    for( const auto& signal : circuit.config.signals )
        if( std::find( signals.begin(), signals.end(), signal ) == signals.end() )
            signals.push_back( signal );
    circuit.config.signals = std::move( signals );
    circuit.config.historyCapacity = std::min<std::size_t>( 256, 65536 / circuit.config.signals.size() );
}

CIRCUIT_SNAPSHOT AvrCircuit( const CIRCUIT_COMPONENT& u, const std::string& input = "5",
                             const std::string& analog = "1" )
{
    auto circuit = BuildCircuitSnapshot( { Supply( "VCC", "vcc", "5" ),
            Supply( "VRESET", "reset", "5" ), Supply( "VIN", "input", input ),
            Supply( "VADC", "analog", analog ), u,
            { "Rload", "Device:R", "10k", { { "1", "out" }, { "2", "0" } } } } );
    SelectSignals( circuit, { "v(" + circuit.pinNodes[4].at( "19" ) + ")",
                               "v(" + circuit.pinNodes[4].at( "4" ) + ")",
                               "v(" + circuit.pinNodes[4].at( "12" ) + ")" } );
    circuit.config.step = circuit.config.maxStep = 1e-6;
    circuit.config.horizon = .01;
    circuit.config.historyCapacity = std::min<std::size_t>( 4096, 65536 / circuit.config.signals.size() );
    return circuit;
}
} // namespace

namespace
{
void WriteAvrRegister( std::vector<std::uint16_t>& code, unsigned address, unsigned value )
{
    code.push_back( Ldi( 16, value ) );
    if( address < 0x60 ) code.push_back( Out( address - 32, 16 ) );
    else { code.push_back( 0x9300 ); code.push_back( address ); }
}
void WaitAvrFlag( std::vector<std::uint16_t>& code, unsigned address, unsigned bit )
{
    code.insert( code.end(), { 0x9100, std::uint16_t( address ),
                             std::uint16_t( 0xff00 | bit ), Rjmp( -4 ) } );
}
void CopyAvrRegisterToPortD( std::vector<std::uint16_t>& code, unsigned address )
{
    code.insert( code.end(), { 0x9110, std::uint16_t( address ), Out( 0x0b, 17 ) } );
}
void MapAvrResult( CIRCUIT_COMPONENT& symbol, const std::string& prefix )
{
    const std::vector<std::string> pins{ "2", "3", "4", "5", "6", "11", "12", "13" };
    for( unsigned bit = 0; bit < pins.size(); ++bit ) symbol.pins[pins[bit]] = prefix + std::to_string( bit );
}
void CheckAvrResult( const CIRCUIT_SNAPSHOT& circuit, const SIM_SESSION_SNAPSHOT& snapshot,
                     std::size_t component, unsigned expected )
{
    const std::vector<std::string> pins{ "2", "3", "4", "5", "6", "11", "12", "13" };
    for( unsigned bit = 0; bit < pins.size(); ++bit )
    {
        const auto signal = "v(" + circuit.pinNodes.at( component ).at( pins[bit] ) + ")";
        const auto at = std::find( circuit.config.signals.begin(), circuit.config.signals.end(), signal );
        BOOST_REQUIRE( at != circuit.config.signals.end() );
        const auto voltage = snapshot.latest.values.at( at - circuit.config.signals.begin() );
        BOOST_CHECK_MESSAGE( expected & ( 1 << bit ) ? voltage > 4 : voltage < 1,
                             signal << " = " << voltage << ", expected byte " << expected );
    }
}
}

BOOST_FIXTURE_TEST_CASE( ProgrammableSpiExchangesFirmwareBytesThroughTheAnalogCircuit, PROGRAM_FILES )
{
    for( unsigned mode = 0; mode < 4; ++mode )
    {
        BOOST_TEST_CONTEXT( "SPI mode " << mode )
        {
            std::vector<std::uint16_t> controller, target;
            WriteAvrRegister( controller, 0x25, 4 ); // Keep SS HIGH while configuring CPOL.
            WriteAvrRegister( controller, 0x24, 0x2c ); // SS/MOSI/SCK outputs.
            WriteAvrRegister( target, 0x24, 0x10 ); // MISO output.
            WriteAvrRegister( controller, 0x2a, 255 ); WriteAvrRegister( target, 0x2a, 255 );
            const auto options = ( mode & 2 ? 8 : 0 ) | ( mode & 1 ? 4 : 0 );
            WriteAvrRegister( controller, 0x4c, 0x52 | options );
            WriteAvrRegister( target, 0x4c, 0x40 | options );
            WriteAvrRegister( target, 0x4e, 0xa6 );
            controller.insert( controller.end(), 128, 0 );
            controller.push_back( Cbi( 5, 2 ) );
            controller.insert( controller.end(), 16, 0 ); // SS setup before the first clock.
            WriteAvrRegister( controller, 0x4e, 0x39 );
            for( auto* code : { &controller, &target } )
            {
                WaitAvrFlag( *code, 0x4d, 7 ); CopyAvrRegisterToPortD( *code, 0x4e );
                code->push_back( Rjmp( -1 ) );
            }
            auto first = AvrSymbol( Firmware( "spi-controller", controller ) );
            auto second = AvrSymbol( Firmware( "spi-target", target ), "U2" );
            for( auto* symbol : { &first, &second } )
            {
                symbol->pins["16"] = "ss"; symbol->pins["17"] = "mosi";
                symbol->pins["18"] = "miso"; symbol->pins["19"] = "sck";
                symbol->modelParameters["sample_period"] = "100n";
            }
            MapAvrResult( first, "controller" ); MapAvrResult( second, "target" );
            auto circuit = BuildCircuitSnapshot( { Supply( "VCC", "vcc", "5" ), first, second } );
            circuit.config.step = circuit.config.maxStep = 1e-7; circuit.config.horizon = .001;
            INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
            session.Configure( circuit.netlist, circuit.config ); session.AdvanceTo( 100e-6 );
            CheckAvrResult( circuit, session.Snapshot(), 1, 0xa6 );
            CheckAvrResult( circuit, session.Snapshot(), 2, 0x39 );
        }
    }
}

BOOST_FIXTURE_TEST_CASE( ProgrammableI2cFirmwareReadsAndWritesAnElectricalPeerWithPullups, PROGRAM_FILES )
{
    std::vector<std::uint16_t> controller, target;
    WriteAvrRegister( target, 0x2a, 255 );
    WriteAvrRegister( target, 0xba, 0x84 ); WriteAvrRegister( target, 0xbc, 0x44 );
    // Build the explicit START/address/write/repeated START/address/read sequence.
    WriteAvrRegister( controller, 0x2a, 255 );
    WriteAvrRegister( controller, 0xb8, 72 ); WriteAvrRegister( controller, 0xbc, 4 );
    controller.insert( controller.end(), 128, 0 );
    const auto command = [&]( unsigned value ) {
        WriteAvrRegister( controller, 0xbc, value ); WaitAvrFlag( controller, 0xbc, 7 );
    };
    command( 0xa4 ); WriteAvrRegister( controller, 0xbb, 0x84 ); command( 0x84 );
    WriteAvrRegister( controller, 0xbb, 0x53 ); command( 0x84 );
    command( 0xa4 ); WriteAvrRegister( controller, 0xbb, 0x85 ); command( 0x84 );
    command( 0x84 ); CopyAvrRegisterToPortD( controller, 0xbb );
    WriteAvrRegister( controller, 0xbc, 0x94 ); controller.push_back( Rjmp( -1 ) );
    WaitAvrFlag( target, 0xbc, 7 ); // Own address + write.
    WriteAvrRegister( target, 0xbc, 0xc4 ); WaitAvrFlag( target, 0xbc, 7 );
    CopyAvrRegisterToPortD( target, 0xbb ); // Received 0x53.
    WriteAvrRegister( target, 0xbc, 0xc4 ); WaitAvrFlag( target, 0xbc, 7 ); // Repeated START.
    WriteAvrRegister( target, 0xbc, 0xc4 ); WaitAvrFlag( target, 0xbc, 7 ); // Own address + read.
    WriteAvrRegister( target, 0xbb, 0x96 ); WriteAvrRegister( target, 0xbc, 0xc4 );
    WaitAvrFlag( target, 0xbc, 7 ); WriteAvrRegister( target, 0xbc, 0xc4 );
    target.push_back( Rjmp( -1 ) );
    auto first = AvrSymbol( Firmware( "i2c-controller", controller ) );
    auto second = AvrSymbol( Firmware( "i2c-target", target ), "U2" );
    for( auto* symbol : { &first, &second } )
    {
        symbol->pins["27"] = "sda"; symbol->pins["28"] = "scl";
        symbol->modelParameters["sample_period"] = "100n";
    }
    MapAvrResult( first, "controller" ); MapAvrResult( second, "target" );
    auto circuit = BuildCircuitSnapshot( { Supply( "VCC", "vcc", "5" ), first, second,
        { "R1", "Device:R", "4.7k", {{"1","vcc"},{"2","sda"}} },
        { "R2", "Device:R", "4.7k", {{"1","vcc"},{"2","scl"}} } } );
    circuit.config.step = circuit.config.maxStep = 1e-7; circuit.config.horizon = .002;
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config ); session.AdvanceTo( 600e-6 );
    CheckAvrResult( circuit, session.Snapshot(), 1, 0x96 );
    CheckAvrResult( circuit, session.Snapshot(), 2, 0x53 );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableAvrExecutesHexAndBinOnEveryDeclaredCpuVariant, PROGRAM_FILES )
{
    const auto hex = Firmware( "high", DigitalOutput( true ) );
    const auto bin = Firmware( "low", DigitalOutput( false ), false );
    for( const std::string device : { "atmega48p", "atmega88p", "atmega168p", "atmega328p" } )
    {
        BOOST_TEST_CONTEXT( device )
        {
            auto high = AvrConfig( hex, device );
            auto low = AvrConfig( bin, device ); low.id = "U2";
            PROGRAMMABLE_RUNTIME runtime;
            runtime.Configure( { high, low } );
            auto inputs = AvrInputs(); const auto second = AvrInputs( "U2" );
            inputs.insert( inputs.end(), second.begin(), second.end() );
            runtime.AdvanceTo( 10e-6, inputs );
            BOOST_CHECK( PinDrive( runtime, "PB5" ) == PROGRAMMABLE_DRIVE::HIGH );
            BOOST_CHECK( PinDrive( runtime, "PB5", "U2" ) == PROGRAMMABLE_DRIVE::LOW );
            BOOST_CHECK( PinDrive( runtime, "PC0" ) == PROGRAMMABLE_DRIVE::HIGH_IMPEDANCE );
            BOOST_CHECK_CLOSE( runtime.Time(), 10e-6, 1e-8 );
        }
    }
}

BOOST_FIXTURE_TEST_CASE( ProgrammableSupplyLoadAndVoltageRangeFollowSymbolParameters, PROGRAM_FILES )
{
    for( const bool enoughPower : { true, false } )
    {
        auto symbol = AvrSymbol( Firmware( "supply-load", DigitalOutput( true ) ) );
        symbol.modelParameters["supply_current"] = "10m";
        symbol.modelParameters["supply_min"] = "4.5";
        symbol.modelParameters["supply_max"] = "5.5";
        symbol.measurements.voltage = false;
        symbol.measurements.current = true;
        auto circuit = BuildCircuitSnapshot( { Supply( "VSOURCE", "source", "5" ),
            { "Rsource", "Device:R", enoughPower ? "10" : "1k", {{"1","source"},{"2","vcc"}} },
            symbol, { "Rload", "Device:R", "10k", {{"1","out"},{"2","0"}} } } );
        const auto outputSignal = "v(" + circuit.pinNodes[2].at( "19" ) + ")";
        const auto outputAt = std::find( circuit.config.signals.begin(), circuit.config.signals.end(), outputSignal );
        BOOST_REQUIRE( outputAt != circuit.config.signals.end() );
        circuit.config.horizon = .001;
        INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
        session.Configure( circuit.netlist, circuit.config ); session.AdvanceTo( 20e-6 );
        const auto snapshot = session.Snapshot();
        const auto output = snapshot.latest.values.at( outputAt - circuit.config.signals.begin() );
        if( enoughPower )
        {
            BOOST_CHECK_GT( output, 4.5 );
            const auto current = std::find_if( circuit.measurements.begin(), circuit.measurements.end(),
                []( const auto& channel ) { return channel.name == "U1" && channel.quantity == MEASURE_QUANTITY::CURRENT; } );
            BOOST_REQUIRE( current != circuit.measurements.end() );
            // Quiescent current plus the load driven by PB5, supplied by VCC.
            BOOST_CHECK_CLOSE( MeasurementValue( *current, snapshot.latest ),
                               .010 + output / 10000, .1 );
        }
        else BOOST_CHECK_SMALL( output, .001 );
    }
    auto invalid = AvrSymbol( Firmware( "invalid-range", DigitalOutput( true ) ) );
    invalid.modelParameters["supply_min"] = "6";
    invalid.modelParameters["supply_max"] = "5";
    BOOST_CHECK_THROW( BuildCircuitSnapshot( { Supply( "VCC", "vcc", "5" ), invalid } ), std::runtime_error );
    auto descriptor = nlohmann::json::parse( Text( MODEL_REPOSITORY().SelectModel( invalid ).file ) );
    descriptor["runtime"]["supply_current_parameter"] = "missing";
    BOOST_CHECK_THROW( MODEL_REPOSITORY::LoadText( descriptor.dump() ), std::runtime_error );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableWatchdogWakesPowerDownFirmwareInTheAnalogWorker, PROGRAM_FILES )
{
    std::vector<std::uint16_t> code;
    WriteAvrRegister( code, 0x24, 0x20 ); WriteAvrRegister( code, 0x60, 0x40 );
    WriteAvrRegister( code, 0x53, 5 ); // SE + Power-down; global interrupts remain disabled.
    code.insert( code.end(), { 0x9588, Sbi( 5, 5 ), Rjmp( -1 ) } );
    auto circuit = AvrCircuit( AvrSymbol( Firmware( "wdt-sleep", code ) ) );
    circuit.config.horizon = .05;
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config ); session.AdvanceTo( .010 );
    BOOST_CHECK_LT( session.Snapshot().latest.values[0], .1 );
    session.AdvanceTo( .020 ); BOOST_CHECK_GT( session.Snapshot().latest.values[0], 4.8 );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableComparatorReadsTheActualAnalogPinVoltages, PROGRAM_FILES )
{
    for( const bool high : { false, true } )
    {
        // Read ACO and mirror it to PB5 without enabling the comparator interrupt.
        std::vector<std::uint16_t> code{ Ldi(16,0x20), Out(4,16),
            std::uint16_t( 0xb000 | (0x30 << 5) | (16 << 4) ), // IN r16, ACSR (I/O 30h).
            0xff05, Rjmp(2), Sbi(5,5), Rjmp(-5), Cbi(5,5), Rjmp(-7) };
        auto symbol = AvrSymbol( Firmware( "comparator", code ) );
        symbol.pins["12"] = "positive"; symbol.pins["13"] = "negative";
        auto circuit = BuildCircuitSnapshot( { Supply("VCC","vcc","5"),
            Supply("VP","positive",high?"3":".5"),Supply("VN","negative","1"),symbol,
            {"Rload","Device:R","10k",{{"1","out"},{"2","0"}}} } );
        SelectSignals( circuit, { "v(" + circuit.pinNodes[3].at("19") + ")" } );
        circuit.config.horizon = .001;
        INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
        session.Configure(circuit.netlist,circuit.config);session.AdvanceTo(20e-6);
        if(high)BOOST_CHECK_GT(session.Snapshot().latest.values[0],4.8);
        else BOOST_CHECK_LT(session.Snapshot().latest.values[0],.1);
    }
}

BOOST_FIXTURE_TEST_CASE( ProgrammableBootFirmwareErasesWritesAndReadsBackAFlashPage, PROGRAM_FILES )
{
    constexpr unsigned boot=0x7e00/2;
    std::vector<std::uint16_t> code(16384,0xffff);
    code[0]=0x940c;code[1]=boot;code[128]=0; // Reset JMP; target page initially contains zeros.
    std::vector<std::uint16_t> loader;
    WriteAvrRegister(loader,0x24,0x20);
    loader.insert(loader.end(),{Ldi(30,0),Ldi(31,1)});
    const auto spm=[&](unsigned command) {
        WriteAvrRegister(loader,0x57,command);loader.push_back(0x95e8);
    };
    const auto wait=[&] {
        loader.insert(loader.end(),{std::uint16_t(0xb000 | (0x30 << 5) | (16 << 4) | 7),
                                   0xfd00,Rjmp(-3)});
    };
    spm(3);wait();spm(0x11);
    loader.insert(loader.end(),{Ldi(16,0x34),0x2e00,Ldi(16,0x12),0x2e10});
    spm(1);spm(5);wait();spm(0x11);
    loader.insert(loader.end(),{0x9104,0x3304,0xf409,Sbi(5,5),Rjmp(-1)});
    std::copy(loader.begin(),loader.end(),code.begin()+boot);
    auto circuit=AvrCircuit(AvrSymbol(Firmware("bootloader-spm",code)));
    circuit.config.horizon=.05;
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);
    session.Configure(circuit.netlist,circuit.config);session.AdvanceTo(.012);
    BOOST_CHECK_GT(session.Snapshot().latest.values[0],4.8);
}

BOOST_FIXTURE_TEST_CASE( ProgrammableAvrResetFuseEnablesPc6ElectricalDrive, PROGRAM_FILES )
{
    const auto firmware=Firmware("pc6-output",{Ldi(16,0x40),Out(7,16),Out(8,16),Rjmp(-1)});
    auto symbol=AvrSymbol(firmware);symbol.pins["1"]="pc6";
    const auto binding=[](const auto& circuit)->int {
        const auto& pins=circuit.config.programmableDevices.at(0).bindings;
        const auto found=std::find_if(pins.begin(),pins.end(),[](const auto& pin){return pin.id=="RESET";});
        BOOST_REQUIRE(found!=pins.end());return found->driverSlot;
    };
    const auto normal=BuildCircuitSnapshot({Supply("VCC","vcc","5"),symbol});
    BOOST_CHECK_EQUAL(binding(normal),-1);
    symbol.modelParameters["fuse_high"]="95"; // RSTDISBL programmed; WDTON unprogrammed.
    auto circuit=BuildCircuitSnapshot({Supply("VCC","vcc","5"),symbol,
        {"Rload","Device:R","10k",{{"1","pc6"},{"2","0"}}}});
    BOOST_CHECK_GE(binding(circuit),0);
    SelectSignals(circuit,{"v("+circuit.pinNodes[1].at("1")+")"});circuit.config.horizon=.001;
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);
    session.Configure(circuit.netlist,circuit.config);session.AdvanceTo(20e-6);
    BOOST_CHECK_GT(session.Snapshot().latest.values[0],4.8);
}

BOOST_AUTO_TEST_CASE( ProgrammableNativeAvrInstructionsMatchReferenceDecoder )
{
    PROGRAMMABLE_DEVICE_CONFIG config;
    config.id="CHECK"; config.device="decoder-audit"; config.pins={"TEST"};
    config.source=Text(CIRCUITALIVE_TEST_AVR_RUNTIME)+R"JS(
      globalThis.createDevice=function() {
        const program=new Uint16Array(16384), a=new AVR8js.CPU(program,2048), b=new AVR8js.CPU(program,2048);
        const templates=[0,165].map(seed=>Uint8Array.from({length:a.data.length},(_,i)=>(i*17+seed)&255));
        const wordsA=new Uint32Array(a.data.buffer),wordsB=new Uint32Array(b.data.buffer);
        let cursor=0,confirmed=0,executed=0;
        return {nextEventTime:()=>confirmed+1e-6,advanceTo:time=>{
          for(let end=Math.min(131072,cursor+256);cursor<end;cursor++) {
            const opcode=cursor&65535, seed=cursor<65536?0:165;
            program[0]=opcode;program[1]=0x100;
            for(const fill of [false,true]) {
              for(const cpu of [a,b]) {
                cpu.data.set(templates[cursor<65536?0:1]);cpu.pc=0;cpu.cycles=123;cpu.SP=0x600;cpu.data[95]=seed;
                for(const reg of [26,28,30])cpu.dataView.setUint16(reg,0x100,true);
              }
              const deadline=fill?124+(opcode%6):129;
              const result=__circuitaliveAvrRun(b.data,b.progBytes,b.pc,b.cycles,deadline,-1,0,0,seed===165?1:0,(seed===165?3:0)+(fill?4:0));
              if(result[2])for(let i=0;i<result[2].length;i+=3)b.data[result[2][i]]=result[2][i+1];
              if(result[1]===123) {
                for(let i=0;i<wordsA.length;i++)if(wordsA[i]!==wordsB[i])throw Error('Bailout mutated memory '+opcode);
                continue;
              }
              if(fill&&result[1]>deadline)throw Error('Native crossed hardware deadline '+opcode);
              do {AVR8js.avrInstruction(a);executed++;} while(a.cycles<result[1]);
              if(result[0]!==a.pc || result[1]!==a.cycles)throw Error('Native PC/cycles mismatch '+opcode);
              for(let i=0;i<wordsA.length;i++)if(wordsA[i]!==wordsB[i])throw Error('Native memory mismatch '+opcode+' at word '+i);
            }
          }
          confirmed=time;
          if(cursor===131072 && executed<50000)throw Error('Too few native instructions checked');
          return [];
        }};
      };
    )JS";
    PROGRAMMABLE_RUNTIME runtime; runtime.Configure({config});
    for(int i=1;i<=512;i++)BOOST_CHECK_NO_THROW(runtime.AdvanceTo(i*1e-6));
}

BOOST_AUTO_TEST_CASE(ProgrammableNativeDelayLoopsKeepRegistersFlagsAndDeadlineCycles)
{
    PROGRAMMABLE_DEVICE_CONFIG config;config.id="WAIT";config.device="delay-audit";config.pins={"TEST"};
    config.source=Text(CIRCUITALIVE_TEST_AVR_RUNTIME)+R"JS(
      globalThis.createDevice=function() {
        const program=new Uint16Array(16384),a=new AVR8js.CPU(program,2048),b=new AVR8js.CPU(program,2048);
        const patterns=[0x9701,0x9711,0x9721,0x9731,0x950a,0x958a,0x95fa,0xcfff];
        const counts=[0,1,2,3,127,128,129,255,256,32767,32768,32769,65535];
        const limits=[6,7,12,13,17,64,511,4096,65540];let cursor=0,confirmed=0;
        return {nextEventTime:()=>confirmed+1e-6,advanceTo:time=>{
          let index=cursor++,seed=index%2?165:0;index=Math.floor(index/2);
          const deadline=limits[index%limits.length];index=Math.floor(index/limits.length);
          const count=counts[index%counts.length];index=Math.floor(index/counts.length);
          const opcode=patterns[index%patterns.length],word=(opcode&0xffcf)===0x9701;
          const reg=word?24+((opcode>>3)&6):(opcode>>4)&31;
          program[0]=opcode;program[1]=0xf7f1;program[2]=0xcfff;
          for(const cpu of [a,b]) {
            cpu.data.fill(seed);cpu.pc=0;cpu.cycles=0;cpu.data[reg]=count&255;
            if(word)cpu.data[reg+1]=count>>8;cpu.data[95]=seed;
          }
          const result=__circuitaliveAvrRun(b.data,b.progBytes,0,0,deadline,-1,0,0);
          while(a.cycles<result[1])AVR8js.avrInstruction(a);
          if(a.pc!==result[0]||a.cycles!==result[1]||result[1]>deadline)
            throw Error('Delay PC/cycle mismatch '+opcode+' count '+count+' deadline '+deadline);
          for(let i=0;i<a.data.length;i++)if(a.data[i]!==b.data[i])throw Error('Delay register/flag mismatch '+opcode+' at '+i);
          confirmed=time;return [];
        }};
      };
    )JS";
    PROGRAMMABLE_RUNTIME runtime;runtime.Configure({config});
    for(unsigned i=1;i<=8*13*9*2;++i)BOOST_CHECK_NO_THROW(runtime.AdvanceTo(i*1e-6));
}

BOOST_AUTO_TEST_CASE( ProgrammableNativeHelperKeepsScriptLimitsAndRejectsCoercion )
{
    PROGRAMMABLE_DEVICE_CONFIG config;
    config.id="BOUNDS";config.device="native-budget-audit";config.pins={"TEST"};
    config.source=R"JS(
      globalThis.createDevice=()=>({nextEventTime:()=>Infinity,advanceTo:t=>{
        const data=new Uint8Array(256),flash=new Uint8Array([255,207,0,0]);
        let coerced=false, rejected=false;
        try { __circuitaliveAvrRun(data,flash,{valueOf:()=>{coerced=true;return 0;}},0,100,-1,0,0); }
        catch(error){rejected=true;}
        if(coerced || !rejected)throw Error('Unsafe native argument coercion');
        let cycles=0;
        for(let i=0;i<100;i++)cycles=__circuitaliveAvrRun(data,flash,0,cycles,cycles+100000,-1,0,0)[1];
        throw Error('Native helper bypassed the execution budget');
      }});
    )JS";
    PROGRAMMABLE_RUNTIME runtime;runtime.Configure({config});
    BOOST_CHECK_EXCEPTION(runtime.AdvanceTo(1e-6),std::runtime_error,[](const auto& error) {
        return std::string(error.what()).find("script execution budget exceeded")!=std::string::npos;
    });
}

BOOST_FIXTURE_TEST_CASE( ProgrammableCooperativeAvrYieldsBeforeReadingInputs, PROGRAM_FILES )
{
    auto config=AvrConfig(Firmware("cooperative-input",InputToOutput()));
    config.autonomousWindowSeconds=.001;
    PROGRAMMABLE_RUNTIME runtime;runtime.Configure({config});
    auto inputs=AvrInputs();
    runtime.AdvanceTo(.001,inputs);
    BOOST_CHECK_GT(runtime.Time(),0);
    BOOST_CHECK_LT(runtime.Time(),10e-6);
    const auto first=runtime.Time();
    inputs=AvrInputs("U1",0);
    runtime.AdvanceTo(.001,inputs);
    BOOST_CHECK_GT(runtime.Time(),first);
    BOOST_CHECK_LT(runtime.Time()-first,2e-6);
    BOOST_CHECK(PinDrive(runtime,"PB5")==PROGRAMMABLE_DRIVE::LOW);
}

BOOST_AUTO_TEST_CASE(ProgrammableIdleGrantRequiresEveryPeerAndUnchangedElectricalInputs)
{
    PROGRAMMABLE_DEVICE_CONFIG first;first.id="U1";first.device="idle-test";
    first.pins={"IN","OUT"};first.autonomousWindowSeconds=.001;
    first.source=R"JS(globalThis.createDevice=config=>{
      let now=0,idle=0,normal=0;const wake=.0001;
      return {nextEventTime:()=>now+config.quantumSeconds,idleUntil:()=>Math.max(now,wake),
       prepareWindow:(time,inputs)=>{normal++;now=Math.min(time,now+config.quantumSeconds);return {time:now,events:[],needsInputs:true};},
       prepareIdleWindow:(time,inputs)=>{idle++;now=time;return {time:now,events:[],needsInputs:true};},
       presentation:()=>({idle,normal}),advanceTo:()=>[]};};)JS";
    auto second=first;second.id="U2";
    const std::vector<PROGRAMMABLE_PIN_INPUT> inputs={{"U1","IN",0},{"U2","IN",0}};
    PROGRAMMABLE_RUNTIME runtime;runtime.Configure({first,second});
    BOOST_CHECK_EQUAL(runtime.SafeIdleUntil(),.0001);
    runtime.AdvanceTo(1e-6,inputs);
    runtime.AdvanceTo(.0001,inputs,true);
    BOOST_CHECK_CLOSE(runtime.Time(),.0001,1e-8);
    for(const auto& [id,state]:runtime.Presentation())BOOST_CHECK_EQUAL(nlohmann::json::parse(state).at("idle"),1);
    runtime.Reset();runtime.AdvanceTo(1e-6,inputs);
    auto changed=inputs;changed[1].voltage=3.3;
    runtime.AdvanceTo(.0001,changed,true);
    BOOST_CHECK_CLOSE(runtime.Time(),2e-6,1e-8);
    for(const auto& [id,state]:runtime.Presentation())BOOST_CHECK_EQUAL(nlohmann::json::parse(state).at("idle"),0);
    second.quantumSeconds=.7e-6;runtime.Configure({first,second});runtime.AdvanceTo(1e-6,inputs);
    BOOST_CHECK_CLOSE(runtime.Time(),.7e-6,1e-8);
    runtime.AdvanceTo(.0001,inputs,true);
    BOOST_CHECK_CLOSE(runtime.Time(),.0001,1e-8);
    for(const auto& [id,state]:runtime.Presentation())BOOST_CHECK_EQUAL(nlohmann::json::parse(state).at("idle"),1);
    // A context without this capability prevents granting the complete cohort.
    second.source="globalThis.createDevice=()=>({nextEventTime:()=>Infinity,advanceTo:()=>[]});";
    runtime.Configure({first,second});BOOST_CHECK_EQUAL(runtime.SafeIdleUntil(),runtime.Time());
}
BOOST_AUTO_TEST_CASE(ProgrammableDeferredIdlePeersPreserveInputEdgesWakeupsAndPresentation)
{
    PROGRAMMABLE_DEVICE_CONFIG active;active.id="A";active.device="active-peer";active.autonomousWindowSeconds=.001;active.quantumSeconds=1e-6;
    active.source="globalThis.createDevice=()=>{let now=0;return {nextEventTime:()=>now+1e-6,prepareWindow:t=>{now=Math.min(t,now+1e-6);return {time:now,events:[],needsInputs:true};}};};";
    auto quiet=active;quiet.id="B";quiet.device="sleeping-peer";quiet.pins={"IN","OUT"};
    quiet.source=R"JS(globalThis.createDevice=()=>{let now=0,calls=0,level=0,awake=false;
      function step(t,inputs){calls++;const events=[],next=inputs[0]?.voltage??0;
        if(next!==level){events.push({pin:'OUT',drive:next?2:1,time:now});awake=true;level=next;}
        if(!awake&&t>=10e-6){events.push({pin:'OUT',drive:2,time:10e-6});awake=true;}
        now=t;return {time:t,events,needsInputs:true};}
      return {prepareWindow:step,prepareIdleWindow:step,nextEventTime:()=>now+1e-6,idleUntil:()=>awake?now:10e-6,
        presentation:()=>({calls,time:now,level})};};)JS";
    PROGRAMMABLE_RUNTIME actual,reference;actual.Configure({active,quiet},1);reference.Configure({active,quiet},1);
    auto advance=[&](unsigned i,bool high){
        const double time=i*1e-6;std::vector<PROGRAMMABLE_PIN_INPUT> inputs={{"B","IN",high?3.3:0}};
        std::vector<PROGRAMMABLE_PIN_STATE> a,b;
        do{auto events=actual.AdvanceTo(time,inputs,false,true);a.insert(a.end(),events.begin(),events.end());}while(actual.Time()<time);
        do{auto events=reference.AdvanceTo(time,inputs);b.insert(b.end(),events.begin(),events.end());}while(reference.Time()<time);
        BOOST_REQUIRE_EQUAL(a.size(),b.size());for(std::size_t n=0;n<a.size();++n){
            BOOST_CHECK_EQUAL(a[n].pin,b[n].pin);BOOST_CHECK(a[n].drive==b[n].drive);BOOST_CHECK_SMALL(a[n].time-b[n].time,1e-15);}
        BOOST_CHECK_GT(actual.NextEventTime(),actual.Time());return a;
    };
    for(unsigned i=1;i<=5;++i)advance(i,false);
    const auto a=nlohmann::json::parse(actual.Presentation().at("B")),b=nlohmann::json::parse(reference.Presentation().at("B"));
    BOOST_CHECK_EQUAL(a.at("time").get<double>(),actual.Time());BOOST_CHECK_LT(a.at("calls").get<unsigned>(),b.at("calls").get<unsigned>());
    advance(6,false);const auto edge=advance(7,true);BOOST_REQUIRE_EQUAL(edge.size(),1u);BOOST_CHECK_SMALL(edge[0].time-6e-6,1e-15);
    actual.Reset();reference.Reset();unsigned edges=0;
    for(unsigned i=1;i<=11;++i)for(const auto& event:advance(i,false)){++edges;BOOST_CHECK_SMALL(event.time-10e-6,1e-15);}
    BOOST_CHECK_EQUAL(edges,1u);
}

BOOST_FIXTURE_TEST_CASE(ProgrammableUnpoweredAvrWaitsInHeldWindowsAndDetectsPowerChanges,PROGRAM_FILES)
{
    auto device=AvrConfig(Firmware("unpowered-held",DigitalOutput(true)));
    device.autonomousWindowSeconds=0;
    PROGRAMMABLE_RUNTIME runtime;runtime.Configure({device});
    auto off=AvrInputs();for(auto& input:off)if(input.pin=="VCC")input.voltage=0;
    runtime.AdvanceTo(1e-6,off);
    const auto start=runtime.Statistics().windows;
    for(unsigned i=1;i<=10;++i)
    {
        const auto target=1e-6+i*.001;
        runtime.AdvanceTo(target,off,false,true);
        BOOST_CHECK_CLOSE(runtime.Time(),target,1e-8);
        BOOST_CHECK(PinDrive(runtime,"PB5")==PROGRAMMABLE_DRIVE::HIGH_IMPEDANCE);
    }
    BOOST_CHECK_EQUAL(runtime.Statistics().windows-start,10u);
    const auto poweredAt=runtime.Time();
    runtime.AdvanceTo(poweredAt+.001,AvrInputs(),false,true);
    BOOST_CHECK_LE(runtime.Time()-poweredAt,1e-6);
    while(runtime.Time()<poweredAt+10e-6)runtime.AdvanceTo(poweredAt+10e-6,AvrInputs(),false,true);
    BOOST_CHECK(PinDrive(runtime,"PB5")==PROGRAMMABLE_DRIVE::HIGH);
    const auto removedAt=runtime.Time();
    const auto edges=runtime.AdvanceTo(removedAt+.001,off,false,true);
    BOOST_CHECK(PinDrive(runtime,"PB5")==PROGRAMMABLE_DRIVE::HIGH_IMPEDANCE);
    const auto released=std::find_if(edges.begin(),edges.end(),[](const auto& event){return event.pin=="PB5";});
    BOOST_REQUIRE(released!=edges.end());BOOST_CHECK_EQUAL(released->time,removedAt);
}

BOOST_AUTO_TEST_CASE(ProgrammableHeldInputsDoNotRequireFixedSupplyLookahead)
{
    PROGRAMMABLE_DEVICE_CONFIG device;device.id="U1";device.device="held-only";device.pins={"IN","OUT"};
    device.source=R"JS(globalThis.createDevice=config=>{let now=0,held=0,regular=0;
      function step(t,inputs){const events=[{pin:'OUT',drive:inputs[0].voltage?2:1,time:now}];now=t;return events;}
      return {nextEventTime:()=>now+config.quantumSeconds,
        advanceTo:(t,i)=>{regular++;return step(t,i);},
        prepareHeldWindow:(t,i)=>{held++;const events=step(t,i);return {time:now,events,needsInputs:true};},
        presentation:()=>({held,regular})};};)JS";
    PROGRAMMABLE_RUNTIME runtime;runtime.Configure({device});
    BOOST_CHECK_EQUAL(device.autonomousWindowSeconds,0);
    BOOST_CHECK_EQUAL(runtime.HeldInputWindow(),.001);
    runtime.AdvanceTo(1e-6,{{"U1","IN",0}});
    auto state=nlohmann::json::parse(runtime.Presentation().at("U1"));
    BOOST_CHECK_EQUAL(state.at("regular"),1);BOOST_CHECK_EQUAL(state.at("held"),0);
    runtime.AdvanceTo(.001,{{"U1","IN",0}},false,true);
    BOOST_CHECK_EQUAL(runtime.Time(),.001);
    const auto edge=runtime.AdvanceTo(.002,{{"U1","IN",5}},false,true);
    BOOST_REQUIRE_EQUAL(edge.size(),1);BOOST_CHECK_EQUAL(edge[0].time,.001);
    BOOST_CHECK(edge[0].drive==PROGRAMMABLE_DRIVE::HIGH);
    state=nlohmann::json::parse(runtime.Presentation().at("U1"));BOOST_CHECK_EQUAL(state.at("held"),2);
    auto peer=device;peer.id="U2";runtime.Configure({device,peer});
    BOOST_CHECK_EQUAL(runtime.HeldInputWindow(),0); // Peer feedback retains its input barriers.
    device.source="globalThis.createDevice=()=>({nextEventTime:()=>1,advanceTo:()=>[]});";
    runtime.Configure({device});BOOST_CHECK_EQUAL(runtime.HeldInputWindow(),0);
}

BOOST_AUTO_TEST_CASE(ProgrammableHeldInputGrantStopsAtTheFirstPeerWakeup)
{
    PROGRAMMABLE_DEVICE_CONFIG active;
    active.id="A";active.device="active-peer";active.pins={"IN","OUT"};
    active.quantumSeconds=1e-6;active.autonomousWindowSeconds=.001;
    active.source=R"JS(globalThis.createDevice=()=>{let now=0,held=0,regular=0,level=0;
      function step(t,inputs){const next=inputs[0]?.voltage??0,events=[];
        if(next!==level)events.push({pin:'OUT',drive:next?2:1,time:now});
        level=next;now=t;return {time:now,events,needsInputs:true};}
      return {nextEventTime:()=>now+1e-6,
        prepareWindow:(t,i)=>{regular++;return step(Math.min(t,now+1e-6),i);},
        prepareHeldWindow:(t,i)=>{held++;return step(t,i);},
        presentation:()=>({held,regular})};};)JS";
    auto quiet=active;quiet.id="B";quiet.device="quiet-peer";quiet.pins={"OUT"};
    quiet.source=R"JS(globalThis.createDevice=()=>{let now=0,awake=false;
      function step(t){const events=[];if(!awake&&t>=10e-6){awake=true;events.push({pin:'OUT',drive:2,time:10e-6});}
        now=t;return {time:now,events,needsInputs:true};}
      return {nextEventTime:()=>now+1e-6,prepareWindow:t=>step(Math.min(t,now+1e-6)),
        prepareIdleWindow:step,idleUntil:()=>awake?now:10e-6};};)JS";
    PROGRAMMABLE_RUNTIME runtime;runtime.Configure({active,quiet},1);
    runtime.AdvanceTo(1e-6,{{"A","IN",0}});
    const auto wake=runtime.AdvanceTo(20e-6,{{"A","IN",0}},false,true);
    BOOST_CHECK_EQUAL(runtime.Time(),10e-6);
    BOOST_REQUIRE_EQUAL(wake.size(),1u);BOOST_CHECK_EQUAL(wake[0].device,"B");
    BOOST_CHECK_EQUAL(wake[0].time,10e-6);
    auto state=nlohmann::json::parse(runtime.Presentation().at("A"));
    BOOST_CHECK_EQUAL(state.at("held").get<unsigned>(),1u);
    const auto feedback=runtime.AdvanceTo(11e-6,{{"A","IN",3.3}},false,true);
    BOOST_REQUIRE_EQUAL(feedback.size(),1u);BOOST_CHECK_EQUAL(feedback[0].device,"A");
    BOOST_CHECK_EQUAL(feedback[0].time,10e-6);
    state=nlohmann::json::parse(runtime.Presentation().at("A"));
    BOOST_CHECK_EQUAL(state.at("held").get<unsigned>(),1u);
    auto other=active;other.id="C";
    runtime.Configure({active,quiet,other},1);
    const std::vector<PROGRAMMABLE_PIN_INPUT> inputs={{"A","IN",0},{"C","IN",0}};
    runtime.AdvanceTo(1e-6,inputs);runtime.AdvanceTo(20e-6,inputs,false,true);
    BOOST_CHECK_EQUAL(runtime.Time(),2e-6);
    state=nlohmann::json::parse(runtime.Presentation().at("A"));
    BOOST_CHECK_EQUAL(state.at("held").get<unsigned>(),0u);
}

BOOST_FIXTURE_TEST_CASE(ProgrammableStatelessCheckpointDoesNotSkipRetainedPeerWindows,PROGRAM_FILES)
{
    auto circuit=AvrCircuit(AvrSymbol(Firmware("peer-checkpoint",DigitalOutput(false))));
    auto& a=circuit.config.programmableDevices.front();
    a.device="checkpoint-peer";a.autonomousWindowSeconds=.001;
    a.source=R"JS(globalThis.createDevice=config=>{
        let now=0,shortened=false;
        function prepare(time){
            if(!shortened&&time>=.0001){
                shortened=true;time=.0001-(config.id==='U1'?5e-10:3e-16);
            }
            now=time;return {time,events:[],needsInputs:true};
        }
        return {nextEventTime:()=>Infinity,prepareWindow:prepare};
    };)JS";
    auto b=a;b.id="U2";b.bindings.clear();
    circuit.config.programmableDevices.push_back(b);
    circuit.config.synchronizeAdvances=true;
    // The old sampling tolerance stopped the cohort 0.5 ns before this pause,
    // retaining U2's private window. Resuming then reached that old window and
    // let the stateless solver jump past all subsequent firmware boundaries.
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);
    session.Configure(circuit.netlist,circuit.config);
    for(double target:{.0001,.0002,.0003})
    {
        session.AdvanceTo(target);
        BOOST_CHECK_EQUAL(session.Snapshot().latest.time,target);
    }
}

BOOST_FIXTURE_TEST_CASE(ProgrammableStatelessResumeDrainsRoundedBackendCatchupBeforeJumping,PROGRAM_FILES)
{
    auto circuit=AvrCircuit(AvrSymbol(Firmware("rounded-catchup",DigitalOutput(false))));
    auto& device=circuit.config.programmableDevices.front();
    device.device="rounded-catchup";device.autonomousWindowSeconds=.001;
    device.source=R"JS(globalThis.createDevice=()=>{
        let phase=0;
        return {nextEventTime:()=>Infinity,prepareWindow:time=>{
            if(phase++===0)time=.0001-3e-16;
            else if(phase===2)time=.0001;
            return {time,events:[],needsInputs:true};
        }};
    };)JS";
    circuit.config.synchronizeAdvances=true;
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);
    session.Configure(circuit.netlist,circuit.config);
    for(double target:{.0001,.0002,.0003})
    {
        session.AdvanceTo(target);
        BOOST_CHECK_EQUAL(session.Snapshot().latest.time,target);
    }
}

BOOST_FIXTURE_TEST_CASE( ProgrammablePipelinePreservesEventsAndRefreshesInputsAtBarriers, PROGRAM_FILES )
{
    for( const auto& firmware : { BlinkOutput(), TimerInterruptOutput(), PwmOutput(),
                                 InputToOutput(), AdcToOutput(), UartTransmit(), UartReceive(),
                                 ExternalInterruptOutput() } )
    {
        auto config = AvrConfig( Firmware( "pipeline", firmware ) );
        config.autonomousWindowSeconds = .001;
        PROGRAMMABLE_RUNTIME serial;
        PROGRAMMABLE_PIPELINE pipeline;
        serial.Configure( { config } ); pipeline.Configure( { config } );
        double time = 0;
        bool prefetched = false;
        while( time < .003 - 1e-12 )
        {
            const auto inputs = AvrInputs( "U1", time < .0015 ? 5 : 0 );
            const double target = std::min( .003, time + .001 );
            const auto expected = serial.AdvanceTo( target, inputs );
            const auto actual = pipeline.AdvanceTo( target, inputs, .003 );
            BOOST_REQUIRE_SMALL( serial.Time() - pipeline.Time(), 1e-14 );
            BOOST_REQUIRE_EQUAL( expected.size(), actual.size() );
            for( std::size_t i = 0; i < actual.size(); ++i )
            {
                BOOST_CHECK_EQUAL( expected[i].pin, actual[i].pin );
                BOOST_CHECK( expected[i].drive == actual[i].drive );
                BOOST_CHECK_SMALL( expected[i].time - actual[i].time, 1e-14 );
            }
            prefetched |= pipeline.HasPrefetch();
            time = pipeline.Time();
        }
        BOOST_CHECK( !pipeline.HasPrefetch() );
        if( firmware == BlinkOutput() ) BOOST_CHECK( prefetched );
        pipeline.Reset();
        BOOST_CHECK_EQUAL( pipeline.Time(), 0 );
        BOOST_CHECK( !pipeline.HasPrefetch() );
    }
}

BOOST_FIXTURE_TEST_CASE( ProgrammablePipelineResetDiscardsPendingWorkAndReconfigures, PROGRAM_FILES )
{
    auto config = AvrConfig( Firmware( "pipeline-reset", BlinkOutput() ) );
    config.autonomousWindowSeconds = .001;
    PROGRAMMABLE_PIPELINE pipeline;
    pipeline.Configure( { config } );
    pipeline.AdvanceTo( .001, AvrInputs(), .01 );
    BOOST_REQUIRE( pipeline.HasPrefetch() );
    pipeline.Reset();
    BOOST_CHECK_EQUAL( pipeline.Time(), 0 );
    BOOST_CHECK( !pipeline.HasPrefetch() );
    pipeline.AdvanceTo( .001, AvrInputs(), .01 );
    BOOST_REQUIRE( pipeline.HasPrefetch() );
    config.id = "U2";
    pipeline.Configure( { config } );
    BOOST_CHECK_EQUAL( pipeline.Time(), 0 );
    const auto events = pipeline.AdvanceTo( .001, AvrInputs( "U2" ) );
    BOOST_REQUIRE( !events.empty() );
    for( const auto& event : events ) BOOST_CHECK_EQUAL( event.device, "U2" );
}

BOOST_FIXTURE_TEST_CASE( ProgrammablePipelineYieldsForFreshInputsAfterAutonomousWork, PROGRAM_FILES )
{
    // About 1.2 ms of computation precedes the first GPIO observation. The
    // second window starts in the background with the old HIGH input, then
    // must stop before reading it and resume with the circuit's new LOW.
    std::vector<std::uint16_t> firmware = { Ldi( 17, 25 ), Ldi( 18, 255 ),
                                           0x952a, 0xf7f1, 0x951a, 0xf7d9 };
    const auto input = InputToOutput();
    firmware.insert( firmware.end(), input.begin(), input.end() );
    auto config = AvrConfig( Firmware( "pipeline-late-input", firmware ) );
    config.autonomousWindowSeconds = .001;
    PROGRAMMABLE_PIPELINE pipeline;
    pipeline.Configure( { config } );
    pipeline.AdvanceTo( .001, AvrInputs( "U1", 5 ), .003 );
    BOOST_REQUIRE( pipeline.HasPrefetch() );
    const auto pending = pipeline.AdvanceTo( .002, AvrInputs( "U1", 0 ), .003 );
    BOOST_REQUIRE_GT( pipeline.Time(), .001 );
    BOOST_REQUIRE_LT( pipeline.Time(), .002 );
    BOOST_CHECK( !pipeline.HasPrefetch() );
    bool sawLow = false, sawHigh = false;
    for( const auto& event : pending ) if( event.pin == "PB5" )
    {
        sawLow |= event.drive == PROGRAMMABLE_DRIVE::LOW;
        sawHigh |= event.drive == PROGRAMMABLE_DRIVE::HIGH;
    }
    for( int sample = 0; sample < 10; ++sample )
        for( const auto& event : pipeline.AdvanceTo( pipeline.Time() + .001,
                                                   AvrInputs( "U1", 0 ) ) )
            if( event.pin == "PB5" )
            {
                sawLow |= event.drive == PROGRAMMABLE_DRIVE::LOW;
                sawHigh |= event.drive == PROGRAMMABLE_DRIVE::HIGH;
            }
    BOOST_CHECK( sawLow );
    BOOST_CHECK( !sawHigh );
}

BOOST_AUTO_TEST_CASE( ProgrammableCoordinatorRetainsFutureEventsUntilPeersReachTheirBarriers )
{
    PROGRAMMABLE_DEVICE_CONFIG fast;
    fast.id = "FAST"; fast.device = "coordinator-audit"; fast.pins = { "IN", "OUT" };
    fast.autonomousWindowSeconds = .001;
    fast.source = R"JS(
        globalThis.createDevice = function(config) {
            let now=0, sent=false, read=false;
            function prepare(to,inputs) {
                const events=[];
                if(config.options.short) to=Math.min(to,now+50e-6);
                else {
                    if(now<.00075) to=Math.min(to,.00075);
                    if(!sent && to>=.0005) {
                        sent=true;events.push({pin:'OUT',drive:2,time:.0005});
                    }
                    if(now>=.00075 && !read) {
                        read=true;events.push({pin:'OUT',drive:inputs[0].voltage>2.5?2:1,time:now});
                    }
                }
                now=to;
                return {time:to,events,needsInputs:!!config.options.short||!read};
            }
            return {nextEventTime:()=>Infinity,prepareWindow:prepare,advanceTo:t=>prepare(t,[]).events};
        };
    )JS";
    auto slow = fast; slow.id = "SLOW"; slow.optionsJson = "{\"short\":true}";
    auto peer = fast; peer.id = "PEER";
    PROGRAMMABLE_RUNTIME runtime;
    runtime.Configure( { fast, slow, peer }, 4 );
    std::vector<PROGRAMMABLE_PIN_STATE> events;
    while( runtime.Time() < .001 - 1e-15 )
    {
        const double from = runtime.Time();
        const double voltage = from < .0007 - 1e-15 ? 5 : 0;
        const auto changes = runtime.AdvanceTo( .001, { { "FAST", "IN", voltage },
                                                       { "PEER", "IN", voltage } } );
        BOOST_REQUIRE_GT( runtime.Time(), from );
        for( const auto& event : changes )
        {
            BOOST_CHECK_LE( event.time, runtime.Time() );
            BOOST_CHECK_GE( event.time, from - 1e-15 );
            events.push_back( event );
        }
        const auto expected = runtime.Time() < .0005 - 1e-15 ? PROGRAMMABLE_DRIVE::HIGH_IMPEDANCE
                : from < .00075 - 1e-15 ? PROGRAMMABLE_DRIVE::HIGH : PROGRAMMABLE_DRIVE::LOW;
        BOOST_CHECK( PinDrive( runtime, "OUT", "FAST" ) == expected );
        BOOST_CHECK_GT( runtime.NextEventTime(), runtime.Time() );
    }
    BOOST_REQUIRE_EQUAL( events.size(), 4 );
    BOOST_CHECK_EQUAL( events[0].device, "FAST" );
    BOOST_CHECK_EQUAL( events[1].device, "PEER" );
    BOOST_CHECK_SMALL( events[0].time - .0005, 1e-15 );
    BOOST_CHECK_SMALL( events[2].time - .00075, 1e-15 );
    BOOST_CHECK( events[2].drive == PROGRAMMABLE_DRIVE::LOW );
    BOOST_CHECK_LT( runtime.Statistics().windows, 35 ); // Fast contexts were not rerun at every peer barrier.
    BOOST_CHECK_GT( runtime.Statistics().parallelBatches, 0 );
    runtime.Reset();
    BOOST_CHECK_EQUAL( runtime.Time(), 0 );
    BOOST_CHECK_EQUAL( runtime.Statistics().windows, 0 );
    BOOST_CHECK( PinDrive( runtime, "OUT", "FAST" ) == PROGRAMMABLE_DRIVE::HIGH_IMPEDANCE );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableParallelCoordinatorMatchesSerialForMixedAvrPeripherals, PROGRAM_FILES )
{
    std::vector<PROGRAMMABLE_DEVICE_CONFIG> devices;
    for( const auto& firmware : { BlinkOutput(), TimerInterruptOutput(), PwmOutput(),
                                 InputToOutput(), AdcToOutput(), UartTransmit(), UartReceive(),
                                 ExternalInterruptOutput() } )
    {
        auto device = AvrConfig( Firmware( "parallel-" + std::to_string( devices.size() ), firmware ) );
        device.id = "U" + std::to_string( devices.size()+1 );
        device.autonomousWindowSeconds = .001;
        devices.push_back( std::move( device ) );
    }
    PROGRAMMABLE_RUNTIME serial, parallel;
    serial.Configure( devices, 1 ); parallel.Configure( devices, 4 );
    while( serial.Time() < .002 - 1e-15 )
    {
        std::vector<PROGRAMMABLE_PIN_INPUT> inputs;
        for( const auto& device : devices )
        {
            auto pins = AvrInputs( device.id, serial.Time() < .001 ? 5 : 0 );
            inputs.insert( inputs.end(), pins.begin(), pins.end() );
        }
        const double target = std::min( .002, serial.Time() + .001 );
        const auto a = serial.AdvanceTo( target, inputs );
        const auto b = parallel.AdvanceTo( target, inputs );
        BOOST_REQUIRE_SMALL( serial.Time() - parallel.Time(), 1e-15 );
        BOOST_REQUIRE_EQUAL( a.size(), b.size() );
        for( std::size_t i = 0; i < a.size(); ++i )
        {
            BOOST_CHECK_EQUAL( a[i].device, b[i].device );
            BOOST_CHECK_EQUAL( a[i].pin, b[i].pin );
            BOOST_CHECK( a[i].drive == b[i].drive );
            BOOST_CHECK_SMALL( a[i].time - b[i].time, 1e-15 );
        }
        const auto states = parallel.States();
        for( const auto& state : states ) BOOST_CHECK_LE( state.time, parallel.Time() );
    }
    BOOST_CHECK_EQUAL( serial.Statistics().parallelBatches, 0 );
    BOOST_CHECK_GT( parallel.Statistics().parallelBatches, 0 );
    BOOST_CHECK_LE( parallel.Statistics().workerThreads, 3 );
}

BOOST_AUTO_TEST_CASE( ProgrammableParallelFailuresDrainWorkersAndRequireReset )
{
    PROGRAMMABLE_DEVICE_CONFIG device;
    device.id = "FAIL"; device.device = "parallel-error"; device.pins = { "OUT" };
    device.autonomousWindowSeconds = .001;
    device.source = R"JS(
        globalThis.createDevice = config=>({nextEventTime:()=>Infinity,
            prepareWindow:time=>{if(config.id==='FAIL')throw Error('expected parallel failure');
                return {time,events:[],needsInputs:false};},advanceTo:()=>[]});
    )JS";
    auto peer = device; peer.id = "OK";
    PROGRAMMABLE_RUNTIME runtime; runtime.Configure( { device, peer }, 2 );
    BOOST_CHECK_EXCEPTION( runtime.AdvanceTo( .001 ), std::runtime_error, []( const auto& error )
                          { return std::string( error.what() ).find( "expected parallel failure" ) != std::string::npos; } );
    BOOST_CHECK_THROW( runtime.AdvanceTo( .001 ), std::runtime_error );
    runtime.Configure( { peer }, 2 );
    BOOST_CHECK_NO_THROW( runtime.AdvanceTo( .001 ) );
    BOOST_CHECK_CLOSE( runtime.Time(), .001, 1e-8 );
}

BOOST_FIXTURE_TEST_CASE( ProgrammablePipelineHandlesMixedPrivateWindowsAndReset, PROGRAM_FILES )
{
    auto a = AvrConfig( Firmware( "parallel-prefetch", BlinkOutput() ) );
    a.autonomousWindowSeconds = .001;
    auto b = a; b.id = "U2";
    PROGRAMMABLE_RUNTIME serial;
    PROGRAMMABLE_PIPELINE pipeline;
    serial.Configure( { a, b }, 1 ); pipeline.Configure( { a, b } );
    auto inputs = AvrInputs(); const auto second = AvrInputs( "U2" );
    inputs.insert( inputs.end(), second.begin(), second.end() );
    bool prefetched = false;
    while( serial.Time() < .003 - 1e-15 )
    {
        const auto target = std::min( .003, serial.Time() + .001 );
        const auto expected = serial.AdvanceTo( target, inputs );
        const auto actual = pipeline.AdvanceTo( target, inputs, .003 );
        BOOST_REQUIRE_SMALL( serial.Time() - pipeline.Time(), 1e-15 );
        BOOST_REQUIRE_EQUAL( expected.size(), actual.size() );
        for( std::size_t i = 0; i < actual.size(); ++i )
        {
            BOOST_CHECK_EQUAL( expected[i].device, actual[i].device );
            BOOST_CHECK_EQUAL( expected[i].pin, actual[i].pin );
            BOOST_CHECK( expected[i].drive == actual[i].drive );
            BOOST_CHECK_SMALL( expected[i].time - actual[i].time, 1e-15 );
        }
        prefetched |= pipeline.HasPrefetch();
    }
    BOOST_CHECK( prefetched );
    BOOST_CHECK( !pipeline.HasPrefetch() );
    pipeline.Reset();
    BOOST_CHECK_EQUAL( pipeline.Time(), 0 );
    pipeline.AdvanceTo( .001, inputs, .01 );
    BOOST_CHECK( pipeline.HasPrefetch() );
    pipeline.Reset();
    BOOST_CHECK( !pipeline.HasPrefetch() );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableCoordinatorKeepsNonCooperativeFamiliesOnTheirInputQuantum, PROGRAM_FILES )
{
    auto avr = AvrConfig( Firmware( "mixed-family-avr", BlinkOutput() ) );
    avr.autonomousWindowSeconds = .001;
    auto pic = PicConfig( Firmware( "mixed-family-pic", PicInputToOutput() ) );
    pic.id = "U2"; pic.autonomousWindowSeconds = .001;
    PROGRAMMABLE_RUNTIME runtime; runtime.Configure( { avr, pic } );
    while( runtime.Time() < .0001 - 1e-15 )
    {
        auto inputs = AvrInputs();
        auto pins = PicInputs( runtime.Time() < 50e-6 ? 5 : 0 );
        for( auto& pin : pins ) pin.device = "U2";
        inputs.insert( inputs.end(), pins.begin(), pins.end() );
        const auto from = runtime.Time();
        runtime.AdvanceTo( .0001, inputs );
        BOOST_REQUIRE_GT( runtime.Time(), from );
        BOOST_REQUIRE_LE( runtime.Time() - from, pic.quantumSeconds + 1e-15 );
        if( runtime.Time() > 20e-6 && runtime.Time() < 45e-6 )
            BOOST_CHECK( PinDrive( runtime, "RB0", "U2" ) == PROGRAMMABLE_DRIVE::HIGH );
        if( runtime.Time() > 70e-6 )
            BOOST_CHECK( PinDrive( runtime, "RB0", "U2" ) == PROGRAMMABLE_DRIVE::LOW );
    }
    BOOST_CHECK_LT( runtime.Statistics().windows, 110 );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableAcceleratedTimersKeepUpstreamGpioEventTimes, PROGRAM_FILES )
{
    auto phase=PwmOutput(); phase[2]=Ldi(16,0x81);
    const auto timerSource=Text(fs::path(CIRCUITALIVE_TEST_AVR_RUNTIME).parent_path().parent_path().parent_path()
        / "thirdparty/avr8js/cjs/peripherals/timer.js");
    for(const auto& firmware : {BlinkOutput(),PwmOutput(),phase,TimerInterruptOutput(),
                               TimerFlagPollingOutput(),AdcToOutput()})
    {
        auto config=AvrConfig(Firmware("timer-reference",firmware));
        auto reference=config;
        const std::string native="typeof global.__circuitaliveAvrRun==='function'";
        reference.source.replace(reference.source.find(native),native.size(),"false");
        const std::string start="modules['peripherals/timer']=function(require,module,exports){\n";
        const auto first=reference.source.find(start)+start.size();
        const auto last=reference.source.find("\n};\nmodules[",first);
        reference.source.replace(first,last-first,timerSource);
        PROGRAMMABLE_RUNTIME expected,actual;expected.Configure({reference});actual.Configure({config});
        for(int step=1;step<=100;step++)
        {
            const auto inputs=AvrInputs("U1",step>50?1:4);
            const auto a=expected.AdvanceTo(step*100e-6,inputs);
            const auto b=actual.AdvanceTo(step*100e-6,inputs);
            BOOST_REQUIRE_EQUAL(a.size(),b.size());
            for(std::size_t i=0;i<a.size();i++) {
                BOOST_CHECK_EQUAL(a[i].pin,b[i].pin);
                BOOST_CHECK(a[i].drive==b[i].drive);
                BOOST_CHECK_SMALL(a[i].time-b[i].time,1e-12);
            }
        }
    }
}

BOOST_FIXTURE_TEST_CASE( ProgrammableTimerFlagPollingPreservesReadHooksAndCycleTimes, PROGRAM_FILES )
{
    for( const bool hooked : { false, true } )
    {
        auto config = AvrConfig( Firmware( "poll-overflow", TimerFlagPollingOutput() ) );
        if( hooked )
        {
            const std::string marker = "timer0=new AVR.AVRTimer(cpu,cf(AVR.timer0Config));";
            const auto at = config.source.find( marker ); BOOST_REQUIRE( at != std::string::npos );
            config.source.insert( at + marker.size(), "cpu.readHooks[0x35]=()=>0;" );
        }
        auto reference = config;
        const std::string native = "typeof global.__circuitaliveAvrRun==='function'";
        reference.source.replace( reference.source.find( native ), native.size(), "false" );
        PROGRAMMABLE_RUNTIME expected, actual; expected.Configure( {reference} ); actual.Configure( {config} );
        std::size_t highs = 0;
        for( int step = 1; step <= 100; ++step )
        {
            const auto a = expected.AdvanceTo( step * 10e-6, AvrInputs() );
            const auto b = actual.AdvanceTo( step * 10e-6, AvrInputs() );
            BOOST_REQUIRE_EQUAL( a.size(), b.size() );
            for( std::size_t i = 0; i < a.size(); ++i )
            {
                BOOST_CHECK_EQUAL( a[i].pin, b[i].pin );
                BOOST_CHECK( a[i].drive == b[i].drive );
                BOOST_CHECK_SMALL( a[i].time - b[i].time, 1e-12 );
                highs += b[i].pin == "PB5" && b[i].drive == PROGRAMMABLE_DRIVE::HIGH;
            }
        }
        if( hooked ) BOOST_CHECK_EQUAL( highs, 0 );
        else BOOST_CHECK_GT( highs, 10 );
    }
}
BOOST_FIXTURE_TEST_CASE(ProgrammableBatchedGpioKeepsPortHooksAndTimerConfigurationTimes,PROGRAM_FILES)
{
    std::vector<std::uint16_t> program={Ldi(16,0x38),Out(4,16),Ldi(16,0xfc),Out(10,16),
        Ldi(16,3),Out(0x24,16),Out(0x25,16),Ldi(16,1),Sts(16),0x80,Ldi(16,3),Sts(16),0x81};
    const auto loop=program.size();
    const std::vector<std::uint16_t> body={Ldi(16,1),Sts(16),0x80,Ldi(16,3),Out(0x24,16),
        Ldi(16,0x54),Out(11,16),0x9a2b,0,0,0x982b, // E on PB3, data on PORTD.
        0x9120,0x100,Out(5,18),Ldi(16,0xa8),Out(11,16),0x9a2b,0,0,0x982b};
    program.insert(program.end(),body.begin(),body.end());program.push_back(Rjmp(int(loop)-int(program.size())-1));
    for(bool customHook:{false,true})
    {
        auto config=AvrConfig(Firmware("batched-gpio",program));config.autonomousWindowSeconds=.001;
        config.pins.insert(config.pins.end(),{"PB3","PB0","PD3","PD4","PD5"});
        auto options=nlohmann::json::parse(config.optionsJson);options["unconnectedPins"]={"PB0"};config.optionsJson=options.dump();
        if(customHook)
        {
            const std::string marker="clocksChanged();++clockRevision;";const auto at=config.source.find(marker);BOOST_REQUIRE(at!=std::string::npos);
            config.source.insert(at+marker.size(),"const extraHook=cpu.writeHooks[0x2b];cpu.writeHooks[0x2b]=(...args)=>{cpu.data[0x100]++;return extraHook(...args);};");
        }
        auto reference=config;const std::string marker="typeof global.__circuitaliveAvrRun==='function'";
        reference.source.replace(reference.source.find(marker),marker.size(),"false");
        PROGRAMMABLE_RUNTIME expected,actual;expected.Configure({reference});actual.Configure({config});
        for(unsigned frame=1;frame<=8;++frame)
        {
            const auto target=frame*20e-6;
            std::vector<PROGRAMMABLE_PIN_STATE> a,b;
            while(expected.Time()<target){const auto events=expected.AdvanceTo(target,AvrInputs());a.insert(a.end(),events.begin(),events.end());}
            while(actual.Time()<target){const auto events=actual.AdvanceTo(target,AvrInputs());b.insert(b.end(),events.begin(),events.end());}
            BOOST_REQUIRE_EQUAL(a.size(),b.size());
            for(std::size_t i=0;i<a.size();++i){BOOST_CHECK_EQUAL(a[i].pin,b[i].pin);BOOST_CHECK(a[i].drive==b[i].drive);BOOST_CHECK_SMALL(a[i].time-b[i].time,1e-12);}
        }
    }
}
BOOST_FIXTURE_TEST_CASE(ProgrammableInternalTimersOnlySampleChangingCapturePads,PROGRAM_FILES)
{
    auto program=std::vector<std::uint16_t>{Ldi(16,1),Sts(16),0x80,Ldi(16,3),Sts(16),0x81,0xcfff};
    for(bool wired:{false,true})
    {
        auto symbol=AvrSymbol(Firmware("internal-timer",program));
        symbol.pins["14"]=wired?"capture":"";
        std::vector<CIRCUIT_COMPONENT> parts{Supply("VCC","vcc","5"),Supply("VRESET","reset","5"),symbol};
        if(wired)parts.push_back({"Rcapture","Device:R","10k",{{"1","capture"},{"2","0"}}});
        auto circuit=BuildCircuitSnapshot(parts);const auto& config=circuit.config.programmableDevices[0];
        const auto options=nlohmann::json::parse(config.optionsJson);
        BOOST_CHECK_EQUAL(std::count(options.at("unconnectedPins").begin(),options.at("unconnectedPins").end(),"PB0"),wired?0:1);
        PROGRAMMABLE_RUNTIME runtime;runtime.Configure({config});auto inputs=AvrInputs();inputs.push_back({"U1","PB0",0});
        while(runtime.Time()<.001)runtime.AdvanceTo(.001,inputs);
        if(wired)BOOST_CHECK_GT(runtime.Statistics().windows,900);
        else BOOST_CHECK_LT(runtime.Statistics().windows,20);
    }
}

BOOST_FIXTURE_TEST_CASE( ProgrammableAvrBlinkEventsKeepFirmwareCycleTimestamps, PROGRAM_FILES )
{
    PROGRAMMABLE_RUNTIME runtime;
    runtime.Configure( { AvrConfig( Firmware( "blink", BlinkOutput() ) ) } );
    const auto events = runtime.AdvanceTo( .001, AvrInputs() );
    std::vector<PROGRAMMABLE_PIN_STATE> edges;
    for( const auto& event : events )
        if( event.pin == "PB5" && ( event.drive == PROGRAMMABLE_DRIVE::HIGH
                                    || event.drive == PROGRAMMABLE_DRIVE::LOW ) )
            edges.push_back( event );
    BOOST_REQUIRE_GE( edges.size(), 5 );
    for( std::size_t i = 1; i < edges.size(); ++i )
    {
        BOOST_CHECK( edges[i].drive != edges[i-1].drive );
        const auto interval = edges[i].time - edges[i-1].time;
        // Ignore the initial LOW-to-HIGH direction/PORT setup transition.
        if( interval > 1e-6 )
        {
            BOOST_CHECK_GT( interval, 190e-6 );
            BOOST_CHECK_LT( interval, 195e-6 );
        }
    }
}

BOOST_FIXTURE_TEST_CASE( ProgrammableFirmwareTimingScalesWithTheConfiguredHardwareClock, PROGRAM_FILES )
{
    const auto firmware = Firmware( "timer-clock", TimerInterruptOutput() );
    for( double clock : { 8e6, 16e6, 20e6 } )
    {
        auto config = AvrConfig( firmware );
        config.clockHz = clock;
        PROGRAMMABLE_RUNTIME runtime;
        runtime.Configure( { config } );
        std::vector<PROGRAMMABLE_PIN_STATE> edges;
        for( const auto& event : runtime.AdvanceTo( .005, AvrInputs() ) )
            if( event.pin == "PB5" && event.time > 1e-5 ) edges.push_back( event );
        BOOST_REQUIRE_GE( edges.size(), 2 );
        for( std::size_t i = 1; i < edges.size(); ++i )
        {
            BOOST_CHECK( edges[i].drive != edges[i-1].drive );
            BOOST_CHECK_CLOSE( edges[i].time - edges[i-1].time, 256 * 64 / clock, .02 );
        }
    }
}

BOOST_AUTO_TEST_CASE( ProgrammableMeasurementDefaultsFollowTheDeclaredSupplyAndKeepExplicitPorts )
{
    const MODEL_REPOSITORY repository;
    std::size_t tested = 0;
    for( const auto& model : repository.List() )
    {
        if( !model.runtime ) continue;
        ++tested;
        auto json = nlohmann::json::parse( Text( model.file ) );
        json.erase( "measurement_ports" );
        const auto defaults = MODEL_REPOSITORY::LoadText( json.dump() );
        BOOST_CHECK_EQUAL( defaults.measurePositive, model.runtime->vcc );
        BOOST_CHECK_EQUAL( defaults.measureNegative, model.runtime->ground );
        const auto& first = model.pins.front().id;
        const auto& second = model.pins[1].id;
        json["measurement_ports"] = { { "positive", first }, { "negative", second } };
        const auto explicitPorts = MODEL_REPOSITORY::LoadText( json.dump() );
        BOOST_CHECK_EQUAL( explicitPorts.measurePositive, first );
        BOOST_CHECK_EQUAL( explicitPorts.measureNegative, second );
    }
    BOOST_CHECK_GE( tested, 17 );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableSupplyMeasurementUsesVccAndGroundWithoutAnExplicitPair, PROGRAM_FILES )
{
    auto u = AvrSymbol( Firmware( "supply-measurement", DigitalOutput( true ) ) );
    u.measurements.voltage = true;
    auto circuit = BuildCircuitSnapshot( { Supply( "VCC", "vcc", "5" ),
                                           Supply( "VRESET", "reset", "5" ), u } );
    circuit.config.step = circuit.config.maxStep = 1e-6;
    circuit.config.horizon = .001;
    BOOST_REQUIRE_EQUAL( circuit.measurements.size(), 1 );
    const auto& measurement = circuit.measurements.front();
    BOOST_CHECK_EQUAL( circuit.config.signals.at( measurement.positive ),
                       "v(" + circuit.pinNodes[2].at( "7" ) + ")" );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config );
    session.AdvanceTo( 20e-6 );
    BOOST_CHECK_CLOSE( MeasurementValue( measurement, session.Snapshot().latest ), 5, .001 );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableAvrInputPullupResetAndPowerDoNotForceInputPinsLow, PROGRAM_FILES )
{
    PROGRAMMABLE_RUNTIME runtime;
    runtime.Configure( { AvrConfig( Firmware( "input", InputToOutput() ) ) } );
    auto inputs = AvrInputs();
    runtime.AdvanceTo( 10e-6, inputs );
    BOOST_CHECK( PinDrive( runtime, "PD2" ) == PROGRAMMABLE_DRIVE::PULL_UP );
    BOOST_CHECK( PinDrive( runtime, "PB5" ) == PROGRAMMABLE_DRIVE::HIGH );
    inputs = AvrInputs( "U1", 0 );
    runtime.AdvanceTo( 20e-6, inputs );
    BOOST_CHECK( PinDrive( runtime, "PB5" ) == PROGRAMMABLE_DRIVE::LOW );
    for( auto& input : inputs ) if( input.pin == "RESET" ) input.voltage = 0;
    runtime.AdvanceTo( 30e-6, inputs );
    BOOST_CHECK( PinDrive( runtime, "PB5" ) == PROGRAMMABLE_DRIVE::HIGH_IMPEDANCE );
    runtime.AdvanceTo( 40e-6, AvrInputs() );
    BOOST_CHECK( PinDrive( runtime, "PB5" ) == PROGRAMMABLE_DRIVE::HIGH );
    inputs = AvrInputs();
    for( auto& input : inputs ) if( input.pin == "VCC" ) input.voltage = 0;
    runtime.AdvanceTo( 50e-6, inputs );
    BOOST_CHECK( PinDrive( runtime, "PB5" ) == PROGRAMMABLE_DRIVE::HIGH_IMPEDANCE );
    runtime.Reset();
    BOOST_CHECK_SMALL( runtime.Time(), 1e-20 );
    runtime.AdvanceTo( 10e-6, AvrInputs() );
    BOOST_CHECK( PinDrive( runtime, "PB5" ) == PROGRAMMABLE_DRIVE::HIGH );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableAvrTimerPwmAndAdcFollowRegisterFirmware, PROGRAM_FILES )
{
    PROGRAMMABLE_RUNTIME runtime;
    runtime.Configure( { AvrConfig( Firmware( "pwm", PwmOutput() ) ) } );
    const auto events = runtime.AdvanceTo( .004, AvrInputs() );
    std::vector<PROGRAMMABLE_PIN_STATE> edges;
    for( const auto& event : events )
        if( event.pin == "PD6" && event.time > .001
            && ( event.drive == PROGRAMMABLE_DRIVE::HIGH || event.drive == PROGRAMMABLE_DRIVE::LOW ) )
            edges.push_back( event );
    BOOST_REQUIRE_GE( edges.size(), 4 );
    for( std::size_t i = 1; i < edges.size(); ++i )
    {
        BOOST_CHECK( edges[i].drive != edges[i-1].drive );
        BOOST_CHECK_CLOSE( edges[i].time - edges[i-1].time, .000512, 2 );
    }
    runtime.Configure( { AvrConfig( Firmware( "adc", AdcToOutput() ) ) } );
    runtime.AdvanceTo( .0005, AvrInputs( "U1", 1 ) );
    BOOST_CHECK( PinDrive( runtime, "PB5" ) == PROGRAMMABLE_DRIVE::LOW );
    runtime.AdvanceTo( .001, AvrInputs( "U1", 4 ) );
    BOOST_CHECK( PinDrive( runtime, "PB5" ) == PROGRAMMABLE_DRIVE::HIGH );
}

BOOST_AUTO_TEST_CASE( ProgrammableContractAcceptsNonAvrJavascriptModulesWithoutApplicationRebuild )
{
    // This is a synthetic backend contract test, not an emulated PIC/ARM/FPGA.
    PROGRAMMABLE_DEVICE_CONFIG a;
    a.id = "LOGIC1"; a.device = "synthetic-contract-test"; a.clockHz = 3000000;
    a.firmware = { 1 }; a.pins = { "IO0" }; a.optionsJson = "{\"delay\":0.000004}";
    a.quantumSeconds = 10e-6;
    a.source = R"JS(
        globalThis.createDevice = function(config) {
            let sent = false;
            return {
                reset: function() { sent = false; },
                nextEventTime: function() { return sent ? 1e30 : config.options.delay; },
                advanceTo: function(time, inputs) {
                    if (sent || time < config.options.delay) return [];
                    sent = true;
                    return [{pin:"IO0", drive:config.firmware[0] ? 2 : 1,
                             time:config.options.delay}];
                }
            };
        };
    )JS";
    auto b = a; b.id = "LOGIC2"; b.firmware = { 0 };
    PROGRAMMABLE_RUNTIME runtime;
    runtime.Configure( { a, b } );
    BOOST_CHECK_CLOSE( runtime.NextEventTime(), 4e-6, 1e-8 );
    runtime.AdvanceTo( 2e-6 );
    BOOST_CHECK( PinDrive( runtime, "IO0", "LOGIC1" ) == PROGRAMMABLE_DRIVE::HIGH_IMPEDANCE );
    auto events = runtime.AdvanceTo( 6e-6 );
    BOOST_REQUIRE_EQUAL( events.size(), 2 );
    for( const auto& event : events ) BOOST_CHECK_CLOSE( event.time, 4e-6, 1e-8 );
    BOOST_CHECK( PinDrive( runtime, "IO0", "LOGIC1" ) == PROGRAMMABLE_DRIVE::HIGH );
    BOOST_CHECK( PinDrive( runtime, "IO0", "LOGIC2" ) == PROGRAMMABLE_DRIVE::LOW );
    runtime.Reset();
    BOOST_CHECK_SMALL( runtime.Time(), 1e-20 );
    BOOST_CHECK_CLOSE( runtime.NextEventTime(), 4e-6, 1e-8 );
}

BOOST_AUTO_TEST_CASE( ProgrammableScriptErrorsAndInvalidEventsAreReported )
{
    PROGRAMMABLE_DEVICE_CONFIG config;
    config.id = "Faulty"; config.device = "synthetic-contract-test"; config.pins = { "IO0" };
    config.source = "globalThis.createDevice = function() { throw new Error('load failed'); };";
    PROGRAMMABLE_RUNTIME runtime;
    BOOST_CHECK_THROW( runtime.Configure( { config } ), std::runtime_error );
    config.source = R"JS(
        globalThis.createDevice = function() {
            return {reset:function(){}, nextEventTime:function(){return 1e-6;},
                    advanceTo:function(t){throw new Error("execution failed");}};
        };
    )JS";
    runtime.Configure( { config } );
    BOOST_CHECK_THROW( runtime.AdvanceTo( 2e-6 ), std::runtime_error );
    config.source = R"JS(
        globalThis.createDevice = function() {
            return {reset:function(){}, nextEventTime:function(){return 1e-6;},
                    advanceTo:function(t){return [{pin:"UNKNOWN",drive:2,time:t}];}};
        };
    )JS";
    runtime.Configure( { config } );
    BOOST_CHECK_THROW( runtime.AdvanceTo( 2e-6 ), std::runtime_error );
    config.engine = "unavailable-backend";
    BOOST_CHECK_THROW( runtime.Configure( { config } ), std::runtime_error );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableModelRequiresValidFirmwareWithinItsDeclaredFlash, PROGRAM_FILES )
{
    auto u = AvrSymbol( {} );
    BOOST_CHECK_THROW( AvrCircuit( u ), std::runtime_error );
    u.resources["firmware"] = { ( directory / "missing.hex" ).string(), "auto", 0 };
    BOOST_CHECK_THROW( AvrCircuit( u ), std::runtime_error );
    auto valid = Firmware( "valid", DigitalOutput( true ) );
    std::string corrupted = Text( valid );
    corrupted[corrupted.find( '\n' ) - 1] = corrupted[corrupted.find( '\n' ) - 1] == '0' ? '1' : '0';
    std::ofstream( directory / "bad.hex" ) << corrupted;
    u.resources["firmware"] = { PathUtf8( directory / "bad.hex" ), "auto", 0 };
    BOOST_CHECK_THROW( AvrCircuit( u ), std::runtime_error );
    std::vector<char> oversized( 32769, 0 );
    std::ofstream( directory / "large.bin", std::ios::binary ).write( oversized.data(), oversized.size() );
    u.resources["firmware"] = { PathUtf8( directory / "large.bin" ), "auto", 0 };
    BOOST_CHECK_THROW( AvrCircuit( u ), std::runtime_error );
    u.resources["firmware"] = { PathUtf8( valid ), "auto", 32768 };
    BOOST_CHECK_THROW( AvrCircuit( u ), std::runtime_error );
    // Freeze file contents before starting: removing the source image is harmless.
    u.resources["firmware"] = { "valid.hex", "auto", 0 }; u.projectDirectory = PathUtf8( directory );
    auto circuit = AvrCircuit( u );
    BOOST_REQUIRE_EQUAL( circuit.config.programmableDevices.size(), 1 );
    BOOST_REQUIRE_EQUAL( circuit.config.programmableDevices[0].firmware.size(), 32768 );
    BOOST_CHECK_EQUAL( circuit.config.programmableDevices[0].firmware[0], 0 );
    BOOST_CHECK_EQUAL( circuit.config.programmableDevices[0].firmware[1], 0xe2 );
    fs::remove( valid );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config ); session.AdvanceTo( 20e-6 );
    BOOST_CHECK_GT( session.Snapshot().latest.values[0], 4.8 );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableWorkerReadsDigitalInputsAndKeepsTwoSymbolsIndependent, PROGRAM_FILES )
{
    const auto image = Firmware( "mirror", InputToOutput() );
    auto first = AvrSymbol( image );
    auto second = first; second.reference = "U2";
    second.resources["firmware"] = { PathUtf8( Firmware( "low", DigitalOutput( false ), false ) ), "bin", 0 };
    second.pins["19"] = "out2";
    std::vector<CIRCUIT_COMPONENT> parts = { Supply( "VCC", "vcc", "5" ),
        Supply( "VRESET", "reset", "5" ), Supply( "VIN", "input", "5" ),
        Supply( "VADC", "analog", "1" ), first, second,
        { "Rload", "Device:R", "10k", { { "1", "out" }, { "2", "0" } } },
        { "Rload2", "Device:R", "10k", { { "1", "out2" }, { "2", "0" } } } };
    auto circuit = BuildCircuitSnapshot( parts );
    SelectSignals( circuit, { "v(" + circuit.pinNodes[4].at( "19" ) + ")",
                               "v(" + circuit.pinNodes[5].at( "19" ) + ")" } );
    circuit.config.step = circuit.config.maxStep = 1e-6;
    circuit.config.horizon = .001;
    BOOST_REQUIRE_EQUAL( circuit.config.programmableDevices.size(), 2 );
    BOOST_CHECK_NE( circuit.config.programmableDevices[0].id, circuit.config.programmableDevices[1].id );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config ); session.AdvanceTo( 20e-6 );
    BOOST_CHECK_GT( session.Snapshot().latest.values[0], 4.8 );
    BOOST_CHECK_LT( session.Snapshot().latest.values[1], .1 );
    session.SetSourceValue( "Vca3", 0 ); session.AdvanceTo( 40e-6 );
    BOOST_CHECK_LT( session.Snapshot().latest.values[0], .1 );
    BOOST_CHECK_LT( session.Snapshot().latest.values[1], .1 );
    session.SetSourceValue( "Vca3", 5 ); session.AdvanceTo( 60e-6 );
    BOOST_CHECK_GT( session.Snapshot().latest.values[0], 4.8 );
    BOOST_CHECK_LT( session.Snapshot().latest.values[1], .1 );
    session.SetSourceValue( "Vca2", 0 ); session.AdvanceTo( 80e-6 );
    BOOST_CHECK_LT( session.Snapshot().latest.values[0], .1 );
    session.SetSourceValue( "Vca2", 5 ); session.AdvanceTo( 100e-6 );
    BOOST_CHECK_GT( session.Snapshot().latest.values[0], 4.8 );
    session.Stop(); session.AdvanceTo( 20e-6 );
    BOOST_CHECK_GT( session.Snapshot().latest.values[0], 4.8 );
    BOOST_CHECK_LT( session.Snapshot().latest.values[1], .1 );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableAnalogPartitionsKeepFirmwareAndInputBarriers, PROGRAM_FILES )
{
    auto tx = AvrSymbol( Firmware( "partition-blink", BlinkOutput() ) );
    auto rx = AvrSymbol( Firmware( "partition-input", InputToOutput() ), "U2" );
    tx.pins["4"] = tx.pins["23"] = tx.pins["12"] = "";
    rx.pins["12"] = "";
    // Only constant supply/reset/input rails are shared. GPIO signals remain independent.
    rx.pins["19"] = "out2";
    auto circuit = BuildCircuitSnapshot( { Supply( "VCC", "vcc", "5" ),
        Supply( "VRESET", "reset", "5" ), Supply( "VIN", "input", "5" ),
        Supply( "VADC", "analog", "1" ), tx, rx,
        { "RL1", "Device:R", "10k", { { "1", "out" }, { "2", "0" } } },
        { "RL2", "Device:R", "10k", { { "1", "out2" }, { "2", "0" } } } } );
    circuit.config.step = circuit.config.maxStep = 1e-6;
    circuit.config.horizon = .01;
    SelectSignals( circuit, { "v(" + circuit.pinNodes[4].at( "19" ) + ")",
                             "v(" + circuit.pinNodes[5].at( "19" ) + ")" } );
    ANALOG_SIM_SESSION parallel( CIRCUITALIVE_TEST_WORKER ), serial( CIRCUITALIVE_TEST_WORKER );
    parallel.Configure( circuit.netlist, circuit.config, true, 2 );
    serial.Configure( circuit.netlist, circuit.config, false );
    BOOST_REQUIRE_EQUAL( parallel.PartitionCount(), 2 );
    for( double time : { .0001, .0003, .0005, .0007, .001 } )
    {
        parallel.AdvanceTo( time ); serial.AdvanceTo( time );
        const auto a = parallel.Snapshot( true ), b = serial.Snapshot( true );
        BOOST_CHECK_SMALL( a.latest.time - b.latest.time, 2e-11 );
        for( std::size_t n = 0; n < a.latest.values.size(); ++n )
            BOOST_CHECK_SMALL( a.latest.values[n] - b.latest.values[n], 1e-5 );
        if( time == .0003 ) { parallel.SetSourceValue( "Vca3", 0 ); serial.SetSourceValue( "Vca3", 0 ); }
        if( time == .0007 ) { parallel.SetSourceValue( "Vca3", 5 ); serial.SetSourceValue( "Vca3", 5 ); }
    }
    // A real GPIO link makes the two components one physical domain again.
    auto linked = circuit.netlist;
    linked.insert( linked.find( ".end" ), "Rlink " + circuit.pinNodes[4].at( "19" ) + " "
            + circuit.pinNodes[5].at( "19" ) + " .01\n" );
    BOOST_CHECK_EQUAL( BuildAnalogPartitions( linked, circuit.config, 2 ).size(), 1 );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableCoordinatedUartAndInterruptsUseElectricalPeerEvents, PROGRAM_FILES )
{
    for( const bool uart : { false, true } ) BOOST_TEST_CONTEXT( "UART=" << uart )
    {
        auto transmitter = AvrSymbol( Firmware( "coupled-tx", uart ? UartTransmit() : BlinkOutput() ) );
        auto receiver = AvrSymbol( Firmware( "coupled-rx", uart ? UartReceive() : ExternalInterruptOutput() ), "U2" );
        transmitter.pins[uart ? "3" : "19"] = "link";
        transmitter.pins["19"] = uart ? "unused_output" : "link";
        receiver.pins[uart ? "2" : "4"] = "link";
        receiver.pins["19"] = "received";
        auto circuit = BuildCircuitSnapshot( { Supply( "VCC", "vcc", "5" ),
            Supply( "VRESET", "reset", "5" ), transmitter, receiver,
            { "RL", "Device:R", "100k", { { "1", "link" }, { "2", "0" } } },
            { "RO", "Device:R", "10k", { { "1", "received" }, { "2", "0" } } } } );
        SelectSignals( circuit, { "v(" + circuit.pinNodes[3].at( "19" ) + ")" } );
        circuit.config.horizon = .004;
        for( const auto& device : circuit.config.programmableDevices )
            BOOST_CHECK_GT( device.autonomousWindowSeconds, 0 );
        INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
        session.Configure( circuit.netlist, circuit.config );
        session.AdvanceTo( uart ? .0008 : .0001 );
        if( uart ) BOOST_CHECK_LT( session.Snapshot().latest.values[0], .1 );
        session.AdvanceTo( .0014 );
        BOOST_CHECK_GT( session.Snapshot().latest.values[0], 4.8 );
        session.SetSourceValue( "Vca2", 0 );
        session.AdvanceTo( .0015 );
        BOOST_CHECK_LT( session.Snapshot().latest.values[0], .1 );
        session.SetSourceValue( "Vca2", 5 );
        session.AdvanceTo( .0029 );
        BOOST_CHECK_GT( session.Snapshot().latest.values[0], 4.8 );
    }
}

BOOST_FIXTURE_TEST_CASE( ProgrammableAvrResetPullupKeepsBlinkingAndRespondsToGround, PROGRAM_FILES )
{
    auto avr = AvrSymbol( Firmware( "reset-pullup-blink", BlinkOutput() ) );
    auto circuit = BuildCircuitSnapshot( { Supply( "VCC", "vcc", "5" ),
        Supply( "VRESET", "reset_source", "5" ), avr,
        { "RRESET", "Device:R", "1k", { { "1", "reset_source" }, { "2", "reset" } } },
        { "RLOAD", "Device:R", "300", { { "1", "out" }, { "2", "0" } } } } );
    SelectSignals( circuit, { "v(" + circuit.pinNodes[2].at( "19" ) + ")",
                             "v(" + circuit.pinNodes[2].at( "1" ) + ")" } );
    BOOST_REQUIRE_EQUAL( circuit.config.programmableDevices.size(), 1 );
    BOOST_CHECK_GT( circuit.config.programmableDevices[0].autonomousWindowSeconds, 0 );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config );
    for( double time : { .0001, .0003, .0005, .0007 } )
    {
        session.AdvanceTo( time );
        const auto sample = session.Snapshot();
        BOOST_CHECK_GT( sample.latest.values[1], 4.9 );
        if( time == .0001 || time == .0005 ) BOOST_CHECK_GT( sample.latest.values[0], 4.5 );
        else BOOST_CHECK_LT( sample.latest.values[0], .1 );
    }
    session.SetSourceValue( "Vca2", 0 );
    session.AdvanceTo( .0008 );
    BOOST_CHECK_LT( session.Snapshot().latest.values[1], .3 );
    BOOST_CHECK_LT( session.Snapshot().latest.values[0], .1 );
    session.SetSourceValue( "Vca2", 5 );
    session.AdvanceTo( .0009 );
    BOOST_CHECK_GT( session.Snapshot().latest.values[0], 4.5 );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableResetLookaheadRejectsCapacitorsAndGpioDrivers, PROGRAM_FILES )
{
    const auto avr = AvrSymbol( Firmware( "reset-network", BlinkOutput() ) );
    std::vector<CIRCUIT_COMPONENT> components{ Supply( "VCC", "vcc", "5" ), avr,
        { "RRESET", "Device:R", "1k", { { "1", "vcc" }, { "2", "reset" } } } };
    const auto fixed = BuildCircuitSnapshot( components );
    BOOST_CHECK_GT( fixed.config.programmableDevices[0].autonomousWindowSeconds, 0 );
    components.push_back( { "CRESET", "Device:C", "100n", { { "1", "reset" }, { "2", "0" } } } );
    const auto rc = BuildCircuitSnapshot( components );
    BOOST_CHECK_EQUAL( rc.config.programmableDevices[0].autonomousWindowSeconds, 0 );
    components.pop_back();
    components[1].pins["19"] = "reset"; // A firmware output can pull RESET low.
    const auto driven = BuildCircuitSnapshot( components );
    BOOST_CHECK_EQUAL( driven.config.programmableDevices[0].autonomousWindowSeconds, 0 );
}

BOOST_FIXTURE_TEST_CASE(ProgrammableStaticInputsAllowMemorylessLedsAndProbesButRejectStorageAndPeers,PROGRAM_FILES)
{
    auto avr=AvrSymbol(Firmware("led-input-proof",DigitalOutput(true)));
    std::vector<CIRCUIT_COMPONENT> parts{Supply("VCC","vcc","5"),Supply("VRESET","reset","5"),avr,
        {"R1","Device:R","1k",{{"1","out"},{"2","led_a"}}},
        {"D1","Device:LED","LED",{{"2","led_a"},{"1","0"}}}};
    auto staticOutput=[](const auto& circuit){
        const auto options=nlohmann::json::parse(circuit.config.programmableDevices.front().optionsJson);
        const auto& pins=options.at("staticInputs");
        return std::find(pins.begin(),pins.end(),"PB5")!=pins.end();
    };
    BOOST_CHECK(staticOutput(BuildCircuitSnapshot(parts)));
    CIRCUIT_PROBE probe;probe.name="LED";probe.kind=PROBE_KIND::VOLTAGE;probe.pins={{"1","out"}};
    BOOST_CHECK(staticOutput(BuildCircuitSnapshot(parts,{probe})));
    parts.push_back({"C1","Device:C","100n",{{"1","led_a"},{"2","0"}}});
    BOOST_CHECK(!staticOutput(BuildCircuitSnapshot(parts)));
    parts.pop_back();
    auto peer=avr;peer.reference="U2";parts.push_back(peer);
    BOOST_CHECK(!staticOutput(BuildCircuitSnapshot(parts)));
}

BOOST_FIXTURE_TEST_CASE( ProgrammableCoordinatorKeepsVariablePowerSamplingIndependent, PROGRAM_FILES )
{
    auto first = AvrSymbol( Firmware( "fixed-power", DigitalOutput( true ) ) );
    auto second = first; second.reference = "U2";
    second.pins["7"] = second.pins["20"] = second.pins["21"] = "variable_vcc";
    second.pins["19"] = "second_out";
    auto circuit = BuildCircuitSnapshot( { Supply( "VCC", "vcc", "5" ),
        Supply( "VRESET", "reset", "5" ), Supply( "VVARIABLE", "variable_source", "5" ), first, second,
        { "RS", "Device:R", "10", { { "1", "variable_source" }, { "2", "variable_vcc" } } },
        { "R1", "Device:R", "10k", { { "1", "out" }, { "2", "0" } } },
        { "R2", "Device:R", "10k", { { "1", "second_out" }, { "2", "0" } } } } );
    BOOST_REQUIRE_EQUAL( circuit.config.programmableDevices.size(), 2 );
    BOOST_CHECK_GT( circuit.config.programmableDevices[0].autonomousWindowSeconds, 0 );
    BOOST_CHECK_EQUAL( circuit.config.programmableDevices[1].autonomousWindowSeconds, 0 );
    SelectSignals( circuit, { "v(" + circuit.pinNodes[3].at( "19" ) + ")",
                             "v(" + circuit.pinNodes[4].at( "19" ) + ")" } );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config );
    session.AdvanceTo( 20e-6 );
    BOOST_CHECK_GT( session.Snapshot().latest.values[1], 4.8 );
    session.SetSourceValue( "Vca3", 0 ); session.AdvanceTo( 40e-6 );
    BOOST_CHECK_GT( session.Snapshot().latest.values[0], 4.8 );
    BOOST_CHECK_LT( session.Snapshot().latest.values[1], .1 );
    session.SetSourceValue( "Vca3", 5 ); session.AdvanceTo( 60e-6 );
    BOOST_CHECK_GT( session.Snapshot().latest.values[1], 4.8 );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableWorkerAdcConvertsTheActualElectricalInput, PROGRAM_FILES )
{
    auto circuit = AvrCircuit( AvrSymbol( Firmware( "adc-worker", AdcToOutput() ) ) );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config ); session.AdvanceTo( .0005 );
    BOOST_CHECK_LT( session.Snapshot().latest.values[0], .1 );
    session.SetSourceValue( "Vca4", 4 ); session.AdvanceTo( .001 );
    BOOST_CHECK_GT( session.Snapshot().latest.values[0], 4.8 );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableCoordinatedGpioHistoryKeepsFirmwarePeriodsAndCausalMeasurements, PROGRAM_FILES )
{
    auto tx = AvrSymbol( Firmware( "scope-tx", BlinkOutput() ) ); tx.pins["19"] = "link";
    auto rx = AvrSymbol( Firmware( "scope-rx", InputToOutput() ), "U2" );
    rx.pins["4"] = "link"; rx.pins["19"] = "received";
    auto circuit = BuildCircuitSnapshot( { Supply( "VCC", "vcc", "5" ),
        Supply( "VRESET", "reset", "5" ), tx, rx,
        { "RL", "Device:R", "10k", { { "1", "link" }, { "2", "0" } } },
        { "RO", "Device:R", "10k", { { "1", "received" }, { "2", "0" } } } } );
    SelectSignals( circuit, { "v(" + circuit.pinNodes[2].at( "19" ) + ")",
                             "v(" + circuit.pinNodes[3].at( "19" ) + ")" } );
    circuit.config.historyCapacity = std::min<std::size_t>( 1024, 65536 / circuit.config.signals.size() );
    circuit.config.historySignals = std::vector<std::size_t>{ 0, 1 };
    std::vector<std::vector<double>> reference;
    for( const bool cooperative : { false, true } )
    {
        auto config = circuit.config;
        if( !cooperative ) for( auto& device : config.programmableDevices ) device.autonomousWindowSeconds = 0;
        INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
        session.Configure( circuit.netlist, config );
        std::vector<std::vector<double>> edges( 2 );
        bool previous[2] = { true, true };
        for( int frame = 1; frame <= 32; ++frame )
        {
            session.AdvanceTo( frame * 50e-6 );
            const auto snapshot = session.Snapshot( true );
            BOOST_REQUIRE_EQUAL( snapshot.samplesOverwritten, 0 );
            for( const auto& sample : snapshot.history ) if( sample.time > 5e-6 )
                for( std::size_t pin = 0; pin < 2; ++pin )
                {
                    const bool high = sample.values[pin] > 2.5;
                    if( previous[pin] != high ) edges[pin].push_back( sample.time );
                    previous[pin] = high;
                }
        }
        BOOST_REQUIRE_GE( edges[0].size(), 7 );
        BOOST_REQUIRE_EQUAL( edges[0].size(), edges[1].size() );
        for( std::size_t i = 0; i < edges[0].size(); ++i )
        {
            BOOST_CHECK_GE( edges[1][i] - edges[0][i], -5e-9 ); // The peer cannot see a future edge.
            BOOST_CHECK_LE( edges[1][i] - edges[0][i], 2e-6 );
            if( i ) BOOST_CHECK_CLOSE( edges[0][i] - edges[0][i-1], 192.5e-6, 1 );
        }
        if( !cooperative ) reference = edges;
        else
        {
            BOOST_REQUIRE_EQUAL( edges[0].size(), reference[0].size() );
            for( std::size_t i = 0; i < edges[0].size(); ++i )
                BOOST_CHECK_SMALL( edges[0][i] - reference[0][i], 1e-6 );
        }
    }
}

BOOST_FIXTURE_TEST_CASE( ProgrammableElectricalPullupRespondsToButtonAndHighImpedanceAcceptsExternalVoltage,
                         PROGRAM_FILES )
{
    auto u = AvrSymbol( Firmware( "electrical-input", InputToOutput() ) );
    auto circuit = BuildCircuitSnapshot( { Supply( "VCC", "vcc", "5" ),
        Supply( "VRESET", "reset", "5" ), Supply( "VBIAS", "bias", "2.5" ), u,
        { "SW1", "Switch:SW_Push", "Button", { { "1", "input" }, { "2", "0" } } },
        { "Rinput", "Device:R", "1Meg", { { "1", "input" }, { "2", "0" } } },
        { "Rload", "Device:R", "10k", { { "1", "out" }, { "2", "0" } } },
        { "Rbias", "Device:R", "10k", { { "1", "bias" }, { "2", "analog" } } } } );
    SelectSignals( circuit, { "v(" + circuit.pinNodes[3].at( "19" ) + ")",
                               "v(" + circuit.pinNodes[3].at( "4" ) + ")",
                               "v(" + circuit.pinNodes[3].at( "23" ) + ")" } );
    circuit.config.step = circuit.config.maxStep = 1e-6;
    circuit.config.horizon = .001;
    BOOST_REQUIRE_EQUAL( circuit.switches.size(), 1 );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config ); session.AdvanceTo( 20e-6 );
    auto values = session.Snapshot().latest.values;
    BOOST_CHECK_GT( values[0], 4.8 ); BOOST_CHECK_GT( values[1], 4 );
    BOOST_CHECK_CLOSE( values[2], 2.5, .001 );
    session.SetSourceValue( circuit.switches[0].controlSource, circuit.switches[0].on );
    session.AdvanceTo( 40e-6 ); values = session.Snapshot().latest.values;
    BOOST_CHECK_LT( values[0], .1 ); BOOST_CHECK_LT( values[1], .1 );
    BOOST_CHECK_CLOSE( values[2], 2.5, .001 );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableWorkerPreservesPwmTransitionsThroughTheAnalogSolver, PROGRAM_FILES )
{
    auto circuit = AvrCircuit( AvrSymbol( Firmware( "pwm-worker", PwmOutput() ) ) );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config );
    std::size_t high = 0, low = 0;
    for( int window = 1; window <= 10; ++window )
    {
        session.AdvanceTo( window * .0003 );
        for( const auto& sample : session.Snapshot().history )
        {
            if( sample.time < .001 ) continue;
            if( sample.values[2] > 4.8 ) ++high;
            if( sample.values[2] < .1 ) ++low;
        }
    }
    BOOST_CHECK_GT( high, 10 ); BOOST_CHECK_GT( low, 10 );
}
BOOST_FIXTURE_TEST_CASE(ProgrammableCachedGpioKeepsAudioPulseAreaAndAnalogLoading,PROGRAM_FILES)
{
    auto circuit=AvrCircuit(AvrSymbol(Firmware("cached-pwm-audio",PwmOutput())));
    circuit.config.audioChannels={{2,5,.2}};
    INTERACTIVE_SIM_SESSION fast(CIRCUITALIVE_TEST_WORKER),reference(CIRCUITALIVE_TEST_WORKER);
    fast.Configure(circuit.netlist,circuit.config);circuit.config.accelerateStateless=false;reference.Configure(circuit.netlist,circuit.config);
    std::vector<std::int16_t> a,b;
    for(unsigned frame=1;frame<=10;++frame)
    {
        fast.AdvanceTo(frame*.0005);reference.AdvanceTo(frame*.0005);
        const auto x=fast.Snapshot(true),y=reference.Snapshot(true);
        BOOST_CHECK_SMALL(x.latest.values[2]-y.latest.values[2],.006);
        a.insert(a.end(),x.audio.begin(),x.audio.end());b.insert(b.end(),y.audio.begin(),y.audio.end());
    }
    BOOST_REQUIRE_GT(a.size(),200);BOOST_REQUIRE_GT(b.size(),200);
    BOOST_CHECK_LE(std::abs(static_cast<int>(a.size())-static_cast<int>(b.size())),1);
    double difference=0;for(std::size_t i=0;i<std::min(a.size(),b.size());++i)difference+=std::abs(int(a[i])-int(b[i]));
    BOOST_CHECK_LT(difference/std::min(a.size(),b.size()),20);
}

BOOST_FIXTURE_TEST_CASE(ProgrammableDcNetworkAdvancesAtEventsWithoutRepeatingTheAnalogGrid,PROGRAM_FILES)
{
    const auto circuit=AvrCircuit(AvrSymbol(Firmware("dc-event-grid",DigitalOutput(true))));
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);
    session.Configure(circuit.netlist,circuit.config);session.AdvanceTo(.005);
    const auto state=session.Snapshot();
    BOOST_CHECK_GT(state.latest.values[0],4.8);
    BOOST_CHECK_SMALL(state.latest.time-.005,1e-12);
    BOOST_CHECK_LT(state.samplesReceived,100u); // A 1 us grid would repeat 5000 DC solutions.
}
BOOST_FIXTURE_TEST_CASE(ProgrammableDriveAtAcceptedFrontierIsObservedBeforeItsNextTransition,PROGRAM_FILES)
{
    auto circuit=AvrCircuit(AvrSymbol(Firmware("frontier-pulse",DigitalOutput(false))));
    auto& device=circuit.config.programmableDevices[0];device.device="frontier-pulse";
    device.source=R"JS(globalThis.createDevice=function(){
      let confirmed=0,sent=false;
      function advance(time){
        const events=[];
        if(!sent&&confirmed>=8){sent=true;events.push({pin:'PB5',drive:2,time:confirmed},{pin:'PB5',drive:1,time:confirmed+50e-6});}
        confirmed=time;return {time,events,needsInputs:false};
      }
      return {reset:()=>{confirmed=0;sent=false;},nextEventTime:()=>confirmed+.001,
        advanceTo:time=>advance(time).events,prepareWindow:advance};
    };)JS";
    circuit.config.horizon=9;circuit.config.historySignals=std::vector<std::size_t>{0};
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(circuit.netlist,circuit.config);
    session.AdvanceTo(8);session.Snapshot(true);session.AdvanceTo(8.0001);const auto result=session.Snapshot();
    const auto high=std::find_if(result.history.begin(),result.history.end(),[](const auto& point){return point.values[0]>4.8;});
    BOOST_REQUIRE(high!=result.history.end());BOOST_CHECK_LT(high->time,8+1e-9);
    BOOST_CHECK_LT(result.latest.values[0],.1);
}

BOOST_FIXTURE_TEST_CASE( ProgrammableUnoSymbolUsesTheSameFirmwareWithItsOwnConnectorMap, PROGRAM_FILES )
{
    CIRCUIT_COMPONENT uno{ "A1", "MCU_Module:Arduino_UNO_R3", "Arduino_UNO_R3",
        { { "5", "vcc" }, { "6", "0" }, { "7", "0" }, { "29", "0" },
          { "3", "reset" }, { "30", "vcc" }, { "28", "led" } } };
    uno.modelParameters["arduino_ide"]="0"; // Isolated connector-map test.
    uno.resources["firmware"] = { PathUtf8( Firmware( "uno", DigitalOutput( true ) ) ), "auto", 0 };
    uno = WithOpenPins( std::move( uno ) );
    auto circuit = BuildCircuitSnapshot( { Supply( "VCC", "vcc", "5" ),
        Supply( "VRESET", "reset", "5" ), uno,
        { "Rled", "Device:R", "1k", { { "1", "led" }, { "2", "0" } } } } );
    BOOST_REQUIRE_EQUAL( circuit.config.programmableDevices.size(), 1 );
    BOOST_CHECK_EQUAL( circuit.config.programmableDevices[0].device, "atmega328p" );
    SelectSignals( circuit, { "v(" + circuit.pinNodes[2].at( "28" ) + ")" } );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config ); session.AdvanceTo( 20e-6 );
    BOOST_CHECK_GT( session.Snapshot().latest.values[0], 4.8 );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableExternalScriptIsFrozenPerSnapshotAndIndependentOfCpuArchitecture,
                         PROGRAM_FILES )
{
    auto u = AvrSymbol( Firmware( "contract", DigitalOutput( true ), false ) );
    const auto bundled = MODEL_REPOSITORY().SelectModel( u );
    auto model = nlohmann::json::parse( Text( bundled.file ) );
    model["id"] = "synthetic_contract"; model["name"] = "Synthetic runtime contract";
    model["matches"] = nlohmann::json::object();
    model["runtime"]["device"] = "synthetic_contract";
    model["runtime"]["modules"] = { "logic.js" };
    model["runtime"]["firmware_bytes"] = 64;
    for( auto& pin : model["runtime"]["pins"] )
        if( pin["id"] == "PB5" ) pin["id"] = "IO0";
    const auto modelPath = directory / "contract.casim";
    const auto scriptPath = directory / "logic.js";
    std::ofstream( modelPath ) << model.dump( 2 );
    auto script = [&]( bool high )
    {
        std::ofstream( scriptPath ) << R"JS(
            globalThis.createDevice = function(config) {
                let sent=false;
                return {reset:function(){sent=false;},
                        nextEventTime:function(){return 1e30;},
                        advanceTo:function(time,inputs){
                            if(sent)return [];
                            sent=true;
                            return [{pin:"IO0",time:time,drive:)JS" << ( high ? 2 : 1 ) << R"JS(}];
                        }};
            };
        )JS";
    };
    script( true );
    u.modelFile = PathUtf8( modelPath );
    auto high = AvrCircuit( u );
    BOOST_REQUIRE_EQUAL( high.config.programmableDevices.size(), 1 );
    BOOST_CHECK_EQUAL( high.config.programmableDevices[0].device, "synthetic_contract" );
    script( false );
    auto low = AvrCircuit( u );
    BOOST_CHECK_NE( high.config.programmableDevices[0].source,
                    low.config.programmableDevices[0].source );
    fs::remove( scriptPath );
    for( const auto* circuit : { &high, &low } )
    {
        INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
        session.Configure( circuit->netlist, circuit->config ); session.AdvanceTo( 20e-6 );
        const auto output = session.Snapshot().latest.values[0];
        if( circuit == &high ) BOOST_CHECK_GT( output, 4.8 );
        else BOOST_CHECK_LT( output, .1 );
    }
    // Old readers must not silently treat a programmable model as a passive device.
    model["schema_version"] = 1;
    BOOST_CHECK_THROW( MODEL_REPOSITORY::LoadText( model.dump() ), std::runtime_error );
    model["schema_version"] = 2; model["backend"] = "ngspice";
    BOOST_CHECK_THROW( MODEL_REPOSITORY::LoadText( model.dump() ), std::runtime_error );
}

BOOST_FIXTURE_TEST_CASE( ProgrammablePicExecutesRealHexAndBinaryWithIndependentImages, PROGRAM_FILES )
{
    auto high = PicConfig( Firmware( "pic-high", PicDigitalOutput( true ) ) );
    auto low = PicConfig( Firmware( "pic-low", PicDigitalOutput( false ), false ) ); low.id = "U2";
    PROGRAMMABLE_RUNTIME runtime; runtime.Configure( { high, low } );
    auto inputs = PicInputs();
    auto second = PicInputs(); for( auto& input : second ) input.device = "U2";
    inputs.insert( inputs.end(), second.begin(), second.end() );
    runtime.AdvanceTo( 20e-6, inputs );
    BOOST_CHECK( PinDrive( runtime, "RB0" ) == PROGRAMMABLE_DRIVE::HIGH );
    BOOST_CHECK( PinDrive( runtime, "RB0", "U2" ) == PROGRAMMABLE_DRIVE::LOW );
    BOOST_CHECK( PinDrive( runtime, "RA0" ) == PROGRAMMABLE_DRIVE::HIGH_IMPEDANCE );

    runtime.Configure( { PicConfig( Firmware( "pic-arithmetic", PicArithmeticOutput() ) ) } );
    runtime.AdvanceTo( 30e-6, PicInputs() );
    BOOST_CHECK( PinDrive( runtime, "RB0" ) == PROGRAMMABLE_DRIVE::HIGH );
    BOOST_CHECK( PinDrive( runtime, "RB1" ) == PROGRAMMABLE_DRIVE::LOW );
    BOOST_CHECK( PinDrive( runtime, "RB2" ) == PROGRAMMABLE_DRIVE::HIGH );
}

BOOST_FIXTURE_TEST_CASE( ProgrammablePicInputsPullupResetAndTimerUsePicRegisters, PROGRAM_FILES )
{
    PROGRAMMABLE_RUNTIME runtime;
    runtime.Configure( { PicConfig( Firmware( "pic-input", PicInputToOutput() ) ) } );
    runtime.AdvanceTo( 30e-6, PicInputs() );
    BOOST_CHECK( PinDrive( runtime, "RB1" ) == PROGRAMMABLE_DRIVE::PULL_UP );
    BOOST_CHECK( PinDrive( runtime, "RB0" ) == PROGRAMMABLE_DRIVE::HIGH );
    runtime.AdvanceTo( 60e-6, PicInputs( 0 ) );
    BOOST_CHECK( PinDrive( runtime, "RB0" ) == PROGRAMMABLE_DRIVE::LOW );
    auto inputs = PicInputs();
    for( auto& input : inputs ) if( input.pin == "RESET" ) input.voltage = 0;
    runtime.AdvanceTo( 70e-6, inputs );
    BOOST_CHECK( PinDrive( runtime, "RB0" ) == PROGRAMMABLE_DRIVE::HIGH_IMPEDANCE );
    runtime.AdvanceTo( 100e-6, PicInputs() );
    BOOST_CHECK( PinDrive( runtime, "RB0" ) == PROGRAMMABLE_DRIVE::HIGH );

    for( bool timer : { false, true } )
    {
        runtime.Configure( { PicConfig( Firmware( timer ? "pic-timer" : "pic-blink",
                                    timer ? PicTimerOutput() : PicBlinkOutput() ) ) } );
        std::vector<PROGRAMMABLE_PIN_STATE> edges;
        auto inputs = PicInputs();
        inputs.push_back( { "U1", "RB0", 0 } );
        // PIC read-modify-write instructions read the electrical PORT, so feed
        // its output back through accepted input windows, as the solver does.
        for( int window = 1; window <= 1200; ++window )
        {
            const auto events = runtime.AdvanceTo( window * 1e-6, inputs );
            for( const auto& event : events )
                if( event.pin == "RB0" && event.time > 10e-6 ) edges.push_back( event );
            inputs.back().voltage = PinDrive( runtime, "RB0" ) == PROGRAMMABLE_DRIVE::HIGH ? 5 : 0;
        }
        BOOST_REQUIRE_GE( edges.size(), 4 );
        for( std::size_t i = 1; i < edges.size(); ++i )
        {
            BOOST_CHECK( edges[i].drive != edges[i-1].drive );
            BOOST_CHECK_CLOSE( edges[i].time - edges[i-1].time, timer ? 256e-6 : 197e-6, 4 );
        }
    }
}

BOOST_FIXTURE_TEST_CASE( ProgrammablePicConfigurationAndEepromHexRegionsAreHandledExplicitly, PROGRAM_FILES )
{
    const auto file = Firmware( "pic-config", PicDigitalOutput( true ) );
    std::string hex = Text( file ); hex.erase( hex.find( ":00000001FF" ) );
    hex += ":02400E00FB3F76\n:0242000042007A\n:00000001FF\n";
    std::ofstream( file ) << hex;
    PROGRAMMABLE_RUNTIME runtime;
    auto config = PicConfig( file );
    BOOST_CHECK_EQUAL( config.firmware[0x400e], 0xfb );
    BOOST_CHECK_EQUAL( config.firmware[0x4200], 0x42 );
    runtime.Configure( { config } ); runtime.AdvanceTo( 20e-6, PicInputs() );
    BOOST_CHECK( PinDrive( runtime, "RB0" ) == PROGRAMMABLE_DRIVE::HIGH );
    // Watchdog-enabled firmware is rejected until that peripheral is implemented.
    config.firmware[0x400e] = 0xff;
    BOOST_CHECK_THROW( runtime.Configure( { config } ), std::runtime_error );

    const std::vector<std::uint16_t> eepromRead = { 0x1683, 0x0186, 0x1283, 0x3000,
        0x0089, 0x1683, 0x1408, 0x1283, 0x0808, 0x0086, 0x280a };
    config = PicConfig( Firmware( "pic-eeprom", eepromRead ) );
    config.firmware[0x4200] = 0x42; config.firmware[0x4201] = 0;
    runtime.Configure( { config } ); runtime.AdvanceTo( 30e-6, PicInputs() );
    BOOST_CHECK( PinDrive( runtime, "RB0" ) == PROGRAMMABLE_DRIVE::LOW );
    BOOST_CHECK( PinDrive( runtime, "RB1" ) == PROGRAMMABLE_DRIVE::HIGH );
}

BOOST_FIXTURE_TEST_CASE( ProgrammablePicWorkerUsesItsPhysicalPinsAndFirmwareControlledDirection, PROGRAM_FILES )
{
    CIRCUIT_COMPONENT pic{ "U1", "MCU_Microchip_PIC16:PIC16F84A-04P", "PIC16F84A",
        { { "14", "vcc" }, { "5", "0" }, { "4", "reset" }, { "6", "out" }, { "7", "input" } } };
    pic.modelFile = "builtin:mcu_pic16f84a_p";
    pic.resources["firmware"] = { PathUtf8( Firmware( "pic-worker", PicInputToOutput() ) ), "auto", 0 };
    pic = WithOpenPins( std::move( pic ) );
    auto circuit = BuildCircuitSnapshot( { Supply( "VCC", "vcc", "5" ),
        Supply( "VRESET", "reset", "5" ), Supply( "VIN", "input", "5" ), pic,
        { "Rload", "Device:R", "10k", { { "1", "out" }, { "2", "0" } } } } );
    BOOST_REQUIRE_EQUAL( circuit.config.programmableDevices.size(), 1 );
    BOOST_CHECK_EQUAL( circuit.config.programmableDevices[0].device, "pic16f84a" );
    SelectSignals( circuit, { "v(" + circuit.pinNodes[3].at( "6" ) + ")" } );
    circuit.config.step = circuit.config.maxStep = 1e-6; circuit.config.horizon = .001;
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config ); session.AdvanceTo( 30e-6 );
    BOOST_CHECK_GT( session.Snapshot().latest.values[0], 4.8 );
    session.SetSourceValue( "Vca3", 0 ); session.AdvanceTo( 60e-6 );
    BOOST_CHECK_LT( session.Snapshot().latest.values[0], .1 );
}

BOOST_FIXTURE_TEST_CASE( ProgrammablePlayPauseAndStopKeepFirmwareLifecycleConsistent, PROGRAM_FILES )
{
    auto circuit = AvrCircuit( AvrSymbol( Firmware( "lifecycle", DigitalOutput( true ) ) ) );
    // Play and Snapshot each advance a cooperative batch. Keep this lifecycle
    // test away from the finite horizon, which is covered by completion tests.
    circuit.config.horizon = 10;
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config );
    session.Play();
    auto playing = session.Snapshot();
    BOOST_CHECK( playing.state == SIM_SESSION_STATE::RUNNING );
    BOOST_CHECK_GT( playing.latest.time, 0 );
    BOOST_CHECK_GT( playing.latest.values[0], 4.8 );
    session.Pause();
    auto paused = session.Snapshot();
    BOOST_CHECK( paused.state == SIM_SESSION_STATE::PAUSED );
    BOOST_CHECK_EQUAL( paused.latest.time, session.Snapshot().latest.time );
    session.Play();
    BOOST_CHECK_GT( session.Snapshot().latest.time, paused.latest.time );
    session.Pause(); session.Stop();
    session.AdvanceTo( 20e-6 );
    BOOST_CHECK_GT( session.Snapshot().latest.values[0], 4.8 );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableEditorRunnerRemainsResponsiveToPauseAndStop, PROGRAM_FILES )
{
    auto circuit = AvrCircuit( AvrSymbol( Firmware( "runner", BlinkOutput() ) ) );
    // A frame can consume the helper's entire 10 ms horizon before Pause arrives.
    circuit.config.horizon = 10;
    SESSION_RUNNER runner( CIRCUITALIVE_TEST_WORKER );
    auto wait = [&]( auto condition )
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 3 );
        while( std::chrono::steady_clock::now() < deadline )
        {
            const auto view = runner.View();
            BOOST_REQUIRE_MESSAGE( view.state != EDITOR_SESSION_STATE::FAILED, view.error );
            if( condition( view ) ) return true;
            std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );
        }
        return false;
    };
    runner.Start( std::move( circuit ) );
    BOOST_REQUIRE( wait( []( const auto& v ) { return v.sample.latest.time > 20e-6; } ) );
    runner.Pause();
    BOOST_REQUIRE( wait( []( const auto& v ) { return v.state == EDITOR_SESSION_STATE::PAUSED; } ) );
    const auto paused = runner.View().sample.latest.time;
    runner.Resume();
    BOOST_REQUIRE( wait( [&]( const auto& v ) { return v.sample.latest.time > paused; } ) );
    runner.Stop();
    BOOST_REQUIRE( wait( []( const auto& v ) { return v.state == EDITOR_SESSION_STATE::STOPPED; } ) );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableAvrTimerOverflowInterruptControlsTheBlinkPinAtFirmwareTime, PROGRAM_FILES )
{
    PROGRAMMABLE_RUNTIME runtime;
    runtime.Configure( { AvrConfig( Firmware( "timer-blink", TimerInterruptOutput() ) ) } );
    std::vector<PROGRAMMABLE_PIN_STATE> edges;
    for( int window = 1; window <= 450; ++window )
        for( const auto& event : runtime.AdvanceTo( window * 10e-6, AvrInputs() ) )
            if( event.pin == "PB5" && event.time > 1e-5 ) edges.push_back( event );
    BOOST_REQUIRE_EQUAL( edges.size(), 4 );
    for( std::size_t i = 1; i < edges.size(); ++i )
    {
        BOOST_CHECK( edges[i].drive != edges[i-1].drive );
        BOOST_CHECK_CLOSE( edges[i].time - edges[i-1].time, 1024e-6, .02 );
    }
    BOOST_CHECK_CLOSE( edges.front().time, 1024e-6, 1 );
}

BOOST_FIXTURE_TEST_CASE( ProgrammableAvrClockPrescalerKeepsInterruptTimeAcrossWindowsAndPowerCycles, PROGRAM_FILES )
{
    auto program = TimerInterruptOutput();
    // Unlock CLKPR, then select CPU clock /2 within the four-cycle write window.
    // The ISR moves by six words; its Timer0 period must become 2048 us.
    program.insert( program.begin() + 34,
                    { Ldi( 16, 0x80 ), 0x9300, 0x0061, Ldi( 16, 1 ), 0x9300, 0x0061 } );
    program[32] = Rjmp( 22 );
    const auto firmware = Firmware( "prescaled-timer-blink", program );
    std::vector<PROGRAMMABLE_PIN_STATE> reference;
    for( const double window : { 10e-9, 100e-9, 1e-6, 1.234567e-6, 10e-6 } )
    {
        BOOST_TEST_CONTEXT( "initial window=" << window )
        {
            PROGRAMMABLE_RUNTIME runtime;
            runtime.Configure( { AvrConfig( firmware ) } );
            std::vector<PROGRAMMABLE_PIN_STATE> edges;
            auto advance = [&]( double time, const auto& inputs, double after )
            {
                for( const auto& event : runtime.AdvanceTo( time, inputs ) )
                    if( event.pin == "PB5" && event.time > after ) edges.push_back( event );
            };
            // Small and non-integral windows exercise instruction boundaries
            // while CLKPR changes the conversion between cycles and seconds.
            for( int sample = 1; sample <= 200; ++sample )
                advance( sample * window, AvrInputs(), 1e-5 );
            advance( .0045, AvrInputs(), 1e-5 );
            BOOST_REQUIRE_EQUAL( edges.size(), 2 );
            BOOST_CHECK_CLOSE( edges[1].time - edges[0].time, .002048, .0001 );

            auto unpowered = AvrInputs();
            for( auto& input : unpowered ) if( input.pin == "VCC" ) input.voltage = 0;
            runtime.AdvanceTo( .004501, unpowered );
            BOOST_CHECK( PinDrive( runtime, "PB5" ) == PROGRAMMABLE_DRIVE::HIGH_IMPEDANCE );
            advance( .0091, AvrInputs(), .004501 + 1e-5 );
            BOOST_REQUIRE_EQUAL( edges.size(), 4 );
            BOOST_CHECK_SMALL( edges[2].time - .004501 - edges[0].time, 1e-14 );
            BOOST_CHECK_CLOSE( edges[3].time - edges[2].time, .002048, .0001 );
            if( reference.empty() ) reference = edges;
            else for( std::size_t i = 0; i < edges.size(); ++i )
            {
                BOOST_CHECK( edges[i].drive == reference[i].drive );
                BOOST_CHECK_SMALL( edges[i].time - reference[i].time, 1e-14 );
            }
        }
    }
}

BOOST_AUTO_TEST_CASE( ProgrammableInputSnapshotsRemainImmutableWhenReusedOrReplaced )
{
    PROGRAMMABLE_DEVICE_CONFIG config;
    config.id = "U1"; config.device = "input_snapshot"; config.pins = { "IN", "OUT" };
    config.source = R"JS(
        globalThis.createDevice = function() {
            let previous, previousValue;
            return {nextEventTime:()=>Infinity, advanceTo:function(time,inputs) {
                if(!Object.isFrozen(inputs)||!inputs.every(Object.isFrozen))
                    throw new Error('Electrical input snapshot must be immutable');
                if(previous&&previous[0].voltage!==previousValue)
                    throw new Error('A retained electrical snapshot changed');
                const value=inputs[0].voltage;
                previous=inputs; previousValue=value;
                return [{pin:'OUT',drive:value>2.5?2:1,time:time}];
            }};
        };
    )JS";
    PROGRAMMABLE_RUNTIME runtime; runtime.Configure( { config } );
    runtime.AdvanceTo( 1e-6, { { "U1", "IN", 1 } } );
    BOOST_CHECK( PinDrive( runtime, "OUT" ) == PROGRAMMABLE_DRIVE::LOW );
    runtime.AdvanceTo( 2e-6, { { "U1", "IN", 1 } } );
    BOOST_CHECK( PinDrive( runtime, "OUT" ) == PROGRAMMABLE_DRIVE::LOW );
    runtime.AdvanceTo( 3e-6, { { "U1", "IN", 5 } } );
    BOOST_CHECK( PinDrive( runtime, "OUT" ) == PROGRAMMABLE_DRIVE::HIGH );
    runtime.AdvanceTo( 4e-6, { { "U1", "IN", 0 } } );
    BOOST_CHECK( PinDrive( runtime, "OUT" ) == PROGRAMMABLE_DRIVE::LOW );
}

BOOST_AUTO_TEST_CASE( ProgrammableStopConditionsKeepPrecisionAcrossLongTimeRanges )
{
    // A small deterministic backend isolates the solver/stop-parser handoff
    // from firmware execution cost. It emits exact half-second output edges.
    PROGRAMMABLE_DEVICE_CONFIG device;
    device.id = "CLOCK"; device.device = "synthetic-clock";
    device.pins = { "OUT" };
    device.quantumSeconds = 1e-6;
    device.autonomousWindowSeconds = .001;
    device.bindings = { { "OUT", "v(out)", "", "", "", 0 } };
    device.source = R"JS(
        globalThis.createDevice = function() {
            let next = 0;
            function prepare(time) {
                const events = [];
                while(next <= time) {
                    events.push({pin:'OUT',drive:(Math.round(next*2)%2)?1:2,time:next});
                    next += .5;
                }
                return {time,events,needsInputs:false};
            }
            return {nextEventTime:()=>Infinity,advanceTo:t=>prepare(t).events,prepareWindow:prepare};
        };
    )JS";
    SIM_SESSION_CONFIG config;
    config.step = config.maxStep = 100e-6;
    config.horizon = 130;
    config.signals = { "v(out)", "v(peer)" };
    auto peer = device; peer.id = "CLOCK2";
    peer.bindings = { { "OUT", "v(peer)", "", "", "", 1 } };
    config.programmableDevices = { device, peer };
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( "Long-time stop precision\nVcc vcc 0 5\n"
        "Aout %gd out 0 %gd out vcc gpio\n.model gpio ca_programmable_pin(slot=0)\n"
        "Apeer %gd peer 0 %gd peer vcc gpio_peer\n.model gpio_peer ca_programmable_pin(slot=1)\n"
        "Rload out 0 10k\nRpeer peer 0 10k\n.end\n", config );
    for( const double origin : { 32., 64., 128. } )
    {
        const double target = origin + .008041666662212;
        session.AdvanceTo( target );
        const auto high = session.Snapshot( true );
        BOOST_REQUIRE_SMALL( high.latest.time - target, 1e-10 );
        BOOST_REQUIRE_GT( high.latest.values[0], 4.9 );
        BOOST_REQUIRE_GT( high.latest.values[1], 4.9 );
        session.AdvanceTo( origin + .504041666662212 );
        const auto low = session.Snapshot( true );
        BOOST_REQUIRE_SMALL( low.latest.time - origin - .504041666662212, 1e-10 );
        BOOST_REQUIRE_LT( low.latest.values[0], .1 );
        BOOST_REQUIRE_LT( low.latest.values[1], .1 );
    }
}

BOOST_FIXTURE_TEST_CASE( ProgrammableRelayDriverSurvivesRepeatedEditorFrames, PROGRAM_FILES )
{
    auto mcu = AvrSymbol( Firmware( "relay-output", DigitalOutput( true ) ) );
    mcu.pins["1"] = "";
    mcu.pins["21"] = "";
    CIRCUIT_COMPONENT relay{ "K1", "Relay:Relay_DPDT", "12V", {} };
    for( const auto& pin : MODEL_REPOSITORY().SelectModel( relay ).pins ) relay.pins[pin.defaultPin] = "";
    relay.pins["A1"] = "coil_supply"; relay.pins["A2"] = "collector";
    relay.pins["21"] = "vcc"; relay.pins["24"] = "led_feed";
    auto circuit = BuildCircuitSnapshot( { mcu, relay,
        { "R3", "Device:R", "1k", {{"1","out"},{"2","base"}} },
        { "Q1", "Transistor_BJT:BC337", "BC337", {{"1","collector"},{"2","base"},{"3","0"}} },
        { "D4", "Diode:1N4007", "1N4007", {{"1","coil_supply"},{"2","collector"}} },
        { "D5", "Device:LED", "LED", {{"1","led_return"},{"2","led_feed"}} },
        { "R2", "Device:R", "330", {{"1","led_return"},{"2","0"}} } }, {}, true,
        { { "#PWR1", "+12V", "coil_supply" }, { "#PWR2", "+5V", "vcc" } } );
    // Isolate the electrical scheduling from firmware execution cost while
    // retaining the actual ATmega GPIO, transistor, flyback diode and relay.
    circuit.config.programmableDevices[0].source = R"JS(
        globalThis.createDevice = function() {
            let next = 0;
            function prepare(time) {
                const events = [];
                while(next <= time) {
                    events.push({pin:'PB5',drive:(Math.round(next*2)%2)?1:2,time:next});
                    next += .5;
                }
                return {time,events,needsInputs:false};
            }
            return {nextEventTime:()=>Infinity,advanceTo:t=>prepare(t).events,prepareWindow:prepare};
        };
    )JS";
    circuit.config.historyCapacity = 1;
    circuit.config.step = circuit.config.maxStep = 100e-6;
    circuit.config.horizon = 4;
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config );
    const auto output = std::find_if( circuit.logicPins.begin(), circuit.logicPins.end(),
        []( const auto& pin ) { return pin.reference == "U1" && pin.pin == "19"; } );
    BOOST_REQUIRE( output != circuit.logicPins.end() );
    for( double target = circuit.config.step; target < 3.6; )
    {
        session.AdvanceTo( target );
        const auto sample = session.Snapshot( true );
        BOOST_REQUIRE( sample.state == SIM_SESSION_STATE::PAUSED );
        BOOST_REQUIRE_SMALL( sample.latest.time - target, 1e-10 );
        for( const auto value : sample.latest.values ) BOOST_REQUIRE( std::isfinite( value ) );
        if( std::fmod( sample.latest.time, .5 ) > .0001 )
            BOOST_CHECK( PinLogicLevel( *output, sample.latest ) ==
                ( int( sample.latest.time * 2 ) % 2 ? LOGIC_LEVEL::LOW : LOGIC_LEVEL::HIGH ) );
        // Vary display batch boundaries across contact transitions, as happens
        // when the editor adapts to solver load. Firmware time stays unchanged.
        const double batches[] = { .008, .0013, .0041, .0067 };
        target = sample.latest.time + batches[int( sample.latest.time * 1000 ) % 4];
    }
}

BOOST_FIXTURE_TEST_CASE( ProgrammableRepeatedEditorBatchesKeepAnalogSourcesConvergent, PROGRAM_FILES )
{
    // A sine source AC-coupled into an amplifier exposed a tiny saved timestep
    // when pausing slightly before an MCU boundary. The next editor batch
    // failed near 0.125 s with "Timestep too small" on the source's branch.
    // Exercise both the default MCU period and a slower period with finer
    // electrical steps, as required by other models in a mixed circuit.
    for( const double quantum : { 1e-6, 100e-6 } ) BOOST_TEST_CONTEXT( "sampling=" << quantum )
    {
        CIRCUIT_COMPONENT uno{ "A1", "MCU_Module:Arduino_UNO_R3", "Arduino_UNO_R3",
            { { "5", "vcc" }, { "6", "0" }, { "7", "0" }, { "29", "0" }, { "28", "out" } } };
        uno.resources["firmware"] = { PathUtf8( Firmware( "batch-output", DigitalOutput( true ) ) ), "ihex", 0 };
        uno.modelParameters["arduino_ide"]="0"; // Synthetic scheduler, no external endpoints.
        uno.modelParameters["sample_period"] = quantum == 1e-6 ? "1u" : "100u";
        CIRCUIT_COMPONENT source{ "VIN", "Simulation_SPICE:VSIN", "VSIN",
            { { "1", "signal" }, { "2", "0" } } };
        source.modelParameters = { { "amplitude", "0.1" }, { "frequency", "1000" } };
        auto circuit = BuildCircuitSnapshot( { Supply( "VCC", "vcc", "5" ), WithOpenPins( uno ),
            { "Rout", "Device:R", "10k", { { "1", "out" }, { "2", "0" } } }, source,
            { "Q1", "Transistor_BJT:BC548", "BC548",
                { { "1", "collector" }, { "2", "base" }, { "3", "emitter" } } },
            { "Cin", "Device:C", "10u", { { "1", "signal" }, { "2", "base" } } },
            { "Rbias", "Device:R", "47k", { { "1", "vcc" }, { "2", "base" } } },
            { "Cout", "Device:C", "10u", { { "1", "collector" }, { "2", "audio" } } },
            { "Rc", "Device:R", "2.2k", { { "1", "vcc" }, { "2", "collector" } } },
            { "Rl", "Device:R", "100k", { { "1", "audio" }, { "2", "0" } } },
            { "Re", "Device:R", "470", { { "1", "emitter" }, { "2", "0" } } },
            { "Rb", "Device:R", "15k", { { "1", "base" }, { "2", "0" } } } } );
        SelectSignals( circuit, { "v(" + circuit.pinNodes[1].at( "28" ) + ")",
                                 "v(" + circuit.pinNodes[3].at( "1" ) + ")",
                                 "i(Vca4)" } );
        // Deterministic initialization edges isolate the electrical scheduler
        // from CPU execution speed and external Arduino firmware/toolchains.
        circuit.config.programmableDevices[0].source = R"JS(
            globalThis.createDevice = function() {
                let next = 0;
                const edges = [{pin:'PB5',drive:1,time:11.25e-6},
                               {pin:'PB5',drive:2,time:14.4375e-6}];
                return {nextEventTime:()=>Infinity,advanceTo:function(t) {
                    const out=[];
                    while(next<edges.length && edges[next].time<=t)out.push(edges[next++]);
                    return out;
                }};
            };
        )JS";
        circuit.config.step = circuit.config.maxStep = 1e-6;
        circuit.config.horizon = 1;
        INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
        session.Configure( circuit.netlist, circuit.config );
        const double until = .15;
        for( double target = circuit.config.step; ; )
        {
            session.AdvanceTo( target );
            const auto snapshot = session.Snapshot( true );
            const auto& sample = snapshot.latest;
            BOOST_REQUIRE( snapshot.state == SIM_SESSION_STATE::PAUSED );
            BOOST_REQUIRE_SMALL( sample.time - target, 1e-10 );
            if( sample.time > 20e-6 ) BOOST_REQUIRE_GT( sample.values[0], 4.8 );
            const double expected = .1 * std::sin( 2 * std::acos( -1. ) * 1000 * sample.time );
            BOOST_REQUIRE_SMALL( sample.values[1] - expected, 1e-8 );
            for( const double value : sample.values ) BOOST_REQUIRE( std::isfinite( value ) );
            if( target >= until ) break;
            // Use the returned time, exactly like SESSION_RUNNER, including
            // the stop-condition rounding and 512-window batch limit.
            target = std::min( until, sample.time + std::min( .008, quantum * 512 ) );
        }
        if( quantum == 100e-6 )
        {
            // A requested pause breakpoint can differ from the rounded stop
            // expression by a few ULPs. It must not leave a femtosecond step
            // for the next request, including with the sine source's branch.
            // Reach the long pause through the same bounded requests as Play.
            // A single 350 ms analog solve can exceed the IPC deadline.
            for(double target=until;target<.5;){target=std::min(.5,target+.008);session.AdvanceTo(target);}
            session.AdvanceTo( .500017 );
            const auto sample = session.Snapshot( true ).latest;
            BOOST_CHECK_SMALL( sample.time - .500017, 1e-10 );
            for( const double value : sample.values ) BOOST_CHECK( std::isfinite( value ) );
        }
    }
}
