#pragma once
#include <string>
// TeKComps: HD movies (Dec 7, 2026). The game's own Bink player keeps running every movie (its timing, sound, skip and
// end stay exactly as on the PS2); when a replacement file exists in <game folder>\movies\ (same path and name as on
// the disc, any extension FFmpeg reads: .mkv .mp4 .webm .avi), its pictures are decoded by ffmpeg\ffmpeg.exe (LGPL, a
// separate program) and drawn over the game's movie picture on the same clock. No replacement = nothing changes.
// Switch: [graphics] hd_movies = false / TEK_HD_MOVIES=0 turns it off. TEK_HD_MOVIES_LOG=1 logs each frame's timing.
namespace tek_movies
{
    void onMovieStart(const char *guestName); // game thread: the game started this movie (0x320390)
    void noteFrame();                         // game thread: the game's movie player ran one step (0x31FCF0)
    bool active();                            // an HD picture is on screen now
    // TeK, Dec 9 ("my intro does not always play, some people never see it"): a left click (R1) skipped the game's
    // movies, and players click the window when it opens. True while a game movie is playing (its player stepped in
    // the last 0.25 s); secondsIn = time since it started. The pad then lets only Start and the face buttons skip it,
    // and nothing in its first second (ps2_pad.cpp).
    bool gameMoviePlaying(double &secondsIn, bool &noSkip); // noSkip: the intro (v1.0.6: skippable after 3 s, Pad.cpp)
    void draw(float x, float y, float w, float h); // main thread: over the game's picture (x, y, w, h)
}

// tek_movies_proc.cpp: a child process with its standard output read through a pipe (no console window)
namespace tek_movies_proc
{
    struct Proc;
    Proc *start(const char *commandLine);
    // reads exactly n bytes (false = the process ended or was stopped first)
    bool readExact(Proc *p, void *buf, unsigned long long n);
    std::string readAllText(Proc *p);
    void stop(Proc *p); // ends the process (if still running) and frees p
}

// TeKComps v1.0.5 (Dec 9 night): when the game closes, start hd-later.cmd (next to the exe, written by setup) if
// PCSX2 saved textures on the HD list this run: it upscales them for the next start. Hidden, low priority, detached.
namespace tek_hd_later
{
    void afterExit();
}
