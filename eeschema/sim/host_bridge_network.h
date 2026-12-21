/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "host_bridge.h"
namespace CIRCUITALIVE
{
void ValidateHostNetwork(const HOST_CONNECTION_CONFIG&);
std::unique_ptr<HOST_BACKEND> CreateNatBackend();
}
