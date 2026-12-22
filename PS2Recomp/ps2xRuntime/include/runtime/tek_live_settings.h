#pragma once
// TeKComps: the settings the in-game menu (F1) can change while the game runs. Filled from the switches once
// settings.toml has been read (ps2_host_settings::load), then read by the code that uses them each time, so a change
// in the menu applies at once. Settings that only work at start (window mode, renderer, resolution) are not here:
// the menu saves them and says "restart to apply".
#include <atomic>
#include <cstdint>
#include <string>

namespace tek_live
{
    enum Device : int { Keyboard = 0, Controller = 1 }; // Values::lastDevice

    struct Values
    {
        // [display]
        std::atomic<bool> fpsCounter{false};      // TEK_FPS_COUNTER
        std::atomic<int> fpsLock{0};              // TEK_FPS_LOCK: 0 off, 30
        std::atomic<int> fov{100};                // TEK_FOV, percent 80-130
        std::atomic<float> wideAspect{0.0f};      // VENDETTA_WIDESCREEN as width / height; 0 = 4:3
        std::atomic<bool> stretch{false};         // shape = "stretch"
        // v1.0.11 item 21: settings the F1 menu now changes in a running game
        // v1.0.12: while PCSX2 waits for the screen itself (tek_direct::fitClock): the shortest vblank that screen can keep up
        // with, whatever the game clock is set to (0 = no waiting). Faster, and the game would run in slow motion.
        std::atomic<int> screenMinUs{0};
        std::atomic<int> clockHz{60};          // TEK_VBLANK_HZ: 60 or 120 (the menu), 30-240 (tests)
        std::atomic<int> achievementSound{0};  // 0 the game's sound, 1 the chime, 2 off (TEK_ACHIEVEMENT_SOUND)
        // asked by the menu, done by the window's thread between two pictures; -1 = nothing asked
        std::atomic<int> wantMode{-1};         // 0 window, 1 borderless
        std::atomic<int> wantMonitor{-1};      // index (0 = the main one)
        std::atomic<int> wantVsync{-1};        // 0 off, 1 on
        std::atomic<bool> blurSides{true};        // TEK_BLUR_SIDES=0: black sides beside the 4:3 screens (v1.0.11 item 18)
        std::atomic<int> hudInset{0};             // TEK_HUD_INSET: widescreen HUD, 0 = at the screen's edges, 100 = 4:3 place
        std::atomic<int> pictureFilter{0};        // TEK_PICTURE_FILTER: 0 none, 1 crt, 2-4 color help red / green / blue
        std::atomic<int> hudScale{100};           // TEK_HUD_SCALE, percent 50-150: the HUD's corner elements (health, ammo, score)
        std::atomic<int> hudOpacity{100};         // TEK_HUD_OPACITY, percent 20-100: the same elements
        std::atomic<bool> hudVisible{true};       // TEK_HUD=0: the corner elements hidden (centre ones stay: prompts, pause)
        std::atomic<bool> screenshotKey{true};    // TEK_SCREENSHOT_KEY=0: F12 does not take screenshots
        std::atomic<bool> lowLatency{true};       // [graphics] low_latency (TEK_LOW_LATENCY=0 off): at most 1 frame queued
        // [controls]
        std::atomic<float> mouseSens{1.25f};      // TEK_MOUSE_SENS
        std::atomic<float> aimSens{0.6f};         // TEK_MOUSE_AIM_SENS (times mouseSens while aiming)
        std::atomic<bool> invertY{false};         // TEK_MOUSE_INVERT
        std::atomic<bool> aimHold{false};         // TEK_AIM_HOLD: aim (R3) while the key is held, instead of a toggle
        std::atomic<int> keyboardPlayer{1};       // VENDETTA_KEYBOARD: 1-4, 0 = nobody (v1.0.10: live, was next start)
        std::atomic<bool> mouseLookStick{false};  // TEK_MOUSE_LOOK=stick (v1.0.10: live, was next start)
        std::atomic<uint32_t> bindingsGeneration{0}; // bumped when a key binding changes
        // [sound]
        std::atomic<int> volume{100};             // 0-100
        std::atomic<bool> muteInBackground{false}; // TEK_MUTE_IN_BACKGROUND
        // [gameplay]
        std::atomic<bool> pauseInBackground{false}; // TEK_PAUSE_IN_BACKGROUND
        std::atomic<bool> pcWords{true};          // [gameplay] pc_button_names (TEK_PC_WORDS=0: the game's own words)
        // TeKComps (Dec 7): [gameplay] content_version (TEK_CONTENT_VERSION=original|standard): which version of the
        // game the player chose on the first start (tek_content.h). 0 = not chosen yet (the choice screen shows and the
        // game waits), 1 = Standard (as released: the black-and-white filter in special interrogations), 2 = Original
        // (uncensored: full color, the game's own switch for the filter off).
        std::atomic<int> contentVersion{0};
        // [gameplay] unlock_all_extras (TEK_UNLOCK_EXTRAS=1): every Extras item open without its unlock rule (the game's
        // extras table as it loads; the save is not changed). Next start.
        std::atomic<bool> unlockExtras{false};

        // TeKComps (Dec 5 night): the input the player used last (host_input::poll, the window's thread): the game's
        // words and button icons follow it (ps2_text_swaps). Keyboard / mouse at start. Values: Device below.
        std::atomic<int> lastDevice{0};
        std::atomic<bool> controllerConnected{false}; // a PC controller is plugged in (shows the controller-only options)
        // TeKComps (Dec 7): which button icons a controller gets. [gameplay] controller_icons (TEK_PAD_ICONS =
        // auto | xbox | playstation): 0 auto (from the name of the controller used last), 1 Xbox, 2 PlayStation.
        std::atomic<int> padIcons{0};
        std::atomic<bool> lastPadPlayStation{false}; // the controller used last is a PlayStation one (by its name)

        // measured by the window, shown by the menu
        std::atomic<int> measuredFps{0};
        std::atomic<float> frameMsAverage{0.0f};
        std::atomic<float> frameMsWorst{0.0f};
    };

    // The values; the first call reads the switches (ps2_host_settings::load makes it, on the main thread at start).
    Values &values();

    // TeKComps (Dec 7): true = a controller's button icons are PlayStation ones (controller_icons, or auto + the name)
    inline bool playStationIcons()
    {
        const int mode = values().padIcons.load(std::memory_order_relaxed);
        return mode == 2 || (mode == 0 && values().lastPadPlayStation.load(std::memory_order_relaxed));
    }
    // a controller name that is a PlayStation pad (DualShock 3/4, DualSense, "PS4 Controller", "Wireless Controller")
    bool isPlayStationName(const char *name);

    // A [keys] binding as text, e.g. "E, R" (empty = the default layout). The game thread reads them when
    // bindingsGeneration changes.
    std::string binding(const char *action);
    void setBinding(const char *action, const std::string &text);
    // The binding in use: binding(), or the default layout's when there is none (ps2_pad.cpp), e.g. "E, R".
    std::string bindingOrDefault(const char *action);
    // The default layout's binding for an action (empty if none).
    std::string defaultBinding(const char *action);
    // How a key reads in the game's text: "E", "Space", "Shift", "Left click", "Wheel up" ... (the first key of a
    // binding when given a list); empty for NONE / nothing.
    std::string keyLabel(const std::string &binding);

    // Why the game is held still: the menu is open, or the window is in the background with pause_in_background on.
    // The window loop turns these into EeScheduler::setPaused and silence.
    std::atomic<bool> &menuOpen();
    std::atomic<bool> &backgroundPaused();
    // the first start's version choice is on screen (tek_settings_menu): the game holds still until one is picked
    std::atomic<bool> &choiceOpen();
    inline bool paused()
    {
        return menuOpen().load(std::memory_order_relaxed) || backgroundPaused().load(std::memory_order_relaxed) ||
               choiceOpen().load(std::memory_order_relaxed);
    }
}
