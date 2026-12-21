/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <dialog_shim.h>
#include <sim/host_bridge.h>

namespace CIRCUITALIVE
{
class HOST_ACCESS_DIALOG : public DIALOG_SHIM
{
public:
    HOST_ACCESS_DIALOG( wxWindow*, const std::vector<HOST_CONNECTION_CONFIG>& );
    bool CanAuthorize() const { return m_canAuthorize; }
private:
    bool m_canAuthorize = true;
};

/// False on Deny, Esc, window close or an unknown transport. No grants persist.
bool RequestHostAccess( wxWindow*, const std::vector<HOST_CONNECTION_CONFIG>& );
}
