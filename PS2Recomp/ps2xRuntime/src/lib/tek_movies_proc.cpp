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
#endif
