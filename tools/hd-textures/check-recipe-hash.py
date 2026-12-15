"""TeKComps release check for level-recipe.tsv (v1.0.11): does each line name the texture the game really draws?
A replacement's name is PCSX2's own hash of the pixels and of the palette (<pixels>-<palette>-<size bits>.png), so the
disc data itself says whether a line is right: no dev pack and no picture comparison needed. Exit 1 if any is wrong.
Not checked this way (listed as "can't tell"): =page / =sheet (leftover video memory is part of the hash; for =page the
palette is still checked), =fit, names with a region or without a palette.
  python check-recipe-hash.py <disc folder> [<level-recipe.tsv>] [--cant-tell-out <file>]
The recipe defaults to tools/scripts/hd/level-recipe.tsv. --cant-tell-out writes the names this check can't tell, one per
line, for check-recipe.ps1 -Names (it compares those with TeK's dev pack). Lives in tools/hd-textures (a release check,
not shipped to players); reads disc-textures.py from tools/scripts/hd."""
import importlib.util, os, struct, sys, zlib
here = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, here)
from pcsx2_hash import tex8, xxh3  # noqa: E402
HD = os.path.join(os.path.dirname(here), 'scripts', 'hd')
spec = importlib.util.spec_from_file_location('disc_textures', os.path.join(HD, 'disc-textures.py'))
D = importlib.util.module_from_spec(spec); spec.loader.exec_module(D)


def raw(d, which):
    """an 8-bit texture's (w, h, pixels, palette in color order), or None"""
    index, frame, mip = D.split_entry(which)
    e = 0x20 + index * 0x30
    off = struct.unpack_from('<I', d, e)[0]; w, h = struct.unpack_from('<HH', d, e + 4)
    size, pal = struct.unpack_from('<II', d, e + 0x28)
    if pal != 1024:
        return None
    off += size * frame; p = d[off:off + 1024]; o = off + 1024
    for _ in range(mip):
        o += w * h; w //= 2; h //= 2
    return w, h, d[o:o + w * h], b''.join(p[k * 4:k * 4 + 4] for k in D.CSM)


def main():
    args = sys.argv[1:]; cant_out = None
    if '--cant-tell-out' in args:
        i = args.index('--cant-tell-out'); cant_out = args[i + 1]; del args[i:i + 2]
    disc = args[0]
    recipe = args[1] if len(args) > 1 else os.path.join(HD, 'level-recipe.tsv')
    lines = [l.rstrip('\n').split('\t') for l in open(recipe, encoding='utf-8') if l.strip() and l[0] != '#']
    work = {}; cant = []; right = page = 0; wrong = []
    for r in lines:
        key = r[0].split('.')[0].split('-')
        if len(key) != 3 or r[1] in ('=sheet', '=fit'):
            cant.append(r[0]); continue
        vpp, peg, entry = r[3].split('|') if r[1] == '=page' else r[1:4]
        work.setdefault(vpp, []).append((r[0], key, peg.lower(), entry, r[1] == '=page'))
    for vpp, items in sorted(work.items()):
        files = D.vpp_files(os.path.join(disc, *vpp.split('\\'))); un = {}
        for name, key, peg, entry, is_page in items:
            if peg not in un:
                b = files.get(peg, b''); un[peg] = zlib.decompressobj().decompress(b) if b[:1] == b'\x78' else b
            got = raw(un[peg], entry) if un[peg] else None
            if not got:
                cant.append(name); continue
            w, h, px, pal = got
            if xxh3(pal) != int(key[1], 16): wrong.append((name, 'another palette', vpp, peg, entry))
            elif is_page: page += 1
            elif tex8(px, w, h) != int(key[0], 16): wrong.append((name, 'other pixels', vpp, peg, entry))
            else: right += 1
    print('recipe hash check: %d right, %d =page with the right palette, %d wrong, %d can\'t tell' % (right, page, len(wrong), len(cant)))
    for w in wrong: print('  WRONG (%s): %s <- %s %s %s' % (w[1], w[0], *w[2:]))
    if cant_out:
        with open(cant_out, 'w', encoding='utf-8', newline='\n') as f:
            f.write(''.join(n + '\n' for n in sorted(cant)))
    return 1 if wrong else 0


if __name__ == '__main__':
    sys.exit(main())
