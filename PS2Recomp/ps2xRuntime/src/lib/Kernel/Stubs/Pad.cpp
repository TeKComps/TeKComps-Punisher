#include "runtime/tek_autoplay.h"
#include <utility>
#include <vector>
#include <string>
#include "runtime/tek_brand.h"
#include <chrono>
#include "Common.h"
#include <cstdlib>
#include "Pad.h"
#include "runtime/ps2_pad.h"
#include "runtime/tek_movies.h"
#include "runtime/ps2_pad_rumble.h"
#include "runtime/ps2_text_swaps.h"

namespace ps2_stubs
{
    namespace
    {
        constexpr uint8_t kPadModeDigital = 0x41;
        constexpr uint8_t kPadModeDualShock = 0x73;
        constexpr uint8_t kPadModeDualShock2 = 0x79; // analog + pressure (scePadEnterPressMode): ID 7, 9 halfwords
        constexpr uint8_t kPadAnalogCenter = 0x80;
        constexpr int32_t kPadTypeDigital = 4;
        constexpr int32_t kPadTypeDualShock = 7;
        constexpr int32_t kPadStateDisconnected = 0;
        constexpr int32_t kPadStateExecCmd = 5;
        constexpr int32_t kPadStateStable = 6;
        constexpr size_t kPadPortCount = 2;
        constexpr size_t kPadSlotCount = 4; // a multitap's slots A-D (ps2_pad_layout: which port has one)

        constexpr uint16_t kPadBtnSelect = 1u << 0;
        constexpr uint16_t kPadBtnL3 = 1u << 1;
        constexpr uint16_t kPadBtnR3 = 1u << 2;
        constexpr uint16_t kPadBtnStart = 1u << 3;
        constexpr uint16_t kPadBtnUp = 1u << 4;
        constexpr uint16_t kPadBtnRight = 1u << 5;
        constexpr uint16_t kPadBtnDown = 1u << 6;
        constexpr uint16_t kPadBtnLeft = 1u << 7;
        constexpr uint16_t kPadBtnL2 = 1u << 8;
        constexpr uint16_t kPadBtnR2 = 1u << 9;
        constexpr uint16_t kPadBtnL1 = 1u << 10;
        constexpr uint16_t kPadBtnR1 = 1u << 11;
        constexpr uint16_t kPadBtnTriangle = 1u << 12;
        constexpr uint16_t kPadBtnCircle = 1u << 13;
        constexpr uint16_t kPadBtnCross = 1u << 14;
        constexpr uint16_t kPadBtnSquare = 1u << 15;

        struct PadInputState
        {
            uint16_t buttons = 0xFFFF; // active-low
            uint8_t rx = kPadAnalogCenter;
            uint8_t ry = kPadAnalogCenter;
            uint8_t lx = kPadAnalogCenter;
            uint8_t ly = kPadAnalogCenter;
        };

        struct PadPortState
        {
            bool open = false;
            bool analogMode = false;  // real pads power up DIGITAL (CURID=4, mode 0x41)
            bool pressureEnabled = false;
            bool lastUsedOverride = false;
            bool lastUsedBackend = false;
            bool lastReadOk = false;
            uint16_t buttonMask = 0xFFFFu;
            uint32_t dmaAddr = 0u;
            uint32_t reqState = 0u;
            uint32_t transientState = 0u;
            PadInputState lastInput{};
            uint8_t lastData[32]{};
            uint32_t readCount = 0u;
            uint32_t lastReadDataAddr = 0u;
            bool connected = false;        // a controller in this place (slot A of a port always counts as one)
            uint8_t actAlign[6] = {0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu}; // scePadSetActAlign: byte i -> motor
        };

        std::mutex g_padOverrideMutex;
        std::mutex g_padStateMutex;
        bool g_padOverrideEnabled = false;
        PadInputState g_padOverrideState{};
        PadPortState g_padPorts[kPadPortCount][kPadSlotCount]{};
        int g_padReadLogCount = 0;

        uint8_t axisToByte(float axis)
        {
            axis = std::clamp(axis, -1.0f, 1.0f);
            const float mapped = (axis + 1.0f) * 127.5f;
            return static_cast<uint8_t>(std::lround(mapped));
        }

        void setButton(PadInputState &state, uint16_t mask, bool pressed)
        {
            if (pressed)
            {
                state.buttons = static_cast<uint16_t>(state.buttons & ~mask);
            }
        }

        int findFirstGamepad()
        {
            for (int i = 0; i < 4; ++i)
            {
                if (IsGamepadAvailable(i))
                {
                    return i;
                }
            }
            return -1;
        }

        // Each pad has its own controller (ps2_pad_layout; the keyboard drives the first pad too, see readPadPortData) —
        // one controller used to drive both ports, so it moved player 1 and player 2 at once.
        void applyGamepadState(PadInputState &state, int port, int slot)
        {
            if (!IsWindowReady())
            {
                return;
            }

            const int gamepad = ps2_pad_layout::hostController(port, slot);
            if (gamepad < 0)
            {
                return;
            }

            // Raylib mapping (PS2 -> raylib buttons/axes):
            // D-Pad -> LEFT_FACE_*, Cross/Circle/Square/Triangle -> RIGHT_FACE_*
            // L1/R1 -> TRIGGER_1, L2/R2 -> TRIGGER_2, L3/R3 -> THUMB
            // Select/Start -> MIDDLE_LEFT/MIDDLE_RIGHT
            state.lx = axisToByte(GetGamepadAxisMovement(gamepad, GAMEPAD_AXIS_LEFT_X));
            state.ly = axisToByte(GetGamepadAxisMovement(gamepad, GAMEPAD_AXIS_LEFT_Y));
            state.rx = axisToByte(GetGamepadAxisMovement(gamepad, GAMEPAD_AXIS_RIGHT_X));
            state.ry = axisToByte(GetGamepadAxisMovement(gamepad, GAMEPAD_AXIS_RIGHT_Y));

            setButton(state, kPadBtnUp, IsGamepadButtonDown(gamepad, GAMEPAD_BUTTON_LEFT_FACE_UP));
            setButton(state, kPadBtnDown, IsGamepadButtonDown(gamepad, GAMEPAD_BUTTON_LEFT_FACE_DOWN));
            setButton(state, kPadBtnLeft, IsGamepadButtonDown(gamepad, GAMEPAD_BUTTON_LEFT_FACE_LEFT));
            setButton(state, kPadBtnRight, IsGamepadButtonDown(gamepad, GAMEPAD_BUTTON_LEFT_FACE_RIGHT));

            setButton(state, kPadBtnCross, IsGamepadButtonDown(gamepad, GAMEPAD_BUTTON_RIGHT_FACE_DOWN));
            setButton(state, kPadBtnCircle, IsGamepadButtonDown(gamepad, GAMEPAD_BUTTON_RIGHT_FACE_RIGHT));
            setButton(state, kPadBtnSquare, IsGamepadButtonDown(gamepad, GAMEPAD_BUTTON_RIGHT_FACE_LEFT));
            setButton(state, kPadBtnTriangle, IsGamepadButtonDown(gamepad, GAMEPAD_BUTTON_RIGHT_FACE_UP));

            setButton(state, kPadBtnL1, IsGamepadButtonDown(gamepad, GAMEPAD_BUTTON_LEFT_TRIGGER_1));
            setButton(state, kPadBtnR1, IsGamepadButtonDown(gamepad, GAMEPAD_BUTTON_RIGHT_TRIGGER_1));
            setButton(state, kPadBtnL2, IsGamepadButtonDown(gamepad, GAMEPAD_BUTTON_LEFT_TRIGGER_2));
            setButton(state, kPadBtnR2, IsGamepadButtonDown(gamepad, GAMEPAD_BUTTON_RIGHT_TRIGGER_2));

            setButton(state, kPadBtnL3, IsGamepadButtonDown(gamepad, GAMEPAD_BUTTON_LEFT_THUMB));
            setButton(state, kPadBtnR3, IsGamepadButtonDown(gamepad, GAMEPAD_BUTTON_RIGHT_THUMB));

            setButton(state, kPadBtnSelect, IsGamepadButtonDown(gamepad, GAMEPAD_BUTTON_MIDDLE_LEFT));
            setButton(state, kPadBtnStart, IsGamepadButtonDown(gamepad, GAMEPAD_BUTTON_MIDDLE_RIGHT));
        }

        void applyKeyboardState(PadInputState &state, bool allowAnalog)
        {
            if (!IsWindowReady())
            {
                return;
            }

            // Keyboard mapping (PS2 -> keys):
            // D-Pad: arrows, Square/Cross/Circle/Triangle: Z/X/C/V
            // L1/R1: Q/E, L2/R2: 1/3, Start/Select: Enter/RightShift
            // L3/R3: LeftCtrl/RightCtrl, Analog left: WASD
            setButton(state, kPadBtnUp, IsKeyDown(KEY_UP));
            setButton(state, kPadBtnDown, IsKeyDown(KEY_DOWN));
            setButton(state, kPadBtnLeft, IsKeyDown(KEY_LEFT));
            setButton(state, kPadBtnRight, IsKeyDown(KEY_RIGHT));

            setButton(state, kPadBtnSquare, IsKeyDown(KEY_Z));
            setButton(state, kPadBtnCross, IsKeyDown(KEY_X));
            setButton(state, kPadBtnCircle, IsKeyDown(KEY_C));
            setButton(state, kPadBtnTriangle, IsKeyDown(KEY_V));

            setButton(state, kPadBtnL1, IsKeyDown(KEY_Q));
            setButton(state, kPadBtnR1, IsKeyDown(KEY_E));
            setButton(state, kPadBtnL2, IsKeyDown(KEY_ONE));
            setButton(state, kPadBtnR2, IsKeyDown(KEY_THREE));

            setButton(state, kPadBtnStart, IsKeyDown(KEY_ENTER));
            setButton(state, kPadBtnSelect, IsKeyDown(KEY_RIGHT_SHIFT));
            setButton(state, kPadBtnL3, IsKeyDown(KEY_LEFT_CONTROL));
            setButton(state, kPadBtnR3, IsKeyDown(KEY_RIGHT_CONTROL));

            if (!allowAnalog)
            {
                return;
            }

            float ax = 0.0f;
            float ay = 0.0f;
            if (IsKeyDown(KEY_D))
                ax += 1.0f;
            if (IsKeyDown(KEY_A))
                ax -= 1.0f;
            if (IsKeyDown(KEY_S))
                ay += 1.0f;
            if (IsKeyDown(KEY_W))
                ay -= 1.0f;

            if (ax != 0.0f || ay != 0.0f)
            {
                state.lx = axisToByte(ax);
                state.ly = axisToByte(ay);
            }
        }

        void resetPadStateLocked()
        {
            for (auto &port : g_padPorts)
            {
                for (PadPortState &portState : port)
                {
                    portState = PadPortState{};
                }
            }
        }

        PadPortState *lookupPadPortStateLocked(int port, int slot)
        {
            if (port < 0 || port >= static_cast<int>(kPadPortCount))
            {
                return nullptr;
            }
            if (slot < 0 || slot >= static_cast<int>(kPadSlotCount) || slot >= ps2_pad_layout::slotCount(port))
            {
                return nullptr;
            }
            return &g_padPorts[port][slot];
        }

        void initializePadPortLocked(PadPortState &portState, uint32_t dmaAddr)
        {
            portState.open = true;
            portState.analogMode = false;  // real pads open DIGITAL
            portState.pressureEnabled = false;
            portState.buttonMask = 0xFFFFu;
            portState.dmaAddr = dmaAddr;
            portState.reqState = 0u;
            portState.transientState = 0u;
        }

        void queueExecCmdStateLocked(PadPortState &portState)
        {
            portState.transientState = static_cast<uint32_t>(kPadStateExecCmd);
        }

        uint8_t pressureValue(const PadInputState &state, const PadPortState &portState, uint16_t mask)
        {
            if (!portState.pressureEnabled)
            {
                return 0u;
            }
            if ((portState.buttonMask & mask) == 0u)
            {
                return 0u;
            }
            return ((state.buttons & mask) == 0u) ? 0xFFu : 0u;
        }

        void fillPadStatus(uint8_t *data, const PadInputState &state, const PadPortState &portState)
        {
            std::memset(data, 0, 32);
            // In pressure mode a DualShock 2 answers 0x79 (and the 12 pressure bytes); games check it — Def Jam
            // Vendetta reads a pad only when its mode byte is 0x79.
            data[1] = !portState.analogMode ? kPadModeDigital : (portState.pressureEnabled ? kPadModeDualShock2 : kPadModeDualShock);
            data[2] = static_cast<uint8_t>(state.buttons & 0xFFu);
            data[3] = static_cast<uint8_t>((state.buttons >> 8) & 0xFFu);
            data[4] = state.rx;
            data[5] = state.ry;
            data[6] = state.lx;
            data[7] = state.ly;
            data[8] = pressureValue(state, portState, kPadBtnRight);
            data[9] = pressureValue(state, portState, kPadBtnLeft);
            data[10] = pressureValue(state, portState, kPadBtnUp);
            data[11] = pressureValue(state, portState, kPadBtnDown);
            data[12] = pressureValue(state, portState, kPadBtnTriangle);
            data[13] = pressureValue(state, portState, kPadBtnCircle);
            data[14] = pressureValue(state, portState, kPadBtnCross);
            data[15] = pressureValue(state, portState, kPadBtnSquare);
            data[16] = pressureValue(state, portState, kPadBtnL1); // libpad order: L1, R1, L2, R2
            data[17] = pressureValue(state, portState, kPadBtnR1);
            data[18] = pressureValue(state, portState, kPadBtnL2);
            data[19] = pressureValue(state, portState, kPadBtnR2);
        }

        // VENDETTA_PADSCRIPT="70:START,72.5:CROSS,80:DOWN@3" — scripted presses for tests (each held 0.2 s, seconds
        // counted from the game's first pad read), added to the real input; "@N" = the Nth pad (ps2_pad_layout's order:
        // 1 = port 1, then port 2 and its multitap), else the first. Names: START SELECT CROSS CIRCLE SQUARE TRIANGLE
        // UP DOWN LEFT RIGHT L1 R1 L2 R2 L3 R3. With VENDETTA_PADS=<n> the first n pads count as plugged in.
        // VENDETTA_NO_HOST_INPUT=1 (test runs: tools\run_test.ps1 sets it): the real keyboard / controllers are not read,
        // so nothing typed elsewhere while the game window has focus reaches the game (Enter = START skipped the intro
        // in test runs); a pad script still drives port 0.
        bool hostInputIgnored()
        {
            static const bool ignored = []()
            {
                const char *value = std::getenv("VENDETTA_NO_HOST_INPUT");
                return value != nullptr && value[0] != '0';
            }();
            return ignored;
        }

        // Sticks too (Dec 5): "30:RX=255:2.0" = the right stick's X at 255 for 2 s (RX RY LX LY, 0-255, 128 = center;
        // the time defaults to 0.2 s), "30:RX=255:2.0@2" for another pad.
        // seconds since the game's first pad read (the pad script's clock)
        double padScriptNow()
        {
            static const auto origin = std::chrono::steady_clock::now();
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - origin).count();
        }

        // TEK_SNAPSHOT_AT="60,64.5" (seconds on the pad script's clock): EE RAM and scratchpad written to
        // tek-snapat-<seconds>-ee.bin / -spr.bin at those moments, to find what a scripted input changed.
        void snapshotsAt(PS2Runtime *runtime)
        {
            static std::vector<double> times = []()
            {
                std::vector<double> list;
                if (const char *env = std::getenv("TEK_SNAPSHOT_AT"))
                {
                    std::string text(env);
                    size_t start = 0;
                    while (start < text.size())
                    {
                        size_t end = text.find(',', start);
                        if (end == std::string::npos)
                            end = text.size();
                        list.push_back(std::atof(text.substr(start, end - start).c_str()));
                        start = end + 1;
                    }
                }
                return list;
            }();
            if (times.empty() || !runtime)
                return;
            const double now = padScriptNow();
            for (auto it = times.begin(); it != times.end();)
            {
                if (now < *it)
                {
                    ++it;
                    continue;
                }
                char name[96];
                const auto dump = [](const char *file, const uint8_t *p, size_t n)
                {
                    if (FILE *f = p ? std::fopen(file, "wb") : nullptr)
                    {
                        std::fwrite(p, 1, n, f);
                        std::fclose(f);
                    }
                };
                std::snprintf(name, sizeof(name), "tek-snapat-%.1f-ee.bin", *it);
                dump(name, runtime->memory().getRDRAM(), 32u * 1024u * 1024u);
                std::snprintf(name, sizeof(name), "tek-snapat-%.1f-spr.bin", *it);
                dump(name, runtime->memory().getScratchpad(), 16u * 1024u);
                std::fprintf(stderr, "[snapshot] %.1f s: wrote tek-snapat-%.1f-*.bin (at %.3f s)\n", *it, *it, now);
                it = times.erase(it);
            }
        }

        void applyPadScript(PadInputState &state, int pad)
        {
            (void)padScriptNow(); // starts the clock at the first pad read
            struct Press
            {
                double at;
                uint16_t mask;
                int pad;
                int axis = 0; // 1 RX, 2 RY, 3 LX, 4 LY
                uint8_t value = 128u;
                double hold = 0.2;
            };
            static const std::vector<Press> presses = []()
            {
                std::vector<Press> list;
                // TeKComps: VENDETTA_PADSCRIPT_FILE=<file> (long test runs: an environment variable holds 32 KB at most):
                // the same items, separated by commas or new lines, read before VENDETTA_PADSCRIPT's own
                std::string fromFile;
                if (const char *file = std::getenv("VENDETTA_PADSCRIPT_FILE"); file && *file)
                    if (FILE *f = std::fopen(file, "rb"))
                    {
                        char buffer[4096];
                        size_t n;
                        while ((n = std::fread(buffer, 1, sizeof(buffer), f)) > 0)
                            fromFile.append(buffer, n);
                        std::fclose(f);
                        for (char &c : fromFile)
                            if (c == '\n' || c == '\r')
                                c = ',';
                        std::fprintf(stderr, "[padscript] %zu bytes from %s\n", fromFile.size(), file);
                    }
                const char *envScript = std::getenv("VENDETTA_PADSCRIPT");
                if (!envScript && fromFile.empty())
                    return list;
                const std::string joined = fromFile + (envScript ? std::string(",") + envScript : std::string());
                const char *env = joined.c_str();
                static const std::pair<const char *, uint16_t> names[] = {
                    {"START", kPadBtnStart}, {"SELECT", kPadBtnSelect}, {"CROSS", kPadBtnCross}, {"CIRCLE", kPadBtnCircle},
                    {"SQUARE", kPadBtnSquare}, {"TRIANGLE", kPadBtnTriangle}, {"UP", kPadBtnUp}, {"DOWN", kPadBtnDown},
                    {"LEFT", kPadBtnLeft}, {"RIGHT", kPadBtnRight}, {"L1", kPadBtnL1}, {"R1", kPadBtnR1},
                    {"L2", kPadBtnL2}, {"R2", kPadBtnR2}, {"L3", kPadBtnL3}, {"R3", kPadBtnR3}};
                std::string text(env);
                size_t start = 0;
                while (start < text.size())
                {
                    size_t end = text.find(',', start);
                    if (end == std::string::npos)
                        end = text.size();
                    const std::string item = text.substr(start, end - start);
                    const size_t colon = item.find(':');
                    if (colon != std::string::npos)
                    {
                        const double at = std::atof(item.substr(0, colon).c_str());
                        std::string name = item.substr(colon + 1);
                        int target = 0;
                        if (const size_t atSign = name.find('@'); atSign != std::string::npos)
                        {
                            target = std::max(1, std::atoi(name.c_str() + atSign + 1)) - 1;
                            name.resize(atSign);
                        }
                        if (const size_t eq = name.find('='); eq != std::string::npos)
                        {
                            static const char *const axes[] = {"RX", "RY", "LX", "LY"};
                            const std::string axisName = name.substr(0, eq);
                            std::string rest = name.substr(eq + 1);
                            double hold = 0.2;
                            if (const size_t c2 = rest.find(':'); c2 != std::string::npos)
                            {
                                hold = std::atof(rest.c_str() + c2 + 1);
                                rest.resize(c2);
                            }
                            for (int a = 0; a < 4; ++a)
                                if (axisName == axes[a])
                                {
                                    Press p{at, 0u, target};
                                    p.axis = a + 1;
                                    p.value = static_cast<uint8_t>(std::clamp(std::atoi(rest.c_str()), 0, 255));
                                    p.hold = hold;
                                    list.push_back(p);
                                }
                        }
                        else
                        {
                            double hold = 0.2; // "151:R3:3.0" holds the button for 3 s
                            if (const size_t c2 = name.find(':'); c2 != std::string::npos)
                            {
                                hold = std::atof(name.c_str() + c2 + 1);
                                name.resize(c2);
                            }
                            for (const auto &entry : names)
                                if (name == entry.first)
                                {
                                    Press p{at, entry.second, target};
                                    p.hold = hold;
                                    list.push_back(p);
                                }
                        }
                    }
                    start = end + 1;
                }
                return list;
            }();
            if (presses.empty())
                return;
            const double now = padScriptNow();
            for (const Press &press : presses)
            {
                if (press.pad != pad || now < press.at || now >= press.at + press.hold)
                    continue;
                if (press.axis == 0)
                    state.buttons = static_cast<uint16_t>(state.buttons & ~press.mask);
                else if (press.axis == 1)
                    state.rx = press.value;
                else if (press.axis == 2)
                    state.ry = press.value;
                else if (press.axis == 3)
                    state.lx = press.value;
                else
                    state.ly = press.value;
            }
        }

        bool readPadPortData(int port, int slot, PS2Runtime *runtime, uint8_t *outData, uint32_t dataAddr)
        {
            if (!outData)
            {
                return false;
            }

            PadPortState portState;
            {
                std::lock_guard<std::mutex> lock(g_padStateMutex);
                const PadPortState *sharedPortState = lookupPadPortStateLocked(port, slot);
                if (!sharedPortState || !sharedPortState->open)
                {
                    return false;
                }
                portState = *sharedPortState;
            }

            PadInputState state;
            bool useOverride = false;
            {
                std::lock_guard<std::mutex> lock(g_padOverrideMutex);
                if (g_padOverrideEnabled)
                {
                    state = g_padOverrideState;
                    useOverride = true;
                }
            }

            bool usedBackend = false;
            if (!useOverride)
            {
                uint8_t backendData[32]{};
                if (runtime && runtime->padBackend().readState(port, slot, backendData, sizeof(backendData)))
                {
                    state.buttons = static_cast<uint16_t>(backendData[2] | (backendData[3] << 8));
                    state.rx = backendData[4];
                    state.ry = backendData[5];
                    state.lx = backendData[6];
                    state.ly = backendData[7];
                    usedBackend = true;
                }
                else if (!hostInputIgnored())
                {
                    applyGamepadState(state, port, slot);
                    if (ps2_pad_layout::padIndex(port, slot) == 0)
                    {
                        applyKeyboardState(state, portState.analogMode);
                    }
                }
            }

            applyPadScript(state, ps2_pad_layout::padIndex(port, slot));
            // TEST ONLY (TEK_AUTOPLAY=1): the test player's pad, in place of the script while it is in a level
            if (const uint64_t auto_ = tek_autoplay::g_pad.load(); (auto_ >> 63) && ps2_pad_layout::padIndex(port, slot) == 0)
            {
                state.buttons = static_cast<uint16_t>(~(auto_ >> 32) & 0xFFFFu);
                state.rx = static_cast<uint8_t>(auto_ >> 24);
                state.ry = static_cast<uint8_t>(auto_ >> 16);
                state.lx = static_cast<uint8_t>(auto_ >> 8);
                state.ly = static_cast<uint8_t>(auto_);
            }
            if (ps2_pad_layout::padIndex(port, slot) == 0)
                tek_brand::notePadButtons(state.buttons); // TeKComps: Press Start hides the title tag
            snapshotsAt(runtime);
            ps2_text_swaps::tick(runtime->memory().getRDRAM());
            fillPadStatus(outData, state, portState);

            {
                std::lock_guard<std::mutex> lock(g_padStateMutex);
                if (PadPortState *sharedPortState = lookupPadPortStateLocked(port, slot))
                {
                    sharedPortState->lastInput = state;
                    std::memcpy(sharedPortState->lastData, outData, sizeof(sharedPortState->lastData));
                    sharedPortState->lastUsedOverride = useOverride;
                    sharedPortState->lastUsedBackend = usedBackend;
                    sharedPortState->lastReadOk = true;
                    sharedPortState->lastReadDataAddr = dataAddr;
                    ++sharedPortState->readCount;
                }
            }

            return true;
        }
    }

    void PadSyncCallback(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        setReturnS32(ctx, 0);
    }

    void scePadEnd(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        ps2_pad_rumble::stopAll();
        {
            std::lock_guard<std::mutex> lock(g_padStateMutex);
            resetPadStateLocked();
        }
        setReturnS32(ctx, 1);
    }

    void scePadEnterPressMode(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)runtime;
        std::lock_guard<std::mutex> lock(g_padStateMutex);
        PadPortState *portState = lookupPadPortStateLocked(static_cast<int>(getRegU32(ctx, 4)),
                                                           static_cast<int>(getRegU32(ctx, 5)));
        if (!portState || !portState->open)
        {
            setReturnS32(ctx, 0);
            return;
        }

        portState->pressureEnabled = true;
        portState->reqState = 0u;
        queueExecCmdStateLocked(*portState);
        setReturnS32(ctx, 1);
    }

    void scePadExitPressMode(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)runtime;
        std::lock_guard<std::mutex> lock(g_padStateMutex);
        PadPortState *portState = lookupPadPortStateLocked(static_cast<int>(getRegU32(ctx, 4)),
                                                           static_cast<int>(getRegU32(ctx, 5)));
        if (!portState || !portState->open)
        {
            setReturnS32(ctx, 0);
            return;
        }

        portState->pressureEnabled = false;
        portState->reqState = 0u;
        queueExecCmdStateLocked(*portState);
        setReturnS32(ctx, 1);
    }

    void scePadGetButtonMask(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        std::lock_guard<std::mutex> lock(g_padStateMutex);
        const PadPortState *portState = lookupPadPortStateLocked(static_cast<int>(getRegU32(ctx, 4)),
                                                                 static_cast<int>(getRegU32(ctx, 5)));
        const uint16_t mask = portState ? portState->buttonMask : 0xFFFFu;
        setReturnS32(ctx, static_cast<int32_t>(mask));
    }

    void scePadGetDmaStr(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        std::lock_guard<std::mutex> lock(g_padStateMutex);
        const PadPortState *portState = lookupPadPortStateLocked(static_cast<int>(getRegU32(ctx, 4)),
                                                                 static_cast<int>(getRegU32(ctx, 5)));
        const uint32_t dmaAddr = portState ? portState->dmaAddr : getRegU32(ctx, 6);
        setReturnU32(ctx, dmaAddr);
    }

    void scePadGetFrameCount(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        static std::atomic<uint32_t> frameCount{0};
        setReturnU32(ctx, frameCount++);
    }

    void scePadGetModVersion(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        // Arbitrary non-zero module version.
        setReturnS32(ctx, 0x0200);
    }

    void scePadGetPortMax(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        setReturnS32(ctx, 2);
    }

    void scePadGetReqState(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        std::lock_guard<std::mutex> lock(g_padStateMutex);
        const PadPortState *portState = lookupPadPortStateLocked(static_cast<int>(getRegU32(ctx, 4)),
                                                                 static_cast<int>(getRegU32(ctx, 5)));
        setReturnS32(ctx, static_cast<int32_t>(portState ? portState->reqState : 0u));
    }

    void scePadGetSlotMax(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        // 4 on the port with the multitap (ps2_host_settings' multitapPort), else 1
        setReturnS32(ctx, ps2_pad_layout::slotCount(static_cast<int>(getRegU32(ctx, 4))));
    }

    void scePadGetState(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        const int port = static_cast<int>(getRegU32(ctx, 4));
        const int slot = static_cast<int>(getRegU32(ctx, 5));
        // slot A of a port is always there (as before); a multitap's slots B-D only with a controller in them
        const bool plugged = slot == 0 || ps2_pad_layout::connected(port, slot);
        std::lock_guard<std::mutex> lock(g_padStateMutex);
        PadPortState *portState = lookupPadPortStateLocked(port, slot);
        int32_t state = kPadStateDisconnected;
        if (portState && portState->open && plugged != portState->connected)
        {
            // plugged in: a fresh pad (digital, no pressure, motors off), as real hardware
            portState->connected = plugged;
            portState->analogMode = false;
            portState->pressureEnabled = false;
            portState->buttonMask = 0xFFFFu;
            portState->reqState = 0u;
            portState->transientState = 0u;
            std::fill(std::begin(portState->actAlign), std::end(portState->actAlign), uint8_t{0xFFu});
            if (!plugged)
                ps2_pad_rumble::set(port, slot, false, 0u);
        }
        if (portState && portState->open && portState->connected)
        {
            if (portState->transientState != 0u)
            {
                state = static_cast<int32_t>(portState->transientState);
                portState->transientState = 0u;
            }
            else
            {
                state = kPadStateStable;
            }
        }
        // VENDETTA_PADLOG=1: each change of a port's state (what the game's pad loop waits on).
        static const bool padLog = std::getenv("VENDETTA_PADLOG") != nullptr;
        static int32_t lastState[kPadPortCount][kPadSlotCount] = {{-1, -1, -1, -1}, {-1, -1, -1, -1}};
        const uint32_t logPort = getRegU32(ctx, 4) & 1u;
        const uint32_t logSlot = getRegU32(ctx, 5) & 3u;
        if (padLog && state != lastState[logPort][logSlot])
        {
            std::cerr << "[padlog] scePadGetState port=" << getRegU32(ctx, 4) << " slot=" << getRegU32(ctx, 5)
                      << " -> " << state << (portState ? "" : " (no port)") << std::endl;
            lastState[logPort][logSlot] = state;
        }
        setReturnS32(ctx, state);
    }

    void scePadInfoAct(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const int32_t act = static_cast<int32_t>(getRegU32(ctx, 6));
        std::lock_guard<std::mutex> lock(g_padStateMutex);
        const PadPortState *portState = lookupPadPortStateLocked(static_cast<int>(getRegU32(ctx, 4)),
                                                                 static_cast<int>(getRegU32(ctx, 5)));
        if (!portState || !portState->open)
        {
            setReturnS32(ctx, 0);
            return;
        }

        if (act < 0)
        {
            setReturnS32(ctx, 2); // small + large motors
            return;
        }
        setReturnS32(ctx, (act < 2) ? 1 : 0);
    }

    void scePadInfoComb(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        // No combined modes reported.
        setReturnS32(ctx, 0);
    }

    void scePadInfoMode(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;

        const int32_t infoMode = static_cast<int32_t>(getRegU32(ctx, 6)); // a2
        const int32_t index = static_cast<int32_t>(getRegU32(ctx, 7));    // a3
        std::lock_guard<std::mutex> lock(g_padStateMutex);
        const PadPortState *portState = lookupPadPortStateLocked(static_cast<int>(getRegU32(ctx, 4)),
                                                                 static_cast<int>(getRegU32(ctx, 5)));
        if (!portState || !portState->open)
        {
            setReturnS32(ctx, 0);
            return;
        }

        const int32_t currentId = portState->analogMode ? kPadTypeDualShock : kPadTypeDigital;
        switch (infoMode)
        {
        case 1: // PAD_MODECURID
            setReturnS32(ctx, currentId);
            return;
        case 2: // PAD_MODECUREXID
            setReturnS32(ctx, currentId);
            return;
        case 3: // PAD_MODECUROFFS: the current mode's place in the table (TeKComps: analog = 1)
            setReturnS32(ctx, portState->analogMode ? 1 : 0);
            return;
        case 4: // PAD_MODETABLE
            // TeKComps: a DualShock 2 lists two modes, digital (0) and analog (1); games look for the analog one in
            // the table before they call scePadSetMainMode (The Punisher asks for a DualShock 2 until it finds it)
            if (index == -1)
            {
                setReturnS32(ctx, 2);
            }
            else if (index == 0)
            {
                setReturnS32(ctx, kPadTypeDigital);
            }
            else if (index == 1)
            {
                setReturnS32(ctx, kPadTypeDualShock);
            }
            else
            {
                setReturnS32(ctx, 0);
            }
            return;
        default:
            setReturnS32(ctx, 0);
            return;
        }
    }

    void scePadInfoPressMode(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        std::lock_guard<std::mutex> lock(g_padStateMutex);
        const PadPortState *portState = lookupPadPortStateLocked(static_cast<int>(getRegU32(ctx, 4)),
                                                                 static_cast<int>(getRegU32(ctx, 5)));
        setReturnS32(ctx, (portState && portState->open) ? 1 : 0);
    }

    void scePadInit(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        {
            std::lock_guard<std::mutex> lock(g_padStateMutex);
            resetPadStateLocked();
        }
        setReturnS32(ctx, 1);
    }

    void scePadInit2(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        scePadInit(rdram, ctx, runtime);
    }

    void scePadPortClose(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        std::lock_guard<std::mutex> lock(g_padStateMutex);
        PadPortState *portState = lookupPadPortStateLocked(static_cast<int>(getRegU32(ctx, 4)),
                                                           static_cast<int>(getRegU32(ctx, 5)));
        if (!portState)
        {
            setReturnS32(ctx, 0);
            return;
        }

        portState->open = false;
        portState->connected = false;
        portState->pressureEnabled = false;
        portState->reqState = 0u;
        portState->transientState = 0u;
        ps2_pad_rumble::set(static_cast<int>(getRegU32(ctx, 4)), static_cast<int>(getRegU32(ctx, 5)), false, 0u);
        setReturnS32(ctx, 1);
    }

    void scePadPortOpen(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)runtime;
        const uint32_t dmaAddr = getRegU32(ctx, 6);
        uint8_t *dmaStr = getMemPtr(rdram, dmaAddr);
        std::lock_guard<std::mutex> lock(g_padStateMutex);
        PadPortState *portState = lookupPadPortStateLocked(static_cast<int>(getRegU32(ctx, 4)),
                                                           static_cast<int>(getRegU32(ctx, 5)));
        if (!portState || (dmaAddr != 0u && !dmaStr))
        {
            setReturnS32(ctx, 0);
            return;
        }

        portState->open = true;
        portState->connected = false;      // scePadGetState looks
        portState->analogMode = false;     // real pads open DIGITAL
        portState->pressureEnabled = false;
        portState->buttonMask = 0xFFFFu;
        portState->dmaAddr = dmaAddr;
        portState->reqState = 0u;
        portState->transientState = 0u;
        if (dmaStr)
        {
            ps2TraceGuestRangeWrite(rdram, dmaAddr, 32u, "scePadPortOpen", ctx);
            std::memset(dmaStr, 0, 32);
        }
        setReturnS32(ctx, 1);
    }

    void scePadRead(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const int port = static_cast<int>(getRegU32(ctx, 4));
        const int slot = static_cast<int>(getRegU32(ctx, 5));
        const uint32_t dataAddr = getRegU32(ctx, 6);
        uint8_t *data = getMemPtr(rdram, dataAddr);
        if (!data)
        {
            setReturnS32(ctx, 0);
            return;
        }

        ps2TraceGuestRangeWrite(rdram, dataAddr, 32u, "scePadRead", ctx);
        if ((slot != 0 && !ps2_pad_layout::connected(port, slot)) || !readPadPortData(port, slot, runtime, data, dataAddr))
        {
            setReturnS32(ctx, 0);
            return;
        }

        // TeK, Dec 9: the intro always plays (v1.0.6: skippable after its first 3 seconds). Game movies: a mouse click
        // (R1) or a press left over from before doesn't skip them, only Start and the face buttons do, after their first
        // second (the intro: 3). Here, after every source (keyboard, mouse, controller, test scripts), so all of them go through it.
        double secondsIn = 0.0;
        bool noSkip = false;
        if (tek_movies::gameMoviePlaying(secondsIn, noSkip))
        {
            const uint16_t skips = 0x0008u | 0x4000u | 0x2000u | 0x8000u | 0x1000u; // Start, Cross, Circle, Square, Triangle
            const uint16_t before = static_cast<uint16_t>(data[2] | (data[3] << 8));
            // v1.0.6 (TeK, Dec 10: "make the intro skippable but make sure it plays"): the intro too, after its first 3
            // seconds (so it always starts and a press left over from the menus can't end it); on screen "Skip" fades
            // in then (tek_settings_menu.cpp drawSkipHint). noSkip = the intro here.
            const double minSeconds = noSkip ? 3.0 : 1.0;
            const uint16_t held = secondsIn < minSeconds ? 0xFFFFu : static_cast<uint16_t>(~skips);
            const uint16_t btns = static_cast<uint16_t>(before | held); // 1 = up
            static int s_said = 0;
            if (before != btns && s_said < 5)
            {
                ++s_said;
                std::fprintf(stderr, "[movies] a press during the movie (%.1f s in) not counted as skip: %04x\n", secondsIn,
                             static_cast<unsigned>(static_cast<uint16_t>(~before & btns)));
            }
            data[2] = static_cast<uint8_t>(btns & 0xFFu);
            data[3] = static_cast<uint8_t>(btns >> 8);
        }
        static const bool padLog = std::getenv("VENDETTA_PADLOG") != nullptr;
        static uint32_t lastButtons[kPadPortCount][kPadSlotCount] = {{0x10000u, 0x10000u, 0x10000u, 0x10000u},
                                                                      {0x10000u, 0x10000u, 0x10000u, 0x10000u}}; // so the first read is logged too
        const uint32_t buttons = (static_cast<uint32_t>(data[2]) << 8) | data[3];
        if (padLog && buttons != lastButtons[port & 1][slot & 3])
        {
            std::cerr << "[padlog] scePadRead port=" << port << " slot=" << slot << " buttons(active low)=0x" << std::hex
                      << buttons << std::dec << std::endl;
            lastButtons[port & 1][slot & 3] = buttons;
        }

        PS2_IF_AGRESSIVE_LOGS({
            if (g_padReadLogCount < 48)
            {
                const int gamepad = findFirstGamepad();
                const bool gamepadStartPressed =
                    (gamepad >= 0) && IsGamepadButtonDown(gamepad, GAMEPAD_BUTTON_MIDDLE_RIGHT);
                const bool startPressed = (data[2] != 0xFFu || data[3] != 0xFFu ||
                                           IsKeyDown(KEY_ENTER) || gamepadStartPressed);
                if (startPressed)
                {
                    const uint32_t guestButtons =
                        (static_cast<uint32_t>(static_cast<uint8_t>(data[2] ^ 0xFFu)) << 8) |
                        static_cast<uint32_t>(static_cast<uint8_t>(data[3] ^ 0xFFu));
                    std::printf("[padread] port=%d slot=%d data2=0x%02x data3=0x%02x guestButtons=0x%04x enter=%d gamepadStart=%d\n",
                                port, slot, data[2], data[3], guestButtons,
                                IsKeyDown(KEY_ENTER) ? 1 : 0, gamepadStartPressed ? 1 : 0);
                    ++g_padReadLogCount;
                }
            }
        });

        setReturnS32(ctx, 1);
    }

    void scePadReqIntToStr(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)runtime;
        const uint32_t state = getRegU32(ctx, 4);
        const uint32_t strAddr = getRegU32(ctx, 5);
        char *buf = reinterpret_cast<char *>(getMemPtr(rdram, strAddr));
        if (!buf)
        {
            setReturnS32(ctx, -1);
            return;
        }

        const char *text = (state == 0) ? "COMPLETE" : "BUSY";
        std::strncpy(buf, text, 31);
        buf[31] = '\0';
        setReturnS32(ctx, 0);
    }

    // scePadSetActAlign(port, slot, align[6]): which byte of scePadSetActDirect's data drives which motor (0 = the
    // small motor, 1 = the large one, 0xFF = none). Def Jam Vendetta: {0, 1, 0xFF ...} (0x29A380).
    void scePadSetActAlign(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)runtime;
        const uint8_t *align = getConstMemPtr(rdram, getRegU32(ctx, 6));
        std::lock_guard<std::mutex> lock(g_padStateMutex);
        PadPortState *portState = lookupPadPortStateLocked(static_cast<int>(getRegU32(ctx, 4)),
                                                           static_cast<int>(getRegU32(ctx, 5)));
        if (!portState || !portState->open || !align)
        {
            setReturnS32(ctx, 0);
            return;
        }
        std::memcpy(portState->actAlign, align, sizeof(portState->actAlign));
        portState->reqState = 0u;
        queueExecCmdStateLocked(*portState);
        setReturnS32(ctx, 1);
    }

    // scePadSetActDirect(port, slot, data[6]): the motors now — the small one on / off, the large one 0-255 — to the
    // PC controller behind the pad (ps2_pad_rumble). VENDETTA_PADLOG=1 logs each change.
    void scePadSetActDirect(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)runtime;
        const int port = static_cast<int>(getRegU32(ctx, 4));
        const int slot = static_cast<int>(getRegU32(ctx, 5));
        const uint8_t *data = getConstMemPtr(rdram, getRegU32(ctx, 6));
        bool smallMotor = false;
        uint8_t largeMotor = 0u;
        {
            std::lock_guard<std::mutex> lock(g_padStateMutex);
            const PadPortState *portState = lookupPadPortStateLocked(port, slot);
            if (!portState || !portState->open || !portState->connected || !data)
            {
                setReturnS32(ctx, 0);
                return;
            }
            for (size_t i = 0; i < sizeof(portState->actAlign); ++i)
            {
                if (portState->actAlign[i] == 0u)
                    smallMotor = data[i] != 0u;
                else if (portState->actAlign[i] == 1u)
                    largeMotor = data[i];
            }
        }
        static const bool padLog = std::getenv("VENDETTA_PADLOG") != nullptr;
        static int lastMotors[kPadPortCount][kPadSlotCount] = {{-1, -1, -1, -1}, {-1, -1, -1, -1}};
        const int motors = (smallMotor ? 0x100 : 0) | largeMotor;
        if (padLog && motors != lastMotors[port & 1][slot & 3])
        {
            std::cerr << "[padlog] scePadSetActDirect port=" << port << " slot=" << slot << " small=" << smallMotor
                      << " large=" << static_cast<int>(largeMotor) << std::endl;
            lastMotors[port & 1][slot & 3] = motors;
        }
        ps2_pad_rumble::set(port, slot, smallMotor, largeMotor);
        setReturnS32(ctx, 1);
    }

    void scePadSetButtonInfo(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        std::lock_guard<std::mutex> lock(g_padStateMutex);
        PadPortState *portState = lookupPadPortStateLocked(static_cast<int>(getRegU32(ctx, 4)),
                                                           static_cast<int>(getRegU32(ctx, 5)));
        if (portState && portState->open)
        {
            portState->buttonMask = static_cast<uint16_t>(getRegU32(ctx, 6));
            portState->reqState = 0u;
            queueExecCmdStateLocked(*portState);
        }
        setReturnS32(ctx, 1);
    }

    void scePadSetMainMode(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        std::lock_guard<std::mutex> lock(g_padStateMutex);
        PadPortState *portState = lookupPadPortStateLocked(static_cast<int>(getRegU32(ctx, 4)),
                                                           static_cast<int>(getRegU32(ctx, 5)));
        if (!portState || !portState->open)
        {
            setReturnS32(ctx, 0);
            return;
        }

        portState->analogMode = (getRegU32(ctx, 6) != 0u);
        portState->reqState = 0u;
        queueExecCmdStateLocked(*portState);
        setReturnS32(ctx, 1);
    }

    void scePadSetReqState(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        std::lock_guard<std::mutex> lock(g_padStateMutex);
        PadPortState *portState = lookupPadPortStateLocked(static_cast<int>(getRegU32(ctx, 4)),
                                                           static_cast<int>(getRegU32(ctx, 5)));
        if (portState && portState->open)
        {
            portState->reqState = static_cast<uint32_t>(getRegU32(ctx, 6) ? 1u : 0u);
            queueExecCmdStateLocked(*portState);
        }
        setReturnS32(ctx, 1);
    }

    void scePadSetVrefParam(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        setReturnS32(ctx, 1);
    }

    void scePadSetWarningLevel(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        setReturnS32(ctx, 0);
    }

    void scePadStateIntToStr(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)runtime;
        const uint32_t state = getRegU32(ctx, 4);
        const uint32_t strAddr = getRegU32(ctx, 5);
        char *buf = reinterpret_cast<char *>(getMemPtr(rdram, strAddr));
        if (!buf)
        {
            setReturnS32(ctx, -1);
            return;
        }

        const char *text = "UNKNOWN";
        if (state == 6)
        {
            text = "STABLE";
        }
        else if (state == 1)
        {
            text = "FINDPAD";
        }
        else if (state == 5)
        {
            text = "EXECCMD";
        }
        else if (state == 0)
        {
            text = "DISCONNECTED";
        }

        std::strncpy(buf, text, 31);
        buf[31] = '\0';
        setReturnS32(ctx, 0);
    }

    PadDebugSnapshot getPadDebugSnapshot()
    {
        PadDebugSnapshot snapshot{};
        {
            std::lock_guard<std::mutex> lock(g_padOverrideMutex);
            snapshot.overrideEnabled = g_padOverrideEnabled;
            snapshot.overrideButtons = g_padOverrideState.buttons;
            snapshot.overrideRx = g_padOverrideState.rx;
            snapshot.overrideRy = g_padOverrideState.ry;
            snapshot.overrideLx = g_padOverrideState.lx;
            snapshot.overrideLy = g_padOverrideState.ly;
        }

        {
            std::lock_guard<std::mutex> lock(g_padStateMutex);
            snapshot.readLogCount = g_padReadLogCount;
            for (size_t port = 0; port < kPadDebugPortCount; ++port)
            {
                for (size_t slot = 0; slot < kPadDebugSlotCount; ++slot)
                {
                    const PadPortState &src = g_padPorts[port][slot];
                    PadDebugPortSnapshot &dst = snapshot.ports[port][slot];
                    dst.open = src.open;
                    dst.analogMode = src.analogMode;
                    dst.pressureEnabled = src.pressureEnabled;
                    dst.lastUsedOverride = src.lastUsedOverride;
                    dst.lastUsedBackend = src.lastUsedBackend;
                    dst.lastReadOk = src.lastReadOk;
                    dst.buttonMask = src.buttonMask;
                    dst.lastButtons = src.lastInput.buttons;
                    dst.dmaAddr = src.dmaAddr;
                    dst.reqState = src.reqState;
                    dst.readCount = src.readCount;
                    dst.lastReadDataAddr = src.lastReadDataAddr;
                    dst.rx = src.lastInput.rx;
                    dst.ry = src.lastInput.ry;
                    dst.lx = src.lastInput.lx;
                    dst.ly = src.lastInput.ly;
                    std::memcpy(dst.lastData, src.lastData, sizeof(dst.lastData));
                }
            }
        }
        return snapshot;
    }

    void setPadOverrideState(uint16_t buttons, uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry)
    {
        std::lock_guard<std::mutex> lock(g_padOverrideMutex);
        g_padOverrideEnabled = true;
        g_padOverrideState.buttons = buttons;
        g_padOverrideState.lx = lx;
        g_padOverrideState.ly = ly;
        g_padOverrideState.rx = rx;
        g_padOverrideState.ry = ry;
    }

    void clearPadOverrideState()
    {
        std::lock_guard<std::mutex> lock(g_padOverrideMutex);
        g_padOverrideEnabled = false;
        g_padOverrideState = PadInputState{};
    }
}
