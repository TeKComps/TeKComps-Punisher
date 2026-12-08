// vif1replay: checks the game's VIF1 -> VU1 path from a TEK_TRACE recording (tek-trace.bin). It feeds the recorded
// VIF1 streams ('V' records) through a separate, plain VIF1 written from PCSX2's rules (Vif_Codes.cpp / Vif_Unpack.cpp),
// runs every MSCAL / MSCNT on the same PCSX2 VU1 the game uses (kzvu), and compares each packet VU1 sends (XGKICK) with
// the PATH1 packets the game sent to the GS ('P' records, aux 1), frame by frame.
//
//   vif1replay <tek-trace.bin> [--interp] [--show N] [--verts F]
//
//   --interp   PCSX2's VU1 interpreter instead of microVU
//   --show N   print up to N differing packets in detail (default 3)
//   --verts F  for frame F, count off-screen vertices per program start (ours vs this replay)
//
// If every packet matches, the VIF1 unpacking, TOP/ITOP double buffering and the MSCAL/MSCNT handling in the game agree
// with this independent VIF1, and bad vertices must already be in the data the EE sends. VU1 starts empty, so the first
// frame can differ until the game has uploaded everything once.
//
// GPL-3.0+ (links PCSX2 code through kzvu).
#include "../../PS2Recomp/ps2xRuntime/third_party/kzvu/kzvu.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace
{
using Packet = std::vector<uint8_t>;
std::vector<Packet> *g_out = nullptr;
void onKick(void *, const uint8_t *packet, uint32_t bytes, uint32_t)
{
    if (g_out)
        g_out->emplace_back(packet, packet + bytes);
}

KzvuConfig gameConfig(bool jit)
{
    KzvuConfig cfg; // the settings tek_microvu::install() gives the game
    cfg.useJit = jit;
    cfg.clampMode = 1;
    cfg.iBitHack = false;
    cfg.flagHack = true;
    cfg.xgkickHack = false;
    cfg.xgkick = &onKick;
    cfg.vu0UseJit = false;
    cfg.vu0ClampMode = 1;
    return cfg;
}

// ---- A plain VIF1 (PCSX2 rules) ------------------------------------------------------------------------------------
struct Vif
{
    uint32_t cycle = 0x0101, mode = 0, mask = 0, row[4]{}, col[4]{};
    uint32_t base = 0, ofst = 0, tops = 0, itops = 0, top = 0, itop = 0;
    bool dbf = false;
};

constexpr uint32_t kGsize[16] = {4, 2, 1, 0, 8, 4, 2, 0, 12, 6, 3, 0, 16, 8, 4, 2};

struct Run
{
    uint32_t startPc; // 0xFFFFFFFF = MSCNT
    uint32_t top, itop;
    size_t firstPacket, packets;
    std::string unpacks; // the UNPACKs since the previous run
};

// --catch: CTC2 files like TEK_CATCH writes (see vu1replay.cpp), for runs of one frame
int g_catchFrame = -1;
const char *g_catchDir = ".";
uint32_t g_catchWritten = 0;
std::map<uint32_t, std::pair<uint32_t, uint32_t>> g_catchPerStart; // start -> (bad saved, good saved)
uint32_t offscreen(const std::vector<uint8_t> &p, uint32_t &total);

struct Replayer
{
    Vif v;
    uint8_t *data = nullptr;
    uint8_t *code = nullptr;
    std::vector<Packet> kicked;
    std::vector<Run> runs;
    uint64_t unknown = 0, truncated = 0;
    std::string pendingUnpacks;
    int frame = 0;

    void unpack(uint32_t cmd, const uint8_t *src, uint32_t srcBytes)
    {
        const uint32_t op = (cmd >> 24) & 0x7Fu;
        const uint32_t vnvl = op & 0xFu;
        const bool doMask = (op & 0x10u) != 0u;
        const bool usn = (cmd & 0x4000u) != 0u;
        const uint32_t vl = vnvl & 3u, vn = vnvl >> 2;
        uint32_t num = (cmd >> 16) & 0xFFu;
        if (num == 0u)
            num = 256u;
        const uint32_t cl = v.cycle & 0xFFu;
        const uint32_t wl = ((v.cycle >> 8) & 0xFFu) ? ((v.cycle >> 8) & 0xFFu) : 256u;
        uint32_t addr = cmd & 0x3FFu;
        if (cmd & 0x8000u)
            addr += v.tops;
        const bool fill = cl < wl;
        uint32_t s = 0, wpos = 0; // source byte offset, position in the CL/WL block
        auto elem = [&](uint32_t at) -> uint32_t {
            const uint32_t bytes = 4u >> vl;
            if (at + bytes > srcBytes)
                return 0u;
            if (vl == 0u)
            {
                uint32_t x;
                std::memcpy(&x, src + at, 4);
                return x;
            }
            if (vl == 1u)
            {
                uint16_t x;
                std::memcpy(&x, src + at, 2);
                return usn ? x : static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(x)));
            }
            const uint8_t x = src[at];
            return usn ? x : static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(x)));
        };
        for (uint32_t n = 0; n < num; ++n)
        {
            const bool haveData = !fill || wpos < cl;
            uint32_t in[4] = {0, 0, 0, 0};
            if (haveData)
            {
                const uint32_t eb = 4u >> vl;
                if (vnvl == 15u)
                {
                    uint16_t x = 0;
                    if (s + 2u <= srcBytes)
                        std::memcpy(&x, src + s, 2);
                    in[0] = (x & 0x1Fu) << 3;
                    in[1] = ((x >> 5) & 0x1Fu) << 3;
                    in[2] = ((x >> 10) & 0x1Fu) << 3;
                    in[3] = ((x >> 15) & 1u) << 7;
                }
                else if (vn == 0u)
                    in[0] = in[1] = in[2] = in[3] = elem(s);
                else if (vn == 1u)
                {
                    in[0] = in[2] = elem(s);
                    in[1] = in[3] = elem(s + eb);
                }
                else // V3 reads a fourth element (the next one) into W, V4 its own
                    for (uint32_t c = 0; c < 4u; ++c)
                        in[c] = elem(s + c * eb);
                s += kGsize[vnvl];
            }
            uint32_t *dest = reinterpret_cast<uint32_t *>(data + ((addr & 0x3FFu) << 4));
            const uint32_t mrow = wpos < 3u ? wpos : 3u;
            for (uint32_t f = 0; f < 4u; ++f)
            {
                uint32_t m = doMask ? (v.mask >> (mrow * 8u + f * 2u)) & 3u : 0u;
                if (!haveData && m == 0u)
                    m = 1u; // a fill cycle without data writes the row
                if (m == 0u)
                {
                    uint32_t x = in[f];
                    if (vnvl != 15u)
                    {
                        if (v.mode == 1u)
                            x += v.row[f];
                        else if (v.mode == 2u)
                        {
                            v.row[f] += x;
                            x = v.row[f];
                        }
                    }
                    dest[f] = x;
                }
                else if (m == 1u)
                    dest[f] = v.row[f];
                else if (m == 2u)
                    dest[f] = v.col[mrow];
            }
            ++addr;
            if (++wpos >= wl)
            {
                wpos = 0;
                if (!fill)
                    addr += cl - wl;
            }
        }
    }

    void runVu(uint32_t startPc)
    {
        // MSCAL / MSCNT: TOP <- TOPS, ITOP <- ITOPS, then DBF flips and TOPS = BASE (+ OFST if DBF)
        v.top = v.tops & 0x3FFu;
        v.itop = v.itops & 0x3FFu;
        v.dbf = !v.dbf;
        v.tops = v.dbf ? (v.base + v.ofst) & 0x3FFu : v.base & 0x3FFu;
        Run r{startPc, v.top, v.itop, kicked.size(), 0, pendingUnpacks};
        pendingUnpacks.clear();
        const bool catching = frame == g_catchFrame;
        std::vector<uint8_t> before;
        uint32_t vf[32][4], vi[32], acc[4], tpc = 0;
        if (catching)
        {
            before.assign(data, data + kKzvuDataSize);
            for (int i = 0; i < 32; ++i)
            {
                kzvuGetVF(i, vf[i]);
                vi[i] = kzvuGetVI(i);
            }
            kzvuGetACC(acc);
            tpc = kzvuTPC();
        }
        g_out = &kicked;
        kzvuSetFBRST(0);
        kzvuSetTop(v.top, v.itop);
        const uint64_t c0 = kzvuCycles();
        kzvuExecute(startPc, 65536u);
        while (kzvuRunning() && (kzvuVpuStat() & 0x0600u) == 0u && kzvuCycles() - c0 < 3000000u)
            kzvuContinue(65536u);
        g_out = nullptr;
        r.packets = kicked.size() - r.firstPacket;
        if (catching)
        {
            uint32_t bad = 0, total = 0;
            for (size_t k = 0; k < r.packets; ++k)
                bad += offscreen(kicked[r.firstPacket + k], total);
            auto &saved = g_catchPerStart[startPc == 0xFFFFFFFFu ? tpc : startPc];
            const bool isBad = bad > 0u;
            if (total > 0u && ((isBad && saved.first < 4u) || (!isBad && saved.second < 2u)))
            {
                (isBad ? saved.first : saved.second)++;
                char name[512];
                std::snprintf(name, sizeof(name), "%s/vif-catch-%u-%s-%x-run%zu.bin", g_catchDir, g_catchWritten++,
                              isBad ? "bad" : "good", startPc == 0xFFFFFFFFu ? tpc : startPc, runs.size());
                if (FILE *f = std::fopen(name, "wb"))
                {
                    const uint32_t hdr[12] = {0x32435443u, startPc, v.top, v.itop, static_cast<uint32_t>(kzvuCycles() - c0),
                                              0u, static_cast<uint32_t>(r.packets), 0u, tpc, kzvuTPC(), 0u, 0u};
                    std::fwrite(hdr, 4, 12, f);
                    std::fwrite(vf, 4, 128, f);
                    std::fwrite(vi, 4, 32, f);
                    std::fwrite(acc, 4, 4, f);
                    std::fwrite(before.data(), 1, kKzvuDataSize, f);
                    std::fwrite(data, 1, kKzvuDataSize, f);
                    std::fwrite(code, 1, kKzvuCodeSize, f);
                    for (size_t k = 0; k < r.packets; ++k)
                    {
                        const uint32_t len = static_cast<uint32_t>(kicked[r.firstPacket + k].size());
                        std::fwrite(&len, 4, 1, f);
                        std::fwrite(kicked[r.firstPacket + k].data(), 1, len, f);
                    }
                    std::fclose(f);
                    std::printf("   wrote %s (%u of %u vertices off-screen; unpacks before: %s)\n", name, bad, total,
                                r.unpacks.c_str());
                }
            }
        }
        runs.push_back(r);
    }

    void feed(const uint8_t *d, uint32_t n)
    {
        uint32_t pos = 0;
        while (pos + 4u <= n)
        {
            uint32_t cmd;
            std::memcpy(&cmd, d + pos, 4);
            pos += 4;
            const uint32_t op = (cmd >> 24) & 0x7Fu;
            const uint32_t imm = cmd & 0xFFFFu;
            const uint32_t num = (cmd >> 16) & 0xFFu;
            if ((op & 0x60u) == 0x60u)
            {
                const uint32_t vnvl = op & 0xFu;
                if (kGsize[vnvl] == 0u)
                {
                    ++unknown;
                    return;
                }
                const uint32_t nn = num ? num : 256u;
                const uint32_t cl = v.cycle & 0xFFu;
                const uint32_t wl = ((v.cycle >> 8) & 0xFFu) ? ((v.cycle >> 8) & 0xFFu) : 256u;
                const uint32_t cnt = wl <= cl ? nn : cl * (nn / wl) + std::min(nn % wl, cl);
                const uint32_t bytes = (cnt * kGsize[vnvl] + 3u) & ~3u;
                if (pos + bytes > n)
                {
                    ++truncated;
                    return;
                }
                unpack(cmd, d + pos, bytes);
                if (pendingUnpacks.size() < 400u)
                {
                    char t[64];
                    std::snprintf(t, sizeof(t), "%sfmt%x n%u @%x%s cl%u/wl%u", pendingUnpacks.empty() ? "" : "; ", vnvl, nn,
                                  cmd & 0x3FFu, (cmd & 0x8000u) ? "+TOPS" : "", cl, wl);
                    pendingUnpacks += t;
                }
                pos += bytes;
                continue;
            }
            switch (op)
            {
            case 0x00: case 0x06: case 0x07: case 0x10: case 0x11: case 0x13: break;
            case 0x01: v.cycle = imm; break;
            case 0x02: v.ofst = imm & 0x3FFu; v.dbf = false; v.tops = v.base & 0x3FFu; break;
            case 0x03: v.base = imm & 0x3FFu; break;
            case 0x04: v.itops = imm & 0x3FFu; break;
            case 0x05: v.mode = imm & 3u; break;
            case 0x14: case 0x15: runVu(imm * 8u); break;
            case 0x17: runVu(0xFFFFFFFFu); break;
            case 0x20:
                if (pos + 4u > n) { ++truncated; return; }
                std::memcpy(&v.mask, d + pos, 4); pos += 4; break;
            case 0x30:
                if (pos + 16u > n) { ++truncated; return; }
                std::memcpy(v.row, d + pos, 16); pos += 16; break;
            case 0x31:
                if (pos + 16u > n) { ++truncated; return; }
                std::memcpy(v.col, d + pos, 16); pos += 16; break;
            case 0x4A:
            {
                const uint32_t bytes = (num ? num : 256u) * 8u;
                const uint32_t dest = imm * 8u;
                if (pos + bytes > n) { ++truncated; return; }
                const uint32_t copy = std::min<uint32_t>(bytes, kKzvuCodeSize - (dest % kKzvuCodeSize));
                if (std::memcmp(code + dest, d + pos, copy) != 0)
                {
                    std::memcpy(code + dest, d + pos, copy);
                    kzvuMicroWritten(dest, copy);
                }
                pos += bytes;
                break;
            }
            case 0x50: case 0x51:
            {
                const uint32_t q = imm ? imm : 65536u;
                if (pos + q * 16u > n) { pos = n; break; }
                pos += q * 16u;
                break;
            }
            default: ++unknown; return;
            }
        }
    }
};

struct Frame
{
    std::vector<Packet> path1;
    std::vector<std::pair<const uint8_t *, uint32_t>> vif;
};

// Vertices outside the main 640x448 window (GS units around 2048), not ADC.
uint32_t offscreen(const Packet &p, uint32_t &total)
{
    uint32_t bad = 0, off = 0;
    const uint32_t n = static_cast<uint32_t>(p.size());
    while (off + 16u <= n)
    {
        uint64_t lo, hi;
        std::memcpy(&lo, p.data() + off, 8);
        std::memcpy(&hi, p.data() + off + 8, 8);
        off += 16u;
        const uint32_t nloop = static_cast<uint32_t>(lo & 0x7FFFu), flg = static_cast<uint32_t>((lo >> 58) & 3u);
        uint32_t nreg = static_cast<uint32_t>((lo >> 60) & 0xFu);
        if (!nreg)
            nreg = 16u;
        if (flg != 0u)
        {
            off += flg == 2u ? nloop * 16u : ((nloop * nreg + 1u) / 2u) * 16u;
            continue;
        }
        for (uint32_t l = 0; l < nloop; ++l)
            for (uint32_t r = 0; r < nreg && off + 16u <= n; ++r, off += 16u)
            {
                const uint32_t dsc = static_cast<uint32_t>((hi >> (4u * r)) & 0xFu);
                if (dsc != 4u && dsc != 5u)
                    continue;
                uint64_t a, b;
                std::memcpy(&a, p.data() + off, 8);
                std::memcpy(&b, p.data() + off + 8, 8);
                if ((b >> 47) & 1u)
                    continue;
                ++total;
                const int x = static_cast<int>(a & 0xFFFFu) >> 4, y = static_cast<int>((a >> 32) & 0xFFFFu) >> 4;
                if (x < 1728 - 64 || x > 2368 + 64 || y < 1824 - 64 || y > 2272 + 64)
                    ++bad;
            }
    }
    return bad;
}
} // namespace

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: vif1replay <tek-trace.bin> [--interp] [--show N] [--verts F]\n");
        return 2;
    }
    bool jit = true;
    int show = 3, vertsFrame = -1;
    for (int i = 2; i < argc; ++i)
    {
        if (!std::strcmp(argv[i], "--interp")) jit = false;
        else if (!std::strcmp(argv[i], "--show") && i + 1 < argc) show = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--verts") && i + 1 < argc) vertsFrame = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--catch") && i + 2 < argc)
        {
            g_catchFrame = std::atoi(argv[++i]);
            g_catchDir = argv[++i];
        }
        else { std::fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    FILE *f = std::fopen(argv[1], "rb");
    if (!f) { std::fprintf(stderr, "cannot open %s\n", argv[1]); return 1; }
    std::vector<uint8_t> b;
    {
        std::vector<uint8_t> buf(1u << 20);
        size_t n;
        while ((n = std::fread(buf.data(), 1, buf.size(), f)) > 0)
            b.insert(b.end(), buf.begin(), buf.begin() + n);
        std::fclose(f);
    }
    if (b.size() < 8 || std::memcmp(b.data(), "TEKTRAC1", 8) != 0) { std::fprintf(stderr, "not a tek-trace.bin\n"); return 1; }
    std::vector<Frame> frames(1);
    for (size_t off = 8; off + 8 <= b.size();)
    {
        const char t = static_cast<char>(b[off]);
        const uint8_t aux = b[off + 1];
        uint32_t n;
        std::memcpy(&n, b.data() + off + 4, 4);
        const uint8_t *p = b.data() + off + 8;
        if (off + 8 + n > b.size()) break;
        if (t == 'V') frames.back().vif.emplace_back(p, n);
        else if (t == 'P' && aux == 1) frames.back().path1.emplace_back(p, p + n);
        else if (t == 'F') frames.emplace_back();
        off += 8 + n;
    }
    std::string err;
    if (!kzvuInit(gameConfig(jit), &err)) { std::fprintf(stderr, "kzvuInit failed: %s\n", err.c_str()); return 1; }
    kzvuReset();
    Replayer r;
    r.data = kzvuDataMem();
    r.code = kzvuCodeMem();
    std::memset(r.data, 0, kKzvuDataSize);
    std::memset(r.code, 0, kKzvuCodeSize);
    kzvuMicroWritten(0, kKzvuCodeSize);
    std::printf("%s: %zu frames (the last may be partial), VU1 %s\n", argv[1], frames.size(), jit ? "microVU" : "interpreter");
    int shown = 0;
    for (size_t fi = 0; fi < frames.size(); ++fi)
    {
        Frame &fr = frames[fi];
        const size_t k0 = r.kicked.size(), run0 = r.runs.size();
        r.frame = static_cast<int>(fi);
        for (auto &v : fr.vif)
            r.feed(v.first, v.second);
        const size_t made = r.kicked.size() - k0;
        size_t same = 0, firstDiff = SIZE_MAX;
        const size_t n = std::min(made, fr.path1.size());
        for (size_t i = 0; i < n; ++i)
        {
            if (r.kicked[k0 + i] == fr.path1[i])
                ++same;
            else if (firstDiff == SIZE_MAX)
                firstDiff = i;
        }
        std::printf("frame %zu: %zu VU1 runs, replay kicked %zu packets, game sent %zu PATH1 packets, %zu identical in order",
                    fi, r.runs.size() - run0, made, fr.path1.size(), same);
        if (firstDiff != SIZE_MAX)
            std::printf(", first difference at #%zu", firstDiff);
        std::printf("\n");
        if (firstDiff != SIZE_MAX && shown < show && fi > 0)
        {
            ++shown;
            const Packet &a = r.kicked[k0 + firstDiff], &g = fr.path1[firstDiff];
            // which run made it
            for (size_t ri = run0; ri < r.runs.size(); ++ri)
                if (r.runs[ri].firstPacket <= k0 + firstDiff && k0 + firstDiff < r.runs[ri].firstPacket + r.runs[ri].packets)
                {
                    std::printf("   made by run %zu of the frame: %s 0x%x, TOP 0x%x\n", ri - run0,
                                r.runs[ri].startPc == 0xFFFFFFFFu ? "MSCNT" : "MSCAL", r.runs[ri].startPc, r.runs[ri].top);
                    break;
                }
            std::printf("   sizes: replay %zu, game %zu bytes\n", a.size(), g.size());
            int lines = 0;
            for (size_t q = 0; q * 16 + 16 <= std::min(a.size(), g.size()) && lines < 6; ++q)
            {
                if (std::memcmp(a.data() + q * 16, g.data() + q * 16, 16) == 0)
                    continue;
                uint32_t x[4], y[4];
                std::memcpy(x, a.data() + q * 16, 16);
                std::memcpy(y, g.data() + q * 16, 16);
                std::printf("   qword %3zu replay %08x %08x %08x %08x | game %08x %08x %08x %08x\n", q, x[0], x[1], x[2],
                            x[3], y[0], y[1], y[2], y[3]);
                ++lines;
            }
        }
        if (static_cast<int>(fi) == vertsFrame)
        {
            std::map<uint32_t, std::pair<uint32_t, uint32_t>> rep, game; // start -> (offscreen, total)
            for (size_t ri = run0; ri < r.runs.size(); ++ri)
                for (size_t k = 0; k < r.runs[ri].packets; ++k)
                {
                    uint32_t tot = 0;
                    const uint32_t bad = offscreen(r.kicked[r.runs[ri].firstPacket + k], tot);
                    auto &e = rep[r.runs[ri].startPc];
                    e.first += bad;
                    e.second += tot;
                }
            uint32_t gb = 0, gt = 0;
            for (auto &p : fr.path1)
                gb += offscreen(p, gt);
            std::printf("   frame %zu off-screen vertices by program start (replay): ", fi);
            for (auto &e : rep)
                std::printf("%s0x%x %u/%u  ", e.first == 0xFFFFFFFFu ? "MSCNT " : "", e.first, e.second.first, e.second.second);
            std::printf("\n   game's PATH1 off-screen: %u/%u\n", gb, gt);
        }
    }
    std::printf("unknown VIF codes %llu, data running past a record %llu\n", (unsigned long long)r.unknown,
                (unsigned long long)r.truncated);
    kzvuShutdown();
    return 0;
}
