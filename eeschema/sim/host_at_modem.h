/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include "host_bridge.h"
#include <deque>

namespace CIRCUITALIVE
{
/** A documented AT protocol abstraction, not an ESP CPU/radio emulator.
 * The only OS endpoint is the exact connection approved before Play. Commands
 * cannot change its address, port, protocol or serial format. No OS I/O here.
 */
class HOST_AT_MODEM
{
public:
    HOST_AT_MODEM( HOST_CONNECTION_CONFIG, std::string ssid, std::string password,
                   std::string virtualIp );
    void Reset( HOST_BRIDGE& );
    void Input( std::uint8_t, HOST_BRIDGE&, double time );
    void Poll( HOST_BRIDGE&, double time );
    std::vector<std::uint8_t> Read( std::size_t maximum );
    bool Joined() const { return m_joined; }
    const std::string& Ssid() const { return m_ssid; }
    const std::string& VirtualIp() const { return m_virtualIp; }
private:
    void Output( const std::string& );
    void Command( const std::string&, HOST_BRIDGE&, double );
    HOST_CONNECTION_CONFIG m_config;
    std::string m_ssid,m_password,m_virtualIp,m_command;
    std::deque<std::uint8_t> m_output;
    std::vector<std::uint8_t> m_payload;
    std::size_t m_remaining=0;
    bool m_echo=true,m_joined=false,m_open=false,m_connecting=false,m_sending=false,m_discard=false;
    double m_deadline=0;
};
}
