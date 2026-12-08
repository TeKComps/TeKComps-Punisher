import sys, struct, os
# Volition VPP v3 (PS2): header 0x800, then n entries of 32 bytes (name[24], size, csize), data aligned to 0x800.
src, out = sys.argv[1], sys.argv[2]
d = open(src, 'rb').read()
magic, ver, n = struct.unpack_from('<III', d, 0)
assert magic == 0x51890ACE, hex(magic)
os.makedirs(out, exist_ok=True)
align = lambda x: (x + 0x7FF) & ~0x7FF
pos = align(0x800 + n * 32)
for i in range(n):
    e = 0x800 + i * 32
    name = d[e:e+24].split(b'\0')[0].decode('latin-1')
    size, csize = struct.unpack_from('<II', d, e + 24)
    open(os.path.join(out, name), 'wb').write(d[pos:pos+size])
    print('%-28s %8d at 0x%x' % (name, size, pos))
    pos = align(pos + csize)
print('end 0x%x of 0x%x' % (pos, len(d)))
