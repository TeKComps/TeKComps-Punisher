"""TeKComps (Dec 9, 2026): the 1x pictures for the HD level textures, taken from the player's own disc.
level-recipe.tsv says, for each HD replacement picture, which texture on the disc it was made from (archive, texture
file, entry). This writes that texture as <replacement name>.png into <out> (the PS2's own alpha, 0x80 = solid, the
way PCSX2 dumps keep it), ready for upscale-textures.ps1. Pure Python, no extra modules.
Two more kinds of line (v1.0.5): "=fit" = one disc texture shrunk to the size PCSX2 saw (a smaller mip level), and
"=sheet" = several disc textures side by side in video memory, the way PCSX2 saw them as one picture:
  <name> TAB =fit|=sheet TAB <W>x<H> TAB <archive>|<texture file>|<entry>|<x>|<y>[;...] TAB <scale>
Two more (v1.0.11, matched by PCSX2's own hashes, check-recipe-hash.py): an entry can name an animation frame or a
smaller mip level, "182:9" = frame 9 (from 0), "182/1" = mip level 1 (half size); and "=page" = a texture whose size
is not a power of two, at the top left of the page PCSX2 saw (the rest is leftover video memory the game never draws:
filled with the texture's last column / row, so its edge stays clean):
  <name> TAB =page TAB <W>x<H> TAB <archive>|<texture file>|<entry> TAB <scale>
  python disc-textures.py <disc folder> <level-recipe.tsv> <out folder>"""
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'textures'))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'textures'))
from peg2png import write_png  # noqa: E402

CSM = [(k & ~0x18) | ((k & 0x08) << 1) | ((k & 0x10) >> 1) for k in range(256)]


def vpp_files(path):
    """Volition VPP v3: name -> bytes (the files in it, read once)."""
    d = open(path, 'rb').read()
    magic, ver, n = struct.unpack_from('<III', d, 0)
    if magic != 0x51890ACE:
        raise ValueError('not a VPP: ' + path)
    align = lambda x: (x + 0x7FF) & ~0x7FF
    pos = align(0x800 + n * 32)
    out = {}
    for i in range(n):
        e = 0x800 + i * 32
        name = d[e:e + 24].split(b'\0')[0].decode('latin-1')
        size, csize = struct.unpack_from('<II', d, e + 24)
        out[name.lower()] = d[pos:pos + size]
        pos = align(pos + csize)
    return out


def split_entry(text):
    """'182' / '182:9' (frame) / '182/1' (mip level) -> entry, frame, mip"""
    frame = mip = 0
    if ':' in text:
        text, frame = text.split(':')
    elif '/' in text:
        text, mip = text.split('/')
    return int(text), int(frame), int(mip)


def peg_entry(d, which):
    """One texture of a PEG file -> (w, h, rgba bytes) with the PS2's alpha, or None."""
    index, frame, mip = split_entry(str(which))
    if d[:2] == b'\x78\xda':
        try:
            d = zlib.decompress(d)
        except zlib.error:
            d = zlib.decompressobj().decompress(d)
    if d[:4] != b'GEKV' or index >= struct.unpack_from('<I', d, 0x10)[0]:
        return None
    e = 0x20 + index * 0x30
    off = struct.unpack_from('<I', d, e)[0]
    w, h = struct.unpack_from('<HH', d, e + 4)
    size, pal = struct.unpack_from('<II', d, e + 0x28)
    if w == 0 or h == 0 or off + size > len(d):
        return None
    if frame:   # an animation (.vbm): byte 11 = how many frames, each with its own palette, one after the other
        if frame >= d[e + 11]:
            return None
        off += size * frame
        if off + size > len(d):
            return None
    skip = 0
    for _ in range(mip):   # the mip levels follow the full-size picture
        skip += w * h if pal == 1024 else w * h // 2
        w //= 2; h //= 2
    if w == 0 or h == 0:
        return None
    pixels = size - pal - skip
    if pal in (1024, 64):
        n = pal // 4
        colors = [d[off + k * 4:off + k * 4 + 4] for k in range(n)]
        if n == 256:
            colors = [colors[CSM[k]] for k in range(256)]
        src = off + pal + skip
        if pixels >= w * h:
            return w, h, b''.join(colors[b] for b in d[src:src + w * h])
        if pixels * 2 >= w * h:
            two = [colors[b & 15] + colors[b >> 4] for b in range(256)]
            return w, h, b''.join(two[b] for b in d[src:src + (w * h + 1) // 2])[:w * h * 4]
        return None
    if pixels >= w * h * 4:
        return w, h, d[off:off + w * h * 4]
    return None


def shrink(w, h, rgba, W, H):
    """Box-average a w x h RGBA picture down to W x H (each output pixel = the mean of its source block)."""
    out = bytearray(W * H * 4)
    for Y in range(H):
        y0, y1 = Y * h // H, max(Y * h // H + 1, (Y + 1) * h // H)
        for X in range(W):
            x0, x1 = X * w // W, max(X * w // W + 1, (X + 1) * w // W)
            acc = [0, 0, 0, 0]; n = 0
            for y in range(y0, y1):
                row = (y * w + x0) * 4
                for i in range(row, row + (x1 - x0) * 4, 4):
                    acc[0] += rgba[i]; acc[1] += rgba[i + 1]; acc[2] += rgba[i + 2]; acc[3] += rgba[i + 3]; n += 1
            o = (Y * W + X) * 4
            out[o:o + 4] = bytes((a + n // 2) // n for a in acc)
    return bytes(out)


def build(kind, size, parts, open_vpp):
    """An =fit or =sheet picture from its disc textures; None when one is missing."""
    W, H = (int(v) for v in size.split('x'))
    if kind == '=page':
        vpp, peg, entry = parts.split('|')
        files = open_vpp(vpp)
        got = peg_entry(files[peg.lower()], entry) if files and peg.lower() in files else None
        if not got or got[0] > W or got[1] > H:
            return None
        w, h, rgba = got
        rows = [rgba[y * w * 4:(y + 1) * w * 4] + rgba[((y + 1) * w - 1) * 4:(y + 1) * w * 4] * (W - w) for y in range(h)]
        return b''.join(rows + [rows[-1]] * (H - h))
    canvas = bytearray(W * H * 4)
    for part in parts.split(';'):
        vpp, peg, entry, x, y = part.split('|')
        files = open_vpp(vpp)
        got = peg_entry(files[peg.lower()], entry) if files and peg.lower() in files else None
        if not got:
            return None
        w, h, rgba = got
        if kind == '=fit':
            return rgba if (w, h) == (W, H) else shrink(w, h, rgba, W, H)
        x, y = int(x), int(y)
        cw = min(w, W - x)
        for row in range(min(h, H - y)):
            dst = ((y + row) * W + x) * 4
            canvas[dst:dst + cw * 4] = rgba[row * w * 4:(row * w + cw) * 4]
    return bytes(canvas)


def main():
    disc, recipe, out = sys.argv[1], sys.argv[2], sys.argv[3]
    os.makedirs(out, exist_ok=True)
    by_vpp = {}; built = []
    for line in open(recipe, encoding='utf-8'):
        if line.startswith('#') or not line.strip():
            continue
        name, vpp, peg, entry, scale = line.rstrip('\n').split('\t')
        if vpp in ('=fit', '=sheet', '=page'):
            built.append((name, vpp, peg, entry))
            continue
        by_vpp.setdefault(vpp, []).append((name, peg.lower(), entry))
    made = missing = 0
    for vpp, items in sorted(by_vpp.items()):
        path = os.path.join(disc, *vpp.split('\\'))
        try:
            files = vpp_files(path)
        except (OSError, ValueError):
            missing += len(items)
            continue
        for name, peg, entry in items:
            target = os.path.join(out, name)
            if os.path.exists(target):
                made += 1
                continue
            got = peg_entry(files[peg], entry) if peg in files else None
            if not got:
                missing += 1
                continue
            w, h, rgba = got
            write_png(target, w, h, rgba)
            made += 1
    opened = {}

    def open_vpp(vpp):
        if vpp not in opened:
            if len(opened) > 8:
                opened.clear()
            try:
                opened[vpp] = vpp_files(os.path.join(disc, *vpp.split(chr(92))))
            except (OSError, ValueError):
                opened[vpp] = None
        return opened[vpp]

    for name, kind, size, parts in sorted(built, key=lambda b: b[3]):
        target = os.path.join(out, name)
        if not os.path.exists(target):
            rgba = build(kind, size, parts, open_vpp)
            if rgba is None:
                missing += 1
                continue
            W, H = (int(v) for v in size.split('x'))
            write_png(target, W, H, rgba)
        made += 1
    print('disc textures: %d made, %d not found' % (made, missing))
    return 0 if made else 1


if __name__ == '__main__':
    sys.exit(main())
