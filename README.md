<p align="center"><img src="assets/brand/tek-logo-1024.png" width="200" alt="TeKComps logo"></p>

# TeKComps Punisher

<a href="https://recomplauncher.com/game/tekcomps-punisher"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

**An unofficial PC recompilation of The Punisher (PlayStation 2, 2005), USA release (SLUS-20864).**
The game's own code is turned into a native Windows program on your PC, from your own disc. It isn't an
emulator wrapper.

> Unofficial, non-commercial fan project. Not affiliated with or endorsed by Marvel, Disney, THQ, Volition or Sony.
> **This repository and its releases contain no game files, game code, game text, art, sound or BIOS.** You need
> your own copy of the game.

**Made by TeKComps.** Official downloads are only on [this GitHub page](https://github.com/TeKComps/TeKComps-Punisher/releases)
and the [RecompLauncher store](https://recomplauncher.com/game/tekcomps-punisher). Copies posted anywhere else aren't
mine and may be changed or unsafe. The source is GPL v3: you're welcome to build on it, as long as you keep the
credits and share your source too.

> [!NOTE]
> **Please be kind.** I'm not a game developer: I make TeKComps for free, in my own time, on one main PC (AMD) and
> one extra PC with an NVIDIA card that I can't test on all the time, and nobody else is making this. If you'd like it
> done differently, the source is open and I built it with Claude: you're welcome to make your own. Every polite
> report with logs gets read and answered. **I won't answer rude messages.**

## ⚠️ USE A CLEAN DISC IMAGE MADE FROM YOUR OWN DISC ⚠️

> [!CAUTION]
> **Patched, modified, damaged, other-region or downloaded copies DO NOT WORK. That is not a bug.**
>
> **Reports caused by a bad disc image will be closed without an answer.**
>
> Make the image from your own PlayStation 2 disc of The Punisher, USA (SLUS-20864), and don't patch it.
> A clean image is **1,990,492,160 bytes**, CRC32 **778C9170**. Uncensored and widescreen are already built in:
> no patches needed. If setup says your game program "is different", your image is the problem, not TeKComps.

<a id="read-this-first"></a>

## ⚠️ READ THIS FIRST: the settings (F1), and what to do before you report a problem

> [!IMPORTANT]
> **Settings: press F1 in the game** (controller: **Back + Start**). The game pauses. Every setting says what it does;
> **"restart to apply"** means it's used from the next start. A small "F1 Settings" sign reminds you after each start.
>
> **Why your settings are what they are:** at the first start the game asks for your graphics card (AMD, NVIDIA or
> Intel; yours is already picked) and sets what works best on that kind of card, **from the next start**.
>
> | Card | What it sets | Why |
> |---|---|---|
> | AMD | Direct3D 11, Copy, 3x, HD textures **on** | tested on a Radeon RX 9070 XT |
> | NVIDIA | Direct3D 11, Copy, 3x, HD textures **OFF** | on NVIDIA the HD step made wrong pictures (cause found, v1.0.8 checks every picture; not confirmed on NVIDIA yet) |
> | Intel | Direct3D 11, Copy, 2x, HD textures on | the safest settings; not played on a real Intel card yet |
>
> **Changing them:** everything can be changed in F1 > Graphics. Higher resolution, HD textures and extras cost more
> of your graphics card (lower frame rate on weaker cards); a setting that doesn't suit your card can glitch the
> picture or crash the game. FSR 4, frame generation and Anti-Lag 2 are AMD-only.
>
> **Something wrong? Do this BEFORE you report:**
> 1. Broken picture or crashes: **F1 > Graphics > Safe mode ON**, restart. (After a crash the next start offers it: say Yes.)
> 2. Broken textures or a slow game on NVIDIA: **F1 > Graphics > HD textures OFF**, restart.
> 3. Update your graphics driver, close recording/FPS overlays, use a clean disc image from your own USA disc.
> 4. Still wrong: [report it](#reporting-a-bug) and **send as much as you can: the more logs and info, the better and
>    faster I can fix it.** Your newest game log, the setup log and `hd-later.log` (all in `recompdata\logs`),
>    screenshots, your graphics card and driver, and **which of these you tried**.
>
> **Reports that skip these steps will be ignored.** Everything in one page: `HOW TO PLAY - settings and F1.txt`
> in the download (it also opens after the first setup).

[Read this first](#read-this-first) · [How to play](#how-to-play) · [How it works](#how-it-works) · [PS2 vs TeKComps](#ps2-vs-tekcomps) ·
[The settings](#the-settings) · [Every setting](#every-setting) · [Keys](#default-keys) ·
[Known issues](#known-issues) · [Reporting a bug](#reporting-a-bug) · [How it was made](#how-it-was-made) · [Building from source](#building-from-source)

> **v1.0.8: the cause of the wrong HD textures on NVIDIA is found.** The HD textures are made on *your* PC, on your
> graphics card, during setup. On an RTX 3070 (NVIDIA driver 617.42) that step crashed the graphics card (a known
> NVIDIA driver bug) and wrote wrong pictures into the HD pack. **v1.0.8 checks every HD picture against the game's
> own** (wrong ones are made again another way or left out), stops the HD step if the graphics card hangs, fixes black
> F12 screenshots and warns about NVIDIA drivers 616/617 ([what's new and what was tested](../../releases/tag/v1.0.8)).
>
> **Honestly:** the fix hasn't been played on an NVIDIA card yet, so **NVIDIA still starts with HD textures off**. To
> try HD on NVIDIA: update your driver, let v1.0.8 build again with the HD look (or hold Shift while starting), then
> F1 > Graphics > HD textures ON, and tell us in [#3](../../issues/3) whether the textures look right.
>
> **v1.0.7 fixed a crash after about 15 minutes of play** (at a level load, on every graphics card: the game ran out
> of memory for its threads), **counts a game that stops on an error as a crash** (crash note, Safe mode offer;
> before it said "closed normally"), **starts NVIDIA cards with HD textures off** (they break textures there for
> now), and **explains every setting in the game, the setup and a new guide** (see Read this first above)
> ([what's new and what was tested](../../releases/tag/v1.0.7)).
>
> **Honestly:** the crash fix was tested in runs of up to 4 minutes, not a full 15-minute session; if it still
> crashes for you, the crash note and your log will show why. If you picked your settings before v1.0.7 and you're
> on NVIDIA, turn HD textures off yourself in F1 > Graphics (or rebuild the HD textures with v1.0.8 as above).
>
> **v1.0.6 made the game safer on every graphics card, NVIDIA and Intel too:** a Safe mode offer after a crash,
> crash reports with a minidump, a PC check at the top of every log, the ready-made shaders only on the card they
> were made on, AMD's FSR 4 / frame generation only on AMD cards, a "Your graphics card" screen at the first start
> that sets the game up for AMD, NVIDIA or Intel, a Safe mode switch in F1, a skippable intro and a new splash sound
> ([what's new and what was tested](../../releases/tag/v1.0.6)).
>
> **v1.0.5 was a huge update.** Your game now gets the same HD look as the developer's:
> PC key pictures instead of PlayStation buttons, HD fonts, HD level textures and the HD intro, all made from your
> own disc. Plus ready-made shaders (no compiling while you play), Esc no longer quits, the intro always plays, the
> save questions start on YES, and much less lag at high resolutions. Every setting and four fresh installs were
> tested before release ([what was tested](../../releases/tag/v1.0.5)). Your saves and settings stay when you update.

## How to play

1. You need: Windows 10 or 11 (64-bit) and a disc image (`.iso` or `.chd`) **made from your own** PlayStation 2
   disc of The Punisher, USA release (SLUS-20864).
2. Download `TeKComps-Punisher-v1.0.8-windows-x64.zip` from [Releases](../../releases) and unzip it anywhere you can
   write to (not Program Files).
3. Start `TeKComps Punisher.exe` and pick your disc image. It's checked first; the Redump USA v1.01 dump is shown as
   verified, and other regions and the demo are refused with a one-line reason.
4. It asks before downloading the Zig compiler (about 100 MB, MIT license, from pypi.org; removed after the build),
   then builds the game from your copy, once (10 to 20 minutes on a 16-thread CPU).
5. It asks whether to make the **HD look** too (recommended): HD textures for the levels and the HD intro, made from
   your disc on your graphics card (downloads Real-ESRGAN 45 MB + texconv 1 MB from github.com; adds about 6 minutes on
   a fast graphics card, longer on slower ones, once). The PC key pictures and HD fonts are made either way. After that it starts straight into the game.
   Hold **Shift** while starting it to build again (or to add the HD look later).

Or use **[RecompLauncher](https://recomplauncher.com)**: drop in your disc image and press Play.

Everything stays in the game's folder (`recompdata\`), or in RecompLauncher's data folder. Nothing is written to
AppData, Documents or the registry, and no admin rights are needed. To uninstall, delete the folder (copy
`recompdata\disc\mc0` first to keep your saves).

## How it works

Your disc never leaves your PC, and nothing from it is ever uploaded or shipped:

```mermaid
flowchart LR
    A["Your own disc image<br/>(.iso or .chd)"] --> B["Checked<br/>serial + SHA-256<br/>(Redump USA v1.01)"]
    B --> C["Game files copied<br/>into recompdata\"]
    C --> D["The game's code is<br/>recompiled to C++<br/>on your PC"]
    D --> E["Built into a Windows<br/>program (Zig, once)"]
    E --> F["Play"]
```

With RecompLauncher, the same build runs as its "prepare" step:

```mermaid
flowchart LR
    A["RecompLauncher:<br/>you pick your disc image"] --> B["TeKComps Punisher.exe<br/>--prepare --game=&lt;image&gt;"]
    B --> C["progress lines<br/>(check, copy, build)"]
    C --> D["Built game in<br/>RecompLauncher's data folder<br/>(saves in disc\mc0)"]
    D --> E["Play from RecompLauncher"]
```

Since v1.0.2 the main settings (window, picture shape, V-Sync, field of view, resolution, mouse and more) are also on
the game's page in RecompLauncher, and an update builds the game again from the files kept from your disc, without
asking for the disc image again.

## PS2 vs TeKComps

| | PlayStation 2 | TeKComps Punisher v1.0.8 |
|---|---|---|
| Picture | 640 x 448 | 2x to 8x internal resolution (3x = 1920 x 1344 by default), PCSX2's renderer on Direct3D 11 or Vulkan |
| Frame rate | as on the console | a steady 60 frames a second, or an optional evenly spaced 30 lock |
| Screen shape | 4:3 | 4:3, 16:9, 21:9 or stretch; a wider view in widescreen (Hor+, field of view 80-130%); HUD position, size, opacity |
| Input lag (button to screen) | - | measured about 70 ms (77 ms with frame generation); AMD Anti-Lag 2 on AMD GPUs that have it |
| Upscaling | - | optional AMD FSR 4 on AMD graphics cards (best on Radeon RX 7000 / 9000; older AMD cards get FSR 3.1) |
| Frame generation | - | optional on AMD graphics cards: 120 pictures a second from the game's 60 (Windows 11, Vulkan 1.3; where it can't run, the menu greys it out and says why) |
| Controls | DualShock 2 | mouse and keyboard (1:1 mouse aim, every key remappable), Xbox and PlayStation controllers, up to 4 players |
| On-screen prompts | controller buttons | your PC keys while you use the keyboard ("Press E"), your controller's icons when you use one |
| Achievements | - | 18, with a pop-up, kept on your PC |
| Settings | in-game options | the F1 menu in the game (it pauses) and a settings window before the game (`--settings`) |
| Extras | - | optional "Unlock all bonus content", skip the intro movie, mute/pause in the background, F12 screenshots, FPS counter, picture filters (CRT, color help) |

## The settings

These pictures show only TeKComps' own windows, never the game. Every row says what it does; changes save at once.

<table>
<tr>
<td><img src="docs/images/settings-display.png" alt="Settings: Display page"><br><b>Display</b>: shape, field of view, HUD, window, monitor</td>
<td><img src="docs/images/settings-graphics.png" alt="Settings: Graphics page"><br><b>Graphics</b>: renderer, resolution, latency, FSR 4, frame generation</td>
</tr>
<tr>
<td><img src="docs/images/settings-controls.png" alt="Settings: Controls page"><br><b>Controls</b>: mouse, aim, every key, keyboard player</td>
<td><img src="docs/images/settings-gameplay.png" alt="Settings: Gameplay page"><br><b>Gameplay</b>: PC words, controller icons, version, bonus content</td>
</tr>
<tr>
<td><img src="docs/images/settings-performance.png" alt="Settings: Performance page"><br><b>Performance</b>: frame rate lock, game clock (the numbers fill in during play)</td>
<td><img src="docs/images/settings-audio.png" alt="Settings: Audio page"><br><b>Audio</b>: volume, mute in background, achievement sound</td>
</tr>
<tr>
<td><img src="docs/images/settings-achievements.png" alt="Settings: Achievements page"><br><b>Achievements</b>: 18, in our own words (the badges are made from your disc on your PC, so they're blank here)</td>
<td><img src="docs/images/settings-about.png" alt="Settings: About page"><br><b>About</b>: version, credits, licenses</td>
</tr>
</table>

The achievement pop-up (badge blanked for the same reason):

<img src="docs/images/achievement-popup.png" alt="Achievement unlocked pop-up" width="342">

## Every setting

The same rows are in the F1 menu and in the settings window. "Next start" settings apply when the game starts again.
Everything is kept in `recompdata\game\settings.toml`.

| Page | Setting | What it does | Default |
|---|---|---|---|
| Display | Shape | 16:9 or 21:9 show more at the sides in gameplay and cutscenes (menus and movies stay 4:3); 4:3; stretch | Widescreen 16:9 |
| Display | Field of view | How wide the view is, 80-130% of the game's own | 100% |
| Display | HUD position | Widescreen: 0% keeps the HUD at the screen's edges, 100% puts it where it is on 4:3 | 0% |
| Display | HUD size | Health bar, ammo and score, smaller or bigger (50-150%) | 100% |
| Display | HUD opacity | The same parts, see-through (20-100%) | 100% |
| Display | Show the HUD | Off hides health, ammo and score (prompts, pause menu and subtitles stay) | On |
| Display | Screenshot key (F12) | F12 saves a picture in the Screenshots folder beside the game | On |
| Display | Picture filter | CRT lines, or color help for red, green or blue weakness (Picture path Copy) | None |
| Display | FPS counter | Frames per second in the top-left corner | Off |
| Display | Window | Borderless (a frameless window the size of the screen) or a window | Borderless |
| Display | Monitor | Which monitor the game opens on (the main one if it isn't plugged in) | 1 (main) |
| Display | VSync | Wait for the screen before each picture (no tearing) | On |
| Display | Refresh rate | Automatic: the screen's rate when it suits the game's 60 | Automatic |
| Display | TeK splash | The TeK logo while the game starts (any key skips it) | On |
| Performance | Frame rate lock | 30: a new picture every 1/30 s, evenly spaced | Off (up to 60) |
| Performance | Game clock | 120 Hz is a test: gameplay can't hold it yet | 60 Hz |
| Graphics | Graphics API | PCSX2's renderer on Direct3D 11 or Vulkan (they look and run the same here) | Direct3D 11 |
| Graphics | Picture path | Copy (through the CPU, tested longest) or Direct (PCSX2 shows the picture itself, less lag) | Copy |
| Graphics | Safe mode | The simplest graphics (Direct3D 11, Copy, 2x, no HD, no extras) for when the picture looks broken; your other settings are kept | Off |
| Graphics | Internal resolution | 2x to 8x the PS2's 640 x 448 (for 6x and 8x set Picture path to Direct) | 3x (1920 x 1344) |
| Graphics | HD textures | Sharp HD fonts and HUD (made from your disc at setup); Off = the game's own look, with the PC key pictures kept | On |
| Graphics | HD level textures | Sharper walls, signs and floors (made from your disc at setup with the HD option); Off = HD fonts and HUD only | On |
| Graphics | Low latency | At most one frame waits for the screen, so the game answers sooner | On |
| Graphics | Picture output | Vulkan: TeKComps' own output, needed for FSR 4 and frame generation | Normal |
| Graphics | FSR 4 upscaling | AMD's AI upscaler (needs Picture output Vulkan, Picture path Copy) | Off |
| Graphics | Frame generation | 120 pictures a second from the game's 60, about 3 ms more lag (turns the Vulkan output on) | Off |
| Controls | Mouse sensitivity | How far the view turns for the same mouse move | 1.25 |
| Controls | Aim sensitivity | While aiming (right click): this times the mouse sensitivity | 0.60 |
| Controls | Invert mouse Y | Moving the mouse forward looks down | Off |
| Controls | Aim | Toggle (a click turns aiming on or off, the game's own way) or Hold | Toggle |
| Controls | Mouse acceleration | Always off: the mouse is read raw | Off |
| Controls | Mouse look | Camera (the mouse turns Frank's own aim, 1:1) or Stick (acts as the right stick) | Camera |
| Controls | Controller vibration | Player 1's controller vibrates | On |
| Controls | Keyboard plays as | Which player the keyboard and mouse control | Player 1 |
| Controls | Keys | Set or add keys for every PS2 button (see below) | see below |
| Audio | Volume | The game's own volume (not Windows') | 100% |
| Audio | Mute in background | Silent while another window is in front | Off |
| Audio | Achievement sound | The game's own popup sound, a soft chime, or none | Game sound |
| Gameplay | Pause in background | The game holds still while another window is in front | Off |
| Gameplay | PC words and key icons | The game's words and icons name your PC keys while you use them ("Press E") | On |
| Gameplay | Controller button icons | Automatic (PlayStation icons for a PlayStation controller, Xbox for others), Xbox or PlayStation | Automatic |
| Gameplay | Skip the intro movie | Starts at the title screen (the movie still plays from Extras). Without it, Enter / A / Start skips the intro after its first 3 seconds | Off |
| Gameplay | Version | Original (uncensored: full color in special interrogations) or Standard (as released) | asked on the first start |
| Gameplay | Unlock all bonus content | Every Extras item open (your save isn't changed) | Off |

## Default keys

| Action (PS2 button) | Keys | | Action (PS2 button) | Keys |
|---|---|---|---|---|
| Fire (R1) | Left click | | Move | W A S D |
| Aim (R3) | Right click | | Look | arrow keys (or the mouse) |
| Use / grab / reload (Cross) | E, R | | D-pad up / down | 1 / 2, mouse wheel |
| Quick kill (Square) | F | | D-pad left / right | 3 / 4 |
| Slaughter (Triangle) | Q | | Pause (Start) | Enter, Esc |
| Circle | X | | Select | Tab |
| Grenade (L1) | G | | L3 | Left Shift, middle click |
| Crouch (L2) | C | | Dive (R2) | Space |
| **F1** | the settings menu | | **F12** | screenshot |

## Command line

| Option | What it does |
|---|---|
| `--game <path>` | use this disc image (skips the file picker) |
| `--prepare` | build without a window (prints `progress` lines), then exit |
| `--allow-download` | allow the compiler download (needed with `--prepare` the first time) |
| `--rebuild` | build again (or hold **Shift** while starting) |
| `--data <folder>` | keep the built game, saves and settings there |
| `--settings` | open the settings window first (Play starts the game) |

Logs are in `recompdata\logs\`; settings are in `recompdata\game\settings.toml`. The benchmark (a 3-minute
self-playing test with a result file) is `BENCHMARK.bat` in `recompdata\game\`.

## Known issues

- **Tested only on AMD (Radeon RX 9070 XT).** NVIDIA GPUs are not tested yet (players have reported crashes and no
  cutscene sound on RTX 3060/5070; the freeze at the first interrogation was found and fixed in v1.0.4, on every
  graphics card). v1.0.4 restarts the renderer when the graphics driver drops out and logs freezes; if you still
  have a problem, please report it (see Reporting a bug).
- **NVIDIA + HD textures:** on an RTX 5070 Laptop (v1.0.6, newest driver 621.47) HD textures broke most textures and
  dropped the frame rate to single digits; without HD the game ran well. **From v1.0.7 NVIDIA cards start with HD
  textures off.** v1.0.8: the cause was found on an RTX 3070 (the HD step on the player's PC crashed the graphics card
  on driver 617.42 and made wrong pictures); every HD picture is now checked. Not confirmed on NVIDIA yet: update
  your driver, build again with the HD look, turn HD on and tell us in #3 how it looks.
- **NVIDIA: graphical glitches** have been reported on RTX 4090s (v1.0.5, drivers 621.xx). The logs showed no error,
  and the cause is still unknown. Please send a **screenshot** of the glitch with your newest
  log; say if they go away with **F1 > Graphics > Picture path: Direct** or in **Safe mode** (F1 > Graphics > Safe
  mode; restart after either). On NVIDIA driver 621.01-621.11 (reported picture problems, fixed in NVIDIA's 621.12
  hotfix) the game asks you to update the driver.
- **New in v1.0.6:** at the first start the game shows **"Your graphics card"** (AMD, NVIDIA or Intel; the one on
  your PC is already picked) and sets the game up for it: AMD = tested on a Radeon RX 9070 XT; NVIDIA and Intel = the
  safest settings for them (Direct3D 11, Copy, 3x or 2x, nothing AMD-only; HD textures on, off on NVIDIA from v1.0.7), not played on a real NVIDIA or
  Intel card yet. **The settings take effect the next time you start the game.** Or keep your settings; change
  everything any time in F1. **The intro can be skipped** after its first 3 seconds (Enter / A / Start; a "Skip"
  hint shows). **After a crash** the next start offers **Safe mode** (Direct3D 11, 2x, no HD, no extra effects; for
  that start only; or turn it on yourself in F1 > Graphics), and the crash leaves `crash-<date-time>.dmp` and `.txt` in `recompdata\logs` for the report. Every game log
  starts with a **PC check** (graphics cards, driver, screens, CPU, memory, disk, overlays, plain warnings). The
  ready-made shaders are only used on the card and driver they were made on; **FSR 4, frame generation and Anti-Lag 2
  are AMD-only** (F1 greys them out on other cards and says why).
- **A short hitch at the start of the first mission:** while Frank walks down the street and the truck drives by (a
  cutscene, before you have control), the picture drops to about 42-55 fps for a couple of seconds: three pauses of
  about a quarter of a second while the game loads the rest of the level. Gameplay after it is a steady 60. It's in
  every version so far and isn't caused by the HD textures; a fix is planned.
- During an interrogation, the tip box and the method wheel show controller stick pictures (the tip text itself says
  the keys: W and S to interrogate, W A S D to pick a method). Key pictures are planned.
- **New in v1.0.5:** your PC gets the same HD look as the developer's: PC key pictures instead of PlayStation buttons,
  HD fonts, HD level textures (about 3,720 of them) and the HD intro, all made from your own disc during setup.
  **Esc** no longer closes the game (it's Back). **The intro always plays** to the end (before, a load hiccup could
  cut it off after a second, and a mouse click skipped it). The save questions ("create save data?" and the others)
  start on **YES**. Much less lag at **4x** (Copy): about 9 ms in gameplay on 1440p, a steady 60. For **6x and 8x**
  use Picture path **Direct** (a steady 60; Copy shows about 55 and 38 a second there). The graphics shaders come
  ready-made, so a new install doesn't compile them while you play. With HD textures off you keep the PC key pictures.
- **Fixed in v1.0.4:**
  - **The game froze during an interrogation** (the picture stopped a few seconds in, the sound went on, only Alt+F4
    helped; reported on an RTX 3060, and it happened on every graphics card). The number on the interrogation meter
    is written by the game's own C library, which got no memory in this port once the meter left 0.0, and then
    looped forever. Fixed: that code now gets the small memory the game sets aside for it, as on a PS2. Tested: Choke
    and Punch, several interrogations, no freeze. Face Smash and Gun Tension use the same meter but weren't reached.
  - **Saving on a new memory card** ("SAVE FAILED", "the memory card won't work"): every new player could never save.
    Fixed. If it happened to you: after updating, answer **YES** to "create save data", then make your profile again.
  - Lag at 4x Internal Resolution (Copy) no longer grows: steady about 24 ms at 1440p (was 13 ms rising past 50 ms).
  - When the graphics driver drops out, the game restarts its renderer (up to 3 times a run; Vulkan comes back as
    Direct3D 11) and stops vibration, instead of freezing the picture. Freezes are written to the log.
  - **Save backups:** before every start your memory cards are copied to `recompdata\save-backups` (the newest 10).
    To put one back: close the game, copy its `mc0` folder over `recompdata\disc\mc0`. In RecompLauncher: **Open
    Save Backups Folder**.
  - After a crash, a box offers to open the GitHub bug report form with your PC's details filled in (not under
    RecompLauncher, which has its own crash report). Every game log now has your CPU, RAM, graphics driver, screen,
    the lag numbers and how the game ended.
  - Before the game starts, the launcher checks that your memory card (`recompdata\disc\mc0`) can be written. If
    not (a protected folder like Program Files, a read-only or full drive, Windows' Controlled folder access), a box
    says so and how to fix it, instead of the game's SAVE FAILED with no reason.
- **Fixed in v1.0.3:**
  - The game closed right away when the game's folder (or RecompLauncher's data folder) had letters outside your
    Windows language's alphabet in its name (for example a Cyrillic or accented user name). Any folder name works now.
  - Controller vibration now stops when the game is paused (F1 menu), when the window goes to the background, when
    you turn vibration off (at once) and if the game crashes. There is a **Controller Vibration** switch on the
    game's page in RecompLauncher too.
  - Every game run writes its own log, `recompdata\logs\game-<date>-<time>.log` (the newest 10 are kept), with your
    Windows version, graphics card and the game's version at the top, and a crash note if it crashes (with Direct3D 11
    too). Before, the game's log went to `recompdata\game\logs` and was overwritten every run.
  - The memory card's folder and whether it can be written are written to the log at the first card check, and any
    save file that can't be opened is named there.
  - RecompLauncher's settings page: **Controller Vibration** and **Picture Path** added (16 settings).
- 32:9 is not planned.
- **Fixed in v1.0.1:** v1.0.0 started a new install with "Keyboard plays as: Nobody", so the keyboard and mouse did
  nothing until it was changed in F1 > Controls. v1.0.1 starts with Player 1. Updating from v1.0.0 keeps your own
  settings file: if your keyboard still does nothing, set **Keyboard plays as** to **Player 1** in F1 > Controls.
- The last ~900 of the developer's HD pictures can't come from the disc (they only exist in video memory while the
  game runs): the game saves each one the first time it shows and makes it HD after you close the game, so they show
  the game's own texture the first time and are HD from the next start.
- FSR 4 and frame generation were tested only on an AMD Radeon RX 9070 XT; other GPUs are untested.
- Tested on one PC (Windows 11, 16 threads). Please report what happens on yours.
- Not tested yet inside RecompLauncher itself (its Easy Setup and "prepare" steps). If something goes wrong
  there, please report it.
- CHD files made with MAME's chdman (v5) are not tested yet. Our test CHD and ISO work.
- Windows SmartScreen or an antivirus may warn about the program because it is not code-signed. It is built from
  the public source here; you can check the download against `SHA256SUMS.txt`.
- The windows of the first start (picking the disc, the one-time build) open on the main monitor.
- The black-and-white and blood effects during a special interrogation were not checked in a real one.
- Only the USA disc (SLUS-20864) works.

## Reporting a bug

**Check these first: most reports so far were one of them, and none is a bug.**
- **Setup stopped with a message:** read it, it says what's wrong and what to do. "Its game program is different"
  means your disc image is **patched or damaged**: make it again from your own disc, unpatched (a clean USA image is
  1,990,492,160 bytes, CRC32 778C9170). Don't patch it for uncensored or widescreen: both are built in (F1 >
  Gameplay > Version: Original; widescreen is on by default).
- **Wrong disc:** only the USA release works (SLUS-20864).
- **"Stuck on the loading screen":** the first start can take up to a minute before the intro plays. Wait for it.
- **An old version:** update to the newest release first.
- **Broken picture, crashes or a slow game:** try **Safe mode** (F1 > Graphics) and, on NVIDIA, **HD textures off**,
  then restart (see [Read this first](#read-this-first)). Say in the report what you tried.

- **After a crash** (v1.0.4 and newer, started with `TeKComps Punisher.exe`): answer **Yes** to "Report it on GitHub?".
  The bug report form opens with your version, Windows, CPU and graphics card filled in, and your logs folder opens
  with the newest log selected: drag it into the form, say what you were doing, press Submit. From v1.0.6 also drag
  in the newest `crash-*.txt` from the same folder. **Your privacy:** GitHub issues are public. From v1.0.6 the logs
  and crash notes are cleaned when the game ends: your user folder shows as `%USERPROFILE%`, your Windows user name
  as `<user>` and your PC's name as `<pc>`. The `crash-*.dmp` (where exactly it crashed) can't be cleaned and may
  hold your Windows user name in file paths: add it only if you're fine with that; the log and the `.txt` are enough
  to start.
- **Any other time:** open [a bug report](../../issues/new?template=bug_report.yml) and fill it in. Attach your newest
  `recompdata\logs\game-*.log` (the one from the run with the problem; its top already lists your PC) and
  `recompdata\game\settings.toml`. In RecompLauncher: the game's page > **Open Logs Folder**.
- **Never attach game files, disc images or the built game.**
- You need a free GitHub account to report.

## How it was made

- **Static recompilation:** [PS2Recomp](https://github.com/ran-j/PS2Recomp) reads the game's own program (MIPS
  machine code for the PS2's Emotion Engine) and writes it out as C++, which is then compiled into a normal Windows
  program. That happens on your PC, from your disc; the result is never shipped.
- **The hard chips come from PCSX2:** the first build drew 4-6 frames a second, with the vector unit (VU1) taking 91%
  of the time. Following what every good PS2 port did, the graphics (GS) are drawn by
  [PCSX2](https://github.com/PCSX2/pcsx2)'s renderer, and VU1 runs on PCSX2's microVU (via kzvu). 3-D went from 4
  to 60 frames a second.
- **The fixes that mattered**, each found by measuring first: garbled menus (one graphics packet per opening, not
  the whole queue), mangled characters and a black level (a vector-unit program started at the wrong address), sound
  in one ear and crackle (an event wait and the sound chip's clock), the gameplay speed (28.9 to 60 frames a second),
  lights shining through walls (the game reads back the depth buffer), Bink movies (nine separate fixes), a rare boot
  hang (one disc search repeated 164,000 times), and movies that ended early at some refresh rates.
- **Then a PC game:** mouse aim on the game's own aim angles, key rebinding, PC key words in the game's text,
  widescreen with Hor+ and HUD placement, the F1 menu and the settings window, achievements, the Vulkan output with
  AMD FSR 4 and frame generation, and the first-start build from your disc.

Every part it's built on, and its license, is in [NOTICES.md](NOTICES.md).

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
6. The zips: `python -I tools\installer\make_package.py --src . --out <new folder> --version 1.0.3 --sdk <sdk folder>
   --recomp-exe <build folder>\ps2xRecomp\ps2_recomp.exe --launcher "tools\launcher\out\TeKComps Punisher.exe"
   --engine-files <folder> --python-zip <python-3.15.2-embed-amd64.zip>`. `--engine-files` is a folder with the
   prebuilt parts listed in `tools\rebuild\engine-files.sha256` (PCSX2 GS bridge, FSR DLLs, FFmpeg): the `engine\`
   folder of an unzipped release has them, and each one is checked by SHA-256.
7. Check it: `python -I tools\installer\release_check.py <new folder>`

To build the game itself straight from your disc image without the release zip, see `tools\rebuild\README.md`.
These steps are how v1.0.0 to v1.0.8 were made; building from a fresh clone on another PC hasn't been tested yet.

## Credits and license

Built on [PS2Recomp](https://github.com/ran-j/PS2Recomp), [PCSX2](https://github.com/PCSX2/pcsx2)'s GS renderer
(through the Shinobi PS2 recomp project's GS bridge), kzvu (PCSX2's microVU), raylib, Dear ImGui, libchdr, AMD
FidelityFX and more: see [NOTICES.md](NOTICES.md).

The code is under the **GNU GPL v3** ([LICENSE](LICENSE)). The TeKComps name, logos, splash and intro sounds
are TeKComps' own branding and aren't covered by the GPL. The Punisher is a trademark of Marvel; the game is ©
its respective owners. It's named here only to say which game this works with.

Made by TeK, with Claude.
