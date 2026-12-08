// TeKComps input lag tool: watches what Windows shows on one screen (DXGI desktop duplication; read only, changes no
// setting) and writes, for every new screen picture, the time it reached the screen (QPC, the same clock the game's
// "[latency] input" lines use) and how much a part of the picture changed since the last one.
//   tek-latency.exe <seconds> <out.csv> [screen 0, or a Windows name such as DISPLAY2] [x0 x1 y0 y1 as % of the screen,
//   default 5 40 35 70]
// The part watched by default is the left middle: away from the Punisher (he stays in the middle when the view turns)
// and the HUD. analyze_latency.py pairs each input with the first picture that changed a lot after it.
// Build: tools\win-build\zig-cxx.cmd -O2 tek-latency.cpp -o tek-latency.exe -ld3d11 -ldxgi
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>

#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <vector>

template <typename T>
static void release(T *&p)
{
    if (p)
        p->Release();
    p = nullptr;
}

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: tek-latency <seconds> <out.csv> [screen] [x0 x1 y0 y1 %%]\n");
        return 2;
    }
    const double seconds = std::atof(argv[1]);
    const char *outPath = argv[2];
    const int screen = argc > 3 ? std::atoi(argv[3]) : 0;
    double rx0 = 5, rx1 = 40, ry0 = 35, ry1 = 70;
    if (argc > 7)
    {
        rx0 = std::atof(argv[4]);
        rx1 = std::atof(argv[5]);
        ry0 = std::atof(argv[6]);
        ry1 = std::atof(argv[7]);
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    ID3D11Device *dev = nullptr;
    ID3D11DeviceContext *ctx = nullptr;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx)))
    {
        std::fprintf(stderr, "no D3D11 device\n");
        return 1;
    }
    IDXGIDevice *dxgiDev = nullptr;
    IDXGIAdapter *adapter = nullptr;
    IDXGIOutput *output = nullptr;
    IDXGIOutput1 *output1 = nullptr;
    IDXGIOutputDuplication *dup = nullptr;
    dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void **>(&dxgiDev));
    dxgiDev->GetAdapter(&adapter);
    // (Dec 7) the screen may also be given by its Windows name, e.g. DISPLAY2 (DXGI's output order is not Windows'
    // monitor order): the output whose device name ends with it
    int index = screen;
    if (argc > 3 && (argv[3][0] < '0' || argv[3][0] > '9'))
    {
        index = -1;
        for (UINT i = 0; index < 0; ++i)
        {
            IDXGIOutput *o = nullptr;
            if (FAILED(adapter->EnumOutputs(i, &o)))
                break;
            DXGI_OUTPUT_DESC od;
            o->GetDesc(&od);
            char name[64] = {};
            WideCharToMultiByte(CP_ACP, 0, od.DeviceName, -1, name, sizeof(name), nullptr, nullptr);
            const size_t n = std::strlen(name), m = std::strlen(argv[3]);
            if (n >= m && _stricmp(name + n - m, argv[3]) == 0)
                index = static_cast<int>(i);
            o->Release();
        }
        if (index < 0)
        {
            std::fprintf(stderr, "screen %s not found on this graphics card\n", argv[3]);
            return 1;
        }
    }
    if (FAILED(adapter->EnumOutputs(static_cast<UINT>(index), &output)))
    {
        std::fprintf(stderr, "screen %d not found on this graphics card\n", index);
        return 1;
    }
    {
        DXGI_OUTPUT_DESC od;
        output->GetDesc(&od);
        char name[64] = {};
        WideCharToMultiByte(CP_ACP, 0, od.DeviceName, -1, name, sizeof(name), nullptr, nullptr);
        std::fprintf(stderr, "watching output %d: %s at %ld,%ld\n", index, name, od.DesktopCoordinates.left, od.DesktopCoordinates.top);
    }
    output->QueryInterface(__uuidof(IDXGIOutput1), reinterpret_cast<void **>(&output1));
    HRESULT hr = output1->DuplicateOutput(dev, &dup);
    if (FAILED(hr))
    {
        std::fprintf(stderr, "desktop duplication failed (0x%08lx)\n", static_cast<unsigned long>(hr));
        return 1;
    }
    DXGI_OUTDUPL_DESC dd;
    dup->GetDesc(&dd);
    const UINT W = dd.ModeDesc.Width, H = dd.ModeDesc.Height;
    const UINT x0 = static_cast<UINT>(W * rx0 / 100), x1 = static_cast<UINT>(W * rx1 / 100);
    const UINT y0 = static_cast<UINT>(H * ry0 / 100), y1 = static_cast<UINT>(H * ry1 / 100);
    const UINT bw = x1 - x0, bh = y1 - y0;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = bw;
    td.Height = bh;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *staging = nullptr;
    dev->CreateTexture2D(&td, nullptr, &staging);

    FILE *out = std::fopen(outPath, "w");
    if (!out)
        return 1;
    LARGE_INTEGER freq, start, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    std::fprintf(out, "# qpc_freq %lld screen %ux%u region %u-%u x %u-%u\nqpc,diff,luma\n", static_cast<long long>(freq.QuadPart), W, H,
                 x0, x1, y0, y1);
    std::vector<uint8_t> prev(static_cast<size_t>(bw / 4) * (bh / 4), 0), cur(prev.size());
    bool havePrev = false;
    long frames = 0;
    for (;;)
    {
        QueryPerformanceCounter(&now);
        if (static_cast<double>(now.QuadPart - start.QuadPart) / freq.QuadPart >= seconds)
            break;
        DXGI_OUTDUPL_FRAME_INFO fi;
        IDXGIResource *res = nullptr;
        hr = dup->AcquireNextFrame(100, &fi, &res);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT)
            continue;
        if (hr == DXGI_ERROR_ACCESS_LOST)
        {
            // a mode change / fullscreen switch: duplicate again
            release(dup);
            Sleep(50);
            if (FAILED(output1->DuplicateOutput(dev, &dup)))
                break;
            continue;
        }
        if (FAILED(hr))
            break;
        if (fi.LastPresentTime.QuadPart != 0)
        {
            ID3D11Texture2D *tex = nullptr;
            res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&tex));
            D3D11_BOX box{x0, y0, 0, x1, y1, 1};
            ctx->CopySubresourceRegion(staging, 0, 0, 0, 0, tex, 0, &box);
            D3D11_MAPPED_SUBRESOURCE m;
            if (SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m)))
            {
                uint64_t diff = 0, luma = 0;
                size_t i = 0;
                for (UINT y = 0; y + 4 <= bh; y += 4)
                {
                    const uint8_t *row = static_cast<const uint8_t *>(m.pData) + static_cast<size_t>(y) * m.RowPitch;
                    for (UINT x = 0; x + 4 <= bw; x += 4, ++i)
                    {
                        const uint8_t *p = row + x * 4;
                        const uint8_t g = static_cast<uint8_t>((p[2] * 77 + p[1] * 150 + p[0] * 29) >> 8);
                        cur[i] = g;
                        luma += g;
                        if (havePrev)
                            diff += static_cast<uint64_t>(g > prev[i] ? g - prev[i] : prev[i] - g);
                    }
                }
                ctx->Unmap(staging, 0);
                const size_t n = i ? i : 1;
                std::fprintf(out, "%lld,%.3f,%.2f\n", static_cast<long long>(fi.LastPresentTime.QuadPart), havePrev ? double(diff) / n : 0.0,
                             double(luma) / n);
                prev.swap(cur);
                havePrev = true;
                ++frames;
            }
            release(tex);
        }
        release(res);
        dup->ReleaseFrame();
    }
    std::fclose(out);
    std::printf("tek-latency: %ld screen pictures in %.0f s (%ux%u)\n", frames, seconds, W, H);
    release(staging);
    release(dup);
    release(output1);
    release(output);
    release(adapter);
    release(dxgiDev);
    release(ctx);
    release(dev);
    return 0;
}
