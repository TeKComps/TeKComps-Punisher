#include "runtime/tek_restart.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cwchar>
#endif

namespace tek_restart
{
    namespace
    {
        std::atomic<bool> s_wanted{false};
#if defined(_WIN32)
        std::vector<wchar_t> s_env;
        std::wstring s_cwd, s_cmd;
#endif
    }

    void remember()
    {
#if defined(_WIN32)
        if (wchar_t *e = GetEnvironmentStringsW())
        {
            for (const wchar_t *p = e; *p; p += std::wcslen(p) + 1)
                if (_wcsnicmp(p, L"TEK_APPLY_PRESET=", 17) != 0 && // written to settings.toml already: not a second time
                    _wcsnicmp(p, L"TEK_TEST_RESTART_AFTER=", 23) != 0 && // the test: once
                    // the launcher's graphics card screen: answered before any restart can happen
                    _wcsnicmp(p, L"TEK_GPU_ASK=", 12) != 0 && _wcsnicmp(p, L"TEK_GPU_REMEMBER=", 17) != 0 &&
                    _wcsnicmp(p, L"TEK_GPU_ID=", 11) != 0)
                    s_env.insert(s_env.end(), p, p + std::wcslen(p) + 1);
            s_env.push_back(0);
            FreeEnvironmentStringsW(e);
        }
        wchar_t dir[MAX_PATH * 2];
        const DWORD n = GetCurrentDirectoryW(MAX_PATH * 2, dir);
        s_cwd.assign(dir, n < MAX_PATH * 2 ? n : 0);
        s_cmd = GetCommandLineW();
#endif
    }

    void request()
    {
        if (!s_wanted.exchange(true))
            std::fprintf(stderr, "[restart] Restart now: the game ends and starts again\n");
    }

    bool requested() { return s_wanted.load(std::memory_order_relaxed); }

    void testTick(double secondsRunning)
    {
        static const double after = []
        {
            const char *v = std::getenv("TEK_TEST_RESTART_AFTER");
            return v ? std::atof(v) : -1.0;
        }();
        if (after > 0.0 && secondsRunning >= after && !s_wanted)
        {
            std::fprintf(stderr, "[restart] test: Restart now after %.0f s (TEK_TEST_RESTART_AFTER)\n", after);
            request();
        }
    }

    unsigned finish()
    {
        if (!s_wanted)
            return 0;
#if defined(_WIN32)
        if (const char *l = std::getenv("TEK_LAUNCHER_RESTART"); l && *l == '1')
        {
            std::fprintf(stderr, "[restart] the launcher starts the game again\n");
            return kExitCode;
        }
        if (s_env.empty())
            return 0;
        wchar_t exe[MAX_PATH * 2];
        GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
        std::vector<wchar_t> cmd(s_cmd.begin(), s_cmd.end());
        cmd.push_back(0);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        GetStartupInfoW(&si);
        si.lpReserved = nullptr;
        si.cbReserved2 = 0;
        si.lpReserved2 = nullptr;
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(exe, cmd.data(), nullptr, nullptr, (si.dwFlags & STARTF_USESTDHANDLES) != 0, CREATE_UNICODE_ENVIRONMENT,
                           s_env.data(), s_cwd.empty() ? nullptr : s_cwd.c_str(), &si, &pi))
        {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            std::fprintf(stderr, "[restart] the game started itself again\n");
        }
        else
            std::fprintf(stderr, "[restart] could not start again (Windows error %lu)\n", GetLastError());
#endif
        return 0;
    }
}
