/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <nlohmann/json.hpp>
#include <cstdint>
#include <vector>
namespace CIRCUITALIVE
{
// Recognize supported SDK routines from an ordinary uploaded flash image.
// Unknown/ambiguous code receives no hooks; a user ELF/container is unnecessary.
nlohmann::json Esp8266NetworkSymbols(const std::vector<std::uint8_t>& flash);
}
