// TeKComps "Low latency": see include/runtime/tek_low_latency.h
#include "runtime/tek_low_latency.h"
#include "runtime/tek_live_settings.h"

#include <cstdint>
#include <cstdio>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace tek_lowlat
{
    namespace
    {
        using GLsyncT = void *;
        using FenceSyncFn = GLsyncT(APIENTRY *)(unsigned int condition, unsigned int flags);
        using ClientWaitSyncFn = unsigned int(APIENTRY *)(GLsyncT sync, unsigned int flags, uint64_t timeout);
        using DeleteSyncFn = void(APIENTRY *)(GLsyncT sync);
        constexpr unsigned int kSyncGpuCommandsComplete = 0x9117, kSyncFlushCommandsBit = 0x1;

        FenceSyncFn fenceSync = nullptr;
        ClientWaitSyncFn clientWaitSync = nullptr;
        DeleteSyncFn deleteSync = nullptr;
        GLsyncT pending = nullptr;
        int loaded = 0; // 0 = not tried, 1 = ready, -1 = not available

        bool load()
        {
            if (loaded == 0)
            {
                HMODULE gl = GetModuleHandleW(L"opengl32.dll");
                using GetProc = PROC(WINAPI *)(LPCSTR);
                auto wglGet = gl ? reinterpret_cast<GetProc>(GetProcAddress(gl, "wglGetProcAddress")) : nullptr;
                if (wglGet)
                {
                    fenceSync = reinterpret_cast<FenceSyncFn>(wglGet("glFenceSync"));
                    clientWaitSync = reinterpret_cast<ClientWaitSyncFn>(wglGet("glClientWaitSync"));
                    deleteSync = reinterpret_cast<DeleteSyncFn>(wglGet("glDeleteSync"));
                }
                loaded = (fenceSync && clientWaitSync && deleteSync) ? 1 : -1;
                std::fprintf(stderr, "[lowlatency] OpenGL window: %s\n",
                             loaded == 1 ? "at most 1 frame queued (GL fence) when on" : "GL sync objects not available, off");
            }
            return loaded == 1;
        }
    }

    void beforeDraw()
    {
        if (!pending)
            return;
        if (load())
        {
            // wait (up to 50 ms) until the graphics card has finished the last frame
            clientWaitSync(pending, kSyncFlushCommandsBit, 50ull * 1000ull * 1000ull);
            deleteSync(pending);
        }
        pending = nullptr;
    }

    void afterSwap()
    {
        if (!tek_live::values().lowLatency.load(std::memory_order_relaxed) || !load())
            return;
        if (pending)
            deleteSync(pending);
        pending = fenceSync(kSyncGpuCommandsComplete, 0);
    }
}
#else
namespace tek_lowlat
{
    void beforeDraw() {}
    void afterSwap() {}
}
#endif
