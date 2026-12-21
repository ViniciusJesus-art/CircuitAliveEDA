/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <circuitalive/arduino_setup_dialog.h>
#include <circuitalive/arduino_integration.h>
#include <sim/platform_runtime.h>
#include <wx/modalhook.h>
#include <wx/dirdlg.h>
#include <wx/msgdlg.h>
#include <wx/utils.h>
#include <fstream>
#include <random>

using namespace CIRCUITALIVE;
namespace
{
struct ISOLATED_ARDUINO_HOME
{
    std::filesystem::path root=std::filesystem::temp_directory_path()/
        ("circuitalive-arduino-gui-"+std::to_string(ProcessId())+"-"+std::to_string(std::random_device{}()));
    wxString original;
    bool hadHome=wxGetEnv("HOME",&original);
    ISOLATED_ARDUINO_HOME()
    {
        if(!std::filesystem::create_directory(root))throw std::runtime_error("Test directory collision");
        wxSetEnv("HOME",wxString::FromUTF8(PathUtf8(root)));
    }
    ~ISOLATED_ARDUINO_HOME()
    {
        if(hadHome)wxSetEnv("HOME",original);else wxUnsetEnv("HOME");
        std::error_code error;std::filesystem::remove_all(root,error);
    }
};
class SETUP_DIALOG_HOOK : public wxModalDialogHook
{
public:
    unsigned messages=0,folders=0;
    int Enter(wxDialog* dialog) override
    {
        if(dynamic_cast<wxDirDialog*>(dialog)){++folders;return wxID_CANCEL;}
        if(dynamic_cast<wxMessageDialog*>(dialog)){++messages;return wxID_OK;}
        return wxID_NONE;
    }
};
}
#ifndef _WIN32
BOOST_FIXTURE_TEST_CASE(ArduinoFirstPlaySetupIsInstalledOnceAndReusedWithoutFolderPrompts,ISOLATED_ARDUINO_HOME)
{
    BOOST_REQUIRE_EQUAL(wxGetHomeDir().ToStdString(wxConvUTF8),PathUtf8(root));
    const auto book=root/"My Arduino sketches";
    std::filesystem::create_directory(book);std::filesystem::create_directory(root/".arduinoIDE");
    std::ofstream(root/".arduinoIDE/arduino-cli.yaml")<<"directories:\n  user: '"<<PathUtf8(book)<<"'\n";
    SETUP_DIALOG_HOOK hook;hook.Register();
    BOOST_CHECK(EnsureArduinoIntegration(nullptr));
    BOOST_CHECK_EQUAL(hook.folders,0);BOOST_CHECK_EQUAL(hook.messages,1);
    BOOST_CHECK(std::filesystem::exists(book/"hardware/circuitalive/avr/tools/circuitalive-arduino-discovery"));
    BOOST_CHECK(std::filesystem::exists(root/".circuitalive/arduino-integration.json"));
    // Reopening with no IDE config uses the persisted manual/automatic choice.
    std::filesystem::remove(root/".arduinoIDE/arduino-cli.yaml");
    BOOST_CHECK(EnsureArduinoIntegration(nullptr));
    BOOST_CHECK_EQUAL(hook.folders,0);BOOST_CHECK_EQUAL(hook.messages,1);
    hook.Unregister();
}
BOOST_FIXTURE_TEST_CASE(ArduinoMissingSketchbookExplainsFolderSelectionAndAllowsCancel,ISOLATED_ARDUINO_HOME)
{
    SETUP_DIALOG_HOOK hook;hook.Register();
    BOOST_CHECK(!EnsureArduinoIntegration(nullptr));
    BOOST_CHECK_EQUAL(hook.folders,1);BOOST_CHECK_EQUAL(hook.messages,0);
    BOOST_CHECK(!std::filesystem::exists(root/".circuitalive/arduino-integration.json"));
    hook.Unregister();
}
#endif
