/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <filesystem>
namespace CIRCUITALIVE
{
#ifdef _WIN32
inline constexpr const char* ARDUINO_DISCOVERY_NAME="circuitalive-arduino-discovery.exe";
#else
inline constexpr const char* ARDUINO_DISCOVERY_NAME="circuitalive-arduino-discovery";
#endif
std::filesystem::path FindArduinoSketchbook(const std::filesystem::path& home);
void RememberArduinoSketchbook(const std::filesystem::path& home,const std::filesystem::path& sketchbook);
bool ArduinoIntegrationCurrent(const std::filesystem::path& sketchbook,
    const std::filesystem::path& trustedAssets,const std::filesystem::path& trustedHelper);
void InstallArduinoIntegration(const std::filesystem::path& sketchbook,
    const std::filesystem::path& trustedAssets,const std::filesystem::path& trustedHelper);
}
