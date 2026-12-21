/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
class SCH_SYMBOL;
class SCH_SHEET_PATH;
class SCHEMATIC;
class SIM_LIB_MGR;
namespace CIRCUITALIVE
{
struct CIRCUIT_COMPONENT;
void ImportLegacySpiceModel(CIRCUIT_COMPONENT&,SCH_SYMBOL&,SCH_SHEET_PATH&,SCHEMATIC&,SIM_LIB_MGR&);
}
