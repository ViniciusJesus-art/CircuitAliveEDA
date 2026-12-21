/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
class wxWindow;
namespace CIRCUITALIVE
{
// Called for enabled boards only, after Host Bridge consent. Cancellation
// prevents Play. The installation and selected directory survive app restarts.
bool EnsureArduinoIntegration(wxWindow* parent,bool showSuccess=false);
}
