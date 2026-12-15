r"""Make the TeKComps Punisher release folder + zip (RecompLauncher layout: no installer, the game exe does its own
first-start setup). Nothing from the disc and no generated game code goes in: the player's PC builds the game from
their own copy. Run release_check.py on the result before anything leaves this PC.

Usage:
  python -I make_package.py --src <engine2-src> --out <empty folder> --version 1.0.0
      --sdk <made by make_sdk.py> --recomp-exe <ps2_recomp.exe> --launcher <TeKComps Punisher.exe>
      --engine-files <a game folder holding the prebuilt engine files> --python-zip <python-*-embed-amd64.zip>

Layout of the result (<out>/TeKComps-Punisher-v<version>-windows-x64/):
  TeKComps Punisher.exe        the launcher: first start = setup (pick the copy, check it, build), then play
  recomplauncher.json          for RecompLauncher (prepare = --prepare)
  README.md, LICENSE.txt, NOTICES.md, licenses\, VERSION.txt
  engine\                      the prebuilt engine files copied next to the built game (bridge, FSR, FFmpeg, branding)
  sdk\                         the prebuilt engine libraries + the exact compile/link recipe (make_sdk.py)
  tools\python\                Python embeddable (runs the setup)
  tools\installer\             setup.py, punisher.json, toolchains.json, libchdr.dll
  tools\recomp\                ps2_recomp.exe + config.toml, functions_map_tek.csv, hooks.txt, overrides\
  tools\scripts\               the helper scripts the setup runs
Also writes ...-source.zip (git archive of HEAD: the full source, GPL-3) and SHA256SUMS.txt.
"""
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import zipfile


# generated from the game's code, kept in the private repo for our own builds: never in a release or source archive
GENERATED_IN_GIT = ('reg.orig.cpp', 'overrides/vu1_compiled.cpp', 'overrides/punisher_missing_functions.cpp',
                    'overrides/punisher_mmi_fixes.cpp',
                    'CLAUDE.md',   # (and our private working note: it names paths on TeK's PC)
                    # TeK's own test harness and backup (wired to his folders and his real save; not needed to build
                    # the game): they stay in the private repo only
                    'tools/backup', 'tools/win-build/t7.ps1', 'tools/win-build/run-test.ps1',
                    'tools/win-build/gfx-batch.ps1', 'tools/win-build/f1-batch.ps1', 'tools/hd-textures/level-batch.ps1',
                    'tools/hd-textures/level-dump.ps1')


def sha256(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def copy(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)


def main():
    ap = argparse.ArgumentParser()
    for k in ('src', 'out', 'version', 'sdk', 'recomp-exe', 'launcher', 'engine-files', 'python-zip'):
        ap.add_argument('--' + k, required=True)
    ap.add_argument('--no-zip', action='store_true')
    a = ap.parse_args()
    src = os.path.abspath(a.src)
    name = 'TeKComps-Punisher-v%s-windows-x64' % a.version
    root = os.path.join(os.path.abspath(a.out), name)
    if os.path.exists(root):
        sys.exit('the output folder already exists: ' + root)
    os.makedirs(root)
    T = lambda *p: os.path.join(root, *p)
    S = lambda *p: os.path.join(src, *p)

    # top level
    copy(a.launcher, T('TeKComps Punisher.exe'))
    copy(S('tools', 'installer', 'recomplauncher.json'), T('recomplauncher.json'))
    # v1.0.6: the graphics card presets the launcher offers at the first start (only tested ones are offered)
    copy(S('tools', 'launcher', 'gpu-presets.txt'), T('gpu-presets.txt'))
    copy(S('tools', 'installer', 'package-README.md'), T('README.md'))
    # v1.0.7 (TeK, Dec 10: "PUT IT EVERY WHERE U CAN FOR USERS HOW TO DO IT AND HOW THE F1 WORKS"): the player guide,
    # beside the launcher (it opens it after the first build) and beside the game
    copy(S('tools', 'installer', 'HOW TO PLAY - settings and F1.txt'), T('HOW TO PLAY - settings and F1.txt'))
    copy(S('licenses', 'GPL-3.0.txt'), T('LICENSE.txt'))
    copy(S('NOTICES.md'), T('NOTICES.md'))
    shutil.copytree(S('licenses'), T('licenses'))
    with open(T('VERSION.txt'), 'w', encoding='utf-8', newline='\n') as f:
        rev = subprocess.run(['git', '-C', src, 'rev-parse', '--short=12', 'HEAD'], capture_output=True,
                             text=True).stdout.strip()
        f.write('TeKComps Punisher %s (engine2-src %s)\n' % (a.version, rev))

    # engine\ : what rebuild-from-iso.ps1 puts next to the exe, minus the exe (built on the player's PC)
    eng = T('engine')
    copy(S('assets', 'splash.png'), os.path.join(eng, 'tekcomps', 'splash.png'))
    # v1.0.6 (TeK, Dec 10): the public package has the public intro sound, not TeK's own recording (intro-tek.wav)
    for n in ('intro.wav', 'intro-public.wav', 'tek-logo-1024.png', 'tek-mark-512.png', 'tek-tile-256.png'):
        copy(S('assets', 'brand', n), os.path.join(eng, 'tekcomps', 'brand', n))
    copy(S('tools', 'benchmark', 'benchmark.ps1'), os.path.join(eng, 'tekcomps', 'benchmark.ps1'))
    if os.path.exists(S('tools', 'benchmark', 'BENCHMARK.bat')):
        copy(S('tools', 'benchmark', 'BENCHMARK.bat'), os.path.join(eng, 'BENCHMARK.bat'))
    shutil.copytree(S('licenses'), os.path.join(eng, 'licenses'))
    # v1.0.5: PCSX2's compiled shaders from TeK's play (DXBC / SPIR-V, the same on every graphics card): no
    # compiling stutter on the first start (gs_gpu_pcsx2bridge.cpp copies them into pcsx2-data\cache once)
    shutil.copytree(S('assets', 'shader-seed'), os.path.join(eng, 'pcsx2-gs-bridge', 'shader-seed'))
    copy(S('NOTICES.md'), os.path.join(eng, 'LICENSES AND CREDITS.md'))
    copy(S('tools', 'installer', 'HOW TO PLAY - settings and F1.txt'), os.path.join(eng, 'HOW TO PLAY - settings and F1.txt'))
    bad = 0
    n = 0
    for line in open(S('tools', 'rebuild', 'engine-files.sha256'), encoding='utf-8'):
        if line.startswith('#') or not line.strip():
            continue
        h, rel = line.rstrip('\r\n').split(' ', 1)
        f = os.path.join(a.engine_files, rel)
        if not os.path.exists(f) or sha256(f) != h.lower():
            print('MISSING or CHANGED engine file:', rel)
            bad += 1
            continue
        copy(f, os.path.join(eng, rel))
        n += 1
    if bad:
        sys.exit('%d engine file(s) missing or changed' % bad)
    print('engine files: %d, all SHA-256 OK' % n)

    # sdk\
    shutil.copytree(a.sdk, T('sdk'))

    # tools\python\ (embeddable; the setup runs it with -I)
    with zipfile.ZipFile(a.python_zip) as z:
        z.extractall(T('tools', 'python'))

    # tools\installer\
    for n_ in ('setup.py', 'punisher.json', 'toolchains.json', 'libchdr.dll'):
        copy(S('tools', 'installer', n_), T('tools', 'installer', n_))

    # tools\recomp\
    copy(a.recomp_exe, T('tools', 'recomp', 'ps2_recomp.exe'))
    copy(S('tools', 'rebuild', 'punisher', 'config.toml'), T('tools', 'recomp', 'config.toml'))
    copy(S('tools', 'rebuild', 'punisher', 'functions_map_tek.csv'), T('tools', 'recomp', 'functions_map_tek.csv'))
    copy(S('hooks.txt'), T('tools', 'recomp', 'hooks.txt'))
    # our hand-written game hooks only: the generated ones (missing functions, MMI fixes, VU1) are made on the PC
    copy(S('overrides', 'punisher_overrides.cpp'), T('tools', 'recomp', 'overrides', 'punisher_overrides.cpp'))

    # tools\scripts\
    sc = T('tools', 'scripts')
    for rel, to in (('tools/make_missing_functions.py', 'make_missing_functions.py'),
                    ('tools/rebuild/sync_runner.py', 'sync_runner.py'),
                    ('fixreg.py', 'fixreg.py'),
                    ('tools/make_mmi_fix_overrides.py', 'make_mmi_fix_overrides.py'),
                    ('tools/fix_runner_mmi.py', 'fix_runner_mmi.py'),
                    ('tools/achievements/make-achievement-assets.ps1', 'achievements/make-achievement-assets.ps1'),
                    ('tools/textures/vppx.py', 'textures/vppx.py'),
                    ('tools/textures/peg2png.py', 'textures/peg2png.py'),
                    ('tools/audio/vse2wav.py', 'audio/vse2wav.py'),
                    # v1.0.5: the key pictures, HD fonts, HD level textures and HD intro, made from the player's disc
                    ('tools/hd-textures/upscale-textures.ps1', 'hd-textures/upscale-textures.ps1'),
                    ('tools/hd-textures/esrgan-gpu.ps1', 'hd-textures/esrgan-gpu.ps1'),
                    ('tools/hd-textures/make-bc7-pack.ps1', 'hd-textures/make-bc7-pack.ps1'),
                    # v1.0.8: every HD picture is checked against its original (upscale-textures.ps1 uses it;
                    # check-hd-pack.ps1 checks a finished pack)
                    ('tools/hd-textures/hd-compare.ps1', 'hd-textures/hd-compare.ps1'),
                    ('tools/hd-textures/check-hd-pack.ps1', 'hd-textures/check-hd-pack.ps1')):
        copy(S(*rel.split('/')), os.path.join(sc, *to.split('/')))
    for r, _d, fs in os.walk(S('tools', 'scripts', 'hd')):   # make-hd.ps1, make-fonts.ps1, disc-textures.py,
        for f in fs:                                           # level-recipe.tsv, fonts\ (our pixels only)
            if '__pycache__' not in r:
                p = os.path.join(r, f)
                copy(p, os.path.join(sc, 'hd', os.path.relpath(p, S('tools', 'scripts', 'hd'))))

    # file list
    files = sorted(os.path.relpath(os.path.join(r, f), root).replace('\\', '/')
                   for r, _d, fs in os.walk(root) for f in fs)
    with open(T('files.sha256'), 'w', encoding='utf-8', newline='\n') as f:
        for rel in files:
            f.write('%s  %s\n' % (sha256(T(rel)), rel))
    size = sum(os.path.getsize(T(r)) for r in files)
    print('package: %s (%d files, %.1f MB)' % (root, len(files) + 1, size / 1048576))

    if a.no_zip:
        return
    out = os.path.abspath(a.out)
    zp = os.path.join(out, name + '.zip')
    with zipfile.ZipFile(zp, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for r, _d, fs in os.walk(root):
            for f in fs:
                p = os.path.join(r, f)
                z.write(p, os.path.relpath(p, root).replace('\\', '/'))   # recomplauncher.json at the top
    sp = os.path.join(out, 'TeKComps-Punisher-v%s-source.zip' % a.version)
    # the full source minus the generated game code the private repo still holds (the public repo starts clean)
    subprocess.run(['git', '-C', src, 'archive', '--format=zip', '-o', sp,
                    '--prefix=TeKComps-Punisher-v%s-source/' % a.version, 'HEAD', '--', '.']
                   + [':(exclude)' + x for x in GENERATED_IN_GIT], check=True)
    with open(os.path.join(out, 'SHA256SUMS.txt'), 'w', encoding='utf-8', newline='\n') as f:
        for p in (zp, sp):
            f.write('%s  %s\n' % (sha256(p), os.path.basename(p)))
    print('zip: %s (%.1f MB)' % (zp, os.path.getsize(zp) / 1048576))
    print('source: %s (%.1f MB)' % (sp, os.path.getsize(sp) / 1048576))


if __name__ == '__main__':
    main()
