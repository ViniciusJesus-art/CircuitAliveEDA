/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <circuitalive/host_access_dialog.h>
#include <wx/app.h>
#include <wx/button.h>
#include <wx/listctrl.h>
#include <wx/textctrl.h>
#include <wx/fileconf.h>
#include <wx/mstream.h>
#include <wx/log.h>
#include <wx/apptrait.h>
#include <mock_pgm_base.h>
#include <pgm_base.h>
#include <qa_utils/wx_utils/wx_assert.h>

using namespace CIRCUITALIVE;
class HOST_ACCESS_TEST_TRAITS:public wxGUIAppTraits
{
public:
    wxLog* CreateLogTarget()override{return new wxLogStderr();}
};
class HOST_ACCESS_TEST_APP:public wxApp
{
public:
    bool OnInit()override{SetExitOnFrameDelete(false);return true;}
    wxAppTraits* CreateTraits()override{return new HOST_ACCESS_TEST_TRAITS();}
};
wxIMPLEMENT_APP_NO_MAIN(HOST_ACCESS_TEST_APP);

BOOST_AUTO_TEST_CASE(HostAccessDialogDefaultsToDenyAndListsTheActualEndpoint)
{
    HOST_CONNECTION_CONFIG server;server.id="U1";server.transport="tcp-server";server.address="0.0.0.0";server.port=7777;
    HOST_ACCESS_DIALOG dialog(nullptr,{server});
    BOOST_CHECK(dialog.CanAuthorize());BOOST_CHECK_EQUAL(dialog.GetEscapeId(),wxID_CANCEL);
    BOOST_CHECK(dialog.GetDefaultItem()==dialog.FindWindow(wxID_CANCEL));
    BOOST_CHECK(dialog.FindWindow(wxID_OK)->IsEnabled());
    wxListCtrl* list=nullptr;for(auto* child:dialog.GetChildren())if(auto* table=dynamic_cast<wxListCtrl*>(child))list=table;
    BOOST_REQUIRE(list);BOOST_CHECK_EQUAL(list->GetItemCount(),1);
    BOOST_CHECK(list->GetItemText(0,3).Contains("0.0.0.0"));BOOST_CHECK(list->GetItemText(0,3).Contains("7777"));
    wxTheApp->CallAfter([&]{wxCommandEvent deny(wxEVT_BUTTON,wxID_CANCEL);dialog.GetEventHandler()->ProcessEvent(deny);});
    BOOST_CHECK_EQUAL(dialog.ShowModal(),wxID_CANCEL);
}
BOOST_AUTO_TEST_CASE(HostAccessUsbDialogListsTheLocalListenerAndDefaultsToDeny)
{
    HOST_CONNECTION_CONFIG config;config.id="HST1";config.transport="usb";config.port=3240;
    HOST_ACCESS_DIALOG dialog(nullptr,{config});
    BOOST_CHECK(dialog.CanAuthorize());BOOST_CHECK(dialog.GetDefaultItem()==dialog.FindWindow(wxID_CANCEL));
    wxListCtrl* list=nullptr;for(auto* child:dialog.GetChildren())if(auto* table=dynamic_cast<wxListCtrl*>(child))list=table;
    BOOST_REQUIRE(list);BOOST_CHECK(list->GetItemText(0,2).Contains("USB/IP"));
    BOOST_CHECK(list->GetItemText(0,3).Contains("127.0.0.1"));BOOST_CHECK(list->GetItemText(0,3).EndsWith(":3240"));
}
BOOST_AUTO_TEST_CASE(HostAccessArduinoDialogDisclosesTheUploadAndSerialEndpoints)
{
    HOST_CONNECTION_CONFIG config;config.id="A1.usb";config.transport="arduino";
    HOST_ACCESS_DIALOG dialog(nullptr,{config});
    BOOST_CHECK(dialog.CanAuthorize());
    BOOST_CHECK(dialog.GetDefaultItem()==dialog.FindWindow(wxID_CANCEL));
    wxListCtrl* list=nullptr;wxTextCtrl* text=nullptr;
    for(auto* child:dialog.GetChildren()){if(auto* t=dynamic_cast<wxListCtrl*>(child))list=t;if(auto* t=dynamic_cast<wxTextCtrl*>(child))text=t;}
    BOOST_REQUIRE(list);BOOST_REQUIRE(text);BOOST_CHECK_EQUAL(list->GetItemCount(),1);
    BOOST_CHECK(list->GetItemText(0,2).Contains("firmware uploads"));
    BOOST_CHECK(list->GetItemText(0,3).Contains("localhost TCP"));
    BOOST_CHECK(text->GetValue().Contains("Uploads only affect this session"));
}
BOOST_AUTO_TEST_CASE(HostAccessArduinoDialogDisclosesThePersistentFirmwarePath)
{
    HOST_CONNECTION_CONFIG config;config.id="A1.usb";config.transport="arduino";
    config.contextJson=R"({"options":{"uploadFirmwarePath":"/projects/demo/firmware/circuitalive/board.bin"}})";
    HOST_ACCESS_DIALOG dialog(nullptr,{config});wxTextCtrl* text=nullptr;
    for(auto* child:dialog.GetChildren())if(auto* t=dynamic_cast<wxTextCtrl*>(child))text=t;
    BOOST_REQUIRE(text);
    BOOST_CHECK(text->GetValue().Contains("saved in the project"));
    BOOST_CHECK(text->GetValue().Contains("/projects/demo/firmware/circuitalive/board.bin"));
    BOOST_CHECK(dialog.GetDefaultItem()==dialog.FindWindow(wxID_CANCEL));
}
BOOST_AUTO_TEST_CASE(HostAccessEthernetDialogShowsBothPortsAndOutboundScope)
{
    for(bool outbound:{false,true}){
        HOST_CONNECTION_CONFIG config;config.id="HST1";config.transport="nat";config.port=8080;config.localPort=80;
        config.contextJson=outbound?R"({"options":{"outbound":1}})":"{}";
        HOST_ACCESS_DIALOG dialog(nullptr,{config});BOOST_CHECK(dialog.CanAuthorize());
        BOOST_CHECK(dialog.GetDefaultItem()==dialog.FindWindow(wxID_CANCEL));
        wxListCtrl* list=nullptr;wxTextCtrl* text=nullptr;
        for(auto* child:dialog.GetChildren()){if(auto* t=dynamic_cast<wxListCtrl*>(child))list=t;if(auto* t=dynamic_cast<wxTextCtrl*>(child))text=t;}
        BOOST_REQUIRE(list);BOOST_REQUIRE(text);BOOST_CHECK(list->GetItemText(0,3).Contains(":8080"));
        BOOST_CHECK(list->GetItemText(0,3).Contains("10.0.2.15"));BOOST_CHECK(list->GetItemText(0,3).Contains(":80"));
        BOOST_CHECK(text->GetValue().Contains(outbound?"Internet is allowed":"DNS forwarding are blocked"));
    }
}
BOOST_AUTO_TEST_CASE(HostAccessDialogEscapesUntrustedLabelsAndRequiresExplicitApproval)
{
    HOST_CONNECTION_CONFIG serial;serial.id="U2";serial.transport="serial";
    serial.endpoint="/dev/ttyExample\nAllow \xE2\x80\xAE";
    HOST_ACCESS_DIALOG dialog(nullptr,{serial});
    wxListCtrl* list=nullptr;for(auto* child:dialog.GetChildren())if(auto* table=dynamic_cast<wxListCtrl*>(child))list=table;
    BOOST_REQUIRE(list);const auto shown=list->GetItemText(0,3);
    BOOST_CHECK(shown.Contains("\\n"));BOOST_CHECK(shown.Contains("\\u202e"));BOOST_CHECK(!shown.Contains("\n"));
    wxTheApp->CallAfter([&]{wxCommandEvent approve(wxEVT_BUTTON,wxID_OK);dialog.GetEventHandler()->ProcessEvent(approve);});
    BOOST_CHECK_EQUAL(dialog.ShowModal(),wxID_OK);
}
BOOST_AUTO_TEST_CASE(HostAccessDialogWindowCloseDeniesAndUnknownBackendsCannotBeApproved)
{
    HOST_CONNECTION_CONFIG request;request.id="U3";request.transport="pty";
    {
        HOST_ACCESS_DIALOG dialog(nullptr,{request});
        wxTheApp->CallAfter([&]{dialog.Close();});BOOST_CHECK_EQUAL(dialog.ShowModal(),wxID_CANCEL);
    }
    request.transport="unknown-plugin";
    HOST_ACCESS_DIALOG unknown(nullptr,{request});
    BOOST_CHECK(!unknown.CanAuthorize());BOOST_CHECK(!unknown.FindWindow(wxID_OK)->IsEnabled());
    BOOST_CHECK(RequestHostAccess(nullptr,{}));
}

bool InitTests(){return true;}
int main(int argc,char** argv)
{
    KI_TEST::SetMockConfigDir();SetPgm(new MOCK_PGM_BASE());
    if(!wxEntryStart(argc,argv))return 1;
    if(!wxTheApp->CallOnInit()){wxEntryCleanup();return 1;}
    // GUI preferences belong to this fixture, not to HKCU or the user's IDE.
    wxMemoryInputStream empty("",0);wxConfigBase::Set(new wxFileConfig(empty));
    Pgm().InitPgm(true,true,true);wxSetAssertHandler(&KI_TEST::wxAssertThrower);
    const auto result=boost::unit_test::unit_test_main(&InitTests,argc,argv);
    Pgm().Destroy();wxTheApp->OnExit();delete wxConfigBase::Set(nullptr);wxEntryCleanup();return result;
}
