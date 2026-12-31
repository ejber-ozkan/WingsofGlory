#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Wings of Fury Static Recomp v0.1 — macOS Click-to-Launch Wrapper
set -euo pipefail
cd "$(dirname "$0")"

if [ -x "./WingsofGlory_Launcher" ]; then
    exec "./WingsofGlory_Launcher" "$@"
fi

if ! command -v python3 >/dev/null 2>&1; then
    echo "Python 3 is required for the graphical launcher UI."
    echo "Download: https://www.python.org/downloads/macos/  (or: brew install python)"
    echo "Or run the CLI script directly: ./scripts/setup.sh"
    exit 1
fi

exec python3 "./wof_launcher.py" "$@"
