/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include "host_bridge.h"
#include "programmable_device.h"

namespace CIRCUITALIVE
{
bool UsesHostBridge( const PROGRAMMABLE_DEVICE_CONFIG& );

/// Pure planning: validates effective configuration without opening OS resources.
std::vector<HOST_CONNECTION_CONFIG> HostConnectionRequests(
        const std::vector<PROGRAMMABLE_DEVICE_CONFIG>& );

/// Only the trusted caller may issue these after explicit consent. They are
/// scoped to exact requests, not secrets, and must not be persisted in projects.
std::vector<std::string> HostAccessGrantsFor( const std::vector<HOST_CONNECTION_CONFIG>& );
void ValidateHostAccess( const std::vector<HOST_CONNECTION_CONFIG>&,
                         const std::vector<std::string>& aAccessGrants );
}
