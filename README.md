<p align="center"><img src="assets/brand/tek-logo-1024.png" width="200" alt="TeKComps logo"></p>

# TeKComps Punisher

**An unofficial PC recompilation of The Punisher (PlayStation 2, 2005), USA release (SLUS-20864).**
The game's own code is turned into a native Windows program on your PC, from your own disc. It isn't an
emulator wrapper.

> Unofficial, non-commercial fan project. Not affiliated with or endorsed by Marvel, Disney, THQ, Volition or Sony.
> **This repository and its releases contain no game files, game code, game text, art, sound or BIOS.** You need
> your own copy of the game.

## How to play

1. You need: Windows 10 or 11 (64-bit) and a disc image (`.iso` or `.chd`) **made from your own** PlayStation 2
   disc of The Punisher, USA release (SLUS-20864).
2. Download `TeKComps-Punisher-v1.0.0-windows-x64.zip` from [Releases](../../releases) and unzip it anywhere you can
   write to (not Program Files).
3. Start `TeKComps Punisher.exe` and pick your disc image. It's checked first; the Redump USA v1.01 dump is shown as
   verified, and other regions and the demo are refused with a one-line reason.
4. It asks before downloading the Zig compiler (about 100 MB, MIT license, from pypi.org; removed after the build),
   then builds the game from your copy, once (10 to 20 minutes on a 16-thread CPU). After that it starts straight
   into the game.

Or use **[RecompLauncher](https://recomplauncher.com)**: drop in your disc image and press Play.

Everything stays in the game's folder (`recompdata\`), or in RecompLauncher's data folder. Nothing is written to
AppData, Documents or the registry, and no admin rights are needed. To uninstall, delete the folder (copy
`recompdata\disc\mc0` first to keep your saves).

## What's new compared to the PS2 game

- **Mouse and keyboard:** 1:1 mouse aim (sensitivity, invert, acceleration), every key remappable, PC key names and
  icons in the game's text while you play with the keyboard
- **Controllers:** PlayStation or Xbox button icons, picked from your controller or set by hand
- **Widescreen:** 16:9 and 21:9 with a wider view (field of view 80 to 130%), plus HUD position, size and opacity;
  menus and movies stay 4:3
- **Smooth play:** steady 60 fps, an optional 30 fps lock, a low-latency mode, internal resolution 2x to 8x
- **AMD FSR 4 upscaling and frame generation** (both optional, off by default, through the Vulkan output):
  FSR 4 is best on Radeon RX 7000 / 9000; other GPUs get FSR 3.1. Frame generation (120 shown from 60, about 3 ms
  more lag) needs Windows 11 and a Vulkan 1.3 GPU; where it can't run, the menu greys it out and says why.
  AMD Anti-Lag 2 is used only on AMD GPUs that have it.
- **18 achievements** with a pop-up, kept on your PC
- **F1 settings menu** in the game (the game pauses), or a settings window before the game
  (`TeKComps Punisher.exe --settings`; its Play button starts the game)
- **Quality of life:** skip the intro movie, mute/pause in the background, F12 screenshots, FPS counter, picture
  filters
- **Benchmark:** a 3-minute self-playing test with a result file (`BENCHMARK.bat` in the built game folder,
  `recompdata\game\`)

## Command line

| Option | What it does |
|---|---|
| `--game <path>` | use this disc image (skips the file picker) |
| `--prepare` | build without a window (prints `progress` lines), then exit |
| `--allow-download` | allow the compiler download (needed with `--prepare` the first time) |
| `--rebuild` | build again (or hold **Shift** while starting) |
| `--data <folder>` | keep the built game, saves and settings there |
| `--settings` | open the settings window first (Play starts the game) |

Logs are in `recompdata\logs\`; settings are in `recompdata\game\settings.toml`.

## Known issues

- HD textures, an HD HUD/fonts and HD movies are not included in v1.0.0 (their menu rows stay off).
- FSR 4 and frame generation were tested only on an AMD Radeon RX 9070 XT; other GPUs are untested.
- Tested on one PC (Windows 11, 16 threads). Please report what happens on yours.

## Reporting a bug

Open an issue with your `recompdata\logs\` files and your `settings.toml`. **Never attach game files, disc
images or the built game.**

## Building from source

The source for each release is in this repo and as `-source.zip` on the release. The game's code is never in it:
it's made on the player's PC from their disc by the setup in the release zip. To build the release zip yourself
(Windows, 64-bit):

1. Install Git, Python 3, CMake, Ninja, and Zig 0.17.1 (`pip install ziglang==0.17.1`, or set `TEK_ZIG` to a
   `zig.exe`).
2. The engine (no debug info, no build-machine paths):
   `powershell -ExecutionPolicy Bypass -File tools\win-build\build-windows.ps1 -Release`. It builds the game
   program too, so it needs the game's code in `PS2Recomp\ps2xRuntime\src\runner`, made from your own disc (see
   `tools\rebuild\README.md`); that code is never committed.
3. The recompiler: `powershell -ExecutionPolicy Bypass -File tools\installer\build-recomp.ps1 -Out <build folder>`
4. The SDK the player's PC builds against: `python -I tools\installer\make_sdk.py . PS2Recomp\out\win-release <sdk folder>`
5. The launcher: `powershell -ExecutionPolicy Bypass -File tools\launcher\build-launcher.ps1`
6. The zips: `python -I tools\installer\make_package.py --src . --out <new folder> --version 1.0.0 --sdk <sdk folder>
   --recomp-exe <build folder>\ps2xRecomp\ps2_recomp.exe --launcher "tools\launcher\out\TeKComps Punisher.exe"
   --engine-files <folder> --python-zip <python-3.15.2-embed-amd64.zip>`. `--engine-files` is a folder with the
   prebuilt parts listed in `tools\rebuild\engine-files.sha256` (PCSX2 GS bridge, FSR DLLs, FFmpeg): the `engine\`
   folder of an unzipped release has them, and each one is checked by SHA-256.
7. Check it: `python -I tools\installer\release_check.py <new folder>`

To build the game itself straight from your disc image without the release zip, see `tools\rebuild\README.md`.
These steps are how v1.0.0 was made; building from a fresh clone on another PC hasn't been tested yet.

## Credits and license

Built on [PS2Recomp](https://github.com/ran-j/PS2Recomp), [PCSX2](https://github.com/PCSX2/pcsx2)'s GS renderer
(through the Shinobi PS2 recomp project's GS bridge), kzvu (PCSX2's microVU), raylib, Dear ImGui, libchdr, AMD
FidelityFX and more: see [NOTICES.md](NOTICES.md).

The code is under the **GNU GPL v3** ([LICENSE](LICENSE)). The TeKComps name, logos, splash and intro sounds
are TeKComps' own branding and aren't covered by the GPL. The Punisher is a trademark of Marvel; the game is ©
its respective owners. It's named here only to say which game this works with.

Made by TeK, with Claude.
