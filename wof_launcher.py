#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Wings of Fury — Static Recompilation v0.1
Cross-Platform BYOF Builder & Launcher UI (Windows, macOS, Linux)

No copyrighted game data or pre-compiled game code is bundled with this repository.
Users drop or choose their own legally obtained Amiga copy (ADF, WHDLoad Disk.1,
ZIP, LHA, or extracted Wings_of_Fury folder) to verify, extract, lift, build,
and launch locally on their own machine.
"""

from __future__ import annotations

import hashlib
import os
import platform
import shutil
import subprocess
import sys
import tempfile
import threading
import webbrowser
import zipfile
from pathlib import Path

try:
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk
except ImportError:
    print("Error: Python Tkinter is not installed.", file=sys.stderr)
    print("  Ubuntu/Debian: sudo apt install python3-tk", file=sys.stderr)
    print("  Fedora:        sudo dnf install python3-tkinter", file=sys.stderr)
    print("  Arch Linux:    sudo pacman -S tk", file=sys.stderr)
    print("  Or use the CLI script: ./scripts/setup.sh", file=sys.stderr)
    sys.exit(1)

# Optional native drag-and-drop support if tkinterdnd2 is available
try:
    from tkinterdnd2 import DND_FILES, TkinterDnD  # type: ignore
    HAS_DND = True
except Exception:
    HAS_DND = False
    DND_FILES = None
    TkinterDnD = None

VERSION = "0.1"


def _detect_repo_root() -> Path:
    if getattr(sys, "frozen", False):
        exe_dir = Path(sys.executable).resolve().parent
        # Walk up out of macOS .app/Contents/MacOS if packaged as an .app bundle
        for cand in (exe_dir, *exe_dir.parents):
            if (cand / "CMakeLists.txt").is_file() or (cand / "tools_bin").is_dir():
                return cand
        return exe_dir
    return Path(__file__).resolve().parent


REPO_ROOT = _detect_repo_root()

# Verified SHA-256 checksums matching CHECKSUMS.md (hashes only — zero copyrighted data)
KNOWN_SHA256: dict[str, str] = {
    "2c0ee83d6c6f5c13dd2d50ed684189b4eabb0ca18a43a42d31f3243a048a4e1b": "Broderbund ADF Archive (.zip)",
    "d5381b6a1194ee9216e623fe00802f82eb43c14be17449e034b1ce4e0cc08f16": "Wings of Fury (1990)(Broderbund).adf",
    "a57453f173149aaf0f471d450122c1a0e27ca2ec5e89c5d1cb6c1033a063f9f5": "WHDLoad Archive (WingsOfFury_v1.0.zip)",
    "654d34be35dea389d470e226308b394f454bf4a7d555b7676ed74faf970ac082": "WHDLoad Disk.1 (901,120 B)",
    "59537413d393858489bd426b47f6eb42b660633e8dddb96801bb62e35c6850b5": "WHDLoad Archive (Wings Of Fury.lha)",
}

DEPENDENCY_LINKS = [
    ("CMake 3.20+", "https://cmake.org/download/", "Cross-platform C++ build generator"),
    ("Git", "https://git-scm.com/downloads", "Fetches open-source SDL3, Dear ImGui, and stb"),
    ("Visual Studio Build Tools (Windows)", "https://visualstudio.microsoft.com/visual-cpp-build-tools/", "Free MSVC C++20 compiler (Desktop C++ workload)"),
    ("Xcode Command Line Tools (macOS)", "https://developer.apple.com/xcode/resources/", "Run: xcode-select --install"),
    ("7-Zip (Optional, for .lha)", "https://www.7-zip.org/download.html", "Optional extractor for WHDLoad .lha archives"),
    ("Homebrew (macOS package manager)", "https://brew.sh/", "Optional one-click installer for CMake & Git"),
]

# Dark Navy / Mint-Teal Palette (inspired by Xenon 2 Enhanced Recomp)
BG_ROOT     = "#0b1120"
BG_CARD     = "#111c33"
BG_CARD_HI  = "#162440"
BORDER_SUB  = "#243452"
ACCENT_MINT = "#7cf3d4"
ACCENT_HOV  = "#9bf9e0"
ACCENT_TEXT = "#072026"
TEXT_MAIN   = "#f1f5f9"
TEXT_MUTED  = "#94a3b8"
TEXT_DIM    = "#64748b"
STATUS_OK   = "#34d399"
STATUS_WARN = "#fbbf24"
STATUS_ERR  = "#f87171"


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest().lower()


def find_vs_cl() -> str | None:
    if shutil.which("cl"):
        return shutil.which("cl")
    vswhere = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / \
              "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
    if vswhere.exists():
        try:
            out = subprocess.check_output(
                [str(vswhere), "-latest", "-products", "*",
                 "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                 "-property", "installationPath"],
                text=True, stderr=subprocess.DEVNULL
            ).strip()
            if out:
                return out
        except Exception:
            pass
    return None


def find_7z_or_lha() -> tuple[str | None, str]:
    for tool in ("7z", "7zz", "lha", "unar"):
        found = shutil.which(tool)
        if found:
            return found, tool
    if platform.system() == "Windows":
        for p in (Path(r"C:\Program Files\7-Zip\7z.exe"), Path(r"C:\Program Files (x86)\7-Zip\7z.exe")):
            if p.exists():
                return str(p), "7z"
    return None, ""


def check_dependencies() -> list[tuple[str, bool, bool, str]]:
    """Returns list of (name, ok, required, detail)."""
    sysname = platform.system()
    results: list[tuple[str, bool, bool, str]] = []

    cmake_path = shutil.which("cmake")
    results.append(("CMake 3.20+", cmake_path is not None, True, cmake_path or "Not found"))

    git_path = shutil.which("git")
    results.append(("Git", git_path is not None, True, git_path or "Not found"))

    if sysname == "Windows":
        msvc = find_vs_cl()
        results.append(("MSVC C++20", msvc is not None, True, "Visual Studio C++ Tools found" if msvc else "Install VS Build Tools"))
    elif sysname == "Darwin":
        clang = shutil.which("clang++")
        results.append(("Xcode Clang++", clang is not None, True, clang or "Run: xcode-select --install"))
    else:
        cxx = shutil.which("g++") or shutil.which("clang++")
        results.append(("GCC / Clang C++20", cxx is not None, True, cxx or "Install g++ or clang"))

    lha_path, lha_tool = find_7z_or_lha()
    results.append(("LHA Extractor (opt.)", lha_path is not None, False, f"{lha_tool} found" if lha_path else "Optional (for .lha only)"))

    return results


def has_extracted_assets() -> bool:
    game_dir = REPO_ROOT / "extracted" / "Wings_of_Fury"
    if not game_dir.is_dir():
        return False
    for name in ("wings", "Wings"):
        if (game_dir / name).is_file():
            return True
    try:
        return any(p.is_file() and p.name.lower() == "wings" for p in game_dir.iterdir())
    except OSError:
        return False


def find_built_exe(name: str) -> Path | None:
    ext = ".exe" if platform.system() == "Windows" else ""
    candidates: list[Path] = []
    if name == "wings_recomp":
        candidates.append(REPO_ROOT / f"{name}{ext}")
    else:
        candidates.append(REPO_ROOT / "tools_bin" / f"{name}{ext}")
    candidates.extend([
        REPO_ROOT / "build" / "Release" / f"{name}{ext}",
        REPO_ROOT / "build" / f"{name}{ext}",
        REPO_ROOT / "build" / "default" / f"{name}{ext}",
        REPO_ROOT / "build" / "msvc" / "Release" / f"{name}{ext}",
    ])
    for c in candidates:
        if c.is_file():
            return c
    return None


def stage_root_executable() -> Path | None:
    """Ensure the locally built wings_recomp executable is copied to the main folder."""
    ext = ".exe" if platform.system() == "Windows" else ""
    root_exe = REPO_ROOT / f"wings_recomp{ext}"
    build_candidates = [
        REPO_ROOT / "build" / "Release" / f"wings_recomp{ext}",
        REPO_ROOT / "build" / f"wings_recomp{ext}",
        REPO_ROOT / "build" / "default" / f"wings_recomp{ext}",
        REPO_ROOT / "build" / "msvc" / "Release" / f"wings_recomp{ext}",
    ]
    newest_build: Path | None = None
    for c in build_candidates:
        if c.is_file():
            if newest_build is None or c.stat().st_mtime > newest_build.stat().st_mtime:
                newest_build = c

    if newest_build is not None:
        try:
            need_copy = (
                not root_exe.is_file()
                or newest_build.stat().st_mtime > root_exe.stat().st_mtime
                or newest_build.stat().st_size != root_exe.stat().st_size
            )
            if need_copy:
                shutil.copy2(newest_build, root_exe)
                if platform.system() != "Windows":
                    root_exe.chmod(root_exe.stat().st_mode | 0o755)
        except OSError:
            # If root_exe is currently running/locked on Windows, fall back to build copy
            return root_exe if root_exe.is_file() else newest_build
        return root_exe

    return root_exe if root_exe.is_file() else None


def open_folder_in_os(path: Path) -> None:
    path.mkdir(parents=True, exist_ok=True)
    sysname = platform.system()
    if sysname == "Windows":
        os.startfile(str(path))  # type: ignore[attr-defined]
    elif sysname == "Darwin":
        subprocess.Popen(["open", str(path)])
    else:
        subprocess.Popen(["xdg-open", str(path)])


class WofLauncherApp:
    def __init__(self, root: tk.Tk, initial_asset: str | None = None) -> None:
        self.root = root
        self.root.title(f"Wings of Fury: Static Recomp v{VERSION}")
        self.root.geometry("880x620")
        self.root.minsize(780, 560)
        self.root.configure(bg=BG_ROOT)

        self.selected_asset: Path | None = None
        self.active_proc: subprocess.Popen[str] | None = None
        self.cancel_flag = False
        self.busy = False
        self.log_visible = False

        self._configure_styles()
        self._build_ui()
        stage_root_executable()
        self._refresh_deps()
        self._refresh_ready_state()

        self.root.bind("<Return>", lambda _e: self._on_enter_key() if not self.busy else None)
        self.root.bind("<F5>", lambda _e: self._on_build_or_play() if not self.busy else None)
        self.root.bind("<Escape>", lambda _e: self._on_exit())

        if initial_asset and Path(initial_asset).exists():
            self._set_selected_asset(Path(initial_asset))

    def _configure_styles(self) -> None:
        style = ttk.Style()
        try:
            style.theme_use("clam")
        except Exception:
            pass
        style.configure(
            "Mint.Horizontal.TProgressbar",
            troughcolor=BG_CARD,
            bordercolor=BORDER_SUB,
            background=ACCENT_MINT,
            lightcolor=ACCENT_MINT,
            darkcolor=ACCENT_MINT,
            thickness=10,
        )

    def _build_ui(self) -> None:
        # Header Bar (matching Xenon 2 style)
        hdr = tk.Frame(self.root, bg=BG_ROOT, padx=32, pady=22)
        hdr.pack(fill="x")

        bar = tk.Frame(hdr, bg=ACCENT_MINT, width=5, height=30)
        bar.pack(side="left", padx=(0, 14))
        bar.pack_propagate(False)

        tk.Label(
            hdr, text="WINGS OF FURY  /  AMIGA 1990",
            bg=BG_ROOT, fg=TEXT_MAIN, font=("Segoe UI", 16, "bold")
        ).pack(side="left")

        tk.Label(
            hdr, text=f"STATIC RECOMP  v{VERSION}",
            bg=BG_ROOT, fg=ACCENT_MINT, font=("Segoe UI", 11, "bold")
        ).pack(side="right")

        # Main Dropzone Card
        card_outer = tk.Frame(self.root, bg=BORDER_SUB, padx=1, pady=1)
        card_outer.pack(fill="both", expand=True, padx=32, pady=(4, 14))

        self.card = tk.Frame(card_outer, bg=BG_CARD, padx=28, pady=28)
        self.card.pack(fill="both", expand=True)

        if HAS_DND and hasattr(self.card, "drop_target_register"):
            self.card.drop_target_register(DND_FILES)  # type: ignore[attr-defined]
            self.card.dnd_bind("<<Drop>>", self._on_dnd_drop)  # type: ignore[attr-defined]

        self.drop_title = tk.Label(
            self.card,
            text="Drop or choose your Amiga disk here",
            bg=BG_CARD, fg=TEXT_MAIN, font=("Segoe UI", 19, "bold")
        )
        self.drop_title.pack(pady=(12, 6))

        self.drop_sub = tk.Label(
            self.card,
            text="Select your legally obtained ADF, WHDLoad Disk.1, ZIP, LHA archive, or extracted folder.\n"
                 "Nothing copyrighted is included in this repository — everything builds locally on your machine.",
            bg=BG_CARD, fg=TEXT_MUTED, font=("Segoe UI", 10), justify="center"
        )
        self.drop_sub.pack(pady=(0, 18))

        btn_row = tk.Frame(self.card, bg=BG_CARD)
        btn_row.pack(pady=(0, 12))

        self.choose_btn = tk.Button(
            btn_row,
            text="Choose Amiga Disk / Archive",
            command=self._on_primary_btn,
            bg=ACCENT_MINT, fg=ACCENT_TEXT,
            activebackground=ACCENT_HOV, activeforeground=ACCENT_TEXT,
            relief="flat", bd=0, padx=26, pady=12,
            font=("Segoe UI", 11, "bold"), cursor="hand2"
        )
        self.choose_btn.pack(side="left", padx=6)

        self.folder_btn = tk.Button(
            btn_row,
            text="Choose Folder...",
            command=self._on_choose_folder,
            bg=BG_CARD_HI, fg=TEXT_MAIN,
            activebackground=BORDER_SUB, activeforeground=TEXT_MAIN,
            relief="flat", bd=0, padx=16, pady=12,
            font=("Segoe UI", 10), cursor="hand2"
        )
        self.folder_btn.pack(side="left", padx=6)

        self.asset_status_lbl = tk.Label(
            self.card, text="No disk selected yet. See CHECKSUMS.md for verified releases.",
            bg=BG_CARD, fg=TEXT_DIM, font=("Segoe UI", 10)
        )
        self.asset_status_lbl.pack(pady=(4, 14))

        # Action Row (Build & Play / Rebuild / Export / Cancel)
        act_row = tk.Frame(self.card, bg=BG_CARD)
        act_row.pack(pady=(0, 12))

        self.build_play_btn = tk.Button(
            act_row, text="Build & Play Wings of Fury",
            command=self._on_secondary_action,
            bg="#1d4ed8", fg="#ffffff",
            activebackground="#2563eb", activeforeground="#ffffff",
            relief="flat", bd=0, padx=22, pady=10,
            font=("Segoe UI", 10, "bold"), cursor="hand2", state="disabled"
        )
        self.build_play_btn.pack(side="left", padx=5)

        self.export_btn = tk.Button(
            act_row, text="Export Editable PNGs & WAVs",
            command=self._on_export_pngs,
            bg=BG_CARD_HI, fg=TEXT_MAIN,
            activebackground=BORDER_SUB, activeforeground=TEXT_MAIN,
            relief="flat", bd=0, padx=14, pady=10,
            font=("Segoe UI", 9), cursor="hand2"
        )
        self.export_btn.pack(side="left", padx=5)

        self.cancel_btn = tk.Button(
            act_row, text="Cancel",
            command=self._on_cancel,
            bg="#7f1d1d", fg="#ffffff",
            activebackground="#991b1b", activeforeground="#ffffff",
            relief="flat", bd=0, padx=14, pady=10,
            font=("Segoe UI", 9, "bold"), cursor="hand2"
        )

        # Progress bar & step label
        self.progress = ttk.Progressbar(
            self.card, style="Mint.Horizontal.TProgressbar",
            orient="horizontal", mode="determinate", maximum=100, value=0
        )
        self.progress.pack(fill="x", padx=24, pady=(2, 4))

        self.step_lbl = tk.Label(
            self.card, text="Ready.",
            bg=BG_CARD, fg=TEXT_MUTED, font=("Segoe UI", 9)
        )
        self.step_lbl.pack()

        # Dependency Bar
        dep_frame = tk.Frame(self.root, bg=BG_CARD, padx=16, pady=10, highlightbackground=BORDER_SUB, highlightthickness=1)
        dep_frame.pack(fill="x", padx=32, pady=(0, 10))

        dep_top = tk.Frame(dep_frame, bg=BG_CARD)
        dep_top.pack(fill="x")

        tk.Label(
            dep_top, text="BUILD DEPENDENCIES",
            bg=BG_CARD, fg=TEXT_DIM, font=("Segoe UI", 8, "bold")
        ).pack(side="left")

        tk.Button(
            dep_top, text="Download Links...",
            command=self._show_dep_links,
            bg=BG_CARD, fg=ACCENT_MINT, activebackground=BG_CARD_HI, activeforeground=ACCENT_HOV,
            relief="flat", bd=0, font=("Segoe UI", 9, "underline"), cursor="hand2"
        ).pack(side="right", padx=(8, 0))

        self.install_deps_btn = tk.Button(
            dep_top, text="Install Missing Dependencies",
            command=self._on_install_deps,
            bg=BG_CARD_HI, fg=STATUS_WARN, activebackground=BORDER_SUB, activeforeground=STATUS_WARN,
            relief="flat", bd=0, padx=10, pady=3, font=("Segoe UI", 9, "bold"), cursor="hand2"
        )
        self.install_deps_btn.pack(side="right", padx=6)

        tk.Button(
            dep_top, text="Recheck",
            command=self._refresh_deps,
            bg=BG_CARD_HI, fg=TEXT_MUTED, activebackground=BORDER_SUB, activeforeground=TEXT_MAIN,
            relief="flat", bd=0, padx=8, pady=3, font=("Segoe UI", 8), cursor="hand2"
        ).pack(side="right", padx=4)

        self.dep_badges_row = tk.Frame(dep_frame, bg=BG_CARD)
        self.dep_badges_row.pack(fill="x", pady=(6, 0))

        # Collapsible Log Output
        self.log_frame = tk.Frame(self.root, bg=BG_ROOT, padx=32)
        self.log_text = tk.Text(
            self.log_frame, height=8, bg="#060a14", fg="#cbd5e1",
            insertbackground=ACCENT_MINT, relief="flat", font=("Consolas", 9), state="disabled"
        )
        self.log_text.pack(fill="both", expand=True)

        # Footer Bar (matching Xenon 2 shortcut bar)
        ftr = tk.Frame(self.root, bg=BG_ROOT, padx=32, pady=12)
        ftr.pack(fill="x", side="bottom")

        self.footer_hint_lbl = tk.Label(
            ftr, text="Enter  Choose file   •   F5  Build & Play   •   Esc  Exit   •   GNU GPL v3.0",
            bg=BG_ROOT, fg=TEXT_DIM, font=("Segoe UI", 9)
        )
        self.footer_hint_lbl.pack(side="left")

        for label, cb in (
            ("Log", self._toggle_log),
            ("shaders/", lambda: open_folder_in_os(REPO_ROOT / "shaders")),
            ("overrides/", lambda: open_folder_in_os(REPO_ROOT / "overrides")),
        ):
            tk.Button(
                ftr, text=label, command=cb,
                bg=BG_ROOT, fg=TEXT_MUTED, activebackground=BG_CARD, activeforeground=TEXT_MAIN,
                relief="flat", bd=0, padx=8, font=("Segoe UI", 9), cursor="hand2"
            ).pack(side="right")

    def _log(self, line: str) -> None:
        def append() -> None:
            self.log_text.configure(state="normal")
            self.log_text.insert("end", line + "\n")
            self.log_text.see("end")
            self.log_text.configure(state="disabled")
        self.root.after(0, append)

    def _toggle_log(self) -> None:
        self.log_visible = not self.log_visible
        if self.log_visible:
            self.log_frame.pack(fill="both", expand=False, pady=(0, 6))
        else:
            self.log_frame.pack_forget()

    def _refresh_deps(self) -> None:
        for w in self.dep_badges_row.winfo_children():
            w.destroy()
        deps = check_dependencies()
        missing_req = False
        for name, ok, req, _detail in deps:
            if not ok and req:
                missing_req = True
            fg = STATUS_OK if ok else (STATUS_ERR if req else STATUS_WARN)
            sym = "✓" if ok else ("✗" if req else "○")
            tk.Label(
                self.dep_badges_row, text=f"{sym} {name}",
                bg=BG_CARD_HI, fg=fg, padx=10, pady=3, font=("Segoe UI", 9)
            ).pack(side="left", padx=(0, 8))
        if missing_req:
            self.install_deps_btn.configure(state="normal")
        else:
            self.install_deps_btn.configure(state="normal")

    def _is_game_built(self) -> tuple[bool, Path | None]:
        wings_exe = find_built_exe("wings_recomp")
        ready = (wings_exe is not None) and has_extracted_assets()
        return ready, wings_exe

    def _on_enter_key(self) -> None:
        ready, wings_exe = self._is_game_built()
        if ready and wings_exe and self.selected_asset is None:
            self._launch_game(wings_exe)
        elif self.selected_asset is not None:
            self._on_build_or_play()
        else:
            self._on_choose_file()

    def _on_primary_btn(self) -> None:
        ready, wings_exe = self._is_game_built()
        if ready and wings_exe and self.selected_asset is None:
            self._launch_game(wings_exe)
        else:
            self._on_choose_file()

    def _on_secondary_action(self) -> None:
        ready, _wings_exe = self._is_game_built()
        if ready and self.selected_asset is None:
            self._on_choose_file()
        else:
            self._on_build_or_play()

    def _refresh_ready_state(self) -> None:
        ready, wings_exe = self._is_game_built()
        if ready and wings_exe and self.selected_asset is None:
            exe_display = wings_exe.name
            self.drop_title.configure(text="Wings of Fury is Ready to Play")
            self.drop_sub.configure(
                text=f"Local native build detected ({exe_display} is ready in the main folder).\n"
                     f"Click Play below, double-click {exe_display} directly anytime, or pick a disk to rebuild."
            )
            self.choose_btn.configure(
                text="▶  Play Wings of Fury",
                bg=ACCENT_MINT, fg=ACCENT_TEXT,
                activebackground=ACCENT_HOV, activeforeground=ACCENT_TEXT,
                state="normal"
            )
            self.folder_btn.configure(text="Rebuild from Folder...", state="normal")
            self.build_play_btn.configure(
                text="Rebuild from Disk / Archive...",
                bg=BG_CARD_HI, fg=TEXT_MAIN,
                activebackground=BORDER_SUB, activeforeground=TEXT_MAIN,
                state="normal"
            )
            self.asset_status_lbl.configure(
                text=f"✓ Built & Ready  —  {exe_display}  +  extracted/Wings_of_Fury/",
                fg=STATUS_OK
            )
            self.footer_hint_lbl.configure(
                text="Enter  Play   •   F5  Play   •   Esc  Exit   •   GNU GPL v3.0"
            )
        elif self.selected_asset is not None:
            self.drop_title.configure(
                text="Ready to Rebuild Wings of Fury" if ready else "Drop or choose your Amiga disk here"
            )
            self.drop_sub.configure(
                text="Select your legally obtained ADF, WHDLoad Disk.1, ZIP, LHA archive, or extracted folder.\n"
                     "Nothing copyrighted is included in this repository — everything builds locally on your machine."
            )
            self.choose_btn.configure(
                text="Choose Different Disk / Archive",
                bg=BG_CARD_HI, fg=TEXT_MAIN,
                activebackground=BORDER_SUB, activeforeground=TEXT_MAIN,
                state="normal"
            )
            self.folder_btn.configure(text="Choose Folder...", state="normal")
            self.build_play_btn.configure(
                text="Rebuild & Play Wings of Fury" if ready else "Build & Play Wings of Fury",
                bg=ACCENT_MINT, fg=ACCENT_TEXT,
                activebackground=ACCENT_HOV, activeforeground=ACCENT_TEXT,
                state="normal"
            )
            self.footer_hint_lbl.configure(
                text="Enter  Build & Play   •   F5  Build & Play   •   Esc  Exit   •   GNU GPL v3.0"
            )
        else:
            self.drop_title.configure(text="Drop or choose your Amiga disk here")
            self.drop_sub.configure(
                text="Select your legally obtained ADF, WHDLoad Disk.1, ZIP, LHA archive, or extracted folder.\n"
                     "Nothing copyrighted is included in this repository — everything builds locally on your machine."
            )
            self.choose_btn.configure(
                text="Choose Amiga Disk / Archive",
                bg=ACCENT_MINT, fg=ACCENT_TEXT,
                activebackground=ACCENT_HOV, activeforeground=ACCENT_TEXT,
                state="normal"
            )
            self.folder_btn.configure(text="Choose Folder...", state="normal")
            self.build_play_btn.configure(
                text="Build & Play Wings of Fury",
                bg="#1d4ed8", fg="#ffffff",
                activebackground="#2563eb", activeforeground="#ffffff",
                state="disabled"
            )
            self.footer_hint_lbl.configure(
                text="Enter  Choose file   •   F5  Build & Play   •   Esc  Exit   •   GNU GPL v3.0"
            )

    def _on_dnd_drop(self, event: object) -> None:
        if self.busy:
            return
        raw = getattr(event, "data", "")
        if not raw:
            return
        # Handle brace-wrapped paths with spaces from tkdnd
        cleaned = raw.strip()
        if cleaned.startswith("{") and "}" in cleaned:
            cleaned = cleaned[1:cleaned.index("}")]
        else:
            cleaned = cleaned.split()[0]
        p = Path(cleaned)
        if p.exists():
            self._set_selected_asset(p)

    def _on_choose_file(self) -> None:
        if self.busy:
            return
        path = filedialog.askopenfilename(
            title="Select Wings of Fury Amiga Disk or Archive",
            filetypes=[
                ("Amiga Disk / Archive", "*.adf *.zip *.lha Disk.1"),
                ("All Files", "*.*"),
            ],
        )
        if path:
            self._set_selected_asset(Path(path))

    def _on_choose_folder(self) -> None:
        if self.busy:
            return
        path = filedialog.askdirectory(title="Select Extracted Wings_of_Fury Folder")
        if path:
            self._set_selected_asset(Path(path))

    def _set_selected_asset(self, path: Path) -> None:
        self.selected_asset = path
        if path.is_dir():
            self.asset_status_lbl.configure(text=f"Selected folder: {path}", fg=ACCENT_MINT)
        else:
            digest = sha256_file(path)
            matched = KNOWN_SHA256.get(digest)
            if matched:
                self.asset_status_lbl.configure(
                    text=f"✓ Verified ({matched})  —  {path.name}", fg=STATUS_OK
                )
            else:
                self.asset_status_lbl.configure(
                    text=f"○ Selected: {path.name} (SHA-256: {digest[:16]}... — custom/unlisted release)",
                    fg=STATUS_WARN
                )
        self._refresh_ready_state()

    def _show_dep_links(self) -> None:
        win = tk.Toplevel(self.root)
        win.title("Required & Optional Dependencies — Download Links")
        win.geometry("620x380")
        win.configure(bg=BG_ROOT)
        win.transient(self.root)

        tk.Label(
            win, text="Build Dependencies & Official Download Links",
            bg=BG_ROOT, fg=TEXT_MAIN, font=("Segoe UI", 13, "bold"), pady=14
        ).pack()
        tk.Label(
            win, text="SDL3, Dear ImGui, and stb are fetched automatically by CMake during build.",
            bg=BG_ROOT, fg=TEXT_MUTED, font=("Segoe UI", 9)
        ).pack(pady=(0, 10))

        for name, url, desc in DEPENDENCY_LINKS:
            row = tk.Frame(win, bg=BG_CARD, padx=14, pady=8, highlightbackground=BORDER_SUB, highlightthickness=1)
            row.pack(fill="x", padx=20, pady=4)
            tk.Label(row, text=name, bg=BG_CARD, fg=TEXT_MAIN, font=("Segoe UI", 10, "bold")).pack(side="left")
            tk.Button(
                row, text="Open Download Page", command=lambda u=url: webbrowser.open(u),
                bg=ACCENT_MINT, fg=ACCENT_TEXT, relief="flat", bd=0, padx=10, pady=4,
                font=("Segoe UI", 8, "bold"), cursor="hand2"
            ).pack(side="right")
            tk.Label(row, text=f"  ({desc})", bg=BG_CARD, fg=TEXT_DIM, font=("Segoe UI", 8)).pack(side="left")

    def _on_install_deps(self) -> None:
        if self.busy:
            return
        sysname = platform.system()
        if sysname == "Windows":
            if not shutil.which("winget"):
                messagebox.showinfo(
                    "Install Dependencies",
                    "winget was not found. Opening the Download Links dialog so you can install CMake, Git, and VS Build Tools."
                )
                self._show_dep_links()
                return
            cmd = [
                "pwsh" if shutil.which("pwsh") else "powershell",
                "-NoProfile", "-ExecutionPolicy", "Bypass",
                "-File", str(REPO_ROOT / "scripts" / "setup.ps1"),
                "-InstallDepsOnly",
            ]
            msg = "Run Windows winget installer to install any missing build tools (CMake, Git, Visual Studio C++ Build Tools, 7-Zip)?"
        elif sysname == "Darwin":
            cmd = ["bash", str(REPO_ROOT / "scripts" / "setup.sh"), "--install-deps-only"]
            msg = "Install missing macOS build tools using Xcode Command Line Tools / Homebrew (cmake, git)?"
        else:
            cmd = ["bash", str(REPO_ROOT / "scripts" / "setup.sh"), "--install-deps-only"]
            msg = "Install missing Linux build dependencies (cmake, git, g++, OpenGL & SDL3 dev packages) using your system package manager?"

        if not messagebox.askyesno("Install Missing Dependencies", msg):
            return
        if not self.log_visible:
            self._toggle_log()
        self._set_busy(True, "Installing missing dependencies...")
        threading.Thread(target=self._run_dep_install_thread, args=(cmd,), daemon=True).start()

    def _run_dep_install_thread(self, cmd: list[str]) -> None:
        try:
            rc = self._run_logged(cmd)
            self.root.after(0, self._refresh_deps)
            if rc == 0:
                self._finish_ui("Dependencies installed. Ready to build!", 100)
            else:
                self._finish_ui("Dependency installer exited with errors — check Log or Download Links.", 0)
        except Exception as exc:
            self._log(f"Error: {exc}")
            self._finish_ui("Dependency install failed — use Download Links.", 0)

    def _on_export_pngs(self) -> None:
        if self.busy:
            return
        extract_exe = find_built_exe("wof_extract")
        src: Path | None = None
        if (REPO_ROOT / "extracted" / "Wings_of_Fury" / "shapes").is_dir():
            src = REPO_ROOT / "extracted" / "Wings_of_Fury"
        elif self.selected_asset and self.selected_asset.is_file():
            src = self.selected_asset

        if not extract_exe or not src:
            messagebox.showinfo(
                "Export Editable PNGs & WAVs",
                "Build once from your Amiga disk first so wof_extract and extracted assets are available."
            )
            return

        out_dir = REPO_ROOT / "overrides_dump"
        if not self.log_visible:
            self._toggle_log()
        self._set_busy(True, "Exporting all screens, 1,049 sprites, and WAVs...")

        def worker() -> None:
            rc = self._run_logged([str(extract_exe), "--dump-pngs", str(src), str(out_dir)])
            if rc == 0:
                self._finish_ui(f"Exported editable PNGs & WAVs to {out_dir.name}/!", 100)
                self.root.after(0, lambda: open_folder_in_os(out_dir))
            else:
                self._finish_ui("PNG export failed — check Log.", 0)

        threading.Thread(target=worker, daemon=True).start()

    def _on_build_or_play(self) -> None:
        if self.busy:
            return
        ready, wings_exe = self._is_game_built()
        if self.selected_asset is None and ready and wings_exe:
            self._launch_game(wings_exe)
            return

        if self.selected_asset is None:
            self._on_choose_file()
            return

        missing_req = [name for name, ok, req, _ in check_dependencies() if req and not ok]
        if missing_req:
            if messagebox.askyesno(
                "Missing Dependencies",
                f"Required tools are missing: {', '.join(missing_req)}.\n\n"
                "Would you like to open the Download Links window (or click 'Install Missing Dependencies')?"
            ):
                self._show_dep_links()
            return

        if not self.log_visible:
            self._toggle_log()
        self.cancel_flag = False
        self._set_busy(True, "[1/4] Preparing Amiga asset...")
        threading.Thread(target=self._build_pipeline_thread, args=(self.selected_asset,), daemon=True).start()

    def _set_busy(self, busy: bool, status: str) -> None:
        def update() -> None:
            self.busy = busy
            st = "disabled" if busy else "normal"
            self.choose_btn.configure(state=st)
            self.folder_btn.configure(state=st)
            self.build_play_btn.configure(state=st)
            self.export_btn.configure(state=st)
            self.step_lbl.configure(text=status)
            if busy:
                self.cancel_btn.pack(side="left", padx=5)
            else:
                self.cancel_btn.pack_forget()
        self.root.after(0, update)

    def _set_progress(self, pct: int, status: str) -> None:
        def update() -> None:
            self.progress["value"] = pct
            self.step_lbl.configure(text=status)
        self.root.after(0, update)

    def _finish_ui(self, status: str, pct: int) -> None:
        def update() -> None:
            self.progress["value"] = pct
            self._set_busy(False, status)
            self._refresh_ready_state()
        self.root.after(0, update)

    def _on_cancel(self) -> None:
        self.cancel_flag = True
        if self.active_proc and self.active_proc.poll() is None:
            self.active_proc.terminate()
        self._log("[Cancelled by user]")

    def _run_logged(self, cmd: list[str]) -> int:
        self._log("$ " + " ".join(cmd))
        popen_kwargs: dict[str, object] = {}
        if platform.system() == "Windows":
            popen_kwargs["creationflags"] = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        self.active_proc = subprocess.Popen(
            cmd, cwd=str(REPO_ROOT),
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True, encoding="utf-8", errors="replace",
            **popen_kwargs,  # type: ignore[arg-type]
        )
        assert self.active_proc.stdout is not None
        for line in self.active_proc.stdout:
            self._log(line.rstrip())
            if self.cancel_flag:
                self.active_proc.terminate()
                break
        rc = self.active_proc.wait()
        self.active_proc = None
        return rc

    def _resolve_source(self, source: Path, tmp_dir: Path) -> tuple[Path | None, Path | None]:
        """Returns (adf_path, extracted_game_dir) depending on input format."""
        if source.is_dir():
            if (source / "Wings_of_Fury" / "wings").is_file() or (source / "Wings_of_Fury" / "Wings").is_file():
                return None, source / "Wings_of_Fury"
            if (source / "wings").is_file() or (source / "Wings").is_file():
                return None, source
            for f in source.rglob("*"):
                if f.is_file() and (f.suffix.lower() == ".adf" or f.name.lower() == "disk.1"):
                    return f, None
            return None, None

        low = source.name.lower()
        if low.endswith(".zip"):
            with zipfile.ZipFile(source, "r") as zf:
                zf.extractall(tmp_dir)
            return self._resolve_source(tmp_dir, tmp_dir)

        if low.endswith(".lha"):
            tool_path, tool_name = find_7z_or_lha()
            if not tool_path:
                raise RuntimeError("LHA archive requires 7-Zip (7z), lha, or unar. See Download Links.")
            if tool_name in ("7z", "7zz"):
                rc = self._run_logged([tool_path, "x", "-y", f"-o{tmp_dir}", str(source)])
            elif tool_name == "unar":
                rc = self._run_logged([tool_path, "-f", "-o", str(tmp_dir), str(source)])
            else:
                rc = self._run_logged([tool_path, f"xw={tmp_dir}", str(source)])
            if rc != 0:
                raise RuntimeError("Failed to unpack LHA archive.")
            return self._resolve_source(tmp_dir, tmp_dir)

        return source, None

    def _build_pipeline_thread(self, source: Path) -> None:
        tmp_dir = Path(tempfile.mkdtemp(prefix="wof_setup_"))
        try:
            cfg_cmd = ["cmake", "-B", "build"]
            if platform.system() != "Windows":
                cfg_cmd.append("-DCMAKE_BUILD_TYPE=Release")
            jobs = str(os.cpu_count() or 4)

            extract_exe = find_built_exe("wof_extract")
            recomp_exe = find_built_exe("m68k_recomp")
            if extract_exe and recomp_exe:
                self._set_progress(25, "[1/4] Using pre-built local extractor & MC68000 lifter...")
                self._log(f"Using pre-built tools: {extract_exe.name}, {recomp_exe.name}")
            else:
                self._set_progress(10, "[1/4] Building local extractor & MC68000 lifter...")
                if self._run_logged(cfg_cmd) != 0 or self.cancel_flag:
                    self._finish_ui("CMake configure failed — check Log.", 0)
                    return

                bld_tools = ["cmake", "--build", "build", "--config", "Release", "--target", "wof_extract", "m68k_recomp", "-j", jobs]
                if self._run_logged(bld_tools) != 0 or self.cancel_flag:
                    self._finish_ui("Building tools failed — check Log.", 0)
                    return

                extract_exe = find_built_exe("wof_extract")
                recomp_exe = find_built_exe("m68k_recomp")
                if not extract_exe or not recomp_exe:
                    self._finish_ui("Could not locate built tools in build/.", 0)
                    return

            self._set_progress(35, "[2/4] Verifying & extracting Amiga assets locally...")
            adf_path, folder_path = self._resolve_source(source, tmp_dir)
            gen_dir = REPO_ROOT / "generated"
            gen_dir.mkdir(exist_ok=True)

            if adf_path:
                self._run_logged([str(extract_exe), "--verify", str(adf_path)])
                if self._run_logged([str(extract_exe), "--extract", str(adf_path), "extracted"]) != 0 or self.cancel_flag:
                    self._finish_ui("Asset extraction failed — check Log.", 0)
                    return

                self._set_progress(55, "[3/4] Statically lifting MC68000 -> C++20...")
                for args in (
                    ["--adf", str(adf_path), "--out", "generated/wings_recomp.cpp", "--module", "wings"],
                    ["--adf", str(adf_path), "--out", "generated/songplay_recomp.cpp", "--module", "songplay",
                     "--code-base", "0x00280010", "--data-base", "0x00290000"],
                    ["--adf", str(adf_path), "--out", "generated/wofsongs_recomp.cpp", "--module", "wofsongs",
                     "--code-base", "0x002A0010", "--data-base", "0x002B0000"],
                ):
                    if self._run_logged([str(recomp_exe), *args]) != 0 or self.cancel_flag:
                        self._finish_ui("MC68000 lifting failed — check Log.", 0)
                        return
            elif folder_path:
                dst_game = REPO_ROOT / "extracted" / "Wings_of_Fury"
                if dst_game.resolve() != folder_path.resolve():
                    if dst_game.exists():
                        shutil.rmtree(dst_game)
                    shutil.copytree(folder_path, dst_game)
                self._set_progress(55, "[3/4] Statically lifting MC68000 binaries from folder...")
                def find_ci(d: Path, nm: str) -> Path | None:
                    for item in d.iterdir():
                        if item.name.lower() == nm.lower():
                            return item
                    return None
                wings_bin = find_ci(dst_game, "wings")
                if not wings_bin:
                    self._finish_ui("Could not find 'wings' executable inside folder.", 0)
                    return
                if self._run_logged([str(recomp_exe), "--hunk", str(wings_bin),
                                     "--out", "generated/wings_recomp.cpp", "--module", "wings"]) != 0:
                    self._finish_ui("Lifting wings binary failed.", 0)
                    return
                sp_bin = find_ci(dst_game, "songplay")
                ws_bin = find_ci(dst_game, "wofsongs")
                if sp_bin and ws_bin:
                    self._run_logged([str(recomp_exe), "--hunk", str(sp_bin), "--out", "generated/songplay_recomp.cpp",
                                      "--module", "songplay", "--code-base", "0x00280010", "--data-base", "0x00290000"])
                    self._run_logged([str(recomp_exe), "--hunk", str(ws_bin), "--out", "generated/wofsongs_recomp.cpp",
                                      "--module", "wofsongs", "--code-base", "0x002A0010", "--data-base", "0x002B0000"])
            else:
                self._finish_ui("Could not find an Amiga ADF, Disk.1, or Wings_of_Fury folder inside selection.", 0)
                return

            self._set_progress(75, "[4/4] Compiling native wings_recomp (SDL3 + OpenGL 3.3 + Dear ImGui)...")
            if self._run_logged(cfg_cmd) != 0 or self.cancel_flag:
                self._finish_ui("CMake reconfigure failed — check Log.", 0)
                return
            if self._run_logged(["cmake", "--build", "build", "--config", "Release", "--target", "wings_recomp", "-j", jobs]) != 0 or self.cancel_flag:
                self._finish_ui("Native build failed — check Log.", 0)
                return

            wings_exe = stage_root_executable() or find_built_exe("wings_recomp")
            self.selected_asset = None
            self._finish_ui("Build complete! Launching Wings of Fury...", 100)
            if wings_exe:
                self.root.after(200, lambda: self._launch_game(wings_exe))
        except Exception as exc:
            self._log(f"Error: {exc}")
            self._finish_ui(f"Error: {exc}", 0)
        finally:
            shutil.rmtree(tmp_dir, ignore_errors=True)

    def _launch_game(self, wings_exe: Path) -> None:
        self._log(f"Launching {wings_exe}...")
        subprocess.Popen([str(wings_exe)], cwd=str(REPO_ROOT))
        self.step_lbl.configure(text=f"Launched {wings_exe.name} — Press F1 / Tab in-game for the Recomp Menu.")

    def _on_exit(self) -> None:
        if self.busy and self.active_proc and self.active_proc.poll() is None:
            self.active_proc.terminate()
        self.root.destroy()


def main() -> None:
    initial = sys.argv[1] if len(sys.argv) > 1 else None
    root = TkinterDnD.Tk() if (HAS_DND and TkinterDnD is not None) else tk.Tk()
    WofLauncherApp(root, initial)
    root.mainloop()


if __name__ == "__main__":
    main()
