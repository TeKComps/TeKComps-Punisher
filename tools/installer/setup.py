"""TeKComps setup: builds The Punisher from the player's own disc, once, on their PC (Dec 8, 2026: the RecompLauncher
rules). Python 3.8+, standard library only (the release ships its own Python in tools\\python). Modeled on Wind Waker
HD's tools/installer/setup.py. There is no separate installer: TeKComps Punisher.exe runs this with --json on its
first start (and shows the progress), and RecompLauncher runs `TeKComps Punisher.exe --prepare` (its `prepare` step),
which runs this without a window.

The download holds no game files and no game code. The game is built from the player's own disc:
  check the disc (.iso or .chd; serial, the game program's SHA-256, Redump) -> copy the game's files out of it ->
  get the compiler (zig, pinned, SHA-256 checked; only with --allow-download) -> translate the game's code to C++
  (ps2_recomp) -> compile it at low priority -> link it with the prebuilt engine (sdk\\) -> the game folder (+ the
  achievement pictures and unlock sound from the player's disc).
Everything is written in ONE data folder (RECOMPLAUNCHER_DATA, --data, or <program folder>\\recompdata). No AppData,
Documents, registry, shortcuts or uninstall entry; no admin rights; no update check. Uninstall = delete the folder.
Every step writes a checkpoint: an interrupted build continues where it stopped. The build marker
(setup\\built.json) is written last, so a build cut short never looks finished.

Output: --json lines for TeKComps Punisher.exe; otherwise RecompLauncher's lines ("progress 0.42 <text>", and
"wrong-input game <reason>" when the disc is wrong), UTF-8, the reason printed last on a failure.

Commands (python -I setup.py <command> --help):
  check-pc   [--data DIR]          Windows, CPU, memory, free space, graphics card
  check-game PATH                  is PATH The Punisher (USA)? (.iso, .chd, or a folder with the disc's files)
  prepare    [--game PATH] [--data DIR] [--allow-download] [--hud] [--no-achievements] [--keep-compiler]
             [--rebuild] [--fresh] [--jobs N]
  verify     [--data DIR] [--fix]  every built file against setup\\files.sha256
  report     [--data DIR]          a problem report with the user name, PC name and user folder masked
"""
import argparse
import ctypes
import ctypes.wintypes as wt
import datetime
import hashlib
import json
import os
import platform
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import traceback
import urllib.error
import urllib.request
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))       # <root>\tools\installer
ROOT = os.path.dirname(os.path.dirname(HERE))           # the program folder (a download or an install)
GAMEDEF = json.load(open(os.path.join(HERE, 'punisher.json'), encoding='utf-8'))
TOOLCHAINS = json.load(open(os.path.join(HERE, 'toolchains.json'), encoding='utf-8'))


def _version():
    p = os.path.join(ROOT, 'VERSION.txt')
    return open(p, encoding='utf-8').read().strip() if os.path.exists(p) else 'dev'


VERSION = _version()
JSON = False
LOG = None
BELOW_NORMAL = 0x00004000
CREATE_NO_WINDOW = 0x08000000


# the Python tools setup starts (texture and font scripts) read and write UTF-8 whatever the PC's language
os.environ.setdefault('PYTHONUTF8', '1')


class SetupError(Exception):
    """An error with a plain explanation and what to try."""

    def __init__(self, code, message, tips=()):
        super().__init__(message)
        self.code, self.message, self.tips = code, message, list(tips)


# ---- output: --json lines for the program, plain text for a console ----------------------------------------------
PROGRESS = {'n': 1, 'of': 1}


def emit(kind, **kw):
    kw['type'] = kind
    if LOG:
        LOG.write('%s  %s\n' % (time.strftime('%H:%M:%S'), json.dumps(kw, ensure_ascii=False)))
        LOG.flush()
    if PROGRESS.get('gone'):
        return
    try:
        _emit_out(kind, kw)
    except (OSError, ValueError):
        # nobody reads the output any more (the window or launcher closed it): carry on, the log has everything
        PROGRESS['gone'] = True
        try:
            sys.stdout = open(os.devnull, 'w')   # else Python's own flush at exit fails too (exit code 120)
        except OSError:
            pass
        if LOG:
            LOG.write('%s  (the output was closed; carrying on, this log keeps everything)\n' % time.strftime('%H:%M:%S'))
            LOG.flush()


def _emit_out(kind, kw):
    if JSON:
        sys.stdout.write('@@' + json.dumps(kw, ensure_ascii=False) + '\n')
        sys.stdout.flush()
        return
    # RecompLauncher's format: "progress <0..1> <text>" lines; plain lines for the rest; the reason last on a failure
    out = []
    # the number never goes back (a step's sub-parts, like compile then link, each count from 0)
    if kind == 'step':
        PROGRESS['n'], PROGRESS['of'] = kw['n'], kw['of']
        PROGRESS['last'] = max(PROGRESS.get('last', 0.0), (kw['n'] - 1) / max(1, kw['of']))
        out.append('progress %.3f %s' % (PROGRESS['last'], kw['title']))
    elif kind == 'progress':
        part = kw.get('done', 0) / max(1, kw.get('total', 1))
        v = (PROGRESS['n'] - 1 + min(1.0, part)) / max(1, PROGRESS['of'])
        PROGRESS['last'] = max(PROGRESS.get('last', 0.0), v)
        out.append('progress %.3f %s' % (PROGRESS['last'], kw.get('text', '')))
    elif kind in ('info', 'warn'):
        out.append(('' if kind == 'info' else 'WARNING: ') + kw['text'])
    elif kind == 'error':
        out += ['  - ' + t for t in kw.get('tips', [])]
        if kw.get('code') in ('wrong-game', 'bad-version', 'not-ps2', 'not-iso', 'bad-disc', 'game-missing', 'chd-cd',
                              'bad-chd', 'no-chd'):
            out.append('wrong-input game ' + kw['message'])
        out.append('ERROR: ' + kw['message'])
    elif kind == 'done':
        out.append('progress 1 ' + kw.get('text', 'Done.'))
    elif kind == 'result':
        out.append(json.dumps(kw, indent=1, ensure_ascii=False))
    for line in out:
        sys.stdout.buffer.write((line + '\n').encode('utf-8'))
    sys.stdout.flush()


def info(text):
    emit('info', text=text)


def open_log(dest):
    global LOG
    d = os.path.join(dest, 'logs')
    os.makedirs(d, exist_ok=True)
    LOG = open(os.path.join(d, 'setup-%s.log' % datetime.datetime.now().strftime('%Y-%m-%d-%H%M')), 'a',
               encoding='utf-8')
    LOG.write('==== TeKComps Punisher %s, %s, Python %s, %s\n' % (VERSION, platform.platform(), platform.python_version(),
                                                                time.strftime('%Y-%m-%d %H:%M:%S')))


def run(cmd, cwd=None, what=None, low_priority=False, env=None):
    """Run a program; its output goes to the log. Raises SetupError on a non-zero exit."""
    t = time.time()
    if LOG:
        LOG.write('$ %s\n' % subprocess.list2cmdline(cmd))
        LOG.flush()
    p = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env,
                       creationflags=CREATE_NO_WINDOW | (BELOW_NORMAL if low_priority else 0))
    out = p.stdout.decode('utf-8', 'replace')
    if LOG:
        LOG.write(out[-20000:] + '\n-> exit %d, %.1f s\n' % (p.returncode, time.time() - t))
        LOG.flush()
    if p.returncode != 0:
        raise SetupError('command', '%s failed (exit %d).' % (what or os.path.basename(cmd[0]), p.returncode),
                         ['The last lines of the log say why: use "Copy report" and send it to TeK.'])
    return out


# v1.0.11: how much of the HD step each script part is (v1.0.10 on an RX 9070 XT: upscale 166 s, BC7 110 s, BC7 check
# 101 s; the intro about as long as the upscale), so the bar moves once through the whole step
HD_PARTS = {'tex': (0.0, 0.45), 'bc7': (0.45, 0.2), 'bc7check': (0.65, 0.15), 'intro': (0.8, 0.2)}
HD_PARTS_NO_INTRO = {'tex': (0.0, 0.55), 'bc7': (0.55, 0.25), 'bc7check': (0.8, 0.2)}
HD_PARTS_INTRO_ONLY = {'intro': (0.0, 1.0)}
HD_PARTS_CHECK = {'hdcheck': (0.0, 0.7), 'tex': (0.7, 0.2), 'bc7': (0.9, 0.05), 'bc7check': (0.95, 0.05)}


def run_live(cmd, what, low_priority=False, parts=None):
    """v1.0.11: like run(), but shows the script's '##progress <done> <total> <part> <text>' lines as they come (with
    the time left for that part); every other line goes to the log. Used for the HD step (it ran 8 to 46 minutes with
    no news on screen). At most one progress line a second reaches the screen and the log. parts = {part: (start,
    share)}: where each part sits on the step's bar."""
    t0 = time.time()
    if LOG:
        LOG.write('$ %s\n' % subprocess.list2cmdline(cmd))
        LOG.flush()
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         creationflags=CREATE_NO_WINDOW | (BELOW_NORMAL if low_priority else 0))
    tail, mark, last = [], {}, [0.0, None]
    for raw in p.stdout:
        line = raw.decode('utf-8', 'replace').rstrip('\r\n')
        m = re.match(r'##progress (\d+) (\d+) (\S+) ?(.*)', line)
        if not m:
            tail.append(line)
            del tail[:-200]
            if LOG:
                LOG.write(line + '\n')
                LOG.flush()
            continue
        done, total, part, text = int(m.group(1)), max(1, int(m.group(2))), m.group(3), m.group(4)
        t, first = mark.setdefault(part, (time.time(), done))
        left = ''
        # not from the first few: the start is slow (the model loads), so the guess waits for 5% and 10 s
        if done - first >= total * 0.05 and time.time() - t > 10 and done < total:
            sec = (time.time() - t) / (done - first) * (total - done)
            left = ', about %d min left for this part' % max(1, round(sec / 60))
        key = (part, done)
        if key != last[1] and (time.time() - last[0] >= 1 or done >= total):
            last[0], last[1] = time.time(), key
            at, share = (parts or {}).get(part, (0.0, 1.0))
            emit('progress', done=round(1000 * (at + share * min(1.0, done / total))), total=1000,
                 text='%s: %d of %d%s' % (text or part, done, total, left))
    if LOG:
        LOG.write('-> exit %d, %.1f s\n' % (p.wait(), time.time() - t0))
        LOG.flush()
    if p.wait() != 0:
        raise SetupError('command', '%s failed (exit %d).' % (what, p.returncode),
                         ['The last lines of the log say why: use "Copy report" and send it to TeK.'])
    return '\n'.join(tail)


def sha256_file(path, chunk=8 << 20):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        while True:
            b = f.read(chunk)
            if not b:
                break
            h.update(b)
    return h.hexdigest()


# ---- the PC --------------------------------------------------------------------------------------------------------
class OSVERSIONINFOEXW(ctypes.Structure):
    _fields_ = [('dwOSVersionInfoSize', wt.DWORD), ('dwMajorVersion', wt.DWORD), ('dwMinorVersion', wt.DWORD),
                ('dwBuildNumber', wt.DWORD), ('dwPlatformId', wt.DWORD), ('szCSDVersion', wt.WCHAR * 128),
                ('wServicePackMajor', wt.WORD), ('wServicePackMinor', wt.WORD), ('wSuiteMask', wt.WORD),
                ('wProductType', wt.BYTE), ('wReserved', wt.BYTE)]


class MEMORYSTATUSEX(ctypes.Structure):
    _fields_ = [('dwLength', wt.DWORD), ('dwMemoryLoad', wt.DWORD), ('ullTotalPhys', ctypes.c_ulonglong),
                ('ullAvailPhys', ctypes.c_ulonglong), ('ullTotalPageFile', ctypes.c_ulonglong),
                ('ullAvailPageFile', ctypes.c_ulonglong), ('ullTotalVirtual', ctypes.c_ulonglong),
                ('ullAvailVirtual', ctypes.c_ulonglong), ('ullAvailExtendedVirtual', ctypes.c_ulonglong)]


def windows_build():
    v = OSVERSIONINFOEXW()
    v.dwOSVersionInfoSize = ctypes.sizeof(v)
    ctypes.WinDLL('ntdll').RtlGetVersion(ctypes.byref(v))
    return v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber


def free_bytes(path):
    p = os.path.abspath(path)
    while not os.path.exists(p):
        parent = os.path.dirname(p)
        if parent == p:
            break
        p = parent
    free = ctypes.c_ulonglong(0)
    ctypes.windll.kernel32.GetDiskFreeSpaceExW(ctypes.c_wchar_p(p), ctypes.byref(free), None, None)
    return free.value


def cpu_name():
    try:
        import winreg
        k = winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r'HARDWARE\DESCRIPTION\System\CentralProcessor\0')
        return winreg.QueryValueEx(k, 'ProcessorNameString')[0].strip()
    except OSError:
        return platform.processor()


def gpu_names():
    names = []
    try:
        import winreg
        base = r'SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}'
        k = winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, base)
        for i in range(64):
            try:
                sub = winreg.EnumKey(k, i)
            except OSError:
                break
            if not sub.isdigit():
                continue
            try:
                n = winreg.QueryValueEx(winreg.OpenKey(k, sub), 'DriverDesc')[0]
                if n and n not in names and 'Basic Display' not in n and 'Remote' not in n:
                    names.append(n)
            except OSError:
                pass
    except OSError:
        pass
    return names


def d3d11_feature_level():
    """The best Direct3D feature level of the default graphics card (0 = no Direct3D 11)."""
    try:
        d3d = ctypes.WinDLL('d3d11')
    except OSError:
        return 0
    dev = ctypes.c_void_p()
    fl = ctypes.c_uint()
    ctx = ctypes.c_void_p()
    hr = d3d.D3D11CreateDevice(None, 1, None, 0, None, 0, 7, ctypes.byref(dev), ctypes.byref(fl), ctypes.byref(ctx))
    for p in (ctx, dev):
        if p.value:  # IUnknown::Release (vtable slot 2)
            vt = ctypes.cast(ctypes.cast(p, ctypes.POINTER(ctypes.c_void_p))[0], ctypes.POINTER(ctypes.c_void_p))
            ctypes.WINFUNCTYPE(ctypes.c_ulong, ctypes.c_void_p)(vt[2])(p)
    return fl.value if hr == 0 else 0


def vulkan_version():
    try:
        vk = ctypes.WinDLL('vulkan-1')
        v = ctypes.c_uint32()
        if vk.vkEnumerateInstanceVersion(ctypes.byref(v)) == 0:
            return '%d.%d' % (v.value >> 22 & 0x7F, v.value >> 12 & 0x3FF)
    except (OSError, AttributeError):
        pass
    return ''


def check_pc(dest=None):
    major, minor, build = windows_build()
    is64 = platform.machine().endswith('64')
    mem = MEMORYSTATUSEX()
    mem.dwLength = ctypes.sizeof(mem)
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(mem))
    sse42 = bool(ctypes.windll.kernel32.IsProcessorFeaturePresent(38))
    fl = d3d11_feature_level()
    vk = vulkan_version()
    gpus = gpu_names()
    need = GAMEDEF['disk_needed_bytes']
    free = free_bytes(dest or default_data())
    radeon_new = any(re.search(r'Radeon.*RX\s*(7\d{3}|9\d{3})', g, re.I) for g in gpus)
    items = []

    def item(name, ok, found, need_text, level='error'):
        items.append({'name': name, 'ok': bool(ok), 'found': found, 'need': need_text,
                      'level': 'ok' if ok else level})

    win_ok = is64 and (major > 10 or (major == 10 and build >= 18363))
    item('Windows', win_ok, 'Windows %s (build %d), %s' % ('11' if build >= 22000 else str(major), build,
                                                            '64-bit' if is64 else '32-bit'),
         'Windows 10 64-bit (version 1909 or later) or Windows 11')
    item('Processor', sse42, cpu_name(), 'a 64-bit processor with SSE4.2 (most from 2009 on)')
    item('Memory', mem.ullTotalPhys >= 4 << 30, '%.0f GB' % (mem.ullTotalPhys / (1 << 30)), '4 GB or more',
         level='warn')
    item('Free space', free >= need * 1.2, '%.1f GB free' % (free / 1e9),
         '%.1f GB (with room to spare)' % (need * 1.2 / 1e9))
    gfx_ok = fl >= 0xB000 or (vk and tuple(map(int, vk.split('.'))) >= (1, 2))
    item('Graphics card', gfx_ok, ', '.join(gpus) or 'not found',
         'Direct3D 11 (feature level 11_0) or Vulkan 1.2')
    fsr = radeon_new and build >= 22000
    item('FSR 4 and frame generation', fsr, 'available' if fsr else 'not on this card',
         'Radeon RX 7000 / 9000 and Windows 11 (optional: the game runs without them)', level='note')
    return {'items': items, 'ok': all(i['ok'] or i['level'] != 'error' for i in items),
            'windows_build': build, 'd3d11_feature_level': hex(fl), 'vulkan': vk, 'cpu_threads': os.cpu_count()}


def dest_warnings(dest):
    w = []
    d = os.path.abspath(dest)
    od = [os.environ.get(k) for k in ('OneDrive', 'OneDriveConsumer', 'OneDriveCommercial')]
    if any(o and os.path.normcase(d).startswith(os.path.normcase(o)) for o in od):
        w.append('This folder is inside OneDrive: OneDrive would upload several GB and can lock files while the '
                 'game runs. A folder outside OneDrive is better.')
    pf = [os.environ.get(k) for k in ('ProgramFiles', 'ProgramFiles(x86)', 'SystemRoot')]
    if any(p and os.path.normcase(d).startswith(os.path.normcase(p)) for p in pf):
        w.append('This folder needs administrator rights. TeKComps installs without them: pick a folder in your '
                 'user folder or on another drive.')
    try:
        os.makedirs(d, exist_ok=True)
        probe = os.path.join(d, '.tekcomps-write-test')
        open(probe, 'w').close()
        os.remove(probe)
    except OSError:
        w.append('TeKComps can\'t write to this folder. Pick another one.')
    return w


# ---- the player's game --------------------------------------------------------------------------------------------
class ChdHeader(ctypes.Structure):
    # libchdr's chd_header (include/libchdr/chd.h), read only
    _fields_ = [('length', ctypes.c_uint32), ('version', ctypes.c_uint32), ('flags', ctypes.c_uint32),
                ('compression', ctypes.c_uint32 * 4), ('hunkbytes', ctypes.c_uint32), ('totalhunks', ctypes.c_uint32),
                ('logicalbytes', ctypes.c_uint64), ('metaoffset', ctypes.c_uint64), ('mapoffset', ctypes.c_uint64),
                ('md5', ctypes.c_uint8 * 16), ('parentmd5', ctypes.c_uint8 * 16), ('sha1', ctypes.c_uint8 * 20),
                ('rawsha1', ctypes.c_uint8 * 20), ('parentsha1', ctypes.c_uint8 * 20), ('unitbytes', ctypes.c_uint32),
                ('unitcount', ctypes.c_uint64), ('hunkcount', ctypes.c_uint32), ('mapentrybytes', ctypes.c_uint32),
                ('rawmap', ctypes.c_void_p), ('obsolete', ctypes.c_uint32 * 4)]


class ChdFile:
    """A CHD disc image read through libchdr (BSD-3, tools\\installer\\libchdr.dll). PS2 DVD CHDs (chdman createdvd)
    hold the plain 2048-byte sectors, so the rest of the installer reads it like an .iso."""

    def __init__(self, path):
        dll = os.path.join(HERE, 'libchdr.dll')
        if not os.path.exists(dll):
            raise SetupError('no-chd', 'This TeKComps download can\'t read .chd files (libchdr.dll is missing).',
                             ['Use a plain .iso of your disc, or download TeKComps again.'])
        self.lib = ctypes.CDLL(dll)
        self.lib.chd_open.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p)]
        self.lib.chd_get_header.restype = ctypes.POINTER(ChdHeader)
        self.lib.chd_get_header.argtypes = [ctypes.c_void_p]
        self.lib.chd_read.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_void_p]
        self.lib.chd_close.argtypes = [ctypes.c_void_p]
        self.h = ctypes.c_void_p()
        # libchdr opens the file with the C library: a path in the system's code page (short 8.3 name if it has to)
        enc = os.fsencode(path) if os.name != 'nt' else _ansi_path(path)
        err = self.lib.chd_open(enc, 1, None, ctypes.byref(self.h))
        if err != 0:
            raise SetupError('bad-chd', 'This .chd file could not be opened (libchdr error %d).' % err,
                             ['The file may be damaged or made by a newer chdman: make it again, or use an .iso.'])
        hd = self.lib.chd_get_header(self.h).contents
        self.hunk = hd.hunkbytes
        self.size = hd.logicalbytes
        self.unit = hd.unitbytes
        self.rawsha1 = bytes(hd.rawsha1).hex()
        if self.unit != 2048:
            self.close()
            raise SetupError('chd-cd', 'This .chd is a CD image (%d-byte sectors). The Punisher is a DVD.' % self.unit,
                             ['Make the .chd from your DVD with "chdman createdvd", or use an .iso.'])
        self.buf = ctypes.create_string_buffer(self.hunk)
        self.cached = -1
        self.pos = 0

    def _hunk(self, n):
        if n != self.cached:
            err = self.lib.chd_read(self.h, n, self.buf)
            if err != 0:
                raise SetupError('bad-chd', 'This .chd file is damaged (hunk %d, libchdr error %d).' % (n, err),
                                 ['Make the .chd again from your disc, or use an .iso.'])
            self.cached = n
        return self.buf.raw

    def seek(self, pos, whence=0):
        self.pos = pos if whence == 0 else (self.size + pos if whence == 2 else self.pos + pos)

    def tell(self):
        return self.pos

    def read(self, n=-1):
        if n < 0 or self.pos + n > self.size:
            n = max(0, self.size - self.pos)
        out = bytearray()
        while n > 0:
            h, off = divmod(self.pos, self.hunk)
            take = min(n, self.hunk - off)
            out += self._hunk(h)[off:off + take]
            self.pos += take
            n -= take
        return bytes(out)

    def close(self):
        if self.h:
            self.lib.chd_close(self.h)
            self.h = ctypes.c_void_p()


def _ansi_path(path):
    """A path the C library's fopen can open: the system code page, else the short (8.3) name."""
    try:
        return path.encode('mbcs', 'strict')
    except UnicodeEncodeError:
        buf = ctypes.create_unicode_buffer(32768)
        if ctypes.windll.kernel32.GetShortPathNameW(path, buf, 32768):
            return buf.value.encode('mbcs', 'replace')
        return path.encode('mbcs', 'replace')


def is_chd(path):
    try:
        with open(path, 'rb') as f:
            return f.read(8) == b'MComprHD'
    except OSError:
        return False


class Iso:
    """A PS2 DVD image (ISO 9660, 2048-byte sectors): a plain .iso, or a .chd through libchdr."""

    def __init__(self, path):
        self.chd = is_chd(path)
        self.f = ChdFile(path) if self.chd else open(path, 'rb')
        pvd = self.sector(16)
        if pvd[1:6] != b'CD001':
            self.f.seek(0, 2)
            size = self.f.tell()
            self.f.close()
            raise SetupError('not-iso', 'This file is not a DVD image (.iso or .chd).',
                             ['TeKComps needs an .iso or .chd of your own disc (2048-byte sectors). Images like '
                              '.bin/.cue, .cso or .nrg need to be turned into an .iso first, or point TeKComps to a '
                              'folder with the disc\'s files.' + (' (This file is %.1f GB.)' % (size / 1e9) if size else '')])
        root = pvd[156:190]
        self.root = (struct.unpack('<I', root[2:6])[0], struct.unpack('<I', root[10:14])[0])

    def sector(self, n, count=1):
        self.f.seek(n * 2048)
        return self.f.read(count * 2048)

    def readdir(self, lba, size):
        d = self.sector(lba, (size + 2047) // 2048)[:size]
        i = 0
        out = []
        while i < len(d):
            ln = d[i]
            if ln == 0:
                i = (i // 2048 + 1) * 2048
                continue
            r = d[i:i + ln]
            name = r[33:33 + r[32]]
            if name not in (b'\x00', b'\x01'):
                out.append((name.decode('latin1').split(';')[0], struct.unpack('<I', r[2:6])[0],
                            struct.unpack('<I', r[10:14])[0], bool(r[25] & 2)))
            i += ln
        return out

    def find(self, name):
        for n, lba, size, isdir in self.readdir(*self.root):
            if n.upper() == name.upper() and not isdir:
                return lba, size
        return None

    def read_file(self, name):
        e = self.find(name)
        if not e:
            return None
        self.f.seek(e[0] * 2048)
        return self.f.read(e[1])

    def walk(self, lba=None, size=None, path=''):
        if lba is None:
            lba, size = self.root
        for n, l, s, isdir in self.readdir(lba, size):
            p = n if not path else path + '/' + n
            if isdir:
                yield from self.walk(l, s, p)
            else:
                yield p, l, s

    def close(self):
        self.f.close()


REGIONS = [('SLUS', 'USA'), ('SCUS', 'USA'), ('SLES', 'European'), ('SCES', 'European'), ('SLPM', 'Japanese'),
           ('SLPS', 'Japanese'), ('SCPS', 'Japanese'), ('SLKA', 'Korean'), ('SCKA', 'Korean'), ('SLAJ', 'Asian')]


def serial_from_cnf(cnf):
    m = re.search(r'BOOT2\s*=\s*cdrom0:\\?([A-Z]{4})_(\d{3})\.(\d{2})', cnf.replace('/', '\\'), re.I)
    if not m:
        return None, None
    serial = '%s-%s%s' % (m.group(1).upper(), m.group(2), m.group(3))
    elf = '%s_%s.%s' % (m.group(1).upper(), m.group(2), m.group(3))
    return serial, elf


def redump_check(path, iso):
    """The whole image against Redump (punisher.json "redump"). Returns the matching dump's name for the USA disc,
    None for an unknown image; raises a one-line SetupError for a known other version."""
    if iso.chd:
        sha1, size = iso.f.rawsha1, iso.f.size     # chdman stores the SHA-1 of the plain sectors (= the .iso's)
    else:
        size = os.path.getsize(path)
        known_sizes = {d['size'] for d in GAMEDEF.get('redump', [])}
        if size not in known_sizes:
            return None
        h = hashlib.sha1()
        done = 0
        last = 0
        with open(path, 'rb') as f:
            while True:
                b = f.read(8 << 20)
                if not b:
                    break
                h.update(b)
                done += len(b)
                if time.time() - last > 0.25:
                    last = time.time()
                    emit('progress', done=done, total=size, text='Checking your disc image: %d of %d MB' %
                         (done >> 20, size >> 20))
        sha1 = h.hexdigest()
    for d in GAMEDEF.get('redump', []):
        if d['sha1'] == sha1 and d['size'] == size:
            if d['serial'] == GAMEDEF['serial']:
                return '%s v%s (Redump %d)' % (d['name'], d['version'], d['redump'])
            raise SetupError('wrong-game', 'This is the %s version of The Punisher%s. TeKComps needs the USA one, %s.'
                             % (d['name'], ' (%s)' % d['serial'] if d['serial'] else '', GAMEDEF['serial']),
                             ['Use a disc image made from your own USA disc of The Punisher (%s).' % GAMEDEF['serial']])
    return None


def check_game(path):
    """Is this The Punisher (USA)? Returns a dict; raises SetupError with a plain message if not."""
    want = GAMEDEF['serial']
    if not path or not os.path.exists(path):
        raise SetupError('game-missing', 'That file or folder was not found.', ['Choose your disc image again.'])
    is_dir = os.path.isdir(path)
    iso = None
    try:
        if is_dir:
            cnf_p = os.path.join(path, 'SYSTEM.CNF')
            cnf = open(cnf_p, 'rb').read().decode('latin1') if os.path.exists(cnf_p) else None
        else:
            iso = Iso(path)
            raw = iso.read_file('SYSTEM.CNF')
            cnf = raw.decode('latin1') if raw else None
        if not cnf:
            raise SetupError('not-ps2', 'This is not a PS2 game disc (it has no SYSTEM.CNF).',
                             ['Choose the disc image (.iso) you made from your own The Punisher disc, or the folder '
                              'with its files.'])
        serial, elf = serial_from_cnf(cnf)
        if not serial:
            raise SetupError('not-ps2', 'This disc does not say which game it is (SYSTEM.CNF has no BOOT2 line).',
                             ['Choose the disc image of The Punisher (USA), %s.' % want])
        if serial != want:
            region = dict(REGIONS).get(serial[:4], '')
            same_game = serial in GAMEDEF.get('other_versions', {})
            if same_game:
                msg = 'This is the %s version of The Punisher (%s).' % (GAMEDEF['other_versions'][serial], serial)
            elif region:
                msg = 'This is a different game or version: a %s disc, %s.' % (region, serial)
            else:
                msg = 'This is a different game: %s.' % serial
            raise SetupError('wrong-game', msg + ' TeKComps needs The Punisher, USA version, %s.' % want,
                             ['Use a disc image made from your own USA disc of The Punisher (%s).' % want])
        if is_dir:
            ep = os.path.join(path, elf)
            data = open(ep, 'rb').read() if os.path.exists(ep) else None
        else:
            data = iso.read_file(elf)
        if not data:
            raise SetupError('bad-disc', 'The game program (%s) is missing from this disc.' % elf,
                             ['The disc image may be incomplete: make it again from your disc.'])
        h = hashlib.sha256(data).hexdigest().upper()
        if h != GAMEDEF['elf_sha256'].upper():
            # Dec 14 (v1.0.10, log review): say which values are the player's and which TeKComps knows, and what the
            # difference means (same size = patched or damaged, other size = another version of the program)
            want_size = GAMEDEF.get('elf_size')
            if want_size and len(data) == want_size:
                why = 'it is the right size, so the image was most likely patched or is damaged'
            elif want_size:
                why = 'it is a different size, so it is another version of the game program'
            else:
                why = 'the image may be patched, damaged or another version'
            raise SetupError('bad-version', 'This is The Punisher (USA), but its game program is different from the '
                             'one TeKComps knows: %s. Yours: %s (%s bytes). TeKComps knows: %s (%s bytes).'
                             % (why, h[:16], '{:,}'.format(len(data)), GAMEDEF['elf_sha256'][:16].upper(),
                                '{:,}'.format(want_size) if want_size else '?'),
                             ['The disc image may be damaged or patched: make it again from your own disc, unpatched '
                              '(a clean copy is 1,990,492,160 bytes, CRC32 778C9170).',
                              'Patched for uncensored interrogations, widescreen or cheats? TeKComps has its own: '
                              'Version Original (uncensored) and widescreen are built in, so use the unpatched image.',
                              'Translated versions are not supported.'])
        if is_dir:
            missing = [n for n in GAMEDEF['disc_must_have'] if not os.path.exists(os.path.join(path, n))]
        else:
            names = {p.upper() for p, _l, _s in iso.walk()}
            missing = [n for n in GAMEDEF['disc_must_have'] if n.upper() not in names and
                       not any(x.startswith(n.upper() + '/') for x in names)]
        if missing:
            raise SetupError('bad-disc', 'Files are missing from this disc: %s.' % ', '.join(missing),
                             ['The disc image may be incomplete: make it again from your disc.'])
        verified = redump_check(path, iso) if not is_dir else None
        kind = 'folder' if is_dir else ('.chd disc image' if iso.chd else 'disc image')
        r = {'ok': True, 'serial': serial, 'title': GAMEDEF['title'] + ' (USA)', 'elf_sha256': h, 'source': kind,
             'verified': bool(verified), 'verified_name': verified or ''}
        if is_dir:
            r['note'] = 'A folder can\'t be checked against Redump; the game program was checked.'
        elif not verified:
            r['note'] = ('This image does not match the verified Redump dump of the USA disc (it may be damaged or '
                         'trimmed). The game program is right, so TeKComps will try it.')
            emit('warn', text=r['note'])
        return r
    finally:
        if iso:
            iso.close()


def extract_disc(src, disc_dir):
    """Copy the disc's files to disc_dir (resumable: a file already there with the right size is kept)."""
    os.makedirs(disc_dir, exist_ok=True)
    if os.path.isdir(src):
        items = []
        for root, _d, files in os.walk(src):
            for fn in files:
                p = os.path.join(root, fn)
                rel = os.path.relpath(p, src)
                if rel.split(os.sep)[0].lower() in ('mc0', 'mc1'):
                    continue
                items.append((rel, p, os.path.getsize(p)))
        total = sum(s for _r, _p, s in items) or 1
        done = 0
        for rel, p, s in items:
            out = os.path.join(disc_dir, rel)
            if not (os.path.exists(out) and os.path.getsize(out) == s):
                os.makedirs(os.path.dirname(out), exist_ok=True)
                shutil.copyfile(p, out + '.part')
                os.replace(out + '.part', out)
            done += s
            emit('progress', done=done, total=total, text='Copying the game\'s files: %d of %d MB' %
                 (done >> 20, total >> 20))
        return
    iso = Iso(src)
    try:
        items = list(iso.walk())
        total = sum(s for _p, _l, s in items) or 1
        done = 0
        last = 0
        for rel, lba, size in items:
            out = os.path.join(disc_dir, *rel.split('/'))
            if os.path.exists(out) and os.path.getsize(out) == size:
                done += size
                continue
            os.makedirs(os.path.dirname(out), exist_ok=True)
            iso.f.seek(lba * 2048)
            left = size
            with open(out + '.part', 'wb') as o:
                while left:
                    b = iso.f.read(min(left, 8 << 20))
                    if not b:
                        raise SetupError('bad-disc', 'The disc image ends too early (%s).' % rel,
                                         ['The disc image may be incomplete: make it again from your disc.'])
                    o.write(b)
                    left -= len(b)
                    done += len(b)
                    if time.time() - last > 0.25:
                        last = time.time()
                        emit('progress', done=done, total=total,
                             text='Copying the game\'s files: %d of %d MB' % (done >> 20, total >> 20))
            os.replace(out + '.part', out)
        emit('progress', done=total, total=total, text='Copying the game\'s files: %d MB' % (total >> 20))
    finally:
        iso.close()


# ---- downloads ----------------------------------------------------------------------------------------------------
def download(item, dest_dir, label):
    """Download a pinned file (url, sha256, size): resumes, retries 3 times, never uses a file with the wrong hash."""
    os.makedirs(dest_dir, exist_ok=True)
    out = os.path.join(dest_dir, item['file'])
    if os.path.exists(out) and sha256_file(out) == item['sha256']:
        info('%s: already downloaded and checked.' % label)
        return out
    part = out + '.part'
    for attempt in (1, 2):   # a wrong hash: delete and download once more
        tries = 0
        while True:
            have = os.path.getsize(part) if os.path.exists(part) else 0
            if have > item['size']:
                os.remove(part)
                have = 0
            if have == item['size']:
                break
            req = urllib.request.Request(item['url'], headers={'User-Agent': 'TeKComps-installer/' + VERSION})
            if have:
                req.add_header('Range', 'bytes=%d-' % have)
            try:
                with urllib.request.urlopen(req, timeout=30) as r:
                    if have and r.status != 206:
                        have = 0   # the server ignored the range: start again
                    with open(part, 'ab' if have else 'wb') as f:
                        last = 0
                        got = have
                        while True:
                            b = r.read(1 << 20)
                            if not b:
                                break
                            f.write(b)
                            got += len(b)
                            if time.time() - last > 0.25:
                                last = time.time()
                                emit('progress', done=got, total=item['size'],
                                     text='%s: %d of %d MB' % (label, got >> 20, item['size'] >> 20))
                tries = 0
            except (urllib.error.URLError, OSError, TimeoutError) as e:
                tries += 1
                if LOG:
                    LOG.write('download error (%s, try %d): %s\n' % (item['url'], tries, e))
                if tries > 3:
                    raise SetupError('download', 'The download stopped (%s).' % label,
                                     ['Check your internet connection and press Retry: the download continues '
                                      'where it stopped.'])
                emit('warn', text='The download stopped; trying again in %d s (%d of 3).' % (5 * tries, tries))
                time.sleep(5 * tries)
        h = sha256_file(part)
        if h == item['sha256']:
            os.replace(part, out)
            emit('progress', done=item['size'], total=item['size'], text='%s: done, checked' % label)
            return out
        os.remove(part)
        if LOG:
            LOG.write('wrong SHA-256 for %s: %s (want %s)\n' % (item['url'], h, item['sha256']))
        if attempt == 1:
            emit('warn', text='%s: the download was damaged; downloading it again.' % label)
    raise SetupError('download-hash', '%s: the downloaded file is not the expected one (its fingerprint is wrong).'
                     % label, ['Press Retry. If it happens again, the file on the server may have changed: use '
                               '"Copy report" and send it to TeK.'])


# ---- the data folder ------------------------------------------------------------------------------------------------
# Everything TeKComps writes goes in ONE data folder: RECOMPLAUNCHER_DATA when RecompLauncher starts it (or --data),
# else <program folder>\recompdata (the same name RecompLauncher uses, so both find the same build). Inside it:
#   game\    the built game exe + the engine files beside it; settings.toml, achievements, screenshots
#   disc\    the game's files copied from the player's disc (the game reads them here; saves in disc\mc0, disc\mc1)
#   setup\   install state, the build marker, downloads, the compiler, work files (removed after the build)
#   logs\    a log per run
# Nothing is written anywhere else: no AppData, Documents, registry, shortcuts or "Installed apps" entry.
def default_data():
    d = os.environ.get('RECOMPLAUNCHER_DATA')
    return os.path.abspath(d) if d else os.path.join(ROOT, 'recompdata')


def setup_dir(dest, *parts):
    return os.path.join(dest, 'setup', *parts)


class State:
    def __init__(self, dest):
        self.path = setup_dir(dest, 'install-state.json')
        self.d = json.load(open(self.path, encoding='utf-8')) if os.path.exists(self.path) else {}
        self.d.setdefault('steps', {})

    def save(self):
        os.makedirs(os.path.dirname(self.path), exist_ok=True)
        tmp = self.path + '.tmp'
        with open(tmp, 'w', encoding='utf-8') as f:
            json.dump(self.d, f, indent=1)
        os.replace(tmp, self.path)

    def done(self, step):
        return self.d['steps'].get(step) == 'done'

    def mark(self, step, status):
        self.d['steps'][step] = status
        self.save()


def build_id():
    """Changes whenever what the build makes changes: the program version + the recipe files."""
    h = hashlib.sha256(VERSION.encode())
    for p in (os.path.join(HERE, 'punisher.json'), os.path.join(HERE, 'toolchains.json'),
              os.path.join(ROOT, 'sdk', 'build.json'), os.path.join(ROOT, 'tools', 'recomp', 'config.toml'),
              os.path.join(ROOT, 'tools', 'recomp', 'hooks.txt')):
        if os.path.exists(p):
            h.update(open(p, 'rb').read())
    return h.hexdigest()[:16]


def marker_path(dest):
    return setup_dir(dest, 'built.json')


# the choices that make a build different (built.json keeps them; a changed one builds again). v1.0.11: + hd_intro
BUILT_OPTIONS = ('achievements', 'hud', 'hd_intro')


def already_built(dest, opts):
    m = marker_path(dest)
    exe = os.path.join(dest, 'game', GAMEDEF['exe_name'])
    if not (os.path.exists(m) and os.path.exists(exe)):
        return False
    try:
        d = json.load(open(m, encoding='utf-8'))
    except (OSError, ValueError):
        return False
    want = {k: opts[k] for k in BUILT_OPTIONS}
    return d.get('build') == build_id() and d.get('options') == want


# ---- install steps --------------------------------------------------------------------------------------------------
ZIG_SAID = {}   # the compiler step and the build step both ask for it: say "already here" once


def get_zig(dest, allow_download=True):
    z = TOOLCHAINS['zig']
    tc = setup_dir(dest, 'toolchain', z['folder'])
    exe = os.path.join(tc, *z['exe'].split('/'))
    # v1.0.10: the compiler is kept after a build (updates build again faster); another version's copy goes
    top = setup_dir(dest, 'toolchain')
    if os.path.isdir(top):
        for d in os.listdir(top):
            if d.startswith('zig-') and d not in (z['folder'], 'zig-cache'):
                shutil.rmtree(os.path.join(top, d), ignore_errors=True)
                shutil.rmtree(os.path.join(top, 'zig-cache'), ignore_errors=True)
                info('Removed the compiler of an earlier version (%s).' % d)
    if os.path.exists(exe) and os.path.exists(os.path.join(tc, '.complete')):
        if not ZIG_SAID.get(exe):
            ZIG_SAID[exe] = True
            info('The compiler is already here (%s): kept from the last build.' % z['name'])
        return exe
    if not allow_download:
        raise SetupError('needs-download', 'Building the game needs the zig compiler: a one-time download of %d MB '
                         'from pypi.org (about 1-3 minutes).' % (z['size'] >> 20),
                         ['Start TeKComps Punisher.exe and say Yes to the download, or in RecompLauncher tick '
                          '"Download the compiler" on the setup screen.'])
    whl = download(z, setup_dir(dest, 'downloads'), 'Downloading the compiler (%s, once)' % z['name'])
    info('Unpacking the compiler...')
    if os.path.exists(tc):
        shutil.rmtree(tc)
    with zipfile.ZipFile(whl) as zf:
        members = [m for m in zf.namelist() if m.startswith(z['zip_prefix'])]
        for i, m in enumerate(members):
            zf.extract(m, tc)
            if i % 200 == 0:
                emit('progress', done=i, total=len(members), text='Unpacking the compiler: %d of %d files' %
                     (i, len(members)))
    open(os.path.join(tc, '.complete'), 'w').close()
    ZIG_SAID[exe] = True
    os.remove(whl)   # 100 MB: the unpacked compiler is kept, the download is not
    return exe


def zig_env(dest):
    env = dict(os.environ)
    cache = setup_dir(dest, 'toolchain', 'zig-cache')
    env['ZIG_GLOBAL_CACHE_DIR'] = cache
    env['ZIG_LOCAL_CACHE_DIR'] = cache
    return env


def translate(dest):
    """Game code: ps2_recomp (twice: the main list, then the three functions it misses), then into the runner."""
    py = sys.executable
    rc = os.path.join(ROOT, 'tools', 'recomp')
    scripts = os.path.join(ROOT, 'tools', 'scripts')
    work = setup_dir(dest, 'work')
    if os.path.exists(work):
        shutil.rmtree(work)
    rdir = os.path.join(work, 'recomp')
    os.makedirs(rdir)
    for n in ('config.toml', 'functions_map_tek.csv'):
        shutil.copy2(os.path.join(rc, n), rdir)
    shutil.copy2(os.path.join(dest, 'disc', GAMEDEF['elf']), rdir)
    exe = os.path.join(rc, 'ps2_recomp.exe')
    emit('progress', done=0, total=4, text='Translating the game\'s code (1 of 4)')
    run([exe, 'config.toml'], cwd=rdir, what='Translating the game\'s code')
    emit('progress', done=1, total=4, text='Translating the missing functions (2 of 4)')
    run([py, '-I', os.path.join(scripts, 'make_missing_functions.py'), '--add-rows',
         os.path.join(rdir, 'functions_map_tek.csv'), os.path.join(rdir, 'functions_map_missing.csv')])
    cfg = open(os.path.join(rdir, 'config.toml'), encoding='utf-8').read()
    cfg = cfg.replace('ghidra_output = "functions_map_tek.csv"', 'ghidra_output = "functions_map_missing.csv"')
    cfg = cfg.replace('output = "./gen/"', 'output = "./gen-missing/"')
    open(os.path.join(rdir, 'config-missing.toml'), 'w', encoding='utf-8').write(cfg)
    run([exe, 'config-missing.toml'], cwd=rdir, what='Translating the missing functions')
    ov = os.path.join(work, 'overrides')
    shutil.copytree(os.path.join(rc, 'overrides'), ov)
    run([py, '-I', os.path.join(scripts, 'make_missing_functions.py'), os.path.join(rdir, 'gen-missing'),
         os.path.join(ov, 'punisher_missing_functions.cpp')])
    emit('progress', done=2, total=4, text='Putting the code together (3 of 4)')
    gen = os.path.join(work, 'gen')
    os.makedirs(os.path.join(gen, 'include'))
    os.makedirs(os.path.join(gen, 'src', 'runner'))
    run([py, '-I', os.path.join(scripts, 'sync_runner.py'), os.path.join(rdir, 'gen'), gen, ov,
         os.path.join(rc, 'hooks.txt')], what='Putting the code together')
    run([py, '-I', os.path.join(scripts, 'make_mmi_fix_overrides.py'), os.path.join(gen, 'src', 'runner'),
         os.path.join(gen, 'src', 'runner', 'punisher_mmi_fixes.cpp')])
    shutil.rmtree(rdir)   # the raw output is in the runner now
    emit('progress', done=4, total=4, text='The game\'s code is ready')
    return gen


def parse_depfile(path):
    """The files a make-style dependency file (clang -MD) lists, as written (spaces in names are escaped "\\ ")."""
    text = open(path, encoding='utf-8', errors='replace').read().replace('\\\r\n', ' ').replace('\\\n', ' ')
    parts = re.split(r'(?<!\\):\s', text, maxsplit=1)
    if len(parts) < 2:
        return []
    return [t.replace('\\ ', ' ').replace('\\#', '#').replace('$$', '$')
            for t in re.split(r'(?<!\\)\s+', parts[1].strip()) if t]


class ObjCache:
    """v1.0.10: the compiled parts of the last build, kept in setup\\cache\\obj. A part whose command and source are the
    same and whose every input (the files clang's -MD list names, and the precompiled header's inputs) has the same
    content is not compiled again: an update that changes a few files compiles only the parts that read them. Paths are
    kept relative to the SDK, the generated code, the work folder and the compiler, so a new install folder still
    matches."""

    def __init__(self, dest, roots, salt):
        self.dir = setup_dir(dest, 'cache', 'obj')
        os.makedirs(self.dir, exist_ok=True)
        self.roots = sorted(((k, self.canon(v)) for k, v in roots.items()), key=lambda kv: -len(kv[1]))
        self.salt = salt
        self.hashes = {}
        self.lock = threading.Lock()
        self.used = set()
        self.extra = {}   # the precompiled header's inputs: normalized path -> hash
        self.hits = 0
        self.use = True   # False: nothing is taken from the cache (--fresh, or the link failed with cached parts)

    @staticmethod
    def canon(p):
        return os.path.normcase(os.path.abspath(p)).replace('\\', '/')

    def norm(self, p):
        c = self.canon(p)
        for k, v in self.roots:
            if c == v or c.startswith(v + '/'):
                return k + c[len(v):]
        return c

    def real(self, n):
        for k, v in self.roots:
            if n == k or n.startswith(k + '/'):
                return v + n[len(k):]
        return n

    def norm_text(self, text):
        out = text.replace('\\', '/')
        for k, v in self.roots:
            out = re.sub(re.escape(v), k, out, flags=re.I)
        return out

    def file_hash(self, real_path):
        with self.lock:
            if real_path in self.hashes:
                return self.hashes[real_path]
        try:
            h = sha256_file(real_path)
        except OSError:
            h = None
        with self.lock:
            self.hashes[real_path] = h
        return h

    def inputs(self, depfile):
        """normalized path -> hash of the files a depfile names (work-folder files left out: the unity file is in the
        key, the precompiled header in self.extra)"""
        out = {}
        for d in parse_depfile(depfile):
            n = self.norm(d)
            if n.startswith('{obj}/'):
                continue
            out[n] = self.file_hash(self.real(n))
        return out

    def key(self, cmd, src):
        h = hashlib.sha256(self.salt.encode())
        h.update(self.norm_text(subprocess.list2cmdline(cmd)).encode())
        with open(src, 'rb') as f:
            h.update(self.norm_text(f.read().decode('utf-8', 'replace')).encode())
        return h.hexdigest()[:24]

    def paths(self, key):
        return os.path.join(self.dir, key + '.obj'), os.path.join(self.dir, key + '.json')

    def lookup(self, key):
        o, m = self.paths(key)
        with self.lock:
            self.used.add(key)
        if not self.use or not (os.path.exists(o) and os.path.exists(m)):
            return None
        try:
            meta = json.load(open(m, encoding='utf-8'))
            deps, want = meta['inputs'], meta['obj']
        except (OSError, ValueError, KeyError, TypeError):
            return None
        for n, h in deps.items():
            if h is None or self.file_hash(self.real(n)) != h:
                return None
        # v1.0.10 (review A2): the part itself must be the one stored (cut short or damaged on disk = compiled again)
        try:
            if os.path.getsize(o) != want['size'] or sha256_file(o) != want['sha256']:
                return None
        except (OSError, KeyError, TypeError):
            return None
        with self.lock:
            self.hits += 1
        return o

    def store(self, key, depfile):
        deps = dict(self.extra)
        deps.update(self.inputs(depfile))
        o, m = self.paths(key)
        with open(m + '.part', 'w', encoding='utf-8') as f:
            json.dump({'inputs': deps, 'obj': {'size': os.path.getsize(o), 'sha256': sha256_file(o)}}, f)
        os.replace(m + '.part', m)

    def forget_unused(self):
        n = 0
        for name in os.listdir(self.dir):
            if name.split('.', 1)[0] not in self.used:
                try:
                    os.remove(os.path.join(self.dir, name))
                    n += 1
                except OSError:
                    pass
        return n


def compile_and_link(dest, gen, jobs, exe_out, allow_download=True, use_cache=True):
    """Compile the generated code with the SDK's exact recipe (build.json) and link it with the prebuilt engine."""
    sdk = os.path.join(ROOT, 'sdk')
    b = json.load(open(os.path.join(sdk, 'build.json'), encoding='utf-8'))
    zig = get_zig(dest, allow_download)
    env = zig_env(dest)
    obj = setup_dir(dest, 'work', 'obj')
    os.makedirs(obj, exist_ok=True)
    fwd = lambda p: p.replace('\\', '/')

    def sub(s):
        return s.replace('{sdk}', fwd(sdk)).replace('{gen}', fwd(gen)).replace('{obj}', fwd(obj))

    cxx = [zig, 'c++'] + b['target']
    hxx = os.path.join(obj, 'cmake_pch.hxx')
    with open(hxx, 'w', encoding='utf-8', newline='\n') as f:
        f.write('/* generated by TeKComps setup (as CMake) */\n\n#pragma clang system_header\n#ifdef __cplusplus\n')
        for h in b['pch']['headers']:
            f.write('#include "%s"\n' % sub(h))
        f.write('#endif // __cplusplus\n')
    with open(hxx + '.cxx', 'w', encoding='utf-8', newline='\n') as f:
        f.write('/* generated by TeKComps setup (as CMake) */\n')
    pch = hxx + '.pch'
    use_pch = ['-Xclang', '-include-pch', '-Xclang', fwd(pch), '-Xclang', '-include', '-Xclang', fwd(hxx)]
    emit('progress', done=0, total=1, text='Compiling the game: preparing (the first time the compiler also '
                                           'prepares its own libraries: a minute or two)')
    pch_dep = os.path.join(obj, 'pch.d')
    run(cxx + [sub(x) for x in b['pch']['flags']] + [sub(b['gen_include'])] +
        ['-Xclang', '-emit-pch', '-Xclang', '-include', '-Xclang', fwd(hxx), '-x', 'c++-header', '-o', fwd(pch),
         '-MD', '-MF', fwd(pch_dep), '-c', fwd(hxx + '.cxx')], what='Preparing the compile', low_priority=True, env=env)
    # v1.0.10 (review D1): the precompiled header's recipe and the target are in every part's key
    salt = TOOLCHAINS['zig']['name'] + '|' + json.dumps({'pch': b['pch'], 'target': b['target']}, sort_keys=True)
    cache = ObjCache(dest, {'{sdk}': sdk, '{gen}': gen, '{obj}': obj, '{zig}': os.path.dirname(zig)}, salt)
    cache.use = use_cache
    cache.extra = cache.inputs(pch_dep)

    runner = os.path.join(gen, 'src', 'runner')
    files = sorted(fwd(os.path.join(runner, n)) for n in os.listdir(runner)
                   if n.endswith('.cpp') and n != 'vu1_compiled.cpp')
    files += [sub(t) for t in b['unity']['tail']]
    n = b['unity']['batch']
    batches = [files[i:i + n] for i in range(0, len(files), n)]
    jobsl = []
    for i, bl in enumerate(batches):
        u = os.path.join(obj, 'unity_%d_cxx.cxx' % i)
        text = '/* generated by TeKComps setup (as CMake) */\n\n' + ''.join(
            '/* NOLINTNEXTLINE(bugprone-suspicious-include,misc-include-cleaner) */\n#include "%s"\n\n' % p for p in bl)
        open(u, 'w', encoding='utf-8', newline='\n').write(text)
        jobsl.append((cxx + [sub(x) for x in b['unity']['flags']] + [sub(b['gen_include'])] + use_pch +
                      ['-c', fwd(u)], u))
    for s in b['separate']:
        jobsl.append((cxx + [sub(x) for x in s['flags']] + [sub(b['gen_include'])] + use_pch +
                      ['-c', sub(s['src'])], sub(s['src'])))
    # v1.0.10: the parts the last build compiled from the same inputs are taken from the cache (ObjCache)
    keyed = [(cmd, cache.key(cmd, src), src) for cmd, src in jobsl]
    objs = []
    queue = []
    for cmd, k, src in keyed:
        o = cache.lookup(k)
        objs.append(o or cache.paths(k)[0])
        if not o:
            queue.append((cmd, k, src))
    if cache.hits:
        info('%d of %d parts are the same as in the last build: taken from the cache, not compiled again.'
             % (cache.hits, len(keyed)))

    total = len(queue)
    done = [0]
    errors = []
    lock = threading.Lock()
    t0 = time.time()

    def compile_one(cmd, k, src):
        o, _m = cache.paths(k)
        part = o + '.part'
        dep = os.path.join(obj, k + '.d')
        for f in (part, dep):
            if os.path.exists(f):
                os.remove(f)
        run(cmd + ['-MD', '-MF', fwd(dep), '-o', fwd(part)], what='Compiling part %s' % os.path.basename(src),
            low_priority=True, env=env)
        os.replace(part, o)
        cache.store(k, dep)

    def worker():
        while True:
            with lock:
                if not queue or errors:
                    return
                cmd, k, src = queue.pop(0)
            try:
                compile_one(cmd, k, src)
            except (SetupError, OSError):
                # a virus scanner can hold a file for a moment: wait and try that part once more
                time.sleep(3)
                try:
                    compile_one(cmd, k, src)
                    info('Part %s compiled on the second try.' % os.path.basename(src))
                except (SetupError, OSError) as e:
                    with lock:
                        errors.append(e if isinstance(e, SetupError) else SetupError(
                            'compile', 'A file could not be written: %s' % e, AV_TIPS))
                    return
            with lock:
                done[0] += 1
                el = time.time() - t0
                left = el / done[0] * (total - done[0])
                emit('progress', done=done[0], total=total,
                     text='Compiling the game: part %d of %d (about %s left)' % (done[0], total, nice_time(left)))

    threads = [threading.Thread(target=worker) for _ in range(max(1, jobs))]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    if errors:
        raise errors[0]
    if total:
        info('Compiled %d parts in %s with %d at a time.' % (total, nice_time(time.time() - t0), jobs))
    gone = cache.forget_unused()
    if gone:
        info('%d old cache files of parts no longer used: removed.' % gone)

    emit('progress', done=0, total=1, text='Linking the game')
    rsp = os.path.join(obj, 'link.rsp')
    objs = [fwd(o) for o in objs] + [sub(x) for x in b['link']['objects']]
    with open(rsp, 'w', encoding='utf-8', newline='\n') as f:
        f.write(' '.join('"%s"' % a if ' ' in a else a for a in objs + [sub(x) for x in b['link']['libs']]))
    tmp_exe = exe_out + '.part.exe'
    os.makedirs(os.path.dirname(exe_out), exist_ok=True)
    try:
        run(cxx + b['link']['flags'] + ['@' + fwd(rsp), '-o', fwd(tmp_exe)] + b['link']['after'],
            what='Linking the game', low_priority=True, env=env)
    except SetupError:
        if not (use_cache and cache.hits):
            raise
        # v1.0.10 (review A2): a damaged part from the cache can break the link: forget the cache, compile all once more
        info('Linking with %d parts from the cache failed: every part is compiled again.' % cache.hits)
        shutil.rmtree(cache.dir, ignore_errors=True)
        return compile_and_link(dest, gen, jobs, exe_out, allow_download, use_cache=False)
    replace_retry(tmp_exe, exe_out)   # (fails while the game is open: the earlier build stays whole and playable)
    dest_marker = marker_path(dest)
    if os.path.exists(dest_marker):
        os.remove(dest_marker)   # from here on the earlier build is gone: a build cut short must never look finished
    for extra in (tmp_exe[:-4] + '.pdb', exe_out[:-4] + '.part.pdb'):
        if os.path.exists(extra):
            os.remove(extra)
    emit('progress', done=1, total=1, text='The game is built')


AV_TIPS = ['A virus scanner may be holding the game\'s files: wait a minute and try again, or add the TeKComps '
           'Punisher folder to its exclusions.']


def replace_retry(src, dst, seconds=30):
    """os.replace, retried for up to 30 s while a virus scanner holds the file."""
    end = time.time() + seconds
    while True:
        try:
            os.replace(src, dst)
            return
        except PermissionError as e:
            if time.time() > end:
                raise SetupError('link', 'The game file could not be put in place: %s' % e, AV_TIPS)
            time.sleep(1)


def nice_time(s):
    s = int(s + 0.5)
    if s < 60:
        return '%d s' % s
    return '%d min %02d s' % (s // 60, s % 60)


def make_game_folder(dest):
    """The engine files next to the game exe (from the program's engine\\ folder). A file the player owns
    (settings.toml once it exists, saves) is never overwritten: the shipped settings are only the default."""
    src = os.path.join(ROOT, 'engine')
    game = os.path.join(dest, 'game')
    files = [os.path.join(r, f) for r, _d, fs in os.walk(src) for f in fs]
    for i, s in enumerate(files):
        rel = os.path.relpath(s, src)
        o = os.path.join(game, rel)
        if rel.lower() == 'settings.toml' and os.path.exists(o):
            continue
        os.makedirs(os.path.dirname(o), exist_ok=True)
        shutil.copy2(s, o + '.part')
        os.replace(o + '.part', o)
        if i % 20 == 0:
            emit('progress', done=i, total=len(files), text='Setting up the game folder: %d of %d files' % (i, len(files)))


def make_achievements(dest):
    scripts = os.path.join(ROOT, 'tools', 'scripts')
    run(['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
         os.path.join(scripts, 'achievements', 'make-achievement-assets.ps1'), '-Data', os.path.join(dest, 'disc', 'DATA'),
         '-Game', os.path.join(dest, 'game'), '-Python', sys.executable,
         '-Work', setup_dir(dest, 'work', 'achievements')],
        what='Making the achievement pictures and sound', low_priority=True)


def get_hd_tools(dest):
    """Real-ESRGAN and texconv (pinned, SHA-256 checked) for the HD option. Kept in setup\\hd-tools (not removed at
    the end like the compiler): the game uses them after a session to make the rest of the HD pictures (hd-later)."""
    tc = setup_dir(dest, 'hd-tools')
    r = TOOLCHAINS['realesrgan']
    folder = os.path.join(tc, r['folder'])
    exe = None
    if os.path.exists(os.path.join(folder, '.complete')):
        exe = next((os.path.join(a, r['exe']) for a, _d, fs in os.walk(folder) if r['exe'] in fs), None)
    if not exe:
        z = download(r, setup_dir(dest, 'downloads'), 'Downloading Real-ESRGAN (%d MB, once)' % (r['size'] >> 20))
        if os.path.exists(folder):
            shutil.rmtree(folder)
        with zipfile.ZipFile(z) as zf:
            zf.extractall(folder)
        open(os.path.join(folder, '.complete'), 'w').close()
        exe = next((os.path.join(a, r['exe']) for a, _d, fs in os.walk(folder) if r['exe'] in fs), None)
        if not exe:
            raise SetupError('bad-download', 'Real-ESRGAN could not be unpacked.', ['Start the setup again.'])
    t = TOOLCHAINS['texconv']
    texconv = download(t, os.path.join(tc, 'texconv'), 'Downloading texconv (1 MB, once)')
    return exe, texconv


def hd_scripts_dir():
    p = os.path.join(ROOT, 'tools', 'scripts', 'hd-textures')   # the package
    return p if os.path.isdir(p) else os.path.join(ROOT, 'tools', 'hd-textures')   # the source tree


def hd_recipe_id():
    """v1.0.10: changes when what the HD step makes changes: its scripts and lists, the pinned Real-ESRGAN and texconv,
    the game program. hd-later* (the after-play step) is left out: it adds pictures, the pack itself stays right."""
    h = hashlib.sha256(GAMEDEF['elf_sha256'].upper().encode())
    for name in ('realesrgan', 'texconv'):
        h.update(json.dumps(TOOLCHAINS[name], sort_keys=True).encode())
    for base in (os.path.join(ROOT, 'tools', 'scripts', 'hd'), hd_scripts_dir()):
        for r, ds, fs in os.walk(base):
            ds[:] = sorted(d for d in ds if d != '__pycache__')
            for f in sorted(fs):
                if f.lower().startswith('hd-later'):
                    continue
                path = os.path.join(r, f)
                h.update(os.path.relpath(path, base).replace('\\', '/').encode() + b'\0')
                with open(path, 'rb') as fh:
                    h.update(fh.read())
    return h.hexdigest()[:16]


# v1.0.10: the HD recipe of versions made before setup wrote hd-made.json (their packs are the same as this
# version's when the id matches: an update from them keeps the pack)
# (worked out from the v1.0.7-v1.0.9 packages on Dec 14, 2026; v1.0.7's checks were older, so its pack is made again)
HD_RECIPES_BEFORE_MARKER = {'1.0.8': 'c25aeb7f8d909efd', '1.0.9': 'c25aeb7f8d909efd'}


# v1.0.10 changed only what happens when the graphics card stops partway (batches, made again; upscale-textures.ps1):
# packs of these recipes have the same pictures whenever that didn't happen, so a complete one is kept.
# v1.0.11 (Dec 15, 2026): emptied. The new level-recipe.tsv is matched by PCSX2's own hashes: 624 lines of the old
# recipe made another picture (579 another palette, 45 other pixels), and ~1,040 pictures are new. No earlier pack
# (v1.0.8/9 'c25aeb7f8d909efd', v1.0.10) has the same pictures, so every one is made again once (cleaner than taking
# 624 names out: their right pictures would then wait for hd-later, and the new ones would be missing anyway).
HD_RECIPES_SAME_WHEN_COMPLETE = set()
# v1.0.12 (Dec 21, 2026): the only change to the HD step is a stricter check (wrong dots and blocks, hd-compare.ps1), so
# a pack made by v1.0.11 is kept and only looked through once (check-made-pack.ps1, about a minute): just its wrong
# pictures are made again or taken out. If a later change makes OTHER pictures, empty this set.
HD_RECIPES_CHECK_ONCE = {'51cfe64d1217ce54'}   # worked out from the v1.0.11 package players have
# the 52 tiny textures (8x8 or smaller) are never made (TeK's v1.0.9 pack, Dec 14: exactly those 52 missing), + a few
HD_PACK_MAY_MISS = 72


def hd_made_path(dest):
    return setup_dir(dest, 'hd-made.json')


def hd_level_missing(dest):
    """How many HD level pictures of the recipe are not in the pack (made by the HD step as .dds, or .png)."""
    rep = os.path.join(dest, 'game', 'textures-hd-bc7', GAMEDEF['serial'], 'replacements')
    have = {os.path.splitext(n)[0].lower() for n in os.listdir(rep)} if os.path.isdir(rep) else set()
    missing = 0
    with open(os.path.join(ROOT, 'tools', 'scripts', 'hd', 'level-recipe.tsv'), encoding='utf-8') as f:
        for line in f:
            if line.startswith('#') or not line.strip():
                continue
            if os.path.splitext(line.split('\t', 1)[0])[0].lower() not in have:
                missing += 1
    return missing


def hd_pack_kept(dest):
    """What hd-made.json should say (truthy) when the HD textures and HD intro in the game folder were made by this
    same recipe, or by one that makes the same pictures and the pack is complete (an update or a rebuild then keeps
    them: 10 to 20 minutes on a fast graphics card, up to an hour on others); None otherwise."""
    game = os.path.join(dest, 'game')
    bc7 = os.path.join(game, 'textures-hd-bc7', GAMEDEF['serial'])
    if not os.path.isdir(bc7) or not any(os.scandir(bc7)):
        return False
    try:
        made = json.load(open(hd_made_path(dest), encoding='utf-8'))
    except (OSError, ValueError):
        made = None
        try:   # an install made before hd-made.json: its version's recipe, when known
            old = json.load(open(setup_dir(dest, 'install.json'), encoding='utf-8'))
            v = re.search(r'(\d+\.\d+\.\d+)', str(old.get('version', '')))
            rid = HD_RECIPES_BEFORE_MARKER.get(v.group(1)) if v else None
            if rid and old.get('options', {}).get('hud'):
                made = {'recipe': rid, 'intro': os.path.exists(os.path.join(game, 'movies', 'intro.mkv'))}
        except (OSError, ValueError):
            pass
    if not made:
        return None
    check = made.get('recipe') in HD_RECIPES_CHECK_ONCE
    if made.get('recipe') != hd_recipe_id() and not check:
        if made.get('recipe') not in HD_RECIPES_SAME_WHEN_COMPLETE:
            return None
        missing = hd_level_missing(dest)
        if missing > HD_PACK_MAY_MISS:
            info('The HD textures from your last build miss %d pictures (the graphics card most likely stopped partway '
                 'while making them): they are made again.' % missing)
            return None
    if made.get('intro') and not os.path.exists(os.path.join(game, 'movies', 'intro.mkv')):
        return None
    return dict(made, kept_by=VERSION, check=check)


def check_kept_hd(dest, esrgan, texconv):
    """v1.0.12: look once through a kept HD pack for pictures full of wrong dots (check-made-pack.ps1). True when it was
    checked. A check that could not run never stops the update: the pack stays as it is and the next update looks again."""
    info('Looking through your HD textures once for wrong pictures (about a minute; the right ones stay as they are).')
    try:
        out = run_live(['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
                        os.path.join(ROOT, 'tools', 'scripts', 'hd', 'check-made-pack.ps1'), '-Data', dest, '-Python',
                        sys.executable, '-RealEsrgan', esrgan, '-Texconv', texconv],
                       what='Checking the HD textures', parts=HD_PARTS_CHECK)
    except SetupError:
        out = ''
    m = re.search(r'^hd-check: (\d+) (\d+) (\d+) (\d+)', out, re.M)
    if not m:
        info('The HD textures could not be checked this time: they stay as they are.')
        return False
    n, bad, again, gone = (int(x) for x in m.groups())
    if not bad:
        info('All %d HD textures are right.' % n)
    else:
        info('%d of %d HD textures had wrong dots in them (a graphics driver problem). %s' % (bad, n, ' '.join(
            (['%d made again.' % again] if again else []) +
            (['%d taken out: the game shows its own texture there and tries again after you play.' % gone] if gone else []))))
    return True


def hd_recipe_names():
    """The replacement names (no extension, lower case) level-recipe.tsv makes."""
    with open(os.path.join(ROOT, 'tools', 'scripts', 'hd', 'level-recipe.tsv'), encoding='utf-8') as f:
        return {os.path.splitext(l.split('\t', 1)[0])[0].lower() for l in f if l.strip() and not l.startswith('#')}


def remove_wrong_hd(dest):
    """v1.0.10: the HD level pictures that setup made wrong before (level-wrong-names.txt: level-recipe.tsv named the
    wrong disc texture, e.g. the black shapes on the first mission's road) come out of a kept pack (the BC7 pack, the
    PNG pack and the HUD-only pack). The game then shows its own texture there, and hd-later makes the right HD
    picture from what the game shows (hd-later-names.txt). Returns how many files were removed."""
    try:
        with open(os.path.join(ROOT, 'tools', 'scripts', 'hd', 'level-wrong-names.txt'), encoding='utf-8') as f:
            names = {os.path.splitext(l.strip())[0].lower() for l in f if l.strip() and not l.startswith('#')}
        # v1.0.11: never a name this recipe makes (it makes it right; 250 of v1.0.10's 260 came back that way)
        names -= hd_recipe_names()
    except OSError:
        return 0
    n = 0
    for pack in ('textures-hd-bc7', 'textures-hd', 'textures-hud'):
        rep = os.path.join(dest, 'game', pack, GAMEDEF['serial'], 'replacements')
        if not os.path.isdir(rep):
            continue
        for e in os.scandir(rep):
            if e.is_file() and os.path.splitext(e.name)[0].lower() in names:
                os.remove(e.path)
                n += 1
    return n


def make_hd(dest, full, allow_download=True, remake=False, intro=True):
    """The PC key pictures and HD fonts (always, seconds); with the HD option also the HD level textures and (unless
    the player said no: intro=False) the HD intro (Real-ESRGAN on the graphics card; v1.0.10 took 8.5 min on an RX 9070 XT,
    14 on an RTX 5070 Laptop, 46 on an RTX 3070 (v1.0.7); v1.0.11's recipe has ~30% more pictures). All from the
    player's own disc."""
    cmd = ['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
           os.path.join(ROOT, 'tools', 'scripts', 'hd', 'make-hd.ps1'), '-Data', dest, '-Python', sys.executable]
    if full:
        if not allow_download:
            raise SetupError('needs-download', 'The HD textures need Real-ESRGAN (45 MB) and texconv (1 MB): a one-time '
                             'download from github.com.', ['Start the setup again and allow the download.'])
        esrgan, texconv = get_hd_tools(dest)
        # v1.0.10 (review A4): "build again from your disc image" (Shift) makes them again; an update keeps them
        kept = None if remake else hd_pack_kept(dest)
        if remake:
            info('Building again from your disc image: the HD textures and HD intro are made again too.')
        if kept:
            # v1.0.10: an update or a rebuild keeps the HD pictures made the same way (the fonts and key pictures were
            # made again by the step before); hd-made.json says which recipe made them, for the next update
            mkv = os.path.join(dest, 'game', 'movies', 'intro.mkv')
            if not intro and os.path.exists(mkv):
                # v1.0.11: the player said no to the HD intro this time: the original intro plays
                os.remove(mkv)
                kept['intro'] = False
                info('The HD intro is taken out (you chose the original intro).')
            if intro and not kept.get('intro') and kept.get('intro_wanted') is False:
                # v1.0.11: the pack was made without the HD intro by choice and the player wants it now: only the
                # intro is made (a pack whose intro failed is not tried again on every update)
                run_live(cmd + ['-Intro', '-RealEsrgan', esrgan], what='Making the HD intro', parts=HD_PARTS_INTRO_ONLY)
                kept['intro'] = os.path.exists(mkv)
            kept['intro_wanted'] = intro
            gone = remove_wrong_hd(dest)
            if gone:
                info('Took out %d HD pictures that earlier versions made wrong (for example the black shapes on the '
                     'first mission\'s road): the game shows its own texture there until it makes the right HD '
                     'picture after you play.' % gone)
            if kept.pop('check', False) and check_kept_hd(dest, esrgan, texconv):
                kept['recipe'] = hd_recipe_id()   # checked: the next update of this recipe doesn't look again
            with open(hd_made_path(dest), 'w', encoding='utf-8') as f:
                json.dump(kept, f, indent=1)
            n = sum(len(fs) for _r, _d, fs in os.walk(os.path.join(dest, 'game', 'textures-hd-bc7')))
            info('The HD textures%s from your last build are kept: made the same way (%d files), so they '
                 'are not made again.' % (' and HD intro' if kept.get('intro') else '', n))
            write_hd_later(dest, esrgan, texconv)
            return
        if os.path.exists(hd_made_path(dest)):
            os.remove(hd_made_path(dest))   # a pack cut short must never look finished
        mkv = os.path.join(dest, 'game', 'movies', 'intro.mkv')
        if not intro and os.path.exists(mkv):
            os.remove(mkv)   # v1.0.11: no HD intro chosen: an earlier one must not keep playing
        cmd += ['-Level'] + (['-Intro'] if intro else []) + ['-RealEsrgan', esrgan, '-Texconv', texconv]
        run_live(cmd, what='Making the HD textures', parts=HD_PARTS if intro else HD_PARTS_NO_INTRO)
    else:
        run(cmd, what='Making the PC key pictures and HD fonts', low_priority=True)
    if full:
        write_hd_later(dest, esrgan, texconv)
        with open(hd_made_path(dest), 'w', encoding='utf-8') as f:
            json.dump({'recipe': hd_recipe_id(), 'version': VERSION, 'made': time.strftime('%Y-%m-%d %H:%M:%S'),
                       'intro': os.path.exists(os.path.join(dest, 'game', 'movies', 'intro.mkv')),
                       'intro_wanted': intro}, f, indent=1)


def write_hd_later(dest, esrgan, texconv):
    """The HD pictures the disc can't give (hd-later-names.txt): the game saves them while it runs and starts
    hd-later.cmd when it closes, which upscales them like TeK's (tools/scripts/hd/hd-later.ps1)."""
    game = os.path.join(dest, 'game')
    shutil.copy2(os.path.join(ROOT, 'tools', 'scripts', 'hd', 'hd-later-names.txt'), os.path.join(game, 'hd-later.txt'))
    logs = os.path.join(dest, 'logs')
    os.makedirs(logs, exist_ok=True)
    script = os.path.join(ROOT, 'tools', 'scripts', 'hd', 'hd-later.ps1')
    with open(os.path.join(game, 'hd-later.cmd'), 'w', encoding='utf-8', newline='\r\n') as f:
        f.write('@echo off\n')
        f.write('rem TeKComps: made by setup. The game starts this when it closes, if it saved textures on the HD list.\n')
        f.write('chcp 65001 >nul\n')
        f.write('powershell -NoProfile -ExecutionPolicy Bypass -File "%s" -Game "%s" -RealEsrgan "%s" -Texconv "%s" >> "%s" 2>&1\n'
                % (script, game, esrgan, texconv, os.path.join(logs, 'hd-later.log')))


# files the player owns: never in files.sha256, never replaced
def is_player_file(rel):
    r = rel.replace('\\', '/').lower()
    return (r.startswith('disc/') or r == 'game/settings.toml' or r == 'game/imgui.ini'
            or r.startswith('game/tekcomps/achievements.txt') or r.startswith('game/screenshots/')
            or r.startswith('setup/') or r.startswith('logs/') or r.startswith('game/pcsx2-data/')
            or r.startswith('game/benchmark') or r.startswith('game/tekcomps/pc-words')
            or r.startswith('game/tekcomps/text-swaps') or r.startswith('game/shadercache/')
            or r.startswith('game/mc0/') or r.startswith('game/mc1/'))


def write_file_list(dest):
    lines = []
    for r, _d, fs in os.walk(dest):
        for f in fs:
            p = os.path.join(r, f)
            rel = os.path.relpath(p, dest)
            if is_player_file(rel) or '__pycache__' in rel:
                continue
            lines.append('%s %s' % (sha256_file(p), rel.replace('\\', '/')))
    with open(setup_dir(dest, 'files.sha256'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(sorted(lines, key=lambda l: l.split(' ', 1)[1])) + '\n')
    return len(lines)


# v1.0.10 (TeK, Dec 14: "for users who are updating to new ver make it easy for them"): a new version unzipped into its
# own folder brings the earlier version's files over (TeKComps Punisher.exe finds that folder next to it and asks).
# COPY = real copies, so the earlier version keeps its own: saves and settings (the game writes them in place) and the
# HD pictures (make-hd.ps1 and hd-later.ps1 copy over files with Copy-Item -Force, which would write through a link).
# LINK = a hard link on the same drive (no time, no space; a copy on another drive), only for files nothing ever writes
# in place: the disc's files (setup writes them as .part, then renames), the compiler, the compiled parts (also .part,
# then renamed). Nothing already in the new folder is replaced; the earlier folder isn't changed.
IMPORT_COPY = ['disc/mc0', 'disc/mc1', 'game/settings.toml', 'game/imgui.ini', 'game/tekcomps/achievements.txt',
               'game/pcsx2-data', 'game/shadercache', 'gpu-preset.txt', 'save-backups',
               'game/textures-hd-bc7', 'game/textures-hud', 'game/textures-hd',
               'game/hd-later-extra.txt',   # v1.0.12: the HD pictures left out so far (tried again after a play session)
               'game/movies/intro.mkv', 'game/Screenshots', 'setup/hd-tools', 'setup/toolchain/zig-cache']
IMPORT_COPY_PREFIXES = ['game/tekcomps/pc-words', 'game/tekcomps/text-swaps', 'game/benchmark']
IMPORT_LINK = ['disc', 'setup/toolchain', 'setup/cache']
# v1.0.10 (review A3): the marker files last: an import cut short never leaves a marker beside a half-copied HD pack
IMPORT_MARKERS = ['setup/install.json', 'setup/hd-made.json']


def import_install(src, dest):
    src = os.path.abspath(src)
    elf = os.path.join(src, 'disc', GAMEDEF['elf'])
    if not (os.path.exists(os.path.join(src, 'setup', 'install.json')) and os.path.exists(elf)):
        raise SetupError('import', 'The earlier version\'s folder has no finished build: %s' % src,
                         ['Choose your disc image instead.'])
    if os.path.normcase(src) == os.path.normcase(os.path.abspath(dest)):
        return
    jobs = []   # (source file, destination file, copy?)

    def add(rel, copy):
        s_path = os.path.join(src, *rel.split('/'))
        if os.path.isfile(s_path):
            jobs.append((s_path, os.path.join(dest, *rel.split('/')), copy))
        elif os.path.isdir(s_path):
            for r, _d, fs in os.walk(s_path):
                for f in fs:
                    p = os.path.join(r, f)
                    rp = os.path.relpath(p, src).replace('\\', '/')
                    jobs.append((p, os.path.join(dest, rp), copy))
    for rel in IMPORT_COPY:
        add(rel, True)
    game_src = os.path.join(src, 'game')
    if os.path.isdir(game_src):
        for r, _d, fs in os.walk(game_src):
            for f in fs:
                rp = os.path.relpath(os.path.join(r, f), src).replace('\\', '/')
                if any(rp.lower().startswith(x) for x in IMPORT_COPY_PREFIXES):
                    add(rp, True)
    for rel in IMPORT_LINK:
        add(rel, False)
    for rel in IMPORT_MARKERS:
        add(rel, True)
    # v1.0.10 (review C1): a copy cut short left NAME.part in a memory card folder: the game would list it
    for m_dir in (os.path.join(dest, 'disc', 'mc0'), os.path.join(dest, 'disc', 'mc1')):
        for r, _d, fs in os.walk(m_dir):
            for f in fs:
                if f.endswith('.part'):
                    try:
                        os.remove(os.path.join(r, f))
                    except OSError:
                        pass
    seen = set()
    total = sum(os.path.getsize(j[0]) for j in jobs)
    done = linked = copied = skipped = 0
    t0 = time.time()
    last = 0
    for i, (s_path, d_path, copy) in enumerate(jobs):
        key = os.path.normcase(d_path)
        if key in seen:
            continue
        seen.add(key)
        size = os.path.getsize(s_path)
        if os.path.exists(d_path):
            skipped += 1
        else:
            os.makedirs(os.path.dirname(d_path), exist_ok=True)
            made = False
            if not copy:
                try:
                    os.link(s_path, d_path)
                    linked += 1
                    made = True
                except OSError:
                    pass
            if not made:
                shutil.copy2(s_path, d_path + '.part')
                os.replace(d_path + '.part', d_path)
                copied += 1
        done += size
        if time.time() - last > 0.5 or i == len(jobs) - 1:
            last = time.time()
            emit('progress', done=done, total=max(total, 1),
                 text='Bringing over your earlier version\'s files: %d of %d MB' % (done >> 20, total >> 20))
    info('From your earlier version (%s): %d files (%d MB) brought over: %d linked (same drive, no extra space), %d '
         'copied, %d already here, in %s. Your saves and settings are copies: the earlier version keeps its own.'
         % (src, len(seen), total >> 20, linked, copied, skipped, nice_time(time.time() - t0)))


def prepare(a):
    """Build the game from the player's copy into the data folder (RecompLauncher's `prepare` step, and the first start
    of TeKComps Punisher.exe). Never asks anything: what it may do comes from its arguments."""
    dest = os.path.abspath(a.data or default_data())
    os.makedirs(dest, exist_ok=True)
    open_log(dest)
    if getattr(a, 'import_from', ''):
        emit('step', n=1, of=1, key='import', title='Bringing over your saves, settings, game files and HD textures')
        import_install(a.import_from, dest)
    opts = {'game': os.path.abspath(a.game) if a.game else '', 'hud': bool(a.hud),
            'hd_intro': bool(a.hud) and not getattr(a, 'no_hd_intro', False),
            'achievements': not a.no_achievements}
    if not a.rebuild and already_built(dest, opts):
        emit('step', n=1, of=1, key='done', title='Already built')
        emit('progress', done=1, total=1, text='Already built')
        emit('done', exe=os.path.join(dest, 'game', GAMEDEF['exe_name']), minutes=0, text='Already built.')
        return
    st = State(dest)
    # Dec 9 (RecompLauncher keeps_copy): with no --game, build again from the game's files an earlier setup copied
    # into disc\ (a new TeKComps version builds again; the player's disc image may be gone by then). They count only
    # when that copy finished and the game program in it is the right one.
    kept = False
    if not opts['game']:
        elf = os.path.join(dest, 'disc', GAMEDEF['elf'])
        finished = st.done('disc') or os.path.exists(setup_dir(dest, 'install.json'))
        kept = (not a.fresh and finished and os.path.exists(elf) and
                sha256_file(elf).upper() == GAMEDEF['elf_sha256'].upper())
        if not kept:
            raise SetupError('game-missing', 'No disc image was given (--game), and no game files from an earlier '
                             'setup are here.', ['Choose your disc image (.iso or .chd).'])
        opts['game'] = st.d.get('options', {}).get('game', '')
        info('Building from the game files kept from your disc (%s).' % os.path.join(dest, 'disc'))
    # v1.0.10 (review A1): built.json is removed only when the new game program replaces the old one (compile_and_link):
    # an update that fails before that (no internet, no space, a compile error, the window closed) leaves the earlier
    # build playable
    free = free_bytes(dest)
    if free < GAMEDEF['disk_needed_bytes']:
        raise SetupError('disk-space', 'Not enough free space: the build needs about %.1f GB on this drive and %.1f GB '
                         'is free.' % (GAMEDEF['disk_needed_bytes'] / 1e9, free / 1e9),
                         ['Free up some space (or move the game to another drive) and start again.'])
    if a.fresh:
        st.d = {'steps': {}}
    elif a.rebuild and (st.done('finish') or a.game):
        # v1.0.10: "build again" after a finished build really builds again (it only redid the last step before);
        # the compiled parts come from the cache, so it takes a few minutes. With a disc image (Shift) also after a
        # build that stopped partway (else a finished HD step would be skipped). Without one (an update that stopped
        # partway) it carries on from the step that stopped.
        st.d['steps'] = {}
    if st.d.get('options', {}).get('game') != opts['game'] or st.d.get('build') != build_id():
        st.d['steps'] = {}   # another disc image or another TeKComps version: build again from the start
    if kept:
        st.d['steps'].update({'check': 'done', 'disc': 'done'})   # checked and copied by the earlier setup
    if st.d.get('options', {}).get('hd_intro', opts['hud']) != opts['hd_intro']:
        st.d['steps'].pop('hud', None)   # v1.0.11: the HD intro choice changed: the HD step runs again (it keeps the pack)
    st.d['options'] = opts
    st.d['version'] = VERSION
    st.d['build'] = build_id()
    st.save()
    jobs = a.jobs or max(1, (os.cpu_count() or 2) // 2)
    exe = os.path.join(dest, 'game', GAMEDEF['exe_name'])
    steps = [('check', 'Checking your game'), ('disc', 'Copying the game\'s files'),
             ('compiler', 'Getting the compiler'), ('translate', 'Translating the game\'s code'),
             ('build', 'Compiling the game (the longest step)'), ('folder', 'Setting up the game folder')]
    if opts['achievements']:
        steps.append(('achievements', 'Making the achievement pictures and sound from your disc'))
    steps.append(('keys', 'Making the PC key pictures and HD fonts from your disc'))
    if opts['hud']:
        # v1.0.11: 8.5 min (RX 9070 XT) to 46 min (RTX 3070) with v1.0.10's recipe; this recipe has ~30% more pictures
        steps.append(('hud', 'Making the HD textures%s from your disc (10 to 20 minutes on a fast graphics card, up to '
                      'an hour on others; every HD picture is checked)' % (' and HD intro' if opts['hd_intro'] else '')))
    steps.append(('finish', 'Finishing'))
    t_all = time.time()
    gen = setup_dir(dest, 'work', 'gen')
    for i, (key, title) in enumerate(steps, 1):
        emit('step', n=i, of=len(steps), key=key, title=title)
        if st.done(key) and (key not in ('check', 'finish') or (kept and key == 'check')):
            info('Already done.')
            continue
        st.mark(key, 'running')
        t = time.time()
        if key == 'check':
            r = check_game(opts['game'])
            info('%s, %s, checked%s.' % (r['title'], r['serial'],
                                         ': matches the verified Redump dump (%s)' % r['verified_name']
                                         if r['verified'] else ''))
        elif key == 'disc':
            extract_disc(opts['game'], os.path.join(dest, 'disc'))
            if sha256_file(os.path.join(dest, 'disc', GAMEDEF['elf'])).upper() != GAMEDEF['elf_sha256'].upper():
                raise SetupError('bad-disc', 'The copied game program is damaged.', ['Start the setup again.'])
        elif key == 'compiler':
            get_zig(dest, a.allow_download)
        elif key == 'translate':
            gen = translate(dest)
        elif key == 'build':
            if not os.path.exists(os.path.join(gen, 'src', 'runner')):
                gen = translate(dest)
            compile_and_link(dest, gen, jobs, exe, a.allow_download, use_cache=not a.fresh)
        elif key == 'folder':
            make_game_folder(dest)
        elif key == 'achievements':
            make_achievements(dest)
        elif key == 'keys':
            make_hd(dest, False)
        elif key == 'hud':
            make_hd(dest, True, a.allow_download, remake=a.fresh or (a.rebuild and bool(a.game)), intro=opts['hd_intro'])
        elif key == 'finish':
            finish(dest, opts, a.keep_compiler)
        st.mark(key, 'done')
        if LOG:
            LOG.write('step %s done in %.1f s\n' % (key, time.time() - t))
    emit('done', exe=exe, minutes=round((time.time() - t_all) / 60, 1), text='The Punisher is ready.')


# v1.0.10: the compiler (~0.4 GB, ~0.7 GB more of its own cache) and the compiled parts (~0.6 GB) are kept so an update builds
# again in a few minutes; with less than this free after the build, they are removed (made again by the next build)
KEEP_FOR_UPDATES_MIN_FREE = 10 * 1000 ** 3


def folder_bytes(path):
    n = 0
    for r, _d, fs in os.walk(path):
        for f in fs:
            try:
                n += os.path.getsize(os.path.join(r, f))
            except OSError:
                pass
    return n


def finish(dest, opts, keep_compiler=False):
    shutil.rmtree(setup_dir(dest, 'work'), ignore_errors=True)   # generated code and objects: made again by a rebuild
    kept = [setup_dir(dest, 'toolchain'), setup_dir(dest, 'cache')]
    size = sum(folder_bytes(p) for p in kept)
    free = free_bytes(dest)
    if keep_compiler or free >= KEEP_FOR_UPDATES_MIN_FREE:
        info('Kept for the next update: the compiler and the compiled parts (%.1f GB; the next version builds in a '
             'few minutes instead of starting over). %.0f GB free on this drive.' % (size / 1e9, free / 1e9))
    else:
        for p in kept:
            shutil.rmtree(p, ignore_errors=True)
        info('Only %.1f GB free on this drive: the compiler and the compiled parts were removed (%.1f GB; the next '
             'update downloads and compiles them again).' % (free / 1e9, size / 1e9))
    shutil.rmtree(setup_dir(dest, 'downloads'), ignore_errors=True)
    n = write_file_list(dest)
    with open(setup_dir(dest, 'install.json'), 'w', encoding='utf-8') as f:
        json.dump({'version': VERSION, 'build': build_id(), 'built': time.strftime('%Y-%m-%d %H:%M:%S'),
                   'game': opts['game'], 'exe': 'game/' + GAMEDEF['exe_name'], 'files': n, 'options': opts}, f, indent=1)
    # written last: the game counts as built only once everything above is done
    with open(marker_path(dest), 'w', encoding='utf-8') as f:
        json.dump({'build': build_id(), 'version': VERSION,
                   'options': {k: opts[k] for k in BUILT_OPTIONS}}, f, indent=1)


# ---- repair, verify, report ---------------------------------------------------------------------------------------
def verify(a):
    dest = os.path.abspath(a.data or default_data())
    lst = setup_dir(dest, 'files.sha256')
    if not os.path.exists(lst):
        raise SetupError('not-installed', 'The game has not been built in this folder yet.', ['Start the setup first.'])
    bad = []
    lines = open(lst, encoding='utf-8').read().splitlines()
    for i, line in enumerate(lines):
        h, rel = line.split(' ', 1)
        p = os.path.join(dest, rel)
        if not os.path.exists(p):
            bad.append(('missing', rel))
        elif sha256_file(p) != h:
            bad.append(('changed', rel))
        emit('progress', done=i + 1, total=len(lines), text='Checking files: %d of %d' % (i + 1, len(lines)))
    emit('result', checked=len(lines), problems=[{'what': w, 'file': f} for w, f in bad])
    if bad and a.fix:
        open_log(dest)
        for _w, f in bad:
            if f.startswith('game/') and os.path.exists(os.path.join(ROOT, 'engine', f[5:])):
                shutil.copy2(os.path.join(ROOT, 'engine', f[5:]), os.path.join(dest, f))
                info('fixed: ' + f)
            else:
                emit('warn', text='Can\'t fix %s here: build the game again (hold Shift when starting).' % f)
    return 0 if not bad else 1


def report(a):
    dest = os.path.abspath(a.data or default_data())
    parts = ['TeKComps Punisher %s problem report (%s)' % (VERSION, time.strftime('%Y-%m-%d %H:%M'))]
    try:
        pc = check_pc(dest)
        parts.append('Windows build %s, %s, %d threads, %s' % (pc['windows_build'], cpu_name(), pc['cpu_threads'],
                                                             ', '.join(gpu_names())))
        parts.append('Direct3D 11: %s, Vulkan: %s' % (pc['d3d11_feature_level'], pc['vulkan'] or 'none'))
    except Exception as e:  # noqa: BLE001
        parts.append('PC check failed: %s' % e)
    st = setup_dir(dest, 'install-state.json')
    if os.path.exists(st):
        parts.append('Install state: ' + open(st, encoding='utf-8').read())
    logs = os.path.join(dest, 'logs')
    if os.path.isdir(logs) and os.listdir(logs):
        n = sorted(os.listdir(logs))[-1]
        lines = open(os.path.join(logs, n), encoding='utf-8', errors='replace').read().splitlines()
        parts.append('--- last lines of %s ---' % n)
        parts += lines[-60:]
    text = '\n'.join(parts)
    user = os.environ.get('USERNAME', '')
    home = os.path.expanduser('~')
    pcname = os.environ.get('COMPUTERNAME', '')
    for s, r in ((home, r'C:\Users\<user>'), (home.replace('\\', '/'), 'C:/Users/<user>'), (user, '<user>'),
                 (pcname, '<pc>')):
        if s and len(s) > 1:
            text = re.sub(re.escape(s), lambda _m, r=r: r, text, flags=re.I)
    emit('result', report=text)
    if not JSON:
        print(text)
    return 0


def main(argv):
    global JSON
    ap = argparse.ArgumentParser(prog='setup.py', description='TeKComps setup for %s' % GAMEDEF['title'])
    ap.add_argument('--json', action='store_true', help='progress as JSON lines (for TeKComps Punisher.exe)')
    sp = ap.add_subparsers(dest='cmd', required=True)
    p = sp.add_parser('check-pc')
    p.add_argument('--data')
    p = sp.add_parser('check-game')
    p.add_argument('path')
    p = sp.add_parser('prepare')
    p.add_argument('--game', default='')
    p.add_argument('--data', default='')
    p.add_argument('--allow-download', action='store_true', help='the player agreed to download the compiler')
    p.add_argument('--hud', action='store_true', help='also make the HD level textures and HD intro from the disc (Real-ESRGAN, Vulkan; 10 to 20 min on a fast graphics card, up to an hour on others)')
    p.add_argument('--no-hd-intro', action='store_true', help='with --hud: no HD intro movie (the original intro plays)')
    p.add_argument('--no-achievements', action='store_true')
    p.add_argument('--keep-compiler', action='store_true')
    p.add_argument('--rebuild', action='store_true', help='build again even if it is already built')
    p.add_argument('--fresh', action='store_true', help='forget the steps of an earlier, unfinished run')
    p.add_argument('--jobs', type=int, default=0)
    p.add_argument('--import-from', default='', help='an earlier version\'s data folder: bring its saves, settings, '
                   'game files and HD textures over first (that folder is not changed)')
    p = sp.add_parser('verify')
    p.add_argument('--data', default='')
    p.add_argument('--fix', action='store_true')
    p = sp.add_parser('report')
    p.add_argument('--data', default='')
    p = sp.add_parser('data-check')
    p.add_argument('data')
    a = ap.parse_args(argv)
    JSON = a.json
    try:
        if a.cmd == 'check-pc':
            emit('result', **check_pc(a.data or default_data()))
        elif a.cmd == 'check-game':
            emit('result', **check_game(a.path))
        elif a.cmd == 'data-check':
            emit('result', data=os.path.abspath(a.data), warnings=dest_warnings(a.data),
                 free_gb=round(free_bytes(a.data) / 1e9, 1), need_gb=round(GAMEDEF['disk_needed_bytes'] * 1.2 / 1e9, 1))
        elif a.cmd == 'prepare':
            prepare(a)
        elif a.cmd == 'verify':
            return verify(a)
        elif a.cmd == 'report':
            return report(a)
        return 0
    except SetupError as e:
        emit('error', code=e.code, message=e.message, tips=e.tips)
        return 2
    except Exception as e:  # noqa: BLE001
        if LOG:
            LOG.write(traceback.format_exc())
        emit('error', code='unexpected', message='Something went wrong: %s' % e,
             tips=['Start the setup again: it continues where it stopped.',
                   'If it happens again, send TeK the log from the data folder\'s logs\\.'])
        return 3


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
