# TeKComps: summarize a TEK_FRAMELOG csv (see PS2Recomp/ps2xRuntime/include/runtime/tek_framelog.h).
#   python framelog-report.py framelog.csv [--from SEC] [--to SEC] [--spike MS]
# Prints, per 10-second stretch: new pictures shown, the longest wait between new pictures, how many waits were
# over the spike limit; then every spike with what else happened in the time before it (disc reads, slow PCSX2
# calls, waits for the chain or the renderer).
import argparse
import csv
import sys
from collections import defaultdict


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("csv")
    ap.add_argument("--from", dest="t0", type=float, default=0.0)
    ap.add_argument("--to", dest="t1", type=float, default=1e9)
    ap.add_argument("--spike", type=float, default=50.0, help="ms between new pictures that counts as a spike")
    ap.add_argument("--list", type=int, default=40, help="spikes to list")
    args = ap.parse_args()

    events = []
    with open(args.csv, newline="") as f:
        for row in csv.DictReader(f):
            try:
                events.append((float(row["t_ms"]), row["kind"], int(row["a"]), int(row["b"]), float(row["dur_ms"])))
            except (ValueError, KeyError):
                pass
    events.sort(key=lambda e: e[0])
    t0, t1 = args.t0 * 1000.0, args.t1 * 1000.0
    events = [e for e in events if t0 <= e[0] <= t1]
    if not events:
        print("no events")
        return

    # new pictures the window showed
    shown = [e[0] for e in events if e[1] == "win" and e[2] == 1]
    flips = [e[0] for e in events if e[1] == "flip"]
    gaps = [(b, b - a) for a, b in zip(shown, shown[1:])]
    fgaps = [(b, b - a) for a, b in zip(flips, flips[1:])]

    print("whole run: %d new pictures shown, %d game flips, %.1f s" % (len(shown), len(flips), (events[-1][0] - events[0][0]) / 1000))

    def pct(values, p):
        if not values:
            return 0.0
        v = sorted(values)
        return v[min(len(v) - 1, int(len(v) * p))]

    print("\n  stretch   pics/s  flips/s  median  p99   worst  >%dms  >33ms  slow-kinds (count, total ms)" % args.spike)
    buckets = defaultdict(list)
    fbuckets = defaultdict(list)
    for t, g in gaps:
        buckets[int(t // 10000)].append(g)
    for t, g in fgaps:
        fbuckets[int(t // 10000)].append(g)
    slow = defaultdict(lambda: defaultdict(lambda: [0, 0.0]))
    for t, k, a, b, d in events:
        if k in ("win", "flip", "vblank"):
            continue
        s = slow[int(t // 10000)][k]
        s[0] += 1
        s[1] += d
    for key in sorted(set(buckets) | set(fbuckets)):
        g = buckets.get(key, [])
        fg = fbuckets.get(key, [])
        kinds = ", ".join("%s %d/%.0f" % (k, v[0], v[1]) for k, v in sorted(slow[key].items(), key=lambda kv: -kv[1][1])[:4])
        print("  %4d-%-4d %6.1f  %6.1f  %5.1f  %5.1f  %5.0f  %4d  %5d   %s" % (
            key * 10, key * 10 + 10, len(g) / 10.0, len(fg) / 10.0, pct(g, 0.5), pct(g, 0.99),
            max(g) if g else 0, sum(1 for x in g if x > args.spike), sum(1 for x in g if x > 34.0), kinds))

    # the spikes, with what happened in the stretch before each
    spikes = sorted([x for x in gaps if x[1] > args.spike], key=lambda x: -x[1])[: args.list]
    print("\nlongest waits between new pictures, and what happened during each:")
    for end, gap in sorted(spikes):
        start = end - gap
        during = defaultdict(lambda: [0, 0.0, 0])
        for t, k, a, b, d in events:
            if t > end:
                break
            if k in ("win", "vblank"):
                continue
            # an event that overlaps the wait
            if t + d >= start and t <= end:
                s = during[k]
                s[0] += 1
                s[1] += d
                s[2] += b if k in ("cdread", "ioread", "vfsread") else 0
        nflips = during.pop("flip", [0])[0]
        desc = ", ".join(
            "%s x%d %.0fms%s" % (k, v[0], v[1], (" %dKB" % (v[2] // 1024)) if v[2] else "")
            for k, v in sorted(during.items(), key=lambda kv: -kv[1][1]))
        print("  at %8.2f s: %6.1f ms (flips during: %d)  %s" % (end / 1000.0, gap, nflips, desc or "-"))


if __name__ == "__main__":
    sys.exit(main())
