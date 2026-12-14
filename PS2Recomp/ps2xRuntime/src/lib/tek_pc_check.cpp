// TeKComps (v1.0.6, Dec 10, 2026): what the game knows about the player's PC (tek_pc_check.h). Written after three
// RTX 4090 players reported "graphical glitches" with logs that showed no error at all: the next report has to say
// which graphics card the game really used, its driver, the screens, what is hooked into the game, and a minidump if
// it crashes.
#include "runtime/tek_pc_check.h"
#include "runtime/tek_version.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dxgi1_6.h>
#include <dbghelp.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cwctype>
#include <filesystem>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif

namespace tek_pc
{
    namespace
    {
        std::string narrow(const std::wstring &w)
        {
            const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
            std::string s(n > 0 ? n : 0, '\0');
            if (n > 0)
                WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
            return s;
        }

        std::wstring lowerW(std::wstring s)
        {
            for (auto &c : s)
                c = static_cast<wchar_t>(std::towlower(c));
            return s;
        }

        std::filesystem::path exeFolder()
        {
            wchar_t buf[32768];
            const DWORD n = GetModuleFileNameW(nullptr, buf, 32768);
            return n ? std::filesystem::path(std::wstring(buf, n)).parent_path() : std::filesystem::current_path();
        }

        // where the game logs go (main.cpp sendUnseenOutputToLogs): an install's recompdata\logs, else logs\ beside it
        std::filesystem::path logsFolder()
        {
            std::error_code ec;
            const std::filesystem::path dir = exeFolder();
            if (std::filesystem::exists(dir.parent_path() / "setup", ec) && std::filesystem::exists(dir.parent_path() / "logs", ec))
                return dir.parent_path() / "logs";
            return dir / "logs";
        }

        // Windows' driver version from the registry, for the display device with this name (the launcher does the same)
        std::string registryDriver(const std::wstring &adapterName)
        {
            DISPLAY_DEVICEW dd{};
            dd.cb = sizeof(dd);
            for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i, dd = DISPLAY_DEVICEW{}, dd.cb = sizeof(dd))
            {
                if (adapterName != dd.DeviceString)
                    continue;
                std::wstring key = dd.DeviceKey;
                const std::wstring prefix = L"\\Registry\\Machine\\";
                if (key.size() <= prefix.size() || _wcsnicmp(key.c_str(), prefix.c_str(), prefix.size()) != 0)
                    continue;
                wchar_t buf[256];
                DWORD size = sizeof(buf);
                if (RegGetValueW(HKEY_LOCAL_MACHINE, key.substr(prefix.size()).c_str(), L"DriverVersion", RRF_RT_REG_SZ, nullptr,
                                 buf, &size) == ERROR_SUCCESS)
                    return narrow(buf);
            }
            return std::string();
        }

        struct Adapter
        {
            Gpu gpu;
            bool software = false;
            std::vector<std::string> screens; // "\\.\DISPLAY2 2560x1440, HDR on (1000 nits)"
        };

        using CreateFactory1Fn = HRESULT(WINAPI *)(REFIID, void **);

        // a screen's scaling from its DPI (96 = 100%); 100 when Windows doesn't say (older Windows)
        unsigned monitorScaling(HMONITOR monitor)
        {
            using GetDpiForMonitorFn = HRESULT(WINAPI *)(HMONITOR, int, UINT *, UINT *);
            static const auto fn = []
            {
                HMODULE shcore = LoadLibraryW(L"shcore.dll");
                return shcore ? reinterpret_cast<GetDpiForMonitorFn>(reinterpret_cast<void *>(GetProcAddress(shcore, "GetDpiForMonitor")))
                              : nullptr;
            }();
            UINT x = 96, y = 96;
            if (!fn || !monitor || FAILED(fn(monitor, 0 /*MDT_EFFECTIVE_DPI*/, &x, &y)) || x == 0u)
                return 100u;
            return (x * 100u + 48u) / 96u;
        }

        std::vector<Adapter> listAdapters()
        {
            std::vector<Adapter> out;
            HMODULE dll = LoadLibraryW(L"dxgi.dll");
            auto create = dll ? reinterpret_cast<CreateFactory1Fn>(reinterpret_cast<void *>(GetProcAddress(dll, "CreateDXGIFactory1")))
                              : nullptr;
            IDXGIFactory1 *factory = nullptr;
            if (!create || FAILED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory))) || !factory)
                return out;
            IDXGIAdapter1 *a = nullptr;
            for (UINT i = 0; factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i)
            {
                DXGI_ADAPTER_DESC1 d{};
                a->GetDesc1(&d);
                Adapter ad;
                ad.gpu.vendor = d.VendorId;
                ad.gpu.device = d.DeviceId;
                ad.gpu.name = narrow(d.Description);
                ad.gpu.vramMB = static_cast<unsigned long long>(d.DedicatedVideoMemory) >> 20;
                ad.software = (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 || d.VendorId == 0x1414; // Microsoft Basic Render
                LARGE_INTEGER umd{};
                if (SUCCEEDED(a->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd)))
                {
                    char v[64];
                    std::snprintf(v, sizeof(v), "%u.%u.%u.%u", HIWORD(umd.HighPart), LOWORD(umd.HighPart), HIWORD(umd.LowPart),
                                  LOWORD(umd.LowPart));
                    ad.gpu.driver = v;
                }
                else
                    ad.gpu.driver = registryDriver(d.Description);
                IDXGIOutput *o = nullptr;
                for (UINT k = 0; a->EnumOutputs(k, &o) != DXGI_ERROR_NOT_FOUND; ++k)
                {
                    DXGI_OUTPUT_DESC od{};
                    o->GetDesc(&od);
                    char line[256];
                    const RECT &r = od.DesktopCoordinates;
                    // Dec 14 (v1.0.10): the check runs before the game is scaling-aware, so with Windows scaling at
                    // 150% these coordinates were 1280x720 on a 1920x1080 screen. The screen's real mode comes from
                    // EnumDisplaySettings; the scaling is real size / these coordinates (or the screen's DPI).
                    const long logicalW = r.right - r.left, logicalH = r.bottom - r.top;
                    DEVMODEW dm{};
                    dm.dmSize = sizeof(dm);
                    if (EnumDisplaySettingsW(od.DeviceName, ENUM_CURRENT_SETTINGS, &dm) && dm.dmPelsWidth > 0u && logicalW > 0)
                    {
                        unsigned scaling = static_cast<unsigned>((dm.dmPelsWidth * 100u + static_cast<unsigned long>(logicalW) / 2u) /
                                                                 static_cast<unsigned long>(logicalW));
                        if (scaling <= 101u)
                            scaling = monitorScaling(od.Monitor);
                        std::snprintf(line, sizeof(line), "%s %lux%lu at %lu Hz, Windows scaling %u%%", narrow(od.DeviceName).c_str(),
                                      dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency, scaling);
                    }
                    else
                        std::snprintf(line, sizeof(line), "%s %ldx%ld", narrow(od.DeviceName).c_str(), logicalW, logicalH);
                    std::string s = line;
                    IDXGIOutput6 *o6 = nullptr;
                    if (SUCCEEDED(o->QueryInterface(__uuidof(IDXGIOutput6), reinterpret_cast<void **>(&o6))) && o6)
                    {
                        DXGI_OUTPUT_DESC1 d1{};
                        if (SUCCEEDED(o6->GetDesc1(&d1)))
                        {
                            const bool hdr = d1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                            std::snprintf(line, sizeof(line), ", HDR %s, %u bits", hdr ? "ON" : "off", d1.BitsPerColor);
                            s += line;
                        }
                        o6->Release();
                    }
                    ad.screens.push_back(s);
                    o->Release();
                }
                // Dec 14 (v1.0.10): Windows can list one graphics card twice (the Radeon 890M handheld: once with its
                // screen, once without): one line per card, with the screens of both
                bool merged = false;
                for (Adapter &seen : out)
                    if (seen.gpu.vendor == ad.gpu.vendor && seen.gpu.device == ad.gpu.device && seen.gpu.name == ad.gpu.name &&
                        seen.software == ad.software)
                    {
                        seen.screens.insert(seen.screens.end(), ad.screens.begin(), ad.screens.end());
                        merged = true;
                        break;
                    }
                if (!merged)
                    out.push_back(ad);
                a->Release();
            }
            factory->Release();
            return out;
        }

        const std::vector<Adapter> &adapters()
        {
            static const std::vector<Adapter> list = listAdapters();
            return list;
        }

        // the NVIDIA number in Windows' driver version: 32.0.16.2101 -> 621.01
        std::string nvidiaNumber(const std::string &driver)
        {
            std::string digits;
            for (char c : driver)
                if (c >= '0' && c <= '9')
                    digits += c;
            if (digits.size() < 5)
                return std::string();
            const std::string last = digits.substr(digits.size() - 5);
            return last.substr(0, 3) + "." + last.substr(3);
        }

        std::string gpuLine(const Gpu &g)
        {
            char buf[512];
            std::snprintf(buf, sizeof(buf), "%s (%s %04x:%04x), %llu MB video memory, driver %s", g.name.c_str(), vendorName(g.vendor),
                          g.vendor, g.device, g.vramMB, g.driver.empty() ? "unknown" : g.driver.c_str());
            std::string s = buf;
            if (g.vendor == 0x10DE && !nvidiaNumber(g.driver).empty())
                s += " (NVIDIA " + nvidiaNumber(g.driver) + ")";
            if (g.fake)
                s += " [TEST: TEK_TEST_GPU]";
            return s;
        }

        // ---- CPU features ------------------------------------------------------------------------------------------
        void cpuid(unsigned r[4], unsigned leaf, unsigned sub)
        {
#if defined(_MSC_VER)
            int x[4];
            __cpuidex(x, static_cast<int>(leaf), static_cast<int>(sub));
            for (int i = 0; i < 4; ++i)
                r[i] = static_cast<unsigned>(x[i]);
#else
            __cpuid_count(leaf, sub, r[0], r[1], r[2], r[3]);
#endif
        }
        unsigned long long xgetbv0()
        {
#if defined(_MSC_VER)
            return _xgetbv(0);
#else
            unsigned lo = 0, hi = 0;
            __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
            return (static_cast<unsigned long long>(hi) << 32) | lo;
#endif
        }
        std::string cpuFeatures(bool &avx2)
        {
            unsigned r[4] = {};
            cpuid(r, 0, 0);
            const unsigned maxLeaf = r[0];
            cpuid(r, 1, 0);
            const bool sse41 = (r[2] >> 19) & 1, sse42 = (r[2] >> 20) & 1, osxsave = (r[2] >> 27) & 1, avxBit = (r[2] >> 28) & 1;
            const bool osAvx = osxsave && (xgetbv0() & 6) == 6;
            const bool avx = avxBit && osAvx;
            avx2 = false;
            bool avx512 = false;
            if (maxLeaf >= 7)
            {
                cpuid(r, 7, 0);
                avx2 = avx && ((r[1] >> 5) & 1);
                avx512 = avx && ((r[1] >> 16) & 1) && osxsave && (xgetbv0() & 0xE6) == 0xE6;
            }
            std::string s;
            s += sse41 ? "SSE4.1 " : "no-SSE4.1 ";
            s += sse42 ? "SSE4.2 " : "no-SSE4.2 ";
            s += avx ? "AVX " : "no-AVX ";
            s += avx2 ? "AVX2" : "no-AVX2";
            if (avx512)
                s += " AVX-512";
            return s;
        }

        bool canWrite(const std::filesystem::path &dir, DWORD &err)
        {
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            const std::filesystem::path probe = dir / ".tek-write-test";
            HANDLE f = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
            if (f == INVALID_HANDLE_VALUE)
            {
                err = GetLastError();
                return false;
            }
            DWORD n = 0;
            const bool ok = WriteFile(f, "ok", 2, &n, nullptr) && n == 2;
            err = ok ? 0 : GetLastError();
            CloseHandle(f);
            return ok;
        }

        // ---- programs hooked into the game (overlays, recorders, injectors) -----------------------------------------
        struct Known
        {
            const wchar_t *part; // part of the DLL's file name, lower case
            const char *what;
        };
        const Known kKnown[] = {
            {L"rtsshooks", "RivaTuner / MSI Afterburner overlay"},
            {L"gameoverlayrenderer", "Steam overlay"},
            {L"discordhook", "Discord overlay"},
            {L"graphics-hook", "OBS game capture"},
            {L"nvspcap", "NVIDIA overlay / ShadowPlay recording"},
            {L"reshade", "ReShade"},
            {L"eosovh", "Epic Games overlay"},
            {L"specialk", "Special K"},
            {L"bdcam", "Bandicam"},
            {L"fraps", "Fraps"},
            {L"xsplit", "XSplit"},
            {L"overwolf", "Overwolf"},
            {L"medal", "Medal.tv"},
        };

        std::mutex g_hookLock;
        std::set<std::wstring> g_hooksSeen;

        // DLLs loaded into the game that are known overlays, or that come from neither Windows nor the game's folder
        void logHookedPrograms(const char *when)
        {
            wchar_t win[MAX_PATH] = {};
            GetWindowsDirectoryW(win, MAX_PATH);
            const std::wstring winDir = lowerW(win) + L"\\";
            const std::wstring gameDir = lowerW(exeFolder().wstring()) + L"\\";
            HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, 0);
            if (snap == INVALID_HANDLE_VALUE)
                return;
            std::vector<std::string> known, other;
            MODULEENTRY32W me{};
            me.dwSize = sizeof(me);
            std::lock_guard<std::mutex> lock(g_hookLock);
            for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me))
            {
                const std::wstring path = lowerW(me.szExePath), name = lowerW(me.szModule);
                if (!g_hooksSeen.insert(path).second)
                    continue;
                const Known *hit = nullptr;
                for (const Known &k : kKnown)
                    if (name.find(k.part) != std::wstring::npos)
                        hit = &k;
                // ReShade often loads as dxgi.dll / d3d11.dll from the game's own folder
                const bool shim = path.rfind(gameDir, 0) == 0 &&
                                  (name == L"dxgi.dll" || name == L"d3d11.dll" || name == L"opengl32.dll" || name == L"vulkan-1.dll");
                if (hit)
                    known.push_back(narrow(me.szModule) + " (" + hit->what + ")");
                else if (shim)
                    known.push_back(narrow(me.szModule) + " in the game folder (a graphics mod such as ReShade?)");
                else if (path.rfind(winDir, 0) != 0 && path.rfind(gameDir, 0) != 0)
                    other.push_back(narrow(me.szExePath));
            }
            CloseHandle(snap);
            for (const auto &k : known)
                std::fprintf(stderr, "[pc] hooked into the game (%s): %s\n", when, k.c_str());
            size_t shown = 0;
            for (const auto &o : other)
                if (shown++ < 16)
                    std::fprintf(stderr, "[pc] other DLL loaded (%s): %s\n", when, o.c_str());
            if (other.size() > 16)
                std::fprintf(stderr, "[pc] ... and %zu more DLLs from other folders\n", other.size() - 16);
            if (!known.empty())
                std::fprintf(stderr, "[pc] note: if the picture glitches or the game crashes, try once with these overlays off\n");
        }

        // ---- crash catcher -------------------------------------------------------------------------------------------
        wchar_t g_crashDir[32768] = {};
        std::atomic<bool> g_dumped{false};

        void pruneOldDumps(const std::filesystem::path &dir)
        {
            std::vector<std::wstring> dumps;
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW((dir / L"crash-*.dmp").c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE)
                return;
            do
                dumps.push_back(fd.cFileName);
            while (FindNextFileW(h, &fd));
            FindClose(h);
            std::sort(dumps.begin(), dumps.end());
            for (size_t i = 0; i + 4 < dumps.size(); ++i) // the newest 4 stay, so 5 with the next crash
            {
                DeleteFileW((dir / dumps[i]).c_str());
                std::wstring txt = dumps[i];
                txt.replace(txt.size() - 4, 4, L".txt");
                DeleteFileW((dir / txt).c_str());
            }
        }
    }

    const char *vendorName(unsigned vendor)
    {
        switch (vendor)
        {
        case 0x1002: return "AMD";
        case 0x10DE: return "NVIDIA";
        case 0x8086: return "Intel";
        case 0x1414: return "Microsoft";
        case 0x5143: return "Qualcomm";
        default: return "unknown vendor";
        }
    }

    const Gpu &mainGpu()
    {
        static const Gpu g = []
        {
            Gpu x;
            if (const char *t = std::getenv("TEK_TEST_GPU"); t && *t)
            {
                unsigned v = 0, d = 0;
                char drv[64] = {};
                if (std::sscanf(t, "%x:%x:%63s", &v, &d, drv) >= 2)
                {
                    x.vendor = v;
                    x.device = d;
                    x.driver = drv;
                    x.name = std::string("test card (") + vendorName(v) + ")";
                    x.vramMB = 24576;
                    x.fake = true;
                    return x;
                }
            }
            // adapter 0: the one PCSX2 uses when no adapter is named (RRV_PCSX2_GS_ADAPTER, never set by us)
            for (const Adapter &a : adapters())
                if (!a.software)
                    return a.gpu;
            return adapters().empty() ? x : adapters().front().gpu;
        }();
        return g;
    }

    bool isAmd() { return mainGpu().vendor == 0x1002; }

    // v1.0.6 (NVIDIA glitch study, hub note "Punisher - NVIDIA glitch study"): NVIDIA's 621.01 (Oct 21, 2026, the first
    // R620 driver) had reported black screens, flicker and line artifacts; NVIDIA's hotfix 621.12 is reported to fix
    // them. Players on 621.01 - 621.11 are told to update (log and the graphics card screen).
    std::string driverWarning()
    {
        const Gpu &g = mainGpu();
        if (g.vendor != 0x10DE)
            return std::string();
        const std::string n = nvidiaNumber(g.driver);
        if (n.empty())
            return std::string();
        const double v = std::atof(n.c_str());
        if (v >= 621.005 && v < 621.115)
            return "NVIDIA driver " + n + " has reported picture problems (black screens, flicker, lines); NVIDIA's hotfix "
                   "621.12 and newer drivers fix them: please update your graphics driver";
        // v1.0.8 (RTX 3070 test, Dec 10): 616.92 / 617.42 lose the graphics card in some Vulkan compute work (nvlddmkm
        // event 153, "device lost"; NVIDIA dev forum, NVIDIA bug 6822663, fix "for a future driver"). The HD step's
        // Real-ESRGAN hit it 3 of 3 times on 617.42 and made wrong HD pictures.
        if (v >= 616.0 && v < 621.0)
            return "NVIDIA driver " + n + " has a known bug that can crash the HD texture step and make wrong HD pictures "
                   "(\"device lost\"): please update your graphics driver, then build the HD textures again";
        return std::string();
    }

    void logStartupCheck()
    {
        static bool done = false;
        if (done)
            return;
        done = true;
        std::vector<std::string> warnings;
        std::fprintf(stderr, "[pc] start-up check, %s\n", tek_version::kVersion);
        const Gpu &main = mainGpu();
        // every graphics card, the one used first
        int hardware = 0;
        bool otherNvidia = false, otherAmd = false;
        for (const Adapter &a : adapters())
        {
            if (a.software)
                continue;
            ++hardware;
            const bool used = !main.fake && a.gpu.vendor == main.vendor && a.gpu.device == main.device && a.gpu.name == main.name;
            std::fprintf(stderr, "[pc] graphics%s: %s\n", used ? " (the game uses this one)" : "", gpuLine(a.gpu).c_str());
            for (const auto &s : a.screens)
                std::fprintf(stderr, "[pc]   screen %s\n", s.c_str());
            if (!used && a.gpu.vendor == 0x10DE)
                otherNvidia = true;
            if (!used && a.gpu.vendor == 0x1002)
                otherAmd = true;
        }
        if (main.fake)
            std::fprintf(stderr, "[pc] graphics (the game acts as if it used this one): %s\n", gpuLine(main).c_str());
        if (const std::string d = driverWarning(); !d.empty())
            warnings.push_back(d);
        if (hardware == 0)
            warnings.push_back("no graphics card found through DirectX (only Microsoft's software one): update the graphics driver");
        // laptops with two graphics cards: Windows may give the game the weaker one
        if (hardware > 1 && main.vendor == 0x8086 && (otherNvidia || otherAmd))
            warnings.push_back(std::string("the game runs on the Intel graphics, not the ") + (otherNvidia ? "NVIDIA" : "AMD") +
                               " card: Windows Settings > System > Display > Graphics > TeKComps Punisher > High performance");
        // rough guide: PCSX2 at Nx keeps several pictures of (640*N)x(448*N) plus the HD textures
        int scale = 3;
        if (const char *s = std::getenv("TEK_PCSX2_SCALE"); s && *s)
            scale = std::clamp(std::atoi(s), 1, 8);
        if (main.vramMB > 0 && main.vramMB < 512ull * static_cast<unsigned>(scale))
            warnings.push_back("only " + std::to_string(main.vramMB) + " MB of video memory for " + std::to_string(scale) +
                               "x internal resolution: 3x or less is safer");

        // CPU
        bool avx2 = false;
        const std::string features = cpuFeatures(avx2);
        SYSTEM_INFO si{};
        GetNativeSystemInfo(&si);
        std::fprintf(stderr, "[pc] CPU: %u threads, %s\n", static_cast<unsigned>(si.dwNumberOfProcessors), features.c_str());
        if (si.dwNumberOfProcessors < 4)
            warnings.push_back("fewer than 4 CPU threads: the game needs about 3 busy ones");

        // memory
        MEMORYSTATUSEX ms{};
        ms.dwLength = sizeof(ms);
        if (GlobalMemoryStatusEx(&ms))
        {
            std::fprintf(stderr, "[pc] memory: %llu MB total, %llu MB free, page file limit %llu MB\n", ms.ullTotalPhys >> 20,
                         ms.ullAvailPhys >> 20, ms.ullTotalPageFile >> 20);
            if ((ms.ullAvailPhys >> 20) < 2048)
                warnings.push_back("less than 2 GB of memory free: close other programs");
        }

        // disk + folders
        const std::filesystem::path game = exeFolder(), logs = logsFolder();
        ULARGE_INTEGER freeBytes{};
        if (GetDiskFreeSpaceExW(game.c_str(), &freeBytes, nullptr, nullptr))
        {
            std::fprintf(stderr, "[pc] free disk space on the game's drive: %llu MB\n", freeBytes.QuadPart >> 20);
            if ((freeBytes.QuadPart >> 20) < 2048)
                warnings.push_back("less than 2 GB free on the game's drive (shader cache, HD pictures and logs need room)");
        }
        for (const auto &[label, dir] : {std::pair<const char *, std::filesystem::path>{"game folder", game},
                                         {"logs folder", logs},
                                         {"shader cache", game / "pcsx2-data" / "cache"}})
        {
            DWORD err = 0;
            const bool ok = canWrite(dir, err);
            std::fprintf(stderr, "[pc] %s: %s%s\n", label, narrow(dir.wstring()).c_str(),
                         ok ? " (writable)" : (" (CANNOT WRITE, Windows error " + std::to_string(err) + ")").c_str());
            if (!ok)
                warnings.push_back(std::string("the ") + label + " can't be written (Windows error " + std::to_string(err) +
                                   "): a protected folder, a full or read-only drive, or an antivirus");
        }

        // screen scaling, language
        {
            using GetDpiForSystemFn = UINT(WINAPI *)();
            auto dpiFn = reinterpret_cast<GetDpiForSystemFn>(reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForSystem")));
            const UINT dpi = dpiFn ? dpiFn() : 96;
            wchar_t loc[LOCALE_NAME_MAX_LENGTH] = {}, dec[8] = {};
            GetUserDefaultLocaleName(loc, LOCALE_NAME_MAX_LENGTH);
            GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SDECIMAL, dec, 8);
            // Dec 14: before the game is scaling-aware Windows answers 96 (100%) here; each screen line above has its own
            std::fprintf(stderr, "[pc] scaling (system, before the game window): %u%%, language %s, decimal mark \"%s\"\n",
                         dpi * 100 / 96, narrow(loc).c_str(), narrow(dec).c_str());
        }

        logHookedPrograms("at start");
        for (const auto &w : warnings)
            std::fprintf(stderr, "[pc] WARNING: %s\n", w.c_str());
        if (warnings.empty())
            std::fprintf(stderr, "[pc] no problems found\n");
        std::fflush(stderr);

        // overlays hook in when the game's window and picture appear: look again after 20 s
        std::thread([]
                    {
                        std::this_thread::sleep_for(std::chrono::seconds(20));
                        logHookedPrograms("after 20 s");
                    })
            .detach();
    }

    void installCrashCatcher()
    {
        static bool done = false;
        if (done)
            return;
        done = true;
        const std::filesystem::path dir = logsFolder();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        wcsncpy_s(g_crashDir, dir.c_str(), _TRUNCATE);
        pruneOldDumps(dir);
        // TEK_TEST_CRASH=<seconds>: crash on purpose after that long (tests of the crash catcher and safe mode)
        if (const char *t = std::getenv("TEK_TEST_CRASH"); t && *t && std::atof(t) > 0.0)
        {
            const double seconds = std::atof(t);
            std::fprintf(stderr, "[crash] TEST: crashing on purpose in %.0f s (TEK_TEST_CRASH)\n", seconds);
            std::thread([seconds]
                        {
                            std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<long long>(seconds * 1000.0)));
                            int *volatile p = nullptr;
                            *p = 1;
                        })
                .detach();
        }
    }

    void writeCrashDump(void *exceptionPointers)
    {
        if (g_dumped.exchange(true) || !g_crashDir[0])
            return;
        auto *ep = static_cast<EXCEPTION_POINTERS *>(exceptionPointers);
        SYSTEMTIME t;
        GetLocalTime(&t);
        wchar_t base[33000];
        swprintf(base, 33000, L"%ls\\crash-%04u-%02u-%02u-%02u%02u%02u", g_crashDir, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                 t.wSecond);
        const std::wstring dmp = std::wstring(base) + L".dmp", txt = std::wstring(base) + L".txt";
        HANDLE f = CreateFileW(dmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        bool ok = false;
        LARGE_INTEGER size{};
        if (f != INVALID_HANDLE_VALUE)
        {
            MINIDUMP_EXCEPTION_INFORMATION mei{};
            mei.ThreadId = GetCurrentThreadId();
            mei.ExceptionPointers = ep;
            mei.ClientPointers = FALSE;
            const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
            ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), f, type, ep ? &mei : nullptr, nullptr, nullptr) != FALSE;
            GetFileSizeEx(f, &size);
            CloseHandle(f);
            if (!ok)
                DeleteFileW(dmp.c_str());
        }
        // the crash in a few lines, for a player to paste
        char where[600] = "no module";
        unsigned long code = 0;
        unsigned long long addr = 0;
        if (ep && ep->ExceptionRecord)
        {
            code = ep->ExceptionRecord->ExceptionCode;
            addr = reinterpret_cast<unsigned long long>(ep->ExceptionRecord->ExceptionAddress);
            HMODULE m = nullptr;
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCWSTR>(ep->ExceptionRecord->ExceptionAddress), &m) && m)
            {
                wchar_t path[MAX_PATH] = {};
                GetModuleFileNameW(m, path, MAX_PATH);
                const wchar_t *slash = std::wcsrchr(path, L'\\');
                std::snprintf(where, sizeof(where), "%s+0x%llx", narrow(slash ? slash + 1 : path).c_str(),
                              addr - reinterpret_cast<unsigned long long>(m));
            }
        }
        HANDLE tf = CreateFileW(txt.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (tf != INVALID_HANDLE_VALUE)
        {
            char buf[2048];
            const int n = std::snprintf(buf, sizeof(buf),
                                        "TeKComps Punisher crash, %s\r\n%04u-%02u-%02u %02u:%02u:%02u\r\nexception 0x%08lx at %s\r\n"
                                        "graphics: %s\r\nminidump: %s\r\n",
                                        tek_version::kVersion, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, code, where,
                                        gpuLine(mainGpu()).c_str(), ok ? narrow(dmp).c_str() : "could not be written");
            DWORD w = 0;
            WriteFile(tf, buf, static_cast<DWORD>(n > 0 ? n : 0), &w, nullptr);
            CloseHandle(tf);
        }
        if (ok)
            std::fprintf(stderr, "[crash] minidump written: %s (%lld KB); send it with the log\n", narrow(dmp).c_str(),
                         static_cast<long long>(size.QuadPart >> 10));
        else
            std::fprintf(stderr, "[crash] the minidump could not be written (Windows error %lu)\n", GetLastError());
        std::fflush(stderr);
    }

    static std::atomic<bool> g_gameStopped{false};

    void noteGameStopped(const char *what)
    {
        if (g_gameStopped.exchange(true))
            return;
        std::fprintf(stderr, "[crash] the game stopped on an error: %s\n", what ? what : "unknown");
        if (!g_crashDir[0])
        {
            std::fflush(stderr);
            return;
        }
        SYSTEMTIME t;
        GetLocalTime(&t);
        wchar_t txt[33000];
        swprintf(txt, 33000, L"%ls\\crash-%04u-%02u-%02u-%02u%02u%02u.txt", g_crashDir, t.wYear, t.wMonth, t.wDay, t.wHour,
                 t.wMinute, t.wSecond);
        HANDLE tf = CreateFileW(txt, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (tf != INVALID_HANDLE_VALUE)
        {
            char buf[2048];
            const int n = std::snprintf(buf, sizeof(buf),
                                        "TeKComps Punisher stopped, %s\r\n%04u-%02u-%02u %02u:%02u:%02u\r\nthe game stopped on an error: "
                                        "%s\r\ngraphics: %s\r\nminidump: none (not a Windows crash; the game log has what led up to it)\r\n",
                                        tek_version::kVersion, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
                                        what ? what : "unknown", gpuLine(mainGpu()).c_str());
            DWORD w = 0;
            WriteFile(tf, buf, static_cast<DWORD>(n > 0 ? n : 0), &w, nullptr);
            CloseHandle(tf);
            std::fprintf(stderr, "[crash] crash note written: %s\n", narrow(txt).c_str());
        }
        std::fflush(stderr);
    }

    bool gameStopped() { return g_gameStopped.load(); }
}

#else // not Windows: nothing to check

namespace tek_pc
{
    const Gpu &mainGpu()
    {
        static const Gpu g;
        return g;
    }
    const char *vendorName(unsigned) { return "unknown vendor"; }
    bool isAmd() { return false; }
    void logStartupCheck() {}
    void installCrashCatcher() {}
    void writeCrashDump(void *) {}
    static bool g_gameStopped = false;
    void noteGameStopped(const char *) { g_gameStopped = true; }
    bool gameStopped() { return g_gameStopped; }
}

#endif
