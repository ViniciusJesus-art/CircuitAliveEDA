/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <filesystem>
#include <string>
#include <vector>
#include <cstdint>

namespace CIRCUITALIVE
{
// Stable per-instance storage, separate from the user's original firmware.
std::filesystem::path ArduinoFirmwarePath(const std::string& projectDirectory,
                                          const std::string& identity);
void ValidateArduinoFirmwarePath(const std::filesystem::path&);
bool LoadArduinoFirmware(const std::filesystem::path&,std::vector<std::uint8_t>&,std::size_t bytes=32768);
void SaveArduinoFirmware(const std::filesystem::path&,const std::vector<std::uint8_t>&);
}
