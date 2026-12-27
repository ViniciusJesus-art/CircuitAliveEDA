#!/usr/bin/env bash
# Native Ubuntu build: Fedora binaries are never repackaged as Debian packages.
set -Eeuo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.."
source /etc/os-release
if [[ $ID != ubuntu || $VERSION_ID != 24.04 || $(uname -m) != x86_64 ]]; then
    printf 'This profile requires Ubuntu 24.04 amd64, natively or in a container.\n' >&2
    exit 1
fi
phase=${1:-all}
case "$phase" in
    all|tools|check|dependencies|build|package) ;;
    *) printf 'Unknown build phase: %s\n' "$phase" >&2; exit 1 ;;
esac
mkdir -p .circuitalive/logs
exec > >(tee -a .circuitalive/logs/deb-release.log) 2>&1
ubuntu_packages=(
        build-essential cmake ninja-build git ccache pkg-config gettext
        libwxgtk3.2-dev libwxgtk-webview3.2-dev libboost-all-dev libcairo2-dev libpixman-1-dev
        libglew-dev libglm-dev freeglut3-dev libglu1-mesa-dev libgtk-3-dev
        libcurl4-openssl-dev libgit2-dev libsecret-1-dev libspnav-dev
        libfreetype-dev libharfbuzz-dev libfontconfig1-dev libocct-data-exchange-dev
        libocct-ocaf-dev libocct-visualization-dev libprotobuf-dev protobuf-compiler
        unixodbc-dev python3-dev python3-wxgtk4.0 swig zlib1g-dev libzstd-dev
        libpoppler-dev libpoppler-glib-dev libwayland-dev dpkg-dev
        autoconf automake libtool bison flex patch libfftw3-dev libsuitesparse-dev
)
if [[ $phase == check ]]; then
    missing=()
    for package in "${ubuntu_packages[@]}"; do
        [[ $(dpkg-query -W -f='${Status}' "$package" 2>/dev/null || true) == 'install ok installed' ]] || missing+=("$package")
    done
    if (( ${#missing[@]} )); then
        printf 'Missing Ubuntu development packages: %s\nInstall with: bash tools/circuitalive/release/build-deb.sh tools\n' "${missing[*]}" >&2
        exit 1
    fi
    exit 0
fi
if [[ $phase == all || $phase == tools ]]; then
    elevate=(); if [[ $EUID -ne 0 ]]; then elevate=(sudo); fi
    "${elevate[@]}" apt-get update
    "${elevate[@]}" env DEBIAN_FRONTEND=noninteractive apt-get install -y "${ubuntu_packages[@]}"
fi
if [[ $phase == tools ]]; then exit 0; fi
# Containers run as root against the host checkout.
if [[ $EUID -eq 0 ]]; then git config --global --add safe.directory "$PWD"; fi
: "${RELEASE_VERSION:?Missing release version}"
: "${RELEASE_COMMIT:?Missing source commit}"
if [[ ! $RELEASE_VERSION =~ ^[0-9]+\.[0-9]+\.[0-9]+-(alpha\.)?[0-9]+(\.[0-9]+){0,3}$ || $(git rev-parse HEAD) != "$RELEASE_COMMIT" ]]; then
    printf 'Invalid release version or source checkout.\n' >&2
    exit 1
fi


build="${CA_RELEASE_BUILD_DIR:-build/deb}"
stage="${CA_RELEASE_STAGE_DIR:-stage/deb}"
ngroot="$PWD/.circuitalive/deb-deps"
jobs=${CIRCUITALIVE_JOBS:-2}
cache_helper=tools/circuitalive/release/deb-dependency-cache.py
dependency_profile=$(python3 "$cache_helper" profile)
prepare_native_dependencies() {
    if python3 "$cache_helper" verify "$ngroot" "$dependency_profile"; then
        printf 'Reusing verified Ubuntu native dependencies: %s\n' "$dependency_profile"
        if [[ -n ${GITHUB_OUTPUT:-} ]]; then printf 'cache-reused=true\n' >> "$GITHUB_OUTPUT"; fi
        return
    fi
    if [[ -n ${GITHUB_OUTPUT:-} ]]; then printf 'cache-reused=false\n' >> "$GITHUB_OUTPUT"; fi
    # Discard incomplete/ABI-incompatible prefixes and old intermediate objects.
    rm -rf -- "$ngroot" .circuitalive/nng-build .circuitalive/nng-1.9.0 .circuitalive/ngspice-ngspice-47
    # Pin both dependencies whose Ubuntu versions are older than the APIs/ABI used here.
    python3 - <<'PY'
import hashlib, json, tarfile, urllib.request
from pathlib import Path
import shutil
lock = json.loads(Path('tools/circuitalive/release/linux-toolchain.json').read_text())
for name in ('ubuntu_ngspice', 'ubuntu_nng'):
    entry = lock[name]
    archive = Path('.circuitalive') / (name + '.tar.gz')
    if not archive.exists() or hashlib.sha256(archive.read_bytes()).hexdigest() != entry['sha256']:
        with urllib.request.urlopen(entry['url'], timeout=120) as source, archive.open('wb') as dest:
            shutil.copyfileobj(source, dest)
    with archive.open('rb') as stream:
        if hashlib.file_digest(stream, 'sha256').hexdigest() != entry['sha256']:
            raise SystemExit(f'Source checksum mismatch: {name}')
    with tarfile.open(archive) as source:
        source.extractall('.circuitalive', filter='data')
PY
    cmake -S .circuitalive/nng-1.9.0 -B .circuitalive/nng-build -G Ninja \
        -DCMAKE_BUILD_TYPE=Release "-DCMAKE_INSTALL_PREFIX=$ngroot" -DCMAKE_INSTALL_LIBDIR=lib \
        -DBUILD_SHARED_LIBS=ON -DNNG_TESTS=OFF -DNNG_TOOLS=OFF -DNNG_ENABLE_TLS=OFF
    cmake --build .circuitalive/nng-build --parallel "$jobs"
    cmake --install .circuitalive/nng-build
    (
        cd .circuitalive/ngspice-ngspice-47
        bash ../../tools/circuitalive/apply-ngspice-patch.sh "$PWD" \
            ../../thirdparty/ngspice-xspice/sharedspice-callback-vectors.patch
        ./autogen.sh
        # Match Fedora's predictor solver. Without it, ngspice 47 produces an
        # invalid avalanche voltage after a live DC source change (1N4148/generic D).
        ./configure --prefix="$ngroot" --with-ngshared --enable-xspice --enable-cider --enable-predictor \
            --without-x --with-readline=no CFLAGS='-O2'
        make -j "$jobs"
        make install
    )
    # Keep everything needed for redistribution in the cached installation.
    # Source/build directories are intentionally not restored on a cache hit.
    install -Dm644 .circuitalive/ngspice-ngspice-47/COPYING "$ngroot/share/licenses/ngspice47/COPYING"
    install -Dm644 .circuitalive/ngspice-ngspice-47/AUTHORS "$ngroot/share/licenses/ngspice47/AUTHORS"
    install -Dm644 thirdparty/ngspice-xspice/sharedspice-callback-vectors.patch "$ngroot/share/licenses/ngspice47/sharedspice-callback-vectors.patch"
    install -Dm644 .circuitalive/nng-1.9.0/LICENSE.txt "$ngroot/share/licenses/nng190/LICENSE.txt"
    python3 "$cache_helper" record "$ngroot" "$dependency_profile"
}
if [[ $phase == all || $phase == dependencies ]]; then prepare_native_dependencies; fi
if [[ $phase == dependencies ]]; then exit 0; fi
if ! python3 "$cache_helper" verify "$ngroot" "$dependency_profile"; then
    printf 'Prepare the matching Ubuntu native dependencies before building.\n' >&2
    exit 1
fi
python3 tools/circuitalive/verify-ngspice-runtime.py "$ngroot/lib/libngspice.so"
export PATH="$ngroot/bin:$PATH"
export LD_LIBRARY_PATH="$ngroot/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export PKG_CONFIG_PATH="$ngroot/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
export CCACHE_DIR="$PWD/.circuitalive/ccache-deb" CCACHE_BASEDIR="$PWD" CCACHE_MAXSIZE=2G DPKG_DEB_THREADS_MAX=2
export CCACHE_COMPILERCHECK=content
ccache --zero-stats
trap 'ccache --show-stats || true' EXIT
if [[ $phase == all || $phase == build ]]; then
cmake -S . -B "$build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release '-DCMAKE_CXX_FLAGS_RELEASE=-O2 -DNDEBUG' \
    '-DCMAKE_C_FLAGS_RELEASE=-O2 -DNDEBUG' -DCMAKE_INSTALL_PREFIX=/opt/circuitaliveeda \
    -DCMAKE_INSTALL_LIBDIR=lib -DPYTHON_SITE_PACKAGE_PATH=lib/python3/dist-packages \
    -DPYTHON_DEST=/opt/circuitaliveeda/lib/python3/dist-packages \
    -DPYTHON_FULL_DEST=/opt/circuitaliveeda/lib/python3/dist-packages \
    "-DCMAKE_PREFIX_PATH=$ngroot" "-DNGSPICE_LIBRARY=$ngroot/lib/libngspice.so" \
    "-DNNG_LIBRARY=$ngroot/lib/libnng.so" "-DNNG_INCLUDE_DIR=$ngroot/include" \
    "-DNGSPICE_INCLUDE_DIR=$ngroot/include" "-DCIRCUITALIVE_RELEASE_VERSION=$RELEASE_VERSION" \
    -DKICAD_VERSION_EXTRA=CircuitAliveEDA -DKICAD_CONFIG_DIR=circuitalive-eda \
    -DKICAD_BUILD_QA_TESTS=ON -DKICAD_SPICE_QA=ON -DKICAD_BUILD_I18N=ON \
    -DKICAD_SCRIPTING_WXPYTHON=ON -DKICAD_IPC_API=ON -DKICAD_USE_SENTRY=OFF \
    -DKICAD_UPDATE_CHECK=OFF -DKICAD_INSTALL_DEMOS=ON -DUSE_CCACHE=ON \
    -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DCMAKE_JOB_POOLS=link=1 -DCMAKE_JOB_POOL_LINK=link
cmake --build "$build" --parallel "$jobs" --target qa_interactive_sim
python3 tools/circuitalive/release/prepare-runtime.py "$build/eeschema/sim" "$ngroot/lib/ngspice"
export SPICE_SCRIPTS="$PWD/$build/eeschema/sim/ngspice/scripts"
ctest --test-dir "$build" --output-on-failure --no-tests=error -R '^qa_interactive_sim$'
cmake --build "$build" --parallel "$jobs"
DESTDIR="$PWD/$stage" cmake --install "$build"
python3 tools/circuitalive/release/release_metadata.py record-build --stage "$stage" --version "$RELEASE_VERSION" --commit "$RELEASE_COMMIT"
fi
if [[ $phase == build ]]; then exit 0; fi
python3 tools/circuitalive/release/release_metadata.py verify-build --stage "$stage" --version "$RELEASE_VERSION" --commit "$RELEASE_COMMIT"
# Package a copy so stripping/bundling never invalidates the reusable install stage.
rm -rf stage/deb-package
mkdir -p stage/deb-package
cp -a "$stage/." stage/deb-package/
python3 tools/circuitalive/release/prepare-source-libraries.py --directory .circuitalive/deb-libraries
python3 tools/circuitalive/release/package-deb.py --stage stage/deb-package \
    --libraries .circuitalive/deb-libraries --ngspice "$ngroot" \
    --version "$RELEASE_VERSION" --commit "$RELEASE_COMMIT" --output dist
