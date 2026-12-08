# TeKComps: adds PlayStation button pictures to an HD font atlas (Dec 7, 2026; TeK: "PlayStation symbols for
# PlayStation controllers"). The HD fonts' own PS2 button cells (codes 0xAF-0xBC) hold TeK's keyboard keys, so the
# PlayStation set is drawn into the atlas's empty space below the last row of letters, and a line per button goes to
# <pack>\SLUS-20864\ps-buttons.txt; the game (punisher_overrides.cpp, tek_fontIcons) points the button characters at
# those cells while a PlayStation controller is used. Drawn here (simple shapes and letters, no game art):
#   cross, circle, square, triangle (face buttons, the PlayStation colors on a dark round button),
#   L1 L2 R1 R2 L3 R3 (labels on a dark rounded key), d-pad up / down / right / left (arrows on a dark round button).
#   .\add-ps-buttons.ps1 -Atlas <hd font png> -Json fonts.json -Font interface -Out <png> -List <ps-buttons.txt>
# -List gets this font's lines added (other fonts' lines kept). Units in the list: the game's own atlas pixels.
param([Parameter(Mandatory)][string]$Atlas, [Parameter(Mandatory)][string]$Json, [Parameter(Mandatory)][string]$Font,
      [Parameter(Mandatory)][string]$Out, [Parameter(Mandatory)][string]$List, [int]$Scale = 4,
      [string]$Typeface = (Join-Path $PSScriptRoot 'Barlow-SemiBold.ttf'), [int]$Alpha = 0x77)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$j = (Get-Content $Json -Raw | ConvertFrom-Json).$Font
if (-not $j) { throw "font $Font not in $Json" }
$g0 = $j.glyphs
$rowH = [int]$j.h18
$maxV = ($g0 | Measure-Object v -Maximum).Maximum
$y0 = $maxV + $rowH + 2                           # first free row (game pixels)
$src = [Drawing.Bitmap]::FromFile($Atlas)
$atlasW = $src.Width / $Scale; $atlasH = $src.Height / $Scale
if ($y0 + $rowH -gt $atlasH) { throw "no free row in this atlas ($y0 + $rowH > $atlasH)" }
# cell sizes from the font's own Xbox face button (0x82) and trigger (0x88)
$face = ($g0 | Where-Object code -eq 0x82).width
$key = [math]::Max(($g0 | Where-Object code -eq 0x88).width, $face)
$bmp = New-Object Drawing.Bitmap $src.Width, $src.Height, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
$gr = [Drawing.Graphics]::FromImage($bmp)
$gr.CompositingMode = 'SourceCopy'; $gr.DrawImage($src, 0, 0, $src.Width, $src.Height); $src.Dispose()
$gr.CompositingMode = 'SourceOver'; $gr.SmoothingMode = 'AntiAlias'; $gr.TextRenderingHint = 'AntiAliasGridFit'
$pfc = New-Object Drawing.Text.PrivateFontCollection; $pfc.AddFontFile($Typeface)
$k = $Scale
$a = [math]::Min(255, $Alpha * 2 + 2)   # PCSX2 doubles texture alpha: 0x77 -> ~0xEE
$dark = [Drawing.Color]::FromArgb($a, 34, 34, 38); $rim = [Drawing.Color]::FromArgb($a, 150, 150, 158)
$white = [Drawing.Color]::FromArgb($a, 235, 235, 235)
$cols = @{ cross = [Drawing.Color]::FromArgb($a, 124, 178, 232); circle = [Drawing.Color]::FromArgb($a, 255, 102, 102);
           square = [Drawing.Color]::FromArgb($a, 255, 105, 248); triangle = [Drawing.Color]::FromArgb($a, 64, 226, 160) }
$lines = New-Object System.Collections.Generic.List[string]
$x = 1; $y = $y0
function Next-Cell([int]$w) {
    if ($script:x + $w + 1 -gt $atlasW) { $script:x = 1; $script:y += $rowH + 2 }
    if ($script:y + $rowH -gt $atlasH) { throw 'atlas full' }
    $c = @($script:x, $script:y); $script:x += $w + 2; return $c
}
function Round-Button([float]$cx, [float]$cy, [float]$r) {
    $gr.FillEllipse((New-Object Drawing.SolidBrush $dark), $cx - $r, $cy - $r, 2 * $r, 2 * $r)
    $gr.DrawEllipse((New-Object Drawing.Pen $rim, ([float]($k * 0.6))), $cx - $r, $cy - $r, 2 * $r, 2 * $r)
}
# the button's slot in the game's table order: code 0xAF + i (up, down, right, left, cross, square, triangle, circle,
# L1, L2, L3, R1, R2, R3), as tek_fontIcons' kXbox list
$order = 'up', 'down', 'right', 'left', 'cross', 'square', 'triangle', 'circle', 'L1', 'L2', 'L3', 'R1', 'R2', 'R3'
for ($i = 0; $i -lt 14; $i++) {
    $name = $order[$i]
    $w = if ($name -match '^[LR]') { $key } else { $face }
    $cell = Next-Cell $w
    $px = $cell[0] * $k; $py = $cell[1] * $k; $pw = $w * $k; $ph = $rowH * $k
    $cx = $px + $pw / 2.0; $cy = $py + $ph / 2.0
    $r = [math]::Min($pw, $ph) / 2.0 - $k * 0.8
    $pen = New-Object Drawing.Pen $white, ([float]($k * 1.3)); $pen.StartCap = 'Round'; $pen.EndCap = 'Round'; $pen.LineJoin = 'Round'
    switch -regex ($name) {
        '^(cross|circle|square|triangle)$' {
            Round-Button $cx $cy $r
            $s = $r * 0.52; $p2 = New-Object Drawing.Pen $cols[$name], ([float]($k * 1.4)); $p2.StartCap = 'Round'; $p2.EndCap = 'Round'; $p2.LineJoin = 'Round'
            if ($name -eq 'cross') { $gr.DrawLine($p2, $cx - $s, $cy - $s, $cx + $s, $cy + $s); $gr.DrawLine($p2, $cx - $s, $cy + $s, $cx + $s, $cy - $s) }
            elseif ($name -eq 'circle') { $gr.DrawEllipse($p2, $cx - $s, $cy - $s, 2 * $s, 2 * $s) }
            elseif ($name -eq 'square') { $gr.DrawRectangle($p2, $cx - $s * 0.9, $cy - $s * 0.9, 1.8 * $s, 1.8 * $s) }
            else { $pts = [Drawing.PointF[]]@((New-Object Drawing.PointF $cx, ($cy - $s * 1.05)), (New-Object Drawing.PointF ($cx + $s * 1.05), ($cy + $s * 0.75)), (New-Object Drawing.PointF ($cx - $s * 1.05), ($cy + $s * 0.75))); $gr.DrawPolygon($p2, $pts) }
        }
        '^(up|down|right|left)$' {
            Round-Button $cx $cy $r
            $s = $r * 0.5
            function P([double]$px_, [double]$py_) { New-Object Drawing.PointF ([float]$px_), ([float]$py_) }
            $pts = switch ($name) {
                'up' { [Drawing.PointF[]]@((P $cx ($cy - $s)), (P ($cx + $s) ($cy + $s * 0.6)), (P ($cx - $s) ($cy + $s * 0.6))) }
                'down' { [Drawing.PointF[]]@((P $cx ($cy + $s)), (P ($cx + $s) ($cy - $s * 0.6)), (P ($cx - $s) ($cy - $s * 0.6))) }
                'right' { [Drawing.PointF[]]@((P ($cx + $s) $cy), (P ($cx - $s * 0.6) ($cy - $s)), (P ($cx - $s * 0.6) ($cy + $s))) }
                'left' { [Drawing.PointF[]]@((P ($cx - $s) $cy), (P ($cx + $s * 0.6) ($cy - $s)), (P ($cx + $s * 0.6) ($cy + $s))) }
            }
            $pts = [Drawing.PointF[]]$pts
            $gr.FillPolygon((New-Object Drawing.SolidBrush $white), $pts)
        }
        default {
            $rect = New-Object Drawing.RectangleF ($px + $k * 0.8), ($py + $k * 1.2), ($pw - $k * 1.6), ($ph - $k * 2.4)
            $path = New-Object Drawing.Drawing2D.GraphicsPath; $rr = $rect.Height * 0.35
            $path.AddArc($rect.X, $rect.Y, $rr * 2, $rr * 2, 180, 90); $path.AddArc($rect.Right - $rr * 2, $rect.Y, $rr * 2, $rr * 2, 270, 90)
            $path.AddArc($rect.Right - $rr * 2, $rect.Bottom - $rr * 2, $rr * 2, $rr * 2, 0, 90); $path.AddArc($rect.X, $rect.Bottom - $rr * 2, $rr * 2, $rr * 2, 90, 90); $path.CloseFigure()
            $gr.FillPath((New-Object Drawing.SolidBrush $dark), $path); $gr.DrawPath((New-Object Drawing.Pen $rim, ([float]($k * 0.6))), $path)
            $f = New-Object Drawing.Font $pfc.Families[0], ([float]($rect.Height * 0.62)), ([Drawing.FontStyle]::Regular), ([Drawing.GraphicsUnit]::Pixel)
            $sf = New-Object Drawing.StringFormat; $sf.Alignment = 'Center'; $sf.LineAlignment = 'Center'
            $gr.DrawString($name, $f, (New-Object Drawing.SolidBrush $white), $rect, $sf)
        }
    }
    $lines.Add(('{0} {1} {2} 0x{3:X2} {4} {5} {6} {7}' -f $Font, [int]$j.h14, $rowH, (0xAF + $i), $name, $cell[0], $cell[1], $w))
}
$gr.Dispose()
$tmp = "$Out.tmp.png"; $bmp.Save($tmp, [Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
Move-Item -Force $tmp $Out
$keep = @(); if (Test-Path $List) { $keep = @(Get-Content $List | Where-Object { $_ -notmatch "^$Font " -and $_ -notmatch '^#' }) }
$head = '# TeKComps PlayStation buttons in the HD fonts: font, its VFNT +0x14 and +0x18 values, character, button, u, v, width (game pixels). tools/hd-fonts/add-ps-buttons.ps1'
[IO.File]::WriteAllLines($List, @($head) + $keep + $lines)
"$Font : 14 PlayStation buttons drawn from row $y0 -> $Out"
