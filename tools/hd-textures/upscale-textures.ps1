# Upscale a PCSX2 texture dump with Real-ESRGAN (tools\realesrgan, not in git) into PCSX2 replacement PNGs.
# Same file names as the dump, so the bridge swaps them in. Skips: files already in -Out or -Skip folders,
# and changing pictures (a dump name group "<clut>-<tex0>" with more than -MaxVariants files, e.g. movie frames).
# Small textures (longest side <= 128) come out 4x, bigger ones 2x (4x then shrunk) to keep the size sane.
# v1.0.8 (Dec 10, 2026, RTX 3070 test): on NVIDIA drivers 616/617 Real-ESRGAN lost the graphics card (nvlddmkm 153)
# and then hung forever, and the HD pictures it made could be WRONG (another texture, noise, rainbow stripes). So:
#   - tiny textures (longest side <= 8) are left alone (no HD picture: the original shows; they crashed it, gain nothing)
#   - a time limit: Real-ESRGAN is stopped when it writes nothing new for -StallSeconds
#   - every HD picture is checked against its original (hd-compare.ps1); wrong or missing ones are made again with
#     the other model (realesr-animevideov3, which ran clean on the RTX 3070), and left out if still wrong
# v1.0.10 (Dec 14, 2026): the RTX 5070 Laptop report (#3) had every picture right up to one point and every picture
# after it wrong (in name order: 1700 right, then 1961 wrong, and the second model's run failed after 7): the graphics
# card stopped partway and Real-ESRGAN kept writing. So it runs in batches (-Batch), a fresh start each, every batch
# checked right away. A wrong batch is made again after a pause (the driver recovers), then in smaller tiles, then with
# the other model; only what is still wrong is left out. A few wrong in a batch (5% or less: the picture itself, not
# the card) go straight to the other model, as before v1.0.10. Two batches in a row with under 25% right after the
# tries = the card is gone: the rest is left out at once instead of waiting on time limits.
# v1.0.11 (Dec 15, 2026): ZeNamina's RTX 5070 Laptop (#3) still left out 461 of 3,413: in 2 batches the card was lost on
# all 3 tries, while the batches around them came out right. So a few pictures knock the card out every time. Now what
# is still wrong after the 3 tries is split in halves (a fresh start each, after a pause) down to single pictures, so the
# pictures that knock the card out are found and only they are left out. Every left-out name goes to -LeftOutFile, so
# the after-play HD step (hd-later.ps1) tries it again later. -Gpu picks Real-ESRGAN's graphics card (its own number
# in its device list; make-hd.ps1 picks the dedicated card, not the Intel or built-in one).
# v1.0.11 (later, Dec 15): -Threads goes to Real-ESRGAN's -j (load:graphics card:save; its own default 1:2:2 saves
# with 2 threads, likely the slow part); -Progress prints "##progress <done> <total> tex <text>" lines that setup.py
# shows with the time left (written straight to the console: two callers below drop Invoke-Upscale's output).
# v1.0.12 (Dec 21, 2026): the check also looks for single wrong pixels at full size (hd-compare.ps1 -Specks: an NVIDIA
# player's smoke very likely full of bright dots, which the small-size check averages away), 4 pictures at once.
param(
    [Parameter(Mandatory)] [string]$Dumps,      # ...\SLUS-20864\dumps
    [Parameter(Mandatory)] [string]$Out,        # where the HD PNGs go (e.g. a staging folder, then copy to replacements)
    [string[]]$Skip = @(),                      # folders whose file names are already done (e.g. the replacements folder)
    [int]$MaxVariants = 40,
    [string]$Model = 'realesrgan-x4plus',
    [string]$Work = "$env:TEMP\tek-upscale",
    [string]$Exe = '',                          # realesrgan-ncnn-vulkan.exe (setup: the one it downloaded)
    [int]$StallSeconds = 120,                   # stop Real-ESRGAN when no new picture appears for this long
    [double]$Limit = 25,                        # check: more than this (0-255) different from the original = wrong (AMD real run: worst 33, 3 of 3720 over 25; planted swaps: 34, 36)
    [int]$TinySide = 8,                         # textures this small or smaller are left alone
    [int]$Batch = 300,                          # pictures per Real-ESRGAN start (one start costs ~4 s on an RX 9070 XT)
    [int]$PauseSeconds = 8,                     # wait before making a wrong batch again (the graphics driver recovers)
    [int]$Gpu = -1,                             # Real-ESRGAN's -g (its Vulkan device number); -1 = its own choice
    [string]$LeftOutFile = '',                  # the left-out names are added here (hd-later.ps1 tries them again)
    [int]$SplitDownTo = 1,                      # split still-wrong pictures in halves down to parts of this many
    [string]$Threads = '2:2:6',                 # Real-ESRGAN's -j (load:graphics card:save); '' = its own default
    [switch]$Progress                           # print ##progress lines for setup.py
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
. (Join-Path $PSScriptRoot 'hd-compare.ps1')
$exe = if ($Exe) { $Exe } else { Join-Path $PSScriptRoot '..\realesrgan\bin\realesrgan-ncnn-vulkan.exe' }
if (!(Test-Path $exe)) { throw "Real-ESRGAN not found: $exe" }
New-Item -ItemType Directory -Force $Out | Out-Null
$done = @{}
foreach ($d in @($Out) + $Skip) { if (Test-Path $d) { Get-ChildItem $d -Filter *.png | ForEach-Object { $done[$_.Name] = 1 } } }

$all = Get-ChildItem $Dumps -Filter *.png
$groups = $all | Group-Object { ($_.Name -split '-', 2)[1] }
$changing = @{}; foreach ($g in $groups) { if ($g.Count -gt $MaxVariants) { $changing[$g.Name] = $g.Count } }
foreach ($k in $changing.Keys) { "skip changing picture group $k ($($changing[$k]) files)" }
$todo = @($all | Where-Object { !$done.ContainsKey($_.Name) -and !$changing.ContainsKey(($_.Name -split '-', 2)[1]) })
"to upscale: $($todo.Count) of $($all.Count)"
if ($todo.Count -eq 0) { return }

# the sizes, and the tiny ones left alone
$size = @{}
foreach ($f in $todo) { $o = [Drawing.Image]::FromFile($f.FullName); $size[$f.Name] = @($o.Width, $o.Height); $o.Dispose() }
$tiny = @($todo | Where-Object { [Math]::Max($size[$_.Name][0], $size[$_.Name][1]) -le $TinySide })
if ($tiny.Count) { "left alone (${TinySide}x$TinySide or smaller, the original shows): $($tiny.Count)" }
$todo = @($todo | Where-Object { [Math]::Max($size[$_.Name][0], $size[$_.Name][1]) -gt $TinySide })
if ($todo.Count -eq 0) { return }

# setup.py's progress line: pictures of the first tries done (made again ones don't count, so it never goes back)
$script:doneBefore = 0
function Write-TekProgress([int]$Done) {
    if ($Progress) { [Console]::Out.WriteLine("##progress $Done $($todo.Count) tex HD textures") }
}
# Real-ESRGAN with a time limit: returns when it ends, or stops it when no new picture appeared for $StallSeconds
# (-First: a batch's first try, whose pictures count in the progress line)
function Invoke-Upscale([string]$In, [string]$Up, [string]$Net, [int]$Count, [int]$Tile = 0, [switch]$First) {
    $t0 = Get-Date
    $a = @('-i', "`"$In`"", '-o', "`"$Up`"", '-n', $Net, '-s', '4', '-f', 'png')
    if ($Tile) { $a += @('-t', "$Tile") }
    if ($Threads) { $a += @('-j', $Threads) }
    if ($Gpu -ge 0) { $a += @('-g', "$Gpu") }
    $p = Start-Process -FilePath $exe -ArgumentList $a `
        -WindowStyle Hidden -PassThru -RedirectStandardError (Join-Path $Work "esrgan-$Net.txt")
    $last = 0; $lastAt = Get-Date
    while (-not $p.WaitForExit(2000)) {
        $n = @(Get-ChildItem -LiteralPath $Up -Filter *.png -File -ErrorAction SilentlyContinue).Count
        Write-TekProgress ($script:doneBefore + $(if ($First) { [Math]::Min($n, $Count) } else { 0 }))
        if ($n -ne $last) { $last = $n; $lastAt = Get-Date }
        elseif (((Get-Date) - $lastAt).TotalSeconds -gt $StallSeconds) {
            "!!! Real-ESRGAN ($Net) made nothing new for $StallSeconds s ($n of $Count done): stopped it (a graphics driver problem; update the driver)"
            try { $p.Kill() } catch {}
            $p.WaitForExit(10000) | Out-Null
            break
        }
    }
    "Real-ESRGAN ($Net): $(@(Get-ChildItem -LiteralPath $Up -Filter *.png -File).Count) of $Count in $([int]((Get-Date) - $t0).TotalSeconds) s"
}
# the HD pictures that don't show the same thing as their original, are full of wrong dots, or are missing / unreadable
function Get-Wrong([object[]]$Files, [string]$Up) {
    if (-not $Files.Count) { return }
    $d = Compare-HdPictures ([string[]]@($Files | ForEach-Object { $_.FullName })) `
        ([string[]]@($Files | ForEach-Object { Join-Path $Up $_.Name })) -Specks
    for ($i = 0; $i -lt $Files.Count; $i++) { if ($d[$i] -gt $Limit) { $Files[$i] } }
}

if (Test-Path $Work) { Remove-Item $Work -Recurse -Force }
$up = New-Item -ItemType Directory -Force "$Work\up"
$spoil = [int]("0$env:TEK_TEST_HD_SPOIL_AFTER")   # tests: act like a card that stops after this many pictures per start
$spoilRetries = $env:TEK_TEST_HD_SPOIL_RETRIES -eq '1' # tests: the tries made again break the same way
# tests only (v1.0.11): TEK_TEST_HD_POISON=<name>,<name>: a start that has one of these pictures loses the card there:
# that picture and every one after it (in name order) come out missing, like ZeNamina's RTX 5070 batches 6 and 7
$poison = @(("$env:TEK_TEST_HD_POISON").Split(',') | Where-Object { $_ })
function Invoke-Poison([string]$In, [string]$Dir) {
    if (-not $poison.Count) { return }
    $names = @(Get-ChildItem -LiteralPath $In -Filter *.png -File | Sort-Object Name | ForEach-Object { $_.Name })
    $at = -1; for ($i = 0; $i -lt $names.Count; $i++) { if ($poison -contains $names[$i]) { $at = $i; break } }
    if ($at -lt 0) { return }
    for ($i = $at; $i -lt $names.Count; $i++) { Remove-Item -LiteralPath (Join-Path $Dir $names[$i]) -Force -ErrorAction SilentlyContinue }
}
function Invoke-Spoil([string]$Dir) {   # tests only: every picture after the first $spoil of this start gets the first one's picture
    $made = @(Get-ChildItem -LiteralPath $Dir -Filter *.png -File | Sort-Object Name)
    for ($i = $spoil; $i -lt $made.Count; $i++) { Copy-Item -LiteralPath $made[0].FullName $made[$i].FullName -Force }
}
$tries = @(@{ Net = $Model; Tile = 0 }, @{ Net = $Model; Tile = 64 }, @{ Net = 'realesr-animevideov3'; Tile = 64 })
$firstRight = 0; $redone = 0; $dropped = @(); $deadInARow = 0; $t0 = Get-Date
$nb = [int][Math]::Ceiling($todo.Count / $Batch)
Write-TekProgress 0
for ($b = 0; $b -lt $nb; $b++) {
    $part = @($todo[($b * $Batch)..([Math]::Min($todo.Count, ($b + 1) * $Batch) - 1)])
    if ($deadInARow -ge 2) { $dropped += @($part | ForEach-Object { $_.Name }); $script:doneBefore += $part.Count; continue }
    $bin = New-Item -ItemType Directory -Force "$Work\in-$b"; $bup = New-Item -ItemType Directory -Force "$Work\up-$b"
    $part | Copy-Item -Destination $bin
    $line = Invoke-Upscale $bin $bup $Model $part.Count -First
    $script:doneBefore += $part.Count
    Write-TekProgress $script:doneBefore
    Invoke-Poison $bin $bup
    if ($spoil -gt 0) { Invoke-Spoil $bup }
    $wrong = @(Get-Wrong $part $bup)
    $firstRight += $part.Count - $wrong.Count
    if ($wrong.Count) {
        "batch $($b + 1) of ${nb}: $($wrong.Count) of $($part.Count) HD pictures wrong or missing (the graphics card may have stopped; $line)"
        # its last messages, without the progress lines ("12.50%") and the card's feature lines ("[0 name]  fp16-p/s/a=...")
        Get-Content -LiteralPath (Join-Path $Work "esrgan-$Model.txt") -ErrorAction SilentlyContinue |
            Where-Object { $_.Trim() -and $_ -notmatch '^\s*[\d.]+%\s*$' -and $_ -notmatch '^\[\d+ .*\]\s+\S+=' } | Select-Object -Last 3 |
            ForEach-Object { "  Real-ESRGAN said: $_" }
    }
    # a few wrong (5% or less) = the pictures themselves: the same model can't change them, so straight to the other
    # one, no pause; more = the card may have stopped: the same model again after a pause first
    $few = $wrong.Count -le [Math]::Max(1, $part.Count * 0.05)
    $try = if ($few) { $tries.Count - 1 } else { 0 }
    while ($wrong.Count -and $try -lt $tries.Count) {
        $t = $tries[$try]; $try++
        if (-not $few) { Start-Sleep -Seconds $PauseSeconds }
        $rin = New-Item -ItemType Directory -Force "$Work\in-$b-r$try"; $rup = New-Item -ItemType Directory -Force "$Work\up-$b-r$try"
        $wrong | Copy-Item -Destination $rin
        $null = Invoke-Upscale $rin $rup $t.Net $wrong.Count $t.Tile
        Invoke-Poison $rin $rup
        if ($spoil -gt 0 -and $spoilRetries) { Invoke-Spoil $rup }
        $still = @{}; foreach ($f in @(Get-Wrong $wrong $rup)) { $still[$f.Name] = 1 }
        $fixed = 0
        foreach ($f in $wrong) {
            if ($still.ContainsKey($f.Name)) { continue }
            Move-Item -LiteralPath (Join-Path $rup $f.Name) -Destination (Join-Path $bup $f.Name) -Force
            $fixed++
        }
        $redone += $fixed
        "  made again (try $try of $($tries.Count): $($t.Net)$(if ($t.Tile) { ", tiles of $($t.Tile)" })$(if (-not $few) { " after $PauseSeconds s" })): $fixed of $($wrong.Count) right"
        $wrong = @($wrong | Where-Object { $still.ContainsKey($_.Name) })
    }
    # v1.0.11: still many wrong = some pictures knock the card out and take the rest of the start down with them.
    # Split them in halves (each a fresh start after a pause, the second model, tiles of 64) down to parts of
    # $SplitDownTo, so only the pictures that really can't be made are left out.
    if ($wrong.Count -gt $SplitDownTo -and $deadInARow -lt 2) {
        $parts = [Collections.Generic.Queue[object]]::new(); $parts.Enqueue(@($wrong)); $splitFixed = 0; $starts = 0
        $left = [Collections.Generic.List[object]]::new()
        while ($parts.Count) {
            $q = @($parts.Dequeue())
            # the card made nothing in the first two halves (a dead card), or too many starts: leave the rest out
            $giveUp = ($starts -ge 2 -and $splitFixed -eq 0) -or $starts -ge 64
            if ($q.Count -le $SplitDownTo -or $giveUp) { foreach ($x in $q) { $left.Add($x) }; continue }
            $half = [int][Math]::Ceiling($q.Count / 2)
            foreach ($h in @(, @($q[0..($half - 1)])) + @(, @($q[$half..($q.Count - 1)]))) {
                Start-Sleep -Seconds $PauseSeconds; $starts++
                $rin = New-Item -ItemType Directory -Force "$Work\in-$b-s$starts"; $rup = New-Item -ItemType Directory -Force "$Work\up-$b-s$starts"
                $h | Copy-Item -Destination $rin
                $null = Invoke-Upscale $rin $rup 'realesr-animevideov3' $h.Count 64
                Invoke-Poison $rin $rup
                if ($spoil -gt 0 -and $spoilRetries) { Invoke-Spoil $rup }
                $bad = @{}; foreach ($f in @(Get-Wrong $h $rup)) { $bad[$f.Name] = 1 }
                foreach ($f in $h) {
                    if ($bad.ContainsKey($f.Name)) { continue }
                    Move-Item -LiteralPath (Join-Path $rup $f.Name) -Destination (Join-Path $bup $f.Name) -Force; $splitFixed++
                }
                $hb = @($h | Where-Object { $bad.ContainsKey($_.Name) })
                if ($hb.Count) { $parts.Enqueue($hb) }
            }
        }
        $redone += $splitFixed
        "  made again in smaller parts ($starts starts of realesr-animevideov3): $splitFixed of $($wrong.Count) right"
        $wrong = @($left)
    }
    foreach ($f in $wrong) { Remove-Item -LiteralPath (Join-Path $bup $f.Name) -Force -ErrorAction SilentlyContinue; $dropped += $f.Name }
    # under 25% right after the tries (flat pictures pass by chance: a dead card still scored 9-19% in tests) = the
    # card made nothing useful
    $deadInARow = if (($part.Count - $wrong.Count) -lt [Math]::Ceiling($part.Count * 0.25)) { $deadInARow + 1 } else { 0 }
    if ($deadInARow -ge 2 -and $b -lt $nb - 1) {
        "!!! two batches in a row with under 25% right HD pictures: the graphics card stopped making them. The rest are left out (the original shows). Update the graphics driver, then hold Shift while starting TeKComps Punisher to build again."
    }
    Get-ChildItem -LiteralPath $bup -Filter *.png -File | Move-Item -Destination $up -Force
    Remove-Item -LiteralPath $bin, $bup -Recurse -Force -ErrorAction SilentlyContinue
    Get-ChildItem -LiteralPath $Work -Directory -Filter "*-$b-r*" | Remove-Item -Recurse -Force -ErrorAction SilentlyContinue
}
"Real-ESRGAN ($Model): $($todo.Count) pictures in $nb batches of up to $Batch, $([int]((Get-Date) - $t0).TotalSeconds) s"
"check: $firstRight right the first time, $redone made again, $($dropped.Count) left out (the original shows)"
$dropped | Select-Object -First 10 | ForEach-Object { "  left out: $_" }
if ($LeftOutFile -and $dropped.Count) {
    $old = if (Test-Path -LiteralPath $LeftOutFile) { @(Get-Content -LiteralPath $LeftOutFile) } else { @() }
    $keep = @(@($old) + @($dropped) | Where-Object { $_ } | Sort-Object -Unique)
    [IO.File]::WriteAllLines($LeftOutFile, [string[]]$keep)
    "left-out names kept for the after-play HD step: $($dropped.Count) ($LeftOutFile)"
}

$n = 0
foreach ($f in $todo) {
    $src = Join-Path $up $f.Name
    if (!(Test-Path $src)) { continue }
    $ow = $size[$f.Name][0]; $oh = $size[$f.Name][1]; $side = [Math]::Max($ow, $oh)
    if ($side -le 128) { Copy-Item $src (Join-Path $Out $f.Name) }
    else {
        $b = [Drawing.Image]::FromFile($src)
        $s = New-Object Drawing.Bitmap ($ow * 2), ($oh * 2), ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
        $g = [Drawing.Graphics]::FromImage($s); $g.InterpolationMode = 'HighQualityBicubic'; $g.PixelOffsetMode = 'HighQuality'
        $g.CompositingMode = 'SourceCopy'; $g.DrawImage($b, 0, 0, $ow * 2, $oh * 2); $g.Dispose(); $b.Dispose()
        $s.Save((Join-Path $Out $f.Name), [Drawing.Imaging.ImageFormat]::Png); $s.Dispose()
    }
    $n++
}
Remove-Item $Work -Recurse -Force
"upscaled $n -> $Out"
