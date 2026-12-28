/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "host_access_dialog.h"

#include <nlohmann/json.hpp>
#include <wx/button.h>
#include <wx/listctrl.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

namespace CIRCUITALIVE
{
namespace
{
wxString Literal( const std::string& text )
{
    // Escape controls and bidi characters supplied by an untrusted schematic.
    // Display the exact value, rather than letting it impersonate dialog text.
    return wxString::FromUTF8( nlohmann::json( text ).dump( -1, ' ', true ) );
}
}

HOST_ACCESS_DIALOG::HOST_ACCESS_DIALOG( wxWindow* parent,
        const std::vector<HOST_CONNECTION_CONFIG>& requests ) :
        DIALOG_SHIM( parent, wxID_ANY, _( "Authorize external connections" ),
                     wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER )
{
    // Connection details and consent must never be restored from project-local
    // dialog state. In particular, do not restore a stale read-only summary.
    OptOut(this);
    auto* layout = new wxBoxSizer( wxVERTICAL );
    auto* explanation = new wxStaticText( this, wxID_ANY,
        _( "This schematic requests access to real interfaces on your computer. Review every connection before allowing the simulation to start. Only authorize schematics and firmware you trust." ) );
    explanation->Wrap( FromDIP( 800 ) );
    layout->Add( explanation, 0, wxEXPAND | wxALL, FromDIP( 12 ) );
    auto* table = new wxListCtrl( this, wxID_ANY, wxDefaultPosition, FromDIP( wxSize( 850, 180 ) ),
                                  wxLC_REPORT | wxLC_SINGLE_SEL );
    table->InsertColumn( 0, _( "Component" ), wxLIST_FORMAT_LEFT, FromDIP( 110 ) );
    table->InsertColumn( 1, _( "Transport" ), wxLIST_FORMAT_LEFT, FromDIP( 110 ) );
    table->InsertColumn( 2, _( "Requested operation" ), wxLIST_FORMAT_LEFT, FromDIP( 270 ) );
    table->InsertColumn( 3, _( "Host endpoint" ), wxLIST_FORMAT_LEFT, FromDIP( 310 ) );
    wxString details;
    for( std::size_t row = 0; row < requests.size(); ++row )
    {
        const auto& c = requests[row];
        wxString operation, endpoint;
        if( c.transport == "arduino" )
        {
            operation = _( "Create an Arduino IDE serial port and allow firmware uploads" );
            endpoint = _( "New PTY and an OS-assigned localhost TCP upload port" );
#ifdef _WIN32
            endpoint = _( "New localhost TCP ports for Arduino upload and Serial Monitor" );
#endif
        }
        else if( c.transport == "esp" )
        {
            operation=_("Create an ESP IDE serial port and allow esptool uploads");
            endpoint=_("OS-assigned localhost RFC2217 serial port; firmware upload and monitor");
        }
        else if( c.transport == "pty" )
        {
            operation = _( "Create a virtual serial port; read and write data" );
#ifdef _WIN32
            endpoint = _( "Unavailable: select an installed virtual COM pair" );
#else
            endpoint = _( "New /dev/pts/N port, assigned by the operating system" );
#endif
        }
        else if( c.transport == "serial" || c.transport == "virtual-com" )
        {
            operation = _( "Open the selected serial port; read and write data" );
            endpoint = Literal( c.endpoint );
        }
        else if( c.transport == "gdb" )
        {
            operation = _( "Debug simulated STM32: registers, memory and firmware download" );
            endpoint = wxString::Format( "127.0.0.1:%u", c.port );
        }
        else if( c.transport == "tcp-server" )
        {
            operation = _( "Listen for incoming TCP connections" );
            endpoint = Literal( c.address ) + wxString::Format( ":%u", c.port );
        }
        else if( c.transport == "tcp-client" || c.transport == "udp" )
        {
            operation = c.transport == "udp" ? _( "Send and receive UDP datagrams" )
                                               : _( "Connect to a TCP destination; read and write data" );
            endpoint = Literal( c.address ) + wxString::Format( ":%u", c.port );
        }
        else if( c.transport == "tap" || c.transport == "tun" )
        {
            operation = _( "Attach a network interface; send and receive packets" );
            endpoint = Literal( c.endpoint );
        }
        else if( c.transport == "nat" )
        {
            operation = _( "Forward a localhost port to the firmware Ethernet network" );
            const auto options=nlohmann::json::parse(c.contextJson).value("options",nlohmann::json::object());
            endpoint = Literal(c.address)+wxString::Format(":%u -> ",c.port)
                +Literal(options.value("guestIp",std::string("10.0.2.15")))+wxString::Format(":%u",c.localPort)
                +" ("+Literal(options.value("forwardProtocol",std::string("tcp")))+")";
        }
        else if( c.transport == "usb" )
        {
            operation = _( "Export firmware USB endpoints through a local USB/IP listener" );
            endpoint = Literal( c.address ) + wxString::Format( ":%u", c.port );
        }
        else if( c.transport == "wifi" )
        {
            operation = _( "Controller/backend unavailable in this version" );
            endpoint = Literal( c.endpoint );
        }
        else
        {
            operation = _( "Unknown transport: opening is blocked" );
            endpoint = Literal( c.endpoint );
            m_canAuthorize = false;
        }
        table->InsertItem( row, Literal( c.id ) );
        table->SetItem( row, 1, Literal( c.transport ) );
        table->SetItem( row, 2, operation );
        table->SetItem( row, 3, endpoint );
        details += Literal( c.id ) + " — " + operation + "\n" + endpoint + "\n";
        if(c.transport=="arduino"||c.transport=="esp")
        {
            details+=(c.transport=="esp"?_("Programs the simulated ESP flash at the addresses supplied by esptool and resets the MCU.")
                :_("Programs the simulated Arduino application flash and resets the MCU."))+"\n";
            const auto options=nlohmann::json::parse(c.contextJson.empty()?"{}":c.contextJson).value("options",nlohmann::json::object());
            const auto saved=options.value("uploadFirmwarePath","");
            if(!saved.empty())
                details+=_("Successful uploads are saved in the project and loaded on the next simulation.")+"\n"
                    +_("Firmware file")+": "+Literal(saved)+"\n";
            else details+=_("This circuit has no project folder. Uploads only affect this session.")+"\n";
            details+=_("Pause refuses firmware uploads and buffers serial input. Resume before uploading.")+"\n";
            details+=_("No physical programmer is opened.")+"\n";
        }
        if(c.transport=="nat"){
            const auto options=nlohmann::json::parse(c.contextJson).value("options",nlohmann::json::object());
            details+=options.value("outbound",0.)==1
                ?_("Outbound TCP/UDP and DNS access to the local network and Internet is allowed. Host loopback destinations are blocked.")+"\n"
                :_("Outbound connections and DNS forwarding are blocked. Only replies to the listed forwarding port are allowed.")+"\n";
        }
        if( c.transport == "usb" )
            details += _( "USB/IP requires an installed virtual host controller and explicit attachment. No driver is installed automatically." ) + "\n";
        if( c.transport == "tcp-client" || c.transport == "udp" )
            details += _( "Local port" ) + ": " + ( c.localPort
                ? wxString::Format( "0.0.0.0:%u", c.localPort ) : _( "Assigned automatically by the operating system" ) ) + "\n";
        if( c.transport == "tcp-server" && c.address == "0.0.0.0" )
            details += _( "This listener accepts connections on all IPv4 network interfaces, including the local network." ) + "\n";
        if( c.transport == "pty" || c.transport == "serial" || c.transport == "virtual-com" )
            details += wxString::Format( "%u baud, %u / %s / %g, %s\n", c.baud, c.dataBits,
                                          Literal( c.parity ), c.stopBits, Literal( c.flow ) );
        if( !c.contextJson.empty() )
        {
            const auto context = nlohmann::json::parse( c.contextJson );
            const auto options = context.value( "options", nlohmann::json::object() );
            const auto controller = context.value( "controller", "" );
            if( !controller.empty() ) details += _( "Wired controller" ) + ": " + Literal( controller ) + "\n";
            for( const auto* key : { "vid", "pid", "ssid", "mode" } )
                if( options.contains( key ) )
                    details += wxString::FromUTF8( key ) + ": "
                        + wxString::FromUTF8( options.at( key ).dump( -1, ' ', true ) ) + "\n";
        }
        details += c.reconnect ? _( "Automatic reconnection is allowed only to the same approved endpoint." )
                               : _( "Automatic reconnection is disabled." );
        if(!c.autoOpen && nlohmann::json::parse(c.contextJson.empty()?"{}":c.contextJson)
            .value("options",nlohmann::json::object()).value("protocol","")=="esp-at")
            details+="\n"+_("The AT module may open and close only this approved endpoint. It cannot select other destinations or ports.");
        details += "\n\n";
    }
    layout->Add( table, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP( 12 ) );
    auto* text = new wxTextCtrl( this, wxID_ANY, details, wxDefaultPosition,
        FromDIP( wxSize( 850, 170 ) ), wxTE_MULTILINE | wxTE_READONLY | wxTE_DONTWRAP );
    layout->Add( text, 1, wxEXPAND | wxALL, FromDIP( 12 ) );
    auto* lifetime = new wxStaticText( this, wxID_ANY,
        _( "Permission applies only to this run and the listed configuration. Pause keeps connections open; Stop revokes permission. Nothing is saved as trusted in the schematic. Deny cancels starting the simulation." ) );
    lifetime->Wrap( FromDIP( 800 ) );
    layout->Add( lifetime, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP( 12 ) );
    auto* buttons = new wxStdDialogButtonSizer();
    auto* allow = new wxButton( this, wxID_OK, _( "Authorize connections" ) );
    auto* deny = new wxButton( this, wxID_CANCEL, _( "Deny" ) );
    allow->Enable( m_canAuthorize );
    buttons->AddButton( allow ); buttons->AddButton( deny ); buttons->Realize();
    layout->Add( buttons, 0, wxEXPAND | wxALL, FromDIP( 12 ) );
    SetSizerAndFit( layout );
    SetMinSize( GetSize() );
    SetEscapeId( wxID_CANCEL );
    deny->SetDefault();
    deny->SetFocus();
    CentreOnParent();
}

bool RequestHostAccess( wxWindow* parent, const std::vector<HOST_CONNECTION_CONFIG>& requests )
{
    if( requests.empty() ) return true;
    HOST_ACCESS_DIALOG dialog( parent, requests );
    return dialog.ShowModal() == wxID_OK && dialog.CanAuthorize();
}
}
