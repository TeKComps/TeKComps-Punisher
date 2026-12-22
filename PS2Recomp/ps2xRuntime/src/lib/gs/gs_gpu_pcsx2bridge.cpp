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
#include "runtime/tek_lag_meter.h"
#include "runtime/ps2_pad_rumble.h"
#include "runtime/tek_vk_output.h"
#include "runtime/tek_pc_check.h"
#include "runtime/tek_version.h"

#if defined(_WIN32)

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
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

    // The largest screen's size in real pixels (EnumDisplaySettings does not depend on DPI awareness); 0x0 if unknown.
    void largestScreen(uint32_t &w, uint32_t &h)
    {
        w = h = 0u;
        DISPLAY_DEVICEA dev{};
        dev.cb = sizeof(dev);
        for (DWORD i = 0; EnumDisplayDevicesA(nullptr, i, &dev, 0); ++i, dev.cb = sizeof(dev))
        {
            if (!(dev.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP))
                continue;
            DEVMODEA mode{};
            mode.dmSize = sizeof(mode);
            if (EnumDisplaySettingsA(dev.DeviceName, ENUM_CURRENT_SETTINGS, &mode) &&
                static_cast<uint64_t>(mode.dmPelsWidth) * mode.dmPelsHeight > static_cast<uint64_t>(w) * h)
            {
                w = mode.dmPelsWidth;
                h = mode.dmPelsHeight;
            }
        }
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
            job.madeNs = tek_lag::nowNs();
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
            int64_t madeNs = 0; // the lag meter: when the game handed the picture over
            std::vector<uint8_t> *out = nullptr;
            uint8_t *dst = nullptr;
            uint32_t bytes = 0;
            uint32_t result = 0;
            bool *done = nullptr;
        };

        // v1.0.11 item 16 (Fable): the graphics driver turns each shader into card code when it is created and keeps that
        // on disk for this exe, so the first use of an effect in play hitches. Once per game version + driver + cache
        // size (warmed.txt), every shader of PCSX2's Direct3D 11 cache is created on a hidden device of our own, at
        // background priority, and let go. The cache files are read here, before PCSX2 opens them.
        static void shaderWarmStart(const std::string &cacheDir)
        {
            auto readAll = [](const std::string &path)
            {
                std::ifstream f(path, std::ios::binary);
                return std::vector<char>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            };
            std::vector<char> idx = readAll(cacheDir + "d3d_shaders_sm50.idx");
            if (idx.size() < 4 + 64)
                return;
            const tek_pc::Gpu &gpu = tek_pc::mainGpu();
            char stamp[256];
            std::snprintf(stamp, sizeof(stamp), "%s %04x:%04x %s %zu", tek_version::kVersion, gpu.vendor, gpu.device, gpu.driver.c_str(),
                          idx.size());
            {
                std::ifstream f(cacheDir + "warmed.txt");
                std::string had;
                std::getline(f, had);
                if (had == stamp)
                {
                    std::fprintf(stderr, "[shaders] already built for this card and driver\n");
                    return;
                }
            }
            std::vector<char> bin = readAll(cacheDir + "d3d_shaders_sm50.bin");
            const unsigned vendor = gpu.vendor, device = gpu.device;
            std::thread([idx = std::move(idx), bin = std::move(bin), cacheDir, stampText = std::string(stamp), vendor, device]()
            {
                SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
                const auto t0 = std::chrono::steady_clock::now();
                HMODULE d3d = LoadLibraryW(L"d3d11.dll"), dxgi = LoadLibraryW(L"dxgi.dll");
                using CreateDeviceFn = HRESULT(WINAPI *)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT,
                                                         ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
                using FactoryFn = HRESULT(WINAPI *)(REFIID, void **);
                auto create = d3d ? reinterpret_cast<CreateDeviceFn>(GetProcAddress(d3d, "D3D11CreateDevice")) : nullptr;
                auto factoryFn = dxgi ? reinterpret_cast<FactoryFn>(GetProcAddress(dxgi, "CreateDXGIFactory1")) : nullptr;
                IDXGIAdapter1 *adapter = nullptr;
                IDXGIFactory1 *factory = nullptr;
                if (factoryFn && SUCCEEDED(factoryFn(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory))))
                {
                    IDXGIAdapter1 *a = nullptr;
                    for (UINT i = 0; factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i)
                    {
                        DXGI_ADAPTER_DESC1 d{};
                        a->GetDesc1(&d);
                        if (!adapter && d.VendorId == vendor && d.DeviceId == device)
                            adapter = a; // the card PCSX2 draws on (tek_pc_check's main card)
                        else
                            a->Release();
                    }
                    factory->Release();
                }
                ID3D11Device *dev = nullptr;
                if (!create || FAILED(create(adapter, adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                             D3D11_SDK_VERSION, &dev, nullptr, nullptr)))
                {
                    std::fprintf(stderr, "[shaders] background building: no Direct3D 11 device\n");
                    if (adapter)
                        adapter->Release();
                    return;
                }
                int made = 0, failed = 0;
                for (size_t at = 4; at + 64 <= idx.size(); at += 64)
                {
                    uint32_t type = 0, offset = 0, size = 0;
                    std::memcpy(&type, &idx[at + 52], 4);
                    std::memcpy(&offset, &idx[at + 56], 4);
                    std::memcpy(&size, &idx[at + 60], 4);
                    if (static_cast<uint64_t>(offset) + size > bin.size() || size < 4 || std::memcmp(&bin[offset], "DXBC", 4) != 0)
                        continue;
                    HRESULT hr = E_FAIL;
                    if (type == 0)
                    {
                        ID3D11VertexShader *sh = nullptr;
                        hr = dev->CreateVertexShader(&bin[offset], size, nullptr, &sh);
                        if (sh) sh->Release();
                    }
                    else if (type == 1)
                    {
                        ID3D11PixelShader *sh = nullptr;
                        hr = dev->CreatePixelShader(&bin[offset], size, nullptr, &sh);
                        if (sh) sh->Release();
                    }
                    else if (type == 2)
                    {
                        ID3D11ComputeShader *sh = nullptr;
                        hr = dev->CreateComputeShader(&bin[offset], size, nullptr, &sh);
                        if (sh) sh->Release();
                    }
                    else
                        continue;
                    SUCCEEDED(hr) ? ++made : ++failed;
                    Sleep(1);
                }
                dev->Release();
                if (adapter)
                    adapter->Release();
                std::ofstream(cacheDir + "warmed.txt", std::ios::trunc) << stampText << "\n";
                std::fprintf(stderr, "[shaders] %d built in the background (%d failed) in %lld ms\n", made, failed,
                             static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count()));
            }).detach();
        }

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
            // Dec 9 (v1.0.5, lag at 6x+): copy mode brought the whole internal picture back to the CPU each frame
            // (6x = 3840x2682, 41 MB) only for the window to shrink it to the screen. The bridge's own size cap
            // (LOCAL_PATCHES.md, RRV_PCSX2_GS_SNAPSHOT_MAX; shape kept, 2:1 steps so no detail is skipped) now shrinks
            // it on the graphics card to the largest screen first. 1440p AMD, 6x: 32 -> 8 ms lag, every picture shown
            // (it was ~55/s). Below the screen size nothing changes. TEK_SNAPSHOT_FULL=1: the old full-size copy.
            if (const char *full = std::getenv("TEK_SNAPSHOT_FULL"); !(full && *full == '1'))
            {
                uint32_t sw = 0u, sh = 0u;
                largestScreen(sw, sh);
                if (sw >= 640u && sh >= 448u)
                {
                    setEnvDefault("RRV_PCSX2_GS_SNAPSHOT_MAX", std::to_string(sw) + "x" + std::to_string(sh));
                    std::fprintf(stderr, "[pcsx2gs] copy-back picture capped at %s (largest screen)\n",
                                 std::getenv("RRV_PCSX2_GS_SNAPSHOT_MAX"));
                }
            }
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
            // v1.0.5 (Dec 9 night): ~900 of TeK's HD pictures can't be made from the disc (PCSX2 saved them with
            // leftover video memory, or HUD sheets built while the game runs). Setup lists their names in
            // hd-later.txt; PCSX2 saves each one the first time the game shows it (dumps\), and when the game closes
            // hd-later.cmd upscales them the same way TeK's were made (ps2_runtime.cpp, tekHdLaterAfterExit).
            // TEK_HD_COLLECT=0 turns it off.
            if (useHd && std::filesystem::exists(dir + "hd-later.txt", hdEc))
            {
                const char *collect = std::getenv("TEK_HD_COLLECT");
                if (!(collect && *collect == '0'))
                {
                    setEnvDefault("RRV_PCSX2_GS_TEXTURE_DUMP", "1");
                    std::fprintf(stderr, "[pcsx2gs] saving the textures on the HD list the first time they show (hd-later.txt)\n");
                }
            }
            std::error_code ec;
            std::filesystem::create_directories(dir + "shadercache", ec);
            // v1.0.5 (Dec 9 night): PCSX2 keeps its compiled shaders in pcsx2-data\cache (its startup settings put the
            // cache there, over RRV_PCSX2_GS_CACHE_DIR, so shadercache\ stays empty). A new install had none: the first
            // start froze ~4 s and every new effect hitched the first time it showed (measured: 3991 ms, then 537 ms at
            // the intro; 18-77 ms on later starts). pcsx2-gs-bridge\shader-seed\ holds the DirectX and Vulkan shader
            // caches made while TeK played (PCSX2's own shaders compiled to DXBC / SPIR-V: the same on every graphics
            // card; never game data). Copied once per pair, only when that cache isn't there yet. TEK_SHADER_SEED=0: off.
            // v1.0.6 (Dec 10, NVIDIA "graphical glitches" reports): only on the graphics card + driver it was made on
            // (shader-seed\seed-gpu.txt: vendor, device, driver). Anywhere else it is not copied, and a cache that began
            // as the seed (its .bin still starts with the seed's bytes: PCSX2 only adds to it) is removed once, so
            // PCSX2 compiles its own for that card. Test: TEK_TEST_GPU.
            const std::string seedFrom = dir + "pcsx2-gs-bridge\\shader-seed\\", seedTo = dir + "pcsx2-data\\cache\\";
            // v1.0.11 item 16 (Fable): the seed is DXBC / SPIR-V, the compiler's output before any driver sees it, the same
            // on every card (an entry is found by its source + settings hash; a card needing another variant compiles
            // its own). Report 196897 had its NVIDIA glitches with the seed already off, so the v1.0.6 card + driver
            // test is gone (and nothing is removed any more). PCSX2 checks the cache version itself. Off:
            // TEK_SHADER_SEED=0 (Safe mode sets it).
            std::string seedWhy;
            if (tek_pc::mainGpu().vendor == 0)
                seedWhy = "unknown graphics card";
            if (!seedWhy.empty())
                std::fprintf(stderr, "[pcsx2gs] shader cache seed not used: %s\n", seedWhy.c_str());
            if (const char *seed = std::getenv("TEK_SHADER_SEED"); !(seed && *seed == '0') && seedWhy.empty())
            {
                const std::string &from = seedFrom, &to = seedTo;
                int copied = 0;
                for (const char *base : {"d3d_shaders_sm50", "vulkan_shaders"})
                {
                    const std::string idx = std::string(base) + ".idx", bin = std::string(base) + ".bin";
                    std::error_code sEc;
                    if (!std::filesystem::exists(from + idx, sEc) || !std::filesystem::exists(from + bin, sEc) ||
                        std::filesystem::exists(to + idx, sEc) || std::filesystem::exists(to + bin, sEc))
                        continue;
                    std::filesystem::create_directories(to, sEc);
                    if (std::filesystem::copy_file(from + bin, to + bin, sEc) && std::filesystem::copy_file(from + idx, to + idx, sEc))
                        ++copied;
                    else
                    {
                        std::filesystem::remove(to + bin, sEc);
                        std::filesystem::remove(to + idx, sEc);
                    }
                }
                if (copied)
                    std::fprintf(stderr, "[pcsx2gs] shader cache: started from the shipped one (%d of 2), no compiling on first play\n", copied);
            }
            // v1.0.11 item 16: the driver's own step (DXBC -> card code) done once in the background (Direct3D 11 only).
            // Measured Dec 15 on the 9070 XT (fresh cache, new exe name, alley scene): no seed 382 + 222 ms hitches, seed
            // worst 80 ms, seed + this worst 88 ms: no gain on AMD, so it is a test switch (TEK_SHADER_WARM=1) for a
            // card where the driver builds at creation (NVIDIA?), not on by default.
            {
                const char *r = std::getenv("TEK_PCSX2_RENDERER");
                const char *w = std::getenv("TEK_SHADER_WARM");
                if (!(r && *r && std::strcmp(r, "d3d11") != 0) && (w && *w == '1'))
                    shaderWarmStart(seedTo);
            }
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
                        m_createConfig = direct;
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
            {
                m_bridge = m_api.create(&config, &caps, error, sizeof(error));
                m_createConfig = config;
            }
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
            m_watchdog = std::thread([this] { watchdogMain(); });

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
                    beginCall(sync->kind);
                    runJob(*sync);
                    endCall();
                    {
                        std::lock_guard<std::mutex> lock(m_mutex);
                        *sync->done = true;
                    }
                    m_doneCv.notify_all();
                    continue;
                }
                beginCall(job.kind);
                runJob(job);
                endCall();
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
            m_watchStop.store(true, std::memory_order_release);
            if (m_watchdog.joinable())
                m_watchdog.join();
            if (m_direct && !m_overlayCleared && m_bridge)
                m_api.setOverlay(nullptr, nullptr);
            tek_direct::setStillHandler(nullptr);
            if (m_bridge)
                m_api.destroy(m_bridge);
            m_bridge = nullptr;
        }

        // A+D writes of BITBLTBUF / TRXPOS / TRXREG, kept for local-to-host reads
        void scanTransferRegs(uint8_t *p, uint32_t bytes)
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
                if ((lo >> 46) & 1u)
                    m_prim = static_cast<uint32_t>((lo >> 47) & 0x7FFu);
                if (flg == 0u) // PACKED
                {
                    if (nreg == 5u && (hi & 0xFFFFFu) == 0x53531u) // RGBAQ UV XYZ2 UV XYZ2
                        for (uint32_t l = 0; l < nloop && off + (l + 1u) * 80u <= bytes; ++l)
                            pictureEdge(p + off + l * 80u, bytes);
                    for (uint32_t l = 0; l < nloop && off + 16u <= bytes; ++l)
                        for (uint32_t r = 0; r < nreg && off + 16u <= bytes; ++r, off += 16u)
                        {
                            const uint32_t desc = static_cast<uint32_t>((hi >> (r * 4u)) & 0xFu);
                            if (desc == 4u || desc == 5u)
                                m_scanDrew = true;
                            if (desc == 0u)
                            {
                                std::memcpy(&m_prim, p + off, 4);
                                m_prim &= 0x7FFu;
                            }
                            if (desc == 6u)
                                std::memcpy(&m_tex0, p + off, 8);
                            if (desc == 8u)
                                std::memcpy(&m_clamp1, p + off, 8);
                            if (desc != 0xEu)
                                continue;
                            uint64_t value, addr;
                            std::memcpy(&value, p + off, 8);
                            std::memcpy(&addr, p + off + 8, 8);
                            switch (addr & 0xFFu)
                            {
                            case 0x04:
                            case 0x05: m_scanDrew = true; break;
                            case 0x08: m_clamp1 = value; break;
                            case 0x00: m_prim = static_cast<uint32_t>(value & 0x7FFu); break;
                            case 0x06: m_tex0 = value; break;
                            case 0x14: m_tex1 = value; break;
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
                    for (uint32_t r = 0; r < nreg && nloop; ++r)
                    {
                        const uint32_t desc = static_cast<uint32_t>((hi >> (r * 4u)) & 0xFu);
                        if (desc == 4u || desc == 5u)
                            m_scanDrew = true;
                        else if (desc == 8u && off + (static_cast<uint64_t>(nloop - 1u) * nreg + r + 1u) * 8u <= bytes)
                            std::memcpy(&m_clamp1, p + off + (static_cast<uint64_t>(nloop - 1u) * nreg + r) * 8u, 8);
                    }
                    off += static_cast<uint32_t>(((words + 1u) / 2u) * 16u);
                }
                else // IMAGE
                    off += nloop * 16u;
            }
        }

        // v1.0.12 item 1 (GitHub #5): thin vertical lines every 128 pixels in the movies. Bink draws a movie frame as
        // 128-wide tiles (TEX0 128 x 512, 32-bit, one sprite each, linear filter) with the texture set to REPEAT. At the
        // PS2's own size every sample is a texel's middle; drawn larger, the last column of a tile is mixed with the
        // tile's opposite edge. For such a tile the texture is clamped to the uploaded picture, and the game's own CLAMP_1
        // is put back right after the tile's sprite. TEK_MOVIE_CLAMP=0: as before.
        static bool movieTileSetup(const uint8_t *p, uint32_t bytes)
        {
            if (bytes != 96u) // GIFtag (4 x A+D): TEXFLUSH, TEX0_1, TEX1_1, MIPTBP1_1, then an empty tag
                return false;
            uint64_t q[12];
            std::memcpy(q, p, sizeof(q));
            return (q[0] & 0x7FFFu) == 4u && (q[1] & 0xFu) == 0xEu && q[3] == 0x3Fu && q[5] == 0x06u && q[7] == 0x14u && q[9] == 0x34u &&
                   ((q[4] >> 14) & 0x3Fu) == 2u && ((q[4] >> 20) & 0x3Fu) == 0u && // TBW 128, PSMCT32
                   ((q[4] >> 26) & 0xFu) == 7u && ((q[4] >> 30) & 0xFu) == 9u;     // 128 x 512
        }

        void submitClamp(uint8_t path, uint64_t value)
        {
            alignas(16) uint64_t packet[4] = {1ull | (1ull << 15) | (1ull << 60), 0xEull, value, 0x08ull};
            char error[256] = {};
            if (!m_api.submit(m_bridge, path ? path : 1u, reinterpret_cast<const uint8_t *>(packet), 32u, error, sizeof(error)) && logOn())
                std::fprintf(stderr, "[pcsx2gs] submit failed: %s\n", error);
        }

        // before a packet goes to PCSX2 (after scanTransferRegs read it)
        void movieClampBefore(uint8_t path, const uint8_t *p, uint32_t bytes)
        {
            static const bool on = [] { const char *e = std::getenv("TEK_MOVIE_CLAMP"); return !(e && *e == '0'); }();
            const uint32_t w = static_cast<uint32_t>(m_trxreg & 0xFFFu), h = static_cast<uint32_t>((m_trxreg >> 32) & 0xFFFu);
            if (!on || !movieTileSetup(p, bytes) || w != 128u || h < 16u || h > 512u)
                return;
            // REGION_CLAMP both ways: 0..127, 0..h-1
            submitClamp(path, 2ull | (2ull << 2) | (127ull << 14) | (static_cast<uint64_t>(h - 1u) << 34));
            m_movieClamped = true;
            if (!m_movieClampSaid)
            {
                m_movieClampSaid = true;
                std::fprintf(stderr, "[pcsx2gs] movie tiles (128 x %u): edges clamped (no lines between them)\n", h);
            }
        }

        // after it: the tile's sprite was drawn, the game's own setting goes back
        void movieClampAfter(uint8_t path)
        {
            if (m_movieClamped && m_scanDrew)
            {
                submitClamp(path, m_clamp1);
                m_movieClamped = false;
            }
        }

        // v1.0.12 item 6 (GitHub #5): a thin line at the right edge of the round crosshair. The game keeps each smoothed 2-D
        // picture in the top left corner of a larger texture (the crosshair: 28 x 28 in 32 x 32) and draws it as one
        // sprite (RGBAQ UV XYZ2 UV XYZ2). At the PS2's own size every sample is a texel's middle; drawn
        // larger, the last samples are mixed with the unused column (and row) after the picture. The picture's end moves
        // half a texel in: the last sample is then the last texel. Not the clamp setting (movieClampBefore): that is part
        // of how PCSX2 names a texture for the HD replacements. TEK_HUD_EDGE=0: as before.
        // p: one sprite's five registers (80 bytes), bytes: its whole packet (for the log)
        void pictureEdge(uint8_t *p, uint32_t bytes)
        {
            static const char *edge = std::getenv("TEK_HUD_EDGE");
            static const uint32_t fixed = edge && *edge ? static_cast<uint32_t>(std::atoi(edge)) & 63u : 8u;
            static const bool sweep = edge && *edge == 's'; // test: "s" steps 0, 4, 8 ... 60 (1/16 texel), 1.5 s each
            uint32_t in = fixed;
            if (sweep)
            {
                static const auto start = std::chrono::steady_clock::now();
                in = static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count() / 1500 % 16) * 4u;
                static uint32_t last = 99u;
                if (in != last)
                    std::fprintf(stderr, "[edgesweep] %u\n", last = in);
            }
            if (in == 0u || (m_prim & 0x317u) != 0x116u) // a sprite, textured, UV, context 1
                return;
            static const bool look = std::getenv("TEK_HUD_EDGE_LOG") != nullptr;
            static const bool roundSprite = [] { const char *e = std::getenv("RRV_PCSX2_GS_FULL_ROUND_SPRITE"); return e && *e == '2'; }();
            uint32_t end[2];
            std::memcpy(end, p + 48u, 8);
            if (look && end[0] == 448u && end[1] == 448u)
            {
                static uint32_t n = 0;
                if (n++ % 120u == 0u)
                    std::fprintf(stderr, "[edgelook] draw %u packet %u bytes tex0 %llx tex1 %llx\n", n, bytes,
                                 static_cast<unsigned long long>(m_tex0), static_cast<unsigned long long>(m_tex1));
            }
            if ((m_tex1 & 0x20u) == 0u) // MMAG: smoothed
                return;
            const uint32_t size[2] = {16u << ((m_tex0 >> 26) & 0xFu), 16u << ((m_tex0 >> 30) & 0xFu)};
            if (size[0] > 4096u || size[1] > 4096u) // over 256 texels: a copy of the whole screen, not a HUD picture
                return;
            for (uint32_t i = 0; i < 2u; ++i) // U, V
            {
                uint32_t from, to;
                std::memcpy(&from, p + 16u + i * 4u, 4);
                std::memcpy(&to, p + 48u + i * 4u, 4);
                if (from != 0u || to < 32u || (to & 15u) != 0u || to >= size[i]) // the whole texture: CLAMP already ends it there
                    continue;
                // RoundSprite 2 (prepareEnvironment) already takes these 8 off a picture drawn at about its own size or
                // larger: twice would lose a whole texel. In widescreen the HUD is squeezed sideways, PCSX2's test fails
                // for U only, and that is where the line was.
                uint16_t p0, p1;
                std::memcpy(&p0, p + 32u + i * 4u, 2);
                std::memcpy(&p1, p + 64u + i * 4u, 2);
                const int limit = static_cast<int>(p1) - static_cast<int>(p0) + 32; // PCSX2 does it up to this length
                if (roundSprite && !sweep && static_cast<int>(to) <= limit)
                    continue;
                uint32_t cut = in;
                if (const uint32_t over = static_cast<uint32_t>(static_cast<int>(to) - limit); roundSprite && !sweep && over <= in)
                    cut = over <= in / 2u ? over : over - 1u; // just past it: ours must not bring it back under for a second 8
                static int said = 0;
                if (said < 24 && ++said)
                    std::fprintf(stderr, "[pcsx2gs] 2-D picture edge: %c end %u of %u (1/16 texel), %u in\n", "UV"[i], to, size[i], cut);
                to -= cut;
                std::memcpy(p + 48u + i * 4u, &to, 4);
            }
        }

        void runJob(Job &job)
        {
            char error[256] = {};
            if (!m_bridge) // PCSX2's renderer could not be started again (restartRenderer): nothing to draw with
                return;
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
                    m_scanDrew = false;
                    scanTransferRegs(job.data.data() + (seg - base), len);
                    movieClampBefore(segPath, seg, len);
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
                    movieClampAfter(segPath);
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
            // TEK_TEST_GPU_LOST=<seconds>: once, that long after the first picture, act as if the graphics driver lost
            // the device (restart PCSX2's renderer), to test the recovery on a PC whose driver never does that
            // (several: "95,110")
            static const std::vector<double> s_testLostAt = [] {
                std::vector<double> at;
                if (const char *e = std::getenv("TEK_TEST_GPU_LOST"))
                    for (const char *c = e; *c;)
                    {
                        char *end = nullptr;
                        const double v = std::strtod(c, &end);
                        if (end == c)
                            break;
                        if (v > 0.0)
                            at.push_back(v);
                        c = (*end == ',') ? end + 1 : end;
                    }
                return at;
            }();
            if (!s_testLostAt.empty())
            {
                static const auto s_first = std::chrono::steady_clock::now();
                static size_t s_next = 0;
                if (s_next < s_testLostAt.size() &&
                    std::chrono::steady_clock::now() - s_first >= std::chrono::duration<double>(s_testLostAt[s_next]))
                {
                    ++s_next;
                    restartRenderer("test: TEK_TEST_GPU_LOST");
                    if (!m_bridge)
                        return;
                }
            }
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
                gpuTrouble("vsync", error, m_vsyncFails);
                return;
            }
            m_vsyncFails = 0u;
            // test (Dec 14): TEK_TEST_SLOW_PICTURE_MS=<ms> makes each picture that slow, as on a slow graphics card
            // (Radeon 890M report): the game then waits for the renderer and a newer picture is always queued
            static const int s_testSlowMs = [] { const char *e = std::getenv("TEK_TEST_SLOW_PICTURE_MS"); return e ? std::atoi(e) : 0; }();
            if (s_testSlowMs > 0)
                std::this_thread::sleep_for(std::chrono::milliseconds(s_testSlowMs));
            if (m_direct)
            {
                // PCSX2 showed it: nothing comes back to the CPU
                tek_direct::notePresent();
                m_published.fetch_add(1u, std::memory_order_relaxed);
                if (job.flip)
                    tek_lag::shown(job.madeNs, "direct");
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
            // Dec 9 (v1.0.4, TeK: "minimum lag"): a newer picture is already queued behind this one, so the window
            // would never show this one: no copy back to the CPU (at 4x+ that copy is what fell behind, and each
            // picture then waited behind two others: 13 -> 50 ms lag). TEK_SNAPSHOT_EVERY=1: copy every picture.
            static const bool s_everyPicture = [] { const char *e = std::getenv("TEK_SNAPSHOT_EVERY"); return e && *e == '1'; }();
            // Dec 14 (v1.0.10, Radeon 890M report: the screen froze for up to 25 s while the game ran on): when the
            // renderer is the slow side, a newer picture is ALWAYS queued, so every picture was skipped and the window
            // kept its last one. Now a picture is only skipped while one was copied in the last 50 ms: a fast PC
            // skips exactly as in v1.0.9, a starved one still shows about 20 pictures a second (Fable's review).
            const int64_t skipNow = tek_lag::nowNs();
            if (!s_everyPicture && job.flip && skipNow - m_lastCopyNs < 50'000'000LL &&
                m_presentsIssued.load(std::memory_order_relaxed) - m_presentsDone.load(std::memory_order_relaxed) > 1u)
            {
                ++m_snapshotsSkipped;
                ++m_skippedInARow;
                m_snapshotsSkippedShared.store(m_snapshotsSkipped, std::memory_order_relaxed);
                copyLocalMemoryIfWanted();
                return;
            }
            m_skippedInARow = 0;
            m_lastCopyNs = skipNow;
            if (logOn() && m_snapshotsSkipped && (m_seq % 600u) == 1u)
                std::fprintf(stderr, "[pcsx2gs] %llu older pictures not copied back (a newer one was queued)\n",
                             static_cast<unsigned long long>(m_snapshotsSkipped));
            Frame frame{};
            frame.struct_size = sizeof(frame);
            bool snapOk;
            {
                tek_framelog::Timer t("pcsx2-snapshot", 2.0, static_cast<int64_t>(job.tick));
                snapOk = m_api.snapshot(m_bridge, &frame, error, sizeof(error));
            }
            // tests: TEK_TEST_SNAPSHOT_FAIL=<s> = every copy-back fails from then on, until PCSX2's renderer is restarted
            // (the automatic recovery); TEK_TEST_GPU_HANG=<s> = this thread stops for 7 s once (the freeze watchdog)
            static const double s_failAt = [] { const char *e = std::getenv("TEK_TEST_SNAPSHOT_FAIL"); return e ? std::atof(e) : 0.0; }();
            static const double s_hangAt = [] { const char *e = std::getenv("TEK_TEST_GPU_HANG"); return e ? std::atof(e) : 0.0; }();
            if (s_failAt > 0.0 || s_hangAt > 0.0)
            {
                static const auto s_first = std::chrono::steady_clock::now();
                static bool s_hung = false;
                const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - s_first).count();
                if (s_failAt > 0.0 && t >= s_failAt && m_restarts == 0)
                {
                    snapOk = false;
                    std::snprintf(error, sizeof(error), "test: TEK_TEST_SNAPSHOT_FAIL");
                }
                if (s_hangAt > 0.0 && t >= s_hangAt && !s_hung)
                {
                    s_hung = true;
                    std::fprintf(stderr, "[test] TEK_TEST_GPU_HANG: the PCSX2 thread stops for 7 s%s", "\n");
                    std::this_thread::sleep_for(std::chrono::seconds(7));
                }
            }
            if (!snapOk)
            {
                gpuTrouble("picture copy-back", error, m_snapFails);
                return;
            }
            m_snapFails = 0u;
            publishFrame(frame, job.flip ? job.madeNs : 0);
            if (logOn() && (m_seq % 300u) == 1u)
                std::fprintf(stderr, "[pcsx2gs] frame %llu %ux%u\n", static_cast<unsigned long long>(m_seq), frame.width, frame.height);
            copyLocalMemoryIfWanted();
        }

        // a picture from the bridge into the window's mailbox (copy mode: every frame; direct present: the still copy)
        void publishFrame(const Frame &frame, int64_t madeNs = 0)
        {
            GSGpuFrame &out = m_frames.writeSlot();
            out.seq = ++m_seq;
            out.madeNs = madeNs;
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
            m_published.fetch_add(1u, std::memory_order_relaxed);
        }

        // direct present: the main thread wants a still copy of the last picture (queued in order after the GIF work)
        void requestStill()
        {
            Job job;
            job.kind = Job::Still;
            push(std::move(job));
        }

        // the bridge's overlay callback (on the PCSX2 thread, during vsync): PCSX2 fills the child window
        // Dec 9 (v1.0.4, player reports: "freezes at the first interrogation, vibration never stops", "crashes
        // constantly", both NVIDIA): when PCSX2 can't make or copy back a picture, the window kept the last one forever
        // while the game ran on, and the reason was logged only with TEK_PCSX2_LOG. Now: the first failures are always
        // logged, and 30 in a row (half a second; what a graphics driver that lost its device does) restart PCSX2's
        // renderer, up to 3 times a run. The game re-sends what it draws, so the picture comes back.
        void gpuTrouble(const char *what, const char *err, uint32_t &fails)
        {
            ++fails;
            if (fails <= 3u || (fails % 600u) == 0u)
                std::fprintf(stderr, "[pcsx2gs] %s failed (%u in a row): %s\n", what, fails, err && err[0] ? err : "no reason given");
            if (fails == 30u)
            {
                const std::string why = std::string(what) + " failed 30 times in a row: " + (err && err[0] ? err : "no reason given");
                restartRenderer(why.c_str());
            }
        }

        void restartRenderer(const char *why)
        {
            if (m_restarts >= 3)
            {
                if (m_restarts++ == 3)
                    std::fprintf(stderr, "[pcsx2gs] PCSX2's renderer was restarted 3 times already; not again (%s). "
                                         "Please report this log.\n", why);
                return;
            }
            ++m_restarts;
            std::fprintf(stderr, "[pcsx2gs] restarting PCSX2's renderer (%s), restart %d of 3\n", why, m_restarts);
            std::fflush(stderr);
            ps2_pad_rumble::stopAll();
            const auto t0 = std::chrono::steady_clock::now();
            if (m_direct && !m_overlayCleared)
                m_api.setOverlay(nullptr, nullptr);
            m_api.destroy(m_bridge);
            m_bridge = nullptr;
            if (m_createConfig.renderer_kind == kRendererVulkan)
            {
                // measured Dec 9 (AMD): PCSX2's Vulkan renderer started a second time in one run draws only black;
                // Direct3D 11 comes back right every time
                m_createConfig.renderer_kind = kRendererD3D11;
                std::fprintf(stderr, "[pcsx2gs] (Vulkan can't be started twice in one run: Direct3D 11 from now on)\n");
            }
            char error[512] = {};
            Caps caps{};
            caps.struct_size = sizeof(caps);
            m_bridge = m_api.create(&m_createConfig, &caps, error, sizeof(error));
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (!m_bridge)
            {
                std::fprintf(stderr, "[pcsx2gs] restart FAILED after %.0f ms: %s. Please report this log.\n", ms, error);
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_failed = true;
                    m_error = std::string("PCSX2 renderer restart failed: ") + error;
                }
                m_cv.notify_all();
                m_doneCv.notify_all();
                m_roomCv.notify_all();
                return;
            }
            if (m_direct)
            {
                m_aspectSet.store(false, std::memory_order_relaxed);
                m_overlayCleared = false;
                m_api.setOverlay(&Pcsx2BridgeRenderer::overlayFrame, this);
            }
            m_snapFails = m_vsyncFails = 0u;
            std::fprintf(stderr, "[pcsx2gs] PCSX2's renderer is running again (%s, %.0f ms)\n",
                         caps.renderer_name ? caps.renderer_name : "?", ms);
        }

        void beginCall(Job::Kind kind)
        {
            m_callKind.store(static_cast<int>(kind), std::memory_order_relaxed);
            m_callStartNs.store(tek_lag::nowNs(), std::memory_order_release);
        }
        void endCall() { m_callStartNs.store(0, std::memory_order_release); }

        // The freeze watchdog (Dec 9): writes to the log what is stuck when the picture stops, and stops the controller's
        // vibration (a frozen game left it running). Checks 4 times a second; costs nothing else.
        void watchdogMain()
        {
            static const char *const kKinds[] = {"draw data", "reset", "picture", "copy-back", "read-back", "still copy", "draw data"};
            int64_t stuckReported = 0;
            uint64_t lastPublished = m_published.load(std::memory_order_relaxed);
            uint64_t issuedAtPublish = m_presentsIssued.load(std::memory_order_relaxed);
            int64_t publishedAt = tek_lag::nowNs();
            uint64_t lastIssued = issuedAtPublish;
            int64_t issuedAt = publishedAt;
            bool noPictureReported = false, noGameReported = false;
            while (!m_watchStop.load(std::memory_order_acquire))
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                const int64_t now = tek_lag::nowNs();
                const int64_t start = m_callStartNs.load(std::memory_order_acquire);
                if (start && now - start > 5'000'000'000LL && start != stuckReported)
                {
                    stuckReported = start;
                    const int k = m_callKind.load(std::memory_order_relaxed);
                    std::fprintf(stderr, "[watchdog] PCSX2's renderer has been inside one %s call for %.0f s: the graphics "
                                         "driver is not answering. Please report this log.\n",
                                 (k >= 0 && k < 7) ? kKinds[k] : "?", (now - start) / 1e9);
                    std::fflush(stderr);
                    ps2_pad_rumble::stopAll();
                }
                const uint64_t published = m_published.load(std::memory_order_relaxed);
                const uint64_t issued = m_presentsIssued.load(std::memory_order_relaxed);
                if (published != lastPublished)
                {
                    if (noPictureReported)
                        std::fprintf(stderr, "[watchdog] pictures reach the screen again after %.1f s\n", (now - publishedAt) / 1e9);
                    noPictureReported = false;
                    lastPublished = published;
                    issuedAtPublish = issued;
                    publishedAt = now;
                }
                else if (!noPictureReported && now - publishedAt > 2'000'000'000LL && issued - issuedAtPublish >= 60u)
                {
                    noPictureReported = true;
                    std::fprintf(stderr, "[watchdog] the game made %llu pictures in %.1f s but none reached the screen "
                                         "(copy-backs failed in a row: %u, vsyncs failed in a row: %u, older pictures "
                                         "not copied so far: %llu)\n",
                                 static_cast<unsigned long long>(issued - issuedAtPublish), (now - publishedAt) / 1e9,
                                 m_snapFails, m_vsyncFails,
                                 static_cast<unsigned long long>(m_snapshotsSkippedShared.load(std::memory_order_relaxed)));
                    std::fflush(stderr);
                    ps2_pad_rumble::stopAll();
                }
                if (issued != lastIssued)
                {
                    if (noGameReported)
                        std::fprintf(stderr, "[watchdog] the game makes pictures again after %.1f s\n", (now - issuedAt) / 1e9);
                    noGameReported = false;
                    lastIssued = issued;
                    issuedAt = now;
                }
                else if (!noGameReported && issued != 0u && now - issuedAt > 5'000'000'000LL)
                {
                    // paused in the F1 menu, a long load, or the game itself stuck: the log says which by what follows
                    noGameReported = true;
                    std::fprintf(stderr, "[watchdog] no new game picture for 5 s (F1 menu, a long load, or the game is stuck)\n");
                    std::fflush(stderr);
                    ps2_pad_rumble::stopAll();
                }
            }
        }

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
        uint64_t m_snapshotsSkipped = 0; // the PCSX2 thread only
        uint32_t m_skippedInARow = 0;    // the PCSX2 thread only (Dec 14: skips since the last copy)
        int64_t m_lastCopyNs = 0;        // the PCSX2 thread only (Dec 14: no skip when the last copy is 50 ms old)
        std::atomic<uint64_t> m_snapshotsSkippedShared{0}; // the same count, for the watchdog thread
        // the device-lost recovery and the freeze watchdog (restartRenderer, watchdogMain)
        Config m_createConfig{};
        int m_restarts = 0;
        uint32_t m_snapFails = 0u, m_vsyncFails = 0u; // written on the PCSX2 thread; the watchdog only logs them
        std::atomic<uint64_t> m_published{0};
        std::atomic<int64_t> m_callStartNs{0};
        std::atomic<int> m_callKind{-1};
        std::atomic<bool> m_watchStop{false};
        std::thread m_watchdog;
        std::atomic<uint32_t> m_lastW{0}, m_lastH{0};
        GSGpuFrameMailbox m_frames;
        Job m_stageJob;                              // batched GIF data (under m_mutex)
        bool m_staging = false;
        std::vector<std::vector<uint8_t>> m_freeBuffers; // batch buffers to reuse (under m_mutex)
        uint64_t m_seq = 0u, m_fieldIndex = 0u;
        uint64_t m_bitbltbuf = 0u, m_trxpos = 0u, m_trxreg = 0u;
        uint64_t m_clamp1 = 0; // the game's CLAMP_1 (v1.0.12 item 1)
        uint32_t m_prim = 0; // the last PRIM (pictureEdge)
        uint64_t m_tex0 = 0, m_tex1 = 0; // the last TEX0_1 / TEX1_1 written (pictureEdge)
        bool m_scanDrew = false, m_movieClamped = false, m_movieClampSaid = false;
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
