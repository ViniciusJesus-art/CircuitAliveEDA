/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "arduino_setup_dialog.h"
#include "arduino_integration.h"
#include "session_runner.h"
#include <sim/platform_runtime.h>
#include <wx/dirdlg.h>
#include <wx/msgdlg.h>
#include <wx/progdlg.h>
#include <wx/stdpaths.h>
#include <future>
#include <atomic>

namespace CIRCUITALIVE
{
bool EnsureArduinoIntegration(wxWindow* parent,bool showSuccess)
{
    const auto home=std::filesystem::u8path(wxGetHomeDir().ToStdString(wxConvUTF8));
    const auto application=ExecutablePath();
    auto source=application.parent_path().parent_path()/"share"/"circuitalive"/"arduino"/"avr";
    auto ancestor=application.parent_path();
    for(unsigned i=0;i<6&&!std::filesystem::exists(source/"boards.txt");++i)
    {source=ancestor/"simulation"/"arduino"/"avr";ancestor=ancestor.parent_path();}
    auto helper=std::filesystem::u8path(FindSessionWorker(PathUtf8(application))).parent_path()/ARDUINO_DISCOVERY_NAME;
    ancestor=application.parent_path();
    for(unsigned i=0;i<6&&!std::filesystem::is_regular_file(helper);++i)
    {helper=ancestor/"eeschema"/"sim"/ARDUINO_DISCOVERY_NAME;ancestor=ancestor.parent_path();}
    std::atomic<unsigned> stage=0;
    bool canceled=false;
    auto run=[&](auto task)
    {
        auto future=std::async(std::launch::async,std::move(task));
        wxProgressDialog progress(_("Arduino IDE integration"),_("Looking for the Arduino IDE sketchbook…"),100,parent,
            wxPD_APP_MODAL|wxPD_AUTO_HIDE|wxPD_CAN_ABORT|wxPD_ELAPSED_TIME);
        while(future.wait_for(std::chrono::milliseconds(20))!=std::future_status::ready)
        {
            const auto message=stage.load()==0?_("Looking for the Arduino IDE sketchbook…"):
                stage.load()==1?_("Checking the installed Arduino integration…"):
                _("Installing Arduino board discovery, upload and Serial Monitor…");
            if(!progress.Pulse(message))canceled=true;
        }
        auto result=future.get();
        if(canceled)return decltype(result){};
        progress.Update(100,_("Arduino IDE integration is ready."));
        return result;
    };
    auto sketchbook=run([&]{return FindArduinoSketchbook(home);});
    if(canceled)return false;
    if(sketchbook.empty())
    {
        wxDirDialog folder(parent,_("Arduino IDE folder was not detected. Select the Sketchbook location shown in Arduino IDE Preferences, not the circuit project or firmware folder."),wxEmptyString,wxDD_DEFAULT_STYLE|wxDD_DIR_MUST_EXIST);
        if(folder.ShowModal()!=wxID_OK)return false;
        sketchbook=std::filesystem::u8path(folder.GetPath().ToStdString(wxConvUTF8));
    }
    stage=1;
    const auto result=run([&]
    {
        bool installed=ArduinoIntegrationCurrent(sketchbook,source,helper);
        if(!installed){stage=2;InstallArduinoIntegration(sketchbook,source,helper);}
        for(const auto& data:FindArduinoDataDirectories(home))
            if(!EspArduinoIntegrationCurrent(data,helper))
            {stage=2;InstallEspArduinoIntegration(data,helper);installed=false;}
        RememberArduinoSketchbook(home,sketchbook);
        return installed?1:2;
    });
    if(!result)return false;
    if(result==2||showSuccess)
        wxMessageBox(_("IDE integration is installed. Restart Arduino IDE if it is open. For ESP, install the official ESP8266/ESP32 core through Boards Manager and select your normal board and its CircuitAlive port. For AVR, select the matching CircuitAlive board; Arduino AVR Boards must also be installed."),_("Arduino IDE"),wxOK|wxICON_INFORMATION,parent);
    return true;
}
}
