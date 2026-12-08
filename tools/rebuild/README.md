# Rebuild from the disc image (installer plan, step 0)

`rebuild-from-iso.ps1` makes the playable game from only the player's own disc image (The Punisher, USA,
SLUS-20864) plus this source, on Windows. See the top of the script for the steps; everything is logged with
times to `<Work>\rebuild-log.txt`.

```powershell
powershell -ExecutionPolicy Bypass -File tools\rebuild\rebuild-from-iso.ps1 -Iso "<Punisher USA .iso>" -Work D:\some\new\folder
```

Files here:
- `punisher\config.toml`, `punisher\functions_map_tek.csv`: the recompiler config and function list the current
  game code was made with (the Dec 4 "djv7" config). No game data: addresses and names only.
- `sync_runner.py`: puts the generated code into the runner (fixreg, overrides, hooks.txt), a Windows port of the
  VM's sync.py.
- `extract_iso.py`: copies the files out of the ISO (plain ISO 9660, no tools needed).
- `engine-files.sha256`: the prebuilt engine files the game folder needs (PCSX2 GS bridge, FSR, FFmpeg), checked.

## Proof (Dec 7, 2026, TeK's PC: Ryzen 7 5800X3D, 16 threads, RX 9070 XT)

Run `step0-run4` (a work folder outside the repo):
- From a clean clone of commit eaa4156 and TeK's ISO; offline; **476 s in all** (the game exe build about 340 s).
- Generated code compared with the code the current exe was built from: 9,449 files identical; 18 differ only by
  the known recompiler fixes (VCALLMSR reads `vu0_cmsar0`; the MMI pmulth/psubuh/padduh/prot3w fixes), which the
  current exe already gets at run time. `register_functions.cpp` and the missing-functions file are identical.
- Play test (the game folder's own benchmark: menus -> Crackhouse alley, own empty memory card, default settings,
  muted, a picture every 3 s), the rebuilt exe and a copy of the current Dec 7 exe, same folder, same disc copy:

| | rebuilt | current (Dec 7) |
|---|---|---|
| game pictures per second | 60 | 59.9 |
| longest frame gap | 20 ms | 35 ms |
| game thread busy | 53.6 % | 56.8 % |
| graphics worker busy | 87.6 % | 87.4 % |
| stalls (whole run, loading counts) | 6 | 7 |
| result | SMOOTH | SMOOTH |

  Both took the same path (52 pictures each: logo, intro, memory card, new profile, difficulty, apartment, war zone,
  briefing, Crackhouse alley). No errors in either log. One run each, so the small differences are within normal
  run-to-run spread, not a measured speed difference.

Not tested: a PC without Python/CMake/Ninja already installed (the installer brings its own tools), a 4-thread PC.
