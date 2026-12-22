# Builds The Punisher engine 2 natively on Windows, with the same settings as the Dec 5 VM build
# (Release -O3, zig 0.17.1 / clang 22.1.8, CMake 4.5.1, Ninja, FFmpeg off, paraLLEl-GS on, no console window).
# Output: PS2Recomp\out\win-native\ps2xRuntime\ps2EntryRunner.exe (never touches the test folder).
#   .\build-windows.ps1              configure (first time) + build
#   .\build-windows.ps1 -Reconfigure configure again, then build
#   .\build-windows.ps1 -Release     the release build (for make_sdk.py): its own folder PS2Recomp\out\win-release,
#                                    no debug info and no build-machine paths in the objects (-g0, -ffile-prefix-map),
#                                    so the SDK's libraries hold neither the builder's user folder nor the source path
param([switch]$Reconfigure, [int]$Jobs = 0, [switch]$Release)
# Not 'Stop': in Windows PowerShell 5.1 that turns CMake's harmless warnings (stderr) into fatal errors.
# Failures are caught by the $LASTEXITCODE checks below instead.
$ErrorActionPreference = 'Continue'
# (Dec 21, 2026, TeK) nothing new on C:: temp files of this and everything it starts go to D:\TeK Temp
if (Test-Path -LiteralPath 'D:\TeK Temp') { $env:TEMP = $env:TMP = 'D:\TeK Temp' }
# zig's own cache too (it defaults to %LOCALAPPDATA%\zig); no space in this path
$zigCache = Join-Path (Split-Path (Split-Path (Resolve-Path "$PSScriptRoot\..\..").Path)) 'zig-cache' # beside the project folder, when it is there
if (-not $env:ZIG_GLOBAL_CACHE_DIR -and (Test-Path -LiteralPath $zigCache)) { $env:ZIG_GLOBAL_CACHE_DIR = $zigCache }

$src  = (Resolve-Path "$PSScriptRoot\..\..").Path            # engine2-src
$s    = $src -replace '\\','/'
$out  = Join-Path $src $(if ($Release) { 'PS2Recomp\out\win-release' } else { 'PS2Recomp\out\win-native' })
if ($Release) {
    # read by tools\win-build\zig-cc.cmd / zig-cxx.cmd (each map quoted: the paths can have spaces)
    $zigExe = if ($env:TEK_ZIG) { $env:TEK_ZIG } else { Join-Path $env:LOCALAPPDATA 'Programs\Python\Python315\Lib\site-packages\ziglang\zig.exe' }
    $maps = [ordered]@{ $src = '.'; (Split-Path $zigExe) = 'zig'; $env:LOCALAPPDATA = 'LOCALAPPDATA'; $zigCache = 'zig-cache'; $env:USERPROFILE = 'USERPROFILE' }
    $flags = @('-g0')
    foreach ($k in $maps.Keys) {
        foreach ($form in @($k, ($k -replace '\\', '/'))) { $flags += '"-ffile-prefix-map=' + $form + '=' + $maps[$k] + '"' }
    }
    $env:TEK_EXTRA_FLAGS = $flags -join ' '
    "release flags: -g0 + $($flags.Count - 1) path maps"
}
$tc   = "$s/tools/win-build/win-zig-native.cmake"

if ($Reconfigure -or -not (Test-Path (Join-Path $out 'build.ninja'))) {
    & cmake -S "$s/PS2Recomp" -B $out -G Ninja `
        "-DCMAKE_TOOLCHAIN_FILE=$tc" `
        -DCMAKE_BUILD_TYPE=Release `
        -DPS2X_BUILD_RUNTIME=ON -DPS2X_BUILD_RECOMP=OFF -DPS2X_BUILD_ANALYZER=OFF `
        -DPS2X_BUILD_TEST=OFF -DPS2X_BUILD_STUDIO=OFF `
        -DPS2X_ENABLE_AGRESSIVE_LOGS=OFF -DPS2X_ENABLE_IOP_RPC_TRACE=OFF `
        -DPS2X_SHOW_WINDOWS_CONSOLE=OFF -DPS2X_ENABLE_RUNNER_UNITY_BUILD=ON `
        -DPS2X_ENABLE_RUNNER_PCH=ON -DPS2X_ENABLE_DEBUG_UI=ON -DPS2X_ENABLE_FFMPEG=OFF `
        -DPS2X_ENABLE_LTO=OFF -DPS2X_ENABLE_SCCACHE=OFF `
        "-DPS2X_DEFAULT_BOOT_ELF=../disc/SLUS_208.64" `
        "-DPS2X_WINDOW_ICON=$s/assets/tekcomps.ico" "-DPS2X_PRODUCT_NAME=TeKComps: The Punisher" `
        "-DPS2X_PARALLEL_GS_DIR=$s/third_party/parallel-gs" `
        -DFETCHCONTENT_FULLY_DISCONNECTED=ON `
        "-DFETCHCONTENT_SOURCE_DIR_RAYLIB=$s/deps/raylib" `
        "-DFETCHCONTENT_SOURCE_DIR_IMGUI=$s/deps/imgui" `
        "-DFETCHCONTENT_SOURCE_DIR_RLIMGUI=$s/deps/rlimgui" `
        "-DFETCHCONTENT_SOURCE_DIR_ELFIO=$s/deps/elfio" `
        "-DFETCHCONTENT_SOURCE_DIR_FMT=$s/deps/fmt" `
        "-DFETCHCONTENT_SOURCE_DIR_TOML11=$s/deps/toml11"
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed ($LASTEXITCODE)" }
}

$ninjaArgs = @('-C', $out, 'ps2EntryRunner')
if ($Jobs -gt 0) { $ninjaArgs = @('-j', $Jobs) + $ninjaArgs }
& ninja @ninjaArgs
if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)" }
Get-Item (Join-Path $out 'ps2xRuntime\ps2EntryRunner.exe') | Select-Object FullName, Length, LastWriteTime
