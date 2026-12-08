// Based on Blackline Interactive implementation
#include "runtime/tek_trace.h"
#include "runtime/ps2_host_profile.h"
#include <cstdlib>
#include <cstdio>
#include <set>
#include "runtime/ps2_memory.h"
#include "runtime/ps2_vu_code_log.h"
#include <cstring>
#include <algorithm>
#include <vector>
#include <smmintrin.h> // SSE4.1 widening (the build targets x86-64-v2)

enum VIFCmd : uint8_t
{
    VIF_NOP = 0x00,
    VIF_STCYCL = 0x01,
    VIF_OFFSET = 0x02,
    VIF_BASE = 0x03,
    VIF_ITOP = 0x04,
    VIF_STMOD = 0x05,
    VIF_MSKPATH3 = 0x06,
    VIF_MARK = 0x07,
    VIF_FLUSHE = 0x10,
    VIF_FLUSH = 0x11,
    VIF_FLUSHA = 0x13,
    VIF_MSCAL = 0x14,
    VIF_MSCALF = 0x15,
    VIF_MSCNT = 0x17,
    VIF_STMASK = 0x20,
    VIF_STROW = 0x30,
    VIF_STCOL = 0x31,
    VIF_MPG = 0x4A,
    VIF_DIRECT = 0x50,
    VIF_DIRECTHL = 0x51,
};

namespace
{
    constexpr uint8_t kGifFmtImage = 2u;

    // TeKComps (Dec 5 night): 8- and 16-bit UNPACK widening with the format fixed at compile time: one load, one
    // pmovsx/pmovzx and one store per vector (the run-time-sized version was a call per vector).
    template <uint32_t BYTES>
    inline __m128i tekLoadLow(const uint8_t *s)
    {
        if constexpr (BYTES == 8u)
            return _mm_loadl_epi64(reinterpret_cast<const __m128i *>(s));
        else if constexpr (BYTES == 6u)
        {
            uint32_t a; uint16_t b;
            std::memcpy(&a, s, 4u); std::memcpy(&b, s + 4, 2u);
            return _mm_cvtsi64_si128(static_cast<long long>(a | (static_cast<uint64_t>(b) << 32)));
        }
        else if constexpr (BYTES == 4u)
        {
            uint32_t a; std::memcpy(&a, s, 4u);
            return _mm_cvtsi32_si128(static_cast<int>(a));
        }
        else if constexpr (BYTES == 3u)
        {
            uint16_t a; std::memcpy(&a, s, 2u);
            return _mm_cvtsi32_si128(static_cast<int>(a | (static_cast<uint32_t>(s[2]) << 16)));
        }
        else if constexpr (BYTES == 2u)
        {
            uint16_t a; std::memcpy(&a, s, 2u);
            return _mm_cvtsi32_si128(static_cast<int>(a));
        }
        else
            return _mm_cvtsi32_si128(static_cast<int>(s[0]));
    }

    template <bool B16, bool ZX>
    inline __m128i tekWiden(__m128i x)
    {
        if constexpr (B16)
            return ZX ? _mm_cvtepu16_epi32(x) : _mm_cvtepi16_epi32(x);
        else
            return ZX ? _mm_cvtepu8_epi32(x) : _mm_cvtepi8_epi32(x);
    }

    // Writes `count` vectors like the general UNPACK loop with no mask / row add / fill (V3 takes W from the next
    // element when there is one, V2 repeats X,Y, S fills every lane).
    template <bool B16, bool ZX, uint32_t LANES>
    void tekWidenRun(uint8_t *vu, const uint8_t *srcBase, const uint8_t *dataEnd, uint32_t count, uint32_t &cyclePos,
                     uint32_t &blockBase, uint32_t wl, uint32_t cl)
    {
        constexpr uint32_t laneBytes = B16 ? 2u : 1u;
        constexpr uint32_t stride = LANES * laneBytes;
        constexpr uint32_t loadLanes = LANES == 3u ? 4u : LANES;
        for (uint32_t i = 0u; i < count; ++i)
        {
            uint8_t *const dest = vu + ((blockBase + cyclePos) & 0x3FFu) * 16u;
            const uint8_t *const src = srcBase + i * stride;
            if (++cyclePos == wl)
            {
                cyclePos = 0u;
                blockBase += cl;
            }
            if constexpr (LANES == 3u)
            {
                if (src + 4u * laneBytes > dataEnd) // at the very end of the data: X, Y, Z only, W stays
                {
                    const __m128i v = tekWiden<B16, ZX>(tekLoadLow<3u * laneBytes>(src));
                    alignas(16) uint8_t out[16];
                    _mm_store_si128(reinterpret_cast<__m128i *>(out), v);
                    std::memcpy(dest, out, 12u);
                    continue;
                }
            }
            __m128i v = tekWiden<B16, ZX>(tekLoadLow<loadLanes * laneBytes>(src));
            if constexpr (LANES == 2u)
                v = _mm_shuffle_epi32(v, _MM_SHUFFLE(1, 0, 1, 0));
            else if constexpr (LANES == 1u)
                v = _mm_shuffle_epi32(v, 0);
            _mm_storeu_si128(reinterpret_cast<__m128i *>(dest), v);
        }
    }

    using TekWidenFn = void (*)(uint8_t *, const uint8_t *, const uint8_t *, uint32_t, uint32_t &, uint32_t &, uint32_t,
                                uint32_t);
    // [16-bit][zero extend][lanes - 1]
    constexpr TekWidenFn kTekWiden[2][2][4] = {
        {{tekWidenRun<false, false, 1>, tekWidenRun<false, false, 2>, tekWidenRun<false, false, 3>, tekWidenRun<false, false, 4>},
         {tekWidenRun<false, true, 1>, tekWidenRun<false, true, 2>, tekWidenRun<false, true, 3>, tekWidenRun<false, true, 4>}},
        {{tekWidenRun<true, false, 1>, tekWidenRun<true, false, 2>, tekWidenRun<true, false, 3>, tekWidenRun<true, false, 4>},
         {tekWidenRun<true, true, 1>, tekWidenRun<true, true, 2>, tekWidenRun<true, true, 3>, tekWidenRun<true, true, 4>}}};

    // TeKComps (2026-12-05): UNPACK with PCSX2's semantics (Vif_Unpack.cpp vifUnpackSetup / _nVifUnpackLoop; ported via
    // KillzoneRecomp-Extended patches/ps2recomp/0010, GPL-3.0+). Used for VIF0, which before handled only 32-bit
    // UNPACKs. TEK_VIF0_UNPACK=legacy keeps the old VIF0 code (A/B).
    constexpr uint8_t kVifGsize[16] = {4, 2, 1, 0, 8, 4, 2, 0, 12, 6, 3, 0, 16, 8, 4, 2};

    uint32_t vifUnpackSourceBytes(const VIFRegisters &regs, uint32_t cmd)
    {
        uint32_t num = (cmd >> 16) & 0xFFu;
        if (num == 0u)
            num = 256u;
        const uint32_t cl = regs.cycle & 0xFFu;
        const uint32_t wl = ((regs.cycle >> 8) & 0xFFu) ? ((regs.cycle >> 8) & 0xFFu) : 256u;
        const uint32_t n = (wl <= cl) ? num : cl * (num / wl) + std::min(num % wl, cl);
        return (n * kVifGsize[(cmd >> 24) & 0xFu] + 3u) & ~3u;
    }

    void vifUnpackPcsx2(uint8_t *vuMem, uint32_t vuMemSize, VIFRegisters &regs, uint32_t cmd, const uint8_t *data,
                        uint32_t dataBytes, bool addTops)
    {
        const uint32_t upk = (cmd >> 24) & 0x1Fu;
        const uint32_t vnvl = upk & 0xFu;
        const bool doMask = (upk & 0x10u) != 0u;
        const bool usn = (cmd & 0x4000u) != 0u;
        const uint32_t vsize = kVifGsize[vnvl];
        if (vsize == 0u)
            return;
        uint32_t num = (cmd >> 16) & 0xFFu;
        if (num == 0u)
            num = 256u;
        const uint32_t cl = regs.cycle & 0xFFu;
        const uint32_t wl = ((regs.cycle >> 8) & 0xFFu) ? ((regs.cycle >> 8) & 0xFFu) : 256u;
        const bool isFill = cl < wl;
        const uint32_t mode = (vnvl == 15u) ? 0u : (regs.mode & 3u);
        uint32_t addr = cmd & 0x3FFu;
        if (addTops && (cmd & 0x8000u) != 0u)
            addr += regs.tops;
        addr = (addr << 4) & (vuMemSize - 16u);
        const uint32_t skipBytes = isFill ? 0u : (cl - wl) * 16u;
        const uint32_t vl = vnvl & 3u;
        const uint32_t vn = vnvl >> 2;
        auto element = [&](uint32_t offset, uint32_t index) -> uint32_t
        {
            const uint32_t bytes = 4u >> vl;
            const uint32_t at = offset + index * bytes;
            if (at + bytes > dataBytes)
                return 0u;
            if (vl == 0u)
            {
                uint32_t v;
                std::memcpy(&v, data + at, 4);
                return v;
            }
            if (vl == 1u)
            {
                uint16_t v;
                std::memcpy(&v, data + at, 2);
                return usn ? static_cast<uint32_t>(v) : static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(v)));
            }
            const uint8_t v = data[at];
            return usn ? static_cast<uint32_t>(v) : static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(v)));
        };
        uint32_t src = 0u, vcl = 0u;
        for (uint32_t n = 0; n < num; ++n)
        {
            uint32_t in[4];
            if (vnvl == 15u)
            {
                uint16_t v = 0;
                if (src + 2u <= dataBytes)
                    std::memcpy(&v, data + src, 2);
                in[0] = (v & 0x001Fu) << 3;
                in[1] = (v & 0x03E0u) >> 2;
                in[2] = (v & 0x7C00u) >> 7;
                in[3] = (v & 0x8000u) >> 8;
            }
            else if (vn == 0u)
                in[0] = in[1] = in[2] = in[3] = element(src, 0);
            else if (vn == 1u)
            {
                in[0] = in[2] = element(src, 0);
                in[1] = in[3] = element(src, 1);
            }
            else
                for (uint32_t c = 0; c < 4u; ++c)
                    in[c] = element(src, c);
            uint32_t *dest = reinterpret_cast<uint32_t *>(vuMem + (addr & (vuMemSize - 16u)));
            const uint32_t maskCycle = vcl < 3u ? vcl : 3u;
            for (uint32_t f = 0; f < 4u; ++f)
            {
                const uint32_t m = doMask ? (regs.mask >> (maskCycle * 8u + f * 2u)) & 3u : 0u;
                switch (m)
                {
                case 0:
                    switch (mode)
                    {
                    case 1: dest[f] = in[f] + regs.row[f]; break;
                    case 2: regs.row[f] += in[f]; dest[f] = regs.row[f]; break;
                    case 3: regs.row[f] = in[f]; dest[f] = in[f]; break;
                    default: dest[f] = in[f]; break;
                    }
                    break;
                case 1: dest[f] = regs.row[f]; break;
                case 2: dest[f] = regs.col[maskCycle]; break;
                default: break;
                }
            }
            addr += 16u;
            ++vcl;
            if (isFill)
            {
                if (vcl <= cl)
                    src += vsize;
                else if (vcl == wl)
                    vcl = 0u;
            }
            else
            {
                src += vsize;
                if (vcl >= wl)
                {
                    addr += skipBytes;
                    vcl = 0u;
                }
            }
        }
        regs.num = 0u;
    }

    struct Vif0Stats
    {
        uint64_t unpacks = 0, oldWouldSkip = 0, dropped = 0;
    };
    Vif0Stats g_vif0Stats;

    uint32_t pendingGifImageQwc(const uint8_t *data, uint32_t sizeBytes)
    {
        if (!data || sizeBytes < 16u)
            return 0u;

        uint32_t offset = 0u;
        while (offset + 16u <= sizeBytes)
        {
            uint64_t tagLo = 0u;
            std::memcpy(&tagLo, data + offset, sizeof(tagLo));
            offset += 16u;

            const uint32_t nloop = static_cast<uint32_t>(tagLo & 0x7FFFu);
            const uint8_t flg = static_cast<uint8_t>((tagLo >> 58) & 0x3u);
            uint32_t nreg = static_cast<uint32_t>((tagLo >> 60) & 0xFu);
            if (nreg == 0u)
                nreg = 16u;

            uint64_t payloadBytes = 0u;
            if (flg == 0u) // PACKED
            {
                payloadBytes = static_cast<uint64_t>(nloop) * nreg * 16ull;
            }
            else if (flg == 1u) // REGLIST, padded to a quadword
            {
                payloadBytes = static_cast<uint64_t>(nloop) * nreg * 8ull;
                payloadBytes = (payloadBytes + 15ull) & ~15ull;
            }
            else if (flg == kGifFmtImage)
            {
                payloadBytes = static_cast<uint64_t>(nloop) * 16ull;
                const uint64_t availableBytes = sizeBytes - offset;
                if (payloadBytes > availableBytes)
                {
                    return static_cast<uint32_t>((payloadBytes - availableBytes) / 16ull);
                }
            }
            else
            {
                return 0u;
            }

            if (payloadBytes > static_cast<uint64_t>(sizeBytes - offset))
                return 0u;
            offset += static_cast<uint32_t>(payloadBytes);
        }

        return 0u;
    }
}

void PS2Memory::processVIF0Data(uint32_t srcPhys, uint32_t sizeBytes)
{
    if (sizeBytes == 0u || srcPhys >= PS2_RAM_BACKING_SIZE)
        return;

    const uint64_t requestedEnd = static_cast<uint64_t>(srcPhys) + static_cast<uint64_t>(sizeBytes);
    if (requestedEnd > static_cast<uint64_t>(PS2_RAM_BACKING_SIZE))
        sizeBytes = PS2_RAM_BACKING_SIZE - srcPhys;

    processVIF0Data(m_rdram + srcPhys, sizeBytes);
}

void PS2Memory::processVIF0Data(const uint8_t *data, uint32_t sizeBytes)
{
    if (sizeBytes == 0u)
        return;

    uint32_t pos = 0;
    while (pos + 4 <= sizeBytes)
    {
        uint32_t cmd = 0u;
        std::memcpy(&cmd, data + pos, sizeof(cmd));
        pos += 4u;

        const uint8_t opcode = static_cast<uint8_t>((cmd >> 24) & 0x7Fu);
        const uint16_t imm = static_cast<uint16_t>(cmd & 0xFFFFu);
        const uint8_t num = static_cast<uint8_t>((cmd >> 16) & 0xFFu);
        const bool irq = (cmd & 0x80000000u) != 0u;

        vif0_regs.code = cmd;
        vif0_regs.num = num;
        if (irq)
            vif0_regs.stat |= (1u << 11);

        if (opcode == VIF_NOP)
        {
            continue;
        }
        else if (opcode == VIF_STCYCL)
        {
            vif0_regs.cycle = imm;
            continue;
        }
        else if (opcode == VIF_ITOP)
        {
            vif0_regs.itops = imm & 0x3FFu;
            continue;
        }
        else if (opcode == VIF_STMOD)
        {
            vif0_regs.mode = imm & 3u;
            continue;
        }
        else if (opcode == VIF_MARK)
        {
            vif0_regs.mark = imm;
            vif0_regs.stat |= (1u << 6);
            continue;
        }
        else if (opcode == VIF_FLUSHE || opcode == VIF_FLUSH || opcode == VIF_FLUSHA)
        {
            continue;
        }
        else if (opcode == VIF_STMASK)
        {
            if (pos + 4u > sizeBytes)
                break;
            std::memcpy(&vif0_regs.mask, data + pos, sizeof(vif0_regs.mask));
            pos += 4u;
            continue;
        }
        else if (opcode == VIF_STROW)
        {
            if (pos + 16u > sizeBytes)
                break;
            std::memcpy(vif0_regs.row, data + pos, 16u);
            pos += 16u;
            continue;
        }
        else if (opcode == VIF_STCOL)
        {
            if (pos + 16u > sizeBytes)
                break;
            std::memcpy(vif0_regs.col, data + pos, 16u);
            pos += 16u;
            continue;
        }
        else if (opcode == VIF_MPG)
        {
            const uint32_t destAddr = static_cast<uint32_t>(imm & 0x1FFu) * 8u;
            const uint32_t instructionCount = (num == 0u) ? 256u : static_cast<uint32_t>(num);
            const uint32_t mpgBytes = instructionCount * 8u;
            uint32_t copyBytes = 0u;
            if (m_vu0Code && destAddr < PS2_VU0_CODE_SIZE && mpgBytes > 0u)
            {
                copyBytes = mpgBytes;
                if (destAddr + copyBytes > PS2_VU0_CODE_SIZE)
                    copyBytes = PS2_VU0_CODE_SIZE - destAddr;
                if (pos + copyBytes <= sizeBytes)
                {
                    std::memcpy(m_vu0Code + destAddr, data + pos, copyBytes);
                    markVU0CodeModified();
                }
            }

            pos += mpgBytes;
            if (pos > sizeBytes)
                break;
            continue;
        }
        else if ((opcode & 0x60u) == 0x60u)
        {
            const uint8_t vn = static_cast<uint8_t>((opcode >> 2) & 0x3u);
            const uint8_t vl = static_cast<uint8_t>(opcode & 0x3u);
            const int components = static_cast<int>(vn) + 1;
            int bitsPerComponent = 32;
            switch (vl)
            {
            case 0:
                bitsPerComponent = 32;
                break;
            case 1:
                bitsPerComponent = 16;
                break;
            case 2:
                bitsPerComponent = 8;
                break;
            case 3:
                bitsPerComponent = (vn == 3u) ? 4 : 16;
                break;
            default:
                break;
            }
            const int bitsPerVector = (vl == 3u && vn == 3u) ? 16 : (components * bitsPerComponent);
            uint32_t bytesPerVector = static_cast<uint32_t>((bitsPerVector + 7) / 8);
            const uint32_t writeVectorCount = (num == 0u) ? 256u : static_cast<uint32_t>(num);
            uint32_t cl = vif0_regs.cycle & 0xFFu;
            uint32_t wl = (vif0_regs.cycle >> 8) & 0xFFu;
            if (cl == 0u)
                cl = 1u;
            if (wl == 0u)
                wl = 1u;
            uint32_t sourceVectorCount = writeVectorCount;
            if (cl < wl)
            {
                const uint32_t fullBlocks = writeVectorCount / wl;
                uint32_t remainder = writeVectorCount % wl;
                if (remainder > cl)
                    remainder = cl;
                sourceVectorCount = fullBlocks * cl + remainder;
            }
            uint32_t totalBytes = sourceVectorCount * bytesPerVector;
            totalBytes = (totalBytes + 3u) & ~3u;

            static const bool legacyVif0 = []
            {
                const char *v = std::getenv("TEK_VIF0_UNPACK");
                return v && std::strcmp(v, "legacy") == 0;
            }();
            ++g_vif0Stats.unpacks;
            if (vl != 0u || (opcode & 0x10u) != 0u || (vif0_regs.mode & 3u) != 0u)
            {
                if (++g_vif0Stats.oldWouldSkip <= 20u)
                    std::fprintf(stderr, "[vif0] UNPACK vn=%u vl=%u num=%u mask=%u mode=%u usn=%u (the old VIF0 code %s)\n",
                                 static_cast<unsigned>(vn), static_cast<unsigned>(vl), writeVectorCount,
                                 (opcode & 0x10u) ? 1u : 0u, vif0_regs.mode & 3u, (imm & 0x4000u) ? 1u : 0u,
                                 vl != 0u ? "skipped it" : "ignored mask/mode");
            }
            if (!legacyVif0)
            {
                const uint32_t srcBytes = vifUnpackSourceBytes(vif0_regs, cmd);
                if (m_vu0Data && pos + srcBytes <= sizeBytes)
                    vifUnpackPcsx2(m_vu0Data, PS2_VU0_DATA_SIZE, vif0_regs, cmd, data + pos, srcBytes, false);
                pos += srcBytes;
                if (pos > sizeBytes)
                    break;
                continue;
            }

            if (m_vu0Data && pos + totalBytes <= sizeBytes && vl == 0u)
            {
                uint32_t vuAddr = static_cast<uint32_t>(imm & 0x3FFu);
                if ((imm & 0x8000u) != 0u)
                    vuAddr = (vuAddr + (vif0_regs.tops & 0x3FFu)) & 0x3FFu;
                const uint8_t *srcBase = data + pos;
                uint32_t srcIndex = 0u;
                for (uint32_t writeIndex = 0; writeIndex < writeVectorCount; ++writeIndex)
                {
                    const uint32_t cyclePos = writeIndex % wl;
                    const bool sourceAvailable = (cl >= wl) || (cyclePos < cl);
                    uint32_t destVec = (cl >= wl) ? ((vuAddr + (writeIndex / wl) * cl + cyclePos) & 0x3FFu)
                                                  : ((vuAddr + writeIndex) & 0x3FFu);
                    const uint32_t destOff = destVec * 16u;
                    if (destOff + 16u > PS2_VU0_DATA_SIZE)
                    {
                        if (sourceAvailable && srcIndex < sourceVectorCount)
                            ++srcIndex;
                        continue;
                    }
                    if (!sourceAvailable || srcIndex >= sourceVectorCount)
                        continue;
                    const uint8_t *srcVec = srcBase + srcIndex * bytesPerVector;
                    ++srcIndex;
                    uint32_t lanes[4] = {0u, 0u, 0u, 0u};
                    std::memcpy(lanes, m_vu0Data + destOff, sizeof(lanes));
                    const uint32_t limit = (components > 4) ? 4u : static_cast<uint32_t>(components);
                    for (uint32_t c = 0; c < limit; ++c)
                    {
                        uint32_t scalar = 0u;
                        std::memcpy(&scalar, srcVec + c * 4u, sizeof(scalar));
                        lanes[c] = scalar;
                    }
                    _mm_storeu_si128(reinterpret_cast<__m128i *>(m_vu0Data + destOff), _mm_loadu_si128(reinterpret_cast<const __m128i *>(lanes)));
                }
            }
            pos += totalBytes;
            if (pos > sizeBytes)
                break;
            continue;
        }
        else
        {
            // TeKComps: an unhandled VIF0 command ends this stream (as before); say so, it drops the rest.
            if (++g_vif0Stats.dropped <= 20u)
                std::fprintf(stderr, "[vif0] unhandled VIFcode 0x%08x (opcode 0x%02x): rest of the VIF0 transfer (%u bytes) dropped\n",
                             cmd, static_cast<unsigned>(opcode), sizeBytes - pos);
            break;
        }
    }
}

void PS2Memory::processVIF1Data(uint32_t srcPhys, uint32_t sizeBytes)
{
    if (sizeBytes == 0u || srcPhys >= PS2_RAM_BACKING_SIZE)
        return;

    const uint64_t requestedEnd = static_cast<uint64_t>(srcPhys) + static_cast<uint64_t>(sizeBytes);
    if (requestedEnd > static_cast<uint64_t>(PS2_RAM_BACKING_SIZE))
        sizeBytes = PS2_RAM_BACKING_SIZE - srcPhys;

    processVIF1Data(m_rdram + srcPhys, sizeBytes);
}

void PS2Memory::processVIF1Data(const uint8_t *data, uint32_t sizeBytes)
{
    if (sizeBytes == 0u)
        return;

    uint32_t pos = 0;

    while (pos + 4 <= sizeBytes)
    {
        if (m_vif1PendingPath2ImageQwc != 0u)
        {
            const uint32_t availableQw = (sizeBytes - pos) / 16u;
            if (availableQw == 0u)
            {
                break;
            }

            const uint32_t chunkQw = std::min<uint32_t>(m_vif1PendingPath2ImageQwc, availableQw);
            std::vector<uint8_t> imagePacket(16u + static_cast<size_t>(chunkQw) * 16u, 0u);
            const uint64_t imageTag =
                static_cast<uint64_t>(chunkQw & 0x7FFFu) |
                ((m_vif1PendingPath2ImageQwc == chunkQw) ? (1ull << 15) : 0ull) |
                (static_cast<uint64_t>(kGifFmtImage) << 58);
            std::memcpy(imagePacket.data(), &imageTag, sizeof(imageTag));
            std::memcpy(imagePacket.data() + 16u, data + pos, static_cast<size_t>(chunkQw) * 16u);
            submitGifPacket(GifPathId::Path2, imagePacket.data(), static_cast<uint32_t>(imagePacket.size()), true, m_vif1PendingPath2DirectHl);

            pos += chunkQw * 16u;
            m_vif1PendingPath2ImageQwc -= chunkQw;
            if (m_vif1PendingPath2ImageQwc == 0u)
            {
                m_vif1PendingPath2DirectHl = false;
            }
            continue;
        }

        uint32_t cmd;
        memcpy(&cmd, data + pos, 4);
        pos += 4;

        uint8_t opcode = (cmd >> 24) & 0x7F;
        uint16_t imm = cmd & 0xFFFF;
        uint8_t num = (cmd >> 16) & 0xFF;
        const bool irq = (cmd & 0x80000000u) != 0u;

        // Track most-recent command for VIFn_CODE emulation.
        vif1_regs.code = cmd;
        vif1_regs.num = num;
        if (irq)
            vif1_regs.stat |= (1u << 11); // INT

        if (opcode == VIF_NOP)
        {
            continue;
        }
        else if (opcode == VIF_STCYCL)
        {
            vif1_regs.cycle = imm;
            continue;
        }
        else if (opcode == VIF_OFFSET)
        {
            // VIF double-buffer setup. OFFSET clears DBF and resets TOPS to BASE.
            // Do not rewrite BASE from the previous TOPS value.
            vif1_regs.ofst = imm & 0x3FFu;
            vif1_regs.tops = vif1_regs.base & 0x3FFu;
            vif1_regs.stat &= ~(1u << 7); // clear DBF
            continue;
        }
        else if (opcode == VIF_BASE)
        {
            // BASE only updates the base register. TOPS changes on OFFSET/MSCAL.
            vif1_regs.base = imm & 0x3FFu;
            continue;
        }
        else if (opcode == VIF_ITOP)
        {
            // ITOP VIFcode writes pending ITOPS; VU XITOP observes it after MSCAL/MSCNT.
            vif1_regs.itops = imm & 0x3FFu;
            continue;
        }
        else if (opcode == VIF_STMOD)
        {
            vif1_regs.mode = imm & 3u;
            continue;
        }
        else if (opcode == VIF_MSKPATH3)
        {
            // VIF command docs: MSKPATH3 uses IMMEDIATE bit 15.
            const bool wasMasked = m_path3Masked;
            m_path3Masked = (imm & 0x8000u) != 0u;
            if (tektrace::on())
            {
                uint32_t info[2] = {static_cast<uint32_t>(m_path3MaskedFifo.size()), 0u};
                for (const auto &e : m_path3MaskedFifo)
                    info[1] += static_cast<uint32_t>(e.size());
                info[1] -= static_cast<uint32_t>(m_path3MaskedFifo.empty() ? 0u : std::min(m_path3FrontOffset, m_path3MaskedFifo.front().size()));
                tektrace::rec('M', m_path3Masked ? 1u : 0u, info, 8u);
            }
            if (wasMasked && !m_path3Masked)
            {
                // TeKComps (from our build-29 port): texture streaming. The Punisher queues one big PATH3 transfer
                // holding many textures and opens the mask once per texture from the VIF1 list; on hardware each
                // opening lets the current GIF packet through (up to its EOP). Releasing the whole queue uploads
                // every texture before the first draw. OFF by default (TEK_PATH3_ONE_PACKET=1 turns it on): on this engine it made the menus worse.
                // 2026-12-05 trace (tek-trace.bin, profiles screen): every frame has exactly as many openings as GS
                // packets (EOP) in the queued transfer (11/11, 12/12), and the draws use the textures in that order;
                // releasing all at once overwrote reused areas (3490, 38A0 uploaded twice a frame). One packet per
                // opening is now the default; TEK_PATH3_FLUSH_ALL=1 brings back the old release.
                static const bool flushAll = std::getenv("TEK_PATH3_FLUSH_ALL") != nullptr;
                if (flushAll || m_path3MaskedFifo.empty())
                {
                    flushMaskedPath3Packets();
                }
                else
                {
                    // what is left of the front transfer (m_path3FrontOffset bytes of it already went out)
                    std::vector<uint8_t> &frontVec = m_path3MaskedFifo.front();
                    const size_t frontStart = std::min(m_path3FrontOffset, frontVec.size());
                    const uint8_t *frontData = frontVec.data() + frontStart;
                    const size_t frontSize = frontVec.size() - frontStart;
                    size_t off = 0;
                    bool sawEop = false;
                    while (off + 16u <= frontSize && !sawEop)
                    {
                        uint64_t tagLo = 0;
                        std::memcpy(&tagLo, frontData + off, 8);
                        const uint64_t nloop = tagLo & 0x7FFFull;
                        const uint32_t flg = static_cast<uint32_t>((tagLo >> 58) & 3ull);
                        uint64_t nreg = (tagLo >> 60) & 0xFull;
                        if (nreg == 0)
                            nreg = 16;
                        uint64_t body = 0;
                        if (flg == 0u)
                            body = nloop * nreg * 16ull;
                        else if (flg == 1u)
                            body = ((nloop * nreg + 1ull) / 2ull) * 16ull;
                        else
                            body = nloop * 16ull;
                        off += 16u + static_cast<size_t>(body);
                        sawEop = ((tagLo >> 15) & 1ull) != 0ull;
                    }
                    if (off > frontSize)
                        off = frontSize;
                    if (off >= 16u)
                    {
                        if (m_gifArbiter)
                        {
                            m_gifArbiter->submit(GifPathId::Path3, frontData, static_cast<uint32_t>(off), false);
                            m_gifArbiter->drain();
                        }
                        else if (m_gifPacketCallback)
                            m_gifPacketCallback(frontData, static_cast<uint32_t>(off));
                    }
                    if (off >= frontSize)
                    {
                        m_path3MaskedFifo.erase(m_path3MaskedFifo.begin());
                        if (!m_path3MaskedEpoch.empty())
                            m_path3MaskedEpoch.erase(m_path3MaskedEpoch.begin());
                        m_path3FrontOffset = 0u;
                    }
                    else
                        m_path3FrontOffset = frontStart + off; // (was: erase the sent bytes, moving the rest up)
                }
            }
            continue;
        }
        else if (opcode == VIF_MARK)
        {
            vif1_regs.mark = imm;
            vif1_regs.stat |= (1u << 6); // MRK
            continue;
        }
        else if (opcode == VIF_FLUSHE || opcode == VIF_FLUSH || opcode == VIF_FLUSHA)
        {
            continue;
        }
        else if (opcode == VIF_MSCAL || opcode == VIF_MSCALF)
        {
            uint32_t startPC = (uint32_t)imm * 8u;

            const uint32_t runTop = vif1_regs.tops & 0x3FFu;
            const uint32_t runItop = vif1_regs.itops & 0x3FFu;
            vif1_regs.top = runTop;
            vif1_regs.itop = runItop;

            const bool dbf = (vif1_regs.stat & (1u << 7)) != 0u;
            if (dbf)
                vif1_regs.tops = vif1_regs.base & 0x3FFu;
            else
                vif1_regs.tops = (vif1_regs.base + vif1_regs.ofst) & 0x3FFu;
            vif1_regs.stat ^= (1u << 7); // toggle DBF

            if (m_vu1MscalCallback)
                m_vu1MscalCallback(startPC, runTop, runItop);
            continue;
        }
        else if (opcode == VIF_MSCNT)
        {
            const uint32_t runTop = vif1_regs.tops & 0x3FFu;
            const uint32_t runItop = vif1_regs.itops & 0x3FFu;
            vif1_regs.top = runTop;
            vif1_regs.itop = runItop;

            const bool dbf = (vif1_regs.stat & (1u << 7)) != 0u;
            if (dbf)
                vif1_regs.tops = vif1_regs.base & 0x3FFu;
            else
                vif1_regs.tops = (vif1_regs.base + vif1_regs.ofst) & 0x3FFu;
            vif1_regs.stat ^= (1u << 7); // toggle DBF

            if (m_vu1MscntCallback)
                m_vu1MscntCallback(runTop, runItop);
            continue;
        }
        else if (opcode == VIF_STMASK)
        {
            if (pos + 4 > sizeBytes)
                break;
            uint32_t maskValue = 0;
            std::memcpy(&maskValue, data + pos, sizeof(maskValue));
            vif1_regs.mask = maskValue;
            pos += 4;
            continue;
        }
        else if (opcode == VIF_STROW)
        {
            if (pos + 16 > sizeBytes)
                break;
            std::memcpy(vif1_regs.row, data + pos, 16);
            pos += 16;
            continue;
        }
        else if (opcode == VIF_STCOL)
        {
            if (pos + 16 > sizeBytes)
                break;
            std::memcpy(vif1_regs.col, data + pos, 16);
            pos += 16;
            continue;
        }
        else if (opcode == VIF_MPG)
        {
            uint32_t destAddr = (uint32_t)imm * 8u;
            const uint32_t instructionCount = (num == 0u) ? 256u : static_cast<uint32_t>(num);
            const uint32_t mpgBytes = instructionCount * 8u;
            if (m_vu1Code && destAddr < PS2_VU1_CODE_SIZE && mpgBytes > 0)
            {
                uint32_t copyBytes = mpgBytes;
                if (destAddr + copyBytes > PS2_VU1_CODE_SIZE)
                    copyBytes = PS2_VU1_CODE_SIZE - destAddr;
                if (pos + copyBytes <= sizeBytes)
                {
                    // VENDETTA_VULOG=1: each distinct VU1 microprogram upload (MPG) — where it came from in EE RAM,
                    // where it goes in VU1 code memory, its size and a hash (are the programs in the executable?)
                    static const bool vuLog = std::getenv("VENDETTA_VULOG") != nullptr;
                    if (vuLog)
                    {
                        static std::set<uint64_t> seen;
                        uint64_t hash = 1469598103934665603ull;
                        for (uint32_t i = 0; i < copyBytes; ++i)
                            hash = (hash ^ data[pos + i]) * 1099511628211ull;
                        const uint8_t *rdram = m_rdram;
                        const uint64_t source = (data + pos >= rdram && data + pos < rdram + PS2_RAM_BACKING_SIZE)
                                                    ? static_cast<uint64_t>(data + pos - rdram)
                                                    : ~0ull;
                        if (seen.insert(hash ^ (static_cast<uint64_t>(destAddr) << 48)).second)
                            std::fprintf(stderr, "[vulog] MPG src=0x%llx dest=0x%x bytes=%u hash=%016llx%c",
                                         static_cast<unsigned long long>(source), destAddr, copyBytes,
                                         static_cast<unsigned long long>(hash), 10);
                    }
                    // TeKComps: TEK_VU1DUMP=<file>: every distinct (VU address, program) upload, appended as
                    // [u32 dest][u32 bytes][code] - the input for compiling this game's VU1 programs (tools vu1_tek.py)
                    static const char *s_tekVuDump = std::getenv("TEK_VU1DUMP");
                    if (s_tekVuDump && *s_tekVuDump)
                    {
                        static std::set<uint64_t> s_tekSeen;
                        uint64_t hash = 1469598103934665603ull;
                        for (uint32_t i = 0; i < copyBytes; ++i)
                            hash = (hash ^ data[pos + i]) * 1099511628211ull;
                        hash ^= static_cast<uint64_t>(destAddr) << 48;
                        if (s_tekSeen.insert(hash).second)
                        {
                            if (std::FILE *f = std::fopen(s_tekVuDump, "ab"))
                            {
                                const uint32_t header[2] = {destAddr, copyBytes};
                                std::fwrite(header, 4, 2, f);
                                std::fwrite(data + pos, 1, copyBytes, f);
                                std::fclose(f);
                            }
                        }
                    }
                    // The game sends its programs again and again; bytes that are already there change nothing, and
                    // marking them modified made the VU1 decode cache re-decode all of code memory each time.
                    ps2_host_profile::count(ps2_host_profile::Vu1CodeUploads);
                    if (std::memcmp(m_vu1Code + destAddr, data + pos, copyBytes) != 0)
                    {
                        std::memcpy(m_vu1Code + destAddr, data + pos, copyBytes);
                        ps2_vu_code_log::record(this, getVU1CodeGeneration() + 1u, destAddr, destAddr + copyBytes);
                        markVU1CodeModified();
                    }
                    else
                    {
                        ps2_host_profile::count(ps2_host_profile::Vu1CodeUploadsSame);
                    }
                }
            }
            pos += mpgBytes;
            if (pos > sizeBytes)
                break;
            continue;
        }
        else if (opcode == VIF_DIRECT || opcode == VIF_DIRECTHL)
        {
            uint32_t qwCount = imm;
            if (qwCount == 0)
                qwCount = 65536;
            const uint32_t availableQw = (sizeBytes - pos) / 16u;
            const bool truncated = qwCount > availableQw;
            if (qwCount > availableQw)
                qwCount = availableQw;

            if (qwCount > 0)
            {
                const bool directHl = (opcode == VIF_DIRECTHL);
                // An IMAGE tag whose data comes in a later DIRECT is continued by the GS's per-path GIF tag state
                // (GS::processGIFPacket). The VIF used to wrap the next bytes of its own stream in a new IMAGE tag
                // instead — before decoding them, so the next DMA tag's VIFcodes (TTE) went to the GS as pixels and
                // the stream fell out of step (Def Jam Vendetta's font: a glyph quadword read as a GIF tag with
                // NLOOP 0x7FFF then swallowed every later frame's text).
                submitGifPacket(GifPathId::Path2, data + pos, qwCount * 16, true, directHl);
            }

            pos += qwCount * 16;
            if (truncated)
            {
                pos = sizeBytes;
                break;
            }
            continue;
        }
        else if ((opcode & 0x60) == 0x60)
        {
            uint8_t vn = (opcode >> 2) & 0x3;
            uint8_t vl = opcode & 0x3;
            const bool maskEnable = (opcode & 0x10u) != 0u;
            int components = vn + 1;
            int bitsPerComponent = 32;
            switch (vl)
            {
            case 0:
                bitsPerComponent = 32;
                break;
            case 1:
                bitsPerComponent = 16;
                break;
            case 2:
                bitsPerComponent = 8;
                break;
            case 3:
                bitsPerComponent = (vn == 3) ? 4 : 16;
                break;
            default:
                break;
            }
            int bitsPerVector = (vl == 3 && vn == 3) ? 16 : (components * bitsPerComponent);
            uint32_t bytesPerVector = (bitsPerVector + 7) / 8;
            // UNPACK semantics: NUM is 8-bit and NUM==0 means 256 vectors (writes).
            const uint32_t writeVectorCount = (num == 0u) ? 256u : static_cast<uint32_t>(num);

            // STCYCL controls write cycles for UNPACK.
            uint32_t cl = vif1_regs.cycle & 0xFFu;
            uint32_t wl = (vif1_regs.cycle >> 8) & 0xFFu;
            if (cl == 0u)
                cl = 1u;
            if (wl == 0u)
                wl = 1u;

            uint32_t sourceVectorCount = writeVectorCount;
            if (cl < wl)
            {
                const uint32_t fullBlocks = writeVectorCount / wl;
                uint32_t remainder = writeVectorCount % wl;
                if (remainder > cl)
                    remainder = cl;
                sourceVectorCount = fullBlocks * cl + remainder;
            }

            uint32_t totalBytes = sourceVectorCount * bytesPerVector;
            totalBytes = (totalBytes + 3) & ~3u;

            uint32_t vuAddr = (uint32_t)imm & 0x3FFu;
            if ((imm & 0x8000u) != 0u)
                vuAddr = (vuAddr + (vif1_regs.tops & 0x3FFu)) & 0x3FFu;

            const bool zeroExtend = (imm & 0x4000u) != 0u;

            if (m_vu1Data && totalBytes > 0 && pos + totalBytes <= sizeBytes)
            {
                const uint8_t *srcBase = data + pos;
                uint32_t srcIndex = 0u;
                // The common case written straight (the same writes as the general loop below): no MASK, no row add
                // (MODE 0 / 3), no fill cycles (CL >= WL), a decoded format. Every write vector then has a source
                // vector; its fields replace those lanes of the VU word and the other lanes stay as they are.
                // VENDETTA_VIF1_VERIFY=1 runs the general loop too, keeps its result and compares the two.
                const uint32_t addMode = vif1_regs.mode & 3u;
                const bool plain = !maskEnable && addMode != 1u && addMode != 2u && cl >= wl && (vl != 3u || vn == 3u);
                static const bool verifyPlain = std::getenv("VENDETTA_VIF1_VERIFY") != nullptr;
                static thread_local std::vector<uint8_t> verifyBefore, verifyPlainResult;
                if (plain && verifyPlain)
                    verifyBefore.assign(m_vu1Data, m_vu1Data + PS2_VU1_DATA_SIZE);
                if (plain)
                {
                    const auto extend16 = [zeroExtend](const uint8_t *raw) -> uint32_t
                    {
                        uint16_t value = 0;
                        std::memcpy(&value, raw, sizeof(value));
                        return zeroExtend ? static_cast<uint32_t>(value)
                                          : static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(value)));
                    };
                    const auto extend8 = [zeroExtend](uint8_t raw) -> uint32_t
                    {
                        return zeroExtend ? static_cast<uint32_t>(raw)
                                          : static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(raw)));
                    };
                    const uint32_t sourceLanes = static_cast<uint32_t>(components); // vn + 1, 1..4
                    // TeKComps (Dec 5): copies of a size known only at run time became one library call per vector
                    // (17% of the chain worker in the Crackhouse). Fixed sizes are copied inline.
                    const auto copyLanes = [](uint8_t *d, const void *s, uint32_t bytes)
                    {
                        switch (bytes)
                        {
                        case 4u: std::memcpy(d, s, 4u); break;
                        case 8u: std::memcpy(d, s, 8u); break;
                        case 12u: std::memcpy(d, s, 12u); break;
                        default: std::memcpy(d, s, 16u); break;
                        }
                    };
                    uint32_t cyclePos = 0u;
                    uint32_t blockBase = vuAddr;
                    uint32_t firstWrite = 0u;
                    // V4-32 with CL == WL lands in consecutive VU words: copy the run in one or two pieces (it wraps
                    // at the end of VU1 data memory). Same bytes as the loop below.
                    static const bool bulkV4 = []
                    { const char *e = std::getenv("TEK_VIF_BULK"); return !(e && *e == '0'); }();
                    if (bulkV4 && vl == 0u && sourceLanes == 4u && cl == wl && writeVectorCount != 0u)
                    {
                        const uint32_t start = vuAddr & 0x3FFu;
                        const uint32_t first = std::min<uint32_t>(writeVectorCount, 0x400u - start);
                        std::memcpy(m_vu1Data + start * 16u, srcBase, static_cast<size_t>(first) * 16u);
                        if (writeVectorCount > first)
                            std::memcpy(m_vu1Data, srcBase + static_cast<size_t>(first) * 16u,
                                        static_cast<size_t>(std::min<uint32_t>(writeVectorCount - first, 0x400u)) * 16u);
                        firstWrite = writeVectorCount;
                    }
                    // TeKComps (Dec 5 night): 8- and 16-bit unpacks (S/V2/V3/V4 -8 and -16) widened a whole vector at
                    // once with SSE4.1 (pmovsx / pmovzx) instead of field by field with the format decided per field:
                    // they were ~18% of the chain worker in the alley. Same writes as the loop below (V3 takes W from
                    // the next element when there is one, V2 repeats X,Y, S fills every lane). TEK_VIF_SIMD=0 = old.
                    static const bool simdWiden = []
                    { const char *e = std::getenv("TEK_VIF_SIMD"); return !(e && *e == '0'); }();
                    static const bool keepWAll = std::getenv("TEK_VIF_KEEPW") != nullptr;
                    if (simdWiden && !keepWAll && (vl == 1u || vl == 2u) && firstWrite == 0u)
                    {
                        kTekWiden[vl == 1u ? 1 : 0][zeroExtend ? 1 : 0][(sourceLanes - 1u) & 3u](
                            m_vu1Data, srcBase, data + sizeBytes, writeVectorCount, cyclePos, blockBase, wl, cl);
                        firstWrite = writeVectorCount;
                    }
                    for (uint32_t writeIndex = firstWrite; writeIndex < writeVectorCount; ++writeIndex)
                    {
                        uint8_t *const dest = m_vu1Data + ((blockBase + cyclePos) & 0x3FFu) * 16u;
                        const uint8_t *const src = srcBase + writeIndex * bytesPerVector;
                        if (++cyclePos == wl)
                        {
                            cyclePos = 0u;
                            blockBase += cl;
                        }
                        if (vl == 3u) // V4-5
                        {
                            uint16_t packed = 0;
                            std::memcpy(&packed, src, sizeof(packed));
                            const uint32_t fields[4] = {packed & 0x1Fu, (packed >> 5) & 0x1Fu, (packed >> 10) & 0x1Fu,
                                                        (packed >> 15) & 0x01u};
                            std::memcpy(dest, fields, sizeof(fields));
                            continue;
                        }
                        // TeKComps (from our build-29 port, as PCSX2 does it): a V3 unpack writes W from the source
                        // element that follows the vector, a V2 unpack repeats X,Y into Z,W. The Punisher unpacks
                        // colours, normals and matrices as V3 and reads W. TEK_VIF_KEEPW=1: the fields alone (DJV).
                        static const bool tekKeepW = std::getenv("TEK_VIF_KEEPW") != nullptr;
                        const uint32_t laneBytes = 4u >> vl;
                        const bool hwV3 = !tekKeepW && sourceLanes == 3u && src + 4u * laneBytes <= data + sizeBytes;
                        const bool hwV2 = !tekKeepW && sourceLanes == 2u;
                        if (vl == 0u && sourceLanes > 1u) // V2 / V3 / V4-32: the fields as they are
                        {
                            if (hwV3)
                                std::memcpy(dest, src, 16u);
                            else if (hwV2)
                            {
                                std::memcpy(dest, src, 8u);
                                std::memcpy(dest + 8, src, 8u);
                            }
                            else
                                copyLanes(dest, src, sourceLanes * 4u);
                            continue;
                        }
                        uint32_t fields[4];
                        for (uint32_t c = 0; c < sourceLanes; ++c)
                        {
                            if (vl == 0u)
                                std::memcpy(&fields[c], src + c * 4u, 4u);
                            else if (vl == 1u)
                                fields[c] = extend16(src + c * 2u);
                            else
                                fields[c] = extend8(src[c]);
                        }
                        if (sourceLanes == 1u) // S-32 / 16 / 8: the one field in every lane
                            fields[1] = fields[2] = fields[3] = fields[0];
                        if (hwV3)
                        {
                            fields[3] = vl == 0u ? 0u : vl == 1u ? extend16(src + 6u) : extend8(src[3]);
                            std::memcpy(dest, fields, 16u);
                            continue;
                        }
                        if (hwV2)
                        {
                            fields[2] = fields[0];
                            fields[3] = fields[1];
                            std::memcpy(dest, fields, 16u);
                            continue;
                        }
                        copyLanes(dest, fields, (sourceLanes == 1u ? 4u : sourceLanes) * 4u);
                    }
                }
                if (plain && verifyPlain)
                {
                    verifyPlainResult.assign(m_vu1Data, m_vu1Data + PS2_VU1_DATA_SIZE);
                    std::memcpy(m_vu1Data, verifyBefore.data(), PS2_VU1_DATA_SIZE);
                }
                for (uint32_t writeIndex = 0; (!plain || verifyPlain) && writeIndex < writeVectorCount; ++writeIndex)
                {
                    const uint32_t cyclePos = writeIndex % wl;
                    const bool sourceAvailable = (cl >= wl) || (cyclePos < cl);

                    uint32_t destVec = 0;
                    if (cl >= wl)
                    {
                        destVec = (vuAddr + (writeIndex / wl) * cl + cyclePos) & 0x3FFu;
                    }
                    else
                    {
                        destVec = (vuAddr + writeIndex) & 0x3FFu;
                    }

                    uint32_t destOff = destVec * 16u;
                    if (destOff + 16u > PS2_VU1_DATA_SIZE)
                    {
                        if (sourceAvailable && srcIndex < sourceVectorCount)
                            ++srcIndex;
                        continue;
                    }

                    uint32_t lanes[4] = {0u, 0u, 0u, 0u};
                    std::memcpy(lanes, m_vu1Data + destOff, sizeof(lanes));
                    uint32_t decompressed[4] = {lanes[0], lanes[1], lanes[2], lanes[3]};
                    bool decoded = false;

                    const uint8_t *srcVec = nullptr;
                    if (sourceAvailable && srcIndex < sourceVectorCount)
                    {
                        srcVec = srcBase + srcIndex * bytesPerVector;
                        ++srcIndex;
                        decoded = true;
                    }

                    auto extend16 = [&](uint16_t raw) -> uint32_t
                    {
                        if (zeroExtend)
                            return static_cast<uint32_t>(raw);
                        return static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(raw)));
                    };

                    auto extend8 = [&](uint8_t raw) -> uint32_t
                    {
                        if (zeroExtend)
                            return static_cast<uint32_t>(raw);
                        return static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(raw)));
                    };

                    bool handledFormat = true;
                    if (!decoded)
                    {
                        handledFormat = false;
                    }
                    else if (vl == 0u)
                    {
                        if (components == 1)
                        {
                            uint32_t scalar = 0;
                            std::memcpy(&scalar, srcVec, sizeof(scalar));
                            decompressed[0] = scalar;
                            decompressed[1] = scalar;
                            decompressed[2] = scalar;
                            decompressed[3] = scalar;
                        }
                        else
                        {
                            const uint32_t limit = (components > 4) ? 4u : static_cast<uint32_t>(components);
                            for (uint32_t c = 0; c < limit; ++c)
                            {
                                uint32_t scalar = 0;
                                std::memcpy(&scalar, srcVec + c * 4u, sizeof(scalar));
                                decompressed[c] = scalar;
                            }
                        }
                    }
                    else if (vl == 1u)
                    {
                        if (components == 1)
                        {
                            uint16_t raw = 0;
                            std::memcpy(&raw, srcVec, sizeof(raw));
                            const uint32_t scalar = extend16(raw);
                            decompressed[0] = scalar;
                            decompressed[1] = scalar;
                            decompressed[2] = scalar;
                            decompressed[3] = scalar;
                        }
                        else
                        {
                            const uint32_t limit = (components > 4) ? 4u : static_cast<uint32_t>(components);
                            for (uint32_t c = 0; c < limit; ++c)
                            {
                                uint16_t raw = 0;
                                std::memcpy(&raw, srcVec + c * 2u, sizeof(raw));
                                decompressed[c] = extend16(raw);
                            }
                        }
                    }
                    else if (vl == 2u)
                    {
                        if (components == 1)
                        {
                            const uint32_t scalar = extend8(srcVec[0]);
                            decompressed[0] = scalar;
                            decompressed[1] = scalar;
                            decompressed[2] = scalar;
                            decompressed[3] = scalar;
                        }
                        else
                        {
                            const uint32_t limit = (components > 4) ? 4u : static_cast<uint32_t>(components);
                            for (uint32_t c = 0; c < limit; ++c)
                            {
                                decompressed[c] = extend8(srcVec[c]);
                            }
                        }
                    }
                    else if (vl == 3u && vn == 3u)
                    {
                        // V4-5: packed color-like format in a single 16-bit value.
                        uint16_t packed = 0;
                        std::memcpy(&packed, srcVec, sizeof(packed));
                        decompressed[0] = packed & 0x1Fu;
                        decompressed[1] = (packed >> 5) & 0x1Fu;
                        decompressed[2] = (packed >> 10) & 0x1Fu;
                        decompressed[3] = (packed >> 15) & 0x01u;
                    }
                    else
                    {
                        handledFormat = false;
                    }

                    // TeKComps: V3 / V2 as the hardware does them (see the straight path above)
                    static const bool tekKeepWGeneral = std::getenv("TEK_VIF_KEEPW") != nullptr;
                    if (!tekKeepWGeneral && handledFormat && decoded && vl <= 2u)
                    {
                        const uint32_t laneBytes = 4u >> vl;
                        if (components == 3 && srcVec + 4u * laneBytes <= data + sizeBytes)
                        {
                            if (vl == 0u)
                                std::memcpy(&decompressed[3], srcVec + 12u, 4u);
                            else if (vl == 1u)
                            {
                                uint16_t raw = 0;
                                std::memcpy(&raw, srcVec + 6u, sizeof(raw));
                                decompressed[3] = extend16(raw);
                            }
                            else
                                decompressed[3] = extend8(srcVec[3]);
                        }
                        else if (components == 2)
                        {
                            decompressed[2] = decompressed[0];
                            decompressed[3] = decompressed[1];
                        }
                    }

                    // Unknown compressed format fallback: preserve legacy raw-copy behavior.
                    if (!handledFormat && decoded && !maskEnable && (vif1_regs.mode == 0u || vif1_regs.mode == 3u))
                    {
                        uint32_t copyBytes = (bytesPerVector < 16u) ? bytesPerVector : 16u;
                        std::memcpy(m_vu1Data + destOff, srcVec, copyBytes);
                        continue;
                    }

                    const bool canAdd = (vl != 3u || vn != 3u);
                    const uint32_t mode = vif1_regs.mode & 3u;
                    const uint32_t colIdx = (cyclePos > 3u) ? 3u : cyclePos;
                    const uint32_t maskCycle = (cyclePos > 3u) ? 3u : cyclePos;

                    for (uint32_t field = 0u; field < 4u; ++field)
                    {
                        uint32_t maskSpec = 0u;
                        if (maskEnable)
                        {
                            const uint32_t shift = ((maskCycle * 4u) + field) * 2u;
                            maskSpec = (vif1_regs.mask >> shift) & 0x3u;
                        }

                        // In fill-write cycles with suspended source reads, treat raw-data selections as row-fill.
                        if (!decoded && maskSpec == 0u)
                            maskSpec = 1u;

                        uint32_t writeVal = lanes[field];
                        if (maskSpec == 0u)
                        {
                            if (handledFormat)
                            {
                                writeVal = decompressed[field];
                                if (canAdd && (mode == 1u || mode == 2u))
                                {
                                    writeVal = writeVal + vif1_regs.row[field];
                                    if (mode == 2u)
                                        vif1_regs.row[field] = writeVal;
                                }
                            }
                        }
                        else if (maskSpec == 1u)
                        {
                            writeVal = vif1_regs.row[field];
                        }
                        else if (maskSpec == 2u)
                        {
                            writeVal = vif1_regs.col[colIdx];
                        }
                        else
                        {
                            continue; // write-protect
                        }

                        lanes[field] = writeVal;
                    }

                    std::memcpy(m_vu1Data + destOff, lanes, sizeof(lanes));
                }
                if (plain && verifyPlain)
                {
                    static uint64_t checked = 0u, differed = 0u;
                    ++checked;
                    if (std::memcmp(verifyPlainResult.data(), m_vu1Data, PS2_VU1_DATA_SIZE) != 0)
                    {
                        if (++differed <= 20u)
                            std::fprintf(stderr, "[vif1verify] UNPACK vn=%u vl=%u num=%u cl=%u wl=%u mode=%u: differs\n",
                                         static_cast<unsigned>(vn), static_cast<unsigned>(vl), writeVectorCount, cl, wl,
                                         static_cast<unsigned>(vif1_regs.mode));
                    }
                    if ((checked % 100000u) == 0u)
                        std::fprintf(stderr, "[vif1verify] %llu plain unpacks checked, %llu differed\n",
                                     static_cast<unsigned long long>(checked), static_cast<unsigned long long>(differed));
                }
            }
            pos += totalBytes;

            if (pos > sizeBytes)
                break;
            continue;
        }
        else
        {
            continue;
        }
    }
}
