# TeKComps (Dec 10, 2026, v1.0.8): does an HD picture still show the same thing as the original it replaces?
# Both are shrunk to the same small size (at most 32x32) and compared: Compare-HdPicture returns the average
# difference per channel, 0-255 (0 = the same). A right upscale is a few points off; a wrong picture (another texture,
# noise, rainbow stripes: seen from Real-ESRGAN on NVIDIA, Dec 10) is far off. Dot-source this file to use it.
# v1.0.11 (Dec 15, 2026): color counts by how visible it is (alpha-weighted): a thin grille's half-see-through edge
# pixels no longer count like solid ones (mtf_fmgrill1: 62 -> 15). DiffMany = Diff on many pairs, 4 at once (the BC7
# check). Seams = Get-HdSeam: a line that stays at one column or row in every HD intro frame (tile borders).
# v1.0.12 (Dec 21, 2026): Test-HdSpecks looks at every pixel at full size. The small-size check above averages, so it
# could not see single wrong pixels (one NVIDIA player's smoke very likely is full of bright dots: planted, they scored
# 7-8 of 25). Wrong = too many pixels that stand out from ALL 8 around them, or whole 4x4 blocks that stand out from
# everything around them (BC7 packs in 4x4 blocks). A right upscale is smooth, so no original is needed: 4,469 good
# pictures (RX 9070 XT) have at most 0.27% such pixels (limit 0.4%), 0.04% very strong ones (limit 0.07%), and no block
# (limit 0.1%; splats and gravel whose single original pixels become 4x4 dots stay under 45 of 255, so blocks need 55). -Specks on the compare functions = a picture with such specks counts as 500 (wrong for every limit).
# They also read texconv's unpacked .dds (R8G8B8A8), much faster than going through PNG.
# The class names have the version in them: a PowerShell window that loaded an older copy still gets this one.
Add-Type -AssemblyName System.Drawing
if (-not ('TekHdCompare3' -as [type])) {
    Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
public class TekSeam3 { public double Z; public int At; public bool Row; public double MaxAnyZ; public int Frames;
    public double ColZ, RowZ; public int ColAt = -1, RowAt = -1; }
public static class TekHdCompare3 {
    class Pic { public int W, H; public byte[] Px; }   // blue, green, red, alpha
    static Pic Load(string path) {
        if (path.EndsWith(".dds", StringComparison.OrdinalIgnoreCase)) {
            var f = File.ReadAllBytes(path);   // only what texconv -f R8G8B8A8_UNORM writes: a 128-byte header (148 with DX10)
            int h = BitConverter.ToInt32(f, 12), w = BitConverter.ToInt32(f, 16), at = 128;
            if (BitConverter.ToInt32(f, 84) == 0x30315844) { at = 148; if (BitConverter.ToInt32(f, 128) != 28) throw new InvalidDataException("not R8G8B8A8"); }
            else if (BitConverter.ToInt32(f, 88) != 32 || BitConverter.ToInt32(f, 92) != 0xFF) throw new InvalidDataException("not R8G8B8A8");
            var px = new byte[w * h * 4];
            Buffer.BlockCopy(f, at, px, 0, px.Length);
            for (int i = 0; i < px.Length; i += 4) { byte r = px[i]; px[i] = px[i + 2]; px[i + 2] = r; }
            return new Pic { W = w, H = h, Px = px };
        }
        using (var src = new Bitmap(path)) {
            int w = src.Width, h = src.Height;
            var d = src.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
            var px = new byte[w * h * 4];
            for (int y = 0; y < h; y++) Marshal.Copy(d.Scan0 + y * d.Stride, px, y * w * 4, w * 4);
            src.UnlockBits(d);
            return new Pic { W = w, H = h, Px = px };
        }
    }
    static byte[] Small(Pic p, int w, int h) {
        var pin = GCHandle.Alloc(p.Px, GCHandleType.Pinned);
        try {
            using (var src = new Bitmap(p.W, p.H, p.W * 4, PixelFormat.Format32bppArgb, pin.AddrOfPinnedObject()))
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
        } finally { pin.Free(); }
    }
    // How many percent of the picture stand out from everything around them: [0] single pixels by more than 45 in any
    // channel, [1] by more than 80, [2] whole 4x4 blocks by more than 55, [3] 1 = too many. Brighter or darker.
    // Color counts in full from alpha 16 (of 128 = solid) and less below: smoke is that faint, and it is drawn many times
    // over itself. Alpha counts as it is.
    public static double[] Specks(string path) { return Specks(Load(path)); }
    static double[] Specks(Pic pic) {
        int w = pic.W, h = pic.H, row = w * 4; var s = pic.Px; var p = new byte[s.Length];
        for (int i = 0; i < s.Length; i += 4) {
            int a = Math.Min(s[i + 3] * 16, 255);
            if (a == 255) { p[i] = s[i]; p[i + 1] = s[i + 1]; p[i + 2] = s[i + 2]; }
            else { p[i] = (byte)(s[i] * a / 255); p[i + 1] = (byte)(s[i + 1] * a / 255); p[i + 2] = (byte)(s[i + 2] * a / 255); }
            p[i + 3] = (byte)Math.Min(s[i + 3] * 2, 255);
        }
        int dots = 0, strong = 0, blocks = 0;
        for (int y = 1; y < h - 1; y++) {
            for (int i = y * row + 4, end = (y + 1) * row - 4; i < end; i += 4) {
                int best = 0;
                for (int k = i; k < i + 4; k++) {
                    int v = p[k], d = v - p[k - 4];
                    if (d > 45) {
                        int m = Math.Max(Math.Max(p[k - 4], p[k + 4]), Math.Max(p[k - row], p[k + row]));
                        if (v - m <= 45) continue;
                        m = Math.Max(m, Math.Max(Math.Max(p[k - row - 4], p[k - row + 4]), Math.Max(p[k + row - 4], p[k + row + 4])));
                        best = Math.Max(best, v - m);
                    } else if (d < -45) {
                        int m = Math.Min(Math.Min(p[k - 4], p[k + 4]), Math.Min(p[k - row], p[k + row]));
                        if (m - v <= 45) continue;
                        m = Math.Min(m, Math.Min(Math.Min(p[k - row - 4], p[k - row + 4]), Math.Min(p[k + row - 4], p[k + row + 4])));
                        best = Math.Max(best, m - v);
                    }
                }
                if (best > 45) { dots++; if (best > 80) strong++; }
            }
        }
        for (int y = 0; y + 4 <= h; y += 4)
            for (int x = 0; x + 4 <= w; x += 4) {
                int at = y * row + x * 4;
                for (int c = 0; c < 4; c++) {
                    if (x > 0 && Math.Abs(p[at + c] - p[at + c - 4]) <= 55) continue;   // no edge on its left side
                    int inMin = 255, inMax = 0, outMin = 255, outMax = 0;
                    for (int yy = Math.Max(0, y - 1); yy <= y + 4 && yy < h; yy++)
                        for (int xx = Math.Max(0, x - 1); xx <= x + 4 && xx < w; xx++) {
                            int v = p[yy * row + xx * 4 + c];
                            if (yy >= y && yy < y + 4 && xx >= x && xx < x + 4) { if (v < inMin) inMin = v; if (v > inMax) inMax = v; }
                            else { if (v < outMin) outMin = v; if (v > outMax) outMax = v; }
                        }
                    if (outMin <= outMax && (inMin - outMax > 55 || outMin - inMax > 55)) { blocks++; break; }
                }
            }
        double n = w * h / 100.0, nb = Math.Max(1, (w / 4) * (h / 4)) / 100.0;
        // at least 6 pixels / 3 blocks: in a tiny picture one alone is already more than the share
        bool bad = (dots >= 6 && dots / n > 0.4) || (strong >= 6 && strong / n > 0.07) || (blocks >= 3 && blocks / nb > 0.1);
        return new[] { dots / n, strong / n, blocks / nb, bad ? 1 : 0 };
    }
    // Specks on many pictures, up to `threads` at once: 1 = too many specks, 0 = right, -1 = can't be read
    public static int[] SpecksMany(string[] files, int threads) {
        var r = new int[files.Length];
        Parallel.For(0, files.Length, new ParallelOptions { MaxDegreeOfParallelism = Math.Max(1, threads) }, i => {
            try { r[i] = (int)Specks(files[i])[3]; } catch { r[i] = -1; }
        });
        return r;
    }
    // Returns the average difference (0-255): color where either picture is visible (weighted by alpha), and alpha;
    // the bigger of the two.
    // specks: 500 when the HD picture is full of wrong dots or blocks (Specks).
    public static double Diff(string original, string hd, bool specks) {
        var po = Load(original); var ph = Load(hd);
        if (specks && Specks(ph)[3] > 0) return 500;
        int w = Math.Min(po.W, 32), h = Math.Min(po.H, 32);
        var a = Small(po, w, h); var b = Small(ph, w, h);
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
    public static double[] DiffMany(string[] originals, string[] others, int threads, bool specks) {
        var r = new double[originals.Length];
        Parallel.For(0, originals.Length, new ParallelOptions { MaxDegreeOfParallelism = Math.Max(1, threads) }, i => {
            try { r[i] = Diff(originals[i], others[i], specks); } catch { r[i] = 999; }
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
    public static TekSeam3 Seam(string[] files, int scale, int grid) { return Seam(files, null, scale, grid); }
    public static TekSeam3 Seam(string[] files, string[] sources, int scale, int grid) {
        var best = new TekSeam3 { Z = 0, At = -1, Frames = files.Length };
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
function Compare-HdPicture([string]$Original, [string]$Hd, [switch]$Specks) { [TekHdCompare3]::Diff($Original, $Hd, [bool]$Specks) }
# the differences of many pairs at once (4 at a time by default); 999 = could not be read, 500 = specks (-Specks)
function Compare-HdPictures([string[]]$Originals, [string[]]$Hds, [int]$Threads = 4, [switch]$Specks) {
    if (-not $Originals.Count) { return ,@() }
    ,[TekHdCompare3]::DiffMany($Originals, $Hds, $Threads, [bool]$Specks)
}
# many HD pictures without their originals: 1 = full of wrong dots or blocks, 0 = right, -1 = could not be read
function Test-HdSpecks([string[]]$Files, [int]$Threads = 4) {
    if (-not $Files.Count) { return ,@() }
    ,[TekHdCompare3]::SpecksMany($Files, $Threads)
}
# the strongest seam in HD frames upscaled -Scale times: .Z (standard deviations; over 8 = a seam), .At (source column
# or row), .Row, .MaxAnyZ. -Sources: their 1x frames (same order): lines that are in the picture itself don't count.
function Get-HdSeam([string[]]$Files, [string[]]$Sources = @(), [int]$Scale = 3, [int]$Grid = 8) {
    if ($Sources.Count) { [TekHdCompare3]::Seam($Files, $Sources, $Scale, $Grid) } else { [TekHdCompare3]::Seam($Files, $Scale, $Grid) }
}
