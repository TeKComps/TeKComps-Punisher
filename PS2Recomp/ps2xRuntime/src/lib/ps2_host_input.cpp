// The PC's keyboard and controllers for the pads: raylib's window, or a GLFW window read the way raylib reads it
// (see ps2_host_input.h).

#include "runtime/tek_pad_map.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "ps2_host_input.h"
#include "raylib.h"
#include "runtime/tek_live_settings.h"

#if defined(PS2X_HAS_GLFW)
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#endif

#include <array>
#include <cstdlib>
#include <cstdio>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cmath>
#include <mutex>
#include <string>
#include <utility>
#include <vector>
#include "runtime/tek_latency.h"

namespace tekcomps_fps
{
    bool keyBoundToGame(int key); // ps2_pad.cpp
}

namespace host_input
{
    namespace
    {
        constexpr int kGamepads = 4;
        constexpr int kButtons = 32; // raylib's GamepadButton values fit
        constexpr int kAxes = 6;

        struct Gamepad
        {
            bool ready = false;
            std::string name;
            std::string mapName; // TeKComps: the SDL mapping's name (glfwGetGamepadName), e.g. "PS5 Controller"
            std::array<bool, kButtons> buttons{};
            std::array<float, kAxes> axes{};
        };

        std::atomic<GLFWwindow *> g_window{nullptr};
        std::array<std::atomic<bool>, 512> g_keys{}; // GLFW_KEY_LAST is 348
        // TeKComps: the mouse (FPS controls): buttons, wheel notches and motion since the pad last read it
        std::array<std::atomic<bool>, 3> g_mouseButtons{};
        std::atomic<int> g_wheelUp{0}, g_wheelDown{0};
        std::atomic<double> g_mouseDx{0.0}, g_mouseDy{0.0};
        std::mutex g_padMutex;
        std::array<Gamepad, kGamepads> g_pads; // under g_padMutex

#if defined(PS2X_HAS_GLFW)
        GLFWkeyfun g_previousKeyCallback = nullptr;
        GLFWmousebuttonfun g_previousMouseButtonCallback = nullptr;
        GLFWscrollfun g_previousScrollCallback = nullptr;
        bool g_mouseCaptured = false;
        double g_lastCursorX = 0.0, g_lastCursorY = 0.0;
        bool g_haveCursor = false;

        void onKey(GLFWwindow *window, int key, int scancode, int action, int mods)
        {
            if (key >= 0 && key < static_cast<int>(g_keys.size()))
                g_keys[static_cast<size_t>(key)].store(action != GLFW_RELEASE, std::memory_order_relaxed);
            if (g_previousKeyCallback)
                g_previousKeyCallback(window, key, scancode, action, mods);
        }

        void onMouseButton(GLFWwindow *window, int button, int action, int mods)
        {
            if (button >= 0 && button < 3)
                g_mouseButtons[static_cast<size_t>(button)].store(action != GLFW_RELEASE, std::memory_order_relaxed);
            if (g_previousMouseButtonCallback)
                g_previousMouseButtonCallback(window, button, action, mods);
        }

        void onScroll(GLFWwindow *window, double xoffset, double yoffset)
        {
            if (yoffset > 0.0)
                g_wheelUp.fetch_add(1, std::memory_order_relaxed);
            else if (yoffset < 0.0)
                g_wheelDown.fetch_add(1, std::memory_order_relaxed);
            if (g_previousScrollCallback)
                g_previousScrollCallback(window, xoffset, yoffset);
        }

        void addMouseDelta(double dx, double dy)
        {
            double cur = g_mouseDx.load(std::memory_order_relaxed);
            while (!g_mouseDx.compare_exchange_weak(cur, cur + dx, std::memory_order_relaxed)) {}
            cur = g_mouseDy.load(std::memory_order_relaxed);
            while (!g_mouseDy.compare_exchange_weak(cur, cur + dy, std::memory_order_relaxed)) {}
        }

        // GLFW's gamepad buttons → raylib's GamepadButton (as raylib's own PollInputEvents)
        int raylibButton(int glfwButton)
        {
            switch (glfwButton)
            {
            case GLFW_GAMEPAD_BUTTON_Y: return GAMEPAD_BUTTON_RIGHT_FACE_UP;
            case GLFW_GAMEPAD_BUTTON_B: return GAMEPAD_BUTTON_RIGHT_FACE_RIGHT;
            case GLFW_GAMEPAD_BUTTON_A: return GAMEPAD_BUTTON_RIGHT_FACE_DOWN;
            case GLFW_GAMEPAD_BUTTON_X: return GAMEPAD_BUTTON_RIGHT_FACE_LEFT;
            case GLFW_GAMEPAD_BUTTON_LEFT_BUMPER: return GAMEPAD_BUTTON_LEFT_TRIGGER_1;
            case GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER: return GAMEPAD_BUTTON_RIGHT_TRIGGER_1;
            case GLFW_GAMEPAD_BUTTON_BACK: return GAMEPAD_BUTTON_MIDDLE_LEFT;
            case GLFW_GAMEPAD_BUTTON_GUIDE: return GAMEPAD_BUTTON_MIDDLE;
            case GLFW_GAMEPAD_BUTTON_START: return GAMEPAD_BUTTON_MIDDLE_RIGHT;
            case GLFW_GAMEPAD_BUTTON_DPAD_UP: return GAMEPAD_BUTTON_LEFT_FACE_UP;
            case GLFW_GAMEPAD_BUTTON_DPAD_RIGHT: return GAMEPAD_BUTTON_LEFT_FACE_RIGHT;
            case GLFW_GAMEPAD_BUTTON_DPAD_DOWN: return GAMEPAD_BUTTON_LEFT_FACE_DOWN;
            case GLFW_GAMEPAD_BUTTON_DPAD_LEFT: return GAMEPAD_BUTTON_LEFT_FACE_LEFT;
            case GLFW_GAMEPAD_BUTTON_LEFT_THUMB: return GAMEPAD_BUTTON_LEFT_THUMB;
            case GLFW_GAMEPAD_BUTTON_RIGHT_THUMB: return GAMEPAD_BUTTON_RIGHT_THUMB;
            default: return -1;
            }
        }
#endif

        bool ours() { return g_window.load(std::memory_order_acquire) != nullptr; }

        // TeKComps: the F1 menu (setMenuOpen)
        std::atomic<bool> g_menuOpen{false};
        std::atomic<int64_t> g_menuClosedAtMs{INT64_MIN / 2};
        int64_t steadyMs()
        {
            return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }
        // the game reads nothing while the menu is open and for 0.3 s after
        bool gameInputBlocked()
        {
            return g_menuOpen.load(std::memory_order_relaxed) ||
                   steadyMs() - g_menuClosedAtMs.load(std::memory_order_relaxed) < 300;
        }

        // TeKComps (Dec 7): PlayStation button icons for a PlayStation controller (tek_live playStationIcons): the
        // controller used last decides, by its name. Called before noteDevice.
        void notePadName(const char *name)
        {
            const bool ps = tek_live::isPlayStationName(name);
            if (tek_live::values().lastPadPlayStation.exchange(ps, std::memory_order_relaxed) != ps ||
                tek_live::values().lastDevice.load(std::memory_order_relaxed) != tek_live::Controller)
                std::fprintf(stderr, "[input] controller: \"%s\" (%s icons)\n", name ? name : "", ps ? "PlayStation" : "Xbox");
        }

        // TeKComps (Dec 5 night): which input the player used last (tek_live lastDevice: the game's words and button
        // icons follow it) and whether a controller is plugged in. A new key / mouse button press, the wheel or the
        // mouse moving = keyboard / mouse; a new controller button press, a stick pushed past half way or a trigger
        // pulled = controller. Only while the window has the focus.
        // Test switches: TEK_INPUT_DEVICE=keyboard|controller fixes it; TEK_INPUT_DEVICE_AT="20:controller,40:keyboard"
        // switches at those seconds after the window's first frame (a scheduled controller counts as plugged in);
        // TEK_INPUT_PAD_NAME names that controller.
        // Dec 14 (v1.0.10): the line says what made the switch (player logs showed the prompts going to keyboard
        // icons during controller play, with nothing saying why)
        void noteDevice(int device, const std::string &why = std::string())
        {
            if (tek_live::values().lastDevice.exchange(device, std::memory_order_relaxed) != device)
                std::fprintf(stderr, "[input] last used: %s%s%s%s\n", device == tek_live::Controller ? "controller" : "keyboard / mouse",
                             why.empty() ? "" : " (", why.c_str(), why.empty() ? "" : ")");
        }

        // Dec 14 (v1.0.10): keys that are TeKComps' own hotkeys or system keys, not game input: F1 (menu), F11, F12
        // (screenshot) and the other function keys, Print Screen, Pause, the lock keys and the Windows keys. A
        // controller player presses F1 on the keyboard, and the prompts went to keyboard icons (report 196630).
        // Key codes: GLFW's (raylib uses the same numbers).
        bool hotkeyNotGameInput(int key)
        {
            const bool hotkey = (key >= 280 && key <= 284) || (key >= 290 && key <= 314) || key == 343 || key == 347 || key == 348;
            return hotkey && !tekcomps_fps::keyBoundToGame(key); // F2-F12 can be bound to a game action (F1 > Controls)
        }

        // Dec 14 (v1.0.10): the last time a controller was in use, held buttons and sticks too (not only new
        // presses). For 2 s after it, the mouse moving alone does not switch to keyboard icons (a mouse on the same
        // desk as a rumbling controller); a key or a mouse click still does.
        std::atomic<int64_t> g_padActiveMs{-100000};
        bool padRecentlyActive() { return steadyMs() - g_padActiveMs.load(std::memory_order_relaxed) < 2000; }

        struct DeviceTest
        {
            bool active = false;
            int fixed = -1;                            // TEK_INPUT_DEVICE
            std::vector<std::pair<double, int>> steps; // TEK_INPUT_DEVICE_AT
        };

        int parseDevice(const std::string &s)
        {
            if (s.rfind("controller", 0) == 0 || s.rfind("pad", 0) == 0)
                return tek_live::Controller;
            if (s.rfind("keyboard", 0) == 0 || s.rfind("mouse", 0) == 0)
                return tek_live::Keyboard;
            return -1;
        }

        const DeviceTest &deviceTest()
        {
            static const DeviceTest t = []
            {
                DeviceTest d;
                if (const char *v = std::getenv("TEK_INPUT_DEVICE"); v && *v && std::string(v) != "auto")
                    d.fixed = parseDevice(v);
                if (const char *v = std::getenv("TEK_INPUT_DEVICE_AT"); v && *v)
                {
                    std::string all(v);
                    size_t pos = 0;
                    while (pos < all.size())
                    {
                        size_t comma = all.find(',', pos);
                        if (comma == std::string::npos)
                            comma = all.size();
                        const std::string item = all.substr(pos, comma - pos);
                        const size_t colon = item.find(':');
                        if (colon != std::string::npos)
                        {
                            const int dev = parseDevice(item.substr(colon + 1));
                            if (dev >= 0)
                                d.steps.push_back({std::atof(item.substr(0, colon).c_str()), dev});
                        }
                        pos = comma + 1;
                    }
                }
                d.active = d.fixed >= 0 || !d.steps.empty();
                return d;
            }();
            return t;
        }

        // true = a test switch decides (real input is not looked at)
        bool deviceFromTest()
        {
            const DeviceTest &t = deviceTest();
            if (!t.active)
                return false;
            static const auto start = std::chrono::steady_clock::now();
            const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            int device = t.fixed >= 0 ? t.fixed : tek_live::Keyboard;
            bool controllerSeen = device == tek_live::Controller;
            for (const auto &[at, dev] : t.steps)
            {
                if (dev == tek_live::Controller)
                    controllerSeen = true;
                if (s >= at)
                    device = dev;
            }
            tek_live::values().controllerConnected.store(controllerSeen, std::memory_order_relaxed);
            // (Dec 7) TEK_INPUT_PAD_NAME="Sony DualSense": the scripted controller has that name (tests the PlayStation
            // icon detection without a real pad)
            static const char *padName = std::getenv("TEK_INPUT_PAD_NAME");
            if (padName && *padName && device == tek_live::Controller)
                notePadName(padName);
            noteDevice(device);
            return true;
        }

        bool testRun()
        {
            static const bool test = [] { const char *v = std::getenv("VENDETTA_NO_HOST_INPUT"); return v && v[0] != '0'; }();
            return test;
        }

        // raylib's window (the default): called by poll() each window frame. motionCounts: the mouse moving may
        // count as keyboard / mouse use (Dec 14: not while the mouse is let go or right after it is captured or let go:
        // the cursor jumps to / from the window's middle, and every focus regain flipped the icons, report 197937)
        void detectDeviceRaylib(bool focused, bool motionCounts)
        {
            if (deviceFromTest() || testRun())
                return;
            bool connected = false;
            bool padUsed = false;
            std::string usedName;
            std::string padWhy;
            static std::array<std::array<float, 6>, kGamepads> lastAxes{};
            for (int g = 0; g < kGamepads; ++g)
            {
                if (!IsGamepadAvailable(g))
                    continue;
                connected = true;
                if (!focused)
                    continue;
                const bool usedBefore = padUsed;
                bool held = false;
                for (int b = GAMEPAD_BUTTON_LEFT_FACE_UP; b <= GAMEPAD_BUTTON_RIGHT_THUMB; ++b)
                {
                    if (!padUsed && IsGamepadButtonPressed(g, b))
                    {
                        padUsed = true;
                        padWhy = "button " + std::to_string(b);
                    }
                    held = held || IsGamepadButtonDown(g, b);
                }
                for (int a = 0; a < 6; ++a)
                {
                    const float v = GetGamepadAxisMovement(g, a);
                    const float was = lastAxes[static_cast<size_t>(g)][static_cast<size_t>(a)];
                    lastAxes[static_cast<size_t>(g)][static_cast<size_t>(a)] = v;
                    // sticks: pushed past half way (drift stays below); triggers rest at -1: pulled past 0.3
                    const bool trigger = a == GAMEPAD_AXIS_LEFT_TRIGGER || a == GAMEPAD_AXIS_RIGHT_TRIGGER;
                    const bool now = trigger ? v > 0.3f : std::fabs(v) > 0.5f;
                    const bool before = trigger ? was > 0.3f : std::fabs(was) > 0.5f;
                    held = held || now;
                    if (now && !before && !padUsed)
                    {
                        padUsed = true;
                        padWhy = (trigger ? "trigger " : "stick axis ") + std::to_string(a);
                    }
                }
                if (held || padUsed)
                    g_padActiveMs.store(steadyMs(), std::memory_order_relaxed);
                if (padUsed && !usedBefore)
                    usedName = GetGamepadName(g) ? GetGamepadName(g) : "";
            }
            tek_live::values().controllerConnected.store(connected, std::memory_order_relaxed);
            if (!focused)
                return;
            if (padUsed)
            {
                notePadName(usedName.c_str());
                noteDevice(tek_live::Controller, padWhy);
                return;
            }
            std::string why;
            if (GetMouseWheelMove() != 0.0f)
                why = "mouse wheel";
            for (int b = 0; b < 3 && why.empty(); ++b)
                if (IsMouseButtonPressed(b))
                    why = "mouse button " + std::to_string(b);
            if (why.empty() && motionCounts && !padRecentlyActive())
            {
                const Vector2 d = GetMouseDelta();
                const float moved = std::fabs(d.x) + std::fabs(d.y);
                if (moved >= 4.0f)
                    why = "mouse moved " + std::to_string(static_cast<int>(moved)) + " px";
            }
            for (int k = KEY_SPACE; k <= KEY_KB_MENU && why.empty(); ++k)
                if (IsKeyPressed(k) && !hotkeyNotGameInput(k))
                    why = "key " + std::to_string(k);
            if (!why.empty())
                noteDevice(tek_live::Keyboard, why);
        }
    }

    void setMenuOpen(bool open)
    {
        if (g_menuOpen.exchange(open, std::memory_order_relaxed) == open)
            return;
        if (!open)
            g_menuClosedAtMs.store(steadyMs(), std::memory_order_relaxed);
        for (auto &b : g_mouseButtons)
            b.store(false, std::memory_order_relaxed);
        g_mouseDx.store(0.0, std::memory_order_relaxed);
        g_mouseDy.store(0.0, std::memory_order_relaxed);
        g_wheelUp.store(0, std::memory_order_relaxed);
        g_wheelDown.store(0, std::memory_order_relaxed);
    }

    void useWindow(GLFWwindow *window)
    {
#if defined(PS2X_HAS_GLFW)
        if (window)
        {
            g_previousKeyCallback = glfwSetKeyCallback(window, onKey);
            g_previousMouseButtonCallback = glfwSetMouseButtonCallback(window, onMouseButton);
            g_previousScrollCallback = glfwSetScrollCallback(window, onScroll);
        }
        g_window.store(window, std::memory_order_release);
        poll();
#else
        (void)window;
#endif
    }

    GLFWwindow *window() { return g_window.load(std::memory_order_acquire); }

    void poll()
    {
        // TeKComps input lag test (tek_latency.h): a sudden mouse move at set times, focused or not
        if (double testDx = 0.0; tek_latency::due(testDx))
            addMouseDelta(testDx, 0.0);
#if defined(PS2X_HAS_GLFW)
        if (!ours())
        {
            // raylib's own window (the default: the PCSX2 GS bridge and the CPU renderer draw into it): its mouse.
            // TeKComps: as the GLFW window below, the game keeps the mouse (hidden, relative motion) while it has the
            // focus, and lets it go when it loses it; TEK_MOUSE=0 (settings.toml: mouse = false) leaves the cursor alone.
            // Called on the window's thread once a frame, after EndDrawing (raylib's frame polled the events).
            if (IsWindowReady())
            {
                // test runs (VENDETTA_NO_HOST_INPUT=1) don't read the PC's input, so they leave the cursor alone too
                static const bool mouseOn = []
                {
                    const char *v = std::getenv("TEK_MOUSE");
                    const char *test = std::getenv("VENDETTA_NO_HOST_INPUT");
                    return !(v && v[0] == '0') && !(test && test[0] != '0');
                }();
                static bool captured = false;
                static int skipDeltas = 0;
                const bool focused = IsWindowFocused();
                const bool menu = g_menuOpen.load(std::memory_order_relaxed);
                const bool wantCapture = focused && !menu; // the F1 menu needs the pointer
                if (mouseOn && wantCapture != captured)
                {
                    captured = wantCapture;
                    if (wantCapture)
                        DisableCursor(); // hidden, locked, raw motion where Windows has it
                    else
                    {
                        EnableCursor();
                        if (menu)
                            ShowCursor();
                    }
                    std::fprintf(stderr, "[mouse] %s\n", wantCapture ? "captured (the game window has the focus)"
                                                         : menu      ? "let go (F1 menu open)"
                                                                     : "let go (focus lost)");
                    skipDeltas = 2; // the jump to / from the window's middle is not a move
                }
                // Dec 14 (v1.0.10): after the capture change (it was before it, so the jump counted as a mouse move)
                detectDeviceRaylib(focused, (captured || !mouseOn) && skipDeltas == 0 && !menu);
                if (!focused || menu)
                {
                    for (auto &b : g_mouseButtons)
                        b.store(false, std::memory_order_relaxed);
                    (void)GetMouseDelta();
                    (void)GetMouseWheelMove();
                    return;
                }
                const Vector2 d = GetMouseDelta();
                if (skipDeltas > 0)
                    --skipDeltas;
                else if (mouseOn)
                    addMouseDelta(d.x, d.y);
                const float wheel = GetMouseWheelMove();
                if (wheel > 0.0f) g_wheelUp.fetch_add(1, std::memory_order_relaxed);
                if (wheel < 0.0f) g_wheelDown.fetch_add(1, std::memory_order_relaxed);
                const bool blocked = gameInputBlocked();
                for (int b = 0; b < 3; ++b)
                    g_mouseButtons[static_cast<size_t>(b)].store(!blocked && IsMouseButtonDown(b), std::memory_order_relaxed);
            }
            return;
        }
        {
            // TeKComps: the game window keeps the mouse (hidden, relative motion) while it has the focus;
            // TEK_MOUSE=0 leaves the cursor alone
            static const bool mouseOn = [] { const char *v = std::getenv("TEK_MOUSE"); return !(v && v[0] == '0'); }();
            GLFWwindow *w = g_window.load(std::memory_order_acquire);
            const bool focused = glfwGetWindowAttrib(w, GLFW_FOCUSED) == GLFW_TRUE;
            if (mouseOn && focused != g_mouseCaptured)
            {
                g_mouseCaptured = focused;
                glfwSetInputMode(w, GLFW_CURSOR, focused ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
                if (glfwRawMouseMotionSupported())
                    glfwSetInputMode(w, GLFW_RAW_MOUSE_MOTION, focused ? GLFW_TRUE : GLFW_FALSE);
                g_haveCursor = false;
            }
            if (g_mouseCaptured)
            {
                double x = 0.0, y = 0.0;
                glfwGetCursorPos(w, &x, &y);
                if (g_haveCursor)
                    addMouseDelta(x - g_lastCursorX, y - g_lastCursorY);
                g_lastCursorX = x;
                g_lastCursorY = y;
                g_haveCursor = true;
            }
            else
            {
                for (auto &b : g_mouseButtons)
                    b.store(false, std::memory_order_relaxed);
            }
        }
        std::array<Gamepad, kGamepads> pads;
        for (int i = 0; i < kGamepads; ++i)
        {
            Gamepad &pad = pads[static_cast<size_t>(i)];
            pad.ready = glfwJoystickPresent(i) == GLFW_TRUE;
            if (!pad.ready)
                continue;
            if (const char *name = glfwGetJoystickName(i))
                pad.name = name;
            if (const char *mapName = glfwGetGamepadName(i))
                pad.mapName = mapName;
            GLFWgamepadstate state{};
            if (glfwGetGamepadState(i, &state) == GLFW_TRUE)
            {
                for (int k = 0; k <= GLFW_GAMEPAD_BUTTON_LAST; ++k)
                {
                    const int button = raylibButton(k);
                    if (button >= 0 && button < kButtons)
                        pad.buttons[static_cast<size_t>(button)] = state.buttons[k] == GLFW_PRESS;
                }
                for (int k = 0; k < kAxes; ++k)
                    pad.axes[static_cast<size_t>(k)] = state.axes[k];
                pad.buttons[GAMEPAD_BUTTON_LEFT_TRIGGER_2] = pad.axes[GAMEPAD_AXIS_LEFT_TRIGGER] > 0.1f;
                pad.buttons[GAMEPAD_BUTTON_RIGHT_TRIGGER_2] = pad.axes[GAMEPAD_AXIS_RIGHT_TRIGGER] > 0.1f;
            }
        }
        // TeKComps: the input used last, as detectDeviceRaylib (new presses against the last frame's)
        if (!deviceFromTest() && !testRun())
        {
            GLFWwindow *w = g_window.load(std::memory_order_acquire);
            const bool focused = glfwGetWindowAttrib(w, GLFW_FOCUSED) == GLFW_TRUE;
            static std::array<bool, 512> lastKeys{};
            static std::array<bool, 3> lastMouse{};
            static std::array<Gamepad, kGamepads> lastPads{};
            bool connected = false, padUsed = false, keyboardUsed = false;
            std::string usedName, padWhy, keyWhy; // v1.0.11 (item 29): the log line says what made the switch, as the other path
            for (size_t k = 0; k < g_keys.size(); ++k)
            {
                const bool now = g_keys[k].load(std::memory_order_relaxed);
                if (now && !lastKeys[k] && !hotkeyNotGameInput(static_cast<int>(k))) // Dec 14: not F1 etc.
                {
                    if (!keyboardUsed)
                        keyWhy = "key " + std::to_string(k);
                    keyboardUsed = true;
                }
                lastKeys[k] = now;
            }
            for (size_t b = 0; b < 3; ++b)
            {
                const bool now = g_mouseButtons[b].load(std::memory_order_relaxed);
                if (now && !lastMouse[b])
                {
                    if (!keyboardUsed)
                        keyWhy = "mouse button " + std::to_string(b);
                    keyboardUsed = true;
                }
                lastMouse[b] = now;
            }
            for (int i = 0; i < kGamepads; ++i)
            {
                const Gamepad &now = pads[static_cast<size_t>(i)];
                const Gamepad &was = lastPads[static_cast<size_t>(i)];
                if (!now.ready)
                    continue;
                connected = true;
                const bool usedBefore = padUsed;
                for (int b = 0; b < kButtons; ++b)
                    if (!padUsed && now.buttons[static_cast<size_t>(b)] && !was.buttons[static_cast<size_t>(b)])
                    {
                        padUsed = true;
                        padWhy = "button " + std::to_string(b);
                    }
                for (int b = 0; b < kButtons; ++b)
                    if (now.buttons[static_cast<size_t>(b)])
                        g_padActiveMs.store(steadyMs(), std::memory_order_relaxed);
                for (int a = 0; a < 4; ++a)
                {
                    const bool pushed = std::fabs(now.axes[static_cast<size_t>(a)]) > 0.5f;
                    if (pushed) // v1.0.11: a stick held over is the controller in use too (the other path does the same)
                        g_padActiveMs.store(steadyMs(), std::memory_order_relaxed);
                    if (!padUsed && pushed && std::fabs(was.axes[static_cast<size_t>(a)]) <= 0.5f)
                    {
                        padUsed = true;
                        padWhy = "stick axis " + std::to_string(a);
                    }
                }
                if (padUsed && !usedBefore)
                    usedName = now.mapName.empty() || now.mapName == now.name ? now.name : now.name + " / " + now.mapName;
            }
            lastPads = pads;
            tek_live::values().controllerConnected.store(connected, std::memory_order_relaxed);
            if (focused && padUsed)
            {
                notePadName(usedName.c_str());
                noteDevice(tek_live::Controller, padWhy);
            }
            else if (focused && keyboardUsed)
                noteDevice(tek_live::Keyboard, keyWhy);
        }
        std::lock_guard<std::mutex> lock(g_padMutex);
        g_pads = std::move(pads);
#endif
    }

    bool windowReady() { return ours() || IsWindowReady(); }

    bool mouseButtonDown(int button)
    {
        if (gameInputBlocked())
            return false;
        return button >= 0 && button < 3 && g_mouseButtons[static_cast<size_t>(button)].load(std::memory_order_relaxed);
    }

    void takeMouseDelta(double &dx, double &dy)
    {
        dx = g_mouseDx.exchange(0.0, std::memory_order_relaxed);
        dy = g_mouseDy.exchange(0.0, std::memory_order_relaxed);
        if (gameInputBlocked())
            dx = dy = 0.0;
    }

    int takeWheel()
    {
        const int up = g_wheelUp.exchange(0, std::memory_order_relaxed);
        const int down = g_wheelDown.exchange(0, std::memory_order_relaxed);
        return gameInputBlocked() ? 0 : up - down;
    }

    bool keyDownAlways(int key)
    {
        if (!ours())
            return IsKeyDown(key);
        return key >= 0 && key < static_cast<int>(g_keys.size()) && g_keys[static_cast<size_t>(key)].load(std::memory_order_relaxed);
    }

    bool keyDown(int key)
    {
        if (gameInputBlocked())
            return false;
        if (!ours())
            return IsKeyDown(key);
        return key >= 0 && key < static_cast<int>(g_keys.size()) && g_keys[static_cast<size_t>(key)].load(std::memory_order_relaxed);
    }

    // v1.0.11 test switch (item 20): TEK_TEST_FAKE_PAD="20:A,25:B" = a pretend controller 0 whose buttons (tek_pad_map
    // names, or START / SELECT) are held 0.3 s at those seconds after the game first reads the controller. Tests only.
    namespace
    {
        struct FakePress
        {
            double at;
            int button;
        };
        const std::vector<FakePress> *fakePad()
        {
            static const std::vector<FakePress> *list = []() -> const std::vector<FakePress> *
            {
                const char *e = std::getenv("TEK_TEST_FAKE_PAD");
                if (!e || !*e)
                    return nullptr;
                auto *v = new std::vector<FakePress>();
                std::string all = e;
                size_t start = 0;
                while (start < all.size())
                {
                    size_t end = all.find(',', start);
                    if (end == std::string::npos)
                        end = all.size();
                    const std::string item = all.substr(start, end - start);
                    const size_t colon = item.find(':');
                    if (colon != std::string::npos)
                    {
                        const std::string name = item.substr(colon + 1);
                        int button = name == "START" ? GAMEPAD_BUTTON_MIDDLE_RIGHT : name == "SELECT" ? GAMEPAD_BUTTON_MIDDLE_LEFT : -1;
                        for (int i = 0; i < tek_pad_map::kCount && button < 0; ++i)
                            if (name == tek_pad_map::kPhys[i].id)
                                button = tek_pad_map::kPhys[i].button;
                        if (button >= 0)
                            v->push_back({std::atof(item.substr(0, colon).c_str()), button});
                    }
                    start = end + 1;
                }
                std::fprintf(stderr, "[fake-pad] test controller: %zu presses\n", v->size());
                return v;
            }();
            return list;
        }
        bool fakeDown(int button)
        {
            static const auto t0 = std::chrono::steady_clock::now();
            const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            for (const FakePress &f : *fakePad())
                if (f.button == button && now >= f.at && now < f.at + 0.3)
                    return true;
            return false;
        }
    }

    bool gamepadAvailable(int gamepad)
    {
        if (fakePad())
            return gamepad == 0;
        if (!ours())
            return IsGamepadAvailable(gamepad);
        if (gamepad < 0 || gamepad >= kGamepads)
            return false;
        std::lock_guard<std::mutex> lock(g_padMutex);
        return g_pads[static_cast<size_t>(gamepad)].ready;
    }

    const char *gamepadName(int gamepad)
    {
        if (!ours())
            return GetGamepadName(gamepad);
        if (gamepad < 0 || gamepad >= kGamepads)
            return nullptr;
        // a copy per controller on the asking thread: the snapshot may change under it
        thread_local std::array<std::string, kGamepads> copies;
        std::lock_guard<std::mutex> lock(g_padMutex);
        const Gamepad &pad = g_pads[static_cast<size_t>(gamepad)];
        if (!pad.ready)
            return nullptr;
        copies[static_cast<size_t>(gamepad)] = pad.name;
        return copies[static_cast<size_t>(gamepad)].c_str();
    }

    bool gamepadButtonDown(int gamepad, int button)
    {
        if (gameInputBlocked())
            return false;
        if (fakePad())
            return gamepad == 0 && fakeDown(button);
        if (!ours())
            return IsGamepadButtonDown(gamepad, button);
        if (gamepad < 0 || gamepad >= kGamepads || button < 0 || button >= kButtons)
            return false;
        std::lock_guard<std::mutex> lock(g_padMutex);
        const Gamepad &pad = g_pads[static_cast<size_t>(gamepad)];
        return pad.ready && pad.buttons[static_cast<size_t>(button)];
    }

    float gamepadAxis(int gamepad, int axis)
    {
        if (gameInputBlocked())
            return (axis == GAMEPAD_AXIS_LEFT_TRIGGER || axis == GAMEPAD_AXIS_RIGHT_TRIGGER) ? -1.0f : 0.0f;
        if (fakePad()) // the test controller's sticks rest
            return (axis == GAMEPAD_AXIS_LEFT_TRIGGER || axis == GAMEPAD_AXIS_RIGHT_TRIGGER) ? -1.0f : 0.0f;
        if (!ours())
            return GetGamepadAxisMovement(gamepad, axis);
        // as raylib: the triggers rest at -1, the sticks at 0
        float value = (axis == GAMEPAD_AXIS_LEFT_TRIGGER || axis == GAMEPAD_AXIS_RIGHT_TRIGGER) ? -1.0f : 0.0f;
        if (gamepad < 0 || gamepad >= kGamepads || axis < 0 || axis >= kAxes)
            return value;
        std::lock_guard<std::mutex> lock(g_padMutex);
        const Gamepad &pad = g_pads[static_cast<size_t>(gamepad)];
        if (!pad.ready)
            return value;
        const float state = pad.axes[static_cast<size_t>(axis)];
        const float movement = value < 0.0f ? state : std::fabs(state);
        return movement > value ? state : value;
    }
}
