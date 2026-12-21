/* Copyright (C) 2026 CircuitAliveEDA contributors. SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <eeschema_test_utils.h>
#include <eeschema_helpers.h>
#include <qa_utils/wx_utils/unit_test_utils.h>
#include <circuitalive/schematic_adapter.h>
#include <circuitalive/simulation_overlay.h>
#include <circuitalive/control_geometry.h>
#include <circuitalive/display_geometry.h>
#include <circuitalive/display_presentation.h>
#include <schematic.h>
#include <sch_symbol.h>
#include <sch_field.h>
#include <sch_text.h>
#include <sch_textbox.h>
#include <sch_label.h>
#include <sch_io/kicad_sexpr/sch_io_kicad_sexpr.h>
#include <sch_sheet_path.h>
#include <sch_sheet.h>
#include <sch_screen.h>
#include <circuitalive/probe_placement.h>
#include <tools/sch_tool_utils.h>
#include <circuitalive/model_profiles.h>
#include <circuitalive/simulation_model.h>
#include <circuitalive/visual_signals.h>
#include <circuitalive/analog_partition.h>
#include <eeschema_settings.h>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <cmath>
#include <algorithm>
#include <cstdlib>
#include <set>
#include <sim/platform_runtime.h>
#include <sim/host_bridge_access.h>
#include <sim/interactive_sim_protocol.h>
#include <connection_graph.h>
#include <sch_pin.h>
#include <sch_line.h>
#include <sch_connection.h>
#include <base_units.h>
#include <sch_painter.h>
#include <gal/graphics_abstraction_layer.h>
#include <view/view.h>
#include <kiface_base.h>
#include <array>
#include <thread>

using namespace CIRCUITALIVE;

namespace
{
bool IsDemoSchematic( const std::filesystem::path& path )
{
    return path.extension() == ".kicad_sch"
            && std::find( path.begin(), path.end(), std::filesystem::path( ".history" ) ) == path.end();
}

// The examples are organized by area. Resolve the fixture by its unique
// schematic filename so moving its directory preserves project-local assets.
wxFileName DemoFile( const std::string& name )
{
    // Probe insertion/removal tests need a fixed, isolated V/R/LED fixture.
    // User-editable demos can instead have power markers directly on the pins.
    if( name == "standard_library_led.kicad_sch" )
        return wxFileName( wxString::FromUTF8( KI_TEST::GetTestDataRootDir()
                + "/simulation/probe_led_fixture.kicad_sch" ) );
    static const auto files = []
    {
        std::map<std::string, std::filesystem::path> result;
        const auto root = std::filesystem::path( CIRCUITALIVE_TEST_EXAMPLES ).parent_path();
        for( const auto& entry : std::filesystem::recursive_directory_iterator( root ) )
            if( IsDemoSchematic( entry.path() ) )
            {
                const auto key = entry.path().filename().string();
                if( !result.emplace( key, entry.path() ).second )
                    throw std::runtime_error( "Ambiguous demo fixture: " + key );
            }
        return result;
    }();
    return wxFileName( wxString::FromUTF8( PathUtf8( files.at( name ) ) ) );
}
}

BOOST_FIXTURE_TEST_CASE( NativePinIndicatorsBindDirectlyToElectricalChannels, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "digital_74hc00.kicad_sch" );
    LoadSchematic( file );
    const auto snapshot = CaptureSchematic( *m_schematic, true );
    BOOST_REQUIRE( !snapshot.pins.empty() );
    for( const auto& location : snapshot.pins )
    {
        BOOST_REQUIRE_LT( location.logicIndex, snapshot.circuit.logicPins.size() );
        const auto& pin = snapshot.circuit.logicPins[location.logicIndex];
        BOOST_CHECK_EQUAL( pin.component, location.component );
        BOOST_CHECK_EQUAL( pin.pin, location.pin );
    }
    std::vector<SCH_SYMBOL*> symbols;
    for( auto* item : m_schematic->RootScreen()->Items().OfType( SCH_SYMBOL_T ) )
        symbols.push_back( static_cast<SCH_SYMBOL*>( item ) );
    std::reverse( symbols.begin(), symbols.end() );
    for( auto* symbol : symbols )
    {
        m_schematic->RootScreen()->Remove( symbol );
        m_schematic->RootScreen()->Append( symbol );
    }
    const auto reordered = CaptureSchematic( *m_schematic, true );
    BOOST_CHECK_EQUAL( reordered.circuit.netlist, snapshot.circuit.netlist );
    BOOST_CHECK( reordered.circuit.config.signals == snapshot.circuit.config.signals );
}

BOOST_FIXTURE_TEST_CASE( SimulationExclusionMarkersAreScreenOnlyForSymbolsAndSheets, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    struct PAINTER_SETTINGS
    {
        EESCHEMA_SETTINGS settings;
        APP_SETTINGS_BASE* previous = Kiface().KifaceSettings();
        PAINTER_SETTINGS()
        {
            settings.m_Appearance.mark_sim_exclusions = true;
            Kiface().InitSettings( &settings );
        }
        ~PAINTER_SETTINGS() { Kiface().InitSettings( previous ); }
    } settings;
    struct RECORDING_GAL : KIGFX::GAL
    {
        using KIGFX::GAL::GAL;
        std::array<unsigned, 3> counts{};
        void DrawSegment( const VECTOR2D&, const VECTOR2D&, double ) override { ++counts[0]; }
        void DrawCircle( const VECTOR2D&, double ) override { ++counts[1]; }
        void DrawCurve( const VECTOR2D&, const VECTOR2D&, const VECTOR2D&, const VECTOR2D&, double ) override
        { ++counts[2]; }
    };
    LoadSchematic( DemoFile( "interactive_rc_led.kicad_sch" ) );
    SCH_SYMBOL* symbol = nullptr;
    for( auto* item : m_schematic->RootScreen()->Items().OfType( SCH_SYMBOL_T ) )
        if( ( symbol = static_cast<SCH_SYMBOL*>( item ) ) ) break;
    BOOST_REQUIRE( symbol );
    symbol->SetDNP( false );
    KIGFX::GAL_DISPLAY_OPTIONS options;
    RECORDING_GAL gal( options );
    KIGFX::SCH_PAINTER painter( &gal );
    painter.SetSchematic( m_schematic.get() );
    auto draw = [&]( SCH_ITEM* item, int layer, bool printing )
    {
        gal.counts = {};
        painter.GetSettings()->SetIsPrinting( printing );
        painter.Draw( item, layer );
        return gal.counts;
    };
    symbol->SetExcludedFromSim( false );
    const auto symbolOnScreen = draw( symbol, LAYER_DEVICE, false );
    const auto symbolPrinted = draw( symbol, LAYER_DEVICE, true );
    symbol->SetExcludedFromSim( true );
    const auto excludedOnScreen = draw( symbol, LAYER_DEVICE, false );
    BOOST_CHECK_GT( excludedOnScreen[0], symbolOnScreen[0] );
    BOOST_CHECK_GT( excludedOnScreen[1], symbolOnScreen[1] );
    BOOST_CHECK( draw( symbol, LAYER_DEVICE, true ) == symbolPrinted );

    SCH_SHEET sheet;
    sheet.SetSize( VECTOR2I( schIUScale.mmToIU( 20 ), schIUScale.mmToIU( 15 ) ) );
    const auto sheetOnScreen = draw( &sheet, LAYER_SHEET, false );
    const auto sheetPrinted = draw( &sheet, LAYER_SHEET, true );
    sheet.SetExcludedFromSim( true );
    const auto excludedSheetOnScreen = draw( &sheet, LAYER_SHEET, false );
    BOOST_CHECK_GT( excludedSheetOnScreen[0], sheetOnScreen[0] );
    BOOST_CHECK( draw( &sheet, LAYER_SHEET, true ) == sheetPrinted );
}

// Opt-in diagnostic: capture the same connected circuit as the editor without changing its files.
BOOST_FIXTURE_TEST_CASE( AuditSavedInteractiveCircuit, KI_TEST::SCHEMATIC_TEST_FIXTURE,
                         *boost::unit_test::disabled() )
{
    const char* path = std::getenv( "CIRCUITALIVE_AUDIT_SCHEMATIC" );
    const char* destination = std::getenv( "CIRCUITALIVE_AUDIT_REPORT" );
    BOOST_REQUIRE( path ); BOOST_REQUIRE( destination );
    LoadSchematic( wxFileName( wxString::FromUTF8( path ) ) );
    SCH_IO_KICAD_SEXPR plugin;
    EESCHEMA_HELPERS::LoadProjectSheets( plugin, *m_schematic, wxString::FromUTF8( path ) );
    for( auto& sheet : m_schematic->Hierarchy() )
    {
        sheet.LastScreen()->UpdateLocalLibSymbolLinks();
        sheet.UpdateAllScreenReferences();
    }
    m_schematic->ConnectionGraph()->Recalculate( m_schematic->Hierarchy(), true );
    auto snapshot = CaptureSchematic( *m_schematic, true );
    if( std::getenv( "CIRCUITALIVE_AUDIT_NO_PARTITIONS" ) ) snapshot.circuit.config.partitionable = false;
    const auto& circuit = snapshot.circuit;
    const auto& cfg = circuit.config;
    using JSON = nlohmann::json;
    JSON report = { { "op", "configure" }, { "netlist", circuit.netlist },
        { "step", cfg.step }, { "max_step", cfg.maxStep }, { "horizon", cfg.horizon },
        { "uic", cfg.useInitialConditions }, { "capacity", cfg.historyCapacity },
        { "signals", cfg.signals }, { "accelerate_expressions", cfg.accelerateExpressions },
        { "mutable_elements", cfg.mutableElements }, { "memories", JSON::array() },
        { "programmable_devices", JSON::array() }, { "components", JSON::array() } };
    report["audio_channels"] = JSON::array();
    for( const auto& channel : cfg.audioChannels )
        report["audio_channels"].push_back( { { "signal", channel.signal },
                { "full_scale", channel.fullScale }, { "volume", channel.volume } } );
    for( const auto& region : cfg.memories )
        report["memories"].push_back( { { "id", region.id }, { "label", region.label },
            { "word_bits", region.wordBits }, { "writable", region.writable },
            { "data", MemoryHex( region.initial.data ) }, { "known", MemoryHex( region.initial.known ) } } );
    for( const auto& device : cfg.programmableDevices )
        report["programmable_devices"].push_back( PROTOCOL::SerializeProgrammableDevice( device ) );
    report["analog_couplings"] = cfg.analogCouplings;
    report["partitions"] = JSON::array();
    for( const auto& part : BuildAnalogPartitions( circuit.netlist, cfg ) )
        report["partitions"].push_back( { { "netlist", part.netlist }, { "signals", part.signals },
            { "devices", part.config.programmableDevices.size() }, { "memories", part.memories } } );
    for( std::size_t i = 0; i < snapshot.locations.size(); ++i )
        report["components"].push_back( { { "reference", snapshot.locations[i].reference.ToStdString() },
            { "sheet", snapshot.locations[i].sheet.ToStdString() }, { "nodes", circuit.pinNodes[i] } } );
    report["measurements"] = JSON::array();
    for( const auto& channel : circuit.measurements )
        report["measurements"].push_back( { { "name", channel.name }, { "scope", channel.scope },
                { "connected", channel.connected }, { "positive", channel.positive },
                { "negative", channel.negative }, { "current", channel.current } } );
    auto save = [&] { std::ofstream output( std::filesystem::path( reinterpret_cast<const char8_t*>( destination ) ) );
                     BOOST_REQUIRE( output ); output << report.dump( 2 ) << '\n'; };
    save();
    if( const auto* compare = std::getenv( "CIRCUITALIVE_AUDIT_PARTITIONS_UNTIL" ) )
    {
        const double until = std::stod( compare );
        std::vector<SIM_SAMPLE> reference;
        report["partition_benchmark"] = JSON::array();
        auto benchmarkConfig = cfg;
        std::set<std::size_t> selected;
        for( const auto& warning : circuit.currentWarnings ) selected.insert( warning.signal );
        for( const auto& led : circuit.leds ) selected.insert( led.signal );
        for( const auto& channel : circuit.measurements ) if( channel.scope )
            for( auto index : { channel.positive, channel.negative, channel.current } )
                if( index != NO_SIGNAL ) selected.insert( index );
        benchmarkConfig.historySignals = std::vector<std::size_t>( selected.begin(), selected.end() );
        for( int repeat = 0; repeat < 3; ++repeat ) for( bool parallel : { false, true } )
        {
            ANALOG_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
            session.Configure( circuit.netlist, benchmarkConfig, parallel );
            session.AdvanceTo( cfg.step ); session.Snapshot( true );
            const auto started = std::chrono::steady_clock::now();
            double error = 0, currentError = 0, last = 0;
            std::size_t frame = 0;
            for( double time = cfg.step + .008; time <= until + 1e-12; time += .008, ++frame )
            {
                session.AdvanceTo( time ); auto sample = session.Snapshot( true ); last = sample.latest.time;
                if( repeat == 0 && !parallel ) reference.push_back( sample.latest );
                else for( std::size_t n = 0; n < cfg.signals.size(); ++n )
                {
                    const double difference = std::abs( sample.latest.values[n] - reference.at( frame ).values[n] );
                    if( cfg.signals[n].starts_with( "i(" ) || cfg.signals[n].starts_with( '@' ) ) currentError = std::max( currentError, difference );
                    else error = std::max( error, difference );
                }
            }
            report["partition_benchmark"].push_back( { { "repeat", repeat }, { "parallel", parallel },
                { "workers", session.PartitionCount() }, { "wall_seconds", std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - started ).count() }, { "simulated_seconds", last - cfg.step },
                { "max_voltage_error", error }, { "max_current_error", currentError } } );
            save();
        }
        return;
    }
    if( const auto* live = std::getenv( "CIRCUITALIVE_AUDIT_LIVE_UNTIL" ) )
    {
        const double until = std::stod( live );
        SESSION_RUNNER runner( CIRCUITALIVE_TEST_WORKER );
        runner.Start( circuit );
        const auto started = std::chrono::steady_clock::now();
        auto lastUpdate = started;
        auto activeStarted = started, rateStarted = started;
        double activeTime = 0, rateTime = 0;
        double lastTime = -1, maxGap = 0;
        std::size_t updates = 0;
        JSON changes = JSON::array();
        JSON rates = JSON::array();
        std::vector<LOGIC_LEVEL> previous;
        double scopeTime = -1;
        JSON scopeRanges = JSON::array();
        for( ;; )
        {
            const auto view = runner.View();
            const auto now = std::chrono::steady_clock::now();
            if( view.state == EDITOR_SESSION_STATE::FAILED )
            {
                report["error"] = view.error; save(); BOOST_FAIL( view.error );
            }
            if( view.sample.latest.time > lastTime && !view.logicLevels.empty() )
            {
                if( updates == 0 )
                { activeStarted = rateStarted = now; activeTime = rateTime = view.sample.latest.time; }
                else if( now - rateStarted >= std::chrono::milliseconds( 500 ) )
                {
                    rates.push_back( ( view.sample.latest.time - rateTime ) / std::chrono::duration<double>( now - rateStarted ).count() );
                    rateStarted = now; rateTime = view.sample.latest.time;
                }
                if( updates > 1 ) maxGap = std::max( maxGap,
                    std::chrono::duration<double>( now - lastUpdate ).count() );
                ++updates; lastTime = view.sample.latest.time; lastUpdate = now;
                for( std::size_t i = 0; i < circuit.logicPins.size(); ++i )
                {
                    const auto& pin = circuit.logicPins[i];
                    BOOST_REQUIRE( view.logicLevels.at( i ) == PinLogicLevel( pin, view.sample.latest ) );
                    if( pin.reference == "U3" && pin.pin == "19"
                        && ( previous.empty() || previous[i] != view.logicLevels[i] ) )
                        changes.push_back( { { "time", lastTime }, { "level", int( view.logicLevels[i] ) } } );
                }
                previous = view.logicLevels;
            }
            if( view.scopeHistory )
                view.scopeHistory->ForEachAfter( scopeTime, [&]( const SIM_SAMPLE& sample )
                {
                    if( scopeRanges.empty() )
                        for( const auto& channel : view.scopeChannels )
                            scopeRanges.push_back( { { "name", channel.name }, { "minimum", nullptr },
                                    { "maximum", nullptr }, { "samples", 0 } } );
                    for( std::size_t i = 0; i < view.scopeChannels.size(); ++i )
                    {
                        const double value = MeasurementValue( view.scopeChannels[i], sample );
                        if( !std::isfinite( value ) ) continue;
                        auto& range = scopeRanges[i];
                        range["minimum"] = range["minimum"].is_null() ? value
                                : std::min( range["minimum"].get<double>(), value );
                        range["maximum"] = range["maximum"].is_null() ? value
                                : std::max( range["maximum"].get<double>(), value );
                        range["samples"] = range["samples"].get<std::size_t>() + 1;
                    }
                    scopeTime = sample.time;
                    return true;
                } );
            if( lastTime >= until ) break;
            BOOST_REQUIRE( now - started < std::chrono::seconds( 60 ) );
            std::this_thread::sleep_for( std::chrono::milliseconds( 2 ) );
        }
        report["live"] = { { "time", lastTime }, { "wall_seconds",
            std::chrono::duration<double>( std::chrono::steady_clock::now() - started ).count() },
            { "steady_speed", ( lastTime - activeTime ) / std::chrono::duration<double>( lastUpdate - activeStarted ).count() },
            { "rate_windows", rates },
            { "updates", updates }, { "max_update_gap_ms", maxGap * 1000 }, { "pb5_changes", changes } };
        report["scope_ranges"] = std::move( scopeRanges );
        save();
        return;
    }
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    try
    {
        session.Configure( circuit.netlist, cfg );
        session.AdvanceTo( std::getenv( "CIRCUITALIVE_AUDIT_UNTIL" )
                ? std::stod( std::getenv( "CIRCUITALIVE_AUDIT_UNTIL" ) ) : .01 );
        report["result_time"] = session.Snapshot().latest.time;
        const auto sample = session.Snapshot().latest;
        report["logic_pins"] = JSON::array();
        auto stateName = []( LOGIC_LEVEL state )
        {
            return state == LOGIC_LEVEL::LOW ? "0" : state == LOGIC_LEVEL::HIGH ? "1"
                : state == LOGIC_LEVEL::HIGH_Z ? "Z" : "X";
        };
        for( const auto& pin : circuit.logicPins )
            report["logic_pins"].push_back( { { "reference", pin.reference }, { "pin", pin.pin },
                { "level", stateName( PinLogicLevel( pin, sample ) ) },
                { "drive", stateName( PinDriveLevel( pin, sample ) ) },
                { "voltage", pin.voltage == NO_SIGNAL ? 0.0 : sample.values.at( pin.voltage ) } } );
        report["driven_nets"] = JSON::array();
        for( const auto& net : circuit.drivenNets )
        {
            JSON drivers = JSON::array();
            for( const auto& driver : net.drivers )
                drivers.push_back( { { "reference", driver.reference }, { "pin", driver.pin },
                    { "current", driver.current == NO_SIGNAL ? 0.0 : sample.values.at( driver.current ) } } );
            report["driven_nets"].push_back( { { "nodes", net.nodes }, { "drivers", drivers },
                { "conflict", !ContendingDrivers( net, sample ).empty() } } );
        }
        report["wire_count"] = snapshot.wires.size();
        save();
    }
    catch( const std::exception& error ) { report["error"] = error.what(); save(); BOOST_FAIL( error.what() ); }
}

BOOST_FIXTURE_TEST_CASE( NativeUnoFirmwareDemoReadsThePotentiometerAndDrivesItsProbe,
                         KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    const auto file = std::filesystem::path( CIRCUITALIVE_TEST_EXAMPLES ) / "06_atmega/uno_adc/uno_adc.kicad_sch";
    LoadSchematic( wxFileName( wxString::FromUTF8( PathUtf8( file ) ) ) );
    auto circuit = CaptureSchematic( *m_schematic ).circuit;
    BOOST_REQUIRE_EQUAL( circuit.config.programmableDevices.size(), 2 );
    BOOST_CHECK_EQUAL( circuit.config.programmableDevices[1].device, "atmega328p" );
    BOOST_REQUIRE_EQUAL( circuit.adjustments.size(), 1 );
    BOOST_REQUIRE_EQUAL( circuit.measurements.size(), 1 );
    circuit.config.hostAccessGrants=HostAccessGrantsFor(HostConnectionRequests(circuit.config.programmableDevices));
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config );
    session.AdvanceTo( 10e-6 );
    session.SetSourceValue( circuit.adjustments[0].source, .2 );
    session.AdvanceTo( .0005 );
    BOOST_CHECK_LT( MeasurementValue( circuit.measurements[0], session.Snapshot().latest ), .1 );
    session.SetSourceValue( circuit.adjustments[0].source, .8 );
    session.AdvanceTo( .001 );
    BOOST_CHECK_GT( MeasurementValue( circuit.measurements[0], session.Snapshot().latest ), 4.8 );
}

BOOST_AUTO_TEST_CASE( PositionedModelControlsUseTheirOwnRectanglesAndCurrentPage )
{
    SCHEMATIC_SNAPSHOT snapshot;
    SYMBOL_LOCATION location; location.sheet = "page1";
    location.body = BOX2I( VECTOR2I( 1000000, 2000000 ), VECTOR2I( 6000000, 4000000 ) );
    snapshot.locations.push_back( location );
    const CONTROL_VISUAL button{true,1.2,.1,.4,.3};
    const CONTROL_VISUAL slider{true,-.7,.1,.4,.3};
    snapshot.circuit.switches.push_back( {0,"Vbutton",5,0,false,"button","Button",button} );
    snapshot.circuit.adjustments.push_back( {0,"slider","Light","Vlight","lux",0,1000,1,100,slider} );
    SIMULATION_OVERLAY overlay;
    const auto buttonPoint = ControlBounds( location.body, button ).Centre();
    const auto sliderPoint = ControlBounds( location.body, slider ).Centre();
    BOOST_CHECK_EQUAL( overlay.SwitchAt( snapshot,"page1",buttonPoint ), 0 );
    BOOST_CHECK_EQUAL( overlay.AdjustmentAt( snapshot,"page1",sliderPoint ), 0 );
    BOOST_CHECK_EQUAL( overlay.SwitchAt( snapshot,"page1",sliderPoint ), -1 );
    BOOST_CHECK_EQUAL( overlay.AdjustmentAt( snapshot,"page1",buttonPoint ), -1 );
    BOOST_CHECK_EQUAL( overlay.SwitchAt( snapshot,"page2",buttonPoint ), -1 );
    BOOST_CHECK_EQUAL( overlay.AdjustmentAt( snapshot,"page2",sliderPoint ), -1 );
    BOOST_CHECK_EQUAL( overlay.SwitchAt( snapshot,"page1",location.body.Centre() ), -1 );
    // A custom button inside the body still works beside a legacy whole-symbol slider.
    snapshot.circuit.switches[0].visual = {true,.1,.1,.3,.3};
    snapshot.circuit.adjustments[0].visual = {};
    const auto inside = ControlBounds( location.body, snapshot.circuit.switches[0].visual ).Centre();
    BOOST_CHECK_EQUAL( overlay.AdjustmentAt( snapshot,"page1",inside ), -1 );
    BOOST_CHECK_EQUAL( overlay.SwitchAt( snapshot,"page1",inside ), 0 );
    const VECTOR2I outside( 1234567, 2345678 );
    snapshot.locations[0].body.Move( outside );
    BOOST_CHECK_EQUAL( overlay.SwitchAt( snapshot,"page1",inside + outside ), 0 );
    // Visibility affects drawing only, including after moving the symbol.
    snapshot.circuit.switches[0].visual.visible = false;
    snapshot.circuit.adjustments[0].visual.visible = false;
    BOOST_CHECK_EQUAL( overlay.SwitchAt( snapshot,"page1",inside + outside ), 0 );
    BOOST_CHECK_EQUAL( overlay.AdjustmentAt( snapshot,"page1",snapshot.locations[0].body.Centre() ), 0 );
}

BOOST_AUTO_TEST_CASE( ResizingControlEdgesKeepsOppositeEdgesAndVisibility )
{
    const CONTROL_VISUAL original{true,-.3,.2,.6,.4,false};
    auto resized = DragControlVisual( original, CONTROL_LEFT | CONTROL_TOP, -.2, -.1 );
    BOOST_CHECK_CLOSE( resized.x, -.5, 1e-8 );
    BOOST_CHECK_CLOSE( resized.y, .1, 1e-8 );
    BOOST_CHECK_CLOSE( resized.x + resized.width, original.x + original.width, 1e-8 );
    BOOST_CHECK_CLOSE( resized.y + resized.height, original.y + original.height, 1e-8 );
    BOOST_CHECK( !resized.visible );
    resized = DragControlVisual( original, CONTROL_RIGHT | CONTROL_BOTTOM, .3, .2 );
    BOOST_CHECK_EQUAL( resized.x, original.x ); BOOST_CHECK_EQUAL( resized.y, original.y );
    BOOST_CHECK_CLOSE( resized.width, .9, 1e-8 ); BOOST_CHECK_CLOSE( resized.height, .6, 1e-8 );
    resized = DragControlVisual( original, CONTROL_LEFT, 100, 0 );
    BOOST_CHECK_CLOSE( resized.width, .05, 1e-8 );
    BOOST_CHECK_CLOSE( resized.x + resized.width, original.x + original.width, 1e-8 );
}

BOOST_FIXTURE_TEST_CASE( SimulationControlsAndIndicatorsBelongToTheirPage,
                         KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    LoadSchematic( DemoFile( "interactive_rc_led.kicad_sch" ) );
    auto first = m_schematic->CurrentSheet();
    auto probe = MakeProbeSymbol( PROBE_KIND::VOLTAGE, first,
            VECTOR2I( schIUScale.mmToIU( 70 ), schIUScale.mmToIU( 70 ) ), false, 1, "Page probe" );
    first.LastScreen()->Append( probe.release() );

    auto* secondSheet = new SCH_SHEET( m_schematic.get() );
    secondSheet->SetScreen( new SCH_SCREEN( m_schematic.get() ) );
    secondSheet->SetName( "Second" );
    m_schematic->AddTopLevelSheet( secondSheet );
    SCH_SHEET_PATH second;
    second.push_back( secondSheet );
    second.SetPageNumber( "2" );
    m_schematic->ConnectionGraph()->Recalculate( m_schematic->Hierarchy(), true );
    const auto snapshot = CaptureSchematic( *m_schematic, true );
    BOOST_REQUIRE( !snapshot.circuit.switches.empty() );
    BOOST_REQUIRE( !snapshot.circuit.leds.empty() );
    BOOST_REQUIRE( !snapshot.pins.empty() );
    BOOST_REQUIRE( !snapshot.probes.empty() );
    for( const auto& location : snapshot.locations )
    {
        BOOST_CHECK_EQUAL( location.sheet, first.Path().AsString() );
        BOOST_CHECK( location.sheet != second.Path().AsString() );
    }
    for( const auto& pin : snapshot.pins )
        BOOST_CHECK_EQUAL( pin.sheet, first.Path().AsString() );
    BOOST_CHECK_EQUAL( snapshot.probes.front().sheet, first.Path().AsString() );

    SIMULATION_OVERLAY overlay;
    const auto& button = snapshot.locations.at( snapshot.circuit.switches.front().component );
    BOOST_CHECK_EQUAL( overlay.SwitchAt( snapshot, first.Path().AsString(), button.position ), 0 );
    BOOST_CHECK_EQUAL( overlay.SwitchAt( snapshot, second.Path().AsString(), button.position ), -1 );
}

BOOST_AUTO_TEST_CASE( RealtimeSimulationPreferencesPersistAndOlderSettingsKeepDefaults )
{
    struct DIRECTORY
    {
        std::filesystem::path path = std::filesystem::temp_directory_path()
                / ( "ca-simulation-preferences-" + std::to_string( CIRCUITALIVE::ProcessId() ) );
        DIRECTORY() { std::filesystem::create_directories( path ); }
        ~DIRECTORY() { std::error_code e; std::filesystem::remove_all( path, e ); }
    } temporary;
    EESCHEMA_SETTINGS original;
    original.Load();
    original.m_RealtimeSimulation.ledCutoffHz = 45;
    original.m_RealtimeSimulation.digitalCutoffHz = 90;
    original.m_RealtimeSimulation.refreshRateHz = 80;
    original.m_RealtimeSimulation.playbackSpeed = .25;
    original.m_RealtimeSimulation.stepMs = 5;
    original.m_RealtimeSimulation.maxTimeStepUs = 10;
    original.m_RealtimeSimulation.scopeHistorySamples = 16384;
    original.m_RealtimeSimulation.pushButtonsReleased = false;
    original.m_RealtimeSimulation.warnOvercurrent = false;
    original.m_RealtimeSimulation.showDigitalIndicators = true;
    BOOST_REQUIRE( original.SaveToFile( wxString::FromUTF8( temporary.path.string() ), true ) );
    EESCHEMA_SETTINGS restored;
    BOOST_REQUIRE( restored.LoadFromFile( wxString::FromUTF8( temporary.path.string() ) ) );
    BOOST_CHECK( restored.m_RealtimeSimulation == original.m_RealtimeSimulation );
    // An existing configuration without the new section must remain usable.
    std::ofstream( temporary.path / "eeschema.json", std::ios::trunc ) << "{\"meta\":{\"version\":3}}";
    EESCHEMA_SETTINGS old;
    BOOST_REQUIRE( old.LoadFromFile( wxString::FromUTF8( temporary.path.string() ) ) );
    BOOST_CHECK( old.m_RealtimeSimulation == SIMULATION_PREFERENCES{} );
}

BOOST_FIXTURE_TEST_CASE( StandardLibraryPowerDiscreteDemoResolvesModelsAndRetainsScrState,
                         KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "common_discrete_models.kicad_sch" );
    LoadSchematic( file );
    for( SCH_ITEM* item : m_schematic->RootScreen()->Items().OfType( SCH_SYMBOL_T ) )
    {
        auto* symbol = static_cast<SCH_SYMBOL*>( item );
        BOOST_CHECK( symbol->GetField( "CA.Model" ) == nullptr ); // Automatic model association.
    }
    auto captured = CaptureSchematic( *m_schematic ); const auto& c = captured.circuit;
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( c.netlist, c.config ); session.AdvanceTo( .01 ); const auto sample = session.Snapshot().latest;
    int checked = 0;
    for( const auto& channel : c.measurements )
    {
        const double value = MeasurementValue( channel, sample );
        if( channel.quantity == MEASURE_QUANTITY::CURRENT && ( channel.name == "Q1" || channel.name == "Q2" || channel.name == "Q3" || channel.name == "Q4" ) )
        {
            BOOST_TEST_CONTEXT( channel.name ) { BOOST_CHECK_GT( std::abs( value ), .1 ); BOOST_CHECK_LT( std::abs( value ), .13 ); }
            ++checked;
        }
        if( channel.quantity == MEASURE_QUANTITY::VOLTAGE && channel.name == "D1" )
        {
            BOOST_CHECK_GT( -value, 5.0 ); BOOST_CHECK_LT( -value, 5.4 ); ++checked;
        }
    }
    BOOST_CHECK_EQUAL( checked, 5 );
}

BOOST_FIXTURE_TEST_CASE( ModelAssociationAndParametersPersistInSymbolFields, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "standard_library_led.kicad_sch" );
    LoadSchematic( file );
    SCH_SYMBOL* led = nullptr;
    for( SCH_ITEM* item : m_schematic->RootScreen()->Items().OfType( SCH_SYMBOL_T ) )
    {
        auto* symbol = static_cast<SCH_SYMBOL*>( item );
        if( symbol->GetRef( &m_schematic->CurrentSheet() ) == "D1" ) led = symbol;
    }
    BOOST_REQUIRE( led );
    auto settings = ReadSymbolModelSettings( *led, m_schematic->CurrentSheet(), "", "" );
    const auto originalValue = settings.value;
    settings.modelFile = "builtin:led";
    settings.modelPins = { { "a", "2" }, { "k", "1" } };
    settings.modelParameters = { { "forward_voltage", "3.2V" }, { "reference_current", "20mA" } };
    settings.measurements = { true, true, true, "a", "k" };
    WriteSymbolModelSettings( *led, settings );
    BOOST_CHECK( !led->GetField( "CA.Model" )->IsVisible() );
    const auto read = ReadSymbolModelSettings( *led, m_schematic->CurrentSheet(), "", "" );
    BOOST_CHECK_EQUAL( read.modelFile, settings.modelFile );
    BOOST_CHECK( read.modelPins == settings.modelPins );
    BOOST_CHECK( read.modelParameters == settings.modelParameters );
    BOOST_CHECK( read.measurements.voltage && read.measurements.current && read.measurements.power );
    BOOST_CHECK_EQUAL( read.measurements.positive, "a" ); BOOST_CHECK_EQUAL( read.measurements.negative, "k" );
    BOOST_CHECK_EQUAL( read.value, originalValue );
    // The association, not the drawing's library ID, owns simulation compatibility.
    led->SetLibId( LIB_ID( "ArbitraryLibrary", "ArbitraryDrawing" ) );
    auto snapshot = CaptureSchematic( *m_schematic );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( snapshot.circuit.netlist, snapshot.circuit.config );
    session.AdvanceTo( .02 );
    const double current = session.Snapshot().latest.values.at( snapshot.circuit.leds[0].signal );
    BOOST_CHECK_GT( current, .003 ); BOOST_CHECK_LT( current, .005 );
    settings.modelFile.clear(); settings.modelPins.clear(); settings.modelParameters.clear();
    settings.measurements = {};
    WriteSymbolModelSettings( *led, settings );
    BOOST_CHECK( led->GetField( "CA.Model" ) == nullptr );
    BOOST_CHECK( led->GetField( "CA.Pins" ) == nullptr );
    BOOST_CHECK( led->GetField( "CA.Parameters" ) == nullptr );
    BOOST_CHECK_THROW( CaptureSchematic( *m_schematic ), std::runtime_error );
}

BOOST_FIXTURE_TEST_CASE( InteractiveSchematicConnectivitySnapshot, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    LoadSchematic( DemoFile( "interactive_rc_led.kicad_sch" ) );
    auto snapshot = CaptureSchematic( *m_schematic );
    BOOST_REQUIRE_EQUAL( snapshot.locations.size(), 7 );
    BOOST_REQUIRE_EQUAL( snapshot.circuit.leds.size(), 1 );
    BOOST_REQUIRE_EQUAL( snapshot.circuit.switches.size(), 1 );
    BOOST_CHECK_EQUAL( snapshot.locations.at( snapshot.circuit.leds[0].component ).reference, "D1" );
    BOOST_CHECK_EQUAL( snapshot.locations.at( snapshot.circuit.switches[0].component ).reference, "SW1" );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( snapshot.circuit.netlist, snapshot.circuit.config );
    session.AdvanceTo( 1 );
    const auto sample = session.Snapshot();
    BOOST_CHECK_GT( sample.latest.values.at( 0 ), 0.003 );
    session.SetSourceValue( snapshot.circuit.switches[0].controlSource, 0 );
    session.AdvanceTo( 3 );
    BOOST_CHECK_LT( session.Snapshot().latest.values.at( 0 ), sample.latest.values[0] / 10 );

    // The stored snapshot survives deletion/mutation of its source symbols.
    for( SCH_ITEM* item : m_schematic->RootScreen()->Items().OfType( SCH_SYMBOL_T ) )
    {
        auto* symbol = static_cast<SCH_SYMBOL*>( item );
        if( symbol->GetRef( &m_schematic->CurrentSheet() ) == "D1" )
        {
            SCH_FIELD pins( symbol, FIELD_T::USER, "Sim.Pins" );
            pins.SetText( "1=K 2=A" ); // Default field on newly placed KiCad LED symbols.
            symbol->AddField( pins );
            BOOST_CHECK_NO_THROW( CaptureSchematic( *m_schematic ) );
            symbol->GetField( "Sim.Pins" )->SetText( "1=A 2=K" );
            BOOST_CHECK_THROW( CaptureSchematic( *m_schematic ), std::runtime_error );
            symbol->GetField( "Sim.Pins" )->SetText( "1=K 2=A" );
            symbol->SetLibId( LIB_ID( "Unsupported", "Device" ) );
        }
    }
    BOOST_CHECK_THROW( CaptureSchematic( *m_schematic ), std::runtime_error );
    session.Stop();
    session.AdvanceTo( 1 );
    BOOST_CHECK_CLOSE( session.Snapshot().latest.values.at( 0 ), sample.latest.values[0], 0.001 );
}

BOOST_FIXTURE_TEST_CASE( StandardLibraryResistorWithKiCadSimulationFields, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    LoadSchematic( DemoFile( "interactive_rc_led.kicad_sch" ) );
    for( SCH_ITEM* item : m_schematic->RootScreen()->Items().OfType( SCH_SYMBOL_T ) )
    {
        auto* symbol = static_cast<SCH_SYMBOL*>( item );
        const auto ref = symbol->GetRef( &m_schematic->CurrentSheet() );
        if( ref == "R1" || ref == "C1" )
        {
            const bool resistor = ref == "R1";
            symbol->GetField( FIELD_T::VALUE )->SetText( resistor ? "470R" : "1000uF" );
            const std::map<wxString, wxString> fields = {
                { "Sim.Device", resistor ? "R" : "C" }, { "Sim.Pins", "1=+ 2=-" },
                { "Sim.Params", resistor ? "r=\"999\"" : "c=\"1\"" }
            };
            for( const auto& [name, value] : fields )
            {
                SCH_FIELD field( symbol, FIELD_T::USER, name );
                field.SetText( value );
                symbol->AddField( field );
            }
        }
        if( ref == "D1" )
            symbol->GetField( FIELD_T::VALUE )->SetText( "LED" );
    }
    auto snapshot = CaptureSchematic( *m_schematic );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( snapshot.circuit.netlist, snapshot.circuit.config );
    session.AdvanceTo( 1 );
    // Value controls the ideal passives. Sim.Params does not silently replace 1000uF by 1F.
    BOOST_CHECK_GT( session.Snapshot().latest.values.at( 0 ), 0.002 );
    BOOST_CHECK_LT( session.Snapshot().latest.values.at( 0 ), 0.004 );
}

BOOST_FIXTURE_TEST_CASE( StandardLibrarySourceResistorLedWithSimulationMetadata, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "standard_library_led.kicad_sch" );
    LoadSchematic( file );
    auto snapshot = CaptureSchematic( *m_schematic );
    BOOST_REQUIRE_EQUAL( snapshot.locations.size(), 3 );
    BOOST_REQUIRE_EQUAL( snapshot.circuit.leds.size(), 1 );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( snapshot.circuit.netlist, snapshot.circuit.config );
    session.AdvanceTo( 0.02 );
    auto current = session.Snapshot().latest.values.at( 0 );
    BOOST_CHECK_GT( current, 0.005 );
    BOOST_CHECK_LT( current, 0.008 );
}

BOOST_FIXTURE_TEST_CASE( ProjectLocalResistorNoGroundLabelAndOpenPin, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "open_pins_auto_reference.kicad_sch" );
    LoadSchematic( file );
    auto snapshot = CaptureSchematic( *m_schematic );
    BOOST_REQUIRE_EQUAL( snapshot.locations.size(), 4 );
    BOOST_REQUIRE_EQUAL( snapshot.circuit.automaticReferences.size(), 1 );
    BOOST_CHECK_EQUAL( snapshot.circuit.automaticReferences[0], "V2.2" );
    BOOST_CHECK( snapshot.circuit.floatingIslands.empty() );
    BOOST_CHECK_EQUAL( snapshot.circuit.openPins, 1 );
    std::size_t openResistor = 0;
    for( std::size_t i = 0; i < snapshot.locations.size(); ++i )
        if( snapshot.locations[i].reference == "R2" ) openResistor = i;
    snapshot.circuit.config.signals.push_back(
            "v(" + snapshot.circuit.pinNodes.at( openResistor ).at( "2" ) + ")" );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( snapshot.circuit.netlist, snapshot.circuit.config );
    session.AdvanceTo( 0.02 );
    const auto sample = session.Snapshot();
    BOOST_CHECK_GT( sample.latest.values.at( 0 ), 0.005 );
    BOOST_CHECK_LT( sample.latest.values.at( 0 ), 0.008 );
    BOOST_CHECK_CLOSE( sample.latest.values.back(), 5, 1e-5 );
}

BOOST_FIXTURE_TEST_CASE( NativeProbeSymbolsConnectAndKeepPhysicalPinOrientation, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "standard_library_led.kicad_sch" ); LoadSchematic( file );
    auto& sheet = m_schematic->CurrentSheet();
    VECTOR2I position;
    bool found = false;
    for( auto* item : m_schematic->RootScreen()->Items().OfType( SCH_SYMBOL_T ) )
    {
        auto* symbol = static_cast<SCH_SYMBOL*>( item );
        if( !symbol->GetRef( &sheet ).StartsWith( "V" ) ) continue;
        for( const auto* pin : symbol->GetPins( &sheet ) )
            if( pin->GetShownNumber() == "1" ) { position = pin->GetPosition(); found = true; }
    }
    BOOST_REQUIRE( found );
    auto probe = MakeProbeSymbol( PROBE_KIND::VOLTAGE, sheet, position, false, 1, "Supply" );
    m_schematic->RootScreen()->Append( probe.release() );
    m_schematic->ConnectionGraph()->Recalculate( m_schematic->Hierarchy(), true );
    const auto snapshot = CaptureSchematic( *m_schematic );
    BOOST_CHECK_EQUAL( snapshot.locations.size(), 3 ); BOOST_REQUIRE_EQUAL( snapshot.probes.size(), 1 );
    BOOST_REQUIRE_EQUAL( snapshot.circuit.measurements.size(), 1 );
    BOOST_CHECK_EQUAL( snapshot.circuit.measurements[0].name, "Supply" );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( snapshot.circuit.netlist, snapshot.circuit.config ); session.AdvanceTo( .02 );
    BOOST_CHECK_CLOSE( MeasurementValue( snapshot.circuit.measurements[0], session.Snapshot().latest ), 5, 1e-5 );
    for( bool vertical : { false, true } )
    {
        auto ammeter = MakeProbeSymbol( PROBE_KIND::CURRENT, sheet, position, vertical, 2, "" );
        BOOST_REQUIRE_EQUAL( ammeter->GetPins( &sheet ).size(), 2 );
        for( const auto* pin : ammeter->GetPins( &sheet ) )
        {
            const auto actual = pin->GetPosition();
            const int direction = pin->GetShownNumber() == "1" ? -1 : 1;
            const auto delta = vertical ? VECTOR2I( 0, schIUScale.mmToIU( 1.27 ) ) : VECTOR2I( schIUScale.mmToIU( 1.27 ), 0 );
            BOOST_CHECK( actual == position + delta * direction );
        }
    }
}

BOOST_FIXTURE_TEST_CASE( NativeProbesAttachDirectlyToBareComponentPinsWithoutAddingWires,
                         KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "standard_library_led.kicad_sch" );LoadSchematic(file);
    auto& sheet=m_schematic->CurrentSheet();auto* screen=m_schematic->RootScreen();
    SCH_PIN* terminal=nullptr;
    for(auto* item:screen->Items().OfType(SCH_SYMBOL_T))
    {
        auto* symbol=static_cast<SCH_SYMBOL*>(item);
        if(symbol->GetRef(&sheet)!="R1")continue;
        for(auto* pin:symbol->GetPins(&sheet))if(pin->GetShownNumber()=="1")terminal=pin;
    }
    BOOST_REQUIRE(terminal);const auto at=terminal->GetPosition();
    std::vector<SCH_LINE*> remove;
    for(auto* item:screen->Items().OfType(SCH_LINE_T))
        if(auto* wire=static_cast<SCH_LINE*>(item);wire->IsWire()&&wire->HitTest(at,0))remove.push_back(wire);
    for(auto* wire:remove){screen->Remove(wire);delete wire;}
    const int tolerance=schIUScale.mmToIU(.1);
    for(auto kind:{PROBE_KIND::VOLTAGE,PROBE_KIND::OSCILLOSCOPE,PROBE_KIND::LOGIC,
                   PROBE_KIND::PWM,PROBE_KIND::SINE,PROBE_KIND::SQUARE})
    {
        const auto plan=PlanProbePlacement(*screen,at+VECTOR2I(tolerance/2,0),tolerance,kind,&sheet);
        BOOST_CHECK(plan.pin==terminal);BOOST_CHECK(!plan.wire);BOOST_CHECK(plan.anchor==at);
    }
    BOOST_CHECK_THROW(PlanProbePlacement(*screen,at,tolerance,PROBE_KIND::CURRENT,&sheet),std::runtime_error);
    SOURCE_PROBE_SETTINGS settings;settings.initialHigh=true;
    screen->Append(MakeProbeSymbol(PROBE_KIND::LOGIC,sheet,at,false,1,"Drive bare pin",settings).release());
    screen->Append(MakeProbeSymbol(PROBE_KIND::VOLTAGE,sheet,at,false,2,"Bare pin").release());
    auto* label=new SCH_LABEL(at,"DirectPin");screen->Append(label);
    m_schematic->ConnectionGraph()->Recalculate(m_schematic->Hierarchy(),true);
    const auto snapshot=CaptureSchematic(*m_schematic);
    BOOST_REQUIRE_EQUAL(snapshot.circuit.switches.size(),1u);
    BOOST_REQUIRE_EQUAL(snapshot.circuit.measurements.size(),1u);
    const auto source=snapshot.circuit.switches[0].component;
    BOOST_CHECK_EQUAL(terminal->Connection(&sheet)->Name(),label->Connection(&sheet)->Name());
    for(std::size_t i=0;i<snapshot.locations.size();++i)
        if(snapshot.locations[i].reference=="R1")
            BOOST_CHECK_EQUAL(snapshot.circuit.pinNodes[source].at("1"),snapshot.circuit.pinNodes[i].at("1"));
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(snapshot.circuit.netlist,snapshot.circuit.config);
    session.AdvanceTo(.001);
    BOOST_CHECK_GT(MeasurementValue(snapshot.circuit.measurements[0],session.Snapshot().latest),4.9);
    session.SetSourceValue(snapshot.circuit.switches[0].controlSource,0);session.AdvanceTo(.002);
    BOOST_CHECK_SMALL(MeasurementValue(snapshot.circuit.measurements[0],session.Snapshot().latest),1e-6);
}

BOOST_FIXTURE_TEST_CASE( SavedOscilloscopeProbeCapturesCapacitorCharge, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "scope_rc.kicad_sch" );
    LoadSchematic( file );
    const auto snapshot = CaptureSchematic( *m_schematic );
    BOOST_REQUIRE_EQUAL( snapshot.probes.size(), 1 );
    BOOST_REQUIRE_EQUAL( snapshot.circuit.measurements.size(), 1 );
    const auto& channel = snapshot.circuit.measurements.front();
    BOOST_CHECK( channel.scope && channel.connected );
    BOOST_CHECK_EQUAL( channel.name, "Capacitor" );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( snapshot.circuit.netlist, snapshot.circuit.config );
    session.AdvanceTo( .02 );
    const double early = MeasurementValue( channel, session.Snapshot().latest );
    session.AdvanceTo( .5 );
    const double later = MeasurementValue( channel, session.Snapshot().latest );
    BOOST_CHECK_GT( early, 0 );
    BOOST_CHECK_GT( later, early + .1 );
    BOOST_CHECK_LT( later, 5 );
}

BOOST_FIXTURE_TEST_CASE( SavedMeasurementProbesPreserveOrderAndComponentSelections, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "measurement_probes.kicad_sch" );
    LoadSchematic( file );
    const auto snapshot = CaptureSchematic( *m_schematic );
    BOOST_REQUIRE_EQUAL( snapshot.probes.size(), 4 );
    BOOST_REQUIRE_EQUAL( snapshot.circuit.measurements.size(), 10 );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( snapshot.circuit.netlist, snapshot.circuit.config );
    session.AdvanceTo( .02 );
    const auto sample = session.Snapshot().latest;
    std::vector<std::string> probeNames;
    double componentPower = 0, wirePower = 0;
    for( const auto& channel : snapshot.circuit.measurements )
    {
        const double value = MeasurementValue( channel, sample );
        BOOST_CHECK( channel.connected );
        if( channel.probe != NO_SIGNAL )
        {
            probeNames.push_back( channel.name );
            if( channel.quantity == MEASURE_QUANTITY::POWER ) wirePower = value;
        }
        else if( channel.quantity == MEASURE_QUANTITY::POWER ) componentPower += value;
    }
    const std::vector<std::string> expected{ "Supply", "B", "C", "D" };
    BOOST_CHECK( probeNames == expected );
    BOOST_CHECK_CLOSE( componentPower, wirePower, 1e-4 );
    BOOST_CHECK_GT( wirePower, .02 );
}

BOOST_FIXTURE_TEST_CASE( NativeHc00UnitsShareOnePoweredSimulationPackage, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "digital_74hc00.kicad_sch" );
    LoadSchematic( file );
    const auto snapshot = CaptureSchematic( *m_schematic, true );
    BOOST_REQUIRE_EQUAL( snapshot.locations.size(), 8 );
    BOOST_REQUIRE_EQUAL( snapshot.circuit.switches.size(), 2 );
    std::size_t component = 0;
    for( std::size_t i = 0; i < snapshot.locations.size(); ++i )
        if( snapshot.locations[i].reference == "U1" ) component = i;
    std::size_t physicalPins = 0;
    for( const auto& pin : snapshot.pins ) if( pin.component == component ) ++physicalPins;
    BOOST_CHECK_EQUAL( physicalPins, 14 );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( snapshot.circuit.netlist, snapshot.circuit.config ); session.AdvanceTo( .02 );
    auto level = [&]( const char* number )
    {
        for( const auto& pin : snapshot.circuit.logicPins )
            if( pin.component == component && pin.pin == number ) return PinLogicLevel( pin, session.Snapshot().latest );
        throw std::runtime_error( "Missing HC00 pin" );
    };
    BOOST_CHECK( level( "1" ) == LOGIC_LEVEL::LOW );
    BOOST_CHECK( level( "3" ) == LOGIC_LEVEL::HIGH );
    BOOST_CHECK( level( "9" ) == LOGIC_LEVEL::HIGH_Z );
    BOOST_CHECK( level( "8" ) == LOGIC_LEVEL::UNKNOWN );
    for( const auto& sw : snapshot.circuit.switches ) session.SetSourceValue( sw.controlSource, sw.off );
    session.AdvanceTo( .04 );
    BOOST_CHECK( level( "1" ) == LOGIC_LEVEL::HIGH );
    BOOST_CHECK( level( "2" ) == LOGIC_LEVEL::HIGH );
    BOOST_CHECK( level( "3" ) == LOGIC_LEVEL::LOW );
}

BOOST_FIXTURE_TEST_CASE( NativeAcRectifierUsesStandardSourceDiodeAndScope, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "analog_rectifier.kicad_sch" );
    LoadSchematic( file );
    const auto snapshot = CaptureSchematic( *m_schematic, true );
    BOOST_REQUIRE_EQUAL( snapshot.locations.size(), 4 );
    BOOST_REQUIRE_EQUAL( snapshot.circuit.measurements.size(), 5 );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( snapshot.circuit.netlist, snapshot.circuit.config ); session.AdvanceTo( .1 );
    bool scope = false;
    for( const auto& channel : snapshot.circuit.measurements )
        if( channel.scope )
        {
            scope = true;
            const double voltage = MeasurementValue( channel, session.Snapshot().latest );
            BOOST_CHECK( channel.connected ); BOOST_CHECK_GT( voltage, 3 ); BOOST_CHECK_LT( voltage, 5 );
        }
    BOOST_CHECK( scope );
}

BOOST_FIXTURE_TEST_CASE( Native555DemoHasConnectedScopeChannelsAndOscillates, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "ne555_astable.kicad_sch" );
    LoadSchematic( file ); const auto snapshot = CaptureSchematic( *m_schematic );
    BOOST_REQUIRE_EQUAL( snapshot.probes.size(), 2 );
    BOOST_REQUIRE_EQUAL( snapshot.circuit.measurements.size(), 5 );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( snapshot.circuit.netlist, snapshot.circuit.config );
    session.AdvanceTo( .1 );
    for( const auto& channel : snapshot.circuit.measurements )
        if( channel.scope )
        {
            BOOST_CHECK( channel.connected );
            const double value = MeasurementValue( channel, session.Snapshot().latest );
            BOOST_CHECK_GT( value, 0 ); BOOST_CHECK_LT( value, 9 );
        }
}

BOOST_FIXTURE_TEST_CASE( NativeRegulatorDemoMeasuresBothOutputs, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "linear_regulators.kicad_sch" );
    LoadSchematic( file ); const auto snapshot = CaptureSchematic( *m_schematic );
    BOOST_REQUIRE_EQUAL( snapshot.circuit.measurements.size(), 6 );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( snapshot.circuit.netlist, snapshot.circuit.config ); session.AdvanceTo( .02 );
    for( const auto& channel : snapshot.circuit.measurements )
        if( channel.quantity == MEASURE_QUANTITY::VOLTAGE )
            BOOST_CHECK_CLOSE( MeasurementValue( channel, session.Snapshot().latest ), 5, 1 );
}

BOOST_FIXTURE_TEST_CASE( PlacementAdapterCopiesUserProfileIntoNativeSymbolFields, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    struct PROFILE_ENV
    {
        std::string old = std::getenv( "CIRCUITALIVE_PROFILE_FILE" ) ? std::getenv( "CIRCUITALIVE_PROFILE_FILE" ) : "";
        std::filesystem::path file = std::filesystem::temp_directory_path() / ( "ca-native-profile-" + std::to_string( CIRCUITALIVE::ProcessId() ) + ".json" );
        PROFILE_ENV() { SetRuntimeEnvironment( "CIRCUITALIVE_PROFILE_FILE", PathUtf8(file) ); }
        ~PROFILE_ENV()
        {
            if( old.empty() ) UnsetRuntimeEnvironment( "CIRCUITALIVE_PROFILE_FILE" ); else SetRuntimeEnvironment( "CIRCUITALIVE_PROFILE_FILE", old );
            std::error_code error; std::filesystem::remove( file, error ); std::filesystem::remove( file.string() + ".lock", error );
        }
    } environment;
    LoadSchematic( DemoFile( "interactive_rc_led.kicad_sch" ) );
    SCH_SYMBOL* cap = nullptr;
    for( auto* item : m_schematic->RootScreen()->Items().OfType( SCH_SYMBOL_T ) )
    {
        auto* s = static_cast<SCH_SYMBOL*>( item );
        if( s->GetRef( &m_schematic->CurrentSheet() ) == "C1" ) cap = s;
    }
    BOOST_REQUIRE( cap );
    auto settings = ReadSymbolModelSettings( *cap, m_schematic->CurrentSheet(), "", "" );
    settings.modelFile = "builtin:capacitor"; settings.modelParameters = { { "capacitance", "22u" } };
    settings.modelPins = { { "p", "1" }, { "n", "2" } };
    MODEL_PROFILES().Save( settings );
    auto clear = settings; clear.modelFile.clear(); clear.modelPins.clear(); clear.modelParameters.clear();
    WriteSymbolModelSettings( *cap, clear );
    // Opening/capturing existing schematics must not apply user defaults retroactively.
    BOOST_CHECK( ReadSymbolModelSettings( *cap, m_schematic->CurrentSheet(), "", "" ).modelFile.empty() );
    ApplySavedSymbolModelSettings( *cap, m_schematic->CurrentSheet(), "", "" );
    const auto placed = ReadSymbolModelSettings( *cap, m_schematic->CurrentSheet(), "", "" );
    BOOST_CHECK_EQUAL( placed.modelFile, "builtin:capacitor" );
    BOOST_CHECK_EQUAL( placed.modelParameters.at( "capacitance" ), "22u" );
    BOOST_CHECK( !cap->GetField( "CA.Parameters" )->IsVisible() );
}

BOOST_FIXTURE_TEST_CASE( NativePowerSymbolsGenerateSuppliesAndKeepGlobalNetConnectivity, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "power_symbol_sources.kicad_sch" );
    LoadSchematic( file );
    auto s = CaptureSchematic( *m_schematic );
    BOOST_REQUIRE_EQUAL( s.locations.size(), 5 );
    BOOST_REQUIRE_EQUAL( s.circuit.currentWarnings.size(), 4 );
    std::map<wxString, std::size_t> parts;
    for( std::size_t i = 0; i < s.locations.size(); ++i ) parts[s.locations[i].reference] = i;
    BOOST_CHECK_EQUAL( s.circuit.pinNodes[parts.at( "R1" )].at( "1" ), s.circuit.pinNodes[parts.at( "R5" )].at( "1" ) );
    for( const auto& [ref, i] : parts ) BOOST_CHECK_EQUAL( s.circuit.pinNodes[i].at( "2" ), "0" );
    auto voltages = [&]( const SCHEMATIC_SNAPSHOT& snapshot )
    {
        INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
        session.Configure( snapshot.circuit.netlist, snapshot.circuit.config ); session.AdvanceTo( .02 );
        std::map<std::string, double> result;
        for( const auto& channel : snapshot.circuit.measurements )
            if( channel.quantity == MEASURE_QUANTITY::VOLTAGE ) result[channel.name] = MeasurementValue( channel, session.Snapshot().latest );
        return result;
    };
    auto v = voltages( s );
    BOOST_CHECK_CLOSE( v.at( "R1" ), 5, 1e-6 ); BOOST_CHECK_CLOSE( v.at( "R5" ), 5, 1e-6 );
    BOOST_CHECK_CLOSE( v.at( "R2" ), 24, 1e-6 ); BOOST_CHECK_CLOSE( v.at( "R3" ), -12, 1e-6 );
    BOOST_CHECK_CLOSE( v.at( "R4" ), 3.3, 1e-6 );
    // Power library ID +12V with edited Value +24V was already resolved above.
    // Editing that Value to +5V must join the existing +5V net, with no duplicated ideal source.
    for( auto* item : m_schematic->RootScreen()->Items().OfType( SCH_SYMBOL_T ) )
    {
        auto* symbol = static_cast<SCH_SYMBOL*>( item );
        if( symbol->GetLibId().Format() == "power:+12V" ) symbol->GetField( FIELD_T::VALUE )->SetText( "+5V" );
    }
    m_schematic->ConnectionGraph()->Recalculate( m_schematic->Hierarchy(), true );
    s = CaptureSchematic( *m_schematic );
    BOOST_CHECK_EQUAL( s.circuit.currentWarnings.size(), 3 );
    v = voltages( s ); BOOST_CHECK_CLOSE( v.at( "R2" ), 5, 1e-6 );
    BOOST_CHECK_EQUAL( s.circuit.pinNodes[parts.at( "R1" )].at( "1" ), s.circuit.pinNodes[parts.at( "R2" )].at( "1" ) );
}

BOOST_FIXTURE_TEST_CASE( NativeGroundWithGlobalLabelKeepsItsElectricalReference,
                         KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "power_symbol_sources.kicad_sch" );
    LoadSchematic( file );
    auto& sheet = m_schematic->CurrentSheet();
    SCH_PIN* groundPin = nullptr;
    for( auto* item : sheet.LastScreen()->Items().OfType( SCH_SYMBOL_T ) )
    {
        auto* symbol = static_cast<SCH_SYMBOL*>( item );
        if( symbol->GetLibId().Format() == "power:GND" )
        { groundPin = symbol->GetPins( &sheet ).front(); break; }
    }
    BOOST_REQUIRE( groundPin );
    sheet.LastScreen()->Append( new SCH_GLOBALLABEL( groundPin->GetPosition(), "CARD_DETECT" ) );
    m_schematic->ConnectionGraph()->Recalculate( m_schematic->Hierarchy(), true );
    BOOST_CHECK_EQUAL( groundPin->Connection( &sheet )->LocalName(), "CARD_DETECT" );
    const auto snapshot = CaptureSchematic( *m_schematic, true );
    for( std::size_t i = 0; i < snapshot.locations.size(); ++i )
        BOOST_CHECK_EQUAL( snapshot.circuit.pinNodes[i].at( "2" ), "0" );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( snapshot.circuit.netlist, snapshot.circuit.config ); session.AdvanceTo( .02 );
    for( const auto& channel : snapshot.circuit.measurements )
        if( channel.name == "R1" && channel.quantity == MEASURE_QUANTITY::VOLTAGE )
            BOOST_CHECK_CLOSE( MeasurementValue( channel, session.Snapshot().latest ), 5, 1e-6 );
}

namespace
{
void CheckNativePipeline( SCHEMATIC_SNAPSHOT snapshot, const wxString& reference )
{
    auto& c = snapshot.circuit;
    std::size_t ff = 0;
    while( ff < snapshot.locations.size() && snapshot.locations[ff].reference != reference ) ++ff;
    BOOST_REQUIRE_LT( ff, c.pinNodes.size() );
    const auto& nodes = c.pinNodes[ff];
    BOOST_CHECK_EQUAL( nodes.at( "3" ), nodes.at( "11" ) );
    BOOST_CHECK_EQUAL( nodes.at( "5" ), nodes.at( "12" ) );
    c.config.signals.clear(); const std::size_t first = 0;
    for( const auto& pin : { "3", "5", "9" } ) c.config.signals.push_back( "v(" + nodes.at( pin ) + ")" );
    BOOST_REQUIRE_EQUAL( c.switches.size(), 1u );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER ); session.Configure( c.netlist, c.config );
    session.AdvanceTo( .1 );
    session.SetSourceValue( c.switches[0].controlSource, c.switches[0].off ); session.AdvanceTo( .2 );
    auto sample = session.Snapshot().latest;
    BOOST_CHECK_LT( sample.values[first+1], .1 ); BOOST_CHECK_LT( sample.values[first+2], .1 );
    for( const bool data : { true, false } ) BOOST_TEST_CONTEXT( "DATA=" << data )
    {
        session.SetSourceValue( c.switches[0].controlSource, data ? c.switches[0].on : c.switches[0].off );
        bool previous = sample.values[first] > 3.5; unsigned edges = 0;
        const auto start = sample.time; double firstEdge = 0;
        for( unsigned tick = 1; tick < 15000; ++tick )
        {
            session.AdvanceTo( start + tick * 1e-5 ); sample = session.Snapshot().latest;
            const bool high = sample.values[first] > 3.5;
            if( high && !previous )
            {
                ++edges;
                const auto q1 = sample.values[first+1], q2 = sample.values[first+2];
                BOOST_TEST_MESSAGE( "edge=" << edges << " t=" << sample.time << " Q1=" << q1 << " Q2=" << q2 );
                if( data ) BOOST_CHECK_GT( q1, 4.8 ); else BOOST_CHECK_LT( q1, .2 );
                if( edges == 1 )
                {
                    firstEdge = sample.time;
                    if( data ) BOOST_CHECK_LT( q2, .2 ); else BOOST_CHECK_GT( q2, 4.8 );
                }
                else
                {
                    if( data ) BOOST_CHECK_GT( q2, 4.8 ); else BOOST_CHECK_LT( q2, .2 );
                    BOOST_TEST_MESSAGE( "Clock period=" << sample.time - firstEdge << " s" ); break;
                }
            }
            previous = high;
        }
        BOOST_CHECK_EQUAL( edges, 2u );
    }
}
}

BOOST_FIXTURE_TEST_CASE( Native555PipelineDemoRegistersDataOnSeparateRisingEdges, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "digital_74hc74_pipeline.kicad_sch" );
    LoadSchematic( file ); CheckNativePipeline( CaptureSchematic( *m_schematic ), "U2" );
}

BOOST_FIXTURE_TEST_CASE( AuditUserClockPipeline, KI_TEST::SCHEMATIC_TEST_FIXTURE, *boost::unit_test::disabled() )
{
    const char* path = std::getenv( "CIRCUITALIVE_PIPELINE_SCHEMATIC" ); BOOST_REQUIRE( path );
    LoadSchematic( wxFileName( wxString::FromUTF8( path ) ) );
    auto snapshot = CaptureSchematic( *m_schematic );
    CheckNativePipeline( std::move( snapshot ), "U3" );
}

BOOST_FIXTURE_TEST_CASE( AuditUserClockVisuals, KI_TEST::SCHEMATIC_TEST_FIXTURE, *boost::unit_test::disabled() )
{
    const char* path = std::getenv( "CIRCUITALIVE_PIPELINE_SCHEMATIC" );
    BOOST_REQUIRE( path );
    LoadSchematic( wxFileName( wxString::FromUTF8( path ) ) );
    auto circuit = CaptureSchematic( *m_schematic, true ).circuit;
    ConfigureVisualSignals( circuit );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config );
    EDITOR_SESSION_VIEW view;
    view.state = EDITOR_SESSION_STATE::RUNNING;
    unsigned clocks = 0, leds = 0;
    for( const double time : { .15, .18, .21, .24 } )
    {
        session.AdvanceTo( time );
        view.sample = session.Snapshot( true );
        UpdateVisualSignals( circuit, view, 1 );
        for( std::size_t i = 0; i < circuit.logicPins.size(); ++i )
            if( circuit.logicPins[i].reference == "U1" && circuit.logicPins[i].pin == "3" )
            {
                ++clocks;
                const auto period = view.sample.activity[circuit.leds.size() + i].period;
                BOOST_REQUIRE_GT( period, 0 );
                const double frequency = 1 / period;
                BOOST_CHECK_EQUAL( view.logicRapid.at( i ), frequency >= view.preferences.digitalCutoffHz );
                BOOST_TEST_MESSAGE( "U1.3 clock: " << frequency << " Hz" );
            }
        for( std::size_t i = 0; i < circuit.leds.size(); ++i )
            if( circuit.leds[i].reference == "D2" )
            {
                ++leds;
                const auto period = view.sample.activity[i].period;
                BOOST_REQUIRE_GT( period, 0 );
                if( 1 / period >= view.preferences.ledCutoffHz )
                    BOOST_CHECK_GT( view.ledCurrents.at( i ), .001 );
                else
                    BOOST_CHECK_EQUAL( view.ledCurrents.at( i ), view.sample.latest.values.at( circuit.leds[i].signal ) );
            }
    }
    BOOST_CHECK_EQUAL( clocks, 4u );
    BOOST_CHECK_EQUAL( leds, 4u );
}

BOOST_FIXTURE_TEST_CASE( AuditSavedProgrammableDeviceElectricalAndVisualPins,
                         KI_TEST::SCHEMATIC_TEST_FIXTURE, *boost::unit_test::disabled() )
{
    const char* path = std::getenv( "CIRCUITALIVE_MCU_AUDIT_SCHEMATIC" );
    BOOST_REQUIRE( path );
    const std::string reference = std::getenv( "CIRCUITALIVE_MCU_AUDIT_REFERENCE" )
            ? std::getenv( "CIRCUITALIVE_MCU_AUDIT_REFERENCE" ) : "U5";
    LoadSchematic( wxFileName( wxString::FromUTF8( path ) ) );
    SCH_IO_KICAD_SEXPR plugin;
    EESCHEMA_HELPERS::LoadProjectSheets( plugin, *m_schematic, wxString::FromUTF8( path ) );
    for( auto& sheet : m_schematic->Hierarchy() )
    {
        sheet.LastScreen()->UpdateLocalLibSymbolLinks();
        sheet.UpdateAllScreenReferences();
    }
    m_schematic->ConnectionGraph()->Recalculate( m_schematic->Hierarchy(), true );
    auto snapshot = CaptureSchematic( *m_schematic, true );
    auto& circuit = snapshot.circuit;
    ConfigureVisualSignals( circuit );
    const auto location = std::find_if( snapshot.locations.begin(), snapshot.locations.end(),
            [&]( const auto& item ) { return item.reference == wxString::FromUTF8( reference ); } );
    BOOST_REQUIRE( location != snapshot.locations.end() );
    const auto component = static_cast<std::size_t>( location - snapshot.locations.begin() );
    BOOST_REQUIRE( !circuit.config.programmableDevices.empty() );
    using JSON = nlohmann::json;
    JSON report = { { "schematic", path }, { "reference", reference },
            { "component", component }, { "sheet", location->sheet.ToStdString() },
            { "netlist", circuit.netlist }, { "signals", circuit.config.signals },
            { "step", circuit.config.step }, { "max_step", circuit.config.maxStep },
            { "accelerate_expressions", circuit.config.accelerateExpressions },
            { "mutable_elements", circuit.config.mutableElements },
            { "horizon", circuit.config.horizon },
            { "history_capacity", circuit.config.historyCapacity },
            { "devices", JSON::array() }, { "pins", JSON::array() },
            { "measurements", JSON::array() }, { "samples", JSON::array() } };
    for( const auto& device : circuit.config.programmableDevices )
    {
        report["devices"].push_back( PROTOCOL::SerializeProgrammableDevice( device ) );
        BOOST_TEST_MESSAGE( "MCU " << device.id << " device=" << device.device
                            << " clock=" << device.clockHz << " quantum=" << device.quantumSeconds );
    }
    for( const auto& pin : circuit.logicPins )
        if( pin.component == component )
            report["pins"].push_back( { { "physical", pin.pin },
                    { "node", circuit.pinNodes.at( component ).at( pin.pin ) },
                    { "signal", pin.voltage }, { "vcc", pin.vcc }, { "ground", pin.ground },
                    { "digital", pin.digital } } );
    for( const auto& channel : circuit.measurements )
        report["measurements"].push_back( { { "name", channel.name }, { "scope", channel.scope },
                { "connected", channel.connected }, { "positive", channel.positive },
                { "negative", channel.negative }, { "current", channel.current } } );
    auto save = [&]
    {
        if( const char* destination = std::getenv( "CIRCUITALIVE_MCU_AUDIT_REPORT" ) )
        {
            std::ofstream output( std::filesystem::u8path( destination ) );
            BOOST_REQUIRE( output );
            output << report.dump( 2 ) << '\n';
        }
    };
    save(); // Preserve the exact captured configuration even if the solver fails.
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config );
    const double until = std::getenv( "CIRCUITALIVE_MCU_AUDIT_UNTIL" )
            ? std::stod( std::getenv( "CIRCUITALIVE_MCU_AUDIT_UNTIL" ) ) : .005;
    BOOST_REQUIRE_GE( until, circuit.config.step );
    BOOST_REQUIRE_LE( until, circuit.config.horizon );
    double quantum = 1e-3;
    for( const auto& device : circuit.config.programmableDevices )
        quantum = std::min( quantum, device.quantumSeconds );
    const auto started = std::chrono::steady_clock::now();
    for( double target = circuit.config.step; ; )
    {
        session.AdvanceTo( target );
        EDITOR_SESSION_VIEW view;
        view.state = EDITOR_SESSION_STATE::RUNNING;
        view.sample = session.Snapshot( true );
        UpdateVisualSignals( circuit, view, 1 );
        JSON sample = { { "target", target }, { "time", view.sample.latest.time },
                { "values", view.sample.latest.values }, { "pins", JSON::array() },
                { "measurements", JSON::array() } };
        BOOST_TEST_MESSAGE( "MCU audit target=" << target << " actual=" << view.sample.latest.time );
        for( std::size_t i = 0; i < circuit.logicPins.size(); ++i )
        {
            const auto& pin = circuit.logicPins[i];
            if( pin.component != component ) continue;
            const double voltage = pin.voltage == NO_SIGNAL ? 0 : view.sample.latest.values.at( pin.voltage );
            sample["pins"].push_back( { { "physical", pin.pin }, { "voltage", voltage },
                    { "level", static_cast<int>( view.logicLevels.at( i ) ) } } );
            if( pin.pin == "1" || pin.pin == "7" || pin.pin == "8" || pin.pin == "19"
                || pin.pin == "20" || pin.pin == "22" )
                BOOST_TEST_MESSAGE( reference << '.' << pin.pin << " node="
                                    << circuit.pinNodes.at( component ).at( pin.pin )
                                    << " voltage=" << voltage << " level="
                                    << static_cast<int>( view.logicLevels.at( i ) ) );
        }
        for( const auto& channel : circuit.measurements )
        {
            const double value = MeasurementValue( channel, view.sample.latest );
            sample["measurements"].push_back( { { "name", channel.name }, { "value", value } } );
            BOOST_TEST_MESSAGE( "Probe " << channel.name << " scope=" << channel.scope << " value=" << value );
        }
        report["samples"].push_back( std::move( sample ) );
        save();
        if( target >= until ) break;
        target = std::min( until, view.sample.latest.time
                + std::min( .008, quantum * 512 / circuit.config.programmableDevices.size() ) );
    }
    report["wall_seconds"] = std::chrono::duration<double>( std::chrono::steady_clock::now() - started ).count();
    save();
}

BOOST_FIXTURE_TEST_CASE( NativeTitlesAndTextBoxesAreAnnotationsDuringInteractiveSimulation,
                         KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    LoadSchematic( DemoFile( "interactive_rc_led.kicad_sch" ) );
    const auto before = CaptureSchematic( *m_schematic );
    m_schematic->RootScreen()->Append( new SCH_TEXT( VECTOR2I(), ".Circuit title\n.notes" ) );
    m_schematic->RootScreen()->Append( new SCH_TEXTBOX( LAYER_NOTES, 0, FILL_T::NO_FILL,
                                                      ".tran 1u 10m\nText box title" ) );
    // A graphic/title symbol with no electrical pins must not require a model either.
    auto* title = new SCH_SYMBOL(); title->SetLibId( LIB_ID( "Graphic", "Title" ) );
    m_schematic->RootScreen()->Append( title );
    const auto after = CaptureSchematic( *m_schematic );
    BOOST_CHECK_EQUAL( before.circuit.netlist, after.circuit.netlist );
    BOOST_CHECK_EQUAL( before.locations.size(), after.locations.size() );
}

BOOST_FIXTURE_TEST_CASE( NativeExcludedInstanceBypassesBrokenModelAndPersistsWithoutChangingSettings,
                         KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "standard_library_led.kicad_sch" );
    LoadSchematic( file );
    auto findLed = [&]() -> SCH_SYMBOL*
    {
        for( auto* item : m_schematic->RootScreen()->Items().OfType( SCH_SYMBOL_T ) )
        {
            auto* symbol = static_cast<SCH_SYMBOL*>( item );
            if( symbol->GetRef( &m_schematic->CurrentSheet() ) == "D1" ) return symbol;
        }
        return nullptr;
    };
    auto* led = findLed(); BOOST_REQUIRE( led );
    auto settings = ReadSymbolModelSettings( *led, m_schematic->CurrentSheet(), "", "" );
    settings.modelFile = "missing-file.casim"; settings.modelParameters = {{ "forward_voltage", "3.2V" }};
    WriteSymbolModelSettings( *led, settings );
    BOOST_CHECK_THROW( CaptureSchematic( *m_schematic ), std::runtime_error );
    led->GetField( "CA.Parameters" )->SetText( "{invalid json" );
    BOOST_CHECK_THROW( ReadSymbolModelSettings( *led, m_schematic->CurrentSheet(), "", "" ), std::runtime_error );
    BOOST_CHECK_NO_THROW( ReadSymbolModelSettings( *led, m_schematic->CurrentSheet(), "", "", true ) );
    led->SetExcludedFromSim( true, &m_schematic->CurrentSheet(), "" );
    const auto excluded = CaptureSchematic( *m_schematic, true );
    BOOST_CHECK( excluded.circuit.leds.empty() );
    for( const auto& location : excluded.locations ) BOOST_CHECK( location.reference != "D1" );
    std::size_t observedPins = 0;
    for( const auto& pin : excluded.circuit.logicPins )
        if( pin.reference == "D1" )
        {
            ++observedPins;
            BOOST_CHECK( pin.observer );
            BOOST_CHECK( !pin.output );
            BOOST_CHECK( std::any_of( excluded.pins.begin(), excluded.pins.end(),
                [&]( const auto& location ) { return location.component == pin.component && location.pin == pin.pin; } ) );
        }
    BOOST_CHECK_EQUAL( observedPins, 2u );
    struct TEMP_PROJECT
    {
        std::filesystem::path path = std::filesystem::temp_directory_path()
                / ( "ca-exclusion-" + std::to_string( CIRCUITALIVE::ProcessId() ) );
        TEMP_PROJECT() { std::filesystem::create_directories( path ); }
        ~TEMP_PROJECT() { std::error_code ec; std::filesystem::remove_all( path, ec ); }
    } temporary;
    const auto saved = temporary.path / "standard_library_led.kicad_sch";
    SCH_IO_KICAD_SEXPR().SaveSchematicFile( wxString::FromUTF8( saved.string() ),
                                         m_schematic->GetTopLevelSheet( 0 ), m_schematic.get() );
    LoadSchematic( wxFileName( wxString::FromUTF8( saved.string() ) ) );
    led = findLed(); BOOST_REQUIRE( led );
    BOOST_CHECK( led->GetExcludedFromSim( &m_schematic->CurrentSheet(), "" ) );
    BOOST_CHECK_EQUAL( led->GetField( "CA.Model" )->GetText(), "missing-file.casim" );
    BOOST_CHECK_EQUAL( led->GetField( "CA.Parameters" )->GetText(), "{invalid json" );
    const auto circuit = CaptureSchematic( *m_schematic ).circuit;
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config ); session.AdvanceTo( .01 );
    BOOST_CHECK( session.Snapshot().state == SIM_SESSION_STATE::PAUSED );
    led->SetExcludedFromSim( false, &m_schematic->CurrentSheet(), "" );
    BOOST_CHECK_THROW( CaptureSchematic( *m_schematic ), std::runtime_error );
}

BOOST_FIXTURE_TEST_CASE( NativeExcludedSheetKeepsTerminalIndicatorsWithoutSimulatingItsComponents,
                         KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "standard_library_led.kicad_sch" );
    LoadSchematic( file );
    m_schematic->CurrentSheet().Last()->SetExcludedFromSim( true, &m_schematic->CurrentSheet(), "" );
    BOOST_REQUIRE( m_schematic->CurrentSheet().GetExcludedFromSim( "" ) );
    const auto snapshot = CaptureSchematic( *m_schematic, true );
    BOOST_CHECK( snapshot.locations.empty() );
    BOOST_CHECK( snapshot.circuit.leds.empty() );
    BOOST_CHECK( snapshot.circuit.switches.empty() );
    BOOST_CHECK( snapshot.circuit.adjustments.empty() );
    BOOST_CHECK( snapshot.circuit.config.programmableDevices.empty() );
    BOOST_REQUIRE( !snapshot.pins.empty() );
    BOOST_CHECK_EQUAL( snapshot.pins.size(), snapshot.circuit.logicPins.size() );
    for( const auto& location : snapshot.pins )
    {
        BOOST_CHECK_EQUAL( location.sheet, m_schematic->CurrentSheet().Path().AsString() );
        BOOST_CHECK( std::any_of( snapshot.circuit.logicPins.begin(), snapshot.circuit.logicPins.end(),
            [&]( const auto& pin ) { return pin.observer && pin.component == location.component
                                           && pin.pin == location.pin; } ) );
    }
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( snapshot.circuit.netlist, snapshot.circuit.config );
    session.AdvanceTo( 1e-6 );
    for( const auto& pin : snapshot.circuit.logicPins )
        BOOST_CHECK( PinDriveLevel( pin, session.Snapshot().latest ) == LOGIC_LEVEL::HIGH_Z );
}

BOOST_FIXTURE_TEST_CASE( CircuitAliveDemoSchematicsAllRunInteractively, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    const auto folder = std::filesystem::path( CIRCUITALIVE_TEST_EXAMPLES );
    std::size_t count = 0;
    for( const auto& entry : std::filesystem::recursive_directory_iterator( folder ) )
    {
        if( !IsDemoSchematic( entry.path() ) ) continue;
        BOOST_TEST_CONTEXT( entry.path().filename().string() )
        {
            auto project = entry.path(); project.replace_extension( ".kicad_pro" );
            BOOST_REQUIRE_MESSAGE( std::filesystem::is_regular_file( project ), "Open Demo Project requires " << project );
            try
            {
                LoadSchematic( wxFileName( wxString::FromUTF8( entry.path().string() ) ) );
                const auto c = CaptureSchematic( *m_schematic ).circuit;
                if( !HostConnectionRequests( c.config.programmableDevices ).empty() )
                {
                    BOOST_TEST_MESSAGE( "External demo requires explicit host authorization: " << entry.path() );
                    continue;
                }
                INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
                session.Configure( c.netlist, c.config ); session.AdvanceTo( .05 );
                const auto view = session.Snapshot();
                BOOST_CHECK( view.state == SIM_SESSION_STATE::PAUSED );
                for( const double v : view.latest.values ) BOOST_CHECK( std::isfinite( v ) );
                BOOST_TEST_MESSAGE( "PASS " << entry.path().filename().string() ); ++count;
            }
            catch( const std::exception& e ) { BOOST_ERROR( e.what() ); }
        }
    }
    BOOST_CHECK_GE( count, 12u );
}

BOOST_FIXTURE_TEST_CASE( LegacyRectifierDemoAssociatesNamedDiodeAndOriginalSineSource, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    const auto file = std::filesystem::path(CIRCUITALIVE_TEST_EXAMPLES).parent_path()/"rectifier/rectifier.kicad_sch";
    LoadSchematic( wxFileName(wxString::FromUTF8(file.string())) );
    bool diode=false,source=false;
    for(auto* item:m_schematic->RootScreen()->Items().OfType(SCH_SYMBOL_T))
    {
        auto* s=static_cast<SCH_SYMBOL*>(item);const auto ref=s->GetRef(&m_schematic->CurrentSheet());
        if(ref!="D1"&&ref!="V1")continue;
        const auto r=MODEL_REPOSITORY().Resolve(ReadSymbolModelSettings(*s,m_schematic->CurrentSheet(),"",file.parent_path().string()));
        if(ref=="D1"){diode=true;BOOST_CHECK_EQUAL(r.model.id,"diode_1n4148");BOOST_CHECK_EQUAL(r.pins.at("k"),"1");}
        else{source=true;BOOST_CHECK_EQUAL(r.parameters.at("frequency"),1000);BOOST_CHECK_EQUAL(r.parameters.at("amplitude"),1);}
    }
    BOOST_REQUIRE(diode&&source);const auto c=CaptureSchematic(*m_schematic).circuit;
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(c.netlist,c.config);session.AdvanceTo(.02);
    BOOST_CHECK(session.Snapshot().state==SIM_SESSION_STATE::PAUSED);
}

BOOST_FIXTURE_TEST_CASE( LegacyAmplifierDemoAssociates2n2222TransistorsAndRuns, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    const auto file=std::filesystem::path(CIRCUITALIVE_TEST_EXAMPLES).parent_path()/"amplifier-ac/amplifier-ac.kicad_sch";
    LoadSchematic(wxFileName(wxString::FromUTF8(file.string())));unsigned count=0;
    for(auto* item:m_schematic->RootScreen()->Items().OfType(SCH_SYMBOL_T))
    {
        auto* s=static_cast<SCH_SYMBOL*>(item);if(!s->GetRef(&m_schematic->CurrentSheet()).StartsWith("Q"))continue;
        const auto r=MODEL_REPOSITORY().Resolve(ReadSymbolModelSettings(*s,m_schematic->CurrentSheet(),"",file.parent_path().string()));
        BOOST_CHECK_EQUAL(r.model.id,"bjt_pn2222a");BOOST_CHECK_EQUAL(r.pins.at("c"),"1");BOOST_CHECK_EQUAL(r.pins.at("e"),"3");++count;
    }
    BOOST_REQUIRE_EQUAL(count,3u);const auto c=CaptureSchematic(*m_schematic).circuit;
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(c.netlist,c.config);session.AdvanceTo(.02);
    for(double value:session.Snapshot().latest.values)BOOST_CHECK(std::isfinite(value));
}

BOOST_FIXTURE_TEST_CASE( AuditAllSimulationDemos, KI_TEST::SCHEMATIC_TEST_FIXTURE,
                         *boost::unit_test::disabled() )
{
    const char* report = std::getenv( "CIRCUITALIVE_DEMO_AUDIT_REPORT" );
    std::ofstream output;
    if( report ) output.open( report );
    const auto root = std::filesystem::path( CIRCUITALIVE_TEST_EXAMPLES ).parent_path();
    for( const auto& entry : std::filesystem::recursive_directory_iterator( root ) )
    {
        if( !IsDemoSchematic( entry.path() ) ) continue;
        std::string status = "interactive", detail;
        try
        {
            LoadSchematic( wxFileName( wxString::FromUTF8( entry.path().string() ) ) );
            const auto c = CaptureSchematic( *m_schematic ).circuit;
            INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
            session.Configure( c.netlist, c.config ); session.AdvanceTo( .02 );
        }
        catch( const std::exception& e )
        {
            status = "requires_adaptation"; detail = e.what();
            std::replace( detail.begin(), detail.end(), '\n', ' ' );
            std::replace( detail.begin(), detail.end(), '\t', ' ' );
        }
        const auto path = std::filesystem::relative( entry.path(), root ).generic_string();
        BOOST_TEST_MESSAGE( status << " " << path << " " << detail );
        if( output ) output << path << '\t' << status << '\t' << detail << '\n';
    }
}

BOOST_FIXTURE_TEST_CASE( MemoryResourceFieldsPersistAndSelectedImagesLoad, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "memory_images.kicad_sch" );LoadSchematic(file);
    wxString romReference;
    for( auto* item : m_schematic->RootScreen()->Items().OfType( SCH_SYMBOL_T ) )
    {
        auto* symbol = static_cast<SCH_SYMBOL*>( item );
        const auto* model = symbol->GetField( "CA.Model" );
        if( !model ) continue;
        const bool rom = model->GetText() == "builtin:eprom_27c512_55";
        if( !rom && model->GetText() != "builtin:sram_62256" ) continue;
        auto settings = ReadSymbolModelSettings( *symbol, m_schematic->CurrentSheet(), "",
                file.GetPath().ToStdString() );
        settings.resources["image"] = { rom ? "memory_images/eprom_27c512.hex"
                                             : "memory_images/sram_initial.hex", "auto", 0 };
        WriteSymbolModelSettings( *symbol, settings );
        if( rom ) romReference = symbol->GetRef( &m_schematic->CurrentSheet() );
    }
    BOOST_REQUIRE( !romReference.IsEmpty() );
    auto c=CaptureSchematic(*m_schematic).circuit;
    BOOST_REQUIRE_EQUAL(c.config.memories.size(),2);
    std::size_t ram=0,rom=0;
    for(std::size_t i=0;i<c.config.memories.size();++i)(c.config.memories[i].writable?ram:rom)=i;
    BOOST_CHECK_EQUAL(c.config.memories[rom].initial.data[0],0x43);
    BOOST_CHECK_EQUAL(c.config.memories[rom].initial.data[0x8000],0x3c);
    BOOST_CHECK_EQUAL(c.config.memories[ram].initial.data[0],0x49);
    BOOST_CHECK_EQUAL(c.config.memories[ram].initial.known[0x200],255);
    for(auto* item:m_schematic->RootScreen()->Items().OfType(SCH_SYMBOL_T))
    {
        auto* symbol=static_cast<SCH_SYMBOL*>(item);
        if(symbol->GetRef(&m_schematic->CurrentSheet())!=romReference)continue;
        auto settings=ReadSymbolModelSettings(*symbol,m_schematic->CurrentSheet(),"",file.GetPath().ToStdString());
        BOOST_CHECK_EQUAL(settings.resources.at("image").path,"memory_images/eprom_27c512.hex");
        settings.resources["image"]={"data/arquivo com espaços.bin","bin",0x100};WriteSymbolModelSettings(*symbol,settings);
        BOOST_CHECK(!symbol->GetField("CA.Resources")->IsVisible());
        auto read=ReadSymbolModelSettings(*symbol,m_schematic->CurrentSheet(),"",settings.projectDirectory);
        BOOST_CHECK(read.resources==settings.resources);
        symbol->GetField("CA.Resources")->SetText("invalid json");symbol->SetExcludedFromSim(true,&m_schematic->CurrentSheet(),"");
        BOOST_CHECK_NO_THROW(CaptureSchematic(*m_schematic));
        settings.resources.clear();WriteSymbolModelSettings(*symbol,settings);BOOST_CHECK(symbol->GetField("CA.Resources")==nullptr);
    }
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(c.netlist,c.config);session.AdvanceTo(1e-6);
    BOOST_CHECK_EQUAL(session.ReadMemory(c.config.memories[rom].id,0,1).image.data[0],0x43);
    BOOST_CHECK_EQUAL(session.ReadMemory(c.config.memories[ram].id,0,1).image.data[0],0x49);
}

BOOST_FIXTURE_TEST_CASE( NativeSourceProbesPersistSettingsAndDriveTheirWireWithInternalGround,
                         KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "standard_library_led.kicad_sch" );LoadSchematic(file);
    auto& sheet=m_schematic->CurrentSheet();auto* screen=m_schematic->RootScreen();
    VECTOR2I supply;
    for(auto* item:screen->Items().OfType(SCH_SYMBOL_T))
    {
        auto* symbol=static_cast<SCH_SYMBOL*>(item);
        if(!symbol->GetRef(&sheet).StartsWith("V"))continue;
        for(const auto* pin:symbol->GetPins(&sheet))if(pin->GetShownNumber()=="1")supply=pin->GetPosition();
        screen->Remove(symbol);delete symbol;break;
    }
    BOOST_REQUIRE(supply!=VECTOR2I(0,0));
    SOURCE_PROBE_SETTINGS settings;settings.initialHigh=true;settings.high=3.3;settings.frequency=2500;settings.duty=.37;
    std::size_t sequence=1;
    for(auto kind:{PROBE_KIND::LOGIC,PROBE_KIND::PWM,PROBE_KIND::SINE,PROBE_KIND::SQUARE})
    {
        auto position=supply+VECTOR2I(0,schIUScale.mmToIU(10*int(sequence-1)));
        auto probe=MakeProbeSymbol(kind,sheet,position,false,sequence,"Stimulus",settings);
        BOOST_REQUIRE_EQUAL(probe->GetPins(&sheet).size(),1u);
        BOOST_CHECK(probe->GetExcludedFromBOM());BOOST_CHECK(probe->GetExcludedFromBoard());
        BOOST_CHECK_EQUAL(ReadSourceProbeSettings(*probe).frequency,2500);
        BOOST_CHECK(probe->GetField("CA.ProbeState")->IsVisible());
        if(kind==PROBE_KIND::SQUARE)probe->SetOrientation(SYM_ROTATE_COUNTERCLOCKWISE);
        screen->Append(probe.release());++sequence;
    }
    screen->Append(MakeProbeSymbol(PROBE_KIND::VOLTAGE,sheet,supply,false,sequence,"Driven").release());
    m_schematic->ConnectionGraph()->Recalculate(m_schematic->Hierarchy(),true);
    auto snapshot=CaptureSchematic(*m_schematic);
    BOOST_REQUIRE_EQUAL(snapshot.circuit.sourceProbes.size(),4u);
    BOOST_REQUIRE_EQUAL(snapshot.circuit.switches.size(),1u);
    BOOST_REQUIRE_EQUAL(snapshot.circuit.adjustments.size(),1u);
    BOOST_REQUIRE_EQUAL(snapshot.probes.size(),1u);
    for(const auto& [index,kind]:snapshot.circuit.sourceProbes)
    {
        BOOST_CHECK_EQUAL(snapshot.circuit.pinNodes[index].at("2"),"0");
        BOOST_CHECK(snapshot.locations[index].reference.StartsWith("#P"));
        if(kind==PROBE_KIND::SQUARE)BOOST_CHECK(snapshot.locations[index].axisX!=VECTOR2I(1,0));
    }
    SIMULATION_OVERLAY overlay;const auto index=snapshot.circuit.switches[0].component;
    BOOST_CHECK_EQUAL(overlay.SwitchAt(snapshot,sheet.Path().AsString(),snapshot.locations[index].body.Centre()),0);
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);
    session.Configure(snapshot.circuit.netlist,snapshot.circuit.config);session.AdvanceTo(.001);
    BOOST_CHECK_GT(MeasurementValue(snapshot.circuit.measurements[0],session.Snapshot().latest),3.2);
    session.SetSourceValue(snapshot.circuit.switches[0].controlSource,0);session.AdvanceTo(.002);
    BOOST_CHECK_SMALL(MeasurementValue(snapshot.circuit.measurements[0],session.Snapshot().latest),1e-5);
    const auto saved=std::filesystem::temp_directory_path()/("ca-source-"+std::to_string(ProcessId())+".kicad_sch");
    SCH_IO_KICAD_SEXPR().SaveSchematicFile(wxString::FromUTF8(saved.string()),m_schematic->GetTopLevelSheet(0),m_schematic.get());
    LoadSchematic(wxFileName(wxString::FromUTF8(saved.string())));
    snapshot=CaptureSchematic(*m_schematic);
    BOOST_REQUIRE_EQUAL(snapshot.circuit.sourceProbes.size(),4u);
    BOOST_CHECK(snapshot.circuit.switches[0].initiallyClosed);
    for(const auto& adjustment:snapshot.circuit.adjustments)BOOST_CHECK_EQUAL(adjustment.initial,.37);
    if( const char* demo = std::getenv("CIRCUITALIVE_SOURCE_PROBE_DEMO") )
        std::filesystem::copy_file(saved,std::filesystem::path(reinterpret_cast<const char8_t*>(demo)),
                                    std::filesystem::copy_options::overwrite_existing);
    std::filesystem::remove(saved);
}

BOOST_FIXTURE_TEST_CASE( DuplicatedSourceProbeReferencesAreRepairedAndTheirControlsStayIndependent,
                         KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "standard_library_led.kicad_sch" );
    LoadSchematic( file );
    auto& sheet = m_schematic->CurrentSheet(); auto* screen = sheet.LastScreen();
    SOURCE_PROBE_SETTINGS settings; settings.initialHigh = true;
    auto original = MakeProbeSymbol( PROBE_KIND::LOGIC, sheet,
            VECTOR2I( schIUScale.mmToIU( 80 ), schIUScale.mmToIU( 130 ) ), false, 14, "Original", settings );
    auto* copy = static_cast<SCH_SYMBOL*>( original->Duplicate( IGNORE_PARENT_GROUP ) );
    copy->Move( VECTOR2I( schIUScale.mmToIU( 10 ), 0 ) );
    settings.initialHigh = false; WriteSourceProbeSettings( *copy, PROBE_KIND::LOGIC, settings );
    const auto originalId = original->m_Uuid.AsString(), copyId = copy->m_Uuid.AsString();
    screen->Append( original.release() ); screen->Append( copy );
    m_schematic->ConnectionGraph()->Recalculate( m_schematic->Hierarchy(), true );
    BOOST_CHECK_THROW( CaptureSchematic( *m_schematic ), std::runtime_error );
    EnsureUniqueProbeIdentities( *m_schematic );
    m_schematic->ConnectionGraph()->Recalculate( m_schematic->Hierarchy(), true );
    auto snapshot = CaptureSchematic( *m_schematic );
    std::size_t first = 0, second = 0;
    for( std::size_t i = 0; i < snapshot.locations.size(); ++i )
    {
        if( snapshot.locations[i].uuid == originalId ) first = i;
        if( snapshot.locations[i].uuid == copyId ) second = i;
    }
    BOOST_REQUIRE( first != second );
    snapshot.circuit.config.signals = { "v(" + snapshot.circuit.pinNodes[first].at( "1" ) + ")",
                                        "v(" + snapshot.circuit.pinNodes[second].at( "1" ) + ")" };
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( snapshot.circuit.netlist, snapshot.circuit.config ); session.AdvanceTo( 1e-6 );
    BOOST_CHECK_GT( session.Snapshot().latest.values.at( 0 ), 4.9 );
    BOOST_CHECK_SMALL( session.Snapshot().latest.values.at( 1 ), .01 );
}

BOOST_FIXTURE_TEST_CASE( LedGlowFollowsOffCenterJunctionAcrossRotationsAndMirrors, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "simulation_outputs_ir_audio.kicad_sch" );LoadSchematic(file);
    SCH_SYMBOL* led=nullptr;
    auto& sheet=m_schematic->CurrentSheet();
    for(auto* item:m_schematic->RootScreen()->Items().OfType(SCH_SYMBOL_T))
    {
        auto* symbol=static_cast<SCH_SYMBOL*>(item);
        if(symbol->GetRef(&sheet)=="D1")led=symbol;
    }
    BOOST_REQUIRE(led);const auto pins=led->GetPins(&sheet);BOOST_REQUIRE_EQUAL(pins.size(),2u);
    // Model an off-center library anchor like CQY99, without relying on an
    // external symbol library. The emission arrows/bounding box are irrelevant.
    const VECTOR2I offset(schIUScale.mmToIU(-1.27),0);
    for(auto* pin:pins)
    {
        BOOST_REQUIRE(pin->GetLibPin());
        auto* libPin=pin->GetLibPin();libPin->SetPosition(libPin->GetLocalPosition()+offset);
    }
    for(int orientation:std::array<int,6>{SYM_ORIENT_0,SYM_ORIENT_90,SYM_ORIENT_180,SYM_ORIENT_270,
                         SYM_ORIENT_0+SYM_MIRROR_X,SYM_ORIENT_90+SYM_MIRROR_Y})
    {
        led->SetOrientation(orientation);
        const auto snapshot=CaptureSchematic(*m_schematic);
        const auto location=std::find_if(snapshot.locations.begin(),snapshot.locations.end(),
                [](const auto& loc){return loc.reference=="D1";});
        BOOST_REQUIRE(location!=snapshot.locations.end());
        const auto expected=led->GetPosition()+led->GetTransform().TransformCoordinate(offset);
        BOOST_CHECK(location->lightPosition==expected);
        BOOST_CHECK(location->lightPosition!=location->position);
    }
}

BOOST_FIXTURE_TEST_CASE( NativeOutputDemoPreservesOpticalLinksAndRuns, KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "simulation_outputs_ir_audio.kicad_sch" );LoadSchematic(file);
    auto snapshot=CaptureSchematic(*m_schematic);
    BOOST_REQUIRE_EQUAL(snapshot.circuit.links.size(),1u);
    BOOST_CHECK_EQUAL(snapshot.circuit.segments.size(),8u);
    BOOST_CHECK_EQUAL(snapshot.circuit.config.audioChannels.size(),2u);
    const auto& pair=snapshot.circuit.links[0];BOOST_CHECK_EQUAL(pair.medium,"ir");
    std::set<wxString> references={snapshot.locations[pair.first].reference,snapshot.locations[pair.second].reference};
    BOOST_CHECK(references==std::set<wxString>({"D1","U1"}));
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(snapshot.circuit.netlist,snapshot.circuit.config);session.AdvanceTo(.0005);
    const auto sample=session.Snapshot();BOOST_CHECK(!sample.audio.empty());
    auto receiver=std::find_if(snapshot.locations.begin(),snapshot.locations.end(),[](const auto& loc){return loc.reference=="U1";})-snapshot.locations.begin();
    const auto signal="v("+snapshot.circuit.pinNodes.at(receiver).at("1")+")";
    const auto index=std::find(snapshot.circuit.config.signals.begin(),snapshot.circuit.config.signals.end(),signal)-snapshot.circuit.config.signals.begin();
    BOOST_CHECK_LT(sample.latest.values.at(index),.15);
    for(auto* item:m_schematic->RootScreen()->Items().OfType(SCH_SYMBOL_T))
    {
        auto* symbol=static_cast<SCH_SYMBOL*>(item);if(symbol->GetRef(&m_schematic->CurrentSheet())!="D1")continue;
        auto settings=ReadSymbolModelSettings(*symbol,m_schematic->CurrentSheet(),"",file.GetPath().ToStdString());
        BOOST_REQUIRE_EQUAL(settings.linkedComponents.size(),1u);
        WriteSymbolModelSettings(*symbol,settings);BOOST_CHECK(!symbol->GetField("CA.Links")->IsVisible());
        settings.linkedComponents.clear();WriteSymbolModelSettings(*symbol,settings);BOOST_CHECK(symbol->GetField("CA.Links")==nullptr);
    }
    BOOST_CHECK(CaptureSchematic(*m_schematic).circuit.links.empty());
}

BOOST_AUTO_TEST_CASE( DisplayPositionBelongsToTheInstanceAndPreservesModelSettings )
{
    const BOX2I body( VECTOR2I( schIUScale.mmToIU( 10 ), schIUScale.mmToIU( 20 ) ),
                      VECTOR2I( schIUScale.mmToIU( 20 ), schIUScale.mmToIU( 10 ) ) );
    CONTROL_VISUAL model; model.custom = true; model.x = 1.05; model.y = .1; model.width = 2.1; model.height = .3;
    const VECTOR2I delta( schIUScale.mmToIU( 400 ), schIUScale.mmToIU( -160 ) );
    const auto moved = MoveDisplayVisual( body, model, VECTOR2D( delta ) );
    BOOST_CHECK( ControlBounds( body, moved ).GetOrigin() == ControlBounds( body, model ).GetOrigin() + delta );
    BOOST_CHECK( ControlBounds( body, moved ).GetSize() == ControlBounds( body, model ).GetSize() );
    SCH_SYMBOL symbol, peer;
    WriteSymbolDisplayPosition( symbol, moved );
    BOOST_REQUIRE( symbol.GetField( "CA.DisplayPosition" ) );
    BOOST_CHECK( !symbol.GetField( "CA.DisplayPosition" )->IsVisible() );
    BOOST_CHECK( peer.GetField( "CA.DisplayPosition" ) == nullptr );
    const auto saved = symbol.GetField( "CA.DisplayPosition" )->GetText();
    CIRCUIT_COMPONENT settings; settings.modelFile = "builtin:lcd1602_parallel"; settings.modelParameters["supply_min"] = "2.7";
    WriteSymbolModelSettings( symbol, settings );
    BOOST_CHECK_EQUAL( symbol.GetField( "CA.DisplayPosition" )->GetText(), saved );
    SCH_SYMBOL reopened( symbol );
    auto restored = model;
    ApplySymbolDisplayPosition( reopened, body, restored );
    BOOST_CHECK( restored == moved );
    auto movedBody = body; const VECTOR2I symbolDelta( 1800, -2400 ); movedBody.Move( symbolDelta );
    auto followsSymbol = model;
    ApplySymbolDisplayPosition( reopened, movedBody, followsSymbol );
    BOOST_CHECK( ControlBounds( movedBody, followsSymbol ).GetOrigin() == ControlBounds( body, moved ).GetOrigin() + symbolDelta );
    CONTROL_VISUAL defaultVisual;
    const auto defaultMoved = MoveDisplayVisual( body, defaultVisual, VECTOR2D( delta ) );
    BOOST_CHECK( ControlBounds( body, defaultMoved ).GetSize() == ControlBounds( body, defaultVisual ).GetSize() );
    for( const auto* invalid : { "broken json", "{\"x\":1e20,\"y\":0}", "{\"x\":0}" } )
    {
        reopened.GetField( "CA.DisplayPosition" )->SetText( invalid );
        auto fallback = model;
        BOOST_CHECK_NO_THROW( ApplySymbolDisplayPosition( reopened, body, fallback ) );
        BOOST_CHECK( fallback == model );
    }
}

BOOST_AUTO_TEST_CASE( DisplayPresentationCacheKeepsCharactersBacklightAndVisibleCursorChanges )
{
    nlohmann::json state = { { "cells", { 65, 66 } }, { "cgram", { 0, 1 } },
        { "backlight", true }, { "cursor", false }, { "blink", false }, { "address", 0 } };
    const auto key = DisplayPresentationKey( state.dump() );
    state["address"] = 1;
    BOOST_CHECK_EQUAL( key, DisplayPresentationKey( state.dump() ) );
    for( const auto* property : { "cursor", "blink", "backlight" } )
    {
        auto changed = state; changed[property] = !changed[property].get<bool>();
        BOOST_CHECK( key != DisplayPresentationKey( changed.dump() ) );
    }
    auto text = state; text["cells"][0] = 67;
    BOOST_CHECK( key != DisplayPresentationKey( text.dump() ) );
    auto glyph = state; glyph["cgram"][0] = 31;
    BOOST_CHECK( key != DisplayPresentationKey( glyph.dump() ) );
    state["cursor"] = true;
    const auto cursor = DisplayPresentationKey( state.dump() ); state["address"] = 2;
    BOOST_CHECK( cursor != DisplayPresentationKey( state.dump() ) );
    BOOST_CHECK_EQUAL( DisplayPresentationKey( "invalid" ), "invalid" );
}

BOOST_AUTO_TEST_CASE( DisplayHitTestingUsesTheMovedScreenAndVisibleSheet )
{
    SCHEMATIC_SNAPSHOT circuit;
    SYMBOL_LOCATION location; location.sheet = "/page";
    location.body = BOX2I( VECTOR2I( 20000, 30000 ), VECTOR2I( 120000, 60000 ) );
    circuit.locations.push_back( location );
    MODEL_DISPLAY appearance; appearance.type = "hd44780";
    circuit.circuit.displays.push_back( { 0, "DS1", appearance } );
    circuit.circuit.displays.push_back( { 0, "DS2", appearance } );
    EDITOR_SESSION_VIEW session; session.sample.presentation["DS1"] = "{}";
    SIMULATION_OVERLAY overlay;
    const VECTOR2I center = location.body.Centre();
    BOOST_CHECK_EQUAL( overlay.DisplayAt( circuit, session, "/page", center ), 0 );
    session.sample.presentation["DS2"] = "{}";
    BOOST_CHECK_EQUAL( overlay.DisplayAt( circuit, session, "/page", center ), 1 );
    circuit.circuit.displays[1].appearance.visual.visible = false;
    BOOST_CHECK_EQUAL( overlay.DisplayAt( circuit, session, "/page", center ), 0 );
    BOOST_CHECK_EQUAL( overlay.DisplayAt( circuit, session, "/other", center ), -1 );
    auto& visual = circuit.circuit.displays[0].appearance.visual;
    const VECTOR2I delta( 600000, -400000 );
    visual = MoveDisplayVisual( location.body, visual, VECTOR2D( delta ) );
    BOOST_CHECK_EQUAL( overlay.DisplayAt( circuit, session, "/page", center ), -1 );
    BOOST_CHECK_EQUAL( overlay.DisplayAt( circuit, session, "/page", center + delta ), 0 );
}

BOOST_FIXTURE_TEST_CASE(AuditDisplayProjectThroughput,KI_TEST::SCHEMATIC_TEST_FIXTURE,*boost::unit_test::disabled())
{
    const char* file=std::getenv("CIRCUITALIVE_DISPLAY_SCHEMATIC");BOOST_REQUIRE(file);
    LoadSchematic(wxFileName(wxString::FromUTF8(file)));auto circuit=CaptureSchematic(*m_schematic,true).circuit;
    ConfigureVisualSignals(circuit);const std::optional<SIM_SNAPSHOT_OBSERVATIONS> observations=ConfigureSessionHistory(circuit);
    nlohmann::json report=nlohmann::json::array();
    if(const char* directory=std::getenv("CIRCUITALIVE_DISPLAY_AUDIT_PARTS"))
    {
        std::filesystem::create_directories(directory);unsigned index=0;
        for(const auto& part:BuildAnalogPartitions(circuit.netlist,circuit.config))
        {
            const auto& config=part.config;
            nlohmann::json request={{"op","configure"},{"netlist",part.netlist},{"step",config.step},{"max_step",config.maxStep},
                {"horizon",2},{"capacity",config.historyCapacity},{"signals",config.signals},{"uic",config.useInitialConditions},
                {"accelerate_expressions",config.accelerateExpressions},{"display_network",config.accelerateDisplayNetwork},
                {"programmable_devices",nlohmann::json::array()}};
            if(config.historySignals)request["history_signals"]=*config.historySignals;
            for(const auto& device:config.programmableDevices)request["programmable_devices"].push_back(PROTOCOL::SerializeProgrammableDevice(device));
            std::ofstream(std::filesystem::path(directory)/("part"+std::to_string(index++)+".json"))<<request.dump();
        }
    }
    for(bool before:{true,false})
    {
        const char* previous=std::getenv("CIRCUITALIVE_DISPLAY_BEFORE_WORKER");if(before&&!previous)continue;
        auto config=circuit.config;
        if(before)for(auto& device:config.programmableDevices)if(device.engine=="native"&&device.device=="hd44780")
        {
            device.engine="javascript";device.autonomousWindowSeconds=.001;
            const auto model=MODEL_REPOSITORY().SelectModel(CIRCUIT_COMPONENT{"DS1","Display_Character:HY1602E","HY1602E",{}});
            std::ifstream input(model.file.parent_path().parent_path()/"runtime/simulation-devices.js");
            device.source=std::string(std::istreambuf_iterator<char>(input),{});BOOST_REQUIRE(!device.source.empty());
        }
        ANALOG_SIM_SESSION session(before?previous:CIRCUITALIVE_TEST_WORKER);session.Configure(circuit.netlist,config);session.AdvanceTo(.02);
        const auto initial=session.Snapshot(true,observations).latest.time;const auto begin=std::chrono::steady_clock::now();
        unsigned frames=125;
        std::size_t historyPoints=0;
        if(const char* count=std::getenv("CIRCUITALIVE_DISPLAY_AUDIT_FRAMES"))frames=std::stoul(count);
        BOOST_REQUIRE(frames>0&&frames<=10000);
        for(unsigned frame=1;frame<=frames;++frame)
        {session.AdvanceTo(initial+frame*.008);historyPoints+=session.Snapshot(true,observations).history.size();}
        const double wall=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();
        const auto snapshot=session.Snapshot();const auto simulated=snapshot.latest.time-initial;
        report.push_back({{"phase",before?"before":"after"},{"simulated",simulated},{"wall",wall},{"speed",simulated/wall},
            {"segments",circuit.segments.size()},{"lcds",circuit.displays.size()},{"signals",config.signals.size()},{"max_step",config.maxStep},
            {"partitions",session.PartitionCount()},{"history_points",historyPoints}});
        for(const auto& [index,limit]:observations->warningLimits)report.back()["warning_limits"][config.signals[index]]=limit;
        report.back()["scope_signals"]=observations->history.size();
        if(const char* expected=std::getenv("CIRCUITALIVE_DISPLAY_EXPECT_TEXT"))
        {
            BOOST_REQUIRE(!circuit.displays.empty());
            const auto display=snapshot.presentation.find(circuit.displays.front().reference);
            BOOST_REQUIRE(display!=snapshot.presentation.end());const auto state=nlohmann::json::parse(display->second);
            BOOST_CHECK(state.at("powered").get<bool>());BOOST_CHECK(state.at("display").get<bool>());
            std::string text;for(const auto& cell:state.at("cells"))text+=static_cast<char>(cell.get<unsigned>());
            BOOST_CHECK_MESSAGE(text.starts_with(expected),"LCD state: "<<state.dump());
        }
        BOOST_TEST_MESSAGE(report.back().dump());
    }
    if(const char* output=std::getenv("CIRCUITALIVE_DISPLAY_AUDIT_REPORT"))std::ofstream(output)<<report.dump(2)<<'\n';
}

BOOST_FIXTURE_TEST_CASE( ProbeAnnotationsMatchScopeNamesWithoutStartingSimulation,
                         KI_TEST::SCHEMATIC_TEST_FIXTURE )
{
    wxFileName file = DemoFile( "standard_library_led.kicad_sch" );
    LoadSchematic( file );
    auto& sheet = m_schematic->CurrentSheet();
    auto* screen = sheet.LastScreen();
    VECTOR2I supply;
    for( auto* item : screen->Items().OfType( SCH_SYMBOL_T ) )
    {
        auto* symbol = static_cast<SCH_SYMBOL*>( item );
        if( symbol->GetRef( &sheet ).StartsWith( "V" ) )
            for( const auto* pin : symbol->GetPins( &sheet ) )
                if( pin->GetShownNumber() == "1" ) supply = pin->GetPosition();
    }
    BOOST_REQUIRE( supply != VECTOR2I( 0, 0 ) );
    auto automatic = MakeProbeSymbol( PROBE_KIND::OSCILLOSCOPE, sheet,
            supply + VECTOR2I( schIUScale.mmToIU( 20 ), 0 ), false, 1, "" );
    auto* first = automatic.get();
    first->SetOrientation( SYM_ROTATE_COUNTERCLOCKWISE );
    screen->Append( automatic.release() );
    screen->Append( MakeProbeSymbol( PROBE_KIND::OSCILLOSCOPE, sheet,
            supply, false, 2, "OUT" ).release() );
    screen->Append( MakeProbeSymbol( PROBE_KIND::OSCILLOSCOPE, sheet,
            supply, false, 3, "OUT" ).release() );
    screen->Append( MakeProbeSymbol( PROBE_KIND::OSCILLOSCOPE, sheet,
            supply, false, 27, "" ).release() );
    auto* label = new SCH_LABEL( supply, "SupplySense" );
    screen->Append( label );
    auto check = [&]( const std::string& firstName, const std::string& lastName )
    {
        m_schematic->ConnectionGraph()->Recalculate( m_schematic->Hierarchy(), true );
        const auto annotations = CaptureProbeAnnotations( *m_schematic );
        const auto captured = CaptureSchematic( *m_schematic );
        BOOST_REQUIRE_EQUAL( annotations.size(), 4u );
        BOOST_REQUIRE_EQUAL( captured.circuit.measurements.size(), annotations.size() );
        for( std::size_t i = 0; i < annotations.size(); ++i )
            BOOST_CHECK_EQUAL( annotations[i].name, captured.circuit.measurements[i].name );
        BOOST_CHECK_EQUAL( annotations[0].name, firstName );
        BOOST_CHECK_EQUAL( annotations[1].name, "OUT" );
        BOOST_CHECK_EQUAL( annotations[2].name, "OUT 2" );
        BOOST_CHECK_EQUAL( annotations[3].name, lastName );
        const auto expected = first->GetPosition() + first->GetTransform().TransformCoordinate(
                VECTOR2I( schIUScale.mmToIU( 2.54 ), schIUScale.mmToIU( -4 ) ) );
        BOOST_CHECK( annotations[0].position == expected );
        BOOST_CHECK( annotations[0].sheet == sheet.Path().AsString() );
    };
    check( "A", "SupplySense" );
    first->GetField( FIELD_T::VALUE )->SetText( "Sense" );
    label->SetText( "OUTPUT" );
    check( "Sense", "OUTPUT" );
}

BOOST_AUTO_TEST_CASE( ProbeOverlayKeepsLogicDigitsAndNamesIndependentOfPainterTextState )
{
    struct RECORDING_GAL : KIGFX::GAL
    {
        using KIGFX::GAL::GAL;
        unsigned whiteSegments = 0;
        std::vector<VECTOR2D> digitPoints;
        std::vector<wxString> labels;
        void DrawLine( const VECTOR2D& a, const VECTOR2D& b ) override
        {
            if( GetStrokeColor() == KIGFX::COLOR4D( 1, 1, 1, 1 ) )
            {
                ++whiteSegments; digitPoints.push_back( a ); digitPoints.push_back( b );
            }
        }
        void DrawPolygon( const std::deque<VECTOR2D>& points ) override
        {
            if( GetStrokeColor() == KIGFX::COLOR4D( 1, 1, 1, 1 ) )
                digitPoints.insert( digitPoints.end(), points.begin(), points.end() );
        }
        void BitmapText( const wxString& text, const VECTOR2I&, const EDA_ANGLE& ) override
        {
            BOOST_CHECK( GetHorizontalJustify() == GR_TEXT_H_ALIGN_CENTER );
            BOOST_CHECK( GetVerticalJustify() == GR_TEXT_V_ALIGN_CENTER );
            BOOST_CHECK( !IsTextMirrored() );
            labels.push_back( text );
        }
    };
    KIGFX::GAL_DISPLAY_OPTIONS options;
    RECORDING_GAL gal( options );
    KIGFX::VIEW view;
    view.SetGAL( &gal );
    SCHEMATIC_SNAPSHOT captured;
    captured.circuit.switches.push_back( { 0, "Vlogic" } );
    captured.circuit.sourceProbes[0] = PROBE_KIND::LOGIC;
    captured.locations.push_back( {} );
    captured.locations[0].sheet = "page";
    captured.locations[0].position = { schIUScale.mmToIU( 50 ), schIUScale.mmToIU( 50 ) };
    EDITOR_SESSION_VIEW session;
    session.state = EDITOR_SESSION_STATE::RUNNING;
    SIMULATION_OVERLAY overlay;
    for( const auto& axis : { VECTOR2I( 1, 0 ), VECTOR2I( -1, 0 ), VECTOR2I( 0, 1 ), VECTOR2I( 0, -1 ) } )
        for( bool high : { false, true } )
        {
            captured.locations[0].axisX = axis;
            captured.locations[0].axisY = { -axis.y, axis.x };
            session.switches = { high };
            gal.SetTextMirrored( true );
            gal.SetHorizontalJustify( GR_TEXT_H_ALIGN_RIGHT );
            gal.SetVerticalJustify( GR_TEXT_V_ALIGN_BOTTOM );
            gal.digitPoints.clear();
            overlay.Render( captured, session, "page" );
            overlay.ViewDraw( LAYER_GP_OVERLAY, &view );
            BOOST_REQUIRE( !gal.digitPoints.empty() );
            const auto center = captured.locations[0].position
                    + axis * schIUScale.mmToIU( -2.975 );
            for( const auto& point : gal.digitPoints )
            {
                BOOST_CHECK_LT( std::abs( point.x - center.x ), schIUScale.mmToIU( .4 ) );
                BOOST_CHECK_LT( std::abs( point.y - center.y ), schIUScale.mmToIU( .5 ) );
            }
            BOOST_CHECK( gal.IsTextMirrored() );
            BOOST_CHECK( gal.GetHorizontalJustify() == GR_TEXT_H_ALIGN_RIGHT );
            BOOST_CHECK( gal.GetVerticalJustify() == GR_TEXT_V_ALIGN_BOTTOM );
        }
    BOOST_CHECK_GT( gal.whiteSegments, 0u );
    overlay.RenderProbeAnnotations( { { "page", {}, "A" }, { "other", {}, "Hidden" },
                                     { "page", {}, "CLK" } }, "page" );
    overlay.ViewDraw( LAYER_GP_OVERLAY, &view );
    BOOST_REQUIRE_EQUAL( gal.labels.size(), 2u );
    BOOST_CHECK_EQUAL( gal.labels[0], "A" );
    BOOST_CHECK_EQUAL( gal.labels[1], "CLK" );
    BOOST_CHECK( gal.IsTextMirrored() );
}
