# TeKComps (v1.0.5, Dec 9, 2026 night): the rest of TeK's HD pictures, made on the player's PC after a game session.
# About 900 of TeK's HD pictures can't be made from the disc (PCSX2 saved them together with leftover video memory, or
# they are HUD sheets the game builds while it runs). Their names are in game\hd-later.txt (written by setup; a line
# "<name><TAB>hud" also belongs to the HUD-only pack). While the game runs with the HD look, PCSX2 saves each texture
# the first time it shows (...\SLUS-20864\dumps); when the game closes it starts hd-later.cmd, which runs this:
#   - the saved pictures on the list are upscaled exactly like TeK's (upscale-textures.ps1, Real-ESRGAN), made BC7
#     (make-bc7-pack.ps1, texconv) into game\textures-hd-bc7; the HUD ones stay PNG and also go into game\textures-hud
#   - every saved picture is then emptied (0 bytes, the name kept) so PCSX2 doesn't save it again
# One at a time (hd-later.lock). The new pictures show from the next start.
#   .\hd-later.ps1 -Game <data>\game -RealEsrgan <exe> -Texconv <exe>
param([Parameter(Mandatory)][string]$Game, [Parameter(Mandatory)][string]$RealEsrgan, [Parameter(Mandatory)][string]$Texconv)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$scripts = Split-Path $here -Parent
$hdTex = Join-Path $scripts 'hd-textures'                                   # the package: tools\scripts\hd-textures
if (-not (Test-Path (Join-Path $hdTex 'upscale-textures.ps1'))) { $hdTex = Join-Path (Split-Path $scripts -Parent) 'hd-textures' }
"[hd-later] $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') start"

$lockFile = Join-Path $Game 'hd-later.lock'
try { $lock = [IO.File]::Open($lockFile, 'OpenOrCreate', 'ReadWrite', 'None') } catch { '[hd-later] another HD step is running'; exit 0 }
try {
    $names = @{}; $hudNames = @{}
    foreach ($l in Get-Content -LiteralPath (Join-Path $Game 'hd-later.txt')) {
        if (-not $l -or $l.StartsWith('#')) { continue }
        $p = $l.Split("`t"); $names[$p[0]] = $true
        if ($p.Count -gt 1 -and $p[1] -eq 'hud') { $hudNames[$p[0]] = $true }
    }
    # v1.0.11: the names setup's HD step had to leave out (the graphics card stopped on them) are tried again here
    $extra = Join-Path $Game 'hd-later-extra.txt'
    if (Test-Path -LiteralPath $extra) { foreach ($l in Get-Content -LiteralPath $extra) { if ($l) { $names[$l.Trim()] = $true } } }
    $bc7 = Join-Path $Game 'textures-hd-bc7\SLUS-20864'
    $hud = Join-Path $Game 'textures-hud\SLUS-20864'
    $work = Join-Path $Game 'hd-later-work'
    if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
    $in = Join-Path $work '1x'; New-Item -ItemType Directory -Force $in | Out-Null
    $new = 0; $seen = 0
    foreach ($pack in $bc7, $hud, (Join-Path $Game 'textures-hd\SLUS-20864')) {
        $dumps = Join-Path $pack 'dumps'
        if (-not (Test-Path -LiteralPath $dumps)) { continue }
        foreach ($f in Get-ChildItem -LiteralPath $dumps -Filter *.png -File) {
            if ($f.Length -eq 0) { continue }
            $seen++
            $done = (Test-Path -LiteralPath (Join-Path $bc7 "replacements\$($f.Name)")) -or
                    (Test-Path -LiteralPath (Join-Path $bc7 ("replacements\" + [IO.Path]::ChangeExtension($f.Name, '.dds'))))
            if ($names.ContainsKey($f.Name) -and -not $done -and -not (Test-Path -LiteralPath (Join-Path $in $f.Name))) {
                Copy-Item -LiteralPath $f.FullName $in; $new++
            }
            [IO.File]::WriteAllBytes($f.FullName, [byte[]]@())   # handled: PCSX2 won't save it again
        }
    }
    "[hd-later] saved pictures: $seen, on the HD list and new: $new"
    if ($new -gt 0) {
        $up = Join-Path $work 'up\SLUS-20864'
        . (Join-Path $hdTex 'esrgan-gpu.ps1')
        $gpu = Get-EsrganGpu -Exe $RealEsrgan -Work $work
        & (Join-Path $hdTex 'upscale-textures.ps1') -Dumps $in -Out (Join-Path $up 'replacements') -MaxVariants 1000000 `
            -Exe $RealEsrgan -Work (Join-Path $work 'upwork') -Gpu $gpu
        $made = @(Get-ChildItem -LiteralPath (Join-Path $up 'replacements') -Filter *.png -File)
        # the HUD ones: PNG (sharp), in both packs
        $hudUp = Join-Path $work 'hud\SLUS-20864\replacements'; New-Item -ItemType Directory -Force $hudUp | Out-Null
        foreach ($m in $made) { if ($hudNames.ContainsKey($m.Name)) { Copy-Item -LiteralPath $m.FullName $hudUp } }
        if (Test-Path -LiteralPath $bc7) {
            $out = Join-Path $work 'bc7\SLUS-20864'
            & (Join-Path $hdTex 'make-bc7-pack.ps1') -In $up -Out $out -Texconv $Texconv -KeepPngFrom (Split-Path $hudUp -Parent)
            New-Item -ItemType Directory -Force (Join-Path $bc7 'replacements') | Out-Null
            Get-ChildItem -LiteralPath (Join-Path $out 'replacements') -File | Copy-Item -Destination (Join-Path $bc7 'replacements') -Force
        }
        if (Test-Path -LiteralPath $hud) {
            New-Item -ItemType Directory -Force (Join-Path $hud 'replacements') | Out-Null
            Get-ChildItem -LiteralPath $hudUp -File | Copy-Item -Destination (Join-Path $hud 'replacements') -Force
        }
        "[hd-later] made $($made.Count) HD pictures (they show from the next start)"
    }
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
} finally {
    $lock.Close(); Remove-Item -LiteralPath $lockFile -Force -ErrorAction SilentlyContinue
}
"[hd-later] $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') done"
