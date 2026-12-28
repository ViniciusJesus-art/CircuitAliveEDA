#!/usr/bin/env bash
# Shared native/container Fedora 44 build and package phases.
set -Eeuo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.."
if [[ $(uname -m) != x86_64 ]]; then
    printf 'Use Fedora 44 x86_64, natively or in the release container.\n' >&2
    exit 1
fi
source /etc/os-release
if [[ $ID != fedora || $VERSION_ID != 44 ]]; then
    printf 'This release profile requires Fedora 44.\n' >&2
    exit 1
fi
phase=${1:-all}
case "$phase" in all|tools|dependencies|build|package) ;; *) printf 'Unknown phase: %s\n' "$phase" >&2; exit 1 ;; esac
if [[ $phase == all || $phase == tools ]]; then
    elevate=(); if [[ $EUID -ne 0 ]]; then elevate=(sudo); fi
"${elevate[@]}" dnf install -y git ca-certificates curl python3 rpm-build cpio tar gzip zstd \
    binutils findutils which diffutils patch make desktop-file-utils python3-six python3-typing-extensions \
    autoconf automake libtool flex bison fftw-devel suitesparse-devel glib2-devel libgcrypt-devel libslirp-devel
bash tools/circuitalive/dependencies-fedora.sh --system --assumeyes
fi
if [[ $phase == tools ]]; then exit 0; fi
: "${RELEASE_VERSION:?Missing release version}"
: "${RELEASE_COMMIT:?Missing source commit}"
formats=${RELEASE_FORMATS:-rpm,appimage}
case "$formats" in rpm|appimage|rpm,appimage) ;; *) printf 'Select rpm, appimage or rpm,appimage.\n' >&2; exit 1 ;; esac
if [[ ! $RELEASE_VERSION =~ ^[0-9]+\.[0-9]+\.[0-9]+-(alpha\.)?[0-9]+(\.[0-9]+){0,3}$ ]]; then
    printf 'Invalid release version.\n' >&2; exit 1
fi
mkdir -p .circuitalive/logs
exec > >(tee -a .circuitalive/logs/linux-release.log) 2>&1
source tools/circuitalive/env.sh
cd -- "$CIRCUITALIVE_WORK"
# The checkout belongs to the hosted runner user; the container builds as root.
if [[ $EUID -eq 0 ]]; then
    git config --global --add safe.directory "$PWD"
    git config --global --add safe.directory "$CIRCUITALIVE_WORK"
fi
if [[ $(git rev-parse HEAD) != "$RELEASE_COMMIT" ]]; then
    printf 'Checkout does not match the release commit.\n' >&2
    exit 1
fi
# The bundled private code-model headers currently match ngspice 47 on Linux.
if [[ $(pkg-config --modversion ngspice) != 47 ]]; then
    printf 'Revalidate the Linux code-model ABI before using another ngspice version.\n' >&2
    exit 1
fi
export CCACHE_BASEDIR="$PWD" CCACHE_MAXSIZE=2G
export CCACHE_COMPILERCHECK=content
ccache --zero-stats
trap 'ccache --show-stats || true' EXIT
jobs=${CIRCUITALIVE_JOBS:-2}
build="${CA_RELEASE_BUILD_DIR:-build/circuitalive}"
prefix="$PWD/${CA_RELEASE_STAGE_DIR:-stage/linux}"
ngroot="$CIRCUITALIVE_WORK/.circuitalive/ngspice-runtime"
if [[ $phase == all || $phase == dependencies ]]; then
    bash tools/circuitalive/build-ngspice.sh "$ngroot"
    python3 tools/circuitalive/build_esp32_backend.py --jobs "$jobs"
fi
if [[ $phase == dependencies ]]; then exit 0; fi
if [[ $phase == all || $phase == build ]]; then
if [[ ! -s .circuitalive/esp32/lib/libqemu-xtensa.so ]]; then
    printf 'Prepare the ESP32 backend with the dependencies phase before building a release.\n' >&2
    exit 1
fi
bash tools/circuitalive/configure.sh -B "$build" \
    -DCMAKE_BUILD_TYPE=Release '-DCMAKE_CXX_FLAGS_RELEASE=-O2 -DNDEBUG' \
    '-DCMAKE_C_FLAGS_RELEASE=-O2 -DNDEBUG' \
    "-DCMAKE_INSTALL_PREFIX=$prefix" "-DCIRCUITALIVE_RELEASE_VERSION=$RELEASE_VERSION" \
    "-DNGSPICE_INCLUDE_DIR=$ngroot/include" "-DNGSPICE_LIBRARY=$ngroot/lib/libngspice.so"
cmake --build "$build" --parallel "$jobs" --target qa_interactive_sim
python3 tools/circuitalive/release/prepare-runtime.py "$build/eeschema/sim" "$ngroot/lib/ngspice"
export SPICE_SCRIPTS="$PWD/$build/eeschema/sim/ngspice/scripts"
ctest --test-dir "$build" --output-on-failure --no-tests=error -R '^qa_interactive_sim$'
cmake --build "$build" --parallel "$jobs"
cmake --install "$build"
mkdir -p "$prefix/share/licenses/ngspice47"
cp -a "$ngroot/share/licenses/ngspice47/." "$prefix/share/licenses/ngspice47/"
python3 tools/circuitalive/release/prepare-runtime.py "$prefix/bin" "$ngroot/lib/ngspice"
python3 tools/circuitalive/release/release_metadata.py record-build --stage "$prefix" --version "$RELEASE_VERSION" --commit "$RELEASE_COMMIT"
fi
if [[ $phase == build ]]; then exit 0; fi
python3 tools/circuitalive/release/release_metadata.py verify-build --stage "$prefix" --version "$RELEASE_VERSION" --commit "$RELEASE_COMMIT"
python3 tools/circuitalive/prepare-local-libraries.py --download
package_args=(
    --prefix "$prefix" --libraries "$PWD/.circuitalive/libraries/usr/share/kicad" \
    --version "$RELEASE_VERSION" --commit "$RELEASE_COMMIT" --output "$PWD/dist" --skip-tar \
)
if [[ $formats == appimage ]]; then package_args+=(--skip-rpm); fi
if [[ $formats == *appimage* ]]; then
    python3 tools/circuitalive/release/prepare-appimage-tools.py --directory .circuitalive/appimage-tools
    package_args+=(--appimagetool .circuitalive/appimage-tools/appimagetool-x86_64.AppImage
                   --appimage-runtime .circuitalive/appimage-tools/runtime-x86_64)
fi
python3 tools/circuitalive/release/package-linux.py "${package_args[@]}"
