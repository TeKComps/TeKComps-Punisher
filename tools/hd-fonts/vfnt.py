"""Per-glyph u, v, width of the game's four fonts from an EE snapshot -> JSON (for the HD font tool).
vfnt2.py <ee.bin> <out.json>"""
import sys, struct, json
ee = open(sys.argv[1], 'rb').read()
fonts = {'hud': 0x6FC068, 'interface': 0x6FD5C8, 'title': 0x6FF138, 'score': 0x705148}
def u32(a): return struct.unpack_from('<I', ee, a)[0]
out = {}
for name, base in fonts.items():
    count, first = u32(base + 0x0C), u32(base + 0x10)
    t, ua, va = u32(base + 0x2C), u32(base + 0x38), u32(base + 0x3C)
    gl = []
    for i in range(count):
        sp, w, off, kern = struct.unpack_from('<4I', ee, t + i * 16)
        u, v = u32(ua + 4 * i), u32(va + 4 * i)
        gl.append({'code': first + i, 'spacing': sp, 'width': w, 'u': u, 'v': v})
    vs = sorted(set(g['v'] for g in gl))
    maxu = max(g['u'] + g['width'] for g in gl)
    print(f'{name}: h14={u32(base+0x14)} h18={u32(base+0x18)} rows v={vs[:20]} max u+w={maxu} maxv={max(vs)}')
    out[name] = {'h14': u32(base + 0x14), 'h18': u32(base + 0x18), 'glyphs': gl}
json.dump(out, open(sys.argv[2], 'w'), indent=0)
