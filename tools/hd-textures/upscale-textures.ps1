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
    [int]$TinySide = 8                          # textures this small or smaller are left alone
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

# Real-ESRGAN with a time limit: returns when it ends, or stops it when no new picture appeared for $StallSeconds
function Invoke-Upscale([string]$In, [string]$Up, [string]$Net, [int]$Count) {
    $t0 = Get-Date
    $p = Start-Process -FilePath $exe -ArgumentList @('-i', "`"$In`"", '-o', "`"$Up`"", '-n', $Net, '-s', '4', '-f', 'png') `
        -WindowStyle Hidden -PassThru -RedirectStandardError (Join-Path $Work "esrgan-$Net.txt")
    $last = 0; $lastAt = Get-Date
    while (-not $p.WaitForExit(2000)) {
        $n = @(Get-ChildItem -LiteralPath $Up -Filter *.png -File -ErrorAction SilentlyContinue).Count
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
# the HD pictures that don't show the same thing as their original (or are missing / unreadable)
function Get-Wrong([object[]]$Files, [string]$Up) {
    foreach ($f in $Files) {
        $u = Join-Path $Up $f.Name
        if (!(Test-Path $u)) { $f; continue }
        $d = try { Compare-HdPicture $f.FullName $u } catch { 999 }
        if ($d -gt $Limit) { $f }
    }
}

if (Test-Path $Work) { Remove-Item $Work -Recurse -Force }
$in = New-Item -ItemType Directory -Force "$Work\in"; $up = New-Item -ItemType Directory -Force "$Work\up"
$todo | Copy-Item -Destination $in
Invoke-Upscale $in $up $Model $todo.Count
$wrong = @(Get-Wrong $todo $up)
$redone = 0; $dropped = @()
if ($wrong.Count) {
    "check: $($wrong.Count) of $($todo.Count) HD pictures missing or wrong: making them again with the other model"
    $in2 = New-Item -ItemType Directory -Force "$Work\in2"; $up2 = New-Item -ItemType Directory -Force "$Work\up2"
    $wrong | Copy-Item -Destination $in2
    Invoke-Upscale $in2 $up2 'realesr-animevideov3' $wrong.Count
    $still = @{}; foreach ($f in @(Get-Wrong $wrong $up2)) { $still[$f.Name] = 1 }
    foreach ($f in $wrong) {
        Remove-Item -LiteralPath (Join-Path $up $f.Name) -Force -ErrorAction SilentlyContinue
        if ($still.ContainsKey($f.Name)) { $dropped += $f.Name; continue }
        Move-Item -LiteralPath (Join-Path $up2 $f.Name) -Destination (Join-Path $up $f.Name) -Force
        $redone++
    }
}
"check: $($todo.Count - $wrong.Count) right the first time, $redone made again, $($dropped.Count) left out (the original shows)"
$dropped | Select-Object -First 10 | ForEach-Object { "  left out: $_" }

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
