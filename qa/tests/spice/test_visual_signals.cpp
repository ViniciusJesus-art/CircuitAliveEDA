/* Copyright (C) 2026 CircuitAliveEDA contributors. SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <circuitalive/simulation_model.h>
#include <circuitalive/visual_signals.h>
#include <sim/platform_runtime.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace CIRCUITALIVE;

namespace
{
struct PROGRAMMABLE_VISUAL_FILES
{
    std::filesystem::path directory = std::filesystem::temp_directory_path()
            / ( "ca-visual-mcu-" + std::to_string( ProcessId() ) );
    PROGRAMMABLE_VISUAL_FILES() { std::filesystem::create_directories( directory ); }
    ~PROGRAMMABLE_VISUAL_FILES()
    {
        std::error_code error;
        std::filesystem::remove_all( directory, error );
    }
};

CIRCUIT_SNAPSHOT PulseCircuit( bool fast )
{
    CIRCUIT_SNAPSHOT circuit;
    circuit.netlist = "Visual pulse test\nVdrive out 0 PULSE(0 5 0 1u 1u "
            + std::string( fast ? "200u 1m" : "250m 500m" )
            + ")\nR1 out load 330\nVsense load anode 0\nD1 anode 0 DLED\n"
              ".model DLED D(IS=1e-18 N=2)\n.end\n";
    circuit.config.signals = { "i(Vsense)", "v(out)" };
    circuit.config.horizon = 2;
    circuit.config.step = circuit.config.maxStep = fast ? 1e-5 : 1e-3;
    circuit.config.historyCapacity = 1; // Deliberately cannot retain a whole cycle.
    circuit.leds.push_back( { 0, 0, .01, .02, "D1" } );
    LOGIC_PIN pin;
    pin.voltage = 1;
    circuit.logicPins.push_back( pin );
    ConfigureVisualSignals( circuit );
    return circuit;
}

template<typename Predicate>
EDITOR_SESSION_VIEW AwaitVisual( SESSION_RUNNER& runner, Predicate predicate )
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
    for( ;; )
    {
        const auto view = runner.View();
        BOOST_REQUIRE_MESSAGE( view.state != EDITOR_SESSION_STATE::FAILED, view.error );
        if( predicate( view ) ) return view;
        BOOST_REQUIRE( std::chrono::steady_clock::now() < deadline );
        std::this_thread::sleep_for( std::chrono::milliseconds( 2 ) );
    }
}
}

BOOST_FIXTURE_TEST_CASE( VisualProgrammablePinsUseLocalSupplyAndItsValidRange,
                         PROGRAMMABLE_VISUAL_FILES )
{
    const auto firmware = directory / "idle.bin";
    {
        // AVR RJMP -1: a valid firmware image; this test checks the snapshot's
        // electrical-to-visual mapping independently of firmware execution.
        std::ofstream output( firmware, std::ios::binary );
        const char bytes[] = { char( 0xff ), char( 0xcf ) };
        output.write( bytes, sizeof bytes );
    }
    for( const auto& [modelId, outputPin] : {
            std::pair{ "mcu_atmega328p_p", "19" },
            std::pair{ "mcu_arduino_uno_r3", "28" } } )
    {
        CIRCUIT_COMPONENT mcu;
        mcu.reference = "U1";
        mcu.modelFile = std::string( "builtin:" ) + modelId;
        mcu.resources["firmware"] = { PathUtf8( firmware ), "bin", 0 };
        const auto model = MODEL_REPOSITORY().SelectModel( mcu );
        for( const auto& pin : model.pins )
            mcu.pins[pin.defaultPin] = pin.role == "power" ? "vcc"
                                       : pin.role == "reference" ? "local_ground" : "";
        mcu.pins[outputPin] = "output";
        const auto circuit = BuildCircuitSnapshot( {
                { "VCC", "Simulation_SPICE:VDC", "3.3",
                  { { "1", "vcc" }, { "2", "local_ground" } } },
                { "VBIAS", "Simulation_SPICE:VDC", "10",
                  { { "1", "local_ground" }, { "2", "0" } } }, mcu }, {}, true );
        auto it = std::find_if( circuit.logicPins.begin(), circuit.logicPins.end(),
                [&]( const auto& pin ) { return pin.reference == "U1" && pin.pin == outputPin; } );
        BOOST_REQUIRE( it != circuit.logicPins.end() );
        BOOST_CHECK( it->digital );
        BOOST_REQUIRE( it->ground != NO_SIGNAL );
        BOOST_REQUIRE( it->vcc != NO_SIGNAL );
        BOOST_CHECK_EQUAL( it->minSupply, 1.8 );
        BOOST_CHECK_EQUAL( it->maxSupply, 5.5 );
        const auto visualIndex = static_cast<std::size_t>( it - circuit.logicPins.begin() );
        EDITOR_SESSION_VIEW view;
        view.state = EDITOR_SESSION_STATE::RUNNING;
        view.sample.latest.values.resize( circuit.config.signals.size() );
        for( double ground : { 0.0, 10.0 } )
            for( double supply : { 1.8, 3.3, 5.5 } )
                for( bool high : { false, true } )
                {
                    view.sample.latest.values[it->voltage] = ground + ( high ? supply : 0 );
                    view.sample.latest.values[it->ground] = ground;
                    view.sample.latest.values[it->vcc] = ground + supply;
                    UpdateVisualSignals( circuit, view, 1 );
                    BOOST_CHECK( view.logicLevels.at( visualIndex )
                                 == ( high ? LOGIC_LEVEL::HIGH : LOGIC_LEVEL::LOW ) );
                }
        for( double supply : { 0.0, 1.7, 5.6 } )
        {
            view.sample.latest.values[it->voltage] = supply;
            view.sample.latest.values[it->ground] = 0;
            view.sample.latest.values[it->vcc] = supply;
            UpdateVisualSignals( circuit, view, 1 );
            BOOST_CHECK( view.logicLevels.at( visualIndex ) == LOGIC_LEVEL::UNKNOWN );
        }
    }
}

BOOST_AUTO_TEST_CASE( VisualActivityRequiresRepeatedCyclesAndExpires )
{
    SIGNAL_ACTIVITY_TRACKER tracker;
    const SIM_ACTIVITY_MONITOR monitor{ 0, ACTIVITY_NO_SIGNAL, ACTIVITY_NO_SIGNAL, .3, .7 };
    tracker.Observe( monitor, 0, { 0 } );
    tracker.Observe( monitor, .001, { 1 } );
    tracker.Observe( monitor, .0011, { .5 } ); // Intermediate edge points are not extra edges.
    tracker.Observe( monitor, .0012, { 0 } );
    BOOST_CHECK( !tracker.Activity().RapidAt( .0012, 1 ) ); // Single short pulse.
    tracker.Observe( monitor, .002, { 1 } );
    tracker.Observe( monitor, .0022, { 0 } );
    const auto activity = tracker.Activity();
    BOOST_CHECK_CLOSE( activity.period, .001, 1e-8 );
    BOOST_CHECK( activity.RapidAt( .0029, 1 ) );
    BOOST_CHECK( !activity.RapidAt( .005, 1 ) ); // Stuck low must stop looking active.
    BOOST_CHECK( !activity.RapidAt( .0022, .001 ) ); // 1 Hz in slow motion.
    BOOST_CHECK( !activity.RapidAt( .0022, .05 ) ); // 50 Hz must still follow transitions.
    BOOST_CHECK( activity.RapidAt( .0022, .06 ) ); // 60 Hz presentation cutoff.
}

BOOST_AUTO_TEST_CASE( VisualActivityTracksSupplyRelativeThresholdsAndResetsOnPowerLoss )
{
    SIGNAL_ACTIVITY_TRACKER tracker;
    const SIM_ACTIVITY_MONITOR monitor{ 0, 1, 2, .3, .7, 1, 2, 6 };
    tracker.Observe( monitor, 0, { 2, 2, 7 } );
    for( unsigned edge = 1; edge <= 8; ++edge )
        tracker.Observe( monitor, edge * .001, { edge % 2 ? 7.0 : 2.0, 2, 7 } );
    BOOST_CHECK_CLOSE( tracker.Activity().period, .002, 1e-8 );
    BOOST_CHECK( tracker.Activity().RapidAt( .008, 1 ) );
    tracker.Observe( monitor, .009, { 2, 2, 2 } );
    BOOST_CHECK( !tracker.Activity().RapidAt( .009, 1 ) );
}

BOOST_AUTO_TEST_CASE( VisualLedUsesInstantaneousCurrentWithoutAveraging )
{
    const auto circuit = PulseCircuit( false );
    EDITOR_SESSION_VIEW view;
    view.state = EDITOR_SESSION_STATE::RUNNING;
    view.sample.latest = { .1, { .008, 5 } };
    view.sample.history = { { .09, { 0, 0 } } };
    UpdateVisualSignals( circuit, view, 1 );
    BOOST_CHECK_EQUAL( view.ledCurrents.at( 0 ), .008 );
    BOOST_CHECK( view.logicLevels.at( 0 ) == LOGIC_LEVEL::HIGH );
    view.sample.latest = { .2, { 0, 0 } };
    view.sample.history = { { .19, { .008, 5 } } };
    UpdateVisualSignals( circuit, view, 1 );
    BOOST_CHECK_EQUAL( view.ledCurrents.at( 0 ), 0 );
    BOOST_CHECK( view.logicLevels.at( 0 ) == LOGIC_LEVEL::LOW );
    BOOST_CHECK( !view.logicRapid.at( 0 ) );
}

BOOST_AUTO_TEST_CASE( VisualFastPulsesSurviveHistoryOverflowAndPauseAtActualState )
{
    auto circuit = PulseCircuit( true );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config );
    session.AdvanceTo( .0198 ); // End in the off phase of a 1 kHz, 20% duty waveform.
    EDITOR_SESSION_VIEW view;
    view.state = EDITOR_SESSION_STATE::RUNNING;
    view.sample = session.Snapshot( true );
    BOOST_REQUIRE_EQUAL( view.sample.activity.size(), 2u );
    BOOST_REQUIRE_EQUAL( view.sample.history.size(), 1u );
    BOOST_CHECK_GT( view.sample.samplesOverwritten, 1000u );
    BOOST_CHECK_LT( view.sample.latest.values[0], 1e-6 );
    BOOST_CHECK_CLOSE( view.sample.activity[0].period, .001, 2 );
    UpdateVisualSignals( circuit, view, 1 );
    BOOST_CHECK_GT( view.ledCurrents.at( 0 ), .005 );
    BOOST_CHECK( view.logicRapid.at( 0 ) );
    BOOST_CHECK( view.logicLevels.at( 0 ) == LOGIC_LEVEL::LOW );
    // Draining history must not discard frequency tracking across snapshots.
    BOOST_CHECK_EQUAL( session.Snapshot().activity[0].period, view.sample.activity[0].period );
    UpdateVisualSignals( circuit, view, .001 );
    BOOST_CHECK_LT( view.ledCurrents.at( 0 ), 1e-6 );
    BOOST_CHECK( !view.logicRapid.at( 0 ) );
    view.state = EDITOR_SESSION_STATE::PAUSED;
    UpdateVisualSignals( circuit, view, 1 );
    BOOST_CHECK_LT( view.ledCurrents.at( 0 ), 1e-6 );
    BOOST_CHECK( !view.logicRapid.at( 0 ) );
    view.state = EDITOR_SESSION_STATE::RUNNING;
    view.sample.latest.values[1] = 2.5;
    UpdateVisualSignals( circuit, view, 1 );
    BOOST_CHECK( view.logicLevels.at( 0 ) == LOGIC_LEVEL::UNKNOWN );
    BOOST_CHECK( !view.logicRapid.at( 0 ) );
    circuit.logicPins[0].digital = circuit.logicPins[0].output = true;
    circuit.logicPins[0].externalDrive = false;
    UpdateVisualSignals( circuit, view, 1 );
    BOOST_CHECK( view.logicLevels.at( 0 ) == LOGIC_LEVEL::HIGH_Z );
    BOOST_CHECK( !view.logicRapid.at( 0 ) );
    session.Stop();
    BOOST_CHECK_EQUAL( session.Snapshot().activity[0].period, 0 );
}

BOOST_AUTO_TEST_CASE( VisualSlowSquareWaveFollowsBothEdges )
{
    const auto circuit = PulseCircuit( false );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config );
    EDITOR_SESSION_VIEW view;
    view.state = EDITOR_SESSION_STATE::RUNNING;
    for( const double time : { .1, .35, .6, .85, 1.1, 1.35 } )
    {
        session.AdvanceTo( time );
        view.sample = session.Snapshot( true );
        UpdateVisualSignals( circuit, view, 1 );
        BOOST_CHECK_EQUAL( view.ledCurrents.at( 0 ), view.sample.latest.values[0] );
        BOOST_CHECK( !view.logicRapid.at( 0 ) );
        const bool high = std::fmod( time, .5 ) < .25;
        BOOST_CHECK( view.logicLevels.at( 0 ) == ( high ? LOGIC_LEVEL::HIGH : LOGIC_LEVEL::LOW ) );
    }
}

BOOST_AUTO_TEST_CASE( VisualRunnerUpdatesRapidFlagsWhenPausingAndSlowingPlayback )
{
    SESSION_RUNNER runner( CIRCUITALIVE_TEST_WORKER );
    runner.Start( PulseCircuit( true ) );
    AwaitVisual( runner, []( const auto& v ) { return !v.logicRapid.empty() && v.logicRapid[0]; } );
    runner.Pause();
    auto view = AwaitVisual( runner, []( const auto& v ) { return v.state == EDITOR_SESSION_STATE::PAUSED; } );
    BOOST_CHECK( !view.logicRapid[0] );
    BOOST_CHECK_EQUAL( view.ledCurrents[0], view.sample.latest.values[0] );
    runner.SetSpeed( .001 );
    runner.Resume();
    view = AwaitVisual( runner, []( const auto& v )
        { return v.state == EDITOR_SESSION_STATE::RUNNING && v.speed == .001; } );
    BOOST_CHECK( !view.logicRapid[0] );
    BOOST_CHECK_EQUAL( view.ledCurrents[0], view.sample.latest.values[0] );
}

BOOST_AUTO_TEST_CASE( VisualActivityRejectsInvalidSignalIndices )
{
    auto circuit = PulseCircuit( true );
    circuit.config.activityMonitors[0].signal = circuit.config.signals.size();
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    BOOST_CHECK_THROW( session.Configure( circuit.netlist, circuit.config ), std::runtime_error );
}

BOOST_AUTO_TEST_CASE( VisualConstantGroundPinIsNotAnOscillator )
{
    auto circuit = PulseCircuit( true );
    LOGIC_PIN ground;
    ground.voltage = NO_SIGNAL; // Ground is a constant, not a saved ngspice vector.
    circuit.logicPins.push_back( ground );
    ConfigureVisualSignals( circuit );
    INTERACTIVE_SIM_SESSION session( CIRCUITALIVE_TEST_WORKER );
    session.Configure( circuit.netlist, circuit.config );
    session.AdvanceTo( .0198 );
    EDITOR_SESSION_VIEW view;
    view.state = EDITOR_SESSION_STATE::RUNNING;
    view.sample = session.Snapshot( true );
    UpdateVisualSignals( circuit, view, 1 );
    BOOST_CHECK( view.logicRapid.at( 0 ) );
    BOOST_CHECK( !view.logicRapid.at( 1 ) );
    BOOST_CHECK( view.logicLevels.at( 1 ) == LOGIC_LEVEL::LOW );
}

BOOST_AUTO_TEST_CASE( VisualPreferencesKeepLedAndDigitalCutoffsIndependent )
{
    const auto circuit = PulseCircuit( false );
    EDITOR_SESSION_VIEW view;
    view.state = EDITOR_SESSION_STATE::RUNNING;
    view.sample.latest = { .1, { 0, 0 } };
    view.sample.activity = { { .02, .099, .009 }, { .02, .099, 5 } }; // 50 Hz, currently low.
    SIMULATION_PREFERENCES preferences;
    preferences.ledCutoffHz = 40;
    preferences.digitalCutoffHz = 80;
    UpdateVisualSignals( circuit, view, 1, preferences );
    BOOST_CHECK_EQUAL( view.ledCurrents.at( 0 ), .009 );
    BOOST_CHECK( !view.logicRapid.at( 0 ) );
    preferences.ledCutoffHz = 80;
    preferences.digitalCutoffHz = 40;
    UpdateVisualSignals( circuit, view, 1, preferences );
    BOOST_CHECK_EQUAL( view.ledCurrents.at( 0 ), 0 );
    BOOST_CHECK( view.logicRapid.at( 0 ) );
    preferences.ledCutoffHz = 40;
    preferences.holdFastLeds = preferences.markFastDigital = false;
    UpdateVisualSignals( circuit, view, 1, preferences );
    BOOST_CHECK_EQUAL( view.ledCurrents.at( 0 ), 0 );
    BOOST_CHECK( !view.logicRapid.at( 0 ) );
}

BOOST_AUTO_TEST_CASE( VisualRunnerAppliesPreferencesWithoutRestartingOrOverwritingManualSpeed )
{
    SESSION_RUNNER runner( CIRCUITALIVE_TEST_WORKER );
    SIMULATION_PREFERENCES preferences;
    preferences.playbackSpeed = .05; // 1 kHz appears at 50 Hz, below the default cutoff.
    runner.SetPreferences( preferences );
    runner.Start( PulseCircuit( true ) ); // Start supersedes queued commands; preferences must survive.
    auto first = AwaitVisual( runner, []( const auto& v ) { return v.sample.latest.time > .003; } );
    BOOST_CHECK_EQUAL( first.speed, .05 );
    BOOST_CHECK( !first.logicRapid.at( 0 ) );
    BOOST_CHECK_EQUAL( first.ledCurrents.at( 0 ), first.sample.latest.values[0] );
    preferences.digitalCutoffHz = preferences.ledCutoffHz = 20;
    runner.SetPreferences( preferences );
    auto changed = AwaitVisual( runner, []( const auto& v )
        { return v.preferences.digitalCutoffHz == 20 && v.logicRapid.at( 0 ); } );
    BOOST_CHECK_EQUAL( changed.sample.generation, first.sample.generation );
    BOOST_CHECK_GE( changed.sample.latest.time, first.sample.latest.time );
    runner.SetSpeed( .025 );
    preferences.warnSupply = false;
    preferences.stepMs = 12;
    runner.SetPreferences( preferences );
    auto manual = AwaitVisual( runner, []( const auto& v ) { return !v.preferences.warnSupply; } );
    BOOST_CHECK_EQUAL( manual.speed, .025 );
    runner.Pause();
    const auto paused = AwaitVisual( runner, []( const auto& v ) { return v.state == EDITOR_SESSION_STATE::PAUSED; } );
    runner.Step();
    const auto stepped = AwaitVisual( runner, [&]( const auto& v ) { return v.sample.latest.time > paused.sample.latest.time; } );
    const double expected = preferences.stepMs * .001 * manual.speed;
    BOOST_CHECK_GE( stepped.sample.latest.time - paused.sample.latest.time, expected * .999 );
    BOOST_CHECK_LE( stepped.sample.latest.time - paused.sample.latest.time, expected + 2e-5 );
    BOOST_CHECK( stepped.state == EDITOR_SESSION_STATE::PAUSED );
}

BOOST_AUTO_TEST_CASE( PlaybackPacingDiscardsStartupLagWithoutBurstingThroughClockCycles )
{
    using namespace std::chrono;
    const steady_clock::time_point start{};
    const auto interval = milliseconds( 8 );
    // Fast frames keep their absolute cadence, including normal OS wake jitter.
    auto next = NextPlaybackDeadline( start, start + milliseconds( 3 ), interval );
    BOOST_CHECK( next == start + interval );
    next = NextPlaybackDeadline( next, start + milliseconds( 11 ), interval );
    BOOST_CHECK( next == start + 2 * interval );
    // A slow initial batch must not leave a queue of already-overdue deadlines.
    const auto delayed = start + seconds( 2 );
    next = NextPlaybackDeadline( next, delayed, interval );
    BOOST_CHECK( next == delayed );
    for( int frame = 0; frame < 10; ++frame )
    {
        const auto finished = next + milliseconds( 1 );
        next = NextPlaybackDeadline( next, finished, interval );
        BOOST_CHECK( next > finished );
    }
    // Sustained work above the frame budget must not add another idle interval.
    const auto slowFinished = next + milliseconds( 12 );
    BOOST_CHECK( NextPlaybackDeadline( next, slowFinished, interval ) <= slowFinished );
}

BOOST_AUTO_TEST_CASE( PlaybackRecoversShortSolverOverrunsWithoutChangingSimulatedTime )
{
    using namespace std::chrono;
    const steady_clock::time_point start{};
    auto next = start, now = start;
    // An expensive switching transient is followed by cheap steady-state batches.
    // Their simulated advances remain exactly 8 ms; only idle waits are removed.
    for( int cost : { 3, 3, 35, 3, 3, 3, 3, 3, 3, 3, 3, 3 } )
    {
        now = std::max( now, next ) + milliseconds( cost );
        next = NextPlaybackDeadline( next, now, milliseconds( 8 ) );
        BOOST_CHECK( now - next <= milliseconds( 100 ) );
    }
    BOOST_CHECK( next == start + milliseconds( 96 ) );
    BOOST_CHECK( next > now );
    const auto suspended = now + seconds( 5 );
    BOOST_CHECK( NextPlaybackDeadline( next, suspended, milliseconds( 8 ) ) == suspended );
}

BOOST_AUTO_TEST_CASE( PlaybackBatchSizeAdaptsToSlowSolverWithoutChangingPlaybackRate )
{
    BOOST_CHECK_CLOSE( NextPlaybackAdvance( .008, 0, 0, .0064 ), .008, 1e-8 );
    BOOST_CHECK_CLOSE( NextPlaybackAdvance( .008, .008, .016, .0064 ), .004, 1e-8 );
    BOOST_CHECK_CLOSE( NextPlaybackAdvance( .008, .004, .008, .0064 ), .0032, 1e-8 );
    BOOST_CHECK_CLOSE( NextPlaybackAdvance( .008, .0032, .001, .0064 ), .0064, 1e-8 );
    BOOST_CHECK_CLOSE( NextPlaybackAdvance( .008, .0064, .001, .0064 ), .008, 1e-8 );
    // Slow motion and the configured maximum always take precedence.
    BOOST_CHECK_CLOSE( NextPlaybackAdvance( .000008, .004, .008, .0064 ), .000008, 1e-8 );
}

BOOST_AUTO_TEST_CASE(PlaybackWithTwoCooperativeDevicesIsNotLimitedByTheInputQuantum)
{
    CIRCUIT_SNAPSHOT circuit;
    circuit.netlist="Adaptive playback batch\nV1 n 0 3.3\nR1 n 0 1000\n.end\n";
    circuit.config.signals={"v(n)"};circuit.config.step=circuit.config.maxStep=.0001;
    circuit.config.horizon=10;circuit.config.historyCapacity=128;
    PROGRAMMABLE_DEVICE_CONFIG device;device.id="U1";device.device="playback-timing";
    device.quantumSeconds=.5e-6;device.autonomousWindowSeconds=.001;device.pins={"IN"};
    device.bindings.push_back({"IN","v(n)"});
    device.source="globalThis.createDevice=()=>{let now=0;return {nextEventTime:()=>now+1e-6,advanceTo:()=>[],prepareWindow:t=>{now=t;return {time:t,events:[],needsInputs:true};}};};";
    circuit.config.programmableDevices.push_back(device);device.id="U2";circuit.config.programmableDevices.push_back(device);
    SESSION_RUNNER runner(CIRCUITALIVE_TEST_WORKER);
    SIMULATION_PREFERENCES preferences;preferences.refreshRateHz=50;runner.Start(circuit);runner.SetPreferences(preferences);
    const auto initial=AwaitVisual(runner,[](const auto& view){return view.preferences.refreshRateHz==50&&view.sample.latest.time>=.005;});
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    const auto current=runner.View();BOOST_REQUIRE_MESSAGE(current.state!=EDITOR_SESSION_STATE::FAILED,current.error);
    // A fixed 128 us request cap advances only 1.6 ms in this interval. Leave
    // a broad scheduling margin: the accelerated stub should advance >100 ms.
    BOOST_CHECK_GT(current.sample.latest.time-initial.sample.latest.time,.1);
    runner.Pause();const auto paused=AwaitVisual(runner,[](const auto& view){return view.state==EDITOR_SESSION_STATE::PAUSED;});
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    BOOST_CHECK_EQUAL(runner.View().sample.latest.time,paused.sample.latest.time);
}

BOOST_AUTO_TEST_CASE( VisualPreferencesNormalizeInvalidValuesBeforeUse )
{
    SIMULATION_PREFERENCES preferences;
    preferences.ledCutoffHz = std::numeric_limits<double>::quiet_NaN();
    preferences.digitalCutoffHz = -1;
    preferences.refreshRateHz = 0;
    preferences.playbackSpeed = std::numeric_limits<double>::infinity();
    preferences.stepMs = -100;
    preferences.maxTimeStepUs = 0;
    preferences.durationSeconds = 0;
    preferences.workerTimeoutSeconds = -1;
    preferences.scopeHistorySamples = 0;
    preferences.Normalize();
    BOOST_CHECK_EQUAL( preferences.ledCutoffHz, 60 );
    BOOST_CHECK_EQUAL( preferences.digitalCutoffHz, 1 );
    BOOST_CHECK_GT( preferences.FrameInterval().count(), 0 );
    BOOST_CHECK_EQUAL( preferences.playbackSpeed, 1 );
    BOOST_CHECK_GT( preferences.stepMs, 0 );
    BOOST_CHECK_GT( preferences.maxTimeStepUs, 0 );
    BOOST_CHECK_GT( preferences.durationSeconds, 0 );
    BOOST_CHECK_GT( preferences.workerTimeoutSeconds, 0 );
    BOOST_CHECK_GE( preferences.scopeHistorySamples, 256 );
}
