/* Copyright (C) 2026 CircuitAliveEDA contributors. SPDX-License-Identifier: GPL-3.0-or-later */
#include "simulation_model.h"
#include <sim/esp_firmware.h>
#include <sim/arduino_firmware.h>
#include <sim/arduino_board.h>
#include "circuit_snapshot.h"
#include "behavioral_model.h"
#include "control_visual_json.h"
#include "segment_json.h"
#include "symbol_variant.h"
#include "model_profiles.h"
#include "model_pin_mapping.h"
#include "model_design.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <sim/platform_runtime.h>

namespace CIRCUITALIVE
{
using JSON = nlohmann::json;
namespace fs = std::filesystem;

static bool Identifier( const std::string& text )
{
    return !text.empty() && text.size() <= 80 && std::all_of( text.begin(), text.end(),
        []( unsigned char c ) { return ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' )
                || ( c >= '0' && c <= '9' ) || c == '_'; } );
}

static std::string FoldName( std::string value )
{
    const auto first = value.find_first_not_of( " \t\r\n" );
    if( first == std::string::npos ) return {};
    value = value.substr( first, value.find_last_not_of( " \t\r\n" ) - first + 1 );
    for( auto& c : value ) if( static_cast<unsigned char>( c ) < 128 )
        c = std::toupper( static_cast<unsigned char>( c ) );
    return value;
}

static bool HasPartName( const SIMULATION_MODEL& model, const std::string& name )
{
    const auto folded = FoldName( name );
    return !folded.empty() && std::any_of( model.partNames.begin(), model.partNames.end(),
            [&]( const auto& alias ) { return FoldName( alias ) == folded; } );
}

static SIMULATION_MODEL BindNamedPins( SIMULATION_MODEL model, const CIRCUIT_COMPONENT& component )
{
    std::set<std::string> used;
    for( auto& port : model.pins )
    {
        std::string physical;
        const auto& aliases = model.pinNames.at( port.id );
        for( const auto& [number, name] : component.pinNames )
            if( component.pins.contains( number ) && std::any_of( aliases.begin(), aliases.end(),
                    [&]( const auto& alias ) { return FoldName( alias ) == FoldName( name ); } ) )
            {
                if( !physical.empty() ) throw std::runtime_error( "Ambiguous physical pin for model port " + port.id );
                physical = number;
            }
        if( physical.empty() || !used.insert( physical ).second )
            throw std::runtime_error( "Cannot associate " + model.name + ": check electrical pin names for " + port.id );
        port.defaultPin = physical;
    }
    if( used.size() != component.pins.size() )
        throw std::runtime_error( "Cannot associate " + model.name + ": physical pin count differs" );
    return model;
}

// Read literal key=value fields only. Expressions remain the responsibility of
// a behavioral model; they must never silently turn into different waveforms.
static std::map<std::string, std::string> LegacyParameters( const std::string& text )
{
    if( text.size() > 16384 ) throw std::runtime_error( "Oversized Sim.Params" );
    std::map<std::string, std::string> result;
    std::size_t at = 0;
    auto spaces = [&]() { while( at < text.size() && std::isspace( static_cast<unsigned char>( text[at] ) ) ) ++at; };
    while( at < text.size() )
    {
        spaces(); if( at == text.size() ) break;
        auto start = at;
        while( at < text.size() && ( std::isalnum( static_cast<unsigned char>( text[at] ) ) || text[at] == '_' ) ) ++at;
        const auto key = FoldName( text.substr( start, at - start ) ); spaces();
        if( key.empty() || at == text.size() || text[at++] != '=' ) throw std::runtime_error( "Invalid Sim.Params assignment" );
        spaces(); if( at == text.size() ) throw std::runtime_error( "Missing Sim.Params value" );
        std::string value;
        if( text[at] == '\'' || text[at] == '"' )
        {
            const auto quote = text[at++]; start = at;
            while( at < text.size() && text[at] != quote ) ++at;
            if( at == text.size() ) throw std::runtime_error( "Unclosed Sim.Params value" );
            value = text.substr( start, at++ - start );
        }
        else
        {
            start = at;
            while( at < text.size() && !std::isspace( static_cast<unsigned char>( text[at] ) ) ) ++at;
            value = text.substr( start, at - start );
        }
        if( !result.emplace( key, value ).second || result.size() > 128 )
            throw std::runtime_error( "Repeated or excessive Sim.Params assignments" );
    }
    return result;
}

MODEL_REPOSITORY::MODEL_REPOSITORY( std::vector<fs::path> aDirectories ) :
        m_directories( std::move( aDirectories ) ) {}

std::vector<fs::path> MODEL_REPOSITORY::DefaultDirectories( const std::string& aProjectDirectory )
{
    std::vector<fs::path> paths;
    if( !aProjectDirectory.empty() ) paths.push_back( fs::u8path( aProjectDirectory ) / "models" );
    if( const char* directory = std::getenv( "CIRCUITALIVE_MODEL_DIR" ); directory && *directory )
        paths.emplace_back( directory );
    std::error_code error;
    auto executable = ExecutablePath();
    if( !error ) paths.push_back( executable.parent_path().parent_path() / "share/circuitalive/models" );
    paths.emplace_back( CIRCUITALIVE_BUNDLED_MODEL_DIR );
    std::vector<fs::path> unique;
    for( const auto& path : paths )
        if( std::find( unique.begin(), unique.end(), path ) == unique.end() ) unique.push_back( path );
    return unique;
}

SIMULATION_MODEL MODEL_REPOSITORY::Load( const fs::path& aFile )
{
    std::error_code error;
    const auto size = fs::file_size( aFile, error );
    if( error || size > 512 * 1024 ) throw std::runtime_error( aFile.string() + ": Missing or oversized model file" );
    std::ifstream stream( aFile );
    return LoadText( std::string( std::istreambuf_iterator<char>( stream ), {} ), aFile );
}

SIMULATION_MODEL MODEL_REPOSITORY::LoadText( const std::string& text, const fs::path& aFile )
{
    try
    {
        if( text.size() > 512 * 1024 ) throw std::runtime_error( "Oversized model file" );
        const auto j = JSON::parse( text );
        if(j.contains("alias_of"))
        {
            const fs::path target=j.at("alias_of").get<std::string>();
            if(target.has_parent_path()||target.extension()!=".casim"||!Identifier(target.stem().string()))
                throw std::runtime_error("Model aliases must name a sibling .casim file");
            if(fs::canonical(aFile.parent_path()/target).parent_path()!=fs::canonical(aFile.parent_path()))
                throw std::runtime_error("Model aliases cannot escape their directory through a symlink");
            if(fs::file_size(aFile.parent_path()/target)>512*1024)
                throw std::runtime_error("Oversized model alias target");
            std::ifstream input(aFile.parent_path()/target);
            const std::string body(std::istreambuf_iterator<char>(input),{});
            if(body.size()>512*1024||JSON::parse(body).contains("alias_of"))throw std::runtime_error("Nested model aliases are not supported");
            auto model=LoadText(body,aFile.parent_path()/target);
            const auto variant=j.value("symbol_variant",std::string());
            if(!variant.empty()&&!model.symbolVariants.contains(variant))
                throw std::runtime_error("Unknown model alias profile: "+variant);
            model=model.ForSymbol(variant);model.selectionFile=fs::absolute(aFile).lexically_normal();
            return model;
        }
        const bool runtime = j.contains( "runtime" );
        if( ( !runtime && ( j.at( "schema_version" ) != 1 || j.at( "backend" ) != "ngspice" ) )
            || ( runtime && ( j.at( "schema_version" ) != 2 || j.at( "backend" ) != "ngspice+runtime" ) ) )
            throw std::runtime_error( "Unsupported model version/backend; programmable models require schema 2 and ngspice+runtime" );
        SIMULATION_MODEL m;
        m.file = fs::absolute( aFile ).lexically_normal();
        m.id = j.at( "id" );
        m.name = j.at( "name" );
        m.aliases=j.value("aliases",std::vector<std::string>{});
        if(m.aliases.size()>128)throw std::runtime_error("Too many model aliases");
        for(const auto& alias:m.aliases)if(!Identifier(alias))throw std::runtime_error("Invalid model alias");
        m.description = j.value( "description", "" );
        m.simulationOnly = j.value("simulation_only",false);
        m.defaultFootprint = j.value("default_footprint","");
        if( !Identifier( m.id ) || m.name.empty() ) throw std::runtime_error( "Invalid model identity" );
        std::set<std::string> ports, physical;
        for( const auto& p : j.at( "pins" ) )
        {
            MODEL_PIN pin{ p.at( "id" ), p.at( "label" ), p.value( "role", "passive" ),
                           p.value( "default_pin", "" ) };
            if( !Identifier( pin.id ) || !ports.insert( pin.id ).second )
                throw std::runtime_error( "Invalid or repeated model port" );
            if( !pin.defaultPin.empty() && !physical.insert( pin.defaultPin ).second )
                throw std::runtime_error( "Repeated default physical pin" );
            const std::set<std::string> roles{ "passive", "input", "output", "bidirectional", "power", "reference" };
            if( !roles.contains( pin.role ) ) throw std::runtime_error( "Unknown pin role: " + pin.role );
            m.pins.push_back( std::move( pin ) );
        }
        if( m.pins.empty() || m.pins.size() > 512 ) throw std::runtime_error( "Invalid model pin count" );
        if(j.contains("port_aliases"))
        {
            if(!j.at("port_aliases").is_object()||j.at("port_aliases").size()>512)
                throw std::runtime_error("Invalid model port aliases");
            for(const auto& [old,port]:j.at("port_aliases").items())
                if(!Identifier(old)||ports.contains(old)||!port.is_string()||!ports.contains(port.get<std::string>()))
                    throw std::runtime_error("Invalid model port alias");
            m.portAliases=j.at("port_aliases").get<std::map<std::string,std::string>>();
        }
        std::set<std::string> parameters;
        for( const auto& p : j.value( "parameters", JSON::array() ) )
        {
            MODEL_PARAMETER param{ p.at( "id" ), p.at( "label" ), p.value( "unit", "" ),
                p.at( "default" ), p.value( "min", -std::numeric_limits<double>::max() ),
                p.value( "max", std::numeric_limits<double>::max() ) };
            param.advanced=p.value("advanced",false);
            param.type=p.value("type","number");param.choices=p.value("choices",std::vector<std::string>{});
            if((param.type!="number"&&param.type!="text"&&param.type!="choice")||param.choices.size()>64
               ||param.defaultValue.size()>1024||(param.type=="choice"&&(param.choices.empty()
               ||std::find(param.choices.begin(),param.choices.end(),param.defaultValue)==param.choices.end())))
                throw std::runtime_error("Invalid parameter type or choices");
            if( !Identifier( param.id ) || !parameters.insert( param.id ).second
                || !std::isfinite( param.minimum ) || !std::isfinite( param.maximum )
                || param.minimum > param.maximum ) throw std::runtime_error( "Invalid parameter definition" );
            m.parameters.push_back( std::move( param ) );
        }
        const auto matches = j.value( "matches", JSON::object() );
        m.libraryIds = matches.value( "library_ids", std::vector<std::string>{} );
        m.automaticAssociation = matches.value("automatic",true);
        m.excludedLibraryIds = matches.value( "excluded_library_ids", std::vector<std::string>{} );
        const auto variants=j.value("symbol_variants",JSON::object());
        if(!variants.is_object()||variants.size()>512)throw std::runtime_error("Invalid symbol variants");
        for(auto it=variants.begin();it!=variants.end();++it)
        {
            if(it.key().empty()||it.key().size()>512||!it.value().is_object())throw std::runtime_error("Invalid symbol variant");
            m.symbolVariants[it.key()]=it.value().dump();
        }
        m.symbolNames = matches.value( "symbol_names", std::vector<std::string>{} );
        m.deviceHints = matches.value( "device_hints", std::vector<std::string>{} );
        m.partNames = matches.value( "part_names", std::vector<std::string>{} );
        m.pinNames = matches.value( "pin_names", std::map<std::string, std::vector<std::string>>{} );
        if( !m.partNames.empty() )
        {
            if( m.partNames.size() > 512 || m.pinNames.size() != ports.size() )
                throw std::runtime_error( "Part aliases require names for every model port" );
            for( const auto& name : m.partNames )
                if( FoldName( name ).empty() || name.size() > 128 ) throw std::runtime_error( "Invalid part alias" );
            for( const auto& [port, names] : m.pinNames )
            {
                if( !ports.contains( port ) || names.empty() || names.size() > 16 ) throw std::runtime_error( "Invalid pin-name mapping" );
                for( const auto& name : names ) if( FoldName( name ).empty() ) throw std::runtime_error( "Empty pin-name alias" );
            }
        }
        if( j.contains( "legacy_parameters" ) )
        {
            const auto& legacy = j.at( "legacy_parameters" );
            m.legacyParameterMap = legacy.at( "map" ).get<std::map<std::string, std::string>>();
            m.legacyParameterDefaults = legacy.value( "defaults", std::map<std::string, std::string>{} );
            m.legacyIgnoredParameters = legacy.value( "ignored", std::vector<std::string>{} );
            m.legacyParametersOnlyIfValueInvalid = legacy.value( "only_if_value_invalid", false );
            for( const auto& [key, parameter] : m.legacyParameterMap )
                if( !Identifier( key ) || !parameters.contains( parameter ) ) throw std::runtime_error( "Invalid legacy parameter mapping" );
            for( const auto& [parameter, value] : m.legacyParameterDefaults )
                if( !parameters.contains( parameter ) ) throw std::runtime_error( "Unknown legacy default parameter" );
        }
        std::set<std::string> resourceIds, memoryIds;
        for( const auto& r : j.value( "resources", JSON::array() ) )
        {
            MODEL_RESOURCE resource{ r.at( "id" ),
                                     r.at( "label" ),
                                     r.value( "kind", "data" ),
                                     r.at( "formats" ).get<std::vector<std::string>>(),
                                     r.value( "required", false ),
                                     r.value( "max_bytes", MAX_MEMORY_BYTES ) };
            if( !Identifier( resource.id ) || !resourceIds.insert( resource.id ).second || resource.label.empty() ||
                resource.formats.empty() || !resource.maxBytes || resource.maxBytes > 8 * MAX_MEMORY_BYTES ||
                resourceIds.size() > 16 )
                throw std::runtime_error( "Invalid model resource" );
            for( const auto& format : resource.formats )
                if( !Identifier( format ) )
                    throw std::runtime_error( "Invalid resource format" );
            m.resources.push_back( std::move( resource ) );
        }
        for( const auto& r : j.value( "memories", JSON::array() ) )
        {
            MODEL_MEMORY memory{ r.at( "id" ),
                                 r.at( "label" ),
                                 r.value( "resource", "" ),
                                 r.at( "address_bits" ),
                                 r.value( "word_bits", 8u ),
                                 r.value( "writable", false ),
                                 r.value( "fill", r.value( "writable", false ) ? 0 : -1 ) };
            if( !Identifier( memory.id ) || !memoryIds.insert( memory.id ).second || memory.label.empty() ||
                !memory.addressBits || memory.addressBits > 20 || !memory.wordBits || memory.wordBits > 32 ||
                memory.fill < -1 || memory.fill > 255 || memoryIds.size() > 16 ||
                ( ( std::size_t( 1 ) << memory.addressBits ) * ( ( memory.wordBits + 7 ) / 8 ) ) > MAX_MEMORY_BYTES ||
                ( !memory.resource.empty() && !resourceIds.contains( memory.resource ) ) )
                throw std::runtime_error( "Invalid model memory region" );
            m.memories.push_back( std::move( memory ) );
        }
        if( runtime )
        {
            const auto& r = j.at( "runtime" );
            MODEL_RUNTIME descriptor;
            if( r.at( "api_version" ) != 1 ) throw std::runtime_error( "Unsupported programmable runtime API" );
            descriptor.engine = r.at( "engine" );
            descriptor.device = r.at( "device" );
            descriptor.modules = r.value( "modules", std::vector<std::string>{} );
            descriptor.clockParameter = r.value( "clock_parameter", "" );
            descriptor.firmwareResource = r.value( "firmware_resource", "" );
            descriptor.firmwareBytes = r.value( "firmware_bytes", std::size_t(0) );
            descriptor.firmwareBase = r.value( "firmware_base", std::uint64_t(0) );
            descriptor.eepromResource = r.value( "eeprom_resource", "" );
            descriptor.eepromBytes = r.value( "eeprom_bytes", std::size_t( 0 ) );
            descriptor.optionsJson = r.value( "options", JSON::object() ).dump();
            descriptor.optionParameters = r.value( "option_parameters", std::map<std::string, std::string>{} );
            if( descriptor.optionParameters.size() > 64 )
                throw std::runtime_error( "Too many programmable option parameters" );
            for( const auto& [option, parameter] : descriptor.optionParameters )
                if( !Identifier( option ) || !parameters.contains( parameter ) )
                    throw std::runtime_error( "Invalid programmable option parameter: " + option );
            descriptor.vcc = r.at( "vcc" );
            descriptor.ground = r.at( "gnd" );
            descriptor.minimumSupply = r.value( "min_supply", 1.8 );
            descriptor.maximumSupply = r.value( "max_supply", 5.5 );
            descriptor.minimumSupplyParameter = r.value( "min_supply_parameter", "" );
            descriptor.maximumSupplyParameter = r.value( "max_supply_parameter", "" );
            descriptor.supplyCurrentParameter = r.value( "supply_current_parameter", "" );
            for( const auto& parameter : { descriptor.minimumSupplyParameter, descriptor.maximumSupplyParameter,
                                          descriptor.supplyCurrentParameter } )
                if( !parameter.empty() && !parameters.contains( parameter ) )
                    throw std::runtime_error( "Unknown programmable supply parameter: " + parameter );
            const bool native = descriptor.engine == "native";
            if( ( descriptor.engine != "javascript" && !native ) || !Identifier( descriptor.device )
                || ( native && ( (descriptor.device != "ir_demodulator"&&descriptor.device!="hd44780"&&descriptor.device!="host_uart"&&descriptor.device!="host_usb"&&descriptor.device!="host_wifi"&&descriptor.device!="host_ethernet") || !descriptor.modules.empty()
                                  || !descriptor.firmwareResource.empty() ) )
                || ( !native && descriptor.modules.empty() ) || descriptor.modules.size() > 16
                || ( !descriptor.clockParameter.empty() && !parameters.contains( descriptor.clockParameter ) )
                || ( !descriptor.firmwareResource.empty() && ( !resourceIds.contains( descriptor.firmwareResource ) || !descriptor.firmwareBytes ) )
                || ( descriptor.firmwareResource.empty() && descriptor.firmwareBytes ) || descriptor.firmwareBytes > MAX_MEMORY_BYTES
                || descriptor.firmwareBase > 0xffffffffULL
                || descriptor.firmwareBytes > 0x100000000ULL - descriptor.firmwareBase
                || descriptor.eepromBytes > MAX_MEMORY_BYTES
                || ( descriptor.eepromBytes && !resourceIds.contains( descriptor.eepromResource ) )
                || !ports.contains( descriptor.vcc ) || !ports.contains( descriptor.ground )
                || descriptor.vcc == descriptor.ground || !r.value( "options", JSON::object() ).is_object()
                || descriptor.optionsJson.size() > 64 * 1024
                || !std::isfinite( descriptor.minimumSupply ) || !std::isfinite( descriptor.maximumSupply )
                || descriptor.minimumSupply <= 0 || descriptor.maximumSupply < descriptor.minimumSupply )
                throw std::runtime_error( "Invalid programmable runtime descriptor" );
            const auto firmware = std::find_if( m.resources.begin(), m.resources.end(),
                [&]( const auto& resource ) { return resource.id == descriptor.firmwareResource; } );
            if( firmware != m.resources.end() && !firmware->required ) throw std::runtime_error( "Programmable firmware resource must be required" );
            for( const auto& module : descriptor.modules )
                if( module.empty() || module.size() > 4096 || module.find_first_of( "\r\n" ) != std::string::npos )
                    throw std::runtime_error( "Invalid programmable runtime module path" );
            std::set<std::string> signalIds, mappedPorts;
            for( const auto& p : r.at( "pins" ) )
            {
                MODEL_RUNTIME_PIN pin{ p.at( "id" ), p.at( "port" ), p.value( "drive", false ) };
                pin.driveParameter = p.value( "drive_when_parameter", "" );
                pin.driveMask = p.value( "drive_mask", 0u );
                pin.driveValue = p.value( "drive_value", 0u );
                if( !pin.driveParameter.empty() && ( !pin.drive || !parameters.contains( pin.driveParameter )
                    || !pin.driveMask || ( pin.driveValue & ~pin.driveMask ) ) )
                    throw std::runtime_error( "Invalid programmable pin drive condition" );
                if( !Identifier( pin.id ) || !ports.contains( pin.port )
                    || !signalIds.insert( pin.id ).second || !mappedPorts.insert( pin.port ).second )
                    throw std::runtime_error( "Invalid programmable runtime pin mapping" );
                descriptor.pins.push_back( std::move( pin ) );
            }
            if( descriptor.pins.empty() || descriptor.pins.size() > 256 )
                throw std::runtime_error( "Invalid programmable runtime pin count" );
            m.runtime = std::move( descriptor );
        }
        const auto spice = j.value( "spice", JSON::object() );
        m.instance = spice.value( "instance", std::vector<std::string>{} );
        m.definitions = spice.value( "definitions", std::vector<std::string>{} );
        if( j.contains( "behavioral" ) || j.contains( "authoring" ) )
        {
            // Profile metadata is stored separately. Electrical recompilation
            // needs only the functional document, not every profile again.
            auto functionalSource=j;functionalSource.erase("symbol_variants");
            m.behavioralSource=functionalSource.dump();
        }
        if( j.contains( "behavioral" ) )
        {
            if( j.contains( "logic" ) ) throw std::runtime_error( "Behavioral models generate their own logic interfaces" );
            CompileBehavioralModel( j.at( "behavioral" ), m );
        }
        if( m.instance.empty() ) throw std::runtime_error( "Model has no SPICE instance or behavioral blocks" );
        m.referencePin = j.value( "reference_pin", "" );
        if( !m.referencePin.empty() && !ports.contains( m.referencePin ) )
            throw std::runtime_error( "Unknown reference port" );
        m.electricalGroups = j.value( "electrical_groups", std::vector<std::vector<std::string>>{} );
        if( m.electricalGroups.empty() )
        {
            std::vector<std::string> all;
            for( const auto& pin : m.pins ) all.push_back( pin.id );
            m.electricalGroups.push_back( std::move( all ) );
        }
        std::set<std::string> grouped;
        for( const auto& group : m.electricalGroups )
        {
            if( group.empty() ) throw std::runtime_error( "Empty electrical group" );
            for( const auto& pin : group )
                if( !ports.contains( pin ) || !grouped.insert( pin ).second )
                    throw std::runtime_error( "Invalid or repeated electrical-group port" );
        }
        if( grouped != ports ) throw std::runtime_error( "Electrical groups must cover all model ports" );
        std::set<std::string> segmentIds;
        for( const auto& item : j.value( "segments", JSON::array() ) )
        {
            MODEL_SEGMENT segment = ReadLuminousSegment( item );
            if(!segment.fullScaleParameter.empty()&&!parameters.contains(segment.fullScaleParameter))throw std::runtime_error("Unknown segment scale parameter");
            if( !Identifier( segment.id ) || !segmentIds.insert( segment.id ).second || segmentIds.size() > 256
                || segment.signal.empty() || segment.signal.size() > 4096
                || !std::isfinite(segment.fullScale) || segment.fullScale <= 0 )
                throw std::runtime_error( "Invalid luminous segment" );
            for( double color : {segment.red,segment.green,segment.blue} )
                if(!std::isfinite(color)||color<0||color>1)throw std::runtime_error("Invalid segment color");
            m.segments.push_back( std::move(segment) );
        }
        if( j.contains("display") )
        {
            const auto& item=j.at("display"); m.display.type=item.at("type");
            m.display.visual=ReadControlVisual(item.value("visual",JSON::object()));
            if(m.display.type!="hd44780" || !m.runtime)throw std::runtime_error("Invalid display descriptor");
        }
        if( j.contains("audio") )
        {
            const auto& item=j.at("audio");m.audio.signal=item.at("signal");
            m.audio.fullScale=item.value("full_scale",5.0);m.audio.volume=item.value("volume",.2);
            m.audio.fullScaleParameter=item.value("full_scale_parameter","");m.audio.volumeParameter=item.value("volume_parameter","");
            for(const auto& p:{m.audio.fullScaleParameter,m.audio.volumeParameter})if(!p.empty()&&!parameters.contains(p))throw std::runtime_error("Unknown audio parameter");
            if(m.audio.signal.empty()||m.audio.signal.size()>4096||!std::isfinite(m.audio.fullScale)||m.audio.fullScale<=0
                ||!std::isfinite(m.audio.volume)||m.audio.volume<0||m.audio.volume>1)throw std::runtime_error("Invalid audio descriptor");
        }
        if( j.contains("link") )
        {
            const auto& item=j.at("link");m.link.medium=item.at("medium");m.link.role=item.at("role");
            m.link.signal=item.value("signal","");m.link.input=item.value("input","");
            if(!Identifier(m.link.medium)||(m.link.role!="transmit"&&m.link.role!="receive"&&m.link.role!="transceiver")
                ||(m.link.Transmits()&&m.link.signal.empty())||(m.link.Receives()&&(!m.runtime||!Identifier(m.link.input)))
                ||m.link.signal.size()>4096)throw std::runtime_error("Invalid component link endpoint");
            if(m.runtime && std::any_of(m.runtime->pins.begin(),m.runtime->pins.end(),[&](const auto& p){return p.id==m.link.input;}))
                throw std::runtime_error("Link input collides with an electrical pin");
        }
        if( j.contains( "indicator" ) )
        {
            const auto& i = j.at( "indicator" );
            if( i.at( "type" ) != "led" ) throw std::runtime_error( "Unknown indicator type" );
            m.indicatorSignal = i.at( "signal" );
            m.brightnessParameter = i.at( "brightness_parameter" );
            m.ratingParameter = i.value( "rating_parameter", "" );
            if( !parameters.contains( m.brightnessParameter )
                || ( !m.ratingParameter.empty() && !parameters.contains( m.ratingParameter ) ) )
                throw std::runtime_error( "Unknown indicator parameter" );
            if(i.contains("appearance"))
            {
                for(std::size_t n=0;n<LED_APPEARANCE_KEYS.size();++n)
                {
                    const auto id=i.at("appearance").at(LED_APPEARANCE_KEYS[n]).get<std::string>();
                    const auto spec=std::find_if(m.parameters.begin(),m.parameters.end(),[&](const auto& parameter){return parameter.id==id;});
                    if(spec==m.parameters.end() || spec->minimum<0 || spec->maximum>LED_APPEARANCE_LIMITS[n])
                        throw std::runtime_error("Invalid LED appearance parameter: "+id);
                    m.ledAppearance.ids[n]=id;
                }
            }
        }
        if( j.contains( "control" ) )
        {
            const auto& c = j.at( "control" );
            m.controlSource = c.at( "source" );
            m.controlOn = c.value( "on", 5.0 ); m.controlOff = c.value( "off", 0.0 );
            m.controlInitiallyClosed = c.value( "initially_closed", true );
            m.controlVisual = ReadControlVisual( c.value( "visual", JSON::object() ) );
            m.controlInitiallyOpenSymbols = c.value( "initially_open_symbols", std::vector<std::string>{} );
            if( !std::isfinite( m.controlOn ) || !std::isfinite( m.controlOff ) )
                throw std::runtime_error( "Invalid control levels" );
        }
        m.category = j.value( "category", "" );
        // Only the dedicated simulation symbols are manufacturing-excluded.
        // Real converters/modules may reuse the same native host peripheral.
        if(m.category=="Host Interfaces")m.simulationOnly=true;
        m.family = j.value( "family", "" );
        std::set<std::string> adjustmentIds, adjustmentSources;
        for( const auto& control : j.value( "adjustments", JSON::array() ) )
        {
            MODEL_ADJUSTMENT a{ control.at( "id" ), control.at( "label" ),
                control.at( "source" ), control.at( "parameter" ), control.value( "unit", "" ),
                control.at( "min" ), control.at( "max" ), control.value( "step", .01 ) };
            const auto parameter = std::find_if( m.parameters.begin(), m.parameters.end(),
                [&]( const auto& p ) { return p.id == a.parameter; } );
            if( !Identifier( a.id ) || !adjustmentIds.insert( a.id ).second
                || !adjustmentSources.insert( a.source ).second || a.source.empty()
                || a.source.find_first_of( " \t\r\n" ) != std::string::npos
                || ( a.source.front() != 'V' && a.source.front() != 'v'
                     && a.source.front() != 'I' && a.source.front() != 'i' )
                || parameter == m.parameters.end() || !std::isfinite( a.minimum )
                || !std::isfinite( a.maximum ) || !std::isfinite( a.step )
                || a.minimum >= a.maximum || a.step <= 0 || a.step > a.maximum - a.minimum
                || a.minimum < parameter->minimum || a.maximum > parameter->maximum )
                throw std::runtime_error( "Invalid live adjustment" );
            m.adjustments.push_back( std::move( a ) );
            m.adjustments.back().visual = ReadControlVisual( control.value( "visual", JSON::object() ) );
        }
        if( j.value( "controls", JSON::array() ).size() > 64 || m.adjustments.size() > 64 )
            throw std::runtime_error( "Too many interactive controls" );
        for( const auto& c : j.value( "controls", JSON::array() ) )
        {
            MODEL_CONTROL control{ c.at( "id" ), c.at( "label" ), c.at( "source" ),
                c.value( "on", 5.0 ), c.value( "off", 0.0 ), c.value( "initially_closed", false ),
                ReadControlVisual( c.value( "visual", JSON::object() ) ) };
            if( !Identifier( control.id ) || !adjustmentIds.insert( control.id ).second
                || !adjustmentSources.insert( control.source ).second || control.source.empty()
                || control.source.find_first_of( " \t\r\n" ) != std::string::npos
                || ( control.source.front() != 'V' && control.source.front() != 'v'
                     && control.source.front() != 'I' && control.source.front() != 'i' )
                || !std::isfinite( control.on ) || !std::isfinite( control.off ) || control.on == control.off
                || control.source == m.controlSource )
                throw std::runtime_error( "Invalid interactive button" );
            control.initiallyOpenSymbols=c.value("initially_open_symbols",std::vector<std::string>{});
            m.controls.push_back( std::move( control ) );
        }
        if( j.value("live_updates",JSON::array()).size()>1024 ) throw std::runtime_error("Too many live parameter updates");
        for( const auto& update : j.value("live_updates",JSON::array()) )
        {
            MODEL_LIVE_UPDATE u;
            u.change.reference=update.at("reference"); u.change.parameter=update.at("parameter");
            u.change.expressions=update.at("expressions").get<std::vector<std::string>>();
            u.change.model=update.value("model",false);
            u.sources=update.at("sources").get<std::vector<std::string>>();
            u.initials=update.at("initials").get<std::vector<std::string>>();
            if(u.sources.empty()||u.sources.size()>64||u.initials.size()!=u.sources.size()||u.change.expressions.empty()
                ||u.change.expressions.size()>256||!Identifier(u.change.parameter)||u.change.reference.empty()
                ||u.change.reference.find_first_of(" \t\r\n")!=std::string::npos)
                throw std::runtime_error("Invalid live parameter update");
            for(const auto& expression:u.change.expressions)
            {
                if(expression.size()>4096)throw std::runtime_error("Oversized live parameter expression");
                std::size_t at=0;
                while((at=expression.find('#',at))!=std::string::npos)
                {
                    const auto end=expression.find('#',at+1);const auto number=expression.substr(at+1,end-at-1);
                    if(end==std::string::npos||number.empty()||number.size()>2||number.find_first_not_of("0123456789")!=std::string::npos
                        ||std::stoul(number)>=u.sources.size())throw std::runtime_error("Invalid live control input");
                    at=end+1;
                }
            }
            m.liveUpdates.push_back(std::move(u));
        }
        if(j.value("live_texts",JSON::array()).size()>128)throw std::runtime_error("Too many live text fields");
        for(const auto& text:j.value("live_texts",JSON::array()))
        {
            MODEL_LIVE_TEXT t{text.at("target"),text.at("field"),text.at("source"),text.at("initial"),
                text.at("on_text"),text.at("off_text"),text.at("on"),text.at("off"),text.at("slider")};
            if((t.field!="label"&&t.field!="unit")||!Identifier(t.target)||t.onText.size()>256||t.offText.size()>256
                ||!std::isfinite(t.on)||!std::isfinite(t.off)||t.on==t.off)throw std::runtime_error("Invalid live text field");
            m.liveTexts.push_back(std::move(t));
        }
        m.ignoreLegacyFields = j.value( "ignore_legacy_spice_fields", false );
        m.legacyFields = j.value( "legacy_spice_fields", std::map<std::string, std::string>{} );
        if( j.contains( "measurement_ports" ) )
        {
            m.measurePositive = j.at( "measurement_ports" ).at( "positive" );
            m.measureNegative = j.at( "measurement_ports" ).at( "negative" );
            if( !ports.contains( m.measurePositive ) || !ports.contains( m.measureNegative )
                || m.measurePositive == m.measureNegative ) throw std::runtime_error( "Invalid measurement ports" );
        }
        else if( m.runtime )
        {
            // Runtime pin order follows the package, not the supply terminals.
            // Use the declared supply for both the dialog and circuit measurements.
            m.measurePositive = m.runtime->vcc;
            m.measureNegative = m.runtime->ground;
        }
        if( j.contains( "current_warning" ) )
        {
            m.warningSignal = j.at( "current_warning" ).at( "signal" );
            m.warningParameter = j.at( "current_warning" ).at( "limit_parameter" );
            if( !parameters.contains( m.warningParameter ) ) throw std::runtime_error( "Unknown warning parameter" );
        }
        if( j.contains( "current_warnings" ) )
        {
            const auto& warnings = j.at( "current_warnings" );
            if( !warnings.is_array() || warnings.size() > 256 ) throw std::runtime_error( "Invalid current warning list" );
            for( const auto& warning : warnings )
            {
                SIMULATION_MODEL::CURRENT_WARNING descriptor{ warning.value( "label", "" ),
                    warning.at( "signal" ), warning.at( "limit_parameter" ) };
                if( descriptor.signal.empty() || !parameters.contains( descriptor.parameter ) )
                    throw std::runtime_error( "Invalid current warning signal or parameter" );
                m.currentWarnings.push_back( std::move( descriptor ) );
            }
        }
        m.voltageConstraint = j.value( "voltage_constraint_parameter", "" );
        m.frequencyParameter = j.value( "frequency_parameter", "" );
        m.maxStepParameter = j.value( "max_step_parameter", "" );
        if( j.contains( "timing_rc" ) )
        {
            const auto& timing = j.at( "timing_rc" );
            m.timingRcPorts = timing.at( "ports" ).get<std::vector<std::string>>();
            m.timingRcFallback = timing.value( "fallback", 10e-6 );
            if( m.timingRcPorts.empty() || m.timingRcPorts.size() > m.pins.size()
                || !std::isfinite( m.timingRcFallback ) || m.timingRcFallback < 1e-12
                || m.timingRcFallback > 1 )
                throw std::runtime_error( "Invalid RC timing limits" );
            for( const auto& port : m.timingRcPorts )
                if( std::none_of( m.pins.begin(), m.pins.end(), [&]( const auto& pin ) { return pin.id == port; } ) )
                    throw std::runtime_error( "Unknown RC timing port" );
        }
        if( !m.maxStepParameter.empty() && !parameters.contains( m.maxStepParameter ) )
            throw std::runtime_error( "Unknown maximum step parameter" );
        if( !m.frequencyParameter.empty() && !parameters.contains( m.frequencyParameter ) )
            throw std::runtime_error( "Unknown frequency parameter" );
        if( !m.voltageConstraint.empty()
            && ( !parameters.contains( m.voltageConstraint ) || m.measurePositive.empty() || m.measureNegative.empty() ) )
            throw std::runtime_error( "Invalid voltage constraint" );
        if( j.contains( "logic" ) )
        {
            const auto& logic = j.at( "logic" );
            m.logicVcc = logic.at( "vcc" ); m.logicGround = logic.at( "gnd" );
            m.logicLow = logic.at( "low_parameter" ); m.logicHigh = logic.at( "high_parameter" );
            m.logicMinSupply = logic.at( "min_supply_parameter" );
            m.logicMaxSupply = logic.at( "max_supply_parameter" );
            m.logicThresholdReference = logic.value( "threshold_reference_parameter", "" );
            if( !m.logicThresholdReference.empty() && !parameters.contains( m.logicThresholdReference ) )
                throw std::runtime_error( "Unknown logic threshold reference parameter" );
            if( !ports.contains( m.logicVcc ) || !ports.contains( m.logicGround ) || m.logicVcc == m.logicGround )
                throw std::runtime_error( "Invalid logic supply ports" );
            for( const auto& p : { m.logicLow, m.logicHigh, m.logicMinSupply, m.logicMaxSupply } )
                if( !parameters.contains( p ) ) throw std::runtime_error( "Unknown logic parameter: " + p );
            m.driverEnable = logic.at( "driver_enable" ).get<std::map<std::string, std::string>>();
            m.driverValue = logic.value( "driver_value", std::map<std::string, std::string>{} );
            m.internalDrive = logic.value( "internal_drive", std::map<std::string, std::string>{} );
            for( const auto& [port, expression] : m.internalDrive )
                if( !ports.contains( port ) || expression.empty() ) throw std::runtime_error( "Invalid internal drive port" );
            for( const auto& [port, expression] : m.driverEnable )
            {
                auto pin = std::find_if( m.pins.begin(), m.pins.end(), [&]( const auto& p ) { return p.id == port; } );
                if( pin == m.pins.end() || ( pin->role != "output" && pin->role != "bidirectional" ) || expression.empty() )
                    throw std::runtime_error( "Invalid logic driver: " + port );
            }
            for( const auto& [port, expression] : m.driverValue )
                if( !m.driverEnable.contains( port ) || expression.empty() )
                    throw std::runtime_error( "Invalid logic driver value: " + port );
        }
        for(const auto& [symbol,text]:m.symbolVariants)
        {
            const auto variant=JSON::parse(text);
            // Pure links do not need to recompile/revalidate their concrete
            // parent again. That parent is checked once in this same loop.
            if(variant.size()==1&&variant.contains("inherits"))
            {
                const auto parent=m.symbolVariants.find(variant.at("inherits").get<std::string>());
                if(parent!=m.symbolVariants.end()&&!JSON::parse(parent->second).contains("inherits"))continue;
            }
            m.ForSymbol(symbol);
        }
        return m;
    }
    catch( const std::exception& e )
    {
        throw std::runtime_error( aFile.string() + ": " + e.what() );
    }
}

static SIMULATION_MODEL UnavailableCatalogEntry( const fs::path& file, const std::string& error )
{
    SIMULATION_MODEL model;
    model.file = fs::absolute( file ).lexically_normal();
    model.id = model.name = file.stem().string();
    model.catalogError = model.description = error;

    // Preserve only enough metadata to report the original error when this
    // entry is actually selected. Never retain electrical/runtime definitions
    // from a model that failed validation. Unrelated components remain usable.
    std::error_code ec;
    if( fs::file_size( file, ec ) > 512 * 1024 || ec ) return model;
    std::ifstream input( file );
    const auto json = JSON::parse( input, nullptr, false );
    if( !json.is_object() ) return model;
    auto string = []( const JSON& object, const char* key, const std::string& fallback = {} )
    {
        const auto found = object.find( key );
        return found != object.end() && found->is_string() ? found->get<std::string>() : fallback;
    };
    auto strings = []( const JSON& object, const char* key )
    {
        std::vector<std::string> result;
        const auto found = object.find( key );
        if( found != object.end() && found->is_array() )
            for( const auto& item : *found )
                if( item.is_string() ) result.push_back( item.get<std::string>() );
        return result;
    };
    model.id = string( json, "id", model.id );
    model.name = string( json, "name", model.name );
    model.category = string( json, "category" );
    model.family = string( json, "family" );
    const auto matches = json.find( "matches" );
    if( matches != json.end() && matches->is_object() )
    {
        model.libraryIds = strings( *matches, "library_ids" );
        model.excludedLibraryIds = strings( *matches, "excluded_library_ids" );
        model.symbolNames = strings( *matches, "symbol_names" );
        model.deviceHints = strings( *matches, "device_hints" );
        model.partNames = strings( *matches, "part_names" );
        const auto automatic = matches->find( "automatic" );
        model.automaticAssociation = automatic == matches->end() || !automatic->is_boolean()
                || automatic->get<bool>();
    }
    const auto pins = json.find( "pins" );
    if( pins != json.end() && pins->is_array() )
        for( const auto& pin : *pins )
            if( pin.is_object() )
                model.pins.push_back( { string( pin, "id" ), string( pin, "label" ),
                                       "passive", string( pin, "default_pin" ) } );
    return model;
}

const std::vector<SIMULATION_MODEL>& MODEL_REPOSITORY::List() const
{
    if( m_models ) return *m_models;
    std::vector<SIMULATION_MODEL> models;
    std::set<std::string> ids;
    for( const auto& directory : m_directories )
    {
        std::error_code error;
        if( !fs::is_directory( directory, error ) ) continue;
        std::vector<fs::path> files;
        for( const auto& entry : fs::directory_iterator( directory ) )
            if( entry.is_regular_file() && entry.path().extension() == ".casim" ) files.push_back( entry.path() );
        std::sort( files.begin(), files.end() );
        for( const auto& file : files )
        {
            SIMULATION_MODEL model;
            try
            {
                // Redirects are explicit compatibility paths, never automatic
                // catalog entries. Avoid recompiling the same family for each
                // legacy filename (quadratic with the number of profiles).
                if(fs::file_size(file)<=4096)
                {
                    std::ifstream input(file);const auto redirect=JSON::parse(input,nullptr,false);
                    if(redirect.is_object()&&redirect.contains("alias_of"))continue;
                }
                model = Load( file );
            }
            catch( const std::exception& e ) { model = UnavailableCatalogEntry( file, e.what() ); }
            // Redirects preserve old filenames; catalog defaults come from the
            // canonical file, independently of alphabetical alias order.
            if(model.catalogError.empty()&&model.file!=fs::absolute(file).lexically_normal())continue;
            if( ids.insert( model.id ).second ) models.push_back( std::move( model ) );
        }
    }
    m_models = std::move( models );
    return *m_models;
}

SIMULATION_MODEL MODEL_REPOSITORY::SelectModel( const CIRCUIT_COMPONENT& c ) const
{
    if(!c.importedSpiceModel.empty())
        return LoadText(c.importedSpiceModel,fs::path(c.projectDirectory)/"imported-spice.casim");
    SIMULATION_MODEL selected;
    if(c.modelFile.empty())
        if(const auto file=MODEL_PROFILES().BoundModel(c.libraryId))
        {
            auto model=Load(*file);
            return model.selectedVariant.empty()?model.ForSymbol(c.libraryId):model;
        }
    if( !c.modelFile.empty() && !c.modelFile.starts_with( "builtin:" ) )
    {
        auto path = fs::u8path( c.modelFile );
        if( path.is_relative() ) path = fs::u8path( c.projectDirectory ) / path;
        selected = Load( path );
    }
    else
    {
        const auto& models = List();
        int best = 0;
        bool ambiguous = false;
        const auto shortName = c.libraryId.substr( c.libraryId.find_last_of( ':' ) + 1 );
        for( const auto& model : models )
        {
            if(c.modelFile.empty()&&!model.automaticAssociation)continue;
            if(std::find(model.excludedLibraryIds.begin(),model.excludedLibraryIds.end(),c.libraryId)!=model.excludedLibraryIds.end()
               && c.modelFile.empty())continue;
            auto has = []( const auto& list, const auto& value )
                { return std::find( list.begin(), list.end(), value ) != list.end(); };
            int score = 0;
            if( !c.modelFile.empty() ) score = c.modelFile == "builtin:" + model.id
                || std::any_of(model.aliases.begin(),model.aliases.end(),[&](const auto& alias){return c.modelFile=="builtin:"+alias;}) ? 100 : 0;
            else if( has( model.libraryIds, c.libraryId ) ) score = 3;
            else if( has( model.symbolNames, shortName ) && c.pins.size() == model.pins.size()
                     && std::all_of( model.pins.begin(), model.pins.end(),
                             [&]( const auto& pin ) { return c.pins.contains( pin.defaultPin ); } ) ) score = 2;
            else if( !c.deviceHint.empty() && has( model.deviceHints, c.deviceHint ) ) score = 1;
            std::optional<SIMULATION_MODEL> candidate;
            if( c.modelFile.empty() && !model.partNames.empty() && !c.pinNames.empty() )
            {
                auto spice = c.legacySpiceFields.find( "Sim.Name" );
                const bool byValue = HasPartName( model, c.value )
                        || ( spice != c.legacySpiceFields.end() && HasPartName( model, spice->second ) );
                if( byValue || HasPartName( model, shortName ) )
                {
                    if( model.catalogError.empty() ) candidate = BindNamedPins( model, c );
                    score = std::max( score, byValue ? 4 : 3 );
                }
            }
            if( score > 0 && score == best ) ambiguous = true;
            if( score > best )
            {
                best = score; selected = candidate ? std::move( *candidate ) : model; ambiguous = false;
            }
        }
        if( ambiguous ) throw std::runtime_error( "Ambiguous model association; choose a model file for " + c.reference );
        if( !best ) throw std::runtime_error( "No simulation model associated with " + c.libraryId
                + ". Select the symbol and use Simulation model..." );
    }
    if(!selected.selectedVariant.empty())return selected;
    if(c.modelFile.empty()&&!selected.partNames.empty())
    {
        // Value/Sim.Name can identify a part on a generic D/Q/M drawing.
        // Resolve that electrical profile before falling back to symbol identity.
        std::string profile;
        for(const auto& name:{c.value,c.legacySpiceFields.contains("Sim.Name")?c.legacySpiceFields.at("Sim.Name"):std::string()})
            if(const auto key="part:"+FoldName(name);selected.symbolVariants.contains(key))
            {
                if(!profile.empty()&&ResolveSymbolVariant(selected.symbolVariants,profile)!=ResolveSymbolVariant(selected.symbolVariants,key))
                    throw std::runtime_error("Ambiguous electrical profiles in Value and Sim.Name for "+c.reference);
                profile=key;
            }
        if(!profile.empty())return selected.ForSymbol(profile);
    }
    return selected.ForSymbol(selected.symbolVariants.contains(c.modelFile)?c.modelFile:c.libraryId);
}

SIMULATION_MODEL SIMULATION_MODEL::ForSymbol(const std::string& libraryId) const
{
    if( !catalogError.empty() ) throw std::runtime_error( catalogError );
    if(variantBase&&libraryId!=selectedVariant)
    {
        auto canonical=*variantBase;
        canonical.symbolVariants=symbolVariants;
        return canonical.ForSymbol(libraryId);
    }
    auto result=*this;auto found=symbolVariants.find(libraryId);
    if(found==symbolVariants.end())
    {
        const auto shortName=libraryId.substr(libraryId.find_last_of(':')+1);
        if(std::find(symbolNames.begin(),symbolNames.end(),shortName)!=symbolNames.end())
        {
            for(auto it=symbolVariants.begin();it!=symbolVariants.end();++it)
                if(!it->first.starts_with("builtin:")&&!it->first.starts_with("part:")&&it->first.ends_with(":"+shortName))
                {
                    if(found!=symbolVariants.end()&&ResolveSymbolVariant(symbolVariants,found->first)!=ResolveSymbolVariant(symbolVariants,it->first))
                        throw std::runtime_error("Ambiguous electrical profile for "+libraryId);
                    found=it;
                }
        }
    }
    if(found==symbolVariants.end())return result;
    if(selectedVariant==found->first)return result;
    const auto variant=ResolveSymbolVariant(symbolVariants,found->first);
    if(variant.contains("behavioral_electrical"))
    {
        if(behavioralSource.empty())throw std::runtime_error("Electrical variants require a behavioral model");
        auto source=JSON::parse(behavioralSource);source.erase("symbol_variants");
        if(source.contains("behavioral"))
        {
            source["behavioral"]["electrical"]=variant.at("behavioral_electrical");
            result=MODEL_REPOSITORY::LoadText(source.dump(),file);
        }
        else
            result=MODEL_REPOSITORY::LoadText(CompileDesignElectricalVariant(
                source.dump(),variant.at("behavioral_electrical").dump()),file);
        result.symbolVariants=symbolVariants;result.behavioralSource=behavioralSource;
    }
    result.variantBase=std::make_shared<const SIMULATION_MODEL>(*this);
    if(variant.contains("arduino_board"))
    {
        const auto* board=ArduinoBoard(variant.at("arduino_board").get<std::string>());
        if(!board||!result.runtime||result.runtime->engine!="javascript"
            ||!ArduinoBoard(JSON::parse(result.runtime->optionsJson).value("arduinoBoard","")))
            throw std::runtime_error("Invalid Arduino board variant");
        // Connector-compatible revisions share one .casim. The profile selects
        // the already-supported CPU/memory contract, never another runtime script.
        result.runtime->device=board->device;result.runtime->firmwareBytes=board->flash;
        result.runtime->eepromBytes=board->flash==16384?512:1024;
        auto options=JSON::parse(result.runtime->optionsJson);
        options["arduinoBoard"]=board->id;options["sramBytes"]=board->flash==16384?1024:2048;
        result.runtime->optionsJson=options.dump();
    }
    ApplySymbolParameterDefaults(result.parameters,variant);
    result.selectedVariant=found->first;
    for(const auto& [key,target]:std::vector<std::pair<std::string,std::string*>>{
            {"name",&result.name},{"description",&result.description},{"family",&result.family},
            {"default_footprint",&result.defaultFootprint}})
        if(variant.contains(key))
        {
            *target=variant.at(key).get<std::string>();
            if(target->size()>8192||(key=="name"&&target->empty()))throw std::runtime_error("Invalid profile "+key);
        }
    const auto labels=variant.value("pin_labels",std::map<std::string,std::string>{});
    for(const auto& [id,label]:labels)
    {
        auto pin=std::find_if(result.pins.begin(),result.pins.end(),[&](const auto& p){return p.id==id;});
        if(pin==result.pins.end()||label.size()>1024)throw std::runtime_error("Invalid profile pin label: "+id);
        pin->label=label;
    }
    if(variant.contains("measurement_ports"))
    {
        const auto& ports=variant.at("measurement_ports");
        result.measurePositive=ports.value("positive",std::string());
        result.measureNegative=ports.value("negative",std::string());
        for(const auto& id:{result.measurePositive,result.measureNegative})
            if(!id.empty()&&std::none_of(result.pins.begin(),result.pins.end(),[&](const auto& p){return p.id==id;}))
                throw std::runtime_error("Invalid profile measurement port: "+id);
    }
    const auto mapping=variant.value("pin_map",std::map<std::string,std::string>{});
    // Package adapters may omit genuinely unconnected pads while sharing the
    // same electrical equations (e.g. an amplifier's five-terminal drawing).
    // Never remove an active port, reference, or anything used by the core.
    std::set<std::string> omitted;
    for(const auto& id:variant.value("omit_unconnected_pins",std::vector<std::string>{}))
    {
        const auto pin=std::find_if(result.pins.begin(),result.pins.end(),[&](const auto& p){return p.id==id;});
        bool connected=pin==result.pins.end()||!omitted.insert(id).second;
        // Authoring metadata also sets behavioralSource. The compiled instance
        // below determines whether a passive pad is actually used by the core.
        connected=connected||result.runtime.has_value()
            ||id==result.referencePin
            ||id==result.measurePositive||id==result.measureNegative
            ||result.internalDrive.contains(id)||result.driverEnable.contains(id);
        if(pin!=result.pins.end())connected=connected||pin->role!="passive";
        for(const auto& lines:{result.instance,result.definitions})for(const auto& line:lines)
            connected=connected||line.find("${pin:"+id+"}")!=std::string::npos
                ||line.find("${drive:"+id+"}")!=std::string::npos;
        if(connected)throw std::runtime_error("Cannot omit a connected or unknown profile pin: "+id);
    }
    std::erase_if(result.pins,[&](const auto& pin){return omitted.contains(pin.id);});
    for(auto& group:result.electricalGroups)
        std::erase_if(group,[&](const auto& id){return omitted.contains(id);});
    std::erase_if(result.electricalGroups,[](const auto& group){return group.empty();});
    std::set<std::string> physical;
    for(auto& pin:result.pins)
    {
        if(mapping.contains(pin.id))pin.defaultPin=mapping.at(pin.id);
        if(pin.defaultPin.empty()||!physical.insert(pin.defaultPin).second)
            throw std::runtime_error("Symbol variant must map each port to a distinct physical pin: "+libraryId);
    }
    for(const auto& [id,pin]:mapping)
        if(std::none_of(result.pins.begin(),result.pins.end(),[&](const auto& p){return p.id==id;}))
            throw std::runtime_error("Unknown symbol variant port: "+id);
    const auto controls=variant.value("controls",JSON::object());
    if(controls.contains("switch"))result.controlVisual=ReadControlVisual(controls.at("switch"));
    for(auto& control:result.controls)
        if(controls.contains("control:"+control.id))control.visual=ReadControlVisual(controls.at("control:"+control.id));
    for(auto& control:result.adjustments)
        if(controls.contains("adjust:"+control.id))control.visual=ReadControlVisual(controls.at("adjust:"+control.id));
    const auto segments=variant.value("segments",JSON::object());
    for(auto& segment:result.segments)
        if(segments.contains(segment.id))ApplySegmentPresentation(segment,segments.at(segment.id));
    if(variant.contains("display_visual"))result.display.visual=ReadControlVisual(variant.at("display_visual"));
    return result;
}

bool EspIdeUploadEnabled(const CIRCUIT_COMPONENT& component,const SIMULATION_MODEL& model)
{
    if(!model.runtime||model.runtime->engine!="javascript"
        ||(model.runtime->device!="esp8266"&&model.runtime->device!="esp32"))return false;
    const auto mapped=model.runtime->optionParameters.find("espIde");
    if(mapped==model.runtime->optionParameters.end())return JSON::parse(model.runtime->optionsJson).value("espIde",0.)==1;
    const auto spec=std::find_if(model.parameters.begin(),model.parameters.end(),[&](const auto& p){return p.id==mapped->second;});
    if(spec==model.parameters.end())return false;
    const auto selected=component.modelParameters.find(spec->id);
    const auto text=selected!=component.modelParameters.end()&&!selected->second.empty()?selected->second:spec->defaultValue;
    return ParseComponentValue(text)==1;
}

bool ArduinoIdeUploadEnabled(const CIRCUIT_COMPONENT& component,const SIMULATION_MODEL& model)
{
    if(!model.runtime||model.runtime->engine!="javascript")return false;
    const auto options=JSON::parse(model.runtime->optionsJson);
    const auto* board=ArduinoBoard(options.value("arduinoBoard",""));
    if(!board||board->device!=model.runtime->device)return false;
    const auto mapped=model.runtime->optionParameters.find("arduinoIde");
    if(mapped==model.runtime->optionParameters.end())return options.value("arduinoIde",0.)==1;
    const auto spec=std::find_if(model.parameters.begin(),model.parameters.end(),[&](const auto& p){return p.id==mapped->second;});
    if(spec==model.parameters.end())return false;
    const auto selected=component.modelParameters.find(spec->id);
    const auto text=selected!=component.modelParameters.end()&&!selected->second.empty()?selected->second:spec->defaultValue;
    return ParseComponentValue(text)==1;
}

RESOLVED_MODEL MODEL_REPOSITORY::Resolve( const CIRCUIT_COMPONENT& c ) const
{
    RESOLVED_MODEL r;
    r.model = SelectModel( c );
    r.controlInitiallyClosed = r.model.controlInitiallyClosed;
    const auto symbol = c.libraryId.substr( c.libraryId.find( ':' ) + 1 );
    for( const auto& identity : r.model.controlInitiallyOpenSymbols )
        if( identity == c.libraryId || identity == symbol ) r.controlInitiallyClosed = false;
    for(auto& control:r.model.controls)
        for(const auto& identity:control.initiallyOpenSymbols)
            if(identity==c.libraryId||identity==symbol)
            {
                control.initiallyClosed=false;
                for(auto& line:r.model.instance)
                {
                    std::istringstream fields(line);std::string source,p,n;fields>>source>>p>>n;
                    if(source==control.source&&!p.empty()&&!n.empty())
                    {
                        std::ostringstream number;number.imbue(std::locale::classic());number<<std::setprecision(17)<<control.off;
                        line=source+" "+p+" "+n+" DC "+number.str();
                    }
                }
                break;
            }
    for( std::size_t i = 0; i < r.model.memories.size(); ++i )
        r.memorySlots[r.model.memories[i].id] = i;
    for( const auto& [id, selection] : c.resources )
        if( !selection.path.empty() && std::none_of( r.model.resources.begin(), r.model.resources.end(),
                                                     [&]( const auto& item ) { return item.id == id; } ) )
            throw std::runtime_error( "Unknown model resource: " + id );
    for( const auto& spec : r.model.resources )
    {
        if(r.model.runtime&&spec.id==r.model.runtime->firmwareResource&&(ArduinoIdeUploadEnabled(c,r.model)||EspIdeUploadEnabled(c,r.model))
            &&fs::exists(ArduinoFirmwarePath(c.projectDirectory,c.identity.empty()?c.reference:c.identity)))
            continue; // A persisted IDE upload supersedes the initial firmware selection.
        auto it = c.resources.find( spec.id );
        if( it == c.resources.end() || it->second.path.empty() )
        {
            if( spec.required && !(r.model.runtime&&spec.id==r.model.runtime->firmwareResource&&(ArduinoIdeUploadEnabled(c,r.model)||EspIdeUploadEnabled(c,r.model))) )
                throw std::runtime_error( "Choose a file for " + spec.label );
            continue;
        }
        const auto& selection = it->second;
        if( selection.format != "auto" &&
            std::find( spec.formats.begin(), spec.formats.end(), selection.format ) == spec.formats.end() )
            throw std::runtime_error( "Unsupported file format for " + spec.label );
        auto path = fs::u8path( selection.path );
        if( path.is_relative() )
            path = fs::u8path( c.projectDirectory ) / path;
        std::error_code error;
        const auto size = fs::file_size( path, error );
        if( error || size > spec.maxBytes )
            throw std::runtime_error( "Missing or oversized resource: " + path.string() );
    }
    const bool explicitFile = !c.modelFile.empty()||MODEL_PROFILES().BoundModel(c.libraryId).has_value();
    if( !explicitFile && c.explicitSpiceModel && !r.model.ignoreLegacyFields )
    {
        if( c.legacySpiceFields.empty() ) throw std::runtime_error( "Custom SPICE fields require an explicit model file" );
        for( const auto& [key, value] : c.legacySpiceFields )
        {
            if( key == "Sim.Params" && !r.model.legacyParameterMap.empty() ) continue;
            auto allowed = r.model.legacyFields.find( key );
            if( allowed == r.model.legacyFields.end() || allowed->second != value )
                throw std::runtime_error( "Custom SPICE fields require an explicit model file: " + key );
        }
    }
    std::set<std::string> usedPins;
    const auto savedPins=CanonicalModelPins(r.model,c.modelPins);
    for( const auto& pin : r.model.pins )
    {
        auto it = savedPins.find( pin.id );
        const std::string physical = it == savedPins.end() ? pin.defaultPin : it->second;
        if( physical.empty() || !c.pins.contains( physical ) || !usedPins.insert( physical ).second )
            throw std::runtime_error( "Map model port " + pin.id + " to a distinct physical symbol pin" );
        r.pins[pin.id] = physical;
    }
    if( usedPins.size() != c.pins.size() )
        throw std::runtime_error( "Every physical symbol pin needs a model port (open wires are allowed)" );
    for( const auto& [port, physical] : savedPins )
        if( !r.pins.contains( port ) ) throw std::runtime_error( "Unknown mapped model port: " + port );
    std::map<std::string, std::string> inheritedParameters;
    if( !explicitFile && !r.model.legacyParameterMap.empty() )
    {
        bool use = true;
        if( r.model.legacyParametersOnlyIfValueInvalid )
        {
            try { ParseComponentValue( c.value ); use = false; } catch( const std::exception& ) {}
        }
        if( use )
        {
            inheritedParameters = r.model.legacyParameterDefaults;
            auto field = c.legacySpiceFields.find( "Sim.Params" );
            if( field != c.legacySpiceFields.end() )
                for( const auto& [key, value] : LegacyParameters( field->second ) )
                {
                    auto mapped = std::find_if( r.model.legacyParameterMap.begin(), r.model.legacyParameterMap.end(),
                            [&]( const auto& entry ) { return FoldName( entry.first ) == key; } );
                    if( mapped != r.model.legacyParameterMap.end() ) inheritedParameters[mapped->second] = value;
                    else if( !std::any_of( r.model.legacyIgnoredParameters.begin(), r.model.legacyIgnoredParameters.end(),
                                [&]( const auto& ignored ) { return FoldName( ignored ) == key; } ) )
                        throw std::runtime_error( "Unsupported Sim.Params parameter: " + key );
                }
        }
    }
    for( const auto& p : r.model.parameters )
    {
        auto it = c.modelParameters.find( p.id );
        auto text = it == c.modelParameters.end() ? p.defaultValue : it->second;
        if( text.empty() ) text = p.defaultValue;
        if( ( it == c.modelParameters.end() || it->second.empty() ) && inheritedParameters.contains( p.id ) )
            text = inheritedParameters.at( p.id );
        r.parameterText[p.id] = text;
        if(p.type!="number"){
            if(text.size()>1024||text.find('\0')!=std::string::npos||text.find('\n')!=std::string::npos||text.find('\r')!=std::string::npos
               ||(p.type=="choice"&&std::find(p.choices.begin(),p.choices.end(),text)==p.choices.end()))
                throw std::runtime_error("Invalid text parameter: "+p.label);
            continue;
        }
        // Ratings after ';' are display metadata in older KiCad examples.
        // Keep model parameters strict; only a passive's Value may carry ratings.
        const auto scalar = text == "$value" ? c.value.substr(0,c.value.find(';')) : text;
        const double value = ParseComponentValue( scalar );
        if( value < p.minimum || value > p.maximum )
        {
            std::ostringstream range;
            range.imbue( std::locale::classic() );
            range << p.label << " must be between " << p.minimum << " and " << p.maximum << ' ' << p.unit;
            throw std::runtime_error( range.str() );
        }
        r.parameters[p.id] = value;
    }
    for( const auto& [id, value] : c.modelParameters )
    {
        // Existing IR instances may retain the old interpreter polling period.
        // Native receivers observe electrical events and have no sampling clock.
        if( id == "sample_period" && r.model.runtime && r.model.runtime->engine == "native"
            && r.model.runtime->device == "ir_demodulator" ) continue;
        // Early Host USB symbols saved preparatory identity metadata. Identity
        // now comes exclusively from firmware descriptors; retain load compatibility.
        if( ( id == "vid" || id == "pid" ) && r.model.runtime
            && r.model.runtime->engine == "native" && r.model.runtime->device == "host_usb" ) continue;
        if( !r.parameterText.contains( id ) ) throw std::runtime_error( "Unknown model parameter: " + id );
    }
    if( !r.model.brightnessParameter.empty() && r.parameters.at( r.model.brightnessParameter ) <= 0 )
        throw std::runtime_error( "Brightness current must be positive" );
    if( !r.model.logicThresholdReference.empty() && r.parameters.at( r.model.logicThresholdReference ) <= 0 )
        throw std::runtime_error( "Logic threshold reference must be positive" );
    if( !r.model.logicVcc.empty() && ( r.parameters.at( r.model.logicLow ) < 0
        || r.parameters.at( r.model.logicHigh ) > 1
        || r.parameters.at( r.model.logicLow ) >= r.parameters.at( r.model.logicHigh )
        || r.parameters.at( r.model.logicMinSupply ) <= 0
        || r.parameters.at( r.model.logicMaxSupply ) < r.parameters.at( r.model.logicMinSupply ) ) )
        throw std::runtime_error( "Invalid logic thresholds or supply range" );
    return r;
}

std::string ExpandModelTemplate( const std::string& text, const RESOLVED_MODEL& model,
        const std::map<std::string, std::string>& nodes, std::size_t index )
{
    std::string result;
    std::size_t cursor = 0;
    while( cursor < text.size() )
    {
        const auto start = text.find( "${", cursor );
        if( start == std::string::npos ) { result += text.substr( cursor ); break; }
        result += text.substr( cursor, start - cursor );
        const auto end = text.find( '}', start + 2 );
        if( end == std::string::npos ) throw std::runtime_error( "Unclosed model placeholder" );
        const auto token = text.substr( start + 2, end - start - 2 );
        if( token == "id" ) result += "ca" + std::to_string( index + 1 );
        else if( token.starts_with( "pin:" ) ) result += nodes.at( model.pins.at( token.substr( 4 ) ) );
        else if( token.starts_with( "param:" ) )
        {
            std::ostringstream number;
            number.imbue( std::locale::classic() );
            number << std::setprecision( 17 ) << model.parameters.at( token.substr( 6 ) );
            result += number.str();
        }
        else if( token == "control:initial" )
        {
            std::ostringstream number;
            number.imbue( std::locale::classic() );
            number << std::setprecision( 17 )
                   << ( model.controlInitiallyClosed ? model.model.controlOn : model.model.controlOff );
            result += number.str();
        }
        else if( token.starts_with( "memory:" ) ) result += std::to_string(model.memorySlots.at(token.substr(7)));
        else if( token.starts_with( "drive:" ) )
        {
            const auto port = token.substr( 6 );
            if( !model.pins.contains( port ) ) throw std::runtime_error( "Unknown driven port: " + port );
            const auto it = model.driveExpressions.find( port );
            result += it == model.driveExpressions.end() ? "1" : it->second;
        }
        else throw std::runtime_error( "Unknown model placeholder: " + token );
        cursor = end + 1;
    }
    return result;
}

std::vector<MEMORY_REGION_CONFIG> InitialModelMemories( const CIRCUIT_COMPONENT& c, const SIMULATION_MODEL& m )
{
    std::vector<MEMORY_REGION_CONFIG> regions;
    for( const auto& spec : m.memories )
    {
        MEMORY_REGION_CONFIG region;
        region.id = spec.id;
        region.label = spec.label;
        region.wordBits = spec.wordBits;
        region.writable = spec.writable;
        region.initial =
                EmptyMemory( ( std::size_t( 1 ) << spec.addressBits ) * ( ( spec.wordBits + 7 ) / 8 ), spec.fill );
        auto it = c.resources.find( spec.resource );
        if( it != c.resources.end() && !it->second.path.empty() )
        {
            auto path = fs::u8path( it->second.path );
            if( path.is_relative() )
                path = fs::u8path( c.projectDirectory ) / path;
            LoadMemoryImage( region.initial, path, it->second.format, it->second.address );
        }
        regions.push_back( std::move( region ) );
    }
    return regions;
}

PROGRAMMABLE_DEVICE_CONFIG InitialModelRuntime( const CIRCUIT_COMPONENT& component, const RESOLVED_MODEL& model )
{
    if( !model.model.runtime ) throw std::runtime_error( "Model has no programmable runtime" );
    const auto& descriptor = *model.model.runtime;
    PROGRAMMABLE_DEVICE_CONFIG config;
    config.id = component.reference;
    config.engine = descriptor.engine;
    config.device = descriptor.device;
    config.clockHz = descriptor.clockParameter.empty() ? 1000000 : model.parameters.at( descriptor.clockParameter );
    if( config.clockHz <= 0 ) throw std::runtime_error( "Runtime clock must be positive" );
    auto options = JSON::parse( descriptor.optionsJson );
    for( const auto& [option, parameter] : descriptor.optionParameters )
        if(model.parameters.contains(parameter))options[option] = model.parameters.at(parameter);
        else options[option]=model.parameterText.at(parameter);
    const double minimumSupply = descriptor.minimumSupplyParameter.empty() ? descriptor.minimumSupply
            : model.parameters.at( descriptor.minimumSupplyParameter );
    const double maximumSupply = descriptor.maximumSupplyParameter.empty() ? descriptor.maximumSupply
            : model.parameters.at( descriptor.maximumSupplyParameter );
    if( !std::isfinite( minimumSupply ) || !std::isfinite( maximumSupply )
        || minimumSupply <= 0 || maximumSupply < minimumSupply )
        throw std::runtime_error( "Invalid programmable supply voltage range" );
    if( !descriptor.supplyCurrentParameter.empty()
        && model.parameters.at( descriptor.supplyCurrentParameter ) < 0 )
        throw std::runtime_error( "Programmable supply current must not be negative" );
    options["supplyMin"] = minimumSupply;
    options["supplyMax"] = maximumSupply;
    options["hasEepromImage"] = component.resources.contains( descriptor.eepromResource )
        && !component.resources.at( descriptor.eepromResource ).path.empty();
    if( model.parameters.contains( "sample_period" ) )
        config.quantumSeconds = model.parameters.at( "sample_period" );
    if( config.quantumSeconds < 1e-9 || config.quantumSeconds > 1e-3 )
        throw std::runtime_error( "Runtime input sampling period must be between 1 ns and 1 ms" );
    config.optionsJson = options.dump();
    for( const auto& pin : descriptor.pins ) config.pins.push_back( pin.id );
    for( const auto& module : descriptor.modules )
    {
        auto path = fs::u8path( module );
        if( path.is_relative() ) path = model.model.file.parent_path() / path;
        std::error_code error;
        const auto size = fs::file_size( path, error );
        if( error || size > 4 * 1024 * 1024 || config.source.size() + size > 4 * 1024 * 1024 )
            throw std::runtime_error( "Missing or oversized programmable module: " + path.string() );
        std::ifstream stream( path, std::ios::binary );
        if( !stream ) throw std::runtime_error( "Cannot read programmable module: " + path.string() );
        config.source.append( std::istreambuf_iterator<char>( stream ), {} );
        config.source += "\n;\n";
    }
    auto image = [&]( const std::string& resource, std::size_t bytes, bool required, std::uint64_t base = 0 )
    {
        auto contents = EmptyMemory( bytes, 255 );
        const auto selection = component.resources.find( resource );
        if( selection == component.resources.end() || selection->second.path.empty() )
        {
            if( required ) throw std::runtime_error( "Choose a firmware file before simulating " + component.reference );
            return contents.data;
        }
        auto path = fs::u8path( selection->second.path );
        if( path.is_relative() ) path = fs::u8path( component.projectDirectory ) / path;
        auto data = EmptyMemory( bytes, -1 );
        LoadMemoryImage( data, path, selection->second.format, selection->second.address, base );
        bool loaded = false;
        for( std::size_t i = 0; i < data.data.size(); ++i )
        {
            if( data.known[i] != 0 && data.known[i] != 255 )
                throw std::runtime_error( "Firmware and EEPROM images require fully known bytes" );
            if( data.known[i] ) { contents.data[i] = data.data[i]; loaded = true; }
        }
        if( required && !loaded ) throw std::runtime_error( "Firmware image contains no data" );
        return contents.data;
    };
    const auto* board=ArduinoBoard(options.value("arduinoBoard",""));
    const bool arduinoUpload=board&&board->device==descriptor.device&&options.value("arduinoIde",0.)==1;
    const bool espUpload=(descriptor.device=="esp8266"||descriptor.device=="esp32")&&options.value("espIde",0.)==1;
    auto firmwareBytes=descriptor.firmwareBytes;
    if(espUpload)
    {
        const double capacity=options.value("flashBytes",double(descriptor.firmwareBytes));
        if(!std::isfinite(capacity)||capacity<262144||capacity>MAX_MEMORY_BYTES||std::floor(capacity)!=capacity)
            throw std::runtime_error("Invalid ESP flash capacity");
        firmwareBytes=std::size_t(capacity);
        if(firmwareBytes&(firmwareBytes-1))throw std::runtime_error("Invalid ESP flash capacity");
    }
    const auto firmware=component.resources.find(descriptor.firmwareResource);
    bool saved=false;
    if(arduinoUpload||espUpload)
        saved=LoadArduinoFirmware(ArduinoFirmwarePath(component.projectDirectory,
            component.identity.empty()?component.reference:component.identity),config.firmware,firmwareBytes);
    options["waitForUpload"]=(arduinoUpload||espUpload)&&!saved&&(firmware==component.resources.end()||firmware->second.path.empty());
    config.optionsJson=options.dump();
    if( descriptor.firmwareBytes && !saved )
    {
        if(descriptor.device=="esp8266"||descriptor.device=="esp32")
        {
            const double capacity=options.value("flashBytes",double(descriptor.firmwareBytes));
            if(!std::isfinite(capacity)||capacity<262144||capacity>MAX_MEMORY_BYTES||std::floor(capacity)!=capacity
                ||(std::size_t(capacity)&(std::size_t(capacity)-1)))
                throw std::runtime_error("Invalid ESP flash capacity");
            if(firmware==component.resources.end()||firmware->second.path.empty())
            {
                if(!espUpload)throw std::runtime_error("Choose ESP firmware or enable the IDE serial connection for "+component.reference);
                config.firmware.assign(std::size_t(capacity),255);
            }
            else
            {
                auto path=fs::u8path(firmware->second.path);if(path.is_relative())path=fs::u8path(component.projectDirectory)/path;
                config.firmware=LoadEspFirmware(path,firmware->second.format,firmware->second.address,descriptor.device,std::size_t(capacity),config.optionsJson);
            }
        }
        else config.firmware = image( descriptor.firmwareResource, descriptor.firmwareBytes, !arduinoUpload, descriptor.firmwareBase );
    }
    if( descriptor.eepromBytes ) config.eeprom = image( descriptor.eepromResource, descriptor.eepromBytes, false );
    return config;
}
} // namespace CIRCUITALIVE
