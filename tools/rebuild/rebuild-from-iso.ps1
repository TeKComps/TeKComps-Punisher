# TeKComps: rebuild The Punisher engine 2 from only the player's own disc image and this source (installer plan, step 0).
#
#   .\rebuild-from-iso.ps1 -Iso <Punisher USA .iso, or a folder with the disc's files> -Work <new empty folder>
#
# What it does (every step and its time go to <Work>\rebuild-log.txt):
#  1. checks the tools: git, Python 3, CMake, Ninja, zig (TEK_ZIG, or the pip "ziglang" package);
#  2. clones this source (its last commit, nothing uncommitted) to <Work>\src;
#  3. copies the game's files out of the disc image to <Work>\disc and checks SLUS_208.64 (serial and SHA-256);
#  4. builds the recompiler (ps2_recomp.exe) from <Work>\src, offline (the libraries are in deps\);
#  5. recompiles the game's code: tools\rebuild\punisher\config.toml (the Dec 4 config the game code was made with)
#     -> <Work>\recomp\gen; and once more with the three functions the function list missed
#     (tools\make_missing_functions.py) -> overrides\punisher_missing_functions.cpp;
#  6. puts the code into the runner (sync_runner.py: fixreg, overrides, hooks.txt) and writes the MMI fix file;
#  7. builds the game exe (tools\win-build\build-windows.ps1: Release, zig clang, the same settings as engine 2);
#  8. makes the game folder <Work>\game: the exe, the source's own files (brand, splash, benchmark, licenses) and the
#     prebuilt engine files (PCSX2 GS bridge, FSR, FFmpeg) from -EngineFiles, each checked against engine-files.sha256.
# Game files and game code stay inside <Work> on this PC. Nothing is downloaded (the recompiler's libraries are in
# deps\). Optional parts made from the disc (achievement pictures, HD HUD) are the installer's job, not this script's.
param(
    [Parameter(Mandatory)] [string]$Iso,
    [Parameter(Mandatory)] [string]$Work,
    [string]$Source = '',            # default: the engine2-src this script is in
    [Parameter(Mandatory)] [string]$EngineFiles,   # a folder with the prebuilt engine files (e.g. an unzipped release's engine\)
    [string]$ExeName = 'TeKComps Punisher - engine 2 (rebuilt).exe',
    [string]$Python = 'python',
    [int]$Jobs = 0
)
$ErrorActionPreference = 'Stop'
if (-not $Source) { $Source = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path }   # ($PSScriptRoot is empty in a param default in PS 5.1)
$ElfSha256 = 'E93A86C163BFE2E6B04D25A796695CF636E2A5879B9AA263B684E7272CEBF905'   # SLUS_208.64, The Punisher (USA)

if (Test-Path -LiteralPath $Work) {
    if (@(Get-ChildItem -LiteralPath $Work -Force).Count) { throw "The work folder must be new or empty: $Work" }
} else { New-Item -ItemType Directory -Force $Work | Out-Null }
$Work = (Resolve-Path -LiteralPath $Work).Path
$log = Join-Path $Work 'rebuild-log.txt'
$t0 = Get-Date
function Write-Step([string]$msg) {
    $line = '{0}  [{1,5:N0} s]  {2}' -f (Get-Date -Format 'HH:mm:ss'), ((Get-Date) - $t0).TotalSeconds, $msg
    Add-Content -LiteralPath $log -Value $line -Encoding UTF8
    Write-Host $line
}
function Invoke-Logged([string]$what, [scriptblock]$cmd) {
    $stepStart = Get-Date
    $ErrorActionPreference = 'Continue'   # Windows PowerShell 5.1: a tool's warnings on stderr must not stop us
    $global:LASTEXITCODE = 0
    $out = & $cmd 2>&1 | ForEach-Object { "$_" }
    $code = $LASTEXITCODE
    $out | Add-Content -LiteralPath $log -Encoding UTF8
    Write-Step ('{0}: exit {1}, {2:N0} s' -f $what, $code, ((Get-Date) - $stepStart).TotalSeconds)
    if ($code -ne 0) { throw "$what failed (exit $code); see $log" }
}

# 1. tools ------------------------------------------------------------------------------------------------------------
Write-Step "rebuild from $Iso"
foreach ($t in 'git', $Python, 'cmake', 'ninja') {
    if (-not (Get-Command $t -ErrorAction SilentlyContinue)) { throw "$t was not found (needed for the rebuild)" }
}
if (-not $env:TEK_ZIG) {
    $zig = & $Python -c "import ziglang, os; print(os.path.join(os.path.dirname(ziglang.__file__), 'zig.exe'))" 2>$null
    if ($LASTEXITCODE -eq 0 -and $zig -and (Test-Path -LiteralPath $zig)) { $env:TEK_ZIG = $zig }
}
if (-not $env:TEK_ZIG -or -not (Test-Path -LiteralPath $env:TEK_ZIG)) { throw 'zig was not found: pip install ziglang==0.17.1, or set TEK_ZIG' }
Write-Step ("tools: {0}; {1}; {2}; zig {3}" -f (& $Python --version 2>&1), (& cmake --version | Select-Object -First 1),
    "ninja $(& ninja --version)", (& $env:TEK_ZIG version))

# 2. a clean copy of the source -----------------------------------------------------------------------------------------
$src = Join-Path $Work 'src'
Invoke-Logged 'clone the source' { git clone --quiet --no-hardlinks $Source $src }
Write-Step ("source: commit {0}" -f (git -C $src rev-parse --short HEAD))

# 3. the game's files -----------------------------------------------------------------------------------------------------
$disc = Join-Path $Work 'disc'
if (Test-Path -LiteralPath $Iso -PathType Container) {
    Invoke-Logged 'copy the disc folder' { robocopy $Iso $disc /E /NFL /NDL /NJH /NJS /NP /XD mc0 mc1; if ($LASTEXITCODE -lt 8) { $global:LASTEXITCODE = 0 } }
} else {
    Invoke-Logged 'copy the game files out of the disc image' { & $Python -I "$src\tools\rebuild\extract_iso.py" $Iso $disc }
}
$elf = Join-Path $disc 'SLUS_208.64'
if (-not (Test-Path -LiteralPath $elf)) { throw "SLUS_208.64 is not on this disc: this is not The Punisher (USA)" }
$cnf = Get-Content -LiteralPath (Join-Path $disc 'SYSTEM.CNF') -Raw
if ($cnf -notmatch 'SLUS_208\.64') { throw "SYSTEM.CNF does not start SLUS_208.64: $cnf" }
$h = (Get-FileHash -LiteralPath $elf -Algorithm SHA256).Hash
if ($h -ne $ElfSha256) { throw "SLUS_208.64 is not the known version (SHA-256 $h)" }
Write-Step "disc: The Punisher (USA), SLUS_208.64 SHA-256 OK"

# 4. the recompiler -----------------------------------------------------------------------------------------------------
$s = $src -replace '\\', '/'
$rb = Join-Path $Work 'build-recomp'
Invoke-Logged 'configure the recompiler' {
    cmake -S "$s/PS2Recomp" -B $rb -G Ninja "-DCMAKE_TOOLCHAIN_FILE=$s/tools/win-build/win-zig-native.cmake" `
        -DCMAKE_BUILD_TYPE=Release -DPS2X_BUILD_RECOMP=ON -DPS2X_BUILD_RUNTIME=OFF -DPS2X_BUILD_ANALYZER=OFF `
        -DPS2X_BUILD_TEST=OFF -DPS2X_BUILD_STUDIO=OFF -DFETCHCONTENT_FULLY_DISCONNECTED=ON `
        "-DFETCHCONTENT_SOURCE_DIR_ELFIO=$s/deps/elfio" "-DFETCHCONTENT_SOURCE_DIR_FMT=$s/deps/fmt" `
        "-DFETCHCONTENT_SOURCE_DIR_TOML11=$s/deps/toml11" "-DFETCHCONTENT_SOURCE_DIR_LIBDWARF=$s/deps/libdwarf" `
        "-DFETCHCONTENT_SOURCE_DIR_RABBITIZER=$s/deps/rabbitizer"
}
Invoke-Logged 'build the recompiler' { ninja -C $rb ps2_recomp }
$recompExe = Join-Path $rb 'ps2xRecomp\ps2_recomp.exe'

# 5. recompile ----------------------------------------------------------------------------------------------------------
$rc = Join-Path $Work 'recomp'
New-Item -ItemType Directory -Force $rc | Out-Null
Copy-Item "$src\tools\rebuild\punisher\config.toml", "$src\tools\rebuild\punisher\functions_map_tek.csv", $elf $rc
Invoke-Logged 'recompile the game code' { Push-Location $rc; try { & $recompExe config.toml } finally { Pop-Location } }
Write-Step ("generated files: {0}" -f @(Get-ChildItem (Join-Path $rc 'gen')).Count)
# the three functions the function list missed: same config, the list with their rows, its own output
Invoke-Logged 'function list + missing functions' { & $Python -I "$src\tools\make_missing_functions.py" --add-rows "$rc\functions_map_tek.csv" "$rc\functions_map_missing.csv" }
(Get-Content "$rc\config.toml" -Raw).Replace('ghidra_output = "functions_map_tek.csv"', 'ghidra_output = "functions_map_missing.csv"').
    Replace('output = "./gen/"', 'output = "./gen-missing/"') | Set-Content "$rc\config-missing.toml" -NoNewline -Encoding ascii
Invoke-Logged 'recompile with the missing functions' { Push-Location $rc; try { & $recompExe config-missing.toml } finally { Pop-Location } }
Invoke-Logged 'write punisher_missing_functions.cpp' { & $Python -I "$src\tools\make_missing_functions.py" "$rc\gen-missing" "$src\overrides\punisher_missing_functions.cpp" }

# 6. into the runner ----------------------------------------------------------------------------------------------------
$rt = Join-Path $src 'PS2Recomp\ps2xRuntime'
Invoke-Logged 'put the code into the runner' { & $Python -I "$src\tools\rebuild\sync_runner.py" "$rc\gen" $rt "$src\overrides" "$src\hooks.txt" }
Invoke-Logged 'write punisher_mmi_fixes.cpp' { & $Python -I "$src\tools\make_mmi_fix_overrides.py" "$rt\src\runner" "$src\overrides\punisher_mmi_fixes.cpp" }
Copy-Item "$src\overrides\punisher_mmi_fixes.cpp" "$rt\src\runner\"

# 7. build ----------------------------------------------------------------------------------------------------------------
$buildArgs = @{}
if ($Jobs -gt 0) { $buildArgs.Jobs = $Jobs }
Invoke-Logged 'build the game (engine 2, Release)' { & "$src\tools\win-build\build-windows.ps1" @buildArgs; if ($?) { $global:LASTEXITCODE = 0 } }
$built = Join-Path $src 'PS2Recomp\out\win-native\ps2xRuntime\ps2EntryRunner.exe'
if (-not (Test-Path -LiteralPath $built)) { throw "the build made no exe: $built" }

# 8. the game folder ------------------------------------------------------------------------------------------------------
$game = Join-Path $Work 'game'
New-Item -ItemType Directory -Force $game, "$game\tekcomps\brand", "$game\licenses" | Out-Null
Copy-Item -LiteralPath $built (Join-Path $game $ExeName)
Copy-Item "$src\assets\splash.png" "$game\tekcomps\"
Copy-Item "$src\assets\brand\intro.wav", "$src\assets\brand\intro-public.wav", "$src\assets\brand\tek-logo-1024.png",
    "$src\assets\brand\tek-mark-512.png", "$src\assets\brand\tek-tile-256.png" "$game\tekcomps\brand\"
# TeK's own recorded intro sound: only in his source (v1.0.6: the public source leaves it out, .gitattributes); with it
# the splash plays his sound and his look, without it the public sound and look (ps2_splash.cpp)
if (Test-Path "$src\assets\brand\intro-tek.wav") { Copy-Item "$src\assets\brand\intro-tek.wav" "$game\tekcomps\brand\" }
Copy-Item "$src\tools\benchmark\benchmark.ps1" "$game\tekcomps\"
if (Test-Path "$src\tools\benchmark\BENCHMARK.bat") { Copy-Item "$src\tools\benchmark\BENCHMARK.bat" $game }
Copy-Item "$src\licenses\*" "$game\licenses\" -Recurse
Copy-Item "$src\NOTICES.md" "$game\LICENSES AND CREDITS.md"
$bad = 0; $n = 0
foreach ($line in Get-Content "$src\tools\rebuild\engine-files.sha256") {
    if ($line -match '^\s*#' -or -not $line.Trim()) { continue }
    $hash, $rel = $line -split ' ', 2
    $from = Join-Path $EngineFiles $rel
    $to = Join-Path $game $rel
    if (-not (Test-Path -LiteralPath $from)) { Write-Step "MISSING engine file: $rel"; $bad++; continue }
    if ((Get-FileHash -LiteralPath $from -Algorithm SHA256).Hash -ne $hash.ToUpper()) { Write-Step "WRONG engine file (SHA-256): $rel"; $bad++; continue }
    New-Item -ItemType Directory -Force (Split-Path $to -Parent) | Out-Null
    Copy-Item -LiteralPath $from $to
    $n++
}
if ($bad) { throw "$bad engine file(s) missing or changed (see $log)" }
Write-Step "engine files: $n copied, all SHA-256 OK"
$exeHash = (Get-FileHash -LiteralPath (Join-Path $game $ExeName) -Algorithm SHA256).Hash
Write-Step ("done: {0} ({1:N1} MB, SHA-256 {2}). The game reads {3}" -f (Join-Path $game $ExeName),
    ((Get-Item -LiteralPath (Join-Path $game $ExeName)).Length / 1MB), $exeHash, $elf)
