# TeKComps (Dec 10, 2026, v1.0.8): does an HD picture still show the same thing as the original it replaces?
# Both are shrunk to the same small size (at most 32x32) and compared: Compare-HdPicture returns the average
# difference per channel, 0-255 (0 = the same). A right upscale is a few points off; a wrong picture (another texture,
# noise, rainbow stripes: seen from Real-ESRGAN on NVIDIA, Dec 10) is far off. Dot-source this file to use it.
Add-Type -AssemblyName System.Drawing
if (-not ('TekHdCompare' -as [type])) {
    Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
public static class TekHdCompare {
    static byte[] Small(string path, int w, int h) {
        using (var src = Image.FromFile(path))
        using (var bmp = new Bitmap(w, h, PixelFormat.Format32bppArgb)) {
            using (var g = Graphics.FromImage(bmp)) {
                g.CompositingMode = CompositingMode.SourceCopy;
                g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                using (var at = new ImageAttributes()) {
                    at.SetWrapMode(WrapMode.TileFlipXY);
                    g.DrawImage(src, new Rectangle(0, 0, w, h), 0, 0, src.Width, src.Height, GraphicsUnit.Pixel, at);
                }
            }
            var d = bmp.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
            var px = new byte[w * h * 4];
            for (int y = 0; y < h; y++) Marshal.Copy(d.Scan0 + y * d.Stride, px, y * w * 4, w * 4);
            bmp.UnlockBits(d);
            return px;
        }
    }
    // Returns the average difference (0-255): color where either picture is visible, and alpha; the bigger of the two.
    public static double Diff(string original, string hd) {
        int ow, oh;
        using (var o = Image.FromFile(original)) { ow = o.Width; oh = o.Height; }
        int w = Math.Min(ow, 32), h = Math.Min(oh, 32);
        var a = Small(original, w, h); var b = Small(hd, w, h);
        double col = 0, alpha = 0; int ncol = 0;
        for (int i = 0; i < a.Length; i += 4) {
            int aa = a[i + 3], ba = b[i + 3];
            alpha += Math.Abs(aa - ba);
            if (aa > 8 || ba > 8) {
                col += (Math.Abs(a[i] - b[i]) + Math.Abs(a[i + 1] - b[i + 1]) + Math.Abs(a[i + 2] - b[i + 2])) / 3.0;
                ncol++;
            }
        }
        alpha /= (a.Length / 4);
        col = ncol > 0 ? col / ncol : 0;
        return Math.Max(col, alpha);
    }
}
'@
}
function Compare-HdPicture([string]$Original, [string]$Hd) { [TekHdCompare]::Diff($Original, $Hd) }
