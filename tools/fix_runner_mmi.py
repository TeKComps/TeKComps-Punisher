"""Fix wrong MMI translations in the already-generated runner (PS2Recomp/ps2xRuntime/src/runner).

TeKComps, Dec 5 2026. The recompiler (ps2xRecomp/src/lib/mmi_translation_helpers.cpp) is fixed for the next
regeneration; regenerating needs the VM workspace. fix_lines() turns the old generated lines into exactly what the
fixed recompiler emits. It only touches code right after an instruction's disassembly comment, and it is safe to run
twice (fixed lines no longer match).

Today it is used by make_mmi_fix_overrides.py, which writes FIXED COPIES into overrides/ (the generated runner itself
is never edited). Running this file directly rewrites runner files in place: only for a sync.py-style pipeline step.

  pmulth  -> ps2_pmulth(ctx, rd, rs, rt);       (was: all products summed into one number)
  psubuh  -> _mm_subs_epu16                     (was: wrapping subtract)
  padduh  -> _mm_adds_epu16                     (was: wrapping add)
  pexeh / pexch / pexcw / prot3w -> PS2_ macros (were: wrong shuffles)

In The Punisher only Bink's four YUV->RGB kernels (0x338BD8, 0x338F48, 0x339378, 0x339728) use pmulth/psubuh: the
movies had wrong colors and a comb pattern. PINTEH and PEXEW were wrong too, but those go through runtime macros
(ps2_runtime_macros.h) and need no change here.

Usage: python fix_runner_mmi.py <runner dir> [--dry-run]
"""
import os
import re
import sys

COMMENT = re.compile(r'^\s*// 0x[0-9a-fA-F]+: 0x[0-9a-fA-F]+\s+([a-z0-9]+)\b')
SHUFFLE_MACRO = {'pexeh': 'PS2_PEXEH', 'pexch': 'PS2_PEXCH', 'pexcw': 'PS2_PEXCW', 'prot3w': 'PS2_PROT3W'}
PMULTH_START = re.compile(r'^(\s*)\{ __m128i prod = _mm_madd_epi16\(GPR_VEC\(ctx, (\d+)\), GPR_VEC\(ctx, (\d+)\)\);')
PMULTH_END = re.compile(r'SET_GPR_U64\(ctx, (\d+), result\); \}')
SHUFFLE_LINE = re.compile(r'^(\s*)SET_GPR_VEC\(ctx, (\d+), _mm_shuffle\w*\(.*GPR_VEC\(ctx, (\d+)\).*\);\s*$')
LOOKAHEAD = 4


def fix_lines(lines, counts):
    out = []
    i = 0
    changed = False
    while i < len(lines):
        line = lines[i]
        out.append(line)
        m = COMMENT.match(line)
        i += 1
        if not m:
            continue
        op = m.group(1)
        if op not in ('pmulth', 'psubuh', 'padduh') and op not in SHUFFLE_MACRO:
            continue
        for j in range(i, min(i + LOOKAHEAD, len(lines))):
            code = lines[j]
            if COMMENT.match(code):
                break
            eol = code[len(code.rstrip('\r\n')):]
            if op == 'pmulth':
                s = PMULTH_START.match(code)
                if not s:
                    continue
                end = None
                for k in range(j, min(j + 12, len(lines))):
                    e = PMULTH_END.search(lines[k])
                    if e:
                        end = (k, e.group(1))
                        break
                if end is None:
                    break
                out.extend(lines[i:j])
                out.append('%sps2_pmulth(ctx, %s, %s, %s);%s' % (s.group(1), end[1], s.group(2), s.group(3), eol))
                i = end[0] + 1
                counts[op] = counts.get(op, 0) + 1
                changed = True
                break
            if op == 'psubuh' and '_mm_sub_epi16(' in code:
                out.extend(lines[i:j])
                out.append(code.replace('_mm_sub_epi16(', '_mm_subs_epu16(', 1))
                i = j + 1
                counts[op] = counts.get(op, 0) + 1
                changed = True
                break
            if op == 'padduh' and '_mm_add_epi16(' in code:
                out.extend(lines[i:j])
                out.append(code.replace('_mm_add_epi16(', '_mm_adds_epu16(', 1))
                i = j + 1
                counts[op] = counts.get(op, 0) + 1
                changed = True
                break
            if op in SHUFFLE_MACRO:
                s = SHUFFLE_LINE.match(code)
                if not s:
                    continue
                out.extend(lines[i:j])
                out.append('%sSET_GPR_VEC(ctx, %s, %s(GPR_VEC(ctx, %s)));%s' % (s.group(1), s.group(2), SHUFFLE_MACRO[op], s.group(3), eol))
                i = j + 1
                counts[op] = counts.get(op, 0) + 1
                changed = True
                break
    return out, changed


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    root = sys.argv[1]
    dry = '--dry-run' in sys.argv
    counts = {}
    files = []
    for name in sorted(os.listdir(root)):
        if not name.endswith('.cpp'):
            continue
        path = os.path.join(root, name)
        with open(path, 'rb') as f:
            raw = f.read()
        if not any(op.encode() in raw for op in ('pmulth', 'psubuh', 'padduh', 'pexeh', 'pexch', 'pexcw', 'prot3w')):
            continue
        text = raw.decode('utf-8')
        lines = text.splitlines(keepends=True)
        fixed, changed = fix_lines(lines, counts)
        if changed:
            files.append(name)
            if not dry:
                with open(path, 'wb') as f:
                    f.write(''.join(fixed).encode('utf-8'))
    for op in sorted(counts):
        print('%-8s %d fixed' % (op, counts[op]))
    print('%s %d file(s): %s' % ('would change' if dry else 'changed', len(files), ', '.join(files)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
