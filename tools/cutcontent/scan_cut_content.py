# The Punisher (PS2): find disc files nothing seems to use (TeKComps, Dec 7 2026; Claude for TeK).
# Reads an unpacked disc (every VPP unpacked by tools/textures/vppx.py into <vpp-dir>\<archive>.VPP\) plus the game's
# program and lists each asset name that appears in no table, level, other asset or the program. A name found nowhere
# is a strong hint of cut or left-over content, not proof (a name can be built at run time, e.g. "wz_%02d_%02d.bik").
#   python -I scan_cut_content.py <disc-dir> <vpp-dir> <out.tsv>
import os, re, sys, collections

disc, vppdir, out = sys.argv[1], sys.argv[2], sys.argv[3]
ASSET_EXT = {'.rfa', '.rfe', '.peg', '.rfm', '.rma', '.rfc', '.vse', '.vmu', '.rfl', '.dbr', '.btz', '.bik', '.vf2', '.tga', '.v3d', '.vfx', '.wav'}
TEXT_EXT = {'.tbl', '.tbx', '.txt'}

# where each asset lives (an asset can sit in several archives)
where = collections.defaultdict(set)
sizes = {}
blobs = []  # (archive\file, bytes) of everything that can name other files
for root, dirs, files in os.walk(vppdir):
    arch = os.path.relpath(root, vppdir)
    for f in files:
        if f == '_list.txt':
            continue
        p = os.path.join(root, f)
        low = f.lower()
        where[low].add(arch)
        sizes[low] = os.path.getsize(p)
        ext = os.path.splitext(low)[1]
        if ext in TEXT_EXT or ext in ('.rfl', '.rfc', '.rfm', '.vfx', '.rfe', '.vmu', '.dbr', '.btz', '.peg', '.rma', '.rfa', '.vse'):
            with open(p, 'rb') as fh:
                blobs.append((arch + '\\' + f, fh.read()))
# the movies and the program
for root, dirs, files in os.walk(os.path.join(disc, 'DATA', 'MOVIES')):
    for f in files:
        low = f.lower()
        where[low].add(os.path.relpath(root, disc))
        sizes[low] = os.path.getsize(os.path.join(root, f))
with open(os.path.join(disc, 'SLUS_208.64'), 'rb') as fh:
    blobs.append(('SLUS_208.64 (the game program)', fh.read()))

# every printable run of 4+ characters in each blob, lower case, with the blob it came from
mentions = collections.defaultdict(set)
token = re.compile(rb'[\x20-\x7e]{4,}')
for name, data in blobs:
    for m in token.finditer(data):
        s = m.group().decode('latin-1').lower()
        for w in re.findall(r'[a-z0-9_\-~\.]+', s):
            mentions[w].add(name)
            stem = os.path.splitext(w)[0]
            if stem != w:
                mentions[stem + '#stem'].add(name)

rows = []
for asset in sorted(where):
    ext = os.path.splitext(asset)[1]
    if ext not in ASSET_EXT:
        continue
    stem = os.path.splitext(asset)[0]
    own = {a + '\\' + asset for a in where[asset]}
    found = set(mentions.get(asset, set())) | set(mentions.get(stem, set())) | set(mentions.get(stem + '#stem', set()))
    # a name only inside the file itself (a texture's own header) doesn't count
    found = {b for b in found if b.lower() not in {o.lower() for o in own}}
    rows.append((asset, ext, sizes.get(asset, 0), len(found), ';'.join(sorted(where[asset]))[:200], ';'.join(sorted(found))[:300]))

with open(out, 'w', encoding='utf-8') as fh:
    fh.write('asset\ttype\tbytes\tnamed_by_count\tarchives\tnamed_by\n')
    for r in rows:
        fh.write('\t'.join(str(x) for x in r) + '\n')
unused = [r for r in rows if r[3] == 0]
by = collections.Counter(r[1] for r in unused)
print('assets checked: %d, named nowhere: %d' % (len(rows), len(unused)))
for ext, n in by.most_common():
    print('  %s %d' % (ext, n))
