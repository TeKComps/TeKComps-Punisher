# TeKComps: The Punisher benchmark (Dec 7, 2026). Started by BENCHMARK.bat in the game folder.
# It plays the start of the game by itself (no keys needed): skips the menus, starts the Crackhouse and stands in the
# first alley for about 45 s, then closes the game and writes benchmark-results.txt beside it.
# Safe for your saves: it uses its own copy of the game's start files (benchmark\disc, with its own empty memory
# cards; the big DATA folder is a link to yours, never changed) and its own settings file (benchmark\settings.toml,
# the game's defaults). Your settings.toml and your memory cards are never opened for writing.
#   -Scale 2|3|4   PCSX2's resolution (3 = default, 1920x1344)       -LowEnd   only 4 CPU threads (a 2-core PC)
#   -Exe <name>    which game exe in this folder                       -Disc <folder>  where SLUS_208.64 is
#   -Capture <folder>  for the installer's HD HUD step: the same run, but the game's own pictures are written to
#                  <folder>	extures (PCSX2 texture dump, no HD pack loaded) and one memory snapshot at -SnapshotAt
#                  seconds to <folder> (for the font positions); no benchmark-results.txt, <folder>\capture.txt instead
param([int]$Scale = 3, [switch]$LowEnd, [string]$Exe = '', [string]$Disc = '', [int]$Seconds = 175,
      [string]$Pad = '', [string]$ShotDir = '',   # -Pad / -ShotDir: for testing the script itself
      [string]$Capture = '', [double]$SnapshotAt = 100,
      [int]$Monitor = 0)   # (Dec 7) 0 = the main monitor (the settings' default); 2 = the second, ...
$ErrorActionPreference = 'Stop'
$game = Split-Path $PSScriptRoot -Parent           # this script lives in <game folder>\tekcomps
if (-not $Exe) {
    $Exe = Get-ChildItem $game -Filter 'TeKComps Punisher - engine 2*.exe' | Sort-Object LastWriteTime -Descending |
        Select-Object -First 1 -ExpandProperty Name
}
$exePath = Join-Path $game $Exe
if (-not (Test-Path -LiteralPath $exePath)) { throw "The game exe was not found: $exePath" }
if (-not $Disc) { $Disc = Join-Path (Split-Path $game -Parent) 'disc' }
if (-not (Test-Path -LiteralPath (Join-Path $Disc 'SLUS_208.64'))) { throw "SLUS_208.64 was not found in $Disc (use -Disc <folder>)" }

$bench = Join-Path $game 'benchmark'
$bdisc = Join-Path $bench 'disc'
New-Item -ItemType Directory -Force $bdisc | Out-Null
# the game's start files (small): copied; DATA (big): a folder link (junction) to the real one, made once
Get-ChildItem -LiteralPath $Disc -File | ForEach-Object { Copy-Item -LiteralPath $_.FullName (Join-Path $bdisc $_.Name) -Force }
if (-not (Test-Path -LiteralPath (Join-Path $bdisc 'DATA'))) {
    cmd /c mklink /J "$bdisc\DATA" "$Disc\DATA" | Out-Null
}
# fresh empty memory cards every run (the benchmark's own, inside benchmark\disc)
foreach ($m in 'mc0', 'mc1') {
    $card = Join-Path $bdisc $m
    if (Test-Path -LiteralPath $card) { Remove-Item -LiteralPath $card -Recurse -Force }
    New-Item -ItemType Directory -Force $card | Out-Null
}
# its own settings: a missing file is written with the game's defaults
$settings = Join-Path $bench 'settings.toml'
if (Test-Path -LiteralPath $settings) { Remove-Item -LiteralPath $settings -Force }

$log = Join-Path $bench 'benchmark-log.txt'
$env:VENDETTA_SETTINGS = $settings
$env:VENDETTA_UPDATE_CHECK = '0'
$env:VENDETTA_HOSTPROF = '1'
$env:VENDETTA_NO_HOST_INPUT = '1'          # your keyboard and mouse don't disturb the run
$env:VENDETTA_PADS = '1'
# its own memory card is empty: the game asks "create save data?" (NO), then "continue without saving?" (LEFT = YES),
# then a new profile (ACCEPT), difficulty (NORMAL), apartment, War Zone, briefing, start: CROSS every 5 s does the rest.
# Tested Dec 7 on TeK's PC: Crackhouse gameplay from ~85 s. A PC too slow to follow gets "NO RESULT" (below).
$env:VENDETTA_PADSCRIPT = '24:START,38:CROSS,41:LEFT,43:CROSS' + ((10..30 | ForEach-Object { ",$($_ * 5):CROSS" }) -join '')
if ($Pad) { $env:VENDETTA_PADSCRIPT = $Pad }
if ($ShotDir) { New-Item -ItemType Directory -Force $ShotDir | Out-Null; $env:TEK_SHOT_DIR = $ShotDir; $env:TEK_SHOT_SECONDS = '300'; $env:TEK_SHOT_RAW_SECONDS = '3' }
$env:VENDETTA_MUTE = '1'
$env:TEK_PAUSE_IN_BACKGROUND = '0'
# (Dec 7, TeK) it plays by itself: its window doesn't take the front from what you are doing
$env:TEK_WINDOW_NO_FOCUS = '1'
if ($Monitor -gt 0) { $env:TEK_MONITOR = "$Monitor" } else { Remove-Item Env:TEK_MONITOR -ErrorAction SilentlyContinue }
$env:TEK_SKIP_INTRO = '1'
$env:TEK_SPLASH = '0'
$env:TEK_CONTENT_VERSION = 'original'
$env:TEK_PCSX2_SCALE = "$Scale"
$env:TEK_ACHIEVEMENTS_FILE = Join-Path $bench 'achievements.txt'   # the benchmark earns nothing in your list
if (Test-Path -LiteralPath $env:TEK_ACHIEVEMENTS_FILE) { Remove-Item -LiteralPath $env:TEK_ACHIEVEMENTS_FILE -Force }   # same start every run
if ($Capture) {
    $texDir = Join-Path $Capture 'textures'
    if (Test-Path -LiteralPath $texDir) { Remove-Item -LiteralPath $texDir -Recurse -Force }
    New-Item -ItemType Directory -Force $texDir | Out-Null
    Get-ChildItem -LiteralPath $game -Filter 'tek-snapat-*.bin' | Remove-Item -Force
    $env:RRV_PCSX2_GS_TEXTURE_DUMP = '1'
    $env:RRV_PCSX2_GS_TEXTURES_DIR = $texDir          # empty: the game's own pictures, nothing replaced
    $env:TEK_SNAPSHOT_AT = "$SnapshotAt"
}
Remove-Item Env:NoDefaultCurrentDirectoryInExePath -ErrorAction SilentlyContinue

Write-Host "Benchmark: $Exe, scale ${Scale}x$(if ($LowEnd) { ', 4 CPU threads only' }). About 3 minutes; don't close the game window."
$t0 = Get-Date
$p = Start-Process -FilePath cmd.exe -WorkingDirectory $game -PassThru -WindowStyle Hidden `
    -ArgumentList '/c', "`"`"$exePath`" `"$bdisc\SLUS_208.64`" >`"$log`" 2>&1`""
Start-Sleep -Seconds 3
$proc = Get-Process | Where-Object { $_.Path -eq $exePath } | Select-Object -First 1
if (-not $proc) { throw 'The game did not start (see benchmark\benchmark-log.txt)' }
if ($LowEnd) { Start-Sleep -Seconds 2; $proc.ProcessorAffinity = [IntPtr]0xF }
Start-Sleep -Seconds ([math]::Max(0, $Seconds - 5))
if (-not $proc.HasExited) { [void]$proc.CloseMainWindow(); [void]$proc.WaitForExit(15000) }
if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
[void]$p.WaitForExit(10000)

# the last 40 s are the alley (gameplay): averages of the 5-second lines the game wrote
$lines = Get-Content -LiteralPath $log | Select-String '^\[hostprof\] frames' | Select-Object -Last 8
$chain = Get-Content -LiteralPath $log | Select-String '^\[hostprof-chain\]' | Select-Object -Last 8
function Avg($ls, $pat) { $v = @($ls | ForEach-Object { if ($_.Line -match $pat) { [double]$Matches[1] } }); if ($v.Count) { [math]::Round(($v | Measure-Object -Average).Average, 1) } else { 0 } }
$shown = Avg $lines 'window-frames/s=(\d+)'
$fps = Avg $lines 'gs-presents/s=(\d+)'
$gap = @($lines | ForEach-Object { if ($_.Line -match 'longest-frame-gap=(\d+)') { [int]$Matches[1] } } | Measure-Object -Maximum).Maximum
$gameBusy = Avg $lines ' game=(\d+)%'
$worker = Avg $chain 'busy=(\d+)%'
$stalls = @(Get-Content -LiteralPath $log | Select-String '^\[stall\] ').Count
$cpu = (Get-CimInstance Win32_Processor | Select-Object -First 1).Name.Trim()
$gpu = (Get-CimInstance Win32_VideoController | Select-Object -First 1).Name
$ram = [math]::Round((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB)
$inLevel = [bool](Select-String -LiteralPath $log -Pattern 'NYCRACK2.VPP' -SimpleMatch -Quiet)   # the Crackhouse's gameplay part
$verdict = if ($lines.Count -lt 4 -or -not $inLevel) { 'NO RESULT: the run did not reach gameplay (see benchmark\benchmark-log.txt); run it again' }
    elseif ($fps -ge 59 -and $gap -le 40) { 'SMOOTH: full speed (60) in gameplay' }
    elseif ($fps -ge 55) { 'OK: close to full speed; a lower resolution (-Scale 2) gives more room' }
    elseif ($worker -ge 90) { "TOO SLOW: the CPU is the limit (graphics worker $worker% busy). A lower resolution helps only a little (on 4 threads: 3x 53/s, 2x 56/s measured); close other programs, or play at 30 (F1 > frame rate lock)" }
    else { 'TOO SLOW at this setting: try BENCHMARK.bat with scale 2 (F1 > Graphics > internal resolution 2)' }
if ($Capture) {
    Get-ChildItem -LiteralPath $game -Filter 'tek-snapat-*.bin' | Move-Item -Destination $Capture -Force
    $n = @(Get-ChildItem -LiteralPath (Join-Path $texDir 'SLUS-20864\dumps') -Filter *.png -ErrorAction SilentlyContinue).Count
    "reached gameplay: $inLevel`r`npictures: $n`r`nsnapshots: $(@(Get-ChildItem -LiteralPath $Capture -Filter 'tek-snapat-*-ee.bin').Count)" |
        Set-Content -LiteralPath (Join-Path $Capture 'capture.txt') -Encoding ASCII
    Get-Content -LiteralPath (Join-Path $Capture 'capture.txt')
    if (-not $inLevel) { exit 2 }
    return
}
$winLine = Select-String -LiteralPath $log -Pattern '^\[window\] ' | Select-Object -First 1
$screenLine = if ($winLine) { $winLine.Line.Substring(9) } else { '(not logged)' }
$out = Join-Path $game 'benchmark-results.txt'
@"
TeKComps: The Punisher - benchmark ($(Get-Date -Format 'yyyy-MM-dd HH:mm'))
Exe: $Exe   Scale: ${Scale}x$(if ($LowEnd) { '   CPU: limited to 4 threads (low-end test)' })
PC: $cpu / $gpu / $ram GB
Screen: $screenLine

Gameplay (Crackhouse alley, last 40 s):
  game pictures per second : $fps   (the game's own speed; 60 = full)
  pictures shown per second: $shown
  longest frame gap        : $gap ms   (17 = perfect at 60; under 40 = smooth)
  game thread busy         : $gameBusy %
  graphics worker busy     : $worker %
  stalls (whole run)       : $stalls   (a stall = 60 ms or more without a new frame; loading counts)

Result: $verdict
Ran $([math]::Round(((Get-Date) - $t0).TotalSeconds)) s. Full log: benchmark\benchmark-log.txt
"@ | Set-Content -LiteralPath $out -Encoding UTF8
Get-Content -LiteralPath $out
