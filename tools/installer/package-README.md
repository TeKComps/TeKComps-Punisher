# TeKComps Punisher

An unofficial PC recompilation of The Punisher (PlayStation 2, 2005), USA release (SLUS-20864).
Unofficial fan project, not affiliated with or endorsed by Marvel, Disney, THQ, Volition or Sony.
**Contains no game files, code or BIOS.** You need your own copy of the game.

## ⚠️ READ THIS FIRST: the settings (F1), and what to do before you report a problem

The full guide is **`HOW TO PLAY - settings and F1.txt`** in this folder (it also opens after the first setup).

- **Settings: press F1 in the game** (controller: **Back + Start**). The game pauses. Every setting says what it does;
  **"restart to apply"** means it's used from the next start.
- **Why your settings are what they are:** at the first start the game asks for your graphics card (AMD, NVIDIA or
  Intel) and sets what works best on it, **from the next start**. AMD: tested (Radeon RX 9070 XT). NVIDIA and Intel:
  the safest settings. **NVIDIA: HD textures start OFF**: on NVIDIA cards (RTX 3070, driver 617.42) the HD step
  crashed the graphics card and made wrong HD pictures. Every HD picture is checked (since v1.0.8); a player on an
  RTX 5070 confirmed clean textures, but about half the HD pictures were left out there (they show the normal
  texture). **v1.0.10 makes the HD pictures in batches and makes wrong ones again** instead of leaving them out.
  That is **not tested on an NVIDIA card yet**, so HD still starts off. To try it: update the NVIDIA driver, hold
  Shift while starting to build again with the HD look, then F1 > Graphics > HD textures ON (see the guide, part 3).
- **Changing them:** anything can be changed in F1. Higher resolution, HD textures and extras cost more of your
  graphics card; a setting that doesn't suit your card can glitch the picture or crash the game.
- **Something wrong? Do this BEFORE you report:**
  1. Broken picture or crashes: **F1 > Graphics > Safe mode ON**, restart. (After a crash the next start offers it.)
  2. Broken textures or a slow game on NVIDIA: **F1 > Graphics > HD textures OFF**, restart.
  3. Update your graphics driver; use a clean disc image from your own USA disc.
  4. Still wrong: report it and **send as much as you can: the more logs and info, the better and faster it gets
     fixed.** Your newest game log, the setup log and `hd-later.log` (all in `recompdata\logs`), screenshots, your
     graphics card and driver, and what you tried.
  **Reports that skip these steps will be ignored.**

## How to play (Windows 10 or 11, 64-bit)

1. Unzip this folder anywhere you can write to (not Program Files).
2. Start `TeKComps Punisher.exe`.
3. The first time, it asks for your disc image of The Punisher (USA): a `.iso` or `.chd` made from your own
   PlayStation 2 disc. It checks the copy (the USA v1.01 Redump dump is recognized as verified). Other regions and
   the demo are refused with a one-line reason.
4. It asks before downloading the Zig compiler (about 100 MB from pypi.org, MIT license), then builds the game from
   your copy on your PC, once. On a 16-thread CPU this took 10 to 20 minutes; fewer cores take longer. The compiler
   and the compiled parts are kept (about 1.7 GB) so updates build in a few minutes; with less than 10 GB free on the
   drive they are removed instead.
5. It asks whether to make the **HD look** too (recommended): HD textures for the levels and the HD intro movie,
   made from your disc on your graphics card. This downloads Real-ESRGAN (45 MB) and texconv (1 MB) from github.com
   and adds about 10 minutes on a fast graphics card (longer on slower ones; every HD picture is checked), once. The PC key pictures and HD fonts are made either way.
6. After that, `TeKComps Punisher.exe` starts the game straight away. Hold **Shift** while starting it to build
   again from your disc image: that also makes the HD textures again (or adds the HD look later).

## Updating to a new version

- **Unzip the new version next to the old one** (for example both in your Downloads folder) and start its
  `TeKComps Punisher.exe`. It finds your earlier version and offers to bring over your saves, settings, achievements,
  screenshots, the game files from your disc and the HD textures, then builds itself from them: **no disc image
  needed**. Your old folder is not changed; delete it once the new version works for you.
- Or **unzip it over the old folder**: the first start offers to build again from the kept game files (no disc image
  needed); your saves and settings stay.
- **The HD textures aren't made again** when the new version makes them the same way. A pack that is missing
  pictures (for example when the graphics card stopped partway) is made again.
- **A failed update keeps your old version playable** (no internet, not enough space, or you closed the window):
  you can still play the version you had, and try the update again later.
- With RecompLauncher, updates work the same way on their own.
- How long: a few minutes. The first update after v1.0.9 or older takes longer (about 5 to 10 minutes): it downloads
  the compiler again and compiles everything once; from then on the compiler and the compiled parts are kept.

## In the game

- **F1** (controller: Back + Start): settings (picture, sound, keys, HD on or off, Safe mode). **F12**: screenshot.
  **Esc**: back (it no longer quits). A small "F1 Settings" sign shows a few seconds after each start.
- Keyboard and mouse or any controller; the on-screen button pictures follow what you used last. F1 > Controls:
  "Keyboard plays as" and "Mouse look" work right away (no restart).
- HD textures and HD fonts are on by default (off on NVIDIA for now); F1 > Graphics turns them on or off. The intro can
  be skipped after its first 3 seconds (Enter / A / Start).
- With Vulkan output + FSR + frame generation, the first start of a new version takes about 25 seconds (the graphics
  driver builds its shaders once). Let it finish: the next starts take under a second.

Everything is written inside this folder (`recompdata\`), or in the folder RecompLauncher gives
(`RECOMPLAUNCHER_DATA`). Nothing goes into AppData, Documents or the registry, and no admin rights are needed.
To remove it, delete the folder (copy `recompdata\disc\mc0` first if you want to keep your saves).

## RecompLauncher

`recomplauncher.json` is at the top of this folder. RecompLauncher runs the build as its "prepare" step
(`TeKComps Punisher.exe --prepare --game <your copy>`), then starts `TeKComps Punisher.exe` to play.

## Command line

- `--game <path>`: use this copy (skips the file picker)
- `--prepare`: build without any window (prints `progress <0-1> <text>` lines), then exit
- `--allow-download`: allow the compiler download (needed with `--prepare` the first time)
- `--rebuild`: build again
- `--data <folder>`: keep the built game and saves there instead of `recompdata\`

Logs: `recompdata\logs\`. Settings: the F1 menu in the game (kept in `recompdata\game\settings.toml`).

## License

The program is GPL-3.0 (`LICENSE.txt`); every part and its license is listed in `NOTICES.md` and `licenses\`.
The full source is in the matching `-source.zip`.
