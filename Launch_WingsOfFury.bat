@echo off
REM SPDX-License-Identifier: GPL-3.0-or-later
REM Wings of Fury Static Recomp v0.1 — Windows Click-to-Launch / Drag-and-Drop Wrapper
setlocal
cd /d "%~dp0"

if exist "%~dp0WingsofGlory_Launcher.exe" (
    start "" "%~dp0WingsofGlory_Launcher.exe" %*
    exit /b 0
)

where python >nul 2>nul
if %errorlevel% neq 0 (
    where py >nul 2>nul
    if %errorlevel% neq 0 (
        echo Python 3 is required to open the graphical launcher UI.
        echo Download Python 3: https://www.python.org/downloads/
        echo Or install via winget: winget install -e --id Python.Python.3.12
        echo.
        echo Alternatively, run the PowerShell setup script directly:
        echo   pwsh -File scripts\setup.ps1
        pause
        exit /b 1
    )
    py -3 "%~dp0wof_launcher.py" %*
    exit /b %errorlevel%
)

python "%~dp0wof_launcher.py" %*
