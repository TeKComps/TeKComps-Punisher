# Build "TeKComps Punisher.exe" (the launcher: first-start setup, then play) with zig (the same one engine 2 uses).
#   powershell -ExecutionPolicy Bypass -File tools\launcher\build-launcher.ps1 [-Out <folder>]
param([string]$Out = (Join-Path $PSScriptRoot 'out'))
$ErrorActionPreference = 'Stop'
$zig = if ($env:TEK_ZIG) { $env:TEK_ZIG } else { Join-Path $env:LOCALAPPDATA 'Programs\Python\Python315\Lib\site-packages\ziglang\zig.exe' }
New-Item -ItemType Directory -Force $Out | Out-Null
Push-Location $PSScriptRoot
try {
    & $zig rc -fo (Join-Path $Out 'launcher.res') launcher.rc
    if ($LASTEXITCODE) { throw "zig rc failed ($LASTEXITCODE)" }
    & $zig c++ -target x86_64-windows-gnu -mcpu=x86_64_v2 -O2 -std=c++20 -Wall launcher.cpp (Join-Path $Out 'launcher.res') `
        -o (Join-Path $Out 'TeKComps Punisher.exe') '-Wl,--subsystem,windows' -lcomctl32 -lcomdlg32 -lshell32 -luser32 -lgdi32 -ladvapi32
    if ($LASTEXITCODE) { throw "zig c++ failed ($LASTEXITCODE)" }
} finally { Pop-Location }
Remove-Item (Join-Path $Out 'TeKComps Punisher.pdb') -ErrorAction SilentlyContinue
$h = (Get-FileHash (Join-Path $Out 'TeKComps Punisher.exe') -Algorithm SHA256).Hash
"built: $(Join-Path $Out 'TeKComps Punisher.exe') (SHA-256 $h)"
