# Builds the recompiler (ps2_recomp.exe) that the release ships in tools\recomp (the player's PC turns the game's own
# program into C++ with it). Same compiler and flags as the engine's release build: no debug info, no build-machine
# paths in the exe (tools\win-build\build-windows.ps1 -Release explains).
#   .\build-recomp.ps1 -Out <new build folder>      (then: <Out>\ps2xRecomp\ps2_recomp.exe)
param([Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Continue'
$src = (Resolve-Path "$PSScriptRoot\..\..").Path
$s = $src -replace '\\', '/'
$zigExe = if ($env:TEK_ZIG) { $env:TEK_ZIG } else { Join-Path $env:LOCALAPPDATA 'Programs\Python\Python315\Lib\site-packages\ziglang\zig.exe' }
$maps = [ordered]@{ $src = '.'; (Split-Path $zigExe) = 'zig'; $env:LOCALAPPDATA = 'LOCALAPPDATA'; $env:USERPROFILE = 'USERPROFILE' }
$flags = @('-g0')
foreach ($k in $maps.Keys) {
    foreach ($form in @($k, ($k -replace '\\', '/'))) { $flags += '"-ffile-prefix-map=' + $form + '=' + $maps[$k] + '"' }
}
$env:TEK_EXTRA_FLAGS = $flags -join ' '
& cmake -S "$s/PS2Recomp" -B $Out -G Ninja "-DCMAKE_TOOLCHAIN_FILE=$s/tools/win-build/win-zig-native.cmake" `
    -DCMAKE_BUILD_TYPE=Release -DPS2X_BUILD_RECOMP=ON -DPS2X_BUILD_RUNTIME=OFF -DPS2X_BUILD_ANALYZER=OFF `
    -DPS2X_BUILD_TEST=OFF -DPS2X_BUILD_STUDIO=OFF -DFETCHCONTENT_FULLY_DISCONNECTED=ON `
    "-DFETCHCONTENT_SOURCE_DIR_ELFIO=$s/deps/elfio" "-DFETCHCONTENT_SOURCE_DIR_FMT=$s/deps/fmt" `
    "-DFETCHCONTENT_SOURCE_DIR_TOML11=$s/deps/toml11" "-DFETCHCONTENT_SOURCE_DIR_LIBDWARF=$s/deps/libdwarf" `
    "-DFETCHCONTENT_SOURCE_DIR_RABBITIZER=$s/deps/rabbitizer"
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed ($LASTEXITCODE)" }
& ninja -C $Out ps2_recomp
if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)" }
Get-Item (Join-Path $Out 'ps2xRecomp\ps2_recomp.exe') | Select-Object FullName, Length, LastWriteTime
