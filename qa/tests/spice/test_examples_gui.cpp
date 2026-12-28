/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <circuitalive/examples.h>
#include <sim/platform_runtime.h>
#include <nlohmann/json.hpp>
#include <wx/app.h>
#include <wx/frame.h>
#include <wx/menu.h>
#include <wx/utils.h>
#include <fstream>
#include <memory>

using namespace CIRCUITALIVE;
namespace fs = std::filesystem;

BOOST_AUTO_TEST_CASE(ExamplesCatalogIncludesLocalizedReadyProjectsAndExplicitUsbDiagnostic)
{
    const auto root=fs::path(CIRCUITALIVE_TEST_EXAMPLES);
    const auto en=LoadExamples(root,"en"),pt=LoadExamples(root,"pt-BR");
    BOOST_REQUIRE_GE(en.size(),33);BOOST_REQUIRE_EQUAL(pt.size(),en.size());
    unsigned external=0,diagnostic=0;bool arduino=false;
    for(std::size_t i=0;i<en.size();++i)
    {
        BOOST_CHECK(fs::is_regular_file(en[i].project));BOOST_CHECK(fs::is_regular_file(en[i].schematic));
        BOOST_CHECK(fs::is_regular_file(en[i].readme));BOOST_CHECK_EQUAL(en[i].id,pt[i].id);
        BOOST_CHECK(en[i].project==pt[i].project);
        external+=en[i].externalAccess;diagnostic+=en[i].diagnostic;
        if(en[i].id=="usb_diagnostico")BOOST_CHECK(en[i].diagnostic);
        if(en[i].id=="arduino_ide")
        {arduino=true;BOOST_CHECK(en[i].externalAccess);BOOST_CHECK(!en[i].diagnostic);}
    }
    BOOST_CHECK_GE(external,9);BOOST_CHECK_GE(diagnostic,1);BOOST_CHECK(arduino);
    BOOST_CHECK_NE(en.front().title,pt.front().title);
}

BOOST_AUTO_TEST_CASE(ExamplesCatalogRejectsPathsOutsideTheInstalledCollection)
{
    const auto directory=fs::temp_directory_path()/("ca-examples-"+std::to_string(ProcessId()));
    fs::create_directories(directory);
    struct CLEANUP{fs::path path;~CLEANUP(){std::error_code e;fs::remove_all(path,e);}} cleanup{directory};
    const auto source=fs::path(CIRCUITALIVE_TEST_EXAMPLES);
    std::ifstream input(source/"catalog.json");auto json=nlohmann::json::parse(input);
    json["examples"]=nlohmann::json::array({json["examples"][0]});
    const auto& example=json["examples"][0];
    for(const auto* key:{"project","schematic","readme"})
    {
        const fs::path relative=example[key].get<std::string>();
        fs::create_directories((directory/relative).parent_path());
        fs::copy_file(source/relative,directory/relative,fs::copy_options::overwrite_existing);
    }
    auto save=[&]{std::ofstream(directory/"catalog.json")<<json.dump();};save();
    BOOST_REQUIRE_EQUAL(LoadExamples(directory).size(),1);
    const auto original=json["examples"][0]["project"];
    json["examples"][0]["project"]="../outside.kicad_pro";save();
    BOOST_CHECK_THROW(LoadExamples(directory),std::runtime_error);
    json["examples"][0]["project"]=fs::absolute(source/original.get<std::string>()).string();save();
    BOOST_CHECK_THROW(LoadExamples(directory),std::runtime_error);
    json["examples"][0]["project"]=original;json["examples"].push_back(json["examples"][0]);save();
    BOOST_CHECK_THROW(LoadExamples(directory),std::runtime_error);
}

BOOST_AUTO_TEST_CASE(ExamplesDiscoveryUsesOnlyNewFeatureInsideTheInstalledDemos)
{
    const auto directory=fs::temp_directory_path()/("ca-example-demos-"+std::to_string(ProcessId()));
    const auto data=directory/"share/kicad", root=data/"demos/simulation/New-Feature";
    fs::create_directories(root);
    struct CLEANUP
    {
        fs::path path;
        wxString stock,override;
        bool hadStock=wxGetEnv("KICAD_STOCK_DATA_HOME",&stock);
        bool hadOverride=wxGetEnv("CIRCUITALIVE_EXAMPLES_DIR",&override);
        ~CLEANUP()
        {
            if(hadStock)wxSetEnv("KICAD_STOCK_DATA_HOME",stock);else wxUnsetEnv("KICAD_STOCK_DATA_HOME");
            if(hadOverride)wxSetEnv("CIRCUITALIVE_EXAMPLES_DIR",override);else wxUnsetEnv("CIRCUITALIVE_EXAMPLES_DIR");
            std::error_code error;fs::remove_all(path,error);
        }
    } cleanup{directory};
    const fs::path source=CIRCUITALIVE_TEST_EXAMPLES;
    std::ifstream input(source/"catalog.json");auto json=nlohmann::json::parse(input);
    json["examples"]=nlohmann::json::array({json["examples"][0]});
    for(const auto* key:{"project","schematic","readme"})
    {
        const fs::path relative=json["examples"][0][key].get<std::string>();
        fs::create_directories((root/relative).parent_path());fs::copy_file(source/relative,root/relative);
    }
    std::ofstream(root/"catalog.json")<<json.dump();
    // A sibling demo and its catalog are outside the new menu's collection.
    const auto sibling=data/"demos/simulation/other-demo";fs::create_directories(sibling);
    std::ofstream(sibling/"catalog.json")<<"invalid unrelated catalog";
    std::ofstream(sibling/"other.kicad_pro")<<"{}";
    wxUnsetEnv("CIRCUITALIVE_EXAMPLES_DIR");
    wxSetEnv("KICAD_STOCK_DATA_HOME",wxString::FromUTF8(data.generic_string()));
    BOOST_CHECK(fs::equivalent(ExamplesDirectory(),root));
    BOOST_CHECK_EQUAL(LoadExamples(ExamplesDirectory()).size(),1);
    wxFrame frame(nullptr,wxID_ANY,"New Feature discovery");
    std::unique_ptr<wxMenu> menu(CreateExamplesMenu(&frame,[](const auto&){}));
    BOOST_REQUIRE_EQUAL(menu->GetMenuItemCount(),1);
    auto* category=menu->FindItemByPosition(0)->GetSubMenu();BOOST_REQUIRE(category);
    BOOST_CHECK_EQUAL(category->GetMenuItemCount(),1);
}

BOOST_AUTO_TEST_CASE(ExamplesMenuOpensOnlyAfterExplicitSelectionAndDoesNotCopyProjects)
{
    wxFrame frame(nullptr,wxID_ANY,"Examples test");unsigned opened=0;fs::path project;
    const fs::path root=CIRCUITALIVE_TEST_EXAMPLES;
    std::unique_ptr<wxMenu> menu(CreateExamplesMenu(&frame,[&](const auto& entry){++opened;project=entry.project;},root));
    BOOST_REQUIRE_EQUAL(menu->GetMenuItemCount(),10);
    auto* area=menu->FindItemByPosition(0)->GetSubMenu();BOOST_REQUIRE(area);
    BOOST_CHECK_EQUAL(opened,0);
    wxCommandEvent select(wxEVT_MENU,area->FindItemByPosition(0)->GetId());area->ProcessEvent(select);
    BOOST_CHECK_EQUAL(opened,0);wxTheApp->ProcessPendingEvents();
    BOOST_CHECK_EQUAL(opened,1);BOOST_CHECK(project==LoadExamples(root).front().project);
    std::unique_ptr<wxMenu> missing(CreateExamplesMenu(&frame,[&](const auto&){++opened;},root/"missing"));
    BOOST_REQUIRE_EQUAL(missing->GetMenuItemCount(),1);
    BOOST_CHECK(!missing->FindItemByPosition(0)->IsEnabled());BOOST_CHECK_EQUAL(opened,1);
}
