# TeKComps (v1.0.5, Dec 9, 2026): the HD look, made on the player's PC from their own disc (nothing of the game ships).
#   fonts  (always, seconds):  the HD fonts with the PC key pictures      -> game\textures-hd\SLUS-20864
#   -Level (GPU, ~10-30 min):  the HD level textures (level-recipe.tsv)   -> game\textures-hd-bc7\SLUS-20864
#                              and the HUD-only pack (hud-names.txt)      -> game\textures-hud\SLUS-20864
#   -Intro (GPU, ~5-15 min):   the HD intro movie (INTRO.BIK, 3x)         -> game\movies\intro.mkv
# Real-ESRGAN (realesrgan-ncnn-vulkan, BSD-3) and texconv (DirectXTex, MIT) are setup's pinned downloads; ffmpeg is the
# one that ships in game\ffmpeg.
#   .\make-hd.ps1 -Data <data folder> -Python <python.exe> [-Level -Intro -RealEsrgan <exe> -Texconv <exe>]
param([Parameter(Mandatory)][string]$Data, [Parameter(Mandatory)][string]$Python, [switch]$Level, [switch]$Intro,
      [string]$RealEsrgan = '', [string]$Texconv = '')
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$scripts = Split-Path $here -Parent
$hdTex = Join-Path $scripts 'hd-textures'                                   # the package: tools\scripts\hd-textures
if (-not (Test-Path (Join-Path $hdTex 'upscale-textures.ps1'))) { $hdTex = Join-Path (Split-Path $scripts -Parent) 'hd-textures' }
$disc = Join-Path $Data 'disc'
$game = Join-Path $Data 'game'
$work = Join-Path $Data 'setup\work\hd'
New-Item -ItemType Directory -Force $work | Out-Null
function Say([string]$t) { Write-Output "[hd] $t" }

# 1. fonts and key pictures
$fonts = Join-Path $game 'textures-hd\SLUS-20864'
& (Join-Path $here 'make-fonts.ps1') -Disc $disc -Out $fonts -OrigOut (Join-Path $game 'textures\SLUS-20864') -Python $Python `
    -Work (Join-Path $work 'fonts')
Say 'fonts and key pictures done'

# 2. HD level textures
if ($Level) {
    if (-not (Test-Path $RealEsrgan) -or -not (Test-Path $Texconv)) { throw 'HD level textures need Real-ESRGAN and texconv' }
    $dumps = Join-Path $work 'level-1x'
    & $Python -I (Join-Path $here 'disc-textures.py') $disc (Join-Path $here 'level-recipe.tsv') $dumps
    if ($LASTEXITCODE) { throw 'the disc textures could not be read' }
    $pack = Join-Path $work 'level-pack\SLUS-20864'
    & (Join-Path $hdTex 'upscale-textures.ps1') -Dumps $dumps -Out (Join-Path $pack 'replacements') -MaxVariants 1000000 `
        -Exe $RealEsrgan -Work (Join-Path $work 'level-up')
    # the HUD-only pack (F1 > Graphics > HD level textures off): the fonts and the HUD pictures, PNG
    $hud = Join-Path $game 'textures-hud\SLUS-20864'
    New-Item -ItemType Directory -Force (Join-Path $hud 'replacements') | Out-Null
    Get-ChildItem $fonts -File | Copy-Item -Destination $hud -Force
    foreach ($n in Get-Content (Join-Path $here 'hud-names.txt')) {
        if ($n.StartsWith('#') -or -not $n) { continue }
        foreach ($from in (Join-Path $fonts "replacements\$n"), (Join-Path $pack "replacements\$n")) {
            if (Test-Path $from) { Copy-Item $from (Join-Path $hud 'replacements') -Force; break }
        }
    }
    # the fonts go in too (they stay PNG, sharp), then everything else becomes BC7
    Get-ChildItem $fonts -File | Copy-Item -Destination $pack -Force
    Get-ChildItem (Join-Path $fonts 'replacements') -File | Copy-Item -Destination (Join-Path $pack 'replacements') -Force
    $bc7 = Join-Path $game 'textures-hd-bc7\SLUS-20864'
    # v1.0.8: start from an empty pack: a picture the check leaves out now must not keep its old (maybe wrong) file
    # from an earlier version's pack (the RTX 3070's v1.0.7 pack had wrong pictures)
    Remove-Item $bc7 -Recurse -Force -ErrorAction SilentlyContinue
    & (Join-Path $hdTex 'make-bc7-pack.ps1') -In $pack -Out $bc7 -Texconv $Texconv -KeepPngFrom $fonts
    Remove-Item (Join-Path $work 'level-pack'), $dumps -Recurse -Force -ErrorAction SilentlyContinue
    Say 'HD level textures done'
}

# 3. HD intro movie
if ($Intro) {
    if (-not (Test-Path $RealEsrgan)) { throw 'the HD intro needs Real-ESRGAN' }
    $ff = Join-Path $game 'ffmpeg\ffmpeg.exe'
    $bik = Get-ChildItem (Join-Path $disc 'DATA\MOVIES') -Filter 'intro.bik' | Select-Object -First 1
    if (-not $bik) { throw 'INTRO.BIK not found on the disc' }
    $in = Join-Path $work 'intro-in'; $up = Join-Path $work 'intro-up'
    Remove-Item $in, $up -Recurse -Force -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force $in, $up | Out-Null
    $ErrorActionPreference = 'Continue'   # ffmpeg and Real-ESRGAN print progress on stderr
    & $ff -hide_banner -loglevel error -y -i $bik.FullName -fps_mode passthrough (Join-Path $in '%05d.png')
    # v1.0.8: a time limit (stopped when no new frame for 2 minutes: NVIDIA 616/617 lost the graphics card here) and a
    # check of every 10th frame against its original; if frames are missing or wrong, no HD intro (the original plays)
    New-Item -ItemType Directory -Force (Join-Path $game 'movies') | Out-Null
    $mkv = Join-Path $game 'movies\intro.mkv'
    Remove-Item $mkv -Force -ErrorAction SilentlyContinue
    $frames = @(Get-ChildItem $in -Filter *.png).Count
    $p = Start-Process -FilePath $RealEsrgan -ArgumentList @('-i', "`"$in`"", '-o', "`"$up`"", '-n', 'realesr-animevideov3', '-s', '3', '-f', 'png') `
        -WindowStyle Hidden -PassThru -RedirectStandardError (Join-Path $work 'intro-esrgan.txt')
    $last = 0; $lastAt = Get-Date; $stopped = $false
    while (-not $p.WaitForExit(2000)) {
        $n = @(Get-ChildItem -LiteralPath $up -Filter *.png -File -ErrorAction SilentlyContinue).Count
        if ($n -ne $last) { $last = $n; $lastAt = Get-Date }
        elseif (((Get-Date) - $lastAt).TotalSeconds -gt 120) { try { $p.Kill() } catch {}; $p.WaitForExit(10000) | Out-Null; $stopped = $true; break }
    }
    $made = @(Get-ChildItem $up -Filter *.png).Count
    . (Join-Path $hdTex 'hd-compare.ps1')
    $bad = 0; $checked = 0
    foreach ($f in @(Get-ChildItem $in -Filter *.png | Sort-Object Name) | Where-Object { [int]$_.BaseName % 10 -eq 1 }) {
        $u = Join-Path $up $f.Name; $checked++
        if (-not (Test-Path $u)) { $bad++; continue }
        $d = try { Compare-HdPicture $f.FullName $u } catch { 999 }
        if ($d -gt 25) { $bad++ }
    }
    Say "intro: $made of $frames frames$(if ($stopped) { ' (Real-ESRGAN stopped: no new frame for 2 minutes)' }); check: $bad of $checked wrong"
    if ($made -lt $frames -or $bad -gt 0) {
        $ErrorActionPreference = 'Stop'
        Remove-Item $in, $up -Recurse -Force -ErrorAction SilentlyContinue
        Say 'HD intro left out: frames missing or wrong (a graphics driver problem; update the driver). The original intro plays.'
        return
    }
    & $ff -hide_banner -loglevel error -y -framerate 30 -i (Join-Path $up '%05d.png') -c:v libsvtav1 -crf 28 -preset 6 `
        -pix_fmt yuv420p10le $mkv
    if ($LASTEXITCODE -or -not (Test-Path $mkv)) {   # no AV1 encoder: MPEG-4, bigger but plays the same
        & $ff -hide_banner -loglevel error -y -framerate 30 -i (Join-Path $up '%05d.png') -c:v mpeg4 -q:v 2 $mkv
    }
    $ErrorActionPreference = 'Stop'
    Remove-Item $in, $up -Recurse -Force -ErrorAction SilentlyContinue
    if (-not (Test-Path $mkv)) { throw 'the HD intro could not be made' }
    Say 'HD intro done'
}
