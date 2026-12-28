/* Copyright (C) 2026 CircuitAliveEDA contributors. SPDX-License-Identifier: GPL-3.0-or-later */
#include "model_i18n.h"
#include "model_dialog.h"
#include "arduino_setup_dialog.h"
#include "resource_dialog.h"
#include "simulation_model.h"
#include "session_runner.h"
#include "model_profiles.h"
#include <sim/host_bridge.h>
#include <sim/platform_runtime.h>
#include "panel_led_appearance.h"
#include "panel_model_pin_mapping.h"
#include <sch_symbol.h>
#include <dialog_shim.h>
#include <wx/button.h>
#include "choice_controls.h"
#include "model_browser.h"
#include <wx/textctrl.h>
#include <wx/checkbox.h>
#include <wx/filedlg.h>
#include <wx/dirdlg.h>
#include <wx/grid.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/notebook.h>
#include <optional>
#include <fstream>

namespace CIRCUITALIVE
{
class MODEL_DIALOG : public DIALOG_SHIM
{
public:
    MODEL_DIALOG( wxWindow* parent, const CIRCUIT_COMPONENT& component, bool excluded, const SCH_SYMBOL& symbol ) :
        DIALOG_SHIM( parent, wxID_ANY, _( "Simulation model" ), wxDefaultPosition,
                     wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER ), m_component( component ),
        m_repository( MODEL_REPOSITORY::DefaultDirectories( component.projectDirectory ) )
    {
        // These controls describe a particular symbol, not a dialog preference.
        // DIALOG_SHIM's generic persistence must never overwrite its saved model/pins/measurements.
        OptOut( this );
        SetInitialFocus( nullptr );
        auto* layout = new wxBoxSizer( wxVERTICAL );
        layout->Add( new wxStaticText( this, wxID_ANY, wxString::Format( _("%s — %s   Value: %s"),
            wxString::FromUTF8( component.reference ), wxString::FromUTF8( component.libraryId ),
            wxString::FromUTF8( component.value ) ) ), 0, wxALL, 10 );
        m_exclude = new wxCheckBox( this, wxID_ANY, _( "Exclude this component from simulation" ) );
        m_exclude->SetValue( excluded );
        m_exclude->SetToolTip( _( "This instance is omitted before loading or validating its model. Existing model settings are kept. This does not change defaults for new symbols." ) );
        layout->Add( m_exclude, 0, wxLEFT | wxRIGHT | wxBOTTOM, 10 );
        auto* row = new wxBoxSizer( wxHORIZONTAL );
        m_choice = new wxTextCtrl( this, wxID_ANY, {}, wxDefaultPosition, wxDefaultSize, wxTE_READONLY );
        auto* chooseModel = new wxButton( this, wxID_ANY, _( "Choose model…" ) );
        auto* automatic = new wxButton( this, wxID_ANY, _( "Automatic" ) );
        m_makeDefault=new wxButton(this,wxID_ANY,_("Make default"));
        m_makeDefault->SetToolTip(_("Save the selected model, parameter defaults, pin mapping and options in the model file for this library symbol."));
        m_models = m_repository.List();
        row->Add( m_choice, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8 );
        row->Add( chooseModel, 0, wxRIGHT, 8 ); row->Add(m_makeDefault,0,wxRIGHT,8); row->Add( automatic, 0, wxRIGHT, 8 );
        auto* browse = new wxButton( this, wxID_ANY, _( "Load file..." ) );
        auto* reload = new wxButton( this, wxID_ANY, _( "Reload file" ) );
        row->Add( browse, 0, wxRIGHT, 8 ); row->Add( reload );
        layout->Add( row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10 );
        auto* filesRow = new wxBoxSizer( wxHORIZONTAL );
        m_filePath = new wxTextCtrl( this, wxID_ANY, {}, wxDefaultPosition, wxDefaultSize, wxTE_READONLY );
        m_filePath->SetHint( _( "No data file selected" ) );
        m_files = new wxButton( this, wxID_ANY, _( "Data files…" ) );
        m_files->Hide(); m_filePath->Hide();
        filesRow->Add( m_filePath, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8 );
        filesRow->Add( m_files );
        m_arduinoSetup=new wxButton(this,wxID_ANY,_("Set up Arduino IDE…"));
        m_arduinoSetup->Hide();filesRow->Add(m_arduinoSetup,0,wxLEFT,8);
        m_arduinoSetup->Bind(wxEVT_BUTTON,[this](wxCommandEvent&)
        {
            if(!m_model)return;
            try { EnsureArduinoIntegration(this,true); }
            catch(const std::exception& error){showError(error.what());}
        });
        layout->Add( filesRow, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10 );
        m_files->Bind( wxEVT_BUTTON, [this]( wxCommandEvent& )
        {
            try
            {
                collect();
                if( m_model && EditModelResources( this, m_component, *m_model ) ) updateResourcePaths();
            }
            catch(const std::exception& error){showError(error.what());}
        } );
        m_details = new wxStaticText( this, wxID_ANY, "" );
        layout->Add( m_details, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10 );
        m_pages = new wxNotebook( this, wxID_ANY );
        auto* parametersPage = new wxPanel( m_pages );
        auto* parametersLayout = new wxBoxSizer( wxVERTICAL );
        parametersLayout->Add( new wxStaticText( parametersPage, wxID_ANY,
            _( "Parameters — blank uses the model default; $value follows the symbol Value" ) ),
            0, wxEXPAND | wxALL, 10 );
        m_showAdvanced = new wxCheckBox( parametersPage, wxID_ANY, _( "Show advanced connection settings" ) );
        parametersLayout->Add( m_showAdvanced, 0, wxLEFT | wxRIGHT | wxBOTTOM, 10 );
        m_showAdvanced->Bind( wxEVT_CHECKBOX, [this]( wxCommandEvent& )
        {
            if( !m_model ) return;
            for( std::size_t i = 0; i < m_model->parameters.size(); ++i )
                if( m_model->parameters[i].advanced )
                {
                    if( m_showAdvanced->GetValue() ) m_parameters->ShowRow( i );
                    else m_parameters->HideRow( i );
                }
            m_parameters->ForceRefresh();
        } );
        m_parameterPages=new wxNotebook(parametersPage,wxID_ANY);
        auto* electrical=new wxPanel(m_parameterPages);auto* parameterLayout=new wxBoxSizer(wxVERTICAL);
        m_parameters = new wxGrid( electrical, wxID_ANY );
        m_parameters->SetMinSize( wxSize( 200, 180 ) );
        m_parameters->CreateGrid( 0, 4 );
        m_parameters->SetColLabelValue( 0, _( "Parameter" ) );
        m_parameters->SetColLabelValue( 1, _( "Value" ) );
        m_parameters->SetColLabelValue( 2, _( "Unit" ) );
        m_parameters->SetColLabelValue( 3, _( "Model default" ) );
        parameterLayout->Add(m_parameters,1,wxEXPAND);electrical->SetSizer(parameterLayout);
        m_parameterPages->AddPage(electrical,_("Electrical parameters"));
        m_appearance=new PANEL_LED_APPEARANCE(m_parameterPages);m_appearance->Hide();
        parametersLayout->Add( m_parameterPages, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10 );
        parametersPage->SetSizer( parametersLayout );
        m_pages->AddPage( parametersPage, _( "Parameters" ) );
        m_pins = new PANEL_MODEL_PIN_MAPPING( m_pages, symbol.GetLibSymbolRef().get(),
                                             symbol.GetUnit(), symbol.GetBodyStyle() );
        m_pages->AddPage( m_pins, _( "Pin mapping" ) );
        layout->Add( m_pages, 1, wxEXPAND | wxALL, 10 );
        auto* measurements = new wxBoxSizer( wxVERTICAL );
        auto* checks = new wxBoxSizer( wxHORIZONTAL );
        m_voltage = new wxCheckBox( this, wxID_ANY, _( "Measure V" ) );
        m_current = new wxCheckBox( this, wxID_ANY, _( "Measure I" ) );
        m_power = new wxCheckBox( this, wxID_ANY, _( "Measure P" ) );
        m_voltage->SetValue( component.measurements.voltage );
        m_current->SetValue( component.measurements.current );
        m_power->SetValue( component.measurements.power );
        for( auto* check : { m_voltage, m_current, m_power } ) checks->Add( check, 0, wxRIGHT, 20 );
        measurements->Add( checks, 0, wxBOTTOM, 6 );
        auto* ports = new wxBoxSizer( wxHORIZONTAL );
        m_positive = new CLICK_CHOICE( this, wxID_ANY ); m_negative = new CLICK_CHOICE( this, wxID_ANY );
        ports->Add( new wxStaticText( this, wxID_ANY, _( "From (+):" ) ), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6 );
        ports->Add( m_positive, 1, wxRIGHT, 12 );
        ports->Add( new wxStaticText( this, wxID_ANY, _( "To (−):" ) ), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6 );
        ports->Add( m_negative, 1 ); measurements->Add( ports, 0, wxEXPAND );
        measurements->Add( new wxStaticText( this, wxID_ANY,
            _( "I enters the (+) terminal. P is signed power for this port pair." ) ), 0, wxTOP, 4 );
        layout->Add( measurements, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10 );
        m_makeDefault->Bind(wxEVT_BUTTON,[this](wxCommandEvent&)
        {
            try
            {
                collect();const auto file=m_model->file;
                MODEL_PROFILES().MakeDefault(m_component,*m_model,m_exclude->GetValue());
                m_repository=MODEL_REPOSITORY(MODEL_REPOSITORY::DefaultDirectories(m_component.projectDirectory));
                m_selected=addModel(MODEL_REPOSITORY::Load(file));
                load(true);
                m_details->SetLabel(m_details->GetLabel()+"\n"+_("Defaults saved in the model file."));Layout();
            }
            catch(const std::exception& error){showError(error.what());}
        });
        layout->Add( CreateSeparatedButtonSizer( wxOK | wxCANCEL ), 0, wxEXPAND | wxALL, 10 );
        SetSizer( layout );
        SetMinSize( wxSize( 760, 720 ) ); SetSize( 900, 880 ); Centre();
        int selected = 0;
        for( std::size_t i = 0; i < m_models.size(); ++i )
            if( component.modelFile == "builtin:" + m_models[i].id
                ||m_models[i].symbolVariants.contains(component.modelFile))
            {
                selected = static_cast<int>( i + 1 );
                if(m_models[i].symbolVariants.contains(component.modelFile))m_models[i]=m_models[i].ForSymbol(component.modelFile);
            }
        m_selected = selected;
        if( !excluded ) { selectExternalFile(); load( true ); }
        else m_details->SetLabel( _( "Excluded — no simulation model is required." ) );
        m_editingControls = { m_choice, chooseModel, automatic, browse, reload, m_files, m_arduinoSetup, m_filePath, m_pages,
            m_voltage, m_current, m_power, m_positive, m_negative };
        enableModelControls();
        m_exclude->Bind( wxEVT_CHECKBOX, [this]( wxCommandEvent& )
        {
            enableModelControls();
            if( !m_exclude->GetValue() && !m_model ) { selectExternalFile(); load( true ); }
        } );
        chooseModel->Bind( wxEVT_BUTTON, [this]( wxCommandEvent& )
        {
            int current = m_selected - 1;
            if( current < 0 && m_model )
                for( std::size_t i = 0; i < m_models.size(); ++i )
                    if( m_models[i].id == m_model->id ) current = i;
            if( const auto picked = ChooseSimulationModel( this, m_models, current, m_component.pins.size() ) )
            {
                const auto previous = m_selected;
                m_selected = *picked + 1;
                if( !load( false ) ) m_selected = previous;
            }
        } );
        automatic->Bind( wxEVT_BUTTON, [this]( wxCommandEvent& )
        {
            const auto previous = m_selected;
            m_selected = 0;
            if( !load( false ) ) m_selected = previous;
        } );
        browse->Bind( wxEVT_BUTTON, [this]( wxCommandEvent& )
        {
            wxFileDialog picker( this, _( "Load simulation model" ),
                wxString::FromUTF8( m_component.projectDirectory ), "",
                _( "CircuitAlive model (*.casim)|*.casim|All files|*" ), wxFD_OPEN | wxFD_FILE_MUST_EXIST );
            if( picker.ShowModal() != wxID_OK ) return;
            try
            {
                m_selected = addModel( MODEL_REPOSITORY::Load( std::filesystem::u8path( picker.GetPath().ToStdString(wxConvUTF8) ) ) );
                load( false );
            }
            catch( const std::exception& e ) { showError( e.what() ); }
        } );
        reload->Bind( wxEVT_BUTTON, [this]( wxCommandEvent& )
        {
            try
            {
                if( m_model )
                {
                    collect();
                    auto refreshed = MODEL_REPOSITORY::Load( m_model->file );
                    if(!m_model->selectedVariant.empty())refreshed=refreshed.ForSymbol(m_model->selectedVariant);
                    refreshed.selectionFile=m_model->selectionFile;
                    requireMatchingPins( refreshed );
                    if( m_selected > 0 ) m_models.at( m_selected - 1 ) = refreshed;
                    m_repository = MODEL_REPOSITORY( MODEL_REPOSITORY::DefaultDirectories( m_component.projectDirectory ) );
                    load( true );
                }
            }
            catch( const std::exception& e ) { showError( e.what() ); }
        } );
        Bind( wxEVT_BUTTON, [this]( wxCommandEvent& )
        {
            try
            {
                if( m_exclude->GetValue() ) { EndQuasiModal( wxID_OK ); return; }
                collect();
                const auto resolved = m_repository.Resolve( m_component );
                InitialModelMemories(m_component,resolved.model);
                if( resolved.model.runtime ) InitialModelRuntime( m_component, resolved );
                std::map<std::string, std::string> nodes;
                for( const auto& [pin, net] : m_component.pins ) nodes[pin] = "n" + std::to_string( nodes.size() + 1 );
                for( const auto& line : resolved.model.instance ) ExpandModelTemplate( line, resolved, nodes, 0 );
                for( const auto& line : resolved.model.definitions ) ExpandModelTemplate( line, resolved, nodes, 0 );
                EndQuasiModal( wxID_OK );
            }
            catch( const std::exception& e ) { showError( e.what() ); }
        }, wxID_OK );
        SetInitialFocus( m_pins );
    }
    const CIRCUIT_COMPONENT& Result() const { return m_component; }
    bool Excluded() const { return m_exclude->GetValue(); }

private:
    void updateResourcePaths()
    {
        wxString paths, fullPaths;
        if( m_model )
            for( const auto& resource : m_model->resources )
            {
                const auto it = m_component.resources.find( resource.id );
                if( it == m_component.resources.end() || it->second.path.empty() ) continue;
                auto path = std::filesystem::u8path( it->second.path );
                if( path.is_relative() ) path = std::filesystem::u8path( m_component.projectDirectory ) / path;
                if( !paths.IsEmpty() ) paths += "; ";
                if( !fullPaths.IsEmpty() ) fullPaths += "\n";
                path = path.lexically_normal();
                paths += wxString::FromUTF8( PathUtf8( path.filename() ) ) + " — "
                         + wxString::FromUTF8( PathUtf8( path.parent_path() ) );
                fullPaths += wxString::FromUTF8( PathUtf8( path ) );
            }
        m_filePath->ChangeValue( paths );
        m_filePath->SetToolTip( fullPaths );
        m_filePath->SetInsertionPoint( 0 );
    }

    void enableModelControls()
    {
        for( auto* control : m_editingControls ) control->Enable( !m_exclude->GetValue() );
        m_makeDefault->Enable(m_model.has_value());
    }
    void selectExternalFile()
    {
        if( m_component.modelFile.empty() || m_component.modelFile.starts_with( "builtin:" ) ) return;
        try
        {
            auto path = std::filesystem::u8path( m_component.modelFile );
            if( path.is_relative() ) path = std::filesystem::u8path( m_component.projectDirectory ) / path;
            m_selected = addModel( MODEL_REPOSITORY::Load( path ) );
        }
        catch( const std::exception& e ) { showError( e.what() ); }
    }
    int addModel( SIMULATION_MODEL model )
    {
        requireMatchingPins( model );
        for( std::size_t i = 0; i < m_models.size(); ++i )
        {
            std::error_code error;
            if( std::filesystem::equivalent( model.file, m_models[i].file, error ) )
            {
                m_models[i] = std::move( model );
                return static_cast<int>( i + 1 );
            }
        }
        m_models.push_back( std::move( model ) );
        return static_cast<int>( m_models.size() );
    }
    void showError( const std::string& text ) { wxMessageBox( DiagnosticText( text ), _( "Simulation model" ), wxOK | wxICON_INFORMATION, this ); }
    void requireMatchingPins( const SIMULATION_MODEL& model ) const
    {
        if( model.pins.size() != m_component.pins.size() )
            throw std::runtime_error( wxString::Format(
                _( "The model has %zu pins, but the symbol has %zu. Choose a model with the same number of pins." ),
                model.pins.size(), m_component.pins.size() ).ToStdString( wxConvUTF8 ) );
    }
    bool load( bool preserve )
    {
        try
        {
            auto component = m_component;
            SIMULATION_MODEL model;
            const auto selected = m_selected;
            if( selected == 0 )
            {
                component.modelFile.clear();
                model = m_repository.SelectModel( component );
            }
            else
            {
                model = m_models.at( selected - 1 );
                // Bundled choices retain an ID; user files retain a path, relative inside the project.
                const auto bundled = model.file.parent_path();
                bool builtin = false;
                for( const auto& directory : MODEL_REPOSITORY::DefaultDirectories() )
                {
                    std::error_code error;
                    if( std::filesystem::equivalent( bundled, directory, error ) ) builtin = true;
                }
                component.modelFile = model.selectedVariant.starts_with("builtin:")?model.selectedVariant:"builtin:" + model.id;
                if( !builtin )
                {
                    std::error_code error;
                    const auto path=model.selectionFile.empty()?model.file:model.selectionFile;
                    auto relative = std::filesystem::relative( path, std::filesystem::u8path( component.projectDirectory ), error );
                    component.modelFile = !error && !relative.empty() && *relative.begin() != ".."
                            ? PathUtf8( relative ) : PathUtf8( path );
                }
            }
            model=m_repository.SelectModel(component);
            requireMatchingPins( model );
            if( !preserve ) { component.modelPins.clear(); component.modelParameters.clear(); component.resources.clear(); }
            m_component = std::move( component );
            m_model = std::move( model );
            m_choice->ChangeValue( ( m_selected == 0 ? _( "Automatic: " ) : wxString() ) + ModelText( m_model->name ) );
            m_details->SetLabel( wxString::FromUTF8( PathUtf8( m_model->file ) ) + "\n" + ModelText( m_model->description ) );
            if( m_model->runtime )
                m_details->SetLabel( m_details->GetLabel() + "\n"
                    + _( "Set CPU clock to the frequency used when compiling the firmware. Changing it changes firmware timing, including delays and timers." ) );
        }
        catch( const std::exception& e )
        {
            if( m_model ) { showError( e.what() ); return false; }
            m_choice->ChangeValue( _( "No model selected" ) ); m_details->SetLabel( DiagnosticText( e.what() ) );
        }
        m_pins->Configure( m_model ? &*m_model : nullptr, m_component );
        if( m_model && !m_pins->Complete() ) m_pages->SetSelection( 1 );
        if( m_parameters->GetNumberRows() ) m_parameters->DeleteRows( 0, m_parameters->GetNumberRows() );
        m_positive->Clear(); m_negative->Clear();
        if( m_model )
        {
            std::map<std::string, std::string> inherited;
            if( m_component.modelFile.empty() && !m_model->legacyParameterMap.empty() )
            {
                // Show migrated waveform/passive values before OK; a broken
                // parameter must still leave the dialog usable for correction/exclusion.
                try { inherited = m_repository.Resolve( m_component ).parameterText; }
                catch( const std::exception& ) {}
            }
            for( const auto& pin : m_model->pins )
            {
                m_positive->Append( ModelText( pin.label ) + " [" + wxString::FromUTF8(pin.id) + "]" );
                m_negative->Append( ModelText( pin.label ) + " [" + wxString::FromUTF8(pin.id) + "]" );
            }
            auto choose = [&]( CLICK_CHOICE* choice, const std::string& selected, const std::string& fallback, int defaultIndex )
            {
                int index = defaultIndex;
                for( std::size_t i = 0; i < m_model->pins.size(); ++i )
                    if( m_model->pins[i].id == fallback ) index = i;
                for( std::size_t i = 0; i < m_model->pins.size(); ++i )
                    if( m_model->pins[i].id == selected ) index = i;
                if( index < static_cast<int>( m_model->pins.size() ) ) choice->SetSelection( index );
            };
            choose( m_positive, m_component.measurements.positive, m_model->measurePositive, 0 );
            choose( m_negative, m_component.measurements.negative, m_model->measureNegative, 1 );
            for( const auto& parameter : m_model->parameters )
            {
                const int row = m_parameters->GetNumberRows(); m_parameters->AppendRows();
                m_parameters->SetCellValue( row, 0, ModelText( parameter.label ) );
                auto it = m_component.modelParameters.find( parameter.id );
                auto value = it == m_component.modelParameters.end() ? std::string() : it->second;
                if( value.empty() && inherited.contains( parameter.id ) && inherited.at( parameter.id ) != parameter.defaultValue )
                    value = inherited.at( parameter.id );
                m_parameters->SetCellValue( row, 1, wxString::FromUTF8( value ) );
                m_parameters->SetCellValue( row, 2, wxString::FromUTF8( parameter.unit ) );
                m_parameters->SetCellValue( row, 3, wxString::FromUTF8( parameter.defaultValue ) );
                for( const int col : { 0, 2, 3 } ) m_parameters->SetReadOnly( row, col );
                if(parameter.type=="choice"){
                    wxArrayString choices;for(const auto& choice:parameter.choices)choices.Add(wxString::FromUTF8(choice));
                    m_parameters->SetCellEditor(row,1,new wxGridCellChoiceEditor(choices));
                }
                if(parameter.id=="arduino_ide"||parameter.id=="host_connected")
                {
                    // A checkbox cannot display the numeric fields' empty
                    // "inherit default" state. Show the effective value.
                    m_parameters->SetCellValue(row,1,
                        ParseComponentValue(value.empty()?parameter.defaultValue:value)==1?"1":"");
                    m_parameters->SetCellRenderer(row,1,new wxGridCellBoolRenderer());
                    m_parameters->SetCellEditor(row,1,new wxGridCellBoolEditor());
                }
                if(parameter.id=="endpoint"&&m_model->runtime&&m_model->runtime->engine=="native"&&m_model->runtime->device.starts_with("host_")){
                    wxArrayString ports;ports.Add("");for(const auto& port:HOST_BRIDGE::SerialPorts())ports.Add(wxString::FromUTF8(port));
                    m_parameters->SetCellEditor(row,1,new wxGridCellChoiceEditor(ports,true));
                }
            }
        }
        bool hasAdvanced = false;
        if( m_model ) for( std::size_t i = 0; i < m_model->parameters.size(); ++i )
            if( m_model->parameters[i].advanced )
            {
                hasAdvanced = true;
                if( !m_showAdvanced->GetValue() ) m_parameters->HideRow( i );
            }
        m_showAdvanced->Show( hasAdvanced );
        m_parameters->SetRowLabelSize( 30 ); m_parameters->AutoSizeColumns();
        m_parameters->SetColSize( 0, 350 );
        m_parameters->SetColSize( 1, 130 );
        m_parameters->SetColSize( 3, 130 );
        if(m_model&&m_model->ledAppearance.Configurable())
        {
            m_appearance->Configure(*m_model,[this](const std::string& id)
            {
                for(std::size_t r=0;r<m_model->parameters.size();++r)if(m_model->parameters[r].id==id)
                {
                    const auto& p=m_model->parameters[r];const auto raw=m_parameters->GetCellValue(r,1).ToStdString(wxConvUTF8);
                    try{return ParseComponentValue(raw.empty()?p.defaultValue:raw);}catch(const std::exception&){return ParseComponentValue(p.defaultValue);}
                }
                throw std::runtime_error("Unknown LED appearance parameter");
            },[this](const std::string& id,const std::string& value)
            {for(std::size_t r=0;r<m_model->parameters.size();++r)if(m_model->parameters[r].id==id)m_parameters->SetCellValue(r,1,wxString::FromUTF8(value));});
            for(std::size_t r=0;r<m_model->parameters.size();++r)
                if(std::find(m_model->ledAppearance.ids.begin(),m_model->ledAppearance.ids.end(),m_model->parameters[r].id)!=m_model->ledAppearance.ids.end())m_parameters->HideRow(r);
            if(m_parameterPages->GetPageCount()==1)
            {m_appearance->Show();m_parameterPages->AddPage(m_appearance,_("LED appearance"));}
        }
        else if(m_parameterPages->GetPageCount()>1){m_parameterPages->RemovePage(1);m_appearance->Hide();}
        m_files->Show(m_model && !m_model->resources.empty());
        m_arduinoSetup->Show(m_model&&m_model->runtime
            &&(m_model->runtime->optionParameters.contains("arduinoIde")
                ||m_model->runtime->optionParameters.contains("espIde")));
        m_filePath->Show( m_model && !m_model->resources.empty() );
        updateResourcePaths();
        m_makeDefault->Enable(m_model.has_value());
        m_details->Wrap( 830 ); Layout();
        return m_model.has_value();
    }
    void collect()
    {
        if( !m_model ) throw std::runtime_error( "Choose a simulation model file first" );
        requireMatchingPins( *m_model );
        if( !m_pins->Complete() )
        {
            m_pages->SetSelection( 1 );
            throw std::runtime_error( _( "Connect every model port to a distinct symbol pin in the Pin mapping tab." ).ToStdString( wxConvUTF8 ) );
        }
        m_parameters->SaveEditControlValue(); m_parameters->HideCellEditControl();
        m_component.modelPins = m_pins->Mapping(); m_component.modelParameters.clear();
        auto& selected = m_component.measurements;
        selected.voltage = m_voltage->GetValue(); selected.current = m_current->GetValue(); selected.power = m_power->GetValue();
        if( selected.Any() )
        {
            if( m_positive->GetSelection() < 0 || m_negative->GetSelection() < 0
                || m_positive->GetSelection() == m_negative->GetSelection() )
                throw std::runtime_error( "Select two distinct measurement ports" );
        }
        if(m_positive->GetSelection()>=0)selected.positive=m_model->pins.at(m_positive->GetSelection()).id;
        if(m_negative->GetSelection()>=0)selected.negative=m_model->pins.at(m_negative->GetSelection()).id;
        for( std::size_t i = 0; i < m_model->parameters.size(); ++i )
            if(m_model->parameters[i].id=="arduino_ide"||m_model->parameters[i].id=="host_connected")
                m_component.modelParameters[m_model->parameters[i].id]=m_parameters->GetCellValue(i,1)=="1"?"1":"0";
            else if( auto value = m_parameters->GetCellValue( i, 1 ).ToStdString(wxConvUTF8); !value.empty() )
                m_component.modelParameters[m_model->parameters[i].id] = value;
    }
    CIRCUIT_COMPONENT m_component;
    MODEL_REPOSITORY m_repository;
    std::vector<SIMULATION_MODEL> m_models;
    std::optional<SIMULATION_MODEL> m_model;
    wxButton* m_files;
    wxButton* m_arduinoSetup;
    wxTextCtrl* m_filePath;
    wxTextCtrl* m_choice;
    int m_selected = 0;
    wxStaticText* m_details;
    PANEL_MODEL_PIN_MAPPING* m_pins;
    wxNotebook* m_pages;
    wxGrid* m_parameters;
    wxCheckBox* m_showAdvanced;
    wxNotebook* m_parameterPages;
    PANEL_LED_APPEARANCE* m_appearance;
    wxCheckBox *m_voltage, *m_current, *m_power;
    CLICK_CHOICE *m_positive, *m_negative;
    wxButton* m_makeDefault;
    wxCheckBox* m_exclude;
    std::vector<wxWindow*> m_editingControls;
};

bool EditSimulationModel( wxWindow* parent, CIRCUIT_COMPONENT& component, bool& excluded, const SCH_SYMBOL& symbol )
{
    MODEL_DIALOG dialog( parent, component, excluded, symbol );
    if( dialog.ShowQuasiModal() != wxID_OK ) return false;
    component = dialog.Result();
    excluded = dialog.Excluded();
    return true;
}
}
