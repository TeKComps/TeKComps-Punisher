#pragma once

// TeKComps: TEK_FRAMELOG=<file.csv> — a timeline of what happens frame by frame, for finding stutter. One line per
// event: time (ms since the first event), kind, two numbers, and how long it took (ms). Kinds:
//   win        the window showed a picture: a = 1 new picture / 0 the same one again, b = ms since the last one (x1000)
//   flip       the game's display registers changed (a new game frame), a = vblank tick
//   vblank     a vblank presented to the renderer without a flip, a = vblank tick
//   cdread     a disc read on the game thread, a = first sector, b = sectors
//   pcsx2-*    a call into the PCSX2 renderer that took 2 ms or more (gif: a = bytes; vsync; snapshot; readlocal)
//   gs-sync    the game / chain thread waited for the PCSX2 thread to finish everything (a = 3 snapshot, 4 readlocal)
//   gs-full    the producer waited for room in the PCSX2 queue (64 MB queued)
//   chain-fence the game thread waited for the chain worker (a = 0 CSR, 1 other), 2 ms or more
//   upload     the window's frame copy to its texture took 2 ms or more
// Written by a thread every 200 ms, so a crash loses at most the last 200 ms. Off: no cost but one branch.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>

namespace tek_framelog
{
    struct Event
    {
        double tMs;
        const char *kind;
        int64_t a, b;
        double durMs;
    };

    inline const char *path()
    {
        static const char *p = [] { const char *v = std::getenv("TEK_FRAMELOG"); return (v && *v) ? v : nullptr; }();
        return p;
    }
    inline bool enabled() { return path() != nullptr; }

    inline std::chrono::steady_clock::time_point origin()
    {
        static const auto t = std::chrono::steady_clock::now();
        return t;
    }
    inline double nowMs() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - origin()).count(); }

    struct State
    {
        std::mutex mutex;
        std::vector<Event> pending;
        bool started = false;
    };
    inline State &state()
    {
        static State s;
        return s;
    }

    inline void writerLoop(FILE *file)
    {
        std::vector<Event> batch;
        for (;;)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            {
                std::lock_guard<std::mutex> lock(state().mutex);
                batch.swap(state().pending);
            }
            for (const Event &e : batch)
                std::fprintf(file, "%.3f,%s,%lld,%lld,%.3f\n", e.tMs, e.kind, static_cast<long long>(e.a),
                             static_cast<long long>(e.b), e.durMs);
            batch.clear();
            std::fflush(file);
        }
    }

    // atMs < 0: now
    inline void log(const char *kind, int64_t a = 0, int64_t b = 0, double durMs = 0.0, double atMs = -1.0)
    {
        if (!enabled())
            return;
        const double t = atMs >= 0.0 ? atMs : nowMs();
        State &s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.started)
        {
            s.started = true;
            if (FILE *file = std::fopen(path(), "w"))
            {
                std::fprintf(file, "t_ms,kind,a,b,dur_ms\n");
                std::thread(writerLoop, file).detach();
            }
        }
        s.pending.push_back(Event{t, kind, a, b, durMs});
    }

    // Logs its stretch when it took minMs or more
    struct Timer
    {
        const char *kind;
        int64_t a, b;
        double minMs;
        double t0;
        Timer(const char *k, double minimum, int64_t x = 0, int64_t y = 0)
            : kind(k), a(x), b(y), minMs(minimum), t0(enabled() ? nowMs() : 0.0) {}
        ~Timer()
        {
            if (!enabled())
                return;
            const double d = nowMs() - t0;
            if (d >= minMs)
                log(kind, a, b, d, t0);
        }
        Timer(const Timer &) = delete;
        Timer &operator=(const Timer &) = delete;
    };
}
