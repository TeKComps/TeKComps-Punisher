// TeKComps: VU1 through PCSX2's microVU (see tek_microvu.h). Modeled on KillzoneRecomp-Extended src/kz_vu.cpp.
#include "runtime/tek_microvu.h"
#include "runtime/ps2_memory.h"
#include "ps2_runtime.h"
#include "../../../third_party/kzvu/kzvu.h"
#include "runtime/ps2_vu1.h"
#include <map>
#include <vector>

#include <atomic>
#include <xmmintrin.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace
{
bool g_active = false;
bool g_vu0Active = false;
uint64_t g_vu0CodeGeneration = ~0ull;
PS2Memory *g_memory = nullptr;
uint64_t g_codeGeneration = ~0ull;
std::atomic<std::thread::id> g_vu1Thread{};
constexpr uint32_t kSliceCycles = 65536u;
constexpr uint32_t kProgramCycleLimit = 3000000u; // PCSX2's VU1 watchdog
uint64_t g_calls = 0, g_cycles = 0, g_watchdog = 0;

// ---- TEK_VU1_VERIFY ----
bool g_verify = false;
VU1Interpreter *g_ref = nullptr;
GS *g_refGs = nullptr;
thread_local std::vector<std::vector<uint8_t>> *t_refCapture = nullptr; // the reference run's PATH1 packets
std::vector<std::vector<uint8_t>> *g_jitCapture = nullptr;            // microVU's, while verifying
alignas(64) uint8_t g_shadowData[16384];
FILE *g_verifyLog = nullptr;
struct VerifyStat { uint64_t calls = 0, pktDiff = 0, memDiff = 0; };
std::map<uint32_t, VerifyStat> g_verifyStats;
uint64_t g_verifyCalls = 0, g_verifyDetailed = 0;

// ---- TEK_CATCH: save the inputs of the first VU1 runs whose XGKICK output has exploded triangles ----
bool g_catch = false;
std::vector<std::vector<uint8_t>> *g_catchPackets = nullptr;
uint32_t g_catchCount = 0;
alignas(64) uint8_t g_catchData[16384];
uint32_t g_catchVF[32][4];
uint32_t g_catchVI[32];
uint32_t g_catchAcc[4];
uint32_t g_catchTpc = 0; // kzvuTPC() (bytes) before the run: where an MSCNT continues

// Vertex bounding box of a PATH1 packet (PACKED XYZ2/XYZF2 and A+D to XYZ2/XYZF2, kicks only, ADC clear).
void packetBox(const uint8_t *p, uint32_t n, int &x0, int &y0, int &x1, int &y1, uint32_t &zmax, uint32_t &kicks)
{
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
            if (flg == 2u)
                off += nloop * 16u;
            else
                off += ((nloop * nreg + 1u) / 2u) * 16u;
            continue;
        }
        for (uint32_t l = 0; l < nloop; ++l)
            for (uint32_t r = 0; r < nreg; ++r)
            {
                if (off + 16u > n)
                    return;
                uint64_t a, b;
                std::memcpy(&a, p + off, 8);
                std::memcpy(&b, p + off + 8, 8);
                off += 16u;
                const uint32_t d = static_cast<uint32_t>((hi >> (4u * r)) & 0xFu);
                int x = -1, y = -1;
                uint32_t z = 0;
                bool adc = false;
                if (d == 4u || d == 5u)
                {
                    x = static_cast<int>(a & 0xFFFFu) >> 4;
                    y = static_cast<int>((a >> 32) & 0xFFFFu) >> 4;
                    z = static_cast<uint32_t>(d == 5u ? (b & 0xFFFFFFFFu) : ((b >> 4) & 0xFFFFFFu));
                    adc = ((b >> 47) & 1u) != 0u;
                }
                if (x < 0 || adc)
                    continue;
                ++kicks;
                if (x < x0) x0 = x;
                if (y < y0) y0 = y;
                if (x > x1) x1 = x;
                if (y > y1) y1 = y;
                if (z > zmax) zmax = z;
            }
    }
}

void onXgkick(void *, const uint8_t *packet, uint32_t bytes, uint32_t)
{
    if (g_catchPackets)
        g_catchPackets->emplace_back(packet, packet + bytes);
    if (g_jitCapture)
        g_jitCapture->emplace_back(packet, packet + bytes);
    if (g_memory)
        g_memory->submitGifPacket(GifPathId::Path1, packet, bytes);
}
} // namespace

namespace tek_microvu
{
bool install()
{
    const char *mode = std::getenv("TEK_VU1");
    if (mode && std::strcmp(mode, "interp") == 0)
    {
        std::fprintf(stderr, "[vu1] PS2Recomp interpreter (TEK_VU1=interp)\n");
        return true;
    }
    KzvuConfig cfg;
    cfg.useJit = !(mode && std::strcmp(mode, "pcsx2interp") == 0);
    cfg.clampMode = 1; // PCSX2 default (vu1Overflow on, extra/sign off); no GameIndex override for SLUS-20864
    if (const char *c = std::getenv("TEK_VU1_CLAMP"); c && *c)
        cfg.clampMode = std::atoi(c);
    cfg.iBitHack = false; // a per-game gamefix in PCSX2, not set for The Punisher
    cfg.flagHack = true;  // PCSX2's default speedhack
    cfg.xgkickHack = false;
    cfg.xgkick = &onXgkick;
    g_catch = std::getenv("TEK_CATCH") != nullptr;
    if (g_catch)
        std::fprintf(stderr, "[catch] saving the first exploded VU1 runs to tek-catch-*.bin\n");
    const char *mode0 = std::getenv("TEK_VU0");
    const bool vu0Interp = mode0 && std::strcmp(mode0, "interp") == 0;
    cfg.vu0UseJit = !(mode0 && std::strcmp(mode0, "pcsx2interp") == 0);
    cfg.vu0ClampMode = 1; // PCSX2 default for VU0 too
    if (const char *c0 = std::getenv("TEK_VU0_CLAMP"); c0 && *c0)
        cfg.vu0ClampMode = std::atoi(c0);
    std::string err;
    // PCSX2's init sets the SSE control word (rounding / DAZ / FTZ) for the emulator on the calling thread. This is the
    // thread that goes on to run the game's own (EE) code, so keep its float mode as it was.
    const unsigned int csrBefore = _mm_getcsr();
    const bool ok = kzvuInit(cfg, &err);
    const unsigned int csrAfter = _mm_getcsr();
    _mm_setcsr(csrBefore);
    std::fprintf(stderr, "[vu1] MXCSR before 0x%x, after kzvuInit 0x%x%s\n", csrBefore, csrAfter,
                 csrBefore != csrAfter ? " (restored)" : "");
    if (!ok)
    {
        std::fprintf(stderr, "[vu1] microVU not used (%s): PS2Recomp interpreter\n", err.c_str());
        return true;
    }
    PS2Memory::setExternalVu1Memory(kzvuCodeMem(), kzvuDataMem());
    g_active = true;
    if (const char *v = std::getenv("TEK_VU1_VERIFY"); v && *v && *v != '0')
    {
        g_verify = true;
        g_verifyLog = std::fopen("vu1-verify.txt", "w");
        std::fprintf(stderr, "[vu1] verify on: PS2Recomp's interpreter runs every VU1 program too (vu1-verify.txt)\n");
    }
    if (!vu0Interp)
    {
        PS2Memory::setExternalVu0Memory(kzvu0CodeMem(), kzvu0DataMem());
        g_vu0Active = true;
    }
    std::fprintf(stderr, "[vu0] %s\n", vu0Interp ? "PS2Recomp interpreter (TEK_VU0=interp)" :
                 cfg.vu0UseJit ? "PCSX2 microVU0 recompiler" : "PCSX2 VU0 interpreter");
    std::fprintf(stderr, "[vu1] PCSX2 %s, clamp mode %d\n", cfg.useJit ? "microVU recompiler" : "VU1 interpreter",
                 cfg.clampMode);
    return true;
}

bool active() { return g_active; }

void bind(PS2Memory *memory) { g_memory = memory; }

void bindReference(VU1Interpreter *ref, GS *gs)
{
    g_ref = ref;
    g_refGs = gs;
}

bool capturePath1(const uint8_t *data, uint32_t sizeBytes)
{
    if (!t_refCapture)
        return false;
    t_refCapture->emplace_back(data, data + sizeBytes);
    return true;
}

namespace
{
float asF(uint32_t u)
{
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

// Copies microVU's registers into the reference interpreter (so each program starts from the same state).
void syncReference()
{
    VU1State &s = g_ref->state();
    for (int r = 0; r < 32; ++r)
    {
        uint32_t v[4];
        kzvuGetVF(r, v);
        std::memcpy(s.vf[r], v, 16);
    }
    for (int r = 0; r < 16; ++r)
        s.vi[r] = static_cast<int32_t>(kzvuGetVI(r) & 0xFFFFu);
    uint32_t acc[4];
    kzvuGetACC(acc);
    std::memcpy(s.acc, acc, 16);
    s.status = kzvuGetVI(kKzvuStatus);
    s.mac = kzvuGetVI(kKzvuMac);
    s.clip = kzvuGetVI(kKzvuClip);
    s.r = kzvuGetVI(kKzvuR);
    s.i = asF(kzvuGetVI(kKzvuI));
    s.q = asF(kzvuGetVI(kKzvuQ));
    s.p = asF(kzvuGetVI(kKzvuP));
}

void logPacketDiff(uint32_t startPc, const std::vector<std::vector<uint8_t>> &ref,
                   const std::vector<std::vector<uint8_t>> &jit)
{
    std::fprintf(g_verifyLog, "  packets: reference %zu, microVU %zu\n", ref.size(), jit.size());
    const size_t n = ref.size() < jit.size() ? ref.size() : jit.size();
    for (size_t i = 0; i < n; ++i)
    {
        const auto &a = ref[i];
        const auto &b = jit[i];
        if (a == b)
            continue;
        std::fprintf(g_verifyLog, "  first different packet #%zu: %zu vs %zu bytes\n", i, a.size(), b.size());
        const size_t m = (a.size() < b.size() ? a.size() : b.size()) / 16u;
        int shown = 0;
        for (size_t q = 0; q < m && shown < 4; ++q)
        {
            if (std::memcmp(a.data() + q * 16, b.data() + q * 16, 16) == 0)
                continue;
            uint32_t x[4], y[4];
            std::memcpy(x, a.data() + q * 16, 16);
            std::memcpy(y, b.data() + q * 16, 16);
            std::fprintf(g_verifyLog,
                         "    qword %zu ref %08x %08x %08x %08x (%g %g %g %g)\n"
                         "             jit %08x %08x %08x %08x (%g %g %g %g)\n",
                         q, x[0], x[1], x[2], x[3], asF(x[0]), asF(x[1]), asF(x[2]), asF(x[3]), y[0], y[1], y[2], y[3],
                         asF(y[0]), asF(y[1]), asF(y[2]), asF(y[3]));
            ++shown;
        }
        uint64_t tag[2];
        std::memcpy(tag, a.data(), 16);
        std::fprintf(g_verifyLog, "    packet GIF tag %016llx %016llx\n", (unsigned long long)tag[0], (unsigned long long)tag[1]);
        return;
    }
}

void verifyBefore(std::vector<std::vector<uint8_t>> &refPackets, uint32_t startPcBytes, uint32_t top, uint32_t itop,
                  uint32_t fbrst)
{
    std::memcpy(g_shadowData, kzvuDataMem(), sizeof(g_shadowData));
    syncReference();
    VU1State &s = g_ref->state();
    s.dBitEnabled = (fbrst & (1u << 10)) != 0u;
    s.tBitEnabled = (fbrst & (1u << 11)) != 0u;
    const uint32_t pc = startPcBytes == 0xFFFFFFFFu ? (kzvuGetVI(kKzvuTPC) & 0x7FFu) * 8u : startPcBytes;
    t_refCapture = &refPackets;
    g_ref->execute(kzvuCodeMem(), kKzvuCodeSize, g_shadowData, sizeof(g_shadowData), *g_refGs, g_memory, pc, top, itop,
                   kProgramCycleLimit);
    t_refCapture = nullptr;
}

void verifyAfter(uint32_t startPcBytes, const std::vector<std::vector<uint8_t>> &refPackets,
                 const std::vector<std::vector<uint8_t>> &jitPackets)
{
    VerifyStat &st = g_verifyStats[startPcBytes];
    ++st.calls;
    ++g_verifyCalls;
    const bool pktSame = refPackets == jitPackets;
    int memFirst = -1, memCount = 0;
    const uint8_t *jitData = kzvuDataMem();
    for (int q = 0; q < 1024; ++q)
        if (std::memcmp(jitData + q * 16, g_shadowData + q * 16, 16) != 0)
        {
            if (memFirst < 0)
                memFirst = q;
            ++memCount;
        }
    if (!pktSame)
        ++st.pktDiff;
    if (memCount)
        ++st.memDiff;
    if ((!pktSame || memCount) && g_verifyLog && (st.pktDiff + st.memDiff) <= 3u && g_verifyDetailed < 200u)
    {
        ++g_verifyDetailed;
        std::fprintf(g_verifyLog, "call %llu start 0x%x: packets %s, data memory %d qwords differ (first 0x%x)\n",
                     (unsigned long long)g_verifyCalls, startPcBytes, pktSame ? "same" : "DIFFER", memCount,
                     memFirst < 0 ? 0 : memFirst);
        if (memFirst >= 0)
        {
            uint32_t x[4], y[4];
            std::memcpy(x, g_shadowData + memFirst * 16, 16);
            std::memcpy(y, jitData + memFirst * 16, 16);
            std::fprintf(g_verifyLog, "  mem ref %08x %08x %08x %08x (%g %g %g %g)\n  mem jit %08x %08x %08x %08x (%g %g %g %g)\n",
                         x[0], x[1], x[2], x[3], asF(x[0]), asF(x[1]), asF(x[2]), asF(x[3]), y[0], y[1], y[2], y[3],
                         asF(y[0]), asF(y[1]), asF(y[2]), asF(y[3]));
        }
        if (!pktSame)
            logPacketDiff(startPcBytes, refPackets, jitPackets);
        std::fflush(g_verifyLog);
    }
    if (g_verifyLog && (g_verifyCalls % 2000u) == 0u)
    {
        std::fprintf(g_verifyLog, "-- summary after %llu calls (start: calls / packets differ / memory differs)\n",
                     (unsigned long long)g_verifyCalls);
        for (const auto &kv : g_verifyStats)
            std::fprintf(g_verifyLog, "   0x%04x: %llu / %llu / %llu\n", kv.first, (unsigned long long)kv.second.calls,
                         (unsigned long long)kv.second.pktDiff, (unsigned long long)kv.second.memDiff);
        std::fflush(g_verifyLog);
    }
}
} // namespace

uint32_t run(uint32_t startPcBytes, uint32_t top, uint32_t itop, uint32_t fbrst, uint64_t codeGeneration)
{
    // kzvu: VU1 must stay on the thread that first ran it (the JIT embeds per-thread state addresses).
    const std::thread::id me = std::this_thread::get_id();
    std::thread::id expected{};
    if (g_vu1Thread.compare_exchange_strong(expected, me))
        kzvuBindVu1Thread();
    else if (expected != me)
    {
        static bool warned = false;
        if (!warned)
            std::fprintf(stderr, "[vu1] warning: VU1 called from a second thread\n");
        warned = true;
    }

    if (codeGeneration != g_codeGeneration)
    {
        kzvuMicroWritten(0, kKzvuCodeSize);
        g_codeGeneration = codeGeneration;
    }
    kzvuSetFBRST(fbrst);
    kzvuSetTop(top, itop);
    std::vector<std::vector<uint8_t>> refPackets, jitPackets;
    const bool verify = g_verify && g_ref && g_refGs;
    if (verify)
    {
        verifyBefore(refPackets, startPcBytes, top, itop, fbrst);
        g_jitCapture = &jitPackets;
    }
    std::vector<std::vector<uint8_t>> catchPackets;
    const bool catching = g_catch && g_catchCount < 12u && g_memory;
    if (catching)
    {
        std::memcpy(g_catchData, g_memory->getVU1Data(), sizeof(g_catchData));
        for (int i = 0; i < 32; ++i)
        {
            kzvuGetVF(i, g_catchVF[i]);
            g_catchVI[i] = kzvuGetVI(i);
        }
        kzvuGetACC(g_catchAcc);
        g_catchTpc = kzvuTPC();
        g_catchPackets = &catchPackets;
    }
    const uint64_t c0 = kzvuCycles();
    kzvuExecute(startPcBytes, kSliceCycles);
    uint64_t cycles = kzvuCycles() - c0;
    while (kzvuRunning() && (kzvuVpuStat() & 0x0600u) == 0u && cycles < kProgramCycleLimit)
    {
        const uint64_t left = kProgramCycleLimit - cycles;
        kzvuContinue(left < kSliceCycles ? static_cast<uint32_t>(left) : kSliceCycles);
        cycles = kzvuCycles() - c0;
    }
    if (kzvuRunning() && (kzvuVpuStat() & 0x0600u) == 0u && ++g_watchdog <= 10u)
        std::fprintf(stderr, "[vu1] program start 0x%x ran past %u cycles (TPC 0x%x); left running\n", startPcBytes,
                     kProgramCycleLimit, kzvuTPC());
    if (catching)
    {
        g_catchPackets = nullptr;
        int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
        uint32_t zmax = 0, kicks = 0;
        for (auto &pk : catchPackets)
            packetBox(pk.data(), static_cast<uint32_t>(pk.size()), x0, y0, x1, y1, zmax, kicks);
        if (kicks > 0u && ((x1 - x0) > 1500 || (y1 - y0) > 1500))
        {
            char name[64];
            std::snprintf(name, sizeof(name), "tek-catch-%u.bin", g_catchCount);
            if (FILE *f = std::fopen(name, "wb"))
            {
                // 'CTC2' (2026-12-05): the 'CTCH' header plus the TPC an MSCNT continues at, the TPC after the run,
                // and FBRST (D/T-bit enables). Older 'CTCH' files have 8 words; their start TPC is VI[26] * 8.
                const uint32_t hdr[12] = {0x32435443u /*CTC2*/, startPcBytes, top, itop, static_cast<uint32_t>(cycles), kicks,
                                          static_cast<uint32_t>(catchPackets.size()), zmax, g_catchTpc, kzvuTPC(), fbrst, 0u};
                std::fwrite(hdr, 4, 12, f);
                std::fwrite(g_catchVF, 4, 128, f);
                std::fwrite(g_catchVI, 4, 32, f);
                std::fwrite(g_catchAcc, 4, 4, f);
                std::fwrite(g_catchData, 1, sizeof(g_catchData), f);   // VU1 data before the run
                std::fwrite(g_memory->getVU1Data(), 1, 16384, f);       // and after
                std::fwrite(g_memory->getVU1Code(), 1, 16384, f);
                for (auto &pk : catchPackets)
                {
                    const uint32_t len = static_cast<uint32_t>(pk.size());
                    std::fwrite(&len, 4, 1, f);
                    std::fwrite(pk.data(), 1, len, f);
                }
                std::fclose(f);
            }
            std::fprintf(stderr, "[catch] %s: program 0x%x (TPC 0x%x) top 0x%x itop 0x%x kicks %u box (%d,%d)-(%d,%d) zmax %u\n",
                         name, startPcBytes, g_catchTpc, top, itop, kicks, x0, y0, x1, y1, zmax);
            ++g_catchCount;
        }
    }
    ++g_calls;
    g_cycles += cycles;
    if (verify)
    {
        g_jitCapture = nullptr;
        verifyAfter(startPcBytes, refPackets, jitPackets);
    }
    return kzvuVpuStat() & 0x0600u;
}

bool vu0Active() { return g_vu0Active; }

void vu0Run(R5900Context *ctx, uint32_t startPcBytes, uint64_t codeGeneration)
{
    // From KillzoneRecomp-Extended src/kz_vu.cpp runVu0Direct (GPL-3.0+).
    if (codeGeneration != g_vu0CodeGeneration)
    {
        kzvu0MicroWritten(0, kKzvu0CodeSize);
        g_vu0CodeGeneration = codeGeneration;
    }
    Kzvu0Host host;
    host.vf = reinterpret_cast<uint32_t(*)[4]>(ctx->vu0_vf);
    host.vi = ctx->vi;
    host.acc = reinterpret_cast<uint32_t *>(&ctx->vu0_acc);
    host.status = &ctx->vu0_status;
    host.mac = &ctx->vu0_mac_flags;
    host.clip = &ctx->vu0_clip_flags;
    host.clip2 = &ctx->vu0_clip_flags2;
    host.r = reinterpret_cast<uint32_t *>(&ctx->vu0_r);
    host.i = reinterpret_cast<uint32_t *>(&ctx->vu0_i);
    host.q = reinterpret_cast<uint32_t *>(&ctx->vu0_q);
    // 1M cycles: far beyond any real VU0 program (at most 512 instruction pairs); only stops a runaway loop.
    const Kzvu0CallOut out = kzvu0Call(host, startPcBytes, 1u << 20, ctx->vu0_fbrst);
    ctx->vu0_tpc = out.tpc;
    ctx->vu0_vpu_stat = (ctx->vu0_vpu_stat & ~0xFFu) | out.vpuStat;
}
} // namespace tek_microvu
