/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace CIRCUITALIVE
{
struct ARDUINO_BOARD
{
    std::string id,name,device,avrdude;
    std::size_t flash,application;
    std::array<std::uint8_t,3> signature;
};
inline const ARDUINO_BOARD* ArduinoBoard(const std::string& id)
{
    static const ARDUINO_BOARD boards[]={
        {"uno","Uno R3","atmega328p","atmega328p",32768,32256,{0x1e,0x95,0x0f}},
        {"uno_r2","Uno R2","atmega328p","atmega328p",32768,32256,{0x1e,0x95,0x0f}},
        {"nano","Nano 3.x","atmega328p","atmega328p",32768,30720,{0x1e,0x95,0x0f}},
        {"nano168","Nano 2.x","atmega168p","atmega168",16384,14336,{0x1e,0x94,0x06}}
    };
    for(const auto& board:boards)if(board.id==id)return &board;
    return nullptr;
}
}
