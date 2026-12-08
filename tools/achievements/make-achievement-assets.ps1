# TeKComps: makes the achievement pictures and the unlock sound from the player's own game disc (nothing from the
# game goes into git or the installer: this runs on the player's PC).
#
#   .\make-achievement-assets.ps1 -Data <disc>\DATA -Game <game folder>
#
# Pictures: the game's own concept art (DATA\EXTRAS\CONCEPT\*.VPP, PEG textures) for each level, cropped square,
# 256 x 256, to <game>\tekcomps\achievements\<id>.png. Pencil sketches are turned light-on-dark (the NerdyTeK look of
# the menu); painted pictures keep their colors. Sound: the game's own "popup appears" interface sound
# (AUDIO.VPP sys_popup_appear.vse, 22050 Hz: measured against a recording of the game, see the Lessons file) to
# <game>\tekcomps\sounds\achievement.wav. Python (standard library only) does the unpacking.
param(
    [Parameter(Mandatory)] [string]$Data,
    [Parameter(Mandatory)] [string]$Game,
    [string]$Work = (Join-Path $env:TEMP 'tekcomps-achievement-assets'),
    [string]$Python = 'python',
    [int]$Size = 256
)
$ErrorActionPreference = 'Stop'
$tools = Split-Path $PSScriptRoot -Parent
$vppx = Join-Path $tools 'textures\vppx.py'
$peg2png = Join-Path $tools 'textures\peg2png.py'
$vse2wav = Join-Path $tools 'audio\vse2wav.py'

# which concept picture each achievement shows (the level's own art where there is one; else someone from it)
$pictures = [ordered]@{
    level_nycrack = 'crackhouse';     level_chop = 'chopshop';        level_bar = 'wiseguy'
    level_zoo = 'zoo';                level_mort = 'mortuary';        level_mansion = 'gnuccimansion'
    level_harbor = 'harbor';          level_drgboat = 'drugboat';     level_apart = 'spackerdave'
    level_jungle = 'mercenaryisland'; level_fisk = 'fisk';            level_harb2nd = 'russian2'
    level_meat = 'packingplant';      level_stark = 'stark';          level_dclub = 'danceclub'
    level_prison = 'Prison';          all_levels = 'j_punisher';      credits = 'jigsawb'
}

New-Item -ItemType Directory -Force "$Work\peg", "$Work\png", "$Work\audio" | Out-Null
foreach ($v in Get-ChildItem (Join-Path $Data 'EXTRAS\CONCEPT') -Filter *.VPP) { & $Python -I $vppx $v.FullName "$Work\peg" | Out-Null }
& $Python -I $peg2png "$Work\peg" "$Work\png" | Select-Object -Last 1

Add-Type -AssemblyName System.Drawing
if (-not ('TekIconStyle' -as [type])) {
    Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @"
using System; using System.Drawing; using System.Drawing.Imaging; using System.Runtime.InteropServices;
public static class TekIconStyle {
    // true for a pencil sketch: bright and nearly colorless on average
    public static bool IsSketch(Bitmap b) {
        double lum = 0, sat = 0; int n = 0;
        for (int y = 0; y < b.Height; y += 3) for (int x = 0; x < b.Width; x += 3) {
            Color c = b.GetPixel(x, y); int mx = Math.Max(c.R, Math.Max(c.G, c.B)), mn = Math.Min(c.R, Math.Min(c.G, c.B));
            lum += (c.R + c.G + c.B) / 3.0; sat += mx > 0 ? (mx - mn) / (double)mx : 0; n++; }
        return lum / n > 165 && sat / n < 0.10;
    }
    // sketch: dark slate paper, light lines (ink = how dark the original pencil was); every picture: a soft vignette
    public static void Style(Bitmap b, bool sketch) {
        var r = new Rectangle(0, 0, b.Width, b.Height);
        var d = b.LockBits(r, ImageLockMode.ReadWrite, PixelFormat.Format32bppArgb);
        int n = b.Width * b.Height; var px = new int[n]; Marshal.Copy(d.Scan0, px, 0, n);
        double cx = b.Width / 2.0, cy = b.Height / 2.0, rad = Math.Sqrt(cx * cx + cy * cy);
        for (int i = 0; i < n; i++) {
            int x = i % b.Width, y = i / b.Width; uint p = (uint)px[i];
            double R = (p >> 16) & 255, G = (p >> 8) & 255, B = p & 255;
            if (sketch) {
                double ink = Math.Min(1.0, Math.Max(0.0, (235.0 - (R + G + B) / 3.0) / 170.0)); ink = Math.Pow(ink, 0.8);
                R = 0x16 + (0xE6 - 0x16) * ink; G = 0x19 + (0xEC - 0x19) * ink; B = 0x22 + (0xF6 - 0x22) * ink;
            }
            double dd = Math.Sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy)) / rad, v = 1.0 - 0.35 * dd * dd;
            px[i] = (int)(0xFF000000u | ((uint)Math.Min(255, R * v) << 16) | ((uint)Math.Min(255, G * v) << 8) | (uint)Math.Min(255, B * v));
        }
        Marshal.Copy(px, 0, d.Scan0, n); b.UnlockBits(d);
    }
}
"@
}
$out = Join-Path $Game 'tekcomps\achievements'
New-Item -ItemType Directory -Force $out | Out-Null
foreach ($id in $pictures.Keys) {
    $src = Get-ChildItem "$Work\png" -Filter "*__$($pictures[$id]).png" | Select-Object -First 1
    if (-not $src) { "  $id : no picture '$($pictures[$id])' (the drawn badge stays)"; continue }
    $img = [Drawing.Bitmap]::FromFile($src.FullName)
    # square: the middle of a wide picture; the top of a tall one (the face and shoulders)
    if ($img.Width -ge $img.Height) { $side = $img.Height; $sx = [int](($img.Width - $side) / 2); $sy = 0 }
    else { $side = $img.Width; $sx = 0; $sy = [int]($img.Height * 0.04) }
    $tile = New-Object Drawing.Bitmap $Size, $Size, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [Drawing.Graphics]::FromImage($tile)
    $g.InterpolationMode = 'HighQualityBicubic'; $g.PixelOffsetMode = 'HighQuality'; $g.SmoothingMode = 'HighQuality'
    $g.Clear([Drawing.Color]::Black)
    $g.DrawImage($img, (New-Object Drawing.Rectangle 0, 0, $Size, $Size), $sx, $sy, $side, $side, 'Pixel')
    $g.Dispose()
    # scene sketches (wide) go light-on-dark; shaded portrait drawings keep their own look (inverted they read as X-rays)
    $sketch = $img.Width -gt $img.Height -and [TekIconStyle]::IsSketch($img)
    $img.Dispose()
    [TekIconStyle]::Style($tile, $sketch)
    $tile.Save((Join-Path $out "$id.png"), [Drawing.Imaging.ImageFormat]::Png); $tile.Dispose()
    "  $id : $($src.Name)$(if ($sketch) { ' (sketch, light on dark)' })"
}

# the unlock sound
& $Python -I $vppx (Join-Path $Data 'AUDIO.VPP') "$Work\audio" | Out-Null
$sounds = Join-Path $Game 'tekcomps\sounds'
New-Item -ItemType Directory -Force $sounds | Out-Null
& $Python -I $vse2wav "$Work\audio\sys_popup_appear.vse" (Join-Path $sounds 'achievement.wav') 22050
# .NET's delete: Windows PowerShell 5.1's Remove-Item -Recurse fails on a short (8.3) path such as C:\Users\ABCDEF~1
if ([IO.Directory]::Exists($Work)) { [IO.Directory]::Delete($Work, $true) }
"done: $out, $sounds"
