// TeKComps: the process part of the HD movies (tek_movies.h): windows.h lives here, apart from raylib.
#include <string>
#include "runtime/tek_movies.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstring>
#include <cstdio>
#include <cwchar>
#include <vector>

namespace tek_movies_proc
{
    struct Proc
    {
        PROCESS_INFORMATION pi{};
        HANDLE out = nullptr;
    };

    Proc *start(const char *commandLine)
    {
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE readEnd = nullptr, writeEnd = nullptr;
        if (!CreatePipe(&readEnd, &writeEnd, &sa, 8u << 20))
            return nullptr;
        SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
        HANDLE nul = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        STARTUPINFOA si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = nul;
        si.hStdOutput = writeEnd;
        si.hStdError = nul;
        std::vector<char> cmd(commandLine, commandLine + std::strlen(commandLine) + 1);
        auto *p = new Proc();
        const BOOL ok = CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                                       nullptr, nullptr, &si, &p->pi);
        CloseHandle(writeEnd);
        if (nul && nul != INVALID_HANDLE_VALUE)
            CloseHandle(nul);
        if (!ok)
        {
            CloseHandle(readEnd);
            delete p;
            return nullptr;
        }
        p->out = readEnd;
        return p;
    }

    bool readExact(Proc *p, void *buf, unsigned long long n)
    {
        auto *dst = static_cast<char *>(buf);
        while (n > 0)
        {
            DWORD got = 0;
            const DWORD want = static_cast<DWORD>(n > (1u << 30) ? (1u << 30) : n);
            if (!ReadFile(p->out, dst, want, &got, nullptr) || got == 0)
                return false;
            dst += got;
            n -= got;
        }
        return true;
    }

    std::string readAllText(Proc *p)
    {
        std::string s;
        char b[4096];
        DWORD got = 0;
        while (ReadFile(p->out, b, sizeof(b), &got, nullptr) && got > 0)
            s.append(b, got);
        return s;
    }

    void stop(Proc *p)
    {
        if (!p)
            return;
        if (WaitForSingleObject(p->pi.hProcess, 0) == WAIT_TIMEOUT)
            TerminateProcess(p->pi.hProcess, 0);
        WaitForSingleObject(p->pi.hProcess, 2000);
        CloseHandle(p->out);
        CloseHandle(p->pi.hThread);
        CloseHandle(p->pi.hProcess);
        delete p;
    }
}

namespace tek_hd_later
{
    void afterExit()
    {
        const wchar_t *dump = _wgetenv(L"RRV_PCSX2_GS_TEXTURE_DUMP");
        const wchar_t *texDir = _wgetenv(L"RRV_PCSX2_GS_TEXTURES_DIR");
        if (!dump || dump[0] != L'1' || !texDir)
            return;
        // anything new saved this run? (0-byte files are the "already handled" marks hd-later.ps1 leaves)
        std::wstring pattern = std::wstring(texDir) + L"\\SLUS-20864\\dumps\\*.png";
        WIN32_FIND_DATAW fd{};
        HANDLE f = FindFirstFileW(pattern.c_str(), &fd);
        bool any = false;
        if (f != INVALID_HANDLE_VALUE)
        {
            do
                any = fd.nFileSizeLow != 0 || fd.nFileSizeHigh != 0;
            while (!any && FindNextFileW(f, &fd));
            FindClose(f);
        }
        if (!any)
            return;
        wchar_t exe[MAX_PATH * 2] = {};
        const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
        if (n == 0 || n >= MAX_PATH * 2)
            return;
        std::wstring dir(exe);
        dir.resize(dir.find_last_of(L"\\/") + 1);
        const std::wstring cmdFile = dir + L"hd-later.cmd";
        if (GetFileAttributesW(cmdFile.c_str()) == INVALID_FILE_ATTRIBUTES)
            return;
        std::wstring line = L"cmd.exe /d /c \"\"" + cmdFile + L"\"\"";
        std::vector<wchar_t> buf(line.begin(), line.end());
        buf.push_back(0);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        const DWORD flags = CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS | CREATE_NEW_PROCESS_GROUP;
        BOOL ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, flags | CREATE_BREAKAWAY_FROM_JOB, nullptr,
                                 dir.c_str(), &si, &pi);
        if (!ok) // a launcher's job may not allow leaving it: then the job decides
            ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, flags, nullptr, dir.c_str(), &si, &pi);
        if (ok)
        {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        std::fprintf(stderr, "[hd-later] new textures saved this run: %s the HD step (hd-later.cmd)\n",
                     ok ? "started" : "could not start");
    }
}
#else
namespace tek_movies_proc
{
    struct Proc
    {
    };
    Proc *start(const char *) { return nullptr; }
    bool readExact(Proc *, void *, unsigned long long) { return false; }
    std::string readAllText(Proc *) { return {}; }
    void stop(Proc *) {}
}
namespace tek_hd_later
{
    void afterExit() {}
}
#endif
