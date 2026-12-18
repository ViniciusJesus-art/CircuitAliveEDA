/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <sim/host_bridge.h>
#include <sim/host_bridge_uart.h>
#include <sim/host_bridge_protocols.h>
#include <sim/interactive_sim_session.h>
#include <sim/platform_runtime.h>
#include <circuitalive/circuit_snapshot.h>
#include <circuitalive/simulation_model.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <thread>
#include <mutex>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#endif

using namespace CIRCUITALIVE;
namespace
{
template<typename F> void Until(F condition)
{
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    while(!condition()){
        BOOST_REQUIRE_MESSAGE(std::chrono::steady_clock::now()<deadline,"Host Bridge timed out");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
CIRCUIT_COMPONENT Host(const std::string& model="host_uart")
{
    CIRCUIT_COMPONENT c;c.reference="HST1";c.modelFile="builtin:"+model;
    for(const auto& pin:MODEL_REPOSITORY().SelectModel(c).pins)c.pins[pin.defaultPin]="";
    return c;
}
#ifndef _WIN32
struct FD {int value=-1;~FD(){if(value>=0)close(value);}};
unsigned Port(int type)
{
    FD fd{socket(AF_INET,type,0)};BOOST_REQUIRE(fd.value>=0);sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    BOOST_REQUIRE_EQUAL(bind(fd.value,reinterpret_cast<sockaddr*>(&address),sizeof(address)),0);
    socklen_t size=sizeof(address);BOOST_REQUIRE_EQUAL(getsockname(fd.value,reinterpret_cast<sockaddr*>(&address),&size),0);return ntohs(address.sin_port);
}
sockaddr_in Address(unsigned port)
{sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);address.sin_port=htons(port);return address;}
#endif
}
BOOST_AUTO_TEST_CASE(HostBridgeCatalogValidatesTextChoicesAndSimulationOnlyModels)
{
    MODEL_REPOSITORY repository;
    for(const auto* id:{"host_uart","host_network_uart","host_usb","host_wifi"}){
        const auto c=Host(id);const auto resolved=repository.Resolve(c);BOOST_CHECK(resolved.model.simulationOnly);
        BOOST_CHECK_EQUAL(resolved.model.category,"Host Interfaces");
        const auto config=InitialModelRuntime(c,resolved);BOOST_CHECK_EQUAL(config.engine,"native");
        BOOST_CHECK(config.source.empty());
    }
    auto c=Host();c.modelParameters["endpoint"]="/dev/serial/by-id/a port with spaces";
    BOOST_CHECK_EQUAL(nlohmann::json::parse(InitialModelRuntime(c,repository.Resolve(c)).optionsJson).at("endpoint").get<std::string>(),c.modelParameters["endpoint"]);
    c.modelParameters["transport"]="arbitrary";BOOST_CHECK_THROW(repository.Resolve(c),std::runtime_error);
    c.modelParameters["transport"]="pty";c.modelParameters["endpoint"]="bad\npath";BOOST_CHECK_THROW(repository.Resolve(c),std::runtime_error);
}
BOOST_AUTO_TEST_CASE(HostBridgeQueuesAreBoundedAndUnsupportedTransportsAreExplicit)
{
    class BLOCKED final:public HOST_BACKEND
    {
    public:
        void Open(const HOST_CONNECTION_CONFIG&)override{}
        std::optional<std::vector<std::uint8_t>> Read()override{return {};}
        std::optional<std::size_t> Write(const std::uint8_t*,std::size_t)override{return {};}
        std::string State()const override{return "connected";}
        std::string Endpoint()const override{return "test";}
    };
    HOST_BRIDGE bridge;bridge.RegisterBackend("blocked",[]{return std::make_unique<BLOCKED>();});
    HOST_CONNECTION_CONFIG config;config.id="a";config.transport="blocked";config.queueBytes=256;
    auto usb=config;usb.id="usb";usb.transport="usb";
    bridge.Configure({config,usb});bridge.Activate();Until([&]{return bridge.Status()[1].state=="unavailable";});
    BOOST_CHECK(bridge.Send("a",std::vector<std::uint8_t>(256,1)));BOOST_CHECK(!bridge.Send("a",{2}));
    BOOST_CHECK_EQUAL(bridge.Status()[0].queuedTx,256);BOOST_CHECK_EQUAL(bridge.Status()[0].dropped,1);
    BOOST_CHECK(bridge.Status()[1].error.find("USB")!=std::string::npos);
    bridge.Stop();BOOST_CHECK(bridge.Empty());
    config.dataBits=9;BOOST_CHECK_THROW(bridge.Configure({config}),std::runtime_error);
}
BOOST_AUTO_TEST_CASE(HostBridgeSlipTransportsBinaryFirmwarePacketsWithoutInterpretingIp)
{
    struct DATA {std::mutex mutex;bool enabled=false,delivered=false;std::vector<std::uint8_t> outgoing;};auto shared=std::make_shared<DATA>();
    class PACKETS final:public HOST_BACKEND
    {
        std::shared_ptr<DATA> data;
    public:
        explicit PACKETS(std::shared_ptr<DATA> p):data(std::move(p)){}
        void Open(const HOST_CONNECTION_CONFIG&)override{}
        std::optional<std::vector<std::uint8_t>> Read()override{
            std::lock_guard lock(data->mutex);if(!data->enabled||data->delivered)return {};data->delivered=true;return std::vector<std::uint8_t>{0xc0,0xdb,0x55};}
        std::optional<std::size_t> Write(const std::uint8_t* bytes,std::size_t size)override{
            std::lock_guard lock(data->mutex);data->outgoing.insert(data->outgoing.end(),bytes,bytes+size);return size;}
        std::string State()const override{return "connected";}
        std::string Endpoint()const override{return "packet-test";}
    };
    HOST_INTERFACE_RUNTIME runtime;runtime.RegisterBackend("packet-test",[shared]{return std::make_unique<PACKETS>(shared);});
    PROGRAMMABLE_DEVICE_CONFIG config;config.id="u";config.engine="native";config.device="host_uart";
    config.optionsJson=R"({"transport":"packet-test","framing":"slip"})";
    config.bindings={{"VCC","vcc"},{"GND","gnd"},{"RX","rx"},{"CTS","cts"},{"TX","", "","","",0},{"RTS","", "","","",1}};
    runtime.Configure({config},{"vcc","gnd","rx","cts"});runtime.Observe(0,{3.3,0,3.3,0});
    {std::lock_guard lock(shared->mutex);shared->enabled=true;}
    Until([&]{return nlohmann::json::parse(runtime.Presentation().at("u")).at("queued_rx").get<unsigned>()==3;});
    std::vector<PROGRAMMABLE_PIN_STATE> events;
    const std::vector<std::uint8_t> encoded{0xc0,0xdb,0xdc,0xdb,0xdd,0x55,0xc0},
        wire{0xc0,0x01,0xdb,0xc0,0x02,0xdb,0x03,0xc0,0x11,0xdb,0xdc,0xdb,0xdd,0xc0};
    const double bit=1./115200,step=bit/16,start=6000*step;
    for(unsigned i=1;i<=9000;++i){const double time=i*step;bool high=true;const auto index=int(std::floor((time-start)/bit+1e-7));
        if(index>=0&&index<int(wire.size()*10)){const auto phase=index%10;high=phase==0?false:phase==9?true:!!(wire[index/10]&(1<<(phase-1)));}
        const auto next=runtime.Observe(time,{3.3,0,high?3.3:0.,0});events.insert(events.end(),next.begin(),next.end());
    }
    Until([&]{std::lock_guard lock(shared->mutex);return shared->outgoing.size()==3;});
    {std::lock_guard lock(shared->mutex);BOOST_CHECK((shared->outgoing==std::vector<std::uint8_t>{0x11,0xc0,0xdb}));}
    const auto state=nlohmann::json::parse(runtime.Presentation().at("u"));BOOST_CHECK_GT(state.at("dropped").get<unsigned>(),0);
    BOOST_CHECK_EQUAL(state.at("error").get<std::string>(),"Invalid SLIP escape");
    const auto first=std::find_if(events.begin(),events.end(),[](const auto& e){return e.pin=="TX"&&e.drive==PROGRAMMABLE_DRIVE::LOW;});BOOST_REQUIRE(first!=events.end());
    for(std::size_t frame=0;frame<encoded.size();++frame){unsigned value=0;for(unsigned i=0;i<8;++i){
        const auto time=first->time+(frame*10+i+1.5)*bit;auto drive=PROGRAMMABLE_DRIVE::HIGH;
        for(const auto& event:events)if(event.pin=="TX"&&event.time<=time)drive=event.drive;
        if(drive==PROGRAMMABLE_DRIVE::HIGH)value|=1<<i;}
        BOOST_CHECK_EQUAL(value,encoded[frame]);}
}
BOOST_AUTO_TEST_CASE(HostBridgeUartValidatesParityStopBitsAndCtsAtElectricalBoundaries)
{
    struct DATA {std::mutex mutex;bool enabled=false,delivered=false;std::vector<std::uint8_t> input,output;};
    class SERIAL final:public HOST_BACKEND
    {
        std::shared_ptr<DATA> data;
    public:
        explicit SERIAL(std::shared_ptr<DATA> p):data(std::move(p)){}
        void Open(const HOST_CONNECTION_CONFIG&)override{}
        std::optional<std::vector<std::uint8_t>> Read()override{
            std::lock_guard lock(data->mutex);if(!data->enabled||data->delivered)return {};data->delivered=true;return data->input;}
        std::optional<std::size_t> Write(const std::uint8_t* bytes,std::size_t size)override{
            std::lock_guard lock(data->mutex);data->output.insert(data->output.end(),bytes,bytes+size);return size;}
        std::string State()const override{return "connected";}
        std::string Endpoint()const override{return "serial-format-test";}
    };
    for(const bool parity:{false,true}){
        const unsigned bits=parity?5:8;const double stops=parity?1.5:2;
        const std::vector<std::uint8_t> bytes=parity?std::vector<std::uint8_t>{0x15,0x0a}:std::vector<std::uint8_t>{0xa5,0x5a};
        auto shared=std::make_shared<DATA>();shared->input=bytes;
        HOST_INTERFACE_RUNTIME runtime;runtime.RegisterBackend("format-test",[shared]{return std::make_unique<SERIAL>(shared);});
        PROGRAMMABLE_DEVICE_CONFIG config;config.id="u";config.engine="native";config.device="host_uart";
        config.optionsJson=nlohmann::json{{"transport","format-test"},{"dataBits",bits},{"parity",parity?"odd":"none"},{"stopBits",stops},{"flow","rtscts"}}.dump();
        config.bindings={{"VCC","vcc"},{"GND","gnd"},{"RX","rx"},{"CTS","cts"},{"TX","", "","","",0},{"RTS","", "","","",1}};
        runtime.Configure({config},{"vcc","gnd","rx","cts"});runtime.Observe(0,{3.3,0,3.3,3.3});
        {std::lock_guard lock(shared->mutex);shared->enabled=true;}
        Until([&]{return nlohmann::json::parse(runtime.Presentation().at("u")).at("queued_rx").get<unsigned>()==2;});
        const double period=1./115200,step=period/16,frame=1+bits+unsigned(parity)+stops,start=.005;
        std::vector<PROGRAMMABLE_PIN_STATE> events;
        for(unsigned i=1;i<=18000;++i){const double time=i*step;bool high=true;
            for(unsigned character=0;character<2;++character){const double phase=(time-start)/period-character*(frame+4);
                if(phase>=0&&phase<frame){
                    if(phase<1)high=false;
                    else if(phase<1+bits)high=!!(bytes[character]&(1<<unsigned(phase-1)));
                    else if(parity&&phase<2+bits)high=character!=0; // 0x15 has three ones, 0x0a two.
                    else high=character!=0||phase<2+bits+unsigned(parity); // Corrupt only the last stop sample.
                }
            }
            const auto next=runtime.Observe(time,{3.3,0,high?3.3:0.,time<.002?3.3:0.});events.insert(events.end(),next.begin(),next.end());
        }
        Until([&]{std::lock_guard lock(shared->mutex);return !shared->output.empty();});
        {std::lock_guard lock(shared->mutex);BOOST_REQUIRE_EQUAL(shared->output.size(),1);BOOST_CHECK_EQUAL(shared->output[0],bytes[1]);}
        const auto state=nlohmann::json::parse(runtime.Presentation().at("u"));BOOST_CHECK_EQUAL(state.at("framing_errors").get<unsigned>(),1);
        const auto first=std::find_if(events.begin(),events.end(),[](const auto& event){return event.pin=="TX"&&event.drive==PROGRAMMABLE_DRIVE::LOW;});
        BOOST_REQUIRE(first!=events.end());BOOST_CHECK_GE(first->time,.002);
        auto level=[&](double time){auto drive=PROGRAMMABLE_DRIVE::HIGH;for(const auto& event:events)if(event.pin=="TX"&&event.time<=time)drive=event.drive;return drive==PROGRAMMABLE_DRIVE::HIGH;};
        for(unsigned character=0;character<2;++character){unsigned value=0;const double when=first->time+character*frame*period;
            for(unsigned i=0;i<bits;++i)if(level(when+(i+1.5)*period))value|=1<<i;
            BOOST_CHECK_EQUAL(value,bytes[character]);if(parity)BOOST_CHECK_EQUAL(level(when+(bits+1.5)*period),character!=0);
            BOOST_CHECK(level(when+(frame-.25)*period));
        }
    }
}
#ifndef _WIN32
BOOST_AUTO_TEST_CASE(HostBridgePtysAreBidirectionalIndependentAndClosedOnStop)
{
    HOST_BRIDGE bridge;HOST_CONNECTION_CONFIG a;a.id="a";auto b=a;b.id="b";
    b.dataBits=5;b.parity="odd";b.stopBits=1.5;b.baud=12345; // Electrical framing is independent of raw PTY transport.
    bridge.Configure({a,b});BOOST_CHECK(bridge.Status()[0].endpoint.empty());bridge.Activate();
    Until([&]{return !bridge.Status()[0].endpoint.empty()&&!bridge.Status()[1].endpoint.empty();});
    const auto name=bridge.Status()[0].endpoint;BOOST_CHECK(name!=bridge.Status()[1].endpoint);
    FD peer{open(name.c_str(),O_RDWR|O_NOCTTY|O_NONBLOCK)};BOOST_REQUIRE(peer.value>=0);
    const std::vector<std::uint8_t> bytes{0,255,0x13,10,0xa5};BOOST_REQUIRE_EQUAL(write(peer.value,bytes.data(),bytes.size()),int(bytes.size()));
    bridge.Pause(true);Until([&]{return bridge.Status()[0].queuedRx==bytes.size();});
    BOOST_CHECK(bridge.Receive("b").empty());bridge.Pause(false);BOOST_CHECK(bridge.Receive("a")==bytes);
    BOOST_REQUIRE(bridge.Send("a",bytes));std::vector<std::uint8_t> output;
    Until([&]{std::uint8_t data[32];const auto n=read(peer.value,data,sizeof(data));if(n>0)output.insert(output.end(),data,data+n);return output.size()==bytes.size();});
    BOOST_CHECK(output==bytes);bridge.Stop();BOOST_CHECK(!std::filesystem::exists(name));
}
BOOST_AUTO_TEST_CASE(HostBridgeTcpServerAndClientExchangeOpaqueApplicationData)
{
    HOST_BRIDGE server,client;HOST_CONNECTION_CONFIG s;s.id="s";s.transport="tcp-server";s.port=Port(SOCK_STREAM);
    server.Configure({s});server.Activate();Until([&]{return server.Status()[0].state=="listening";});
    auto c=s;c.id="c";c.transport="tcp-client";client.Configure({c});client.Activate();
    Until([&]{return client.Status()[0].state=="connected"&&server.Status()[0].state=="connected";});
    const std::string request="GET /firmware HTTP/1.0\r\n\r\n",reply="HTTP/1.0 200 OK\r\nContent-Length: 2\r\n\r\nOK";
    client.Send("c",{request.begin(),request.end()});std::string got;
    Until([&]{const auto bytes=server.Receive("s");got.append(bytes.begin(),bytes.end());return got==request;});
    server.Send("s",{reply.begin(),reply.end()});got.clear();
    Until([&]{const auto bytes=client.Receive("c");got.append(bytes.begin(),bytes.end());return got==reply;});
    client.Stop();Until([&]{return server.Status()[0].state=="retrying";});
    BOOST_CHECK(server.Status()[0].error.find("disconnected")!=std::string::npos);
}
BOOST_AUTO_TEST_CASE(HostBridgeUdpPreservesDatagramBoundaries)
{
    FD peer{socket(AF_INET,SOCK_DGRAM,0)};auto local=Address(0);BOOST_REQUIRE_EQUAL(bind(peer.value,reinterpret_cast<sockaddr*>(&local),sizeof(local)),0);
    socklen_t length=sizeof(local);getsockname(peer.value,reinterpret_cast<sockaddr*>(&local),&length);fcntl(peer.value,F_SETFL,O_NONBLOCK);
    HOST_CONNECTION_CONFIG c;c.id="udp";c.transport="udp";c.port=ntohs(local.sin_port);c.localPort=Port(SOCK_DGRAM);
    HOST_BRIDGE bridge;bridge.Configure({c});bridge.Activate();Until([&]{return bridge.Status()[0].state=="connected";});
    auto destination=Address(c.localPort);
    BOOST_REQUIRE_EQUAL(sendto(peer.value,"one",3,0,reinterpret_cast<sockaddr*>(&destination),sizeof(destination)),3);
    BOOST_REQUIRE_EQUAL(sendto(peer.value,"second",6,0,reinterpret_cast<sockaddr*>(&destination),sizeof(destination)),6);
    Until([&]{return bridge.Status()[0].queuedRx==9;});
    const auto one=bridge.ReceivePacket("udp"),two=bridge.ReceivePacket("udp");
    BOOST_REQUIRE(one);BOOST_REQUIRE(two);
    BOOST_CHECK_EQUAL(std::string(one->begin(),one->end()),"one");BOOST_CHECK_EQUAL(std::string(two->begin(),two->end()),"second");
    bridge.Send("udp",{'o','k'});std::string output;
    Until([&]{char bytes[16];const auto n=recv(peer.value,bytes,sizeof(bytes),0);if(n>0)output.assign(bytes,bytes+n);return output=="ok";});
    BOOST_REQUIRE_EQUAL(sendto(peer.value,"",0,0,reinterpret_cast<sockaddr*>(&destination),sizeof(destination)),0);
    std::optional<std::vector<std::uint8_t>> empty;
    Until([&]{empty=bridge.ReceivePacket("udp");return empty.has_value();});BOOST_CHECK(empty->empty());
}
BOOST_AUTO_TEST_CASE(HostBridgeRealStm32HalUartCommunicatesWithAnExternalPtyPeer)
{
    CIRCUIT_COMPONENT mcu;mcu.reference="U1";mcu.libraryId="MCU_ST_STM32F1:STM32F103C8Tx";
    mcu.resources["firmware"]={PathUtf8(std::filesystem::path(CIRCUITALIVE_TEST_STM32_DATA)/"f103-io.elf"),"auto",0};
    std::string marker;
    for(const auto& pin:MODEL_REPOSITORY().SelectModel(mcu).pins){auto& node=mcu.pins[pin.defaultPin];
        if(pin.label=="VDD"||pin.label=="VDDA")node="supply";
        if(pin.label=="VSS"||pin.label=="VSSA"||pin.label=="BOOT0")node="0";
        if(pin.label=="PA9")node="from_mcu";if(pin.label=="PA10")node="to_mcu";
        if(pin.label=="PB8"){node="done";marker=pin.defaultPin;}}
    auto host=Host();host.pins={{"1","supply"},{"2","0"},{"3","to_mcu"},{"4","from_mcu"},{"5",""},{"6",""}};
    auto circuit=BuildCircuitSnapshot({{"V1","Simulation_SPICE:VDC","3.3",{{"1","supply"},{"2","0"}}},mcu,host});
    circuit.config.step=circuit.config.maxStep=.5e-6;circuit.config.horizon=.05;
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(circuit.netlist,circuit.config);session.AdvanceTo(.00001);
    std::string path;
    Until([&]{const auto snapshot=session.Snapshot();const auto state=nlohmann::json::parse(snapshot.presentation.at("HST1"));path=state.value("endpoint","");return !path.empty();});
    FD peer{open(path.c_str(),O_RDWR|O_NOCTTY|O_NONBLOCK)};BOOST_REQUIRE(peer.value>=0);
    unsigned i=1;bool received=false;
    for(;i<=100&&!received;++i){session.AdvanceTo(i*.0001);std::uint8_t bytes[16];const auto n=read(peer.value,bytes,sizeof(bytes));
        if(n>0){BOOST_CHECK_EQUAL(n,1);BOOST_CHECK_EQUAL(bytes[0],0xa5);received=true;}}
    BOOST_REQUIRE(received);const std::uint8_t response=0x69;BOOST_REQUIRE_EQUAL(write(peer.value,&response,1),1);
    for(unsigned j=0;j<15;++j,++i)session.AdvanceTo(i*.0001);
    const auto snapshot=session.Snapshot();const auto signal="v("+circuit.pinNodes[1].at(marker)+")";
    const auto found=std::find(circuit.config.signals.begin(),circuit.config.signals.end(),signal);BOOST_REQUIRE(found!=circuit.config.signals.end());
    BOOST_CHECK_GT(snapshot.latest.values[found-circuit.config.signals.begin()],3.);
    session.SetHostPaused(true);const auto before=session.Snapshot().latest.time;BOOST_REQUIRE_EQUAL(write(peer.value,&response,1),1);
    Until([&]{return nlohmann::json::parse(session.Snapshot().presentation.at("HST1")).at("queued_rx").get<unsigned>()==1;});
    BOOST_CHECK_EQUAL(session.Snapshot().latest.time,before);session.Stop();BOOST_CHECK(!std::filesystem::exists(path));
}
BOOST_AUTO_TEST_CASE(HostBridgeHttpResponseIsProducedByStm32FirmwareAndReadByARealTcpClient)
{
    CIRCUIT_COMPONENT mcu;mcu.reference="U1";mcu.libraryId="MCU_ST_STM32F1:STM32F103C8Tx";
    mcu.resources["firmware"]={PathUtf8(std::filesystem::path(CIRCUITALIVE_TEST_STM32_DATA).parent_path()/"host_bridge/stm32f103-http.hex"),"auto",0};
    for(const auto& pin:MODEL_REPOSITORY().SelectModel(mcu).pins){auto& node=mcu.pins[pin.defaultPin];
        if(pin.label=="VDD"||pin.label=="VDDA")node="supply";
        if(pin.label=="VSS"||pin.label=="VSSA"||pin.label=="BOOT0")node="0";
        if(pin.label=="PA9")node="from_mcu";
        if(pin.label=="PA10")node="to_mcu";
    }
    auto host=Host("host_network_uart");const unsigned port=Port(SOCK_STREAM);host.modelParameters["port"]=std::to_string(port);
    host.pins={{"1","supply"},{"2","0"},{"3","to_mcu"},{"4","from_mcu"},{"5",""},{"6",""}};
    auto circuit=BuildCircuitSnapshot({{"V1","Simulation_SPICE:VDC","3.3",{{"1","supply"},{"2","0"}}},mcu,host});
    circuit.config.step=circuit.config.maxStep=.5e-6;circuit.config.horizon=.1;circuit.config.historyCapacity=256;
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(circuit.netlist,circuit.config);session.AdvanceTo(.00001);
    Until([&]{return nlohmann::json::parse(session.Snapshot().presentation.at("HST1")).value("state","")=="listening";});
    FD peer{socket(AF_INET,SOCK_STREAM,0)};const auto destination=Address(port);
    BOOST_REQUIRE_EQUAL(connect(peer.value,reinterpret_cast<const sockaddr*>(&destination),sizeof(destination)),0);fcntl(peer.value,F_SETFL,O_NONBLOCK);
    const std::string request="GET / HTTP/1.0\r\n\r\n";BOOST_REQUIRE_EQUAL(send(peer.value,request.data(),request.size(),0),int(request.size()));
    std::string response;
    for(unsigned i=1;i<=200&&response.find("Hello from simulated STM32F103!\n")==std::string::npos;++i){
        session.AdvanceTo(i*.0002);char bytes[4096];const auto count=recv(peer.value,bytes,sizeof(bytes),0);
        if(count>0)response.append(bytes,bytes+count);
    }
    BOOST_CHECK_MESSAGE(response.starts_with("HTTP/1.0 200 OK\r\n"),response);
    BOOST_CHECK_MESSAGE(response.find("Hello from simulated STM32F103!\n")!=std::string::npos,response);
    const auto state=nlohmann::json::parse(session.Snapshot().presentation.at("HST1"));BOOST_CHECK_GE(state.at("tx").get<unsigned>(),116);
    BOOST_CHECK_EQUAL(state.at("dropped").get<unsigned>(),0);BOOST_CHECK_EQUAL(state.at("framing_errors").get<unsigned>(),0);
}
#endif
