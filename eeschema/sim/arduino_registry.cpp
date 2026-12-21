/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "host_bridge_arduino.h"
#include <cstdlib>
#include <stdexcept>
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace CIRCUITALIVE
{
std::filesystem::path ArduinoRegistryDirectory()
{
#ifdef _WIN32
    const auto* base=std::getenv("LOCALAPPDATA");
    if(!base)throw std::runtime_error("Cannot locate Arduino discovery directory");
    return std::filesystem::path(base)/"CircuitAliveEDA"/"arduino";
#else
    // Arduino IDE may run in Flatpak: XDG_RUNTIME_DIR is then private to the
    // sandbox, while an explicitly shared home and /dev/pts remain visible.
    const auto* base=std::getenv("HOME");
    if(base&&*base)return std::filesystem::path(base)/".circuitalive-arduino";
    return std::filesystem::temp_directory_path()/("circuitalive-arduino-"+std::to_string(getuid()));
#endif
}
std::vector<std::uint8_t> ArduinoPacket(ARDUINO_PACKET type,std::uint32_t generation,
                                      const std::vector<std::uint8_t>& bytes)
{
    std::vector<std::uint8_t> packet={static_cast<std::uint8_t>(type)};
    for(unsigned shift=0;shift<32;shift+=8)packet.push_back((generation>>shift)&255);
    packet.insert(packet.end(),bytes.begin(),bytes.end());return packet;
}
}
