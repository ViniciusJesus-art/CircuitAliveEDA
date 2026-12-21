/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <memory>
#include <string>
#include <math/vector2d.h>
class SCH_SYMBOL;
class SCH_SHEET_PATH;
class SCHEMATIC;
namespace CIRCUITALIVE
{
std::unique_ptr<SCH_SYMBOL> MakeHostInterfaceSymbol(const std::string& modelId,SCH_SHEET_PATH&,const VECTOR2I&,std::size_t sequence);
std::size_t NextHostInterfaceSequence(SCHEMATIC&,const std::string& modelId = {});
void ExcludeHostInterfaceFromManufacturing(SCH_SYMBOL&);
}
