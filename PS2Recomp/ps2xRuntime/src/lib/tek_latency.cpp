// TeKComps input lag test: see include/runtime/tek_latency.h
#include "runtime/tek_latency.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace tek_latency
{
    bool due(double &dx)
    {
        struct Spec
        {
            double start = 0.0, period = 0.0, counts = 0.0;
            bool on = false;
        };
        static const Spec spec = []
        {
            Spec s;
            const char *v = std::getenv("TEK_LATENCY_TEST");
            s.on = v && std::sscanf(v, "%lf,%lf,%lf", &s.start, &s.period, &s.counts) == 3 && s.period > 0.05 && s.counts != 0.0;
            return s;
        }();
        if (!spec.on)
            return false;
        static const auto t0 = std::chrono::steady_clock::now();
        static double next = spec.start;
        static int n = 0;
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (t < next)
            return false;
        next += spec.period;
        if (t > next) // fell behind (a load): the next one a full period on
            next = t + spec.period;
        ++n;
        dx = (n % 2) ? spec.counts : -spec.counts;
        long long qpc = 0;
#if defined(_WIN32)
        LARGE_INTEGER q;
        QueryPerformanceCounter(&q);
        qpc = q.QuadPart;
#endif
        std::fprintf(stderr, "[latency] input %d qpc %lld dx %.0f t %.3f\n", n, qpc, dx, t);
        return true;
    }
}
