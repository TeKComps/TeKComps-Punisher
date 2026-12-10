TeKComps: The Punisher (engine 2) - licenses and credits
=========================================================

This program is a PC recompilation of The Punisher (PS2, 2005). It contains NO game files, game code or BIOS: the
game code is made on the player's own PC from the player's own disc, and the game reads its pictures, sounds and
movies from that disc. The Punisher is (c) its owners (Marvel, Volition/THQ); this project is not made or endorsed
by them.

The program as a whole is under the GNU General Public License version 3 (GPL-3.0), because it is built on
GPL-3.0 code (PS2Recomp, PCSX2). The full license text is in `licenses/GPL-3.0.txt`. Anyone who receives a copy of
the program can ask for its source code (the TeKComps changes and the parts listed below), under the same license.

Built on
--------

| Part | What it does here | License |
|---|---|---|
| PS2Recomp (ran-j and contributors) | the recompiler and the runtime around the game code | GPL-3.0 |
| PCSX2 2.8.2 (`fd9d310c`), as the "rrv pcsx2 gs bridge" DLL | draws the game's graphics (PCSX2's GS renderer) | GPL-3.0+ |
| PCSX2's shaders, compiled (`pcsx2-gs-bridge\shader-seed\`: DirectX and Vulkan shader caches made by the same DLL) | no shader compiling on the first start | GPL-3.0+ (PCSX2 code) |
| kzvu (Killzone Recomp's PCSX2 microVU library) | runs the PS2's VU1 vector unit | GPL-3.0+ (PCSX2 code) |
| raylib (Ramon Santamaria) and GLFW | window, input, sound output | zlib |
| Dear ImGui (Omar Cornut) | the F1 settings menu and the settings program | MIT |
| rlImGui (Jeffery Myers) | ImGui on raylib | zlib |
| toml11 (Toru Niina) | reads settings.toml | MIT |
| {fmt} (Victor Zverovich) | text formatting | MIT |
| ELFIO (Serge Lamikhov-Center) | reads the game's program file | MIT |
| rabbitizer (Decompollaborate) | MIPS disassembly in the recompiler | MIT |
| paraLLEl-GS / Granite (Hans-Kristian Arntzen) | optional Vulkan renderer (old path) | LGPL-3.0 / MIT |
| PromptFont (Yukari "Shinmera" Hafner), bundled with PCSX2 | button symbols in PCSX2's resources | SIL Open Font License 1.1 (`pcsx2-gs-bridge\resources\fonts\promptfont-license`) |
| Roboto and Roboto Mono (Google), bundled with PCSX2 (`pcsx2-gs-bridge\resources\fonts\Roboto-Regular.ttf`, `RobotoMono-Medium.ttf`) | text in PCSX2's resources | Apache-2.0 (`Roboto-Regular-copyright` next to them) |
| Font Awesome Free, solid icons (Fonticons, Inc.), bundled with PCSX2 (`pcsx2-gs-bridge\resources\fonts\fa-solid-900.ttf`) | icons in PCSX2's resources | SIL Open Font License 1.1 (the font file); Font Awesome Free's icon designs: CC BY 4.0 |
| AMD FidelityFX SDK 2.4 (FSR 4 upscaling, frame generation; `fsr\` DLLs and headers) | optional FSR 4 upscaling through the Vulkan output | AMD's SDK license (binary redistribution allowed with its conditions; `third_party/fsr-sdk-2.4.0/LICENSE-FSR-SDK.md`) |
| AMD Anti-Lag 2 SDK | lower input lag, only with frame generation | MIT (`third_party/fsr-sdk-2.4.0/LICENSE-AntiLag2-SDK.txt`) |
| FFmpeg (the FFmpeg developers), `ffmpeg\ffmpeg.exe` + `ffprobe.exe`, build N-129547-gf9808ae2ce (LGPL build, no GPL parts) | decodes the HD movies in `movies\`; a separate program run through a pipe, not linked into the game | LGPL-3.0 (`ffmpeg\LICENSE-FFmpeg-LGPL.txt`); source: https://ffmpeg.org, commit f9808ae2ce |
| Real-ESRGAN (Xintao Wang et al.) | not shipped: setup downloads it (pinned, SHA-256 checked) only with the HD option, to make the HD level textures and the HD intro from the player's disc | BSD-3-Clause |
| texconv (Microsoft DirectXTex) | not shipped: setup downloads it (pinned, SHA-256 checked) only with the HD option, to turn the HD level textures into BC7 | MIT |
| PCSX2's bundled DLLs: SDL3, FreeType, libpng, libjpeg, libwebp, lz4, zstd, zlib, PlutoSVG/PlutoVG, rapidyaml (`ryml.dll`), shaderc | used by the bridge DLL | zlib, FreeType (FTL), libpng, IJG, BSD, BSD, BSD, zlib, MIT, MIT, Apache-2.0 |
| libchdr (Romain Tisserand and contributors), `tools\installer\libchdr.dll`, commit 72db1971 | the setup reads a .chd disc image | BSD-3-Clause (zlib, LZMA, zstd parts: zlib / public domain / BSD) |
| Python 3.15.2 embeddable package (Python Software Foundation), `tools\python\` | runs the first-start setup | PSF License (`tools\python\LICENSE.txt`) |
| Python's bundled parts in `tools\python\`: OpenSSL 3 (`libcrypto-3.dll`, `libssl-3.dll`), libffi (`libffi-8.dll`), SQLite (`sqlite3.dll`), libtommath (`libtommath.dll`), zstd, bzip2, xz/liblzma, Expat (built into its .pyd files), the Microsoft Visual C++ runtime (`vcruntime140.dll`, `vcruntime140_1.dll`) | come with the Python embeddable package | Apache-2.0, MIT, public domain, Unlicense (public domain), BSD-3-Clause, bzip2 license, public domain (0BSD), MIT, Microsoft Visual C++ redistributable terms |
| Zig 0.17.1 (Zig Software Foundation), downloaded by the setup from pypi.org only with the player's OK, removed after the build | compiles the game's code on the player's PC (not shipped) | MIT |
| Barlow (The Barlow Project Authors), `tools\hd-fonts\Barlow-SemiBold.ttf` | the typeface the HD fonts and button labels are drawn in on the player's PC | SIL Open Font License 1.1 (`tools\hd-fonts\OFL-Barlow.txt`) |

Source of the prebuilt GPL parts: the PCSX2 GS bridge DLL comes from the Shinobi PS2 recomp project
(https://github.com/TheRealAfsan/Shinobi-PS2-Recomp, folder `third_party/pcsx2-gs-bridge`, GPL-3.0+), built on
PCSX2 (https://github.com/PCSX2/pcsx2) at commit fd9d310c. FFmpeg's source is at https://ffmpeg.org (build named
above).

TeKComps changes: TeK and Claude (Anthropic's AI), 2026, under GPL-3.0 like the rest.

TeKComps branding: the TeKComps name, the TEK logo and mark, the splash screen and the intro sounds
(`tekcomps\brand\`, `assets\`) are TeKComps' own, all rights reserved. They are not under the GPL (the GPL covers
the code). A fork must use its own name and branding.

The Segoe UI and Segoe Fluent Icons fonts are read from Windows at run time; they are not part of this program.
