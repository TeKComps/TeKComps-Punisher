// TeKComps: PCSX2's GS as the graphics renderer, through the rrv-pcsx2-gs-bridge.dll that the Shinobi PS2 recomp
// ships (GPL-3; ABI 5, header in Shinobi's third_party/pcsx2-gs-bridge). Same GSGpuRenderer interface as the
// paraLLEl-GS renderer: the GS frontend hands us post-arbitration GIF packets, register writes and presents; PCSX2
// draws them on the graphics card (Direct3D 11 by default, Vulkan with TEK_PCSX2_RENDERER=vulkan) and we hand the
// finished picture back to the window as RGBA (the bridge's CPU snapshot presentation).
//
// Why: every top PS2 port (Killzone, TimeSplitters 2, Urban Reign, Yakuza, Shinobi) replaced PS2Recomp's own GS with
// PCSX2's. PCSX2 rates The Punisher (SLUS-20864) compat 5 with only two fixes: roundSprite 2, blending level 2.
//
// Switches: TEK_RENDERER=parallel keeps the old renderer. TEK_PCSX2_SCALE=2..8 (default: settings scale, at least 2).
// TEK_FLICKER_FILTER=1 keeps the game's own two-circuit flicker filter (default: merged as Killzone does).
// TEK_PCSX2_LOG=1 prints bridge diagnostics.

#include "runtime/gs/gs_gpu.h"
#include "runtime/tek_framelog.h"
#include "runtime/tek_gsread.h"
#include "runtime/tek_direct_present.h"
#include "runtime/tek_vk_output.h"

#if defined(_WIN32)

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace
{
    // ---- the bridge's C ABI (rrv_pcsx2_gs_bridge.h, ABI 5) -------------------------------------------------------
    constexpr uint32_t kAbi = 5u;
    constexpr uint32_t kPrivCount = 19u;
    constexpr uint32_t kModeField = 0u, kModeFullFrame = 1u;
    constexpr uint32_t kCapField = 1u << 0;
    constexpr uint32_t kRendererVulkan = 4u, kRendererD3D11 = 5u, kRendererSoftware = 1u;
    constexpr uint32_t kPresentCpuSnapshot = 0u, kPresentDirectGpu = 1u;
    constexpr uint32_t kSurfaceWin32 = 4u, kSurfaceCallerOwnsHandles = 1u << 0;

    // The host-overlay table (rrv_pcsx2_gs_bridge.h, RrvPcsx2GsBridgeUi): used once, for set_aspect("stretch") in
    // direct present (the child window already has the picture's shape).
    struct Ui
    {
        uint32_t struct_size, reserved;
        float display_width, display_height, scale, reserved2;
        void (*add_key)(uint32_t, int);
        void (*add_mouse_position)(float, float);
        void (*add_mouse_button)(uint32_t, int);
        void (*add_mouse_wheel)(float, float);
        void (*clear_input)(void);
        int (*consumes_cancel)(void);
        int (*begin_menu)(const char *, int);
        void (*end_menu)(void);
        void (*section)(const char *);
        void (*text)(const char *);
        void (*text_disabled)(const char *);
        void (*text_wrapped)(const char *);
        void (*text_warning)(const char *);
        void (*separator)(void);
        void (*same_line)(void);
        void (*spacing)(void);
        void (*push_id)(int);
        void (*pop_id)(void);
        void (*begin_disabled)(int);
        void (*end_disabled)(void);
        void (*tooltip)(const char *);
        void (*default_focus)(void);
        int (*checkbox)(const char *, int *);
        int (*combo)(const char *, int *, const char *const *, int);
        int (*slider_int)(const char *, int *, int, int);
        int (*slider_float)(const char *, float *, float, float, const char *);
        int (*button)(const char *);
        int (*set_aspect)(const char *);
        void (*set_integer_scaling)(int);
        void (*set_fxaa)(int);
        int (*set_cas)(int);
    };
    using OverlayFrame = void (*)(void *, const Ui *);

    struct Surface { uint32_t struct_size, kind, flags, reserved; void *view; void *layer; uint32_t w, h; float scale; uint32_t reserved2; };
    struct Config { uint32_t struct_size, snapshot_width, snapshot_height, sw_threads, gs_render_mode, presentation_mode, renderer_kind, reserved; Surface surface; };
    struct Caps { uint32_t struct_size, supported_render_modes, renderer_kind, capability_flags; const char *renderer_name; };
    struct Frame { uint32_t struct_size, width, height, stride_bytes; const uint8_t *rgba; uint64_t sequence; };
    struct Bridge;

    struct Api
    {
        uint32_t (*version)() = nullptr;
        Bridge *(*create)(const Config *, Caps *, char *, uint32_t) = nullptr;
        void (*destroy)(Bridge *) = nullptr;
        int (*resetGs)(Bridge *, char *, uint32_t) = nullptr;
        int (*submit)(Bridge *, uint32_t, const uint8_t *, uint32_t, char *, uint32_t) = nullptr;
        int (*vsync)(Bridge *, const uint64_t *, uint64_t, uint32_t, char *, uint32_t) = nullptr;
        int (*snapshot)(Bridge *, Frame *, char *, uint32_t) = nullptr;
        int (*readLocal)(Bridge *, uint8_t *, uint32_t, uint64_t, uint64_t, uint64_t, char *, uint32_t) = nullptr;
        int (*snapshotLocal)(Bridge *, uint8_t *, uint32_t, char *, uint32_t) = nullptr;
        int (*resize)(Bridge *, uint32_t, uint32_t, float, char *, uint32_t) = nullptr;
        void (*setOverlay)(OverlayFrame, void *) = nullptr;
    };

    bool logOn()
    {
        static const bool on = [] { const char *e = std::getenv("TEK_PCSX2_LOG"); return e && *e && *e != '0'; }();
        return on;
    }

    std::string exeDir()
    {
        char exe[MAX_PATH] = {};
        GetModuleFileNameA(nullptr, exe, MAX_PATH);
        std::string dir = exe;
        const size_t slash = dir.find_last_of("\\/");
        return slash == std::string::npos ? std::string() : dir.substr(0, slash + 1u);
    }

    bool loadApi(Api &api, std::string &path)
    {
        const char *override_ = std::getenv("TEK_PCSX2_BRIDGE");
        path = (override_ && *override_) ? std::string(override_) : exeDir() + "pcsx2-gs-bridge\\rrv-pcsx2-gs-bridge.dll";
        const size_t slash = path.find_last_of("\\/");
        const std::string folder = slash == std::string::npos ? std::string() : path.substr(0, slash + 1u);
        // TeKComps: PCSX2's data folder (shader cache, logs, its empty settings folders). Without a portable.txt next
        // to the bridge DLL, PCSX2 uses Documents\PCSX2, the user's own PCSX2 folder: it created 10 folders there and
        // kept its shader cache and emuLog.txt there. portable.txt holding a path makes it use that path, relative to
        // the DLL's folder: <game folder>\pcsx2-data. An existing portable.txt (or .ini) is left as it is.
        {
            std::error_code ec;
            if (!std::filesystem::exists(folder + "portable.txt", ec) && !std::filesystem::exists(folder + "portable.ini", ec))
            {
                if (FILE *f = std::fopen((folder + "portable.txt").c_str(), "wb"))
                {
                    std::fputs("..\\pcsx2-data", f);
                    std::fclose(f);
                    std::fprintf(stderr, "[pcsx2gs] wrote %sportable.txt: PCSX2's data goes to ..\\pcsx2-data\n", folder.c_str());
                }
            }
        }
        HMODULE module = LoadLibraryExA(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!module)
            return false;
        // PCSX2 loads shaderc_shared.dll by name when Vulkan starts: load it from the bridge's folder first.
        LoadLibraryExA((folder + "shaderc_shared.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        auto get = [&](const char *name) { return reinterpret_cast<void *>(GetProcAddress(module, name)); };
        api.version = reinterpret_cast<decltype(api.version)>(get("rrv_pcsx2_gs_bridge_version"));
        api.create = reinterpret_cast<decltype(api.create)>(get("rrv_pcsx2_gs_bridge_create"));
        api.destroy = reinterpret_cast<decltype(api.destroy)>(get("rrv_pcsx2_gs_bridge_destroy"));
        api.resetGs = reinterpret_cast<decltype(api.resetGs)>(get("rrv_pcsx2_gs_bridge_reset_gs"));
        api.submit = reinterpret_cast<decltype(api.submit)>(get("rrv_pcsx2_gs_bridge_submit"));
        api.vsync = reinterpret_cast<decltype(api.vsync)>(get("rrv_pcsx2_gs_bridge_vsync"));
        api.snapshot = reinterpret_cast<decltype(api.snapshot)>(get("rrv_pcsx2_gs_bridge_snapshot"));
        api.readLocal = reinterpret_cast<decltype(api.readLocal)>(get("rrv_pcsx2_gs_bridge_read_local_memory"));
        api.snapshotLocal = reinterpret_cast<decltype(api.snapshotLocal)>(get("rrv_pcsx2_gs_bridge_snapshot_local_memory"));
        api.resize = reinterpret_cast<decltype(api.resize)>(get("rrv_pcsx2_gs_bridge_resize"));
        api.setOverlay = reinterpret_cast<decltype(api.setOverlay)>(get("rrv_pcsx2_gs_bridge_set_overlay"));
        return api.version && api.create && api.destroy && api.submit && api.vsync && api.snapshot;
    }

    void setEnvDefault(const char *name, const std::string &value)
    {
        if (!std::getenv(name))
            _putenv_s(name, value.c_str());
    }

    // The console counts DW in video clocks and, in field mode, DH in lines of the whole frame; the runtime's sceGs
    // display stubs write the frame buffer's size. Same conversion as Shinobi's gs_pcsx2.cpp.
    uint64_t displayForCrtc(uint64_t display, uint64_t smode2)
    {
        constexpr uint32_t kLineClocks = 2560u;
        const uint32_t magh = static_cast<uint32_t>((display >> 23) & 0xFu);
        const uint32_t width = static_cast<uint32_t>((display >> 32) & 0xFFFu) + 1u;
        if (magh == 0u && width <= kLineClocks / 2u)
        {
            const uint32_t clocksPerPixel = std::max(1u, std::min(16u, kLineClocks / width));
            const uint64_t dw = static_cast<uint64_t>(width * clocksPerPixel - 1u);
            display &= ~((0xFull << 23) | (0xFFFull << 32));
            display |= (static_cast<uint64_t>(clocksPerPixel - 1u) << 23) | (dw << 32);
        }
        const bool fieldMode = (smode2 & 3u) == 3u;
        const uint32_t height = static_cast<uint32_t>((display >> 44) & 0x7FFu) + 1u;
        if (fieldMode && height <= 256u)
        {
            display &= ~(0x7FFull << 44);
            display |= static_cast<uint64_t>(height * 2u - 1u) << 44;
        }
        return display;
    }

    class Pcsx2BridgeRenderer final : public GSGpuRenderer
    {
    public:
        explicit Pcsx2BridgeRenderer(const GSGpuOptions &options) : m_options(options) {}
        ~Pcsx2BridgeRenderer() override { shutdown(); }

        bool start(std::string &whyNot)
        {
            std::string path;
            if (!loadApi(m_api, path))
            {
                whyNot = "cannot load " + path;
                return false;
            }
            if (m_api.version() != kAbi)
            {
                whyNot = "PCSX2 bridge ABI " + std::to_string(m_api.version()) + ", expected 5";
                return false;
            }
            prepareEnvironment();
            m_thread = std::thread([this] { threadMain(); });
            // direct present: PCSX2's device needs the game window, which is made after the renderer, so this doesn't
            // wait for it (the bridge's thread waits for the window, then creates; GIF work queues up meanwhile)
            if (tek_direct::wanted())
            {
                std::fprintf(stderr, "[direct] direct present wanted: the PCSX2 device starts once the window is made\n");
                return true;
            }
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [&] { return m_started || m_failed; });
            if (m_failed)
            {
                whyNot = m_error;
                lock.unlock();
                shutdown();
                return false;
            }
            return true;
        }

        const char *deviceName() const override { return m_deviceName.c_str(); }

        // ---- producer (game / GS threads) ----
        void gif(uint8_t path, const uint8_t *data, uint32_t bytes) override
        {
            bytes &= ~15u;
            if (bytes == 0u)
                return;
            if (batching())
            {
                // TeKComps (performance): packets of the same path go into one reusable buffer that is handed to the
                // PCSX2 thread at 128 KB, or before anything else is queued (a present, a reset, a readback). One Job
                // per packet cost a heap allocation, a copy into a new vector and a thread wake-up each: ~25% of the
                // chain worker in a Crackhouse profile. TEK_PCSX2_BATCH=0: the old way.
                const uint8_t submitPath = path ? path : 1u;
                std::unique_lock<std::mutex> lock(m_mutex);
                // (Dec 7, TeK fix 3) one batch holds packets of every path, each after a 16-byte header (path, size):
                // Chop Shop part 2 switches path every few KB and each switch closed the batch (115,000 jobs of 3.4 KB
                // a second at 3x, the PCSX2 thread busy with the queue instead of drawing). TEK_PCSX2_MULTIPATH=0: a
                // batch per path as before.
                const bool multi = multipath();
                if (m_staging && !multi && m_stageJob.path != submitPath)
                    flushStageLocked(lock);
                if (!m_staging)
                {
                    m_stageJob = Job{};
                    m_stageJob.kind = multi ? Job::GifMulti : Job::Gif;
                    m_stageJob.path = submitPath;
                    if (!m_freeBuffers.empty())
                    {
                        m_stageJob.data = std::move(m_freeBuffers.back());
                        m_freeBuffers.pop_back();
                        m_stageJob.data.clear();
                    }
                    m_stageJob.data.reserve(kStageBytes + 4096u);
                    m_staging = true;
                }
                if (multi)
                {
                    uint8_t header[16] = {};
                    header[0] = submitPath;
                    std::memcpy(header + 4, &bytes, 4);
                    m_stageJob.data.insert(m_stageJob.data.end(), header, header + 16);
                }
                m_stageJob.data.insert(m_stageJob.data.end(), data, data + bytes); // (within its reserve: one copy)
                if (m_stageJob.data.size() >= kStageBytes)
                    flushStageLocked(lock);
                return;
            }
            Job job;
            job.kind = Job::Gif;
            job.path = path;
            job.data.assign(data, data + bytes);
            push(std::move(job));
        }

        void reg(uint8_t addr, uint64_t value) override
        {
            // a register write outside a GIF packet: sent as a one-qword A+D packet so PCSX2 sees it in order
            uint8_t packet[32] = {};
            const uint64_t tag = 1ull | (1ull << 15) | (1ull << 60); // NLOOP 1, EOP, PACKED, NREG 1
            const uint64_t regs = 0xEull;                             // A+D
            std::memcpy(packet, &tag, 8);
            std::memcpy(packet + 8, &regs, 8);
            std::memcpy(packet + 16, &value, 8);
            const uint64_t a = addr;
            std::memcpy(packet + 24, &a, 8);
            gif(0u, packet, 32u);
        }

        void reset() override
        {
            Job job;
            job.kind = Job::Reset;
            push(std::move(job));
        }

        void present(const uint64_t (&privRegs)[kPrivRegCount], uint64_t vsyncTick, bool flip) override
        {
            Job job;
            job.kind = Job::Present;
            std::memcpy(job.regs, privRegs, sizeof(job.regs));
            job.tick = vsyncTick;
            job.flip = flip;
            m_presentsIssued.fetch_add(1u, std::memory_order_relaxed);
            push(std::move(job));
        }

        void kick() override {}

        void snapshotVram(std::vector<uint8_t> &out) override
        {
            out.assign(4u * 1024u * 1024u, 0u);
            Job job;
            job.kind = Job::Snapshot;
            job.out = &out;
            runSync(job);
        }

        uint32_t readTransfer(uint8_t *dst, uint32_t maxBytes) override
        {
            tek_gsread::note(tek_gsread::TrxDirRead, "bridge readTransfer(%u bytes)", maxBytes);
            Job job;
            job.kind = Job::ReadTransfer;
            job.dst = dst;
            job.bytes = maxBytes;
            runSync(job);
            return job.result;
        }

        bool waitPresentBacklog(uint32_t maxAhead, const std::atomic<bool> &stop) override
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_doneCv.wait(lock, [&] {
                return stop.load(std::memory_order_acquire) || m_stopping || m_failed ||
                       m_presentsIssued.load(std::memory_order_relaxed) - m_presentsDone.load(std::memory_order_relaxed) <= maxAhead;
            });
            return !stop.load(std::memory_order_acquire);
        }

        void wake() override { m_doneCv.notify_all(); }

        // ---- main thread ----
        const GSGpuFrame *takeFrame(uint64_t &lastSeq) override { return m_frames.take(lastSeq); }
        void setOutputSize(uint32_t, uint32_t) override {}
        void setSuperSampling(uint32_t) override {}
        void setHighResolution(bool) override {}
        void setFsr(bool) override {}
        void setSharpness(float) override {}

        GSGpuStatus status() const override
        {
            GSGpuStatus s;
            s.superSampling = m_scale;
            s.highResolution = true;
            s.pictureWidth = m_lastW.load(std::memory_order_relaxed);
            s.pictureHeight = m_lastH.load(std::memory_order_relaxed);
            return s;
        }

        void shutdown() override
        {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_stopping)
                    return;
                m_stopping = true;
            }
            m_cv.notify_all();
            m_doneCv.notify_all();
            if (m_thread.joinable())
                m_thread.join();
        }

    private:
        struct Job
        {
            enum Kind { Gif, Reset, Present, Snapshot, ReadTransfer, Still, GifMulti } kind = Gif;
            uint8_t path = 0;
            std::vector<uint8_t> data;
            uint64_t regs[kPrivRegCount] = {};
            uint64_t tick = 0;
            bool flip = false;
            std::vector<uint8_t> *out = nullptr;
            uint8_t *dst = nullptr;
            uint32_t bytes = 0;
            uint32_t result = 0;
            bool *done = nullptr;
        };

        void prepareEnvironment()
        {
            const std::string dir = exeDir();
            // 3x = 1920x1344 for a 640x448 game; each frame is copied back to the CPU, so higher costs real time
            uint32_t scale = 3u;
            if (const char *e = std::getenv("TEK_PCSX2_SCALE"); e && *e)
                scale = static_cast<uint32_t>(std::atoi(e));
            // TeKComps: FSR 4 in the Vulkan output picks the scale from its quality mode
            scale = static_cast<uint32_t>(tek_vkout::fsrRenderScale(static_cast<int>(scale)));
            m_scale = std::clamp<uint32_t>(scale, 2u, 8u); // full-frame mode needs 2x or more
            setEnvDefault("RRV_PCSX2_GS_FULL_SCALE", std::to_string(m_scale));
            // PCSX2 GameIndex SLUS-20864 (The Punisher): roundSprite 2 (fonts), recommended blending level 2
            setEnvDefault("RRV_PCSX2_GS_FULL_ROUND_SPRITE", "2");
            setEnvDefault("RRV_PCSX2_GS_BLENDING", "2");
            setEnvDefault("RRV_PCSX2_GS_ANISO", "16");
            setEnvDefault("RRV_PCSX2_GS_CACHE_DIR", dir + "shadercache");
            // TeKComps: textures-hd\ = the HD pack (redrawn fonts and HUD, with the PC key prompts); textures\ = TeK's
            // original pack, the game's own look with only the key prompts ([graphics] hd_textures = false,
            // TEK_HD_TEXTURES=0, or when textures-hd\ is missing). Older exes keep loading textures\ unchanged.
            const char *hd = std::getenv("TEK_HD_TEXTURES");
            std::error_code hdEc;
            const bool useHd = !(hd && hd[0] == '0') && std::filesystem::is_directory(dir + "textures-hd", hdEc);
            // textures-hud\ = only the HD fonts and HUD (39 pictures). The full pack's 4,588 level textures cost a lot
            // here: this game sends its textures again every frame, so PCSX2 re-makes the 4x pictures each time.
            // Measured Dec 7, 2026 (Crackhouse, copy mode): input lag 70 -> 221 ms, new pictures 60 -> 48 a second,
            // the GS worker 86% -> 92% busy. So the level textures are off unless [graphics] hd_level_textures = true
            // (TEK_HD_LEVEL_TEXTURES=1); without a textures-hud folder the full pack is used as before.
            const char *lv = std::getenv("TEK_HD_LEVEL_TEXTURES");
            const bool levelHd = !(lv && lv[0] == '0'); // on unless switched off (Dec 7 night, with the BC7 pack)
            const bool hudOnly = useHd && !levelHd && std::filesystem::is_directory(dir + "textures-hud", hdEc);
            // Dec 7 night (TeK fix 1): textures-hd-bc7\ = the same full pack made GPU-ready (BC7 .dds, made by
            // tools/hd-textures/make-bc7-pack.ps1; the fonts and HUD stay PNG): nothing is decoded during play and a
            // quarter of the bytes go to the GPU. Measured Dec 7 (Crackhouse, 3x, monitor 2 at 144 Hz): input lag
            // 231 -> 72 ms, 49 -> 60 pictures a second. Used for the level textures when it is there.
            const bool levelBc7 = useHd && !hudOnly && std::filesystem::is_directory(dir + "textures-hd-bc7", hdEc);
            const std::string pack = !useHd ? "textures" : hudOnly ? "textures-hud" : levelBc7 ? "textures-hd-bc7" : "textures-hd";
            setEnvDefault("RRV_PCSX2_GS_TEXTURES_DIR", dir + pack);
            setEnvDefault("RRV_PCSX2_GS_TEXTURE_SERIAL", "SLUS-20864");
            setEnvDefault("RRV_PCSX2_GS_TEXTURE_REPLACE", "1"); // our PC key prompts / font pack, if present
            std::error_code ec;
            std::filesystem::create_directories(dir + "shadercache", ec);
            std::fprintf(stderr, "[pcsx2gs] scale %ux, round sprite 2, blending 2, textures %s%s\\SLUS-20864\n", m_scale, dir.c_str(),
                         pack.c_str());
        }

        static bool batching()
        {
            static const bool on = [] { const char *e = std::getenv("TEK_PCSX2_BATCH"); return !(e && *e == '0'); }();
            return on;
        }
        static constexpr size_t kStageBytes = 128u << 10;
        static bool qfix()
        {
            static const bool on = [] { const char *e = std::getenv("TEK_PCSX2_QFIX"); return !(e && e[0] == '0'); }();
            return on;
        }
        static bool multipath()
        {
            static const bool on = [] { const char *e = std::getenv("TEK_PCSX2_MULTIPATH"); return !(e && e[0] == '0'); }();
            return on;
        }
        static bool qlog()
        {
            static const bool on = [] { const char *e = std::getenv("TEK_PCSX2Q_LOG"); return e && e[0] == '1'; }();
            return on;
        }

        // under m_mutex: queue a job (waits while 64 MB are queued: the producer stays near the graphics card)
        void pushLocked(Job &&job, std::unique_lock<std::mutex> &lock)
        {
            tek_framelog::Timer t("gs-full", 1.0);
            if (m_failed) // no PCSX2 device (direct present started without waiting and both creates failed): dropped
                return;
            // (Dec 7, TeK fix 3) the limit counts the memory the jobs hold, not only their data: every batch has a
            // 132 KB buffer, and a scene that changes GIF path often (Chop Shop part 2) sends batches of a few KB, so
            // 64 MB of data could be thousands of buffers (GBs): allocating, zeroing and freeing them slowed the PCSX2
            // thread further behind; the game dropped to 8-15 pictures a second at 3x and stayed there.
            // TEK_PCSX2_QFIX=0: the old limit (data only).
            m_roomCv.wait(lock, [&] {
                return m_stopping || m_failed || (qfix() ? m_queuedCapacity : m_queuedBytes) < (64u << 20);
            });
            m_queuedBytes += job.data.size();
            m_queuedCapacity += job.data.capacity();
            ++m_qJobs;
            m_qData += job.data.size();
            m_jobs.push_back(std::move(job));
            m_qMaxJobs = std::max<uint64_t>(m_qMaxJobs, m_jobs.size());
            m_qMaxCapacity = std::max<uint64_t>(m_qMaxCapacity, m_queuedCapacity);
        }

        // under m_mutex: the batched GIF data so far goes to the PCSX2 thread
        void flushStageLocked(std::unique_lock<std::mutex> &lock)
        {
            if (!m_staging)
                return;
            m_staging = false;
            Job job = std::move(m_stageJob);
            m_stageJob = Job{};
            if (job.data.empty())
                return;
            pushLocked(std::move(job), lock);
            m_cv.notify_one();
        }

        void push(Job &&job)
        {
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                flushStageLocked(lock); // the batched GIF data first: the bridge sees everything in order
                pushLocked(std::move(job), lock);
            }
            m_cv.notify_one();
        }

        void runSync(Job &job)
        {
            tek_framelog::Timer t("gs-sync", 1.0, static_cast<int64_t>(job.kind));
            bool done = false;
            job.done = &done;
            Job *ptr = &job;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                if (m_stopping || m_failed)
                    return;
                flushStageLocked(lock);
                m_syncJob = ptr;
            }
            m_cv.notify_one();
            std::unique_lock<std::mutex> lock(m_mutex);
            m_doneCv.wait(lock, [&] { return done || m_stopping || m_failed; });
        }

        void threadMain()
        {
            char error[512] = {};
            Config config{};
            config.struct_size = sizeof(config);
            config.gs_render_mode = kModeFullFrame;
            config.presentation_mode = kPresentCpuSnapshot;
            config.renderer_kind = kRendererD3D11;
            if (const char *k = std::getenv("TEK_PCSX2_RENDERER"))
            {
                if (std::strcmp(k, "vulkan") == 0)
                    config.renderer_kind = kRendererVulkan;
                else if (std::strcmp(k, "software") == 0)
                    config.renderer_kind = kRendererSoftware;
                else if (k[0] >= '0' && k[0] <= '9') // test: the bridge's renderer number as is (probing what it has)
                    config.renderer_kind = static_cast<uint32_t>(std::atoi(k));
            }
            Caps caps{};
            caps.struct_size = sizeof(caps);
            if (tek_direct::wanted())
            {
                // TeKComps: direct present onto the child window (tek_direct_present.cpp); any failure = copy mode
                void *hwnd = nullptr, *hinstance = nullptr;
                uint32_t w = 0, h = 0;
                if (!m_api.resize || !m_api.setOverlay)
                    std::fprintf(stderr, "[direct] this bridge lacks resize / set_overlay: copy mode\n");
                else if (!tek_direct::waitSurface(hwnd, hinstance, w, h, 30000u))
                    std::fprintf(stderr, "[direct] no window surface within 30 s: copy mode\n");
                else
                {
                    Config direct = config;
                    direct.presentation_mode = kPresentDirectGpu;
                    direct.surface.struct_size = sizeof(direct.surface);
                    direct.surface.kind = kSurfaceWin32;
                    direct.surface.flags = kSurfaceCallerOwnsHandles;
                    direct.surface.view = hwnd;
                    direct.surface.layer = hinstance;
                    direct.surface.w = w;
                    direct.surface.h = h;
                    direct.surface.scale = 1.0f;
                    m_bridge = m_api.create(&direct, &caps, error, sizeof(error));
                    if (m_bridge)
                    {
                        m_direct = true;
                        tek_direct::setActive(true);
                        // the child already has the picture's shape: PCSX2 fills it (set once from its overlay callback)
                        m_api.setOverlay(&Pcsx2BridgeRenderer::overlayFrame, this);
                        std::fprintf(stderr, "[direct] PCSX2 presents directly (%ux%u, capabilities 0x%x)\n", w, h, caps.capability_flags);
                    }
                    else
                        std::fprintf(stderr, "[direct] direct create failed (%s): copy mode\n", error);
                }
                if (!m_bridge)
                {
                    tek_direct::setFailed();
                    caps = Caps{};
                    caps.struct_size = sizeof(caps);
                    error[0] = 0;
                }
                tek_direct::setStillHandler([this] { requestStill(); });
            }
            if (!m_bridge)
                m_bridge = m_api.create(&config, &caps, error, sizeof(error));
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (!m_bridge)
                {
                    m_failed = true;
                    m_error = std::string("PCSX2 bridge create failed: ") + error;
                }
                else
                {
                    m_started = true;
                    m_deviceName = std::string("PCSX2 GS (") + (caps.renderer_name ? caps.renderer_name : "?") + ")";
                }
            }
            m_cv.notify_all();
            m_doneCv.notify_all();
            m_roomCv.notify_all();
            if (!m_bridge)
            {
                std::fprintf(stderr, "[pcsx2gs] %s\n", m_error.c_str());
                return;
            }
            std::fprintf(stderr, "[pcsx2gs] renderer: %s\n", m_deviceName.c_str());

            for (;;)
            {
                Job job;
                Job *sync = nullptr;
                {
                    std::unique_lock<std::mutex> lock(m_mutex);
                    m_cv.wait(lock, [&] { return m_stopping || m_syncJob || !m_jobs.empty(); });
                    if (m_stopping && m_jobs.empty())
                        break;
                    if (!m_jobs.empty())
                    {
                        job = std::move(m_jobs.front());
                        m_jobs.pop_front();
                        m_queuedBytes -= job.data.size();
                        m_queuedCapacity -= job.data.capacity();
                    }
                    else
                    {
                        sync = m_syncJob; // only after every earlier job: the bridge sees calls in order
                        m_syncJob = nullptr;
                    }
                }
                m_roomCv.notify_all();
                if (sync)
                {
                    runJob(*sync);
                    {
                        std::lock_guard<std::mutex> lock(m_mutex);
                        *sync->done = true;
                    }
                    m_doneCv.notify_all();
                    continue;
                }
                runJob(job);
                if ((job.kind == Job::Gif || job.kind == Job::GifMulti) && batching() && job.data.capacity() >= kStageBytes)
                {
                    // its buffer back for the next batch (no allocation per batch)
                    std::lock_guard<std::mutex> lock(m_mutex);
                    // (Dec 7) up to 512 buffers kept (64 MB): with 8, a full queue freed almost every buffer it ran
                    // (21% of this thread in free() in Chop Shop part 2) and the producer allocated new ones
                    const size_t keep = qfix() ? 512u : 8u;
                    if (m_freeBuffers.size() < keep && job.data.capacity() <= (8u << 20))
                        m_freeBuffers.push_back(std::move(job.data));
                    else
                        ++m_qFreed;
                }
                if (qlog())
                {
                    static auto last = std::chrono::steady_clock::now();
                    const auto now = std::chrono::steady_clock::now();
                    if (now - last >= std::chrono::seconds(1))
                    {
                        last = now;
                        std::lock_guard<std::mutex> lock(m_mutex);
                        std::fprintf(stderr, "[pcsx2q] jobs/s=%llu data/s=%.1fMB avg-job=%.1fKB max-queued-jobs=%llu max-held=%.1fMB freed/s=%llu pool=%zu (fix %s)\n",
                                     static_cast<unsigned long long>(m_qJobs), m_qData / 1048576.0,
                                     m_qJobs ? m_qData / 1024.0 / m_qJobs : 0.0, static_cast<unsigned long long>(m_qMaxJobs),
                                     m_qMaxCapacity / 1048576.0, static_cast<unsigned long long>(m_qFreed), m_freeBuffers.size(),
                                     qfix() ? "on" : "off");
                        m_qJobs = m_qData = m_qFreed = m_qMaxJobs = m_qMaxCapacity = 0u;
                    }
                }
                if (job.kind == Job::Present)
                {
                    {
                        std::lock_guard<std::mutex> lock(m_mutex); // no lost wake-up for waitPresentBacklog
                        m_presentsDone.fetch_add(1u, std::memory_order_relaxed);
                    }
                    m_doneCv.notify_all();
                }
            }
            if (m_direct && !m_overlayCleared)
                m_api.setOverlay(nullptr, nullptr);
            tek_direct::setStillHandler(nullptr);
            m_api.destroy(m_bridge);
            m_bridge = nullptr;
        }

        // A+D writes of BITBLTBUF / TRXPOS / TRXREG, kept for local-to-host reads
        void scanTransferRegs(const uint8_t *p, uint32_t bytes)
        {
            uint32_t off = 0u;
            while (off + 16u <= bytes)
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
                if (flg == 0u) // PACKED
                {
                    for (uint32_t l = 0; l < nloop && off + 16u <= bytes; ++l)
                        for (uint32_t r = 0; r < nreg && off + 16u <= bytes; ++r, off += 16u)
                        {
                            if (((hi >> (r * 4u)) & 0xFu) != 0xEu)
                                continue;
                            uint64_t value, addr;
                            std::memcpy(&value, p + off, 8);
                            std::memcpy(&addr, p + off + 8, 8);
                            switch (addr & 0xFFu)
                            {
                            case 0x50: m_bitbltbuf = value; break;
                            case 0x51: m_trxpos = value; break;
                            case 0x52: m_trxreg = value; break;
                            default: break;
                            }
                        }
                }
                else if (flg == 1u) // REGLIST: 64-bit values, padded to a qword
                {
                    const uint64_t words = static_cast<uint64_t>(nloop) * nreg;
                    off += static_cast<uint32_t>(((words + 1u) / 2u) * 16u);
                }
                else // IMAGE
                    off += nloop * 16u;
            }
        }

        void runJob(Job &job)
        {
            char error[256] = {};
            switch (job.kind)
            {
            case Job::Gif:
            {
                scanTransferRegs(job.data.data(), static_cast<uint32_t>(job.data.size()));
                // PCSX2 reads packed registers with aligned 16-byte loads: vector storage from operator new is
                // 16-byte aligned on x64, checked anyway
                const uint8_t *data = job.data.data();
                if ((reinterpret_cast<uintptr_t>(data) & 15u) != 0u)
                {
                    m_stage.resize(job.data.size() + 16u);
                    uint8_t *aligned = reinterpret_cast<uint8_t *>((reinterpret_cast<uintptr_t>(m_stage.data()) + 15u) & ~uintptr_t{15u});
                    std::memcpy(aligned, data, job.data.size());
                    data = aligned;
                }
                tek_framelog::Timer t("pcsx2-gif", 2.0, static_cast<int64_t>(job.data.size()));
                if (!m_api.submit(m_bridge, job.path ? job.path : 1u, data, static_cast<uint32_t>(job.data.size()), error, sizeof(error)) && logOn())
                    std::fprintf(stderr, "[pcsx2gs] submit failed: %s\n", error);
                break;
            }
            case Job::GifMulti:
            {
                // segments: a 16-byte header (path, size) then the packet; the data stays 16-byte aligned
                const uint8_t *base = job.data.data();
                const size_t total = job.data.size();
                size_t off = 0u;
                while (off + 16u <= total)
                {
                    const uint8_t segPath = base[off];
                    uint32_t len = 0u;
                    std::memcpy(&len, base + off + 4, 4);
                    off += 16u;
                    if (len == 0u || off + len > total)
                        break;
                    const uint8_t *seg = base + off;
                    off += len;
                    scanTransferRegs(seg, len);
                    if ((reinterpret_cast<uintptr_t>(seg) & 15u) != 0u)
                    {
                        m_stage.resize(len + 16u);
                        uint8_t *aligned = reinterpret_cast<uint8_t *>((reinterpret_cast<uintptr_t>(m_stage.data()) + 15u) & ~uintptr_t{15u});
                        std::memcpy(aligned, seg, len);
                        seg = aligned;
                    }
                    tek_framelog::Timer t("pcsx2-gif", 2.0, static_cast<int64_t>(len));
                    if (!m_api.submit(m_bridge, segPath, seg, len, error, sizeof(error)) && logOn())
                        std::fprintf(stderr, "[pcsx2gs] submit failed: %s\n", error);
                }
                break;
            }
            case Job::Reset:
                if (m_api.resetGs)
                    m_api.resetGs(m_bridge, error, sizeof(error));
                break;
            case Job::Present:
                presentNow(job);
                break;
            case Job::Still:
                if (m_direct)
                {
                    // the window shows this picture while the child is hidden (the F1 menu): the last one PCSX2 made
                    Frame frame{};
                    frame.struct_size = sizeof(frame);
                    const bool ok = m_api.snapshot(m_bridge, &frame, error, sizeof(error));
                    std::fprintf(stderr, "[direct] still picture %s (%ux%u)%s%s\n", ok ? "made" : "FAILED", frame.width, frame.height,
                                 error[0] ? ": " : "", error);
                    if (ok)
                        publishFrame(frame);
                }
                break;
            case Job::Snapshot:
                {
                tek_framelog::Timer t("pcsx2-snaplocal", 2.0);
                if (m_api.snapshotLocal && job.out)
                    m_api.snapshotLocal(m_bridge, job.out->data(), static_cast<uint32_t>(job.out->size()), error, sizeof(error));
                }
                break;
            case Job::ReadTransfer:
                {
                tek_framelog::Timer t("pcsx2-readlocal", 2.0, static_cast<int64_t>(job.bytes));
                job.result = 0u;
                if (m_api.readLocal && job.dst && job.bytes)
                {
                    if (m_api.readLocal(m_bridge, job.dst, job.bytes, m_bitbltbuf, m_trxpos, m_trxreg, error, sizeof(error)))
                        job.result = job.bytes;
                    else
                    {
                        tek_gsread::note(tek_gsread::TrxDirRead, "PCSX2 read_local_memory failed (%u bytes, BITBLTBUF 0x%llx TRXPOS 0x%llx TRXREG 0x%llx): %s",
                                         job.bytes, static_cast<unsigned long long>(m_bitbltbuf), static_cast<unsigned long long>(m_trxpos),
                                         static_cast<unsigned long long>(m_trxreg), error);
                        // (Dec 5: it refuses every read here, also PSMCT32 with clean TRXPOS / TRXREG, with or without
                        // TRXDIR sent first, 4 or 16 bytes; sceGsExecStoreImage falls back to a local-memory snapshot)
                    }
                }
                else
                    tek_gsread::note(tek_gsread::TrxDirRead, "PCSX2 readback not tried: read_local_memory %s, dst %p, %u bytes",
                                     m_api.readLocal ? "present" : "MISSING", static_cast<void *>(job.dst), job.bytes);
                }
                break;
            }
        }

        void presentNow(Job &job)
        {
            uint64_t *r = job.regs; // PMODE SMODE1 SMODE2 SRFSH SYNCH1 SYNCH2 SYNCV DISPFB1 DISPLAY1 DISPFB2 DISPLAY2 EXTBUF EXTDATA EXTWRITE BGCOLOR
            constexpr uint64_t kNtscSmode1 = 0x0000000740814504ull;
            // Killzone's fix for flicker-filter games: both read circuits on the same frame buffer, circuit 2 at most one
            // line lower/shorter -> PCSX2 can merge wrong frames. Read the same picture twice instead (the anti-blur result).
            static const bool keepFilter = [] { const char *e = std::getenv("TEK_FLICKER_FILTER"); return e && *e == '1'; }();
            if (!keepFilter && (r[0] & 3u) == 3u)
            {
                const uint64_t fb1 = r[7], fb2 = r[9];
                const uint64_t fbpMask = 0x1FFull | (0x3Full << 9) | (0x1Full << 15) | (0x7FFull << 32); // FBP FBW PSM DBX
                const int64_t dby1 = static_cast<int64_t>((fb1 >> 43) & 0x7FFu), dby2 = static_cast<int64_t>((fb2 >> 43) & 0x7FFu);
                const int64_t dh1 = static_cast<int64_t>((r[8] >> 44) & 0x7FFu), dh2 = static_cast<int64_t>((r[10] >> 44) & 0x7FFu);
                if ((fb1 & fbpMask) == (fb2 & fbpMask) && dby2 - dby1 >= 0 && dby2 - dby1 <= 1 && dh1 - dh2 >= 0 && dh1 - dh2 <= 1)
                {
                    r[9] = r[7];
                    r[10] = r[8];
                }
            }
            const uint64_t regs[kPrivCount] = {
                r[0], r[1] ? r[1] : kNtscSmode1, r[2], r[3], r[4], r[5], r[6], r[7], displayForCrtc(r[8], r[2]),
                r[9], displayForCrtc(r[10], r[2]), r[11], r[12], r[13], r[14],
                0ull /*CSR*/, 0xFF00ull /*IMR*/, 0ull /*BUSDIR*/, 0ull /*SIGLBLID*/};
            char error[256] = {};
            const uint64_t index = m_fieldIndex++;
            if (m_direct)
            {
                uint32_t w = 0, h = 0;
                if (tek_direct::takeResize(w, h))
                {
                    const bool ok = m_api.resize(m_bridge, w, h, 1.0f, error, sizeof(error));
                    std::fprintf(stderr, "[direct] resize to %ux%u %s%s\n", w, h, ok ? "ok" : "FAILED: ", ok ? "" : error);
                    error[0] = 0;
                }
            }
            bool vsyncOk;
            {
                tek_framelog::Timer t("pcsx2-vsync", 2.0, static_cast<int64_t>(job.tick), job.flip ? 1 : 0);
                vsyncOk = m_api.vsync(m_bridge, regs, index, static_cast<uint32_t>(job.tick & 1u), error, sizeof(error));
            }
            if (!vsyncOk)
            {
                if (logOn())
                    std::fprintf(stderr, "[pcsx2gs] vsync failed: %s\n", error);
                return;
            }
            if (m_direct)
            {
                // PCSX2 showed it: nothing comes back to the CPU
                tek_direct::notePresent();
                if (m_aspectSet.load(std::memory_order_acquire) && !m_overlayCleared)
                {
                    m_api.setOverlay(nullptr, nullptr); // its one job is done: no overlay work per frame
                    m_overlayCleared = true;
                }
                if (logOn() && (tek_direct::presents() % 300u) == 1u)
                    std::fprintf(stderr, "[direct] present %llu\n", static_cast<unsigned long long>(tek_direct::presents()));
                copyLocalMemoryIfWanted();
                return;
            }
            Frame frame{};
            frame.struct_size = sizeof(frame);
            bool snapOk;
            {
                tek_framelog::Timer t("pcsx2-snapshot", 2.0, static_cast<int64_t>(job.tick));
                snapOk = m_api.snapshot(m_bridge, &frame, error, sizeof(error));
            }
            if (!snapOk)
            {
                if (logOn() && error[0])
                    std::fprintf(stderr, "[pcsx2gs] snapshot failed: %s\n", error);
                return;
            }
            publishFrame(frame);
            if (logOn() && (m_seq % 300u) == 1u)
                std::fprintf(stderr, "[pcsx2gs] frame %llu %ux%u\n", static_cast<unsigned long long>(m_seq), frame.width, frame.height);
            copyLocalMemoryIfWanted();
        }

        // a picture from the bridge into the window's mailbox (copy mode: every frame; direct present: the still copy)
        void publishFrame(const Frame &frame)
        {
            GSGpuFrame &out = m_frames.writeSlot();
            out.seq = ++m_seq;
            out.shared = false;
            out.highResolution = true;
            if (!frame.rgba || frame.width == 0u || frame.height == 0u)
            {
                out.width = out.height = 0u;
                out.rgba.clear();
            }
            else
            {
                out.width = frame.width;
                out.height = frame.height;
                out.internalWidth = out.modeWidth = frame.width;
                out.internalHeight = out.modeHeight = frame.height;
                const size_t row = static_cast<size_t>(frame.width) * 4u;
                out.rgba.resize(row * frame.height);
                const size_t stride = frame.stride_bytes ? frame.stride_bytes : row;
                for (uint32_t y = 0; y < frame.height; ++y)
                    std::memcpy(out.rgba.data() + y * row, frame.rgba + y * stride, row);
                m_lastW.store(frame.width, std::memory_order_relaxed);
                m_lastH.store(frame.height, std::memory_order_relaxed);
            }
            m_frames.publish();
        }

        // direct present: the main thread wants a still copy of the last picture (queued in order after the GIF work)
        void requestStill()
        {
            Job job;
            job.kind = Job::Still;
            push(std::move(job));
        }

        // the bridge's overlay callback (on the PCSX2 thread, during vsync): PCSX2 fills the child window
        static void overlayFrame(void *context, const Ui *ui)
        {
            auto *self = static_cast<Pcsx2BridgeRenderer *>(context);
            if (!ui || self->m_aspectSet.load(std::memory_order_relaxed))
                return;
            const int ok = ui->set_aspect ? ui->set_aspect("stretch") : 0;
            std::fprintf(stderr, "[direct] PCSX2 picture shape: stretch to the child window %s\n", ok ? "ok" : "REFUSED");
            self->m_aspectSet.store(true, std::memory_order_release);
        }

        // TeKComps: after a present (the frame's drawing is done, here on the PCSX2 thread, so the game never waits), a
        // copy of GS local memory with the graphics card's targets written back, while the game asked for one in the
        // last ~2 seconds (withRecentLocalMemory). Double-buffered: the reader gets the last finished copy.
        void copyLocalMemoryIfWanted()
        {
            const uint64_t wanted = m_localWantedAt.load(std::memory_order_relaxed);
            if (!m_api.snapshotLocal || wanted == 0u || m_presentsIssued.load(std::memory_order_relaxed) - wanted > 120u)
                return;
            char error[256] = {};
            m_localBack.resize(4u * 1024u * 1024u);
            bool ok;
            {
                tek_framelog::Timer t("pcsx2-localcopy", 1.0);
                ok = m_api.snapshotLocal(m_bridge, m_localBack.data(), static_cast<uint32_t>(m_localBack.size()), error, sizeof(error));
            }
            if (!ok)
            {
                tek_gsread::note(tek_gsread::TrxDirRead, "PCSX2 local-memory copy failed: %s", error);
                return;
            }
            std::lock_guard<std::mutex> lock(m_localMutex);
            m_localFront.swap(m_localBack);
        }

    public:
        bool keepsLocalMemoryCopy() const override { return m_api.snapshotLocal != nullptr; }

        bool withRecentLocalMemory(const std::function<void(const uint8_t *, uint32_t)> &fn) override
        {
            m_localWantedAt.store(std::max<uint64_t>(1u, m_presentsIssued.load(std::memory_order_relaxed)), std::memory_order_relaxed);
            std::lock_guard<std::mutex> lock(m_localMutex);
            if (m_localFront.empty())
                return false;
            fn(m_localFront.data(), static_cast<uint32_t>(m_localFront.size()));
            return true;
        }

    private:
        std::mutex m_localMutex;
        std::vector<uint8_t> m_localFront, m_localBack;
        std::atomic<uint64_t> m_localWantedAt{0};

        GSGpuOptions m_options;
        Api m_api;
        Bridge *m_bridge = nullptr;
        std::string m_deviceName = "PCSX2 GS";
        std::string m_error;
        uint32_t m_scale = 4u;
        std::thread m_thread;
        std::mutex m_mutex;
        std::condition_variable m_cv, m_doneCv, m_roomCv;
        std::deque<Job> m_jobs;
        Job *m_syncJob = nullptr;
        size_t m_queuedBytes = 0u;
        size_t m_queuedCapacity = 0u; // (Dec 7) the memory the queued jobs hold (their buffers' sizes, not their data)
        // TEK_PCSX2Q_LOG=1: once a second the queue's numbers (jobs, data, memory held, buffers freed)
        uint64_t m_qJobs = 0u, m_qData = 0u, m_qFreed = 0u, m_qMaxJobs = 0u, m_qMaxCapacity = 0u;
        bool m_started = false, m_failed = false, m_stopping = false;
        std::atomic<uint64_t> m_presentsIssued{0}, m_presentsDone{0};
        std::atomic<uint32_t> m_lastW{0}, m_lastH{0};
        GSGpuFrameMailbox m_frames;
        Job m_stageJob;                              // batched GIF data (under m_mutex)
        bool m_staging = false;
        std::vector<std::vector<uint8_t>> m_freeBuffers; // batch buffers to reuse (under m_mutex)
        uint64_t m_seq = 0u, m_fieldIndex = 0u;
        uint64_t m_bitbltbuf = 0u, m_trxpos = 0u, m_trxreg = 0u;
        std::vector<uint8_t> m_stage;
        bool m_direct = false;          // PCSX2 presents into the child window (tek_direct_present.h)
        std::atomic<bool> m_aspectSet{false};
        bool m_overlayCleared = false;
    };
}

std::unique_ptr<GSGpuRenderer> makePcsx2BridgeRenderer(const GSGpuOptions &options, std::string &whyNot)
{
    auto renderer = std::make_unique<Pcsx2BridgeRenderer>(options);
    if (!renderer->start(whyNot))
        return nullptr;
    return renderer;
}

#else

std::unique_ptr<GSGpuRenderer> makePcsx2BridgeRenderer(const GSGpuOptions &, std::string &whyNot)
{
    whyNot = "the PCSX2 bridge is Windows-only here";
    return nullptr;
}

#endif
