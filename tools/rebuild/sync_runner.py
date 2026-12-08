"""Put freshly generated game code (ps2_recomp output) into the runtime's runner folder: the same steps as the VM's
sync.py (Dec 3-4, 2026), with the paths given on the command line so it runs on Windows.

  1. register_functions.cpp goes through fixreg.py (a table instead of 9,000 assignments: compiles much faster);
  2. ps2_recompiled_functions.h / ps2_recompiled_stubs.h go to ps2xRuntime/include, every other file to src/runner;
  3. every .cpp in overrides/ is copied into src/runner too;
  4. a .cpp in src/runner that is neither generated nor an override is removed (a stale function);
  5. hooks.txt: the generated function at each listed address calls the TeKComps handler instead (direct calls between
     recompiled functions never pass the function table, so replaceFunction alone does not reach them).

Usage: python -I sync_runner.py <generated dir> <PS2Recomp/ps2xRuntime> <overrides dir> <hooks.txt> [--skip name ...]
--skip: generated files left out (made into overrides instead, e.g. the three missing functions).
The output is game code: it stays on the PC that made it (src/runner and the two headers are gitignored).
"""
import filecmp
import os
import re
import shutil
import subprocess
import sys
import tempfile

HEADERS = {'ps2_recompiled_functions.h', 'ps2_recompiled_stubs.h'}
HERE = os.path.dirname(os.path.abspath(__file__))
FIXREG = os.path.join(HERE, 'fixreg.py')   # the release package keeps it next to this script
if not os.path.exists(FIXREG):
    FIXREG = os.path.join(os.path.dirname(os.path.dirname(HERE)), 'fixreg.py')   # the source tree: engine2-src\fixreg.py


def main(argv):
    if len(argv) < 4:
        print(__doc__)
        return 2
    gen, rt, overrides, hooks_file = argv[:4]
    skip = set(argv[5:]) if len(argv) > 4 and argv[4] == '--skip' else set()
    runner = os.path.join(rt, 'src', 'runner')
    inc = os.path.join(rt, 'include')
    os.makedirs(runner, exist_ok=True)
    names = set(os.listdir(gen)) - skip
    changed = added = 0

    with tempfile.TemporaryDirectory() as td:
        reg = os.path.join(td, 'register_functions.cpp')
        shutil.copyfile(os.path.join(gen, 'register_functions.cpp'), reg)
        subprocess.run([sys.executable, '-I', FIXREG, reg], check=True, capture_output=True)
        for n in sorted(names):
            src = reg if n == 'register_functions.cpp' else os.path.join(gen, n)
            dst = os.path.join(inc if n in HEADERS else runner, n)
            if os.path.exists(dst):
                if filecmp.cmp(src, dst, shallow=False):
                    continue
                changed += 1
            else:
                added += 1
            shutil.copyfile(src, dst)

    for n in sorted(os.listdir(overrides)):
        if not n.endswith('.cpp'):
            continue
        s = os.path.join(overrides, n)
        d = os.path.join(runner, n)
        if not os.path.exists(d) or not filecmp.cmp(s, d, shallow=False):
            shutil.copyfile(s, d)
            changed += 1
        names.add(n)

    removed = 0
    for n in os.listdir(runner):
        if n.endswith('.cpp') and n not in names:
            os.remove(os.path.join(runner, n))
            removed += 1

    hooks = {}
    with open(hooks_file, encoding='utf-8') as f:
        for line in f:
            parts = line.split('#')[0].split()
            if len(parts) == 2:
                hooks[int(parts[0], 16)] = parts[1]
    files = sorted(os.listdir(runner))
    for addr, handler in hooks.items():
        pat = re.compile(r'^[A-Za-z0-9_]*?_?0*%x_0x[0-9a-f]+\.cpp$' % addr)
        for n in files:
            if not pat.match(n):
                continue
            p = os.path.join(runner, n)
            with open(p, encoding='utf-8', newline='') as f:
                src = f.read()
            if 'TEKCOMPS HOOK' in src:
                continue
            fm = re.search(r'^void ([A-Za-z0-9_]+)\(uint8_t\* rdram, R5900Context\* ctx, PS2Runtime \*runtime\) \{',
                           src, re.M)
            name = fm.group(1)
            src = src.replace('void %s(uint8_t* rdram' % name, 'void %s_tekorig(uint8_t* rdram' % name, 1)
            src += ('\n// TEKCOMPS HOOK: 0x%x -> %s (tools hooks.txt)\n'
                    'void %s(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);\n'
                    'void %s(uint8_t* rdram, R5900Context* ctx, PS2Runtime *runtime) {\n'
                    '    %s(rdram, ctx, runtime);\n    ctx->pc = GPR_U32(ctx, 31);\n}\n') % (addr, handler, handler,
                                                                                          name, handler)
            with open(p, 'w', encoding='utf-8', newline='') as f:
                f.write(src)
            changed += 1
            print('hooked', n, '->', handler)
    print('changed', changed, 'added', added, 'removed', removed)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
