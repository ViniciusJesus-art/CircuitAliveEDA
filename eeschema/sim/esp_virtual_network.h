/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "programmable_device.h"
#include "host_bridge_protocols.h"
#include <deque>
#include <functional>
#include <limits>
#include <string>
#include <vector>
namespace CIRCUITALIVE
{
// Deterministic in-process Ethernet medium behind the emulated radios. No OS
// sockets, wall clock, NAT or real host endpoint; it may run faster than 1x.
class ESP_VIRTUAL_NETWORK
{
public:
    static constexpr double QUANTUM = .001;
    void Configure( const std::vector<PROGRAMMABLE_DEVICE_CONFIG>& );
    /// No participant may privately execute across a radio delivery barrier.
    double Deadline() const { return m_peers.empty() ? std::numeric_limits<double>::infinity()
                                                    : m_next > 0 ? m_next : QUANTUM; }
    void
    Pump( double time, const std::function<bool( const std::string& )>& ready,
          const std::function<std::vector<HOST_NETWORK_FRAME>(
                  const std::string&, const std::vector<HOST_NETWORK_FRAME>&, const HOST_NETWORK_LINK& )>& exchange );

private:
    struct PEER
    {
        std::string                    id, group;
        std::uint32_t                  ip;
        std::deque<HOST_NETWORK_FRAME> incoming;
    };
    std::vector<PEER> m_peers;
    double            m_next = 0;
    void              Transmit( std::size_t, const HOST_NETWORK_FRAME&, double );
};
} // namespace CIRCUITALIVE
