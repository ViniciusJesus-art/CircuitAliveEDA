/* Copyright (C) 2026 CircuitAliveEDA contributors. SPDX-License-Identifier: GPL-3.0-or-later */
#include "used_symbols.h"
#include <circuitalive/schematic_adapter.h>
#include <confirm.h>
#include <widgets/symbol_preview_widget.h>
#include <schematic.h>
#include <sch_collectors.h>
#include <sch_draw_panel.h>
#include <sch_edit_frame.h>
#include <sch_screen.h>
#include <sch_symbol.h>
#include <lib_symbol.h>
#include <eeschema_settings.h>
#include <paths.h>
#include <settings/settings_manager.h>
#include <tools/ee_grid_helper.h>
#include <tool/action_manager.h>
#include <tool/tool_manager.h>
#include <tools/sch_actions.h>
#include <tools/sch_selection_tool.h>
#include <tools/sch_tool_base.h>
#include <wx/aui/aui.h>
#include <wx/button.h>
#include <wx/listbox.h>
#include <wx/menu.h>
#include <wx/sizer.h>
#include <wx/splitter.h>
#include <wx/stattext.h>
#include <wx/timer.h>
#include <algorithm>
#include <optional>
#include <deque>
#include <map>

namespace CIRCUITALIVE
{
TOOL_ACTION USED_SYMBOL_ACTIONS::showPanel( TOOL_ACTION_ARGS()
        .Name( "circuitalive.UsedSymbols.showPanel" ).Scope( AS_GLOBAL )
        .FriendlyName( wxTRANSLATE( "Used Components" ) )
        .Tooltip( wxTRANSLATE( "Show components used on the current page" ) ) );

class USED_SYMBOLS_TOOL : public wxEvtHandler, public SCH_TOOL_BASE<SCH_EDIT_FRAME>,
                          public SCHEMATIC_LISTENER
{
public:
    USED_SYMBOLS_TOOL() : SCH_TOOL_BASE<SCH_EDIT_FRAME>( "circuitalive.UsedSymbols" ), m_timer( this ) {}
    ~USED_SYMBOLS_TOOL() override { Shutdown(); }

    void Install()
    {
        if( m_panel )
            return;
        m_panel = std::make_unique<wxPanel>( m_frame );
        auto* layout = new wxBoxSizer( wxVERTICAL );
        auto* toolbar = new wxBoxSizer( wxHORIZONTAL );
        toolbar->AddStretchSpacer();
        m_dockButton = new wxButton( m_panel.get(), wxID_ANY, _( "Float / dock" ),
                                    wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT );
        m_dockButton->SetToolTip( _( "Switch between a floating window and a docked panel" ) );
        m_dockButton->Bind( wxEVT_BUTTON, &USED_SYMBOLS_TOOL::dock, this );
        toolbar->Add( m_dockButton, 0 );
        layout->Add( toolbar, 0, wxEXPAND | wxALL, 4 );
        m_splitter = new wxSplitterWindow( m_panel.get(), wxID_ANY, wxDefaultPosition,
                                          wxDefaultSize, wxSP_LIVE_UPDATE | wxSP_3DSASH );
        m_splitter->SetMinimumPaneSize( m_panel->FromDIP( 80 ) );
        m_splitter->SetSashGravity( 0.0 );
        m_preview = new SYMBOL_PREVIEW_WIDGET( m_splitter, &m_frame->Kiway(), true,
                                               EDA_DRAW_PANEL_GAL::GAL_TYPE_CAIRO );
        m_preview->SetMinSize( m_panel->FromDIP( wxSize( 220, 60 ) ) );
        auto* contents = new wxPanel( m_splitter );
        auto* contentLayout = new wxBoxSizer( wxVERTICAL );
        m_instruction = _( "Click empty space to position, then click to place. Esc hides the symbol; Esc again cancels the choice." );
        m_hint = new wxStaticText( contents, wxID_ANY, m_instruction );
        m_hint->Wrap( m_panel->FromDIP( 260 ) );
        contentLayout->Add( m_hint, 0, wxEXPAND | wxALL, 8 );
        m_list = new wxListBox( contents, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                               0, nullptr, wxLB_SINGLE | wxLB_HSCROLL );
        m_list->SetMinSize( m_panel->FromDIP( wxSize( -1, 80 ) ) );
        contentLayout->Add( m_list, 1, wxEXPAND | wxALL, 4 );
        contents->SetSizer( contentLayout );
        m_splitter->SplitHorizontally( m_preview, contents, m_panel->FromDIP( 200 ) );
        m_splitter->Bind( wxEVT_SPLITTER_SASH_POS_CHANGED, &USED_SYMBOLS_TOOL::sashChanged, this );
        m_splitter->Bind( wxEVT_SPLITTER_DOUBLECLICKED, []( wxSplitterEvent& event ) { event.Veto(); } );
        layout->Add( m_splitter, 1, wxEXPAND | wxALL, 4 );
        m_panel->SetSizer( layout );
        m_preview->SetStatusText( _( "Select a component" ) );
        m_list->Bind( wxEVT_LISTBOX, &USED_SYMBOLS_TOOL::choose, this );
        m_list->Bind( wxEVT_CONTEXT_MENU, &USED_SYMBOLS_TOOL::contextMenu, this );
        m_panel->Bind( wxEVT_SIZE, &USED_SYMBOLS_TOOL::resize, this );
        auto* manager = wxAuiManager::GetManager( m_frame );
        manager->AddPane( m_panel.get(), wxAuiPaneInfo().Name( "UsedComponents" )
                .Caption( _( "Used Components" ) ).Right().Layer( 1 ).Position( 1 )
                .CloseButton( true )
                .MinSize( m_panel->FromDIP( wxSize( 240, 300 ) ) )
                .BestSize( m_panel->FromDIP( wxSize( 300, 560 ) ) )
                .FloatingSize( m_panel->FromDIP( wxSize( 340, 560 ) ) ) );
        m_frame->Schematic().AddListener( this );
        Bind( wxEVT_TIMER, &USED_SYMBOLS_TOOL::refreshTimer, this );
        m_frame->Bind( wxEVT_CHAR_HOOK, &USED_SYMBOLS_TOOL::key, this );
        m_frame->Bind( wxEVT_AUI_PANE_CLOSE, &USED_SYMBOLS_TOOL::paneClosed, this );
        m_toolMgr->GetActionManager()->SetConditions( USED_SYMBOL_ACTIONS::showPanel,
                ACTION_CONDITIONS().Check( [this]( const SELECTION& )
                {
                    auto* aui = wxAuiManager::GetManager( m_frame );
                    return m_panel && aui && aui->GetPane( m_panel.get() ).IsShown();
                } ) );
        refresh();
    }

    void RestoreVisibility()
    {
        if( m_panel )
            wxAuiManager::GetManager( m_frame )->GetPane( m_panel.get() ).Show(
                    m_frame->eeconfig()->Get<bool>( "appearance.show_used_components" ).value_or( true ) );
    }

    void Shutdown()
    {
        if( !m_panel )
            return;
        m_timer.Stop();
        m_frame->Unbind( wxEVT_CHAR_HOOK, &USED_SYMBOLS_TOOL::key, this );
        m_frame->Unbind( wxEVT_AUI_PANE_CLOSE, &USED_SYMBOLS_TOOL::paneClosed, this );
        m_dockButton->Unbind( wxEVT_BUTTON, &USED_SYMBOLS_TOOL::dock, this );
        m_panel->Unbind( wxEVT_SIZE, &USED_SYMBOLS_TOOL::resize, this );
        m_splitter->Unbind( wxEVT_SPLITTER_SASH_POS_CHANGED, &USED_SYMBOLS_TOOL::sashChanged, this );
        m_list->Unbind( wxEVT_LISTBOX, &USED_SYMBOLS_TOOL::choose, this );
        m_list->Unbind( wxEVT_CONTEXT_MENU, &USED_SYMBOLS_TOOL::contextMenu, this );
        m_preview->GetCanvas()->SetEvtHandlerEnabled( false );
        m_preview->GetCanvas()->StopDrawing();
        m_frame->Schematic().RemoveListener( this );
        if( auto* manager = wxAuiManager::GetManager( m_frame ) )
            manager->DetachPane( m_panel.get() );
        m_panel.reset();
    }

    void Rebind()
    {
        if( m_panel )
        {
            m_frame->Schematic().AddListener( this );
            cancel();
            m_initialSymbols.clear();
            schedule();
        }
    }

    void Reset( RESET_REASON aReason ) override
    {
        SCH_TOOL_BASE<SCH_EDIT_FRAME>::Reset( aReason );
        if( m_panel && ( aReason == SUPERMODEL_RELOAD || aReason == SHUTDOWN ) )
        {
            cancel();
            m_initialSymbols.clear();
        }
    }

    void OnSchItemsAdded( SCHEMATIC&, std::vector<SCH_ITEM*>& ) override { schedule(); }
    void OnSchItemsRemoved( SCHEMATIC&, std::vector<SCH_ITEM*>& ) override { schedule(); }
    void OnSchItemsChanged( SCHEMATIC&, std::vector<SCH_ITEM*>& ) override { schedule(); }
    void OnSchSheetChanged( SCHEMATIC& ) override { cancel(); refresh(); }
    void OnSchCurrentVariantChanged( SCHEMATIC& ) override { cancel(); schedule(); }

    void RememberPlacement( const std::vector<SCH_ITEM*>& aItems, bool aUpdateOnly, bool aContinueUnits )
    {
        if( aUpdateOnly && m_lastItems.empty() )
            return;
        auto copies = CopyPlacementItems( aItems );
        auto queued = aUpdateOnly ? std::move( m_queuedLabels ) : decltype( m_queuedLabels ){};
        if( !aUpdateOnly )
            cancel();
        m_lastItems = std::move( copies );
        m_continueUnits = aContinueUnits;
        m_queuedLabels = std::move( queued );
        m_useNextLabel = !m_queuedLabels.empty();
    }

    void RememberDefaults( const SCH_SYMBOL& symbol )
    {
        m_initialSymbols[symbol.GetLibId().Format()] = CopyUsedSymbol(
                symbol, m_frame->GetCurrentSheet(), VECTOR2I( 0, 0 ) );
    }

    void HandleActivation( const TOOL_EVENT& event )
    {
        // Our own preview activates the drawing tool as part of the two-click cycle.
        if( ( m_pending || m_placingItems )
            && ( event.IsAction( &SCH_ACTIONS::placeSymbol )
                 || event.IsAction( &SCH_ACTIONS::placeRepeatedItem )
                 || event.Matches( TOOL_EVENT( TC_COMMAND, TA_ACTIVATE,
                                               std::string( "eeschema.InteractiveDrawing" ) ) ) ) )
            return;
        cancel();
    }

    void QueueLabels( const std::vector<SCH_ITEM*>& aLabels )
    {
        for( SCH_ITEM* label : aLabels )
        {
            auto copies = CopyPlacementItems( { label } );
            m_queuedLabels.push_back( std::move( copies.front() ) );
        }
        m_useNextLabel = !m_queuedLabels.empty();
    }

    void FinishItemPlacement() { m_placingItems = false; }

    std::vector<std::unique_ptr<SCH_ITEM>> CopyLastPlacement() const
    {
        std::vector<SCH_ITEM*> items;
        for( const auto& item : m_lastItems ) items.push_back( item.get() );
        return CopyPlacementItems( items );
    }

    bool BeginPlacement( const VECTOR2I& aPosition, bool aOnWire )
    {
        if( !m_frame->ToolStackIsEmpty() )
            return false;
        if( !m_lastItems.empty() )
        {
            if( m_useNextLabel )
            {
                m_lastItems.clear();
                m_lastItems.push_back( std::move( m_queuedLabels.front() ) );
                m_queuedLabels.pop_front();
                m_useNextLabel = false;
            }
            SCH_ITEM* source = m_lastItems.front().get();
            const bool wireAttachment = m_lastItems.size() == 1
                    && ( source->Type() == SCH_LABEL_T || source->Type() == SCH_GLOBAL_LABEL_T
                         || source->Type() == SCH_HIER_LABEL_T || source->Type() == SCH_DIRECTIVE_LABEL_T
                         || ( source->Type() == SCH_SYMBOL_T && static_cast<SCH_SYMBOL*>( source )->IsPower() ) );
            if( aOnWire && !wireAttachment )
                return false;
            EE_GRID_HELPER grid( m_toolMgr );
            const auto position = grid.Align( aPosition, grid.GetItemGrid( source ) );
            getViewControls()->SetCursorPosition( position, false );
            if( source->Type() == SCH_SYMBOL_T && !aOnWire )
            {
                const bool sameComponent = m_continueUnits && static_cast<SCH_SYMBOL*>( source )->GetUnit() > 1;
                auto symbol = sameComponent
                    ? std::unique_ptr<SCH_SYMBOL>( static_cast<SCH_SYMBOL*>( source->Duplicate( IGNORE_PARENT_GROUP ) ) )
                    : CopyUsedSymbol( *static_cast<SCH_SYMBOL*>( source ), m_frame->GetCurrentSheet(), position );
                if( !m_choice.IsEmpty() )
                {
                    // Package sequencing comes from the last placement; field values come
                    // from the original chooser settings, never from a placed occurrence.
                    if( SCH_SYMBOL* initial = placementTemplate() )
                    {
                        const auto* previous = static_cast<const SCH_SYMBOL*>( source );
                        symbol = CopyUsedSymbol( *initial, m_frame->GetCurrentSheet(), position );
                        symbol->SetOrientation( previous->GetOrientation() );
                        symbol->SetUnit( previous->GetUnit() );
                        symbol->SetUnitSelection( &m_frame->GetCurrentSheet(), previous->GetUnit() );
                        if( sameComponent )
                            symbol->SetRef( &m_frame->GetCurrentSheet(),
                                            previous->GetRef( &m_frame->GetCurrentSheet() ) );
                    }
                }
                symbol->Move( position - symbol->GetPosition() );
                m_pending = symbol->m_Uuid;
                SCH_ACTIONS::PLACE_SYMBOL_PARAMS parameters;
                parameters.m_Symbol = symbol.release();
                parameters.m_Reannotate = !sameComponent;
                parameters.m_ContinueUnits = m_continueUnits;
                m_toolMgr->PostAction( SCH_ACTIONS::placeSymbol, parameters );
            }
            else
            {
                m_placingItems = true;
                m_toolMgr->PostAction( SCH_ACTIONS::placeRepeatedItem, aOnWire );
            }
            return true;
        }
        if( aOnWire || !m_panel || m_choice.IsEmpty()
            || !wxAuiManager::GetManager( m_frame )->GetPane( m_panel.get() ).IsShown() )
            return false;
        SCH_SYMBOL* source = placementTemplate();
        if( !source || source->IsMissingLibSymbol() )
            return false;
        EE_GRID_HELPER grid( m_toolMgr );
        auto symbol = CopyUsedSymbol( *source, m_frame->GetCurrentSheet(),
                grid.Align( aPosition, GRID_HELPER_GRIDS::GRID_CONNECTABLE ) );
        symbol->SetUnit( 1 );
        symbol->SetUnitSelection( &m_frame->GetCurrentSheet(), 1 );
        // Arm the repeat template before entering PlaceSymbol. Its completion updates an
        // existing template, including the next unit and the package reference just assigned.
        m_lastItems = CopyPlacementItems( { symbol.get() } );
        m_continueUnits = symbol->IsMultiUnit();
        m_pending = symbol->m_Uuid;
        SCH_ACTIONS::PLACE_SYMBOL_PARAMS parameters;
        parameters.m_Symbol = symbol.release();
        parameters.m_ContinueUnits = m_continueUnits;
        m_toolMgr->PostAction( SCH_ACTIONS::placeSymbol, parameters );
        return true;
    }

    bool OwnsPlacement( const SCH_SYMBOL* aSymbol ) const
    {
        return aSymbol && m_pending && aSymbol->m_Uuid == *m_pending;
    }

    bool CancelPlacement( const SCH_SYMBOL* preview )
    {
        if( OwnsPlacement( preview ) )
        {
            m_pending.reset();
            return true;
        }
        cancel();
        return false;
    }

    void FinishPlacement( const SCH_SYMBOL* preview )
    {
        if( OwnsPlacement( preview ) )
            m_pending.reset();
    }

private:
    void sashChanged( wxSplitterEvent& event )
    {
        if( m_sashRestored )
        {
            m_frame->eeconfig()->Set<int>( "appearance.used_components_preview_height",
                                          m_panel->ToDIP( event.GetSashPosition() ) );
            // This preference is stored directly in JSON rather than a PARAM member.
            // Force the write so it persists even when no registered parameter changed.
            m_frame->eeconfig()->SaveToFile( PATHS::GetUserSettingsPath(), true );
        }
        event.Skip();
    }

    void resize( wxSizeEvent& event )
    {
        m_hint->SetLabel( m_instruction );
        m_hint->Wrap( std::max( 120, m_panel->GetClientSize().x - m_panel->FromDIP( 16 ) ) );
        if( !m_sashRestored )
            schedule();
        event.Skip();
    }

    void setTransitions() override { Go( &USED_SYMBOLS_TOOL::toggle, USED_SYMBOL_ACTIONS::showPanel.MakeEvent() ); }

    int toggle( const TOOL_EVENT& )
    {
        auto* manager = wxAuiManager::GetManager( m_frame );
        auto& pane = manager->GetPane( m_panel.get() );
        const bool shown = !pane.IsShown();
        pane.Show( shown );
        m_frame->eeconfig()->Set<bool>( "appearance.show_used_components", shown );
        if( !shown && !m_choice.IsEmpty() )
        {
            m_toolMgr->RunAction( ACTIONS::cancelInteractive );
            cancel();
        }
        manager->Update();
        if( shown )
        {
            m_panel->Layout();
            // Populate after AUI has shown/reparented the native list control.
            schedule();
        }
        return 0;
    }

    void paneClosed( wxAuiManagerEvent& event )
    {
        if( m_panel && event.GetPane() && event.GetPane()->window == m_panel.get() )
        {
            m_frame->eeconfig()->Set<bool>( "appearance.show_used_components", false );
            if( !m_choice.IsEmpty() )
            {
                m_toolMgr->RunAction( ACTIONS::cancelInteractive );
                cancel();
            }
        }
        event.Skip();
    }

    void dock( wxCommandEvent& )
    {
        auto* manager = wxAuiManager::GetManager( m_frame );
        auto& pane = manager->GetPane( m_panel.get() );
        if( pane.IsFloating() )
            pane.Dock();
        else
            pane.Float().FloatingPosition( m_frame->GetScreenPosition() + m_frame->FromDIP( wxPoint( 40, 80 ) ) );
        manager->Update();
        m_panel->Layout();
        schedule();
    }

    void key( wxKeyEvent& event )
    {
        if( event.GetKeyCode() == WXK_ESCAPE && !m_pending && !m_placingItems )
            cancel();
        event.Skip();
    }

    void cancel()
    {
        m_choice.clear();
        m_pending.reset();
        m_lastItems.clear();
        m_queuedLabels.clear();
        m_useNextLabel = false;
        m_continueUnits = false;
        m_placingItems = false;
        if( m_panel )
        {
            m_list->SetSelection( wxNOT_FOUND );
            m_preview->DisplayPart( nullptr, 1 );
            m_preview->SetStatusText( _( "Select a component" ) );
        }
    }

    void choose( wxCommandEvent& )
    {
        const int index = m_list->GetSelection();
        if( index == wxNOT_FOUND || std::size_t( index ) >= m_entries.size() )
            return;
        const wxString choice = m_entries[index].key;
        m_toolMgr->RunAction( ACTIONS::cancelInteractive );
        cancel();
        m_choice = choice;
        m_list->SetSelection( index );
        showPreview();
        m_frame->GetCanvas()->SetFocus();
    }

    void contextMenu( wxContextMenuEvent& event )
    {
        const wxPoint position = event.GetPosition();
        const bool fromKeyboard = position == wxDefaultPosition;
        const int index = fromKeyboard ? m_list->GetSelection()
                                      : m_list->HitTest( m_list->ScreenToClient( position ) );
        if( index == wxNOT_FOUND || std::size_t( index ) >= m_entries.size() )
            return;

        // The refresh timer may rebuild the list while the popup is open. Keep the
        // library ID and sheet, rather than an index or a pointer to a representative.
        const wxString choice = m_entries[index].key;
        const SCH_SHEET_PATH sheet = m_frame->GetCurrentSheet();
        m_list->SetSelection( index );
        wxMenu menu;
        auto* locate = menu.Append( wxID_ANY, _( "Locate" ) );
        menu.Bind( wxEVT_MENU, [this, choice, sheet]( wxCommandEvent& )
        {
            if( m_frame->IsClosing() || m_frame->GetCurrentSheet() != sheet )
                return;

            m_toolMgr->RunAction( ACTIONS::cancelInteractive );
            cancel();
            if( !m_frame->GetScreen() )
                return;

            EDA_ITEMS matches;
            for( SCH_ITEM* item : m_frame->GetScreen()->Items().OfType( SCH_SYMBOL_T ) )
            {
                auto* symbol = static_cast<SCH_SYMBOL*>( item );
                if( wxString( symbol->GetLibId().Format() ) == choice )
                    matches.push_back( symbol );
            }

            m_toolMgr->RunAction( ACTIONS::selectionClear );
            if( !matches.empty() )
            {
                m_toolMgr->RunAction<EDA_ITEMS*>( ACTIONS::selectItems, &matches );
                m_toolMgr->RunAction( ACTIONS::zoomFitSelection );
            }
            m_frame->GetCanvas()->SetFocus();
            m_frame->GetCanvas()->Refresh( false );
        }, locate->GetId() );
        if( fromKeyboard )
            m_list->PopupMenu( &menu );
        else
            m_list->PopupMenu( &menu, m_list->ScreenToClient( position ) );
        refresh();
    }

    SCH_SYMBOL* chosenSymbol()
    {
        const auto entry = std::find_if( m_entries.begin(), m_entries.end(),
                [this]( const auto& candidate ) { return candidate.key == m_choice; } );
        if( entry == m_entries.end() || !m_frame->GetScreen() )
            return nullptr;
        for( auto* item : m_frame->GetScreen()->Items().OfType( SCH_SYMBOL_T ) )
        {
            if( item->m_Uuid == entry->symbol )
                return static_cast<SCH_SYMBOL*>( item );
        }
        return nullptr;
    }

    SCH_SYMBOL* placementTemplate()
    {
        const auto saved = m_initialSymbols.find( m_choice );
        if( saved != m_initialSymbols.end() )
            return saved->second.get();
        if( SCH_SYMBOL* source = chosenSymbol() )
        {
            auto initial = MakeUsedSymbolTemplate( *source, m_frame->GetCurrentSheet() );
            if( initial )
            {
                try
                {
                    ApplySavedSymbolModelSettings( *initial, m_frame->GetCurrentSheet(),
                            m_frame->Schematic().GetCurrentVariant(),
                            m_frame->Prj().GetProjectPath().ToStdString() );
                }
                catch( const std::exception& error )
                {
                    DisplayError( m_frame, wxString::FromUTF8( error.what() ) );
                }
                SCH_SYMBOL* result = initial.get();
                m_initialSymbols[m_choice] = std::move( initial );
                return result;
            }
        }
        return nullptr;
    }

    void showPreview()
    {
        if( SCH_SYMBOL* symbol = placementTemplate() )
        {
            if( !symbol->GetLibSymbolRef() )
            {
                m_preview->SetStatusText( _( "Symbol definition unavailable" ) );
                return;
            }
            LIB_SYMBOL preview( *symbol->GetLibSymbolRef() );
            preview.GetValueField().SetText( symbol->GetValue( true, &m_frame->GetCurrentSheet(),
                    true, m_frame->Schematic().GetCurrentVariant() ) );
            preview.GetReferenceField().SetText( symbol->GetPrefix() + "?" );
            m_preview->DisplayPart( &preview, 1, symbol->GetBodyStyle() );
        }
        else
            cancel();
    }

    void schedule() { if( m_panel ) m_timer.StartOnce( 30 ); }
    void refreshTimer( wxTimerEvent& ) { if( !m_frame->IsClosing() ) refresh(); }

    void refresh()
    {
        if( !m_panel || m_frame->IsClosing() || !m_frame->GetScreen() )
            return;
        if( !m_sashRestored && m_splitter->GetClientSize().y > m_panel->FromDIP( 200 ) )
        {
            const int height = m_panel->FromDIP( m_frame->eeconfig()->Get<int>(
                    "appearance.used_components_preview_height" ).value_or( 200 ) );
            const int minimum = m_panel->FromDIP( 80 );
            m_splitter->SetSashPosition( std::clamp( height, minimum,
                    m_splitter->GetClientSize().y - minimum - m_splitter->GetSashSize() ) );
            m_sashRestored = true;
        }
        auto entries = BuildUsedSymbolList( m_frame->GetCurrentSheet() );
        wxArrayString labels;
        int selected = wxNOT_FOUND;
        for( std::size_t i = 0; i < entries.size(); ++i )
        {
            labels.Add( entries[i].label );
            if( entries[i].key == m_choice )
                selected = i;
        }
        m_entries = std::move( entries );
        m_list->Set( labels );
        m_list->SetSelection( selected );
        if( selected == wxNOT_FOUND && !m_choice.IsEmpty() )
            cancel();
        else if( selected != wxNOT_FOUND )
            showPreview();
    }

    std::unique_ptr<wxPanel> m_panel;
    SYMBOL_PREVIEW_WIDGET* m_preview = nullptr;
    wxButton* m_dockButton = nullptr;
    wxSplitterWindow* m_splitter = nullptr;
    bool m_sashRestored = false;
    wxStaticText* m_hint = nullptr;
    wxListBox* m_list = nullptr;
    wxTimer m_timer;
    std::vector<USED_SYMBOL_ENTRY> m_entries;
    wxString m_choice;
    std::map<wxString, std::unique_ptr<SCH_SYMBOL>> m_initialSymbols;
    wxString m_instruction;
    std::optional<KIID> m_pending;
    std::vector<std::unique_ptr<SCH_ITEM>> m_lastItems;
    bool m_placingItems = false;
    bool m_continueUnits = false;
    bool m_useNextLabel = false;
    std::deque<std::unique_ptr<SCH_ITEM>> m_queuedLabels;
};

void RegisterUsedSymbols( TOOL_MANAGER* manager ) { manager->RegisterTool( new USED_SYMBOLS_TOOL ); }
void InstallUsedSymbols( SCH_EDIT_FRAME* frame ) { frame->GetToolManager()->GetTool<USED_SYMBOLS_TOOL>()->Install(); }
void RestoreUsedSymbolsVisibility( SCH_EDIT_FRAME* frame ) { frame->GetToolManager()->GetTool<USED_SYMBOLS_TOOL>()->RestoreVisibility(); }
void ShutdownUsedSymbols( SCH_EDIT_FRAME* frame )
{
    if( frame->GetToolManager() )
    {
        if( auto* tool = frame->GetToolManager()->GetTool<USED_SYMBOLS_TOOL>() )
            tool->Shutdown();
    }
}
void RebindUsedSymbols( SCH_EDIT_FRAME* frame ) { frame->GetToolManager()->GetTool<USED_SYMBOLS_TOOL>()->Rebind(); }
bool BeginUsedSymbolPlacement( SCH_EDIT_FRAME* frame, const VECTOR2I& position, bool onWire )
{
    auto* tool = frame->GetToolManager()->GetTool<USED_SYMBOLS_TOOL>();
    return tool && tool->BeginPlacement( position, onWire );
}
void RememberUsedSymbolDefaults( SCH_EDIT_FRAME* frame, const SCH_SYMBOL& symbol )
{
    if( auto* tool = frame->GetToolManager()->GetTool<USED_SYMBOLS_TOOL>() )
        tool->RememberDefaults( symbol );
}
void HandleUsedSymbolToolActivation( SCH_EDIT_FRAME* frame, const TOOL_EVENT& event )
{
    if( auto* tool = frame->GetToolManager()->GetTool<USED_SYMBOLS_TOOL>() )
        tool->HandleActivation( event );
}
void RememberPlacement( SCH_EDIT_FRAME* frame, const std::vector<SCH_ITEM*>& items,
                         bool updateOnly, bool continueUnits )
{
    if( auto* tool = frame->GetToolManager()->GetTool<USED_SYMBOLS_TOOL>() )
        tool->RememberPlacement( items, updateOnly, continueUnits );
}
void QueuePlacementLabels( SCH_EDIT_FRAME* frame, const std::vector<SCH_ITEM*>& labels )
{
    if( auto* tool = frame->GetToolManager()->GetTool<USED_SYMBOLS_TOOL>() )
        tool->QueueLabels( labels );
}
void FinishItemPlacement( SCH_EDIT_FRAME* frame )
{
    if( auto* tool = frame->GetToolManager()->GetTool<USED_SYMBOLS_TOOL>() )
        tool->FinishItemPlacement();
}
std::vector<std::unique_ptr<SCH_ITEM>> CopyLastPlacement( SCH_EDIT_FRAME* frame )
{
    if( auto* tool = frame->GetToolManager()->GetTool<USED_SYMBOLS_TOOL>() )
        return tool->CopyLastPlacement();
    return {};
}
bool CancelUsedSymbolPlacement( SCH_EDIT_FRAME* frame, const SCH_SYMBOL* preview )
{
    if( auto* tool = frame->GetToolManager()->GetTool<USED_SYMBOLS_TOOL>() )
        return tool->CancelPlacement( preview );
    return false;
}
void FinishUsedSymbolPlacement( SCH_EDIT_FRAME* frame, const SCH_SYMBOL* preview )
{
    if( auto* tool = frame->GetToolManager()->GetTool<USED_SYMBOLS_TOOL>() )
        tool->FinishPlacement( preview );
}
bool UsedSymbolPlacementOverExisting( SCH_EDIT_FRAME* frame, const SCH_SYMBOL* symbol,
                                       const VECTOR2I& position )
{
    auto* tool = frame->GetToolManager()->GetTool<USED_SYMBOLS_TOOL>();
    if( !tool || !tool->OwnsPlacement( symbol ) )
        return false;
    SCH_COLLECTOR collector;
    frame->GetToolManager()->GetTool<SCH_SELECTION_TOOL>()->CollectHits( collector, position, { SCH_SYMBOL_T } );
    return collector.GetCount() > 0;
}
}
