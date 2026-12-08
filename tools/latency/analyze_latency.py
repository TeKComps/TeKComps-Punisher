"""TeKComps input lag: pair each injected mouse turn ("[latency] input N qpc T" in the game's run-log) with the first
screen picture after it that changed a lot (tek-latency.exe's CSV), and print the input-to-screen times.

   python analyze_latency.py <run-log.txt> <capture.csv> [label]

"A lot" = more than 4x the 90th percentile of the change between pictures in the 0.5 s before the input (the scene's
own motion), and at least 3 gray levels a sample. An input with no such picture within 300 ms is counted as missed.
"""
import re
import statistics
import sys


def main():
    log_path, csv_path = sys.argv[1], sys.argv[2]
    label = sys.argv[3] if len(sys.argv) > 3 else ''
    inputs = []
    pattern = re.compile(r'\[latency\] input (\d+) qpc (\d+)')
    with open(log_path, encoding='utf-8', errors='replace') as f:
        for line in f:
            m = pattern.search(line)
            if m:
                inputs.append(int(m.group(2)))
    freq = None
    frames = []
    with open(csv_path, encoding='utf-8') as f:
        for line in f:
            if line.startswith('# qpc_freq'):
                freq = int(line.split()[2])
                continue
            if not line[0].isdigit():
                continue
            q, d, _ = line.strip().split(',')
            frames.append((int(q), float(d)))
    if not freq or not frames or not inputs:
        print(f'{label}: nothing to pair (inputs {len(inputs)}, pictures {len(frames)})')
        return
    lat = []
    missed = 0
    j = 0
    for t in inputs:
        while j < len(frames) and frames[j][0] < t:
            j += 1
        before = [d for q, d in frames[max(0, j - 200):j] if t - q <= freq // 2]
        base = sorted(before)[int(len(before) * 0.9)] if before else 0.0
        threshold = max(3.0, base * 4.0)
        hit = None
        k = j
        while k < len(frames) and frames[k][0] - t <= freq * 0.3:
            if frames[k][1] > threshold:
                hit = frames[k][0]
                break
            k += 1
        if hit is None:
            missed += 1
        else:
            lat.append((hit - t) * 1000.0 / freq)
    if not lat:
        print(f'{label}: {len(inputs)} inputs, none seen on screen')
        return
    lat.sort()
    p90 = lat[min(len(lat) - 1, int(len(lat) * 0.9))]
    print(f'{label}: {len(lat)} of {len(inputs)} inputs seen; input to screen median {statistics.median(lat):.1f} ms, '
          f'average {statistics.mean(lat):.1f}, 90% {p90:.1f}, best {lat[0]:.1f}, worst {lat[-1]:.1f}; missed {missed}')


if __name__ == '__main__':
    main()
