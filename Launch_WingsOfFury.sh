#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Wings of Fury Static Recomp v0.1 — Linux Click-to-Launch Wrapper
set -euo pipefail
cd "$(dirname "$0")"

if [ -x "./WingsofGlory_Launcher" ]; then
    exec "./WingsofGlory_Launcher" "$@"
fi

if command -v python3 >/dev/null 2>&1 && python3 -c "import tkinter" >/dev/null 2>&1; then
    exec python3 "./wof_launcher.py" "$@"
fi

echo "Graphical UI requires Python 3 + Tkinter (e.g. sudo apt install python3-tk)."
echo "Download Python: https://www.python.org/downloads/"
echo "Falling back to CLI setup script (scripts/setup.sh)..."
exec bash "./scripts/setup.sh" "$@"
