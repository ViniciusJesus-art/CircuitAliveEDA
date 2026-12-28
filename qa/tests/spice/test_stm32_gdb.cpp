/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <circuitalive/circuit_snapshot.h>
#include <circuitalive/simulation_model.h>
#include <sim/gdb_remote.h>
#include <sim/host_bridge_access.h>
#include <sim/host_bridge_gdb.h>
#include <sim/host_bridge_uart.h>
#include <sim/programmable_pipeline.h>
#include <sim/platform_runtime.h>
#include <circuitalive/analog_partition.h>
#include <nlohmann/json.hpp>
#include <filesystem>

using namespace CIRCUITALIVE;
namespace
{
using JSON=nlohmann::json;
PROGRAMMABLE_DEVICE_CONFIG DebugTarget(bool f4=false)
{
    CIRCUIT_COMPONENT c;c.reference="U1";
    c.libraryId=f4?"MCU_ST_STM32F4:STM32F427VITx":"MCU_ST_STM32F1:STM32F103C8Tx";
    c.modelParameters["gdb_enabled"]="1";
    c.resources["firmware"]={PathUtf8(std::filesystem::path(CIRCUITALIVE_TEST_STM32_DATA)/(f4?"f427-hal.elf":"f103-hal.elf")),"auto",0};
    MODEL_REPOSITORY repository;
    for(const auto& pin:repository.SelectModel(c).pins)c.pins[pin.defaultPin]="";
    auto target=InitialModelRuntime(c,repository.Resolve(c));
    target.firmware.assign(512,0);
    const auto word=[&](unsigned offset,unsigned value){for(unsigned i=0;i<4;++i)target.firmware[offset+i]=(value>>(8*i))&255;};
    word(0,0x20001000);word(4,0x08000101);word(0x100,0x30012001);word(0x104,0xe7fc6008);
    return target;
}
std::string Packet(const std::string& payload)
{
    constexpr char hex[]="0123456789abcdef";unsigned sum=0;std::string data;
    for(unsigned char c:payload){if(c=='$'||c=='#'||c=='}'||c=='*'){data+='}';sum+='}';c^=32;}data+=char(c);sum+=c;}
    return "$"+data+"#"+hex[(sum>>4)&15]+hex[sum&15];
}
std::string Input(GDB_REMOTE& remote,const std::string& wire)
{const auto data=remote.Input({wire.begin(),wire.end()});return {data.begin(),data.end()};}
}

BOOST_AUTO_TEST_CASE(Stm32GdbProtocolHandlesFragmentationChecksumsBinaryAndErrors)
{
    for(bool f4:{false,true})
    {
        const auto config=DebugTarget(f4);PROGRAMMABLE_RUNTIME runtime;runtime.Configure({config});
        const std::vector<PROGRAMMABLE_PIN_INPUT> inputs={{"U1","VCC",3.3},{"U1","GND",0}};
        runtime.AdvanceTo(1e-6,inputs);
        GDB_REMOTE remote([&](const auto& request){return runtime.DebugCommand("U1",request);});
        BOOST_CHECK(Input(remote,"$qSupp").empty());
        const auto supported=Packet("qSupported");
        const auto reply=Input(remote,supported.substr(6));
        BOOST_CHECK(reply.starts_with("+$PacketSize=4000;"));
        BOOST_CHECK_EQUAL(Input(remote,"-"),reply.substr(1));
        BOOST_CHECK_EQUAL(Input(remote,"$g#00"),"-");
        BOOST_CHECK_EQUAL(Input(remote,Packet("Z2,20000000,4")),"+"+Packet(""));
        BOOST_CHECK_EQUAL(Input(remote,Packet("qRcmd,626f677573")),"+"+Packet("E01"));
        BOOST_CHECK_EQUAL(Input(remote,Packet("mffffffff,2")),"+"+Packet("E01"));
        BOOST_CHECK_EQUAL(Input(remote,Packet("M20000000,2:00")),"+"+Packet("E01"));
        BOOST_CHECK_EQUAL(Input(remote,Packet("Pffff=00000000")),"+"+Packet("E01"));
        BOOST_CHECK_EQUAL(Input(remote,Packet("m20000000,2001")),"+"+Packet("E01"));
        const auto binary=std::string("X20000000,5:")+std::string("$#}*\0",5);
        BOOST_CHECK_EQUAL(Input(remote,Packet(binary)),"+"+Packet("OK"));
        BOOST_CHECK_EQUAL(Input(remote,Packet("m20000000,5")),"+"+Packet("24237d2a00"));
        const auto xml=Input(remote,Packet("qXfer:features:read:target.xml:0,1000"));
        BOOST_CHECK(xml.find("org.gnu.gdb.arm.m-profile")!=std::string::npos);
        BOOST_CHECK_EQUAL(xml.find("org.gnu.gdb.arm.vfp")!=std::string::npos,f4);
        BOOST_CHECK_EQUAL(Input(remote,Packet("QStartNoAckMode")),"+"+Packet("OK"));
        BOOST_CHECK(Input(remote,"$g#00").empty());
        BOOST_CHECK_EQUAL(Input(remote,Packet("p0")),Packet("00000000"));
        BOOST_CHECK(Input(remote,Packet("s")).empty());
        runtime.AdvanceTo(2e-6,inputs);
        const auto stop=remote.Poll();BOOST_CHECK(std::string(stop.begin(),stop.end()).starts_with("$T05"));
        BOOST_CHECK(remote.Poll().empty());
        BOOST_CHECK_EQUAL(Input(remote,Packet("p0")),Packet("01000000"));
        BOOST_CHECK_EQUAL(Input(remote,std::string(1,'\3')),Packet("T02thread:1;"));
    }
}

BOOST_AUTO_TEST_CASE(Stm32GdbRequiresExactConsentAndDistinctPorts)
{
    auto target=DebugTarget();const auto requests=HostConnectionRequests({target});
    BOOST_REQUIRE_EQUAL(requests.size(),1);BOOST_CHECK_EQUAL(requests[0].transport,"gdb");
    BOOST_CHECK_EQUAL(requests[0].address,"127.0.0.1");BOOST_CHECK_EQUAL(requests[0].port,3333);
    BOOST_CHECK_THROW(ValidateHostAccess(requests,{}),std::runtime_error);
    const auto grants=HostAccessGrantsFor(requests);BOOST_CHECK_NO_THROW(ValidateHostAccess(requests,grants));
    auto second=target;second.id="U2";
    BOOST_CHECK_THROW(HostConnectionRequests({target,second}),std::runtime_error);
    auto options=JSON::parse(second.optionsJson);options["gdbPort"]=3334;second.optionsJson=options.dump();
    BOOST_CHECK_EQUAL(HostConnectionRequests({target,second}).size(),2);
    auto changed=requests;changed[0].port=3334;
    BOOST_CHECK_THROW(ValidateHostAccess(changed,grants),std::runtime_error);
    auto outside=requests[0];outside.address="0.0.0.0";BOOST_CHECK_THROW(HOST_BRIDGE::Validate(outside),std::runtime_error);
    for(double bad:{0.,65536.,3333.5}){options["gdbPort"]=bad;second.optionsJson=options.dump();BOOST_CHECK_THROW(HostConnectionRequests({second}),std::runtime_error);}
    options["gdbEnabled"]=0;second.optionsJson=options.dump();BOOST_CHECK(HostConnectionRequests({second}).empty());
    options["gdbEnabled"]=.5;second.optionsJson=options.dump();BOOST_CHECK_THROW(HostConnectionRequests({second}),std::runtime_error);
}

BOOST_AUTO_TEST_CASE(Stm32GdbNewClientResetsProtocolAndAbortsIncompleteFlash)
{
    auto config=DebugTarget();PROGRAMMABLE_PIPELINE runtime;runtime.Configure({config});
    runtime.AdvanceTo(1e-6,{{"U1","VCC",3.3},{"U1","GND",0}});
    {
        GDB_REMOTE first([&](const auto& request){return runtime.DebugCommand("U1",request);});
        BOOST_CHECK_EQUAL(Input(first,Packet("QStartNoAckMode")),"+"+Packet("OK"));
        BOOST_CHECK_EQUAL(Input(first,Packet("vFlashErase:8000000,400")),Packet("OK"));
        BOOST_CHECK_EQUAL(Input(first,Packet("vFlashWrite:8000100:ab")),Packet("OK"));
    }
    runtime.DebugCommand("U1",R"({"operation":"disconnect"})");
    GDB_REMOTE second([&](const auto& request){return runtime.DebugCommand("U1",request);});
    BOOST_CHECK_EQUAL(Input(second,Packet("m8000100,2")),"+"+Packet("0120"));
    BOOST_CHECK_EQUAL(Input(second,Packet("D")),"+"+Packet("OK"));BOOST_CHECK(second.Detached());
}

BOOST_AUTO_TEST_CASE(Stm32GdbKeepsIndependentAnalogIslandsOnOneDebugClock)
{
    const std::string deck="Two independent RC islands\nV1 a 0 3.3\nR1 a out 1k\nC1 out 0 1u\n"
        "V2 b 0 5\nR2 b other 1k\nC2 other 0 1u\n.end\n";
    auto target=DebugTarget();target.bindings={{"VCC","v(out)"},{"GND",""}};
    SIM_SESSION_CONFIG config;config.signals={"v(out)","v(other)"};config.programmableDevices={target};
    config.partitionable=true;config.hostAccessGrants=HostAccessGrantsFor(HostConnectionRequests({target}));
    BOOST_REQUIRE_EQUAL(BuildAnalogPartitions(deck,config,2).size(),2);
    ANALOG_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(deck,config,true,2);
    BOOST_CHECK_EQUAL(session.PartitionCount(),1);
}
