#pragma once
// TeKComps: VU1 through PCSX2's microVU recompiler (Killzone Recomp's kzvu library, GPL-3.0+, built for MinGW).
// TEK_VU1=interp keeps PS2Recomp's VU1 interpreter. TEK_VU1=pcsx2interp uses PCSX2's VU1 interpreter (slow; A/B).
// TEK_VU1_CLAMP=0..3 (default 1 = PCSX2's default "Normal" clamping: The Punisher has no vuClampMode in GameIndex).
#include <cstdint>

class PS2Memory;
struct R5900Context;
class VU1Interpreter;
class GS;

namespace tek_microvu
{
// Before PS2Memory::initialize(): decides the VU1 core and, for microVU, hands PS2Memory kzvu's code/data buffers.
bool install();
bool active();
// The memory XGKICK packets go to (as PATH1).
void bind(PS2Memory *memory);
// TEK_VU1_VERIFY=1: before every VU1 program, PS2Recomp's interpreter (the reference here) gets microVU's registers and
// a copy of its data memory, runs the same program, and the XGKICK packets / data memory of both are compared;
// differences go to vu1-verify.txt (current folder). Slow; for finding which programs differ.
void bindReference(VU1Interpreter *ref, GS *gs);
// PS2Memory::submitGifPacket: PATH1 packets of the reference run are captured here instead of reaching the GS.
bool capturePath1(const uint8_t *data, uint32_t sizeBytes);
// MSCAL (startPc in bytes) / MSCNT (startPc = 0xFFFFFFFF). Runs the program to its end (or a D/T stop).
// Returns VPU_STAT's VU1 stop bits (0x200 D, 0x400 T).
uint32_t run(uint32_t startPcBytes, uint32_t top, uint32_t itop, uint32_t fbrst, uint64_t codeGeneration);

// VU0 micro mode (VCALLMS / VCALLMSR) through microVU0 (TEK_VU0=interp keeps PS2Recomp's VU0 interpreter;
// TEK_VU0_CLAMP=0..3, default 1). The COP2 registers are copied straight between the context and VU0.
bool vu0Active();
void vu0Run(::R5900Context *ctx, uint32_t startPcBytes, uint64_t codeGeneration);
} // namespace tek_microvu
