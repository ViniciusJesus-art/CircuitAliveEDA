/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
struct JSContext;
namespace CIRCUITALIVE
{
// Bounded Thumb register/Flash/SRAM execution. MMIO and other instructions
// return to the existing interpreter before changing any architectural state.
void InstallCortexAccelerator( JSContext* aContext );
}
