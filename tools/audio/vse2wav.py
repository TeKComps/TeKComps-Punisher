"""TeKComps: The Punisher's sound effects (.vse, in AUDIO.VPP) to WAV, with the Python standard library only.

    python -I vse2wav.py <in.vse> <out.wav> [rate]      (rate default 22050; measured: see the Lessons file)
    python -I vse2wav.py <in.vse> <out.raw> [rate] --raw   (mono 16-bit samples, no header)

A .vse is plain PS2 SPU ADPCM ("VAG" data without a header): 16-byte blocks, byte 0 = predictor << 4 | shift,
byte 1 = flags (bit 0 = end), 14 bytes = 28 four-bit samples (low nibble first). The output is the game's own sound:
it stays on this PC (never into git).
"""
import struct
import sys

COEF = [(0, 0), (60, 0), (115, -52), (98, -55), (122, -60)]


def decode(data):
    out = []
    h1 = h2 = 0
    for b in range(0, len(data) - 15, 16):
        pred = min(4, data[b] >> 4)
        shift = data[b] & 15
        flags = data[b + 1]
        f0, f1 = COEF[pred]
        for i in range(28):
            byte = data[b + 2 + i // 2]
            nib = (byte >> 4) if i & 1 else (byte & 15)
            s = (nib - 16 if nib >= 8 else nib) << 12
            s = (s >> shift) + ((h1 * f0 + h2 * f1 + 32) >> 6)
            s = max(-32768, min(32767, s))
            out.append(s)
            h2, h1 = h1, s
        if flags & 1 and b > 0:
            break
    return out


def main():
    src, dst = sys.argv[1], sys.argv[2]
    rate = int(sys.argv[3]) if len(sys.argv) > 3 and not sys.argv[3].startswith('--') else 22050
    samples = decode(open(src, 'rb').read())
    pcm = struct.pack('<%dh' % len(samples), *samples)
    with open(dst, 'wb') as f:
        if '--raw' not in sys.argv:
            f.write(b'RIFF' + struct.pack('<I', 36 + len(pcm)) + b'WAVEfmt ' +
                    struct.pack('<IHHIIHH', 16, 1, 1, rate, rate * 2, 2, 16) + b'data' + struct.pack('<I', len(pcm)))
        f.write(pcm)
    print('%s: %d samples, %.3f s at %d Hz' % (dst, len(samples), len(samples) / rate, rate))


if __name__ == '__main__':
    main()
