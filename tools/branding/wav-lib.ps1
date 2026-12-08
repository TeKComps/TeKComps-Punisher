# Shared WAV reading / measuring / writing for the branding tools (dot-source it).
Add-Type -TypeDefinition @'
using System;
using System.IO;
using System.Text;

public class TekWav
{
    public int Rate, Channels;
    public float[][] Ch; // samples per channel, -1..1

    public static TekWav Load(string path)
    {
        byte[] d = File.ReadAllBytes(path);
        if (d.Length < 12 || Encoding.ASCII.GetString(d, 0, 4) != "RIFF" || Encoding.ASCII.GetString(d, 8, 4) != "WAVE")
            throw new Exception("not a WAV file: " + path);
        int fmt = 0, ch = 0, rate = 0, bits = 0; long at = 12;
        while (at + 8 <= d.Length)
        {
            string id = Encoding.ASCII.GetString(d, (int)at, 4);
            int size = BitConverter.ToInt32(d, (int)at + 4);
            if (id == "fmt ")
            {
                fmt = BitConverter.ToUInt16(d, (int)at + 8); ch = BitConverter.ToUInt16(d, (int)at + 10);
                rate = BitConverter.ToInt32(d, (int)at + 12); bits = BitConverter.ToUInt16(d, (int)at + 22);
                if (fmt == 0xFFFE) fmt = BitConverter.ToUInt16(d, (int)at + 32); // extensible: the sub-format's first 2 bytes
            }
            else if (id == "data")
            {
                int bps = bits / 8;
                long avail = Math.Min((long)size, d.Length - at - 8);
                int frames = (int)(avail / (bps * ch));
                var w = new TekWav { Rate = rate, Channels = ch, Ch = new float[ch][] };
                for (int c = 0; c < ch; c++) w.Ch[c] = new float[frames];
                long p = at + 8;
                for (int i = 0; i < frames; i++)
                    for (int c = 0; c < ch; c++, p += bps)
                    {
                        float v;
                        if (fmt == 3 && bits == 32) v = BitConverter.ToSingle(d, (int)p);
                        else if (bits == 16) v = BitConverter.ToInt16(d, (int)p) / 32768f;
                        else if (bits == 24) v = ((d[p] | (d[p + 1] << 8) | (d[p + 2] << 16)) << 8 >> 8) / 8388608f;
                        else if (bits == 32) v = BitConverter.ToInt32(d, (int)p) / 2147483648f;
                        else throw new Exception("unsupported WAV: format " + fmt + ", " + bits + " bits");
                        w.Ch[c][i] = v;
                    }
                Console.WriteLine("  format " + (fmt == 3 ? "float" : "PCM") + " " + bits + "-bit, " + ch + " ch, " + rate + " Hz");
                return w;
            }
            at += 8 + size + (size & 1);
        }
        throw new Exception("no data chunk: " + path);
    }

    public int Frames { get { return Ch[0].Length; } }
    public static double Db(double x) { return x <= 1e-9 ? -180 : 20 * Math.Log10(x); }

    // RMS of each window (all channels), window in ms
    public double[] Windows(int ms)
    {
        int n = Rate * ms / 1000, count = Frames / n;
        var r = new double[count];
        for (int k = 0; k < count; k++)
        {
            double s = 0;
            for (int c = 0; c < Channels; c++) for (int i = k * n; i < (k + 1) * n; i++) s += Ch[c][i] * Ch[c][i];
            r[k] = Math.Sqrt(s / (n * Channels));
        }
        return r;
    }

    public static void Report(TekWav w, string name)
    {
        double peak = 0, sum = 0; int clipped = 0;
        foreach (var ch in w.Ch) foreach (var v in ch) { double a = Math.Abs(v); if (a > peak) peak = a; sum += v * v; if (a >= 0.999) clipped++; }
        double rms = Math.Sqrt(sum / (w.Frames * w.Channels));
        double[] win = w.Windows(20);
        double[] sorted = (double[])win.Clone(); Array.Sort(sorted);
        double floor = sorted.Length > 0 ? sorted[Math.Max(0, sorted.Length / 10)] : 0;
        double gate = floor * 10; // 20 dB over the floor
        int first = -1, last = -1, loud = 0;
        for (int k = 0; k < win.Length; k++) { if (win[k] > gate) { if (first < 0) first = k; last = k; } if (win[k] > win[loud]) loud = k; }
        // same, per channel peak (to see whether one side is empty)
        var chPeaks = new StringBuilder();
        foreach (var ch in w.Ch) { double p = 0; foreach (var v in ch) p = Math.Max(p, Math.Abs(v)); chPeaks.Append(Db(p).ToString("0.0") + " "); }
        Console.WriteLine(name);
        Console.WriteLine(string.Format("  length {0:0.00} s; peak {1:0.0} dBFS (per channel: {2}); RMS {3:0.0} dBFS; clipped samples {4}",
            (double)w.Frames / w.Rate, Db(peak), chPeaks.ToString().Trim(), Db(rms), clipped));
        Console.WriteLine(string.Format("  noise floor {0:0.0} dBFS; sound from {1:0.00} s to {2:0.00} s; loudest 20 ms at {3:0.00} s ({4:0.0} dBFS); signal to noise {5:0.0} dB",
            Db(floor), first * 0.02, (last + 1) * 0.02, loud * 0.02, Db(win.Length > 0 ? win[loud] : 0), Db(win.Length > 0 ? win[loud] : 0) - Db(floor)));
        double[] w100 = w.Windows(100);
        var sb = new StringBuilder("  outline (100 ms each, # per 6 dB above -60): ");
        foreach (var v in w100) { int bars = (int)Math.Max(0, Math.Min(9, (Db(v) + 60) / 6)); sb.Append(bars == 0 ? "." : bars.ToString()); }
        Console.WriteLine(sb.ToString());
    }

    // For the intro: remove DC and rumble (1-pole high-pass at hpHz), keep startS..endS, fade in / out (ms, smooth),
    // scale so the peak is peakDb dBFS, write 16-bit stereo with TPDF dither.
    public static void Prepare(TekWav w, string outPath, double startS, double endS, double hpHz, double fadeInMs, double fadeOutMs, double peakDb)
    {
        int a = Math.Max(0, (int)(startS * w.Rate)), b = Math.Min(w.Frames, (int)(endS * w.Rate));
        int n = b - a;
        var o = new double[2][]; o[0] = new double[n]; o[1] = new double[n];
        double rc = 1.0 / (2 * Math.PI * hpHz), dt = 1.0 / w.Rate, al = rc / (rc + dt);
        for (int c = 0; c < 2; c++)
        {
            float[] src = w.Ch[Math.Min(c, w.Channels - 1)];
            double prevX = src[a], prevY = 0;
            for (int i = 0; i < n; i++)
            {
                double x = src[a + i], y = al * (prevY + x - prevX);
                prevX = x; prevY = y; o[c][i] = y;
            }
        }
        int fi = (int)(fadeInMs * w.Rate / 1000), fo = (int)(fadeOutMs * w.Rate / 1000);
        double peak = 0;
        for (int i = 0; i < n; i++)
        {
            double g = 1;
            if (i < fi) { double t = (double)i / fi; g *= t * t * (3 - 2 * t); }
            if (i >= n - fo) { double t = (double)(n - 1 - i) / fo; g *= t * t * (3 - 2 * t); }
            for (int c = 0; c < 2; c++) { o[c][i] *= g; peak = Math.Max(peak, Math.Abs(o[c][i])); }
        }
        double gain = peak > 0 ? Math.Pow(10, peakDb / 20) / peak : 1;
        var rnd = new Random(728);
        using (var f = new BinaryWriter(File.Create(outPath)))
        {
            int data = n * 4;
            f.Write(Encoding.ASCII.GetBytes("RIFF")); f.Write(36 + data); f.Write(Encoding.ASCII.GetBytes("WAVE"));
            f.Write(Encoding.ASCII.GetBytes("fmt ")); f.Write(16); f.Write((short)1); f.Write((short)2); f.Write(w.Rate);
            f.Write(w.Rate * 4); f.Write((short)4); f.Write((short)16);
            f.Write(Encoding.ASCII.GetBytes("data")); f.Write(data);
            for (int i = 0; i < n; i++)
                for (int c = 0; c < 2; c++)
                {
                    double v = o[c][i] * gain * 32767 + (rnd.NextDouble() - rnd.NextDouble());
                    f.Write((short)Math.Max(-32768, Math.Min(32767, Math.Round(v))));
                }
        }
        Console.WriteLine(string.Format("  wrote {0}: {1:0.00} s, gain {2:+0.0;-0.0} dB", outPath, (double)n / w.Rate, Db(gain)));
    }
}
'@

