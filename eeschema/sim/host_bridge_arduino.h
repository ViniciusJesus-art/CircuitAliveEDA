/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "host_bridge.h"
#include <filesystem>

namespace CIRCUITALIVE
{
// Internal packets have a type and a little-endian connection generation.
// Generation checks keep late replies away from a subsequent upload client.
enum class ARDUINO_PACKET : std::uint8_t { CONNECT=0, PROGRAM=1, SERIAL=2, BAUD=3, DISCONNECT=4, RESET=5 };
std::unique_ptr<HOST_BACKEND> CreateEspSerialBackend();
std::vector<std::uint8_t> ArduinoPacket(ARDUINO_PACKET,std::uint32_t,
                                     const std::vector<std::uint8_t>& = {});
std::unique_ptr<HOST_BACKEND> CreateArduinoBackend(std::unique_ptr<HOST_BACKEND> serial);
std::filesystem::path ArduinoRegistryDirectory();
void PrepareArduinoRegistryDirectory();
}
