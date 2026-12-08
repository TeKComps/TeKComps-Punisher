// vu1replay: runs a VU1 program captured by TEK_CATCH (tek-catch-N.bin) again, outside the game, through the same
// PCSX2 VU1 the game uses (kzvu: microVU recompiler or PCSX2's interpreter), and checks the output against the capture.
//
//   vu1replay <tek-catch-N.bin> [--jit | --interp | --both] [--trace <file>] [--steps N] [--verts]
//
//   --jit     microVU only (the game's default)
//   --interp  PCSX2's VU1 interpreter only
//   --both    both (default), each from the captured state, and compared with each other
//   --trace   with the interpreter: one line per instruction (PC, upper/lower words, every register it changed)
//   --steps   trace / step limit (default 200000)
//   --verts   list every XYZ2/XYZF2 the program sent (packet, qword, x, y, z, ADC) and mark the bad ones
//
// Catch file: header 'CTCH' (8 u32: magic, start PC (0xFFFFFFFF = MSCNT), TOP, ITOP, cycles, kicks, packets, zmax) or
// 'CTC2' (12 u32: the same + start TPC bytes, end TPC bytes, FBRST, 0); then VF[32][4], VI[32] (CFC2 numbering: 16 status,
// 17 MAC, 18 clip, 20 R, 21 I, 22 Q, 23 P, 26 TPC/8), ACC[4], VU1 data before (16 KB), after (16 KB), micro memory
// (16 KB), then the packets XGKICK sent (u32 length + bytes). For a 'CTCH' file the start TPC is VI[26] * 8.
//
// GPL-3.0+ (links PCSX2 code through kzvu).
#include "../../PS2Recomp/ps2xRuntime/third_party/kzvu/kzvu.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace
{
struct Catch
{
    bool v2 = false;
    uint32_t startPc = 0, top = 0, itop = 0, cycles = 0, kicks = 0, packets = 0, zmax = 0;
    uint32_t startTpc = 0, endTpc = 0, fbrst = 0;
    uint32_t vf[32][4]{};
    uint32_t vi[32]{};
    uint32_t acc[4]{};
    std::vector<uint8_t> dataBefore, dataAfter, code;
    std::vector<std::vector<uint8_t>> sent; // the packets the game's run sent
};

bool loadCatch(const char *path, Catch &c, std::string &err)
{
    FILE *f = std::fopen(path, "rb");
    if (!f)
    {
        err = "cannot open";
        return false;
    }
    std::vector<uint8_t> b;
    uint8_t buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
        b.insert(b.end(), buf, buf + n);
    std::fclose(f);
    auto u32 = [&](size_t off) {
        uint32_t v;
        std::memcpy(&v, b.data() + off, 4);
        return v;
    };
    if (b.size() < 32)
    {
        err = "too short";
        return false;
    }
    const uint32_t magic = u32(0);
    if (magic != 0x48435443u && magic != 0x32435443u)
    {
        err = "not a catch file";
        return false;
    }
    c.v2 = magic == 0x32435443u;
    const size_t hdr = c.v2 ? 48u : 32u;
    const size_t fixed = hdr + 512u + 128u + 16u + 3u * 16384u;
    if (b.size() < fixed)
    {
        err = "truncated";
        return false;
    }
    c.startPc = u32(4); c.top = u32(8); c.itop = u32(12); c.cycles = u32(16); c.kicks = u32(20); c.packets = u32(24);
    c.zmax = u32(28);
    size_t off = hdr;
    std::memcpy(c.vf, b.data() + off, 512); off += 512;
    std::memcpy(c.vi, b.data() + off, 128); off += 128;
    std::memcpy(c.acc, b.data() + off, 16); off += 16;
    c.dataBefore.assign(b.begin() + off, b.begin() + off + 16384); off += 16384;
    c.dataAfter.assign(b.begin() + off, b.begin() + off + 16384); off += 16384;
    c.code.assign(b.begin() + off, b.begin() + off + 16384); off += 16384;
    if (c.v2)
    {
        c.startTpc = u32(32); c.endTpc = u32(36); c.fbrst = u32(40);
    }
    else
    {
        c.startTpc = (c.vi[26] & 0x7FFu) * 8u;
        c.endTpc = 0xFFFFFFFFu;
    }
    while (off + 4 <= b.size())
    {
        const uint32_t len = u32(off);
        off += 4;
        if (off + len > b.size())
        {
            err = "packet runs past the end";
            return false;
        }
        c.sent.emplace_back(b.begin() + off, b.begin() + off + len);
        off += len;
    }
    return true;
}

std::vector<std::vector<uint8_t>> *g_out = nullptr;
void onKick(void *, const uint8_t *packet, uint32_t bytes, uint32_t)
{
    if (g_out)
        g_out->emplace_back(packet, packet + bytes);
}

float asF(uint32_t u)
{
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

KzvuConfig gameConfig(bool jit)
{
    // the same settings tek_microvu::install() gives the game
    KzvuConfig cfg;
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

// Puts VU1 in the captured state (micro memory, data before the run, registers, TOP/ITOP, FBRST).
void loadState(const Catch &c)
{
    kzvuReset();
    std::memcpy(kzvuCodeMem(), c.code.data(), kKzvuCodeSize);
    kzvuMicroWritten(0, kKzvuCodeSize);
    std::memcpy(kzvuDataMem(), c.dataBefore.data(), kKzvuDataSize);
    for (int r = 0; r < 32; ++r)
        kzvuSetVF(r, c.vf[r]);
    for (int r = 0; r < 16; ++r)
        kzvuSetVI(r, c.vi[r] & 0xFFFFu);
    for (int r : {kKzvuStatus, kKzvuMac, kKzvuClip, kKzvuR, kKzvuI, kKzvuQ, kKzvuP})
        kzvuSetVI(r, c.vi[r]);
    kzvuSetVI(kKzvuTPC, c.startTpc / 8u);
    kzvuSetACC(c.acc);
    kzvuSetFBRST(c.fbrst);
    kzvuSetTop(c.top, c.itop);
}

struct Regs
{
    uint32_t vf[32][4];
    uint32_t vi[32];
    uint32_t acc[4];
};
Regs readRegs()
{
    Regs r{};
    for (int i = 0; i < 32; ++i)
    {
        kzvuGetVF(i, r.vf[i]);
        r.vi[i] = kzvuGetVI(i);
    }
    kzvuGetACC(r.acc);
    return r;
}

struct RunResult
{
    std::vector<std::vector<uint8_t>> packets;
    std::vector<uint8_t> dataAfter;
    uint64_t cycles = 0;
    uint32_t endTpc = 0;
    uint64_t steps = 0;
    bool finished = false;
};

RunResult runOnce(const Catch &c, bool jit, FILE *trace, uint64_t maxSteps)
{
    RunResult res;
    kzvuSetConfig(gameConfig(jit));
    loadState(c);
    g_out = &res.packets;
    const uint64_t c0 = kzvuCycles();
    if (trace)
    {
        // one instruction per step (the interpreter honors a 1-cycle budget instruction by instruction)
        Regs before = readRegs();
        uint32_t pc = c.startPc == 0xFFFFFFFFu ? c.startTpc : c.startPc;
        auto logStep = [&](uint32_t stepPc) {
            const Regs after = readRegs();
            uint32_t lower = 0, upper = 0;
            std::memcpy(&lower, kzvuCodeMem() + (stepPc & 0x3FF8u), 4);
            std::memcpy(&upper, kzvuCodeMem() + (stepPc & 0x3FF8u) + 4, 4);
            std::fprintf(trace, "%6llu pc=%04x upper=%08x lower=%08x", (unsigned long long)res.steps, stepPc, upper, lower);
            for (int i = 0; i < 32; ++i)
                if (std::memcmp(before.vf[i], after.vf[i], 16) != 0)
                    std::fprintf(trace, " vf%02d=(%g %g %g %g)", i, asF(after.vf[i][0]), asF(after.vf[i][1]),
                                 asF(after.vf[i][2]), asF(after.vf[i][3]));
            for (int i = 0; i < 32; ++i)
                if (i != kKzvuTPC && before.vi[i] != after.vi[i])
                    std::fprintf(trace, " vi%02d=%x", i, after.vi[i]);
            if (std::memcmp(before.acc, after.acc, 16) != 0)
                std::fprintf(trace, " acc=(%g %g %g %g)", asF(after.acc[0]), asF(after.acc[1]), asF(after.acc[2]),
                             asF(after.acc[3]));
            std::fputc('\n', trace);
            before = after;
        };
        kzvuExecute(c.startPc, 1);
        ++res.steps;
        logStep(pc);
        while (kzvuRunning() && res.steps < maxSteps)
        {
            pc = kzvuTPC();
            kzvuContinue(1);
            ++res.steps;
            logStep(pc);
        }
    }
    else
    {
        kzvuExecute(c.startPc, 65536u);
        while (kzvuRunning() && (kzvuVpuStat() & 0x0600u) == 0u && kzvuCycles() - c0 < 3000000u)
            kzvuContinue(65536u);
    }
    res.finished = !kzvuRunning();
    res.cycles = kzvuCycles() - c0;
    res.endTpc = kzvuTPC();
    res.dataAfter.assign(kzvuDataMem(), kzvuDataMem() + kKzvuDataSize);
    g_out = nullptr;
    return res;
}

// Prints where two packet lists first differ; returns true if they are the same.
bool comparePackets(const char *what, const std::vector<std::vector<uint8_t>> &a,
                    const std::vector<std::vector<uint8_t>> &b)
{
    if (a == b)
    {
        std::printf("  %s: packets identical (%zu)\n", what, a.size());
        return true;
    }
    std::printf("  %s: packets DIFFER (%zu vs %zu)\n", what, a.size(), b.size());
    const size_t n = a.size() < b.size() ? a.size() : b.size();
    for (size_t i = 0; i < n; ++i)
    {
        if (a[i] == b[i])
            continue;
        std::printf("    first different packet #%zu (%zu vs %zu bytes)\n", i, a[i].size(), b[i].size());
        const size_t q = (a[i].size() < b[i].size() ? a[i].size() : b[i].size()) / 16u;
        int shown = 0;
        for (size_t k = 0; k < q && shown < 4; ++k)
        {
            if (std::memcmp(a[i].data() + k * 16, b[i].data() + k * 16, 16) == 0)
                continue;
            uint32_t x[4], y[4];
            std::memcpy(x, a[i].data() + k * 16, 16);
            std::memcpy(y, b[i].data() + k * 16, 16);
            std::printf("    qword %zu: %08x %08x %08x %08x | %08x %08x %08x %08x\n", k, x[0], x[1], x[2], x[3], y[0],
                        y[1], y[2], y[3]);
            ++shown;
        }
        break;
    }
    return false;
}

void compareData(const char *what, const std::vector<uint8_t> &a, const std::vector<uint8_t> &b)
{
    int first = -1, count = 0;
    for (int q = 0; q < 1024; ++q)
        if (std::memcmp(a.data() + q * 16, b.data() + q * 16, 16) != 0)
        {
            if (first < 0)
                first = q;
            ++count;
        }
    if (count == 0)
        std::printf("  %s: data memory identical\n", what);
    else
        std::printf("  %s: data memory differs in %d qwords (first 0x%x)\n", what, count, first);
}

// Every XYZ2 / XYZF2 in the packets (PACKED mode, and A+D to XYZ2/XYZF2), with the bad ones marked.
void listVertices(const std::vector<std::vector<uint8_t>> &packets, bool all)
{
    uint32_t total = 0, bad = 0;
    for (size_t pi = 0; pi < packets.size(); ++pi)
    {
        const uint8_t *p = packets[pi].data();
        const uint32_t n = static_cast<uint32_t>(packets[pi].size());
        uint32_t off = 0;
        while (off + 16u <= n)
        {
            uint64_t lo, hi;
            std::memcpy(&lo, p + off, 8);
            std::memcpy(&hi, p + off + 8, 8);
            off += 16u;
            const uint32_t nloop = static_cast<uint32_t>(lo & 0x7FFFu);
            const uint32_t flg = static_cast<uint32_t>((lo >> 58) & 3u);
            uint32_t nreg = static_cast<uint32_t>((lo >> 60) & 0xFu);
            if (nreg == 0u)
                nreg = 16u;
            if (flg != 0u)
            {
                off += flg == 2u ? nloop * 16u : ((nloop * nreg + 1u) / 2u) * 16u;
                continue;
            }
            for (uint32_t l = 0; l < nloop; ++l)
                for (uint32_t r = 0; r < nreg; ++r)
                {
                    if (off + 16u > n)
                        break;
                    uint64_t a, b;
                    std::memcpy(&a, p + off, 8);
                    std::memcpy(&b, p + off + 8, 8);
                    const uint32_t qw = off / 16u;
                    off += 16u;
                    const uint32_t d = static_cast<uint32_t>((hi >> (4u * r)) & 0xFu);
                    if (d != 4u && d != 5u)
                        continue;
                    const int x = static_cast<int>(a & 0xFFFFu);
                    const int y = static_cast<int>((a >> 32) & 0xFFFFu);
                    // PACKED 4 = XYZF2 (Z 24 bits at bit 68), 5 = XYZ2 (Z 32 bits at bit 64); ADC at bit 111
                    const uint32_t z = d == 4u ? static_cast<uint32_t>((b >> 4) & 0xFFFFFFu) : static_cast<uint32_t>(b);
                    const bool adc = ((b >> 47) & 1u) != 0u;
                    ++total;
                    // the screen is about 1728..2368 x 1808..2272 in GS units (16 per pixel) around 2048
                    const bool isBad = !adc && ((x >> 4) <= 1728 || (x >> 4) >= 2368 || (y >> 4) >= 2272 ||
                                                (y >> 4) <= 1808 || z == 0xFFFFFFu || z == 0x7FFFFFFFu);
                    if (isBad)
                        ++bad;
                    if (all || isBad)
                        std::printf("    pk %zu qw %3u %s x=%7.2f y=%7.2f z=%08x%s%s\n", pi, qw, d == 4u ? "XYZF2" : "XYZ2 ",
                                    x / 16.0, y / 16.0, z, adc ? " ADC" : "", isBad ? "  <-- bad" : "");
                }
        }
    }
    std::printf("  vertices: %u, bad (not culled, off-screen or z at max): %u\n", total, bad);
}
} // namespace

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: vu1replay <tek-catch-N.bin> [--jit|--interp|--both] [--trace file] [--steps N] [--verts]\n");
        return 2;
    }
    bool doJit = true, doInterp = true, verts = false;
    const char *tracePath = nullptr;
    uint64_t maxSteps = 200000;
    for (int i = 2; i < argc; ++i)
    {
        if (!std::strcmp(argv[i], "--jit")) { doJit = true; doInterp = false; }
        else if (!std::strcmp(argv[i], "--interp")) { doJit = false; doInterp = true; }
        else if (!std::strcmp(argv[i], "--both")) { doJit = doInterp = true; }
        else if (!std::strcmp(argv[i], "--trace") && i + 1 < argc) tracePath = argv[++i];
        else if (!std::strcmp(argv[i], "--steps") && i + 1 < argc) maxSteps = std::strtoull(argv[++i], nullptr, 0);
        else if (!std::strcmp(argv[i], "--verts")) verts = true;
        else { std::fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    Catch c;
    std::string err;
    if (!loadCatch(argv[1], c, err))
    {
        std::fprintf(stderr, "%s: %s\n", argv[1], err.c_str());
        return 1;
    }
    std::printf("%s: %s, %s start 0x%x, TPC 0x%x, TOP 0x%x ITOP 0x%x, game run: %u cycles, %u packets (%zu saved), "
                "%u kicks, zmax 0x%x\n",
                argv[1], c.v2 ? "CTC2" : "CTCH", c.startPc == 0xFFFFFFFFu ? "MSCNT" : "MSCAL",
                c.startPc == 0xFFFFFFFFu ? c.startTpc : c.startPc, c.startTpc, c.top, c.itop, c.cycles, c.packets,
                c.sent.size(), c.kicks, c.zmax);

    if (!kzvuInit(gameConfig(true), &err))
    {
        std::fprintf(stderr, "kzvuInit failed: %s\n", err.c_str());
        return 1;
    }
    RunResult jit, interp;
    if (doJit)
    {
        jit = runOnce(c, true, nullptr, maxSteps);
        std::printf("microVU: %s, %llu cycles, end TPC 0x%x\n", jit.finished ? "ended" : "STILL RUNNING",
                    (unsigned long long)jit.cycles, jit.endTpc);
        comparePackets("microVU vs game", c.sent, jit.packets);
        compareData("microVU vs game", c.dataAfter, jit.dataAfter);
    }
    if (doInterp)
    {
        FILE *trace = tracePath ? std::fopen(tracePath, "w") : nullptr;
        if (tracePath && !trace)
            std::fprintf(stderr, "cannot write %s\n", tracePath);
        interp = runOnce(c, false, trace, maxSteps);
        if (trace)
            std::fclose(trace);
        std::printf("interpreter: %s, %llu cycles, %llu steps, end TPC 0x%x\n", interp.finished ? "ended" : "STILL RUNNING",
                    (unsigned long long)interp.cycles, (unsigned long long)interp.steps, interp.endTpc);
        comparePackets("interpreter vs game", c.sent, interp.packets);
        compareData("interpreter vs game", c.dataAfter, interp.dataAfter);
    }
    if (doJit && doInterp)
    {
        comparePackets("microVU vs interpreter", jit.packets, interp.packets);
        compareData("microVU vs interpreter", jit.dataAfter, interp.dataAfter);
    }
    std::printf("game's packets:\n");
    listVertices(c.sent, verts);
    kzvuShutdown();
    return 0;
}
