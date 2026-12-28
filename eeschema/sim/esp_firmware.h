/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
namespace CIRCUITALIVE
{
// A CAESP file is a frozen flash image with optional, image-specific SDK symbol
// metadata. Xtensa ELF virtual addresses are never treated as flash offsets.
std::vector<std::uint8_t> LoadEspFirmware( const std::filesystem::path& path, const std::string& format,
                                           std::uint64_t address, const std::string& chip, std::size_t capacity,
                                           std::string& optionsJson );
} // namespace CIRCUITALIVE
