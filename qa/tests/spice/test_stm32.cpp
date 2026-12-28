/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <circuitalive/circuit_snapshot.h>
#include <circuitalive/simulation_model.h>
#include <sim/interactive_sim_session.h>
#include <sim/interactive_sim_protocol.h>
#include <sim/platform_runtime.h>
#include <sim/programmable_runtime.h>
#include <nlohmann/json.hpp>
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
BOOST_AUTO_TEST_CASE( CortexNativeInstructionsMatchReferenceAndStopBeforeMmio )
{
    PROGRAMMABLE_DEVICE_CONFIG config;config.id="U1";config.device="native-cortex-audit";config.pins={"PB0"};
    auto root=DATA;for(unsigned i=0;i<4;++i)root=root.parent_path();
    std::ifstream in(root/"simulation/runtime/cortex-m.js");
    config.source.assign(std::istreambuf_iterator<char>(in),{});
    config.source+=R"JS(
globalThis.createDevice=function(){
 const flash=new Uint8Array(256),ram=new Uint8Array(256),nativeRam=new Uint8Array(256),ccm=new Uint8Array(0);
 const view=new DataView(flash.buffer);view.setUint32(0,0x200000fc,true);view.setUint32(4,0x08000021,true);
 const locate=(a,n)=>a>=0x08000000&&a+n<=0x08000100?[flash,a-0x08000000]:a>=0x20000000&&a+n<=0x20000100?[ram,a-0x20000000]:null;
 const cpu=new CircuitAliveCortexM.CortexM({read(a,n){const x=locate(a,n);if(!x)throw Error('MMIO');let v=0;for(let i=0;i<n;i++)v|=x[0][x[1]+i]<<(8*i);return v>>>0;},
 write(a,v,n){const x=locate(a,n);if(!x||x[0]!==ram)throw Error('MMIO');for(let i=0;i<n;i++)ram[x[1]+i]=v>>>(8*i);},validSP:()=>true,returned:()=>{},svc:()=>{throw Error('SVC');}});
 let code=0,covered=0,stamp=0,seed=0x12345678;
 const random=()=>seed=(Math.imul(seed,1664525)+1013904223)>>>0;
 return {nextEventTime:()=>stamp+1e-6,advanceTo(time){
  for(let k=0;k<256&&code<65536;k++,code++){
   for(let i=8;i<256;i+=2)view.setUint16(i,0xde00,true);
   view.setUint16(32,code,true);view.setUint16(34,random()&65535,true);
   cpu.reset();for(let i=0;i<15;i++)cpu.r[i]=random();cpu.r[13]=0x20000080;
   if(code&1)for(let i=0;i<8;i++)cpu.r[i]=0x20000040+i*4;
   cpu.setFlags(random()&0xf0000000);for(let i=0;i<ram.length;i++)ram[i]=random()&255;
   nativeRam.set(ram);const regs=new Uint32Array(cpu.r),before=new Uint32Array(regs),beforeMemory=new Uint8Array(nativeRam),flags=cpu.xpsr();let cycles=0;
   try{cycles=cpu.step();}catch(e){}
   const result=__circuitaliveCortexRun(regs,flash,nativeRam,ccm,flags,cycles||32);
   if(!result[0]){if(result[1]!==flags||regs.some((v,i)=>v!==before[i])||nativeRam.some((v,i)=>v!==beforeMemory[i]))throw Error('Partial fallback');continue;}
   covered++;
   if(!cycles||result[0]!==cycles||result[1]!==cpu.xpsr()||regs.some((v,i)=>v!==cpu.r[i])||nativeRam.some((v,i)=>v!==ram[i]))
    throw Error('Cortex native/reference mismatch at '+code.toString(16)+' cycles '+result[0]+'/'+cycles+' flags '+result[1].toString(16)+'/'+cpu.xpsr().toString(16));
  }
  stamp=time;if(code===65536&&covered<20000)throw Error('Native decoder coverage too small: '+covered);
  return code===65536?[{pin:'PB0',drive:2,time}]:[];
 }};
};
)JS";
    PROGRAMMABLE_RUNTIME runtime;runtime.Configure({config});
    for(unsigned i=1;i<=256;++i)
        try{runtime.AdvanceTo(i*1e-6,{});}catch(const std::exception& e){BOOST_FAIL(e.what());}
    BOOST_CHECK(Drive(runtime,"PB0")==PROGRAMMABLE_DRIVE::HIGH);
}
BOOST_AUTO_TEST_CASE(CortexStatusSnapshotsRemainReadOnlyAndRespectCyclesAndBufferBounds)
{
    PROGRAMMABLE_DEVICE_CONFIG config;config.id="U1";config.device="cortex-status-audit";config.pins={"PB0"};
    config.source=R"JS(globalThis.createDevice=()=>{let now=0;return {nextEventTime:()=>now+1e-6,advanceTo(time){
      const flash=new Uint8Array(256),ram=new Uint8Array(256),ccm=new Uint8Array(0),r=new Uint32Array(16),v=new DataView(flash.buffer);
      const check=(value,message)=>{if(!value)throw Error(message);};
      for(let i=0;i<256;i+=2)v.setUint16(i,0xde00,true);
      for(const [i,h] of [0x6820,0x2120,0x4208,0xd0fb].entries())v.setUint16(32+i*2,h,true);
      r[15]=0x08000020;r[4]=0x40013800;const status=new Uint32Array([r[4],0]);
      const blocked=__circuitaliveCortexRun(r,flash,ram,ccm,0,1000);
      check(blocked[0]===0&&blocked[4]===true,'Unmapped status must report fallback without executing');
      check(__circuitaliveCortexRun(r,flash,ram,ccm,0,1,status)[0]===0&&r[15]===0x08000020,'Cycle budget must stop before LDR');
      const loop=__circuitaliveCortexRun(r,flash,ram,ccm,0,1000,status);
      check(loop[0]===1000&&loop[3]<32&&r[15]===0x08000020,'Stable status loop must stop at deadline');
      status[1]=32;const ready=__circuitaliveCortexRun(r,flash,ram,ccm,loop[1],1000,status);
      check(ready[0]===5&&r[0]===32&&r[15]===0x08000028,'Changed status must release loop');
      r[15]=0x08000020;v.setUint16(32,0x6020,true);
      check(__circuitaliveCortexRun(r,flash,ram,ccm,0,1000,status)[0]===0&&status[1]===32,'MMIO writes must not mutate snapshot');
      let rejected=0;
      for(const snapshot of [new Uint32Array(3),new Uint32Array(ram.buffer,0,2),new Uint32Array(18)]){
        try{__circuitaliveCortexRun(r,flash,ram,ccm,0,1000,snapshot);}catch(e){rejected++;}}
      check(rejected===3,'Malformed, overlapping and oversized snapshots must fail');
      now=time;return [{pin:'PB0',drive:2,time}];
    }};};)JS";
    PROGRAMMABLE_RUNTIME runtime;runtime.Configure({config});
    try{runtime.AdvanceTo(1e-6,{});}catch(const std::exception& e){BOOST_FAIL(e.what());}
    BOOST_CHECK(Drive(runtime,"PB0")==PROGRAMMABLE_DRIVE::HIGH);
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
        BOOST_CHECK_EQUAL( model.runtime->modules.size(), 14 );
        const unsigned expected = id[9] == 'C' ? 48 : id[9] == 'R' ? 64 : id[9] == 'V' ? 100 : 144;
        BOOST_CHECK_EQUAL( model.pins.size(), expected );
    }
}
BOOST_AUTO_TEST_CASE(Stm32ScheduledHostInputsRequireAFixedResistiveBridgeNetwork)
{
    auto mcu=Stm32(false);
    for(const auto& pin:MODEL_REPOSITORY().SelectModel(mcu).pins){
        if(pin.label=="VDD"||pin.label=="VDDA"||pin.label=="VBAT")mcu.pins[pin.defaultPin]="supply";
        if(pin.label=="VSS"||pin.label=="VSSA"||pin.label=="BOOT0")mcu.pins[pin.defaultPin]="0";
        if(pin.label=="PA9")mcu.pins[pin.defaultPin]="tx";
        if(pin.label=="PA10")mcu.pins[pin.defaultPin]="rx";
    }
    CIRCUIT_COMPONENT host;host.reference="HST1";host.modelFile="builtin:host_uart";
    host.pins={{"1","supply"},{"2","0"},{"3","rx"},{"4","tx"},{"5",""},{"6",""}};
    std::vector<CIRCUIT_COMPONENT> components={{"V1","Simulation_SPICE:VDC","3.3",{{"1","supply"},{"2","0"}}},mcu,host};
    const auto options=[&]{const auto circuit=BuildCircuitSnapshot(components);
        const auto device=std::find_if(circuit.config.programmableDevices.begin(),circuit.config.programmableDevices.end(),[](const auto& d){return d.id=="U1";});
        BOOST_REQUIRE(device!=circuit.config.programmableDevices.end());return nlohmann::json::parse(device->optionsJson);};
    auto config=options();
    for(const auto* pin:{"PA9","PA10"}){
        BOOST_CHECK(std::find(config["scheduledInputs"].begin(),config["scheduledInputs"].end(),pin)!=config["scheduledInputs"].end());
        BOOST_CHECK(std::find(config["staticInputs"].begin(),config["staticInputs"].end(),pin)==config["staticInputs"].end());}
    components.push_back({"C1","Device:C","1n",{{"1","rx"},{"2","0"}}});config=options();
    BOOST_CHECK(std::find(config["scheduledInputs"].begin(),config["scheduledInputs"].end(),"PA10")==config["scheduledInputs"].end());
    components.pop_back();components[2].pins["1"]="floating_supply";config=options();
    BOOST_CHECK(std::find(config["scheduledInputs"].begin(),config["scheduledInputs"].end(),"PA10")==config["scheduledInputs"].end());
}
BOOST_AUTO_TEST_CASE( Stm32CooperativeNativeExecutionMatchesEagerFirmware )
{
    for(bool f4:{false,true})for(const auto* kind:{"hal","io","dac"})
    {
        if(!f4&&std::string(kind)=="dac")continue;
        BOOST_TEST_CONTEXT((f4?"F427 ":"F103 ")<<kind)
        {
            auto component=Stm32(f4);
            component.resources["firmware"].path=PathUtf8(DATA/(std::string(f4?"f427-":"f103-")+kind+".hex"));
            auto config=InitialModelRuntime(component,MODEL_REPOSITORY().Resolve(component));
            config.quantumSeconds=1e-6;config.autonomousWindowSeconds=.001;
            PROGRAMMABLE_RUNTIME actual,reference;actual.Configure({config});
            auto options=nlohmann::json::parse(config.optionsJson);
            options["nativeCPU"]=false;options["eagerPeripherals"]=true;config.optionsJson=options.dump();
            config.autonomousWindowSeconds=0;reference.Configure({config});
            std::vector<PROGRAMMABLE_PIN_INPUT> inputs;
            for(unsigned i=1;i<=8000;++i)
            {
                inputs={{"U1","VCC",i>6500?3.2:3.3},{"U1","GND",i>7000?.05:0},
                    {"U1","VDDA",3.3},{"U1","VREF",3.3},{"U1","VBAT",3.3},
                    {"U1","RESET",i>7500&&i<=7510?0.:3.3},{"U1","BOOT0",0},
                    {"U1","PA0",i%1000>500?1.65:0.},{"U1","PA1",.825}};
                std::erase_if(inputs,[&](const auto& input){return std::find(config.pins.begin(),config.pins.end(),input.pin)==config.pins.end();});
                const double time=i*1e-6;
                std::vector<PROGRAMMABLE_PIN_STATE> events;
                do{
                    auto next=actual.AdvanceTo(time,inputs);events.insert(events.end(),next.begin(),next.end());
                }while(actual.Time()<time);
                const auto expected=reference.AdvanceTo(time,inputs);
                BOOST_REQUIRE_EQUAL(events.size(),expected.size());
                for(std::size_t n=0;n<events.size();++n)
                {
                    BOOST_CHECK_EQUAL(events[n].pin,expected[n].pin);
                    BOOST_CHECK(events[n].drive==expected[n].drive);
                    BOOST_CHECK_SMALL(events[n].time-expected[n].time,1e-12);
                    BOOST_CHECK_EQUAL(events[n].level,expected[n].level);
                }
            }
        }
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
        // Shared peripheral modules are part of the request. Keep a bounded
        // payload while proving that the 2 MiB Flash padding is still omitted.
        BOOST_CHECK_LT(json.dump().size(),524288);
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

BOOST_AUTO_TEST_CASE( Stm32ExpandedHalUsesSharedControllersAndLowPowerInQuickJs )
{
    auto component=Stm32(true);
    component.modelParameters["gdb_enabled"]="1";
    component.resources["firmware"].path=PathUtf8(DATA/"f427-expanded.elf");
    auto config=InitialModelRuntime(component,MODEL_REPOSITORY().Resolve(component));
    config.autonomousWindowSeconds=0;
    PROGRAMMABLE_RUNTIME runtime;runtime.Configure({config});
    std::vector<PROGRAMMABLE_PIN_INPUT> inputs={{"U1","VCC",3.3},{"U1","GND",0},{"U1","PA0",0}};
    const auto command=[&](const nlohmann::json& request){
        auto result=nlohmann::json::parse(runtime.DebugCommand("U1",request.dump()));
        BOOST_REQUIRE_MESSAGE(!result.contains("error"),result.dump());return result;
    };
    const auto inspect=[&]{
        command({{"operation","halt"}});
        const auto result=command({{"operation","readMemory"},{"address",0x20001000},{"size",20}});
        std::vector<uint32_t> values;
        for(unsigned n=0;n<20;n+=4){uint32_t value=0;for(unsigned i=0;i<4;++i)value|=result["data"][n+i].get<uint32_t>()<<(i*8);values.push_back(value);}
        command({{"operation","continue"}});return values;
    };
    const auto power=[&]{return nlohmann::json::parse(runtime.Presentation().at("U1")).at("power").get<std::string>();};
    runtime.AdvanceTo(0,inputs);command({{"operation","continue"}});double time=0;
    while(time<.005&&power()!="stop"){time+=.0001;runtime.AdvanceTo(time,inputs);}
    BOOST_REQUIRE_EQUAL(power(),"stop");
    const auto before=inspect();BOOST_CHECK_EQUAL(before[0],0xca043201);BOOST_CHECK_EQUAL(before[1],0xf800);
    BOOST_CHECK(before[2]&0x82);BOOST_CHECK_EQUAL(before[3],0);
    runtime.AdvanceTo(time+=.01,inputs);BOOST_CHECK(inspect()==before);
    inputs[2].voltage=3.3;runtime.AdvanceTo(time+=.0001,inputs);BOOST_CHECK_EQUAL(inspect()[3],0x600dcafe);
    inputs[2].voltage=0;runtime.AdvanceTo(time+=.0001,inputs);BOOST_REQUIRE_EQUAL(power(),"standby");
    BOOST_CHECK(Drive(runtime,"PB5")==PROGRAMMABLE_DRIVE::HIGH_IMPEDANCE);
    inputs[2].voltage=3.3;runtime.AdvanceTo(time+=.001,inputs);
    const auto resumed=inspect();for(unsigned i=0;i<4;++i)BOOST_CHECK_EQUAL(resumed[i],0);
    BOOST_CHECK_EQUAL(resumed[4],0x5bf00001);
}
