#pragma once
// TeKComps (v1.0.6, Dec 10, 2026; NVIDIA player reports): what the game knows about the player's PC.
//  - mainGpu(): the graphics card the game draws on (DXGI adapter 0, the one PCSX2 picks), its vendor, device and
//    driver. TEK_TEST_GPU=<vendor hex>:<device hex>:<driver> pretends to be another card (tests on TeK's AMD PC,
//    e.g. 10de:2684:32.0.16.2101 = an RTX 4090 on NVIDIA 621.01).
//  - logStartupCheck(): the start-up system check, [pc] lines in the game log (every graphics card, screens + HDR,
//    CPU features, memory, free disk, folder write tests, programs hooked into the game, plain warnings).
//  - installCrashCatcher() / writeCrashDump(): a minidump + crash-<time>.txt in the logs folder when the game crashes
//    (the crash note in tek_vk_output.cpp calls it). TEK_TEST_CRASH=<seconds> crashes on purpose (tests).
#include <string>

namespace tek_pc
{
    struct Gpu
    {
        unsigned vendor = 0;          // PCI vendor: 0x1002 AMD, 0x10DE NVIDIA, 0x8086 Intel; 0 = unknown
        unsigned device = 0;          // PCI device
        std::string name;             // "AMD Radeon RX 9070 XT"
        std::string driver;           // Windows' driver version, "32.0.32029.2010"; empty = unknown
        unsigned long long vramMB = 0;
        bool fake = false;            // TEK_TEST_GPU
    };

    const Gpu &mainGpu();
    const char *vendorName(unsigned vendor);
    bool isAmd(); // the main graphics card is AMD (FSR 4, frame generation and Anti-Lag 2 are AMD-only)
    std::string driverWarning(); // non-empty: the main card's driver has known picture problems (update it)

    void logStartupCheck();          // once, after the settings are loaded
    void installCrashCatcher();      // once, at the very start
    void writeCrashDump(void *exceptionPointers); // EXCEPTION_POINTERS *, from the unhandled-exception filter

    // v1.0.7 (Dec 10): the game's code stopped on an error (an exception out of the game thread, not a Windows crash).
    // Before, the window just closed with exit code 0 and the launcher said "closed normally" (report 196630). Now:
    // crash-<time>.txt with the error, and the game exits with kGameStoppedExitCode, which the launcher counts as a
    // crash (Safe mode offer, bug report).
    constexpr unsigned kGameStoppedExitCode = 0xE0EE0001u;
    void noteGameStopped(const char *what);
    bool gameStopped();
}
