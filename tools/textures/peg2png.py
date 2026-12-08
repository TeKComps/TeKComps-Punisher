"""TeKComps: The Punisher's PEG texture files (Volition "GEKV" v7, PS2) to PNG, with the Python standard library only.

    python -I peg2png.py <file.peg or folder> <out folder>

Layout (worked out from the game's own files): header 0x20 bytes ("GEKV", version 7, header size, data size,
count at +0x10), then one 0x30-byte entry per texture: +0x00 data offset, +0x04 width (16 bit), +0x06 height,
+0x08 format bytes, +0x10 name (24 bytes), +0x28 data size, +0x2C palette size. The data is the palette first
(RGBA, PS2 alpha 0x80 = opaque, in the GS's CSM1 order: in each 32 colors, 8-15 and 16-23 swapped), then one index
per pixel (8 bit) or two (4 bit, low nibble first), rows top to bottom; with no palette, 32-bit RGBA pixels.
Pictures come out with alpha 0-255. Output stays on this PC (it is the game's own art: never into git).
"""
import os
import struct
import sys
import zlib


def write_png(path, w, h, rgba):
    raw = b''.join(b'\0' + rgba[y * w * 4:(y + 1) * w * 4] for y in range(h))

    def chunk(kind, data):
        c = struct.pack('>I', len(data)) + kind + data
        return c + struct.pack('>I', zlib.crc32(kind + data) & 0xFFFFFFFF)

    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n')
        f.write(chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)))
        f.write(chunk(b'IDAT', zlib.compress(raw, 9)))
        f.write(chunk(b'IEND', b''))


def alpha(a):
    return min(255, a * 2)


def convert(peg, out):
    d = open(peg, 'rb').read()
    if d[:4] != b'GEKV':
        return 0
    count = struct.unpack_from('<I', d, 0x10)[0]
    done = 0
    for i in range(count):
        e = 0x20 + i * 0x30
        off = struct.unpack_from('<I', d, e)[0]
        w, h = struct.unpack_from('<HH', d, e + 4)
        name = d[e + 0x10:e + 0x28].split(b'\0')[0].decode('latin-1')
        size, pal = struct.unpack_from('<II', d, e + 0x28)
        if w == 0 or h == 0 or off + size > len(d):
            print('  skip %s (%dx%d)' % (name, w, h))
            continue
        pixels = size - pal
        rgba = bytearray(w * h * 4)
        if pal in (1024, 64):
            n = pal // 4
            colors = [d[off + k * 4:off + k * 4 + 4] for k in range(n)]
            if n == 256:  # CSM1: swap 8-15 / 16-23 in each 32
                fixed = list(colors)
                for k in range(256):
                    j = (k & ~0x18) | ((k & 0x08) << 1) | ((k & 0x10) >> 1)
                    fixed[k] = colors[j]
                colors = fixed
            colors = [bytes((c[0], c[1], c[2], alpha(c[3]))) for c in colors]
            src = off + pal
            if pixels >= w * h:
                for p in range(w * h):
                    rgba[p * 4:p * 4 + 4] = colors[d[src + p]]
            elif pixels * 2 >= w * h:
                for p in range(w * h):
                    b = d[src + p // 2]
                    rgba[p * 4:p * 4 + 4] = colors[(b >> 4) if p & 1 else (b & 15)]
            else:
                print('  skip %s (%dx%d, %d bytes)' % (name, w, h, pixels))
                continue
        elif pixels >= w * h * 4:
            for p in range(w * h):
                c = d[off + p * 4:off + p * 4 + 4]
                rgba[p * 4:p * 4 + 4] = bytes((c[0], c[1], c[2], alpha(c[3])))
        else:
            print('  skip %s (%dx%d, pal %d, %d bytes)' % (name, w, h, pal, size))
            continue
        base = os.path.splitext(os.path.basename(peg))[0]
        target = os.path.join(out, '%s__%s.png' % (base, os.path.splitext(name)[0]))
        write_png(target, w, h, bytes(rgba))
        print('  %s %dx%d -> %s' % (name, w, h, os.path.basename(target)))
        done += 1
    return done


def main():
    src, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    files = [src] if os.path.isfile(src) else [os.path.join(r, f) for r, _, fs in os.walk(src) for f in fs
                                                  if f.lower().endswith('.peg')]
    total = 0
    for f in sorted(files):
        print(f)
        total += convert(f, out)
    print('%d pictures' % total)


if __name__ == '__main__':
    main()
