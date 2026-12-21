/*
 * CircuitAliveEDA interactive simulation, based on KiCad.
 * Copyright (C) 2026 CircuitAliveEDA contributors.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "memory_image.h"
#include "signal_activity.h"
#include "programmable_device.h"

namespace CIRCUITALIVE
{

enum class SIM_SESSION_STATE { STOPPED, RUNNING, PAUSED, COMPLETED, FAILED };

// Bus diagnostics need both pin voltages and output-stage monitors. Keep the
// history budget fixed when allowing larger multi-page digital schematics.
constexpr std::size_t MAX_SESSION_SIGNALS = 1024;
constexpr std::size_t MAX_SESSION_HISTORY_VALUES = 65536;

struct SIM_PARAMETER_CHANGE
{
    std::string reference, parameter;
    std::vector<std::string> expressions;
    bool model = false;
};

struct SIM_AUDIO_CHANNEL { std::size_t signal; double fullScale = 5, volume = .2; };

struct SIM_SESSION_CONFIG
{
    double                   step = 1e-5;
    double                   horizon = 60.0;
    double                   maxStep = 1e-5;
    bool                     useInitialConditions = true;
    std::string              spiceCompatibility = "ngspice";
    std::size_t              historyCapacity = 256;
    std::vector<std::string> signals;
    std::vector<MEMORY_REGION_CONFIG> memories;
    std::vector<SIM_ACTIVITY_MONITOR> activityMonitors;
    std::vector<PROGRAMMABLE_DEVICE_CONFIG> programmableDevices;
    /// Ephemeral consent for exact Host Bridge requests, issued by the caller.
    /// Never loaded from or persisted in a schematic/model/project.
    std::vector<std::string> hostAccessGrants;
    std::vector<SIM_AUDIO_CHANNEL> audioChannels;
    /// nullopt retains every signal; an empty list transfers timestamps only.
    std::optional<std::vector<std::size_t>> historySignals;
    /// Compile supported immutable behavioral sources once instead of walking their syntax per iteration.
    bool accelerateExpressions = false;
    /// Reuse DC solutions only for proven memoryless native-peripheral networks.
    bool accelerateStateless = true;
    /// Host opt-in for memoryless LED display networks without a runtime peripheral.
    bool accelerateDisplayNetwork = false;
    std::vector<std::string> mutableElements;
    /// Host-only provenance from the schematic compiler. Never inferred for arbitrary SPICE.
    bool partitionable = false;
    /// Cap the analog step at each requested barrier (used by independent solver partitions).
    bool synchronizeAdvances = false;
    /// Byte ranges of indivisible component expansions in the original deck.
    std::vector<std::pair<std::size_t, std::size_t>> analogCouplings;
    /// Compiler-only time-step provenance, parallel to analogCouplings. A
    /// partition may omit another island's limit while retaining the user's
    /// global limit. Never inferred from an imported deck or serialized to I/O.
    double partitionMaximumStep = 0;
    std::vector<double> componentMaximumSteps;
};

struct SIM_SAMPLE
{
    double              time = 0.0;
    std::vector<double> values;  ///< Configured signal order; unrequested history values are NaN.
};

struct SIM_SESSION_SNAPSHOT
{
    SIM_SESSION_STATE        state = SIM_SESSION_STATE::STOPPED;
    std::uint64_t            generation = 0;
    SIM_SAMPLE               latest;
    std::vector<SIM_SAMPLE>   history;
    std::vector<double> historyMinimum,historyMaximum; ///< Frame extrema of retained signals, in configured order.
    std::uint64_t historyToken = 0; ///< Raw history remains available until the next accepted point/snapshot.
    std::vector<double> warningMaxima; ///< Exact per-signal peaks, or proven-safe bounds for summed currents.
    std::vector<SIM_SIGNAL_ACTIVITY> activity;
    std::uint64_t            samplesReceived = 0;
    std::uint64_t            samplesOverwritten = 0;
    std::uint64_t            eventsApplied = 0;
    double                   lastEventTime = 0.0;
    std::size_t              engineRetainedPoints = 0; ///< Measured when paused; 0 while running.
    std::uint64_t            residentBytes = 0;
    std::string              error;
    std::map<std::string,std::string> presentation;
    std::vector<std::int16_t> audio; // 48 kHz mono PCM, independent of scope decimation.
    std::uint64_t audioOverwritten = 0;
};

/**
 * Linux stage-1 controller. Each instance owns an isolated ngspice worker.
 *
 * Requests are serialized and synchronous, with a deadline. A future GUI must
 * call these methods from its control thread, then publish snapshots to wx.
 * No engine callback accesses the schematic or any GUI object.
 *
 * A worker crash/timeout raises std::runtime_error and terminates/reaps that
 * worker. Invalid requests also raise, but leave the worker available for Stop
 * and recovery. Destruction always shuts down/reaps the owned process.
 */
class INTERACTIVE_SIM_SESSION
{
public:
    explicit INTERACTIVE_SIM_SESSION(
            const std::string& aWorkerExecutable,
            std::chrono::milliseconds aTimeout = std::chrono::seconds( 5 ) );
    ~INTERACTIVE_SIM_SESSION();

    INTERACTIVE_SIM_SESSION( const INTERACTIVE_SIM_SESSION& ) = delete;
    INTERACTIVE_SIM_SESSION& operator=( const INTERACTIVE_SIM_SESSION& ) = delete;

    /// Component deck with one .end; analysis/control commands are owned by the session.
    void Configure( const std::string& aNetlist, const SIM_SESSION_CONFIG& aConfig );
    void Play();
    void Pause();
    /// Discard/reap the solver process and prepare a fresh idle worker with the original deck.
    void Stop();

    /// Run/resume to an absolute simulated time, then pause with solver state intact.
    /// The configured finite horizon is explicit; it is never silently extended/reset.
    void AdvanceTo( double aTime );
    /// Keep external endpoints open while freezing/resuming their simulated clock epoch.
    void SetHostPaused( bool aPaused );

    /// Change a V/I source's DC value at the confirmed paused time, in request order.
    void SetSourceValue( const std::string& aReference, double aValue,
                        const std::vector<SIM_PARAMETER_CHANGE>& aChanges = {} );
    MEMORY_SNAPSHOT ReadMemory( const std::string& id, std::size_t offset, std::size_t length );

    SIM_SESSION_SNAPSHOT Snapshot( bool aDrainHistory = false,
            const std::optional<std::vector<std::size_t>>& aHistorySignals = {} );
    std::vector<SIM_SAMPLE> FetchHistory( std::uint64_t aToken );
    int WorkerPid() const;

private:
    struct IMPL;
    std::unique_ptr<IMPL> m_impl;
};

} // namespace CIRCUITALIVE
