#pragma once
// TeKComps v1.0.11 item 21: "Restart now" in the F1 menu, for the settings that need a new start (the graphics API,
// picture path, resolution, HD textures, FSR, frame generation, Safe mode, the version's extras).
// The trap: settings.toml is turned into TEK_* switches that never overwrite one already set, so a game started with
// its own (filled-in) environment would start with the OLD settings. So the environment the game was GIVEN is kept at
// the very top of main(), and the new start gets that.
// Started by the launcher (TEK_LAUNCHER_RESTART=1): the game ends with kExitCode and the launcher starts it again
// (one program for RecompLauncher, the launcher's own clean environment). Started any other way: the game starts
// itself again with the kept environment, then ends.
#include <cstdint>

namespace tek_restart
{
    constexpr unsigned kExitCode = 0x00544B52u; // "TKR": under 0xC0000000, so never counted as a crash
    void remember();                            // the first line of main()
    void request();                             // the menu's Restart now
    bool requested();
    void testTick(double secondsRunning);       // test switch TEK_TEST_RESTART_AFTER=<s>: Restart now then (once)
    unsigned finish();                          // the last step of main(): the exit code
}
