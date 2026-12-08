# TeKComps: converts an HD texture pack (PCSX2 replacement PNGs) to GPU-ready BC7 DDS files with all their mipmap
# levels (Microsoft texconv, DirectXTex, MIT license; tools\texconv\texconv.exe, not in git).
# Why: PCSX2 decodes a PNG to full RGBA in RAM and uploads it uncompressed each time the texture comes back into its
# cache (on its renderer thread, during play). BC7 is 4x smaller to upload and keep, needs no decoding, and brings its
# own mipmaps (PCSX2 cannot make mipmaps for compressed textures itself).
#   .\make-bc7-pack.ps1 -In <pack>\SLUS-20864 -Out <new pack>\SLUS-20864
# Copies every other file (font-spacing.txt ...) as it is. Pictures smaller than 4x4 or not a multiple of 4 stay PNG
# (BC7 works in 4x4 blocks).
# -KeepPngFrom <pack>\SLUS-20864: pictures that pack also has (the HUD pack: fonts, icons) stay PNG, so text stays
# sharp (BC7 is lossy) and tools that edit the font PNGs (hd-fonts\add-ps-buttons.ps1) still work on them.
param([Parameter(Mandatory)][string]$In, [Parameter(Mandatory)][string]$Out, [string]$Texconv = '', [string]$KeepPngFrom = '')
$ErrorActionPreference = 'Stop'
if (-not $Texconv) { $Texconv = Join-Path $PSScriptRoot '..\texconv\texconv.exe' }
if (-not (Test-Path -LiteralPath $Texconv)) { throw "texconv.exe not found: $Texconv" }
$src = Join-Path $In 'replacements'; $dst = Join-Path $Out 'replacements'
New-Item -ItemType Directory -Force $dst | Out-Null
Get-ChildItem -LiteralPath $In -File | Copy-Item -Destination $Out -Force
Add-Type -AssemblyName System.Drawing
$bc = New-Object System.Collections.Generic.List[string]; $keep = 0
$keepNames = @{}
if ($KeepPngFrom) {
    Get-ChildItem -LiteralPath (Join-Path $KeepPngFrom 'replacements') -Filter *.png | ForEach-Object { $keepNames[$_.Name] = $true }
}
foreach ($f in Get-ChildItem -LiteralPath $src -Filter *.png) {
    if ($keepNames.ContainsKey($f.Name)) { Copy-Item -LiteralPath $f.FullName $dst -Force; $keep++; continue }
    $fs = [IO.File]::OpenRead($f.FullName); $b = New-Object byte[] 24; [void]$fs.Read($b, 0, 24); $fs.Close()
    # [int] first: PowerShell shifts a [byte] as a byte (512 came out as 0, so most pictures were kept as PNG)
    $w = ([int]$b[16] -shl 24) -bor ([int]$b[17] -shl 16) -bor ([int]$b[18] -shl 8) -bor [int]$b[19]
    $h = ([int]$b[20] -shl 24) -bor ([int]$b[21] -shl 16) -bor ([int]$b[22] -shl 8) -bor [int]$b[23]
    if ($w -ge 4 -and $h -ge 4 -and ($w % 4) -eq 0 -and ($h % 4) -eq 0) { $bc.Add($f.FullName) }
    else { Copy-Item -LiteralPath $f.FullName $dst -Force; $keep++ }
}
$list = Join-Path $env:TEMP 'tek-bc7-list.txt'
[IO.File]::WriteAllLines($list, $bc)
$t0 = Get-Date
$ErrorActionPreference = 'Continue'
# -f BC7_UNORM: same numbers as the PNG; --ignore-srgb: without it texconv reads the PNGs' sRGB tag and turns the
# colors into linear values, which made the whole game dark (Dec 7: red 111 -> 41; TeK saw it); -m 0: every mip level
& $Texconv -nologo -y --ignore-srgb -f BC7_UNORM -m 0 -o $dst -flist $list 2>&1 | Select-String -Pattern 'ERROR|FAILED' | Select-Object -First 10
$ErrorActionPreference = 'Stop'
$made = @(Get-ChildItem -LiteralPath $dst -Filter *.dds).Count
"BC7: $made of $($bc.Count) pictures in $([math]::Round(((Get-Date) - $t0).TotalSeconds)) s; $keep kept as PNG"
# color check: decode up to 5 of the new files back to PNG and compare the average color with the original
$chk = Join-Path $env:TEMP 'tek-bc7-check'; New-Item -ItemType Directory -Force $chk | Out-Null
$worst = 0.0
foreach ($p in ($bc | Select-Object -First 5)) {
    $name = [IO.Path]::GetFileNameWithoutExtension($p)
    & $Texconv -nologo -y -ft png -f R8G8B8A8_UNORM -o $chk (Join-Path $dst "$name.dds") | Out-Null
    $avg = foreach ($file in $p, (Join-Path $chk "$name.png")) {
        $img = [Drawing.Bitmap]::FromFile($file); $sum = 0.0; $n = 0
        for ($y = 0; $y -lt $img.Height; $y += 8) { for ($x = 0; $x -lt $img.Width; $x += 8) { $c = $img.GetPixel($x, $y); $sum += $c.R + $c.G + $c.B; $n++ } }
        $img.Dispose(); $sum / [math]::Max(1, $n * 3)
    }
    $worst = [math]::Max($worst, [math]::Abs($avg[0] - $avg[1]))
}
Remove-Item -LiteralPath $chk -Recurse -Force
if ($worst -gt 3) { "!!! COLOR CHECK FAILED: the BC7 files differ from the PNGs by $([math]::Round($worst, 1)) on average (0-255)" }
else { "color check: average color within $([math]::Round($worst, 1)) of the PNGs (0-255)" }
"size: $([math]::Round((Get-ChildItem -LiteralPath $dst -File | Measure-Object Length -Sum).Sum / 1MB)) MB"
