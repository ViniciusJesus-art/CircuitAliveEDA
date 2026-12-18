/* Copyright (C) 2026 CircuitAliveEDA contributors. SPDX-License-Identifier: GPL-3.0-or-later */
#include "session_runner.h"
#include "analog_partition.h"
#include "visual_signals.h"
#include "control_references.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <set>
#include <stdexcept>
#include <sim/platform_runtime.h>

namespace CIRCUITALIVE
{
SIM_SNAPSHOT_OBSERVATIONS ConfigureSessionHistory(CIRCUIT_SNAPSHOT& circuit)
{
    SIM_SNAPSHOT_OBSERVATIONS observations;
    std::set<std::size_t> selected;
    auto retain=[&](std::size_t signal){if(signal!=NO_SIGNAL)selected.insert(signal);};
    for(const auto& channel:circuit.measurements)if(channel.scope)
    {retain(channel.positive);retain(channel.negative);retain(channel.current);}
    observations.history=selected;
    auto warning=[&](std::size_t signal,double limit)
    {
        retain(signal);auto [found,inserted]=observations.warningLimits.emplace(signal,limit);
        if(!inserted)found->second=std::min(found->second,limit);
    };
    for(const auto& item:circuit.currentWarnings)warning(item.signal,item.limit);
    for(const auto& led:circuit.leds)if(led.ratedCurrent>0)warning(led.signal,led.ratedCurrent);
    circuit.config.historySignals=std::vector<std::size_t>(selected.begin(),selected.end());
    return observations;
}
std::chrono::steady_clock::time_point NextPlaybackDeadline(
        std::chrono::steady_clock::time_point previous,
        std::chrono::steady_clock::time_point now,
        std::chrono::steady_clock::duration interval )
{
    const auto deadline = previous + interval;
    // Preserve short overruns so the next cheap batches can recover the real
    // cadence. Reset long stalls (startup, debugger, suspend) instead of
    // accumulating an unbounded catch-up debt. Commands are checked per batch.
    return now - deadline > std::chrono::milliseconds( 100 ) ? now : deadline;
}

double NextPlaybackAdvance( double maximum, double previousAdvance, double previousWorkSeconds,
                            double budgetSeconds )
{
    if( previousAdvance <= 0 || previousWorkSeconds <= 0 ) return maximum;
    const double estimate = previousAdvance * budgetSeconds / previousWorkSeconds;
    return std::min( maximum, std::clamp( estimate, previousAdvance * .5, previousAdvance * 2 ) );
}

std::string FindSessionWorker( const std::string& aApplicationExecutable )
{
    namespace fs = std::filesystem;
    const auto directory = fs::path( aApplicationExecutable ).parent_path();
    const std::string name =
#ifdef _WIN32
        "circuitalive-sim-worker.exe";
#else
        "circuitalive-sim-worker";
#endif
    const fs::path candidates[] = {
        directory / name,
        directory / "sim" / name,
        directory.parent_path() / "eeschema/sim" / name
    };
    for( const auto& candidate : candidates )
    {
        std::error_code error;
        if( fs::is_regular_file( candidate, error ) )
            return PathUtf8(candidate);
    }
    // Keep startup usable if the install is incomplete; the control thread reports a Play error.
    return candidates[0].string();
}

SESSION_RUNNER::SESSION_RUNNER( std::string aWorker ) : m_worker( std::move( aWorker ) ),
        m_thread( &SESSION_RUNNER::run, this ) {}

SESSION_RUNNER::~SESSION_RUNNER()
{
    { std::lock_guard lock( m_mutex ); m_quit = true; }
    m_wake.notify_one();
    m_thread.join();
}

void SESSION_RUNNER::Start( CIRCUIT_SNAPSHOT aCircuit )
{
    std::lock_guard lock( m_mutex );
    ++m_revision;
    m_commands.clear();
    m_commands.push_back( { COMMAND_TYPE::START, m_revision, std::move( aCircuit ), 0, m_speed, m_preferences } );
    m_view = {};
    m_audioQueue.clear();
    m_view.sessionRevision = m_revision;
    m_view.state = EDITOR_SESSION_STATE::PREPARING;
    m_view.speed = m_speed;
    m_view.preferences = m_preferences;
    m_wake.notify_one();
}

void SESSION_RUNNER::enqueue( COMMAND_TYPE aType, std::size_t aIndex )
{
    std::lock_guard lock( m_mutex );
    if( aType == COMMAND_TYPE::STOP )
    {
        ++m_revision;
        m_commands.clear();
        m_view = {};
        m_audioQueue.clear();
        m_view.sessionRevision = m_revision;
        m_view.speed = m_speed;
        m_view.preferences = m_preferences;
    }
    // Bound input pressure; Stop always bypasses the limit and supersedes pending input.
    if( m_commands.size() >= 128 )
        return;
    m_commands.push_back( { aType, m_revision, {}, aIndex,
                            aType == COMMAND_TYPE::STOP ? m_speed : 0, m_preferences } );
    m_wake.notify_one();
}

void SESSION_RUNNER::Resume() { enqueue( COMMAND_TYPE::RESUME ); }
void SESSION_RUNNER::Pause() { enqueue( COMMAND_TYPE::PAUSE ); }
void SESSION_RUNNER::Stop() { enqueue( COMMAND_TYPE::STOP ); }
void SESSION_RUNNER::ToggleSwitch( std::size_t aIndex ) { enqueue( COMMAND_TYPE::TOGGLE, aIndex ); }
std::uint64_t SESSION_RUNNER::CaptureMemory( std::size_t region )
{
    std::lock_guard lock( m_mutex );
    if( m_commands.size() >= 128 ) return 0;
    const auto request = ++m_memoryRequest;
    m_commands.push_back( { COMMAND_TYPE::MEMORY, m_revision, {}, region, 0, {}, request } );
    m_wake.notify_one();
    return request;
}
void SESSION_RUNNER::Step() { enqueue( COMMAND_TYPE::STEP ); }

void SESSION_RUNNER::SetSpeed( double value )
{
    if( !std::isfinite( value ) || value < .0001 || value > 100 ) return;
    std::lock_guard lock( m_mutex );
    if( !m_commands.empty() && m_commands.back().type == COMMAND_TYPE::SPEED
        && m_commands.back().revision == m_revision )
        m_commands.back().value = value;
    else if( m_commands.size() < 128 )
        m_commands.push_back( { COMMAND_TYPE::SPEED, m_revision, {}, 0, value } );
    else return;
    m_speed = value;
    m_wake.notify_one();
}

void SESSION_RUNNER::SetPreferences( SIMULATION_PREFERENCES preferences )
{
    preferences.Normalize();
    std::lock_guard lock( m_mutex );
    if( preferences.playbackSpeed != m_preferences.playbackSpeed ) m_speed = preferences.playbackSpeed;
    m_preferences = preferences;
    // Coalesce preference edits, and capture them again on Start even when it
    // supersedes the queued update. Runtime speed selections remain independent.
    if( !m_commands.empty() && m_commands.back().type == COMMAND_TYPE::PREFERENCES )
        m_commands.back().preferences = preferences;
    else
        m_commands.push_back( { COMMAND_TYPE::PREFERENCES, m_revision, {}, 0, 0, preferences } );
    m_wake.notify_one();
}

void SESSION_RUNNER::SetAdjustment( std::size_t index, double value )
{
    if( !std::isfinite( value ) ) return;
    std::lock_guard lock( m_mutex );
    // Slider motion can arrive faster than the solver. Coalesce only consecutive
    // changes to the same control, preserving ordering around Pause/Start/Stop.
    if( !m_commands.empty() && m_commands.back().type == COMMAND_TYPE::ADJUST
        && m_commands.back().index == index && m_commands.back().revision == m_revision )
        m_commands.back().value = value;
    else if( m_commands.size() < 128 )
        m_commands.push_back( { COMMAND_TYPE::ADJUST, m_revision, {}, index, value } );
    m_wake.notify_one();
}

EDITOR_SESSION_VIEW SESSION_RUNNER::View() const
{
    std::lock_guard lock( m_mutex );
    return m_view;
}

std::vector<std::int16_t> SESSION_RUNNER::TakeAudio()
{
    std::lock_guard lock(m_mutex);
    std::vector<std::int16_t> audio(m_audioQueue.begin(),m_audioQueue.end());m_audioQueue.clear();return audio;
}

void SESSION_RUNNER::run()
{
    std::unique_ptr<ANALOG_SIM_SESSION> session;
    CIRCUIT_SNAPSHOT circuit;
    std::optional<SIM_SNAPSHOT_OBSERVATIONS> observations;
    std::map<std::string,double> controlValues;
    EDITOR_SESSION_VIEW view;
    SCOPE_HISTORY scopeHistory;
    bool hasScope = false;
    std::uint64_t revision = 0;
    bool running = false;
    bool hostInterfaces = false;
    double speed = 1;
    SIMULATION_PREFERENCES preferences;
    double previousAdvance = 0, previousWorkSeconds = 0;
    std::map<std::string, std::string> latchedWarnings;
    auto next = std::chrono::steady_clock::now();

    for( ;; )
    {
        std::deque<COMMAND> commands;
        {
            std::unique_lock lock( m_mutex );
            if( running )
                m_wake.wait_until( lock, next, [&] { return m_quit || !m_commands.empty(); } );
            else if(hostInterfaces&&session)
                m_wake.wait_for(lock,std::chrono::milliseconds(100),[&]{return m_quit||!m_commands.empty();});
            else
                m_wake.wait( lock, [&] { return m_quit || !m_commands.empty(); } );
            if( m_quit )
                break;
            commands.swap( m_commands );
        }
        try
        {
            std::optional<std::chrono::steady_clock::time_point> batchStarted;
            double batchAdvance = 0;
            for( auto& command : commands )
            {
                revision = command.revision;
                switch( command.type )
                {
                case COMMAND_TYPE::START:
                    previousAdvance = previousWorkSeconds = 0;
                    speed = command.value;
                    preferences = command.preferences;
                    session.reset();
                    circuit = std::move( command.circuit );
                    hostInterfaces=std::any_of(circuit.config.programmableDevices.begin(),circuit.config.programmableDevices.end(),
                        [](const auto& device){return device.engine=="native"&&device.device.starts_with("host_");});
                    if(hostInterfaces)speed=std::min(1.,speed);
                    controlValues.clear();
                    for(const auto& update:circuit.liveUpdates)for(std::size_t n=0;n<update.sources.size();++n)
                        controlValues[update.sources[n]]=update.initials.at(n);
                    for(const auto& c:circuit.switches)controlValues[c.controlSource]=c.initiallyClosed?c.on:c.off;
                    for(const auto& c:circuit.adjustments)controlValues[c.source]=c.initial;
                    ConfigureVisualSignals( circuit );
                    hasScope = std::any_of( circuit.measurements.begin(), circuit.measurements.end(), []( const auto& c ) { return c.scope; } );
                    // Latest values drive every indicator. Historical values
                    // only serve scope traces and peak-current warnings; sending
                    // every internal MCU/pin vector in every batch overwhelms IPC.
                    observations=ConfigureSessionHistory(circuit);
                    session = std::make_unique<ANALOG_SIM_SESSION>( m_worker,
                            std::chrono::milliseconds( std::lround( preferences.workerTimeoutSeconds * 1000 ) ) );
                    session->Configure( circuit.netlist, circuit.config );
                    session->AdvanceTo( circuit.config.step );
                    view = {};
                    for( const auto& region : circuit.memories )
                    {
                        const auto& config = circuit.config.memories.at( region.slot );
                        view.memoryRegions.push_back( { region.reference, region.id,
                            config.id, region.slot,
                            std::make_shared<MEMORY_SNAPSHOT>( MEMORY_SNAPSHOT{ config.id, 0, config.initial } ) } );
                    }
                    for( const auto& channel : circuit.measurements ) if( channel.scope )
                    {
                        auto projected = channel;
                        projected.positive = view.scopeChannels.size();
                        projected.negative = projected.current = NO_SIGNAL;
                        projected.directSample = true;
                        view.scopeChannels.push_back( std::move( projected ) );
                    }
                    scopeHistory = SCOPE_HISTORY( std::min<std::size_t>( preferences.scopeHistorySamples,
                            65536 / std::max<std::size_t>( 1, view.scopeChannels.size() ) ), view.scopeChannels );
                    latchedWarnings.clear();
                    view.sample = session->Snapshot( true, observations );
                    for( const auto& control : circuit.switches )
                        view.switches.push_back( control.initiallyClosed );
                    for( const auto& control : circuit.adjustments )
                        view.adjustments.push_back( control.initial );
                    running = true;
                    next = std::chrono::steady_clock::now() + preferences.FrameInterval();
                    break;
                case COMMAND_TYPE::RESUME:
                    previousAdvance = previousWorkSeconds = 0;
                    if( session && view.sample.state != SIM_SESSION_STATE::COMPLETED )
                    {
                        if(hostInterfaces)session->SetHostPaused(false);
                        running = true;
                    }
                    next = std::chrono::steady_clock::now();
                    break;
                case COMMAND_TYPE::PAUSE:
                    if( running ) ++view.pauseSequence;
                    running = false; // AdvanceTo has already confirmed a quiescent solver.
                    if(session&&hostInterfaces)session->SetHostPaused(true);
                    if( session && view.sample.state != SIM_SESSION_STATE::COMPLETED )
                        view.state = EDITOR_SESSION_STATE::PAUSED;
                    break;
                case COMMAND_TYPE::STOP:
                    speed = command.value;
                    preferences = command.preferences;
                    session.reset();
                    hostInterfaces=false;
                    view = {};
                    scopeHistory = SCOPE_HISTORY();
                    latchedWarnings.clear();
                    running = false;
                    break;
                case COMMAND_TYPE::TOGGLE:
                    if( session && command.index < view.switches.size()
                        && view.state != EDITOR_SESSION_STATE::COMPLETED )
                    {
                        bool closed = !view.switches[command.index];
                        const auto& control = circuit.switches[command.index];
                        controlValues[control.controlSource]=closed?control.on:control.off;
                        session->SetSourceValue( control.controlSource, closed ? control.on : control.off,
                            LiveParameterChanges(circuit,controlValues,control.controlSource) );
                        view.switches[command.index] = closed;
                        view.sample = session->Snapshot( true, observations );
                    }
                    break;
                case COMMAND_TYPE::ADJUST:
                    if( session && command.index < view.adjustments.size()
                        && view.sample.state != SIM_SESSION_STATE::COMPLETED )
                    {
                        const auto& control = circuit.adjustments.at( command.index );
                        const double value = std::clamp( command.value, control.minimum, control.maximum );
                        if( value != view.adjustments[command.index] )
                        {
                            controlValues[control.source]=value;
                            session->SetSourceValue( control.source, value, LiveParameterChanges(circuit,controlValues,control.source) );
                            view.adjustments[command.index] = value;
                            view.sample = session->Snapshot( true, observations );
                        }
                    }
                    break;
                case COMMAND_TYPE::SPEED:
                    previousAdvance = previousWorkSeconds = 0;
                    speed = command.value;
                    if(hostInterfaces)speed=std::min(1.,speed);
                    next = std::chrono::steady_clock::now();
                    break;
                case COMMAND_TYPE::PREFERENCES:
                    previousAdvance = previousWorkSeconds = 0;
                    if( preferences.playbackSpeed != command.preferences.playbackSpeed )
                        speed = command.preferences.playbackSpeed;
                    if(hostInterfaces)speed=std::min(1.,speed);
                    preferences = command.preferences;
                    next = std::chrono::steady_clock::now() + preferences.FrameInterval();
                    break;
                case COMMAND_TYPE::MEMORY:
                    view.memory.reset();
                    view.memoryError.clear();
                    ++view.memorySequence;
                    try
                    {
                        if( !session || command.index >= circuit.config.memories.size() )
                            throw std::runtime_error( "No active memory for this component" );
                        const auto& region = circuit.config.memories.at( command.index );
                        auto& capture = view.memoryCaptures[region.id];
                        capture = { command.request, view.pauseSequence, {}, {} };
                        if( running )
                        {
                            capture.error = view.memoryError = "Pause the simulation to inspect memory";
                            break;
                        }
                        auto snapshot = std::make_shared<MEMORY_SNAPSHOT>();
                        snapshot->id = region.id;
                        const auto size = region.initial.data.size();
                        snapshot->image.data.reserve( size );
                        snapshot->image.known.reserve( size );
                        for( std::size_t offset = 0; offset < size; offset += 4096 )
                        {
                            const auto page = session->ReadMemory( region.id, offset,
                                                                   std::min<std::size_t>( 4096, size - offset ) );
                            snapshot->time = page.time;
                            snapshot->image.data.insert( snapshot->image.data.end(), page.image.data.begin(),
                                                         page.image.data.end() );
                            snapshot->image.known.insert( snapshot->image.known.end(), page.image.known.begin(),
                                                          page.image.known.end() );
                        }
                        view.memory = snapshot;
                        capture.snapshot = std::move( snapshot );
                    }
                    catch( const std::exception& e )
                    {
                        view.memoryError = e.what();
                        if( command.index < circuit.config.memories.size() )
                            view.memoryCaptures[circuit.config.memories[command.index].id] =
                                { command.request, view.pauseSequence, {}, view.memoryError };
                    }
                    break;
                case COMMAND_TYPE::STEP:
                    if( session && !running && view.sample.state != SIM_SESSION_STATE::COMPLETED )
                    {
                        session->AdvanceTo( std::min( view.sample.latest.time + preferences.stepMs * .001 * speed,
                                                     circuit.config.horizon ) );
                        if(hostInterfaces)session->SetHostPaused(true);
                        view.sample = session->Snapshot( true, observations );
                        ++view.pauseSequence;
                    }
                    break;
                }
            }
            if( session && running && std::chrono::steady_clock::now() >= next )
            {
                batchStarted = std::chrono::steady_clock::now();
                const double frameSeconds = std::chrono::duration<double>( preferences.FrameInterval() ).count();
                double advance = frameSeconds * speed;
                double minimumBatch = circuit.config.step;
                const auto clockedCount = std::count_if( circuit.config.programmableDevices.begin(),
                        circuit.config.programmableDevices.end(), []( const auto& d ) { return d.engine != "native"; } );
                if( clockedCount )
                {
                    double quantum = 1e-3;
                    for( const auto& device : circuit.config.programmableDevices )
                        if( device.engine != "native" ) quantum = std::min( quantum, device.quantumSeconds );
                    // Bound firmware work per request so input, Pause and Stop
                    // are processed between batches even on a slow computer.
                    double batch = quantum * 512 / clockedCount;
                    if( clockedCount == 1 )
                    {
                        const auto device = std::find_if( circuit.config.programmableDevices.begin(),
                                circuit.config.programmableDevices.end(), []( const auto& d ) { return d.engine != "native"; } );
                        batch = std::max( batch, device->autonomousWindowSeconds * 8 );
                        // Splitting a cooperative CPU window into many tiny
                        // pause/resume requests repeats its fixed runtime/solver
                        // overhead and can make the estimator shrink forever.
                        minimumBatch = std::max( minimumBatch, batch );
                    }
                    advance = std::min( advance, batch );
                }
                const double maximum = advance;
                // Leave some of the frame for snapshot/visual processing. Slow
                // circuits publish smaller batches instead of freezing indicators
                // until a large request finishes. Preserve cooperative MCU
                // batches: pause/resume overhead dominates shorter requests.
                advance = std::max( std::min( maximum, minimumBatch ),
                    NextPlaybackAdvance( maximum, previousAdvance, previousWorkSeconds, frameSeconds * .8 ) );
                const double before = view.sample.latest.time;
                session->AdvanceTo( std::min( view.sample.latest.time
                                             + advance,
                                             circuit.config.horizon ) );
                view.sample = session->Snapshot( true, observations );
                if( view.sample.state == SIM_SESSION_STATE::FAILED )
                    throw std::runtime_error( view.sample.error );
                running = view.sample.state != SIM_SESSION_STATE::COMPLETED;
                if(hostInterfaces&&!running)session->SetHostPaused(true);
                batchAdvance = view.sample.latest.time - before;
            }
            if( session )
            {
                if(hostInterfaces&&!running)view.sample=session->Snapshot(false,observations);
                if( view.sample.state == SIM_SESSION_STATE::COMPLETED && view.state != EDITOR_SESSION_STATE::COMPLETED )
                    ++view.pauseSequence;
                view.state = view.sample.state == SIM_SESSION_STATE::COMPLETED
                        ? EDITOR_SESSION_STATE::COMPLETED
                        : running ? EDITOR_SESSION_STATE::RUNNING : EDITOR_SESSION_STATE::PAUSED;
                UpdateVisualSignals( circuit, view, speed, preferences );
                view.measurements.clear();
                for( const auto& channel : circuit.measurements )
                    view.measurements.push_back( MeasurementValue( channel, view.sample.latest ) );
                auto warn = [&]( const std::string& name, double limit, std::size_t signal )
                {
                    bool exceeded = std::abs( view.sample.latest.values.at( signal ) ) > limit;
                    if(signal<view.sample.warningMaxima.size())exceeded|=view.sample.warningMaxima[signal]>limit;
                    for( const auto& sample : view.sample.history ) exceeded |= std::abs( sample.values.at( signal ) ) > limit;
                    if( exceeded ) latchedWarnings.try_emplace( name,
                        "Overcurrent: " + name + " (> " + FormatMeasurement( limit, MEASURE_QUANTITY::CURRENT ) + ")" );
                };
                for( const auto& warning : circuit.currentWarnings ) warn( warning.name, warning.limit, warning.signal );
                for( const auto& led : circuit.leds )
                    if( led.ratedCurrent > 0 ) warn( led.reference.empty() ? "LED" : led.reference, led.ratedCurrent, led.signal );
                // Contention is a live, non-modal diagnostic. Clear it as soon
                // as the bus is released, without pausing or altering the solver.
                view.warnings = view.contentionWarnings;
                if( preferences.warnOvercurrent )
                    for( const auto& [name, warning] : latchedWarnings ) view.warnings.push_back( warning );
                std::set<std::size_t> checkedSupplies;
                for( const auto& pin : circuit.logicPins )
                    if( preferences.warnSupply && pin.digital && !pin.observer
                        && checkedSupplies.insert( pin.component ).second )
                    {
                        auto v = [&]( std::size_t index ) { return index == NO_SIGNAL ? 0.0 : view.sample.latest.values.at( index ); };
                        const double supply = v( pin.vcc ) - v( pin.ground );
                        if( supply < pin.minSupply || supply > pin.maxSupply )
                            view.warnings.push_back( "Logic supply out of range: " + pin.reference );
                    }
                if( hasScope && !view.sample.history.empty() )
                {
                    for( auto& sample : view.sample.history )
                    {
                        std::vector<double> measured;
                        measured.reserve( view.scopeChannels.size() );
                        for( const auto& channel : circuit.measurements ) if( channel.scope )
                            measured.push_back( MeasurementValue( channel, sample ) );
                        sample.values = std::move( measured );
                    }
                    scopeHistory.Append( std::move( view.sample.history ) );
                    view.scopeHistory = std::make_shared<const SCOPE_HISTORY>( scopeHistory );
                }
                view.sample.history.clear();
            }
            if( batchStarted )
            {
                const auto finished = std::chrono::steady_clock::now();
                previousAdvance = batchAdvance;
                previousWorkSeconds = std::chrono::duration<double>( finished - *batchStarted ).count();
                next = NextPlaybackDeadline( next, finished,
                    std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                        std::chrono::duration<double>( batchAdvance / speed ) ) );
            }
        }
        catch( const std::exception& e )
        {
            running = false;
            session.reset();
            view.state = EDITOR_SESSION_STATE::FAILED;
            view.error = e.what();
        }
        {
            std::lock_guard lock( m_mutex );
            view.speed = speed;
            view.sessionRevision = revision;
            view.preferences = preferences;
            if( revision == m_revision )
            {
                if(view.state==EDITOR_SESSION_STATE::RUNNING)
                {
                    m_audioQueue.insert(m_audioQueue.end(),view.sample.audio.begin(),view.sample.audio.end());
                    if(m_audioQueue.size()>16384)m_audioQueue.erase(m_audioQueue.begin(),m_audioQueue.end()-16384);
                }
                else m_audioQueue.clear();
                view.sample.audio.clear();
                m_view = view;
            }
        }
    }
}
}
