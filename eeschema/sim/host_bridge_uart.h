/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "host_bridge.h"
#include "host_at_modem.h"
#include "programmable_device.h"
#include "arduino_programmer.h"
#include "esp_programmer.h"
#include "gdb_remote.h"
#include <array>
#include <deque>
#include <limits>

namespace CIRCUITALIVE
{
class PROGRAMMABLE_PIPELINE;
/** Electrical UART codec and generic USB transaction routing. OS devices, sockets, retries and queues belong
 * to HOST_BRIDGE, so another peripheral can reuse them without a UART model.
 */
class HOST_INTERFACE_RUNTIME
{
public:
    void RegisterBackend(const std::string& name,HOST_BRIDGE::FACTORY factory){m_bridge.RegisterBackend(name,std::move(factory));}
    void Configure( const std::vector<PROGRAMMABLE_DEVICE_CONFIG>&, const std::vector<std::string>&,
                    const std::vector<std::string>& aAccessGrants = {} );
    void Reset();
    void ExchangeUSB(PROGRAMMABLE_PIPELINE&,double);
    void ExchangeNetwork(PROGRAMMABLE_PIPELINE&,double);
    void ExchangeProgramming(PROGRAMMABLE_PIPELINE&,double);
    /// Also polled while circuit time is held at a debugger stop.
    bool ExchangeDebug(PROGRAMMABLE_PIPELINE&);
    bool HasDebugger() const {return !m_debuggers.empty();}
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
        std::array<std::size_t,7> inputs; // VCC,GND,RX,CTS,POWER,ENABLE,RESET.
        double minimum=1.8,maximum=5.5,txNext=NEVER,rxNext=NEVER;
        double powerMinimum=1.8,powerMaximum=5.5;
        bool hasRts=false,hasPower=false,hasEnable=false,hasReset=false;
        std::unique_ptr<HOST_AT_MODEM> modem;
        bool previous=true,receiving=false,powered=false;
        unsigned rxValue=0,rxIndex=0,rxParity=0;
        int txDrive=-1,rtsDrive=-1;
        std::vector<bool> frame;
        std::size_t txIndex=0;
        std::deque<std::uint8_t> incoming;
    };
    struct USB
    {
        std::string id,firmware;
        std::size_t vcc=0,gnd=0;
        bool physical=false,powered=false;
        double minimum=4,maximum=5.5;
        std::deque<std::vector<std::uint8_t>> responses;
    };
    std::vector<USB> m_usb;
    double m_usbPoll=0;
    struct NETWORK
    {
        std::string id,firmware;
        unsigned phyAddress=0;
        std::map<std::string,std::string> pins;
        std::size_t vcc=0,gnd=0,reset=0,analog1=0,analog2=0,strap=0;
        bool powered=false,physical=false,attached=false,wifi=false;
        double minimum=2,maximum=3.6;
        std::deque<std::vector<std::uint8_t>> outgoing;
    };
    std::vector<NETWORK> m_network;
    struct ARDUINO
    {
        std::string id,target,firmwarePath,profile;
        std::uint32_t generation=0;
        std::unique_ptr<ARDUINO_PROGRAMMER> programmer;
        std::deque<std::vector<std::uint8_t>> replies;
    };
    std::vector<ARDUINO> m_arduinos;
    struct ESP_BOARD
    {
        std::string id,target,firmwarePath,chip;
        std::size_t capacity=0;
        std::uint32_t generation=0;
        std::unique_ptr<ESP_PROGRAMMER> programmer;
        std::deque<std::vector<std::uint8_t>> replies;
        std::vector<std::uint8_t> previousFlash;
        bool previousFile=false;
    };
    std::vector<ESP_BOARD> m_esps;
    struct DEBUGGER
    {
        std::string id,target;
        std::uint32_t generation=0;
        bool halted=true;
        unsigned pc=0;
        std::unique_ptr<GDB_REMOTE> remote;
        std::deque<std::vector<std::uint8_t>> replies;
    };
    std::vector<DEBUGGER> m_debuggers;
    double m_programmingPoll=0;
    double m_networkPoll=0;
    std::map<std::string,std::string> m_inactive;
    HOST_BRIDGE m_bridge;
    std::vector<UART> m_uarts;
    bool m_enabled=false,m_activated=false;
    double m_poll=NEVER;
};
}
