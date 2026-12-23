/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <circuitalive/circuit_snapshot.h>
#include <circuitalive/simulation_model.h>
#include <sim/host_bridge_access.h>
#include <sim/host_bridge_network.h>
#include <sim/host_network_policy.h>
#include <sim/host_bridge_uart.h>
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
using JSON=nlohmann::json;
HOST_CONNECTION_CONFIG Nat(){HOST_CONNECTION_CONFIG c;c.id="ETH1";c.transport="nat";c.port=8080;c.localPort=80;return c;}
#ifndef _WIN32
struct FD{int value=-1;~FD(){if(value>=0)close(value);}};
sockaddr_in Address(unsigned port){sockaddr_in a{};a.sin_family=AF_INET;a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);a.sin_port=htons(port);return a;}
unsigned FreePort(){FD fd{socket(AF_INET,SOCK_STREAM,0)};BOOST_REQUIRE(fd.value>=0);auto a=Address(0);
    BOOST_REQUIRE_EQUAL(bind(fd.value,reinterpret_cast<sockaddr*>(&a),sizeof(a)),0);socklen_t size=sizeof(a);
    BOOST_REQUIRE_EQUAL(getsockname(fd.value,reinterpret_cast<sockaddr*>(&a),&size),0);return ntohs(a.sin_port);}
#endif
}
BOOST_AUTO_TEST_CASE(HostEthernetPermissionIncludesForwardingAndOutboundScope)
{
    auto c=Nat();BOOST_CHECK_NO_THROW(HOST_BRIDGE::Validate(c));
    const auto grant=HOST_BRIDGE::AccessKey(c);c.contextJson=R"({"options":{"outbound":1}})";
    BOOST_CHECK_NE(HOST_BRIDGE::AccessKey(c),grant);
    BOOST_CHECK_THROW(ValidateHostAccess({c},{grant}),std::runtime_error);
    for(const auto* options:{R"({"outbound":2})",R"({"guestIp":"127.0.0.1"})",R"({"guestIp":"10.0.2.2"})",R"({"forwardProtocol":"exec"})"}){
        c.contextJson=JSON{{"options",JSON::parse(options)}}.dump();BOOST_CHECK_THROW(HOST_BRIDGE::Validate(c),std::runtime_error);}
    c=Nat();c.address="0.0.0.0";BOOST_CHECK_THROW(HOST_BRIDGE::Validate(c),std::runtime_error);
    c=Nat();c.localPort=0;BOOST_CHECK_THROW(HOST_BRIDGE::Validate(c),std::runtime_error);
    CIRCUIT_COMPONENT host;host.reference="H1";host.modelFile="builtin:host_ethernet";
    for(const auto& pin:MODEL_REPOSITORY().SelectModel(host).pins)host.pins[pin.defaultPin]="";
    const auto resolved=MODEL_REPOSITORY().Resolve(host);BOOST_REQUIRE(resolved.model.runtime);
    BOOST_CHECK(resolved.model.simulationOnly);const auto config=InitialModelRuntime(host,resolved);
    const auto requests=HostConnectionRequests({config});BOOST_REQUIRE_EQUAL(requests.size(),1);BOOST_CHECK_EQUAL(requests[0].port,8080);
    BOOST_CHECK_EQUAL(requests[0].localPort,80);BOOST_CHECK(HostConnectionRequests({}).empty());
}
BOOST_AUTO_TEST_CASE(HostEthernetUdpForwardingCannotOpenOtherDestinations)
{
    using BYTES=std::vector<std::uint8_t>;
    auto packet=[](std::array<std::uint8_t,4> source,std::array<std::uint8_t,4> target,unsigned from,unsigned to){
        BYTES b(42,0);b[12]=8;b[14]=0x45;b[17]=28;b[23]=17;
        std::copy(source.begin(),source.end(),b.begin()+26);std::copy(target.begin(),target.end(),b.begin()+30);
        b[34]=from>>8;b[35]=from&255;b[36]=to>>8;b[37]=to&255;b[39]=8;return b;};
    const std::array<std::uint8_t,4> guest={10,0,2,15},gateway={10,0,2,2},external={192,0,2,1};
    const auto incoming=packet(gateway,guest,54321,7),reply=packet(guest,gateway,7,54321);
    HOST_UDP_FORWARD_POLICY isolated(guest,7,false),outbound(guest,7,true);
    BOOST_CHECK(!isolated.Allows(reply,0));isolated.Observe(incoming,0);outbound.Observe(incoming,0);
    BOOST_CHECK(isolated.Allows(reply,0));BOOST_CHECK(outbound.Allows(reply,0));
    BOOST_CHECK(!isolated.Allows(packet(guest,gateway,7,54322),0));BOOST_CHECK(!outbound.Allows(packet(guest,gateway,7,54322),0));
    BOOST_CHECK(!isolated.Allows(packet(guest,external,7,54321),0));BOOST_CHECK(outbound.Allows(packet(guest,external,7,54321),0));
    BOOST_CHECK(!outbound.Allows(packet(guest,{127,0,0,1},7,54321),0));
    BOOST_CHECK(!outbound.Allows(packet(guest,{0,0,0,0},7,54321),0));
    BOOST_CHECK(!isolated.Allows(reply,30000000001LL));
    for(unsigned position:{12u,14u,17u,20u,23u,26u,35u,37u,39u}){
        auto invalid=reply;invalid[position]^=1;BOOST_CHECK(!isolated.Allows(invalid,0));
    }
    for(unsigned size:{0u,13u,20u,33u,41u})BOOST_CHECK(!isolated.Allows(BYTES(reply.begin(),reply.begin()+size),0));
    BOOST_CHECK(isolated.Allows(packet({0,0,0,0},{255,255,255,255},68,67),0));
    BOOST_CHECK(!isolated.Allows(packet(guest,external,68,67),0));
}
#ifndef _WIN32
BOOST_AUTO_TEST_CASE(Stm32EthernetRealHalAndLwipReachHostTcpHttpAndUdp)
{
    // The optional dependency is not needed for CPU/peripheral/USB/TAP tests.
    {auto probe=CreateNatBackend();auto c=Nat();c.port=FreePort();try{probe->Open(c);}catch(const std::runtime_error& e){
        if(std::string(e.what()).find("requires libslirp")!=std::string::npos){BOOST_TEST_MESSAGE("Skipping optional NAT integration: "<<e.what());return;}throw;}}
    for(int fixture:{0,1,2})BOOST_TEST_CONTEXT(fixture){
        const bool udp=fixture==1,physical=fixture==2;
        const unsigned port=FreePort();
        CIRCUIT_COMPONENT mcu;mcu.reference="U1";mcu.libraryId="MCU_ST_STM32F4:STM32F427VITx";
        mcu.resources["firmware"]={PathUtf8(std::filesystem::path(CIRCUITALIVE_TEST_STM32_DATA).parent_path()/"stm32_ethernet/f427-ethernet.elf"),"auto",0};
        mcu.modelParameters["sample_period"]="20u";
        const std::map<std::string,std::string> routes={{"PA1","REF_CLK"},{"PA2","MDIO"},{"PC1","MDC"},{"PA7","CRS_DV"},{"PC4","RXD0"},{"PC5","RXD1"},{"PB11","TX_EN"},{"PB12","TXD0"},{"PB13","TXD1"}};
        for(const auto& pin:MODEL_REPOSITORY().SelectModel(mcu).pins){auto& node=mcu.pins[pin.defaultPin];
            if(pin.label=="VDD"||pin.label=="VDDA"||pin.label=="VREF+"||pin.label=="VBAT")node="supply";
            if(pin.label=="VSS"||pin.label=="VSSA"||pin.label=="BOOT0")node="0";
            if(const auto it=routes.find(pin.label);it!=routes.end())node=it->second;
        }
        CIRCUIT_COMPONENT host;host.reference="HST1";
        if(physical)host.libraryId="Interface_Ethernet:LAN8742A";else host.modelFile="builtin:host_ethernet";
        host.modelParameters={{"port",std::to_string(port)},{"guest_port",udp?"7":"80"},{"forward_protocol",udp?"udp":"tcp"}};
        if(physical)
        {
            const std::map<std::string,std::string> pads={{"1","supply"},{"9","supply"},{"19","supply"},{"25","0"},{"15","supply"},{"10","0"},
                {"14","REF_CLK"},{"12","MDIO"},{"13","MDC"},{"11","CRS_DV"},{"8","RXD0"},{"7","RXD1"},{"16","TX_EN"},{"17","TXD0"},{"18","TXD1"}};
            for(const auto& pin:MODEL_REPOSITORY().SelectModel(host).pins)
                host.pins[pin.defaultPin]=pads.contains(pin.defaultPin)?pads.at(pin.defaultPin):"";
        }
        else for(const auto& pin:MODEL_REPOSITORY().SelectModel(host).pins)host.pins[pin.defaultPin]=pin.label=="VCC"?"supply":pin.label=="GND"?"0":pin.label;
        auto circuit=BuildCircuitSnapshot({{"V1","Simulation_SPICE:VDC","3.3",{{"1","supply"},{"2","0"}}},mcu,host});
        circuit.config.step=circuit.config.maxStep=20e-6;circuit.config.horizon=1;circuit.config.historyCapacity=128;
        INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);BOOST_CHECK_THROW(session.Configure(circuit.netlist,circuit.config),std::runtime_error);
        circuit.config.hostAccessGrants=HostAccessGrantsFor(HostConnectionRequests(circuit.config.programmableDevices));session.Configure(circuit.netlist,circuit.config);
        double time=0;auto advance=[&]{time+=.0002;session.AdvanceTo(time);};
        auto until=[&](auto condition){const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(60);
            while(!condition()){BOOST_REQUIRE_MESSAGE(std::chrono::steady_clock::now()<end&&time<.3,"Ethernet worker timeout at "<<time<<": "<<JSON(session.Snapshot().presentation).dump());advance();}};
        until([&]{const auto p=session.Snapshot().presentation;if(!p.contains("HST1"))return false;const auto h=JSON::parse(p.at("HST1"));
            return h.value("state","")=="connected"&&p.contains("U1")&&JSON::parse(p.at("U1")).at("ethernet").value("txDescriptor",0u)!=0;});
        const auto address=Address(port);FD peer{socket(AF_INET,udp?SOCK_DGRAM:SOCK_STREAM,0)};BOOST_REQUIRE(peer.value>=0);
        BOOST_REQUIRE_EQUAL(connect(peer.value,reinterpret_cast<const sockaddr*>(&address),sizeof(address)),0);fcntl(peer.value,F_SETFL,O_NONBLOCK);
        const std::string request=udp?std::string("\x00\xc0\xdb\xffHello",9):"GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
        BOOST_REQUIRE_EQUAL(send(peer.value,request.data(),request.size(),MSG_NOSIGNAL),std::ptrdiff_t(request.size()));
        std::string response;until([&]{char buffer[4096];const auto n=recv(peer.value,buffer,sizeof(buffer),0);if(n>0)response.append(buffer,n);
            return udp?response==request:response.find("CircuitAlive STM32F427 lwIP HTTP\r\n")!=std::string::npos;});
        if(!udp)BOOST_CHECK(response.starts_with("HTTP/1.1 200 OK\r\n"));
        const auto state=JSON::parse(session.Snapshot().presentation.at("HST1"));BOOST_CHECK_EQUAL(state.value("dropped",1u),0);
        BOOST_CHECK_EQUAL(state.value("protocol",""),"ethernet-rmii");BOOST_CHECK_EQUAL(state.value("controller",""),"U1");
        if(udp){session.SetHostPaused(true);const auto stoppedAt=session.Snapshot().latest.time;
            BOOST_REQUIRE_EQUAL(send(peer.value,request.data(),request.size(),0),std::ptrdiff_t(request.size()));
            const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(3);
            while(JSON::parse(session.Snapshot().presentation.at("HST1")).value("queued_rx",0u)==0){BOOST_REQUIRE(std::chrono::steady_clock::now()<end);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
            BOOST_CHECK_EQUAL(session.Snapshot().latest.time,stoppedAt);session.SetHostPaused(false);response.clear();
            until([&]{char b[128];const auto n=recv(peer.value,b,sizeof(b),0);if(n>0)response.append(b,n);return response==request;});
        }
        session.Stop();if(!udp){FD stopped{socket(AF_INET,SOCK_STREAM,0)};BOOST_CHECK_NE(connect(stopped.value,reinterpret_cast<const sockaddr*>(&address),sizeof(address)),0);}
    }
}
#endif
