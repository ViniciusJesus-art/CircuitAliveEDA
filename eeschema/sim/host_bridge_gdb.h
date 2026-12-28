/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "host_bridge.h"

namespace CIRCUITALIVE
{
enum class GDB_EVENT : std::uint8_t { CONNECT, DATA, DISCONNECT };
std::vector<std::uint8_t> GdbPacket(GDB_EVENT,std::uint32_t,const std::vector<std::uint8_t>& = {});
std::unique_ptr<HOST_BACKEND> CreateGdbBackend();
}
