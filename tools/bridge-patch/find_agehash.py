"""Find PCSX2's GSTextureCache::AgeHashCache in rrv-pcsx2-gs-bridge.dll (no symbols): code that compares a size with
800 (0x320 / 0x321) and, close by, an age with 30 (0x1E / 0x1F). Every function in the .pdata table is disassembled;
each instruction with 800 as an immediate is listed with any 30-compare within +-600 bytes.
    python -I find_agehash.py <dll>"""
import sys
import pefile
import capstone

dll = sys.argv[1]
pe = pefile.PE(dll, fast_load=False)
base = pe.OPTIONAL_HEADER.ImageBase
text = [s for s in pe.sections if s.Name.rstrip(b'\0') == b'.text'][0]
data = text.get_data()
tva = text.VirtualAddress
funcs = sorted((e.struct.BeginAddress, e.struct.EndAddress) for e in pe.DIRECTORY_ENTRY_EXCEPTION)
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)


def fileoff(rva):
    return rva - tva + text.PointerToRawData


n = 0
for b, e in funcs:
    if b < tva or e > tva + len(data):
        continue
    chunk = data[b - tva:e - tva]
    if b'\x20\x03\x00\x00' not in chunk and b'\x21\x03\x00\x00' not in chunk:
        continue
    ins = list(md.disasm(chunk, base + b))
    c800 = [i for i in ins if i.op_str.endswith(('0x320', '0x321')) or '0x320]' in i.op_str]
    if not c800:
        continue
    c30 = [i for i in ins if i.mnemonic == 'cmp' and i.op_str.endswith((', 0x1e', ', 0x1f'))]
    near = [j for j in c30 if any(abs(j.address - i.address) < 600 for i in c800)]
    if not near:
        continue
    n += 1
    print('function RVA 0x%X-0x%X (%d bytes)' % (b, e, e - b))
    for i in sorted(c800 + near, key=lambda x: x.address):
        print('   RVA 0x%X file 0x%X  %-5s %-28s bytes %s' % (i.address - base, fileoff(i.address - base), i.mnemonic,
                                                            i.op_str, i.bytes.hex()))
print(n, 'candidates')
