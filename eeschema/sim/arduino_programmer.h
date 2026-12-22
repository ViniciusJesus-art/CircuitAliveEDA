/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "arduino_board.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace CIRCUITALIVE
{
/** Bootloader protocol adapter. Transport/discovery and the CPU stay independent.
 * Uploads are staged, verified and committed at an accepted simulation boundary.
 * No bootloader binary, fuse programmer, or USB controller is impersonated.
 */
class ARDUINO_PROGRAMMER
{
public:
    using EXCHANGE = std::function<std::vector<std::uint8_t>(const std::string&,
                                                           const std::vector<std::uint8_t>&)>;
    explicit ARDUINO_PROGRAMMER(EXCHANGE exchange,const std::string& profile="uno") : m_exchange(std::move(exchange))
    { const auto* board=ArduinoBoard(profile);if(!board)throw std::runtime_error("Unsupported Arduino programmer profile");m_board=*board; }
    std::vector<std::uint8_t> Input(const std::vector<std::uint8_t>&);
    void Disconnect();
    bool Programming() const { return !m_flash.empty(); }
private:
    void Enter();
    EXCHANGE m_exchange;
    ARDUINO_BOARD m_board;
    std::vector<std::uint8_t> m_input,m_flash;
    std::size_t m_address=0;
};
}
