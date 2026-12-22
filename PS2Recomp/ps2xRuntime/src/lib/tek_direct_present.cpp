// TeKComps: direct present (see include/runtime/tek_direct_present.h).
#include "runtime/tek_direct_present.h"
#include "runtime/tek_live_settings.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace tek_direct
{
    namespace
    {
        std::mutex s_mutex;
        std::condition_variable s_cv;
        bool s_surfaceDone = false; // made, or given up
        void *s_hwnd = nullptr, *s_hinstance = nullptr;
        uint32_t s_width = 0, s_height = 0;
        bool s_resizePending = false;
        uint32_t s_resizeW = 0, s_resizeH = 0;
        std::function<void()> s_still;
        std::atomic<bool> s_active{false}, s_failed{false};
        std::atomic<uint64_t> s_presents{0};

#if defined(_WIN32)
        HWND s_child = nullptr;
        HWND s_parent = nullptr;
        RECT s_placed{};
        bool s_shown = true;

        LRESULT CALLBACK childProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
        {
            switch (msg)
            {
            case WM_NCHITTEST:
                return HTTRANSPARENT; // the mouse belongs to the game window (raylib reads it there)
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT:
                ValidateRect(hwnd, nullptr);
                return 0;
            case WM_SETCURSOR:
                return FALSE; // the parent's cursor (hidden while aiming)
            default:
                return DefWindowProcW(hwnd, msg, wp, lp);
            }
        }
#endif
    }

    bool wanted()
    {
        static const bool on = []
        {
            const char *e = std::getenv("TEK_DIRECT_PRESENT");
            return e && *e && *e != '0';
        }();
        return on;
    }

#if defined(_WIN32)
    namespace
    {
        // The window's screen's exact rate (59.94, not "59" or "60"); 0 = unknown
        double screenHz(HWND window)
        {
            MONITORINFOEXW info{};
            info.cbSize = sizeof(info);
            if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info))
                return 0.0;
            for (int tries = 0; tries < 3; ++tries) // (the list can grow between the two calls)
            {
                UINT32 paths = 0, modes = 0;
                if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &modes) != ERROR_SUCCESS)
                    break;
                std::vector<DISPLAYCONFIG_PATH_INFO> path(paths);
                std::vector<DISPLAYCONFIG_MODE_INFO> mode(modes);
                const LONG got = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, path.data(), &modes, mode.data(), nullptr);
                if (got == ERROR_INSUFFICIENT_BUFFER)
                    continue;
                if (got != ERROR_SUCCESS)
                    break;
                double slowest = 0.0; // a copied desktop has two screens: the slower one
                for (UINT32 i = 0; i < paths; ++i)
                {
                    DISPLAYCONFIG_SOURCE_DEVICE_NAME name{};
                    name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
                    name.header.size = sizeof(name);
                    name.header.adapterId = path[i].sourceInfo.adapterId;
                    name.header.id = path[i].sourceInfo.id;
                    if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS || std::wcscmp(name.viewGdiDeviceName, info.szDevice) != 0)
                        continue;
                    const DISPLAYCONFIG_RATIONAL &r = path[i].targetInfo.refreshRate;
                    const double hz = r.Denominator ? static_cast<double>(r.Numerator) / r.Denominator : 0.0;
                    if (hz > 1.0 && (slowest == 0.0 || hz < slowest))
                        slowest = hz;
                }
                if (slowest > 0.0)
                    return slowest;
                break;
            }
            DEVMODEW dm{};
            dm.dmSize = sizeof(dm);
            if (!EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &dm) || dm.dmDisplayFrequency <= 1)
                return 0.0;
            const DWORD whole = dm.dmDisplayFrequency; // (59 = 59.94, cut to a whole number)
            return whole == 59 ? 59.94 : whole == 119 ? 119.88 : static_cast<double>(whole);
        }
    }
#endif

#if defined(_WIN32)
    namespace
    {
        HMONITOR s_fitted = nullptr; // the screen the clock was fitted to; null = PCSX2 doesn't wait for one
        // the shortest vblank a screen keeps up with: a hair (0.03%) longer than its own
        int screenMin(double hz) { return hz > 0.0 ? static_cast<int>(std::ceil(1000000.0 / hz * 1.0003)) : 0; }
        double fitHz(HWND window)
        {
            const char *say = std::getenv("TEK_SCREEN_HZ"); // tests: the rate to act on, e.g. 59.94 on a faster screen
            return say ? std::atof(say) : screenHz(window);
        }
    }
#endif

    void fitClock(void *parentHwnd)
    {
#if defined(_WIN32)
        const char *sync = std::getenv("RRV_PCSX2_GS_VSYNC");
        const char *off = std::getenv("TEK_VSYNC_FIT"); // tests: 0 = V-Sync as it is, whatever the screen
        if (!sync || std::strcmp(sync, "0") == 0 || (off && *off == '0'))
            return;
        tek_live::Values &live = tek_live::values();
        const int clock = live.clockHz.load(std::memory_order_relaxed);
        const HWND window = static_cast<HWND>(parentHwnd);
        const double hz = fitHz(window);
        // 50 Hz, 30 Hz: waiting for it would run the game in slow motion. A saved 120 Hz clock on a 60 Hz screen is no reason
        // to turn V-Sync off: the clock is held at the screen's rate (screenMinUs below), as when it's picked in F1.
        if (hz > 0.0 && hz < std::min(clock, 60) * 0.985)
        {
            _putenv_s("RRV_PCSX2_GS_VSYNC", "0");
            std::fprintf(stderr, "[direct] screen %.3f Hz is slower than the game (%d Hz): V-Sync off, or the game would run slow\n", hz, clock);
            return;
        }
        // A faster screen: the clock stays as it is. 59.94 or 60.000: a hair slower, or the pictures pile up to a few frames
        // of delay. And a faster clock picked in F1 later never goes past the screen.
        s_fitted = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        live.screenMinUs.store(screenMin(hz), std::memory_order_relaxed);
        std::fprintf(stderr, "[direct] screen %.3f Hz, game clock %d Hz: V-Sync on, the clock goes up to %.3f Hz\n", hz, clock, hz > 0.0 ? 1000000.0 / screenMin(hz) : 0.0);
#else
        (void)parentHwnd;
#endif
    }

    bool createSurface(void *parentHwnd)
    {
#if defined(_WIN32)
        HWND parent = static_cast<HWND>(parentHwnd);
        HWND child = nullptr;
        RECT client{};
        if (parent && GetClientRect(parent, &client))
        {
            HINSTANCE instance = GetModuleHandleW(nullptr);
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.style = CS_OWNDC;
            wc.lpfnWndProc = childProc;
            wc.hInstance = instance;
            wc.hCursor = nullptr;
            wc.lpszClassName = L"TeKCompsDirectPresent";
            RegisterClassExW(&wc); // (fails harmlessly when already registered)
            // the game window keeps its OpenGL drawing out of the child's area
            SetWindowLongPtrW(parent, GWL_STYLE, GetWindowLongPtrW(parent, GWL_STYLE) | WS_CLIPCHILDREN);
            const int w = std::max<LONG>(1, client.right - client.left), h = std::max<LONG>(1, client.bottom - client.top);
            // disabled: never takes the keyboard focus or the mouse from the game window
            child = CreateWindowExW(WS_EX_NOPARENTNOTIFY, wc.lpszClassName, L"", WS_CHILD | WS_VISIBLE | WS_DISABLED |
                                    WS_CLIPSIBLINGS, 0, 0, w, h, parent, nullptr, instance, nullptr);
            if (child)
            {
                s_child = child;
                s_parent = parent;
                s_placed = RECT{0, 0, w, h};
                s_shown = true;
                std::lock_guard<std::mutex> lock(s_mutex);
                s_hwnd = child;
                s_hinstance = instance;
                s_width = static_cast<uint32_t>(w);
                s_height = static_cast<uint32_t>(h);
                s_surfaceDone = true;
            }
        }
        std::fprintf(stderr, "[direct] surface %s\n", child ? "made (PCSX2 shows the picture in a child window)" : "NOT made: copy mode");
        if (!child)
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            s_surfaceDone = true;
        }
        s_cv.notify_all();
        return child != nullptr;
#else
        (void)parentHwnd;
        std::lock_guard<std::mutex> lock(s_mutex);
        s_surfaceDone = true;
        s_cv.notify_all();
        return false;
#endif
    }

    void place(float x, float y, float w, float h, float screenW, float screenH, bool show)
    {
#if defined(_WIN32)
        if (!s_child)
            return;
        if (s_failed.load(std::memory_order_relaxed))
        {
            destroySurface();
            return;
        }
        // the window went to another screen (F1, or dragged): PCSX2 waits for that one now
        if (s_fitted)
            if (const HMONITOR screen = MonitorFromWindow(s_parent, MONITOR_DEFAULTTONEAREST); screen != s_fitted)
            {
                s_fitted = screen;
                const double hz = fitHz(s_parent);
                tek_live::values().screenMinUs.store(screenMin(hz), std::memory_order_relaxed);
                std::fprintf(stderr, "[direct] now on a %.3f Hz screen: the clock goes up to %.3f Hz\n", hz, hz > 0.0 ? 1000000.0 / screenMin(hz) : 0.0);
            }
        RECT client{};
        GetClientRect(s_parent, &client);
        // raylib's screen and the client area can differ (DPI, a fullscreen switch in progress): scale to the client
        const double sx = screenW > 0.0f ? static_cast<double>(client.right) / screenW : 1.0;
        const double sy = screenH > 0.0f ? static_cast<double>(client.bottom) / screenH : 1.0;
        RECT r{static_cast<LONG>(std::lround(x * sx)), static_cast<LONG>(std::lround(y * sy)),
               static_cast<LONG>(std::lround((x + w) * sx)), static_cast<LONG>(std::lround((y + h) * sy))};
        if (r.right - r.left < 1)
            r.right = r.left + 1;
        if (r.bottom - r.top < 1)
            r.bottom = r.top + 1;
        if (r.left != s_placed.left || r.top != s_placed.top || r.right != s_placed.right || r.bottom != s_placed.bottom)
        {
            SetWindowPos(s_child, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            const bool sizeChanged = (r.right - r.left) != (s_placed.right - s_placed.left) ||
                                     (r.bottom - r.top) != (s_placed.bottom - s_placed.top);
            s_placed = r;
            if (sizeChanged)
            {
                std::lock_guard<std::mutex> lock(s_mutex);
                s_resizePending = true;
                s_resizeW = static_cast<uint32_t>(r.right - r.left);
                s_resizeH = static_cast<uint32_t>(r.bottom - r.top);
            }
            std::fprintf(stderr, "[direct] child at %ld,%ld %ldx%ld\n", r.left, r.top, r.right - r.left, r.bottom - r.top);
        }
        if (show != s_shown)
        {
            ShowWindow(s_child, show ? SW_SHOWNA : SW_HIDE);
            s_shown = show;
            std::fprintf(stderr, "[direct] child %s\n", show ? "shown" : "hidden (our menu / splash over a still picture)");
        }
#else
        (void)x; (void)y; (void)w; (void)h; (void)screenW; (void)screenH; (void)show;
#endif
    }

    void destroySurface()
    {
#if defined(_WIN32)
        if (s_child)
        {
            DestroyWindow(s_child);
            s_child = nullptr;
            std::fprintf(stderr, "[direct] child window removed\n");
        }
#endif
    }

    void requestStill()
    {
        std::function<void()> still;
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            still = s_still;
        }
        if (still)
            still();
    }

    bool waitSurface(void *&hwnd, void *&hinstance, uint32_t &width, uint32_t &height, uint32_t timeoutMs)
    {
        std::unique_lock<std::mutex> lock(s_mutex);
        s_cv.wait_for(lock, std::chrono::milliseconds(timeoutMs), [] { return s_surfaceDone; });
        if (!s_hwnd)
            return false;
        hwnd = s_hwnd;
        hinstance = s_hinstance;
        width = s_width;
        height = s_height;
        return true;
    }

    bool takeResize(uint32_t &width, uint32_t &height)
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (!s_resizePending)
            return false;
        s_resizePending = false;
        width = s_resizeW;
        height = s_resizeH;
        return true;
    }

    void setStillHandler(std::function<void()> handler)
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_still = std::move(handler);
    }

    void setActive(bool on) { s_active.store(on, std::memory_order_relaxed); }
    bool active() { return s_active.load(std::memory_order_relaxed); }
    void setFailed() { s_failed.store(true, std::memory_order_relaxed); }
    bool failed() { return s_failed.load(std::memory_order_relaxed); }
    void notePresent() { s_presents.fetch_add(1u, std::memory_order_relaxed); }
    uint64_t presents() { return s_presents.load(std::memory_order_relaxed); }
}
