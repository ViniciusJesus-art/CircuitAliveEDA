#!/usr/bin/env bash
# Linux: exercise the same schematic capture and isolated worker used by Play.
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/env.sh"
report="${1:-$CIRCUITALIVE_WORK/.circuitalive/reports/simulation-demos.json}"
mkdir -p -- "$(dirname -- "$report")"
cmake --build "$CIRCUITALIVE_WORK/build/circuitalive" --target qa_spice circuitalive-sim-worker -j2
export CIRCUITALIVE_DEMO_AUDIT="$report"
if [[ -z "${KICAD10_SYMBOL_DIR:-}" && -d "$CIRCUITALIVE_WORK/.circuitalive/libraries/usr/share/kicad/symbols" ]]; then
    export KICAD10_SYMBOL_DIR="$CIRCUITALIVE_WORK/.circuitalive/libraries/usr/share/kicad/symbols"
fi
runner=()
if [[ -z "${DISPLAY:-}" ]]; then runner=(xvfb-run -a); fi
exec "${runner[@]}" "$CIRCUITALIVE_WORK/build/circuitalive/qa/tests/spice/qa_spice" \
    --run_test=SimulationDemoCoverageAndTimingAudit
