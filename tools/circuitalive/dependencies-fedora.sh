#!/usr/bin/env bash
set -Eeuo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/env.sh"
packages=(
    gcc-c++ cmake ninja-build git pkgconf-pkg-config ccache gettext
    wxGTK-devel wxBase-devel boost-devel cairo-devel pixman-devel
    glew-devel glm-devel freeglut-devel mesa-libGLU-devel gtk3-devel
    libcurl-devel libgit2-devel libsecret-devel libspnav-devel
    freetype-devel harfbuzz-devel fontconfig-devel opencascade-devel
    protobuf-devel protobuf-compiler nng-devel unixODBC-devel
    python3-devel python3-wxpython4 swig zlib-ng-compat-devel libzstd-devel
    poppler-devel poppler-glib-devel wayland-devel
    libngspice libngspice-devel ngspice ngspice-codemodel shared-mime-info
)
case "${1:---system}" in
    --check)
        missing=()
        local_packages=$'\n'
        manifest="$CIRCUITALIVE_ROOT/.circuitalive/dependencies.sha256"
        if [[ -d "$CIRCUITALIVE_ROOT/.circuitalive/deps/usr" && -f "$manifest" ]] &&
            (cd "$CIRCUITALIVE_ROOT/.circuitalive" && sha256sum --status -c dependencies.sha256); then
            while read -r checksum archive; do
                name=$(rpm -qp --queryformat '%{NAME}' "$CIRCUITALIVE_ROOT/.circuitalive/$archive" 2>/dev/null)
                local_packages+="$name"$'\n'
            done < "$manifest"
        fi
        for package in "${packages[@]}"; do
            if ! rpm -q "$package" >/dev/null 2>&1 && [[ "$local_packages" != *$'\n'"$package"$'\n'* ]]; then
                missing+=("$package")
            fi
        done
        if (( ${#missing[@]} )); then
            printf 'Missing Fedora development packages: %s\n' "${missing[*]}" >&2
            printf 'Install with: bash tools/circuitalive/dependencies-fedora.sh --system\n' >&2
            exit 1
        fi
        exit 0
        ;;
    --system)
        shift
        if [[ $EUID -eq 0 ]]; then
            exec dnf install "$@" "${packages[@]}"
        fi
        exec sudo dnf install "$@" "${packages[@]}"
        ;;
    --local)
        # Build headers and tools are extracted locally; component libraries
        # have their own preparation command and never require system KiCad.
        mkdir -p "$CIRCUITALIVE_ROOT/.circuitalive/rpms"
        dnf --repo=fedora --repo=updates download --arch=x86_64 \
            --destdir="$CIRCUITALIVE_ROOT/.circuitalive/rpms" \
            wxGTK-devel wxBase-devel boost-devel libcurl-devel opencascade-devel \
            protobuf-devel protobuf-compiler nng-devel-1.9.0-5.fc44 \
            libngspice-devel-47-1.fc44 ngspice-47-1.fc44 ngspice-codemodel-47-1.fc44 \
            libgit2-devel-1.9.7-1.fc44 swig ccache libspnav-devel unixODBC-devel \
            libsecret-devel-0.21.7-10.fc44 poppler-devel poppler-glib-devel \
            wayland-devel gettext gettext-libs \
            gnutls-devel nettle-devel libtasn1-devel p11-kit-devel libidn2-devel gmp-devel \
            xorg-x11-server-Xvfb gh
        exec python3 "$CIRCUITALIVE_ROOT/tools/circuitalive/prepare-local-deps.py"
        ;;
    *)
        printf 'Uso: %s [--system|--local|--check]\n' "$0" >&2
        exit 2
        ;;
esac
