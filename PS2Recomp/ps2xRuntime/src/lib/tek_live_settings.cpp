#include "runtime/tek_live_settings.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <thread>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>

namespace tek_live
{
    namespace
    {
        std::mutex g_bindMutex;
        std::map<std::string, std::string> g_bindings; // upper-case action -> text

        bool envOn(const char *name)
        {
            const char *v = std::getenv(name);
            return v && *v && *v != '0';
        }

        float envFloat(const char *name, float fallback, float lo, float hi)
        {
            const char *v = std::getenv(name);
            if (!v || !*v)
                return fallback;
            const float f = static_cast<float>(std::atof(v));
            return (f >= lo && f <= hi) ? f : fallback;
        }

        std::string upper(std::string s)
        {
            for (auto &c : s)
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            return s;
        }

        const char *const kActions[] = {"UP", "DOWN", "LEFT", "RIGHT", "CROSS", "SQUARE", "TRIANGLE", "CIRCLE",
                                        "L1", "L2", "R1", "R2", "L3", "R3", "START", "SELECT", "MOVE_FORWARD",
                                        "MOVE_BACK", "MOVE_LEFT", "MOVE_RIGHT", "LOOK_UP", "LOOK_DOWN", "LOOK_LEFT",
                                        "LOOK_RIGHT"};

        void setBindingLocked(const char *action, const std::string &text);

        // TEK_TOGGLE_TEST="start-end:period" (seconds since start, test runs only): flips the live settings every period
        // seconds, the way the F1 menu does, and logs each step ([toggletest]); everything is put back at the end.
        void startToggleTest(Values &v)
        {
            const char *spec = std::getenv("TEK_TOGGLE_TEST");
            double from = 0.0, to = 0.0, period = 0.0;
            if (!spec || std::sscanf(spec, "%lf-%lf:%lf", &from, &to, &period) != 3 || period <= 0.0 || to <= from)
                return;
            std::thread([&v, from, to, period]
                        {
                            using namespace std::chrono;
                            const auto t0 = steady_clock::now();
                            std::this_thread::sleep_for(duration<double>(from));
                            const int lock0 = v.fpsLock, filter0 = v.pictureFilter, scale0 = v.hudScale, opacity0 = v.hudOpacity, fov0 = v.fov;
                            const bool hud0 = v.hudVisible;
                            const float wide0 = v.wideAspect;
                            static const int scales[] = {50, 100, 150}, opacities[] = {100, 40}, fovs[] = {80, 100, 130};
                            for (int i = 0; duration<double>(steady_clock::now() - t0).count() < to; ++i)
                            {
                                v.fpsLock = (i % 2) ? 30 : 0;
                                v.pictureFilter = i % 5;
                                v.hudScale = scales[i % 3];
                                v.hudOpacity = opacities[(i / 2) % 2];
                                v.hudVisible = (i % 4) != 3;
                                v.fov = fovs[i % 3];
                                if (wide0 > 0.0f)
                                    v.wideAspect = (i % 2) ? 21.0f / 9.0f : 16.0f / 9.0f;
                                setBindingLocked("CROSS", (i % 2) ? "T" : "");
                                v.bindingsGeneration.fetch_add(1, std::memory_order_release);
                                std::fprintf(stderr, "[toggletest] step %d at %.1f s: fps_lock %d, filter %d, hud %d%% / %d%% %s, fov %d, aspect %.2f, cross %s\n",
                                             i, duration<double>(steady_clock::now() - t0).count(), v.fpsLock.load(), v.pictureFilter.load(),
                                             v.hudScale.load(), v.hudOpacity.load(), v.hudVisible ? "shown" : "hidden", v.fov.load(),
                                             v.wideAspect.load(), (i % 2) ? "T" : "default");
                                std::this_thread::sleep_for(duration<double>(period));
                            }
                            v.fpsLock = lock0; v.pictureFilter = filter0; v.hudScale = scale0; v.hudOpacity = opacity0;
                            v.hudVisible = hud0; v.fov = fov0; v.wideAspect = wide0;
                            setBindingLocked("CROSS", "");
                            v.bindingsGeneration.fetch_add(1, std::memory_order_release);
                            std::fprintf(stderr, "[toggletest] done, settings put back\n"); })
                .detach();
        }

        // TEK_TEST_LOOK_SWITCH="20,40" (test runs only): flips F1 > Controls > Mouse look (Camera <-> Stick) at those
        // seconds after start, the way the F1 menu does, and logs it ([livetest]); with TEK_MOUSE_LOOK_TEST the view
        // turns only while it is Camera
        void startLookSwitchTest(Values &v)
        {
            const char *spec = std::getenv("TEK_TEST_LOOK_SWITCH");
            if (!spec || !*spec)
                return;
            std::vector<double> times;
            for (const char *p = spec; *p;)
            {
                times.push_back(std::atof(p));
                const char *comma = std::strchr(p, ',');
                if (!comma)
                    break;
                p = comma + 1;
            }
            std::thread([&v, times]
                        {
                            using namespace std::chrono;
                            const auto t0 = steady_clock::now();
                            for (double t : times)
                            {
                                std::this_thread::sleep_until(t0 + duration_cast<steady_clock::duration>(duration<double>(t)));
                                v.mouseLookStick = !v.mouseLookStick.load();
                                std::fprintf(stderr, "[livetest] %.1f s: mouse look now %s\n", t, v.mouseLookStick.load() ? "stick" : "camera");
                            } })
                .detach();
        }

        void setBindingLocked(const char *action, const std::string &text)
        {
            std::lock_guard<std::mutex> lock(g_bindMutex);
            if (text.empty())
                g_bindings.erase(upper(action));
            else
                g_bindings[upper(action)] = text;
        }

        Values &make()
        {
            static Values v;
            v.fpsCounter = envOn("TEK_FPS_COUNTER");
            {
                const char *lock = std::getenv("TEK_FPS_LOCK");
                v.fpsLock = (lock && std::atoi(lock) == 30) ? 30 : 0;
            }
            v.fov = static_cast<int>(envFloat("TEK_FOV", 100.0f, 80.0f, 130.0f));
            {
                const char *value = std::getenv("VENDETTA_WIDESCREEN");
                float aspect = 0.0f;
                if (value && *value && !(value[0] == '0' && value[1] == '\0'))
                {
                    float w = 0.0f, h = 0.0f;
                    aspect = (std::sscanf(value, "%f:%f", &w, &h) == 2 && w > 0.0f && h > 0.0f) ? w / h : 16.0f / 9.0f;
                }
                v.wideAspect = aspect;
            }
            {
                const char *a = std::getenv("VENDETTA_ASPECT");
                v.stretch = a && std::string(a) == "fill";
            }
            {
                if (const char *blur = std::getenv("TEK_BLUR_SIDES"); blur && *blur == '0')
                    v.blurSides = false;
                const char *hz = std::getenv("TEK_VBLANK_HZ");
                const int clock = hz ? std::atoi(hz) : 60;
                v.clockHz = (clock >= 30 && clock <= 240) ? clock : 60;
                if (const char *a = std::getenv("TEK_ACHIEVEMENT_SOUND"))
                    v.achievementSound = std::strcmp(a, "chime") == 0 ? 1 : (a[0] == '0' || std::strcmp(a, "off") == 0) ? 2 : 0;
                const char *f = std::getenv("TEK_PICTURE_FILTER");
                const int n = f ? std::atoi(f) : 0;
                v.pictureFilter = (n >= 0 && n <= 4) ? n : 0;
            }
            v.hudInset = static_cast<int>(envFloat("TEK_HUD_INSET", 0.0f, 0.0f, 100.0f));
            v.hudScale = static_cast<int>(envFloat("TEK_HUD_SCALE", 100.0f, 50.0f, 150.0f));
            v.hudOpacity = static_cast<int>(envFloat("TEK_HUD_OPACITY", 100.0f, 20.0f, 100.0f));
            {
                const char *hud = std::getenv("TEK_HUD");
                v.hudVisible = !(hud && hud[0] == '0');
                const char *key = std::getenv("TEK_SCREENSHOT_KEY");
                v.screenshotKey = !(key && key[0] == '0');
            }
            v.aimHold = envOn("TEK_AIM_HOLD");
            {
                const char *kb = std::getenv("VENDETTA_KEYBOARD");
                const int player = (kb && *kb) ? std::atoi(kb) : 1;
                v.keyboardPlayer = (player >= 0 && player <= 4) ? player : 0;
                const char *look = std::getenv("TEK_MOUSE_LOOK");
                v.mouseLookStick = look && std::strcmp(look, "stick") == 0;
            }
            {
                const char *ll = std::getenv("TEK_LOW_LATENCY");
                v.lowLatency = !(ll && ll[0] == '0'); // on by default (TeK, Dec 5)
            }
            v.mouseSens = envFloat("TEK_MOUSE_SENS", 1.25f, 0.05f, 20.0f);
            v.aimSens = envFloat("TEK_MOUSE_AIM_SENS", 0.6f, 0.05f, 5.0f);
            v.invertY = envOn("TEK_MOUSE_INVERT");
            v.muteInBackground = envOn("TEK_MUTE_IN_BACKGROUND");
            v.pauseInBackground = envOn("TEK_PAUSE_IN_BACKGROUND");
            {
                const char *pc = std::getenv("TEK_PC_WORDS");
                v.pcWords = !(pc && pc[0] == '0');
            }
            {
                const char *icons = std::getenv("TEK_PAD_ICONS");
                const std::string mode = icons ? upper(icons) : std::string();
                v.padIcons = mode == "XBOX" ? 1 : mode == "PLAYSTATION" ? 2 : 0;
            }
            {
                const char *cv = std::getenv("TEK_CONTENT_VERSION");
                const std::string version = cv ? upper(cv) : std::string();
                v.contentVersion = version == "ORIGINAL" ? 2 : version == "STANDARD" ? 1 : 0;
                v.unlockExtras = envOn("TEK_UNLOCK_EXTRAS");
            }
            {
                std::lock_guard<std::mutex> lock(g_bindMutex);
                for (const char *action : kActions)
                {
                    const std::string env = std::string("TEK_BIND_") + action;
                    if (const char *text = std::getenv(env.c_str()))
                        g_bindings[action] = text;
                }
                // v1.0.11 item 20: controller buttons, TEK_BIND_PAD_<BUTTON> (ps2_pad.cpp, tek_pad_map)
                for (const char *button : {"UP", "DOWN", "RIGHT", "LEFT", "CROSS", "SQUARE", "TRIANGLE", "CIRCLE", "L1", "L2",
                                           "L3", "R1", "R2", "R3"})
                {
                    const std::string name = std::string("PAD_") + button;
                    if (const char *text = std::getenv(("TEK_BIND_" + name).c_str()))
                        g_bindings[name] = text;
                }
            }
            startToggleTest(v);
            startLookSwitchTest(v);
            return v;
        }
    }

    Values &values()
    {
        static Values &v = make();
        return v;
    }

    bool isPlayStationName(const char *name)
    {
        if (!name || !*name)
            return false;
        const std::string n = upper(name);
        for (const char *word : {"PS3", "PS4", "PS5", "DUALSHOCK", "DUALSENSE", "PLAYSTATION", "SONY"})
            if (n.find(word) != std::string::npos)
                return true;
        // SDL's / GLFW's name for a DualShock 4 or DualSense over Bluetooth / USB without Sony's driver
        return n == "WIRELESS CONTROLLER";
    }

    std::string binding(const char *action)
    {
        values();
        std::lock_guard<std::mutex> lock(g_bindMutex);
        const auto it = g_bindings.find(upper(action));
        return it == g_bindings.end() ? std::string() : it->second;
    }

    void setBinding(const char *action, const std::string &text)
    {
        values();
        {
            std::lock_guard<std::mutex> lock(g_bindMutex);
            if (text.empty())
                g_bindings.erase(upper(action));
            else
                g_bindings[upper(action)] = text;
        }
        values().bindingsGeneration.fetch_add(1, std::memory_order_release);
    }

    std::atomic<bool> &menuOpen()
    {
        static std::atomic<bool> open{false};
        return open;
    }

    std::atomic<bool> &backgroundPaused()
    {
        static std::atomic<bool> paused{false};
        return paused;
    }

    std::atomic<bool> &choiceOpen()
    {
        static std::atomic<bool> open{false};
        return open;
    }
}
