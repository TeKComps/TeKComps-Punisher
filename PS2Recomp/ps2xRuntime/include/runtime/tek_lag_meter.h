#pragma once
// TeKComps lag meter (Dec 9, 2026, v1.0.3; TeK: "minimum lag, perfect 1440p"): how long each game picture takes from the
// moment the game hands it over (its vsync/flip, on the game's side) until the window has sent it to the screen (after
// the swap; with Low latency on at most one frame waits behind it, so the screen shows it within one refresh after).
// Every 10 s one line goes to the log: "[lag] picture -> screen: avg 14.2 ms, best 11.0, worst 19.8 (600 pictures, copy)".
// Not counted: the game's own input-to-picture time (the PS2 game's work) and the monitor's scan-out.
#include <cstdint>

namespace tek_lag
{
    int64_t nowNs();                            // steady clock, nanoseconds
    void shown(int64_t madeNs, const char *path); // a picture made at madeNs reached the screen now ("copy" / "direct")
}
