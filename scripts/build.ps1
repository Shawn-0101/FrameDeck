# Builds FrameDeck and its tests (Windows, Qt 6 MinGW kit + FFmpeg shared dev build).
#
# Layout it expects (override with the parameters):
#   <data>\FrameDeck\         this repository
#   <data>\tools\Qt\          Qt 6.x with the MinGW kit (Qt online installer)
#   <data>\deps\ffmpeg-8.1\   FFmpeg 8.x "shared" dev build (include, lib, bin with ffmpeg.exe)
#
# Usage:  scripts\build.ps1 [-Target <name>] [-BuildDir <folder name under <data>>] [-QtDir <path>] [-QtVersion 6.12.1]
#         . scripts\build.ps1 -Env      (only sets PATH/TMP in this shell, to run the built exes)
param([string]$Target = "", [string]$BuildDir = "build", [string]$QtDir = "", [string]$QtVersion = "6.12.1", [switch]$Env)
# Builds run at low priority (cmake, ninja, g++ and tests inherit it) with 2 compile jobs,
# so the computer stays usable while it builds.
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
$env:CMAKE_BUILD_PARALLEL_LEVEL = "2"
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent   # <data>
$qt = if ($QtDir) { $QtDir } else { "$root\tools\Qt" }
$kit = "$qt\$QtVersion\mingw_64"
$env:PATH = "$qt\Tools\mingw1510_64\bin;$qt\Tools\Ninja;$qt\Tools\CMake_64\bin;$kit\bin;$root\deps\ffmpeg-8.1\bin;$env:PATH"
$env:TMP = "$root\tmp"; $env:TEMP = "$root\tmp"
New-Item -ItemType Directory -Force $env:TMP | Out-Null
if ($Env) { return }
$ErrorActionPreference = "Stop"   # build mode only; -Env is dot-sourced and must not change the caller's shell

$b = "$root\$BuildDir"
cmake -S "$root\FrameDeck" -B $b -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++ "-DCMAKE_PREFIX_PATH=$kit" | Out-Null
if ($Target) { cmake --build $b --target $Target } else { cmake --build $b }
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
if (Test-Path "$b\FrameDeck.exe") {
    windeployqt --release --no-translations --compiler-runtime "$b\FrameDeck.exe" | Out-Null
    # tests run headless (QT_QPA_PLATFORM=offscreen); windeployqt only copies the "windows" plugin
    Copy-Item "$kit\plugins\platforms\qoffscreen.dll" "$b\platforms\" -Force
}
