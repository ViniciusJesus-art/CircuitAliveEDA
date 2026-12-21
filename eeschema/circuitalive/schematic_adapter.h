/* Copyright (C) 2026 CircuitAliveEDA contributors. SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "circuit_snapshot.h"
#include <math/box2.h>
#include <wx/string.h>

class SCHEMATIC;
class SCH_SYMBOL;
class SCH_SHEET_PATH;
namespace CIRCUITALIVE
{
struct SYMBOL_LOCATION
{
    wxString sheet;
    wxString uuid;
    wxString reference;
    BOX2I body;
    VECTOR2I position;
    VECTOR2I axisX = {1,0}, axisY = {0,1};
    VECTOR2I lightPosition = position;
};

struct SCHEMATIC_SNAPSHOT
{
    CIRCUIT_SNAPSHOT circuit;
    std::vector<SYMBOL_LOCATION> locations;
    std::vector<SYMBOL_LOCATION> probes;
    struct PIN_LOCATION
    {
        std::size_t component;
        std::string pin;
        wxString sheet;
        VECTOR2I position;
        std::size_t logicIndex = NO_SIGNAL;
    };
    std::vector<PIN_LOCATION> pins;
    struct WIRE_LOCATION { std::string node; wxString sheet; VECTOR2I start, end; };
    std::vector<WIRE_LOCATION> wires;
};

struct PROBE_ANNOTATION
{
    wxString sheet;
    VECTOR2I position;
    std::string name;
    bool operator==( const PROBE_ANNOTATION& ) const = default;
};

/// Read-only labels: no model loading, solver startup, host access or schematic edits.
std::vector<PROBE_ANNOTATION> CaptureProbeAnnotations( SCHEMATIC& aSchematic );

/// The only adapter that reads KiCad symbols/connectivity. Call exclusively on the GUI thread.
SCHEMATIC_SNAPSHOT CaptureSchematic( SCHEMATIC& aSchematic, bool aPinIndicators = false,
                                     const SIMULATION_PREFERENCES& aPreferences = {} );
CIRCUIT_COMPONENT ReadSymbolModelSettings( SCH_SYMBOL& aSymbol, SCH_SHEET_PATH& aSheet,
        const wxString& aVariant, const std::string& aProjectDirectory, bool aForEditing = false );
void WriteSymbolModelSettings( SCH_SYMBOL& aSymbol, const CIRCUIT_COMPONENT& aSettings );
void WriteSymbolDisplayPosition( SCH_SYMBOL& aSymbol, const CONTROL_VISUAL& aVisual );
void ApplySymbolDisplayPosition( const SCH_SYMBOL& aSymbol, const BOX2I& aBody,
                                 CONTROL_VISUAL& aVisual );
void ApplySavedSymbolModelSettings( SCH_SYMBOL& aSymbol, SCH_SHEET_PATH& aSheet,
        const wxString& aVariant, const std::string& aProjectDirectory );
}
