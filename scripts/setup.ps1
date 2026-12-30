#!/usr/bin/env pwsh
# SPDX-License-Identifier: GPL-3.0-or-later
# Wings of Fury Static Recomp v0.1 — Windows Setup & Dependency Installer (BYOF)
#
# Usage:
#   pwsh -File scripts/setup.ps1                       # Interactive setup
#   pwsh -File scripts/setup.ps1 path\to\Disk.1        # Verify, extract, lift & build
#   pwsh -File scripts/setup.ps1 -InstallDepsOnly      # Check & optionally install build deps via winget

param(
    [string]$AssetPath = "",
    [switch]$InstallDepsOnly,
    [switch]$AutoInstallDeps
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
Set-Location $RepoRoot

Write-Host "=== Wings of Fury Static Recompilation v0.1 — Windows Setup ===" -ForegroundColor Cyan
Write-Host "GNU GPL v3.0 — Bring Your Own Files (no copyrighted assets included)`n" -ForegroundColor DarkGray

function Test-VsCompiler {
    if (Get-Command cl -ErrorAction SilentlyContinue) { return $true }
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $inst = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if (-not [string]::IsNullOrWhiteSpace($inst)) { return $true }
    }
    return $false
}

function Find-7Zip {
    $cmd = Get-Command 7z -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    foreach ($p in @("C:\Program Files\7-Zip\7z.exe", "C:\Program Files (x86)\7-Zip\7z.exe")) {
        if (Test-Path $p) { return $p }
    }
    return $null
}

function Ensure-Dependencies {
    $missing = @()
    if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
        $missing += [pscustomobject]@{ Name="CMake 3.20+"; WingetId="Kitware.CMake"; Url="https://cmake.org/download/"; Required=$true }
    }
    if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
        $missing += [pscustomobject]@{ Name="Git"; WingetId="Git.Git"; Url="https://git-scm.com/downloads"; Required=$true }
    }
    if (-not (Test-VsCompiler)) {
        $missing += [pscustomobject]@{ Name="Visual Studio 2022 C++ Build Tools"; WingetId="Microsoft.VisualStudio.2022.BuildTools"; Url="https://visualstudio.microsoft.com/visual-cpp-build-tools/"; Required=$true }
    }
    if (-not (Find-7Zip)) {
        $missing += [pscustomobject]@{ Name="7-Zip (optional, for .lha)"; WingetId="7zip.7zip"; Url="https://www.7-zip.org/download.html"; Required=$false }
    }

    if ($missing.Count -eq 0) {
        Write-Host "[OK] All required & optional build dependencies are installed." -ForegroundColor Green
        return
    }

    Write-Host "Missing dependencies detected:" -ForegroundColor Yellow
    foreach ($m in $missing) {
        $tag = if ($m.Required) { "[REQUIRED]" } else { "[OPTIONAL]" }
        Write-Host "  $tag $($m.Name) -> Download: $($m.Url)" -ForegroundColor $(if ($m.Required) { "Red" } else { "Yellow" })
    }

    $hasWinget = [bool](Get-Command winget -ErrorAction SilentlyContinue)
    if ($hasWinget) {
        $doInstall = $AutoInstallDeps -or $InstallDepsOnly
        if (-not $doInstall) {
            $ans = Read-Host "`nInstall missing dependencies automatically via winget? [y/N]"
            $doInstall = ($ans -match "^[Yy]")
        }
        if ($doInstall) {
            foreach ($m in $missing) {
                Write-Host "`nInstalling $($m.Name) ($($m.WingetId))..." -ForegroundColor Cyan
                if ($m.WingetId -eq "Microsoft.VisualStudio.2022.BuildTools") {
                    winget install -e --id $m.WingetId --accept-source-agreements --accept-package-agreements --override "--quiet --wait --norestart --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
                } else {
                    winget install -e --id $m.WingetId --accept-source-agreements --accept-package-agreements
                }
            }
            Write-Host "`nRefresh your terminal (PATH) after installing new tools before building." -ForegroundColor Green
        }
    } else {
        Write-Host "`nwinget not found — install the missing tools using the official download links above." -ForegroundColor Yellow
    }

    if ($InstallDepsOnly) { return }
    $stillMissingReq = $missing | Where-Object { $_.Required }
    if ($stillMissingReq.Count -gt 0 -and -not ($AutoInstallDeps)) {
        if (-not (Get-Command cmake -ErrorAction SilentlyContinue) -or -not (Get-Command git -ErrorAction SilentlyContinue) -or -not (Test-VsCompiler)) {
            Write-Error "Required build tools are still missing. Install them via the links above, open a new terminal, and re-run."
            exit 1
        }
    }
}

Ensure-Dependencies
if ($InstallDepsOnly) { exit 0 }

if ([string]::IsNullOrWhiteSpace($AssetPath)) {
    Write-Host "Tip: For a graphical drag-and-drop UI, run: .\Launch_WingsOfFury.bat" -ForegroundColor DarkCyan
    Write-Host "Please provide the path to your legally obtained Amiga Wings of Fury file"
    Write-Host "(e.g., Disk.1 from WHDLoad, Wings of Fury (1990)(Broderbund).adf, .zip, .lha, or extracted folder)."
    Write-Host "See CHECKSUMS.md for verified releases."
    $AssetPath = Read-Host "Path to original asset"
}

$AssetPath = $AssetPath.Trim('"').Trim("'")
if (-not (Test-Path $AssetPath)) {
    Write-Error "Path not found: $AssetPath"
    exit 1
}

$AdfPath = $null
$FolderPath = $null
$TmpDir = Join-Path $RepoRoot "build\tmp_unpack"

if (Test-Path $AssetPath -PathType Container) {
    $FolderPath = $AssetPath
} elseif ($AssetPath.EndsWith(".zip", [System.StringComparison]::OrdinalIgnoreCase)) {
    if (Test-Path $TmpDir) { Remove-Item -Recurse -Force $TmpDir }
    Expand-Archive -Path $AssetPath -DestinationPath $TmpDir -Force
    $FoundAdf = Get-ChildItem -Recurse -File $TmpDir | Where-Object { $_.Name -match "\.adf$|^Disk\.1$" } | Select-Object -First 1
    if ($FoundAdf) { $AdfPath = $FoundAdf.FullName }
    else {
        $FoundBin = Get-ChildItem -Recurse -File $TmpDir | Where-Object { $_.Name -ieq "wings" } | Select-Object -First 1
        if ($FoundBin) { $FolderPath = $FoundBin.Directory.FullName }
    }
} elseif ($AssetPath.EndsWith(".lha", [System.StringComparison]::OrdinalIgnoreCase)) {
    $sevenZip = Find-7Zip
    if (-not $sevenZip) {
        Write-Error "Extracting .lha requires 7-Zip. Download: https://www.7-zip.org/download.html (or run with -InstallDepsOnly)"
        exit 1
    }
    if (Test-Path $TmpDir) { Remove-Item -Recurse -Force $TmpDir }
    New-Item -ItemType Directory -Force -Path $TmpDir | Out-Null
    & $sevenZip x -y "-o$TmpDir" $AssetPath | Out-Null
    $FoundBin = Get-ChildItem -Recurse -File $TmpDir | Where-Object { $_.Name -ieq "wings" } | Select-Object -First 1
    if ($FoundBin) { $FolderPath = $FoundBin.Directory.FullName }
} else {
    $AdfPath = $AssetPath
}

if (-not $AdfPath -and -not $FolderPath) {
    Write-Error "Could not locate an Amiga .adf, Disk.1, or Wings_of_Fury/wings executable inside $AssetPath"
    exit 1
}

Write-Host "`n[1/4] Building local extractor & MC68000 lifter (wof_extract & m68k_recomp)..." -ForegroundColor Yellow
cmake -B build
cmake --build build --config Release --target wof_extract m68k_recomp

$ExtractExe = if (Test-Path "build\Release\wof_extract.exe") { "build\Release\wof_extract.exe" } else { "build\wof_extract.exe" }
$RecompExe  = if (Test-Path "build\Release\m68k_recomp.exe") { "build\Release\m68k_recomp.exe" } else { "build\m68k_recomp.exe" }
New-Item -ItemType Directory -Force -Path "generated" | Out-Null

if ($AdfPath) {
    Write-Host "`n[2/4] Verifying & extracting Amiga assets..." -ForegroundColor Yellow
    & $ExtractExe --verify $AdfPath
    & $ExtractExe --extract $AdfPath "extracted"

    Write-Host "`n[3/4] Statically lifting MC68000 -> C++20 (wings, songplay, wofsongs)..." -ForegroundColor Yellow
    & $RecompExe --adf $AdfPath --out "generated\wings_recomp.cpp" --module wings
    & $RecompExe --adf $AdfPath --out "generated\songplay_recomp.cpp" --module songplay --code-base 0x00280010 --data-base 0x00290000
    & $RecompExe --adf $AdfPath --out "generated\wofsongs_recomp.cpp" --module wofsongs --code-base 0x002A0010 --data-base 0x002B0000
} else {
    Write-Host "`n[2/4] Copying extracted Wings_of_Fury assets..." -ForegroundColor Yellow
    $Dst = Join-Path $RepoRoot "extracted\Wings_of_Fury"
    if ((Resolve-Path $FolderPath).Path -ne $Dst) {
        if (Test-Path $Dst) { Remove-Item -Recurse -Force $Dst }
        New-Item -ItemType Directory -Force -Path (Split-Path $Dst) | Out-Null
        Copy-Item -Recurse -Force $FolderPath $Dst
    }
    Write-Host "`n[3/4] Statically lifting MC68000 binaries from folder..." -ForegroundColor Yellow
    $WingsBin = (Get-ChildItem -File $Dst | Where-Object { $_.Name -ieq "wings" } | Select-Object -First 1).FullName
    & $RecompExe --hunk $WingsBin --out "generated\wings_recomp.cpp" --module wings
    $SpBin = Get-ChildItem -File $Dst | Where-Object { $_.Name -ieq "songplay" } | Select-Object -First 1
    $WsBin = Get-ChildItem -File $Dst | Where-Object { $_.Name -ieq "wofsongs" } | Select-Object -First 1
    if ($SpBin -and $WsBin) {
        & $RecompExe --hunk $SpBin.FullName --out "generated\songplay_recomp.cpp" --module songplay --code-base 0x00280010 --data-base 0x00290000
        & $RecompExe --hunk $WsBin.FullName --out "generated\wofsongs_recomp.cpp" --module wofsongs --code-base 0x002A0010 --data-base 0x002B0000
    }
}

Write-Host "`n[4/4] Reconfiguring CMake & building native wings_recomp (SDL3 + OpenGL 3.3 + Dear ImGui)..." -ForegroundColor Yellow
cmake -B build
cmake --build build --config Release --target wings_recomp

$BuiltExe = if (Test-Path "build\Release\wings_recomp.exe") { "build\Release\wings_recomp.exe" } elseif (Test-Path "build\wings_recomp.exe") { "build\wings_recomp.exe" } else { $null }
if ($BuiltExe -and -not (Test-Path "wings_recomp.exe")) {
    Copy-Item -Force $BuiltExe "wings_recomp.exe"
}

Write-Host "`nDone! Launch directly via .\wings_recomp.exe (or .\Launch_WingsOfFury.bat)" -ForegroundColor Green
