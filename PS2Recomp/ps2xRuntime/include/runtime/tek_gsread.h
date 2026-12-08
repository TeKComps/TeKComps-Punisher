// TeKComps debug: TEK_GSREAD_LOG=1 logs every way the game can read from the GS (light-flare hunt, Dec 5 2026):
// VIF1 DMA towards memory (CHCR.DIR = 0), TRXDIR = 1 (local -> host), sceGsExecStoreImage, VIF1 FIFO reads,
// SIGNAL / FINISH / LABEL writes and CSR reads. The first 300 lines, then every 60th per kind, and a count per kind
// every 5 s.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace tek_gsread
{
    enum Kind { Vif1ToMem, TrxDirRead, StoreImage, Vif1FifoRead, Signal, Finish, Label, CsrRead, KindCount };

    inline bool enabled()
    {
        static const bool on = [] { const char *e = std::getenv("TEK_GSREAD_LOG"); return e && *e == '1'; }();
        return on;
    }

    inline std::atomic<uint64_t> *counts()
    {
        static std::atomic<uint64_t> c[KindCount] = {};
        return c;
    }

    inline void summary()
    {
        static std::mutex m;
        static auto last = std::chrono::steady_clock::now();
        std::lock_guard<std::mutex> lock(m);
        const auto now = std::chrono::steady_clock::now();
        if (now - last < std::chrono::seconds(5))
            return;
        last = now;
        auto *c = counts();
        std::fprintf(stderr, "[gsread] totals: vif1->mem %llu, trxdir=1 %llu, storeimage %llu, vif1fifo-read %llu, signal %llu, finish %llu, label %llu, csr-read %llu\n",
                     (unsigned long long)c[Vif1ToMem].load(), (unsigned long long)c[TrxDirRead].load(),
                     (unsigned long long)c[StoreImage].load(), (unsigned long long)c[Vif1FifoRead].load(),
                     (unsigned long long)c[Signal].load(), (unsigned long long)c[Finish].load(),
                     (unsigned long long)c[Label].load(), (unsigned long long)c[CsrRead].load());
    }

    // counts the event; prints the line (printf-style) while fewer than 300 have been printed (CSR reads: counted only)
    inline void note(Kind kind, const char *fmt = nullptr, ...)
    {
        if (!enabled())
            return;
        const uint64_t n = counts()[kind].fetch_add(1u, std::memory_order_relaxed) + 1u;
        static std::atomic<int> printed{0};
        // the first 300 lines, then every 60th of each kind (about one a second for a once-a-frame event)
        if (fmt && (printed.fetch_add(1, std::memory_order_relaxed) < 300 || n % 60u == 0u))
        {
            char line[512];
            va_list ap;
            va_start(ap, fmt);
            std::vsnprintf(line, sizeof(line), fmt, ap);
            va_end(ap);
            std::fprintf(stderr, "[gsread] %s\n", line);
        }
        summary();
    }
}
