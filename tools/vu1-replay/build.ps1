# Builds vu1replay.exe (the TEK_CATCH VU1 replay tool) into PS2Recomp\out\vu1-replay with the same zig clang as the game,
# linking the same prebuilt PCSX2 VU1 (third_party\kzvu\libkzvu.a).
#   .\build.ps1        then   ..\..\PS2Recomp\out\vu1-replay\vu1replay.exe tek-catch-0.bin --both --verts
$ErrorActionPreference = 'Continue'
$root = Resolve-Path (Join-Path $PSScriptRoot '..\..')
$kz = Join-Path $root 'PS2Recomp\ps2xRuntime\third_party\kzvu'
$out = Join-Path $root 'PS2Recomp\out\vu1-replay'
New-Item -ItemType Directory -Force $out | Out-Null
$cxx = Join-Path $root 'tools\win-build\zig-cxx.cmd'
& $cxx -std=c++20 -O2 -g0 (Join-Path $PSScriptRoot 'vu1replay.cpp') `
    (Join-Path $kz 'libkzvu.a') (Join-Path $kz 'libpathcch_tek.a') -lole32 -lwinmm -ldbghelp `
    -o (Join-Path $out 'vu1replay.exe')
if ($LASTEXITCODE -ne 0) { throw "vu1replay build failed ($LASTEXITCODE)" }
"built $(Join-Path $out 'vu1replay.exe')"
# vif1replay: the recorded VIF1 streams of a TEK_TRACE run through a plain VIF1 + the same VU1, checked against the game
& $cxx -std=c++20 -O2 -g0 (Join-Path $PSScriptRoot 'vif1replay.cpp') `
    (Join-Path $kz 'libkzvu.a') (Join-Path $kz 'libpathcch_tek.a') -lole32 -lwinmm -ldbghelp `
    -o (Join-Path $out 'vif1replay.exe')
if ($LASTEXITCODE -ne 0) { throw "vif1replay build failed ($LASTEXITCODE)" }
"built $(Join-Path $out 'vif1replay.exe')"
