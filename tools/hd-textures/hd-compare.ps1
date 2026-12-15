# TeKComps (Dec 10, 2026, v1.0.8): does an HD picture still show the same thing as the original it replaces?
# Both are shrunk to the same small size (at most 32x32) and compared: Compare-HdPicture returns the average
# difference per channel, 0-255 (0 = the same). A right upscale is a few points off; a wrong picture (another texture,
# noise, rainbow stripes: seen from Real-ESRGAN on NVIDIA, Dec 10) is far off. Dot-source this file to use it.
# v1.0.11 (Dec 15, 2026): color counts by how visible it is (alpha-weighted): a thin grille's half-see-through edge
# pixels no longer count like solid ones (mtf_fmgrill1: 62 -> 15). DiffMany = Diff on many pairs, 4 at once (the BC7
# check). Seams = Get-HdSeam: a line that stays at one column or row in every HD intro frame (tile borders).
# The class name has the version in it: a PowerShell window that loaded an older copy still gets this one.
Add-Type -AssemblyName System.Drawing
if (-not ('TekHdCompare2' -as [type])) {
    Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
public class TekSeam { public double Z; public int At; public bool Row; public double MaxAnyZ; public int Frames;
    public double ColZ, RowZ; public int ColAt = -1, RowAt = -1; }
public static class TekHdCompare2 {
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
    // Returns the average difference (0-255): color where either picture is visible (weighted by alpha), and alpha;
    // the bigger of the two.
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
                // color as it is seen: weighted by alpha (the PS2's 128 = solid)
                double wa = Math.Min(aa * 2, 255) / 255.0, wb = Math.Min(ba * 2, 255) / 255.0;
                col += (Math.Abs(a[i] * wa - b[i] * wb) + Math.Abs(a[i + 1] * wa - b[i + 1] * wb) + Math.Abs(a[i + 2] * wa - b[i + 2] * wb)) / 3.0;
                ncol++;
            }
        }
        alpha /= (a.Length / 4);
        col = ncol > 0 ? col / ncol : 0;
        return Math.Max(col, alpha);
    }
    // Diff on many pairs, up to `threads` at once; 999 for a pair that can't be read (missing, damaged).
    public static double[] DiffMany(string[] originals, string[] others, int threads) {
        var r = new double[originals.Length];
        Parallel.For(0, originals.Length, new ParallelOptions { MaxDegreeOfParallelism = Math.Max(1, threads) }, i => {
            try { r[i] = Diff(originals[i], others[i]); } catch { r[i] = 999; }
        });
        return r;
    }
    static float[] Luma(string path, out int w, out int h) {
        using (var src = new Bitmap(path)) {
            w = src.Width; h = src.Height;
            var d = src.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
            var px = new byte[w * 4]; var l = new float[w * h];
            for (int y = 0; y < h; y++) {
                Marshal.Copy(d.Scan0 + y * d.Stride, px, 0, w * 4);
                for (int x = 0; x < w; x++) l[y * w + x] = 0.114f * px[x * 4] + 0.587f * px[x * 4 + 1] + 0.299f * px[x * 4 + 2];
            }
            src.UnlockBits(d);
            return l;
        }
    }
    // a line between pixel x-1 and x: the step there over the average of the two steps beside it (per frame);
    // raw (if given) adds the plain step
    static void Steps(float[] l, int w, int h, bool rows, double[] sum, double[] raw = null) {
        int n = rows ? h : w, m = rows ? w : h;
        var step = new double[n];
        for (int x = 1; x < n; x++) {
            double s = 0;
            for (int y = 0; y < m; y++) {
                int i = rows ? x * w + y : y * w + x, j = rows ? (x - 1) * w + y : y * w + x - 1;
                s += Math.Abs(l[i] - l[j]);
            }
            step[x] = s / m;
            if (raw != null) raw[x] += step[x];
        }
        for (int x = 2; x < n - 1; x++) sum[x] += step[x] - (step[x - 1] + step[x + 1]) / 2;
    }
    // The strongest seam in a set of HD frames (all the same size): for each column (and row), how far its step stands
    // out, averaged over all frames (a line in the picture moves, a seam stays), in standard deviations over all columns.
    // Z/At = the strongest one on a source column that is a multiple of `grid` (tile borders are), At in source pixels;
    // MaxAnyZ = the strongest anywhere (the picture's own lines). A seam = Z over 8 (Fable, item 12: a good intro scored
    // 7.3 at most, at column 371, not a multiple of 8).
    // sources (optional, the 1x frames the HD ones were made from, same order): a line that is in the picture itself
    // doesn't count: if the source has a strong edge (over 2.5x its average step) within one pixel of that column or
    // row, it is skipped. (Dec 15 test: the intro's first 200 frames have a bright line at source rows 351-353, which
    // scored 17.5 sd at row 352 in the HD frames; the source's steps there are about 4x its average.)
    public static TekSeam Seam(string[] files, int scale, int grid) { return Seam(files, null, scale, grid); }
    public static TekSeam Seam(string[] files, string[] sources, int scale, int grid) {
        var best = new TekSeam { Z = 0, At = -1, Frames = files.Length };
        if (files.Length == 0) return best;
        int w0, h0; Luma(files[0], out w0, out h0);
        foreach (bool rows in new[] { false, true }) {
            int n = rows ? h0 : w0;
            var sum = new double[n]; int used = 0;
            foreach (var f in files) {
                int w, h; var l = Luma(f, out w, out h);
                if (w != w0 || h != h0) continue;
                Steps(l, w, h, rows, sum); used++;
            }
            if (used == 0) continue;
            double[] src = null; double srcMean = 0;
            if (sources != null && sources.Length > 0) {
                int sw, sh; Luma(sources[0], out sw, out sh);
                int sn = rows ? sh : sw; src = new double[sn]; var dummy = new double[sn]; int su = 0;
                foreach (var f in sources) {
                    int w, h; var l = Luma(f, out w, out h);
                    if (w != sw || h != sh) continue;
                    Steps(l, w, h, rows, dummy, src); su++;
                }
                for (int x = 1; x < sn; x++) { src[x] /= Math.Max(1, su); srcMean += src[x]; }
                srcMean /= Math.Max(1, sn - 1);
            }
            double mean = 0, sd = 0; int k = 0;
            for (int x = 2; x < n - 1; x++) { mean += sum[x] / used; k++; }
            mean /= k;
            for (int x = 2; x < n - 1; x++) { double v = sum[x] / used - mean; sd += v * v; }
            sd = Math.Sqrt(sd / k);
            if (sd <= 0) continue;
            for (int x = 2; x < n - 1; x++) {
                double z = (sum[x] / used - mean) / sd;
                if (z > best.MaxAnyZ) best.MaxAnyZ = z;
                if (x % (grid * scale) != 0) continue;
                if (src != null) {
                    int sx = x / scale; double edge = 0;
                    for (int d = -1; d <= 1; d++) if (sx + d >= 1 && sx + d < src.Length) edge = Math.Max(edge, src[sx + d]);
                    if (edge > 2.5 * srcMean) continue;   // a line in the picture itself
                }
                if (rows && z > best.RowZ) { best.RowZ = z; best.RowAt = x / scale; }
                if (!rows && z > best.ColZ) { best.ColZ = z; best.ColAt = x / scale; }
                if (z > best.Z) { best.Z = z; best.At = x / scale; best.Row = rows; }
            }
        }
        return best;
    }
}
'@
}
function Compare-HdPicture([string]$Original, [string]$Hd) { [TekHdCompare2]::Diff($Original, $Hd) }
# the differences of many pairs at once (4 at a time by default); 999 = could not be read
function Compare-HdPictures([string[]]$Originals, [string[]]$Hds, [int]$Threads = 4) {
    if (-not $Originals.Count) { return ,@() }
    ,[TekHdCompare2]::DiffMany($Originals, $Hds, $Threads)
}
# the strongest seam in HD frames upscaled -Scale times: .Z (standard deviations; over 8 = a seam), .At (source column
# or row), .Row, .MaxAnyZ. -Sources: their 1x frames (same order): lines that are in the picture itself don't count.
function Get-HdSeam([string[]]$Files, [string[]]$Sources = @(), [int]$Scale = 3, [int]$Grid = 8) {
    if ($Sources.Count) { [TekHdCompare2]::Seam($Files, $Sources, $Scale, $Grid) } else { [TekHdCompare2]::Seam($Files, $Scale, $Grid) }
}
