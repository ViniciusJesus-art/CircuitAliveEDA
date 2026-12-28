/* Copyright (C) 2026 CircuitAliveEDA contributors. SPDX-License-Identifier: GPL-3.0-or-later */
#include "instrument_panel.h"
#include "choice_controls.h"
#include "model_i18n.h"
#include <eeschema_settings.h>
#include <paths.h>
#include <pgm_base.h>
#include <settings/settings_manager.h>
#include <widgets/wx_aui_utils.h>
#include <wx/aui/aui.h>
#include <wx/button.h>
#include <wx/listctrl.h>
#include <wx/notebook.h>
#include <wx/sizer.h>
#include <wx/scrolwin.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/tglbtn.h>
#include <wx/tooltip.h>
#include <algorithm>
#include <nlohmann/json.hpp>

namespace CIRCUITALIVE
{
INSTRUMENT_PANEL::INSTRUMENT_PANEL( wxWindow* parent, std::function<void( PROBE_KIND )> choose,
        std::function<void( double )> speed, std::function<void()> step,
        std::function<void(const std::string&)> host ) : wxPanel( parent )
{
    auto* layout = new wxBoxSizer( wxVERTICAL );
    auto* time = new wxBoxSizer( wxHORIZONTAL );
    time->Add( new wxStaticText( this, wxID_ANY, _( "Speed" ) ), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6 );
    m_speed = new CLICK_CHOICE( this );
    for( const char* label : { "1×", "0.1×", "0.01×", "0.001×" } ) m_speed->Append( wxString::FromUTF8( label ) );
    m_speed->SetSelection( 0 );
    m_speed->SetToolTip( _( "Slow the simulation to see sequential logic. This changes the playback rate, not component timing." ) );
    m_speed->Bind( wxEVT_COMBOBOX, [this, speed]( wxCommandEvent& event )
    {
        const auto index = event.GetSelection();
        if( index >= 0 && index < int( m_speedRates.size() ) ) speed( m_speedRates[index] );
    } );
    time->Add( m_speed, 1, wxRIGHT, 8 );
    m_step = new wxButton( this, wxID_ANY, _( "Step" ) );
    m_step->SetToolTip( _( "While paused, advance by the step duration configured in Real-time Simulation preferences." ) );
    m_step->Bind( wxEVT_BUTTON, [step]( wxCommandEvent& ) { step(); } );
    m_step->Disable(); time->Add( m_step );
    layout->Add( time, 0, wxEXPAND | wxALL, 6 );
    m_tabs = new wxNotebook( this, wxID_ANY );
    auto* tools = new wxScrolledWindow( m_tabs ); tools->SetScrollRate( 0, FromDIP( 10 ) );
    m_probePage = tools;
    auto* contents = new wxBoxSizer( wxVERTICAL );
    auto label = [&]( const wxString& text, int flags )
    {
        auto* control = new wxStaticText( tools, wxID_ANY, text, wxDefaultPosition,
                                         wxDefaultSize, wxST_NO_AUTORESIZE );
        control->SetMinSize( wxSize( 1, -1 ) );
        m_wrappedLabels.emplace_back( control, text );
        contents->Add( control, 0, flags, FromDIP( 8 ) );
        return control;
    };
    label( _( "Place probes on connections or in empty space" ), wxEXPAND | wxALL );
    auto* buttons = new wxGridSizer( 2, FromDIP( 6 ), FromDIP( 6 ) );
    m_measurementGrid = buttons;
    const wxString labels[] = { _( "Voltage (V)" ), _( "Current (A)" ), _( "Power (W)" ), _( "Oscilloscope" ),
                                _( "Digital 0 / 1" ), _( "PWM" ), _( "Sine wave" ), _( "Square wave" ) };
    const char* letters[] = { "V", "A", "W", "~", "0/1", "P", "~", "S" };
    for( int i = 0; i < 8; ++i )
    {
        if( i == 4 )
        {
            contents->Add( buttons, 0, wxEXPAND | wxALL, FromDIP( 8 ) );
            label( _( "Digital debug and signal sources (GND)" ), wxEXPAND | wxALL );
            buttons = new wxGridSizer( 2, FromDIP( 6 ), FromDIP( 6 ) );
            m_sourceGrid = buttons;
        }
        auto* button = new wxToggleButton( tools, wxID_ANY, labels[i], wxDefaultPosition,
                                          FromDIP( wxSize( 145, 42 ) ), wxBU_LEFT );
        const std::string svg = i >= 4
            ? "<svg xmlns='http://www.w3.org/2000/svg' width='24' height='24' viewBox='0 0 24 24'>"
              "<path d='M2 4H15L22 12L15 20H2Z' fill='" + std::string(i == 4 ? "#d82927" : "#318fd8") + "'/>"
              "<path d='" + std::string( i == 4 ? "M8 9L12 6V18M8 18H16"
                  : i == 6 ? "M4 12C6 4 9 4 11 12S16 20 18 12" : "M4 16H8V8H13V16H18" )
                  + "' stroke='white' stroke-width='1.8' fill='none'/></svg>"
            : "<svg xmlns='http://www.w3.org/2000/svg' width='24' height='24' viewBox='0 0 24 24'>"
            "<path d='M3 21L18 6M9 6H18V15' stroke='#318fd8' stroke-width='2' fill='none'/>"
            "<text x='1' y='10' font-size='10' fill='#318fd8'>" + std::string( letters[i] ) + "</text></svg>";
        button->SetBitmap( wxBitmapBundle::FromSVG( svg.c_str(), wxSize( 24, 24 ) ) );
        button->SetBitmapMargins( FromDIP( 4 ), 0 );
        button->Bind( wxEVT_TOGGLEBUTTON, [choose, i]( wxCommandEvent& ) { choose( static_cast<PROBE_KIND>( i ) ); } );
        buttons->Add( button, 1, wxEXPAND ); m_buttons.push_back( button );
    }
    contents->Add( buttons, 0, wxEXPAND | wxALL, FromDIP( 8 ) );
    tools->Bind( wxEVT_SIZE, [this]( wxSizeEvent& event )
    {
        event.Skip();
        // MSW sends size events synchronously during AUI layout. Defer our
        // reflow to avoid nesting Layout/FitInside while a pane is hidden.
        scheduleProbeLayout();
    } );
    contents->Add( new wxStaticText( tools, wxID_ANY, _( "Probe name (optional)" ) ), 0, wxLEFT | wxRIGHT | wxTOP, 8 );
    m_name = new wxTextCtrl( tools, wxID_ANY ); contents->Add( m_name, 0, wxEXPAND | wxALL, 8 );
    m_help = label( _( "Choose a probe. Click a connection to place directly, or empty space to preview; click again to place. Esc cancels." ), wxEXPAND | wxALL );
    label( _( "V and scope use the circuit reference.\nA and W insert an ideal series sensor.\nCurrent: left → right or top → bottom.\nWire power: V(reference) × I.\n\nSources drive the connected wire relative to GND.\nDuring simulation: click 0/1 to toggle; click PWM to adjust duty cycle. CLK stays at 50%.\nEsc finishes placement before interacting.\nDouble-click a probe or press E to edit its settings.\n\nComponent V / I / P: Simulation model..." ), wxEXPAND | wxALL );
    tools->SetSizer( contents ); tools->FitInside(); m_tabs->AddPage( tools, _( "Probes" ), true );
    m_measurePage = new wxPanel( m_tabs );
    auto* measurements = new wxBoxSizer( wxVERTICAL );
    m_values = new wxListCtrl( m_measurePage, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                               wxLC_REPORT | wxLC_SINGLE_SEL );
    m_values->InsertColumn( 0, _( "Name" ), wxLIST_FORMAT_LEFT, 108 );
    m_values->InsertColumn( 1, _( "Type" ), wxLIST_FORMAT_LEFT, 42 );
    m_values->InsertColumn( 2, _( "Value" ), wxLIST_FORMAT_LEFT, 140 );
    measurements->Add( m_values, 1, wxEXPAND | wxALL, 4 );
    auto* help = new wxStaticText( m_measurePage, wxID_ANY,
                                  _( "Component P: positive = absorbed, negative = delivered." ) );
    help->Wrap( 300 );
    measurements->Add( help, 0, wxALL, 6 );
    m_measurePage->SetSizer( measurements );
    m_tabs->AddPage( m_measurePage, _( "Measurements" ) );

    m_scopePage = new wxPanel( m_tabs );
    auto* scope = new wxBoxSizer( wxVERTICAL );
    m_scope = new SCOPE_PANEL( m_scopePage, m_scopePreferences, [this]()
    {
        if( auto* manager = wxAuiManager::GetManager( GetParent() ) )
        {
            auto& pane = manager->GetPane( this );
            const bool docking = pane.IsFloating();
            const int dockWidth = pane.best_size.x;
            if( docking )
                pane.Dock();
            else
                pane.Float().FloatingPosition( GetParent()->GetScreenPosition() + FromDIP( wxPoint( 40, 40 ) ) );
            manager->Update();
            if( docking && dockWidth > 0 )
                SetAuiPaneSize( *manager, pane, dockWidth, -1 );
        }
    } );
    scope->Add( m_scope, 1, wxEXPAND );
    m_scopePage->SetSizer( scope );
    m_tabs->AddPage( m_scopePage, _( "Oscilloscope" ) );
    auto* hosts=new wxPanel(m_tabs);auto* hostLayout=new wxBoxSizer(wxVERTICAL);
    for(const auto& [id,buttonLabel]:{std::pair{"host_uart",_("Place Host UART")},
        {"host_ethernet",_("Place Host Ethernet RMII")},{"host_network_uart",_("Place Host TCP / UDP")},{"host_usb",_("Place Host USB")},{"host_wifi",_("Place virtual Wi-Fi")},
        {"module_uart_host",_("Place UART serial module")},{"module_wifi_at_host",_("Place virtual Wi-Fi AT module")}}){
        auto* button=new wxButton(hosts,wxID_ANY,buttonLabel);hostLayout->Add(button,0,wxEXPAND|wxALL,4);button->Enable(bool(host));
        button->Bind(wxEVT_BUTTON,[host,id](wxCommandEvent&){if(host)host(id);});
    }
    auto* hostHelp=new wxStaticText(hosts,wxID_ANY,_("Supported physical connectors and communication components follow their wired controller and firmware. Use Simulation model to disconnect the host cable or show advanced connection settings. Test adapters are explicit abstractions. Pause buffers external input; Stop closes connections. USB/IP requires an installed virtual host controller and explicit attachment. Native Wi-Fi emulation is not yet available."));
    hostHelp->Wrap(300);hostLayout->Add(hostHelp,0,wxEXPAND|wxALL,6);
    m_hosts=new wxListCtrl(hosts,wxID_ANY,wxDefaultPosition,wxDefaultSize,wxLC_REPORT|wxLC_SINGLE_SEL);
    int column=0;for(const auto& columnLabel:{_("Name"),_("Transport"),_("Connection state"),_("Host endpoint"),_("TX / RX bytes"),_("Communication errors"),_("Last TX / RX (hex)"),_("Queued TX / RX"),_("Real-time lag (ms)"),_("Dropped / framing errors"),_("Device / virtual network")})
        m_hosts->InsertColumn(column++,columnLabel,wxLIST_FORMAT_LEFT,150);
    hostLayout->Add(m_hosts,1,wxEXPAND|wxALL,4);hosts->SetSizer(hostLayout);m_tabs->AddPage(hosts,_("Host Interfaces"));
    if( auto* cfg = GetAppSettings<EESCHEMA_SETTINGS>( "eeschema" ) )
    {
        const auto selected = cfg->Get<int>( "appearance.simulation_tab" );
        m_tabs->ChangeSelection( std::clamp( selected.value_or( 0 ), 0, 3 ) );
    }
    m_tabs->Bind( wxEVT_NOTEBOOK_PAGE_CHANGED, &INSTRUMENT_PANEL::tabChanged, this );
    layout->Add( m_tabs, 1, wxEXPAND ); SetSizer( layout );
}

void INSTRUMENT_PANEL::scheduleProbeLayout()
{
    if( m_probeLayoutPending ) return;
    m_probeLayoutPending = true;
    CallAfter( [this]() { m_probeLayoutPending = false; layoutProbes(); } );
}

void INSTRUMENT_PANEL::layoutProbes()
{
    const int width = m_probePage->GetClientSize().x;
    if( width <= 0 || width == m_probeWidth ) return;
    m_probeWidth = width;
    int buttonWidth = FromDIP( 145 );
    for( auto* button : m_buttons ) buttonWidth = std::max( buttonWidth, button->GetBestSize().x );
    const int available = std::max( 1, width - FromDIP( 16 ) );
    const int columns = available >= 2 * buttonWidth + FromDIP( 6 ) ? 2 : 1;
    m_measurementGrid->SetCols( columns );
    m_sourceGrid->SetCols( columns );
    for( const auto& [control, text] : m_wrappedLabels )
    {
        control->SetLabel( text );
        control->Wrap( available );
        // wxST_NO_AUTORESIZE retains its previous best-size cache after Wrap.
        control->InvalidateBestSize();
    }
    m_probePage->Layout();
    m_probePage->FitInside();
}

INSTRUMENT_PANEL::~INSTRUMENT_PANEL()
{
    // Scope controls reference m_scopePreferences; destroy them before that member.
    delete m_tabs;
}

std::string INSTRUMENT_PANEL::ProbeName() const { return m_name->GetValue().ToStdString(); }
void INSTRUMENT_PANEL::SetProbeName( const std::string& name ) { m_name->ChangeValue( wxString::FromUTF8( name ) ); }
void INSTRUMENT_PANEL::ClearProbeName() { m_name->Clear(); }
void INSTRUMENT_PANEL::ShowProbeSelection() { m_tabs->SetSelection( 0 ); }
bool INSTRUMENT_PANEL::IsSelectingProbe() const { return m_tabs->GetSelection() == 0; }
void INSTRUMENT_PANEL::tabChanged( wxBookCtrlEvent& event )
{
    if( auto* cfg = GetAppSettings<EESCHEMA_SETTINGS>( "eeschema" ) )
    {
        cfg->Set<int>( "appearance.simulation_tab", m_tabs->GetSelection() );
        cfg->SaveToFile( PATHS::GetUserSettingsPath(), true );
    }
    event.Skip();
}
void INSTRUMENT_PANEL::SetPlacement( std::optional<PROBE_KIND> kind )
{
    for( std::size_t i = 0; i < m_buttons.size(); ++i ) m_buttons[i]->SetValue( kind && static_cast<std::size_t>( *kind ) == i );
    for( auto& [control, text] : m_wrappedLabels )
        if( control == m_help )
            text = kind ? _( "Click a connection to place directly, or empty space to preview; click again to place. Esc cancels." ) : _( "Choose a probe. Click a connection to place directly, or empty space to preview; click again to place. Esc cancels." );
    m_probeWidth = -1;
    scheduleProbeLayout();
}

void INSTRUMENT_PANEL::UpdateSession( const SCHEMATIC_SNAPSHOT& snapshot, const EDITOR_SESSION_VIEW& session, bool active )
{
    std::size_t hostRow=0;
    for(const auto& [id,text]:session.sample.presentation){
        try{
            const auto info=nlohmann::json::parse(text);if(info.value("kind","")!="host")continue;
            if(hostRow>=std::size_t(m_hosts->GetItemCount()))m_hosts->InsertItem(hostRow,wxString::FromUTF8(id));
            m_hosts->SetItem(hostRow,0,wxString::FromUTF8(id));m_hosts->SetItem(hostRow,1,wxString::FromUTF8(info.value("transport","")));
            m_hosts->SetItem(hostRow,2,wxGetTranslation(wxString::FromUTF8(info.value("state",""))));m_hosts->SetItem(hostRow,3,wxString::FromUTF8(info.value("endpoint","")));
            m_hosts->SetItem(hostRow,4,wxString::Format("%llu / %llu",(unsigned long long)info.value("tx",0ull),(unsigned long long)info.value("rx",0ull)));
            m_hosts->SetItem(hostRow,5,DiagnosticText(info.value("error","")));++hostRow;
            m_hosts->SetItem(hostRow-1,6,wxString::FromUTF8(info.value("last_tx","")+" / "+info.value("last_rx","")));
            m_hosts->SetItem(hostRow-1,7,wxString::Format("%llu / %llu",(unsigned long long)info.value("queued_tx",0ull),(unsigned long long)info.value("queued_rx",0ull)));
            m_hosts->SetItem(hostRow-1,8,wxString::Format("%.2f",1000*info.value("lag_seconds",0.)));
            m_hosts->SetItem(hostRow-1,9,wxString::Format("%llu / %llu",(unsigned long long)info.value("dropped",0ull),(unsigned long long)info.value("framing_errors",0ull)));
            m_hosts->SetItem(hostRow-1,10,info.value("protocol","")=="esp-at"
                ?wxString::FromUTF8(info.value("ssid",""))+" — "+wxGetTranslation(wxString::FromUTF8(info.value("wifi_state","")))+" / "+wxString::FromUTF8(info.value("virtual_ip",""))
                :info.value("protocol","")=="usbip"?"USB/IP — "+wxString::FromUTF8(info.value("controller",""))
                :info.value("protocol","")=="gdb-rsp"?"GDB — "+wxString::FromUTF8(info.value("controller",""))+" / "+(info.value("halted",true)?_("Halted"):_("Running"))+wxString::Format(" / PC 0x%08X",info.value("pc",0u))
                :info.value("protocol","")=="ethernet-rmii"?"RMII — "+wxString::FromUTF8(info.value("controller",""))+wxString::Format(" / PHY %u",info.value("phy_address",0u)):DiagnosticText(info.value("detail","")));
        }catch(const nlohmann::json::exception&){}
    }
    while(std::size_t(m_hosts->GetItemCount())>hostRow)m_hosts->DeleteItem(hostRow);
    m_step->Enable( active && session.state == EDITOR_SESSION_STATE::PAUSED );
    auto rate = std::find( m_speedRates.begin(), m_speedRates.end(), session.speed );
    int speedIndex = rate - m_speedRates.begin();
    if( rate == m_speedRates.end() )
    {
        speedIndex = 4;
        const auto label = wxString::Format( "%.4g×", session.speed );
        if( m_speedRates.size() == 4 ) { m_speedRates.push_back( session.speed ); m_speed->Append( label ); }
        else { m_speedRates[4] = session.speed; m_speed->SetString( 4, label ); }
    }
    if( m_speed->GetSelection() != speedIndex ) m_speed->SetSelection( speedIndex );
    const auto stepTip = wxString::Format( _( "While paused, advance %.3g ms × playback speed, preserving the circuit state." ),
                                          session.preferences.stepMs );
    if( !m_step->GetToolTip() || m_step->GetToolTip()->GetTip() != stepTip ) m_step->SetToolTip( stepTip );
    bool values = false, scope = false;
    for( const auto& channel : snapshot.circuit.measurements )
        if( channel.scope ) scope = true; else values = true;
    // Keep the controls alive across Stop/Play, including their column widths, scope
    // settings. A new simulation selects its result tab regardless of the last
    // saved tab; subsequent updates leave the user's tab selection alone.
    if( active != m_wasActive )
        m_scope->ResetSession();
    const auto now = std::chrono::steady_clock::now();
    if( m_values && m_values->IsShownOnScreen() && now - m_lastValues >= std::chrono::milliseconds( 100 ) )
    {
        m_lastValues = now;
        std::size_t row = 0;
        for( std::size_t i = 0; i < snapshot.circuit.measurements.size(); ++i )
        {
            const auto& channel = snapshot.circuit.measurements[i]; if( channel.scope ) continue;
            if( row >= m_rows.size() )
            {
                m_values->InsertItem( row, wxString::FromUTF8( channel.name ) );
                m_values->SetItem( row, 1, wxString::FromUTF8( QuantityUnit( channel.quantity ) ) ); m_rows.push_back( channel.name );
            }
            if( m_values->GetItemText( row ) != wxString::FromUTF8( channel.name ) ) m_values->SetItem( row, 0, wxString::FromUTF8( channel.name ) );
            const auto value = i < session.measurements.size() && session.state != EDITOR_SESSION_STATE::FAILED
                    ? FormatMeasurement( session.measurements[i], channel.quantity ) : "—";
            if( m_values->GetItemText( row, 2 ) != wxString::FromUTF8( value ) ) m_values->SetItem( row, 2, wxString::FromUTF8( value ) );
            ++row;
        }
        while( m_values->GetItemCount() > static_cast<long>( row ) )
            m_values->DeleteItem( m_values->GetItemCount() - 1 );
        m_rows.resize( row );
    }
    if( m_scope ) m_scope->UpdateSession( snapshot.circuit, session );
    if( active && !m_wasActive )
    {
        if( values || scope )
            m_tabs->SetSelection( values ? 1 : 2 );
    }
    m_wasActive = active;
}
}
