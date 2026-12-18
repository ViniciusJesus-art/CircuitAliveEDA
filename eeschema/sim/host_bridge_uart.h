/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "host_bridge.h"
#include "programmable_device.h"
#include <array>
#include <deque>
#include <limits>

namespace CIRCUITALIVE
{
/** Electrical UART codec only. Serial devices, sockets, retries and queues belong
 * to HOST_BRIDGE, so another peripheral can reuse them without a UART model.
 */
class HOST_INTERFACE_RUNTIME
{
public:
    void RegisterBackend(const std::string& name,HOST_BRIDGE::FACTORY factory){m_bridge.RegisterBackend(name,std::move(factory));}
    void Configure( const std::vector<PROGRAMMABLE_DEVICE_CONFIG>&, const std::vector<std::string>& );
    void Reset();
    std::vector<PROGRAMMABLE_PIN_STATE> Observe( double, const std::vector<double>& );
    double Deadline() const;
    void Pause( bool value ) { m_bridge.Pause(value); }
    std::map<std::string,std::string> Presentation() const;
private:
    static constexpr double NEVER=std::numeric_limits<double>::infinity();
    struct UART
    {
        HOST_CONNECTION_CONFIG config;
        std::string framing="stream";
        std::vector<std::uint8_t> packet;
        bool escaped=false,discard=false;
        std::array<std::size_t,4> inputs; // VCC,GND,RX,CTS. TX/RTS are outputs.
        double minimum=1.8,maximum=5.5,txNext=NEVER,rxNext=NEVER;
        bool previous=true,receiving=false,powered=false;
        unsigned rxValue=0,rxIndex=0,rxParity=0;
        int txDrive=-1,rtsDrive=-1;
        std::vector<bool> frame;
        std::size_t txIndex=0;
        std::deque<std::uint8_t> incoming;
    };
    HOST_BRIDGE m_bridge;
    std::vector<UART> m_uarts;
    bool m_enabled=false,m_activated=false;
    double m_poll=NEVER;
};
}
