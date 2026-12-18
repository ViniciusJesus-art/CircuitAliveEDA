/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <circuitalive/circuit_snapshot.h>
#include <circuitalive/simulation_model.h>
#include <sim/interactive_sim_session.h>
#include <sim/interactive_sim_protocol.h>
#include <sim/platform_runtime.h>
#include <sim/programmable_runtime.h>
#include <algorithm>
#include <filesystem>
#include <fstream>

using namespace CIRCUITALIVE;
namespace fs = std::filesystem;
namespace
{
const fs::path DATA = fs::path( CIRCUITALIVE_TEST_STM32_DATA );
CIRCUIT_COMPONENT Stm32( bool f4, const std::string& format = "elf" )
{
    CIRCUIT_COMPONENT c;
    c.reference = "U1";
    c.libraryId = f4 ? "MCU_ST_STM32F4:STM32F427VITx" : "MCU_ST_STM32F1:STM32F103C8Tx";
    const auto model = MODEL_REPOSITORY().SelectModel( c );
    for( const auto& pin : model.pins ) c.pins[pin.defaultPin] = "";
    c.resources["firmware"] = { PathUtf8( DATA / ( std::string( f4 ? "f427" : "f103" ) + "-hal." + format ) ), "auto", 0 };
    return c;
}
PROGRAMMABLE_DRIVE Drive( const PROGRAMMABLE_RUNTIME& runtime, const std::string& pin )
{
    for( const auto& state : runtime.States() ) if( state.pin == pin ) return state.drive;
    throw std::runtime_error( "Missing pin: " + pin );
}
}
BOOST_AUTO_TEST_CASE( Stm32CatalogUsesExactDevicesAndPackagePins )
{
    MODEL_REPOSITORY repository;
    for( const auto& id : { "STM32F103C8Tx", "STM32F103CBTx", "STM32F103R8Tx", "STM32F103RBTx",
                           "STM32F427VGTx", "STM32F427VITx", "STM32F427ZGTx", "STM32F427ZITx" } )
    {
        CIRCUIT_COMPONENT c;
        c.libraryId = std::string( id ).find( "F103" ) != std::string::npos
                              ? "MCU_ST_STM32F1:" + std::string( id ) : "MCU_ST_STM32F4:" + std::string( id );
        const auto model = repository.SelectModel( c );
        BOOST_REQUIRE( model.runtime );
        BOOST_CHECK_EQUAL( model.runtime->firmwareBase, 0x08000000 );
        BOOST_CHECK_EQUAL( model.runtime->modules.size(), 8 );
        const unsigned expected = id[9] == 'C' ? 48 : id[9] == 'R' ? 64 : id[9] == 'V' ? 100 : 144;
        BOOST_CHECK_EQUAL( model.pins.size(), expected );
    }
}
BOOST_AUTO_TEST_CASE( Stm32ElfAndAbsoluteHexProduceTheSameFlashImage )
{
    for( bool f4 : { false, true } )
    {
        auto c = Stm32( f4 );
        const auto resolved = MODEL_REPOSITORY().Resolve( c );
        const auto elf = InitialModelRuntime( c, resolved );
        c.resources["firmware"].path = PathUtf8( DATA / ( f4 ? "f427-hal.hex" : "f103-hal.hex" ) );
        const auto hex = InitialModelRuntime( c, resolved );
        BOOST_CHECK( elf.firmware == hex.firmware );
        BOOST_CHECK_EQUAL( elf.firmware.size(), f4 ? 2 * 1024 * 1024 : 64 * 1024 );
        // .data's ELF VMA is in SRAM, but its initialized bytes belong to Flash.
        BOOST_CHECK( std::search( elf.firmware.begin(), elf.firmware.end(),
                                 std::begin( "\x78\x56\x34\x12" ), std::end( "\x78\x56\x34\x12" ) - 1 ) != elf.firmware.end() );
    }
}
BOOST_AUTO_TEST_CASE( Stm32MalformedElfAndWrongAddressFailAtomically )
{
    const auto path = fs::temp_directory_path() / ( "ca-stm32-" + std::to_string( ProcessId() ) + ".elf" );
    struct REMOVE { fs::path path; ~REMOVE() { std::error_code e; fs::remove( path, e ); } } cleanup{ path };
    std::ifstream input( DATA / "f103-hal.elf", std::ios::binary );
    std::string bytes( std::istreambuf_iterator<char>( input ), {} );
    auto image = EmptyMemory( 65536, 255 );
    const auto original = image;
    for( unsigned mutation : { 1u, 4u, 5u, 18u, 28u } )
    {
        auto invalid = bytes;
        invalid[mutation] = '\xff';
        { std::ofstream out( path, std::ios::binary ); out.write( invalid.data(), invalid.size() ); }
        BOOST_CHECK_THROW( LoadMemoryImage( image, path, "elf", 0, 0x08000000 ), std::runtime_error );
        BOOST_CHECK( image.data == original.data && image.known == original.known );
    }
    BOOST_CHECK_THROW( LoadMemoryImage( image, DATA / "f103-hal.hex" ), std::runtime_error );
    BOOST_CHECK_THROW( LoadMemoryImage( image, DATA / "f103-hal.elf", "elf", 0, 0x08010000 ), std::runtime_error );
}
BOOST_AUTO_TEST_CASE( Stm32WorkerConfiguresTwoFullSizeF427Images )
{
    auto first=Stm32(true),second=Stm32(true);second.reference="U2";
    auto circuit=BuildCircuitSnapshot({first,second});
    for(const auto& config:circuit.config.programmableDevices){
        BOOST_CHECK_EQUAL(config.firmware.size(),2097152);
        auto json=PROTOCOL::SerializeProgrammableDevice(config);
        BOOST_CHECK_LT(json.dump().size(),262144);
        BOOST_CHECK(PROTOCOL::DeserializeProgrammableDevice(json).firmware==config.firmware);
        json["firmware_size"]=MAX_MEMORY_BYTES+1;
        BOOST_CHECK_THROW(PROTOCOL::DeserializeProgrammableDevice(json),std::runtime_error);
    }
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);
    BOOST_CHECK_NO_THROW(session.Configure(circuit.netlist,circuit.config));
}
BOOST_AUTO_TEST_CASE( Stm32RealHalRunsInQuickJsWithResetAndInputFeedback )
{
    for( bool f4 : { false, true } )
    {
        const auto c = Stm32( f4 );
        const auto config = InitialModelRuntime( c, MODEL_REPOSITORY().Resolve( c ) );
        PROGRAMMABLE_RUNTIME runtime;
        runtime.Configure( { config } );
        std::vector<PROGRAMMABLE_PIN_INPUT> inputs{ { "U1", "VCC", 3.3 }, { "U1", "GND", 0 },
            { "U1", "RESET", 3.3 }, { "U1", "BOOT0", 0 }, { "U1", "PA0", 3.3 } };
        unsigned transitions = 0;
        for( unsigned i = 1; i <= 2500; ++i )
            for( const auto& event : runtime.AdvanceTo( i * 1e-6, inputs ) )
                if( event.pin == "PC13" ) ++transitions;
        BOOST_CHECK_GE( transitions, 3 );
        BOOST_CHECK( Drive( runtime, "PB5" ) == PROGRAMMABLE_DRIVE::HIGH );
        BOOST_CHECK( Drive( runtime, "PA0" ) == PROGRAMMABLE_DRIVE::PULL_DOWN );
        inputs[2].voltage = 0;
        runtime.AdvanceTo( .002501, inputs );
        BOOST_CHECK( Drive( runtime, "PB5" ) == PROGRAMMABLE_DRIVE::HIGH_IMPEDANCE );
    }
}
BOOST_AUTO_TEST_CASE( Stm32WorkerConnectsFirmwareAndWeakPulldownToTheAnalogCircuit )
{
    for( bool f4 : { false, true } )
    {
        auto c = Stm32( f4 );
        const auto model = MODEL_REPOSITORY().SelectModel( c );
        std::string outputPin, inputPin;
        for( const auto& pin : model.pins )
        {
            if( pin.label == "VDD" || pin.label == "VDDA" ) c.pins[pin.defaultPin] = "supply";
            if( pin.label == "VSS" || pin.label == "VSSA" || pin.label == "VREF-" ) c.pins[pin.defaultPin] = "0";
            if( pin.label == "BOOT0" ) c.pins[pin.defaultPin] = "0";
            if( pin.label == "PA0" ) { c.pins[pin.defaultPin] = "input"; inputPin = pin.defaultPin; }
            if( pin.label == "PB5" ) { c.pins[pin.defaultPin] = "output"; outputPin = pin.defaultPin; }
        }
        auto circuit = BuildCircuitSnapshot( {
            { "V1", "Simulation_SPICE:VDC", "3.3", { { "1", "supply" }, { "2", "0" } } }, c,
            { "Rpull", "Device:R", "30k", { { "1", "supply" }, { "2", "input" } } },
            { "Rload", "Device:R", "10k", { { "1", "output" }, { "2", "0" } } } } );
        const auto inputSignal = "v(" + circuit.pinNodes[1].at( inputPin ) + ")";
        const auto outputSignal = "v(" + circuit.pinNodes[1].at( outputPin ) + ")";
        std::vector<std::string> signals{ inputSignal, outputSignal };
        for( const auto& signal : circuit.config.signals )
            if( signal != inputSignal && signal != outputSignal ) signals.push_back( signal );
        circuit.config.signals = signals;
        circuit.config.step = circuit.config.maxStep = 1e-6;
        circuit.config.horizon = .01;
        INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
        session.Configure( circuit.netlist, circuit.config );
        // Keep each interpreted ARM request within the worker deadline, as in
        // the editor. The final electrical observation remains at 500 us.
        for(unsigned i=1;i<=5;++i)session.AdvanceTo(i*.0001);
        const auto snapshot = session.Snapshot();
        BOOST_CHECK_CLOSE( snapshot.latest.values[0], 1.65, .2 );
        BOOST_CHECK_LT( snapshot.latest.values[1], .1 );
    }
}
BOOST_AUTO_TEST_CASE( Stm32HalPeersUseUartSpiAdcDmaPwmAndHardFloatThroughTheWorker )
{
    auto first=Stm32(false),second=Stm32(true);second.reference="U2";
    first.resources["firmware"].path=PathUtf8(DATA/"f103-io.elf");second.resources["firmware"].path=PathUtf8(DATA/"f427-io.elf");
    for(unsigned i=0;i<2;i++){
        auto& c=i?second:first;
        for(const auto& pin:MODEL_REPOSITORY().SelectModel(c).pins){
            if(pin.label=="VDD"||pin.label=="VDDA"||pin.label=="VREF+"||pin.label=="VBAT")c.pins[pin.defaultPin]="supply";
            if(pin.label=="VSS"||pin.label=="VSSA"||pin.label=="VREF-"||pin.label=="BOOT0")c.pins[pin.defaultPin]="0";
            if(pin.label=="PA0")c.pins[pin.defaultPin]="adc0";
            if(pin.label=="PA1")c.pins[pin.defaultPin]="adc1";
            if(pin.label=="PA9")c.pins[pin.defaultPin]=i?"uart_b":"uart_a";
            if(pin.label=="PA10")c.pins[pin.defaultPin]=i?"uart_a":"uart_b";
            if(pin.label=="PA4"||pin.label=="PA5"||pin.label=="PA6"||pin.label=="PA7")c.pins[pin.defaultPin]="spi_"+pin.label;
            if(pin.label=="PB8"||pin.label=="PB9"||pin.label=="PB10"||(i&&pin.label=="PB11")){
                const auto node="result_"+std::to_string(i)+"_"+pin.label;c.pins[pin.defaultPin]=node;}
        }
    }
    auto circuit=BuildCircuitSnapshot({
        {"V1","Simulation_SPICE:VDC","3.3",{{"1","supply"},{"2","0"}}},
        {"V2","Simulation_SPICE:VDC","1.65",{{"1","adc0"},{"2","0"}}},
        {"V3","Simulation_SPICE:VDC",".825",{{"1","adc1"},{"2","0"}}},first,second});
    std::vector<std::string> signals;
    for(unsigned i=0;i<2;i++)for(const auto& pin:MODEL_REPOSITORY().SelectModel(i?second:first).pins)
        if(pin.label=="PB8"||pin.label=="PB9"||pin.label=="PB10"||(i&&pin.label=="PB11"))signals.push_back("v("+circuit.pinNodes[3+i].at(pin.defaultPin)+")");
    const auto count=signals.size();for(const auto& signal:circuit.config.signals)if(std::find(signals.begin(),signals.end(),signal)==signals.end())signals.push_back(signal);
    circuit.config.signals=signals;circuit.config.historyCapacity=std::min<std::size_t>(256,65536/signals.size());
    for(auto& config:circuit.config.programmableDevices)config.quantumSeconds=.5e-6;
    circuit.config.step=circuit.config.maxStep=.5e-6;circuit.config.horizon=.02;
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(circuit.netlist,circuit.config);
    // Use bounded requests, as the editor does. ARM execution is interpreted;
    // simulating an entire startup in one call can exceed the IPC deadline.
    for(unsigned i=1;i<=90;i++)session.AdvanceTo(i*.0001);
    const auto snapshot=session.Snapshot();
    for(std::size_t i=0;i<count;i++)BOOST_CHECK_MESSAGE(snapshot.latest.values[i]>3.,signals[i]<<" = "<<snapshot.latest.values[i]);
}
BOOST_AUTO_TEST_CASE( Stm32HalDacDrivesAnalogVoltagesThroughItsPhysicalPin )
{
    auto c=Stm32(true);c.resources["firmware"].path=PathUtf8(DATA/"f427-dac.elf");std::string pad;
    for(const auto& pin:MODEL_REPOSITORY().SelectModel(c).pins){
        if(pin.label=="VDD"||pin.label=="VDDA"||pin.label=="VREF+")c.pins[pin.defaultPin]="supply";
        if(pin.label=="VSS"||pin.label=="VSSA"||pin.label=="VREF-"||pin.label=="BOOT0")c.pins[pin.defaultPin]="0";
        if(pin.label=="PA4"){pad=pin.defaultPin;c.pins[pad]="dac_out";}
    }
    auto circuit=BuildCircuitSnapshot({{"V1","Simulation_SPICE:VDC","3.3",{{"1","supply"},{"2","0"}}},c,
        {"Rload","Device:R","100k",{{"1","dac_out"},{"2","0"}}}});
    const auto signal="v("+circuit.pinNodes[1].at(pad)+")";
    const auto found=std::find(circuit.config.signals.begin(),circuit.config.signals.end(),signal);BOOST_REQUIRE(found!=circuit.config.signals.end());
    const auto index=found-circuit.config.signals.begin();circuit.config.step=circuit.config.maxStep=1e-6;circuit.config.horizon=.01;
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(circuit.netlist,circuit.config);
    for(unsigned i=1;i<=45;i++){
        session.AdvanceTo(i*.0001);
        if(i==5||i==25||i==45)BOOST_CHECK_CLOSE(session.Snapshot().latest.values[index],3.3*(i==25?3072:1024)/4095/1.01,.2);
    }
}
BOOST_AUTO_TEST_CASE( ProgrammableAnalogLevelsAndPullDownsHaveDistinctElectricalCacheEntries )
{
    auto c=Stm32(true);
    for(const auto& pin:MODEL_REPOSITORY().SelectModel(c).pins){
        if(pin.label=="VDD"||pin.label=="VDDA")c.pins[pin.defaultPin]="supply";
        if(pin.label=="VSS"||pin.label=="VSSA")c.pins[pin.defaultPin]="0";
    }
    auto circuit=BuildCircuitSnapshot({{"V1","Simulation_SPICE:VDC","3.3",{{"1","supply"},{"2","0"}}},c});
    auto& config=circuit.config.programmableDevices[0];
    // Same drive mode, different analog levels: the stateless cache must include
    // the exact level. Pull-down also needs more than the old two-bit key.
    config.source=R"(globalThis.createDevice=c=>{let t=0;return {reset(){t=0},nextEventTime(){return t+1e-6},advanceTo(d){const out=[];
        for(const [time,drive,level] of [[1e-6,5,.25],[4e-6,5,.75],[7e-6,4,0],[10e-6,0,0],[13e-6,5,.25]])
          if(time>t&&time<=d)out.push({pin:'PA4',drive,level,time});t=d;return out;}};})";
    config.firmware.clear();config.device="analog-test";
    const auto binding=std::find_if(config.bindings.begin(),config.bindings.end(),[](const auto& pin){return pin.id=="PA4";});
    BOOST_REQUIRE(binding!=config.bindings.end());
    const auto signal=std::find(circuit.config.signals.begin(),circuit.config.signals.end(),binding->signal);
    BOOST_REQUIRE(signal!=circuit.config.signals.end());const auto index=signal-circuit.config.signals.begin();
    circuit.config.step=circuit.config.maxStep=1e-6;circuit.config.horizon=.001;
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(circuit.netlist,circuit.config);
    session.AdvanceTo(3e-6);BOOST_CHECK_CLOSE(session.Snapshot().latest.values[index],.825,.05);
    session.AdvanceTo(6e-6);BOOST_CHECK_CLOSE(session.Snapshot().latest.values[index],2.475,.05);
    session.AdvanceTo(9e-6);BOOST_CHECK_LT(session.Snapshot().latest.values[index],.01);
    session.AdvanceTo(15e-6);BOOST_CHECK_CLOSE(session.Snapshot().latest.values[index],.825,.05);
}
