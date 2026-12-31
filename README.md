# WingsofGlory (a Wings of Fury Recomp) — v0.1

A cross-platform (**Windows, macOS, Linux**) **C++20 static recompilation** project for the Commodore Amiga version of **Wings of Fury (1990, Broderbund / Unlimited Software Inc.)**, licensed under **GNU GPL v3.0**.

> ### Important Copyright & Bring Your Own Files (BYOF) Notice
> This repository contains **zero copyrighted game data, disk images, graphics, maps, sound effects, music, or lifted game code**. We do **not** distribute pre-built game executables.
>
> To play, supply your own legally obtained Amiga copy of *Wings of Fury* (ADF, WHDLoad `Disk.1`, ZIP, or LHA — see [CHECKSUMS.md](CHECKSUMS.md)) and use the included cross-platform GUI Launcher or setup scripts to verify, extract, lift, and compile locally on your own machine.

---

## Features in v0.1

### Exact Amiga Static Recompilation Core
- **Automated MC68000 → C++20 Static Lifter (`m68k_recomp`):** Lifts the canonical 94,292-byte `wings` game binary plus the `songplay` & `wofsongs` audio modules directly into native C++20.
- **AmigaOS & OCS Chipset HAL:** Minimal clean-room implementations of Exec, DOS, Graphics, `ciaa.resource`, complete `mathffp.library`, Copper list rasterizer (5 bpp Lo-Res playfield + 4 bpp Hi-Res cockpit split-screen), 16-bit Blitter, and 4-channel 44.1 kHz stereo Paula DMA audio with Level-4 audio interrupt dispatch.
- **Authentic Amiga Timing:** Gameplay animations (deck crewman, US flag, radar dishes, enemy soldiers, smoke, carrier elevator) locked 1:1 with `wings`'s native 4-VBlank physics clock, while intro scrolling text, menus, VBlank cockpit ticker, and Paula audio run at full 50/60 Hz.

### Cross-Platform GUI Builder & Launcher
- **Drop-Your-Disks Setup UI (`wof_launcher.py`):** Modern cross-platform graphical launcher for Windows, macOS, and Linux (`Launch_WingsOfFury.bat`, `Launch_WingsOfFury.command`, `Launch_WingsOfFury.sh`):
  - Choose or drop your Amiga `.adf`, WHDLoad `Disk.1`, `.zip`, `.lha`, or extracted `Wings_of_Fury/` folder.
  - Built-in SHA-256 checksum verification against [CHECKSUMS.md](CHECKSUMS.md).
  - Automatic dependency detection with direct download links and optional one-click dependency installation.
  - Live progress bar, collapsible build log, one-click PNG/WAV export, and quick shortcuts to `overrides/` and `shaders/`.
- **Native In-App Disk Dropper:** If `wings_recomp` is launched without extracted assets, its SDL3 window displays a native drag-and-drop disk importer.

### In-Game Recomp Menu (`F1` / `Tab` / Gamepad `Back` or `Share`)
All enhancements are optional, auto-saved to your OS user preferences (`settings.ini`), and include one-click **Authentic 1990** and **Modern Enhanced** presets:

- **Display & Aspect Ratio:**
  - **Amiga Original 4:3** or **Widescreen 16:9** (hotkey `F2`)
  - Fullscreen toggle (`F11`) and optional Integer Scaling
  - Frame pacing selector: **50 Hz (Original PAL)**, **60 Hz (NTSC / Smooth)**, or **120 Hz (High Refresh)**
  - **Smooth Motion (`F3`):** Optional sub-tick 50/60/120 FPS interpolation of camera scrolling, aircraft, ships, projectiles, soldiers, and smoke/explosion particles while keeping 100% authentic 1990 Amiga physics, hitboxes, and animation timing (turn OFF for original 12.5/15 FPS Amiga feel)
- **GPU CRT Shaders (OpenGL 3.3 / GLSL):**
  - Built-in presets: **None (Sharp 1990 Pixels)**, **CRT-Easymode**, **CRT-Lottes**, and **CRT-Geom** with live sliders for scanlines, shadow mask, curvature, and phosphor bloom
  - **Custom `shaders/*.glsl` Drop-In Loader:** Drop any `#version 330 core` fragment shader into [`shaders/`](shaders/README.md) (including free shaders adapted from [`libretro/slang-shaders/crt`](https://github.com/libretro/slang-shaders/tree/master/crt)) and click **Reload** live; ships with two GPL-3.0 examples (`amiga_1084s_warm.glsl`, `night_vision_green.glsl`)
- **Optional Modern VFX (all toggleable independently + global `25%`–`150%` intensity slider, strictly clipped to playfield above cockpit HUD and 100% disabled in Authentic 1990 preset):**
  - **Atmospheric Pacific Sky & Ocean Shimmer:** Replaces the flat Amiga `$0AF` sky with a sunlit cerulean-to-horizon gradient, parallax golden sun with atmospheric halo, drifting cirrus wisps, and animated Pacific sunlight glints across ocean waves
  - **Dynamic Point Lighting & Wide Fire Bloom:** Up to 8 simultaneous real-time 2D GPU point lights driven by live explosions, rockets, and Hellcat gunfire—illuminating aircraft, carrier steel, and islands while casting shimmering firelight reflections onto the ocean—paired with 3-ring wide fire bloom and battle-damage red edge flash
  - **HD 60/120 FPS Particles & Shockwaves:** Expanding shockwave rings, layered fireballs, arcing glowing embers, rising dark smoke plumes, tall Pacific ocean splash geysers, rocket exhaust flames & contrails, torpedo foam wakes, Hellcat muzzle starbursts & tracers, high-speed wingtip contrails, and battle-damage oil smoke
  - **Dynamic Explosion & Impact Screen Shake:** Proximity-scaled damped camera shake triggered by ordnance blasts, battle hits, gunfire vibration, and carrier touchdowns
- **Controls & Accessibility:**
  - Full **Xbox, PlayStation (PS4 / PS5), and Nintendo Switch** gamepad support via SDL3 HIDAPI, plus independent **Keyboard / Mouse / Gamepad** toggles for menus and flight
  - **Classic Amiga 1-Button** mode or **Modern Assisted** mode (separate Machine Gun and instant Ordnance fire button)
  - **Auto-Takeoff & Turn Toward Mission:** Closed-loop carrier takeoff autopilot (auto-engages after weapon selection or press `T` / Gamepad `Y` on deck; move stick/arrows anytime to take manual control)
  - **Auto-Landing on Carrier:** Closed-loop return-to-carrier autopilot (toggleable ON/OFF; press `L` / Gamepad `RB` or `R1` anytime in flight to return to the USS Wasp, line up on the stern glide slope, flare with the tailhook onto the flight deck, brake, taxi onto the elevator, and lower into the hangar to refuel & rearm; move stick/arrows anytime to take manual control)
  - **Intuitive Up/Down Flight:** Pressing Up alone climbs smoothly and releasing Down auto-levels your nose back to `0°` (while keeping the classic carrier landing flare on low carrier approaches)
  - **Auto-Slowdown Near Enemy Islands:** Automatically trims airspeed to safe non-stalling cruise (`1015`) and gently eases approach pace (`50%`–`100%` slider) when nearing or flying over active enemy islands while keeping full freedom to turn, climb, dive, and fire
  - **Carrier Landing Glide-Slope** & **Torpedo Release Altitude** HUD overlays
  - **Skip Intro on Launch** toggle
- **Cheats (Built-in 1990 Engine Flags):**
  - **Indestructible (Enemy Fire):** Uses `wings`'s built-in invulnerability flag (`A4-16524`) — immune to AA flak, ship fire, soldiers, and enemy fighters while hitting the ground/ocean still crashes normally
  - **Infinite Ordnance (All Types):** Uses `wings`'s built-in infinite-ordnance flag (`A4-23697`) for Bombs, Rockets, and Torpedoes (machine gun is already unlimited)
  - **Infinite Fuel**, **Infinite Lives**, **Switch Ordnance Mid-Flight (Bombs / Rockets / Torpedoes)**, **Refuel & Repair Oil Now**, **+1 Extra Life**, and an optional toggle to unlock the classic 1990 **`COLIN`** keyboard cheats (`F`/`P`/`M`/`C`/`D`)

### Bring Your Own Images & Audio (`overrides/`)
- **One-Click Asset Exporter:** Run `wof_extract --dump-pngs` or click **Export Editable PNGs & WAVs...** in the Recomp Menu / Launcher to export:
  - All **12 IFF screens** (`screens/*.png`)
  - All **1,049 named `PPkc` sprites** across all 12 banks (`shapes/<bank>/<sprite>.png`, transparent alpha)
  - All **8 Paula SFX** (`sounds/*.wav`) + `manifest.json`
- **Live Transparent Override Loader:** Copy any edited PNG or WAV into `overrides/` (keeping `screens/`, `shapes/<bank>/`, or `sounds/` paths) and enable **Custom PNG/WAV Overrides** in the Recomp Menu. Overridden files are automatically quantized and re-encoded into native Amiga `ILBM`, `PPkc`/`Rpck`, or 8-bit Paula PCM at load time.

---

## Dependencies & Download Links

> **Open-source C++ libraries fetched automatically by CMake during build:** [SDL3 (`release-3.2.8`)](https://github.com/libsdl-org/SDL), [Dear ImGui (`v1.91.8`)](https://github.com/ocornut/imgui), and [stb](https://github.com/nothings/stb). You do not need to download them manually.

| Dependency | Required? | Download Link | Notes |
| :--- | :--- | :--- | :--- |
| **CMake 3.20+** | Required | https://cmake.org/download/ | Cross-platform build generator |
| **Git** | Required | https://git-scm.com/downloads | Used by CMake FetchContent for SDL3, ImGui, stb |
| **C++20 Compiler** | Required | **Windows:** [Visual Studio 2022 Build Tools](https://visualstudio.microsoft.com/visual-cpp-build-tools/) *(Desktop C++ workload)*<br>**macOS:** [Xcode Command Line Tools](https://developer.apple.com/xcode/resources/) (`xcode-select --install`)<br>**Linux:** GCC 12+ or Clang 15+ | Compiles tools and your local `wings_recomp` binary |
| **Python 3 (with Tkinter)** | Optional *(for GUI Launcher)* | https://www.python.org/downloads/ | Powers `wof_launcher.py` (pre-installed on most macOS/Linux systems) |
| **7-Zip / `lhasa` / `unar`** | Optional *(only for `.lha`)* | https://www.7-zip.org/download.html | Only needed if supplying a WHDLoad `.lha` archive |

### Optional One-Command Dependency Installers

Both the **GUI Launcher** (**Install Missing Dependencies** button) and the **CLI setup scripts** (`-InstallDepsOnly` / `--install-deps-only`) can install missing tools automatically:

- **Windows (PowerShell + `winget`):**
  ```powershell
  pwsh -File scripts\setup.ps1 -InstallDepsOnly
  ```
- **macOS (Xcode CLT + [Homebrew](https://brew.sh/)):**
  ```bash
  ./scripts/setup.sh --install-deps-only
  ```
- **Linux (`apt`, `dnf`, or `pacman` — installs compiler, CMake, Git, OpenGL/X11/Wayland/ALSA/PulseAudio dev libs, `lhasa`, and `python3-tk`):**
  ```bash
  ./scripts/setup.sh --install-deps-only
  ```

---

## Quick Start

### Option 1 — Download Pre-Built Native C++20 Launcher (GitHub Releases — No Python Required)
1. Download the archive for your OS from [**GitHub Releases (`v0.1`)**](https://github.com/ejber-ozkan/WingsofGlory/releases/latest) (`Windows x64`, `macOS Apple Silicon`, or `Linux x64`).
2. Extract it and run **`WingsofGlory_Launcher.exe`** (Windows), **`Launch_WingsOfFury.command`** / **`./WingsofGlory_Launcher`** (macOS), or **`./WingsofGlory_Launcher`** (Linux) — compiled natively in C++20 with SDL3 + OpenGL 3.3 + Dear ImGui (zero Python, zero PyInstaller).
3. Drop or choose your legally obtained Amiga copy of *Wings of Fury* and click **Build & Play Wings of Fury** (the pre-built clean-room extractor & MC68000 lifter are already included in `tools_bin/`, and the **Install Missing Dependencies** button installs CMake/Git/compiler if needed).

### Option 2 — Cross-Platform GUI Launcher (From Source Checkout)
- **Windows:** Double-click `Launch_WingsOfFury.bat` (or drag your `.adf` / `Disk.1` / `.zip` / `.lha` directly onto `Launch_WingsOfFury.bat`)
- **macOS:** Double-click `Launch_WingsOfFury.command` (or run `python3 wof_launcher.py`)
- **Linux:** Run `./Launch_WingsOfFury.sh` (or `python3 wof_launcher.py`)

Click **Choose Amiga Disk / Archive**, select your legally obtained copy of *Wings of Fury*, then click **Build & Play Wings of Fury**.

Once built, `wings_recomp.exe` (Windows) or `./wings_recomp` (macOS/Linux) is placed right in the main folder so you can launch the game directly, and the GUI launcher automatically recognizes your build and opens in **Ready to Play** mode on future restarts.

### Option 3 — CLI Setup Scripts
- **Windows (PowerShell):**
  ```powershell
  pwsh -File scripts\setup.ps1 "C:\path\to\WingsOfFury_v1.0.zip"
  ```
- **macOS / Linux:**
  ```bash
  ./scripts/setup.sh /path/to/WingsOfFury_v1.0.zip
  ```

### Option 4 — Manual Clean-Room Tools Build (No Assets Required)
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --target wof_extract m68k_recomp

# Verify, inspect, extract, and export editable PNGs/WAVs
./build/wof_extract --verify    path/to/Disk.1
./build/wof_extract --inspect   path/to/Disk.1
./build/wof_extract --extract   path/to/Disk.1 extracted
./build/wof_extract --dump-pngs extracted/Wings_of_Fury overrides_dump
```

---

## Controls Quick Reference

| Action | Keyboard | Gamepad (Xbox / PS4 / PS5) |
| :--- | :--- | :--- |
| Fly / Climb / Dive / Turn | Arrow Keys or `W A S D` | Left Stick or D-Pad |
| Machine Gun / Menu Select | `Space`, `Z`, `Ctrl`, or `Enter` | `A` / `Cross` or Right Trigger |
| Ordnance (Modern Assisted) | `X` or `Left Shift` | `B` / `Circle`, `X` / `Square`, or Left Trigger |
| Carrier Auto-Takeoff | `T` *(or automatic on deck)* | `Y` / `Triangle` |
| Carrier Auto-Landing | `L` *(anytime in flight)* | `RB` / `R1` |
| Pause Game | `P` | `Start` / `Options` |
| Recomp Menu | `F1` or `Tab` | `Back` / `Share` / `Guide` |
| Toggle 4:3 ↔ 16:9 | `F2` | Recomp Menu |
| Toggle Smooth Motion (50/60/120 FPS) | `F3` | Recomp Menu |
| Toggle Fullscreen | `F11` | Recomp Menu |

---

## Supported Original Releases

See [CHECKSUMS.md](CHECKSUMS.md) for the verified SHA-256, MD5, and CRC32 hashes of supported Broderbund ADF and WHDLoad releases.

## License

This project's source code and shaders are licensed under the **GNU General Public License v3.0 (GPL-3.0-or-later)** — see [LICENSE](LICENSE).
