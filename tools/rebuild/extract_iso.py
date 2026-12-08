# Extract every file from a PS2 ISO9660 disc image into a folder. Resumable: skips files already complete.
import sys, struct, os
iso, out = sys.argv[1], sys.argv[2]
f = open(iso, 'rb')
def sec(n, cnt=1): f.seek(n*2048); return f.read(cnt*2048)
pvd = sec(16); assert pvd[1:6] == b'CD001'
def readdir(lba, size):
    d = sec(lba, (size+2047)//2048)[:size]; i = 0; r_ = []
    while i < len(d):
        l = d[i]
        if l == 0: i = (i//2048+1)*2048; continue
        r = d[i:i+l]; name = r[33:33+r[32]]
        if name not in (b'\x00', b'\x01'):
            r_.append((name.decode('latin1').split(';')[0], struct.unpack('<I', r[2:6])[0], struct.unpack('<I', r[10:14])[0], bool(r[25] & 2)))
        i += l
    return r_
n = 0; tot = 0
def walk(lba, size, path):
    global n, tot
    os.makedirs(path, exist_ok=True)
    for name, l, s, isd in readdir(lba, size):
        p = os.path.join(path, name)
        if isd: walk(l, s, p); continue
        if os.path.exists(p) and os.path.getsize(p) == s: n += 1; tot += s; continue
        f.seek(l*2048); left = s
        with open(p + '.part', 'wb') as o:
            while left:
                b = f.read(min(left, 8 << 20)); o.write(b); left -= len(b)
        os.replace(p + '.part', p); n += 1; tot += s
root = pvd[156:190]
walk(struct.unpack('<I', root[2:6])[0], struct.unpack('<I', root[10:14])[0], out)
print('files', n, 'bytes', tot)
