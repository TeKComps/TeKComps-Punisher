# TeKComps v1.0.11 (Dec 15, 2026): release check for the HD level texture recipe (tools\scripts\hd\level-recipe.tsv).
# v1.0.10 shipped 260 recipe lines that made the wrong picture (the black "D/U" shapes on the first mission's road):
# setup's own check compares each HD picture with the 1x picture the recipe made, so a wrong recipe line passes it.
# This compares the 1x picture each recipe line makes from the disc with TeK's own HD pack (the pictures the game really
# shows, saved by PCSX2), color AND see-through parts (hd-compare.ps1). Every line over -Limit is listed; exit 1 if any.
# recipe-checked-ok.txt: lines over the limit that were checked right in the game (byte-equal HD picture).
# v1.0.11 (later, Dec 15): check-recipe-hash.py now proves most lines from PCSX2's own hashes (no dev pack needed); this
# check is kept for the ~40 lines it can't tell: release_check.py passes them with -Names (a file, one name per line).
# "=page" lines are always skipped: the rest of their page is leftover video memory, so TeK's pack differs there by
# nature (their palette is proven by the hash check, and their visible part was compared with the dev pack, Fable).
#   .\check-recipe.ps1 -Disc <folder with the disc files> -DevPack <...\textures-hd\SLUS-20864\replacements> [-Python python]
#                      [-Names <file>]
param([Parameter(Mandatory)][string]$Disc, [Parameter(Mandatory)][string]$DevPack, [string]$Python = 'python',
      [double]$Limit = 16, [string]$Work = "$env:TEMP\tek-check-recipe", [string]$Recipe = '',
      [string]$CheckedOk = '', [string]$Names = '')
$ErrorActionPreference = 'Stop'
if (-not $CheckedOk) { $CheckedOk = Join-Path $PSScriptRoot 'recipe-checked-ok.txt' }   # ($PSScriptRoot is empty in a param default in PS 5.1)
. (Join-Path $PSScriptRoot 'hd-compare.ps1')
$hd = Join-Path (Split-Path $PSScriptRoot -Parent) 'scripts\hd'
# .NET, not Remove-Item: Remove-Item -Recurse failed on a short (8.3) TEMP path ("C:\Users\TEKX~1 does not exist")
if ([IO.Directory]::Exists($Work)) { [IO.Directory]::Delete($Work, $true) }
$one = New-Item -ItemType Directory -Force (Join-Path $Work '1x')
if (-not $Recipe) { $Recipe = Join-Path $hd 'level-recipe.tsv' }
$ok = @{}; if (Test-Path -LiteralPath $CheckedOk) { foreach ($l in Get-Content -LiteralPath $CheckedOk) { if ($l -and -not $l.StartsWith('#')) { $ok[$l.Trim()] = 1 } } }
$only = $null
if ($Names) { $only = @{}; foreach ($l in Get-Content -LiteralPath $Names) { if ($l.Trim()) { $only[$l.Trim()] = 1 } } }
# the lines to check (no =page; only -Names when given), as a recipe of their own
$lines = New-Object Collections.Generic.List[string]; $page = 0
foreach ($l in Get-Content -LiteralPath $Recipe -Encoding UTF8) {
    if (-not $l.Trim() -or $l.StartsWith('#')) { continue }
    $p = $l.Split("`t")
    if ($p.Count -gt 1 -and $p[1] -eq '=page') { $page++; continue }
    if ($only -and -not $only.ContainsKey($p[0])) { continue }
    $lines.Add($l)
}
$sub = Join-Path $Work 'recipe.tsv'
[IO.File]::WriteAllLines($sub, [string[]]$lines)
$n = 0; $missing = 0; $bad = @()
if ($lines.Count) {
    & $Python -I (Join-Path $hd 'disc-textures.py') $Disc $sub $one.FullName | Out-Null
    if ($LASTEXITCODE) { throw 'disc-textures.py failed' }
    foreach ($f in Get-ChildItem $one -Filter *.png) {
        $dev = Join-Path $DevPack $f.Name
        if (-not (Test-Path -LiteralPath $dev)) { $missing++; continue }
        $n++
        $d = Compare-HdPicture $f.FullName $dev
        if ($d -gt $Limit -and -not $ok.ContainsKey($f.Name)) { $bad += [pscustomobject]@{ Name = $f.Name; Diff = [Math]::Round($d, 1) } }
    }
}
[IO.Directory]::Delete($Work, $true)
"recipe check: $n lines compared with the dev pack ($missing not in it, $page =page lines skipped), $($bad.Count) over $Limit"
$bad | Sort-Object Diff -Descending | ForEach-Object { "  WRONG: $($_.Name) (difference $($_.Diff))" }
if ($bad.Count) { exit 1 }
