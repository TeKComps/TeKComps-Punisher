# TeKComps v1.0.12 (Dec 21, 2026): looks once through the HD pictures an earlier version made, for wrong dots and wrong
# 4x4 blocks (hd-compare.ps1 Test-HdSpecks), without making the pack again (setup.py runs this when an update keeps the
# pack of a version that didn't have this check). A right picture's file is never touched. A wrong one is made again
# from the disc like in setup (upscale-textures.ps1, make-bc7-pack.ps1); if it still comes out wrong it is taken out:
# the game shows its own texture there, and the after-play HD step (hd-later.ps1) tries it again.
# The last line is for setup.py: "hd-check: <checked> <wrong> <made again> <taken out>".
#   .\check-made-pack.ps1 -Data <data folder> -Python <python.exe> -RealEsrgan <exe> -Texconv <exe>
param([Parameter(Mandatory)][string]$Data, [Parameter(Mandatory)][string]$Python,
      [Parameter(Mandatory)][string]$RealEsrgan, [Parameter(Mandatory)][string]$Texconv)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$scripts = Split-Path $here -Parent
$hdTex = Join-Path $scripts 'hd-textures'                                   # the package: tools\scripts\hd-textures
if (-not (Test-Path (Join-Path $hdTex 'upscale-textures.ps1'))) { $hdTex = Join-Path (Split-Path $scripts -Parent) 'hd-textures' }
. (Join-Path $hdTex 'hd-compare.ps1')
$game = Join-Path $Data 'game'
$bc7 = Join-Path $game 'textures-hd-bc7\SLUS-20864'
$hud = Join-Path $game 'textures-hud\SLUS-20864'
$fonts = Join-Path $game 'textures-hd\SLUS-20864'      # made new by every setup, never touched here
$work = Join-Path $Data 'setup\work\hd-check'
function Clear-Folder([string]$p) {
    if ([IO.Directory]::Exists($p)) { [IO.Directory]::Delete($p, $true) }
    New-Item -ItemType Directory -Force $p | Out-Null
}
Clear-Folder $work

# 1. look at every picture (300 at a time: the unpacked pixels are big)
$isFont = @{}
Get-ChildItem -LiteralPath (Join-Path $fonts 'replacements') -File -ErrorAction SilentlyContinue | ForEach-Object { $isFont[$_.BaseName] = 1 }
$files = @(foreach ($pack in $bc7, $hud) {
    $rep = Join-Path $pack 'replacements'
    if (Test-Path -LiteralPath $rep) { Get-ChildItem -LiteralPath $rep -File | Where-Object { $_.Extension -in '.dds', '.png' -and -not $isFont.ContainsKey($_.BaseName) } }
})
$raw = Join-Path $work 'raw'; $list = Join-Path $work 'list.txt'
$bad = @{}; $unread = 0; $t0 = Get-Date
for ($i = 0; $i -lt $files.Count; $i += 300) {
    $part = @($files[$i..([Math]::Min($files.Count, $i + 300) - 1)])
    Clear-Folder $raw
    $dds = @($part | Where-Object { $_.Extension -eq '.dds' } | ForEach-Object { $_.FullName })
    if ($dds.Count) {
        [IO.File]::WriteAllLines($list, [string[]]$dds)
        $ErrorActionPreference = 'Continue'
        & $Texconv -nologo -y -nogpu -m 1 -f R8G8B8A8_UNORM -o $raw -flist $list 2>&1 | Out-Null
        $ErrorActionPreference = 'Stop'
    }
    $r = Test-HdSpecks ([string[]]@($part | ForEach-Object { if ($_.Extension -eq '.dds') { Join-Path $raw $_.Name } else { $_.FullName } }))
    for ($j = 0; $j -lt $part.Count; $j++) {
        if ($r[$j] -eq 1) { $bad[$part[$j].BaseName] = 1 } elseif ($r[$j] -lt 0) { $unread++ }
    }
    [Console]::Out.WriteLine("##progress $($i + $part.Count) $($files.Count) hdcheck HD textures checked")
}
Clear-Folder $raw
"HD check: $($files.Count) pictures in $([int]((Get-Date) - $t0).TotalSeconds) s, $($bad.Count) with wrong dots or blocks$(if ($unread) { ", $unread could not be read (left as they are)" })"
# many could not be read: texconv didn't run (blocked, missing, no space). An error, so the next update looks again
if ($unread -gt $files.Count * 0.01) { throw "$unread of $($files.Count) HD pictures could not be read" }

# 2. make the wrong ones again from the disc, exactly as setup does
$new = Join-Path $work 'new\SLUS-20864\replacements'; $hudNew = Join-Path $work 'hud\SLUS-20864\replacements'
$extra = Join-Path $game 'hd-later-extra.txt'
$again = 0; $out = @()
if ($bad.Count) {
    $bad.Keys | Sort-Object | Select-Object -First 20 | ForEach-Object { "  wrong: $_" }
    try {
        $lines = @(Get-Content -LiteralPath (Join-Path $here 'level-recipe.tsv') -Encoding UTF8 |
            Where-Object { $_ -and -not $_.StartsWith('#') -and $bad.ContainsKey([IO.Path]::GetFileNameWithoutExtension($_.Split("`t")[0])) })
        if ($lines.Count) {
            $sub = Join-Path $work 'recipe.tsv'; [IO.File]::WriteAllLines($sub, [string[]]$lines)
            $one = Join-Path $work '1x'
            & $Python -I (Join-Path $here 'disc-textures.py') (Join-Path $Data 'disc') $sub $one
            if ($LASTEXITCODE) { throw 'the disc textures could not be read' }
            . (Join-Path $hdTex 'esrgan-gpu.ps1')
            $gpu = Get-EsrganGpu -Exe $RealEsrgan -Work $work
            $up = Join-Path $work 'up\SLUS-20864'
            & (Join-Path $hdTex 'upscale-textures.ps1') -Dumps $one -Out (Join-Path $up 'replacements') -MaxVariants 1000000 `
                -Exe $RealEsrgan -Work (Join-Path $work 'upwork') -Gpu $gpu -Progress
            # the HUD-only pack keeps its pictures as PNG
            New-Item -ItemType Directory -Force $hudNew | Out-Null
            $made = @(Get-ChildItem -LiteralPath (Join-Path $up 'replacements') -Filter *.png -File)
            foreach ($m in $made) {
                if (Test-Path -LiteralPath (Join-Path $hud "replacements\$($m.Name)")) { Copy-Item -LiteralPath $m.FullName $hudNew }
            }
            if ($made.Count) { & (Join-Path $hdTex 'make-bc7-pack.ps1') -In $up -Out (Split-Path $new -Parent) -Texconv $Texconv -Progress }
        }
    } catch { "!!! the wrong pictures could not be made again ($($_.Exception.Message)): they are taken out" }

    # 3. the wrong files go; the new ones take their place
    foreach ($n in @($bad.Keys | Sort-Object)) {
        $fresh = @('.dds', '.png' | ForEach-Object { Join-Path $new "$n$_" } | Where-Object { Test-Path -LiteralPath $_ })
        foreach ($pack in $bc7, $hud) {
            foreach ($x in '.dds', '.png') { Remove-Item -LiteralPath (Join-Path $pack "replacements\$n$x") -Force -ErrorAction SilentlyContinue }
        }
        if ($fresh.Count) {
            Copy-Item -LiteralPath $fresh[0] (Join-Path $bc7 'replacements') -Force
            if (Test-Path -LiteralPath (Join-Path $hudNew "$n.png")) { Copy-Item -LiteralPath (Join-Path $hudNew "$n.png") (Join-Path $hud 'replacements') -Force }
            $again++
        } else {
            $out += "$n.png"
            # hd-later leaves an empty file for each texture it handled, so the game wouldn't save it again
            foreach ($pack in $bc7, $hud, $fonts) { Remove-Item -LiteralPath (Join-Path $pack "dumps\$n.png") -Force -ErrorAction SilentlyContinue }
        }
    }
    if ($out.Count) {
        $old = if (Test-Path -LiteralPath $extra) { @(Get-Content -LiteralPath $extra) } else { @() }
        [IO.File]::WriteAllLines($extra, [string[]]@(@($old) + @($out) | Where-Object { $_ } | Sort-Object -Unique))
        $out | Select-Object -First 20 | ForEach-Object { "  taken out: $_" }
    }
}
[IO.Directory]::Delete($work, $true)
"hd-check: $($files.Count - $unread) $($bad.Count) $again $($out.Count)"
