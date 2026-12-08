# TeKComps: compare game-frame pacing between TEK_FRAMELOG runs (same pad script, same stretch of play).
#   python framelog-compare.py --from 70 --to 200 before.csv after.csv [more.csv ...]
# Per run: game flips (new frames) in the stretch, how many vblanks each frame took (2 = a steady 30 fps frame,
# 3+ = a late frame: a stutter), frame time percentiles, the longest frame, and waits on the chain worker / PCSX2.
import argparse
import csv
from collections import Counter

VBLANK_MS = 1000.0 / 59.94


def load(path):
    ev = []
    with open(path, newline="") as f:
        for r in csv.DictReader(f):
            try:
                ev.append((float(r["t_ms"]), r["kind"], int(r["a"]), int(r["b"]), float(r["dur_ms"])))
            except (ValueError, KeyError):
                pass
    ev.sort(key=lambda e: e[0])
    return ev


def pct(v, p):
    v = sorted(v)
    return v[min(len(v) - 1, int(len(v) * p))] if v else 0.0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("csv", nargs="+")
    ap.add_argument("--from", dest="t0", type=float, default=70.0)
    ap.add_argument("--to", dest="t1", type=float, default=200.0)
    a = ap.parse_args()
    t0, t1 = a.t0 * 1000, a.t1 * 1000
    print("stretch %.0f-%.0f s" % (a.t0, a.t1))
    print("%-48s %6s %6s  %-34s %6s %6s %6s %6s  %8s %8s" % (
        "run", "flips", "fps", "vblanks per frame: 2 / 3 / 4 / 5+", "late%", "p50", "p95", "worst", "fence/s", "gssync/s"))
    for path in a.csv:
        ev = [e for e in load(path) if t0 <= e[0] <= t1]
        flips = [e[0] for e in ev if e[1] == "flip"]
        iv = [b - x for x, b in zip(flips, flips[1:])]
        vb = Counter(min(5, max(1, round(x / VBLANK_MS))) for x in iv)
        n = max(1, len(iv))
        late = sum(c for k, c in vb.items() if k >= 3)
        secs = (t1 - t0) / 1000
        fence = sum(e[4] for e in ev if e[1] == "chain-fence")
        gss = sum(e[4] for e in ev if e[1] == "gs-sync")
        name = path if len(path) <= 48 else "..." + path[-45:]
        print("%-48s %6d %6.1f  %5d %5d %5d %5d (1:%d)        %5.1f %6.1f %6.1f %6.1f  %7.0fms %7.0fms" % (
            name, len(flips), len(flips) / secs, vb.get(2, 0), vb.get(3, 0), vb.get(4, 0), vb.get(5, 0), vb.get(1, 0),
            100.0 * late / n, pct(iv, 0.5), pct(iv, 0.95), max(iv) if iv else 0, fence / secs, gss / secs))


if __name__ == "__main__":
    main()
