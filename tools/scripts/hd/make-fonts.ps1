# TeKComps: the HD fonts with the PC key pictures, made on the player's PC (v1.0.5, Dec 9, 2026).
# The game's two font sheets come from the player's own disc (DATA\MISC.VPP, fonts.peg), enlarged 4x; our parts are
# then laid over them: the letters redrawn in Barlow (SIL OFL), the keyboard and mouse key pictures and the
# PlayStation buttons (tools\hd-fonts). Those parts ship as <name>-ours.png + <name>-mask.png (white = ours) and hold
# no game pixels; everything else in the sheet (the Xbox buttons, the triggers, a few symbols) is the game's own.
#   .\make-fonts.ps1 -Disc <disc folder> -Out <pack>\SLUS-20864 -Python <python.exe> -Work <scratch folder>
#   -OrigOut <pack>\SLUS-20864: also the plain-look pack (game	extures, used when HD textures are off): the game's
#   own sheets with our key pictures and letters (<name>-orig-ours.png / -orig-mask.png), no spacing change
#   -BaseOnly: only write the enlarged game sheets to -Work (used once by the developer to make the masks)
param([Parameter(Mandatory)][string]$Disc, [string]$Out = '', [string]$OrigOut = '', [Parameter(Mandatory)][string]$Python,
      [Parameter(Mandatory)][string]$Work, [string]$Assets = '', [switch]$BaseOnly)
$ErrorActionPreference = 'Stop'
if (-not $Assets) { $Assets = Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) 'fonts' }
Add-Type -AssemblyName System.Drawing
$scripts = Split-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) -Parent                      # tools\scripts
$tex = Join-Path $scripts 'textures'                             # the package: tools\scripts\textures
if (-not (Test-Path (Join-Path $tex 'vppx.py'))) { $tex = Join-Path (Split-Path $scripts -Parent) 'textures' } # the source: tools\textures
$vppx = Join-Path $tex 'vppx.py'
$peg2png = Join-Path $tex 'peg2png.py'
# the two sheets: the game's name in fonts.peg -> the PCSX2 replacement name
$sheets = [ordered]@{ 'fonts__interface' = 'c73d9f1d24509ab8-cefdf1868817e937-00002213'
                      'fonts__title'     = 'b6c8352d998b881d-12fa92051d160d7f-00002613' }
New-Item -ItemType Directory -Force $Work | Out-Null
$misc = Join-Path $Work 'misc'; $dec = Join-Path $Work 'fonts'
& $Python -I $vppx (Join-Path $Disc 'DATA\MISC.VPP') $misc | Out-Null
if ($LASTEXITCODE) { throw 'MISC.VPP could not be read' }
& $Python -I $peg2png (Join-Path $misc 'fonts.peg') $dec | Out-Null
if ($LASTEXITCODE) { throw 'fonts.peg could not be read' }

Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System; using System.Drawing; using System.Drawing.Imaging; using System.Runtime.InteropServices;
public static class TekFontCompose {
    static int[] Read(Bitmap b) {
        var d = b.LockBits(new Rectangle(0, 0, b.Width, b.Height), ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
        var px = new int[b.Width * b.Height]; Marshal.Copy(d.Scan0, px, 0, px.Length); b.UnlockBits(d); return px;
    }
    // base (the game's, enlarged) where the mask is black, ours where it is white
    public static Bitmap Compose(Bitmap baseImg, Bitmap ours, Bitmap mask) {
        int w = baseImg.Width, h = baseImg.Height;
        if (ours.Width != w || ours.Height != h || mask.Width != w || mask.Height != h) throw new Exception("size");
        int[] a = Read(baseImg), o = Read(ours), m = Read(mask);
        // the decoder doubles the PS2's alpha (0x80 = solid -> 255); replacement pictures keep the PS2's own
        for (int i = 0; i < a.Length; i++) {
            if ((m[i] & 0xFF) >= 128) { a[i] = o[i]; continue; }
            uint p = (uint)a[i]; uint al = ((p >> 24) + 1) >> 1;
            a[i] = (int)((p & 0x00FFFFFFu) | (al << 24));
        }
        var outb = new Bitmap(w, h, PixelFormat.Format32bppArgb);
        var d = outb.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.WriteOnly, PixelFormat.Format32bppArgb);
        Marshal.Copy(a, 0, d.Scan0, a.Length); outb.UnlockBits(d); return outb;
    }
}
'@

function Enlarge([string]$file) {
    $src = [Drawing.Bitmap]::FromFile($file)
    $big = New-Object Drawing.Bitmap ($src.Width * 4), ($src.Height * 4), ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [Drawing.Graphics]::FromImage($big)
    $g.CompositingMode = 'SourceCopy'; $g.InterpolationMode = 'HighQualityBicubic'; $g.PixelOffsetMode = 'Half'
    $attr = New-Object Drawing.Imaging.ImageAttributes; $attr.SetWrapMode('TileFlipXY')
    $g.DrawImage($src, (New-Object Drawing.Rectangle 0, 0, $big.Width, $big.Height), 0, 0, $src.Width, $src.Height, 'Pixel', $attr)
    $g.Dispose(); $src.Dispose(); return $big
}

$rep = if ($Out) { Join-Path $Out 'replacements' } else { '' }
if ($rep) { New-Item -ItemType Directory -Force $rep | Out-Null }
foreach ($name in $sheets.Keys) {
    $file = Join-Path $dec "fonts__$($name -replace '^fonts__','').png"
    if (-not (Test-Path $file)) { $file = Join-Path $dec "$name.png" }
    if (-not (Test-Path $file)) { throw "$name not found in fonts.peg" }
    $big = Enlarge $file
    if ($BaseOnly) { $big.Save((Join-Path $Work "$name-base.png"), [Drawing.Imaging.ImageFormat]::Png); $big.Dispose(); continue }
    $ours = [Drawing.Bitmap]::FromFile((Join-Path $Assets "$name-ours.png"))
    $mask = [Drawing.Bitmap]::FromFile((Join-Path $Assets "$name-mask.png"))
    $res = [TekFontCompose]::Compose($big, $ours, $mask)
    $res.Save((Join-Path $rep "$($sheets[$name]).png"), [Drawing.Imaging.ImageFormat]::Png)
    $res.Dispose(); $ours.Dispose(); $mask.Dispose()
    if ($OrigOut) {
        $orep = Join-Path $OrigOut 'replacements'; New-Item -ItemType Directory -Force $orep | Out-Null
        $ours = [Drawing.Bitmap]::FromFile((Join-Path $Assets "$name-orig-ours.png"))
        $mask = [Drawing.Bitmap]::FromFile((Join-Path $Assets "$name-orig-mask.png"))
        $res = [TekFontCompose]::Compose($big, $ours, $mask)
        $res.Save((Join-Path $orep "$($sheets[$name]).png"), [Drawing.Imaging.ImageFormat]::Png)
        $res.Dispose(); $ours.Dispose(); $mask.Dispose()
    }
    $big.Dispose()
}
if (-not $BaseOnly) {
    Copy-Item (Join-Path $Assets 'ps-buttons.txt') (Join-Path $Out 'ps-buttons.txt') -Force
    # font-spacing.txt: our new widths + each font's own widths read from the disc's .vf2 (the game uses them to
    # recognize the font in memory); only the new ones ship
    $lines = New-Object System.Collections.Generic.List[string]
    foreach ($l in Get-Content (Join-Path $Assets 'font-spacing-new.txt')) {
        if ($l.StartsWith('#')) { continue }
        if ($l.StartsWith('disc ')) {
            $p = $l.Split(' '); $vf = [IO.File]::ReadAllBytes((Join-Path $misc $p[1])); $at = [Convert]::ToInt32($p[2], 16)
            $count = [BitConverter]::ToInt32($vf, 0x0C)
            $w = for ($i = 0; $i -lt $count; $i++) { [BitConverter]::ToInt32($vf, $at + 16 * $i) }
            $lines.Add('orig ' + ($w -join ' ')); continue
        }
        $lines.Add($l)
    }
    [IO.File]::WriteAllLines((Join-Path $Out 'font-spacing.txt'), $lines)
    'fonts: 2 sheets made' + $(if ($OrigOut) { ' (and the plain-look pack)' } else { '' })
}
