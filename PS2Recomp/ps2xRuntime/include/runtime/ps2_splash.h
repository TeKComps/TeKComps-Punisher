#pragma once
#include <cstddef>
#include <cstdint>

// TeKComps: the TeK splash at start. While the game boots (a few seconds of black), the window shows TeK's logo
// (tekcomps\splash.png, or TEK_SPLASH=<file>) fading in on black with "TeKComps presents" under it, then fading out.
// The game boots underneath; a game that reaches its first movie before the splash is over waits for it there
// (waitUntilDone, called by the game's override), so the splash never covers the game's own intro.
// TEK_SPLASH=0 (settings.toml [display] splash = false) turns it off; no picture file = off too. Any key skips it.
namespace ps2_splash
{
    // The window's thread, once a frame between BeginDrawing and EndDrawing, after the game's picture:
    // draws the splash over the whole window while it runs. screenWidth/Height: the window's drawing size.
    void draw(float screenWidth, float screenHeight);

    // Is the splash still running (not finished, not off)?
    bool active();

    // The game's thread: waits until the splash is over (at most maxSeconds). Returns at once when it's off.
    void waitUntilDone(double maxSeconds = 8.0);

    // The audio thread (ps2_audio.cpp): adds the intro sound (tekcomps\brand\intro-tek.wav, else intro.wav) to what
    // goes to the speakers, so the game's volume and mute apply to it. Starts 0.25 s into the splash.
    void mixSound(int16_t *stereo, size_t frames, int rate);
}
