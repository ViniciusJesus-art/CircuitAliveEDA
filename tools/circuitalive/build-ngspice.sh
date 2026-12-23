#!/usr/bin/env bash
# Build the pinned Linux shared runtime with stable callback vector identities.
# SPDX-License-Identifier: GPL-3.0-or-later
set -Eeuo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/env.sh"
prefix="${1:-$CIRCUITALIVE_WORK/.circuitalive/ngspice-runtime}"
source_dir="${2:-$CIRCUITALIVE_WORK/.circuitalive/sources/ngspice-47}"
patch_file="$CIRCUITALIVE_WORK/thirdparty/ngspice-xspice/sharedspice-callback-vectors.patch"
if [[ ! -s "$patch_file" ]]; then
    printf 'Missing required ngspice patch: %s. Include it in the source commit.\n' "$patch_file" >&2
    exit 1
fi
jobs="${CIRCUITALIVE_JOBS:-4}"
if [[ ! $jobs =~ ^[1-9][0-9]*$ ]]; then printf 'Invalid build job count.\n' >&2; exit 1; fi
if [[ ! -f "$source_dir/configure" && ! -f "$source_dir/autogen.sh" ]]; then
    archive="${CIRCUITALIVE_NGSPICE_ARCHIVE:-$CIRCUITALIVE_WORK/.circuitalive/downloads/ngspice-47-source.tar.gz}"
    mkdir -p -- "$(dirname -- "$archive")" "$(dirname -- "$source_dir")"
    if [[ ! -f "$archive" ]]; then
        curl --fail --location --retry 3 --output "$archive.part" \
            https://codeload.github.com/imr/ngspice/tar.gz/refs/tags/ngspice-47
        mv -- "$archive.part" "$archive"
    fi
    digest=$(sha256sum -- "$archive");digest=${digest%% *}
    if [[ $digest != 815b3dc041418fafab096295a9d12b4f4cca03538082600eb8eef2c594b1328a ]]; then
        printf 'ngspice 47 archive checksum mismatch.\n' >&2; exit 1
    fi
    mkdir -p -- "$source_dir"
    tar -xzf "$archive" -C "$source_dir" --strip-components=1
fi
cd -- "$source_dir"
bash "$CIRCUITALIVE_WORK/tools/circuitalive/apply-ngspice-patch.sh" "$source_dir" "$patch_file"
if [[ ! -f configure ]]; then ./autogen.sh; fi
# Never mix object files compiled with different CKT structure layouts.
if [[ -f Makefile ]]; then make clean; fi
./configure --prefix="$prefix" --libdir="$prefix/lib" --with-ngshared \
    --enable-xspice --enable-cider --enable-predictor --disable-debug \
    --without-x --with-readline=no CFLAGS=-O2
make -j "$jobs"
make install
python3 "$CIRCUITALIVE_WORK/tools/circuitalive/verify-ngspice-runtime.py" "$prefix/lib/libngspice.so"
install -Dm644 COPYING "$prefix/share/licenses/ngspice47/COPYING"
install -Dm644 AUTHORS "$prefix/share/licenses/ngspice47/AUTHORS"
install -Dm644 "$patch_file" "$prefix/share/licenses/ngspice47/sharedspice-callback-vectors.patch"
