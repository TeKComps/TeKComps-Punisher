# TeKComps Punisher

An unofficial PC recompilation of The Punisher (PlayStation 2, 2005), USA release (SLUS-20864).
Unofficial fan project, not affiliated with or endorsed by Marvel, Disney, THQ, Volition or Sony.
**Contains no game files, code or BIOS.** You need your own copy of the game.

## How to play (Windows 10 or 11, 64-bit)

1. Unzip this folder anywhere you can write to (not Program Files).
2. Start `TeKComps Punisher.exe`.
3. The first time, it asks for your disc image of The Punisher (USA): a `.iso` or `.chd` made from your own
   PlayStation 2 disc. It checks the copy (the USA v1.01 Redump dump is recognized as verified). Other regions and
   the demo are refused with a one-line reason.
4. It asks before downloading the Zig compiler (about 100 MB from pypi.org, MIT license), then builds the game from
   your copy on your PC, once. On a 16-thread CPU this took 10 to 20 minutes; fewer cores take longer. The compiler
   is removed afterward.
5. It asks whether to make the **HD look** too (recommended): HD textures for the levels and the HD intro movie,
   made from your disc on your graphics card. This downloads Real-ESRGAN (45 MB) and texconv (1 MB) from github.com
   and adds about 6 minutes on a fast graphics card (longer on slower ones), once. The PC key pictures and HD fonts are made either way.
6. After that, `TeKComps Punisher.exe` starts the game straight away. Hold **Shift** while starting it to rebuild
   (or to add the HD look later).

## In the game

- **F1**: settings (picture, sound, keys, HD on or off). **F12**: screenshot. **Esc**: back (it no longer quits).
- Keyboard and mouse or any controller; the on-screen button pictures follow what you used last.
- HD textures and HD fonts are on by default; F1 > Graphics turns them off for the original look. The intro always
  plays to the end (it can't be skipped).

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
