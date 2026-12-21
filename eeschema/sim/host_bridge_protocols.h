/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace CIRCUITALIVE
{
/** Transaction boundary for OS USB backends (USB/IP initially). Neither a UART byte stream
 * nor D+/D- voltage samples can substitute for these firmware-owned transfers.
 * Backends translate Raw Gadget/GadgetFS/UDE requests; a controller implementation
 * must route them through the MCU endpoint registers/FIFOs and interrupts.
 */
struct HOST_USB_TRANSFER
{
    enum class TYPE { CONNECT, DISCONNECT, RESET, SETUP, CONTROL, BULK, INTERRUPT, ISOCHRONOUS, CANCEL };
    enum class RESULT { PENDING, COMPLETE, STALL, CANCELLED, TIMEOUT, DISCONNECTED };
    std::uint64_t id=0;
    TYPE type=TYPE::RESET;
    RESULT result=RESULT::PENDING;
    std::uint8_t address=0,endpoint=0;
    bool input=false;
    std::uint16_t packetSize=64;
    std::array<std::uint8_t,8> setup{};
    std::vector<std::uint8_t> data; // Empty transfers, including EP0 status stages, are valid.
    std::size_t requestedLength=0;
    double deadline=0;
};
class HOST_USB_CONTROLLER
{
public:
    virtual ~HOST_USB_CONTROLLER()=default;
    virtual void Submit(const HOST_USB_TRANSFER&)=0;
    virtual std::vector<HOST_USB_TRANSFER> Complete(double acceptedTime)=0;
    virtual void Disconnect()=0;
};

/** Link metadata rather than a radio waveform. An ESP backend must implement its
 * actual CPU/radio register/ROM/interrupt contract before advertising Wi-Fi.
 * An Ethernet/TUN backend alone cannot satisfy that contract.
 */
struct HOST_WIFI_LINK
{
    enum class MODE { STATION, ACCESS_POINT };
    enum class STATE { DISCONNECTED, AUTHENTICATING, ASSOCIATED };
    enum class AUTHENTICATION { OPEN, WPA2_PSK, WPA3_SAE };
    MODE mode=MODE::STATION;
    STATE state=STATE::DISCONNECTED;
    AUTHENTICATION authentication=AUTHENTICATION::OPEN;
    std::string networkId,ssid;
    std::array<std::uint8_t,6> station{},accessPoint{};
    double rssi=-45,latencySeconds=0,packetLoss=0;
};
struct HOST_NETWORK_FRAME
{
    enum class LAYER { IPV4, IPV6, ETHERNET, WIFI_DATA };
    LAYER layer=LAYER::ETHERNET;
    std::string networkId,source;
    double acceptedTime=0,deliverAfter=0;
    std::vector<std::uint8_t> bytes;
};
struct HOST_NETWORK_LINK
{
    bool connected=false;
    unsigned phyAddress=0;
    std::map<std::string,std::string> pins;
};
}
