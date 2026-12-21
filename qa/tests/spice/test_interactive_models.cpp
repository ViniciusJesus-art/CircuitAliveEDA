/* Copyright (C) 2026 CircuitAliveEDA contributors. SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <circuitalive/circuit_snapshot.h>
#include <circuitalive/simulation_model.h>
#include <circuitalive/model_profiles.h>
#include <circuitalive/model_pin_mapping.h>
#include <circuitalive/model_catalog_index.h>
#include <filesystem>
#include <fstream>
#include <sim/platform_runtime.h>
#include <sim/host_bridge_access.h>
#include <nlohmann/json.hpp>
#include <cstdlib>

using namespace CIRCUITALIVE;
namespace fs = std::filesystem;

struct MODEL_FILES
{
    fs::path directory = fs::temp_directory_path() / ( "circuitalive-models-" + std::to_string( CIRCUITALIVE::ProcessId() ) );
    MODEL_FILES() { fs::create_directories( directory ); }
    ~MODEL_FILES() { std::error_code error; fs::remove_all( directory, error ); }
    fs::path Write( const std::string& name, const std::string& text )
    {
        auto path = directory / name;
        std::ofstream stream( path ); stream << text; stream.close();
        return path;
    }
};

static const char* dividerModel = R"MODEL({
  "schema_version":1,"backend":"ngspice","id":"divider","name":"User three-pin divider",
  "pins":[
    {"id":"in","label":"Input","role":"input","default_pin":"10"},
    {"id":"out","label":"Output","role":"output","default_pin":"20"},
    {"id":"gnd","label":"Return","role":"reference","default_pin":"30"}
  ],
  "parameters":[{"id":"ratio","label":"Upper resistance ratio","default":"1","min":0.01,"max":100}],
  "spice":{
    "instance":["X${id} ${pin:in} ${pin:out} ${pin:gnd} divider${id}"],
    "definitions":[".subckt divider${id} in out gnd","Rupper in out {1000*${param:ratio}}",
                   "Rlower out gnd 1000",".ends divider${id}"]
  }
})MODEL";

BOOST_FIXTURE_TEST_CASE(ModelAliasesResolveOnlyOneSiblingAndRejectTraversalAndCycles,MODEL_FILES)
{
    Write("core.casim",dividerModel);
    const auto alias=Write("alias.casim",R"({"alias_of":"core.casim"})");
    BOOST_CHECK_EQUAL(MODEL_REPOSITORY::Load(alias).id,"divider");
    for(const auto target:{"../core.casim","/tmp/core.casim","alias.casim","absent.casim"})
    {
        Write("bad.casim",nlohmann::json{{"alias_of",target}}.dump());
        BOOST_CHECK_THROW(MODEL_REPOSITORY::Load(directory/"bad.casim"),std::runtime_error);
    }
}

BOOST_FIXTURE_TEST_CASE(PortAliasesAlsoPreserveWiringOnSpiceModelsWithoutBehavioralBlocks,MODEL_FILES)
{
    auto json=nlohmann::json::parse(dividerModel);json["port_aliases"]={{"old_out","out"}};
    const auto model=MODEL_REPOSITORY::LoadText(json.dump());
    const auto pins=CanonicalModelPins(model,{{"old_out","20"}});
    BOOST_CHECK_EQUAL(pins.at("out"),"20");BOOST_CHECK(!pins.contains("old_out"));
    BOOST_CHECK_THROW(CanonicalModelPins(model,{{"old_out","20"},{"out","30"}}),std::runtime_error);
    json["port_aliases"]["old_out"]="missing";
    BOOST_CHECK_THROW(MODEL_REPOSITORY::LoadText(json.dump()),std::runtime_error);
}

BOOST_AUTO_TEST_CASE(NandFamiliesShareOneCoreWithDistinctElectricalProfilesAndLegacyIds)
{
    MODEL_REPOSITORY repository;
    const auto list=repository.List();
    BOOST_CHECK_EQUAL(std::count_if(list.begin(),list.end(),[](const auto& m){return m.id=="74xx00";}),1);
    struct PROFILE{const char* name;double vih,minimum,delay;};
    for(const auto spec:std::vector<PROFILE>{{"74HC00",.7,2,7e-9},{"74HCT00",.4,4.5,15e-9},
                                            {"74AC00",.7,2,4.5e-9},{"74LS00",.4,4.75,9e-9}})
    {
        CIRCUIT_COMPONENT c{"U1",std::string("74xx:")+spec.name,"",{}};
        const auto model=repository.SelectModel(c);
        for(const auto& pin:model.pins)c.pins[pin.defaultPin]="";
        const auto resolved=repository.Resolve(c);
        BOOST_CHECK_EQUAL(resolved.model.id,"74xx00");
        BOOST_CHECK_CLOSE(resolved.parameters.at("vih"),spec.vih,1e-7);
        BOOST_CHECK_CLOSE(resolved.parameters.at("vmin"),spec.minimum,1e-7);
        BOOST_CHECK_CLOSE(resolved.parameters.at("rise_delay"),spec.delay,1e-7);
        c.libraryId=std::string("External:")+spec.name;
        BOOST_CHECK_CLOSE(repository.Resolve(c).parameters.at("vih"),spec.vih,1e-7);
        std::string id=spec.name;std::transform(id.begin(),id.end(),id.begin(),[](unsigned char ch){return std::tolower(ch);});
        c.modelFile="builtin:"+id;c.libraryId="Custom:NAND";
        BOOST_CHECK_CLOSE(repository.Resolve(c).parameters.at("vih"),spec.vih,1e-7);
        if(id!="74ac00")
        {
            c.modelFile=(model.file.parent_path()/(id+".casim")).string();
            BOOST_CHECK_CLOSE(repository.Resolve(c).parameters.at("vmin"),spec.minimum,1e-7);
        }
    }
    CIRCUIT_COMPONENT old{"U1","74xx:74HCT00","",{}};
    for(const auto& p:repository.SelectModel(old).pins)old.pins[p.defaultPin]="";
    old.modelPins={{"i1_0","2"},{"i1_1","1"}};
    const auto migrated=repository.Resolve(old);
    BOOST_CHECK_EQUAL(migrated.pins.at("a1"),"2");BOOST_CHECK_EQUAL(migrated.pins.at("b1"),"1");
    BOOST_CHECK_EQUAL(ModelPinMapping(migrated.model,old).at("a1"),"2");
}

BOOST_AUTO_TEST_CASE(SharedFamiliesSelectElectricalProfilesBySymbolValueAndExplicitFile)
{
    MODEL_REPOSITORY repository;
    CIRCUIT_COMPONENT c{"U1","Regulator_Linear:L7805","",{}};
    for(const auto& p:repository.SelectModel(c).pins)c.pins[p.defaultPin]="";
    const auto v5=repository.Resolve(c);c.libraryId="Regulator_Linear:L7812";
    const auto v12=repository.Resolve(c);
    BOOST_CHECK_EQUAL(v5.model.file,v12.model.file);
    BOOST_CHECK_EQUAL(v5.parameters.at("vout"),5);BOOST_CHECK_EQUAL(v12.parameters.at("vout"),12);
    c.libraryId="Copied:L7812";BOOST_CHECK_EQUAL(repository.Resolve(c).parameters.at("vout"),12);
    c.libraryId="Regulator_Linear:L7805";c.modelFile="builtin:l7812";
    BOOST_CHECK_EQUAL(repository.Resolve(c).parameters.at("vout"),12);
    c.modelFile=(v5.model.file.parent_path()/"l7812.casim").string();
    BOOST_CHECK_EQUAL(repository.Resolve(c).parameters.at("vout"),12);
    c.modelFile.clear();BOOST_CHECK_EQUAL(repository.Resolve(c).parameters.at("vout"),5);
    c={"D1","Device:D","1N4148",{{"1",""},{"2",""}}};c.pinNames={{"1","K"},{"2","A"}};
    const auto fast=repository.Resolve(c);c.value="1N4007";const auto rectifier=repository.Resolve(c);
    BOOST_CHECK_EQUAL(fast.model.file,rectifier.model.file);
    BOOST_CHECK_CLOSE(fast.parameters.at("transit_time"),4e-9,1e-7);
    BOOST_CHECK_CLOSE(rectifier.parameters.at("transit_time"),2e-6,1e-7);
    BOOST_CHECK_EQUAL(fast.pins.at("a"),"2");BOOST_CHECK_EQUAL(rectifier.pins.at("k"),"1");
    c.libraryId="Copied:1N4148";c.value="D";c.pinNames.clear();
    BOOST_CHECK_CLOSE(repository.Resolve(c).parameters.at("transit_time"),4e-9,1e-7);
}

BOOST_FIXTURE_TEST_CASE(InheritedProfilesKeepLocalOverridesAndValidateLimitsAndChoices,MODEL_FILES)
{
    auto json=nlohmann::json::parse(dividerModel);
    json["parameters"].push_back({{"id","mode"},{"label","Mode"},{"type","choice"},{"choices",{"a","b"}},{"default","a"}});
    json["symbol_variants"]={
        {"profile",{{"parameter_defaults",{{"ratio","2"},{"mode","b"}}}}},
        {"Custom:Part",{{"inherits","profile"},{"parameter_limits",{{"ratio",{{"min",3},{"max",5}}}}},{"parameter_defaults",{{"ratio","4"}}}}}};
    const auto model=MODEL_REPOSITORY::LoadText(json.dump(),directory/"core.casim").ForSymbol("Custom:Part");
    BOOST_CHECK_EQUAL(model.parameters[0].defaultValue,"4");BOOST_CHECK_EQUAL(model.parameters[0].minimum,3);
    BOOST_CHECK_EQUAL(model.parameters[1].defaultValue,"b");
    json["symbol_variants"]["Custom:Part"]["parameter_defaults"]["ratio"]="2";
    BOOST_CHECK_THROW(MODEL_REPOSITORY::LoadText(json.dump()),std::runtime_error);
    json["symbol_variants"]["Custom:Part"]["parameter_defaults"]["ratio"]="4";
    json["symbol_variants"]["profile"]["parameter_defaults"]["mode"]="c";
    BOOST_CHECK_THROW(MODEL_REPOSITORY::LoadText(json.dump()),std::runtime_error);
    json["symbol_variants"]["profile"]["parameter_defaults"]["mode"]="a";
    Write("core.casim",json.dump());Write("typo.casim",R"({"alias_of":"core.casim","symbol_variant":"missing"})");
    BOOST_CHECK_THROW(MODEL_REPOSITORY::Load(directory/"typo.casim"),std::runtime_error);
    auto cycle=json;cycle["symbol_variants"]["profile"]={{"inherits","Custom:Part"}};
    BOOST_CHECK_THROW(MODEL_REPOSITORY::LoadText(cycle.dump()),std::runtime_error);
    cycle["symbol_variants"]["profile"]={{"inherits","absent"}};
    BOOST_CHECK_THROW(MODEL_REPOSITORY::LoadText(cycle.dump()),std::runtime_error);
}

BOOST_FIXTURE_TEST_CASE(SavingASelectedFamilyProfileKeepsItsLimitsOnAnotherSymbol,MODEL_FILES)
{
    auto json=nlohmann::json::parse(dividerModel);
    json["symbol_variants"]["builtin:second"]={{"parameter_defaults",{{"ratio","4"}}},
        {"parameter_limits",{{"ratio",{{"min",3},{"max",5}}}}}};
    const auto file=Write("core.casim",json.dump());
    const auto selected=MODEL_REPOSITORY::Load(file).ForSymbol("builtin:second");
    CIRCUIT_COMPONENT component{"U1","Custom:Other","",{{"10",""},{"20",""},{"30",""}}};
    MODEL_PROFILES(directory/"profiles.json").MakeDefault(component,selected);
    const auto reloaded=MODEL_REPOSITORY::Load(file).ForSymbol(component.libraryId);
    BOOST_CHECK_EQUAL(reloaded.parameters[0].defaultValue,"4");
    BOOST_CHECK_EQUAL(reloaded.parameters[0].minimum,3);BOOST_CHECK_EQUAL(reloaded.parameters[0].maximum,5);
    const auto unselected=MODEL_REPOSITORY::Load(file);
    BOOST_CHECK_EQUAL(unselected.parameters[0].defaultValue,"1");
}

// Optional comparison against a pre-migration snapshot. This exercises actual
// compiled templates and selection, rather than comparing the new JSON to itself.
BOOST_AUTO_TEST_CASE(SharedFamilyMigrationPreservesOriginalElectricalContracts)
{
    const char* baseline=std::getenv("CIRCUITALIVE_MODEL_BASELINE");
    if(!baseline){BOOST_TEST_MESSAGE("Set CIRCUITALIVE_MODEL_BASELINE to compare previous model files");return;}
    MODEL_REPOSITORY repository;unsigned checked=0;
    const auto modelRoot=repository.SelectModel({"U1","74xx:74HC00","",{}}).file.parent_path();
    for(const auto& entry:fs::directory_iterator(baseline))
    {
        if(entry.path().extension()!=".casim")continue;
        std::ifstream input(entry.path());const auto json=nlohmann::json::parse(input);
        if(json.contains("alias_of")||json.contains("runtime"))continue;
        const auto original=MODEL_REPOSITORY::Load(entry.path());
        const auto path=modelRoot/entry.path().filename();
        if(!fs::exists(path))continue;
        const auto migrated=MODEL_REPOSITORY::Load(path);
        if(migrated.id==original.id)continue;
        BOOST_TEST_CONTEXT(original.id)
        {
            CIRCUIT_COMPONENT c{"U1",original.libraryIds.front(),"1",{}};
            for(const auto& p:original.pins)c.pins[p.defaultPin]="";
            c.modelFile=entry.path().string();const auto old=repository.Resolve(c);
            auto compare=[&](const RESOLVED_MODEL& current)
            {
                BOOST_CHECK(old.pins==current.pins);BOOST_CHECK(old.parameters==current.parameters);
                auto a=old.model.instance,b=current.model.instance;std::sort(a.begin(),a.end());std::sort(b.begin(),b.end());
                BOOST_CHECK(a==b);BOOST_CHECK(old.model.definitions==current.model.definitions);
                for(const auto& p:old.model.parameters)
                {
                    const auto q=std::find_if(current.model.parameters.begin(),current.model.parameters.end(),[&](const auto& q){return q.id==p.id;});
                    BOOST_REQUIRE(q!=current.model.parameters.end());
                    BOOST_CHECK_EQUAL(q->minimum,p.minimum);BOOST_CHECK_EQUAL(q->maximum,p.maximum);
                }
            };
            c.modelFile=path.string();compare(repository.Resolve(c));
            c.modelFile="builtin:"+original.id;compare(repository.Resolve(c));
            c.modelFile.clear();
            for(const auto& library:original.libraryIds){c.libraryId=library;compare(repository.Resolve(c));}
            ++checked;
        }
    }
    BOOST_CHECK_GE(checked,268u);
}

static std::vector<CIRCUIT_COMPONENT> Divider( const fs::path& directory )
{
    std::vector<CIRCUIT_COMPONENT> c = {
        { "V1", "Simulation_SPICE:VDC", "5", { { "1", "supply" }, { "2", "return" } } },
        { "U1", "MyLibrary:NeverCompiledIntoCircuitAlive", "Divider",
          { { "10", "supply" }, { "20", "output" }, { "30", "return" } } }
    };
    c[1].modelFile = "divider.casim";
    c[1].projectDirectory = directory.string();
    return c;
}

static double Output( const std::vector<CIRCUIT_COMPONENT>& components )
{
    auto circuit = BuildCircuitSnapshot( components );
    circuit.config.signals = { "v(" + circuit.pinNodes[1].at( "20" ) + ")" };
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config );
    session.AdvanceTo( 0.02 );
    return session.Snapshot().latest.values.at( 0 );
}

BOOST_FIXTURE_TEST_CASE( UserModelWithThreePinsAndSubcircuitNeedsNoCatalogueEntry, MODEL_FILES )
{
    Write( "divider.casim", dividerModel );
    auto components = Divider( directory );
    BOOST_CHECK_CLOSE( Output( components ), 2.5, 1e-5 );
    components[1].modelParameters["ratio"] = "3";
    BOOST_CHECK_CLOSE( Output( components ), 1.25, 1e-5 );
    // Explicit physical mapping can use arbitrary pin numbers from another drawing.
    components[1].pins = { { "20", "output" }, { "A", "supply" }, { "G", "return" } };
    components[1].modelPins = { { "in", "A" }, { "out", "20" }, { "gnd", "G" } };
    BOOST_CHECK_CLOSE( Output( components ), 1.25, 1e-5 );
}

BOOST_FIXTURE_TEST_CASE( EditingModelFileTakesEffectOnNextSnapshotWithoutRecompilation, MODEL_FILES )
{
    Write( "divider.casim", dividerModel );
    const auto components = Divider( directory );
    const auto first = BuildCircuitSnapshot( components );
    BOOST_CHECK_CLOSE( Output( components ), 2.5, 1e-5 );
    std::string edited = dividerModel;
    const auto position = edited.find( "\"default\":\"1\"" );
    BOOST_REQUIRE( position != std::string::npos );
    edited.replace( position, std::string( "\"default\":\"1\"" ).size(), "\"default\":\"3\"" );
    Write( "divider.casim", edited );
    BOOST_CHECK_CLOSE( Output( components ), 1.25, 1e-5 );
    BOOST_CHECK_NE( first.netlist, BuildCircuitSnapshot( components ).netlist );
}

BOOST_FIXTURE_TEST_CASE( ModelFilesValidateSchemaParametersAndPinMapping, MODEL_FILES )
{
    Write( "divider.casim", dividerModel );
    auto components = Divider( directory );
    components[1].modelPins["out"] = "10";
    BOOST_CHECK_THROW( BuildCircuitSnapshot( components ), std::runtime_error );
    components = Divider( directory );
    components[1].modelParameters["ratio"] = "0";
    BOOST_CHECK_THROW( BuildCircuitSnapshot( components ), std::runtime_error );
    components[1].modelParameters["ratio"] = "1\n.control\nquit";
    BOOST_CHECK_THROW( BuildCircuitSnapshot( components ), std::runtime_error );
    components = Divider( directory );
    components[1].modelParameters["typo"] = "1";
    BOOST_CHECK_THROW( BuildCircuitSnapshot( components ), std::runtime_error );
    components = Divider( directory );
    components[1].pins["99"] = "";
    BOOST_CHECK_THROW( BuildCircuitSnapshot( components ), std::runtime_error );
    Write( "divider.casim", "{\"schema_version\":99,\"backend\":\"digital\"}" );
    BOOST_CHECK_THROW( BuildCircuitSnapshot( Divider( directory ) ), std::runtime_error );
    Write( "divider.casim", "invalid json" );
    BOOST_CHECK_THROW( MODEL_REPOSITORY::Load( directory / "divider.casim" ), std::runtime_error );
}

BOOST_FIXTURE_TEST_CASE( ModelCatalogIsolatesUnusedInvalidEntriesWithoutHidingSelectedErrors, MODEL_FILES )
{
    Write( "divider.casim", dividerModel );
    const auto invalidFile = Write( "broken.casim", R"JSON({
        "schema_version":2,"backend":"ngspice+runtime","id":"broken","name":"Broken adapter",
        "pins":[{"id":"vcc","label":"VCC","default_pin":"1"},
                {"id":"gnd","label":"GND","default_pin":"2"}],
        "runtime":{"api_version":1,"engine":"native","device":"unknown_host_backend",
                   "vcc":"vcc","gnd":"gnd","pins":[]},
        "matches":{"library_ids":["Custom:BrokenAdapter"]}
    })JSON" );
    Write( "malformed.casim", "invalid json" );
    MODEL_REPOSITORY repository( { directory } );
    BOOST_REQUIRE_EQUAL( repository.List().size(), 3 );
    for( const auto& entry : repository.List() )
        if( entry.id == "broken" )
        {
            BOOST_CHECK( !entry.catalogError.empty() );
            BOOST_CHECK( !entry.runtime );
            BOOST_CHECK( entry.instance.empty() );
            BOOST_CHECK_THROW( entry.ForSymbol( "Custom:BrokenAdapter" ), std::runtime_error );
        }
    auto component = Divider( directory )[1];
    component.modelFile = "builtin:divider";
    BOOST_CHECK_EQUAL( repository.Resolve( component ).model.id, "divider" );
    component.modelFile = "builtin:broken";
    auto hasOriginalError = [&]( const std::runtime_error& error )
    {
        const std::string message = error.what();
        return message.find( invalidFile.string() ) != std::string::npos
            && message.find( "Invalid programmable runtime descriptor" ) != std::string::npos;
    };
    BOOST_CHECK_EXCEPTION( repository.SelectModel( component ), std::runtime_error, hasOriginalError );
    component.modelFile.clear();component.libraryId = "Custom:BrokenAdapter";
    BOOST_CHECK_EXCEPTION( repository.SelectModel( component ), std::runtime_error, hasOriginalError );
    component.modelFile = invalidFile.string();
    BOOST_CHECK_EXCEPTION( repository.SelectModel( component ), std::runtime_error, hasOriginalError );
}

BOOST_FIXTURE_TEST_CASE( HostBridgeLedCircuitRunsWithoutConsentDespiteAnInvalidUnusedAdapter, MODEL_FILES )
{
    const auto adapter = MODEL_REPOSITORY().SelectModel(
        { "U1", "Interface_USB:FT232RL", "FT232RL", {}, false, {}, "builtin:converter_ft232rl_host" } );
    std::ifstream input( adapter.file );
    auto json = nlohmann::json::parse( input );
    json["runtime"]["device"] = "unsupported_host_device";
    fs::create_directory( directory / "models" );
    Write( "models/converter_ft232rl_host.casim", json.dump() );
    std::vector<CIRCUIT_COMPONENT> parts = {
        { "V1", "Simulation_SPICE:VDC", "5", {{"1","supply"},{"2","0"}} },
        { "R1", "Device:R", "330", {{"1","supply"},{"2","anode"}} },
        { "D1", "Device:LED", "LED", {{"1","0"},{"2","anode"}} }
    };
    for( auto& part : parts ) part.projectDirectory = directory.string();
    auto circuit = BuildCircuitSnapshot( parts );
    BOOST_CHECK( circuit.config.programmableDevices.empty() );
    const auto requests = HostConnectionRequests( circuit.config.programmableDevices );
    BOOST_CHECK( requests.empty() );
    BOOST_CHECK_NO_THROW( ValidateHostAccess( requests, {} ) );
    BOOST_CHECK( circuit.netlist.find( "host_uart" ) == std::string::npos );
    circuit.config.signals = { "v(" + circuit.pinNodes[2].at( "2" ) + ")" };
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config );
    session.AdvanceTo( .001 );
    const auto snapshot = session.Snapshot();
    BOOST_REQUIRE( !snapshot.latest.values.empty() );
    BOOST_CHECK_GT( snapshot.latest.values[0], 1. );
    BOOST_CHECK_LT( snapshot.latest.values[0], 4. );
}

BOOST_FIXTURE_TEST_CASE( PinCountFilterCombinesSearchAndCategoryWithoutChangingModelIndices, MODEL_FILES )
{
    auto divider = MODEL_REPOSITORY::LoadText( dividerModel );
    divider.category = "Analog/Dividers";
    auto resistor = MODEL_REPOSITORY().SelectModel( { "R1", "Device:R", "1k", {} } );
    resistor.category = "Analog/Passive";
    auto other = divider; other.id = "other"; other.name = "Other divider"; other.category = "Custom";
    MODEL_CATALOG_INDEX index( { divider, resistor, other } );
    BOOST_CHECK_EQUAL( index.Find( "" ).size(), 3u );
    const auto twoPins = index.Find( "", "", 2 );
    BOOST_REQUIRE_EQUAL( twoPins.size(), 1u );
    BOOST_CHECK_EQUAL( index.Records().at( twoPins[0] ).model, 1u );
    BOOST_CHECK_EQUAL( index.Find( "", "", 3 ).size(), 2u );
    const auto threePins = index.Find( "divider", "Analog", 3 );
    BOOST_REQUIRE_EQUAL( threePins.size(), 1u );
    BOOST_CHECK_EQUAL( index.Records().at( threePins[0] ).model, 0u );
    BOOST_CHECK( index.Find( "divider", "Analog", 2 ).empty() );
    BOOST_CHECK( index.Find( "", "", 0 ).empty() );
    BOOST_CHECK( index.Find( "", "", 8 ).empty() );
}

BOOST_FIXTURE_TEST_CASE( PinConnectionsPreserveSavedChoicesAndSwapOccupiedPins, MODEL_FILES )
{
    const auto model = MODEL_REPOSITORY::LoadText( dividerModel );
    auto component = Divider( directory )[1];
    auto mapping = ModelPinMapping( model, component );
    BOOST_CHECK_EQUAL( mapping.at( "in" ), "10" );
    AssignModelPin( mapping, "in", "20" );
    BOOST_CHECK_EQUAL( mapping.at( "in" ), "20" );
    BOOST_CHECK_EQUAL( mapping.at( "out" ), "10" );
    component.modelPins = mapping;
    BOOST_CHECK( ModelPinMapping( model, component ) == mapping );
    AssignModelPin( mapping, "in", "" );
    AssignModelPin( mapping, "in", "10" );
    BOOST_CHECK_EQUAL( mapping.at( "in" ), "10" );
    BOOST_CHECK( mapping.at( "out" ).empty() );
    BOOST_CHECK_EQUAL( mapping.at( "gnd" ), "30" );

    // A saved connection takes priority over another port's default number.
    component.modelPins = { { "out", "10" } };
    mapping = ModelPinMapping( model, component );
    BOOST_CHECK( mapping.at( "in" ).empty() );
    BOOST_CHECK_EQUAL( mapping.at( "out" ), "10" );
    component.modelPins = { { "in", "missing" }, { "out", "30" }, { "gnd", "30" } };
    mapping = ModelPinMapping( model, component );
    BOOST_CHECK( mapping.at( "in" ).empty() );
    BOOST_CHECK_EQUAL( mapping.at( "out" ), "30" );
    BOOST_CHECK( mapping.at( "gnd" ).empty() );
}

BOOST_FIXTURE_TEST_CASE( ClickMappedPinsWithDifferentNamesSurviveProfileReloadAndSimulate, MODEL_FILES )
{
    Write( "divider.casim", dividerModel );
    auto components = Divider( directory );
    auto& component = components[1];
    component.pins = { { "A", "supply" }, { "20", "output" }, { "G", "return" } };
    component.pinNames = { { "A", "VCC" }, { "20", "SENSE" }, { "G", "VSS" } };
    const auto model = MODEL_REPOSITORY::LoadText( dividerModel );
    auto mapping = ModelPinMapping( model, component );
    AssignModelPin( mapping, "in", "G" );
    AssignModelPin( mapping, "gnd", "A" );
    AssignModelPin( mapping, "in", "A" ); // Swap the occupied return pin.
    component.modelPins = mapping;
    component.modelParameters["ratio"] = "3";
    const auto profile = directory / "click-mapping.json";
    MODEL_PROFILES( profile ).Save( component );
    component.modelFile.clear(); component.modelPins.clear(); component.modelParameters.clear();
    BOOST_REQUIRE( MODEL_PROFILES( profile ).Apply( component ) );
    BOOST_CHECK_EQUAL( component.modelPins.at( "in" ), "A" );
    BOOST_CHECK_EQUAL( component.modelPins.at( "gnd" ), "G" );
    BOOST_CHECK( ModelPinMapping( model, component ) == mapping );
    BOOST_CHECK_CLOSE( Output( components ), 1.25, 1e-5 );
}

BOOST_FIXTURE_TEST_CASE( AutomaticAssociationsComeFromModelFilesAndAmbiguityIsExplicit, MODEL_FILES )
{
    std::string text = dividerModel;
    text.insert( 1, "\"matches\":{\"library_ids\":[\"Custom:Divider\"]}," );
    Write( "divider.casim", text );
    auto components = Divider( directory );
    auto component = components[1]; component.modelFile.clear(); component.libraryId = "Custom:Divider";
    MODEL_REPOSITORY repository( { directory } );
    BOOST_CHECK_EQUAL( repository.Resolve( component ).model.id, "divider" );
    std::string other = text;
    auto pos = other.find( "\"id\":\"divider\"" );
    other.replace( pos, std::string( "\"id\":\"divider\"" ).size(), "\"id\":\"other\"" );
    Write( "other.casim", other );
    BOOST_CHECK_THROW( MODEL_REPOSITORY( { directory } ).Resolve( component ), std::runtime_error );
    component.modelFile = "divider.casim";
    BOOST_CHECK_EQUAL( MODEL_REPOSITORY( { directory } ).Resolve( component ).model.id, "divider" );
}

BOOST_AUTO_TEST_CASE( NamedTransistorsResolveAllPinOrdersAndSwitchElectrically )
{
    MODEL_REPOSITORY repository;
    for( const std::string order : { "CBE", "CEB", "BCE", "BEC", "EBC", "ECB" } ) BOOST_TEST_CONTEXT( order )
    {
        CIRCUIT_COMPONENT q{ "Q1", "Custom:Generic_NPN", "2n2222", {} };
        for( std::size_t i = 0; i < order.size(); ++i )
        {
            const auto number = std::to_string( i + 1 );
            q.pinNames[number] = std::string( 1, order[i] );
            q.pins[number] = order[i] == 'C' ? "collector" : order[i] == 'B' ? "base" : "0";
        }
        const auto resolved = repository.Resolve( q );
        BOOST_CHECK_EQUAL( resolved.model.selectedVariant, "part:2N2222" );
        const auto collector = resolved.pins.at( "c" );
        BOOST_CHECK_EQUAL( q.pinNames.at( collector ), "C" );
        BOOST_CHECK_EQUAL( q.pinNames.at( resolved.pins.at( "e" ) ), "E" );
        auto c = BuildCircuitSnapshot( {
            {"VS","Simulation_SPICE:VDC","5",{{"1","vcc"},{"2","0"}}},
            {"VB","Simulation_SPICE:VDC","0",{{"1","drive"},{"2","0"}}},
            {"RC","Device:R","1k",{{"1","vcc"},{"2","collector"}}},
            {"RB","Device:R","10k",{{"1","drive"},{"2","base"}}},q } );
        c.config.signals = { "v(" + c.pinNodes[4].at( collector ) + ")" };
        INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER ); session.Configure( c.netlist, c.config );
        session.AdvanceTo( .001 ); BOOST_CHECK_GT( session.Snapshot().latest.values[0], 4.9 );
        session.SetSourceValue( "Vca2", 5 ); session.AdvanceTo( .002 );
        BOOST_CHECK_LT( session.Snapshot().latest.values[0], .3 );
    }
}

BOOST_AUTO_TEST_CASE( NamedPartsUseLegacyIdentityAndRejectAmbiguousOrIncompletePinNames )
{
    MODEL_REPOSITORY repository;
    CIRCUIT_COMPONENT d{ "D1", "rectifier_schlib:D", "D", {{"1","0"},{"2","in"}} };
    d.pinNames = {{"1","K"},{"2","A"}};
    d.explicitSpiceModel = true; d.legacySpiceFields = {{"Sim.Name","1N4148"},{"Sim.Library","diode.mod"}};
    BOOST_CHECK_EQUAL( repository.Resolve( d ).model.selectedVariant, "part:1N4148" );
    d.value = "1N4007"; BOOST_CHECK_THROW( repository.Resolve( d ), std::runtime_error );
    d.value = "D"; d.pinNames["1"] = "A"; BOOST_CHECK_THROW( repository.Resolve( d ), std::runtime_error );
    d.pinNames = {{"1","K"},{"2","A"},{"3","A"}}; d.pins["3"] = "other";
    BOOST_CHECK_THROW( repository.Resolve( d ), std::runtime_error );
    d.modelFile = "builtin:diode"; d.pins.erase("3"); d.pinNames.clear();
    BOOST_CHECK_EQUAL( repository.Resolve( d ).model.id, "diode" ); // Explicit choice wins.
}

BOOST_FIXTURE_TEST_CASE( NamedPartAssociationsAreExtensibleAndAmbiguityIsExplicit, MODEL_FILES )
{
    std::string text = dividerModel;
    text.insert( 1, R"JSON("matches":{"part_names":["ACME123"],"pin_names":{"in":["VIN"],"out":["OUT"],"gnd":["GND"]}},)JSON" );
    Write( "divider.casim", text );
    CIRCUIT_COMPONENT c{ "U1", "Uncompiled:Drawing", " acme123 ", {{"A","in"},{"B","out"},{"C","0"}} };
    c.pinNames = {{"A","VIN"},{"B","OUT"},{"C","GND"}};
    MODEL_REPOSITORY repository( { directory } ); const auto r = repository.Resolve( c );
    BOOST_CHECK_EQUAL( r.pins.at("in"), "A" ); BOOST_CHECK_EQUAL( r.pins.at("gnd"), "C" );
    auto other = text; const auto at = other.find("\"id\":\"divider\"");
    other.replace(at,std::string("\"id\":\"divider\"").size(),"\"id\":\"other\"");
    Write( "other.casim", other ); BOOST_CHECK_THROW( MODEL_REPOSITORY( { directory } ).Resolve( c ), std::runtime_error );
}

BOOST_AUTO_TEST_CASE( LegacySourceParametersKeepTheirWaveformAndExplicitOverrides )
{
    MODEL_REPOSITORY repository;
    CIRCUIT_COMPONENT source{ "V1", "rectifier_schlib:VSIN", "VSIN", {{"1","supply"},{"2","0"}} };
    source.legacySpiceFields = {{"Sim.Params","dc = 0 ampl=\"1\" f=1k td=0 theta=0 phase=90 ac=1"}};
    auto r = repository.Resolve( source );
    BOOST_CHECK_EQUAL( r.model.id, "ac_voltage" ); BOOST_CHECK_EQUAL( r.parameters.at("frequency"), 1000 );
    BOOST_CHECK_EQUAL( r.parameters.at("amplitude"), 1 ); BOOST_CHECK_EQUAL( r.parameters.at("phase"), 90 );
    auto c = BuildCircuitSnapshot( {source,{"R1","Device:R","1k",{{"1","supply"},{"2","0"}}}} );
    c.config.signals = {"v("+c.pinNodes[0].at("1")+")"};
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER ); session.Configure(c.netlist,c.config);
    session.AdvanceTo(.001); BOOST_CHECK_CLOSE(session.Snapshot().latest.values[0],1,1);
    source.modelParameters["amplitude"]="2"; BOOST_CHECK_EQUAL(repository.Resolve(source).parameters.at("amplitude"),2);
    source.legacySpiceFields["Sim.Params"]="ampl='time > 1 ? 2 : 1' f=1k";
    source.modelParameters.clear(); BOOST_CHECK_THROW(repository.Resolve(source),std::runtime_error);
    source.legacySpiceFields["Sim.Params"]="ampl=1 f=1k f=2k"; BOOST_CHECK_THROW(repository.Resolve(source),std::runtime_error);
    source.legacySpiceFields["Sim.Params"]="ampl=1 unknown=2"; BOOST_CHECK_THROW(repository.Resolve(source),std::runtime_error);
    source.libraryId="legacy:VPULSE"; source.legacySpiceFields["Sim.Params"]="y1=0 y2=3 td=100n tr=1n tf=2n tw=20n per=100n";
    r=repository.Resolve(source); BOOST_CHECK_EQUAL(r.parameters.at("high"),3); BOOST_CHECK_CLOSE(r.parameters.at("period"),1e-7,1e-6);
}

BOOST_AUTO_TEST_CASE( LegacyPassiveParametersAreFallbacksAndDoNotReplaceNumericValues )
{
    MODEL_REPOSITORY repository;
    CIRCUIT_COMPONENT r{"R1","Device:R","470R",{{"1","in"},{"2","0"}}};
    r.legacySpiceFields={{"Sim.Params","r=999"}};
    BOOST_CHECK_EQUAL(repository.Resolve(r).parameters.at("resistance"),470);
    r.value="r=999"; BOOST_CHECK_EQUAL(repository.Resolve(r).parameters.at("resistance"),999);
    r.modelParameters["resistance"]="2k"; BOOST_CHECK_EQUAL(repository.Resolve(r).parameters.at("resistance"),2000);
    CIRCUIT_COMPONENT dc{"V1","sallen_key_schlib:VDC","ac=1",{{"1","in"},{"2","0"}}};
    dc.explicitSpiceModel=true; dc.legacySpiceFields={{"Sim.Device","V"},{"Sim.Type","DC"},{"Sim.Pins","1=+ 2=-"},{"Sim.Params","ac=1"}};
    BOOST_CHECK_EQUAL(repository.Resolve(dc).parameters.at("voltage"),0);
}

BOOST_AUTO_TEST_CASE( LedParametersArePerInstanceAndCurrentIsCalculatedByTheCircuit )
{
    std::vector<CIRCUIT_COMPONENT> components = {
        { "V1", "Simulation_SPICE:VDC", "5", { { "1", "supply" }, { "2", "0" } } },
        { "R1", "Device:R", "470R", { { "1", "supply" }, { "2", "a" } } },
        { "D1", "Device:LED", "LED", { { "1", "0" }, { "2", "a" } } },
        { "R2", "Device:R", "470R", { { "1", "supply" }, { "2", "b" } } },
        { "D2", "Device:LED", "LED", { { "1", "0" }, { "2", "b" } } }
    };
    components[2].modelParameters = { { "forward_voltage", "2V" }, { "reference_current", "20mA" },
        { "brightness_current", "5mA" }, { "rated_current", "1mA" } };
    components[4].modelParameters = { { "forward_voltage", "3.2V" }, { "reference_current", "20mA" } };
    auto circuit = BuildCircuitSnapshot( components );
    BOOST_CHECK_CLOSE( circuit.leds[0].brightnessCurrent, .005, 1e-8 );
    BOOST_CHECK_CLOSE( circuit.leds[0].ratedCurrent, .001, 1e-8 );
    BOOST_CHECK_CLOSE( circuit.leds[1].brightnessCurrent, .01, 1e-8 );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config );
    session.AdvanceTo( .02 );
    const auto currents = session.Snapshot().latest.values;
    BOOST_CHECK_GT( currents.at( 0 ), currents.at( 1 ) * 1.4 );
    // The rating warns; it never imposes a hidden current clamp.
    BOOST_CHECK_GT( currents[0], circuit.leds[0].ratedCurrent );
    BOOST_CHECK_LT( currents[0], .02 );
    BOOST_CHECK_EQUAL( LedBrightness( .005, .005 ), 1 );
    components[4].modelPins = { { "a", "1" }, { "k", "2" } };
    circuit = BuildCircuitSnapshot( components );
    session.Stop();
    session.Configure( circuit.netlist, circuit.config );
    session.AdvanceTo( .02 );
    BOOST_CHECK_LE( session.Snapshot().latest.values.at( 1 ), 0 );
}

BOOST_AUTO_TEST_CASE( LedAppearanceIsPerInstanceAndDoesNotChangeTheElectricalCircuit )
{
    std::vector<CIRCUIT_COMPONENT> parts={
        {"V1","Simulation_SPICE:VDC","5",{{"1","supply"},{"2","0"}}},
        {"R1","Device:R","470",{{"1","supply"},{"2","anode"}}},
        {"D1","Device:LED","LED",{{"1","0"},{"2","anode"}}},
        {"R2","Device:R","470",{{"1","supply"},{"2","anode2"}}},
        {"D2","Device:LED","LED",{{"1","0"},{"2","anode2"}}}};
    const auto original=BuildCircuitSnapshot(parts);
    parts[2].modelParameters={{"color_red","0"},{"color_green","255"},{"color_blue","40"},
        {"display_intensity","25"},{"circle_diameter","7"},{"halo_diameter","10"},{"display_opacity","60"}};
    const auto changed=BuildCircuitSnapshot(parts);BOOST_CHECK_EQUAL(original.netlist,changed.netlist);
    const auto& appearance=changed.leds[0].appearance;
    BOOST_CHECK_EQUAL(appearance.red,0);BOOST_CHECK_EQUAL(appearance.green,1);
    BOOST_CHECK_CLOSE(appearance.blue,40./255,1e-9);BOOST_CHECK_EQUAL(appearance.intensity,.25);
    BOOST_CHECK_EQUAL(appearance.diameterMm,7);BOOST_CHECK_EQUAL(appearance.haloDiameterMm,10);
    BOOST_CHECK_EQUAL(appearance.opacity,.6);BOOST_CHECK_EQUAL(changed.leds[1].appearance.red,1);
    BOOST_CHECK_EQUAL(changed.leds[1].appearance.diameterMm,3.4);
    auto display=LedDisplay(1,appearance);BOOST_CHECK_EQUAL(display.level,.25);BOOST_CHECK_EQUAL(display.red,0);
    BOOST_CHECK_GT(display.green,display.blue);BOOST_CHECK_GT(display.haloOpacity,0);
    display=LedDisplay(0,appearance);BOOST_CHECK_EQUAL(display.level,0);BOOST_CHECK_EQUAL(display.haloOpacity,0);
    auto invisible=appearance;invisible.opacity=0;display=LedDisplay(1,invisible);
    BOOST_CHECK_EQUAL(display.fillOpacity,0);BOOST_CHECK_EQUAL(display.strokeOpacity,0);BOOST_CHECK_EQUAL(display.haloOpacity,0);
    invisible=appearance;invisible.intensity=0;BOOST_CHECK_EQUAL(LedDisplay(1,invisible).level,0);
    MODEL_REPOSITORY repository;
    for(const auto& [id,value]:std::vector<std::pair<std::string,std::string>>{
        {"color_red","256"},{"color_green","-1"},{"display_intensity","101"},
        {"circle_diameter","-1"},{"halo_diameter","101"},{"display_opacity","101"}})
    {
        auto bad=parts[2];bad.modelParameters[id]=value;BOOST_CHECK_THROW(repository.Resolve(bad),std::runtime_error);
    }
}
BOOST_AUTO_TEST_CASE( LegacyLedModelsRetainDefaultAppearanceWithoutNewMetadata )
{
    const auto model=MODEL_REPOSITORY::LoadText(R"MODEL({
      "schema_version":1,"backend":"ngspice","id":"legacy_led","name":"Legacy LED",
      "pins":[{"id":"a","label":"Anode","role":"passive","default_pin":"1"},{"id":"k","label":"Cathode","role":"passive","default_pin":"2"}],
      "parameters":[{"id":"brightness","label":"Brightness current","default":"10m","min":0.000001,"max":1}],
      "spice":{"instance":["D${id} ${pin:a} ${pin:k} d${id}"],"definitions":[".model d${id} D"]},
      "indicator":{"type":"led","signal":"@d${id}[id]","brightness_parameter":"brightness"}
    })MODEL");
    BOOST_CHECK(!model.ledAppearance.Configurable());
    const auto appearance=ResolveLedAppearance(model.ledAppearance,{});
    BOOST_CHECK_EQUAL(appearance.diameterMm,3.4);BOOST_CHECK_EQUAL(appearance.haloDiameterMm,4.6);
    BOOST_CHECK_EQUAL(appearance.intensity,1);BOOST_CHECK_EQUAL(appearance.opacity,.8);
}
BOOST_AUTO_TEST_CASE( LedForwardVoltageIsCalibratedAtItsConfiguredReferenceCurrent )
{
    for( const auto& value : { "1.2", "2.194", "3.2", "3.6", "4", "6" } )
    {
        std::vector<CIRCUIT_COMPONENT> components = {
            { "V1", "Simulation_SPICE:VDC", value, { { "1", "a" }, { "2", "0" } } },
            { "D1", "Device:LED", "LED", { { "1", "0" }, { "2", "a" } } }
        };
        components[1].modelParameters = { { "forward_voltage", value }, { "reference_current", "20mA" } };
        auto circuit = BuildCircuitSnapshot( components );
        INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
        session.Configure( circuit.netlist, circuit.config );
        session.AdvanceTo( .02 );
        BOOST_TEST_CONTEXT( "Forward voltage " << value )
            BOOST_CHECK_CLOSE( session.Snapshot().latest.values.at( 0 ), .02, .1 );
    }
}

BOOST_FIXTURE_TEST_CASE( SavedProfilesCopyDefaultsIntoNewSymbolsWithoutChangingExistingInstances, MODEL_FILES )
{
    Write( "divider.casim", dividerModel );
    auto configured = Divider( directory )[1];
    configured.modelPins = { { "in", "10" }, { "out", "20" }, { "gnd", "30" } };
    configured.modelParameters = { { "ratio", "3" } };
    configured.measurements = { true, true, false, "in", "gnd" };
    const auto file = directory / "profiles.json";
    MODEL_PROFILES( file ).Save( configured );
    auto fresh = configured; fresh.modelFile.clear(); fresh.modelPins.clear(); fresh.modelParameters.clear();
    fresh.reference = "U99"; fresh.value = "Different value"; fresh.projectDirectory = "/tmp/other-project";
    BOOST_REQUIRE( MODEL_PROFILES( file ).Apply( fresh ) );
    BOOST_CHECK_EQUAL( fresh.modelFile, ( directory / "divider.casim" ).string() );
    BOOST_CHECK_EQUAL( fresh.modelParameters.at( "ratio" ), "3" );
    BOOST_CHECK_EQUAL( fresh.reference, "U99" ); BOOST_CHECK_EQUAL( fresh.value, "Different value" );
    BOOST_CHECK( fresh.measurements.current );
    configured.modelParameters["ratio"] = "2";
    MODEL_PROFILES( file ).Save( configured );
    BOOST_CHECK( !MODEL_PROFILES( file ).Apply( fresh ) );
    BOOST_CHECK_EQUAL( fresh.modelParameters.at( "ratio" ), "3" );
    fresh.modelFile.clear(); fresh.modelPins.clear(); fresh.modelParameters.clear(); fresh.libraryId = "Other:NeverCompiledIntoCode";
    BOOST_CHECK( !MODEL_PROFILES( file ).Apply( fresh ) );
    MODEL_PROFILES( file ).Remove( configured.libraryId );
    fresh.libraryId = configured.libraryId;
    BOOST_CHECK( !MODEL_PROFILES( file ).Apply( fresh ) );
}

BOOST_FIXTURE_TEST_CASE( SavedProfilesKeepValueExpressionsAndRejectCorruptStorage, MODEL_FILES )
{
    auto c = Divider( directory )[1]; c.modelFile = "builtin:capacitor";
    c.modelParameters = { { "capacitance", "$value" } };
    auto file = directory / "profiles.json";
    MODEL_PROFILES( file ).Save( c );
    auto fresh = c; fresh.modelFile.clear(); fresh.modelParameters.clear(); fresh.value = "100n";
    BOOST_REQUIRE( MODEL_PROFILES( file ).Apply( fresh ) );
    BOOST_CHECK_EQUAL( fresh.modelParameters.at( "capacitance" ), "$value" );
    Write( "profiles.json", "{\"schema_version\":99}" );
    BOOST_CHECK_THROW( MODEL_PROFILES( file ).Save( c ), std::exception );
    fresh.modelFile.clear(); fresh.modelParameters.clear();
    BOOST_CHECK_THROW( MODEL_PROFILES( file ).Apply( fresh ), std::exception );
    BOOST_CHECK( fresh.modelFile.empty() );
}

BOOST_FIXTURE_TEST_CASE( FileDefinedStateBlocksAreReusableAndRejectUnknownSignals, MODEL_FILES )
{
    CIRCUIT_COMPONENT u{ "U1", "74xx:74HC74", "74HC74", {} };
    auto original = MODEL_REPOSITORY().SelectModel( u );
    std::ifstream in( original.file ); std::string text( ( std::istreambuf_iterator<char>( in ) ), {} );
    auto replace = []( std::string& s, const std::string& from, const std::string& to )
    {
        std::size_t pos = 0;
        while( ( pos = s.find( from, pos ) ) != std::string::npos ) { s.replace( pos, from.size(), to ); pos += to.size(); }
    };
    for( const auto& p : original.pins ) u.pins[p.defaultPin] = "";
    u.pins["14"] = "supply"; u.pins["7"] = "0";
    u.pins["1"] = u.pins["4"] = u.pins["10"] = u.pins["13"] = "supply";
    u.pins["2"] = "set"; u.pins["3"] = "reset";
    replace( text, "\"type\": \"dff\"", "\"type\": \"sr_latch\", \"enable\": \"1\"" );
    replace( text, "\"data\":", "\"s\":" ); replace( text, "\"clock\":", "\"r\":" );
    u.modelFile = Write( "latches.casim", text ).string();
    auto c = BuildCircuitSnapshot( {
        { "VCC", "Simulation_SPICE:VDC", "5", { { "1", "supply" }, { "2", "0" } } },
        { "VS", "Simulation_SPICE:VDC", "5", { { "1", "set" }, { "2", "0" } } },
        { "VR", "Simulation_SPICE:VDC", "0", { { "1", "reset" }, { "2", "0" } } }, u } );
    c.config.signals = { "v(" + c.pinNodes[3].at( "5" ) + ")" };
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER ); session.Configure( c.netlist, c.config );
    session.AdvanceTo( 1e-6 ); BOOST_CHECK_GT( session.Snapshot().latest.values[0], 4.9 );
    session.SetSourceValue( "Vca2", 0 ); session.AdvanceTo( 2e-6 ); BOOST_CHECK_GT( session.Snapshot().latest.values[0], 4.9 );
    session.SetSourceValue( "Vca3", 5 ); session.AdvanceTo( 3e-6 ); BOOST_CHECK_LT( session.Snapshot().latest.values[0], .01 );
    replace( text, "\"sr_latch\"", "\"unimplemented_cpu\"" );
    BOOST_CHECK_THROW( MODEL_REPOSITORY::Load( Write( "bad.casim", text ) ), std::runtime_error );
    replace( text, "\"unimplemented_cpu\"", "\"sr_latch\"" );
    replace( text, "\"enable\": \"1\"", "\"enable\": \"undefined_net\"" );
    BOOST_CHECK_THROW( MODEL_REPOSITORY::Load( Write( "bad.casim", text ) ), std::runtime_error );
}
