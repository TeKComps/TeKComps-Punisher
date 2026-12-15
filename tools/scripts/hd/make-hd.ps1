# TeKComps (v1.0.5, Dec 9, 2026): the HD look, made on the player's PC from their own disc (nothing of the game ships).
#   fonts  (always, seconds):  the HD fonts with the PC key pictures      -> game\textures-hd\SLUS-20864
#   -Level (GPU, ~10-60 min):  the HD level textures (level-recipe.tsv)   -> game\textures-hd-bc7\SLUS-20864
#                              and the HUD-only pack (hud-names.txt)      -> game\textures-hud\SLUS-20864
#   -Intro (GPU, ~5-15 min):   the HD intro movie (INTRO.BIK, 3x)         -> game\movies\intro.mkv
# Real-ESRGAN (realesrgan-ncnn-vulkan, BSD-3) and texconv (DirectXTex, MIT) are setup's pinned downloads; ffmpeg is the
# one that ships in game\ffmpeg.
#   .\make-hd.ps1 -Data <data folder> -Python <python.exe> [-Level -Intro -RealEsrgan <exe> -Texconv <exe>]
# v1.0.11 (Dec 15, 2026): "##progress <done> <total> <part> <text>" lines for setup.py (it shows them with the time left);
# the intro in 4 parts of 210 frames, as one tile per frame (-t 704: no tile borders, so no seams), its peak memory
# logged, and a seam check (a line that stays at one column or row in every frame: the RTX 3070's lines at source
# columns 256 and 512).
param([Parameter(Mandatory)][string]$Data, [Parameter(Mandatory)][string]$Python, [switch]$Level, [switch]$Intro,
      [string]$RealEsrgan = '', [string]$Texconv = '',
      [int]$IntroFrames = 0)   # tests only: make just the first this many intro frames (and no movie from them)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$scripts = Split-Path $here -Parent
$hdTex = Join-Path $scripts 'hd-textures'                                   # the package: tools\scripts\hd-textures
if (-not (Test-Path (Join-Path $hdTex 'upscale-textures.ps1'))) { $hdTex = Join-Path (Split-Path $scripts -Parent) 'hd-textures' }
$disc = Join-Path $Data 'disc'
$game = Join-Path $Data 'game'
$work = Join-Path $Data 'setup\work\hd'
$gpu = $null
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
    # v1.0.11: Real-ESRGAN on the dedicated graphics card (esrgan-gpu.ps1); the names left out go to hd-later-extra.txt,
    # so the after-play HD step tries them again
    . (Join-Path $hdTex 'esrgan-gpu.ps1')
    $gpu = Get-EsrganGpu -Exe $RealEsrgan -Work $work
    $extra = Join-Path $game 'hd-later-extra.txt'
    Remove-Item -LiteralPath $extra -Force -ErrorAction SilentlyContinue
    & (Join-Path $hdTex 'upscale-textures.ps1') -Dumps $dumps -Out (Join-Path $pack 'replacements') -MaxVariants 1000000 `
        -Exe $RealEsrgan -Work (Join-Path $work 'level-up') -Gpu $gpu -LeftOutFile $extra -Progress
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
    & (Join-Path $hdTex 'make-bc7-pack.ps1') -In $pack -Out $bc7 -Texconv $Texconv -KeepPngFrom $fonts -Progress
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
    $limit = if ($IntroFrames -gt 0) { @('-frames:v', "$IntroFrames") } else { @() }
    & $ff -hide_banner -loglevel error -y -i $bik.FullName -fps_mode passthrough @limit (Join-Path $in '%05d.png')
    # v1.0.8: a time limit (stopped when no new frame for 2 minutes: NVIDIA 616/617 lost the graphics card here) and a
    # check of every 10th frame against its original; if frames are missing or wrong, no HD intro (the original plays)
    New-Item -ItemType Directory -Force (Join-Path $game 'movies') | Out-Null
    $mkv = Join-Path $game 'movies\intro.mkv'
    Remove-Item $mkv -Force -ErrorAction SilentlyContinue
    $all = @(Get-ChildItem $in -Filter *.png | Sort-Object Name)
    $frames = $all.Count
    if ($null -eq $gpu) { . (Join-Path $hdTex 'esrgan-gpu.ps1'); $gpu = Get-EsrganGpu -Exe $RealEsrgan -Work $work }
    # v1.0.11: in parts of 210 frames (a fresh start each: memory growth ends with the part, and a lost graphics card
    # costs one part), each checked complete before the next. One tile per frame (-t 704 holds the whole 640x448
    # frame): no tile borders, so no seams; it needs more video memory, so a part that comes out short is made once
    # more without -t (Real-ESRGAN's own tiles) before the HD intro is given up.
    $partSize = 210; $stopped = $false; $done = 0; $peak = 0; $untiled = 0; $t0 = Get-Date
    function Invoke-IntroPart([string]$PIn, [string]$POut, [int]$Count, [bool]$OneTile) {
        $ea = @('-i', "`"$PIn`"", '-o', "`"$POut`"", '-n', 'realesr-animevideov3', '-s', '3', '-f', 'png', '-j', '2:2:6')
        if ($OneTile) { $ea += @('-t', '704') }
        if ($gpu -ge 0) { $ea += @('-g', "$gpu") }
        $p = Start-Process -FilePath $RealEsrgan -ArgumentList $ea `
            -WindowStyle Hidden -PassThru -RedirectStandardError (Join-Path $work 'intro-esrgan.txt')
        $last = 0; $lastAt = Get-Date
        while (-not $p.WaitForExit(2000)) {
            try { $p.Refresh(); if ($p.PeakWorkingSet64 -gt $script:peak) { $script:peak = $p.PeakWorkingSet64 } } catch {}
            $n = @(Get-ChildItem -LiteralPath $POut -Filter *.png -File -ErrorAction SilentlyContinue).Count
            [Console]::Out.WriteLine("##progress $($script:done + [Math]::Min($n, $Count)) $frames intro HD intro frames")
            if ($n -ne $last) { $last = $n; $lastAt = Get-Date }
            elseif (((Get-Date) - $lastAt).TotalSeconds -gt 120) {
                try { $p.Kill() } catch {}; $p.WaitForExit(10000) | Out-Null; $script:stopped = $true; return
            }
        }
        try { if ($p.PeakWorkingSet64 -gt $script:peak) { $script:peak = $p.PeakWorkingSet64 } } catch {}
    }
    for ($i = 0; $i -lt $frames; $i += $partSize) {
        $part = @($all[$i..([Math]::Min($frames, $i + $partSize) - 1)])
        $pin = Join-Path $work "intro-in-part"; $pout = Join-Path $work "intro-up-part"
        foreach ($oneTile in $true, $false) {
            Remove-Item $pin, $pout -Recurse -Force -ErrorAction SilentlyContinue
            New-Item -ItemType Directory -Force $pin, $pout | Out-Null
            $part | Copy-Item -Destination $pin
            $stopped = $false
            Invoke-IntroPart $pin $pout $part.Count $oneTile
            $got = @(Get-ChildItem -LiteralPath $pout -Filter *.png -File).Count
            if ($got -ge $part.Count) { if (-not $oneTile) { $untiled++ }; break }
            Say "intro frames $($i + 1)-$($i + $part.Count): $got of $($part.Count) made$(if ($stopped) { ' (Real-ESRGAN stopped: no new frame for 2 minutes)' })$(if ($oneTile) { '; once more with smaller tiles' })"
        }
        Get-ChildItem -LiteralPath $pout -Filter *.png -File | Move-Item -Destination $up -Force
        $done += $part.Count
        if ($got -lt $part.Count) { break }   # a part still short: the rest is not made (the HD intro is left out)
    }
    Remove-Item (Join-Path $work 'intro-in-part'), (Join-Path $work 'intro-up-part') -Recurse -Force -ErrorAction SilentlyContinue
    $made = @(Get-ChildItem $up -Filter *.png).Count
    Say "intro: Real-ESRGAN $([int]((Get-Date) - $t0).TotalSeconds) s, peak memory $([math]::Round($peak / 1MB)) MB$(if ($untiled) { ", $untiled of $([Math]::Ceiling($frames / $partSize)) parts with smaller tiles" })"
    . (Join-Path $hdTex 'hd-compare.ps1')
    $bad = 0; $checked = 0; $seamFiles = @(); $seamSrc = @()
    foreach ($f in @($all | Where-Object { [int]$_.BaseName % 10 -eq 1 })) {
        $u = Join-Path $up $f.Name; $checked++
        if (-not (Test-Path $u)) { $bad++; continue }
        $seamFiles += $u; $seamSrc += $f.FullName
        $d = try { Compare-HdPicture $f.FullName $u } catch { 999 }
        if ($d -gt 25) { $bad++ }
    }
    # the frame check shrinks to 32x32 and can't see a one-pixel line: the seam check looks at every column and row
    $seam = try { Get-HdSeam ([string[]]$seamFiles) ([string[]]$seamSrc) 3 8 } catch { $null }
    $seamBad = $seam -and $seam.Z -gt 8
    Say "intro: $made of $frames frames; check: $bad of $checked wrong; seam check: $(if ($seam) { "strongest $([math]::Round($seam.Z, 1)) sd at source $(if ($seam.Row) { 'row' } else { 'column' }) $($seam.At) (over 8 = a seam; anywhere $([math]::Round($seam.MaxAnyZ, 1)))" } else { 'could not run' })"
    if ($made -lt $frames -or $bad -gt 0 -or $seamBad) {
        $ErrorActionPreference = 'Stop'
        Remove-Item $in, $up -Recurse -Force -ErrorAction SilentlyContinue
        Say "HD intro left out: $(if ($seamBad) { 'lines across the picture (seams)' } else { 'frames missing or wrong' }) (a graphics driver problem; update the driver). The original intro plays."
        return
    }
    if ($IntroFrames -gt 0) { Say 'intro test run: frames kept in setup\work\hd\intro-up, no movie made'; $ErrorActionPreference = 'Stop'; return }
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
