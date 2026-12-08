#pragma once
// TeKComps: TEK_TRACE=1 records what the VIF1 / GIF chain receives and what reaches the GS, in order, for the last
// N presented frames (TEK_TRACE_FRAMES, default 12), and writes tek-trace.bin (current folder) at shutdown.
// Records: u8 type, u8 aux, u16 0, u32 len, then len bytes.
//   'V' VIF1 stream piece (aux 0)        'G' GIF channel (PATH3) DMA bytes
//   'P' packet sent to the GS (aux = path 1..3)
//   'M' MSKPATH3 change (aux = new mask; payload u32 fifo entries, u32 fifo bytes)
//   'F' frame presented (payload u64 vsync tick)
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <vector>

namespace tektrace
{
inline void write();
struct State
{
    bool on = false;
    size_t keep = 12;
    std::mutex mu;
    std::vector<uint8_t> cur;
    std::deque<std::vector<uint8_t>> frames;
    bool written = false;
    State()
    {
        const char *e = std::getenv("TEK_TRACE");
        on = e && *e && *e != '0';
        if (const char *k = std::getenv("TEK_TRACE_FRAMES"))
        {
            long v = std::strtol(k, nullptr, 10);
            if (v > 0 && v < 1000)
                keep = static_cast<size_t>(v);
        }
        if (on)
            std::atexit([] { write(); });
    }
};
inline State &st()
{
    static State s;
    return s;
}
inline bool on() { return st().on; }
inline void rec(char type, uint8_t aux, const void *data, uint32_t len)
{
    State &s = st();
    if (!s.on)
        return;
    std::lock_guard<std::mutex> lock(s.mu);
    uint8_t h[8] = {static_cast<uint8_t>(type), aux, 0, 0, 0, 0, 0, 0};
    std::memcpy(h + 4, &len, 4);
    s.cur.insert(s.cur.end(), h, h + 8);
    if (len && data)
    {
        const uint8_t *p = static_cast<const uint8_t *>(data);
        s.cur.insert(s.cur.end(), p, p + len);
    }
}
inline void frame(uint64_t tick)
{
    State &s = st();
    if (!s.on)
        return;
    rec('F', 0, &tick, 8);
    std::lock_guard<std::mutex> lock(s.mu);
    s.frames.push_back(std::move(s.cur));
    s.cur.clear();
    while (s.frames.size() > s.keep)
        s.frames.pop_front();
}
inline void write()
{
    State &s = st();
    if (!s.on)
        return;
    std::lock_guard<std::mutex> lock(s.mu);
    if (s.written)
        return;
    s.written = true;
    FILE *f = std::fopen("tek-trace.bin", "wb");
    if (!f)
        return;
    std::fwrite("TEKTRAC1", 1, 8, f);
    size_t total = 0;
    for (auto &fr : s.frames)
    {
        std::fwrite(fr.data(), 1, fr.size(), f);
        total += fr.size();
    }
    std::fwrite(s.cur.data(), 1, s.cur.size(), f);
    std::fclose(f);
    std::fprintf(stderr, "[tektrace] wrote tek-trace.bin: %zu frames, %zu bytes\n", s.frames.size(), total + s.cur.size());
}
} // namespace tektrace
