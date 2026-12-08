# TeKComps: redraws one of The Punisher's fonts in HD with a clean modern typeface (Barlow, SIL Open Font License),
# glyph by glyph, into the game's own atlas layout, so it can be loaded as a PCSX2 replacement texture.
#
#   .\make-hd-font.ps1 -Base <atlas.png> -Json fonts.json -Font interface -CapTop 3 -CapBottom 12 -Out <hd.png>
#
# -Base: the picture to start from: either an HD atlas already (TeK's keycap pack, 4x) or the game's own dump (it is
#        enlarged 4x first). The keycaps / button pictures (codes 0x80-0xBF) are kept from it as they are.
# -Json: glyph positions per font (u, v, width, spacing in the game's own pixels) read from game memory
#        (tools\hd-fonts\vfnt.py on a TEK_SNAPSHOT_AT memory snapshot; no game data is kept in the source).
# -CapTop / -CapBottom: where the original's capital letters sit in a cell (measured: interface 3-12, title 1-18).
# Letters a-z are drawn as capitals, as the game's own fonts do. Alpha 0x77 = opaque (PCSX2's 0-128 texture alpha).
param(
    [Parameter(Mandatory)] [string]$Base,
    [Parameter(Mandatory)] [string]$Json,
    [Parameter(Mandatory)] [string]$Font,
    [Parameter(Mandatory)] [double]$CapTop,
    [Parameter(Mandatory)] [double]$CapBottom,
    [Parameter(Mandatory)] [string]$Out,
    [string]$Typeface = (Join-Path $PSScriptRoot 'Barlow-SemiBold.ttf'),
    [int]$Scale = 4,
    [double]$Outline = 0.9,           # dark edge around each letter, in the game's pixels (0 = none)
    [int]$FillAlpha = 0x77,
    [int]$EdgeAlpha = 0x5C,
    [double]$MaxStretch = 1.0,        # over 1: letters drawn up to this much wider, toward the original's ink width
    [double]$LeftBearing = 0.4,       # game pixels before each letter's ink (its dark edge) in the cell
    [double]$Gap = 1.0,               # game pixels between one letter's ink and the next one's
    [double]$SpaceScale = 0.6,        # the space character's new width, times the game's own
    [double]$StemSpace = 0.0,         # extra game pixels beside a straight upright side (I both, L/E/F... left, H/N/U... right):
                                      # with the same small gap, straight sides look closer than round ones (TeK, Dec 5:
                                      # "PROFILE": the I and L too close)
    [switch]$FitAdvance,              # draw letters narrower when needed so ink + gap fit the game's own advance
    [string]$SpacingOut = ''          # the spacing file (the game's letter advances to use with these letters)
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$j = (Get-Content $Json -Raw | ConvertFrom-Json).$Font
if (-not $j) { throw "font $Font not in $Json" }

$src = [Drawing.Bitmap]::FromFile($Base)
$W = $src.Width; $H = $src.Height
$k = $Scale
if ($W -le 512) { $W *= $Scale; $H *= $Scale } # the game's own dump: enlarge (the kept parts are its button pictures)
$bmp = New-Object Drawing.Bitmap $W, $H, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
$g = [Drawing.Graphics]::FromImage($bmp)
$g.CompositingMode = 'SourceCopy'
$g.InterpolationMode = if ($src.Width -le 512) { 'HighQualityBicubic' } else { 'NearestNeighbor' }
$g.PixelOffsetMode = 'Half'
$g.DrawImage($src, 0, 0, $W, $H)
$src.Dispose()

$pfc = New-Object Drawing.Text.PrivateFontCollection
$pfc.AddFontFile($Typeface)
$family = $pfc.Families[0]
$style = [Drawing.FontStyle]::Regular

function Get-GlyphPath([string]$text) {
    $p = New-Object Drawing.Drawing2D.GraphicsPath
    $p.AddString($text, $family, [int]$style, 100.0, (New-Object Drawing.PointF 0, 0), [Drawing.StringFormat]::GenericTypographic)
    return $p
}
# the capital H gives the scale and the baseline: its top and bottom go to CapTop / CapBottom+1 (x Scale)
$hp = Get-GlyphPath 'H'; $hb = $hp.GetBounds(); $hp.Dispose()
$capPx = ($CapBottom + 1 - $CapTop) * $k
$sy = $capPx / $hb.Height
$baseline = ($CapBottom + 1) * $k
$hBottom = $hb.Bottom

# the letters are drawn at full strength on their own layer, then copied into the atlas with the alpha scaled to the
# PS2 range (GDI+ blending would otherwise go past 0x80)
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @"
using System; using System.Drawing; using System.Drawing.Imaging; using System.Runtime.InteropServices;
public static class TekFontMerge {
    public static void Merge(Bitmap atlas, Bitmap layer, int[] rects, int alphaMax) {
        var r = new Rectangle(0, 0, atlas.Width, atlas.Height);
        var a = atlas.LockBits(r, ImageLockMode.ReadWrite, PixelFormat.Format32bppArgb);
        var l = layer.LockBits(r, ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
        int n = atlas.Width * atlas.Height; var pa = new int[n]; var pl = new int[n];
        Marshal.Copy(a.Scan0, pa, 0, n); Marshal.Copy(l.Scan0, pl, 0, n);
        for (int k = 0; k + 3 < rects.Length; k += 4)
            for (int y = Math.Max(0, rects[k+1]); y < Math.Min(atlas.Height, rects[k+1] + rects[k+3]); y++)
                for (int x = Math.Max(0, rects[k]); x < Math.Min(atlas.Width, rects[k] + rects[k+2]); x++) {
                    int i = y * atlas.Width + x; uint p = (uint)pl[i]; uint al = p >> 24;
                    uint na = (uint)((al * (uint)alphaMax + 127) / 255);
                    pa[i] = (int)((na << 24) | (p & 0xFFFFFF));
                }
        Marshal.Copy(pa, 0, a.Scan0, n); atlas.UnlockBits(a); layer.UnlockBits(l);
    }
    // the columns of a cell that hold ink (alpha over a threshold): {left, right + 1}, or {-1, -1} when empty
    public static int[] InkSpan(Bitmap bmp, int x0, int y0, int w, int h, int threshold) {
        var r = new Rectangle(0, 0, bmp.Width, bmp.Height);
        var d = bmp.LockBits(r, ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
        int n = bmp.Width * bmp.Height; var px = new int[n]; Marshal.Copy(d.Scan0, px, 0, n); bmp.UnlockBits(d);
        int left = -1, right = -1;
        for (int x = Math.Max(0, x0); x < Math.Min(bmp.Width, x0 + w); x++)
            for (int y = Math.Max(0, y0); y < Math.Min(bmp.Height, y0 + h); y++)
                if ((((uint)px[y * bmp.Width + x]) >> 24) > threshold) { if (left < 0) left = x; right = x + 1; break; }
        return new int[] { left, right };
    }
}
"@
# where the original letters' ink sits in each cell (the base picture before anything is redrawn), so the new letters
# take the same width: the game spaces letters by the original's widths, so a narrower letter leaves gaps
$inkOf = @{}
foreach ($gl in $j.glyphs) {
    if ($gl.width -le 0) { continue }
    $span = [TekFontMerge]::InkSpan($bmp, [int]($gl.u * $k), [int]($gl.v * $k), [int]($gl.width * $k), [int]($j.h18 * $k), 0x18)
    if ($span[0] -ge 0) { $inkOf[[int]$gl.code] = $span }
}
$layer = New-Object Drawing.Bitmap $W, $H, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
$atlasG = $g
$g = [Drawing.Graphics]::FromImage($layer)
$g.Clear([Drawing.Color]::FromArgb(0, 0, 0, 0))
$rects = New-Object System.Collections.Generic.List[int]
$clear = New-Object Drawing.SolidBrush ([Drawing.Color]::FromArgb(0, 0, 0, 0))
$g.SmoothingMode = 'AntiAlias'
$fill = New-Object Drawing.SolidBrush ([Drawing.Color]::FromArgb(255, 0xFA, 0xFA, 0xFA))
$edge = New-Object Drawing.Pen ([Drawing.Color]::FromArgb([int](255 * $EdgeAlpha / $FillAlpha), 0, 0, 0)), ([single]($Outline * 2 * $k))
$edge.LineJoin = 'Round'
$done = 0
$advance = @{}
foreach ($gl in $j.glyphs) {
    $code = [int]$gl.code
    $isLetterOrSign = ($code -ge 0x21 -and $code -le 0x7E) -or ($code -ge 0xC0 -and $code -le 0xFF)
    if (-not $isLetterOrSign -or $gl.width -le 0) { continue }
    $ch = [string][char]$code
    if ($code -ge 0x61 -and $code -le 0x7A) { $ch = $ch.ToUpperInvariant() }      # a-z: capitals, like the game
    if ($code -ge 0xE0 -and $code -ne 0xF7 -and $code -ne 0xFF) { $ch = $ch.ToUpperInvariant() } # accented small: capitals
    $cx = $gl.u * $k; $cy = $gl.v * $k; $cw = $gl.width * $k; $ch_ = $j.h18 * $k
    $rects.Add([int]$cx); $rects.Add([int]$cy); $rects.Add([int]$cw); $rects.Add([int]$ch_)
    $p = Get-GlyphPath $ch
    $b = $p.GetBounds()
    if ($b.Width -le 0) { $p.Dispose(); continue }
    # a letter taller than its cell (an accent over a capital): smaller, on the same baseline, so the accent shows
    $gsy = $sy
    $topLimit = 0.4 * $k + $Outline * $k
    if ($hBottom - $b.Top -gt 0 -and $baseline - ($hBottom - $b.Top) * $sy -lt $topLimit) { $gsy = ($baseline - $topLimit) / ($hBottom - $b.Top) }
    # width: the typeface's own shape (stretched toward the original's ink width only with -MaxStretch over 1), never
    # past the cell
    $natural = $b.Width * $gsy
    $sx = $gsy
    $ink = $inkOf[$code]
    if ($ink -and $MaxStretch -gt 1.0) {
        $target = ($ink[1] - $ink[0]) - $Outline * $k
        if ($target -gt 0) { $sx = $gsy * [math]::Min($MaxStretch, [math]::Max(1.0, $target / $natural)) }
    }
    $room = [math]::Max(1.0 * $k, $cw - ($Outline * 2 + $LeftBearing) * $k)
    if ($b.Width * $sx -gt $room) { $sx = $room / $b.Width }
    # left-aligned: the ink (with its dark edge) starts $LeftBearing game pixels into the cell, the same for every
    # letter, so the game's spacing can be set from each letter's width (the spacing file below)
    $up = $ch.ToUpperInvariant()
    $stemL = if ('BDEFHIKLMNPRU'.Contains($up)) { $StemSpace } else { 0.0 }
    $stemR = if ('HIJMNU'.Contains($up)) { $StemSpace } else { 0.0 }
    # -FitAdvance: a letter that would not fit the game's own advance with its gap is drawn narrower (the title font's
    # letters want ~15 px but the game gives 13-14, so they touched the next one)
    if ($FitAdvance) {
        $maxInk = [double]$gl.spacing - $LeftBearing - $stemL - $Gap - $stemR - 2 * $Outline
        if ($maxInk -gt 0.5 -and ($b.Width * $sx) / $k -gt $maxInk) { $sx = $maxInk * $k / $b.Width }
    }
    $left = $cx + ($LeftBearing + $stemL + $Outline) * $k
    $inkWidth = ($b.Width * $sx) / $k + 2 * $Outline
    $advance[$code] = $LeftBearing + $stemL + $inkWidth + $Gap + $stemR
    $m = New-Object Drawing.Drawing2D.Matrix
    $m.Translate([single]$left, [single]($cy + $baseline))
    $m.Scale([single]$sx, [single]$gsy)
    $m.Translate([single](-$b.Left), [single](-$hBottom))
    $p.Transform($m)
    $g.SetClip((New-Object Drawing.RectangleF $cx, $cy, $cw, $ch_))
    $g.CompositingMode = 'SourceOver'
    if ($Outline -gt 0) { $g.DrawPath($edge, $p) }
    $g.FillPath($fill, $p)
    $g.ResetClip()
    $p.Dispose(); $m.Dispose()
    $done++
}
$g.Dispose(); $atlasG.Dispose()
[TekFontMerge]::Merge($bmp, $layer, $rects.ToArray(), $FillAlpha)
$layer.Dispose()
$bmp.Save($Out, [Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose()
"$Font : $done glyphs redrawn -> $Out ($W x $H)"

# The spacing file: the game's own advance for every character and the new one (whole game pixels, rounded up),
# for the game (punisher_overrides.cpp tek_fontSpacing) to put in the font's table in memory while these letters
# are loaded. Digits all take the widest digit's width (numbers that count don't jiggle); the space is narrower;
# characters not redrawn (key prompts, icons) keep theirs. One block per font; the game matches a font by its
# character count, heights and its own advances.
if ($SpacingOut) {
    $digits = (48..57 | Where-Object { $advance.ContainsKey($_) } | ForEach-Object { $advance[$_] } | Measure-Object -Maximum).Maximum
    $orig = @(); $new = @()
    foreach ($gl in $j.glyphs) {
        $c = [int]$gl.code; $o = [int]$gl.spacing; $n = $o
        if ($c -ge 48 -and $c -le 57 -and $digits) { $n = [int][math]::Ceiling($digits - 0.05) }
        elseif ($advance.ContainsKey($c)) { $n = [int][math]::Ceiling($advance[$c] - 0.05) }
        elseif ($c -eq 32) { $n = [int][math]::Max(2, [math]::Round($o * $SpaceScale)) }
        if ($env:TEK_FONT_REPORT -and $env:TEK_FONT_REPORT.Contains([string][char]$c)) {
            "  {0}: game {1}, wanted {2:0.00}, used {3}" -f [char]$c, $o, $advance[$c], [math]::Max(1, [math]::Min($o, $n))
        }
        $orig += $o; $new += [math]::Max(1, [math]::Min($o, $n))
    }
    $block = "font $Font count $($j.glyphs.Count) h14 $($j.h14) h18 $($j.h18)`r`norig $($orig -join ' ')`r`nnew $($new -join ' ')`r`n"
    $kept = @()
    if (Test-Path $SpacingOut) {
        $lines = Get-Content $SpacingOut
        for ($i = 0; $i -lt $lines.Count; $i++) { if ($lines[$i] -like "font $Font *") { $i += 2; continue }; $kept += $lines[$i] }
    }
    $text = (($kept | Where-Object { $_ -ne '' }) -join "`r`n")
    if ($text) { $text += "`r`n" }
    [IO.File]::WriteAllText($SpacingOut, $text + $block)
    "spacing -> $SpacingOut (letters $([math]::Round((($orig | Measure-Object -Sum).Sum - ($new | Measure-Object -Sum).Sum) / $orig.Count, 2)) px tighter on average)"
}
