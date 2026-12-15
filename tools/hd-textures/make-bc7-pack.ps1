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
# v1.0.11 (Dec 15, 2026): texconv runs as -Parts copies at once (low priority), each on its share of the list (it went
# through the list one picture at a time, the graphics card waiting while each PNG was read); the BC7 check compares 4
# pictures at once (hd-compare.ps1 DiffMany). -Progress prints "##progress <done> <total> bc7 <text>" lines for setup.py.
param([Parameter(Mandatory)][string]$In, [Parameter(Mandatory)][string]$Out, [string]$Texconv = '', [string]$KeepPngFrom = '',
      [int]$Parts = 3, [switch]$Progress)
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
function Write-TekProgress([int]$Done, [int]$Total, [string]$Part, [string]$Text) {
    if ($Progress) { [Console]::Out.WriteLine("##progress $Done $Total $Part $Text") }
}
$list = Join-Path $env:TEMP 'tek-bc7-list.txt'
[IO.File]::WriteAllLines($list, $bc)
$t0 = Get-Date
# -f BC7_UNORM: same numbers as the PNG; --ignore-srgb: without it texconv reads the PNGs' sRGB tag and turns the
# colors into linear values, which made the whole game dark (Dec 7: red 111 -> 41; TeK saw it); -m 0: every mip level
$n = [Math]::Max(1, [Math]::Min($Parts, $bc.Count))
$procs = @()
for ($k = 0; $k -lt $n; $k++) {
    $share = @(for ($i = $k; $i -lt $bc.Count; $i += $n) { $bc[$i] })
    if (-not $share.Count) { continue }
    $pl = Join-Path $env:TEMP "tek-bc7-list-$k.txt"; [IO.File]::WriteAllLines($pl, [string[]]$share)
    $p = Start-Process -FilePath $Texconv -ArgumentList @('-nologo', '-y', '--ignore-srgb', '-f', 'BC7_UNORM', '-m', '0',
        '-o', "`"$dst`"", '-flist', "`"$pl`"") -WindowStyle Hidden -PassThru `
        -RedirectStandardOutput (Join-Path $env:TEMP "tek-bc7-out-$k.txt") -RedirectStandardError (Join-Path $env:TEMP "tek-bc7-err-$k.txt")
    try { $p.PriorityClass = 'BelowNormal' } catch {}
    $procs += $p
}
while (@($procs | Where-Object { -not $_.HasExited }).Count) {
    Start-Sleep -Milliseconds 2000
    Write-TekProgress @(Get-ChildItem -LiteralPath $dst -Filter *.dds -File -ErrorAction SilentlyContinue).Count $bc.Count 'bc7' 'HD textures packed (BC7)'
}
for ($k = 0; $k -lt $n; $k++) {
    foreach ($o in "tek-bc7-out-$k.txt", "tek-bc7-err-$k.txt", "tek-bc7-list-$k.txt") {
        $f = Join-Path $env:TEMP $o
        if ($o -notlike '*list*' -and (Test-Path -LiteralPath $f)) { Select-String -LiteralPath $f -Pattern 'ERROR|FAILED' | Select-Object -First 10 | ForEach-Object { $_.Line } }
        Remove-Item -LiteralPath $f -Force -ErrorAction SilentlyContinue
    }
}
$made = @(Get-ChildItem -LiteralPath $dst -Filter *.dds).Count
"BC7: $made of $($bc.Count) pictures in $([math]::Round(((Get-Date) - $t0).TotalSeconds)) s ($n texconv at once); $keep kept as PNG"
# v1.0.8 (Dec 10, 2026): check EVERY BC7 file, not 5. texconv packs BC7 on the graphics card (DirectCompute), and NVIDIA
# drivers 616/617 have a compute bug (RTX 3070 test: wrong HD pictures in the game). Each new file is decoded back
# (its full-size level) and compared with its PNG (hd-compare.ps1); a wrong one is replaced by the PNG itself (the
# game reads PNG replacements too: right by definition, just bigger). The smaller mip levels are not checked.
. (Join-Path $PSScriptRoot 'hd-compare.ps1')
$chk = Join-Path $env:TEMP 'tek-bc7-check'
if (Test-Path -LiteralPath $chk) { Remove-Item -LiteralPath $chk -Recurse -Force }
New-Item -ItemType Directory -Force $chk | Out-Null
$t1 = Get-Date
$ddsList = Join-Path $env:TEMP 'tek-bc7-dds-list.txt'
[IO.File]::WriteAllLines($ddsList, @($bc | ForEach-Object { Join-Path $dst ([IO.Path]::GetFileNameWithoutExtension($_) + '.dds') } | Where-Object { Test-Path -LiteralPath $_ }))
$ErrorActionPreference = 'Continue'
& $Texconv -nologo -y -ft png -f R8G8B8A8_UNORM -o $chk -flist $ddsList 2>&1 | Out-Null
$ErrorActionPreference = 'Stop'
function Get-Bc7Diff([string]$p) {   # BC7 against its own PNG: a few points off at most when right
    $name = [IO.Path]::GetFileNameWithoutExtension($p)
    $dds = Join-Path $dst "$name.dds"; $back = Join-Path $chk "$name.png"
    if ((Test-Path -LiteralPath $dds) -and (Test-Path -LiteralPath $back)) { try { Compare-HdPicture $p $back } catch { 999 } } else { 999 }
}
# all pairs at once, 4 at a time (DiffMany), in parts of 100 for the progress line; a pair without its BC7 file = 999
function Get-Bc7Diffs([string[]]$Pngs, [string]$Text) {
    $r = New-Object double[] $Pngs.Count
    for ($i = 0; $i -lt $Pngs.Count; $i += 100) {
        $part = @($Pngs[$i..([Math]::Min($Pngs.Count, $i + 100) - 1)])
        $back = @($part | ForEach-Object { Join-Path $chk ([IO.Path]::GetFileNameWithoutExtension($_) + '.png') })
        $d = Compare-HdPictures $part $back
        for ($j = 0; $j -lt $part.Count; $j++) {
            $dds = Join-Path $dst ([IO.Path]::GetFileNameWithoutExtension($part[$j]) + '.dds')
            $r[$i + $j] = if (Test-Path -LiteralPath $dds) { $d[$j] } else { 999 }
        }
        Write-TekProgress ($i + $part.Count) $Pngs.Count 'bc7check' $Text
    }
    ,$r
}
$right = 0; $asPng = @(); $redo = @()
$diffs = if ($bc.Count) { Get-Bc7Diffs ([string[]]$bc) 'HD textures checked' } else { @() }
for ($i = 0; $i -lt $bc.Count; $i++) { if ($diffs[$i] -le 12) { $right++ } else { $redo += $bc[$i] } }
# wrong ones: made again on the processor (-nogpu: texconv's graphics card BC7 packing is known to corrupt textures on
# some cards, Dolphin forum), checked again; still wrong = the PNG itself goes in the pack
$cpuFixed = 0
if ($redo.Count) {
    [IO.File]::WriteAllLines($list, $redo)
    $ErrorActionPreference = 'Continue'
    & $Texconv -nologo -y -nogpu --ignore-srgb -f BC7_UNORM -m 0 -o $dst -flist $list 2>&1 | Out-Null
    [IO.File]::WriteAllLines($ddsList, @($redo | ForEach-Object { Join-Path $dst ([IO.Path]::GetFileNameWithoutExtension($_) + '.dds') } | Where-Object { Test-Path -LiteralPath $_ }))
    & $Texconv -nologo -y -ft png -f R8G8B8A8_UNORM -o $chk -flist $ddsList 2>&1 | Out-Null
    $ErrorActionPreference = 'Stop'
    foreach ($p in $redo) {
        $diff = Get-Bc7Diff $p
        if ($diff -le 12) { $cpuFixed++; continue }
        $name = [IO.Path]::GetFileNameWithoutExtension($p)
        Remove-Item -LiteralPath (Join-Path $dst "$name.dds") -Force -ErrorAction SilentlyContinue
        Copy-Item -LiteralPath $p $dst -Force
        $asPng += "$name ($([math]::Round($diff, 1)))"
    }
}
Remove-Item -LiteralPath $chk -Recurse -Force
Remove-Item -LiteralPath $ddsList -Force -ErrorAction SilentlyContinue
"BC7 check: $right of $($bc.Count) right; $cpuFixed made again on the processor; $($asPng.Count) still wrong, kept as PNG instead ($([math]::Round(((Get-Date) - $t1).TotalSeconds)) s)"
$asPng | Select-Object -First 10 | ForEach-Object { "  kept as PNG: $_" }
"size: $([math]::Round((Get-ChildItem -LiteralPath $dst -File | Measure-Object Length -Sum).Sum / 1MB)) MB"
