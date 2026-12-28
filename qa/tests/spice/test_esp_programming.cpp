/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <sim/esp_programmer.h>
#include <sim/programmable_runtime.h>
#include <sim/interactive_sim_session.h>
#include <sim/host_bridge_access.h>
#include <sim/esp_8266_profile.h>
#include <sim/arduino_firmware.h>
#include <sim/memory_image.h>
#include <sim/platform_runtime.h>
#include <circuitalive/circuit_snapshot.h>
#include <circuitalive/simulation_model.h>
#include <circuitalive/arduino_integration.h>
#include <nlohmann/json.hpp>
#include <zlib.h>
#include <filesystem>
#include <fstream>
#include <thread>
#include <chrono>
using namespace CIRCUITALIVE;
namespace
{
using BYTES=std::vector<std::uint8_t>;
BYTES Packet(unsigned op,const BYTES& data={},unsigned checksum=0)
{
    BYTES raw{0,std::uint8_t(op),std::uint8_t(data.size()),std::uint8_t(data.size()>>8)};
    for(unsigned i=0;i<4;++i)raw.push_back(checksum>>(8*i));
    raw.insert(raw.end(),data.begin(),data.end());BYTES out{0xc0};
    for(auto b:raw)if(b==0xc0)out.insert(out.end(),{0xdb,0xdc});else if(b==0xdb)out.insert(out.end(),{0xdb,0xdd});else out.push_back(b);
    out.push_back(0xc0);return out;
}
BYTES Words(std::initializer_list<unsigned> words)
{BYTES data;for(auto word:words)for(unsigned i=0;i<4;++i)data.push_back(word>>(8*i));return data;}
BYTES Sync(){BYTES bytes{7,7,0x12,0x20};bytes.insert(bytes.end(),32,0x55);return Packet(8,bytes);}
BYTES Payload(const BYTES& slip)
{
    BYTES raw;bool escaped=false;
    for(auto b:slip)
    {if(b==0xc0){if(!raw.empty())break;continue;}if(b==0xdb){escaped=true;continue;}raw.push_back(escaped?(b==0xdc?0xc0:0xdb):b);escaped=false;}
    BOOST_REQUIRE_GE(raw.size(),10u);return {raw.begin()+8,raw.end()};
}
}
BOOST_AUTO_TEST_SUITE(EspProgramming)
BOOST_AUTO_TEST_CASE(CompressedFlashUsesNormalOffsetsChecksumAndMd5)
{
    BYTES flash(1048576,255);unsigned begins=0,commits=0,aborts=0;
    ESP_PROGRAMMER loader("esp8266",flash.size(),[&](const auto& op,const auto& image){
        if(op=="begin"){++begins;return flash;}if(op=="commit"){++commits;flash=image;}
        if(op=="abort")++aborts;return BYTES{};
    });
    const auto sync=Sync();for(auto byte:sync)loader.Input({byte});BOOST_REQUIRE(loader.Programming());
    loader.Input(Packet(5,Words({16,1,16,0x40100000})));
    auto hello=loader.Input(Packet(6,Words({0,0x40100000})));
    BOOST_REQUIRE_GE(hello.size(),6u);BOOST_CHECK(BYTES(hello.end()-6,hello.end())==BYTES({0xc0,'O','H','A','I',0xc0}));
    const BYTES text{'a','b','c'};BYTES compressed(compressBound(text.size()));uLongf size=compressed.size();
    BOOST_REQUIRE_EQUAL(compress(compressed.data(),&size,text.data(),text.size()),Z_OK);compressed.resize(size);
    loader.Input(Packet(0x10,Words({3,1,1024,0x10000})));
    auto block=Words({unsigned(size),0,0,0});block.insert(block.end(),compressed.begin(),compressed.end());
    unsigned checksum=0xef;for(auto b:compressed)checksum^=b;
    BOOST_CHECK_EQUAL(Payload(loader.Input(Packet(0x11,block,checksum))).at(0),0);
    auto digest=Payload(loader.Input(Packet(0x13,Words({0x10000,3,0,0}))));
    BOOST_REQUIRE_EQUAL(digest.size(),18u);
    BOOST_CHECK(BYTES(digest.begin(),digest.begin()+16)==BYTES({0x90,0x01,0x50,0x98,0x3c,0xd2,0x4f,0xb0,0xd6,0x96,0x3f,0x7d,0x28,0xe1,0x7f,0x72}));
    BOOST_CHECK_EQUAL(flash[0x10000],255); // Staged until FLASH_END.
    loader.Input(Packet(0x12,Words({1})));
    BOOST_CHECK_EQUAL(commits,1);BOOST_CHECK_EQUAL(begins,1);BOOST_CHECK_EQUAL(aborts,0);
    BOOST_CHECK(!loader.Programming());BOOST_CHECK_EQUAL(flash[0xffff],255);
    BOOST_CHECK(BYTES(flash.begin()+0x10000,flash.begin()+0x10003)==text);
}
BOOST_AUTO_TEST_CASE(TruncatedUploadAndBadChecksumsDoNotCommit)
{
    BYTES flash(1048576,255);unsigned commits=0,aborts=0;
    ESP_PROGRAMMER loader("esp8266",flash.size(),[&](const auto& op,const auto& image){
        if(op=="begin")return flash;if(op=="commit"){++commits;flash=image;}if(op=="abort")++aborts;return BYTES{};
    });
    loader.Input(Sync());loader.Input(Packet(2,Words({4096,1,1024,0})));
    auto data=Words({3,0,0,0});data.insert(data.end(),{1,2,3});
    BOOST_CHECK_NE(Payload(loader.Input(Packet(3,data,0))).at(0),0);
    BOOST_CHECK_NE(Payload(loader.Input(Packet(4,Words({0})))).at(0),0);
    loader.Disconnect();BOOST_CHECK_EQUAL(commits,0);BOOST_CHECK_EQUAL(aborts,1);
    BOOST_CHECK(std::all_of(flash.begin(),flash.end(),[](auto b){return b==255;}));
}
BOOST_AUTO_TEST_CASE(ReadbackEraseAndBinarySerialAreBoundedAndPersistent)
{
    BYTES flash(1048576,0x5a);unsigned commits=0;
    ESP_PROGRAMMER loader("esp32",flash.size(),[&](const auto& op,const auto& image){
        if(op=="begin")return flash;if(op=="commit"){flash=image;++commits;}return BYTES{};
    });
    const BYTES serial{1,0xc0,0x42,0xdb,0xff,2};loader.Input(serial);BOOST_CHECK(loader.TakeSerial()==serial);
    loader.Input(Sync());loader.Input(Packet(6,Words({0,0x400be5e0})));
    const auto first=loader.Input(Packet(0xd2,Words({4096,5000,4096,64})));
    BOOST_CHECK_GT(first.size(),4096u);
    const auto last=loader.Input(Packet(0,{})); // Invalid command cannot advance the read window.
    BOOST_CHECK_LT(last.size(),32u);
    BYTES ack{0xc0,0,16,0,0,0xc0};const auto second=loader.Input(ack);BOOST_CHECK_EQUAL(second.size(),906u);
    ack={0xc0,0x88,0x13,0,0,0xc0};BOOST_CHECK_EQUAL(loader.Input(ack).size(),18u);
    loader.Input(Packet(0xd1,Words({4096,4096})));loader.Reset();
    BOOST_CHECK_EQUAL(commits,1);BOOST_CHECK_EQUAL(flash[4095],0x5a);BOOST_CHECK_EQUAL(flash[4096],255);
    loader.Input(Sync());loader.Input(Packet(6,Words({0,0x400be5e0})));
    loader.Input(Packet(0xd0));loader.Disconnect();BOOST_CHECK_EQUAL(commits,2);
    BOOST_CHECK(std::all_of(flash.begin(),flash.end(),[](auto b){return b==255;}));
}
BOOST_AUTO_TEST_CASE(ArduinoOfficialCoreOverlayPreservesUserSettingsAndRecipes)
{
    const auto root=std::filesystem::temp_directory_path()/("ca-esp-ide-"+std::to_string(ProcessId()));
    struct CLEANUP{std::filesystem::path path;~CLEANUP(){std::error_code error;std::filesystem::remove_all(path,error);}} cleanup{root};
    std::filesystem::create_directories(root);
    const auto helper=root/ARDUINO_DISCOVERY_NAME;std::ofstream(helper)<<"trusted test helper";
    for(const auto* chip:{"esp8266","esp32"})
    {
        const auto platform=root/"packages"/chip/"hardware"/chip/"1.0";std::filesystem::create_directories(platform);
        std::ofstream(platform/"platform.txt")<<"tools.esptool.upload.pattern=original recipe\n";
        std::ofstream(platform/"boards.txt")<<"board.name=An official ESP board\n";
        std::ofstream(platform/"platform.local.txt")<<"custom.option=keep me\n";
    }
    BOOST_CHECK(!EspArduinoIntegrationCurrent(root,helper));InstallEspArduinoIntegration(root,helper);
    BOOST_CHECK(EspArduinoIntegrationCurrent(root,helper));InstallEspArduinoIntegration(root,helper);
    for(const auto* chip:{"esp8266","esp32"})
    {
        const auto platform=root/"packages"/chip/"hardware"/chip/"1.0";
        std::ifstream input(platform/"platform.local.txt");const std::string text((std::istreambuf_iterator<char>(input)),{});
        BOOST_CHECK(text.starts_with("custom.option=keep me\n"));
        BOOST_CHECK_EQUAL(text.find("# BEGIN CIRCUITALIVE"),text.rfind("# BEGIN CIRCUITALIVE"));
        std::ifstream recipes(platform/"platform.txt");std::string recipe;std::getline(recipes,recipe);
        BOOST_CHECK_EQUAL(recipe,"tools.esptool.upload.pattern=original recipe");
    }
}
BOOST_AUTO_TEST_CASE(InstallExternalIdeIntegration, *boost::unit_test::disabled())
{
    const char* data=std::getenv("CIRCUITALIVE_ESP_IDE_DATA");BOOST_REQUIRE(data);
    const auto helper=std::filesystem::path(CIRCUITALIVE_TEST_WORKER).parent_path()/ARDUINO_DISCOVERY_NAME;
    InstallEspArduinoIntegration(std::filesystem::u8path(data),helper);
    BOOST_CHECK(EspArduinoIntegrationCurrent(std::filesystem::u8path(data),helper));
}
BOOST_AUTO_TEST_CASE(WemosCreatesAnAuthorizedPortWithoutAnInitialFirmwareFile)
{
    CIRCUIT_COMPONENT board;board.reference="U1";board.libraryId="RF_Module:WEMOS_D1_mini";
    MODEL_REPOSITORY repository;
    for(const auto& p:repository.SelectModel(board).pins)board.pins[p.defaultPin]="";
    board.pins["8"]="vcc";board.pins["10"]="0";
    const auto circuit=BuildCircuitSnapshot({{"V1","Simulation_SPICE:VDC","3.3",{{"1","vcc"},{"2","0"}}},board});
    BOOST_REQUIRE_EQUAL(circuit.config.programmableDevices.size(),2u);
    const auto requests=HostConnectionRequests(circuit.config.programmableDevices);
    BOOST_REQUIRE_EQUAL(requests.size(),1u);BOOST_CHECK_EQUAL(requests.front().transport,"esp");
    const auto& mcu=circuit.config.programmableDevices.back();
    BOOST_CHECK_EQUAL(mcu.device,"esp8266");BOOST_CHECK(nlohmann::json::parse(mcu.optionsJson).at("waitForUpload").get<bool>());
    BOOST_CHECK_EQUAL(mcu.firmware.size(),4194304u);
}
BOOST_AUTO_TEST_CASE(RepeatedUploadsKeepCircuitTimeAndRestorePerComponentFlash)
{
    const auto root=std::filesystem::temp_directory_path()/("ca-esp-flash-"+std::to_string(ProcessId()));
    struct CLEANUP{std::filesystem::path path;~CLEANUP(){std::error_code error;std::filesystem::remove_all(path,error);}} cleanup{root};
    std::filesystem::create_directories(root);
    for(const auto* chip:{"esp8266","esp32"})
    {
        CIRCUIT_COMPONENT board;board.reference="U1";board.identity=chip;board.projectDirectory=PathUtf8(root);
        board.libraryId=std::string(chip)=="esp8266"?"RF_Module:WEMOS_D1_mini":"RF_Module:ESP32-WROOM-32";
        board.modelParameters["esp_ide"]="1";MODEL_REPOSITORY repository;
        for(const auto& p:repository.SelectModel(board).pins)board.pins[p.defaultPin]="";
        const auto model=repository.Resolve(board);auto config=InitialModelRuntime(board,model);
        auto options=nlohmann::json::parse(config.optionsJson);options["staticInputs"]=config.pins;
        config.optionsJson=options.dump();config.autonomousWindowSeconds=.001;
        std::vector<PROGRAMMABLE_PIN_INPUT> inputs={{config.id,"VCC",3.3},{config.id,"GND",0}};
        for(const auto& p:config.pins)if(p=="EN"||p=="RESET"||p=="GPIO0")inputs.push_back({config.id,p,3.3});
        PROGRAMMABLE_RUNTIME runtime;runtime.Configure({config});
        auto run=[&](double time){while(runtime.Time()<time)runtime.AdvanceTo(time,inputs);};
        auto high=[&]{for(const auto& state:runtime.States())if(state.pin=="GPIO2")return state.drive==PROGRAMMABLE_DRIVE::HIGH;return false;};
        run(.005);BOOST_CHECK(!high());
        auto image=EmptyMemory(config.firmware.size(),255);
        const auto path=std::filesystem::path(CIRCUITALIVE_TEST_STM32_DATA).parent_path()/"esp"/(std::string(chip)+"-gpio.bin");
        LoadMemoryImage(image,path,"bin");
        runtime.ProgramFirmware(config.id,"begin");runtime.ProgramFirmware(config.id,"commit",image.data);
        run(.51);BOOST_CHECK(high());
        runtime.ProgramFirmware(config.id,"begin");run(.515);BOOST_CHECK(!high());
        runtime.ProgramFirmware(config.id,"abort");run(1.02);BOOST_CHECK(high());
        runtime.ProgramFirmware(config.id,"begin");runtime.ProgramFirmware(config.id,"commit",config.firmware);
        run(1.025);BOOST_CHECK(!high());
        runtime.ProgramFirmware(config.id,"begin");runtime.ProgramFirmware(config.id,"commit",image.data);
        run(1.53);BOOST_CHECK(high());BOOST_CHECK_EQUAL(runtime.Time(),1.53);
        SaveArduinoFirmware(ArduinoFirmwarePath(board.projectDirectory,board.identity),image.data);
        const auto restored=InitialModelRuntime(board,model);BOOST_CHECK(restored.firmware==image.data);
        BOOST_CHECK(!nlohmann::json::parse(restored.optionsJson).at("waitForUpload").get<bool>());
        runtime.Configure({restored});run(.51);BOOST_CHECK(high());
    }
}
BOOST_AUTO_TEST_CASE(OrdinaryArduinoBinaryRecognizesItsSdkWithoutAnElfOrContainer)
{
    if(const char* supplied=std::getenv("CIRCUITALIVE_ESP_STANDARD_BIN"))
    {
        auto image=EmptyMemory(4194304,255);LoadMemoryImage(image,std::filesystem::u8path(supplied),"bin");
        BOOST_CHECK_EQUAL(Esp8266NetworkSymbols(image.data).size(),28u);
    }
    const auto root=std::filesystem::path(CIRCUITALIVE_TEST_STM32_DATA).parent_path().parent_path().parent_path().parent_path();
    const auto examples=root/"demos/simulation/New-Feature/10_esp";
    for(const auto* name:{"esp_wifi_udp","esp8266_io","esp8266_blink"})
    {
        std::ifstream file(examples/name/"firmware/esp8266.caesp");const auto document=nlohmann::json::parse(file);
        auto flash=MemoryUnhex(document.at("flash"));const auto symbols=Esp8266NetworkSymbols(flash);
        BOOST_REQUIRE_EQUAL(symbols.size(),28u);
        if(document.contains("network_symbols"))BOOST_CHECK(symbols==document.at("network_symbols"));
        const auto location=symbols.at("wifi_station_connect").get<std::uint32_t>()-0x40200000;
        BOOST_REQUIRE_LT(location,flash.size());flash[location]^=0x80;
        BOOST_CHECK(Esp8266NetworkSymbols(flash).empty());
    }
}
// A Python driver starts unmodified esptool/PlatformIO against this real port.
// Keep external toolchains optional; the protocol tests above run in normal CI.
BOOST_AUTO_TEST_CASE(ExternalToolSession, *boost::unit_test::disabled())
{
    const char* exchange=std::getenv("CIRCUITALIVE_ESP_UPLOAD_SESSION");BOOST_REQUIRE(exchange);
    const char* selected=std::getenv("CIRCUITALIVE_ESP_UPLOAD_CHIP");const std::string chip=selected?selected:"esp8266";
    const auto control=std::filesystem::u8path(exchange);
    CIRCUIT_COMPONENT board;board.reference="U1";
    board.libraryId=chip=="esp8266"?"RF_Module:WEMOS_D1_mini":"RF_Module:ESP32-WROOM-32";
    board.modelParameters["esp_ide"]="1";MODEL_REPOSITORY repository;
    const auto model=repository.SelectModel(board);
    for(const auto& p:model.pins)
    {
        board.pins[p.defaultPin]="";
        if(p.role=="reference")board.pins[p.defaultPin]="0";
        if(p.role=="power"&&p.label!="5V")board.pins[p.defaultPin]="vcc";
        if(p.label=="EN"||p.label=="~{RST}")board.pins[p.defaultPin]="vcc";
    }
    board.projectDirectory=PathUtf8(control.parent_path());board.identity="external-"+chip;
    auto circuit=BuildCircuitSnapshot({{"V1","Simulation_SPICE:VDC","3.3",{{"1","vcc"},{"2","0"}}},board});
    circuit.config.horizon=3600;circuit.config.synchronizeAdvances=true;
    circuit.config.hostAccessGrants=HostAccessGrantsFor(HostConnectionRequests(circuit.config.programmableDevices));
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER,std::chrono::seconds(60));
    session.Configure(circuit.netlist,circuit.config);double time=0;
    const auto started=std::chrono::steady_clock::now();std::string endpoint;
    auto statusAt=started;
    while(std::chrono::steady_clock::now()-started<std::chrono::seconds(120))
    {
        time+=.005;session.AdvanceTo(time);const auto snapshot=session.Snapshot(true);
        const auto info=nlohmann::json::parse(snapshot.presentation.at("U1.usb"));
        BOOST_REQUIRE_MESSAGE(info.value("error","").empty(),info.dump());
        if(endpoint.empty()&&!info.value("endpoint","").empty())
        {
            endpoint=info.at("endpoint");std::ofstream file(control);file<<nlohmann::json{{"endpoint",endpoint}}.dump();
        }
        if(std::chrono::steady_clock::now()-statusAt>std::chrono::seconds(1))
        {std::ofstream file(control.string()+".status");file<<nlohmann::json{{"time",time},{"host",info}};statusAt=std::chrono::steady_clock::now();}
        if(std::filesystem::exists(control.string()+".done"))break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    BOOST_REQUIRE(std::filesystem::exists(control.string()+".done"));
    session.AdvanceTo(time+.6);const auto snapshot=session.Snapshot(true);
    const auto& mcu=circuit.config.programmableDevices.back();
    const auto pin=std::find_if(mcu.bindings.begin(),mcu.bindings.end(),[](const auto& b){return b.id=="GPIO2";});
    BOOST_REQUIRE(pin!=mcu.bindings.end());const auto signal=std::find(circuit.config.signals.begin(),circuit.config.signals.end(),pin->signal);
    BOOST_REQUIRE(signal!=circuit.config.signals.end());
    BOOST_CHECK_GT(snapshot.latest.values.at(signal-circuit.config.signals.begin()),3.);
}
BOOST_AUTO_TEST_SUITE_END()
