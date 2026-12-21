/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "host_bridge.h"
namespace CIRCUITALIVE
{
/// Nonblocking USB/IP export. Descriptors and endpoint traffic come from firmware.
std::unique_ptr<HOST_BACKEND> CreateUsbIpBackend();
}
