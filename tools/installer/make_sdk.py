"""Make the installer's SDK: the prebuilt engine 2 (no game code) plus the exact recipe to compile and link the game's
generated code on the player's PC (TeKComps installer, Dec 7, 2026; modeled on Wind Waker HD's sdk/manifest.json).

It reads the real commands of a configured and built engine 2 tree (tools/win-build/build-windows.ps1) with
`ninja -t commands ps2EntryRunner`, so the player's build uses exactly the same flags as ours:
  - the precompiled header (cmake_pch.hxx: runtime headers + the two generated headers),
  - one unity batch command (32 generated files per batch, sorted like CMake's file(GLOB)),
  - the engine sources compiled inside the game's own target (main.cpp, tek_settings_menu.cpp in the last batch;
    ps2_debug_panel.cpp and imgui_impl_glfw.cpp on their own): they include the precompiled header, which holds the
    generated function list, so they are compiled on the player's PC too,
  - the link line (the prebuilt static libraries, the window icon, Windows' own libraries).
Every absolute path is rewritten to a placeholder: {sdk} (this SDK), {gen} (the generated code's folder on the
player's PC), {obj} (where the objects go), {zig} (the downloaded compiler).

Usage: python -I make_sdk.py <engine2-src> <build dir (PS2Recomp/out/win-native)> <output sdk folder>
The output has no game code: the build's generated files (src/runner, ps2_recompiled_*.h) are never copied, and a
final scan refuses to finish if any file name or text in the SDK looks like generated game code.
"""
import json
import os
import re
import shlex
import shutil
import subprocess
import sys

GENERATED_HEADERS = ('ps2_recompiled_functions.h', 'ps2_recompiled_stubs.h')


def norm(p):
    return os.path.normcase(os.path.abspath(p)).replace('\\', '/')


def main(src, build, out):
    src, build = os.path.abspath(src), os.path.abspath(build)
    if os.path.exists(out):
        sys.exit('the output folder must not exist: ' + out)
    rt = os.path.join(src, 'PS2Recomp', 'ps2xRuntime')
    cmds = subprocess.run(['ninja', '-C', build, '-t', 'commands', 'ps2EntryRunner'], check=True,
                          capture_output=True, text=True).stdout.splitlines()

    def find(pred, what):
        hits = [c for c in cmds if pred(c)]
        if not hits:
            sys.exit('not found in the build commands: ' + what)
        return hits

    pch_cmd = find(lambda c: '-emit-pch' in c and 'ps2EntryRunner.dir' in c, 'pch')[0]
    unity_cmd = find(lambda c: 'ps2EntryRunner.dir/Unity/unity_0_cxx.cxx.obj' in c, 'unity 0')[0]
    panel_cmd = find(lambda c: 'ps2EntryRunner.dir/src/lib/ps2_debug_panel.cpp.obj' in c, 'debug panel')[0]
    glfw_cmd = find(lambda c: 'ps2EntryRunner.dir/' in c and 'imgui_impl_glfw.cpp.obj' in c, 'imgui glfw')[0]
    link_cmd = find(lambda c: '-o ps2xRuntime\\ps2EntryRunner.exe' in c or '-o ps2xRuntime/ps2EntryRunner.exe' in c,
                    'link')[0]
    with open(os.path.join(build, 'build.ninja'), encoding='utf-8') as f:
        ninja = f.read()
    m = re.search(r'^build ps2xRuntime/ps2EntryRunner\.exe:.*?\n((?:  .*\n)+)', ninja, re.M)
    libs_line = re.search(r'^  LINK_LIBRARIES = (.*)$', m.group(1), re.M).group(1)
    res_line = re.search(r'^build ps2xRuntime/ps2EntryRunner\.exe: \S+ (.*?)\|', ninja, re.M).group(1).split()
    res = [r for r in res_line if r.endswith('.res')]

    os.makedirs(out)
    sdk_inc = {}   # source include dir -> sdk relative dir

    def copy_tree(rel_src, rel_dst, exts=('.h', '.hpp', '.hxx', '.inl', '.inc')):
        s = os.path.join(src, rel_src)
        d = os.path.join(out, rel_dst)
        for root, _dirs, files in os.walk(s):
            for fn in files:
                if fn in GENERATED_HEADERS or not fn.lower().endswith(exts):
                    continue
                if 'runner' in os.path.relpath(root, s).replace('\\', '/').split('/'):
                    continue
                t = os.path.join(d, os.path.relpath(root, s))
                os.makedirs(t, exist_ok=True)
                shutil.copy2(os.path.join(root, fn), t)
        sdk_inc[norm(s)] = rel_dst.replace('\\', '/')

    copy_tree('PS2Recomp/ps2xRuntime/include', 'include/runtime-include')
    copy_tree('PS2Recomp/ps2xRuntime/src/lib', 'src/lib')    # the headers next to the sources (Kernel/..., tek_*.h)
    copy_tree('PS2Recomp/ps2xIOP/include', 'include/iop')
    copy_tree('deps/raylib/src', 'include/raylib')
    copy_tree('deps/rlimgui', 'include/rlimgui')
    copy_tree('deps/imgui', 'include/imgui')
    # the engine sources the game's own target compiles (they include the precompiled header)
    # (same folders as in the source: they include headers by paths relative to themselves)
    srcs = {'src/main.cpp': 'PS2Recomp/ps2xRuntime/src/main.cpp',
            'src/lib/tek_settings_menu.cpp': 'PS2Recomp/ps2xRuntime/src/lib/tek_settings_menu.cpp',
            'src/lib/ps2_debug_panel.cpp': 'PS2Recomp/ps2xRuntime/src/lib/ps2_debug_panel.cpp',
            'include/imgui/backends/imgui_impl_glfw.cpp': 'deps/imgui/backends/imgui_impl_glfw.cpp'}
    for k, v in srcs.items():
        os.makedirs(os.path.dirname(os.path.join(out, k)), exist_ok=True)
        shutil.copy2(os.path.join(src, v), os.path.join(out, k))

    # the prebuilt libraries and objects
    os.makedirs(os.path.join(out, 'lib'))
    lib_args = []
    for tok in shlex.split(libs_line, posix=False):
        if tok.startswith('-l') or tok.startswith('-Wl'):
            lib_args.append(tok)
            continue
        p = tok if os.path.isabs(tok) else os.path.join(build, tok)
        name = os.path.basename(p)
        if not os.path.exists(os.path.join(out, 'lib', name)):
            shutil.copy2(p, os.path.join(out, 'lib', name))
        lib_args.append('{sdk}/lib/' + name)
    res_args = []
    if not res:
        sys.exit('the build has no window icon (.res): configure it with tools/win-build/build-windows.ps1 -Reconfigure')
    for r in res:
        shutil.copy2(os.path.join(build, r), os.path.join(out, 'lib', os.path.basename(r)))
        res_args.append('{sdk}/lib/' + os.path.basename(r))

    def rewrite(cmd):
        """A compile command -> its flags with placeholders (compiler, outputs and depfile options dropped)."""
        toks = shlex.split(cmd, posix=False)
        toks = toks[1:]  # zig-cxx.cmd
        # drop: dependency-file options, the output and input, and the precompiled-header options (each given as
        # "-Xclang <opt>" pairs; the setup adds its own), keeping every other flag in order
        drop = set()
        for i, t in enumerate(toks):
            if t == '-MD':
                drop.add(i)
            elif t in ('-MT', '-MF', '-o', '-c'):
                drop.update((i, i + 1))
            elif t in ('-include-pch', '-emit-pch', '-include') or t.endswith(('cmake_pch.hxx', 'cmake_pch.hxx.pch',
                                                                                 'cmake_pch.hxx.cxx')):
                drop.add(i)
        for i, t in enumerate(toks):
            if t == '-Xclang' and i + 1 in drop:
                drop.add(i)
        flags = []
        for i, t in enumerate(toks):
            if i in drop:
                continue
            if t.startswith('-I'):
                p = norm(t[2:])
                best = max((k for k in sdk_inc if p == k or p.startswith(k + '/')), key=len, default=None)
                if best is None:
                    sys.exit('include folder not in the SDK: ' + t)
                rest = os.path.abspath(t[2:]).replace('\\', '/')[len(best):]   # keep the folder's own letter case
                t = '-I{sdk}/' + sdk_inc[best] + rest
            flags.append(t.replace('\\"', '"'))
        if '-Xclang' in flags:
            sys.exit('a precompiled-header option was not understood: ' + ' '.join(flags))
        return flags

    target = ['-target', 'x86_64-windows-gnu', '-mcpu=x86_64_v2']   # tools/win-build/zig-cxx.cmd
    with open(os.path.join(rt, 'CMakeLists.txt'), encoding='utf-8') as f:
        batch = int(re.search(r'set\(PS2X_RUNNER_UNITY_BUILD_BATCH_SIZE (\d+)', f.read()).group(1))
    link = shlex.split(link_cmd.split('&&')[1], posix=False)
    link_flags = [t for t in link[1:] if t.startswith('-O') or t.startswith('-D') or t == '-mwindows']
    link_after = [t for t in link if t.startswith('-Wl,--major-image-version')]
    manifest = {
        'format': 1,
        'compiler': 'zig 0.17.1 (c++)',
        'target': target,
        'pch': {'headers': ['{sdk}/include/runtime-include/ps2_runtime_macros.h',
                            '{sdk}/include/runtime-include/ps2_runtime.h',
                            '{gen}/include/ps2_recompiled_functions.h', '{gen}/include/ps2_recompiled_stubs.h',
                            '{sdk}/include/runtime-include/ps2_syscalls.h', '{sdk}/include/runtime-include/ps2_stubs.h'],
                'flags': rewrite(pch_cmd)},
        'unity': {'batch': batch, 'flags': rewrite(unity_cmd),
                  'tail': ['{sdk}/src/main.cpp', '{sdk}/src/lib/tek_settings_menu.cpp']},
        'separate': [{'src': '{sdk}/src/lib/ps2_debug_panel.cpp', 'flags': rewrite(panel_cmd)},
                     {'src': '{sdk}/include/imgui/backends/imgui_impl_glfw.cpp', 'flags': rewrite(glfw_cmd)}],
        'gen_include': '-I{gen}/include',
        'link': {'flags': link_flags, 'objects': res_args, 'libs': lib_args, 'after': link_after},
    }
    with open(os.path.join(out, 'build.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(manifest, f, indent=1)

    # no game code in the SDK: no generated names, no generated headers, no runner files
    bad = []
    for root, _dirs, files in os.walk(out):
        for fn in files:
            if fn in GENERATED_HEADERS or re.match(r'^(sub|entry)_[0-9A-Fa-f]+_0x', fn) or fn == 'register_functions.cpp':
                bad.append(os.path.join(root, fn))
    if bad:
        shutil.rmtree(out)
        sys.exit('generated game code found, SDK removed: ' + ', '.join(bad[:5]))

    # no build-machine paths (release rule, Dec 8): zig names each object's temporary file
    # (<its cache>/tmp/<hex>-<name>.obj; the hex drops leading zeros, so 8 to 16 digits) inside the object even
    # without debug info; blank the folder part, same length (it is only a label). Build the libraries with
    # build-windows.ps1 -Release (no debug info, source paths mapped) so nothing else holds a path.
    tmp_obj = re.compile(rb'[A-Za-z]:[\\/][\x20-\x7e]{0,240}?[\\/]tmp[\\/](?=[0-9a-f]{8,16}-[\x20-\x7e]{1,160}\.obj\x00)')
    scrubbed = 0
    for fn in os.listdir(os.path.join(out, 'lib')):
        p = os.path.join(out, 'lib', fn)
        data = open(p, 'rb').read()
        new, n = tmp_obj.subn(lambda m: b'_' * (len(m.group(0)) - 4) + b'tmp/', data)
        if n:
            scrubbed += n
            with open(p, 'wb') as f:
                f.write(new)
    home = os.path.expanduser('~')
    places = {home, home.replace('\\', '/'), src, src.replace('\\', '/')}
    leak_rx = re.compile(b'(?i)' + b'|'.join(re.escape(x).encode('utf-8') for x in sorted(places)))
    leaks = []
    for root, _dirs, files in os.walk(out):
        for fn in files:
            p = os.path.join(root, fn)
            if leak_rx.search(open(p, 'rb').read()):
                leaks.append(os.path.relpath(p, out))
    if leaks:
        shutil.rmtree(out)
        sys.exit('build-machine paths (the user folder or the source folder) in: %s; SDK removed. Build with '
                 'tools/win-build/build-windows.ps1 -Release and make the SDK from PS2Recomp/out/win-release'
                 % ', '.join(leaks[:6]))
    print('object names cleaned: %d; no build-machine paths' % scrubbed)
    total = sum(os.path.getsize(os.path.join(r, f)) for r, _d, fs in os.walk(out) for f in fs)
    print('sdk: %s (%.1f MB), batch %d, %d libraries' % (out, total / 1e6, batch, len(lib_args)))


if __name__ == '__main__':
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    main(*sys.argv[1:])
