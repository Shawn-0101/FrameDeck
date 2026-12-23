# Makes the portable Windows package: <data>\release\FrameDeck-<version>-win64.zip
# (release build with FD_PORTABLE=ON, Qt and MinGW runtime via windeployqt, FFmpeg DLLs + ffmpeg.exe, licences).
# Usage:  scripts\package.ps1 [-Version 0.3.0]   (default: the version in CMakeLists.txt)
param([string]$Version = "")
if (-not $Version) { $Version = [regex]::Match((Get-Content "$PSScriptRoot\..\CMakeLists.txt" -Raw), 'VERSION (\d+\.\d+\.\d+) LANG').Groups[1].Value }
. "$PSScriptRoot\build.ps1" -Env
$ErrorActionPreference = "Stop"
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent   # <data>
$b = "$root\build-release"
$ff = "$root\deps\ffmpeg-8.1"
$name = "FrameDeck-$Version-win64"
$out = "$root\release\$name"

cmake -S "$root\FrameDeck" -B $b -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++ `
    "-DCMAKE_PREFIX_PATH=$root\tools\Qt\6.12.1\mingw_64" -DFD_PORTABLE=ON | Out-Null
cmake --build $b --target FrameDeck
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if (Test-Path $out) { Remove-Item $out -Recurse -Force }
New-Item -ItemType Directory -Force "$out\licenses" | Out-Null
Copy-Item "$b\FrameDeck.exe" $out
windeployqt --release --no-translations --compiler-runtime "$out\FrameDeck.exe" | Out-Null
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed" }
Copy-Item "$ff\bin\*.dll", "$ff\bin\ffmpeg.exe" $out
Copy-Item "$ff\LICENSE.txt" "$out\licenses\FFmpeg-LICENSE.txt"
Copy-Item "$root\tools\Qt\Licenses\LICENSE" "$out\licenses\Qt-LICENSE.txt"
Copy-Item "$root\FrameDeck\LICENSE" "$out\licenses\FrameDeck-LICENSE.txt"
Copy-Item "$root\FrameDeck\scripts\package-readme.txt" "$out\README.txt"

$zip = "$root\release\$name.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path $out -DestinationPath $zip
"{0}  {1:N0} MB" -f $zip, ((Get-Item $zip).Length / 1MB)
