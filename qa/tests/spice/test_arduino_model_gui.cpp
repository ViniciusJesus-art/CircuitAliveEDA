/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <eeschema_test_utils.h>
#include <circuitalive/model_dialog.h>
#include <circuitalive/schematic_adapter.h>
#include <circuitalive/simulation_model.h>
#include <sim/platform_runtime.h>
#include <schematic.h>
#include <sch_symbol.h>
#include <sch_screen.h>
#include <dialog_shim.h>
#include <wx/app.h>
#include <wx/frame.h>
#include <wx/grid.h>
#include <wx/checkbox.h>
#include <eeschema_settings.h>
#include <symbol_editor/symbol_editor_settings.h>
#include <settings/settings_manager.h>
#include <kiface_base.h>
#include <mock_pgm_base.h>
#include <pgm_base.h>
#include <qa_utils/wx_utils/wx_assert.h>
using namespace CIRCUITALIVE;
class ARDUINO_MODEL_APP:public wxApp
{
public: bool OnInit()override{SetExitOnFrameDelete(false);return true;}
};
wxIMPLEMENT_APP_NO_MAIN(ARDUINO_MODEL_APP);
BOOST_FIXTURE_TEST_CASE(ArduinoModelCheckboxShowsInheritedDefaultAndPreservesExplicitDisable,
                        KI_TEST::SCHEMATIC_TEST_FIXTURE)
{
    for(bool arduino:{true,false})
    {
    const auto flag=arduino?"arduino_ide":"host_connected";
    const auto file=std::filesystem::path(CIRCUITALIVE_TEST_EXAMPLES)/(arduino
        ?"06_atmega/uno_adc/uno_adc.kicad_sch":"08_host_interfaces/stm32f103_usb_cdc/stm32f103_usb_cdc.kicad_sch");
    LoadSchematic(wxFileName(wxString::FromUTF8(PathUtf8(file))));auto sheet=m_schematic->CurrentSheet();
    SCH_SYMBOL* symbol=nullptr;
    for(auto* item:sheet.LastScreen()->Items())if(item->Type()==SCH_SYMBOL_T)
        if(auto* candidate=static_cast<SCH_SYMBOL*>(item);candidate->GetLibId().GetLibItemName()==(arduino?"Arduino_UNO_R3":"USB_B_Micro"))symbol=candidate;
    BOOST_REQUIRE(symbol);
    wxFrame parent(nullptr,wxID_ANY,"Arduino model test",wxPoint(0,0),wxSize(800,600));
    parent.Show();wxYield();
    for(bool enabled:{true,false})
    {
        auto settings=ReadSymbolModelSettings(*symbol,sheet,{},file.parent_path().string());
        settings.modelFile.clear();settings.modelParameters.clear();
        if(!enabled)settings.modelParameters[flag]="0";
        bool checked=false,found=false,excluded=false;
        wxTheApp->CallAfter([&]
        {
            for(auto* window:wxTopLevelWindows)if(auto* dialog=dynamic_cast<DIALOG_SHIM*>(window);dialog&&dialog->IsShown())
            {
                std::function<wxGrid*(wxWindow*)> grid=[&](wxWindow* parent)->wxGrid*
                {if(auto* result=dynamic_cast<wxGrid*>(parent))return result;for(auto* child:parent->GetChildren())if(auto* result=grid(child))return result;return nullptr;};
                if(auto* parameters=grid(dialog))
                {
                    found=true;checked=parameters->GetCellValue(0,1)=="1";
                    BOOST_TEST_MESSAGE("Model "<<flag<<" enabled="<<enabled<<" checked="<<checked<<" label="<<parameters->GetCellValue(0,0));
                    if(checked!=enabled){dialog->EndQuasiModal(wxID_CANCEL);return;}
                    if(!arduino)
                    {
                        BOOST_CHECK_EQUAL(parameters->GetRowSize(1),0);
                        std::function<wxCheckBox*(wxWindow*)> advanced=[&](wxWindow* parent)->wxCheckBox*
                        {
                            if(auto* box=dynamic_cast<wxCheckBox*>(parent);box&&box->GetLabel()=="Show advanced connection settings")return box;
                            for(auto* child:parent->GetChildren())if(auto* box=advanced(child))return box;
                            return nullptr;
                        };
                        auto* box=advanced(dialog);BOOST_REQUIRE(box);box->SetValue(true);
                        wxCommandEvent show(wxEVT_CHECKBOX,box->GetId());box->GetEventHandler()->ProcessEvent(show);
                        BOOST_CHECK_GT(parameters->GetRowSize(1),0);
                    }
                    wxCommandEvent ok(wxEVT_BUTTON,wxID_OK);dialog->GetEventHandler()->ProcessEvent(ok);return;
                }
            }
        });
        BOOST_REQUIRE(EditSimulationModel(&parent,settings,excluded,*symbol));
        BOOST_REQUIRE(found);BOOST_CHECK_EQUAL(checked,enabled);
        BOOST_CHECK_EQUAL(settings.modelParameters.at(flag),enabled?"1":"0");
    }
    }
}


bool InitTests()
{
    auto* settings=new EESCHEMA_SETTINGS;Kiface().InitSettings(settings);
    Pgm().GetSettingsManager().RegisterSettings(settings,false);
    Pgm().GetSettingsManager().RegisterSettings(new SYMBOL_EDITOR_SETTINGS,false);
    Pgm().GetSettingsManager().Load();Pgm().GetSettingsManager().LoadProject("");
    return true;
}
int main(int argc,char** argv)
{
    KI_TEST::SetMockConfigDir();SetPgm(new MOCK_PGM_BASE());
    if(!wxEntryStart(argc,argv))return 1;
    if(!wxTheApp->CallOnInit()){wxEntryCleanup();return 1;}
    Pgm().InitPgm(true,true,true);wxSetAssertHandler(&KI_TEST::wxAssertThrower);
    const auto result=boost::unit_test::unit_test_main(&InitTests,argc,argv);
    Pgm().Destroy();wxTheApp->OnExit();wxEntryCleanup();return result;
}
