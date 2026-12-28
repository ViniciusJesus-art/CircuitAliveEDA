/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "programmable_runtime.h"
#include <condition_variable>
#include <functional>
#include <future>
#include <mutex>
#include <thread>
#include <stdexcept>

namespace CIRCUITALIVE
{
/** One bounded coordinator job overlaps the analog solver; its runtime may use
 * a bounded pool for independent device windows. Inputs are refreshed at
 * explicit firmware barriers; speculative execution never passes a user-visible
 * batch boundary. Stop/reset discard the job before touching its context.
 */
class PROGRAMMABLE_PIPELINE
{
public:
    PROGRAMMABLE_PIPELINE();
    ~PROGRAMMABLE_PIPELINE();
    void Configure( const std::vector<PROGRAMMABLE_DEVICE_CONFIG>& aDevices );
    void Reset();
    void Cancel();
    std::vector<PROGRAMMABLE_PIN_STATE> AdvanceTo( double aTime,
        const std::vector<PROGRAMMABLE_PIN_INPUT>& aInputs, double aBatchTarget = 0,
        bool aInputsHeldWhileIdle = false, bool aAllowDeferredIdle = false );
    double SafeIdleUntil() const { return m_future.valid() ? m_time : m_runtime.SafeIdleUntil(); }
    double HeldInputWindow() const { return m_future.valid() ? 0 : m_runtime.HeldInputWindow(); }
    double Time() const { return m_time; }
    std::vector<HOST_USB_TRANSFER> ExchangeUSB(const std::string& id,const std::vector<HOST_USB_TRANSFER>& requests)
    { if(m_future.valid())throw std::runtime_error("USB exchange cannot cross a speculative runtime window"); return m_runtime.ExchangeUSB(id,requests); }
    std::vector<HOST_NETWORK_FRAME> ExchangeNetwork(const std::string& id,const std::vector<HOST_NETWORK_FRAME>& frames,const HOST_NETWORK_LINK& link)
    { if(m_future.valid())throw std::runtime_error("Network exchange cannot cross a speculative runtime window"); return m_runtime.ExchangeNetwork(id,frames,link); }
    std::map<std::string,std::string> Presentation() const { return m_future.valid() ? std::map<std::string,std::string>{} : m_runtime.Presentation(); }
    bool HasPrefetch() const { return m_future.valid(); }
    std::vector<std::uint8_t> ProgramFirmware(const std::string& id,const std::string& operation,
                                             const std::vector<std::uint8_t>& image = {})
    { if(m_future.valid())throw std::runtime_error("Programming cannot cross a speculative runtime window");return m_runtime.ProgramFirmware(id,operation,image); }
    bool ProgrammingReady(const std::string& id) const { return !m_future.valid()&&m_runtime.ProgrammingReady(id); }
    std::string DebugCommand(const std::string& id,const std::string& request)
    { if(m_future.valid())throw std::runtime_error("Debugging cannot cross a speculative runtime window");return m_runtime.DebugCommand(id,request); }
private:
    struct RESULT
    {
        std::vector<PROGRAMMABLE_PIN_STATE> events;
        double time;
        bool needsInputs;
    };
    PROGRAMMABLE_RUNTIME m_runtime;
    double m_time = 0, m_window = 0, m_tolerance = 1e-12, m_requested = 0;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_quit = false;
    std::function<void()> m_job;
    std::future<RESULT> m_future;
    std::thread m_thread;
};
}
