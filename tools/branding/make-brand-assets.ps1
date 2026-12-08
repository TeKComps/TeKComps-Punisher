# TeKComps branding: makes the logo pictures and the intro sound the game uses, from TeK's own logo.
#   source: assets\brand\tek-logo-source.png (TeK's glitch "TEK", 256x256, the exe icon / NerdyTeK Music\Media\tek_icon.png)
#   writes assets\brand\:
#     tek-logo-1024.png  the logo 4x (high-quality bicubic + a light unsharp mask; an upscale, not a redraw)
#     tek-mark-512.png   the letters only, the dark background turned see-through (for corners, over the game)
#     tek-tile-256.png   the logo as a rounded tile (menus, achievement toasts)
#     intro.wav          a soft 1.6 s sound for the intro (made here from sine waves and noise: no one else's sound)
# Then copies them to the game folder's tekcomps\brand\ when -GameDir is given.
#   powershell -ExecutionPolicy Bypass -File tools\branding\make-brand-assets.ps1 [-GameDir <folder with the exe>]
param([string]$GameDir = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$brand = Join-Path $root 'assets\brand'
$src = Join-Path $brand 'tek-logo-source.png'
if (-not (Test-Path $src)) { throw "missing $src" }

Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;

public static class TekBrand
{
    static byte[] Bytes(Bitmap b, out BitmapData d)
    {
        d = b.LockBits(new Rectangle(0, 0, b.Width, b.Height), ImageLockMode.ReadWrite, PixelFormat.Format32bppArgb);
        byte[] px = new byte[d.Stride * b.Height];
        Marshal.Copy(d.Scan0, px, 0, px.Length);
        return px;
    }
    static void Put(Bitmap b, BitmapData d, byte[] px) { Marshal.Copy(px, 0, d.Scan0, px.Length); b.UnlockBits(d); }

    public static Bitmap Resize(Image src, int w, int h)
    {
        var dst = new Bitmap(w, h, PixelFormat.Format32bppArgb);
        using (var g = Graphics.FromImage(dst))
        using (var ia = new ImageAttributes())
        {
            ia.SetWrapMode(WrapMode.TileFlipXY); // no dark seam at the edges
            g.CompositingMode = CompositingMode.SourceCopy;
            g.InterpolationMode = InterpolationMode.HighQualityBicubic;
            g.PixelOffsetMode = PixelOffsetMode.HighQuality;
            g.SmoothingMode = SmoothingMode.HighQuality;
            g.DrawImage(src, new Rectangle(0, 0, w, h), 0, 0, src.Width, src.Height, GraphicsUnit.Pixel, ia);
        }
        return dst;
    }

    // unsharp mask: out = in + amount * (in - blur(in)), box blur of the given radius done twice (close to a gaussian)
    public static void Sharpen(Bitmap b, int radius, float amount)
    {
        BitmapData d; byte[] px = Bytes(b, out d);
        int w = b.Width, h = b.Height, st = d.Stride;
        float[] a = new float[px.Length], t = new float[px.Length];
        for (int i = 0; i < px.Length; i++) a[i] = px[i];
        for (int pass = 0; pass < 2; pass++)
        {
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) for (int c = 0; c < 3; c++)
            {
                float s = 0; int n = 0;
                for (int k = -radius; k <= radius; k++) { int xx = Math.Min(w - 1, Math.Max(0, x + k)); s += a[y * st + xx * 4 + c]; n++; }
                t[y * st + x * 4 + c] = s / n;
            }
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) for (int c = 0; c < 3; c++)
            {
                float s = 0; int n = 0;
                for (int k = -radius; k <= radius; k++) { int yy = Math.Min(h - 1, Math.Max(0, y + k)); s += t[yy * st + x * 4 + c]; n++; }
                a[y * st + x * 4 + c] = s / n;
            }
        }
        for (int i = 0; i < px.Length; i++)
        {
            if ((i & 3) == 3) continue;
            float v = px[i] + amount * (px[i] - a[i]);
            px[i] = (byte)Math.Max(0, Math.Min(255, (int)(v + 0.5f)));
        }
        Put(b, d, px);
    }

    // the dark background -> see-through: alpha from the brightest channel (lo..hi), the color un-darkened to match
    public static void Key(Bitmap b, float lo, float hi)
    {
        BitmapData d; byte[] px = Bytes(b, out d);
        for (int i = 0; i < px.Length; i += 4)
        {
            float bl = px[i] / 255f, g = px[i + 1] / 255f, r = px[i + 2] / 255f;
            float m = Math.Max(r, Math.Max(g, bl));
            float al = Math.Max(0f, Math.Min(1f, (m - lo) / (hi - lo)));
            al = al * al * (3 - 2 * al);
            float lift = al > 0.001f ? Math.Min(1f / Math.Max(m, 0.001f), 1.6f) : 1f; // keep the colors bright at the edges
            float k = Math.Min(1f, 1f);
            px[i] = (byte)Math.Min(255, (int)(bl * Math.Min(lift, 1f / Math.Max(bl, 0.001f)) * 255 * k));
            px[i + 1] = (byte)Math.Min(255, (int)(g * Math.Min(lift, 1f / Math.Max(g, 0.001f)) * 255 * k));
            px[i + 2] = (byte)Math.Min(255, (int)(r * Math.Min(lift, 1f / Math.Max(r, 0.001f)) * 255 * k));
            px[i + 3] = (byte)(al * 255 + 0.5f);
        }
        Put(b, d, px);
    }

    // round the corners (radius in pixels, smooth edge)
    public static void Round(Bitmap b, float radius)
    {
        BitmapData d; byte[] px = Bytes(b, out d);
        int w = b.Width, h = b.Height;
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++)
        {
            float cx = Math.Max(radius, Math.Min(w - radius, x + 0.5f)), cy = Math.Max(radius, Math.Min(h - radius, y + 0.5f));
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            float dist = (float)Math.Sqrt(dx * dx + dy * dy) - radius;
            float al = Math.Max(0f, Math.Min(1f, 0.5f - dist));
            int i = y * d.Stride + x * 4 + 3;
            px[i] = (byte)(px[i] * al);
        }
        Put(b, d, px);
    }

    // the intro sound: a soft low "thump" (a sine that falls 90 -> 45 Hz), an airy rise of filtered noise before it,
    // and a quiet shimmer (a minor-ninth chord of sines with slow vibrato) that fades out. 48 kHz 16-bit stereo.
    public static void IntroWav(string path)
    {
        const int rate = 48000; const double len = 1.6;
        int n = (int)(rate * len);
        short[] lr = new short[n * 2];
        var rnd = new Random(728);
        double lp = 0, lp2 = 0, phase = 0;
        double[] notes = { 220.0, 329.63, 440.0, 523.25, 659.25 };
        double[] ph = new double[notes.Length];
        for (int i = 0; i < n; i++)
        {
            double t = (double)i / rate;
            // the rise: noise through a low-pass that opens, 0 -> 0.35 s, then gone by 0.45 s
            double white = rnd.NextDouble() * 2 - 1;
            double cut = 0.01 + 0.12 * Math.Min(1, t / 0.35);
            lp += cut * (white - lp); lp2 += cut * (lp - lp2);
            double riseEnv = t < 0.35 ? Math.Pow(t / 0.35, 2) : Math.Max(0, 1 - (t - 0.35) / 0.1);
            double rise = lp2 * 1.6 * riseEnv;
            // the thump at 0.35 s
            double tt = t - 0.35, thump = 0;
            if (tt >= 0)
            {
                double f = 45 + 45 * Math.Exp(-tt * 18);
                phase += 2 * Math.PI * f / rate;
                thump = Math.Sin(phase) * Math.Exp(-tt * 5.5) * Math.Min(1, tt / 0.004);
            }
            // the shimmer from 0.35 s, slow fade in and out
            double sh = 0;
            if (tt >= 0)
            {
                double env = Math.Min(1, tt / 0.12) * Math.Exp(-tt * 2.2);
                for (int k = 0; k < notes.Length; k++)
                {
                    ph[k] += 2 * Math.PI * notes[k] * (1 + 0.003 * Math.Sin(2 * Math.PI * (4.5 + k) * t)) / rate;
                    sh += Math.Sin(ph[k]) / notes.Length;
                }
                sh *= env;
            }
            double fadeEnd = Math.Min(1, (len - t) / 0.25);
            double m = (0.55 * thump + 0.22 * rise + 0.30 * sh) * fadeEnd;
            double pan = 0.12 * Math.Sin(2 * Math.PI * 0.7 * t); // the shimmer drifts a little side to side
            double l = m + sh * 0.3 * pan * fadeEnd, r = m - sh * 0.3 * pan * fadeEnd;
            lr[i * 2] = (short)Math.Max(-32768, Math.Min(32767, l * 32767 * 0.5));      // peak about -6 dBFS
            lr[i * 2 + 1] = (short)Math.Max(-32768, Math.Min(32767, r * 32767 * 0.5));
        }
        using (var f = new BinaryWriter(File.Create(path)))
        {
            int data = n * 4;
            f.Write(new[] { 'R', 'I', 'F', 'F' }); f.Write(36 + data); f.Write(new[] { 'W', 'A', 'V', 'E' });
            f.Write(new[] { 'f', 'm', 't', ' ' }); f.Write(16); f.Write((short)1); f.Write((short)2); f.Write(rate);
            f.Write(rate * 4); f.Write((short)4); f.Write((short)16);
            f.Write(new[] { 'd', 'a', 't', 'a' }); f.Write(data);
            foreach (short s in lr) f.Write(s);
        }
    }
}
'@

$img = [System.Drawing.Image]::FromFile($src)
try {
    $big = [TekBrand]::Resize($img, 1024, 1024)
    [TekBrand]::Sharpen($big, 2, 0.6)
    $big.Save((Join-Path $brand 'tek-logo-1024.png'), [System.Drawing.Imaging.ImageFormat]::Png)

    $mark = [TekBrand]::Resize($big, 512, 512)
    [TekBrand]::Key($mark, 0.40, 0.72)
    $mark.Save((Join-Path $brand 'tek-mark-512.png'), [System.Drawing.Imaging.ImageFormat]::Png)

    $tile = [TekBrand]::Resize($big, 256, 256)
    [TekBrand]::Round($tile, 44)
    $tile.Save((Join-Path $brand 'tek-tile-256.png'), [System.Drawing.Imaging.ImageFormat]::Png)
    $big.Dispose(); $mark.Dispose(); $tile.Dispose()
} finally { $img.Dispose() }
[TekBrand]::IntroWav((Join-Path $brand 'intro.wav'))
Get-ChildItem $brand | ForEach-Object { '{0,-22} {1,9:N0} bytes' -f $_.Name, $_.Length }

if ($GameDir) {
    $out = Join-Path $GameDir 'tekcomps\brand'
    New-Item -ItemType Directory -Force $out | Out-Null
    foreach ($f in 'tek-logo-1024.png', 'tek-mark-512.png', 'tek-tile-256.png', 'intro.wav') { Copy-Item (Join-Path $brand $f) $out -Force }
    "copied to $out"
}

