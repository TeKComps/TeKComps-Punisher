#pragma once
// TeKComps: the version shown in the About page, the title screen corner and the credits card. One place to change it.
// "v0.9 (test)" until the installer build; Dec 8 (TeK): "final"; Dec 14 (TeK): "beta" until we are done, with the release's number (package 1.0.0; v1.0.1 Dec 8: keyboard default fix; v1.0.2 Dec 9: RecompLauncher support; v1.0.3 Dec 9: player reports; v1.0.5 Dec 9: TeK's HD look for everyone, Esc, intro, YES first; v1.0.6 Dec 10: crash catcher, start-up PC check, Safe mode, shader seed + AMD-only features gated by graphics card; v1.0.7 Dec 10: the crash after ~15 min (callback stacks), game errors counted as crashes, NVIDIA starts with HD textures off; v1.0.8 Dec 10: every HD picture checked (NVIDIA wrong-texture fix), time limits, F12 screenshot fix, NVIDIA 616/617 driver warning; v1.0.9 Dec 11: Slaughter mode stripes in widescreen fixed; v1.0.10 Dec 14: HD road fix, batches; v1.0.11 Dec 15: Crackhouse freeze, movie sound after the 3rd movie, controller remap, blurred sides; v1.0.12 Dec 21: shots from the hip, V-Sync on the Direct path, lines in the movies and at the crosshair, slow spells after a stall, save folder repair).
namespace tek_version
{
    constexpr const char *kName = "TeKComps Edition of The Punisher";
    constexpr const char *kVersion = "v1.0.12 (beta)";
}
