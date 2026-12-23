#!/usr/bin/env bash
# Apply exactly once; GNU patch --batch -R alone can silently ignore -R.
# SPDX-License-Identifier: GPL-3.0-or-later
set -Eeuo pipefail
source_dir=${1:?Missing source directory}
patch_file=$(realpath -- "${2:?Missing patch file}")
if patch --batch --forward --dry-run -p1 -d "$source_dir" < "$patch_file" >/dev/null 2>&1; then
    patch --batch --forward -p1 -d "$source_dir" < "$patch_file"
elif patch --batch --force --reverse --dry-run -p1 -d "$source_dir" < "$patch_file" >/dev/null 2>&1; then
    printf 'ngspice source patch already applied.\n'
else
    printf 'ngspice source does not match the complete patch or its reverse: %s\n' "$patch_file" >&2
    exit 1
fi
