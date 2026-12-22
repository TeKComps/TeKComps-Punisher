# TeKComps (Dec 10, 2026, v1.0.8): check a finished HD pack against the original textures it replaces.
# Every HD picture whose name is also in -Originals is shrunk and compared (hd-compare.ps1). Prints how many are
# right / wrong and writes every result to -Report (CSV, worst first). The pack may hold PNGs or BC7 .dds files
# (the .dds are turned back into PNGs with texconv first). v1.0.12: a picture full of wrong dots or blocks shows as 500.
#   .\check-hd-pack.ps1 -Originals <folder of 1x PNGs> -Pack <...\SLUS-20864\replacements> [-Texconv texconv.exe]
#   make the originals with:  python disc-textures.py <disc folder> level-recipe.tsv <folder>
param([Parameter(Mandatory)][string]$Originals, [Parameter(Mandatory)][string]$Pack, [string]$Texconv = '',
      [string]$Report = '', [double]$Limit = 40, [string]$Work = "$env:TEMP\tek-hd-check")
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'hd-compare.ps1')
if (-not $Report) { $Report = Join-Path (Split-Path $Pack -Parent) 'hd-check.csv' }
$orig = @{}; Get-ChildItem -LiteralPath $Originals -Filter *.png -File | ForEach-Object { $orig[$_.BaseName] = $_.FullName }
$files = @(Get-ChildItem -LiteralPath $Pack -File | Where-Object { $orig.ContainsKey($_.BaseName) -and $_.Extension -in '.png', '.dds' })
"originals: $($orig.Count); HD pictures with an original to compare: $($files.Count)"
$dds = @($files | Where-Object Extension -eq '.dds')
if ($dds.Count) {
    if (-not $Texconv -or -not (Test-Path $Texconv)) { throw 'the pack holds .dds files: give -Texconv' }
    if (Test-Path $Work) { Remove-Item $Work -Recurse -Force }
    New-Item -ItemType Directory -Force $Work | Out-Null
    for ($i = 0; $i -lt $dds.Count; $i += 200) {   # texconv takes many files at once
        $batch = $dds[$i..([Math]::Min($i + 199, $dds.Count - 1))] | ForEach-Object FullName
        & $Texconv -nologo -y -ft png -f R8G8B8A8_UNORM -o $Work @batch | Out-Null
    }
}
$rows = foreach ($f in $files) {
    $hd = if ($f.Extension -eq '.dds') { Join-Path $Work ($f.BaseName + '.png') } else { $f.FullName }
    if (-not (Test-Path $hd)) { [pscustomobject]@{ name = $f.Name; diff = -1 }; continue }
    [pscustomobject]@{ name = $f.Name; diff = [Math]::Round((Compare-HdPicture $orig[$f.BaseName] $hd -Specks), 1) }
}
$rows = @($rows | Sort-Object diff -Descending)
$rows | Export-Csv -NoTypeInformation -Path $Report
$bad = @($rows | Where-Object { $_.diff -gt $Limit }); $unread = @($rows | Where-Object { $_.diff -lt 0 })
$d = @($rows | Where-Object { $_.diff -ge 0 } | ForEach-Object diff | Sort-Object)
if ($d.Count) { "difference (0-255): middle $($d[[int]($d.Count / 2)]), 90% under $($d[[int]($d.Count * 0.9)]), 99% under $($d[[int]($d.Count * 0.99)]), worst $($d[-1])" }
"WRONG (difference over $Limit): $($bad.Count) of $($rows.Count)$(if ($unread.Count) { "; could not read: $($unread.Count)" })"
$bad | Select-Object -First 15 | ForEach-Object { "  $($_.diff)  $($_.name)" }
"report: $Report"
if (Test-Path $Work) { Remove-Item $Work -Recurse -Force }
