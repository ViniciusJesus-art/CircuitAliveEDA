/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifdef _WIN32
#include <sim/arduino_socket.h>
#endif
#include <boost/test/unit_test.hpp>
#include <circuitalive/circuit_snapshot.h>
#include <circuitalive/simulation_model.h>
#include <circuitalive/session_runner.h>
#include <sim/arduino_programmer.h>
#include <sim/arduino_firmware.h>
#include <circuitalive/arduino_integration.h>
#include <sim/host_bridge_access.h>
#include <sim/host_bridge_arduino.h>
#include <sim/programmable_runtime.h>
#include <nlohmann/json.hpp>
#include <fstream>
#include <thread>
#include <random>
#include <sim/platform_runtime.h>
#include <sim/interactive_sim_protocol.h>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>
#endif

using namespace CIRCUITALIVE;
namespace
{
PROGRAMMABLE_DEVICE_CONFIG Uno()
{
    PROGRAMMABLE_DEVICE_CONFIG d;d.id="A1";d.device="atmega328p";d.pins={"VCC","GND","RESET","PB5"};
    std::ifstream source(CIRCUITALIVE_TEST_AVR_RUNTIME);d.source.assign(std::istreambuf_iterator<char>(source),{});
    d.firmware.assign(32768,255);
    // LDI r16,32; OUT DDRB,r16; OUT PORTB,r16; RJMP -1.
    const std::vector<std::uint8_t> code={0x00,0xe2,0x04,0xb9,0x05,0xb9,0xff,0xcf};
    std::copy(code.begin(),code.end(),d.firmware.begin());
    d.optionsJson=R"({"arduinoBoard":"uno","arduinoIde":1,"supplyMin":1.8,"supplyMax":5.5})";return d;
}
const std::vector<PROGRAMMABLE_PIN_INPUT> POWER={{"A1","VCC",5},{"A1","GND",0},{"A1","RESET",5}};
PROGRAMMABLE_DRIVE Led(const PROGRAMMABLE_RUNTIME& r)
{
    for(const auto& pin:r.States())if(pin.pin=="PB5")return pin.drive;
    return PROGRAMMABLE_DRIVE::HIGH_IMPEDANCE;
}
}
BOOST_AUTO_TEST_SUITE(ArduinoProgramming)
namespace
{
struct ARDUINO_FILES
{
    std::filesystem::path root=std::filesystem::temp_directory_path()/
        ("circuitalive-arduino-"+std::to_string(ProcessId())+"-"+std::to_string(std::random_device{}()));
    ARDUINO_FILES(){if(!std::filesystem::create_directory(root))throw std::runtime_error("Test directory collision");}
    ~ARDUINO_FILES(){std::error_code error;std::filesystem::remove_all(root,error);}
};
}
BOOST_FIXTURE_TEST_CASE(SavedFirmwareIsPerBoardRestoredAndNeverOverwritesTheOriginal,ARDUINO_FILES)
{
    CIRCUIT_COMPONENT uno{"A1","MCU_Module:Arduino_UNO_R3","Arduino_UNO_R3",{}};
    for(const auto& pin:MODEL_REPOSITORY().SelectModel(uno).pins)uno.pins.try_emplace(pin.defaultPin,"");
    uno.projectDirectory=PathUtf8(root);uno.identity="sheet/board-one";
    const auto first=ArduinoFirmwarePath(uno.projectDirectory,uno.identity);
    const auto second=ArduinoFirmwarePath(uno.projectDirectory,"sheet/board-two");
    auto image=Uno().firmware;
    BOOST_CHECK(first!=second);BOOST_CHECK(!std::filesystem::exists(first));
    std::vector<std::uint8_t> absent;BOOST_CHECK(!LoadArduinoFirmware(first,absent));
    std::ofstream(root/"original.hex")<<":00000001FF\n";
    SaveArduinoFirmware(first,image);
    auto model=MODEL_REPOSITORY().Resolve(uno);
    auto restored=InitialModelRuntime(uno,model);
    BOOST_CHECK(restored.firmware==image);
    BOOST_CHECK(!nlohmann::json::parse(restored.optionsJson).at("waitForUpload").get<bool>());
    uno.reference="A99";BOOST_CHECK(InitialModelRuntime(uno,model).firmware==image); // Reference renumbering is harmless.
    image[0]^=0x20;SaveArduinoFirmware(second,image);
    BOOST_CHECK(InitialModelRuntime(uno,model).firmware!=image);
    BOOST_CHECK_THROW(SaveArduinoFirmware(first,{1,2,3}),std::runtime_error);
    std::vector<std::uint8_t> original;BOOST_REQUIRE(LoadArduinoFirmware(first,original));
    BOOST_CHECK(original==restored.firmware);
    ARDUINO_PROGRAMMER interrupted([&](const std::string& op,const auto& data){
        if(op=="begin")return original;
        if(op=="commit")SaveArduinoFirmware(first,data);
        return std::vector<std::uint8_t>{};});
    interrupted.Input({0x50,0x20,0x64,0,2,'F',0,0,0x20});interrupted.Disconnect();
    BOOST_REQUIRE(LoadArduinoFirmware(first,original));BOOST_CHECK(original==restored.firmware);
    std::ifstream source(root/"original.hex");std::string line;std::getline(source,line);BOOST_CHECK_EQUAL(line,":00000001FF");
    std::ofstream(first,std::ios::binary)<<"truncated";
    BOOST_CHECK_THROW(InitialModelRuntime(uno,model),std::runtime_error);
#ifndef _WIN32
    std::filesystem::remove(first);std::filesystem::create_symlink(root/"original.hex",first);
    BOOST_CHECK_THROW(SaveArduinoFirmware(first,image),std::runtime_error);
    BOOST_CHECK_THROW(LoadArduinoFirmware(first,original),std::runtime_error);
#endif
}
BOOST_FIXTURE_TEST_CASE(ArduinoSketchbookDetectionRemembersManualChoicesAndHandlesConflicts,ARDUINO_FILES)
{
    BOOST_CHECK(FindArduinoSketchbook(root).empty());
    const auto manual=root/"User sketches";std::filesystem::create_directory(manual);
    RememberArduinoSketchbook(root,manual);BOOST_CHECK(std::filesystem::equivalent(FindArduinoSketchbook(root),manual));
    // Normalization can also expand Windows short (8.3) temporary paths.
    const auto configured=root/"Configured sketches"/".";std::filesystem::create_directories(configured);
    std::filesystem::create_directory(root/".arduinoIDE");
    const auto config=root/".arduinoIDE/arduino-cli.yaml";
    std::ofstream(config)<<"directories:\n  user: '"<<PathUtf8(configured)<<"'\n";
    BOOST_CHECK(std::filesystem::equivalent(FindArduinoSketchbook(root),configured));
    std::ofstream(config)<<nlohmann::json{{"directories",{{"user",PathUtf8(manual)}}}};
    BOOST_CHECK(std::filesystem::equivalent(FindArduinoSketchbook(root),manual));
    const auto flat=root/".var/app/cc.arduino.IDE2/.arduinoIDE";
    std::filesystem::create_directories(flat);
    std::ofstream(flat/"arduino-cli.yaml")<<"directories:\n  user: "<<PathUtf8(configured)<<"\n";
    // A manual choice resolves multiple installations and persists across starts.
    BOOST_CHECK(std::filesystem::equivalent(FindArduinoSketchbook(root),manual));
    std::filesystem::remove(root/".circuitalive/arduino-integration.json");
    BOOST_CHECK(FindArduinoSketchbook(root).empty());
    std::filesystem::remove(config);
    BOOST_CHECK(std::filesystem::equivalent(FindArduinoSketchbook(root),configured));
}
BOOST_FIXTURE_TEST_CASE(ArduinoIntegrationIsPersistentRepairableAndProtectsUnrelatedPlatforms,ARDUINO_FILES)
{
    const auto book=root/"sketchbook",assets=root/"trusted";
    std::filesystem::create_directory(book);std::filesystem::create_directory(assets);
    std::ofstream(assets/"boards.txt")<<"uno.name=Test Uno\n";
    std::ofstream(assets/"platform.txt")<<"name=Test platform\n";
    const auto helper=assets/"discovery";std::ofstream(helper)<<"trusted helper";
    BOOST_CHECK(!ArduinoIntegrationCurrent(book,assets,helper));
    InstallArduinoIntegration(book,assets,helper);
    BOOST_CHECK(ArduinoIntegrationCurrent(book,assets,helper));
    RememberArduinoSketchbook(root,book);BOOST_CHECK(FindArduinoSketchbook(root)==book);
    std::ofstream(book/"hardware/circuitalive/avr/platform.txt")<<"incomplete";
    BOOST_CHECK(!ArduinoIntegrationCurrent(book,assets,helper));
    InstallArduinoIntegration(book,assets,helper);BOOST_CHECK(ArduinoIntegrationCurrent(book,assets,helper));
    std::filesystem::remove(book/"hardware/circuitalive/avr/circuitalive-platform.txt");
    BOOST_CHECK_THROW(InstallArduinoIntegration(book,assets,helper),std::runtime_error);
}
BOOST_AUTO_TEST_CASE(Stk500HandlesFragmentsVerificationProtectedBootAndAbort)
{
    std::vector<std::uint8_t> flash(32768,255);flash[32767]=0x42;unsigned commits=0,aborts=0;
    ARDUINO_PROGRAMMER programmer([&](const std::string& op,const auto& image)
    {if(op=="begin")return flash;if(op=="commit"){flash=image;++commits;}if(op=="abort")++aborts;return std::vector<std::uint8_t>{};});
    BOOST_CHECK(programmer.Input({0x30}).empty());BOOST_CHECK(programmer.Input({0x20})==std::vector<std::uint8_t>({0x14,0x10}));
    BOOST_CHECK(programmer.Input({0x75,0x20})==std::vector<std::uint8_t>({0x14,0x1e,0x95,0x0f,0x10}));
    programmer.Input({0x50,0x20,0x55,0,0,0x20});
    BOOST_CHECK(programmer.Input({0x64,0,4,'F',1,0x20}).empty());
    BOOST_CHECK(programmer.Input({3,4,0x20})==std::vector<std::uint8_t>({0x14,0x10}));
    BOOST_CHECK_EQUAL(flash[0],255); // An incomplete upload never changes the running image.
    programmer.Input({0x55,0,0,0x20});
    BOOST_CHECK(programmer.Input({0x74,0,4,'F',0x20})==std::vector<std::uint8_t>({0x14,1,0x20,3,4,0x10}));
    programmer.Input({0x55,0,0x3f,0x20}); // 0x7e00: reserved Uno bootloader page.
    BOOST_CHECK(programmer.Input({0x64,0,2,'F',0,0,0x20})==std::vector<std::uint8_t>({0x14,0x11}));
    programmer.Input({0x51,0x20});BOOST_CHECK_EQUAL(commits,1);BOOST_CHECK_EQUAL(flash[0],1);BOOST_CHECK_EQUAL(flash.back(),0x42);
    programmer.Input({0x50,0x20,0x52,0x20});programmer.Disconnect();
    BOOST_CHECK_EQUAL(aborts,1);BOOST_CHECK_EQUAL(flash[0],1);
    BOOST_CHECK_THROW(programmer.Input(std::vector<std::uint8_t>(8193)),std::runtime_error);
}
BOOST_AUTO_TEST_CASE(ProgrammingChangesLiveFirmwareAtTheFrontierAndSessionResetRestoresTheFile)
{
    PROGRAMMABLE_RUNTIME runtime;runtime.Configure({Uno()});runtime.AdvanceTo(20e-6,POWER);
    BOOST_CHECK(Led(runtime)==PROGRAMMABLE_DRIVE::HIGH);
    auto image=runtime.ProgramFirmware("A1","begin");runtime.AdvanceTo(40e-6,POWER);
    BOOST_CHECK(Led(runtime)==PROGRAMMABLE_DRIVE::HIGH_IMPEDANCE);
    image[4]=0x15;image[5]=0xb8; // OUT PORTB,r1 (reset value zero).
    runtime.ProgramFirmware("A1","commit",image);runtime.AdvanceTo(60e-6,POWER);
    BOOST_CHECK(Led(runtime)==PROGRAMMABLE_DRIVE::LOW);
    runtime.ProgramFirmware("A1","begin");runtime.ProgramFirmware("A1","abort");runtime.AdvanceTo(80e-6,POWER);
    BOOST_CHECK(Led(runtime)==PROGRAMMABLE_DRIVE::LOW);
    runtime.Reset();runtime.AdvanceTo(20e-6,POWER);BOOST_CHECK(Led(runtime)==PROGRAMMABLE_DRIVE::HIGH);
    auto chip=Uno();chip.optionsJson="{}";runtime.Configure({chip});
    BOOST_CHECK_THROW(runtime.ProgramFirmware("A1","begin"),std::runtime_error);
}
BOOST_AUTO_TEST_CASE(BoardUploadIsEnabledByDefaultAndDoesNotGiveBareChipsHostConnections)
{
    CIRCUIT_COMPONENT uno{"A1","MCU_Module:Arduino_UNO_R3","Arduino_UNO_R3",{}};
    for(const auto& pin:MODEL_REPOSITORY().SelectModel(uno).pins)uno.pins.try_emplace(pin.defaultPin,"");
    uno.modelParameters["arduino_ide"]="0";
    BOOST_CHECK_THROW(InitialModelRuntime(uno,MODEL_REPOSITORY().Resolve(uno)),std::runtime_error);
    uno.modelParameters.clear();
    auto board=InitialModelRuntime(uno,MODEL_REPOSITORY().Resolve(uno));
    BOOST_CHECK(nlohmann::json::parse(board.optionsJson).at("waitForUpload").get<bool>());
    PROGRAMMABLE_RUNTIME runtime;runtime.Configure({board});runtime.AdvanceTo(.01,{}); // Blank board waits instead of executing 0xffff.
    BOOST_CHECK(HostConnectionRequests({board}).empty()); // OS requests arise only from the board bridge in a snapshot.
    CIRCUIT_COMPONENT chip{"U1","MCU_Microchip_ATmega:ATmega328P-P","ATmega328P",{}};
    BOOST_CHECK_THROW(InitialModelRuntime(chip,MODEL_REPOSITORY().Resolve(chip)),std::runtime_error);
    PROGRAMMABLE_DEVICE_CONFIG bridge;bridge.id="A1.usb";bridge.engine="native";bridge.device="host_uart";
    bridge.optionsJson=R"({"transport":"arduino","arduinoBoard":"uno","programmerTarget":"A1"})";
    const auto requests=HostConnectionRequests({board,bridge});BOOST_REQUIRE_EQUAL(requests.size(),1);
    BOOST_CHECK_THROW(ValidateHostAccess(requests,{}),std::runtime_error);
    BOOST_CHECK_NO_THROW(ValidateHostAccess(requests,HostAccessGrantsFor(requests)));
    board.optionsJson="{}";BOOST_CHECK_THROW(HostConnectionRequests({board,bridge}),std::runtime_error);
}
BOOST_FIXTURE_TEST_CASE(ArduinoBoardProfilesHaveOneCanonicalModelAndTheirOwnPinsAndFlash,ARDUINO_FILES)
{
    for(const auto& pair:std::vector<std::pair<std::string,std::string>>{
        {"uno","Arduino_UNO_R3"},{"uno_r2","Arduino_UNO_R2"},{"nano","Arduino_Nano_v3.x"},{"nano168","Arduino_Nano_v2.x"}})
    {
        const auto* profile=ArduinoBoard(pair.first);BOOST_REQUIRE(profile);
        CIRCUIT_COMPONENT symbol{"A1","MCU_Module:"+pair.second,pair.second,{}};
        MODEL_REPOSITORY repository;
        unsigned matches=0;
        for(const auto& entry:repository.List())
            matches+=std::find(entry.libraryIds.begin(),entry.libraryIds.end(),symbol.libraryId)!=entry.libraryIds.end();
        BOOST_CHECK_EQUAL(matches,1);
        const auto model=repository.SelectModel(symbol);BOOST_CHECK(ArduinoIdeUploadEnabled(symbol,model));
        BOOST_CHECK_EQUAL(model.pins.size(),pair.first=="uno"?32:30);
        for(const auto& pin:model.pins)symbol.pins.try_emplace(pin.defaultPin,"");
        auto config=InitialModelRuntime(symbol,repository.Resolve(symbol));
        BOOST_CHECK_EQUAL(config.device,profile->device);BOOST_CHECK_EQUAL(config.firmware.size(),profile->flash);
        if(pair.first=="nano"||pair.first=="nano168")
        {
            BOOST_CHECK(std::find(config.pins.begin(),config.pins.end(),"ADC6")!=config.pins.end());
            BOOST_CHECK(std::find(config.pins.begin(),config.pins.end(),"ADC7")!=config.pins.end());
        }
        PROGRAMMABLE_RUNTIME runtime;runtime.Configure({config});runtime.AdvanceTo(0,{});
        ARDUINO_PROGRAMMER programmer([&](const auto& operation,const auto& image)
            {return runtime.ProgramFirmware("A1",operation,image);},pair.first);
        const auto signature=programmer.Input({0x75,0x20});
        BOOST_REQUIRE_EQUAL(signature.size(),5);BOOST_CHECK_EQUAL(signature[2],profile->signature[1]);
        programmer.Input({0x50,0x20});
        const auto reserved=profile->application/2;
        programmer.Input({0x55,std::uint8_t(reserved),std::uint8_t(reserved>>8),0x20});
        BOOST_CHECK(programmer.Input({0x64,0,2,'F',0,0,0x20})==std::vector<std::uint8_t>({0x14,0x11}));
        programmer.Disconnect();
        const auto path=ArduinoFirmwarePath(PathUtf8(root),pair.first);
        SaveArduinoFirmware(path,config.firmware);std::vector<std::uint8_t> saved;
        BOOST_REQUIRE(LoadArduinoFirmware(path,saved,profile->flash));BOOST_CHECK(saved==config.firmware);
    }
}
BOOST_AUTO_TEST_CASE(HeldInputWindowsYieldForGpioFeedbackAndPreserveEdgeTimes)
{
    auto device=Uno();device.autonomousWindowSeconds=.001;
    // Set PB5, read its physical pad, wait until HIGH is observed, then clear
    // it and repeat. Running across our output edge with stale input would
    // leave this program stuck in its input loop.
    const std::vector<std::uint16_t> code={0xe200,0xb904,0xb905,0xb113,0xff15,0xcffd,0x982d,0xcffa};
    for(std::size_t i=0;i<code.size();i++){device.firmware[2*i]=code[i]&255;device.firmware[2*i+1]=code[i]>>8;}
    auto run=[&](bool held)
    {
        PROGRAMMABLE_RUNTIME runtime;runtime.Configure({device});
        std::vector<std::pair<int,double>> edges;
        for(unsigned count=0;runtime.Time()<50e-6&&count<10000;count++)
        {
            auto inputs=POWER;inputs.push_back({"A1","PB5",Led(runtime)==PROGRAMMABLE_DRIVE::HIGH?5.:0.});
            const auto target=held?50e-6:std::min(50e-6,runtime.Time()+1./16000000);
            for(const auto& event:runtime.AdvanceTo(target,inputs,false,held))
                if(event.pin=="PB5")edges.emplace_back(static_cast<int>(event.drive),event.time);
        }
        BOOST_REQUIRE_CLOSE(runtime.Time(),50e-6,.0001);return edges;
    };
    const auto reference=run(false),held=run(true);
    BOOST_REQUIRE_GT(reference.size(),10);BOOST_REQUIRE_EQUAL(held.size(),reference.size());
    for(std::size_t i=0;i<held.size();i++)
    {BOOST_CHECK_EQUAL(held[i].first,reference[i].first);BOOST_CHECK_SMALL(held[i].second-reference[i].second,1e-12);}
}
#ifdef _WIN32
BOOST_AUTO_TEST_CASE(WindowsBoardTransportSupportsSerialBaudUploadPauseAndReconnect)
{
    namespace io=ARDUINO_IO;
    HOST_CONNECTION_CONFIG config;config.id="A1.usb";config.transport="arduino";
    config.contextJson=R"({"options":{"arduinoBoard":"uno","programmerTarget":"A1"}})";
    auto backend=CreateArduinoBackend(nullptr);backend->Open(config);
    auto second=CreateArduinoBackend(nullptr);second->Open(config);
    BOOST_CHECK_NE(backend->Endpoint(),second->Endpoint());
    const auto endpoint=backend->Endpoint();
    const auto upload=endpoint.substr(endpoint.find("upload=")+7);
    const auto serial=endpoint.substr(0,endpoint.find(';'));
    struct SOCKET_OWNER {io::SOCKET_HANDLE value;~SOCKET_OWNER(){io::Close(value);}};
    SOCKET_OWNER client{io::Connect(upload)};
    auto packet=[&](ARDUINO_PACKET type)
    {
        for(unsigned i=0;i<200;i++)
        {
            if(auto bytes=backend->Read();bytes&&bytes->at(0)==std::uint8_t(type))return *bytes;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        BOOST_ERROR("Missing Windows Arduino packet");return std::vector<std::uint8_t>{};
    };
    const auto connected=packet(ARDUINO_PACKET::CONNECT);BOOST_REQUIRE_EQUAL(connected.size(),5);
    std::uint32_t generation=0;for(unsigned i=0;i<4;i++)generation|=std::uint32_t(connected[i+1])<<(8*i);
    const std::uint8_t request[]={0x30,0x20};BOOST_REQUIRE_EQUAL(io::Send(client.value,request,2),2);
    BOOST_CHECK(packet(ARDUINO_PACKET::PROGRAM)==ArduinoPacket(ARDUINO_PACKET::PROGRAM,generation,{0x30,0x20}));
    auto reply=ArduinoPacket(ARDUINO_PACKET::PROGRAM,generation,{0x14,0x10});
    BOOST_CHECK(backend->Write(reply.data(),reply.size())==reply.size());
    std::uint8_t bytes[2]{};int count=-1;
    for(unsigned i=0;i<200&&count<0;i++){count=io::Receive(client.value,bytes,2);std::this_thread::sleep_for(std::chrono::milliseconds(2));}
    BOOST_REQUIRE_EQUAL(count,2);BOOST_CHECK_EQUAL(bytes[0],0x14);BOOST_CHECK_EQUAL(bytes[1],0x10);
    SOCKET_OWNER monitor{io::Connect(serial.substr(13))};io::FRAMED link;
    BOOST_REQUIRE(link.Queue(ArduinoPacket(ARDUINO_PACKET::BAUD,0,{0x00,0xc2,0x01,0x00})));link.Flush(monitor.value);
    BOOST_CHECK(packet(ARDUINO_PACKET::BAUD)==ArduinoPacket(ARDUINO_PACKET::BAUD,0,{0x00,0xc2,0x01,0x00}));
    BOOST_REQUIRE(link.Queue(ArduinoPacket(ARDUINO_PACKET::SERIAL,0,{0,0xff,0x20})));link.Flush(monitor.value);
    BOOST_CHECK(packet(ARDUINO_PACKET::SERIAL)==ArduinoPacket(ARDUINO_PACKET::SERIAL,0,{0,0xff,0x20}));
    reply=ArduinoPacket(ARDUINO_PACKET::SERIAL,0,{0xab,0xcd});BOOST_CHECK(backend->Write(reply.data(),reply.size())==reply.size());
    std::vector<std::uint8_t> received;
    for(unsigned i=0;i<200&&received.empty();i++){backend->Read();received=link.Read(monitor.value);std::this_thread::sleep_for(std::chrono::milliseconds(2));}
    BOOST_CHECK(received==ArduinoPacket(ARDUINO_PACKET::SERIAL,0,{0xab,0xcd}));
    backend->Pause(true);packet(ARDUINO_PACKET::DISCONNECT);
    BOOST_CHECK_EQUAL(io::Receive(client.value,bytes,2),0);
    BOOST_REQUIRE(link.Queue(ArduinoPacket(ARDUINO_PACKET::SERIAL,0,{0x42})));link.Flush(monitor.value);
    BOOST_CHECK(packet(ARDUINO_PACKET::SERIAL)==ArduinoPacket(ARDUINO_PACKET::SERIAL,0,{0x42}));
    backend->Pause(false);
    SOCKET_OWNER next{io::Connect(upload)};const auto reconnected=packet(ARDUINO_PACKET::CONNECT);
    BOOST_CHECK(reconnected!=connected);
    // Late replies to a disconnected upload must not reach its replacement.
    reply=ArduinoPacket(ARDUINO_PACKET::PROGRAM,generation,{0x14,0x10});backend->Write(reply.data(),reply.size());
    BOOST_CHECK_EQUAL(io::Receive(next.value,bytes,2),-1);
    backend.reset();second.reset();
    BOOST_CHECK_THROW(io::Connect(upload),std::runtime_error);
}
#else
BOOST_AUTO_TEST_CASE(TwoBoardsKeepSerialUploadQueuesAndResourceLifetimesIndependent)
{
    HOST_BRIDGE bridge;std::vector<HOST_CONNECTION_CONFIG> connections;
    for(const auto* id:{"first","second"})
    {
        HOST_CONNECTION_CONFIG config;config.id=id;config.transport="arduino";
        config.contextJson=R"({"options":{"arduinoBoard":"uno","programmerTarget":"A1"}})";
        connections.push_back(config);
    }
    bridge.Configure(connections);BOOST_CHECK_THROW(bridge.Activate(),std::runtime_error);
    bridge.Configure(connections,HostAccessGrantsFor(connections));bridge.Activate();
    std::vector<HOST_CONNECTION_STATUS> status;
    for(unsigned attempt=0;attempt<200;attempt++)
    {
        status=bridge.Status();
        if(std::all_of(status.begin(),status.end(),[](const auto& s){return s.state=="connected";}))break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    BOOST_REQUIRE_EQUAL(status.size(),2);BOOST_REQUIRE(status[0].state=="connected");BOOST_REQUIRE(status[1].state=="connected");
    BOOST_CHECK_NE(status[0].endpoint,status[1].endpoint);
    auto packet=[&](const std::string& id,ARDUINO_PACKET type)
    {
        for(unsigned attempt=0;attempt<200;attempt++)
        {
            if(auto bytes=bridge.ReceivePacket(id);bytes&&bytes->size()>=5&&bytes->at(0)==std::uint8_t(type))return *bytes;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        BOOST_ERROR("Missing Arduino packet");return std::vector<std::uint8_t>{};
    };
    struct FD{int value=-1;~FD(){if(value>=0)close(value);}};
    for(const auto& connection:status)
    {
        const auto serial=connection.endpoint.substr(0,connection.endpoint.find(';'));
        const auto port=std::stoul(connection.endpoint.substr(connection.endpoint.rfind(':')+1));
        FD client{socket(AF_INET,SOCK_STREAM,0)};BOOST_REQUIRE(client.value>=0);
        sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);address.sin_port=htons(port);
        BOOST_REQUIRE_EQUAL(connect(client.value,reinterpret_cast<sockaddr*>(&address),sizeof(address)),0);
        auto connected=packet(connection.id,ARDUINO_PACKET::CONNECT);BOOST_REQUIRE_EQUAL(connected.size(),5);
        std::uint32_t generation=0;for(unsigned i=0;i<4;i++)generation|=std::uint32_t(connected[i+1])<<(i*8);
        const std::uint8_t command[]={0x30,0x20};BOOST_REQUIRE_EQUAL(send(client.value,command,2,0),2);
        const auto request=packet(connection.id,ARDUINO_PACKET::PROGRAM);
        BOOST_CHECK(request==ArduinoPacket(ARDUINO_PACKET::PROGRAM,generation,{0x30,0x20}));
        BOOST_CHECK(bridge.Send(connection.id,ArduinoPacket(ARDUINO_PACKET::PROGRAM,generation,{0x14,0x10})));
        timeval timeout{1,0};setsockopt(client.value,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
        std::uint8_t reply[2]{};BOOST_REQUIRE_EQUAL(recv(client.value,reply,2,MSG_WAITALL),2);BOOST_CHECK_EQUAL(reply[0],0x14);BOOST_CHECK_EQUAL(reply[1],0x10);
        FD monitor{open(serial.c_str(),O_RDWR|O_NOCTTY|O_NONBLOCK)};BOOST_REQUIRE(monitor.value>=0);
        const std::uint8_t data[]={0,0xff,0x20};BOOST_REQUIRE_EQUAL(write(monitor.value,data,3),3);
        BOOST_CHECK(packet(connection.id,ARDUINO_PACKET::SERIAL)==ArduinoPacket(ARDUINO_PACKET::SERIAL,0,{0,0xff,0x20}));
        BOOST_CHECK(bridge.Send(connection.id,ArduinoPacket(ARDUINO_PACKET::SERIAL,0,{0xab,0xcd})));
        std::uint8_t bytes[2]{};ssize_t count=0;
        for(unsigned attempt=0;attempt<200&&count<2;attempt++)
        {const auto received=read(monitor.value,bytes+count,2-count);if(received>0)count+=received;else std::this_thread::sleep_for(std::chrono::milliseconds(5));}
        BOOST_REQUIRE_EQUAL(count,2);BOOST_CHECK_EQUAL(bytes[0],0xab);BOOST_CHECK_EQUAL(bytes[1],0xcd);
        bridge.Pause(true);
        packet(connection.id,ARDUINO_PACKET::DISCONNECT);
        BOOST_CHECK_EQUAL(recv(client.value,reply,2,0),0);
        BOOST_CHECK(std::filesystem::exists(serial));
        // Serial input remains buffered while upload sockets are closed.
        BOOST_REQUIRE_EQUAL(write(monitor.value,data,3),3);
        BOOST_CHECK(packet(connection.id,ARDUINO_PACKET::SERIAL)==ArduinoPacket(ARDUINO_PACKET::SERIAL,0,{0,0xff,0x20}));
        bridge.Pause(false);
    }
    bridge.Stop();BOOST_CHECK(bridge.Status().empty());
    for(const auto& connection:status)
        BOOST_CHECK(!std::filesystem::exists(connection.endpoint.substr(0,connection.endpoint.find(';'))));
}
#endif
BOOST_AUTO_TEST_CASE(ArduinoBlinkDiagnostic,*boost::unit_test::disabled())
{
    const auto* directory=std::getenv("CIRCUITALIVE_ARDUINO_BLINK_DIAGNOSTIC");
    if(!directory)return;
    const auto path=std::filesystem::u8path(directory);
    CIRCUIT_COMPONENT uno{"A1","MCU_Module:Arduino_UNO_R3","Arduino_UNO_R3",
        {{"5","vcc"},{"6","0"},{"7","0"},{"29","0"},{"3","vcc"},{"30","vcc"},{"28","led"}}};
    uno.projectDirectory=directory;
    uno.resources["firmware"]={PathUtf8(path/"firmware/Blink.ino.hex"),"auto",0};
    for(const auto& pin:MODEL_REPOSITORY().SelectModel(uno).pins)uno.pins.try_emplace(pin.defaultPin,"");
    std::vector<CIRCUIT_COMPONENT> parts;
    if(std::getenv("CIRCUITALIVE_ARDUINO_BLINK_BARE"))
    {for(auto& [pin,net]:uno.pins)net.clear();parts={uno};}
    else parts={{"V1","Simulation_SPICE:VDC","5",{{"1","vcc"},{"2","0"}}},uno,
        {"R1","Device:R","1k",{{"1","led"},{"2","0"}}}};
    auto circuit=BuildCircuitSnapshot(parts);
    const auto& config=circuit.config;
    auto devices=nlohmann::json::array();
    for(const auto& device:config.programmableDevices)devices.push_back(PROTOCOL::SerializeProgrammableDevice(device));
    std::ofstream(path/"configure.json")<<nlohmann::json{{"op","configure"},{"netlist",circuit.netlist},
        {"step",config.step},{"max_step",config.maxStep},{"horizon",10.},{"uic",config.useInitialConditions},
        {"capacity",32},{"signals",config.signals},{"programmable_devices",devices},{"memories",nlohmann::json::array()},
        {"host_access_grants",HostAccessGrantsFor(HostConnectionRequests(config.programmableDevices))},
        {"accelerate_expressions",config.accelerateExpressions},{"accelerate_stateless",config.accelerateStateless}}.dump();
    circuit.config.hostAccessGrants=HostAccessGrantsFor(HostConnectionRequests(config.programmableDevices));
    SESSION_RUNNER runner(CIRCUITALIVE_TEST_WORKER);runner.Start(circuit);
    std::this_thread::sleep_for(std::chrono::seconds(1));
    const auto first=runner.View();const auto start=std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::seconds(3));
    const auto last=runner.View();
    std::ofstream(path/"playback.json")<<nlohmann::json{{"first",first.sample.latest.time},{"last",last.sample.latest.time},
        {"wall",std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count()},
        {"error",last.error},{"requested_speed",last.speed}}.dump();
    runner.Stop();
}
BOOST_AUTO_TEST_CASE(ArduinoIdeEndToEnd,*boost::unit_test::disabled())
{
    // Opt-in fixture for the real Arduino CLI/IDE toolchain. A companion test
    // drives discovery, compile, avrdude and the official Serial Monitor.
    const auto* directory=std::getenv("CIRCUITALIVE_ARDUINO_E2E");
    if(!directory){BOOST_TEST_MESSAGE("Set CIRCUITALIVE_ARDUINO_E2E to run the external IDE toolchain fixture");return;}
    const std::filesystem::path path(directory);std::filesystem::create_directories(path);
    const std::string profile=std::getenv("CIRCUITALIVE_ARDUINO_BOARD")?std::getenv("CIRCUITALIVE_ARDUINO_BOARD"):"uno";
    const auto* board=ArduinoBoard(profile);BOOST_REQUIRE(board);
    const bool nano=profile=="nano"||profile=="nano168";
    const auto symbol=profile=="uno"?"Arduino_UNO_R3":profile=="uno_r2"?"Arduino_UNO_R2":profile=="nano"?"Arduino_Nano_v3.x":"Arduino_Nano_v2.x";
    CIRCUIT_COMPONENT uno{"A1",std::string("MCU_Module:")+symbol,symbol,
        nano?std::map<std::string,std::string>{{"27","vcc"},{"4","0"},{"29","0"},{"3","vcc"},{"28","vcc"},{"18","vcc"},{"16","led"}}
            :std::map<std::string,std::string>{{"5","vcc"},{"6","0"},{"7","0"},{"29","0"},{"3","vcc"},{"30","vcc"},{"28","led"}}};
    uno.projectDirectory=directory;
    for(const auto& pin:MODEL_REPOSITORY().SelectModel(uno).pins)uno.pins.try_emplace(pin.defaultPin,"");
    auto circuit=BuildCircuitSnapshot({{"V1","Simulation_SPICE:VDC","5",{{"1","vcc"},{"2","0"}}},uno,
        {"R1","Device:R","1k",{{"1","led"},{"2","0"}}}});
    BOOST_REQUIRE_EQUAL(circuit.config.programmableDevices.size(),2);
    const auto requests=HostConnectionRequests(circuit.config.programmableDevices);
    BOOST_REQUIRE_EQUAL(requests.size(),1);circuit.config.hostAccessGrants=HostAccessGrantsFor(requests);
    const auto signal="v("+circuit.pinNodes[1].at(nano?"16":"28")+")";
    const auto found=std::find(circuit.config.signals.begin(),circuit.config.signals.end(),signal);
    BOOST_REQUIRE(found!=circuit.config.signals.end());const auto index=found-circuit.config.signals.begin();
    SESSION_RUNNER runner(CIRCUITALIVE_TEST_WORKER);runner.Start(circuit);
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(90);
    bool ready=false,finished=false;
    while(std::chrono::steady_clock::now()<deadline)
    {
        if(std::filesystem::exists(path/"pause")){std::filesystem::remove(path/"pause");runner.Pause();}
        if(std::filesystem::exists(path/"resume")){std::filesystem::remove(path/"resume");runner.Resume();}
        const auto view=runner.View();BOOST_REQUIRE_MESSAGE(view.state!=EDITOR_SESSION_STATE::FAILED,view.error);
        const auto host=view.sample.presentation.find("A1.usb");
        if(host!=view.sample.presentation.end())
        {
            const auto state=nlohmann::json::parse(host->second);
            if(!ready&&state.at("state")=="connected")
            {std::ofstream(path/"ready.json")<<state.dump();ready=true;}
            nlohmann::json sample={{"host",state},{"time",view.sample.latest.time},
                {"paused",view.state==EDITOR_SESSION_STATE::PAUSED},
                {"led",view.sample.latest.values.at(index)},{"requested_speed",view.speed}};
            std::ofstream(path/"sample.new")<<sample.dump();
            ReplaceSavedFile(path/"sample.new",path/"sample.json");
        }
        if(std::filesystem::exists(path/"finish")){finished=true;break;}
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    runner.Stop();BOOST_CHECK(ready);BOOST_CHECK(finished);
    std::vector<std::uint8_t> saved;
    BOOST_REQUIRE(LoadArduinoFirmware(ArduinoFirmwarePath(uno.projectDirectory,uno.reference),saved,board->flash));
    const auto restarted=InitialModelRuntime(uno,MODEL_REPOSITORY().Resolve(uno));
    BOOST_CHECK(restarted.firmware==saved);
    BOOST_CHECK(!nlohmann::json::parse(restarted.optionsJson).at("waitForUpload").get<bool>());
    auto reopened=restarted;reopened.id="A1";
    PROGRAMMABLE_RUNTIME fresh;fresh.Configure({reopened});fresh.AdvanceTo(.01,POWER);
    BOOST_CHECK(Led(fresh)==PROGRAMMABLE_DRIVE::LOW);
    std::ofstream(path/"persistence.json")<<nlohmann::json{{"saved_bytes",saved.size()},{"reopened",true}};
}
BOOST_AUTO_TEST_SUITE_END()
