"""TeKComps: keep PCSX2's texture cache entries (and so the HD replacement textures) on the graphics card longer.

PCSX2 2.8.2 GSTextureCache::AgeHashCache (pcsx2/GS/Renderers/HW/GSTextureCache.cpp) drops a cached texture after 30
frames without use, and the oldest ones when more than 800 are cached. A dropped HD replacement texture is created and
uploaded again (full size, on PCSX2's renderer thread) the next time it is seen: turning the camera in a level with the
HD level textures re-uploads tens of MB per frame (Dec 7 measurement: 45-50 pictures/s while turning, input lag
70 -> 221 ms). This writes a COPY of rrv-pcsx2-gs-bridge.dll with larger limits; the original is never changed.

The patch is five same-length immediates in that one function (found by tools/bridge-patch/find_agehash.py's pattern;
every original byte is checked first, so a different DLL is refused):
  cmp rax, 0x321                 (size > 800)          -> size > MAX
  cmp ax, 0x1f    (66 83 F8 1F)  (++age > 30)          -> cmp ax, imm16 (66 3D lo hi): ++age > AGE
  cmp qword [rsi+0x30d8], 0x321  (size > 800)          -> MAX + 1
  cmp rax, 0x320                 (size <= 800 -> done) -> MAX
  mov eax, 0xfffffce0            (size - 800)          -> -MAX

    python -I patch_hash_cache.py <original dll> <output dll> [age frames, default 3600] [max entries, default 8000]
"""
import hashlib
import struct
import sys

ORIGINAL_SHA256 = None   # filled by the first run's print; any DLL with the exact bytes below is accepted

# file offsets of the five instructions in rrv-pcsx2-gs-bridge.dll as shipped with engine 2 (Dec 2026)
PATCHES = [
    (0x2362D4, bytes.fromhex('483d21030000'), lambda age, mx: b'\x48\x3d' + struct.pack('<I', mx + 1)),
    (0x236357, bytes.fromhex('6683f81f'), lambda age, mx: b'\x66\x3d' + struct.pack('<H', age + 1)),
    (0x236383, bytes.fromhex('4881bed830000021030000'), lambda age, mx: bytes.fromhex('4881bed8300000') + struct.pack('<I', mx + 1)),
    (0x2363DD, bytes.fromhex('483d20030000'), lambda age, mx: b'\x48\x3d' + struct.pack('<I', mx)),
    (0x236414, bytes.fromhex('b8e0fcffff'), lambda age, mx: b'\xb8' + struct.pack('<i', -mx)),
]


def main(src, dst, age=3600, mx=8000):
    age, mx = int(age), int(mx)
    if not (31 <= age <= 65000 and 801 <= mx <= 1000000):
        sys.exit('age must be 31..65000 frames, max 801..1000000 entries')
    data = bytearray(open(src, 'rb').read())
    print('original sha256', hashlib.sha256(data).hexdigest())
    for off, old, new in PATCHES:
        if data[off:off + len(old)] != old:
            sys.exit('not the expected bytes at 0x%X (%s, expected %s): a different bridge DLL, nothing written'
                     % (off, data[off:off + len(old)].hex(), old.hex()))
    for off, old, new in PATCHES:
        b = new(age, mx)
        assert len(b) == len(old)
        data[off:off + len(old)] = b
    open(dst, 'wb').write(data)
    print('patched sha256 ', hashlib.sha256(data).hexdigest())
    print('written %s: textures kept %d frames unused (was 30), up to %d cached (was 800)' % (dst, age, mx))


if __name__ == '__main__':
    if len(sys.argv) not in (3, 4, 5):
        sys.exit(__doc__)
    main(*sys.argv[1:])
