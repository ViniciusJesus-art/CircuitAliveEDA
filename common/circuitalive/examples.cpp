/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <circuitalive/examples.h>
#include <nlohmann/json.hpp>
#include <paths.h>
#include <pgm_base.h>
#include <wx/menu.h>
#include <wx/weakref.h>
#include <wx/window.h>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>

namespace CIRCUITALIVE
{
namespace fs = std::filesystem;
namespace
{
fs::path Path( const wxString& value ) { return fs::u8path( value.ToStdString( wxConvUTF8 ) ); }
wxString W( const std::string& value ) { return wxString::FromUTF8( value ); }
std::string Localized( const nlohmann::json& value, const std::string& language )
{
    return value.at( language.starts_with( "pt" ) ? "pt_BR" : "en" ).get<std::string>();
}
fs::path ContainedFile( const fs::path& root, const std::string& name, const char* extension )
{
    const auto relative = fs::u8path( name );
    if( relative.empty() || relative.is_absolute() || relative.has_root_name()
        || name.find( '\\' ) != std::string::npos || name.find( '\0' ) != std::string::npos )
        throw std::runtime_error( "Invalid example file path" );
    for( const auto& part : relative )
        if( part == ".." ) throw std::runtime_error( "Example file escapes its collection" );
    const auto path = fs::canonical( root / relative );
    const auto contained = path.lexically_relative( root );
    if( contained.empty() || *contained.begin() == ".." || !fs::is_regular_file( path )
        || path.extension() != extension )
        throw std::runtime_error( "Missing or invalid example file: " + name );
    return path;
}
}

fs::path ExamplesDirectory()
{
    if( const char* value = std::getenv( "CIRCUITALIVE_EXAMPLES_DIR" ); value && *value )
        return fs::u8path( value );
    const std::vector<fs::path> directories = {
        Path( PATHS::GetStockDemosPath() ) / "simulation/New-Feature",
        Path( PATHS::GetExecutablePath() ) / "../share/kicad/demos/simulation/New-Feature",
        fs::u8path( CIRCUITALIVE_SOURCE_EXAMPLES )
    };
    for( const auto& directory : directories )
        if( fs::is_regular_file( directory / "catalog.json" ) ) return directory;
    return {};
}

std::vector<EXAMPLE_PROJECT> LoadExamples( const fs::path& directory, const std::string& language )
{
    if( directory.empty() ) throw std::runtime_error( "Example collection is not installed" );
    const auto root = fs::canonical( directory );
    const auto manifest = root / "catalog.json";
    if( fs::file_size( manifest ) > 1024 * 1024 ) throw std::runtime_error( "Oversized example catalog" );
    std::ifstream input( manifest );
    const auto json = nlohmann::json::parse( input );
    if( json.at( "schema_version" ) != 1 || !json.at( "examples" ).is_array()
        || json.at( "examples" ).size() > 200 ) throw std::runtime_error( "Invalid example catalog" );
    std::map<std::string, std::string> areas;
    for( const auto& category : json.at( "categories" ) )
        if( !areas.emplace( category.at( "id" ), Localized( category.at( "name" ), language ) ).second )
            throw std::runtime_error( "Duplicate example category" );
    std::set<std::string> ids;
    std::vector<EXAMPLE_PROJECT> examples;
    for( const auto& item : json.at( "examples" ) )
    {
        EXAMPLE_PROJECT example;
        example.id = item.at( "id" );
        if( example.id.empty() || !ids.insert( example.id ).second )
            throw std::runtime_error( "Invalid or duplicate example ID" );
        example.area = areas.at( item.at( "category" ).get<std::string>() );
        example.title = Localized( item.at( "title" ), language );
        example.description = Localized( item.at( "description" ), language );
        example.project = ContainedFile( root, item.at( "project" ), ".kicad_pro" );
        example.schematic = ContainedFile( root, item.at( "schematic" ), ".kicad_sch" );
        example.readme = ContainedFile( root, item.at( "readme" ), ".md" );
        example.externalAccess = item.at( "host_access" );
        const auto status = item.at( "status" ).get<std::string>();
        if( status != "ready" && status != "diagnostic" ) throw std::runtime_error( "Invalid example status" );
        example.diagnostic = status == "diagnostic";
        if( example.project.parent_path() != example.schematic.parent_path()
            || example.project.stem() != example.schematic.stem() )
            throw std::runtime_error( "Example schematic and project must share a basename" );
        examples.push_back( std::move( example ) );
    }
    return examples;
}

wxMenu* CreateExamplesMenu( wxWindow* parent, std::function<void( const EXAMPLE_PROJECT& )> open,
                            const fs::path& directory )
{
    auto* menu = new wxMenu;
    try
    {
        const auto examples = LoadExamples( directory.empty() ? ExamplesDirectory() : directory,
                                            Pgm().GetLanguageTag().ToStdString() );
        std::map<std::string, wxMenu*> areas;
        for( const auto& example : examples )
        {
            if( !areas.contains( example.area ) )
            {
                auto* area = new wxMenu;
                wxString label = W( example.area ); label.Replace( "&", "&&" );
                menu->AppendSubMenu( area, label ); areas.emplace( example.area, area );
            }
            auto* area = areas.at( example.area );
            const int id = wxWindow::NewControlId();
            wxString title = W( example.title ); title.Replace( "&", "&&" );
            area->Append( id, title, W( example.description ) );
            area->Bind( wxEVT_MENU, [parent = wxWeakRef<wxWindow>( parent ), open, example]( wxCommandEvent& )
            {
                // Loading a project rebuilds its menus. Finish dispatch first.
                if( parent ) parent->CallAfter( [parent, open, example] { if( parent ) open( example ); } );
            }, id );
        }
    }
    catch( const std::exception& error )
    {
        menu->Append( wxID_ANY, _( "Examples unavailable" ), W( error.what() ) )->Enable( false );
    }
    return menu;
}
}
