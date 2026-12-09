// TeKComps lag meter: see include/runtime/tek_lag_meter.h
#include "runtime/tek_lag_meter.h"

#include <chrono>
#include <cstdio>
#include <mutex>

namespace tek_lag
{
    namespace
    {
        std::mutex g_mutex;
        int64_t g_windowStart = 0;
        double g_sum = 0.0, g_best = 0.0, g_worst = 0.0;
        uint32_t g_count = 0;
    }

    int64_t nowNs()
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void shown(int64_t madeNs, const char *path)
    {
        if (madeNs <= 0)
            return;
        const int64_t now = nowNs();
        const double ms = static_cast<double>(now - madeNs) / 1e6;
        if (ms < 0.0 || ms > 2000.0)
            return; // a load or a pause in between: not a picture's lag
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_count == 0)
        {
            g_best = g_worst = ms;
            if (g_windowStart == 0)
                g_windowStart = now;
        }
        g_sum += ms;
        g_best = ms < g_best ? ms : g_best;
        g_worst = ms > g_worst ? ms : g_worst;
        ++g_count;
        if (now - g_windowStart >= 10'000'000'000LL)
        {
            std::fprintf(stderr, "[lag] picture -> screen: avg %.1f ms, best %.1f, worst %.1f (%u pictures, %s)\n",
                         g_sum / g_count, g_best, g_worst, g_count, path ? path : "?");
            std::fflush(stderr);
            g_windowStart = now;
            g_count = 0;
            g_sum = 0.0;
        }
    }
}
