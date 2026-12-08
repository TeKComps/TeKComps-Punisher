param([string]$Dir, [string]$Out, [string]$Filter = 'tekraw-*', [int]$Last = 12, [int]$Cols = 4)
Add-Type -AssemblyName System.Drawing
$files = Get-ChildItem $Dir -Filter $Filter | Sort-Object Name | Select-Object -Last $Last
$w = 480; $h = 336; $rows = [Math]::Ceiling($files.Count / $Cols)
$img = New-Object System.Drawing.Bitmap ($w * $Cols), ($h * $rows)
$g = [System.Drawing.Graphics]::FromImage($img); $g.Clear([System.Drawing.Color]::Black)
$font = New-Object System.Drawing.Font 'Arial', 14
$i = 0
foreach ($f in $files) {
  $src = [System.Drawing.Image]::FromFile($f.FullName)
  $x = ($i % $Cols) * $w; $y = [Math]::Floor($i / $Cols) * $h
  $g.DrawImage($src, $x, $y, $w, $h); $src.Dispose()
  $g.DrawString(("{0} {1:HH:mm:ss}" -f $f.Name, $f.LastWriteTime), $font, [System.Drawing.Brushes]::Yellow, $x + 4, $y + 4)
  $i++
}
$img.Save($Out); $g.Dispose(); $img.Dispose()
