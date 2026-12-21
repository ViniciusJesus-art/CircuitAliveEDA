/* Copyright (C) 2026 CircuitAliveEDA contributors. SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "schematic_adapter.h"
#include "session_runner.h"
#include <view/view_overlay.h>

namespace CIRCUITALIVE
{
class SIMULATION_OVERLAY : public KIGFX::VIEW_OVERLAY
{
public:
    void ViewDraw( int aLayer, KIGFX::VIEW* aView ) const override;
    void RenderProbeAnnotations( const std::vector<PROBE_ANNOTATION>& aAnnotations,
                                 const wxString& aCurrentSheet );
    void Render( const SCHEMATIC_SNAPSHOT& aCircuit, const EDITOR_SESSION_VIEW& aSession,
                 const wxString& aCurrentSheet, bool aLogicLevels = false );
    int SwitchAt( const SCHEMATIC_SNAPSHOT& aCircuit, const wxString& aCurrentSheet,
                  const VECTOR2I& aPosition ) const;
    int AdjustmentAt( const SCHEMATIC_SNAPSHOT& aCircuit, const wxString& aCurrentSheet,
                      const VECTOR2I& aPosition ) const;
    int DisplayAt( const SCHEMATIC_SNAPSHOT& aCircuit, const EDITOR_SESSION_VIEW& aSession,
                   const wxString& aCurrentSheet, const VECTOR2I& aPosition ) const;
};
}
