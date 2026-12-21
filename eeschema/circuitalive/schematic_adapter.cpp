/* Copyright (C) 2026 CircuitAliveEDA contributors. SPDX-License-Identifier: GPL-3.0-or-later */
#include "schematic_adapter.h"
#include "probe_placement.h"
#include "model_profiles.h"
#include "display_geometry.h"
#include "legacy_spice_adapter.h"
#include <sim/sim_lib_mgr.h>
#include <nlohmann/json.hpp>
#include <project.h>
#include <base_units.h>
#include <sch_connection.h>
#include <sch_field.h>
#include <sch_line.h>
#include <sch_pin.h>
#include <sch_screen.h>
#include <sch_sheet_path.h>
#include <sch_symbol.h>
#include <sch_text.h>
#include <schematic.h>
#include <algorithm>
#include <numeric>
#include <limits>
#include <tuple>
#include <stdexcept>
#include <sstream>
#include <iomanip>
#include <regex>
#include <set>
#include <cctype>
#include <cmath>

namespace CIRCUITALIVE
{
static std::string SimulationNet( const SCH_PIN& pin, SCH_SHEET_PATH& sheet )
{
    const auto* connection = pin.Connection( &sheet );
    if( !connection || connection->IsUnconnected()
        || connection->LocalName().StartsWith( "unconnected-(" ) ) return {};
    if( IsSimulationGround( connection->LocalName().ToStdString() ) ) return "0";
    return connection->Name().ToStdString();
}

static CIRCUIT_PROBE ReadMeasurementProbe( SCH_SYMBOL* symbol, SCH_SHEET_PATH& sheet )
{
    CIRCUIT_PROBE probe;
    probe.kind = ParseProbeKind( symbol->GetField( "CA.Probe" )->GetText().ToStdString() );
    probe.name = symbol->GetField( FIELD_T::VALUE )->GetText().ToStdString();
    if( auto* f = symbol->GetField( "CA.ProbeSequence" ) )
    {
        unsigned long index = 1; f->GetText().ToULong( &index ); probe.sequence = std::max<unsigned long>( 1, index );
    }
    for( const auto* pin : symbol->GetPins( &sheet ) )
    {
        auto* connection = pin->Connection( &sheet );
        probe.pins[pin->GetShownNumber().ToStdString()] = SimulationNet( *pin, sheet );
        if( pin->GetShownNumber() == "1" && connection )
        {
            auto label = connection->LocalName();
            if( !label.StartsWith( "Net-(" ) && !label.StartsWith( "unconnected-(" ) ) probe.label = label.ToStdString();
        }
    }
    return probe;
}

std::vector<PROBE_ANNOTATION> CaptureProbeAnnotations( SCHEMATIC& schematic )
{
    struct ENTRY { CIRCUIT_PROBE probe; PROBE_ANNOTATION annotation; };
    std::vector<ENTRY> entries;
    const auto variant = schematic.GetCurrentVariant();
    for( auto& sheet : schematic.Hierarchy() )
    {
        if( sheet.GetExcludedFromSim( variant ) ) continue;
        for( auto* item : sheet.LastScreen()->Items().OfType( SCH_SYMBOL_T ) )
        {
            auto* symbol = static_cast<SCH_SYMBOL*>( item );
            const auto* field = symbol->GetField( "CA.Probe" );
            if( !field || symbol->ResolveExcludedFromSim( &sheet, variant ) ) continue;
            try
            {
                const auto kind = ParseProbeKind( field->GetText().ToStdString() );
                if( IsSourceProbe( kind ) ) continue;
                const auto offset = symbol->GetTransform().TransformCoordinate(
                        VECTOR2I( schIUScale.mmToIU( 2.54 ), schIUScale.mmToIU( -4 ) ) );
                entries.push_back( { ReadMeasurementProbe( symbol, sheet ),
                        { sheet.Path().AsString(), symbol->GetPosition() + offset, {} } } );
            }
            catch( const std::exception& ) {} // Leave malformed probes editable.
        }
    }
    std::stable_sort( entries.begin(), entries.end(), []( const auto& a, const auto& b )
            { return a.probe.sequence < b.probe.sequence; } );
    std::vector<CIRCUIT_PROBE> probes;
    for( const auto& entry : entries ) probes.push_back( entry.probe );
    const auto names = MeasurementProbeNames( probes );
    std::vector<PROBE_ANNOTATION> result;
    for( std::size_t i = 0; i < entries.size(); ++i )
    {
        entries[i].annotation.name = names[i];
        result.push_back( std::move( entries[i].annotation ) );
    }
    return result;
}


CIRCUIT_COMPONENT ReadSymbolModelSettings( SCH_SYMBOL& symbol, SCH_SHEET_PATH& sheet,
        const wxString& variant, const std::string& projectDirectory, bool forEditing )
{
    CIRCUIT_COMPONENT component;
    component.libraryId = symbol.GetLibId().Format().c_str();
    component.reference = symbol.GetRef( &sheet ).ToStdString();
    component.value = symbol.GetValue( true, &sheet, true, variant ).ToStdString();
    component.projectDirectory = projectDirectory;
    auto field = [&]( const wxString& name ) -> std::string
    {
        const SCH_FIELD* f = symbol.GetField( name );
        return f ? f->GetShownText( &sheet, false, 0, variant ).ToStdString() : std::string();
    };
    component.identity=(sheet.Path().AsString()+"/"+symbol.m_Uuid.AsString()).ToStdString();
    if(const auto links=field("CA.Links");!links.empty())
    {
        try
        {
            component.linkedComponents=nlohmann::json::parse(links).get<std::vector<std::string>>();
            if(component.linkedComponents.size()>64)throw std::runtime_error("Too many links");
            for(const auto& peer:component.linkedComponents)if(peer.size()>128)throw std::runtime_error("Invalid peer identity");
        }
        catch(const std::exception&){if(!forEditing)throw std::runtime_error(component.reference+": invalid CA.Links");}
    }
    component.deviceHint = field( "Sim.Device" );
    component.modelFile = field( "CA.Model" );
    auto map = [&]( const wxString& name ) -> std::map<std::string, std::string>
    {
        const auto value = field( name );
        if( value.empty() ) return {};
        try { return nlohmann::json::parse( value ).get<std::map<std::string, std::string>>(); }
        catch( const std::exception& )
        {
            // Allow opening the dialog to exclude a broken/unsupported instance.
            // Exclusion never rewrites its existing model fields.
            if( forEditing ) return {};
            throw std::runtime_error( component.reference + ": invalid " + name.ToStdString() );
        }
    };
    component.modelPins = map( "CA.Pins" );
    component.modelParameters = map( "CA.Parameters" );
    if(const auto resources=field("CA.Resources");!resources.empty())
    {
        try
        {
            const auto object=nlohmann::json::parse(resources);
            if(!object.is_object()||object.size()>16)throw std::runtime_error("Invalid resources");
            for(const auto& [id,value]:object.items())
                component.resources[id]={value.at("path"),value.value("format","auto"),value.value("address",std::uint64_t(0))};
        }
        catch(const std::exception&)
        {if(!forEditing)throw std::runtime_error(component.reference+": invalid CA.Resources");component.resources.clear();}
    }
    const auto measurements = field( "CA.Measurements" );
    if( !measurements.empty() )
    {
        try
        {
            auto j = nlohmann::json::parse( measurements );
            component.measurements.voltage = j.value( "voltage", false );
            component.measurements.current = j.value( "current", false );
            component.measurements.power = j.value( "power", false );
            component.measurements.positive = j.value( "positive", "" );
            component.measurements.negative = j.value( "negative", "" );
        }
        catch( const std::exception& )
        {
            if( !forEditing ) throw std::runtime_error( component.reference + ": invalid CA.Measurements" );
            component.measurements = {};
        }
    }
    for( const wxString name : { "Sim.Library", "Sim.Name", "Sim.Params", "Sim.Device", "Sim.Type", "Sim.Pins" } )
        if( auto value = field( name ); !value.empty() ) component.legacySpiceFields[name.ToStdString()] = value;
    component.explicitSpiceModel = !component.legacySpiceFields.empty();
    for( const SCH_PIN* pin : symbol.GetPins( &sheet ) )
    {
        component.pins[pin->GetShownNumber().ToStdString()] = "";
        component.pinNames[pin->GetShownNumber().ToStdString()] = pin->GetShownName().ToStdString();
    }
    if( symbol.IsMultiUnit() )
        for( const SCH_PIN* pin : symbol.GetAllLibPins() )
        {
            component.pins.try_emplace( pin->GetShownNumber().ToStdString(), "" );
            component.pinNames.try_emplace( pin->GetShownNumber().ToStdString(), pin->GetShownName().ToStdString() );
        }
    return component;
}

void WriteSymbolModelSettings( SCH_SYMBOL& symbol, const CIRCUIT_COMPONENT& settings )
{
    auto resources=nlohmann::json::object();
    for(const auto& [id,value]:settings.resources)if(!value.path.empty())
        resources[id]={{"path",value.path},{"format",value.format},{"address",value.address}};
    const std::map<wxString, std::string> fields = {
        { "CA.Links", settings.linkedComponents.empty()?"":nlohmann::json(settings.linkedComponents).dump() },
        { "CA.Resources", resources.empty()?"":resources.dump() },
        { "CA.Model", settings.modelFile },
        { "CA.Pins", settings.modelPins.empty() ? "" : nlohmann::json( settings.modelPins ).dump() },
        { "CA.Parameters", settings.modelParameters.empty() ? "" : nlohmann::json( settings.modelParameters ).dump() },
        { "CA.Measurements", !settings.measurements.Any()&&settings.measurements.positive.empty()&&settings.measurements.negative.empty() ? "" : nlohmann::json{
            { "voltage", settings.measurements.voltage }, { "current", settings.measurements.current },
            { "power", settings.measurements.power }, { "positive", settings.measurements.positive },
            { "negative", settings.measurements.negative } }.dump() }
    };
    for( const auto& [name, value] : fields )
    {
        if( value.empty() ) { symbol.RemoveField( name ); continue; }
        auto* field = symbol.GetField( name );
        if( !field ) field = symbol.AddField( SCH_FIELD( &symbol, FIELD_T::USER, name ) );
        field->SetText( wxString::FromUTF8( value ) );
        field->SetVisible( false );
    }
}

void ApplySavedSymbolModelSettings( SCH_SYMBOL& symbol, SCH_SHEET_PATH& sheet,
        const wxString& variant, const std::string& projectDirectory )
{
    if( symbol.IsPower() || symbol.GetField( "CA.Probe" ) ) return;
    auto component = ReadSymbolModelSettings( symbol, sheet, variant, projectDirectory );
    MODEL_PROFILES profiles;
    if(profiles.Apply(component))
    {
        WriteSymbolModelSettings(symbol,component);
        if(profiles.BoundModel(component.libraryId))symbol.SetExcludedFromSim(profiles.DefaultExcluded(component.libraryId),&sheet,variant);
    }
}

void WriteSymbolDisplayPosition( SCH_SYMBOL& symbol, const CONTROL_VISUAL& visual )
{
    if( !std::isfinite( visual.x ) || !std::isfinite( visual.y ) )
        throw std::runtime_error( "Invalid display position" );
    auto* field = symbol.GetField( "CA.DisplayPosition" );
    if( !field ) field = symbol.AddField( SCH_FIELD( &symbol, FIELD_T::USER, "CA.DisplayPosition" ) );
    field->SetText( wxString::FromUTF8( nlohmann::json{
            { "x", visual.x }, { "y", visual.y } }.dump() ) );
    field->SetVisible( false );
}

void ApplySymbolDisplayPosition( const SCH_SYMBOL& symbol, const BOX2I& body, CONTROL_VISUAL& visual )
{
    const auto* field = symbol.GetField( "CA.DisplayPosition" );
    if( !field ) return;
    try
    {
        const auto saved = nlohmann::json::parse( field->GetText().ToStdString() );
        auto positioned = MoveDisplayVisual( body, visual, { 0, 0 } );
        positioned.x = saved.at( "x" ).get<double>();
        positioned.y = saved.at( "y" ).get<double>();
        // Check the final IU coordinates before the renderer converts to int.
        const double x = body.GetX() + positioned.x * std::max<double>( body.GetWidth(), schIUScale.mmToIU( 1 ) );
        const double y = body.GetY() + positioned.y * std::max<double>( body.GetHeight(), schIUScale.mmToIU( 1 ) );
        const double limit = std::numeric_limits<int>::max() / 2.;
        if( std::isfinite( x ) && std::isfinite( y ) && std::abs( x ) < limit && std::abs( y ) < limit )
            visual = positioned;
    }
    catch( const std::exception& ) {} // A damaged visual position must not prevent electrical simulation.
}

SCHEMATIC_SNAPSHOT CaptureSchematic( SCHEMATIC& aSchematic, bool aPinIndicators,
                                     const SIMULATION_PREFERENCES& aPreferences )
{
    SCHEMATIC_SNAPSHOT result;
    std::vector<CIRCUIT_COMPONENT> components;
    std::vector<CIRCUIT_COMPONENT> pinObservers;
    std::vector<SCHEMATIC_SNAPSHOT::PIN_LOCATION> observerLocations;
    std::vector<CIRCUIT_PROBE> probes;
    std::vector<POWER_SYMBOL> powerSymbols;
    std::map<std::string, std::size_t> packages;
    std::map<std::pair<wxString, wxString>, SCH_SYMBOL*> graphicalSymbols;
    const wxString variant = aSchematic.GetCurrentVariant();
    MODEL_REPOSITORY repository;
    SIM_LIB_MGR legacyModels(&aSchematic.Project());
    legacyModels.SetFilesStack({aSchematic.GetEmbeddedFiles()});
    // PathAsString omits the first sheet UUID and is "/" for every top-level page.
    // Use the complete instance path for overlays and hit testing across pages.
    for( SCH_SHEET_PATH& sheet : aSchematic.Hierarchy() )
    {
        // Text, text boxes and titles are annotations. Interactive decks come
        // exclusively from model files; legacy SPICE text stays with the native simulator.
        for( SCH_ITEM* item : sheet.LastScreen()->Items().OfType( SCH_SYMBOL_T ) )
        {
            auto* symbol = static_cast<SCH_SYMBOL*>( item );
            if( symbol->GetFullPinCount() == 0 )
                continue;
            if( sheet.GetExcludedFromSim( variant ) || symbol->ResolveExcludedFromSim( &sheet, variant ) )
            {
                if( aPinIndicators )
                {
                    // Do not read model fields: excluded instances may deliberately have
                    // unsupported models, invalid parameters or no simulation model at all.
                    CIRCUIT_COMPONENT observer;
                    observer.reference = symbol->GetRef( &sheet ).ToStdString();
                    for( const SCH_PIN* pin : symbol->GetPins( &sheet ) )
                    {
                        const auto number = pin->GetShownNumber().ToStdString();
                        observer.pins[number] = SimulationNet( *pin, sheet );
                        observerLocations.push_back( { pinObservers.size(), number,
                                                       sheet.Path().AsString(), pin->GetPosition() } );
                    }
                    pinObservers.push_back( std::move( observer ) );
                }
                continue;
            }
            std::string lib = symbol->GetLibId().Format().c_str();
            auto* probeField = symbol->GetField( "CA.Probe" );
            if( probeField )
            {
                const auto kind = ParseProbeKind( probeField->GetText().ToStdString() );
                if( IsSourceProbe( kind ) )
                {
                    std::string net;
                    for( const auto* pin : symbol->GetPins( &sheet ) )
                        if( pin->GetShownNumber() == "1" ) net = SimulationNet( *pin, sheet );
                    auto component = SourceProbeComponent( kind, ReadSourceProbeSettings( *symbol ),
                            symbol->GetRef( &sheet ).ToStdString(), net );
                    component.value = symbol->GetField( FIELD_T::VALUE )->GetText().ToStdString();
                    components.push_back( std::move( component ) );
                    result.locations.push_back( { sheet.Path().AsString(), symbol->m_Uuid.AsString(),
                        symbol->GetRef( &sheet ), symbol->GetBodyBoundingBox(), symbol->GetPosition(),
                        symbol->GetTransform().TransformCoordinate( VECTOR2I(1,0) ),
                        symbol->GetTransform().TransformCoordinate( VECTOR2I(0,1) ) } );
                    continue;
                }
                auto probe = ReadMeasurementProbe( symbol, sheet );
                const auto at = std::upper_bound( probes.begin(), probes.end(), probe.sequence,
                    []( std::size_t sequence, const CIRCUIT_PROBE& p ) { return sequence < p.sequence; } ) - probes.begin();
                probes.insert( probes.begin() + at, std::move( probe ) );
                result.probes.insert( result.probes.begin() + at, { sheet.Path().AsString(), symbol->m_Uuid.AsString(),
                    symbol->GetRef( &sheet ), symbol->GetBodyBoundingBox(), symbol->GetPosition(),
                    symbol->GetTransform().TransformCoordinate(VECTOR2I(1,0)),symbol->GetTransform().TransformCoordinate(VECTOR2I(0,1)) } );
                continue;
            }
            if( symbol->IsPower() || lib.starts_with( "power:" ) )
            {
                for( const auto* pin : symbol->GetPins( &sheet ) )
                    powerSymbols.push_back( { symbol->GetRef( &sheet ).ToStdString(),
                        symbol->GetValue( true, &sheet, true, variant ).ToStdString(), SimulationNet( *pin, sheet ) } );
                continue;
            }

            CIRCUIT_COMPONENT component = ReadSymbolModelSettings( *symbol, sheet, variant,
                    aSchematic.Project().GetProjectPath().ToStdString() );
            graphicalSymbols[{ sheet.Path().AsString(), symbol->m_Uuid.AsString() }] = symbol;

            for( const SCH_PIN* pin : symbol->GetPins( &sheet ) )
            {
                component.pins[pin->GetShownNumber().ToStdString()] = SimulationNet( *pin, sheet );
            }
            if(component.modelFile.empty()&&!MODEL_PROFILES().BoundModel(component.libraryId))
            {
                bool import=component.legacySpiceFields.contains("Sim.Library");
                if(!import)try{repository.Resolve(component);}catch(const std::exception&){
                    import=component.explicitSpiceModel||(component.pins.size()==2&&!component.reference.empty()
                        &&std::string("RCLVI").find(component.reference[0])!=std::string::npos);}
                if(import)ImportLegacySpiceModel(component,*symbol,sheet,aSchematic,legacyModels);
            }
            std::size_t index = components.size();
            auto existing = packages.find( component.reference );
            if( symbol->IsMultiUnit() && existing != packages.end() )
            {
                index = existing->second;
                auto& package = components[index];
                if( package.libraryId != component.libraryId || package.modelFile != component.modelFile
                    || package.modelPins != component.modelPins || package.modelParameters != component.modelParameters
                    || package.resources != component.resources )
                    throw std::runtime_error( component.reference + ": units must share one simulation model and parameters" );
                for( const SCH_PIN* pin : symbol->GetPins( &sheet ) )
                {
                    const auto number = pin->GetShownNumber().ToStdString();
                    if( !package.pins[number].empty() && package.pins[number] != component.pins[number] )
                        throw std::runtime_error( component.reference + ": repeated pin connected to different nets" );
                    package.pins[number] = component.pins[number];
                }
                if( component.measurements.Any() ) package.measurements = component.measurements;
            }
            else
            {
                if( symbol->IsMultiUnit() ) packages[component.reference] = index;
                components.push_back( std::move( component ) );
                result.locations.push_back( { sheet.Path().AsString(), symbol->m_Uuid.AsString(),
                                              symbol->GetRef( &sheet ), symbol->GetBodyBoundingBox(), symbol->GetPosition(),
                    symbol->GetTransform().TransformCoordinate(VECTOR2I(1,0)),symbol->GetTransform().TransformCoordinate(VECTOR2I(0,1)) } );
                // Some LEDs (CQY99/LD271) have an off-center library anchor.
                // Their two terminals locate the junction; light-emission arrows
                // must not shift its center. Pin positions already include rotation/mirroring.
                const auto pins = symbol->GetPins( &sheet );
                if( pins.size() == 2 )
                    result.locations.back().lightPosition = ( pins[0]->GetPinRoot() + pins[1]->GetPinRoot() ) / 2;
            }
            if( aPinIndicators ) for( const SCH_PIN* pin : symbol->GetPins( &sheet ) )
                result.pins.push_back( { index, pin->GetShownNumber().ToStdString(), sheet.Path().AsString(), pin->GetPosition() } );
        }
    }
    // Spatial-index iteration changes after editing or switching pages. Keep
    // the solver's device/node ordering independent of that graphical order.
    std::vector<std::size_t> order( components.size() ), indices( components.size() );
    std::iota( order.begin(), order.end(), 0 );
    std::stable_sort( order.begin(), order.end(), [&]( auto a, auto b )
                     { return components[a].reference < components[b].reference; } );
    auto unsortedComponents = std::move( components );
    auto unsortedLocations = std::move( result.locations );
    components.clear(); result.locations.clear();
    for( const auto old : order )
    {
        indices[old] = components.size();
        components.push_back( std::move( unsortedComponents[old] ) );
        result.locations.push_back( std::move( unsortedLocations[old] ) );
    }
    for( auto& location : result.pins ) location.component = indices[location.component];
    std::stable_sort( powerSymbols.begin(), powerSymbols.end(), []( const auto& a, const auto& b )
                     { return std::tie( a.net, a.reference ) < std::tie( b.net, b.reference ); } );
    result.circuit = BuildCircuitSnapshot( components, probes, aPinIndicators, powerSymbols,
                                          aPreferences, pinObservers );
    // Stock SPICE circuits assume a DC operating point before transients.
    const bool legacySpice=std::any_of(components.begin(),components.end(),[](const auto& c){return !c.importedSpiceModel.empty();});
    // A migrated .casim keeps the original analysis settings in the schematic.
    // Honor only the existing numeric allowlist, even after its last local
    // library is removed from the interactive deck.
    const bool legacyAnalysis=legacySpice;
    {
        if(legacyAnalysis){result.circuit.config.useInitialConditions=false;result.circuit.config.spiceCompatibility="ltpsa";}
        std::map<std::string,std::string> numericalOptions;
        std::map<std::string,std::string> coupledInductors;
        std::set<std::pair<std::string,std::string>> coupledPairs;
        std::vector<std::string> couplings;
        const std::regex mutualStatement(R"(^\s*[kK][A-Za-z0-9_]+\s+([lL][A-Za-z0-9_]+)\s+([lL][A-Za-z0-9_]+)\s+([-+0-9.eE]+)\s*$)");
        const auto lower=[](std::string value){for(auto& c:value)c=std::tolower(static_cast<unsigned char>(c));return value;};
        const auto inductor=[&](const std::string& reference){
            const auto key=lower(reference);if(coupledInductors.contains(key))return coupledInductors.at(key);
            for(std::size_t i=0;i<components.size();++i)if(lower(components[i].reference)==key){
                const auto resolved=repository.Resolve(components[i]);
                if(resolved.model.instance.size()!=1)break;
                std::istringstream instance(ExpandModelTemplate(resolved.model.instance.front(),resolved,result.circuit.pinNodes.at(i),i));
                std::string name;instance>>name;
                if(name.empty()||std::tolower(static_cast<unsigned char>(name[0]))!='l')break;
                coupledInductors[key]=name;return name;
            }
            throw std::runtime_error("Mutual inductance references an unavailable inductor: "+reference);
        };
        // Legacy SPICE demos document their transient scale in plain text.
        // Read numeric timing hints only; never forward analysis/control text.
        for(SCH_SHEET_PATH& sheet:aSchematic.Hierarchy())
        {
            if(sheet.GetExcludedFromSim(variant))continue;
            for(SCH_ITEM* item:sheet.LastScreen()->Items().OfType(SCH_TEXT_T))
            {
                auto* text=static_cast<SCH_TEXT*>(item);if(text->GetExcludedFromSim(&sheet,variant))continue;
                std::istringstream lines(text->GetText().ToStdString());std::string line;
                bool control=false;
                while(std::getline(lines,line))
                {
                    std::istringstream words(line);std::string directive,step,stop,extra;
                    words>>directive;
                    if(lower(directive)==".control"){control=true;continue;}
                    if(lower(directive)==".endc"){control=false;continue;}
                    if(control)continue;
                    // Import only the numeric two-winding K statement, with
                    // references rebound to the selected inductor instances.
                    // Annotation text never becomes a simulator command.
                    std::smatch mutual;
                    if(line.size()<1024&&std::regex_match(line,mutual,mutualStatement)){
                        const double coefficient=ParseComponentValue(mutual[3].str());
                        const auto a=inductor(mutual[1].str()),b=inductor(mutual[2].str());
                        if(!std::isfinite(coefficient)||std::abs(coefficient)>1||a==b||couplings.size()>=256
                            ||!coupledPairs.insert(std::minmax(a,b)).second)
                            throw std::runtime_error("Invalid or duplicate mutual inductance: "+line);
                        std::ostringstream value;value.imbue(std::locale::classic());value<<std::setprecision(17)<<coefficient;
                        couplings.push_back("Kca_imported_"+std::to_string(couplings.size())+" "+a+" "+b+" "+value.str()+"\n");
                        continue;
                    }
                    if((directive==".option"||directive==".options")&&line.size()<1024)
                    {
                        const std::regex option(R"(\b([a-z]+)\s*=\s*([^\s]+))");
                        const std::map<std::string,std::pair<double,double>> limits={
                            {"abstol",{1e-15,1e-3}},{"chgtol",{1e-20,1e-6}},{"reltol",{1e-9,.05}}};
                        for(auto it=std::sregex_iterator(line.begin(),line.end(),option);it!=std::sregex_iterator();++it)
                        {
                            const auto key=(*it)[1].str(),value=(*it)[2].str();
                            if(key=="method"&&(value=="gear"||value=="trap"))numericalOptions[key]=value;
                            else if(limits.contains(key))try
                            {
                                const auto number=ParseComponentValue(value);const auto [lo,hi]=limits.at(key);
                                if(number<lo||number>hi)continue;
                                std::ostringstream scalar;scalar.imbue(std::locale::classic());scalar<<std::setprecision(17)<<number;
                                numericalOptions[key]=scalar.str();
                            }catch(const std::exception&){}
                        }
                        continue;
                    }
                    words>>step>>stop;if(directive!=".tran"&&directive!=".TRAN")continue;
                    std::vector<std::string> arguments;while(words>>extra)arguments.push_back(extra);
                    if(arguments.size()>3)continue;
                    try
                    {
                        double maximum=ParseComponentValue(step),duration=ParseComponentValue(stop);
                        const bool uic=!arguments.empty()&&(arguments.back()=="uic"||arguments.back()=="UIC");
                        if(uic)arguments.pop_back();
                        if(arguments.size()>2)continue;
                        if(!arguments.empty())ParseComponentValue(arguments[0]);
                        if(arguments.size()==2)maximum=ParseComponentValue(arguments[1]);
                        if(maximum<1e-12||duration<maximum||duration>1e6)continue;
                        auto& config=result.circuit.config;
                        config.useInitialConditions=uic;
                        config.step=config.maxStep=std::min(config.maxStep,maximum);
                        config.horizon=std::min({config.horizon,duration,config.maxStep*9e7});
                    }
                    catch(const std::exception&){} // Prose remains an annotation.
                }
            }
        }
        if(!numericalOptions.empty())
        {
            std::string options=".options";for(const auto& [name,value]:numericalOptions)options+=" "+name+"="+value;
            result.circuit.netlist.insert(result.circuit.netlist.rfind(".end\n"),options+'\n');
        }
        for(const auto& coupling:couplings)
            result.circuit.netlist.insert(result.circuit.netlist.rfind(".end\n"),coupling);
    }
    for( auto& display : result.circuit.displays )
    {
        const auto& location = result.locations.at( display.component );
        const auto symbol = graphicalSymbols.find( { location.sheet, location.uuid } );
        if( symbol != graphicalSymbols.end() )
            ApplySymbolDisplayPosition( *symbol->second, location.body, display.appearance.visual );
    }
    const std::size_t observerStart = result.circuit.pinNodes.size() - pinObservers.size();
    for( auto& location : observerLocations )
    {
        location.component += observerStart;
        result.pins.push_back( std::move( location ) );
    }
    // Bind each graphical pin once, rather than searching all electrical pins
    // again on every display frame. Multi-unit/stacked pins can share one index.
    std::map<std::pair<std::size_t, std::string>, std::size_t> logicIndices;
    for( std::size_t i = 0; i < result.circuit.logicPins.size(); ++i )
    {
        const auto& pin = result.circuit.logicPins[i];
        logicIndices.emplace( std::make_pair( pin.component, pin.pin ), i );
    }
    for( auto& location : result.pins )
        if( const auto it = logicIndices.find( { location.component, location.pin } ); it != logicIndices.end() )
            location.logicIndex = it->second;
    std::map<std::string, std::string> netNodes;
    for( std::size_t i = 0; i < components.size(); ++i )
        for( const auto& [pin, net] : components[i].pins )
            if( !net.empty() ) netNodes[net] = result.circuit.pinNodes[i].at( pin );
    for( std::size_t i = 0; i < probes.size(); ++i )
        for( const auto& [pin, net] : probes[i].pins )
            if( !net.empty() ) netNodes[net] = result.circuit.pinNodes[components.size()+i].at( pin );
    for( SCH_SHEET_PATH& sheet : aSchematic.Hierarchy() )
    {
        if( sheet.GetExcludedFromSim( variant ) ) continue;
        for( SCH_ITEM* item : sheet.LastScreen()->Items().OfType( SCH_LINE_T ) )
        {
            const auto* wire = static_cast<SCH_LINE*>( item );
            if( !wire->IsWire() ) continue;
            const auto* connection = wire->Connection( &sheet );
            if( !connection || connection->IsUnconnected() ) continue;
            const auto net = IsSimulationGround( connection->LocalName().ToStdString() )
                    ? "0" : connection->Name().ToStdString();
            if( const auto it = netNodes.find( net ); it != netNodes.end() )
                result.wires.push_back( { it->second, sheet.Path().AsString(), wire->GetStartPoint(), wire->GetEndPoint() } );
        }
    }
    return result;
}
}
