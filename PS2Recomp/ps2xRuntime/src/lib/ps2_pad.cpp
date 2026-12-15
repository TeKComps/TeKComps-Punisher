#include <string>
#include <cmath>
#include <chrono>
#include <algorithm>
#include <atomic>
#include "runtime/ps2_pad.h"
#include "runtime/ps2_mouse_look.h"
#include "runtime/ps2_host_settings.h"
#include "ps2_host_backend.h"
#include "ps2_host_input.h"
#include "runtime/tek_live_settings.h"
#include "runtime/tek_pad_map.h"
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>
#include <cstdlib>
#include <cstring>
#include <cstdio>

// TeKComps: the FPS layout's switch and the mouse-to-stick curve. TEK_CONTROLS=classic: the runtime's own keys.
// TEK_MOUSE_SENS (default 1.25), TEK_MOUSE_INVERT=1, TEK_MOUSE_MIN_TURN (0.22), TEK_MOUSE_SMOOTH (0.35).
namespace tekcomps_fps
{
    static float envFloat(const char *name, float fallback)
    {
        const char *v = std::getenv(name);
        return (v && *v) ? static_cast<float>(std::atof(v)) : fallback;
    }

    bool enabled()
    {
        static const bool on = [] { const char *v = std::getenv("TEK_CONTROLS"); return !(v && std::string(v) == "classic"); }();
        return on;
    }

    enum class Action
    {
        Up, Down, Left, Right, Cross, Square, Triangle, Circle, L1, L2, R1, R2, L3, R3, Start, Select,
        MoveForward, MoveBack, MoveLeft, MoveRight, LookUp, LookDown, LookLeft, LookRight, Count
    };

    // --- key rebinding (Dec 5) ------------------------------------------------------------------------------------
    // Each action is a list of inputs: key names (A-Z, 0-9, F1-F12, SPACE ENTER ESCAPE TAB BACKSPACE CAPS_LOCK
    // LEFT_SHIFT RIGHT_SHIFT LEFT_CONTROL RIGHT_CONTROL LEFT_ALT RIGHT_ALT UP DOWN LEFT RIGHT INSERT DELETE HOME END
    // PAGE_UP PAGE_DOWN GRAVE MINUS EQUAL), MOUSE_LEFT MOUSE_RIGHT MOUSE_MIDDLE, WHEEL_UP WHEEL_DOWN, or NONE.
    // settings.toml [keys] (ps2_host_settings.cpp) fills TEK_BIND_<ACTION>, e.g. TEK_BIND_CROSS="E, R".
    namespace
    {
        enum InputKind : uint8_t { InKey, InMouse, InWheelUp, InWheelDown };
        struct Input { InputKind kind; int code; };
        struct ActionInfo { const char *name; const char *defaults; };
        const ActionInfo kActions[] = {
            {"UP", "1, WHEEL_UP"}, {"DOWN", "2, WHEEL_DOWN"}, {"LEFT", "3"}, {"RIGHT", "4"},
            {"CROSS", "E, R"}, {"SQUARE", "F"}, {"TRIANGLE", "Q"}, {"CIRCLE", "X"},
            {"L1", "G"}, {"L2", "C"}, {"R1", "MOUSE_LEFT"}, {"R2", "SPACE"},
            {"L3", "LEFT_SHIFT, MOUSE_MIDDLE"}, {"R3", "MOUSE_RIGHT"}, {"START", "ENTER, ESCAPE"}, {"SELECT", "TAB"},
            {"MOVE_FORWARD", "W"}, {"MOVE_BACK", "S"}, {"MOVE_LEFT", "A"}, {"MOVE_RIGHT", "D"},
            {"LOOK_UP", "UP"}, {"LOOK_DOWN", "DOWN"}, {"LOOK_LEFT", "LEFT"}, {"LOOK_RIGHT", "RIGHT"}};
        static_assert(sizeof(kActions) / sizeof(kActions[0]) == static_cast<size_t>(Action::Count), "one entry per action");
        bool g_wheelUp = false, g_wheelDown = false;

        bool parseInput(std::string name, Input &out)
        {
            for (auto &c : name)
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            if (name.size() == 1 && name[0] >= 'A' && name[0] <= 'Z') { out = {InKey, KEY_A + (name[0] - 'A')}; return true; }
            if (name.size() == 1 && name[0] >= '0' && name[0] <= '9') { out = {InKey, KEY_ZERO + (name[0] - '0')}; return true; }
            if (name.size() >= 2 && name.size() <= 3 && name[0] == 'F')
            {
                const int n = std::atoi(name.c_str() + 1);
                if (n >= 1 && n <= 12) { out = {InKey, KEY_F1 + n - 1}; return true; }
            }
            static const std::pair<const char *, Input> named[] = {
                {"SPACE", {InKey, KEY_SPACE}}, {"ENTER", {InKey, KEY_ENTER}}, {"ESCAPE", {InKey, KEY_ESCAPE}},
                {"ESC", {InKey, KEY_ESCAPE}}, {"TAB", {InKey, KEY_TAB}}, {"BACKSPACE", {InKey, KEY_BACKSPACE}},
                {"CAPS_LOCK", {InKey, KEY_CAPS_LOCK}}, {"LEFT_SHIFT", {InKey, KEY_LEFT_SHIFT}}, {"SHIFT", {InKey, KEY_LEFT_SHIFT}},
                {"RIGHT_SHIFT", {InKey, KEY_RIGHT_SHIFT}}, {"LEFT_CONTROL", {InKey, KEY_LEFT_CONTROL}},
                {"CTRL", {InKey, KEY_LEFT_CONTROL}}, {"RIGHT_CONTROL", {InKey, KEY_RIGHT_CONTROL}},
                {"LEFT_ALT", {InKey, KEY_LEFT_ALT}}, {"ALT", {InKey, KEY_LEFT_ALT}}, {"RIGHT_ALT", {InKey, KEY_RIGHT_ALT}},
                {"UP", {InKey, KEY_UP}}, {"DOWN", {InKey, KEY_DOWN}}, {"LEFT", {InKey, KEY_LEFT}}, {"RIGHT", {InKey, KEY_RIGHT}},
                {"INSERT", {InKey, KEY_INSERT}}, {"DELETE", {InKey, KEY_DELETE}}, {"HOME", {InKey, KEY_HOME}},
                {"END", {InKey, KEY_END}}, {"PAGE_UP", {InKey, KEY_PAGE_UP}}, {"PAGE_DOWN", {InKey, KEY_PAGE_DOWN}},
                {"GRAVE", {InKey, KEY_GRAVE}}, {"MINUS", {InKey, KEY_MINUS}}, {"EQUAL", {InKey, KEY_EQUAL}},
                {"MOUSE_LEFT", {InMouse, 0}}, {"MOUSE_RIGHT", {InMouse, 1}}, {"MOUSE_MIDDLE", {InMouse, 2}},
                {"WHEEL_UP", {InWheelUp, 0}}, {"WHEEL_DOWN", {InWheelDown, 0}}};
            for (const auto &[n, input] : named)
                if (name == n) { out = input; return true; }
            return false;
        }

        std::vector<Input> parseList(const char *action, const std::string &text)
        {
            std::vector<Input> list;
            size_t start = 0;
            while (start <= text.size())
            {
                size_t end = text.find_first_of(",+", start);
                if (end == std::string::npos)
                    end = text.size();
                std::string item = text.substr(start, end - start);
                item.erase(0, item.find_first_not_of(" \t\""));
                item.erase(item.find_last_not_of(" \t\"") + 1);
                Input input{};
                if (!item.empty() && item != "NONE" && item != "none")
                {
                    if (parseInput(item, input))
                        list.push_back(input);
                    else
                        std::fprintf(stderr, "[keys] %s: \"%s\" is not a key or mouse button (ignored)\n", action, item.c_str());
                }
                start = end + 1;
            }
            return list;
        }

        // TeKComps: live (the F1 menu's Controls > Keys): the text comes from tek_live (filled from TEK_BIND_* at
        // start); the table is built again when a binding changes, and each thread keeps the table it last used
        using BindingTable = std::vector<std::vector<Input>>;
        const std::vector<Input> &bindings(Action action)
        {
            static std::mutex buildMutex;
            static std::shared_ptr<const BindingTable> built;
            static uint32_t builtGeneration = UINT32_MAX;
            thread_local std::shared_ptr<const BindingTable> mine;
            thread_local uint32_t myGeneration = UINT32_MAX;
            const uint32_t generation = tek_live::values().bindingsGeneration.load(std::memory_order_acquire);
            if (!mine || myGeneration != generation)
            {
                std::lock_guard<std::mutex> lock(buildMutex);
                if (!built || builtGeneration != generation)
                {
                    auto t = std::make_shared<BindingTable>();
                    for (const ActionInfo &info : kActions)
                    {
                        const std::string text = tek_live::binding(info.name);
                        t->push_back(parseList(info.name, text.empty() ? info.defaults : text));
                        if (!text.empty())
                            std::fprintf(stderr, "[keys] %s = %s\n", info.name, text.c_str());
                    }
                    built = std::move(t);
                    builtGeneration = generation;
                }
                mine = built;
                myGeneration = generation;
            }
            return (*mine)[static_cast<size_t>(action)];
        }
    }

    void setWheel(bool up, bool down)
    {
        g_wheelUp = up;
        g_wheelDown = down;
    }

    bool bound(Action action)
    {
        for (const Input &input : bindings(action))
        {
            switch (input.kind)
            {
            case InKey: if (host_input::keyDown(input.code)) return true; break;
            case InMouse: if (host_input::mouseButtonDown(input.code)) return true; break;
            case InWheelUp: if (g_wheelUp) return true; break;
            case InWheelDown: if (g_wheelDown) return true; break;
            }
        }
        return false;
    }

    const char *actionName(Action action) { return kActions[static_cast<size_t>(action)].name; }

    // Dec 14 (v1.0.10): true = the key is bound to a game action (host_input's "last used" test: a function key a
    // player bound to the game counts as keyboard play, the unbound ones are only hotkeys)
    bool keyBoundToGame(int key)
    {
        for (int a = 0; a < static_cast<int>(Action::Count); ++a)
            for (const Input &input : bindings(static_cast<Action>(a)))
                if (input.kind == InKey && input.code == key)
                    return true;
        return false;
    }

    // TEK_KEYS_CHECK=1: print the whole table at start (test runs never read the keyboard)
    namespace
    {
        const bool g_keysChecked = []
        {
            if (!std::getenv("TEK_KEYS_CHECK"))
                return false;
            for (int a = 0; a < static_cast<int>(Action::Count); ++a)
            {
                std::string line;
                for (const Input &input : bindings(static_cast<Action>(a)))
                {
                    char item[32];
                    std::snprintf(item, sizeof(item), "%s%s:%d", line.empty() ? "" : " ",
                                  input.kind == InKey ? "key" : input.kind == InMouse ? "mouse" : input.kind == InWheelUp ? "wheelup" : "wheeldown",
                                  input.code);
                    line += item;
                }
                std::fprintf(stderr, "[keys] check %s -> %s\n", kActions[a].name, line.empty() ? "(nothing)" : line.c_str());
            }
            return true;
        }();
    }

    void mouseStick(float &outX, float &outY)
    {
        if (ps2_mouse_look::cameraMode() && ps2_mouse_look::hookActive())
        {
            outX = outY = 0.0f; // the camera hook takes the mouse
            return;
        }
        const float sens = tek_live::values().mouseSens.load(std::memory_order_relaxed); // live (F1 menu)
        static const float minTurn = envFloat("TEK_MOUSE_MIN_TURN", 0.22f);
        static const float smooth = envFloat("TEK_MOUSE_SMOOTH", 0.35f);
        const bool invert = tek_live::values().invertY.load(std::memory_order_relaxed);
        static float sx = 0.0f, sy = 0.0f;
        static auto last = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        if (dt <= 0.0f || dt > 0.1f)
            dt = 0.016f;
        double dx = 0.0, dy = 0.0;
        host_input::takeMouseDelta(dx, dy);
        const float vx = static_cast<float>(dx) / dt / 1600.0f * sens;
        const float vy = static_cast<float>(dy) / dt / 1600.0f * sens;
        const float tx = vx == 0.0f ? 0.0f : std::copysign(minTurn + (1.0f - minTurn) * std::min(1.0f, std::fabs(vx)), vx);
        const float ty = vy == 0.0f ? 0.0f : std::copysign(minTurn + (1.0f - minTurn) * std::min(1.0f, std::fabs(vy)), vy);
        const float k = 1.0f - smooth;
        sx += (tx - sx) * k;
        sy += (ty - sy) * k;
        if (std::fabs(sx) < 0.02f && tx == 0.0f) sx = 0.0f;
        if (std::fabs(sy) < 0.02f && ty == 0.0f) sy = 0.0f;
        outX = sx;
        outY = invert ? -sy : sy; // the PS2 stick: down = more
    }
}

namespace tek_live
{
    std::string bindingOrDefault(const char *action)
    {
        const std::string text = binding(action);
        if (!text.empty())
            return text;
        return defaultBinding(action);
    }

    std::string defaultBinding(const char *action)
    {
        std::string name(action ? action : "");
        for (auto &c : name)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        for (const auto &info : tekcomps_fps::kActions)
            if (name == info.name)
                return info.defaults;
        return {};
    }

    std::string keyLabel(const std::string &bindingText)
    {
        // the first item of the list
        std::string item = bindingText.substr(0, bindingText.find_first_of(",+"));
        item.erase(0, item.find_first_not_of(" \t\""));
        item.erase(item.find_last_not_of(" \t\"") + 1);
        for (auto &c : item)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (item.empty() || item == "NONE")
            return {};
        static const std::pair<const char *, const char *> names[] = {
            {"SPACE", "Space"}, {"ENTER", "Enter"}, {"ESCAPE", "Esc"}, {"ESC", "Esc"}, {"TAB", "Tab"},
            {"BACKSPACE", "Backspace"}, {"CAPS_LOCK", "Caps Lock"}, {"LEFT_SHIFT", "Shift"}, {"SHIFT", "Shift"},
            {"RIGHT_SHIFT", "Right Shift"}, {"LEFT_CONTROL", "Ctrl"}, {"CTRL", "Ctrl"}, {"RIGHT_CONTROL", "Right Ctrl"},
            {"LEFT_ALT", "Alt"}, {"ALT", "Alt"}, {"RIGHT_ALT", "Right Alt"}, {"UP", "Up"}, {"DOWN", "Down"},
            {"LEFT", "Left"}, {"RIGHT", "Right"}, {"INSERT", "Insert"}, {"DELETE", "Delete"}, {"HOME", "Home"},
            {"END", "End"}, {"PAGE_UP", "Page Up"}, {"PAGE_DOWN", "Page Down"}, {"GRAVE", "`"}, {"MINUS", "-"},
            {"EQUAL", "="}, {"MOUSE_LEFT", "Left click"}, {"MOUSE_RIGHT", "Right click"},
            {"MOUSE_MIDDLE", "Middle click"}, {"WHEEL_UP", "Wheel up"}, {"WHEEL_DOWN", "Wheel down"}};
        for (const auto &[key, label] : names)
            if (item == key)
                return label;
        return item; // A-Z, 0-9, F1-F12
    }
}

namespace ps2_mouse_look
{
    namespace
    {
        std::atomic<int64_t> g_lastTakeNs{0};

        int64_t nowNs()
        {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }
    }

    bool allowed()
    {
        static const bool on = []
        {
            if (!tekcomps_fps::enabled())
                return false;
            const char *mouse = std::getenv("TEK_MOUSE");
            return !(mouse && mouse[0] == '0' && !std::getenv("TEK_MOUSE_LOOK_TEST"));
        }();
        return on;
    }

    bool cameraMode()
    {
        // v1.0.10: camera or stick is read live (F1 > Controls > Mouse look; was next start)
        return allowed() && !tek_live::values().mouseLookStick.load(std::memory_order_relaxed);
    }

    bool hookActive()
    {
        return nowNs() - g_lastTakeNs.load(std::memory_order_relaxed) < 250000000;
    }

    float aimScale()
    {
        return tek_live::values().aimSens.load(std::memory_order_relaxed); // live (F1 menu)
    }

    namespace
    {
        std::atomic<int> g_aimState{-1};
        std::atomic<int64_t> g_aimStateNs{0};
    }

    void noteAimState(int state)
    {
        g_aimState.store(state, std::memory_order_relaxed);
        g_aimStateNs.store(nowNs(), std::memory_order_relaxed);
    }

    int aimState()
    {
        if (nowNs() - g_aimStateNs.load(std::memory_order_relaxed) > 250000000)
            return -1;
        return g_aimState.load(std::memory_order_relaxed);
    }

    bool take(float &yaw, float &pitch)
    {
        yaw = pitch = 0.0f;
        if (!cameraMode())
            return false;
        const float sens = tek_live::values().mouseSens.load(std::memory_order_relaxed); // live (F1 menu)
        const bool invert = tek_live::values().invertY.load(std::memory_order_relaxed);
        static const float testDx = [] { const char *v = std::getenv("TEK_MOUSE_LOOK_TEST"); return v ? static_cast<float>(std::atof(v)) : 0.0f; }();
        static const float testDy = []
        {
            const char *v = std::getenv("TEK_MOUSE_LOOK_TEST");
            const char *comma = v ? std::strchr(v, ',') : nullptr;
            return comma ? static_cast<float>(std::atof(comma + 1)) : 0.0f;
        }();
        const int64_t now = nowNs();
        const int64_t last = g_lastTakeNs.exchange(now, std::memory_order_relaxed);
        double dx = 0.0, dy = 0.0;
        host_input::takeMouseDelta(dx, dy);
        dx += testDx;
        dy += testDy;
        if (now - last > 250000000)
            return false; // first frame back from a menu: what piled up is dropped
        if (dx == 0.0 && dy == 0.0)
            return false;
        // 0.0004 rad (0.023 degrees) per mouse count at sensitivity 1: about a quarter turn per 4000 counts at 1.25
        constexpr float kRadPerCount = 0.0004f;
        yaw = static_cast<float>(dx) * kRadPerCount * sens;
        pitch = static_cast<float>(dy) * kRadPerCount * sens * (invert ? -1.0f : 1.0f);
        return true;
    }
}

namespace
{
    constexpr uint8_t kPadAnalogMarker = 0x73;
    constexpr uint8_t kPadStickCenter = 0x80;

    constexpr uint16_t PAD_LEFT = 0x0080u;
    constexpr uint16_t PAD_DOWN = 0x0040u;
    constexpr uint16_t PAD_RIGHT = 0x0020u;
    constexpr uint16_t PAD_UP = 0x0010u;
    constexpr uint16_t PAD_START = 0x0008u;
    constexpr uint16_t PAD_R3 = 0x0004u;
    constexpr uint16_t PAD_L3 = 0x0002u;
    constexpr uint16_t PAD_SELECT = 0x0001u;
    constexpr uint16_t PAD_SQUARE = 0x8000u;
    constexpr uint16_t PAD_CROSS = 0x4000u;
    constexpr uint16_t PAD_CIRCLE = 0x2000u;
    constexpr uint16_t PAD_TRIANGLE = 0x1000u;
    constexpr uint16_t PAD_R1 = 0x0800u;
    constexpr uint16_t PAD_L1 = 0x0400u;
    constexpr uint16_t PAD_R2 = 0x0200u;
    constexpr uint16_t PAD_L2 = 0x0100u;

    int multitapPort()
    {
        const int port = ps2_host_settings::get().multitapPort;
        return (port >= 0 && port < ps2_pad_layout::kPortCount) ? port : -1;
    }

    // VENDETTA_PADS=<n>: the first n places count as plugged in (tests drive them with VENDETTA_PADSCRIPT)
    int testPadCount()
    {
        static const int count = []
        {
            const char *value = std::getenv("VENDETTA_PADS");
            return (value && *value) ? std::atoi(value) : 0;
        }();
        return count;
    }

    // VENDETTA_KEYBOARD=<player> (settings.toml [controls] keyboard): which player the keyboard plays as, 1-4, or 0 =
    // nobody; that player's controller still works too. Unset: player 1. VENDETTA_NO_HOST_INPUT=1 (test runs): nobody.
    // v1.0.10: read live (tek_live keyboardPlayer, set from VENDETTA_KEYBOARD at start and by F1 > Controls)
    int keyboardPadIndex()
    {
        static const bool ignored = []
        {
            const char *value = std::getenv("VENDETTA_NO_HOST_INPUT");
            return value && value[0] != '0';
        }();
        if (ignored)
            return -1;
        const int player = tek_live::values().keyboardPlayer.load(std::memory_order_relaxed);
        return (player >= 1 && player <= 4) ? player - 1 : -1;
    }
}

namespace ps2_pad_layout
{
    int slotCount(int port)
    {
        return (port >= 0 && port == multitapPort()) ? kSlotCount : 1;
    }

    bool padPlace(int index, int &port, int &slot)
    {
        if (index < 0)
            return false;
        // port 1 (and its slots when the multitap is there), then port 2 (and its slots)
        for (int p = 0; p < kPortCount; ++p)
        {
            const int slots = slotCount(p);
            if (index < slots)
            {
                port = p;
                slot = index;
                return true;
            }
            index -= slots;
        }
        return false;
    }

    int padIndex(int port, int slot)
    {
        if (port < 0 || port >= kPortCount || slot < 0 || slot >= slotCount(port))
            return -1;
        int index = slot;
        for (int p = 0; p < port; ++p)
            index += slotCount(p);
        return index;
    }

    int hostController(int port, int slot)
    {
        const int index = padIndex(port, slot);
        if (index < 0 || !host_input::windowReady())
            return -1;
        for (int gamepad = 0, seen = 0; gamepad < 4; ++gamepad)
        {
            if (host_input::gamepadAvailable(gamepad) && seen++ == index)
                return gamepad;
        }
        return -1;
    }

    bool connected(int port, int slot)
    {
        const int index = padIndex(port, slot);
        if (index < 0)
            return false;
        return index < testPadCount() || index == keyboardPadIndex() || hostController(port, slot) >= 0;
    }

    int xinputOrder(int port, int slot, const char **name)
    {
        const int gamepad = hostController(port, slot);
        if (name)
            *name = gamepad >= 0 ? host_input::gamepadName(gamepad) : nullptr;
        auto isXInput = [](int pad)
        {
            const char *padName = host_input::gamepadName(pad);
            if (!padName)
                return false;
            return std::strcmp(padName, "Xbox Controller") == 0 || std::strcmp(padName, "Wireless Xbox Controller") == 0 ||
                   std::strncmp(padName, "XInput ", 7) == 0 || std::strcmp(padName, "Unknown XInput Device") == 0;
        };
        if (gamepad < 0 || !isXInput(gamepad))
            return -1;
        int order = 0;
        for (int pad = 0; pad < gamepad; ++pad)
            if (host_input::gamepadAvailable(pad) && isXInput(pad))
                ++order;
        return order;
    }
}

bool PSPadBackend::readState(int port, int slot, uint8_t *data, size_t size)
{
    if (!data || size < 32)
        return false;

    std::memset(data, 0, 32);
    data[0] = 0x01;
    data[1] = kPadAnalogMarker;
    data[2] = 0xFF;
    data[3] = 0xFF;
    data[4] = data[5] = data[6] = data[7] = kPadStickCenter;

    uint16_t btns = 0xFFFFu;
    // Each pad has its own controller (ps2_pad_layout: the first in port 1, the next ones in port 2 / its multitap);
    // the keyboard plays as one player too (keyboardPadIndex), with that player's controller. (One controller used to
    // drive every port, so player 1 and player 2 moved together.)
    const int kGamepad = ps2_pad_layout::hostController(port, slot);
    const bool useGamepad = kGamepad >= 0;
    auto clearBit = [&btns](uint16_t mask)
    { btns &= ~mask; };
    // TeKComps hold to aim ([controls] aim_hold), for the keyboard player: R3 is the game's aim toggle. While the
    // game's aim mode is known (a hook reports it in play), R3 is pressed for us whenever "aiming" differs from "the
    // aim key is held": a short press (2 reads), then a pause (15 reads) so the game can switch before we look again.
    // Returns false when hold to aim isn't in use (R3 then works as usual).
    auto aimHoldStep = [&clearBit](bool want) -> bool
    {
        static int pressReads = 0, waitReads = 0;
        const int state = ps2_mouse_look::aimState();
        if (!tek_live::values().aimHold.load(std::memory_order_relaxed) || state < 0)
        {
            pressReads = waitReads = 0;
            return false;
        }
        if (pressReads > 0)
        {
            clearBit(PAD_R3);
            --pressReads;
        }
        else if (waitReads > 0)
            --waitReads;
        else if (state != 2 && want != (state == 1))
        {
            clearBit(PAD_R3);
            pressReads = 1;
            waitReads = 15;
        }
        return true;
    };

    if (useGamepad)
    {
        // v1.0.11 item 20: the 14 remappable buttons go through tek_pad_map (default = the old fixed pairs)
        static const uint16_t kBits[tek_pad_map::kCount] = {PAD_UP, PAD_DOWN, PAD_RIGHT, PAD_LEFT, PAD_CROSS, PAD_SQUARE,
                                                            PAD_TRIANGLE, PAD_CIRCLE, PAD_L1, PAD_L2, PAD_L3, PAD_R1, PAD_R2, PAD_R3};
        const tek_pad_map::Map map = tek_pad_map::current();
        for (int i = 0; i < tek_pad_map::kCount; ++i)
            if (host_input::gamepadButtonDown(kGamepad, tek_pad_map::kPhys[map[i]].button))
                clearBit(kBits[i]);
        // Start and Select stay fixed
        if (host_input::gamepadButtonDown(kGamepad, GAMEPAD_BUTTON_MIDDLE_RIGHT))
            clearBit(PAD_START);
        if (host_input::gamepadButtonDown(kGamepad, GAMEPAD_BUTTON_MIDDLE_LEFT))
            clearBit(PAD_SELECT);

        float lx = host_input::gamepadAxis(kGamepad, GAMEPAD_AXIS_LEFT_X);
        float ly = host_input::gamepadAxis(kGamepad, GAMEPAD_AXIS_LEFT_Y);
        float rx = host_input::gamepadAxis(kGamepad, GAMEPAD_AXIS_RIGHT_X);
        float ry = host_input::gamepadAxis(kGamepad, GAMEPAD_AXIS_RIGHT_Y);
        // v1.0.11 item 6: a PC stick's circle has to reach the PS2 stick's full range (PCSX2's AxisScale 1.33), or the
        // game's run and fast-turn limits are missed on diagonals; both ends must be reached (full left was 1, not 0).
        // Test switch TEK_STICK_SCALE=<0.5-2>.
        static const float stickScale = []
        {
            const char *v = std::getenv("TEK_STICK_SCALE");
            const float f = v ? static_cast<float>(std::atof(v)) : 1.33f;
            return (f >= 0.5f && f <= 2.0f) ? f : 1.33f;
        }();
        auto stick = [](float v)
        { return static_cast<uint8_t>(std::lround(127.5f + std::clamp(v * stickScale, -1.0f, 1.0f) * 127.5f)); };
        data[6] = stick(lx);
        data[7] = stick(ly);
        data[4] = stick(rx);
        data[5] = stick(ry);
    }
    if (ps2_pad_layout::padIndex(port, slot) == keyboardPadIndex() && host_input::windowReady() && tekcomps_fps::enabled())
    {
        // TeKComps: modern FPS keyboard + mouse (the same layout as the TeKComps PS2Native build)
        //   W A S D move (left stick)            mouse look (right stick), arrow keys look too
        //   left click R1 (fire)                 right click R3 (zoom)      middle click / Shift L3
        //   E or R Cross (use)   F Square   Q Triangle   X Circle   G L1   C L2 (crouch)   Space R2 (roll)
        //   1 2 3 4 d-pad up / down / left / right, mouse wheel d-pad up / down (weapons)
        //   Enter or Esc Start   Tab Select
        // Every button and stick direction is a list of keys / mouse buttons (tekcomps_fps::bound, settings.toml
        // [keys]); the defaults are the layout above. The wheel: each notch holds its binding for 6 reads (as the
        // mouse bridge did).
        static int wheelUpReads = 0, wheelDownReads = 0;
        const int wheel = host_input::takeWheel();
        if (wheel > 0) wheelUpReads = 6;
        if (wheel < 0) wheelDownReads = 6;
        tekcomps_fps::setWheel(wheelUpReads > 0, wheelDownReads > 0);
        if (wheelUpReads > 0) --wheelUpReads;
        if (wheelDownReads > 0) --wheelDownReads;
        using tekcomps_fps::Action;
        auto bound = [](Action a) { return tekcomps_fps::bound(a); };
        if (bound(Action::Up)) clearBit(PAD_UP);
        if (bound(Action::Down)) clearBit(PAD_DOWN);
        if (bound(Action::Left)) clearBit(PAD_LEFT);
        if (bound(Action::Right)) clearBit(PAD_RIGHT);
        if (bound(Action::Cross)) clearBit(PAD_CROSS);
        if (bound(Action::Square)) clearBit(PAD_SQUARE);
        if (bound(Action::Triangle)) clearBit(PAD_TRIANGLE);
        if (bound(Action::Circle)) clearBit(PAD_CIRCLE);
        if (bound(Action::L1)) clearBit(PAD_L1);
        if (bound(Action::L2)) clearBit(PAD_L2);
        if (bound(Action::R1)) clearBit(PAD_R1);
        if (bound(Action::R2)) clearBit(PAD_R2);
        if (bound(Action::L3)) clearBit(PAD_L3);
        // R3 = the game's aim toggle; hold to aim (aimHoldStep) when that's on
        if (!aimHoldStep(bound(Action::R3)) && bound(Action::R3))
            clearBit(PAD_R3);
        if (bound(Action::Start)) clearBit(PAD_START);
        if (bound(Action::Select)) clearBit(PAD_SELECT);
        auto key = [](int k) { return host_input::keyDown(k); };
        (void)key;
        // the left stick: W A S D, all the way over while held
        const int lx = (bound(Action::MoveRight) ? 1 : 0) - (bound(Action::MoveLeft) ? 1 : 0);
        const int ly = (bound(Action::MoveBack) ? 1 : 0) - (bound(Action::MoveForward) ? 1 : 0);
        if (lx != 0 || ly != 0)
        {
            data[6] = static_cast<uint8_t>(lx > 0 ? 0xFF : (lx < 0 ? 0x00 : kPadStickCenter));
            data[7] = static_cast<uint8_t>(ly > 0 ? 0xFF : (ly < 0 ? 0x00 : kPadStickCenter));
        }
        // the right stick: mouse speed to deflection (the bridge's curve: a small minimum so slow aiming still
        // turns, then smoothing), or the arrow keys
        float sx = 0.0f, sy = 0.0f;
        tekcomps_fps::mouseStick(sx, sy);
        const int ax = (bound(Action::LookRight) ? 1 : 0) - (bound(Action::LookLeft) ? 1 : 0);
        const int ay = (bound(Action::LookDown) ? 1 : 0) - (bound(Action::LookUp) ? 1 : 0);
        if (ax != 0) sx = static_cast<float>(ax);
        if (ay != 0) sy = static_cast<float>(ay);
        if (sx != 0.0f || sy != 0.0f)
        {
            auto toByte = [](float v) { v = std::clamp(v, -1.0f, 1.0f); return static_cast<uint8_t>(std::lround(127.5f + v * 127.5f)); };
            data[4] = toByte(sx);
            data[5] = toByte(sy);
        }
    }
    else
    if (ps2_pad_layout::padIndex(port, slot) == keyboardPadIndex() && host_input::windowReady())
    {
        if (host_input::keyDown(KEY_UP) || host_input::keyDown(KEY_W))
            clearBit(PAD_UP);
        if (host_input::keyDown(KEY_DOWN) || host_input::keyDown(KEY_S))
            clearBit(PAD_DOWN);
        if (host_input::keyDown(KEY_LEFT) || host_input::keyDown(KEY_A))
            clearBit(PAD_LEFT);
        if (host_input::keyDown(KEY_RIGHT) || host_input::keyDown(KEY_D))
            clearBit(PAD_RIGHT);
        if (host_input::keyDown(KEY_X) || host_input::keyDown(KEY_SPACE))
            clearBit(PAD_CROSS);
        if (host_input::keyDown(KEY_C) || host_input::keyDown(KEY_ESCAPE))
            clearBit(PAD_CIRCLE);
        if (host_input::keyDown(KEY_Z) || host_input::keyDown(KEY_KP_0))
            clearBit(PAD_SQUARE);
        if (host_input::keyDown(KEY_V) || host_input::keyDown(KEY_KP_1))
            clearBit(PAD_TRIANGLE);
        if (host_input::keyDown(KEY_Q))
            clearBit(PAD_L1);
        if (host_input::keyDown(KEY_E))
            clearBit(PAD_R1);
        if (host_input::keyDown(KEY_LEFT_SHIFT))
            clearBit(PAD_L2);
        if (host_input::keyDown(KEY_RIGHT_SHIFT))
            clearBit(PAD_R2);
        if (host_input::keyDown(KEY_ENTER))
            clearBit(PAD_START);
        if (host_input::keyDown(KEY_TAB))
            clearBit(PAD_SELECT);
        // the right stick (taunts, Blazin'): I J K L, all the way over while held
        const int rx = (host_input::keyDown(KEY_L) ? 1 : 0) - (host_input::keyDown(KEY_J) ? 1 : 0);
        const int ry = (host_input::keyDown(KEY_K) ? 1 : 0) - (host_input::keyDown(KEY_I) ? 1 : 0);
        if (rx != 0 || ry != 0)
        {
            data[4] = static_cast<uint8_t>(rx > 0 ? 0xFF : (rx < 0 ? 0x00 : kPadStickCenter));
            data[5] = static_cast<uint8_t>(ry > 0 ? 0xFF : (ry < 0 ? 0x00 : kPadStickCenter));
        }
    }

    // test: TEK_AIM_HOLD_TEST="150-156,162-165" = the aim key held in those seconds (from the first pad read), for
    // pad 1, through the same hold-to-aim step (test runs don't read the real keyboard). Logs [aimhold] changes.
    if (const char *test = std::getenv("TEK_AIM_HOLD_TEST"); test && *test && ps2_pad_layout::padIndex(port, slot) == 0)
    {
        static const auto t0 = std::chrono::steady_clock::now();
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        bool want = false;
        for (const char *p = test; *p;)
        {
            char *end = nullptr;
            const double a = std::strtod(p, &end);
            if (end == p || *end != '-')
                break;
            const double b = std::strtod(end + 1, &end);
            if (s >= a && s < b)
                want = true;
            p = (*end == ',') ? end + 1 : end;
            if (end == nullptr || *end == '\0')
                break;
        }
        const uint16_t before = btns;
        aimHoldStep(want);
        static int lastWant = -1, lastState = -9;
        const int state = ps2_mouse_look::aimState();
        if (static_cast<int>(want) != lastWant || state != lastState || before != btns)
            std::fprintf(stderr, "[aimhold] %.2f s key=%d game_aim=%d%s\n", s, want ? 1 : 0, state, before != btns ? " R3 pressed" : "");
        lastWant = want ? 1 : 0;
        lastState = state;
    }

    data[2] = static_cast<uint8_t>(btns & 0xFF);
    data[3] = static_cast<uint8_t>(btns >> 8);
    return true;
}

// --- TeKComps v1.0.11 item 20: controller remapping (tek_pad_map.h) -------------------------------------------------
namespace tek_pad_map
{
    extern const Phys kPhys[kCount] = {
        {"DPAD_UP", "D-pad up", GAMEPAD_BUTTON_LEFT_FACE_UP},       {"DPAD_DOWN", "D-pad down", GAMEPAD_BUTTON_LEFT_FACE_DOWN},
        {"DPAD_RIGHT", "D-pad right", GAMEPAD_BUTTON_LEFT_FACE_RIGHT}, {"DPAD_LEFT", "D-pad left", GAMEPAD_BUTTON_LEFT_FACE_LEFT},
        {"A", "A", GAMEPAD_BUTTON_RIGHT_FACE_DOWN},                 {"X", "X", GAMEPAD_BUTTON_RIGHT_FACE_LEFT},
        {"Y", "Y", GAMEPAD_BUTTON_RIGHT_FACE_UP},                   {"B", "B", GAMEPAD_BUTTON_RIGHT_FACE_RIGHT},
        {"LB", "LB", GAMEPAD_BUTTON_LEFT_TRIGGER_1},                {"LT", "LT", GAMEPAD_BUTTON_LEFT_TRIGGER_2},
        {"LS", "Left stick press", GAMEPAD_BUTTON_LEFT_THUMB},      {"RB", "RB", GAMEPAD_BUTTON_RIGHT_TRIGGER_1},
        {"RT", "RT", GAMEPAD_BUTTON_RIGHT_TRIGGER_2},               {"RS", "Right stick press", GAMEPAD_BUTTON_RIGHT_THUMB}};
    extern const char *const kGame[kCount] = {"UP", "DOWN", "RIGHT", "LEFT", "CROSS", "SQUARE", "TRIANGLE", "CIRCLE",
                                              "L1", "L2", "L3", "R1", "R2", "R3"};

    Map current()
    {
        static std::mutex m;
        static uint32_t builtFor = UINT32_MAX;
        static Map map{};
        const uint32_t generation = tek_live::values().bindingsGeneration.load(std::memory_order_acquire);
        std::lock_guard<std::mutex> lock(m);
        if (builtFor == generation)
            return map;
        for (int i = 0; i < kCount; ++i)
        {
            map[i] = i;
            const std::string text = tek_live::binding((std::string("PAD_") + kGame[i]).c_str());
            for (int p = 0; p < kCount && !text.empty(); ++p)
                if (_stricmp(text.c_str(), kPhys[p].id) == 0)
                    map[i] = p;
        }
        // a hand-edited file could give two game buttons the same controller button: keep the first, the other gets
        // its default (so no button does two things and none is lost)
        std::array<int, kCount> owner;
        owner.fill(-1);
        for (int i = 0; i < kCount; ++i)
        {
            if (owner[map[i]] >= 0)
                map[i] = i;
            if (owner[map[i]] < 0)
                owner[map[i]] = i;
        }
        builtFor = generation;
        return map;
    }
}
