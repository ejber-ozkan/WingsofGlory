#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Wings of Fury Static Recomp v0.1 — Linux / macOS Setup & Dependency Installer (BYOF)
#
# Usage:
#   ./scripts/setup.sh                      # Interactive setup
#   ./scripts/setup.sh /path/to/Disk.1      # Verify, extract, lift & build
#   ./scripts/setup.sh --install-deps-only  # Check & optionally install missing build deps

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

INSTALL_DEPS_ONLY=0
AUTO_INSTALL_DEPS=0
ASSET_PATH=""

for arg in "$@"; do
    case "$arg" in
        --install-deps-only) INSTALL_DEPS_ONLY=1 ;;
        --auto-install-deps) AUTO_INSTALL_DEPS=1 ;;
        *) ASSET_PATH="$arg" ;;
    esac
done

OS_NAME="$(uname -s)"
JOBS="$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"

echo "=== Wings of Fury Static Recompilation v0.1 ($OS_NAME) ==="
echo "GNU GPL v3.0 — Bring Your Own Files (no copyrighted assets included)"
echo ""

check_and_install_deps() {
    local missing=()
    command -v cmake >/dev/null 2>&1 || missing+=("cmake (https://cmake.org/download/)")
    command -v git   >/dev/null 2>&1 || missing+=("git (https://git-scm.com/downloads)")
    if ! command -v g++ >/dev/null 2>&1 && ! command -v clang++ >/dev/null 2>&1; then
        if [[ "$OS_NAME" == "Darwin" ]]; then
            missing+=("Xcode Command Line Tools (xcode-select --install)")
        else
            missing+=("C++20 compiler: g++ 12+ or clang++ 15+")
        fi
    fi

    if [[ ${#missing[@]} -eq 0 && $INSTALL_DEPS_ONLY -eq 0 ]]; then
        echo "[OK] Core build tools (cmake, git, C++20 compiler) detected."
        return
    fi

    if [[ ${#missing[@]} -gt 0 ]]; then
        echo "Missing required build tools:"
        for m in "${missing[@]}"; do
            echo "  - $m"
        done
        echo ""
    fi

    local do_install=0
    if [[ $INSTALL_DEPS_ONLY -eq 1 || $AUTO_INSTALL_DEPS -eq 1 ]]; then
        do_install=1
    else
        read -rp "Install missing build dependencies automatically now? [y/N]: " ans
        [[ "$ans" =~ ^[Yy] ]] && do_install=1
    fi

    if [[ $do_install -eq 1 ]]; then
        if [[ "$OS_NAME" == "Darwin" ]]; then
            if ! xcode-select -p >/dev/null 2>&1; then
                echo "Launching Apple Xcode Command Line Tools installer..."
                xcode-select --install || true
            fi
            if command -v brew >/dev/null 2>&1; then
                brew install cmake git lhasa
            else
                echo "Homebrew not found. Install Homebrew (https://brew.sh/) or download:"
                echo "  CMake: https://cmake.org/download/"
                echo "  Git:   https://git-scm.com/downloads"
            fi
        elif command -v apt-get >/dev/null 2>&1; then
            sudo apt-get update
            sudo apt-get install -y build-essential cmake git pkg-config unzip lhasa \
                libgl-dev libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev \
                libxfixes-dev libxss-dev libasound2-dev libpulse-dev libudev-dev libwayland-dev \
                libxkbcommon-dev python3-tk
        elif command -v dnf >/dev/null 2>&1; then
            sudo dnf install -y gcc-c++ cmake git pkgconf-pkg-config unzip p7zip-plugins \
                mesa-libGL-devel libX11-devel libXext-devel libXrandr-devel libXcursor-devel \
                libXi-devel libXfixes-devel alsa-lib-devel pulseaudio-libs-devel \
                wayland-devel libxkbcommon-devel python3-tkinter
        elif command -v pacman >/dev/null 2>&1; then
            sudo pacman -S --needed base-devel cmake git unzip lha mesa libx11 libxext \
                libxrandr libxcursor libxi libxfixes alsa-lib libpulse wayland libxkbcommon tk
        else
            echo "Unrecognized Linux package manager. Please install cmake, git, a C++20 compiler, and OpenGL/X11/Wayland dev libraries."
            echo "  CMake: https://cmake.org/download/"
            echo "  Git:   https://git-scm.com/downloads"
        fi
    fi

    if [[ $INSTALL_DEPS_ONLY -eq 1 ]]; then
        exit 0
    fi
}

check_and_install_deps

if [[ -z "$ASSET_PATH" ]]; then
    echo "Tip: For a graphical drag-and-drop UI, run: ./Launch_WingsOfFury.sh (Linux) or ./Launch_WingsOfFury.command (macOS)"
    echo "Please provide the path to your legally obtained Amiga Wings of Fury file"
    echo "(e.g., Disk.1 from WHDLoad, Wings of Fury (1990)(Broderbund).adf, .zip, .lha, or extracted folder)."
    echo "See CHECKSUMS.md for verified releases."
    read -rp "Path to original asset: " ASSET_PATH
fi

if [[ ! -e "$ASSET_PATH" ]]; then
    echo "Error: path not found: $ASSET_PATH" >&2
    exit 1
fi

ADF_PATH=""
FOLDER_PATH=""
TMP_UNPACK="$REPO_ROOT/build/tmp_unpack"
LOW_PATH="$(echo "$ASSET_PATH" | tr '[:upper:]' '[:lower:]')"

if [[ -d "$ASSET_PATH" ]]; then
    FOLDER_PATH="$ASSET_PATH"
elif [[ "$LOW_PATH" == *.zip ]]; then
    rm -rf "$TMP_UNPACK"
    mkdir -p "$TMP_UNPACK"
    unzip -q "$ASSET_PATH" -d "$TMP_UNPACK"
    ADF_PATH="$(find "$TMP_UNPACK" -type f \( -iname '*.adf' -o -iname 'disk.1' \) | head -n 1 || true)"
    if [[ -z "$ADF_PATH" ]]; then
        WINGS_BIN="$(find "$TMP_UNPACK" -type f -iname 'wings' | head -n 1 || true)"
        [[ -n "$WINGS_BIN" ]] && FOLDER_PATH="$(dirname "$WINGS_BIN")"
    fi
elif [[ "$LOW_PATH" == *.lha ]]; then
    rm -rf "$TMP_UNPACK"
    mkdir -p "$TMP_UNPACK"
    if command -v 7z >/dev/null 2>&1; then
        7z x -y "-o$TMP_UNPACK" "$ASSET_PATH" >/dev/null
    elif command -v lha >/dev/null 2>&1; then
        lha "xw=$TMP_UNPACK" "$ASSET_PATH"
    elif command -v unar >/dev/null 2>&1; then
        unar -f -o "$TMP_UNPACK" "$ASSET_PATH" >/dev/null
    else
        echo "Error: extracting .lha requires lha (lhasa), 7z, or unar. Run ./scripts/setup.sh --install-deps-only" >&2
        exit 1
    fi
    WINGS_BIN="$(find "$TMP_UNPACK" -type f -iname 'wings' | head -n 1 || true)"
    [[ -n "$WINGS_BIN" ]] && FOLDER_PATH="$(dirname "$WINGS_BIN")"
else
    ADF_PATH="$ASSET_PATH"
fi

if [[ -z "$ADF_PATH" && -z "$FOLDER_PATH" ]]; then
    echo "Error: could not find an .adf, Disk.1, or Wings_of_Fury/wings executable inside $ASSET_PATH" >&2
    exit 1
fi

echo ""
echo "[1/4] Building local extractor & MC68000 lifter (wof_extract & m68k_recomp)..."
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target wof_extract m68k_recomp -j"$JOBS"
mkdir -p generated

if [[ -n "$ADF_PATH" ]]; then
    echo ""
    echo "[2/4] Verifying & extracting Amiga assets..."
    ./build/wof_extract --verify "$ADF_PATH" || true
    ./build/wof_extract --extract "$ADF_PATH" extracted

    echo ""
    echo "[3/4] Statically lifting MC68000 -> C++20 (wings, songplay, wofsongs)..."
    ./build/m68k_recomp --adf "$ADF_PATH" --out generated/wings_recomp.cpp --module wings
    ./build/m68k_recomp --adf "$ADF_PATH" --out generated/songplay_recomp.cpp --module songplay --code-base 0x00280010 --data-base 0x00290000
    ./build/m68k_recomp --adf "$ADF_PATH" --out generated/wofsongs_recomp.cpp --module wofsongs --code-base 0x002A0010 --data-base 0x002B0000
else
    echo ""
    echo "[2/4] Copying extracted Wings_of_Fury assets..."
    mkdir -p extracted
    if [[ "$(cd "$FOLDER_PATH" && pwd)" != "$REPO_ROOT/extracted/Wings_of_Fury" ]]; then
        rm -rf extracted/Wings_of_Fury
        cp -R "$FOLDER_PATH" extracted/Wings_of_Fury
    fi
    echo ""
    echo "[3/4] Statically lifting MC68000 binaries from folder..."
    WINGS_BIN="$(find extracted/Wings_of_Fury -maxdepth 1 -type f -iname 'wings' | head -n 1)"
    ./build/m68k_recomp --hunk "$WINGS_BIN" --out generated/wings_recomp.cpp --module wings
    SP_BIN="$(find extracted/Wings_of_Fury -maxdepth 1 -type f -iname 'songplay' | head -n 1 || true)"
    WS_BIN="$(find extracted/Wings_of_Fury -maxdepth 1 -type f -iname 'wofsongs' | head -n 1 || true)"
    if [[ -n "$SP_BIN" && -n "$WS_BIN" ]]; then
        ./build/m68k_recomp --hunk "$SP_BIN" --out generated/songplay_recomp.cpp --module songplay --code-base 0x00280010 --data-base 0x00290000
        ./build/m68k_recomp --hunk "$WS_BIN" --out generated/wofsongs_recomp.cpp --module wofsongs --code-base 0x002A0010 --data-base 0x002B0000
    fi
fi

echo ""
echo "[4/4] Reconfiguring CMake & building native wings_recomp (SDL3 + OpenGL 3.3 + Dear ImGui)..."
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target wings_recomp -j"$JOBS"

if [[ -f "build/wings_recomp" && ! -f "wings_recomp" ]]; then
    cp -f "build/wings_recomp" "wings_recomp"
    chmod +x "wings_recomp"
fi

echo ""
echo "Done! Launch directly via ./wings_recomp (or ./Launch_WingsOfFury.sh / Launch_WingsOfFury.command)"
