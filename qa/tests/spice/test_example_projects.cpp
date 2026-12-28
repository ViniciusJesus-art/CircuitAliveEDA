/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <eeschema_test_utils.h>
#include <circuitalive/examples.h>
#include <circuitalive/analog_partition.h>
#include <circuitalive/session_runner.h>
#include <circuitalive/visual_signals.h>
#include <circuitalive/schematic_adapter.h>
#include <circuitalive/host_interface_symbol.h>
#include <sim/host_bridge_access.h>
#include <sim/interactive_sim_session.h>
#include <sim/interactive_sim_protocol.h>
#include <schematic.h>
#include <sch_sheet.h>
#include <sch_sheet_path.h>
#include <sch_screen.h>
#include <sch_symbol.h>
#include <sch_text.h>
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <cmath>
#include <thread>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace CIRCUITALIVE;
namespace fs=std::filesystem;
namespace
{
wxString W(const fs::path& path){return wxString::FromUTF8(reinterpret_cast<const char*>(path.u8string().c_str()));}
#ifndef _WIN32
struct FD{int value=-1;~FD(){if(value>=0)close(value);}};
unsigned FreePort()
{
    FD reserve{socket(AF_INET,SOCK_STREAM,0)};BOOST_REQUIRE(reserve.value>=0);
    sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    BOOST_REQUIRE_EQUAL(bind(reserve.value,reinterpret_cast<sockaddr*>(&address),sizeof(address)),0);
    socklen_t size=sizeof(address);BOOST_REQUIRE_EQUAL(getsockname(reserve.value,reinterpret_cast<sockaddr*>(&address),&size),0);
    return ntohs(address.sin_port);
}
#endif
}

// Opt-in audit of the shipped schematics, using the same capture/worker path as
// Play. Timing is diagnostic, never a machine-dependent CI pass/fail threshold.
BOOST_FIXTURE_TEST_CASE(SimulationDemoCoverageAndTimingAudit,KI_TEST::SCHEMATIC_TEST_FIXTURE)
{
    const char* destination=std::getenv("CIRCUITALIVE_DEMO_AUDIT");
    if(!destination){BOOST_TEST_MESSAGE("Set CIRCUITALIVE_DEMO_AUDIT to export the full demo audit");return;}
    const auto root=fs::path(CIRCUITALIVE_TEST_EXAMPLES).parent_path();
    std::vector<fs::path> paths;
    for(const auto& entry:fs::recursive_directory_iterator(root)){
        const auto p=entry.path();if(p.extension()!=".kicad_sch")continue;
        if(std::find(p.begin(),p.end(),fs::path(".history"))!=p.end())continue;
        auto project=p;project.replace_extension(".kicad_pro");if(fs::exists(project))paths.push_back(p);
    }
    std::stable_sort(paths.begin(),paths.end(),[](const auto& a,const auto& b){
        const auto first=[](const auto& p){return p.generic_string().find("/New-Feature/")!=std::string::npos;};
        return first(a)!=first(b)?first(a):a<b;});
    nlohmann::json report={{"schema_version",1},{"platform","linux"},{"examples",nlohmann::json::array()}};
    const char* filter=std::getenv("CIRCUITALIVE_DEMO_FILTER");
    const auto seconds=[](const char* name,double fallback){
        const char* value=std::getenv(name);if(!value)return fallback;
        const double parsed=std::stod(value);
        if(!std::isfinite(parsed)||parsed<=0||parsed>1)throw std::runtime_error(std::string(name)+" must be in (0, 1]");
        return parsed;};
    const double warmup=seconds("CIRCUITALIVE_DEMO_WARMUP_SECONDS",.001);
    const double window=seconds("CIRCUITALIVE_DEMO_WINDOW_SECONDS",.001);
    const bool extended=std::getenv("CIRCUITALIVE_DEMO_EXTENDED")!=nullptr;
    nlohmann::json validation;
    if(extended){
        std::ifstream input(root.parent_path().parent_path()/"qa/data/simulation/demo_validation.json");
        validation=nlohmann::json::parse(input);
    }
    for(const auto& path:paths){
        const auto relative=path.lexically_relative(root).generic_string();if(filter&&relative.find(filter)==std::string::npos)continue;
        nlohmann::json row={{"schematic",relative}};
        try{
            LoadSchematic(wxFileName(W(path)));auto captured=CaptureSchematic(*m_schematic,true);auto& circuit=captured.circuit;
            // Nanosecond fixtures need exact requested checkpoints even when
            // their editor maximum step is much larger than the test window.
            if(extended)circuit.config.synchronizeAdvances=true;
            auto deck=fs::path(destination).parent_path()/"decks"/relative;deck.replace_extension(".cir");
            fs::create_directories(deck.parent_path());std::ofstream(deck)<<circuit.netlist;
            row["signals"]=circuit.config.signals.size();row["devices"]=circuit.config.programmableDevices.size();
            row["netlist_bytes"]=circuit.netlist.size();row["max_step"]=circuit.config.maxStep;
            row["spice_compatibility"]=circuit.config.spiceCompatibility;
            row["models"]=nlohmann::json::array();
            unsigned imported=0;
            for(const auto& binding:circuit.modelBindings){
                row["models"].push_back({{"reference",binding.reference},{"library",binding.libraryId},
                    {"model",binding.modelId},{"profile",binding.profile},{"file",binding.file},
                    {"imported",binding.imported}});
                imported+=binding.imported;
            }
            row["imported_models"]=imported;
            if(imported)
                throw std::runtime_error("Demo still imports "+std::to_string(imported)+" project-local SPICE models");
            if(extended)for(std::size_t i=0;i<captured.locations.size();++i)
                for(const auto& [pin,node]:circuit.pinNodes.at(i))
                    row["pin_signals"][captured.locations[i].reference.ToStdString()][pin]=node=="0"?"0":"v("+node+")";
            if(const char* directory=std::getenv("CIRCUITALIVE_DEMO_SNAPSHOTS"))
            {
                auto plans=BuildAnalogPartitions(circuit.netlist,circuit.config);
                if(plans.size()==1)plans.clear();
                ANALOG_PARTITION overall;overall.netlist=circuit.netlist;overall.config=circuit.config;
                plans.insert(plans.begin(),std::move(overall));
                for(std::size_t index=0;index<plans.size();++index)
                {
                const auto& config=plans[index].config;
                nlohmann::json request={{"op","configure"},{"netlist",plans[index].netlist},
                    {"step",config.step},{"max_step",config.maxStep},{"horizon",config.horizon},
                    {"uic",config.useInitialConditions},{"spice_compatibility",config.spiceCompatibility},
                    {"capacity",config.historyCapacity},{"signals",config.signals},
                    {"accelerate_expressions",config.accelerateExpressions},{"accelerate_stateless",config.accelerateStateless},
                    {"display_network",config.accelerateDisplayNetwork},{"synchronize_advances",config.synchronizeAdvances},
                    {"mutable_elements",config.mutableElements},{"programmable_devices",nlohmann::json::array()}};
                request["audio_channels"]=nlohmann::json::array();
                for(const auto& c:config.audioChannels)request["audio_channels"].push_back({{"signal",c.signal},{"full_scale",c.fullScale},{"volume",c.volume}});
                request["activity_monitors"]=nlohmann::json::array();
                for(const auto& m:config.activityMonitors)request["activity_monitors"].push_back({{"signal",m.signal},{"reference",m.reference},
                    {"supply",m.supply},{"low",m.low},{"high",m.high},{"default_supply",m.defaultSupply},
                    {"min_supply",m.minSupply},{"max_supply",m.maxSupply},{"threshold_reference",m.thresholdReference}});
                request["memories"]=nlohmann::json::array();
                for(const auto& m:config.memories)request["memories"].push_back({{"id",m.id},{"label",m.label},{"word_bits",m.wordBits},
                    {"writable",m.writable},{"data",MemoryHex(m.initial.data)},{"known",MemoryHex(m.initial.known)}});
                if(config.historySignals)request["history_signals"]=*config.historySignals;
                for(const auto& device:config.programmableDevices)
                    request["programmable_devices"].push_back(PROTOCOL::SerializeProgrammableDevice(device));
                auto file=fs::path(directory)/relative;file.replace_extension(".json");
                if(index)file=fs::path(directory)/"partitions"/relative/(std::to_string(index)+".json");
                fs::create_directories(file.parent_path());std::ofstream(file)<<request.dump()<<'\n';
                }
            }
            const auto requests=HostConnectionRequests(circuit.config.programmableDevices);
            row["host_connections"]=requests.size();
            if(!requests.empty()){row["status"]="requires_authorization";}
            else{
                ANALOG_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER,std::chrono::seconds(30));session.Configure(circuit.netlist,circuit.config);
                row["partitions"]=session.PartitionCount();
                const double validationTarget=extended&&validation.contains(relative)
                    ?std::min(validation.at(relative).at("duration").get<double>(),circuit.config.horizon):circuit.config.horizon;
                const double timingLimit=extended&&validation.contains(relative)?validationTarget/64:circuit.config.horizon;
                const double duration=std::min({warmup,circuit.config.horizon/2,timingLimit});
                const double steadyDuration=std::min({window,circuit.config.horizon-duration,timingLimit});
                const auto start=std::chrono::steady_clock::now();
                session.AdvanceTo(duration);const double wall=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
                const auto snapshot=session.Snapshot();for(double v:snapshot.latest.values)if(!std::isfinite(v))throw std::runtime_error("Non-finite simulated voltage");
                row["status"]="simulated";row["simulated_seconds"]=duration;row["wall_seconds"]=wall;row["speed"]=duration/wall;
                const auto steadyStart=std::chrono::steady_clock::now();session.AdvanceTo(duration+steadyDuration);
                const double steadyWall=std::chrono::duration<double>(std::chrono::steady_clock::now()-steadyStart).count();
                for(double v:session.Snapshot().latest.values)if(!std::isfinite(v))throw std::runtime_error("Non-finite steady voltage");
                row["steady_simulated_seconds"]=steadyDuration;
                row["steady_wall_seconds"]=steadyWall;row["steady_speed"]=steadyDuration/steadyWall;
                if(extended&&validation.contains(relative))
                {
                    const double target=std::min(validation.at(relative).at("duration").get<double>(),circuit.config.horizon);
                    const double from=duration+steadyDuration;
                    std::vector<double> minimum(circuit.config.signals.size(),std::numeric_limits<double>::infinity());
                    auto maximum=minimum;for(auto& v:maximum)v=-v;
                    const auto observe=[&](const SIM_SESSION_SNAPSHOT& s){
                        for(const auto& sample:s.history)for(std::size_t i=0;i<sample.values.size();++i){
                            const double v=sample.values[i];if(!std::isfinite(v))throw std::runtime_error("Non-finite waveform sample");
                            minimum.at(i)=std::min(minimum.at(i),v);maximum.at(i)=std::max(maximum.at(i),v);
                        }
                        for(std::size_t i=0;i<s.latest.values.size();++i){
                            const double v=s.latest.values[i];if(!std::isfinite(v))throw std::runtime_error("Non-finite final voltage");
                            minimum.at(i)=std::min(minimum.at(i),v);maximum.at(i)=std::max(maximum.at(i),v);
                        }
                    };
                    observe(session.Snapshot(true));
                    const auto extendedStart=std::chrono::steady_clock::now();
                    for(unsigned i=1;target>from&&i<=32;++i){
                        const double at=i==32?target:from+(target-from)*i/32;
                        session.AdvanceTo(at);const auto s=session.Snapshot(true);observe(s);
                        if(s.latest.time<at-std::max(1e-15,circuit.config.maxStep*1e-3))
                            throw std::runtime_error("Extended run did not reach its requested checkpoint");
                    }
                    row["validated_until"]=std::max(from,target);
                    row["extended_wall_seconds"]=std::chrono::duration<double>(std::chrono::steady_clock::now()-extendedStart).count();
                    row["waveform_minimum"]=minimum;row["waveform_maximum"]=maximum;row["waveform_signals"]=circuit.config.signals;
                    for(const auto& check:validation.at(relative).value("checks",nlohmann::json::array())){
                        const auto signal=row.at("pin_signals").at(check.at("reference").get<std::string>()).at(check.at("pin").get<std::string>()).get<std::string>();
                        const auto found=std::find(circuit.config.signals.begin(),circuit.config.signals.end(),signal);
                        if(found==circuit.config.signals.end())throw std::runtime_error("Unobserved validation pin: "+signal);
                        const auto index=found-circuit.config.signals.begin();
                        if(check.contains("minimum_span")&&maximum[index]-minimum[index]<check.at("minimum_span").get<double>())
                            throw std::runtime_error("Expected waveform activity missing at "+check.at("reference").get<std::string>()+"."+check.at("pin").get<std::string>());
                        if((check.contains("minimum")&&minimum[index]<check.at("minimum").get<double>())||(check.contains("maximum")&&maximum[index]>check.at("maximum").get<double>()))
                            throw std::runtime_error("Waveform outside expected range at "+signal);
                    }
                    row["functional_checks"]=validation.at(relative).value("checks",nlohmann::json::array()).size();
                }
            }
        }catch(const std::exception& e){row["status"]="failed";row["error"]=e.what();}
        report["examples"].push_back(row);std::ofstream(destination)<<report.dump(2)<<'\n';
        std::cerr<<row.dump()<<std::endl;
        BOOST_CHECK_MESSAGE(row.at("status")!="failed",relative+": "+row.value("error",std::string()));
    }
    BOOST_CHECK(!report["examples"].empty());
}

BOOST_FIXTURE_TEST_CASE(BundledExampleProjectsLoadTheirFirmwareAndRequestOnlyTheirOwnHostAccess,KI_TEST::SCHEMATIC_TEST_FIXTURE)
{
    const auto root=fs::path(CIRCUITALIVE_TEST_EXAMPLES);
    std::ifstream input(root/"catalog.json");const auto manifest=nlohmann::json::parse(input);
    const auto examples=LoadExamples(root);
    for(const auto& example:examples)BOOST_TEST_CONTEXT(example.id)
    {
        LoadSchematic(wxFileName(W(example.schematic)));
        auto circuit=CaptureSchematic(*m_schematic,true).circuit;
        const auto requests=HostConnectionRequests(circuit.config.programmableDevices);
        BOOST_CHECK_EQUAL(!requests.empty(),example.externalAccess);
        for(const auto& device:circuit.config.programmableDevices)
            if(device.engine=="javascript")BOOST_CHECK(!device.firmware.empty());
        INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);
        if(example.externalAccess)
        {
            BOOST_CHECK_THROW(session.Configure(circuit.netlist,circuit.config),std::runtime_error);
            continue; // Opening a project alone must never authorize an endpoint.
        }
        session.Configure(circuit.netlist,circuit.config);
        double duration=.002;
        for(const auto& entry:manifest.at("examples"))if(entry.at("id")==example.id)duration=entry.at("test_duration");
        for(double time=.0001;time<duration;time+=.0001)session.AdvanceTo(time);
        session.AdvanceTo(duration);
        const auto snapshot=session.Snapshot();
        BOOST_CHECK(snapshot.state==SIM_SESSION_STATE::PAUSED);
        for(double value:snapshot.latest.values)BOOST_CHECK(std::isfinite(value));
        if(example.id=="stm32_duplo")
            for(const auto& device:circuit.config.programmableDevices)
                for(const auto& binding:device.bindings)
                    if(binding.id=="PB8"||binding.id=="PB9"||binding.id=="PB10"
                        ||(device.device.starts_with("stm32f427")&&binding.id=="PB11"))
                    {
                        const auto signal=std::find(circuit.config.signals.begin(),circuit.config.signals.end(),binding.signal);
                        BOOST_REQUIRE(signal!=circuit.config.signals.end());
                        BOOST_CHECK_MESSAGE(snapshot.latest.values[signal-circuit.config.signals.begin()]>3.,
                            device.id+" "+binding.id+" did not report successful peripheral operation");
                    }
    }
}

// Opt-in boot/application check of an actual menu project, including the analog
// partitioner. Keep slow SDK boots out of the ordinary catalog packaging check.
BOOST_FIXTURE_TEST_CASE(BundledNewFeatureFunctionalFirmwareCheck,KI_TEST::SCHEMATIC_TEST_FIXTURE)
{
    const char* selected=std::getenv("CIRCUITALIVE_EXAMPLE_FUNCTIONAL");
    if(!selected)return;
    const std::string id=selected;
    BOOST_REQUIRE(id=="esp8266_blink"||id=="esp8266_io"||id=="esp32_io"||id=="esp_wifi_udp"
                  ||id=="esp32_wifi_http"||id=="Uno_Display_16x2");
    const auto examples=LoadExamples(CIRCUITALIVE_TEST_EXAMPLES);
    const auto example=std::find_if(examples.begin(),examples.end(),[&](const auto& e){return e.id==id;});
    BOOST_REQUIRE(example!=examples.end());
    LoadSchematic(wxFileName(W(example->schematic)));
    auto circuit=CaptureSchematic(*m_schematic,true).circuit;
    const bool http=id=="esp32_wifi_http",lcd=id=="Uno_Display_16x2";
#ifndef _WIN32
    const unsigned port=http?FreePort():0;
    FD peer;
    const auto connectRequest=[&]{
        peer.value=socket(AF_INET,SOCK_STREAM,0);BOOST_REQUIRE(peer.value>=0);
        sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        address.sin_port=htons(port);
        BOOST_REQUIRE_EQUAL(connect(peer.value,reinterpret_cast<sockaddr*>(&address),sizeof(address)),0);
        BOOST_REQUIRE(fcntl(peer.value,F_SETFL,O_NONBLOCK)>=0);
        const std::string request="GET / HTTP/1.0\r\n\r\n";
        BOOST_REQUIRE_EQUAL(send(peer.value,request.data(),request.size(),0),int(request.size()));
    };
#else
    BOOST_REQUIRE_MESSAGE(!http,"This opt-in socket client is currently Linux-only");
#endif
    for(auto& device:circuit.config.programmableDevices)
    {
        auto options=nlohmann::json::parse(device.optionsJson);
        if(lcd&&options.contains("arduinoIde"))
            options["arduinoIde"]=0; // Exercise the supplied sketch without an IDE port.
#ifndef _WIN32
        if(http&&UsesHostBridge(device))options["port"]=port;
#endif
        device.optionsJson=options.dump();
    }
    if(lcd)std::erase_if(circuit.config.programmableDevices,[](const auto& device){return UsesHostBridge(device);});
    const char* benchmarkEnv=std::getenv("CIRCUITALIVE_EXAMPLE_BENCHMARK");
    const bool benchmark=benchmarkEnv&&*benchmarkEnv;
    circuit.config.horizon=benchmark?6:4;
    circuit.config.synchronizeAdvances=true;
    circuit.config.hostAccessGrants=HostAccessGrantsFor(HostConnectionRequests(circuit.config.programmableDevices));
    ANALOG_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER,std::chrono::seconds(120));
    session.Configure(circuit.netlist,circuit.config);
    std::string response;
    bool complete=false;
    bool blinkHigh=false,blinkLow=false;
    const bool blink=id=="esp8266_blink";
    const auto started=std::chrono::steady_clock::now();
    double time=0;
    const auto high=[&](const SIM_SESSION_SNAPSHOT& sample,const std::string& reference,const std::string& pin){
        const auto device=std::find_if(circuit.config.programmableDevices.begin(),circuit.config.programmableDevices.end(),
                                       [&](const auto& d){return d.id==reference;});
        if(device==circuit.config.programmableDevices.end())throw std::runtime_error("Missing MCU "+reference);
        const auto binding=std::find_if(device->bindings.begin(),device->bindings.end(),[&](const auto& b){return b.id==pin;});
        if(binding==device->bindings.end())throw std::runtime_error("Missing pin "+pin);
        const auto signal=std::find(circuit.config.signals.begin(),circuit.config.signals.end(),binding->signal);
        if(signal==circuit.config.signals.end())throw std::runtime_error("Missing observed signal "+binding->signal);
        return sample.latest.values.at(signal-circuit.config.signals.begin())>3.;
    };
    while(time<3&&!complete)
    {
        time+=.025;session.AdvanceTo(time);
        const auto sample=session.Snapshot(true);
        if(lcd)
        {
            const auto display=nlohmann::json::parse(sample.presentation.at("DS1"));
            std::string cells;for(const auto& c:display.at("cells"))cells+=char(c.get<unsigned>());
            complete=display.at("powered").get<bool>()&&display.at("display").get<bool>()
                &&cells.find("CircuitAliveEDA!")!=std::string::npos&&cells.find("Running")!=std::string::npos;
        }
        else if(blink)
        {
            // Ignore boot strapping. Observe both driven phases after setup.
            if(time>.2)
            {
                blinkHigh|=high(sample,"U1","GPIO2");
                blinkLow|=!high(sample,"U1","GPIO2");
            }
            complete=blinkHigh&&blinkLow;
        }
        else if(id=="esp_wifi_udp")
            complete=high(sample,"U1","GPIO4")&&high(sample,"U2","GPIO4")
                &&high(sample,"U1","GPIO2")&&high(sample,"U2","GPIO2");
        else if(!http)complete=time>=.05&&high(sample,"U1","GPIO2");
#ifndef _WIN32
        else
        {
            if(peer.value<0&&high(sample,"U1","GPIO4"))
                connectRequest();
            if(peer.value>=0)
            {
                char data[4096];const auto count=recv(peer.value,data,sizeof(data),0);
                if(count>0)response.append(data,count);
                complete=response.starts_with("HTTP/1.0 200 OK\r\n")
                    &&response.find("CircuitAlive ESP OK\n")!=std::string::npos&&high(sample,"U1","GPIO2");
            }
        }
#endif
    }
    BOOST_CHECK_MESSAGE(complete,id+" did not reach its documented result");
    BOOST_TEST_MESSAGE(id<<" functional result at "<<time<<" simulated seconds; "<<session.PartitionCount()<<" analog partitions");
    BOOST_TEST_MESSAGE("Boot/application wall seconds: "
        <<std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count());
    if(benchmark)
    {
        // Measure application execution after SDK boot. Continue far enough
        // to catch queues that would otherwise fill after the first reply.
        time=std::max(time,1.5);session.AdvanceTo(time);session.Snapshot(true);
        const auto measured=std::chrono::steady_clock::now();
        for(unsigned i=1;i<=40;++i){session.AdvanceTo(time+i*.025);session.Snapshot(true);}
        const double wall=std::chrono::duration<double>(std::chrono::steady_clock::now()-measured).count();
        BOOST_TEST_MESSAGE(id<<" steady simulation speed: "<<1/wall<<"x (1 simulated second / "<<wall<<" wall seconds)");
        session.AdvanceTo(5);session.Snapshot(true);
#ifndef _WIN32
        if(http)
        {
            close(peer.value);peer.value=-1;response.clear();connectRequest();
            for(unsigned i=1;i<=20&&response.find("CircuitAlive ESP OK\n")==std::string::npos;++i)
            {
                session.AdvanceTo(5+i*.025);session.Snapshot(true);
                char data[4096];const auto count=recv(peer.value,data,sizeof(data),0);
                if(count>0)response.append(data,count);
            }
            BOOST_CHECK(response.starts_with("HTTP/1.0 200 OK\r\n"));
            BOOST_CHECK(response.find("CircuitAlive ESP OK\n")!=std::string::npos);
        }
#endif
    }
}

BOOST_FIXTURE_TEST_CASE(CatalogQ17KeepsCallbackVectorsStableAcrossResume,KI_TEST::SCHEMATIC_TEST_FIXTURE)
{
    const auto file=fs::path(CIRCUITALIVE_TEST_EXAMPLES).parent_path()/"q17/Q17ng.kicad_sch";
    LoadSchematic(wxFileName(W(file)));auto circuit=CaptureSchematic(*m_schematic,true).circuit;
    BOOST_CHECK_EQUAL(circuit.config.spiceCompatibility,"ngspice");
    for(const auto& binding:circuit.modelBindings)BOOST_CHECK(!binding.imported);
    BOOST_CHECK(circuit.netlist.find("PWL(")!=std::string::npos);
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);
    session.Configure(circuit.netlist,circuit.config);
    for(unsigned i=1;i<=20;++i)
    {
        session.AdvanceTo(i*.0001);const auto snapshot=session.Snapshot();
        BOOST_CHECK_EQUAL(snapshot.latest.values.size(),circuit.config.signals.size());
        BOOST_CHECK_GE(snapshot.latest.time,i*.0001-1e-12);
        for(double value:snapshot.latest.values)BOOST_CHECK(std::isfinite(value));
    }
}

BOOST_FIXTURE_TEST_CASE(LegacyRoyerImportsOnlyNumericCouplingAndProducesAnOscillatingTransformer,KI_TEST::SCHEMATIC_TEST_FIXTURE)
{
    const auto path=fs::path(CIRCUITALIVE_TEST_EXAMPLES).parent_path()/"power_supplies/royer/royer1.kicad_sch";
    LoadSchematic(wxFileName(W(path)));SCH_TEXT* annotation=nullptr;
    for(auto* item:m_schematic->RootScreen()->Items().OfType(SCH_TEXT_T)){
        auto* text=static_cast<SCH_TEXT*>(item);if(text->GetText().StartsWith("K1 L1"))annotation=text;
    }
    BOOST_REQUIRE(annotation);const auto original=annotation->GetText();
    const auto captured=CaptureSchematic(*m_schematic,true);const auto& circuit=captured.circuit;
    std::size_t count=0,at=0;while((at=circuit.netlist.find("\nKca_imported_",at))!=std::string::npos){++count;++at;}
    BOOST_CHECK_EQUAL(count,6u);
    std::size_t output=0;
    for(std::size_t i=0;i<captured.locations.size();++i)if(captured.locations[i].reference=="R2"){
        const auto signal="v("+circuit.pinNodes.at(i).at("1")+")";
        const auto found=std::find(circuit.config.signals.begin(),circuit.config.signals.end(),signal);
        BOOST_REQUIRE(found!=circuit.config.signals.end());output=found-circuit.config.signals.begin();
    }
    ANALOG_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(circuit.netlist,circuit.config);
    session.AdvanceTo(.002);session.AdvanceTo(.02);
    BOOST_CHECK_GT(session.Snapshot().latest.values.at(output),3.);
    for(const auto* invalid:{"K1 L1 L2 1.1","K1 L1 L999 .98","K1 L1 L1 .98","K1 L1 L2 .98\nK2 l2 l1 .98"}){
        annotation->SetText(wxString::FromUTF8(invalid));BOOST_CHECK_THROW(CaptureSchematic(*m_schematic),std::runtime_error);
    }
    annotation->SetText(".control\nK1 L1 L2 .98\n.endc\nK2 L1 L2 .98 ; unsupported command tail");
    BOOST_CHECK(CaptureSchematic(*m_schematic).circuit.netlist.find("Kca_imported_")==std::string::npos);
    annotation->SetText(original);
}
BOOST_FIXTURE_TEST_CASE(BundledMemoryExampleKeepsItsSupplyReferenceAcrossLongAdvances,KI_TEST::SCHEMATIC_TEST_FIXTURE)
{
    const auto path=fs::path(CIRCUITALIVE_TEST_EXAMPLES)/"04_memoria/eprom_sram/memory_images.kicad_sch";
    LoadSchematic(wxFileName(W(path)));const auto circuit=CaptureSchematic(*m_schematic,true).circuit;
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(circuit.netlist,circuit.config);
    session.AdvanceTo(.021);session.AdvanceTo(.2);
    for(double value:session.Snapshot().latest.values)BOOST_CHECK(std::isfinite(value));
    BOOST_REQUIRE_EQUAL(circuit.config.memories.size(),2u);
    for(const auto& region:circuit.config.memories)
    {
        const auto memory=session.ReadMemory(region.id,0,16);
        BOOST_CHECK(std::equal(memory.image.data.begin(),memory.image.data.end(),region.initial.data.begin()));
        BOOST_CHECK(std::equal(memory.image.known.begin(),memory.image.known.end(),region.initial.known.begin()));
    }
}

BOOST_FIXTURE_TEST_CASE(HostModuleUnmodeledPinsRemainObservableWithoutOpeningExternalConnections,KI_TEST::SCHEMATIC_TEST_FIXTURE)
{
    const auto examples=LoadExamples(CIRCUITALIVE_TEST_EXAMPLES);
    LoadSchematic(wxFileName(W(examples.front().schematic)));
    auto& sheet=m_schematic->CurrentSheet();unsigned index=10;
    for(const auto* id:{"module_uart_host","module_wifi_at_host","module_esp32_at_host","converter_ft232rl_host"})
    {
        auto symbol=MakeHostInterfaceSymbol(id,sheet,{50000000,int(index)*10000000},index);
        ++index;sheet.LastScreen()->Append(symbol.release());
    }
    auto circuit=CaptureSchematic(*m_schematic,true).circuit;
    const auto requests=HostConnectionRequests(circuit.config.programmableDevices);
    BOOST_REQUIRE_EQUAL(requests.size(),4);
    circuit.config.hostAccessGrants=HostAccessGrantsFor(requests);
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);
    // Configure prepares the solver and resolves every observed pin, while I/O
    // remains idle until Advance. Floating/unmodeled pads need solver nodes too.
    BOOST_CHECK_NO_THROW(session.Configure(circuit.netlist,circuit.config));
}

#ifndef _WIN32
BOOST_FIXTURE_TEST_CASE(BundledWifiAtExampleServesARealHttpClientUsingItsIncludedStm32Firmware,KI_TEST::SCHEMATIC_TEST_FIXTURE)
{
    const auto examples=LoadExamples(CIRCUITALIVE_TEST_EXAMPLES);
    const auto example=std::find_if(examples.begin(),examples.end(),[](const auto& e){return e.id=="wifi_at_http";});
    BOOST_REQUIRE(example!=examples.end());LoadSchematic(wxFileName(W(example->schematic)));
    auto circuit=CaptureSchematic(*m_schematic,true).circuit;
    const unsigned port=FreePort();
    BOOST_REQUIRE_EQUAL(std::to_string(port).size(),5u);
    for(auto& device:circuit.config.programmableDevices)
    {
        if(UsesHostBridge(device))
        {
            auto options=nlohmann::json::parse(device.optionsJson);options["port"]=port;device.optionsJson=options.dump();
        }
        else if(device.engine=="javascript")
        {
            const std::string command="AT+CIPSERVER=1,07777";
            const auto found=std::search(device.firmware.begin(),device.firmware.end(),command.begin(),command.end());
            BOOST_REQUIRE(found!=device.firmware.end());
            // Isolate the test from user services without rebuilding firmware.
            // The fixed-width ASCII port is the only patched payload.
            const auto number=std::to_string(port);std::copy(number.begin(),number.end(),found+15);
        }
    }
    circuit.config.step=circuit.config.maxStep=.5e-6;
    circuit.config.horizon=1;
    circuit.config.hostAccessGrants=HostAccessGrantsFor(HostConnectionRequests(circuit.config.programmableDevices));
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(circuit.netlist,circuit.config);
    double time=0;
    bool listening=false;
    for(unsigned i=0;i<1500&&!listening;++i)
    {
        time+=.0001;session.AdvanceTo(time);
        const auto snapshot=session.Snapshot();
        for(const auto& [id,json]:snapshot.presentation)
            if(id=="U2")listening=nlohmann::json::parse(json).value("state","")=="listening";
    }
    BOOST_REQUIRE(listening);
    FD peer{socket(AF_INET,SOCK_STREAM,0)};BOOST_REQUIRE(peer.value>=0);
    sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);address.sin_port=htons(port);
    BOOST_REQUIRE_EQUAL(connect(peer.value,reinterpret_cast<sockaddr*>(&address),sizeof(address)),0);
    BOOST_REQUIRE(fcntl(peer.value,F_SETFL,O_NONBLOCK)>=0);
    const std::string request="GET / HTTP/1.0\r\n\r\n";
    BOOST_REQUIRE_EQUAL(send(peer.value,request.data(),request.size(),0),int(request.size()));
    std::string response;
    for(unsigned i=0;i<1500&&response.find("real STM32 firmware!\n")==std::string::npos;++i)
    {
        time+=.0001;session.AdvanceTo(time);char data[4096];const auto count=recv(peer.value,data,sizeof(data),0);
        if(count>0)response.append(data,count);
    }
    BOOST_CHECK(response.starts_with("HTTP/1.0 200 OK\r\n"));
    BOOST_CHECK(response.find("Hello through virtual Wi-Fi AT and real STM32 firmware!\n")!=std::string::npos);
}

BOOST_FIXTURE_TEST_CASE(BundledUartTerminalExampleEchoesBinaryDataThroughThePhysicalModule,KI_TEST::SCHEMATIC_TEST_FIXTURE)
{
    const auto examples=LoadExamples(CIRCUITALIVE_TEST_EXAMPLES);
    const auto example=std::find_if(examples.begin(),examples.end(),[](const auto& e){return e.id=="terminal_tcp";});
    BOOST_REQUIRE(example!=examples.end());LoadSchematic(wxFileName(W(example->schematic)));
    auto circuit=CaptureSchematic(*m_schematic,true).circuit;
    const unsigned port=FreePort();
    for(auto& device:circuit.config.programmableDevices)if(UsesHostBridge(device))
    {
        auto options=nlohmann::json::parse(device.optionsJson);options["port"]=port;device.optionsJson=options.dump();
    }
    circuit.config.step=circuit.config.maxStep=.5e-6;circuit.config.horizon=1;
    circuit.config.hostAccessGrants=HostAccessGrantsFor(HostConnectionRequests(circuit.config.programmableDevices));
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(circuit.netlist,circuit.config);
    double time=0;bool listening=false;
    for(unsigned i=0;i<200&&!listening;++i)
    {
        time+=.0001;session.AdvanceTo(time);
        listening=nlohmann::json::parse(session.Snapshot().presentation.at("U2")).value("state","")=="listening";
    }
    BOOST_REQUIRE(listening);
    FD peer{socket(AF_INET,SOCK_STREAM,0)};BOOST_REQUIRE(peer.value>=0);
    sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);address.sin_port=htons(port);
    BOOST_REQUIRE_EQUAL(connect(peer.value,reinterpret_cast<sockaddr*>(&address),sizeof(address)),0);
    BOOST_REQUIRE(fcntl(peer.value,F_SETFL,O_NONBLOCK)>=0);
    std::string received;
    auto advance=[&]{time+=.0001;session.AdvanceTo(time);char bytes[1024];const auto n=recv(peer.value,bytes,sizeof(bytes),0);if(n>0)received.append(bytes,n);};
    for(unsigned i=0;i<300&&received.find("UART echo\r\n")==std::string::npos;++i)advance();
    BOOST_REQUIRE(received.find("UART echo\r\n")!=std::string::npos);received.clear();
    const std::string payload("echo\0\xc0\xdb",7);
    BOOST_REQUIRE_EQUAL(send(peer.value,payload.data(),payload.size(),0),int(payload.size()));
    for(unsigned i=0;i<200&&received.size()<payload.size();++i)advance();
    BOOST_CHECK_EQUAL(received,payload);
    received.clear();std::string burst;
    for(unsigned i=0;i<256;++i)burst.push_back(static_cast<char>(i));
    BOOST_REQUIRE_EQUAL(send(peer.value,burst.data(),burst.size(),0),int(burst.size()));
    for(unsigned i=0;i<600&&received.size()<burst.size();++i)advance();
    BOOST_CHECK_EQUAL(received,burst);
}
#endif

// Exercise the editor scheduler: direct worker audits use short checkpoints and
// cannot detect an oversized first Play/Resume request on a slow analog circuit.
BOOST_FIXTURE_TEST_CASE( ClassDPlaybackAdaptsBeforeItsFirstFrameAndAfterResume,
                         KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    const auto path = fs::path( CIRCUITALIVE_TEST_EXAMPLES ).parent_path()
            / "class-d/Class-D.kicad_sch";
    LoadSchematic( wxFileName( W( path ) ) );
    auto circuit = CaptureSchematic( *m_schematic, true ).circuit;
    SESSION_RUNNER runner( CIRCUITALIVE_TEST_WORKER );
    SIMULATION_PREFERENCES preferences;
    preferences.workerTimeoutSeconds = 1;
    runner.SetPreferences( preferences );
    runner.Start( std::move( circuit ) );
    auto await = [&]( auto predicate )
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 10 );
        while( std::chrono::steady_clock::now() < deadline )
        {
            auto view = runner.View();
            BOOST_REQUIRE_MESSAGE( view.state != EDITOR_SESSION_STATE::FAILED, view.error );
            if( predicate( view ) ) return view;
            std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );
        }
        BOOST_FAIL( "Class-D editor playback did not make progress" );
        return runner.View();
    };
    await( []( const auto& view ) { return view.sample.latest.time >= 50e-6; } );
    runner.Pause();
    const auto paused = await( []( const auto& view )
            { return view.state == EDITOR_SESSION_STATE::PAUSED; } );
    runner.Resume();
    await( [&]( const auto& view )
            { return view.sample.latest.time >= paused.sample.latest.time + 50e-6; } );
    runner.Pause();
    const auto changed = await( []( const auto& view )
            { return view.state == EDITOR_SESSION_STATE::PAUSED; } );
    runner.SetSpeed( 2 );
    preferences.playbackSpeed = 2;
    preferences.refreshRateHz = 60;
    runner.SetPreferences( preferences );
    runner.Resume();
    await( [&]( const auto& view )
            { return view.sample.latest.time >= changed.sample.latest.time + 50e-6; } );
    runner.Stop();
    await( []( const auto& view ) { return view.state == EDITOR_SESSION_STATE::STOPPED; } );
}

BOOST_FIXTURE_TEST_CASE( InfraredAudioDemoRetainsIndependentSolversWithLiveIndicators,
                         KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    const auto path = fs::path( CIRCUITALIVE_TEST_EXAMPLES )
            / "05_infravermelho/ir_audio/simulation_outputs_ir_audio.kicad_sch";
    LoadSchematic( wxFileName( W( path ) ) );
    auto circuit = CaptureSchematic( *m_schematic, true ).circuit;
    ConfigureVisualSignals( circuit );
    ConfigureSessionHistory( circuit );
    const auto parts = BuildAnalogPartitions( circuit.netlist, circuit.config );
    BOOST_REQUIRE_GE( parts.size(), 2u );
    bool independentAudio = false;
    for( const auto& part : parts )
        if( !part.config.audioChannels.empty() )
        {
            independentAudio = true;
            BOOST_CHECK( part.config.programmableDevices.empty() );
            BOOST_CHECK_GT( part.config.maxStep, circuit.config.maxStep );
        }
    BOOST_CHECK( independentAudio );
}

BOOST_FIXTURE_TEST_CASE( InfraredAudioDemoIndicatorsAndPcmMatchTheWholeCircuit,
                         KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    const auto path = fs::path( CIRCUITALIVE_TEST_EXAMPLES )
            / "05_infravermelho/ir_audio/simulation_outputs_ir_audio.kicad_sch";
    LoadSchematic( wxFileName( W( path ) ) );
    auto circuit = CaptureSchematic( *m_schematic, true ).circuit;
    ConfigureVisualSignals( circuit );
    const auto observations = ConfigureSessionHistory( circuit );
    ANALOG_SIM_SESSION split( CIRCUITALIVE_TEST_WORKER ), whole( CIRCUITALIVE_TEST_WORKER );
    split.Configure( circuit.netlist, circuit.config );
    whole.Configure( circuit.netlist, circuit.config, false );
    BOOST_REQUIRE_GE( split.PartitionCount(), 2u );
    for( const double time : { .000513, .002013, .010513, .012013 } )
    {
        split.AdvanceTo( time ); whole.AdvanceTo( time );
        const auto a = split.Snapshot( true, observations ), b = whole.Snapshot( true, observations );
        BOOST_REQUIRE_EQUAL( a.latest.values.size(), b.latest.values.size() );
        for( std::size_t i = 0; i < a.latest.values.size(); ++i )
            BOOST_CHECK_SMALL( a.latest.values[i] - b.latest.values[i], .002 );
        BOOST_REQUIRE_EQUAL( a.activity.size(), b.activity.size() );
        for( std::size_t i = 0; i < a.activity.size(); ++i )
            BOOST_CHECK_SMALL( a.activity[i].highValue - b.activity[i].highValue, .002 );
        BOOST_REQUIRE_EQUAL( a.audio.size(), b.audio.size() );
        BOOST_REQUIRE( !a.audio.empty() );
        for( std::size_t i = 0; i < a.audio.size(); ++i )
            BOOST_CHECK_LE( std::abs( int( a.audio[i] ) - int( b.audio[i] ) ), 32 );
        BOOST_CHECK_EQUAL( a.audioOverwritten, 0u );
        BOOST_CHECK_EQUAL( b.audioOverwritten, 0u );
    }
}

// Opt-in timing of the real editor controller, always capturing the shipped
// Demos project rather than a generated or experiment-local schematic.
BOOST_FIXTURE_TEST_CASE( InfraredAudioDemoEditorPlaybackTiming,
                         KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    const char* destination = std::getenv( "CIRCUITALIVE_IR_EDITOR_TIMING" );
    if( !destination ) return;
    const auto path = fs::path( CIRCUITALIVE_TEST_EXAMPLES )
            / "05_infravermelho/ir_audio/simulation_outputs_ir_audio.kicad_sch";
    LoadSchematic( wxFileName( W( path ) ) );
    const auto circuit = CaptureSchematic( *m_schematic, true ).circuit;
    auto configured = circuit;
    ConfigureVisualSignals( configured );
    const auto observations = ConfigureSessionHistory( configured );
    nlohmann::json diagnostic = nlohmann::json::array();
    for( const double batch : { .001, .008, .2 } )
    {
        ANALOG_SIM_SESSION direct( CIRCUITALIVE_TEST_WORKER );
        direct.Configure( configured.netlist, configured.config );
        direct.AdvanceTo( .03 ); direct.Snapshot( true, observations );
        const auto began = std::chrono::steady_clock::now();
        for( double at = .03 + batch; at <= .2300000001; at += batch )
        {
            direct.AdvanceTo( at ); direct.Snapshot( true, observations );
        }
        diagnostic.push_back( { { "batch", batch }, { "partitions", direct.PartitionCount() },
                { "wall", std::chrono::duration<double>( std::chrono::steady_clock::now() - began ).count() } } );
    }
    std::cerr << "Direct editor observations: " << diagnostic.dump() << std::endl;
    SESSION_RUNNER runner( CIRCUITALIVE_TEST_WORKER );
    runner.Start( circuit );
    const auto started = std::chrono::steady_clock::now();
    auto first = runner.View();
    while( first.state == EDITOR_SESSION_STATE::PREPARING )
    {
        BOOST_REQUIRE( std::chrono::steady_clock::now() - started < std::chrono::seconds( 10 ) );
        std::this_thread::sleep_for( std::chrono::milliseconds( 2 ) );
        first = runner.View();
    }
    BOOST_REQUIRE_MESSAGE( first.state == EDITOR_SESSION_STATE::RUNNING, first.error );
    const auto measured = std::chrono::steady_clock::now();
    std::size_t audio = 0, frames = 0;
    double previous = first.sample.latest.time;
    nlohmann::json checkpoints = nlohmann::json::array();
    while( std::chrono::steady_clock::now() - measured < std::chrono::seconds( 3 ) )
    {
        const auto view = runner.View();
        BOOST_REQUIRE_MESSAGE( view.state == EDITOR_SESSION_STATE::RUNNING, view.error );
        audio += runner.TakeAudio().size();
        if( view.sample.latest.time > previous ) { ++frames; previous = view.sample.latest.time; }
        if( checkpoints.empty() || std::chrono::duration<double>( std::chrono::steady_clock::now() - measured ).count()
                >= checkpoints.size() * .5 )
            checkpoints.push_back( { { "time", view.sample.latest.time }, { "samples", view.sample.samplesReceived },
                { "wall", std::chrono::duration<double>( std::chrono::steady_clock::now() - measured ).count() } } );
        std::this_thread::sleep_for( std::chrono::milliseconds( 8 ) );
    }
    const auto last = runner.View();
    const double wall = std::chrono::duration<double>( std::chrono::steady_clock::now() - measured ).count();
    const double simulated = last.sample.latest.time - first.sample.latest.time;
    nlohmann::json result = { { "schematic", W( path ).ToStdString( wxConvUTF8 ) }, { "wall_seconds", wall },
        { "simulated_seconds", simulated }, { "speed", simulated / wall }, { "frames", frames },
        { "audio_samples", audio }, { "checkpoints", checkpoints }, { "direct", diagnostic } };
    std::ofstream( destination ) << result.dump( 2 ) << '\n';
    std::cerr << result.dump() << std::endl;
}
