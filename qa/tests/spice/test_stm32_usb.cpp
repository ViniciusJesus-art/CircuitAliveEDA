/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <circuitalive/circuit_snapshot.h>
#include <circuitalive/simulation_model.h>
#include <sim/host_bridge_access.h>
#include <sim/host_bridge_uart.h>
#include <sim/host_usb_transfer.h>
#include <sim/interactive_sim_session.h>
#include <sim/platform_runtime.h>
#include <nlohmann/json.hpp>
#include <chrono>
#include <filesystem>
#include <thread>
#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
using namespace CIRCUITALIVE;
namespace
{
using BYTES=std::vector<std::uint8_t>;
void Put(BYTES& b,std::size_t at,std::uint32_t v,unsigned count=4){for(unsigned i=0;i<count;++i)b.at(at+count-i-1)=(v>>(i*8))&255;}
std::uint32_t Get(const BYTES& b,std::size_t at){std::uint32_t v=0;for(unsigned i=0;i<4;i++)v=(v<<8)|b.at(at+i);return v;}
#ifndef _WIN32
struct FD{int value=-1;~FD(){if(value>=0)close(value);}};
sockaddr_in Address(unsigned port){sockaddr_in a{};a.sin_family=AF_INET;a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);a.sin_port=htons(port);return a;}
unsigned FreePort(){FD fd{socket(AF_INET,SOCK_STREAM,0)};BOOST_REQUIRE(fd.value>=0);auto a=Address(0);
    BOOST_REQUIRE_EQUAL(bind(fd.value,reinterpret_cast<sockaddr*>(&a),sizeof(a)),0);socklen_t size=sizeof(a);
    BOOST_REQUIRE_EQUAL(getsockname(fd.value,reinterpret_cast<sockaddr*>(&a),&size),0);return ntohs(a.sin_port);}
#endif
}
BOOST_AUTO_TEST_CASE(HostUsbTransactionsHaveStrictBinaryBoundsAndCannotAuthorizeNetworkExposure)
{
    HOST_USB_TRANSFER transfer;transfer.id=0x100000001;transfer.type=HOST_USB_TRANSFER::TYPE::SETUP;
    transfer.input=true;transfer.requestedLength=18;transfer.setup={128,6,0,1,0,0,18,0};transfer.data={0,0xc0,0xdb,255};
    const auto packet=EncodeHostUSB(transfer);const auto decoded=DecodeHostUSB(packet);
    BOOST_CHECK_EQUAL(decoded.id,transfer.id);BOOST_CHECK(decoded.setup==transfer.setup);BOOST_CHECK(decoded.data==transfer.data);
    BOOST_CHECK_THROW(DecodeHostUSB({1,2,3}),std::runtime_error);
    transfer.data.resize(16385);BOOST_CHECK_THROW(EncodeHostUSB(transfer),std::runtime_error);
    CIRCUIT_COMPONENT legacy;legacy.reference="HST1";legacy.modelFile="builtin:host_usb";
    for(const auto& pin:MODEL_REPOSITORY().SelectModel(legacy).pins)legacy.pins[pin.defaultPin]="";
    legacy.modelParameters={{"vid","4617"},{"pid","1"}};
    const auto options=nlohmann::json::parse(InitialModelRuntime(legacy,MODEL_REPOSITORY().Resolve(legacy)).optionsJson);
    BOOST_CHECK(!options.contains("vid")&&!options.contains("pid"));
    legacy.modelParameters["unknown"]= "1";BOOST_CHECK_THROW(MODEL_REPOSITORY().Resolve(legacy),std::runtime_error);
    HOST_CONNECTION_CONFIG config;config.id="USB";config.transport="usb";config.port=3240;
    BOOST_CHECK_NO_THROW(HOST_BRIDGE::Validate(config));
    config.address="0.0.0.0";BOOST_CHECK_THROW(HOST_BRIDGE::Validate(config),std::runtime_error);
    config.address="127.0.0.1";config.queueBytes=256;BOOST_CHECK_THROW(HOST_BRIDGE::Validate(config),std::runtime_error);
}
BOOST_AUTO_TEST_CASE(HostUsbRoutingUsesTheDeclaredPinContractWithoutDependingOnAnMcuFamily)
{
    PROGRAMMABLE_DEVICE_CONFIG firmware;firmware.id="MCU_FUTURE";firmware.device="a_future_architecture";
    firmware.optionsJson=R"({"usb":{"dp":"POSITIVE","dm":"NEGATIVE"}})";
    firmware.bindings={{"POSITIVE","plus"},{"NEGATIVE","minus"}};
    PROGRAMMABLE_DEVICE_CONFIG host;host.id="HST1";host.engine="native";host.device="host_usb";
    host.optionsJson=R"({"transport":"usb","port":3240})";
    host.bindings={{"DP","plus"},{"DM","minus"},{"VCC","supply"},{"GND",""}};
    HOST_INTERFACE_RUNTIME interfaces;
    const auto grants=HostAccessGrantsFor(HostConnectionRequests({host}));
    interfaces.Configure({firmware,host},{"plus","minus","supply"},grants);
    const auto state=nlohmann::json::parse(interfaces.Presentation().at("HST1"));
    BOOST_CHECK_EQUAL(state.at("controller").get<std::string>(),"MCU_FUTURE");
    BOOST_CHECK_EQUAL(state.at("protocol").get<std::string>(),"usbip");
    auto duplicate=firmware;duplicate.id="SECOND";
    BOOST_CHECK_THROW(interfaces.Configure({firmware,duplicate,host},{"plus","minus","supply"},grants),std::runtime_error);
}
#ifndef _WIN32
BOOST_AUTO_TEST_CASE(HostUsbIpExportsRealStm32FirmwareDescriptorsAndCdcThroughTheWorker)
{
    for(bool f4:{false,true})BOOST_TEST_CONTEXT((f4?"F427 OTG_FS":"F103 USB/PMA"))
    {
        CIRCUIT_COMPONENT mcu;mcu.reference="U1";mcu.libraryId=f4?"MCU_ST_STM32F4:STM32F427VITx":"MCU_ST_STM32F1:STM32F103C8Tx";
        mcu.resources["firmware"]={PathUtf8(std::filesystem::path(CIRCUITALIVE_TEST_STM32_DATA).parent_path()/"stm32_usb"/(f4?"f427-usb.elf":"f103-usb.elf")),"auto",0};
        mcu.modelParameters["sample_period"]="20u";
        for(const auto& pin:MODEL_REPOSITORY().SelectModel(mcu).pins){auto& node=mcu.pins[pin.defaultPin];
            if(pin.label=="VDD"||pin.label=="VDDA"||pin.label=="VREF+"||pin.label=="VBAT")node="supply";
            if(pin.label=="VSS"||pin.label=="VSSA"||pin.label=="BOOT0")node="0";
            if(pin.label=="PA11")node="usb_dm";if(pin.label=="PA12")node="usb_dp";
        }
        const unsigned port=FreePort();CIRCUIT_COMPONENT host;host.reference="HST1";host.modelFile="builtin:host_usb";
        host.modelParameters["port"]=std::to_string(port);host.pins={{"1","vbus"},{"2","0"},{"3","usb_dp"},{"4","usb_dm"}};
        auto circuit=BuildCircuitSnapshot({{"V1","Simulation_SPICE:VDC","3.3",{{"1","supply"},{"2","0"}}},mcu,host});
        circuit.config.step=circuit.config.maxStep=20e-6;circuit.config.horizon=2;circuit.config.historyCapacity=128;
        INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);
        BOOST_CHECK_THROW(session.Configure(circuit.netlist,circuit.config),std::runtime_error);
        circuit.config.hostAccessGrants=HostAccessGrantsFor(HostConnectionRequests(circuit.config.programmableDevices));
        session.Configure(circuit.netlist,circuit.config);double time=0;
        auto advance=[&]{time+=.0002;session.AdvanceTo(time);};
        auto until=[&](auto condition){const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(30);
            while(!condition()){BOOST_REQUIRE_MESSAGE(std::chrono::steady_clock::now()<end,"USB/IP worker timed out at "<<time);advance();}};
        until([&]{return nlohmann::json::parse(session.Snapshot().presentation.at("HST1")).value("state","")=="listening";});
        const auto address=Address(port);
        auto connectPeer=[&](FD& fd){fd.value=socket(AF_INET,SOCK_STREAM,0);BOOST_REQUIRE(fd.value>=0);
            BOOST_REQUIRE_EQUAL(connect(fd.value,reinterpret_cast<const sockaddr*>(&address),sizeof(address)),0);fcntl(fd.value,F_SETFL,O_NONBLOCK);};
        auto sendPacket=[&](FD& fd,const BYTES& packet){std::size_t offset=0;until([&]{const auto n=send(fd.value,packet.data()+offset,packet.size()-offset,MSG_NOSIGNAL);if(n>0)offset+=n;return offset==packet.size();});};
        auto readBytes=[&](FD& fd,std::size_t length){BYTES data;until([&]{std::uint8_t buffer[4096];const auto n=recv(fd.value,buffer,std::min(sizeof(buffer),length-data.size()),0);if(n>0)data.insert(data.end(),buffer,buffer+n);return data.size()==length;});return data;};
        {FD malformed;connectPeer(malformed);sendPacket(malformed,BYTES(8,255));
            until([&]{std::uint8_t byte;return recv(malformed.value,&byte,1,0)==0;});
            BOOST_CHECK(nlohmann::json::parse(session.Snapshot().presentation.at("HST1")).value("error","").find("USB/IP")!=std::string::npos);}
        {FD listing;connectPeer(listing);BYTES packet(8,0);Put(packet,0,0x111,2);Put(packet,2,0x8005,2);sendPacket(listing,packet);
            const auto listed=readBytes(listing,332);BOOST_CHECK_EQUAL(Get(listed,8),1);BOOST_CHECK_EQUAL(listed[323],2);}
        advance();FD peer;connectPeer(peer);BYTES import(40,0);Put(import,0,0x111,2);Put(import,2,0x8003,2);import[8]='1';import[9]='-';import[10]='1';sendPacket(peer,import);
        const auto attached=readBytes(peer,320);BOOST_CHECK_EQUAL(Get(attached,4),0);BOOST_CHECK_EQUAL(attached[308],0x12);BOOST_CHECK_EQUAL(attached[309],0x09);
        unsigned sequence=0;
        auto submit=[&](unsigned endpoint,bool input,const BYTES& payload,unsigned length,std::array<std::uint8_t,8> setup={}){
            BYTES packet(48,0);Put(packet,0,1);Put(packet,4,++sequence);Put(packet,8,0x10001);Put(packet,12,input);Put(packet,16,endpoint);
            Put(packet,24,length);Put(packet,32,0xffffffff);std::copy(setup.begin(),setup.end(),packet.begin()+40);
            if(!input)packet.insert(packet.end(),payload.begin(),payload.end());sendPacket(peer,packet);return sequence;};
        auto reply=[&](bool input){auto data=readBytes(peer,48);BOOST_CHECK_EQUAL(Get(data,20),0);if(input){auto payload=readBytes(peer,Get(data,24));data.insert(data.end(),payload.begin(),payload.end());}return data;};
        submit(0,true,{},18,{128,6,0,1,0,0,18,0});const auto descriptor=reply(true);BOOST_CHECK_EQUAL(descriptor.size(),66);BOOST_CHECK_EQUAL(descriptor[49],1);
        submit(0,false,{},0,{0,9,1,0,0,0,0,0});reply(false);
        BYTES payload(128);for(unsigned i=0;i<payload.size();i++)payload[i]=(i*31)&255;
        const auto incoming=submit(1,true,{},payload.size()),outgoing=submit(1,false,payload,payload.size());
        std::map<unsigned,BYTES> replies;
        for(unsigned count=0;count<2;count++){auto header=readBytes(peer,48);BOOST_REQUIRE_EQUAL(Get(header,20),0);const auto seq=Get(header,4);
            if(seq==incoming)replies[seq]=readBytes(peer,Get(header,24));else{BOOST_CHECK_EQUAL(seq,outgoing);replies[seq]={};}}
        BOOST_CHECK(replies[incoming]==payload);
        const auto pending=submit(2,true,{},8);BYTES unlink(48,0);Put(unlink,0,2);Put(unlink,4,++sequence);Put(unlink,20,pending);sendPacket(peer,unlink);
        const auto unlinked=readBytes(peer,48);BOOST_CHECK_EQUAL(Get(unlinked,0),4);BOOST_CHECK_EQUAL(static_cast<std::int32_t>(Get(unlinked,20)),-104);
        session.SetHostPaused(true);const auto paused=session.Snapshot().latest.time;
        submit(1,false,BYTES{0,0xc0,0xdb,255},4);
        const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(3);
        while(nlohmann::json::parse(session.Snapshot().presentation.at("HST1")).at("queued_rx").get<unsigned>()==0){
            BOOST_REQUIRE(std::chrono::steady_clock::now()<limit);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        BOOST_CHECK_EQUAL(session.Snapshot().latest.time,paused);session.SetHostPaused(false);reply(false);
        submit(1,true,{},4);const auto echoed=reply(true);BOOST_CHECK(BYTES(echoed.begin()+48,echoed.end())==BYTES({0,0xc0,0xdb,255}));
        // Exercise the SysTick/WFI timestamp precision boundary beyond 1 s at
        // 168 MHz, then prove that firmware still serves endpoint requests.
        time=1.2;session.AdvanceTo(time);
        submit(0,true,{},18,{128,6,0,1,0,0,18,0});
        const auto laterDescriptor=reply(true);BOOST_CHECK_EQUAL(laterDescriptor.size(),66);
        BOOST_CHECK_EQUAL(laterDescriptor[49],1);
        const auto state=nlohmann::json::parse(session.Snapshot().presentation.at("HST1"));BOOST_CHECK_EQUAL(state.at("dropped").get<unsigned>(),0);
        session.Stop();FD stopped{socket(AF_INET,SOCK_STREAM,0)};BOOST_CHECK_NE(connect(stopped.value,reinterpret_cast<const sockaddr*>(&address),sizeof(address)),0);
    }
}
#endif
