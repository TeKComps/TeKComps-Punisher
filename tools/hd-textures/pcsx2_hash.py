"""PCSX2's texture and palette hashes (XXH3-64 over the swizzled 256-byte blocks / over the CLUT), pure Python."""
import struct
SECRET = bytes.fromhex('b8fe6c3923a44bbe7c01812cf721ad1cded46de9839097db7240a4a4b7b3671fcb79e64eccc0e578825ad07dccff7221b8084674f743248ee03590e6813a264c3c2852bb91c300cb88d0658b1b532ea371644897a20df94e3819ef46a9deacd8a8fa763fe39c343ff9dcbbc7c70b4f1d8a51e04bcdb45931c89f7ec9d9787364eac5ac8334d3ebc3c581a0fffa1363eb170ddd51b7f0da49d316552629d4689e2b16be587d47a1fc8ff8b8d17ad031ce45cb3a8f95160428afd7fbcabb4b407e')
assert len(SECRET) == 192
M = (1 << 64) - 1
P32 = (0x9E3779B1, 0x85EBCA77, 0xC2B2AE3D)
P64 = (0x9E3779B185EBCA87, 0xC2B2AE3D27D4EB4F, 0x165667B19E3779F9, 0x85EBCA77C2B2AE63, 0x27D4EB2F165667C5)
def fold(a, b):
    p = a * b; return (p ^ (p >> 64)) & M
def aval(h):
    h ^= h >> 37; h = h * 0x165667919E3779F9 & M; return h ^ (h >> 32)
K = [struct.unpack_from('<8Q', SECRET, 8 * i) for i in range(16)]
KS = struct.unpack_from('<8Q', SECRET, 128); KL = struct.unpack_from('<8Q', SECRET, 121); KM = struct.unpack_from('<8Q', SECRET, 11)
Q = struct.Struct('<8Q')
def u64(b, o): return struct.unpack_from('<Q', b, o)[0]
def xxh3(d):
    n = len(d)
    if n <= 240:
        if not 17 <= n <= 128: raise ValueError(n)
        h = n * P64[0] & M
        mix = lambda o, s: fold(u64(d, o) ^ u64(SECRET, s), u64(d, o + 8) ^ u64(SECRET, s + 8))
        if n > 32:
            if n > 64:
                if n > 96: h += mix(48, 96) + mix(n - 64, 112)
                h += mix(32, 64) + mix(n - 48, 80)
            h += mix(16, 32) + mix(n - 32, 48)
        h += mix(0, 0) + mix(n - 16, 16)
        return aval(h & M)
    a0, a1, a2, a3, a4, a5, a6, a7 = P32[2], P64[0], P64[1], P64[2], P64[3], P32[1], P64[4], P32[0]
    L = 0xFFFFFFFF
    stripes = (n - 1) // 64; up = Q.unpack_from
    def seq():
        for s in range(stripes): yield s * 64, K[s & 15], (s & 15) == 15
        yield n - 64, KL, False
    for o, k, scr in seq():
        v0, v1, v2, v3, v4, v5, v6, v7 = up(d, o)
        t = v0 ^ k[0]; a0 += (t & L) * (t >> 32) + v1
        t = v1 ^ k[1]; a1 += (t & L) * (t >> 32) + v0
        t = v2 ^ k[2]; a2 += (t & L) * (t >> 32) + v3
        t = v3 ^ k[3]; a3 += (t & L) * (t >> 32) + v2
        t = v4 ^ k[4]; a4 += (t & L) * (t >> 32) + v5
        t = v5 ^ k[5]; a5 += (t & L) * (t >> 32) + v4
        t = v6 ^ k[6]; a6 += (t & L) * (t >> 32) + v7
        t = v7 ^ k[7]; a7 += (t & L) * (t >> 32) + v6
        if scr:
            r = []
            for a, s in zip((a0, a1, a2, a3, a4, a5, a6, a7), KS):
                a &= M; r.append(((a ^ (a >> 47)) ^ s) * P32[0] & M)
            a0, a1, a2, a3, a4, a5, a6, a7 = r
    a = [x & M for x in (a0, a1, a2, a3, a4, a5, a6, a7)]
    h = n * P64[0] & M
    for i in range(4): h += fold(a[2 * i] ^ KM[2 * i], a[2 * i + 1] ^ KM[2 * i + 1])
    return aval(h & M)
# PSMT8: where pixel (y*16+x) of a 16x16 block lies in video memory (same table as runtime/gs/ps2_gs_psmt8.h)
T8 = [
    0, 4, 16, 20, 32, 36, 48, 52, 2, 6, 18, 22, 34, 38, 50, 54,
    8, 12, 24, 28, 40, 44, 56, 60, 10, 14, 26, 30, 42, 46, 58, 62,
    33, 37, 49, 53, 1, 5, 17, 21, 35, 39, 51, 55, 3, 7, 19, 23,
    41, 45, 57, 61, 9, 13, 25, 29, 43, 47, 59, 63, 11, 15, 27, 31,
    96, 100, 112, 116, 64, 68, 80, 84, 98, 102, 114, 118, 66, 70, 82, 86,
    104, 108, 120, 124, 72, 76, 88, 92, 106, 110, 122, 126, 74, 78, 90, 94,
    65, 69, 81, 85, 97, 101, 113, 117, 67, 71, 83, 87, 99, 103, 115, 119,
    73, 77, 89, 93, 105, 109, 121, 125, 75, 79, 91, 95, 107, 111, 123, 127,
    128, 132, 144, 148, 160, 164, 176, 180, 130, 134, 146, 150, 162, 166, 178, 182,
    136, 140, 152, 156, 168, 172, 184, 188, 138, 142, 154, 158, 170, 174, 186, 190,
    161, 165, 177, 181, 129, 133, 145, 149, 163, 167, 179, 183, 131, 135, 147, 151,
    169, 173, 185, 189, 137, 141, 153, 157, 171, 175, 187, 191, 139, 143, 155, 159,
    224, 228, 240, 244, 192, 196, 208, 212, 226, 230, 242, 246, 194, 198, 210, 214,
    232, 236, 248, 252, 200, 204, 216, 220, 234, 238, 250, 254, 202, 206, 218, 222,
    193, 197, 209, 213, 225, 229, 241, 245, 195, 199, 211, 215, 227, 231, 243, 247,
    201, 205, 217, 221, 233, 237, 249, 253, 203, 207, 219, 223, 235, 239, 251, 255,
]
INV = [0] * 256
for i, v in enumerate(T8): INV[v] = i          # swizzled byte -> y*16+x
def tex8(idx, w, h):
    """hash of a w x h 8-bit texture (w, h multiples of 16, at least one block)"""
    if w < 16 or h < 16: return xxh3(bytes(idx))
    out = []
    for y in range(0, h, 16):
        rows = [idx[(y + r) * w:(y + r + 1) * w] for r in range(16)]
        for x in range(0, w, 16):
            b = b''.join(r[x:x + 16] for r in rows); out.append(bytes([b[i] for i in INV]))
    return xxh3(b''.join(out))
