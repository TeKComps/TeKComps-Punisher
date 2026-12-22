// TeKComps: The Punisher (USA, SLUS-20864) - runtime overrides for PS2Recomp (DJV fork).
// The player's own disc image is used (never shipped): disc\*.iso beside the game folder, or TEK_DISC=<path>.
#include "runtime/tek_autoplay.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "game_overrides.h"
#include "ps2_stubs.h"
#include "ps2_syscalls.h"

#include "runtime/ee_scheduler.h"
#include "runtime/ps2_host_profile.h"
#include "runtime/ps2_mouse_look.h"
#include "runtime/ps2_text_swaps.h"
#include "runtime/ps2_splash.h"
#include "runtime/ps2_widescreen.h"
#include "runtime/tek_live_settings.h"
#include "runtime/tek_achievements.h"
#include "runtime/tek_brand.h"
#include "runtime/tek_content.h"
#include "runtime/tek_movies.h"
#include "runtime/tek_pad_map.h"
#include "runtime/tek_vk_output.h"
#include "runtime/tek_textbits.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <map>
#include <vector>
#include <chrono>
#include <cstdlib>
#include <thread>
#include <cstring>
#include <cstdio>
#include <string>
#include <utility>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

int tekRegisterMmiFixes(PS2Runtime &runtime); // punisher_mmi_fixes.cpp

// _strtod_r(reent, const char *s, char **end) at 0x235958: newlib's text-to-double, whose refinement loop never
// ends here (the game hangs while it reads its config numbers). The PC's own strtod gives the same double; the
// result goes back as the soft-float double's 64 bits in $v0, as the game's callers (strtodf -> dptofp) expect.
// sceSifUnloadModule(modid): the game's own copy talks to the IOP's LOADFILE RPC server, which this runtime does
// not have (module loads are handled here, not by an IOP loader): it retried the bind forever, and the game hung at
// the title screen when it unloaded the Bink movie module. sceSifStopModule (bound to SifStopModule below) has
// already stopped and removed the module; answer with its id like the real call does on success.
void tek_sceSifUnloadModule(uint8_t *, R5900Context *ctx, PS2Runtime *)
{
    ctx->pc = getRegU32(ctx, 31); // return to the caller (see tekReturnFirst)
    setReturnS32(ctx, static_cast<int32_t>(getRegU32(ctx, 4)));
}

// tekReturnFirst (Dec 7): a native handler put in the function table must set pc = $ra itself, FIRST, like the
// recompiler's own stub wrappers (sceCdRead_0x1b8450.cpp: "ctx->pc = ra; ps2_stubs::sceCdRead(...)"). Called through
// a JAL (dispatchGuestBranch) it doesn't matter: an unchanged pc counts as "returned". But when the EE scheduler's
// checkpoint fires AT the call, the call is made later by the scheduler loop itself, and a handler that leaves pc on
// its own address is run again, and again, forever: seen once in ~150 runs as sceCdSearchFile("\DATA\EXTRAS\INTERF\
// WIRELESS.VPP") repeated 164,000 times at boot (game thread 100%, never reached the title; Dec 7 test runs).
// bindAddressHandler() puts the raw stub in the table, so the two bound here go through these wrappers instead.
void tek_cdSearchFile(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    static const bool oldWay = [] { const char *e = std::getenv("TEK_RETURN_FIRST"); return e && *e == '0'; }();
    if (!oldWay) // TEK_RETURN_FIRST=0 = the old raw stub (for the A/B test with TEK_FORCE_DEFER=1B7500 only)
        ctx->pc = getRegU32(ctx, 31);
    ps2_stubs::sceCdSearchFile(rdram, ctx, runtime);
}
void tek_sifStopModule(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    ctx->pc = getRegU32(ctx, 31);
    ps2_syscalls::SifStopModule(rdram, ctx, runtime);
}

// v1.0.11 item 23: sceSifFreeIopHeap(address) at 0x1AA1D8. The function map has no name for it, so the game's own copy
// ran: it asks whether the IOP heap library was started (0x42D890, -1 in the game file, set to 0 only by the original
// sceSifInitIopHeap, a stub here), skipped the free and said "fine". Every movie's sound module buffer stayed taken
// (found by the PUNISHER FABLE session). Not by setting the flag: the original would then call an RPC server never bound.
namespace ps2_stubs { void sceSifFreeIopHeap(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime); }
void tek_sifFreeIopHeap(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    ctx->pc = getRegU32(ctx, 31);
    ps2_stubs::sceSifFreeIopHeap(rdram, ctx, runtime);
}

// RADTimerRead 0x336568 (Bink's clock, milliseconds; Dec 7 night, TeK: "movies must play fully at any refresh rate"):
// the game's own reads Count, and when it is below the last Count it read (kept at 0x1F80240) it counts a wrap and
// adds 14,564 ms (0x1F80244). Here Count (ctx->cop0_count) is only brought up to date when a guest function is
// called, and each thread has its own copy: a thread that reads it after another thread stored a newer one sees an
// "older" Count, counts a wrap that never happened, and Bink's clock jumps 14.5 s ahead. Bink then shows every
// picture as fast as it can to catch up: the intro (840 pictures, 28.0 s) ran at double speed from second 8 and ended
// at 18 s, in 2 of 11 runs (Dec 7 test runs). Native now: the EE's 64-bit cycle count / 294,912
// (294.912 MHz), which never goes back and needs no wrap guess; the game's two words are kept in step.
// TEK_RADTIMER_FIX=0: the game's own, with a [radtimer] line each time its clock jumps against the EE's (the A/B).
namespace
{
    PS2Runtime::RecompiledFunction g_tekRadTimer = nullptr;
}
void tek_radTimerRead(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    static const bool fix = [] { const char *e = std::getenv("TEK_RADTIMER_FIX"); return !(e && *e == '0'); }();
    const uint64_t cycles = runtime->eeScheduler().eeCycle();
    const uint32_t trueMs = static_cast<uint32_t>(cycles / 294912u);
    if (!fix && g_tekRadTimer)
    {
        g_tekRadTimer(rdram, ctx, runtime);
        const int64_t offset = static_cast<int64_t>(static_cast<int32_t>(getRegU32(ctx, 2) - trueMs));
        static int64_t lastOffset = offset;
        static uint32_t logged = 0u;
        if ((offset - lastOffset > 1000 || lastOffset - offset > 1000) && logged++ < 50u)
            std::fprintf(stderr, "[radtimer] Bink's clock jumped %+lld ms against the EE's (now %+lld ms off) at EE %.2f s\n",
                         static_cast<long long>(offset - lastOffset), static_cast<long long>(offset), cycles / 294912000.0);
        lastOffset = offset;
        return;
    }
    ctx->pc = getRegU32(ctx, 31); // a native handler returns first (tekReturnFirst)
    const uint32_t count = static_cast<uint32_t>(cycles);
    const uint32_t base = trueMs - count / 294912u;
    {
        // the proof (TEK_RADTIMER_LOG=1): what the game's own formula would answer from the state in memory now (the
        // other Bink reader 0x335918 keeps it too): more than 1 s off the EE's time = a false wrap would have happened
        static const bool check = std::getenv("TEK_RADTIMER_LOG") != nullptr;
        if (check)
        {
            uint32_t last = 0, oldBase = 0;
            std::memcpy(&last, rdram + 0x1F80240u, 4);
            std::memcpy(&oldBase, rdram + 0x1F80244u, 4);
            const uint32_t gameMs = count / 294912u + oldBase + (count < last ? 0x38E4u : 0u);
            const int32_t off = static_cast<int32_t>(gameMs - trueMs);
            static uint32_t calls = 0u, bad = 0u;
            ++calls;
            if ((off > 1000 || off < -1000) && calls > 1u && bad++ < 50u)
                std::fprintf(stderr, "[radtimer] the game's timer state was %+d ms off (last Count 0x%08x, now 0x%08x) at EE %.2f s: fixed\n",
                             off, last, count, cycles / 294912000.0);
            if ((calls & 4095u) == 0u)
                std::fprintf(stderr, "[radtimer] %u reads, %u off\n", calls, bad);
        }
    }
    std::memcpy(rdram + 0x1F80240u, &count, 4);
    std::memcpy(rdram + 0x1F80244u, &base, 4);
    setReturnS32(ctx, static_cast<int32_t>(trueMs));
}

// The game's other two Count readers (a search of all generated code for mfc0 Count / cop0_count, Dec 7 night: there
// are exactly three: 0x336568 above, 0x335918, 0x18D890). Both now read the current Count too:
// 0x18D890 (Count / 300, signed; called from 0x10B220 and 0x20C680) is a leaf: native, from the EE's cycle count.
// 0x335918 (Bink, with the same wrap guess as 0x336568 and the same two words) is longer (it waits on a flag): it
// keeps the game's code, with Count made current just before it runs (and after any thread switch inside it, by the
// scheduler: EeScheduler's countOnResume). TEK_RADTIMER_FIX=0 leaves both as they were.
namespace
{
    PS2Runtime::RecompiledFunction g_tekBinkTimer2 = nullptr;
}
void tek_countDiv300(uint8_t *, R5900Context *ctx, PS2Runtime *runtime)
{
    ctx->pc = getRegU32(ctx, 31);
    const uint32_t count = static_cast<uint32_t>(runtime->eeScheduler().eeCycle());
    ctx->cop0_count = count;
    setReturnS32(ctx, static_cast<int32_t>(count) / 300);
}
void tek_binkTimer2(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    ctx->cop0_count = static_cast<uint32_t>(runtime->eeScheduler().eeCycle());
    g_tekBinkTimer2(rdram, ctx, runtime);
}

// The version the player chose (TeK, Dec 7: "Original (uncensored) or Standard (as released)"; tek_content.h). The
// game's own switch for the black-and-white filter in special interrogations is one byte, the debug console's
// Env_kill_black_and_white (handler 0x2C88D0, "Toggles Env_kill_black_and_white"), 1 on the disc; nothing else in the
// game writes it. Its readers: the env-kill renderer 0x2D51F0 (sets the black-and-white / dark / fade-to-black picture
// flags 0x4B1B40 / 48 / 50 and starts the 0.55 fade), the env-kill update 0x2CD634, the player's interrogation code
// 0x10E470 / 0x10FA30, and env_kills.tbl's reader 0x2D0318... (the 15 "+Pal" blood / hit effects load only when it is 0).
// Standard keeps 1, Original writes 0. Written before the tables load (their numbers come through _strtod_r below,
// which also waits there while the first start's choice is still open) and every 250 ms after (a change in F1).
namespace
{
    constexpr uint32_t kTekBlackAndWhiteSwitch = 0x004344F0u;
    void tek_applyVersion(uint8_t *rdram)
    {
        const int version = tek_live::values().contentVersion.load(std::memory_order_relaxed);
        if (uint8_t *b = getMemPtr(rdram, kTekBlackAndWhiteSwitch))
        {
            const uint8_t want = version == 2 ? 0u : 1u;
            if (*b != want)
            {
                *b = want;
                std::cerr << "[version] " << (version == 2 ? "Original: the black-and-white switch off"
                                                           : "Standard: the black-and-white switch on")
                          << std::endl;
            }
        }
    }
}

void tek_registerMissingFunctions(PS2Runtime &runtime); // punisher_missing_functions.cpp

// Extras > Trailers (Dec 7): the screen was hard-wired to one row: its row count (vtable 0x48A230 +0x8 = 0x410800)
// returns 1 and its row -> list entry function (0x4102E0) only knows rows 0 and 1. When the changed extras.tbl is
// served (tek_content), both follow the table instead, so the teaser and the alternate intro show up. The game's
// trailer parser (0x265800) has room for 5 entries. With the disc's own table they act exactly as before.
static int tek_trailerRows()
{
    return std::min(tek_content::servedTrailerCount(), 5);
}

// The game's list box (draw 0x261590, used by every menu list) scrolls only when the selected row is MORE than one
// box below the top (0x2616C0: top + visible < selected), so the selected row can sit on a sixth line the box clips
// away: a hidden cursor, and the last row never shows. The game's own lists never had more than 5 rows, so it never
// showed; the longer Extras lists (Dec 7) do. This keeps the selected row inside the box, then runs the game's code.
// Widget fields (measured): +0x24 child box (0 = own size), +0x38 height, +0x5C row height, +0x60 selected, +0x78 top.
PS2Runtime::RecompiledFunction g_tekListDraw = nullptr;
void tek_listDraw(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    const uint32_t w = GPR_U32(ctx, 4);
    uint8_t *child = getMemPtr(rdram, w + 0x24u);
    uint8_t *height = getMemPtr(rdram, w + 0x38u);
    uint8_t *rowH = getMemPtr(rdram, w + 0x5Cu);
    uint8_t *sel = getMemPtr(rdram, w + 0x60u);
    uint8_t *top = getMemPtr(rdram, w + 0x78u);
    if (child && height && rowH && sel && top)
    {
        uint32_t c, hgt;
        int32_t rh, sl, tp;
        std::memcpy(&c, child, 4);
        std::memcpy(&hgt, height, 4);
        std::memcpy(&rh, rowH, 4);
        std::memcpy(&sl, sel, 4);
        std::memcpy(&tp, top, 4);
        if (c == 0 && rh > 0)
        {
            const int32_t visible = static_cast<int32_t>(hgt) / rh;
            if (visible > 0 && sl >= tp + visible)
            {
                static int logged = 0;
                if (logged < 40)
                {
                    ++logged;
                    std::fprintf(stderr, "[list] box 0x%x: %d rows fit, row %d selected: top %d -> %d\n", w, visible, sl, tp,
                                 sl - visible + 1);
                }
                tp = sl - visible + 1;
                std::memcpy(top, &tp, 4);
            }
        }
    }
    g_tekListDraw(rdram, ctx, runtime);
}

void tek_trailerRowCount(uint8_t *, R5900Context *ctx, PS2Runtime *)
{
    const int n = tek_trailerRows();
    SET_GPR_S32(ctx, 2, n > 0 ? n : 1);
    ctx->pc = GPR_U32(ctx, 31);
}

void tek_trailerRowEntry(uint8_t *, R5900Context *ctx, PS2Runtime *)
{
    const int row = static_cast<int>(GPR_U32(ctx, 4));
    const int n = tek_trailerRows();
    int entry = -1;
    if (n > 0)
        entry = row >= 0 && row < n ? row : -1;
    else
        entry = row == 0 || row == 1 ? row : -1; // the game's own mapping
    SET_GPR_S32(ctx, 2, entry);
    ctx->pc = GPR_U32(ctx, 31);
}

// Dec 9 (v1.0.4): the interrogation freeze (TeK reproduced it on AMD, Punch, a few seconds in: picture frozen, sound
// on). The game thread was stuck in the C library's __lshift (0x2332b0, used by printf to write a decimal number):
// its loop "for (i = b->maxwds; n1 > i; i <<= 1)" never ends when b->maxwds is 0 or less. Measured (TeK's run with
// this guard): b was 0, a number buffer Balloc never got because the game's calloc returned 0, because the runtime
// gave the game an empty heap (fixed in ps2_runtime.cpp clampGuestHeapBase, Dec 9). On a PS2 address 0 holds kernel
// data, so the loop ends; here it is zeros. This guard stays as a safety net: it logs ([dtoa-guard], with the code
// addresses on the stack) and repairs the size field from the size class (b->k), so the number is written.
// Bigint (newlib): +0 next, +4 k, +8 maxwds, +0xC sign, +0x10 wds, +0x14 words. Arguments: a0 reent, a1 b, a2 k.
PS2Runtime::RecompiledFunction g_tekLshift = nullptr;
void tek_lshift(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    const uint32_t b = GPR_U32(ctx, 5);
    int32_t shift = static_cast<int32_t>(GPR_U32(ctx, 6));
    uint8_t *pk = getMemPtr(rdram, b + 4u);
    uint8_t *pmax = getMemPtr(rdram, b + 8u);
    uint8_t *pwds = getMemPtr(rdram, b + 0x10u);
    if (pk && pmax && pwds)
    {
        int32_t k, maxwds, wds;
        std::memcpy(&k, pk, 4);
        std::memcpy(&maxwds, pmax, 4);
        std::memcpy(&wds, pwds, 4);
        const bool badSize = maxwds <= 0 || k < 0 || k > 24 || maxwds != (1 << (k < 0 || k > 24 ? 0 : k));
        const bool badShift = shift < 0 || shift > 0x10000;
        const bool badWds = wds < 0 || wds > 0x10000;
        if (badSize || badShift || badWds)
        {
            static int s_logged = 0;
            if (s_logged++ < 20)
            {
                const uint32_t sp = GPR_U32(ctx, 29);
                std::fprintf(stderr, "[dtoa-guard] __lshift b=0x%08x shift=%d: k=%d maxwds=%d wds=%d ra=0x%08x; code addresses on the stack:",
                             b, shift, k, maxwds, wds, GPR_U32(ctx, 31));
                for (uint32_t o = 0; o < 0x200u; o += 4u)
                    if (uint8_t *p = getMemPtr(rdram, sp + o))
                    {
                        uint32_t v;
                        std::memcpy(&v, p, 4);
                        if (v >= 0x100000u && v < 0x400000u && (v & 3u) == 0u)
                            std::fprintf(stderr, " 0x%x", v);
                    }
                std::fprintf(stderr, "\n");
            }
            if (badShift)
                SET_GPR_S32(ctx, 6, shift < 0 ? 0 : 0x10000);
            if (badWds)
            {
                wds = 1;
                std::memcpy(pwds, &wds, 4);
            }
            if (badSize)
            {
                // the size class from what the buffer must hold (its words), then the size that class has
                if (k < 0 || k > 24)
                {
                    k = 0;
                    while (k < 24 && (1 << k) < wds)
                        ++k;
                    std::memcpy(pk, &k, 4);
                }
                maxwds = 1 << k;
                std::memcpy(pmax, &maxwds, 4);
            }
        }
    }
    g_tekLshift(rdram, ctx, runtime);
}

// The number code's memory (the interrogation freeze fix, Dec 9). The game sets its C heap up at 0x1F86A80 (8 KB, crt0:
// SetupHeap(_end, 0x2000)); the runtime's heap clamp leaves it empty, so _calloc_r returned 0 and printf's dtoa looped
// on a null number buffer (tek_lshift above). Giving the whole heap back changed other code that the tested builds run
// without it (the memory card library's strdup at 0x1DCCD0: TeK's profile would not load, Dec 9), so only _calloc_r gets
// memory: its one caller is the number code's Balloc (0x232B18), which keeps freed buffers on its own lists and never
// frees them, so a simple cut from that same 8 KB (as on a PS2) is enough. Full: the runtime's calloc as before.
namespace
{
    constexpr uint32_t kTekCHeapBase = 0x01F86A80u;
    constexpr uint32_t kTekCHeapEnd = 0x01F88A80u;
    std::atomic<uint32_t> g_tekCHeapNext{kTekCHeapBase};
}
// TeKComps v1.0.11 (item 24): the save folder's icon. The game keeps its icon's name in a strdup copy at 0x1A5F720; the
// clamped C heap made strdup return 0, so new cards had no icon, a card with one (PS2, PCSX2) failed the check (9 files
// counted), and a new profile could take over the icon file. The name's source is a constant in the game (0x453EB0,
// "rf_psx2_icon.ico"), so the slot can point at the constant. Cards made before v1.0.11 have no icon: the check gets an
// empty slot for those (as it always had), so they stay valid. Set BEFORE the game's function (generated functions can
// return half way, so "restore after" is not reliable). Found by the PUNISHER FABLE session.
namespace ps2_stubs { bool tekCardFileExists(int32_t port, const char *relative);
                      void tekCardRepair(int32_t port, const char *folder, uintmax_t slotSize, int slots, const char *icon, uintmax_t iconSize); }
namespace { constexpr uint32_t kTekIconSlot = 0x01A5F720u, kTekIconName = 0x00453EB0u; }
// v1.0.12 item 2: repair once per run and port, and again after the game makes the folder (YES to "may be corrupt"
// writes all 8 blanks next to the profiles); not at every check: a half-written blank would look like a stray file
static bool g_tekCardRepaired[8] = {};
PS2Runtime::RecompiledFunction g_tekCardCheck = nullptr, g_tekCardMake = nullptr, g_tekCardPick = nullptr;
static void tekSetIconSlot(uint8_t *rdram, uint32_t value)
{
    if (uint8_t *p = getMemPtr(rdram, kTekIconSlot))
        std::memcpy(p, &value, 4);
}
void tek_cardCheck(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) // sub_1DDBE0(port | slot << 8)
{
    const int32_t port = static_cast<int32_t>(GPR_U32(ctx, 4) & 0xFFu);
    if (port >= 0 && port < 8 && !g_tekCardRepaired[port]) // v1.0.12 item 2: the folder the check counts, made right first
    {
        g_tekCardRepaired[port] = true;
        ps2_stubs::tekCardRepair(port, "BASLUS-20864vol", 29936u, 8, "rf_psx2_icon.ico", 112728u);
    }
    const bool icon = ps2_stubs::tekCardFileExists(port, "BASLUS-20864vol/rf_psx2_icon.ico");
    tekSetIconSlot(rdram, icon ? kTekIconName : 0u);
    g_tekCardCheck(rdram, ctx, runtime);
}
void tek_cardMake(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) // sub_1DD8D0: makes the save folder
{
    for (bool &r : g_tekCardRepaired)
        r = false; // the next check repairs again
    tekSetIconSlot(rdram, kTekIconName);
    g_tekCardMake(rdram, ctx, runtime);
}
void tek_cardPick(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) // sub_2E89A0: never take the icon for a profile
{
    tekSetIconSlot(rdram, kTekIconName);
    g_tekCardPick(rdram, ctx, runtime);
}

void tek_calloc(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    const uint64_t n = GPR_U32(ctx, 5);
    const uint64_t size = GPR_U32(ctx, 6);
    const uint64_t bytes = ((n == 0 || size == 0 ? 1u : n * size) + 15u) & ~uint64_t(15u);
    uint32_t at = g_tekCHeapNext.load(std::memory_order_relaxed);
    while (bytes <= kTekCHeapEnd - at && !g_tekCHeapNext.compare_exchange_weak(at, at + static_cast<uint32_t>(bytes)))
    {
    }
    if (bytes <= kTekCHeapEnd - at)
    {
        if (uint8_t *p = getMemPtr(rdram, at))
            std::memset(p, 0, static_cast<size_t>(bytes));
        SET_GPR_U32(ctx, 2, at);
        ctx->pc = getRegU32(ctx, 31);
        return;
    }
    static bool said = false;
    if (!said)
    {
        said = true;
        std::cerr << "[heap] the number code's 8 KB is used up; the runtime's calloc from here" << std::endl;
    }
    ctx->pc = getRegU32(ctx, 31);
    ps2_stubs::calloc_r(rdram, ctx, runtime);
}

// The save questions start on YES (v1.0.5; TeK, Dec 9: a new player pressing the button at once got NO, "progress
// cannot be saved"). The game's YES/NO box opens at 0x1D5A30: a0 title, a1 message (formatted), and its 7th argument
// (t2) is the starting choice, kept at 0x1A5DBB8 (0 = YES, 1 = NO; measured Dec 9: only 0x1D5B74 opens it, 0x1D2238 /
// 0x1D22C0 move it). Every caller passes 1. Only questions that save something get 0: each is named by the FNV-1a 64
// of the end of its line after the last %s / %d (so the slot name doesn't matter; release rule 3: no game text here).
// Overwrite, delete, "may be corrupt", format, quit and cancel questions keep NO.
namespace
{
    struct TekYesFirst
    {
        uint32_t tailLen;
        uint64_t tailHash;
        const char *what;
    };
    constexpr TekYesFirst kTekYesFirst[] = {
        {15u, 0x33665c18a93ee9ffull, "create save data"},
        {34u, 0x532d13b65da3c15cull, "save your progress"},
        {48u, 0x84a515e1b124526aull, "options changed: save them"},
        {38u, 0x36444a445d899673ull, "use the new card for autosaves"},
        {70u, 0x149c831807834ad4ull, "enable autosave"},
        // v1.0.11: the new profile's last question (it opened on NO: a quick press made no profile, item 24's test).
        // Its line is the only one in the game's text (all 4 languages) that ends in "%s)?", so the 2 characters do.
        {2u, 0x07dd8907b4a331a1ull, "save profile"},
    };
    uint64_t tekFnv1a64(const uint8_t *p, size_t n)
    {
        uint64_t h = 0xcbf29ce484222325ull;
        for (size_t i = 0; i < n; ++i)
            h = (h ^ p[i]) * 0x100000001b3ull;
        return h;
    }
}
PS2Runtime::RecompiledFunction g_tekYesNoBox = nullptr;
void tek_yesNoBox(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (GPR_U32(ctx, 10) == 1u) // starts on NO
    {
        if (const uint8_t *text = getMemPtr(rdram, GPR_U32(ctx, 5)))
        {
            size_t len = 0;
            while (len < 0x100u && text[len] != 0)
                ++len;
            for (const TekYesFirst &q : kTekYesFirst)
                if (len >= q.tailLen && tekFnv1a64(text + len - q.tailLen, q.tailLen) == q.tailHash)
                {
                    SET_GPR_U32(ctx, 10, 0u); // starts on YES
                    static int s_said = 0;
                    if (s_said++ < 20)
                        std::cerr << "[yes-no] \"" << q.what << "\" starts on YES" << std::endl;
                    break;
                }
        }
    }
    g_tekYesNoBox(rdram, ctx, runtime);
}

// Dec 14 (v1.0.10): the interrogation box draws a controller stick picture in its middle (int_analog_center / left /
// right / up / down.tga, handles at 0x42C928-0x42C948, loaded by the HUD init at 0x122854). With keyboard words on
// (the player uses the keyboard / mouse) that picture is left out; the box, the chosen side's highlight and the four
// method names stay, and the line above already names the keys. 0x19B980 = the game's "draw a whole picture"
// (handle, x, y, ...); the widget's stick picture is its only call with the return address 0x122408 (the widget
// 0x121A70-0x122424 draws it last). Found by the PUNISHER FABLE session reading SLUS_208.64. TEK_INTERROGATION_STICK=1
// keeps the picture.
PS2Runtime::RecompiledFunction g_tekDrawPicture = nullptr;
void tek_drawPicture(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    static const bool keepStick = [] { const char *v = std::getenv("TEK_INTERROGATION_STICK"); return v && *v == '1'; }();
    if (!keepStick && getRegU32(ctx, 31) == 0x00122408u && ps2_text_swaps::pcWordsWanted())
    {
        const uint32_t handle = GPR_U32(ctx, 4);
        for (uint32_t addr : {0x0042C928u, 0x0042C930u, 0x0042C938u, 0x0042C940u, 0x0042C948u})
        {
            const uint8_t *p = getMemPtr(rdram, addr);
            uint32_t stick = 0;
            if (p)
                std::memcpy(&stick, p, 4);
            if (p && stick == handle)
            {
                static int s_said = 0;
                if (s_said++ < 3)
                    std::cerr << "[interrogation] the controller stick picture is left out (keyboard words)" << std::endl;
                ctx->pc = getRegU32(ctx, 31); // return to the caller without drawing
                return;
            }
        }
    }
    g_tekDrawPicture(rdram, ctx, runtime);
}

// v1.0.11 item 19: the message box (0x124A10; a1 = the message, +0xC4 = its picture handle or -1). The interrogation
// tip ("Use W, A, S or D to pick an interrogation method") shows the controller stick picture (arrow_stick.tga, its
// handle at 0x4344C0): left out while keyboard words are on, so the box is also sized without it. The handle goes
// back after the call; if the game's code left the call early (a thread switch), it goes back on the next call.
PS2Runtime::RecompiledFunction g_tekMessageBox = nullptr;
void tek_messageBox(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    static uint32_t s_pendingAt = 0, s_pendingHandle = 0;
    const uint32_t none = 0xFFFFFFFFu;
    if (s_pendingAt)
    {
        if (uint8_t *p = getMemPtr(rdram, s_pendingAt))
        {
            uint32_t now = 0;
            std::memcpy(&now, p, 4);
            if (now == none)
                std::memcpy(p, &s_pendingHandle, 4);
        }
        s_pendingAt = 0;
    }
    static const bool keepStick = [] { const char *v = std::getenv("TEK_INTERROGATION_STICK"); return v && *v == '1'; }();
    const uint32_t pictureAt = GPR_U32(ctx, 5) + 0xC4u;
    uint8_t *picture = getMemPtr(rdram, pictureAt);
    const uint8_t *stickAt = getMemPtr(rdram, 0x004344C0u);
    uint32_t now = 0, stick = 0;
    if (picture && stickAt)
    {
        std::memcpy(&now, picture, 4);
        std::memcpy(&stick, stickAt, 4);
    }
    const bool hide = !keepStick && picture && stickAt && now == stick && static_cast<int32_t>(stick) > 0 &&
                      ps2_text_swaps::pcWordsWanted();
    if (!hide)
    {
        g_tekMessageBox(rdram, ctx, runtime);
        return;
    }
    static int s_said = 0;
    if (s_said++ < 3)
        std::cerr << "[interrogation] the tip box's stick picture is left out (keyboard words)" << std::endl;
    const uint32_t returnTo = getRegU32(ctx, 31);
    std::memcpy(picture, &none, 4);
    g_tekMessageBox(rdram, ctx, runtime);
    if (ctx->pc == returnTo)
        std::memcpy(picture, &now, 4);
    else
    {
        s_pendingAt = pictureAt;
        s_pendingHandle = now;
    }
}

void tek_strtod(uint8_t *rdram, R5900Context *ctx, PS2Runtime *)
{
    ctx->pc = getRegU32(ctx, 31); // return to the caller (see tekReturnFirst above: why every native handler does this)
    // the first start: the game's tables wait for the player's choice (tek_settings_menu's choice screen)
    if (tek_live::values().contentVersion.load(std::memory_order_relaxed) == 0)
    {
        static bool said = false;
        if (!said)
        {
            said = true;
            std::cerr << "[version] not chosen yet: the game waits for the choice screen" << std::endl;
        }
        while (tek_live::values().contentVersion.load(std::memory_order_relaxed) == 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    tek_applyVersion(rdram);
    const uint32_t textAddr = getRegU32(ctx, 5);
    const uint32_t endAddr = getRegU32(ctx, 6);
    std::string text;
    for (uint32_t i = 0; i < 512u; ++i)
    {
        const uint8_t *p = getMemPtr(rdram, textAddr + i);
        if (!p || *p == 0)
            break;
        text.push_back(static_cast<char>(*p));
    }
    char *hostEnd = nullptr;
    const double value = std::strtod(text.c_str(), &hostEnd);
    const uint32_t used = hostEnd ? static_cast<uint32_t>(hostEnd - text.c_str()) : 0u;
    if (endAddr != 0u)
        if (uint8_t *e = getMemPtr(rdram, endAddr))
        {
            const uint32_t guestEnd = textAddr + used;
            std::memcpy(e, &guestEnd, 4);
        }
    uint64_t bits;
    std::memcpy(&bits, &value, 8);
    setReturnU64(ctx, bits);
}


// Real mouse look (Dec 5). Found with a scripted right-stick turn (VENDETTA_PADSCRIPT "152:RX=255:2.0"),
// TEK_SNAPSHOT_AT and TEK_WATCH. The aim update 0x14DDB0 (a0 = a character; Frank and some NPCs use it):
//   - 0x185F40 turns the character's orientation (matrix at +0x304) into pitch (+0x2C4) and yaw (+0x2C8), radians;
//   - pitch += [+0x2B0] + frame time x [+0x28C] x k, yaw += [+0x2AC] + frame time x [+0x290] x k (the stick's turn
//     speed is +0x28C / +0x290; +0x2AC / +0x2B0 are a per-frame extra);
//   - pitch is clamped to -1..1, yaw wrapped to 0..2 pi, and 0x185D50 rebuilds the matrix.
// The mouse's motion goes into the per-frame extra for that one call (put back afterwards), so the game's own pitch
// limits, wrap and everything that follows the aim still apply, with no stick dead zone, acceleration or speed cap.
// Only the character the camera follows gets it: the camera update 0x1024B0 is called with a1 = that character.
// (Writing the camera's own fields does nothing: it rebuilds them from the character every frame.)
// TEK_MOUSE_LOOK=stick: the old mouse-as-right-stick. TEK_MOUSE_LOOK_LOG=1: logs the characters and the angles.
namespace
{
    PS2Runtime::RecompiledFunction g_tekAimUpdate = nullptr;
    PS2Runtime::RecompiledFunction g_tekCameraUpdate = nullptr;
    uint32_t g_tekCameraTarget = 0u; // the game thread only
    uint32_t g_tekCameraObject = 0u; // a0 of the camera update (0x48A310 in the levels tried)
}

// Widescreen (VENDETTA_WIDESCREEN=16:9 / settings.toml [display] shape = "widescreen"; runtime/ps2_widescreen.h).
// The 3-D projection is built by 0x192230 (f12 = the field of view in degrees when >= 2): it takes t = tan(fov / 2),
// X scale = d / t and Y scale = d x [0x42D2D0] / t (0x42D2D0 = 1.287, the game's aspect fix for its 640x448 picture;
// 0x196610 reads it). For a picture k = target / (4/3) times wider (hor+): t x k, and the aspect value x k so the
// height stays the same. The frame is drawn squeezed into the game's 4:3 buffer; the window shows it at the target
// shape (markWideFrame). Same idea as ElHecht's PCSX2 patch (fov value x 4/3, a "zoom" constant 0.5 -> 0.6266, which
// only approximates the exact tan x k).
namespace
{
    PS2Runtime::RecompiledFunction g_tekProjection = nullptr;
    float g_tekAspectBase = 0.0f;    // the game's own value at 0x42D2D0
    float g_tekAspectWritten = 0.0f; // what we put there
    float g_tekTanX = 0.41421f, g_tekTanY = 0.32185f; // the last projection's tan(half angle) across / up
}

// TEK_FOV (settings [display] fov, percent, 80-130): the view's width x fov / 100 (tan x that; both directions, so the
// picture's shape stays), also at 4:3.
float tek_fovScale()
{
    // live: the F1 menu's Display > Field of view (tek_live_settings.h, filled from TEK_FOV at start)
    return std::clamp(static_cast<float>(tek_live::values().fov.load(std::memory_order_relaxed)), 80.0f, 130.0f) / 100.0f;
}

void tek_projection(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    const float target = ps2_widescreen::targetAspect();
    const float k = target > 0.0f ? std::max(1.0f, target / (4.0f / 3.0f)) : 1.0f;
    const float s = tek_fovScale();
    float fov;
    std::memcpy(&fov, &ctx->f[12], 4);
    ps2_widescreen::markSceneFrame(); // the HUD options (scale, opacity, hidden) apply over a 3-D scene, any shape
    if ((k > 1.001f || std::fabs(s - 1.0f) > 0.001f) && fov >= 2.0f && fov < 179.0f)
    {
        constexpr float kPi = 3.14159265358979f;
        const float wide = 2.0f * std::atan(std::min(k * s * std::tan(fov * kPi / 360.0f), 50.0f)) * 180.0f / kPi;
        std::memcpy(&ctx->f[12], &wide, 4);
    }
    if (k > 1.001f)
    {
        if (uint8_t *p = getMemPtr(rdram, 0x0042D2D0u))
        {
            float now;
            std::memcpy(&now, p, 4);
            if (now != g_tekAspectWritten) // first call, or the game set its own value since
                g_tekAspectBase = now;
            g_tekAspectWritten = g_tekAspectBase * k;
            std::memcpy(p, &g_tekAspectWritten, 4);
        }
        const bool wasWide = ps2_widescreen::wideNow();
        ps2_widescreen::markWideFrame();
        static const bool log = std::getenv("TEK_WIDE_LOG") != nullptr;
        if (log && !wasWide)
        {
            static const auto start = std::chrono::steady_clock::now();
            std::cerr << "[widescreen] wide frames (re)start at "
                      << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() << " s after the first"
                      << std::endl;
        }
        static int logged = 0;
        if (log && logged < 8)
        {
            ++logged;
            float wide;
            std::memcpy(&wide, &ctx->f[12], 4);
            std::cerr << "[widescreen] projection: fov " << fov << " -> " << wide << ", aspect " << g_tekAspectBase
                      << " -> " << g_tekAspectWritten << std::endl;
        }
    }
    else if (g_tekAspectWritten != 0.0f)
    {
        // widescreen turned off in the F1 menu: the game's own aspect back, if it still holds ours
        if (uint8_t *p = getMemPtr(rdram, 0x0042D2D0u))
        {
            float now;
            std::memcpy(&now, p, 4);
            if (now == g_tekAspectWritten)
                std::memcpy(p, &g_tekAspectBase, 4);
        }
        g_tekAspectWritten = 0.0f;
    }
    // TEK_CAM_PROBE: the projection builder's arguments (where it writes), the first few calls
    if (static const bool probe = std::getenv("TEK_CAM_PROBE") != nullptr; probe)
    {
        static int n = 0;
        if (n < 6)
        {
            ++n;
            float f12, f13, f14;
            std::memcpy(&f12, &ctx->f[12], 4);
            std::memcpy(&f13, &ctx->f[13], 4);
            std::memcpy(&f14, &ctx->f[14], 4);
            std::fprintf(stderr, "[camprobe] projection a0 0x%x a1 0x%x a2 0x%x a3 0x%x f12 %.3f f13 %.3f f14 %.3f ra 0x%x\n",
                         getRegU32(ctx, 4), getRegU32(ctx, 5), getRegU32(ctx, 6), getRegU32(ctx, 7), f12, f13, f14, getRegU32(ctx, 31));
        }
    }
    g_tekProjection(rdram, ctx, runtime);
    // the view's tan(half angle) across and up, as built (fov after widescreen / TEK_FOV; up = across / the aspect
    // value), for the Vulkan output's motion vectors
    {
        float fovNow = 0.0f, aspect = 0.0f;
        std::memcpy(&fovNow, &ctx->f[12], 4);
        if (const uint8_t *p = getMemPtr(rdram, 0x0042D2D0u))
            std::memcpy(&aspect, p, 4);
        if (fovNow >= 2.0f && fovNow < 179.0f && aspect > 0.1f)
        {
            g_tekTanX = std::tan(fovNow * 3.14159265358979f / 360.0f);
            g_tekTanY = g_tekTanX / aspect;
        }
    }
}

// The HUD in a wide frame (GS::setWidescreenOverlayRule): textured sprites drawn into the 640-wide screen with no depth
// test or ZTST = always (VENDETTA_HUDLOG in the alley: the health bar, skulls, score digits). The 3-D light halos are
// sprites too but depth-tested (ZTST = GEQUAL); the full-screen dark layer and the clears have no texture; the 128x128
// render target is narrower. The GS front end squeezes each HUD element back to its 4:3 shape around its corner.
// v1.0.9 (Dec 11, #3 "zebra stripes" in Slaughter mode, 16:9 only): Slaughter mode's full-screen effect copies the
// game's own 3-D picture back over itself in vertical strips of textured sprites, with no depth test, so the rule took
// each strip for a HUD element and squeezed it towards its corner: black gaps between the strips. A sprite whose
// texture is a picture the 3-D scene was drawn into (a depth-tested draw into a 512+ wide buffer, remembered here) is
// a full-screen effect, not HUD: it stays where the game put it. TEK_HUD_SCENE_READS=1 = the old rule.
namespace
{
    struct TekSceneTarget
    {
        uint32_t firstBlock = 0, endBlock = 0; // in 256-byte texture blocks
    };
    std::array<TekSceneTarget, 4> g_tekSceneTargets{};
    size_t g_tekSceneTargetNext = 0;
}

bool tek_hudRule(const GSPrimReg &prim, const GSContext &context)
{
    const uint64_t test = context.test;
    const bool depthTested = ((test >> 16) & 1u) != 0u && ((test >> 17) & 3u) != 1u;
    if (depthTested && context.frame.fbw * 64u >= 512u)
    {
        // a 3-D scene picture: frame pages (2048 words) -> texture blocks (64 words), 640 x 512 x 4 bytes at most
        const uint32_t first = context.frame.fbp * 32u;
        const uint32_t end = first + (context.frame.fbw * 64u * 512u * 4u) / 256u;
        bool known = false;
        for (const TekSceneTarget &t : g_tekSceneTargets)
            known |= t.firstBlock == first && t.endBlock == end;
        if (!known)
        {
            g_tekSceneTargets[g_tekSceneTargetNext] = {first, end};
            g_tekSceneTargetNext = (g_tekSceneTargetNext + 1u) % g_tekSceneTargets.size();
        }
    }
    if (prim.type != GS_PRIM_SPRITE || !prim.tme)
        return false;
    if (depthTested)
        return false;
    if (context.frame.fbw * 64u < 512u)
        return false;
    static const bool oldRule = [] {
        const char *v = std::getenv("TEK_HUD_SCENE_READS");
        return v && v[0] == '1';
    }();
    if (!oldRule)
        for (const TekSceneTarget &t : g_tekSceneTargets)
            if (t.endBlock > t.firstBlock && context.tex0.tbp0 >= t.firstBlock && context.tex0.tbp0 < t.endBlock)
                return false; // reads the 3-D picture: a full-screen effect
    return true;
}

// The aim mode (R3, a toggle): the camera update's object gets flag 0x400 at +0x2EC while aiming over the shoulder
// (its distance +0x2F4 goes 3.0 -> 0.63); 0x800 while it swings back out. Found with TEK_SNAPSHOT_AT around R3 presses.
// The game's own stick turns at the same speed in both modes (measured: 3.34 rad for a 1 s full-right hold).
bool tek_cameraAiming(uint8_t *rdram)
{
    if (g_tekCameraObject == 0u)
        return false;
    uint32_t flags = 0u;
    if (const uint8_t *p = getMemPtr(rdram, g_tekCameraObject + 0x2ECu))
        std::memcpy(&flags, p, 4);
    return (flags & 0x400u) != 0u;
}

// The game's frame clock, 0x18BF30 (once a frame). It reads EE timer 0 (0x18D7B0, microseconds), takes the time
// since the last frame, and keeps it between [0x42D218] = 1/120 s (a shorter frame first sleeps the rest, 0x18C540)
// and [0x42D220] = 1/15 s; the result (x 1/[0x42D210], a time scale = 1) goes to 0x42D1F0, the raw one to 0x42D1F8.
// 0x42D200 = the average frames a second over the last 16; 0x5EC178 = a millisecond clock. So the game runs on real
// time, not on frame counts. TEK_GAMECLOCK_LOG=1 prints every 5 s: game frames, the game's ms clock against real
// time, its average fps, and how many frames hit the 1/120 floor or the 1/15 ceiling.
namespace
{
    PS2Runtime::RecompiledFunction g_tekFrameClock = nullptr;
}

// TeKComps (Dec 7 night, fix 6): the frame clock 0x18BF30 also adds round(1000 x dt) ms to the clock at 0x5EC178 that
// times the animated textures (0x1819E0 / 0x181BF0: frame = ms x 0.001 x the bitmap's fps). At 60 that is 17 ms a
// frame (+2%, like a PS2); at 120 it is 8 ms (-4%), at 144 7 ms. With game_clock_hz other than 60 the clock now keeps
// the fractions (exact real time); at 60 nothing changes. The game's own time (dt) and sound are real time already.
bool g_tekAnimClockExact = false;
void tek_animClockFix(uint8_t *rdram, uint32_t before)
{
    static double carry = 0.0;
    uint32_t after = 0;
    float dt = 0.0f;
    std::memcpy(&after, rdram + 0x5EC178u, 4);
    std::memcpy(&dt, rdram + 0x42D1F0u, 4);
    if (after <= before || after - before > 1000u || !(dt > 0.0f) || dt > 1.0f)
        return; // paused (nothing added), reset or a strange frame: leave the game's value
    const double exact = 1000.0 * static_cast<double>(dt) + carry;
    const uint32_t whole = static_cast<uint32_t>(exact);
    carry = exact - whole;
    const uint32_t fixed = before + whole;
    std::memcpy(rdram + 0x5EC178u, &fixed, 4);
}

// TEST ONLY (v1.0.11, items 32 / 33; Fable's v1011-fable-level-start.md): start a test run in a level part.
// TEK_START_LEVEL=nycrack3.rfl asks for that level from a menu (the console's "level" as plain writes),
// TEK_START_POS=x,y,z moves the player there (the console's "teleport", 0x14B6E0), TEK_START_EVENT=0x14000D6 fires that
// level event (0x257A60, what a trigger box calls), TEK_START_SAFE=1 the player can't be hurt. A game function runs by
// letting the game make the call: ctx->pc = the function, returning to 0x15D900 (the main loop after the frame clock).
// Test memory card only: a level start can autosave.
static uint32_t tekRd(uint8_t *r, uint32_t a) { uint32_t v = 0; std::memcpy(&v, r + (a & 0x1FFFFFFu), 4); return v; }
static void tekWr(uint8_t *r, uint32_t a, uint32_t v) { std::memcpy(r + (a & 0x1FFFFFFu), &v, 4); }
static void tek_levelStart(uint8_t *rdram, R5900Context *ctx)
{
    static const char *level = std::getenv("TEK_START_LEVEL");
    static const char *pos = std::getenv("TEK_START_POS");
    static const char *event = std::getenv("TEK_START_EVENT");
    static const bool safe = std::getenv("TEK_START_SAFE") != nullptr;
    // TEK_START_WEAPON=<number in the weapon table, 0 = Colt 1911, 1 = Remington 870>: given through the game's own
    // console line, once, 2 s into the level
    static const char *weapon = std::getenv("TEK_START_WEAPON");
    static bool armed = false;
    if (!level && !pos && !event && !weapon)
        return;
    static uint32_t lastState = ~0u;
    static int frames = 0; // frames in this state
    static bool started = false, moved = false, fired = false, pcSaid = false;
    const int32_t top = static_cast<int32_t>(tekRd(rdram, 0x42C8C8u));
    const uint32_t state = (top < 0 || top > 64) ? 0u : tekRd(rdram, 0x4B2FB0u + 4u * static_cast<uint32_t>(top));
    if (state != lastState)
    {
        std::cerr << "[start] game state 0x" << std::hex << state << std::dec << std::endl;
        lastState = state;
        frames = 0;
    }
    ++frames;
    if (level && !started)
    {
        if ((state == 2u || state == 4u) && frames >= 120 && std::strlen(level) < 24)
        {
            std::memcpy(rdram + 0x4E3430u, level, std::strlen(level) + 1);
            std::memcpy(rdram + 0x42CB60u, "loading_bg.tga", 15);
            tekWr(rdram, 0x4B1B30u, 0u);
            tekWr(rdram, 0x53A2D8u, 1u);
            tekWr(rdram, tekRd(rdram, 0x4338C0u) + 0x808u, 0xFFFFFFFFu);
            tekWr(rdram, 0x4B2FF0u, 0x1Au);
            rdram[0x4B2FF8u] = rdram[0x4B3000u] = rdram[0x4B3044u] = rdram[0x4B3045u] = 0;
            started = true;
            std::cerr << "[start] asked for " << level << std::endl;
        }
        return;
    }
    const uint32_t player = tekRd(rdram, 0x4B17C8u);
    if (state != 0x20u || player == 0u || frames < 60)
        return;
    if (safe)
        tekWr(rdram, player + 0x80u, tekRd(rdram, player + 0x80u) | 4u);
    if (ctx->pc != 0x15D900u) // only when the frame clock has finished and goes back to the main loop
    {
        if (!pcSaid)
        {
            pcSaid = true;
            std::cerr << "[start] after the frame clock pc = 0x" << std::hex << ctx->pc << std::dec << " (waiting for 0x15d900)" << std::endl;
        }
        return;
    }
    if (pos && !moved)
    {
        float p[3];
        moved = true;
        if (std::sscanf(pos, "%f,%f,%f", &p[0], &p[1], &p[2]) == 3)
        {
            std::memcpy(rdram + 0x5EB210u, p, 12);
            SET_GPR_U32(ctx, 4, player);
            SET_GPR_U32(ctx, 5, 0x5EB210u);
            SET_GPR_U32(ctx, 6, 1u);
            std::cerr << "[start] player moved to " << pos << std::endl;
            ctx->pc = 0x14B6E0u; // returns to 0x15D900
            return;
        }
    }
    if (weapon && !armed && frames >= 120)
    {
        armed = true;
        const int n = std::atoi(weapon);
        if (n >= 0 && n < 27)
        {
            const char *name = reinterpret_cast<const char *>(rdram + 0x1A63A20u + 0x1D0u * static_cast<uint32_t>(n));
            char line[76];
            std::snprintf(line, sizeof(line), "set_player_weapon %s \"%.32s\"", std::getenv("TEK_START_WEAPON_SLOT") ? std::getenv("TEK_START_WEAPON_SLOT") : "right", name);
            std::memcpy(rdram + 0x5EB210u + 0x40u, line, std::strlen(line) + 1); // copied by the function first thing
            std::cerr << "[start] console: " << line << std::endl;
            SET_GPR_U32(ctx, 4, 0x5EB250u);
            ctx->pc = 0x18B1F0u; // returns to 0x15D900
            return;
        }
    }
    if (event && !fired && frames >= 180) // 2 s after the move
    {
        fired = true;
        const uint32_t want = static_cast<uint32_t>(std::strtoul(event, nullptr, 0));
        const uint32_t n = tekRd(rdram, 0x1BF16B0u);
        for (uint32_t i = 0; i < n && i < 500u; ++i)
        {
            const uint32_t e = tekRd(rdram, 0x1BF16B4u + 4u * i);
            if (e == 0u || tekRd(rdram, e) != want)
                continue;
            std::cerr << "[start] event 0x" << std::hex << want << std::dec << " fired" << std::endl;
            SET_GPR_U32(ctx, 4, e);
            SET_GPR_S32(ctx, 5, -1);
            SET_GPR_S32(ctx, 6, -1);
            SET_GPR_S32(ctx, 7, -1);
            SET_GPR_U32(ctx, 8, 1u);
            ctx->pc = 0x257A60u; // returns to 0x15D900
            return;
        }
        std::cerr << "[start] event not in this level (" << n << " events)" << std::endl;
    }
}

// TEST ONLY (item 33, TEK_LOG_BLAST=1; Fable's v1011-fable-item33.md "the run that decides it"): every level event that
// fires (0x257A60), every blast (0x164810, Explode), and every person a blast reaches (0x14A280): health, position, and
// the death type (+0x824; 0x1E-0x21 = thrown by the blast) after.
PS2Runtime::RecompiledFunction g_tekEventFire = nullptr, g_tekExplode = nullptr, g_tekBlastHit = nullptr;
static uint32_t g_tekBlastBodies[4] = {};
static float g_tekBlastAt = -1.0f;
static float tekGameSeconds(uint8_t *rdram) { return tekRd(rdram, 0x5EC178u) / 1000.0f; }
void tek_eventFire(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    const uint32_t e = GPR_U32(ctx, 4);
    std::fprintf(stderr, "[blast] %.2f s event 0x%X fired (a1 %d t0 %d)\n", tekGameSeconds(rdram), e ? tekRd(rdram, e) : 0u,
                 static_cast<int>(GPR_U32(ctx, 5)), static_cast<int>(GPR_U32(ctx, 8)));
    g_tekEventFire(rdram, ctx, runtime);
}
void tek_explode(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    const uint32_t e = GPR_U32(ctx, 4);
    std::fprintf(stderr, "[blast] %.2f s Explode, a0 0x%X (event 0x%X)\n", tekGameSeconds(rdram), e, e ? tekRd(rdram, e) : 0u);
    g_tekExplode(rdram, ctx, runtime);
}
void tek_blastHit(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    const uint32_t a0 = GPR_U32(ctx, 4), a1 = GPR_U32(ctx, 5), ra = GPR_U32(ctx, 31);
    const uint32_t who = a0 ? tekRd(rdram, a0 + 0x10u) : 0u;
    auto f = [&](uint32_t at) { const uint32_t v = tekRd(rdram, at); float x; std::memcpy(&x, &v, 4); return x; };
    const uint32_t obj = a0; // the person (Dec 15 run: [a0+0x10] is not a pointer)
    (void)who;
    std::fprintf(stderr, "[blast] %.2f s hit a0 0x%X a1 0x%X obj 0x%X: health %.1f (int %d), at %.1f %.1f %.1f, death 0x%X\n",
                 tekGameSeconds(rdram), a0, a1, obj, f(obj + 0xD4u), static_cast<int>(tekRd(rdram, obj + 0xD4u)), f(obj + 0x18u),
                 f(obj + 0x1Cu), f(obj + 0x20u), tekRd(rdram, obj + 0x824u));
    g_tekBlastHit(rdram, ctx, runtime);
    for (uint32_t &b : g_tekBlastBodies) // followed for 3 s by tek_blastFollow (Fable 33b: did the body fall?)
        if (b == 0u || b == obj)
        {
            b = obj;
            break;
        }
    g_tekBlastAt = tekGameSeconds(rdram);
    std::fprintf(stderr, "[blast]   after: health %.1f, death 0x%X%s\n", f(obj + 0xD4u), tekRd(rdram, obj + 0x824u),
                 ctx->pc == ra ? "" : " (not finished yet)");
}

// TEST ONLY (v1.0.12 item 6, TEK_LOG_SHOTS=1): where each shot goes. 0x1EE220 fires it: a2 = the muzzle, a3 = the shot's
// matrix, direction at +0x18; the caller's direction before the spread is still at a3 + 0x30 (0x1ED050). Prints the
// angle to the right and up of the aim, in degrees.
PS2Runtime::RecompiledFunction g_tekShot = nullptr;
void tek_shot(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    const uint32_t m = getRegU32(ctx, 7);
    if (const uint32_t ra = getRegU32(ctx, 31); ra == 0x1ED0D0u || ra == 0x28CC80u)
    {
        auto f = [&](uint32_t at) { const uint32_t v = tekRd(rdram, at); float x; std::memcpy(&x, &v, 4); return x; };
        const uint32_t from = ra == 0x28CC80u ? getRegU32(ctx, 4) + 0xA0u : m + 0x30u; // (bursts keep it in the gun)
        const float d[3] = {f(m + 0x18u), f(m + 0x1Cu), f(m + 0x20u)}, a[3] = {f(from), f(from + 4u), f(from + 8u)};
        const float len = std::sqrt(a[0] * a[0] + a[2] * a[2]);
        const float r[3] = {len > 0.0f ? a[2] / len : 0.0f, 0.0f, len > 0.0f ? -a[0] / len : 0.0f};
        const float u[3] = {a[1] * r[2] - a[2] * r[1], a[2] * r[0] - a[0] * r[2], a[0] * r[1] - a[1] * r[0]};
        const float right = d[0] * r[0] + d[1] * r[1] + d[2] * r[2], up = d[0] * u[0] + d[1] * u[1] + d[2] * u[2];
        std::fprintf(stderr, "[shot] right %+.3f up %+.3f deg, aim %.4f %.4f %.4f\n", right * 57.29578f, up * 57.29578f, a[0], a[1], a[2]);
    }
    g_tekShot(rdram, ctx, runtime);
}

static void tek_blastFollow(uint8_t *rdram)
{
    static float last = -1.0f;
    const float now = tekGameSeconds(rdram);
    if (g_tekBlastAt < 0.0f || now - g_tekBlastAt > 3.0f || now - last < 0.1f)
        return;
    last = now;
    auto f = [&](uint32_t at) { const uint32_t v = tekRd(rdram, at); float x; std::memcpy(&x, &v, 4); return x; };
    for (uint32_t b : g_tekBlastBodies)
        if (b)
            std::fprintf(stderr, "[blast] %.2f s body 0x%X at %.2f %.2f %.2f\n", now, b, f(b + 0x18u), f(b + 0x1Cu), f(b + 0x20u));
}


// v1.0.11 items 2 / 3 (Fable's v1011-fable-item2-3c.md): the weapon table (0x1A63A20 + 0x1D0 * weapon) is made once at
// start-up from weapons.tbl (0x1E3EB0). Our float math rounds to nearest; the PS2's adder and multiplier round
// differently, so 120 words came out one step off (Colt fire delay 150 ms, PS2 149; spread 1 bit). Each word is set to the
// PS2's value once the table is complete, only where it holds exactly our value (a changed weapons.tbl is left alone).
// Checked against the PCSX2 save states: range, damage and clips were already equal.
struct TekWeaponWord { uint8_t weapon; uint16_t offset; uint32_t ours, ps2; };
static const TekWeaponWord kTekWeaponWords[] = {
// Weapon table words (0x1A63A20 + 0x1D0 * weapon + offset) that our float rounding makes different from the PS2.
// { weapon, offset, what ours has, what the PS2 has }. Left: our snapshots (dec7/i23-a, i23-b). Right: PCSX2 save state 01.
// Colt 1911
{ 0, 0x0AC, 0x00000096u, 0x00000095u },
{ 0, 0x0B0, 0x0000028Au, 0x00000289u },
{ 0, 0x100, 0xB9BA32ABu, 0xB9BA3555u },
{ 0, 0x104, 0xBB0BA600u, 0xBB0BA800u },
{ 0, 0x108, 0x3F7FA62Fu, 0x3F7FA630u },
// Remington 870
{ 1, 0x0AC, 0x0000044Cu, 0x0000044Bu },
{ 1, 0x0B0, 0x0000044Cu, 0x0000044Bu },
{ 1, 0x108, 0x3F7F85C3u, 0x3F7F85C4u },
{ 1, 0x10C, 0x3F7F85C3u, 0x3F7F85C4u },
{ 1, 0x110, 0x3F7F85C3u, 0x3F7F85C4u },
{ 1, 0x114, 0x3F7F85C3u, 0x3F7F85C4u },
// Daewoo USAS12
{ 2, 0x108, 0x3F7F85C3u, 0x3F7F85C4u },
{ 2, 0x10C, 0x3F7F85C3u, 0x3F7F85C4u },
{ 2, 0x110, 0x3F7F85C3u, 0x3F7F85C4u },
{ 2, 0x114, 0x3F7F85C3u, 0x3F7F85C4u },
// Grenade Launcher
{ 3, 0x0AC, 0x00000578u, 0x00000577u },
{ 3, 0x0B0, 0x00001518u, 0x00001517u },
// LAW
{ 4, 0x0AC, 0x00000578u, 0x00000577u },
{ 4, 0x0B0, 0x00001518u, 0x00001517u },
{ 4, 0x120, 0x3D32B8C3u, 0x3D32B8C2u },
// Ingram Mac 10
{ 5, 0x0AC, 0x00000046u, 0x00000045u },
{ 5, 0x0B0, 0x00000046u, 0x00000045u },
{ 5, 0x0B8, 0x0000012Cu, 0x0000012Bu },
{ 5, 0x100, 0xB97F4E66u, 0xB97F5000u },
{ 5, 0x104, 0xBB9F9100u, 0xBB9F9200u },
{ 5, 0x108, 0x3F7FA62Fu, 0x3F7FA630u },
{ 5, 0x110, 0x3F7FFFE6u, 0x3F7FFFE7u },
{ 5, 0x12C, 0x3E99999Au, 0x3E999999u },
// OA-93
{ 6, 0x0AC, 0x00000050u, 0x0000004Fu },
{ 6, 0x0B0, 0x00000050u, 0x0000004Fu },
{ 6, 0x100, 0xB94D759Au, 0xB94D7666u },
{ 6, 0x104, 0xBC006980u, 0xBC006A00u },
{ 6, 0x108, 0x3F7F99D0u, 0x3F7F99D1u },
{ 6, 0x114, 0x3F7FA62Fu, 0x3F7FA630u },
{ 6, 0x124, 0x3E32B8C3u, 0x3E32B8C2u },
{ 6, 0x12C, 0x3E99999Au, 0x3E999999u },
// Barret M-95
{ 7, 0x0AC, 0x00000A28u, 0x00000A27u },
{ 7, 0x0B0, 0x00000A28u, 0x00000A27u },
{ 7, 0x120, 0x3DB2B8C3u, 0x3DB2B8C2u },
// Colt M16A4
{ 8, 0x100, 0xB93D6B33u, 0xB93D6C00u },
{ 8, 0x104, 0xBB6CC600u, 0xBB6CC700u },
{ 8, 0x108, 0x3F7F85C3u, 0x3F7F85C4u },
{ 8, 0x110, 0x3F7FFD81u, 0x3F7FFD82u },
{ 8, 0x12C, 0x3E99999Au, 0x3E999999u },
// AK103
{ 9, 0x100, 0xB8FC3666u, 0xB8FC34CDu },
{ 9, 0x104, 0xBB1DA200u, 0xBB1DA100u },
{ 9, 0x10C, 0x3F7ED249u, 0x3F7ED24Au },
{ 9, 0x120, 0x3CAB92A7u, 0x3CAB92A6u },
{ 9, 0x12C, 0x3E99999Au, 0x3E999999u },
// M-60
{ 10, 0x108, 0x3F7FA62Fu, 0x3F7FA630u },
{ 10, 0x10C, 0x3F7E1781u, 0x3F7E1782u },
{ 10, 0x120, 0x3CAB92A7u, 0x3CAB92A6u },
{ 10, 0x124, 0x3DFA35DEu, 0x3DFA35DCu },
// HK MP5/40
{ 11, 0x0AC, 0x00000050u, 0x0000004Fu },
{ 11, 0x0B0, 0x00000050u, 0x0000004Fu },
{ 11, 0x110, 0x3F7FF067u, 0x3F7FF068u },
// XM-29
{ 12, 0x100, 0xB9049533u, 0xB904959Au },
{ 12, 0x104, 0xBBA5BA80u, 0xBBA5BB00u },
{ 12, 0x108, 0x3F7FA62Fu, 0x3F7FA630u },
{ 12, 0x114, 0x3F7FA62Fu, 0x3F7FA630u },
// FlameThrower
{ 13, 0x0AC, 0x00000050u, 0x0000004Fu },
{ 13, 0x0B0, 0x00000050u, 0x0000004Fu },
// Hunter
{ 14, 0x0AC, 0x0000015Eu, 0x0000015Du },
{ 14, 0x0B0, 0x0000041Au, 0x00000418u },
{ 14, 0x108, 0x3F7F85C3u, 0x3F7F85C4u },
{ 14, 0x10C, 0x3F7ED249u, 0x3F7ED24Au },
{ 14, 0x120, 0x3C2B92A7u, 0x3C2B92A6u },
// 357
{ 15, 0x100, 0xBA3A3400u, 0xBA3A32ABu },
{ 15, 0x104, 0xBB8BA700u, 0xBB8BA600u },
{ 15, 0x10C, 0x3F7F35F9u, 0x3F7F35FAu },
// P90
{ 16, 0x0AC, 0x00000050u, 0x0000004Fu },
{ 16, 0x0B0, 0x00000050u, 0x0000004Fu },
{ 16, 0x108, 0x3F7FCD79u, 0x3F7FCD7Au },
{ 16, 0x10C, 0x3F7FB487u, 0x3F7FB488u },
{ 16, 0x12C, 0x3E99999Au, 0x3E999999u },
// Desert Eagle
{ 17, 0x0B0, 0x000002BCu, 0x000002BBu },
{ 17, 0x100, 0xB822BEB8u, 0xB822C000u },
{ 17, 0x104, 0xBAFE4A00u, 0xBAFE4C00u },
{ 17, 0x108, 0x3F7F85C3u, 0x3F7F85C4u },
{ 17, 0x110, 0x3F7FFD81u, 0x3F7FFD82u },
// BushwackerRifle
{ 19, 0x100, 0xB8FC3666u, 0xB8FC34CDu },
{ 19, 0x104, 0xBB1DA200u, 0xBB1DA100u },
{ 19, 0x10C, 0x3F7ED249u, 0x3F7ED24Au },
{ 19, 0x120, 0x3CAB92A7u, 0x3CAB92A6u },
{ 19, 0x12C, 0x3E99999Au, 0x3E999999u },
// BushwackerShotgun
{ 20, 0x108, 0x3F7F85C3u, 0x3F7F85C4u },
{ 20, 0x10C, 0x3F7F85C3u, 0x3F7F85C4u },
{ 20, 0x110, 0x3F7F85C3u, 0x3F7F85C4u },
{ 20, 0x114, 0x3F7F85C3u, 0x3F7F85C4u },
// BushwackerRocket
{ 21, 0x0AC, 0x00000578u, 0x00000577u },
{ 21, 0x0B0, 0x000020D0u, 0x000020CFu },
{ 21, 0x120, 0x3D32B8C3u, 0x3D32B8C2u },
// Turret
{ 22, 0x0AC, 0x0000012Cu, 0x0000012Bu },
{ 22, 0x0B0, 0x0000012Cu, 0x0000012Bu },
{ 22, 0x108, 0x3F7FFF1Au, 0x3F7FFF1Bu },
{ 22, 0x10C, 0x3F7FFF1Au, 0x3F7FFF1Bu },
{ 22, 0x110, 0x3F7FFF1Au, 0x3F7FFF1Bu },
{ 22, 0x114, 0x3F7FFF1Au, 0x3F7FFF1Bu },
// Jungle Turret
{ 23, 0x108, 0x3F7FFE67u, 0x3F7FFE68u },
{ 23, 0x10C, 0x3F7FFE67u, 0x3F7FFE68u },
{ 23, 0x110, 0x3F7FFE67u, 0x3F7FFE68u },
{ 23, 0x114, 0x3F7FFE67u, 0x3F7FFE68u },
// Automated Turret
{ 24, 0x0AC, 0x0000012Cu, 0x0000012Bu },
{ 24, 0x0B0, 0x0000012Cu, 0x0000012Bu },
{ 24, 0x108, 0x3F7FFF1Au, 0x3F7FFF1Bu },
{ 24, 0x10C, 0x3F7FFF1Au, 0x3F7FFF1Bu },
{ 24, 0x110, 0x3F7FFF1Au, 0x3F7FFF1Bu },
{ 24, 0x114, 0x3F7FFF1Au, 0x3F7FFF1Bu },
// Tank Main Gun
{ 25, 0x0AC, 0x0000012Cu, 0x0000012Bu },
{ 25, 0x0B0, 0x0000189Cu, 0x0000189Bu },
{ 25, 0x108, 0x3F7FFF1Au, 0x3F7FFF1Bu },
{ 25, 0x10C, 0x3F7FFF1Au, 0x3F7FFF1Bu },
{ 25, 0x110, 0x3F7FFF1Au, 0x3F7FFF1Bu },
{ 25, 0x114, 0x3F7FFF1Au, 0x3F7FFF1Bu },
// Tank Machinegun
{ 26, 0x0AC, 0x0000012Cu, 0x0000012Bu },
{ 26, 0x0B0, 0x0000012Cu, 0x0000012Bu },
{ 26, 0x108, 0x3F7FFF1Au, 0x3F7FFF1Bu },
{ 26, 0x10C, 0x3F7FFF1Au, 0x3F7FFF1Bu },
{ 26, 0x110, 0x3F7FFF1Au, 0x3F7FFF1Bu },
{ 26, 0x114, 0x3F7FFF1Au, 0x3F7FFF1Bu },
};
static void tek_weaponRounding(uint8_t *rdram)
{
    static int seen = 0;
    if (seen > 1)
        return;
    if (tekRd(rdram, 0x1A68FD0u) != 27u)
        return;
    if (++seen < 2) // one more frame, so the loader has surely finished the last weapon
        return;
    int fixed = 0;
    for (const TekWeaponWord &w : kTekWeaponWords)
    {
        const uint32_t at = 0x1A63A20u + 0x1D0u * w.weapon + w.offset;
        if (tekRd(rdram, at) == w.ours)
        {
            tekWr(rdram, at, w.ps2);
            ++fixed;
        }
    }
    std::cerr << "[weapons] " << fixed << " of " << (sizeof(kTekWeaponWords) / sizeof(kTekWeaponWords[0]))
              << " rounding differences set to the PS2 values" << std::endl;
}

// v1.0.12 item 6 (Kev, GitHub #5: shots from the hip always went right): the game's rand, 0x234608. It is newlib's: a
// 64-bit state at [[0x433348] + 0xA8], state = state x 6364136223846793005 + 1, result = bits 32 to 62 (0 to 2^31 - 1).
// The runtime's own rand gave 0 to 32767, and 0x1833B0 (the game's 0 to 1 number) divides by 2^31: it was always about
// 0. In the shot spread (0x18A050) the angle around the aim was then always 0 (= right) and the distance from it always
// the widest. The same 0-to-1 function is used all over the game.
void tek_rand(uint8_t *rdram, R5900Context *ctx, PS2Runtime *)
{
    uint32_t reent = 0;
    std::memcpy(&reent, rdram + 0x433348u, 4);
    uint32_t value = 0;
    if (uint8_t *p = reent ? getMemPtr(rdram, reent + 0xA8u) : nullptr)
    {
        uint64_t state = 0;
        std::memcpy(&state, p, 8);
        state = state * 6364136223846793005ull + 1ull;
        std::memcpy(p, &state, 8);
        value = static_cast<uint32_t>(state >> 32) & 0x7FFFFFFFu;
    }
    setReturnS32(ctx, static_cast<int32_t>(value));
    ctx->pc = getRegU32(ctx, 31);
    static const bool log = std::getenv("TEK_RAND_LOG") != nullptr;
    if (log)
    {
        static int n = 0;
        if (n < 4)
            std::fprintf(stderr, "[rand] %d: 0x%08x (%.4f)\n", n, value, value / 2147483648.0);
        ++n;
    }
}

void tek_frameClock(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    uint32_t animBefore = 0;
    std::memcpy(&animBefore, rdram + 0x5EC178u, 4);
    g_tekFrameClock(rdram, ctx, runtime);
    if (g_tekAnimClockExact)
        tek_animClockFix(rdram, animBefore);
    tek_weaponRounding(rdram);
    tek_levelStart(rdram, ctx);
    tek_autoplay::tick(rdram, g_tekCameraObject); // test only (TEK_AUTOPLAY=1)
    if (g_tekBlastHit)
        tek_blastFollow(rdram);
    static const bool clockLog = std::getenv("TEK_GAMECLOCK_LOG") != nullptr;
    if (!clockLog)
        return;
    static uint64_t frames = 0, atFloor = 0, atCeiling = 0;
    static uint32_t ms0 = 0;
    static auto t0 = std::chrono::steady_clock::now();
    static bool started = false;
    float dt = 0.0f, raw = 0.0f, avg = 0.0f;
    uint32_t ms = 0;
    if (const uint8_t *p = getMemPtr(rdram, 0x42D1F0u)) std::memcpy(&dt, p, 4);
    if (const uint8_t *p = getMemPtr(rdram, 0x42D1F8u)) std::memcpy(&raw, p, 4);
    if (const uint8_t *p = getMemPtr(rdram, 0x42D200u)) std::memcpy(&avg, p, 4);
    if (const uint8_t *p = getMemPtr(rdram, 0x5EC178u)) std::memcpy(&ms, p, 4);
    const auto now = std::chrono::steady_clock::now();
    if (!started)
    {
        started = true;
        t0 = now;
        ms0 = ms;
        return;
    }
    ++frames;
    if (raw <= 1.0f / 120.0f + 1e-6f) ++atFloor;
    if (raw >= 1.0f / 15.0f - 1e-6f) ++atCeiling;
    const double real = std::chrono::duration<double, std::milli>(now - t0).count();
    if (real >= 5000.0)
    {
        std::fprintf(stderr, "[gameclock] %llu frames in %.0f ms real = %.1f fps; game clock +%u ms (%.3fx real); "
                             "game avg %.1f fps; last dt %.4f s; at 1/120 floor %llu, at 1/15 ceiling %llu\n",
                     static_cast<unsigned long long>(frames), real, frames * 1000.0 / real, ms - ms0,
                     (ms - ms0) / real, avg, dt, static_cast<unsigned long long>(atFloor),
                     static_cast<unsigned long long>(atCeiling));
        frames = atFloor = atCeiling = 0;
        t0 = now;
        ms0 = ms;
    }
}

// The game's play-movie function 0x320390 (a0 = the file name, e.g. "intro.bik"; KB 03 "Plan: better videos").
// TEK_MOVIE_LOG=1: logs each call's name, how long it took and what it gave back. Measured Dec 5: "intro.bik" at boot
// (v0=1) and "attract.bik" on the idle title (v0=0) both come back at once (0.0 s): the movie plays after this call,
// so skipping one needs the loop that plays it (0x31fcf0), not this function.
namespace
{
    PS2Runtime::RecompiledFunction g_tekPlayMovie = nullptr;
    int g_tekMovieCalls = 0; // the game thread only
    uint32_t g_tekMovieResult = 0u; // a skipped movie gives back 0 (as "attract.bik" does when the title doesn't start it)
}

std::string tek_readGuestString(uint8_t *rdram, uint32_t addr, size_t max = 128)
{
    std::string s;
    for (size_t i = 0; i < max; ++i)
    {
        const uint8_t *p = getMemPtr(rdram, addr + static_cast<uint32_t>(i));
        if (!p || !*p)
            break;
        s.push_back(static_cast<char>(*p));
    }
    return s;
}

void tek_playMovie(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    static const bool log = std::getenv("TEK_MOVIE_LOG") != nullptr;
    const std::string name = tek_readGuestString(rdram, getRegU32(ctx, 4));
    const int call = ++g_tekMovieCalls;
    // the TeK splash (ps2_splash.h): the game's first movie waits until it is over, so it's never covered
    if (call == 1)
    {
        ps2_splash::waitUntilDone();
        // v1.0.6: and until the first-start screens are closed (the graphics card choice shows even when the version
        // was chosen before, and the game doesn't wait for it elsewhere): the intro is never played behind them
        if (tek_live::choiceOpen().load(std::memory_order_relaxed))
        {
            std::fprintf(stderr, "[movies] %s waits for the first-start screen\n", name.c_str());
            while (tek_live::choiceOpen().load(std::memory_order_relaxed))
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    // TeKComps: [movies] log, the credits achievement, and skip_intro (the first INTRO.BIK / PINTRO.BIK returns at
    // once with the value a played movie returns, TEK_SKIP_RESULT to try others)
    if (tek_intro::onMovie(name.c_str()))
    {
        const char *r = std::getenv("TEK_SKIP_RESULT");
        setReturnU32(ctx, r && *r ? static_cast<uint32_t>(std::strtoul(r, nullptr, 0)) : g_tekMovieResult);
        return;
    }
    const auto t0 = std::chrono::steady_clock::now();
    if (log)
        std::fprintf(stderr, "[movie] #%d play \"%s\" a1=0x%x a2=0x%x a3=0x%x\n", call, name.c_str(), getRegU32(ctx, 5),
                     getRegU32(ctx, 6), getRegU32(ctx, 7));
    g_tekPlayMovie(rdram, ctx, runtime);
    tek_movies::onMovieStart(name.c_str()); // HD movies: a replacement in movies\ is shown over this one
    if (log)
        std::fprintf(stderr, "[movie] #%d \"%s\" done after %.1f s, v0=0x%x\n", call, name.c_str(),
                     std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), getRegU32(ctx, 2));
}

// TeKComps (Dec 7): the movie's own functions, to know when a movie has really ended (the credits card, tek_brand.h).
// 0x31FCF0 and 0x320010 are called by the play-movie function 0x320390 after BinkOpen (0x31F600). TEK_MOVIE_LOG=1
// logs each call with the time.
namespace
{
    PS2Runtime::RecompiledFunction g_tekMovieA = nullptr, g_tekMovieB = nullptr;
    double tekNowSeconds()
    {
        using namespace std::chrono;
        static const steady_clock::time_point t0 = steady_clock::now();
        return duration<double>(steady_clock::now() - t0).count();
    }
}
// test (Dec 7): TEK_LOADSCREEN_LOG=1 logs the loading screen's functions (loading_bg.tga 0x12FB20 / 0x1CCA20, the
// loading bar 0x1CEA10) with the time, to see why engine 2's loading screens stay near-black
namespace
{
    // Dec 7 night: + the loading thread's frame function 0x1CEC90 (thread 0x1CE9B0, priority 1, woken by the VBlank
    // handler 0x1CE9D0) and the color call 0x190100 made from it
    PS2Runtime::RecompiledFunction g_tekLd[5] = {nullptr, nullptr, nullptr, nullptr, nullptr};
    const uint32_t kTekLdAddr[5] = {0x0012FB20u, 0x001CCA20u, 0x001CEA10u, 0x001CEC90u, 0x00190100u};
    template <int I>
    void tek_ldWrap(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        static int n = 0;
        const uint32_t ra = getRegU32(ctx, 31);
        if (I == 4 && (ra < 0x1CEC90u || ra > 0x1CF700u))
        {
            g_tekLd[I](rdram, ctx, runtime);
            return;
        }
        ++n;
        if (n <= 400 || n % 60 == 0)
        {
            auto rd = [rdram](uint32_t a) { uint32_t x; std::memcpy(&x, rdram + a, 4); return x; };
            if (I == 3)
            {
                float duration = 0.0f;
                const uint32_t d = rd(0x1A5D910u);
                std::memcpy(&duration, &d, 4);
                std::fprintf(stderr, "[loadscreen] 0x1cec90 call %d at %.3f s a0=%u pc=0x%x counter=%u start=%u duration=%.1f flags=%u/%u\n",
                             n, tekNowSeconds(), getRegU32(ctx, 4), ctx->pc, rd(0x1A5B8F8u), rd(0x1A5D908u), duration,
                             rdram[0x1A5D970u], rdram[0x1A5B8E8u]);
            }
            else
                std::fprintf(stderr, "[loadscreen] 0x%x call %d at %.3f s a0=0x%x a1=0x%x a2=0x%x a3=0x%x ra=0x%x\n", kTekLdAddr[I], n,
                             tekNowSeconds(), getRegU32(ctx, 4), getRegU32(ctx, 5), getRegU32(ctx, 6), getRegU32(ctx, 7), ra);
        }
        g_tekLd[I](rdram, ctx, runtime);
    }
}
// Dec 7 night (TeK fix 2, dark loading screens). The cause was the missing VBlank handler 0x1CE9D0 (now in
// punisher_missing_functions.cpp): without it the loading thread drew one frame per load. With it the screen shows the
// art, a tip and the LOADING bar. The bar's fill is timed, not real progress: the loading thread's frame function
// 0x1CEC90 draws it with width (int)(w * elapsed/25 s) (the float at 0x1A5D910, PS2-length loads) through 0x19B500,
// called from 0x1CEF78 (returns to 0x1CEF80). The PC loads take 2-8 s, so it stayed near 10%. This fills it in
// TEK_LOADSCREEN_FILL_MS (default 2000 ms, about a Crackhouse load; 0 = the game's own 25 s), timed from the first
// frame of each loading screen. Only that one draw's width changes: the art, the tips and their timing are the game's.
namespace
{
    PS2Runtime::RecompiledFunction g_tekLsDraw = nullptr;
    double g_tekLsFillSeconds = 2.0;
    void tek_loadArtDraw(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        if (getRegU32(ctx, 31) == 0x001CEF80u)
        {
            static uint32_t lastStart = 0xFFFFFFFFu;
            static double t0 = 0.0;
            uint32_t start;
            std::memcpy(&start, rdram + 0x1A5D908u, 4);
            const double now = tekNowSeconds();
            if (start != lastStart)
            {
                lastStart = start;
                t0 = now;
            }
            const uint32_t sp = getRegU32(ctx, 29);
            int32_t w = 0;
            if (sp + 0x160u <= PS2_RAM_SIZE)
                std::memcpy(&w, rdram + sp + 0x15Cu, 4);
            const int32_t cur = static_cast<int32_t>(getRegU32(ctx, 7));
            if (w > 0 && w <= 4096 && cur >= 0 && cur < w)
            {
                const double f = std::min(1.0, (now - t0) / g_tekLsFillSeconds);
                const int32_t want = std::max(cur, static_cast<int32_t>(w * f));
                SET_GPR_U32(ctx, 7, static_cast<uint32_t>(want));
                SET_GPR_U32(ctx, 11, static_cast<uint32_t>(want));
            }
        }
        g_tekLsDraw(rdram, ctx, runtime);
    }
}
// test (Dec 7 night): a general probe. TEK_PROBE="33d990,340dc0" wraps up to 16 game functions and logs each call
// (a0-a3, ra, v0 after, the time); TEK_PROBE_WATCH="1f81bb8:1,1f817c0:4" adds memory values (1, 2 or 4 bytes) to
// each line; "1b50ad8>590>4" follows pointers ([[0x1B50AD8]+0x590]+4). TEK_PROBE_MAX = lines per function (default 300, then every 120th call).
namespace
{
    constexpr int kTekProbeSlots = 16;
    PS2Runtime::RecompiledFunction g_tekProbeFn[kTekProbeSlots] = {};
    uint32_t g_tekProbeAddr[kTekProbeSlots] = {};
    // a watched value: addr, then for each '>' offset: read the 4-byte pointer there and add the offset ("1b50ad8>590>0")
    struct TekProbeWatch
    {
        uint32_t addr = 0;
        int size = 4;
        std::vector<uint32_t> offsets;
        std::string label;
    };
    std::vector<TekProbeWatch> g_tekProbeWatch;
    int g_tekProbeMax = 300;
    uint32_t g_tekProbeRaLo[kTekProbeSlots] = {}, g_tekProbeRaHi[kTekProbeSlots] = {};
    template <int I>
    void tek_probeWrap(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        static int n = 0;
        const uint32_t ra = getRegU32(ctx, 31);
        // "addr@lo-hi": only calls made from code between lo and hi count (and are logged)
        if (g_tekProbeRaHi[I] && (ra < g_tekProbeRaLo[I] || ra > g_tekProbeRaHi[I]))
        {
            g_tekProbeFn[I](rdram, ctx, runtime);
            return;
        }
        ++n;
        const bool show = n <= g_tekProbeMax || n % 120 == 0;
        uint32_t a[4] = {getRegU32(ctx, 4), getRegU32(ctx, 5), getRegU32(ctx, 6), getRegU32(ctx, 7)};
        const double t = tekNowSeconds();
        g_tekProbeFn[I](rdram, ctx, runtime);
        if (!show)
            return;
        std::string w;
        for (const auto &p : g_tekProbeWatch)
        {
            uint32_t at = p.addr & 0x1FFFFFFu, v = 0;
            bool ok = true;
            for (uint32_t off : p.offsets)
            {
                uint32_t ptr = 0;
                std::memcpy(&ptr, rdram + at, 4);
                at = (ptr + off) & 0x1FFFFFFu;
                if (at + 4u > 0x2000000u || ptr == 0u)
                    ok = false;
                if (!ok)
                    break;
            }
            if (ok)
                std::memcpy(&v, rdram + at, p.size);
            char b[96];
            std::snprintf(b, sizeof b, ok ? " [%s]=%x" : " [%s]=null", p.label.c_str(), v);
            w += b;
        }
        // a0 / a1 that point at text (a file name ...): print it too
        for (int k = 0; k < 2; ++k)
        {
            const uint32_t p = a[k] & 0x1FFFFFFu;
            if (a[k] < 0x100000u || p + 64u >= 0x2000000u)
                continue;
            std::string s;
            for (uint32_t i = 0; i < 64u; ++i)
            {
                const char c = static_cast<char>(rdram[p + i]);
                if (c == 0)
                    break;
                if (c < 32 || c > 126)
                {
                    s.clear();
                    break;
                }
                s += c;
            }
            if (s.size() >= 3)
                w += std::string(" a") + char('0' + k) + "=\"" + s + "\"";
        }
        std::fprintf(stderr, "[probe] 0x%x call %d at %.3f s a0=0x%x a1=0x%x a2=0x%x a3=0x%x ra=0x%x v0=0x%x%s\n",
                     g_tekProbeAddr[I], n, t, a[0], a[1], a[2], a[3], ra, getRegU32(ctx, 2), w.c_str());
    }
    template <int... Is>
    void tek_probeInstall(PS2Runtime &runtime, std::integer_sequence<int, Is...>)
    {
        const char *list = std::getenv("TEK_PROBE");
        if (!list)
            return;
        if (const char *m = std::getenv("TEK_PROBE_MAX"))
            g_tekProbeMax = std::max(1, std::atoi(m));
        if (const char *wl = std::getenv("TEK_PROBE_WATCH"))
        {
            std::string s(wl);
            size_t p = 0;
            while (p < s.size())
            {
                size_t e = s.find(',', p);
                if (e == std::string::npos)
                    e = s.size();
                const std::string item = s.substr(p, e - p);
                const size_t c = item.find(':');
                TekProbeWatch pw;
                pw.label = item.substr(0, c);
                {
                    const std::string chain = pw.label;
                    size_t q = 0;
                    bool first = true;
                    while (q <= chain.size())
                    {
                        size_t r = chain.find('>', q);
                        if (r == std::string::npos)
                            r = chain.size();
                        const uint32_t v = static_cast<uint32_t>(std::strtoul(chain.substr(q, r - q).c_str(), nullptr, 16));
                        if (first)
                            pw.addr = v;
                        else
                            pw.offsets.push_back(v);
                        first = false;
                        q = r + 1;
                    }
                }
                pw.size = c == std::string::npos ? 4 : std::atoi(item.substr(c + 1).c_str());
                if (pw.size != 1 && pw.size != 2)
                    pw.size = 4;
                g_tekProbeWatch.push_back(pw);
                p = e + 1;
            }
        }
        PS2Runtime::RecompiledFunction wraps[] = {tek_probeWrap<Is>...};
        std::string s(list);
        size_t p = 0;
        int slot = 0;
        while (p < s.size() && slot < kTekProbeSlots)
        {
            size_t e = s.find(',', p);
            if (e == std::string::npos)
                e = s.size();
            const std::string item = s.substr(p, e - p);
            const uint32_t addr = static_cast<uint32_t>(std::strtoul(item.c_str(), nullptr, 16));
            uint32_t raLo = 0, raHi = 0;
            const size_t at = item.find('@');
            if (at != std::string::npos)
            {
                char *end = nullptr;
                raLo = static_cast<uint32_t>(std::strtoul(item.c_str() + at + 1, &end, 16));
                if (end && *end == '-')
                    raHi = static_cast<uint32_t>(std::strtoul(end + 1, nullptr, 16));
            }
            p = e + 1;
            if (!addr)
                continue;
            if (auto f = runtime.lookupFunction(addr))
            {
                g_tekProbeFn[slot] = f;
                g_tekProbeAddr[slot] = addr;
                g_tekProbeRaLo[slot] = raLo;
                g_tekProbeRaHi[slot] = raHi;
                runtime.replaceFunction(addr, wraps[slot]);
                std::fprintf(stderr, "[probe] watching 0x%x (callers 0x%x-0x%x)\n", addr, raLo, raHi);
                ++slot;
            }
            else
                std::fprintf(stderr, "[probe] 0x%x is not a function start\n", addr);
        }
    }
}
void tek_movieA(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    static const bool log = std::getenv("TEK_MOVIE_LOG") != nullptr;
    const double t0 = tekNowSeconds();
    tek_brand::noteMovieFrame(); // the credits card: a movie is playing (tek_brand.h)
    tek_movies::noteFrame();      // HD movies: the game's movie clock (tek_movies.h)
    g_tekMovieA(rdram, ctx, runtime);
    if (log)
        std::fprintf(stderr, "[movie] 0x31FCF0 at %.2f s took %.2f s, v0=0x%x\n", t0, tekNowSeconds() - t0, getRegU32(ctx, 2));
}
void tek_movieB(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    static const bool log = std::getenv("TEK_MOVIE_LOG") != nullptr;
    const double t0 = tekNowSeconds();
    g_tekMovieB(rdram, ctx, runtime);
    if (log)
        std::fprintf(stderr, "[movie] 0x320010 at %.2f s took %.2f s, v0=0x%x\n", t0, tekNowSeconds() - t0, getRegU32(ctx, 2));
}

void tek_cameraUpdate(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    const uint32_t target = getRegU32(ctx, 5);
    static const bool log = std::getenv("TEK_MOUSE_LOOK_LOG") != nullptr;
    if (log && target != g_tekCameraTarget)
        std::cerr << "[mouselook] the camera now follows character 0x" << std::hex << target << std::dec << std::endl;
    g_tekCameraTarget = target;
    g_tekCameraObject = getRegU32(ctx, 4);
    g_tekCameraUpdate(rdram, ctx, runtime);
    // the Vulkan output (FSR motion vectors, frame generation): the camera's rotation, 3 rows of 3 floats at +0x24
    // (found with TEK_CAM_PROBE: it turns with the view; the same numbers are copied to 0x4B2C00), and +0x48 as the
    // position (unproven: the 3 floats after the rotation)
    if (tek_vkout::active())
    {
        float m[12];
        if (const uint8_t *p = getMemPtr(rdram, g_tekCameraObject + 0x24u))
        {
            std::memcpy(m, p, sizeof(m));
            bool ok = true;
            for (int i = 0; i < 9; ++i)
                ok = ok && std::isfinite(m[i]) && std::fabs(m[i]) <= 1.01f;
            for (int i = 9; i < 12; ++i)
                if (!std::isfinite(m[i]))
                    m[i] = 0.0f;
            static int logged = 0;
            if (logged < 3)
            {
                ++logged;
                std::fprintf(stderr, "[vkout] camera from the game: %s, rows %.3f %.3f %.3f | %.3f %.3f %.3f | %.3f %.3f %.3f, after %.3f %.3f %.3f, tan %.3f / %.3f\n",
                             ok ? "used" : "not a rotation", m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11], g_tekTanX, g_tekTanY);
            }
            if (ok)
                tek_vkout::setCamera(m, m + 9, g_tekTanX, g_tekTanY);
        }
    }
    // TEK_CAM_PROBE=1 (investigation): where the camera object keeps a rotation (3 unit rows, 16 bytes apart, at right
    // angles): logged every 2 s with its rows, so the one that turns with the view can be picked for motion vectors
    if (static const bool probe = std::getenv("TEK_CAM_PROBE") != nullptr; probe)
    {
        static auto last = std::chrono::steady_clock::now() - std::chrono::seconds(10);
        if (std::chrono::steady_clock::now() - last >= std::chrono::seconds(2))
        {
            last = std::chrono::steady_clock::now();
            int shown = 0;
            auto scan = [&](uint32_t base, uint32_t bytes, uint32_t stride, const char *what)
            {
                for (uint32_t off = 0u; off + stride * 2u + 12u <= bytes && shown < 40; off += 4u)
                {
                    const uint8_t *p = getMemPtr(rdram, base + off);
                    if (!p)
                        break;
                    float m[12];
                    std::memcpy(m, p, sizeof(m));
                    const int s = static_cast<int>(stride / 4u);
                    auto dot = [&](int a, int b) { return m[a * s] * m[b * s] + m[a * s + 1] * m[b * s + 1] + m[a * s + 2] * m[b * s + 2]; };
                    bool ok = true;
                    for (int r = 0; r < 3 && ok; ++r)
                        ok = std::isfinite(m[r * s]) && std::isfinite(m[r * s + 1]) && std::isfinite(m[r * s + 2]) &&
                             std::fabs(dot(r, r) - 1.0f) < 0.02f;
                    ok = ok && std::fabs(dot(0, 1)) < 0.02f && std::fabs(dot(0, 2)) < 0.02f && std::fabs(dot(1, 2)) < 0.02f;
                    // not the plain identity (unturned matrices of objects)
                    ok = ok && !(std::fabs(m[0] - 1.0f) < 1e-4f && std::fabs(m[s + 1] - 1.0f) < 1e-4f);
                    if (ok)
                    {
                        ++shown;
                        std::fprintf(stderr, "[camprobe] %s 0x%x (+0x%x) stride %u: %.3f %.3f %.3f | %.3f %.3f %.3f | %.3f %.3f %.3f\n", what,
                                     base + off, off, stride, m[0], m[1], m[2], m[s], m[s + 1], m[s + 2], m[2 * s], m[2 * s + 1], m[2 * s + 2]);
                    }
                }
            };
            scan(g_tekCameraObject, 0x800u, 16u, "cam");
            scan(g_tekCameraObject, 0x800u, 12u, "cam");
            scan(0x004B1800u, 0x1800u, 16u, "view");
            scan(0x004B1800u, 0x1800u, 12u, "view");
        }
    }
    // hold to aim (ps2_mouse_look::noteAimState): flag 0x400 = aiming over the shoulder, 0x800 = swinging back out
    if (const uint8_t *p = getMemPtr(rdram, g_tekCameraObject + 0x2ECu))
    {
        uint32_t flags = 0u;
        std::memcpy(&flags, p, 4);
        ps2_mouse_look::noteAimState((flags & 0x800u) ? 2 : (flags & 0x400u) ? 1 : 0);
    }
    if (log)
    {
        static uint32_t lastFlags = 0xFFFFFFFFu;
        uint32_t flags = 0u;
        float dist = 0.0f;
        if (const uint8_t *p = getMemPtr(rdram, g_tekCameraObject + 0x2ECu))
            std::memcpy(&flags, p, 4);
        if (const uint8_t *p = getMemPtr(rdram, g_tekCameraObject + 0x2F4u))
            std::memcpy(&dist, p, 4);
        if (flags != lastFlags)
        {
            std::cerr << "[mouselook] camera 0x" << std::hex << g_tekCameraObject << " flags 0x" << flags << std::dec
                      << " distance " << dist << std::endl;
            lastFlags = flags;
        }
    }
}

void tek_aimUpdate(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    const uint32_t camera = getRegU32(ctx, 4); // the character (named camera below: the view follows its aim)
    static const bool log = std::getenv("TEK_MOUSE_LOOK_LOG") != nullptr;
    float yaw = 0.0f, pitch = 0.0f;
    uint8_t *pYaw = nullptr, *pPitch = nullptr;
    float oldYaw = 0.0f, oldPitch = 0.0f, newYaw = 0.0f, newPitch = 0.0f;
    bool added = false;
    if (camera != 0u && camera == g_tekCameraTarget && ps2_mouse_look::take(yaw, pitch))
    {
        if (tek_cameraAiming(rdram))
        {
            const float scale = ps2_mouse_look::aimScale();
            yaw *= scale;
            pitch *= scale;
        }
        pYaw = getMemPtr(rdram, camera + 0x2ACu);
        pPitch = getMemPtr(rdram, camera + 0x2B0u);
        if (pYaw && pPitch)
        {
            std::memcpy(&oldYaw, pYaw, 4);
            std::memcpy(&oldPitch, pPitch, 4);
            if (std::isfinite(oldYaw) && std::isfinite(oldPitch))
            {
                newYaw = oldYaw + yaw;
                newPitch = oldPitch + pitch;
                std::memcpy(pYaw, &newYaw, 4);
                std::memcpy(pPitch, &newPitch, 4);
                added = true;
            }
        }
    }
    if (log)
    {
        static std::vector<uint32_t> seen;
        if (std::find(seen.begin(), seen.end(), camera) == seen.end() && seen.size() < 16u)
        {
            seen.push_back(camera);
            std::cerr << "[mouselook] aim update for character 0x" << std::hex << camera << " (ra 0x" << getRegU32(ctx, 31)
                      << ")" << std::dec << std::endl;
        }
    }
    g_tekAimUpdate(rdram, ctx, runtime);
    if (added)
    {
        // put the per-frame extra back unless the game changed it meanwhile
        float now;
        std::memcpy(&now, pYaw, 4);
        if (now == newYaw)
            std::memcpy(pYaw, &oldYaw, 4);
        std::memcpy(&now, pPitch, 4);
        if (now == newPitch)
            std::memcpy(pPitch, &oldPitch, 4);
    }
    if (log && camera == g_tekCameraTarget)
    {
        static auto lastLog = std::chrono::steady_clock::now();
        static uint32_t calls = 0u;
        ++calls;
        if (std::chrono::steady_clock::now() - lastLog > std::chrono::seconds(1))
        {
            lastLog = std::chrono::steady_clock::now();
            float y = 0.0f, p = 0.0f;
            if (const uint8_t *q = getMemPtr(rdram, camera + 0x2C8u)) std::memcpy(&y, q, 4);
            if (const uint8_t *q = getMemPtr(rdram, camera + 0x2C4u)) std::memcpy(&p, q, 4);
            std::cerr << "[mouselook] character 0x" << std::hex << camera << std::dec << " yaw " << y << " pitch " << p
                      << " (" << calls << " aim updates in the last second)" << std::endl;
            calls = 0u;
        }
    }
}

// sceGsResetGraph(mode, interlace, omode, ffmode) at 0x1A01F8 (the runtime's own handler): interlaced FRAME mode instead
// of FIELD mode - the whole picture every frame, no field flicker in the menus. TEK_INTERLACED=1: as the PS2.
void tek_resetGraph(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    ctx->pc = getRegU32(ctx, 31); // return to the caller (see tekReturnFirst)
    if (getRegU32(ctx, 4) == 0u)
    {
        SET_GPR_U32(ctx, 7, 1u); // FRAME mode: the whole picture every frame (interlace stays on: progressive NTSC
                                 // is a 224-line picture to the runtime, too big)
    }
    ps2_stubs::sceGsResetGraph(rdram, ctx, runtime);
}

namespace
{
    // Ported from Def Jam Vendetta Recompiled (overrides/vendetta_overrides.cpp), GPL-3:
    // VENDETTA_HOSTPROF=1: every 5 s, the game's frames/s (its frame counter 0x258134), what the game thread
    // was busy with (sampled 1000x/s; runtime/ps2_host_profile.h) and the work counters; [hostprof-gs] and
    // [hostprof-chain] lines for the GS thread and the chain worker. Phases and counters that are 0 are left out.
    // VENDETTA_HOSTPROF=2 also samples the three threads' host code addresses and lists the busiest functions and
    // source lines per thread (named from the exe's PDB; build-fast.bat links with /DEBUG; the runtime and the compiled
    // VU1 code carry line information).
    void startHostProfile(PS2Runtime &runtime)
    {
        const char *mode = std::getenv("VENDETTA_HOSTPROF");
        if (!mode)
            return;
        const bool samplePcs = mode[0] == '2';
        PS2Runtime *rt = &runtime;
        std::thread([rt, samplePcs]()
                    {
                        using namespace ps2_host_profile;
                        uint32_t counts[Count] = {}, gsCounts[Count] = {}, chainCounts[Count] = {};
                        uint32_t samples = 0, lastFrames = 0;
                        // the longest stretch without a new game frame (a pause on screen), in ms
                        uint32_t seenFrames = 0, msSinceFrame = 0, longestGap = 0;
                        // the most game frames / vblanks in any 250 ms (15 at a steady 60): more = running fast-forward
                        constexpr uint32_t kWindow = 250;
                        uint32_t frameRing[kWindow] = {}, vblankRing[kWindow] = {};
                        uint32_t fastestFrames = 0, fastestVblanks = 0;
                        // the stall report: no vblank for 40 ms = the runtime behind real time (a hitch on screen)
                        constexpr size_t kMaxStacks = 64, kStackDepth = 24;
                        uint64_t stacks[kMaxStacks][kStackDepth];
                        size_t stackLens[kMaxStacks] = {};
                        size_t stackSamples = 0;
                        uint64_t frameStallStacks[kMaxStacks][kStackDepth];
                        size_t frameStallLens[kMaxStacks] = {};
                        size_t frameStallSamples = 0;
                        uint32_t stallPhases[TrackCount][Count] = {};
                        uint64_t stallTick = 0;
                        uint32_t stallMs = 0;
                        auto next = std::chrono::steady_clock::now();
                        auto report = next + std::chrono::seconds(5);
                        auto share = [&samples](uint32_t count) { return std::to_string(samples ? (count * 100u + samples / 2u) / samples : 0u) + "%"; };
                        for (;;)
                        {
                            next += std::chrono::milliseconds(1);
                            std::this_thread::sleep_until(next);
                            const uint8_t phase = g_phases[GameTrack].load(std::memory_order_relaxed);
                            if (phase < Count)
                                ++counts[phase];
                            const uint8_t gsPhase = g_phases[GsTrack].load(std::memory_order_relaxed);
                            if (gsPhase < Count)
                                ++gsCounts[gsPhase];
                            const uint8_t chainPhase = g_phases[ChainTrack].load(std::memory_order_relaxed);
                            if (chainPhase < Count)
                                ++chainCounts[chainPhase];
                            ++samples;
                            uint32_t nowFrames;
                            nowFrames = static_cast<uint32_t>(rt->memory().gs().vsyncTick.load(std::memory_order_acquire)); // TeKComps: vblanks (no game frame counter yet)
                            if (nowFrames != seenFrames)
                            {
                                // "[frame-stall]": no new game frame for 300 ms or more although the vblanks may go on
                                // (the game itself held up, e.g. in a runtime call) — the game thread's call stacks
                                if (msSinceFrame >= 300u && frameStallSamples > 0u)
                                {
                                    std::map<std::string, uint32_t> seen;
                                    for (size_t i = 0; i < frameStallSamples; ++i)
                                        ++seen[describeStack(frameStallStacks[i], frameStallLens[i])];
                                    std::vector<std::pair<uint32_t, std::string>> ranked;
                                    for (auto &[stack, count] : seen)
                                        ranked.emplace_back(count, stack);
                                    std::sort(ranked.rbegin(), ranked.rend());
                                    std::string text = "[frame-stall] " + std::to_string(msSinceFrame) + " ms without a game frame";
                                    for (size_t i = 0; i < ranked.size() && i < 4u; ++i)
                                        text += "\n[frame-stall]   " + std::to_string(ranked[i].first) + "/" + std::to_string(frameStallSamples) +
                                                " game thread: " + ranked[i].second;
                                    std::fprintf(stderr, "%s\n", text.c_str());
                                }
                                frameStallSamples = 0;
                                seenFrames = nowFrames;
                                longestGap = std::max(longestGap, msSinceFrame);
                                msSinceFrame = 0;
                            }
                            else
                            {
                                ++msSinceFrame;
                                if (msSinceFrame >= 100u && msSinceFrame % 10u == 0u && frameStallSamples < kMaxStacks)
                                {
                                    frameStallLens[frameStallSamples] = stackScan(GameTrack, frameStallStacks[frameStallSamples], kStackDepth);
                                    ++frameStallSamples;
                                }
                            }
                            {
                                const uint32_t nowVblanks = static_cast<uint32_t>(rt->memory().gs().vsyncTick.load(std::memory_order_acquire));
                                const uint32_t slot = samples % kWindow;
                                if (samples > kWindow)
                                {
                                    fastestFrames = std::max(fastestFrames, nowFrames - frameRing[slot]);
                                    fastestVblanks = std::max(fastestVblanks, nowVblanks - vblankRing[slot]);
                                }
                                frameRing[slot] = nowFrames;
                                vblankRing[slot] = nowVblanks;
                            }
                            {
                                // while no vblank has come for 40 ms, count what the three threads do and take a rough
                                // call stack of the game thread every 5 ms; when the vblanks resume after 60 ms or more,
                                // print it: "[stall] N ms without a vblank" (the runtime fell behind real time)
                                const uint64_t vblankNow = rt->memory().gs().vsyncTick.load(std::memory_order_acquire);
                                if (vblankNow != stallTick)
                                {
                                    if (stallMs >= 60u)
                                    {
                                        std::string text = "[stall] " + std::to_string(stallMs) + " ms without a vblank (after tick " +
                                                           std::to_string(stallTick) + ")";
                                        static const char *const trackNames[TrackCount] = {"game thread", "GS thread", "chain worker"};
                                        for (uint32_t t = 0; t < TrackCount; ++t)
                                        {
                                            uint32_t total = 0;
                                            for (uint8_t i = 0; i < Count; ++i)
                                                total += stallPhases[t][i];
                                            text += std::string(t == 0 ? ": " : "; ") + trackNames[t];
                                            for (uint8_t i = 0; i < Count; ++i)
                                                if (stallPhases[t][i] != 0u)
                                                    text += std::string(" ") + name(i) + "=" + std::to_string((stallPhases[t][i] * 100u + total / 2u) / total) + "%";
                                        }
                                        std::map<std::string, uint32_t> seen;
                                        for (size_t i = 0; i < stackSamples; ++i)
                                            ++seen[describeStack(stacks[i], stackLens[i])];
                                        std::vector<std::pair<uint32_t, std::string>> ranked;
                                        for (auto &[stack, count] : seen)
                                            ranked.emplace_back(count, stack);
                                        std::sort(ranked.rbegin(), ranked.rend());
                                        for (size_t i = 0; i < ranked.size() && i < 3u; ++i)
                                            text += "\n[stall]   " + std::to_string(ranked[i].first) + "/" + std::to_string(stackSamples) +
                                                    (std::getenv("TEK_STALL_STACKS") ? " chain worker: " : " game thread: ") + ranked[i].second;
                                        std::fprintf(stderr, "%s\n", text.c_str());
                                    }
                                    stallTick = vblankNow;
                                    stallMs = 0;
                                    stackSamples = 0;
                                    std::memset(stallPhases, 0, sizeof(stallPhases));
                                }
                                else if (++stallMs >= 40u)
                                {
                                    if (phase < Count)
                                        ++stallPhases[GameTrack][phase];
                                    if (gsPhase < Count)
                                        ++stallPhases[GsTrack][gsPhase];
                                    if (chainPhase < Count)
                                        ++stallPhases[ChainTrack][chainPhase];
                                    if (stallMs % 5u == 0u && stackSamples < kMaxStacks)
                                    {
                                        // TEK_STALL_STACKS=chain: the chain worker's stacks instead (Dec 7, Chop Shop part 2)
                                        static const Track s_stallTrack = [] { const char *e = std::getenv("TEK_STALL_STACKS"); return (e && e[0] == 'c') ? ChainTrack : GameTrack; }();
                                        stackLens[stackSamples] = stackScan(s_stallTrack, stacks[stackSamples], kStackDepth);
                                        ++stackSamples;
                                    }
                                }
                            }
                            if (samplePcs)
                            {
                                // one thread per tick (a sample stops that thread for a moment): ~333 a second each
                                const Track track = static_cast<Track>(samples % TrackCount);
                                samplePc(track, track == GameTrack ? phase : track == GsTrack ? gsPhase : chainPhase);
                            }
                            if (std::chrono::steady_clock::now() < report)
                                continue;
                            report += std::chrono::seconds(5);
                            uint32_t frames;
                            frames = static_cast<uint32_t>(rt->memory().gs().vsyncTick.load(std::memory_order_acquire));
                            std::string line = "[hostprof] frames/s=" + std::to_string((frames - lastFrames) / 5u) +
                                               " longest-frame-gap=" + std::to_string(std::max(longestGap, msSinceFrame)) + "ms" +
                                               " most-in-250ms=" + std::to_string(fastestFrames) + "/" + std::to_string(fastestVblanks) + "vbl";
                            longestGap = 0;
                            fastestFrames = fastestVblanks = 0;
                            for (uint8_t i = 0; i < Count; ++i)
                                if (counts[i] != 0u)
                                    line += std::string(" ") + name(i) + "=" + share(counts[i]);
                            for (uint8_t i = 0; i < CounterCount; ++i)
                            {
                                const uint64_t value = g_counters[i].exchange(0u, std::memory_order_relaxed);
                                if (value != 0u)
                                    line += std::string(" ") + counterName(i) + "/s=" + std::to_string((value + 4u) / 5u);
                            }
                            std::cerr << line << std::endl;
                            // the GS thread and the chain worker (VENDETTA_CHAIN_ASYNC=1), when they ran
                            for (const auto &[label, track] : {std::pair<const char *, const uint32_t *>{"[hostprof-gs]", gsCounts},
                                                               std::pair<const char *, const uint32_t *>{"[hostprof-chain]", chainCounts}})
                            {
                                if (track[Idle] == samples)
                                    continue;
                                std::string trackLine = std::string(label) + " busy=" + share(samples - track[Idle]);
                                for (uint8_t i = 0; i < Count; ++i)
                                    if (track[i] != 0u)
                                        trackLine += std::string(" ") + name(i) + "=" + share(track[i]);
                                std::cerr << trackLine << std::endl;
                            }
                            if (samplePcs)
                                std::cerr << pcReport(30u, 12u) << std::flush;
                            lastFrames = frames;
                            samples = 0;
                            std::fill(std::begin(counts), std::end(counts), 0u);
                            std::fill(std::begin(gsCounts), std::end(gsCounts), 0u);
                            std::fill(std::begin(chainCounts), std::end(chainCounts), 0u);
                        }
                    })
            .detach();
    }

    // TEK_THREADS=1: every 5 s, the guest threads (pc / ra / status / what they wait on) and the semaphores
    // (after Def Jam Vendetta Recompiled's VENDETTA_THREADS)
    void startThreadDump(PS2Runtime &runtime)
    {
        if (!std::getenv("TEK_THREADS"))
            return;
        PS2Runtime *rt = &runtime;
        std::thread([rt]()
                    {
                        for (int n = 1;; ++n)
                        {
                            std::this_thread::sleep_for(std::chrono::seconds(5));
                            const EeKernelSnapshot snap = rt->eeScheduler().snapshot();
                            std::cerr << "[threads] t=" << n * 5 << "s running=" << snap.runningThreadId << std::endl;
                            for (const EeThreadSnapshot &t : snap.threads)
                                std::cerr << "[threads]   id=" << t.id << std::hex << " entry=0x" << t.entry << " pc=0x" << t.pc
                                          << " ra=0x" << t.ra << std::dec << " prio=" << t.currentPriority
                                          << " status=" << static_cast<int>(t.status) << " wait=" << static_cast<int>(t.waitReason)
                                          << " waitId=" << t.waitId << std::endl;
                            for (const EeSemaphoreSnapshot &sm : snap.semaphores)
                                if (sm.waiters)
                                    std::cerr << "[threads]   sema id=" << sm.id << " count=" << sm.count << "/" << sm.maxCount
                                              << " waiters=" << sm.waiters << std::endl;
                            for (const EeEventFlagSnapshot &ef : snap.eventFlags)
                                if (ef.waiters)
                                    std::cerr << "[threads]   eventflag id=" << ef.id << std::hex << " bits=0x" << ef.bits << std::dec
                                              << " waiters=" << ef.waiters << std::endl;
                        }
                    })
            .detach();
    }

    std::filesystem::path findDisc(const std::filesystem::path &elfDir)
    {
        if (const char *env = std::getenv("TEK_DISC"); env && *env && std::filesystem::exists(env))
            return env;
        for (const auto &dir : {elfDir / "disc", elfDir.parent_path() / "disc", elfDir})
        {
            std::error_code ec;
            if (!std::filesystem::is_directory(dir, ec))
                continue;
            for (const auto &e : std::filesystem::directory_iterator(dir, ec))
            {
                auto ext = e.path().extension().string();
                for (auto &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (e.is_regular_file() && ext == ".iso")
                    return e.path();
            }
        }
        return {};
    }

    // TeKComps (Dec 5 night): the button icons follow the input used last. The game names a button with one font
    // character (0x1CB400: PS2 button bit -> an 8-byte string at 0x452430; "Press %s", "$USE$" and the other tokens go
    // through it). The font has the PS2 glyphs 0xAF-0xBC (TeK's font pack draws them as his keys: E, F, Q, X, G, C,
    // SHIFT, SPACE, mouse buttons, 1-4) and also the Xbox glyphs the game kept from its Xbox version (checked on the
    // title screen: 0x82 A, 0x83 X, 0x84 Y, 0x85 B, 0x88 left trigger, 0x89 left stick, 0x8A right trigger, 0x8B right
    // stick, 0x8D-0x90 d-pad up/down/right/left). Keyboard / mouse: the PS2 glyphs (= TeK's keys); controller: the
    // Xbox ones (an Xbox-style pad on the PC), "LB" / "RB" for L1 / R1 (the font has no bumper icon).
    // The menus' own prompts (E SELECT, Q BACK) put the glyph character in directly. So the loaded fonts change too: a
    // font in EE RAM keeps its file's layout (VFNT v2: +0x0C characters, +0x10 first, +0x2C the character table of
    // {spacing, width, pixel offset, first kerning pair} x 16 bytes, +0x38 / +0x3C the atlas u / v arrays). With a
    // controller, the PS2 glyph characters 0xAF-0xBC take the Xbox glyphs' entries (same atlas, so TeK's pack draws
    // them); with the keyboard / mouse their own entries come back. Only fonts whose table and arrays sit where the
    // file puts them, with both glyph sets drawn (width > 0), are touched.
    // TeKComps (Dec 7): PlayStation icons for a PlayStation controller (TeK). The HD font packs draw the PlayStation
    // buttons in free space of the interface and title atlases (tools\hd-fonts\add-ps-buttons.ps1) and list the cells in
    // <pack>\SLUS-20864\ps-buttons.txt: "font h14 h18 0xAF up u v width" (game atlas pixels). A font not listed (the
    // HUD font: the packs keep the game's own atlas, so its 0xAF-0xBC are the game's own PlayStation glyphs) keeps its
    // own entries. Modes: 1 = keyboard / mouse (the fonts' own entries: TeK's keys), 0 = Xbox, 2 = PlayStation.
    struct PsCell
    {
        uint32_t h14 = 0, h18 = 0, u = 0, v = 0, width = 0;
        uint8_t code = 0;
    };
    const std::vector<PsCell> &tek_psCells()
    {
        static const std::vector<PsCell> cells = []
        {
            std::vector<PsCell> list;
            const char *dir = std::getenv("RRV_PCSX2_GS_TEXTURES_DIR");
            if (!dir || !*dir)
                return list;
            std::ifstream in(std::filesystem::path(dir) / "SLUS-20864" / "ps-buttons.txt");
            std::string line;
            while (std::getline(in, line))
            {
                if (line.empty() || line[0] == '#')
                    continue;
                std::istringstream s(line);
                std::string font, code, name;
                PsCell c;
                if (!(s >> font >> c.h14 >> c.h18 >> code >> name >> c.u >> c.v >> c.width))
                    continue;
                const unsigned long value = std::strtoul(code.c_str(), nullptr, 16);
                if (value < 0xAF || value > 0xBC || c.width == 0 || c.width > 64 || c.u > 1024 || c.v > 1024)
                    continue;
                c.code = static_cast<uint8_t>(value);
                list.push_back(c);
            }
            std::cerr << "[tekcomps] PlayStation icons: " << list.size() << " cells in ps-buttons.txt" << std::endl;
            return list;
        }();
        return cells;
    }

    void tek_fontIcons(uint8_t *ram, int mode)
    {
        struct Saved
        {
            uint32_t table = 0, u = 0, v = 0;
            uint8_t entries[14][16];   // the font's own
            uint32_t us[14], vs[14];
            uint8_t written[14][16];   // ours
            uint32_t wus[14], wvs[14];
        };
        static std::vector<Saved> saved; // the fonts changed, with their own entries and what was written
        static int lastMode = 1;
        // PS2 glyph 0xAF + i -> the Xbox glyph: d-pad up, down, right, left, cross = A, square = X, triangle = Y,
        // circle = B, L1 / L2 = left trigger, L3 = left stick, R1 / R2 = right trigger, R3 = right stick
        static const uint8_t kXbox[14] = {0x8D, 0x8E, 0x8F, 0x90, 0x82, 0x83, 0x84, 0x85, 0x88, 0x88, 0x89, 0x8A, 0x8A, 0x8B};
        auto rd32 = [ram](uint32_t a) { uint32_t x; std::memcpy(&x, ram + a, 4); return x; };
        auto entryOf = [](uint32_t table, uint8_t c) { return table + (static_cast<uint32_t>(c) - 32u) * 16u; };
        auto stillOurs = [&](const Saved &f)
        {
            for (int i = 0; i < 14; ++i)
            {
                const uint8_t c = static_cast<uint8_t>(0xAF + i);
                if (std::memcmp(ram + entryOf(f.table, c), f.written[i], 16) != 0 || rd32(f.u + (c - 32u) * 4u) != f.wus[i] ||
                    rd32(f.v + (c - 32u) * 4u) != f.wvs[i])
                    return false;
            }
            return true;
        };
        auto restoreAll = [&]
        {
            size_t back = 0;
            for (const Saved &f : saved)
            {
                if (!stillOurs(f))
                    continue; // the game changed it meanwhile: leave it
                for (int i = 0; i < 14; ++i)
                {
                    const uint8_t c = static_cast<uint8_t>(0xAF + i);
                    std::memcpy(ram + entryOf(f.table, c), f.entries[i], 16);
                    std::memcpy(ram + f.u + (c - 32u) * 4u, &f.us[i], 4);
                    std::memcpy(ram + f.v + (c - 32u) * 4u, &f.vs[i], 4);
                }
                ++back;
            }
            saved.clear();
            return back;
        };
        // v1.0.11 item 20: the pictures follow the controller remap (glyph 0xAF + i = game button i shows the picture of
        // the controller button it is on now)
        const tek_pad_map::Map map = tek_pad_map::current();
        static tek_pad_map::Map lastMap = []
        {
            tek_pad_map::Map m{};
            for (int i = 0; i < tek_pad_map::kCount; ++i)
                m[i] = i;
            return m;
        }();
        if (mode != lastMode || map != lastMap)
        {
            const size_t back = restoreAll();
            if (back)
                std::cerr << "[tekcomps] font icons: " << back << " fonts back to their own glyphs" << std::endl;
            lastMode = mode;
            lastMap = map;
        }
        if (mode == 1)
            return;
        // controller: every loaded font not changed yet (fonts can load later: called every second)
        const std::vector<PsCell> &cells = tek_psCells();
        constexpr uint32_t kRam = 32u * 1024u * 1024u;
        static const char kSig[4] = {'V', 'F', 'N', 'T'};
        const uint8_t *p = ram;
        const uint8_t *const end = ram + kRam - 0x40;
        int changed = 0;
        while (true)
        {
            p = std::search(p, end, kSig, kSig + 4);
            if (p == end)
                break;
            const uint32_t at = static_cast<uint32_t>(p - ram);
            p += 4;
            if ((at & 3u) != 0 || rd32(at + 4) != 2u || rd32(at + 0x0C) != 224u || rd32(at + 0x10) != 32u)
                continue;
            const uint32_t table = rd32(at + 0x2C), u = rd32(at + 0x38), v = rd32(at + 0x3C);
            if (table >= kRam - 224u * 16u || u != table + 224u * 16u || v != u + 224u * 4u || v >= kRam - 224u * 4u)
                continue;
            bool ok = true;
            for (int i = 0; i < 14 && ok; ++i)
                ok = rd32(entryOf(table, static_cast<uint8_t>(0xAF + i)) + 4) > 0 && rd32(entryOf(table, kXbox[i]) + 4) > 0;
            if (!ok)
                continue;
            // PlayStation mode: this font's cells (all 14), or none (keeps its own glyphs)
            const PsCell *mine[14] = {};
            if (mode == 2)
            {
                const uint32_t h14 = rd32(at + 0x14), h18 = rd32(at + 0x18);
                int found = 0;
                for (const PsCell &c : cells)
                    if (c.h14 == h14 && c.h18 == h18 && !mine[c.code - 0xAF])
                    {
                        mine[c.code - 0xAF] = &c;
                        ++found;
                    }
                if (found != 14)
                    continue;
            }
            auto it = std::find_if(saved.begin(), saved.end(), [table](const Saved &f) { return f.table == table; });
            if (it != saved.end())
            {
                if (stillOurs(*it))
                    continue; // still ours
                saved.erase(it); // loaded again since: save its own entries again
            }
            Saved f;
            f.table = table;
            f.u = u;
            f.v = v;
            for (int i = 0; i < 14; ++i)
            {
                const uint8_t c = static_cast<uint8_t>(0xAF + i);
                std::memcpy(f.entries[i], ram + entryOf(table, c), 16);
                f.us[i] = rd32(u + (c - 32u) * 4u);
                f.vs[i] = rd32(v + (c - 32u) * 4u);
            }
            for (int i = 0; i < 14; ++i)
            {
                const uint8_t c = static_cast<uint8_t>(0xAF + i);
                // the Xbox glyph's entry (spacing, width, pixel offset), no kerning
                uint8_t e[16];
                const uint8_t xbox = kXbox[map[i]];
                std::memcpy(e, ram + entryOf(table, xbox), 16);
                const uint32_t noKern = 0xFFFFu;
                std::memcpy(e + 12, &noKern, 4);
                uint32_t eu = rd32(u + (xbox - 32u) * 4u), ev = rd32(v + (xbox - 32u) * 4u);
                if (mode == 2)
                {
                    // the PlayStation cell: its width, the Xbox glyph's gap after it
                    int32_t spacing = 0, width = 0;
                    std::memcpy(&spacing, e, 4);
                    std::memcpy(&width, e + 4, 4);
                    const PsCell *cell = mine[map[i]];
                    spacing += static_cast<int32_t>(cell->width) - width;
                    width = static_cast<int32_t>(cell->width);
                    std::memcpy(e, &spacing, 4);
                    std::memcpy(e + 4, &width, 4);
                    eu = cell->u;
                    ev = cell->v;
                }
                std::memcpy(ram + entryOf(table, c), e, 16);
                std::memcpy(ram + u + (c - 32u) * 4u, &eu, 4);
                std::memcpy(ram + v + (c - 32u) * 4u, &ev, 4);
                std::memcpy(f.written[i], e, 16);
                f.wus[i] = eu;
                f.wvs[i] = ev;
            }
            saved.push_back(f);
            ++changed;
        }
        if (changed)
            std::cerr << "[tekcomps] font icons: " << changed << " fonts to " << (mode == 2 ? "PlayStation" : "Xbox")
                      << " buttons" << std::endl;
    }

    // TeKComps polish (Dec 5): the HD fonts' letter spacing. The redrawn letters (tools\hd-fonts\make-hd-font.ps1)
    // sit at the left of their cells and are narrower than the game's own wide letters, so with the game's spacing
    // the text looked spaced out (TeK). The tool writes font-spacing.txt beside the HD textures: per font its character
    // count and heights, the game's own advances ("orig") and the new ones ("new"). A loaded font (VFNT v2 in EE RAM,
    // see tek_fontIcons) whose header and advances match "orig" exactly gets "new" in its table (the first 4 bytes of
    // each 16-byte entry); nothing else is touched. Only with the HD pack (the file is only in textures-hd\).
    void tek_fontSpacing(uint8_t *ram)
    {
        struct Spec
        {
            std::string name;
            uint32_t count = 0, h14 = 0, h18 = 0;
            std::vector<int32_t> orig, now;
        };
        static const std::vector<Spec> specs = []
        {
            std::vector<Spec> list;
            const char *dir = std::getenv("RRV_PCSX2_GS_TEXTURES_DIR");
            if (!dir || !*dir)
                return list;
            std::ifstream in(std::filesystem::path(dir) / "SLUS-20864" / "font-spacing.txt");
            std::string line;
            Spec cur;
            auto numbers = [](const std::string &text)
            {
                std::vector<int32_t> v;
                std::istringstream s(text);
                int32_t x;
                while (s >> x)
                    v.push_back(x);
                return v;
            };
            while (std::getline(in, line))
            {
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                if (line.rfind("font ", 0) == 0)
                {
                    cur = Spec{};
                    std::istringstream s(line.substr(5));
                    std::string key;
                    s >> cur.name;
                    while (s >> key)
                    {
                        uint32_t value = 0;
                        s >> value;
                        if (key == "count") cur.count = value;
                        else if (key == "h14") cur.h14 = value;
                        else if (key == "h18") cur.h18 = value;
                    }
                }
                else if (line.rfind("orig ", 0) == 0)
                    cur.orig = numbers(line.substr(5));
                else if (line.rfind("new ", 0) == 0)
                {
                    cur.now = numbers(line.substr(4));
                    if (cur.count > 0 && cur.orig.size() == cur.count && cur.now.size() == cur.count)
                        list.push_back(cur);
                }
            }
            std::cerr << "[tekcomps] HD font spacing: " << list.size() << " fonts in font-spacing.txt" << std::endl;
            return list;
        }();
        if (specs.empty() || !ram)
            return;
        constexpr uint32_t kRam = 32u * 1024u * 1024u;
        static const char kSig[4] = {'V', 'F', 'N', 'T'};
        auto rd32 = [ram](uint32_t a) { uint32_t x; std::memcpy(&x, ram + a, 4); return x; };
        static std::vector<uint32_t> logged;
        const uint8_t *p = ram;
        const uint8_t *const end = ram + kRam - 0x40;
        while (true)
        {
            p = std::search(p, end, kSig, kSig + 4);
            if (p == end)
                break;
            const uint32_t at = static_cast<uint32_t>(p - ram);
            p += 4;
            if ((at & 3u) != 0 || rd32(at + 4) != 2u || rd32(at + 0x10) != 32u)
                continue;
            const uint32_t count = rd32(at + 0x0C), table = rd32(at + 0x2C);
            if (count == 0 || count > 256u || table >= kRam - count * 16u)
                continue;
            for (const Spec &s : specs)
            {
                if (s.count != count || s.h14 != rd32(at + 0x14) || s.h18 != rd32(at + 0x18))
                    continue;
                bool isOrig = true, isNew = true;
                for (uint32_t i = 0; i < count && (isOrig || isNew); ++i)
                {
                    const int32_t v = static_cast<int32_t>(rd32(table + i * 16u));
                    isOrig = isOrig && v == s.orig[i];
                    isNew = isNew && v == s.now[i];
                }
                if (isNew || !isOrig)
                    continue; // done already, or not the font the file was made for
                // the new advances, and no kerning for the redrawn letters (0x21-0x7E, 0xC0-0xFF): the game's kerning
                // pairs were made for its own wide spacing and pulled the tight letters into each other ("MISSION")
                const uint32_t noKern = 0xFFFFu;
                for (uint32_t i = 0; i < count; ++i)
                {
                    std::memcpy(ram + table + i * 16u, &s.now[i], 4);
                    const uint32_t c = 32u + i;
                    if ((c >= 0x21u && c <= 0x7Eu) || (c >= 0xC0u && c <= 0xFFu))
                        std::memcpy(ram + table + i * 16u + 12u, &noKern, 4);
                }
                if (std::find(logged.begin(), logged.end(), table) == logged.end())
                {
                    logged.push_back(table);
                    std::cerr << "[tekcomps] HD font spacing: " << s.name << " font at 0x" << std::hex << at << std::dec
                              << " tightened" << std::endl;
                }
            }
        }
    }

    // v1.0.11 item 26 (Fable's v1011-fable-item26.md): the options menu's controls page draws controller.tga (640x370,
    // 4 bits, 16 grays) with the game's action names right of its lines. Keyboard / mouse: the controller is painted
    // over (the empty paper on the right mirrored over it) and each line gets the player's key; a controller: the
    // original pixels go back. In the game's memory only (no game art ships). Checked by size, name and a fingerprint
    // of the original; anything else is left alone with one log line.
    void tek_controllerPicture(uint8_t *ram, bool pcWords)
    {
        constexpr uint32_t kRecords = 0x5BC858u, kCount = 0x5E9B70u, kRam = 0x2000000u;
        constexpr int kW = 640, kH = 370;
        constexpr size_t kBytes = 32 + kW * kH / 2;
        static std::vector<uint8_t> original; // the game's 118,400 bytes, kept the first time
        static uint64_t originalHash = 0, paintedHash = 0;
        static std::string paintedFor;
        static bool warned = false, said = false;
        auto rd = [ram](uint32_t a) { uint32_t v = 0; std::memcpy(&v, ram + (a & (kRam - 1)), 4); return v; };
        auto fnv = [](const uint8_t *p, size_t n) { uint64_t h = 1469598103934665603ull; for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull; return h; };
        // find the picture's record by name
        const uint32_t count = rd(kCount);
        // Dec 15 run: a record is +0 the picture's header, +0xC its name; the header is +0 the data, +4 width, +6 height
        uint32_t data = 0;
        for (uint32_t i = 0; i < count && i < 4096u; ++i)
        {
            const uint32_t rec = kRecords + i * 20u;
            const uint32_t nameAt = rd(rec + 0x0Cu);
            if (nameAt < 0x100000u || nameAt >= kRam - 16u || std::strncmp(reinterpret_cast<const char *>(ram + nameAt), "controller.tga", 15) != 0)
                continue;
            // +0 = the first picture entry of its .peg; entries are 0x30 bytes: +0 data, +4 width, +6 height, +0x10 name
            uint32_t hdr = rd(rec);
            uint16_t w = 0, h = 0;
            for (int e = 0; e < 256 && hdr >= 0x100000u && hdr < kRam - 0x40u; ++e, hdr += 0x30u)
                if (std::strncmp(reinterpret_cast<const char *>(ram + hdr + 0x10u), "controller.tga", 15) == 0)
                {
                    std::memcpy(&w, ram + hdr + 4u, 2);
                    std::memcpy(&h, ram + hdr + 6u, 2);
                    break;
                }
            const uint32_t d = hdr ? rd(hdr) : 0u;
            if (w == kW && h == kH && d >= 0x100000u && d < kRam - kBytes)
                data = d;
            else if (!warned)
            {
                warned = true;
                std::cerr << "[tekcomps] controller picture: record " << i << " header 0x" << std::hex << hdr << std::dec << " is " << w << "x" << h
                          << ", not 640x370: left alone" << std::endl;
            }
            break;
        }
        if (!data)
            return;
        uint8_t *pic = ram + data;
        const uint64_t now = fnv(pic, kBytes);
        if (now != paintedHash)
        {
            // the game's own picture (first time, or loaded again)
            if (original.empty())
            {
                original.assign(pic, pic + kBytes);
                originalHash = now;
                std::cerr << "[tekcomps] controller picture: found at 0x" << std::hex << data << std::dec << " (fingerprint " << std::hex << now
                          << std::dec << ")" << std::endl;
            }
            else if (now != originalHash)
            {
                if (!warned)
                {
                    warned = true;
                    std::cerr << "[tekcomps] controller picture: not the picture seen first: left alone" << std::endl;
                }
                return;
            }
            paintedFor.clear();
        }
        // the keys, as the player has them now
        auto labels = [](const char *action, int most)
        {
            const std::string all = tek_live::bindingOrDefault(action);
            std::string out;
            int n = 0;
            size_t at = 0;
            while (at <= all.size() && n < most)
            {
                const size_t comma = all.find(',', at);
                const std::string one = tek_live::keyLabel(all.substr(at, comma == std::string::npos ? std::string::npos : comma - at));
                if (!one.empty())
                {
                    out += (n ? " / " : "") + one;
                    ++n;
                }
                if (comma == std::string::npos)
                    break;
                at = comma + 1;
            }
            return out;
        };
        struct Row { int y; std::string text; };
        std::vector<Row> rows;
        if (pcWords)
        {
            const std::string dpad = labels("UP", 1) + " " + labels("DOWN", 1) + " " + labels("LEFT", 1) + " " + labels("RIGHT", 1);
            rows = {{99, labels("L1", 1)}, {119, labels("L2", 1)}, {139, labels("R2", 1)}, {159, labels("R1", 1)},
                    {180, labels("TRIANGLE", 2)}, {200, labels("CIRCLE", 2)}, {220, labels("CROSS", 2)}, {241, labels("SQUARE", 2)},
                    {259, dpad}};
        }
        std::string want = pcWords ? "keys" : "pad";
        for (const Row &r : rows)
            want += "|" + r.text;
        if (want == paintedFor)
            return;
        std::memcpy(pic, original.data(), kBytes);
        if (pcWords)
        {
            uint8_t *px = pic + 32;
            auto get = [px](int x, int y) { const uint8_t b = px[(y * kW + x) / 2]; return (x & 1) ? (b >> 4) : (b & 15); };
            auto put = [px](int x, int y, int c)
            {
                uint8_t &b = px[(y * kW + x) / 2];
                b = (x & 1) ? static_cast<uint8_t>((b & 0x0F) | (c << 4)) : static_cast<uint8_t>((b & 0xF0) | c);
            };
            // the controller goes: the empty paper on the right, mirrored
            for (int y = 0; y < kH; ++y)
                for (int x = 0; x < 384; ++x)
                {
                    int sx = 768 - x;
                    if (sx > 639)
                        sx = 1278 - sx;
                    put(x, y, get(sx, y));
                }
            auto text = [&](const std::string &t, int rightX, int centerX, int midY)
            {
                std::vector<uint8_t> bits;
                int w = 0, h = 0;
                int size = 15;
                while (size >= 9 && tek_textbits::draw(t, size, bits, w, h) && w > 290)
                    --size;
                if (bits.empty())
                    return;
                const int x0 = centerX >= 0 ? centerX - w / 2 : rightX - w, y0 = midY - h / 2;
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                        if (bits[static_cast<size_t>(y) * w + x] && x0 + x >= 0 && x0 + x < kW && y0 + y >= 0 && y0 + y < kH)
                            put(x0 + x, y0 + y, 3);
            };
            for (const Row &r : rows)
            {
                for (int x = 345; x <= 379; ++x)
                    put(x, r.y, 3);
                text(r.text, 340, -1, r.y);
            }
            text(labels("MOVE_FORWARD", 1) + " " + labels("MOVE_LEFT", 1) + " " + labels("MOVE_BACK", 1) + " " + labels("MOVE_RIGHT", 1), 0, 145, 306);
            text("Mouse", 0, 357, 306);
        }
        paintedHash = fnv(pic, kBytes);
        paintedFor = want;
        if (const char *shot = std::getenv("TEK_CONTROLLER_PICTURE_SAVE")) // test: the picture as a .bmp (16-bit palette, 5:5:5)
        {
            std::string file = std::string(shot) + (pcWords ? "-keys.bmp" : "-pad.bmp");
            std::ofstream out(file, std::ios::binary);
            const uint32_t rowBytes = kW * 3, size = 54 + rowBytes * kH;
            uint8_t head[54] = {'B', 'M'};
            auto put32 = [&](int at, uint32_t v) { std::memcpy(head + at, &v, 4); };
            put32(2, size); put32(10, 54); put32(14, 40); put32(18, kW); put32(22, kH);
            head[26] = 1; head[28] = 24; put32(34, rowBytes * kH);
            out.write(reinterpret_cast<char *>(head), 54);
            std::vector<uint8_t> row(rowBytes);
            for (int y = kH - 1; y >= 0; --y)
            {
                for (int x = 0; x < kW; ++x)
                {
                    const uint8_t b = pic[32 + (y * kW + x) / 2];
                    const int c = (x & 1) ? (b >> 4) : (b & 15);
                    uint16_t v = 0;
                    std::memcpy(&v, pic + c * 2, 2);
                    row[x * 3 + 2] = static_cast<uint8_t>((v & 31) << 3);
                    row[x * 3 + 1] = static_cast<uint8_t>(((v >> 5) & 31) << 3);
                    row[x * 3 + 0] = static_cast<uint8_t>(((v >> 10) & 31) << 3);
                }
                out.write(reinterpret_cast<char *>(row.data()), rowBytes);
            }
        }
        if (!said || pcWords)
            std::cerr << "[tekcomps] controller picture: " << (pcWords ? "the player's keys painted on" : "the game's own") << std::endl;
        said = true;
    }

    void tek_buttonIcons(uint8_t *ram, bool pcWords)
    {
        if (ram)
            tek_controllerPicture(ram, pcWords);
        // 1 = keyboard / mouse keys, 0 = Xbox, 2 = PlayStation (only with the pack's PlayStation cells: without them the
        // HD fonts' own 0xAF-0xBC glyphs are TeK's keys, so a controller gets the Xbox ones)
        const int mode = pcWords ? 1 : tek_live::playStationIcons() && !tek_psCells().empty() ? 2 : 0;
        if (ram)
            tek_fontSpacing(ram);
        if (ram)
            tek_fontIcons(ram, mode);
        constexpr uint32_t kTable = 0x452430u;
        // slot order = the jump table's buttons: L3, R3, up, right, down, left, L2, R2, L1, R1, triangle, circle,
        // cross, square
        static const char *const kKeys[14] = {"\xB9", "\xBC", "\xAF", "\xB1", "\xB0", "\xB2", "\xB8",
                                              "\xBB", "\xB7", "\xBA", "\xB5", "\xB6", "\xB3", "\xB4"};
        static const char *const kPad[14] = {"\x89", "\x8B", "\x8D", "\x8F", "\x8E", "\x90", "\x88",
                                             "\x8A", "LB", "RB", "\x84", "\x85", "\x82", "\x83"};
        // v1.0.11 item 20: Xbox text follows the controller remap. kSlot = the slot's game button (tek_pad_map order),
        // kPadByPhys = the Xbox text of each controller button (tek_pad_map::kPhys order)
        static const int kSlot[14] = {10, 13, 0, 2, 1, 3, 9, 12, 8, 11, 6, 7, 4, 5};
        static const char *const kPadByPhys[14] = {"\x8D", "\x8E", "\x8F", "\x90", "\x82", "\x83", "\x84",
                                                   "\x85", "LB",   "\x88", "\x89", "RB",   "\x8A", "\x8B"};
        (void)kPad; // the default layout's text, = kPadByPhys[kSlot[i]]
        static int last = -1;
        static tek_pad_map::Map lastMap{};
        static bool warned = false;
        const tek_pad_map::Map map = tek_pad_map::current();
        if (!ram || (last == mode && lastMap == map))
            return;
        // every slot must hold a key or a controller button text (else this is not the build we know: touch nothing)
        auto holds = [ram](uint32_t addr, const char *text)
        {
            char slot[8] = {};
            std::memcpy(slot, text, std::strlen(text));
            return std::memcmp(ram + addr, slot, 8) == 0;
        };
        auto holdsPad = [&](uint32_t addr)
        {
            for (const char *t : kPadByPhys)
                if (holds(addr, t))
                    return true;
            return false;
        };
        for (int i = 0; i < 14; ++i)
        {
            const uint32_t addr = kTable + static_cast<uint32_t>(i) * 8u;
            if (!holds(addr, kKeys[i]) && !holdsPad(addr))
            {
                if (!warned)
                    std::cerr << "[tekcomps] button icons: the table at 0x452430 is not the expected one; left alone" << std::endl;
                warned = true;
                return;
            }
        }
        for (int i = 0; i < 14; ++i)
        {
            char slot[8] = {};
            // keys and PlayStation: the glyph characters (the fonts' 0xAF-0xBC: TeK's keys or the PlayStation cells);
            // Xbox: the Xbox glyphs, LB / RB
            const char *text = mode == 0 ? kPadByPhys[map[kSlot[i]]] : kKeys[i];
            std::memcpy(slot, text, std::strlen(text));
            std::memcpy(ram + kTable + static_cast<uint32_t>(i) * 8u, slot, 8);
        }
        std::cerr << "[tekcomps] button icons: "
                  << (mode == 1 ? "keyboard / mouse keys" : mode == 2 ? "PlayStation buttons" : "Xbox buttons") << std::endl;
        last = mode;
        lastMap = map;
    }

    void applyPunisher(PS2Runtime &runtime)
    {
        // v1.0.11 item 14, measured Dec 15 and taken back out: letting the vblank handler's CSR read / VSINT clear
        // (0x196A34 / 0x196A48) skip the chain worker's fence made a ~500 ms stall in the first mission's opening (3 of
        // 3 runs, tick 9624, the ring full during a big upload); with the fence: 0 of 3, worst 53 ms (the level load).
        // The fence keeps the game from running ahead of the chain worker. Don't add these back without that test.
        ps2_game_overrides::setWindowTitle(runtime, "TeKComps: The Punisher");
        // PC words for the controller lines of the game's text (TABLES.VPP, English; the full list with where each one
        // is: TeK's notes, "Punisher PC words - original to PC"), for TeK's default keys: Cross = E (works on the
        // title: tested), d-pad down = 2, left stick = W A S D, R1 = left click. Shown while the keyboard / mouse is
        // used; a controller brings the game's own back (ps2_text_swaps). Prompts that draw a button glyph ("Press %s")
        // switch through tek_buttonIcons below.
        // Release rule 3 (Dec 8): no game text in our source. Each line is named by its fingerprint,
        // fnv1a64:<bytes>:<FNV-1a 64 hex> of the game's line (with "..." = of its first <bytes>, the rest kept);
        // ps2_text_swaps finds the real line in the player's own game memory.
        ps2_text_swaps::setDefaults({
            {"fnv1a64:18:daee1629cf932924", "{PRESS_CROSS}"}, // strings.tbl #325: the title screen prompt
            {"fnv1a64:64:a7f38297bd658b9a", "Move with {MOVE}. Look and aim with the mouse."}, // strings.tbl #19: tutorial, move / look (%s = the stick name)
            {"fnv1a64:64:e8ad4744ec92166a", "Move with {MOVE}. Look and aim with the mouse."}, // strings.tbl #20: the same, sticks swapped
            {"fnv1a64:82:9accb57f7872ea48", "Move with {MOVE}. Look and aim with the mouse."}, // strings.tbl #21: tutorial, move and turn / look and strafe
            {"fnv1a64:82:b3afad8a9762bd72", "Move with {MOVE}. Look and aim with the mouse."}, // strings.tbl #22: the same, sticks swapped
            {"fnv1a64:25:3ba598a109a4828d", "Move with {MOVE_FB}"}, // strings.tbl #679: move up / down (%s)
            {"fnv1a64:84:73c32b6ad1df58e6", "Move with {MOVE}. Look and aim with the mouse."}, // #19 as the game fills it in (a box already on screen when the keyboard is used again)
            {"fnv1a64:84:70029694ad56f54a", "Move with {MOVE}. Look and aim with the mouse."}, // #20 filled in
            {"fnv1a64:102:df098c55fd63b35c", "Move with {MOVE}. Look and aim with the mouse."}, // #21 filled in
            {"fnv1a64:102:18e5c43e96e67bb6", "Move with {MOVE}. Look and aim with the mouse."}, // #22 filled in
            {"fnv1a64:35:ab8bcd97068d2a01", "Move with {MOVE_FB}"}, // #679 filled in
            {"fnv1a64:46:d83d8c4ce8d48797...", "Use {MOVE_FB} to interrogate."}, // the interrogation line filled in (start of a longer line)
            {"fnv1a64:33:e7b064d63fc65d87", "{PRESS_DOWN}"}, // strings.tbl #29: d-pad down
            {"fnv1a64:33:4b170adbb4bbd16f", "{PRESS_DOWN}"}, // strings.tbl #646: d-pad down (other wording)
            {"fnv1a64:67:6d589632b2b14eb0", "Use {MOVE_LIST} to pick an interrogation method."}, // strings.tbl #498: pick an interrogation method
            {"fnv1a64:78:8a426d625a9c79ac", "Control the interrogation with {MOVE_FB}"}, // strings.tbl #495: control the interrogation
            {"fnv1a64:10:9c81a241d644b321", "CONTROLS"}, // strings.tbl #137: options page title
            {"fnv1a64:22:55912b292dbc3bde", "LOOK SENSITIVITY"}, // strings.tbl #151: options, stick sensitivity
            {"fnv1a64:40:e090f45e11f76b9e", "Move the mouse to look around."}, // hints.tbl: first level, look around
            {"fnv1a64:32:e37f4e33129e7b7c", "Use {MOVE} to move."}, // hints.tbl: first level, move
            {"fnv1a64:18:5d7332f90bb89394...", "{PRESS_R1}"}, // hints.tbl: first level, fire (start of the line; the rest is kept)
            {"fnv1a64:48:0a3fc1045dd986ce", "Press $OFFHAND_GRENADE_THROW$ to toss a grenade."}, // hints.tbl: first level, grenade
            {"fnv1a64:42:1941b5bcbfa3985c...", "Use {MOVE_FB} to interrogate."}, // env_kills.tbl: interrogation (start of a longer line)
        });
        ps2_text_swaps::setModeHook(tek_buttonIcons);
        startThreadDump(runtime);
        startHostProfile(runtime);
        runtime.replaceFunction(0x00235958u, tek_strtod);
        if (std::getenv("TEK_LOG_SHOTS") && (g_tekShot = runtime.lookupFunction(0x001EE220u)))
            runtime.replaceFunction(0x001EE220u, tek_shot);
        if (const char *v = std::getenv("TEK_RAND"); !(v && *v == '0')) // TEK_RAND=0 = the old way (tests)
            runtime.replaceFunction(0x00234608u, tek_rand); // v1.0.12 item 6: the PS2's own random numbers
        // Bink's clock without the false wraps (tek_radTimerRead)
        if ((g_tekRadTimer = runtime.lookupFunction(0x00336568u)))
            runtime.replaceFunction(0x00336568u, tek_radTimerRead);
        if (const char *e = std::getenv("TEK_RADTIMER_FIX"); !(e && *e == '0'))
        {
            runtime.replaceFunction(0x0018D890u, tek_countDiv300);
            if ((g_tekBinkTimer2 = runtime.lookupFunction(0x00335918u)))
                runtime.replaceFunction(0x00335918u, tek_binkTimer2);
        }
        // three game functions the recompile left out (only reached through pointers); Extras > Trailers needs them.
        // Generated code in punisher_missing_functions.cpp (Dec 7)
        tek_registerMissingFunctions(runtime);
        runtime.replaceFunction(0x00410800u, tek_trailerRowCount);
        runtime.replaceFunction(0x004102E0u, tek_trailerRowEntry);
        if ((g_tekLshift = runtime.lookupFunction(0x002332B0u)))
            runtime.replaceFunction(0x002332B0u, tek_lshift); // the interrogation freeze guard (tek_lshift)
        runtime.replaceFunction(0x0022EFC0u, tek_calloc); // the number code's memory (the interrogation freeze fix)
        if ((g_tekCardCheck = runtime.lookupFunction(0x001DDBE0u)) && (g_tekCardMake = runtime.lookupFunction(0x001DD8D0u)) &&
            (g_tekCardPick = runtime.lookupFunction(0x002E89A0u)))
        {
            runtime.replaceFunction(0x001DDBE0u, tek_cardCheck); // v1.0.11 item 24: the save folder's icon
            runtime.replaceFunction(0x001DD8D0u, tek_cardMake);
            runtime.replaceFunction(0x002E89A0u, tek_cardPick);
        }
        if ((g_tekYesNoBox = runtime.lookupFunction(0x001D5A30u)))
            runtime.replaceFunction(0x001D5A30u, tek_yesNoBox); // save questions start on YES (tek_yesNoBox)
        if (std::getenv("TEK_LOG_BLAST"))
        {
            if ((g_tekEventFire = runtime.lookupFunction(0x00257A60u)))
                runtime.replaceFunction(0x00257A60u, tek_eventFire);
            if ((g_tekExplode = runtime.lookupFunction(0x00164810u)))
                runtime.replaceFunction(0x00164810u, tek_explode);
            if ((g_tekBlastHit = runtime.lookupFunction(0x0014A280u)))
                runtime.replaceFunction(0x0014A280u, tek_blastHit);
            std::cerr << "[blast] test log on: events " << (g_tekEventFire != nullptr) << ", Explode " << (g_tekExplode != nullptr)
                      << ", hits " << (g_tekBlastHit != nullptr) << std::endl;
        }
        if ((g_tekMessageBox = runtime.lookupFunction(0x00124A10u)))
            runtime.replaceFunction(0x00124A10u, tek_messageBox); // the interrogation tip's stick picture (tek_messageBox)
        if ((g_tekDrawPicture = runtime.lookupFunction(0x0019B980u)))
            runtime.replaceFunction(0x0019B980u, tek_drawPicture); // the interrogation stick picture (tek_drawPicture)
        else
            std::cerr << "[interrogation] the picture routine 0x19B980 was not found: the stick picture stays" << std::endl;
        g_tekListDraw = runtime.lookupFunction(0x00261590u);
        if (g_tekListDraw)
            runtime.replaceFunction(0x00261590u, tek_listDraw);
        // the version's switch after start (a change in F1 > Gameplay; tek_applyVersion above)
        {
            PS2Runtime *rt = &runtime;
            std::thread([rt]()
                        {
                            for (;;)
                            {
                                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                                if (tek_live::values().contentVersion.load(std::memory_order_relaxed) != 0)
                                    tek_applyVersion(rt->memory().getRDRAM());
                                // Dec 11 test switch: TEK_CHEAT_SLAUGHTER=1 = the game's own unlimited Slaughter mode
                                // (the debug console's slaughter_cheat, handler 0x151C90: one byte at 0x53B9E0)
                                static const bool slaughterCheat = [] {
                                    const char *v = std::getenv("TEK_CHEAT_SLAUGHTER");
                                    return v && v[0] == '1';
                                }();
                                if (slaughterCheat)
                                    if (uint8_t *b = getMemPtr(rt->memory().getRDRAM(), 0x0053B9E0u))
                                        if (*b != 1u)
                                        {
                                            *b = 1u;
                                            std::cerr << "[cheat] unlimited Slaughter mode on" << std::endl;
                                        }
                            }
                        })
                .detach();
        }
        // Fixed copies of the functions with mistranslated MMI instructions (punisher_mmi_fixes.cpp, generated by
        // tools/make_mmi_fix_overrides.py): Bink's YUV->RGB kernels (movie colors) and five prot3w users.
        if (const char *e = std::getenv("TEK_MMI_FIX"); !(e && *e == '0'))
            std::cout << "[tekcomps] MMI fixes: " << tekRegisterMmiFixes(runtime) << " table entries" << std::endl;
        // v1.0.10 (Fable's review): installed whenever mouse look is allowed, not only when it starts in Camera mode:
        // F1 can switch Stick -> Camera while the game runs (the wrappers pass through while take() says no)
        if (ps2_mouse_look::allowed())
        {
            g_tekAimUpdate = runtime.lookupFunction(0x0014DDB0u); // after the MMI fixes: wrap whichever copy is live
            g_tekCameraUpdate = runtime.lookupFunction(0x001024B0u);
            if (!g_tekCameraUpdate)
                g_tekAimUpdate = nullptr;
            if (g_tekAimUpdate)
            {
                runtime.replaceFunction(0x0014DDB0u, tek_aimUpdate);
                runtime.replaceFunction(0x001024B0u, tek_cameraUpdate);
            }
            std::cout << "[tekcomps] mouse look: " << (g_tekAimUpdate ? (ps2_mouse_look::cameraMode() ? "camera (the game's own aim angles; F1 can switch)" : "stick (F1 can switch to camera)") : "stick (aim update not found)")
                      << std::endl;
        }
        // always: the F1 menu can turn widescreen or the field of view on while the game runs (at 4:3 and fov 100 the
        // hook only calls the game's own)
        if (true)
        {
            g_tekProjection = runtime.lookupFunction(0x00192230u);
            if (g_tekProjection)
            {
                runtime.replaceFunction(0x00192230u, tek_projection);
                if (const char *e = std::getenv("TEK_WIDE_HUD"); !(e && *e == '0'))
                    runtime.gs().setWidescreenOverlayRule(tek_hudRule);
            }
            std::cout << "[tekcomps] widescreen " << ps2_widescreen::targetAspect() << ", fov x" << tek_fovScale() << ": "
                      << (g_tekProjection ? "the game's projection changed" : "projection not found (off)") << std::endl;
        }
        // always: the movie hook also holds the first movie for the TeK splash; it only logs with TEK_MOVIE_LOG
        {
            g_tekPlayMovie = runtime.lookupFunction(0x00320390u);
            if (g_tekPlayMovie)
                runtime.replaceFunction(0x00320390u, tek_playMovie);
            if (std::getenv("TEK_LOADSCREEN_LOG"))
            {
                PS2Runtime::RecompiledFunction w[5] = {tek_ldWrap<0>, tek_ldWrap<1>, tek_ldWrap<2>, tek_ldWrap<3>, tek_ldWrap<4>};
                for (int i = 0; i < 5; ++i)
                    if ((g_tekLd[i] = runtime.lookupFunction(kTekLdAddr[i])))
                        runtime.replaceFunction(kTekLdAddr[i], w[i]);
            }
            {
                const char *e = std::getenv("TEK_LOADSCREEN_FILL_MS");
                const double ms = e ? std::atof(e) : 2000.0;
                if (ms > 0.0 && (g_tekLsDraw = runtime.lookupFunction(0x0019B500u)))
                {
                    g_tekLsFillSeconds = ms / 1000.0;
                    runtime.replaceFunction(0x0019B500u, tek_loadArtDraw);
                    std::cout << "[tekcomps] loading bar filled in " << ms << " ms (the game's own: 25 s)" << std::endl;
                }
            }
            tek_probeInstall(runtime, std::make_integer_sequence<int, kTekProbeSlots>{});
            g_tekMovieA = runtime.lookupFunction(0x0031FCF0u);
            g_tekMovieB = runtime.lookupFunction(0x00320010u);
            if (g_tekMovieA)
                runtime.replaceFunction(0x0031FCF0u, tek_movieA);
            if (g_tekMovieB)
                runtime.replaceFunction(0x00320010u, tek_movieB);
        }
        {
            // fix 6: the animated-texture clock exact at a game clock other than 60 (TEK_ANIM_CLOCK_EXACT=0/1 forces)
            const char *hz = std::getenv("TEK_VBLANK_HZ");
            const int clockHz = hz ? std::atoi(hz) : 60;
            g_tekAnimClockExact = clockHz >= 30 && clockHz <= 240 && clockHz != 60;
            if (const char *f = std::getenv("TEK_ANIM_CLOCK_EXACT"))
                g_tekAnimClockExact = std::atoi(f) != 0;
            if (g_tekAnimClockExact)
                std::cout << "[tekcomps] animated textures on the exact clock (game clock " << clockHz << " Hz)" << std::endl;
        }
        // Always on since v1.0.11: the weapon table's PS2 rounding (tek_weaponRounding) is set from here. The other parts
        // return at once without their switches.
        {
            g_tekFrameClock = runtime.lookupFunction(0x0018BF30u);
            if (g_tekFrameClock)
                runtime.replaceFunction(0x0018BF30u, tek_frameClock);
        }
        if (std::getenv("TEK_FRAMEMODE")) // test switch only: the frame-mode display read a 224-line picture (too big)
            runtime.replaceFunction(0x001A01F8u, tek_resetGraph); // calls through the table (direct ones: tools hooks.txt)
        // sceCdLayerSearchFile(file, name, layer): this runtime has no handler of that name, and the game's own
        // copy waits forever on the CDVD RPC. A single-layer disc: the same as sceCdSearchFile(file, name).
        runtime.replaceFunction(0x001B7500u, tek_cdSearchFile); // was bindAddressHandler(.., "sceCdSearchFile"): see tekReturnFirst
        // sceSifStopModule / sceSifUnloadModule: the game's copies wait forever for the IOP's LOADFILE RPC server
        // (not emulated here). Bink stops and unloads its IOP sound module when the title screen's movie ends.
        // TEK_SIF_UNLOAD=0 = the game's own copies (they hang).
        if (const char *e = std::getenv("TEK_SIF_UNLOAD"); !(e && *e == '0'))
        {
            runtime.replaceFunction(0x001AA908u, tek_sifStopModule); // was bindAddressHandler(.., "SifStopModule")
            runtime.replaceFunction(0x001AA1D8u, tek_sifFreeIopHeap); // v1.0.11 item 23
            runtime.replaceFunction(0x001AAB10u, tek_sceSifUnloadModule);
        }
        PS2Runtime::IoPaths paths = PS2Runtime::getIoPaths();
        const std::filesystem::path image = findDisc(paths.elfDirectory);
        if (image.empty())
        {
            // Dec 14 (v1.0.10): normal after setup (it copies the game's files out of the player's own disc image); the
            // old wording read like an error in every player's log
            std::cerr << "[tekcomps] disc: the game's files copied out by setup (no .iso needed)" << std::endl;
            return;
        }
        paths.cdImage = image;
        PS2Runtime::setIoPaths(paths);
        std::cout << "[tekcomps] disc image: " << image.string() << std::endl;
    }
}

PS2_REGISTER_GAME_OVERRIDE("The Punisher (USA)", "SLUS_208.64", 0x100008u, 0u, applyPunisher)
