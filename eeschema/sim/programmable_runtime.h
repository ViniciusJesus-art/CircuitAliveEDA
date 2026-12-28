/*
 * CircuitAliveEDA programmable device runtime.
 * Copyright (C) 2026 CircuitAliveEDA contributors.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "programmable_device.h"
#include "host_bridge_protocols.h"
#include <memory>
#include <map>

namespace CIRCUITALIVE
{

/** Isolated script contexts: no filesystem, sockets, native imports or wall-clock API.
 * Public methods must be called sequentially. An internal bounded executor can
 * advance different contexts concurrently; a context has only one active owner.
 * Ownership can move between threads while the context is idle. Errors throw std::runtime_error.
 * Each call has bounded script execution, memory use and output count.
 */
class PROGRAMMABLE_RUNTIME
{
public:
    PROGRAMMABLE_RUNTIME();
    ~PROGRAMMABLE_RUNTIME();
    PROGRAMMABLE_RUNTIME( const PROGRAMMABLE_RUNTIME& ) = delete;
    PROGRAMMABLE_RUNTIME& operator=( const PROGRAMMABLE_RUNTIME& ) = delete;

    /// aMaxWorkers includes the calling thread: 0 selects the CPU-dependent
    /// bound, 1 keeps the same coordinator entirely sequential (diagnostics).
    void Configure( const std::vector<PROGRAMMABLE_DEVICE_CONFIG>& aDevices,
                    unsigned aMaxWorkers = 0 );
    /// Restore original images and peripheral state; simulated time returns to zero.
    void Reset();
    /// A functional board programmer; called only at a confirmed frontier.
    /// begin freezes the target, commit resets into the uploaded application,
    /// abort restarts its previous image. Session Reset restores the input file.
    std::vector<std::uint8_t> ProgramFirmware(const std::string& aDevice,
        const std::string& aOperation,const std::vector<std::uint8_t>& aImage = {});
    bool ProgrammingReady(const std::string& aDevice) const;
    /// Bounded debugger request at a confirmed frontier; scripts get no sockets.
    std::string DebugCommand(const std::string& aDevice, const std::string& aRequest);
    /// Inputs apply at the previously confirmed runtime time. Events retain backend timestamps.
    /// Cooperative configurations may yield earlier; Time() reports the actual boundary.
    /// Peer windows can be computed ahead, but States()/returned events never
    /// expose times after Time(). Requests must respect the user's batch limit.
    /// aAllowDeferredIdle requires a memoryless circuit with held independent
    /// sources and a request capped at native-device deadlines. Quiet peers may
    /// defer interpreter work; a sole active peer may use prepareHeldWindow().
    std::vector<PROGRAMMABLE_PIN_STATE> AdvanceTo(
            double aTime, const std::vector<PROGRAMMABLE_PIN_INPUT>& aInputs = {},
            bool aInputsHeldWhileIdle = false, bool aAllowDeferredIdle = false );
    // Common quiet horizon, available only when all private frontiers fit in
    // overlapping intervals without an internal wake-up or unpublished edge.
    double SafeIdleUntil() const;
    /// Optional single-device window, usable only while the solver explicitly
    /// guarantees held inputs. Independent of a fixed supply/reset proof.
    double HeldInputWindow() const;
    std::vector<PROGRAMMABLE_PIN_STATE> States() const;
    /// Transaction I/O at a confirmed frontier; no OS access is exposed to scripts.
    std::vector<HOST_USB_TRANSFER> ExchangeUSB( const std::string&, const std::vector<HOST_USB_TRANSFER>& );
    std::vector<HOST_NETWORK_FRAME> ExchangeNetwork( const std::string&,
            const std::vector<HOST_NETWORK_FRAME>&, const HOST_NETWORK_LINK& );
    double NextEventTime() const;
    double Time() const;
    /// Optional bounded presentation state, read only at a confirmed execution boundary.
    std::map<std::string, std::string> Presentation() const;
    /// False only when the cooperative backend guarantees no input observation
    /// before its next barrier. Enables bounded, causal CPU prefetch.
    bool NeedsInputs() const;

    struct STATISTICS
    {
        unsigned workerThreads = 0;
        std::uint64_t windows = 0, parallelBatches = 0;
    };
    STATISTICS Statistics() const;

private:
    struct IMPL;
    std::unique_ptr<IMPL> m_impl;
};

} // namespace CIRCUITALIVE
