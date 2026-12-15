// TeKComps (Dec 6): the Vulkan output with AMD FSR 4, frame generation, Anti-Lag 2 and HDR (see
// include/runtime/tek_vk_output.h).
//
// Inputs FSR gets here, and their limits (measured and compared in the test report):
//   - color: the PCSX2 bridge's picture at its internal resolution (CPU copy, uploaded each new frame).
//   - motion vectors: ZERO by default. TEK_VK_MOTION=1 gives vectors from the game's camera turn (tek_cameraUpdate,
//     the rotation at camera object +0x24), but measured Dec 5 (TEK_VK_MVCHECK, Crackhouse, level turn 0.5 deg a
//     picture) they predict the next picture WORSE than zero motion (average error 2.3-3.5 against 1.5-2.5): the
//     camera orbits the Punisher, so he stays still on screen and near walls move only 35-60 % of the turn (parallax;
//     no depth buffer from the bridge to correct it). Frame generation uses its own optical flow.
//   - depth: none (a flat far plane), so FSR / frame generation cannot tell near from far.
//   - no jitter (PCSX2 renders without it), so FSR 4 upscales from one sample per pixel each frame.
// The Vulkan calls are loaded from vulkan-1.dll and the FSR API from fsr\amd_fidelityfx_loader_vk.dll at run time: a
// PC without them gets copy mode and a plain reason, never a crash.

#include "runtime/tek_vk_output.h"
#include "runtime/tek_live_settings.h"
#include "runtime/ps2_pad_rumble.h"
#include "runtime/tek_pc_check.h"
#include "runtime/ps2_host_settings.h"

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>

#include "FidelityFX/api/include/ffx_api.h"
#include "FidelityFX/api/include/vk/ffx_api_vk.h"
#include "FidelityFX/upscalers/include/ffx_upscale.h"
#include "FidelityFX/framegeneration/include/ffx_framegeneration.h"
#include "FidelityFX/framegeneration/include/vk/ffx_api_framegeneration_vk.h"

// raylib's PNG writer (raylib.h itself clashes with windows.h: Rectangle, CloseWindow, ShowCursor). Same layout as
// raylib's Image; C linkage goes by the name only.
struct TekRlImage
{
    void *data;
    int width, height, mipmaps, format;
};
extern "C" bool ExportImage(TekRlImage image, const char *fileName);
constexpr int kRlPixelFormatRgba8 = 7; // PIXELFORMAT_UNCOMPRESSED_R8G8B8A8

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tek_vkout
{
    // Dec 14 (v1.0.10): times a slow step; "announce" logs its start and end, otherwise only when over 0.5 s
    struct TekSlowStep
    {
        const char *what;
        bool announce;
        std::chrono::steady_clock::time_point t0;
        TekSlowStep(const char *w, bool a) : what(w), announce(a), t0(std::chrono::steady_clock::now())
        {
            if (announce)
                std::fprintf(stderr, "[vkout] %s: starting\n", what);
        }
        ~TekSlowStep()
        {
            static std::atomic<int> slowLogged{0};
            const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            if (announce)
                std::fprintf(stderr, "[vkout] %s: done in %lld ms\n", what, ms);
            else if (ms > 500 && slowLogged.fetch_add(1) < 50)
                std::fprintf(stderr, "[vkout] slow: %s took %lld ms\n", what, ms);
        }
    };

    namespace
    {
        // ---- switches ---------------------------------------------------------------------------------------------
        bool envOn(const char *n)
        {
            const char *v = std::getenv(n);
            return v && *v && *v != '0';
        }
        double envNum(const char *n, double fallback)
        {
            const char *v = std::getenv(n);
            return v && *v ? std::atof(v) : fallback;
        }

        // ---- Vulkan calls (loaded at run time) --------------------------------------------------------------------
#define TEK_VK_INSTANCE_FUNCS(X)                                                                                        \
    X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties)                                 \
    X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties) X(vkCreateDevice)                \
    X(vkGetDeviceProcAddr) X(vkEnumerateDeviceExtensionProperties) X(vkGetPhysicalDeviceFeatures2)                      \
    X(vkGetPhysicalDeviceFormatProperties) X(vkCreateWin32SurfaceKHR) X(vkDestroySurfaceKHR)                            \
    X(vkGetPhysicalDeviceSurfaceSupportKHR) X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)                                \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR) X(vkGetPhysicalDeviceSurfacePresentModesKHR)
#define TEK_VK_DEVICE_FUNCS(X)                                                                                          \
    X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkDeviceWaitIdle) X(vkCreateSwapchainKHR) X(vkDestroySwapchainKHR)         \
    X(vkGetSwapchainImagesKHR) X(vkAcquireNextImageKHR) X(vkQueuePresentKHR) X(vkQueueSubmit) X(vkCreateCommandPool)    \
    X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer)                   \
    X(vkResetCommandBuffer) X(vkCreateFence) X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences)                      \
    X(vkCreateSemaphore) X(vkDestroySemaphore) X(vkCreateImage) X(vkDestroyImage) X(vkCreateImageView)                  \
    X(vkDestroyImageView) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindImageMemory)      \
    X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkMapMemory)          \
    X(vkUnmapMemory) X(vkCmdPipelineBarrier) X(vkCmdCopyBufferToImage) X(vkCmdCopyImageToBuffer) X(vkCmdCopyImage) X(vkCmdBlitImage)     \
    X(vkCmdClearColorImage) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) X(vkCmdDispatch)      \
    X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreateComputePipelines) X(vkDestroyPipeline)                   \
    X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) X(vkCreateDescriptorSetLayout) X(vkDestroyDescriptorSetLayout) \
    X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets)          \
    X(vkCreateSampler) X(vkDestroySampler)

        PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr_ = nullptr;
        PFN_vkCreateInstance vkCreateInstance_ = nullptr;
#define TEK_DECLARE(name) PFN_##name name##_ = nullptr;
        TEK_VK_INSTANCE_FUNCS(TEK_DECLARE)
        TEK_VK_DEVICE_FUNCS(TEK_DECLARE)
#undef TEK_DECLARE
        PFN_vkAntiLagUpdateAMD vkAntiLagUpdateAMD_ = nullptr;
        PFN_vkSetHdrMetadataEXT vkSetHdrMetadataEXT_ = nullptr;

        // ---- shaderc (compiles our two compute shaders at start; shaderc_shared.dll ships with the PCSX2 bridge) ----
        struct Shaderc
        {
            HMODULE dll = nullptr;
            void *(*compilerInit)() = nullptr;
            void (*compilerRelease)(void *) = nullptr;
            void *(*compile)(void *, const char *, size_t, int, const char *, const char *, void *) = nullptr;
            int (*status)(void *) = nullptr;
            size_t (*length)(void *) = nullptr;
            const char *(*bytes)(void *) = nullptr;
            const char *(*message)(void *) = nullptr;
            void (*release)(void *) = nullptr;
        };

        // ---- the FSR API (loaded at run time) ----
        struct Ffx
        {
            HMODULE dll = nullptr;
            PfnFfxCreateContext create = nullptr;
            PfnFfxDestroyContext destroy = nullptr;
            PfnFfxConfigure configure = nullptr;
            PfnFfxQuery query = nullptr;
            PfnFfxDispatch dispatch = nullptr;
        };

        struct Image
        {
            VkImage image = VK_NULL_HANDLE;
            VkDeviceMemory memory = VK_NULL_HANDLE;
            VkImageView view = VK_NULL_HANDLE;
            VkImageCreateInfo info{};
            VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
        };
        struct Buffer
        {
            VkBuffer buffer = VK_NULL_HANDLE;
            VkDeviceMemory memory = VK_NULL_HANDLE;
            void *mapped = nullptr;
            VkDeviceSize size = 0;
        };

        constexpr int kFrames = 2; // frames in flight

        struct Camera
        {
            float rot[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
            float pos[3] = {0, 0, 0};
            float tanX = 0.41421f, tanY = 0.41421f;
            bool valid = false;
        };

        struct State
        {
            Options opt;
            std::string whyNot;
            std::string fsrWhy, fgWhy, alWhy, hdrWhy; // why each part is off (empty = on)
            std::string fsrVersion, fgVersion;
            bool fgPending = false; // frame generation starts on the first shown picture (the window has its final size then)
            // v1.0.11 item 15: AMD's shader building (17-20 s for frame generation, 3.6 s for FSR's first dispatch on the
            // first start of a new exe) runs on its own thread, so the window keeps answering. 0 not started, 1 running,
            // 2 done, 3 taken over. While it runs the window thread makes no AMD call at all.
            std::atomic<int> warm{0};
            std::thread warmThread;
            ffxContext warmFg = nullptr; // made by the worker, handed to frame generation
            uint32_t warmW = 0, warmH = 0, warmPicW = 0, warmPicH = 0;
            bool warmFgWanted = false;
            std::string warmWhy;
            bool active = false;

            HMODULE vulkanDll = nullptr;
            VkInstance instance = VK_NULL_HANDLE;
            VkPhysicalDevice gpu = VK_NULL_HANDLE;
            VkPhysicalDeviceMemoryProperties memProps{};
            VkDevice device = VK_NULL_HANDLE;
            uint32_t gfxFamily = UINT32_MAX, computeFamily = UINT32_MAX;
            VkQueue gfxQueue = VK_NULL_HANDLE;
            VkQueue fgQueues[3] = {}; // async compute, present, image acquire (frame generation)
            bool haveAntiLagExt = false, haveHdrMetadataExt = false, haveColorspaceExt = false;
            std::string gpuName;

            HWND parent = nullptr, child = nullptr;
            RECT placed{};
            bool shown = true;
            VkSurfaceKHR surface = VK_NULL_HANDLE;
            VkSwapchainKHR swapchain = VK_NULL_HANDLE;
            VkSwapchainCreateInfoKHR swapchainInfo{};
            VkFormat swapFormat = VK_FORMAT_B8G8R8A8_UNORM;
            bool swapHdr = false;
            std::vector<VkImage> swapImages;
            std::vector<VkImageLayout> swapLayouts;
            std::vector<VkSemaphore> renderDone; // one per swapchain image
            uint32_t swapW = 0, swapH = 0;
            bool needResize = false;
            // v1.0.11: the window covers the shape's area; the picture is this part of it (0-1 of the swapchain)
            float area[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            bool areaSet = false, sides = false;
            float pic[4] = {0.0f, 0.0f, 1.0f, 1.0f};
            uint32_t picX = 0, picY = 0, picW = 0, picH = 0;

            VkCommandPool pool = VK_NULL_HANDLE;
            VkCommandBuffer cmd[kFrames] = {};
            VkFence fence[kFrames] = {};
            VkSemaphore acquired[kFrames] = {};
            Buffer staging[kFrames];
            int frameIndex = 0;

            Image src, motion, depth, upscaled, out;
            Image small[4]; // v1.0.11: the picture at 640, 320, 160 and 80 wide, for the blurred sides
            Buffer shot;
            VkSampler linear = VK_NULL_HANDLE, nearest = VK_NULL_HANDLE;
            VkDescriptorSetLayout outLayout = VK_NULL_HANDLE, mvLayout = VK_NULL_HANDLE;
            VkPipelineLayout outPipeLayout = VK_NULL_HANDLE, mvPipeLayout = VK_NULL_HANDLE;
            VkPipeline outPipeSdr = VK_NULL_HANDLE, outPipeHdr = VK_NULL_HANDLE, mvPipe = VK_NULL_HANDLE;
            VkDescriptorPool descPool = VK_NULL_HANDLE;
            VkDescriptorSet outSet[kFrames] = {}, mvSet[kFrames] = {};

            // a new picture waiting to be shown
            bool pendingUpload = false;
            uint32_t srcW = 0, srcH = 0;
            bool haveUpscaled = false;

            Ffx ffx;
            ffxContext upscaler = nullptr, frameGen = nullptr, fgSwapchain = nullptr;
            uint32_t upMaxRenderW = 0, upMaxRenderH = 0, upMaxW = 0, upMaxH = 0;
            ffxQueryDescSwapchainReplacementFunctionsVK fgFuncs{};
            uint64_t fgFrameId = 0;
            bool fgEnabledNow = false;
            uint64_t antiLagFrame = 0;

            // camera (game thread -> window thread)
            std::mutex camMutex;
            Camera camNow, camShown; // newest; the one the last shown picture used
            Camera picCams[4];       // the newest camera at each new picture ([0] = the last one)
            Camera picCam;           // the camera of the picture waiting to be shown (picCams[lag])
            std::atomic<bool> cut{true};

            std::chrono::steady_clock::time_point lastPresent{};
            double frameMs = 16.7;
            std::atomic<int> shownPerSecond{0};
            int presentsThisSecond = 0;
            std::chrono::steady_clock::time_point secondStart = std::chrono::steady_clock::now();

            // test pictures (TEK_SHOT_DIR): the presented picture every TEK_SHOT_SECONDS, and generated ones
            const char *shotDir = nullptr;
            double shotEvery = 5.0;
            std::chrono::steady_clock::time_point lastShot{};
            int shotCount = 0;
            bool shotPending = false;
            int shotPendingFrame = -1;
        };

        std::atomic<int> g_cameraUpdates{0}; // setCamera calls (the check: camera updates per picture)

        State &S()
        {
            static State *s = new State(); // never destroyed (the window thread may still run at exit)
            return *s;
        }

        // ---- helpers ----------------------------------------------------------------------------------------------
        uint32_t findMemory(uint32_t bits, VkMemoryPropertyFlags want)
        {
            const auto &mp = S().memProps;
            for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
                if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want)
                    return i;
            return UINT32_MAX;
        }

        bool makeBuffer(Buffer &b, VkDeviceSize size, VkBufferUsageFlags usage)
        {
            State &s = S();
            VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bi.size = size;
            bi.usage = usage;
            if (vkCreateBuffer_(s.device, &bi, nullptr, &b.buffer) != VK_SUCCESS)
                return false;
            VkMemoryRequirements req;
            vkGetBufferMemoryRequirements_(s.device, b.buffer, &req);
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            ai.allocationSize = req.size;
            ai.memoryTypeIndex = findMemory(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                                                    VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
            if (ai.memoryTypeIndex == UINT32_MAX)
                ai.memoryTypeIndex = findMemory(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory_(s.device, &ai, nullptr, &b.memory) != VK_SUCCESS)
                return false;
            vkBindBufferMemory_(s.device, b.buffer, b.memory, 0);
            vkMapMemory_(s.device, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped);
            b.size = size;
            return true;
        }

        void freeBuffer(Buffer &b)
        {
            State &s = S();
            if (b.buffer)
                vkDestroyBuffer_(s.device, b.buffer, nullptr);
            if (b.memory)
                vkFreeMemory_(s.device, b.memory, nullptr);
            b = Buffer{};
        }

        bool makeImage(Image &im, uint32_t w, uint32_t h, VkFormat format, VkImageUsageFlags usage)
        {
            State &s = S();
            im.info = VkImageCreateInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            im.info.imageType = VK_IMAGE_TYPE_2D;
            im.info.format = format;
            im.info.extent = {w, h, 1};
            im.info.mipLevels = 1;
            im.info.arrayLayers = 1;
            im.info.samples = VK_SAMPLE_COUNT_1_BIT;
            im.info.tiling = VK_IMAGE_TILING_OPTIMAL;
            im.info.usage = usage;
            im.info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            if (vkCreateImage_(s.device, &im.info, nullptr, &im.image) != VK_SUCCESS)
                return false;
            VkMemoryRequirements req;
            vkGetImageMemoryRequirements_(s.device, im.image, &req);
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            ai.allocationSize = req.size;
            ai.memoryTypeIndex = findMemory(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory_(s.device, &ai, nullptr, &im.memory) != VK_SUCCESS)
                return false;
            vkBindImageMemory_(s.device, im.image, im.memory, 0);
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = im.image;
            vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vi.format = format;
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (vkCreateImageView_(s.device, &vi, nullptr, &im.view) != VK_SUCCESS)
                return false;
            im.layout = VK_IMAGE_LAYOUT_UNDEFINED;
            return true;
        }

        void freeImage(Image &im)
        {
            State &s = S();
            if (im.view)
                vkDestroyImageView_(s.device, im.view, nullptr);
            if (im.image)
                vkDestroyImage_(s.device, im.image, nullptr);
            if (im.memory)
                vkFreeMemory_(s.device, im.memory, nullptr);
            im = Image{};
        }

        // one barrier for one image (all-commands stages: a handful of barriers a frame, simplicity over precision)
        void barrier(VkCommandBuffer cb, VkImage image, VkImageLayout from, VkImageLayout to)
        {
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
            b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            b.oldLayout = from;
            b.newLayout = to;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier_(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        }
        void toLayout(VkCommandBuffer cb, Image &im, VkImageLayout to)
        {
            if (im.layout == to)
            {
                // a write before a read in the same layout still needs ordering
                barrier(cb, im.image, to, to);
                return;
            }
            barrier(cb, im.image, im.layout, to);
            im.layout = to;
        }

        FfxApiResource ffxRes(const Image &im, uint32_t state)
        {
            return ffxApiGetResourceVK(reinterpret_cast<void *>(im.image),
                                       ffxApiGetImageResourceDescriptionVK(im.image, im.info, 0), state);
        }

        void ffxMessage(uint32_t type, const wchar_t *message)
        {
            std::fprintf(stderr, "[vkout] FSR %s: %ls\n", type == FFX_API_MESSAGE_TYPE_ERROR ? "error" : "warning", message);
        }

        // ---- shaders ------------------------------------------------------------------------------------------------
        // The output pass: the picture (the PCSX2 frame or FSR's upscale) into the swapchain's size, with the picture
        // filters of copy mode (CRT lines, color help) and the HDR10 encode (sRGB -> linear -> BT.2020 -> PQ at the
        // paper-white brightness). BGR: written swapped, for a raw copy into a B8G8R8A8 swapchain image.
        const char *kOutShader = R"(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D src;
layout(binding = 1, OUTFORMAT) uniform writeonly image2D dst;
layout(binding = 2) uniform sampler2D small;
layout(push_constant) uniform P { vec2 dstSize; int mode; int hdr; float paperWhite; int bgr; float lines; float pad;
                                  vec2 picOff; vec2 picSize; int sides; float pad2; } pc;
vec3 daltonize(vec3 c, int m)
{
    float L = 17.8824 * c.r + 43.5161 * c.g + 4.11935 * c.b;
    float M = 3.45565 * c.r + 27.1554 * c.g + 3.86714 * c.b;
    float S = 0.0299566 * c.r + 0.184309 * c.g + 1.46709 * c.b;
    if (m == 2) L = 2.02344 * M - 2.52581 * S;
    else if (m == 3) M = 0.494207 * L + 1.24827 * S;
    else S = -0.395913 * L + 0.801109 * M;
    vec3 seen = vec3(0.0809444479 * L - 0.130504409 * M + 0.116721066 * S,
                     -0.0102485335 * L + 0.0540193266 * M - 0.113614708 * S,
                     -0.000365296938 * L - 0.00412161469 * M + 0.693511405 * S);
    vec3 err = c - seen;
    return clamp(c + vec3(0.0, 0.7 * err.r + err.g, 0.7 * err.r + err.b), 0.0, 1.0);
}
vec3 toLinear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c)); }
vec3 pq(vec3 nits)
{
    vec3 y = clamp(nits / 10000.0, 0.0, 1.0);
    const float m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
    vec3 p = pow(y, vec3(m1));
    return pow((c1 + c2 * p) / (1.0 + c3 * p), vec3(m2));
}
void main()
{
    ivec2 xy = ivec2(gl_GlobalInvocationID.xy);
    if (xy.x >= int(pc.dstSize.x) || xy.y >= int(pc.dstSize.y)) return;
    vec2 at = vec2(xy) + 0.5 - pc.picOff;
    vec3 c;
    if (any(lessThan(at, vec2(0.0))) || any(greaterThanEqual(at, pc.picSize)))
    {
        // beside the picture: black, or the picture blurred and darkened, as wide as the area (top and bottom cut off)
        c = vec3(0.0);
        if (pc.sides != 0)
        {
            float coverH = pc.picSize.y * pc.dstSize.x / pc.picSize.x;
            vec2 cuv = vec2((float(xy.x) + 0.5) / pc.dstSize.x, 0.5 + (float(xy.y) + 0.5 - pc.dstSize.y * 0.5) / coverH);
            vec3 sum = vec3(0.0);
            float wsum = 0.0;
            vec2 texel = 1.0 / vec2(textureSize(small, 0));
            for (int j = -3; j <= 3; ++j)
                for (int i = -3; i <= 3; ++i)
                {
                    float w = exp(-0.18 * float(i * i + j * j));
                    sum += w * texture(small, clamp(cuv + vec2(float(i), float(j)) * texel * 1.5, 0.0, 1.0)).rgb;
                    wsum += w;
                }
            c = sum / wsum * 0.45;
        }
        if (pc.hdr != 0)
        {
            vec3 l = toLinear(c);
            vec3 w = mat3(0.6274, 0.0691, 0.0164, 0.3293, 0.9195, 0.0880, 0.0433, 0.0114, 0.8956) * l;
            c = pq(w * pc.paperWhite);
        }
        imageStore(dst, xy, vec4(pc.bgr != 0 ? c.bgr : c, 1.0));
        return;
    }
    vec2 uv = at / pc.picSize;
    c = texture(src, uv).rgb;
    if (pc.mode == 1)
    {
        float line = fract(uv.y * pc.lines);
        float scan = mix(0.62, 1.0, sin(line * 3.14159265));
        int column = xy.x % 3;
        vec3 mask = column == 0 ? vec3(1.0, 0.86, 0.86) : column == 1 ? vec3(0.86, 1.0, 0.86) : vec3(0.86, 0.86, 1.0);
        vec2 edge = uv * (1.0 - uv) * 4.0;
        float vignette = clamp(pow(edge.x * edge.y, 0.12), 0.0, 1.0);
        c = clamp(c * scan * mask * vignette * 1.22, 0.0, 1.0);
    }
    else if (pc.mode >= 2)
        c = daltonize(c, pc.mode);
    if (pc.hdr != 0)
    {
        vec3 l = toLinear(c);
        vec3 w = mat3(0.6274, 0.0691, 0.0164, 0.3293, 0.9195, 0.0880, 0.0433, 0.0114, 0.8956) * l; // BT.709 -> BT.2020
        c = pq(w * pc.paperWhite);
    }
    imageStore(dst, xy, vec4(pc.bgr != 0 ? c.bgr : c, 1.0));
}
)";

        // Motion vectors from the camera's turn between the last shown picture and this one (in UV units, pointing to
        // where each pixel was: FSR's convention). Rotation only: the view direction through each pixel, turned by the
        // change of the camera's rotation, projected again.
        const char *kMotionShader = R"(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0, rg16f) uniform writeonly image2D mv;
layout(push_constant) uniform P { vec4 r0; vec4 r1; vec4 r2; vec4 tans; vec2 size; vec2 signs; float on; } pc;
void main()
{
    ivec2 xy = ivec2(gl_GlobalInvocationID.xy);
    if (xy.x >= int(pc.size.x) || xy.y >= int(pc.size.y)) return;
    vec2 uv = (vec2(xy) + 0.5) / pc.size;
    if (pc.on == 0.0) { imageStore(mv, xy, vec4(0.0)); return; }
    vec3 d = vec3((uv.x * 2.0 - 1.0) * pc.tans.x * pc.signs.x, (uv.y * 2.0 - 1.0) * pc.tans.y * pc.signs.y, 1.0);
    vec3 p = vec3(dot(pc.r0.xyz, d), dot(pc.r1.xyz, d), dot(pc.r2.xyz, d));
    vec2 prev = uv;
    if (p.z > 1e-4)
        prev = vec2(p.x / (p.z * pc.tans.z) * pc.signs.x * 0.5 + 0.5, p.y / (p.z * pc.tans.w) * pc.signs.y * 0.5 + 0.5);
    imageStore(mv, xy, vec4(clamp(prev - uv, vec2(-1.0), vec2(1.0)), 0.0, 0.0));
}
)";

        std::vector<uint32_t> compileShader(Shaderc &sc, const std::string &source, const char *name, std::string &err)
        {
            void *compiler = sc.compilerInit();
            void *result = sc.compile(compiler, source.data(), source.size(), 2 /* compute */, name, "main", nullptr);
            std::vector<uint32_t> spv;
            if (sc.status(result) == 0)
            {
                spv.resize(sc.length(result) / 4);
                std::memcpy(spv.data(), sc.bytes(result), spv.size() * 4);
            }
            else
                err = sc.message(result) ? sc.message(result) : "unknown";
            sc.release(result);
            sc.compilerRelease(compiler);
            return spv;
        }

        VkPipeline makePipeline(const std::vector<uint32_t> &spv, VkPipelineLayout layout)
        {
            State &s = S();
            VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            mi.codeSize = spv.size() * 4;
            mi.pCode = spv.data();
            VkShaderModule module = VK_NULL_HANDLE;
            if (vkCreateShaderModule_(s.device, &mi, nullptr, &module) != VK_SUCCESS)
                return VK_NULL_HANDLE;
            VkComputePipelineCreateInfo pi{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            pi.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
            pi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
            pi.stage.module = module;
            pi.stage.pName = "main";
            pi.layout = layout;
            VkPipeline pipe = VK_NULL_HANDLE;
            vkCreateComputePipelines_(s.device, VK_NULL_HANDLE, 1, &pi, nullptr, &pipe);
            vkDestroyShaderModule_(s.device, module, nullptr);
            return pipe;
        }

        bool makePipelines(std::string &why)
        {
            State &s = S();
            Shaderc sc;
            const std::filesystem::path bridgeDir = std::filesystem::current_path() / "pcsx2-gs-bridge" / "shaderc_shared.dll";
            sc.dll = LoadLibraryExW(bridgeDir.wstring().c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
            if (!sc.dll)
                sc.dll = LoadLibraryW(L"shaderc_shared.dll");
            if (!sc.dll)
                return why = "shaderc_shared.dll not found (it comes with the PCSX2 bridge)", false;
            auto get = [&](const char *n) { return GetProcAddress(sc.dll, n); };
            sc.compilerInit = reinterpret_cast<decltype(sc.compilerInit)>(get("shaderc_compiler_initialize"));
            sc.compilerRelease = reinterpret_cast<decltype(sc.compilerRelease)>(get("shaderc_compiler_release"));
            sc.compile = reinterpret_cast<decltype(sc.compile)>(get("shaderc_compile_into_spv"));
            sc.status = reinterpret_cast<decltype(sc.status)>(get("shaderc_result_get_compilation_status"));
            sc.length = reinterpret_cast<decltype(sc.length)>(get("shaderc_result_get_length"));
            sc.bytes = reinterpret_cast<decltype(sc.bytes)>(get("shaderc_result_get_bytes"));
            sc.message = reinterpret_cast<decltype(sc.message)>(get("shaderc_result_get_error_message"));
            sc.release = reinterpret_cast<decltype(sc.release)>(get("shaderc_result_release"));
            if (!sc.compilerInit || !sc.compile || !sc.status || !sc.length || !sc.bytes || !sc.release || !sc.compilerRelease)
                return why = "shaderc_shared.dll lacks the compile calls", false;

            std::string err;
            std::string outSrc = kOutShader;
            const size_t at = outSrc.find("OUTFORMAT");
            std::string sdrSrc = outSrc, hdrSrc = outSrc;
            sdrSrc.replace(at, 9, "rgba8");
            hdrSrc.replace(at, 9, "rgb10_a2");
            const auto sdr = compileShader(sc, sdrSrc, "out_sdr.comp", err);
            const auto hdr = compileShader(sc, hdrSrc, "out_hdr.comp", err);
            const auto mv = compileShader(sc, kMotionShader, "motion.comp", err);
            if (sdr.empty() || hdr.empty() || mv.empty())
                return why = "shader compile failed: " + err, false;

            // layouts
            VkDescriptorSetLayoutBinding ob[3] = {};
            ob[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
            ob[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
            ob[2] = {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
            VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            li.bindingCount = 3;
            li.pBindings = ob;
            vkCreateDescriptorSetLayout_(s.device, &li, nullptr, &s.outLayout);
            VkDescriptorSetLayoutBinding mb = {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
            li.bindingCount = 1;
            li.pBindings = &mb;
            vkCreateDescriptorSetLayout_(s.device, &li, nullptr, &s.mvLayout);
            VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 96};
            VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            pl.setLayoutCount = 1;
            pl.pushConstantRangeCount = 1;
            pl.pPushConstantRanges = &pr;
            pl.pSetLayouts = &s.outLayout;
            vkCreatePipelineLayout_(s.device, &pl, nullptr, &s.outPipeLayout);
            pl.pSetLayouts = &s.mvLayout;
            vkCreatePipelineLayout_(s.device, &pl, nullptr, &s.mvPipeLayout);
            s.outPipeSdr = makePipeline(sdr, s.outPipeLayout);
            s.outPipeHdr = makePipeline(hdr, s.outPipeLayout);
            s.mvPipe = makePipeline(mv, s.mvPipeLayout);
            if (!s.outPipeSdr || !s.outPipeHdr || !s.mvPipe)
                return why = "compute pipelines failed", false;

            VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 8}};
            VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            dp.maxSets = 8;
            dp.poolSizeCount = 2;
            dp.pPoolSizes = sizes;
            vkCreateDescriptorPool_(s.device, &dp, nullptr, &s.descPool);
            for (int i = 0; i < kFrames; ++i)
            {
                VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
                ai.descriptorPool = s.descPool;
                ai.descriptorSetCount = 1;
                ai.pSetLayouts = &s.outLayout;
                vkAllocateDescriptorSets_(s.device, &ai, &s.outSet[i]);
                ai.pSetLayouts = &s.mvLayout;
                vkAllocateDescriptorSets_(s.device, &ai, &s.mvSet[i]);
            }
            VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            si.magFilter = si.minFilter = VK_FILTER_LINEAR;
            si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            vkCreateSampler_(s.device, &si, nullptr, &s.linear);
            si.magFilter = si.minFilter = VK_FILTER_NEAREST;
            vkCreateSampler_(s.device, &si, nullptr, &s.nearest);
            return true;
        }

        // ---- device ---------------------------------------------------------------------------------------------------
        bool hasExt(const std::vector<VkExtensionProperties> &list, const char *name)
        {
            for (const auto &e : list)
                if (std::strcmp(e.extensionName, name) == 0)
                    return true;
            return false;
        }

        bool makeDevice(std::string &why)
        {
            State &s = S();
            s.vulkanDll = LoadLibraryW(L"vulkan-1.dll");
            if (!s.vulkanDll)
                return why = "no Vulkan on this PC (vulkan-1.dll)", false;
            vkGetInstanceProcAddr_ = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(s.vulkanDll, "vkGetInstanceProcAddr"));
            vkCreateInstance_ = reinterpret_cast<PFN_vkCreateInstance>(vkGetInstanceProcAddr_(nullptr, "vkCreateInstance"));
            auto vkEnumerateInstanceExtensionProperties_ = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
                vkGetInstanceProcAddr_(nullptr, "vkEnumerateInstanceExtensionProperties"));
            uint32_t n = 0;
            vkEnumerateInstanceExtensionProperties_(nullptr, &n, nullptr);
            std::vector<VkExtensionProperties> iexts(n);
            vkEnumerateInstanceExtensionProperties_(nullptr, &n, iexts.data());
            std::vector<const char *> want = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
            if (hasExt(iexts, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME))
            {
                want.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
                s.haveColorspaceExt = true;
            }
            if (hasExt(iexts, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME))
                want.push_back(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
            VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
            app.pApplicationName = "TeKComps Punisher";
            app.pEngineName = "TeKComps engine 2";
            app.apiVersion = VK_API_VERSION_1_3;
            VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
            ici.pApplicationInfo = &app;
            ici.enabledExtensionCount = static_cast<uint32_t>(want.size());
            ici.ppEnabledExtensionNames = want.data();
            if (vkCreateInstance_(&ici, nullptr, &s.instance) != VK_SUCCESS)
                return why = "Vulkan 1.3 instance failed", false;
#define TEK_LOAD_I(name) name##_ = reinterpret_cast<PFN_##name>(vkGetInstanceProcAddr_(s.instance, #name));
            TEK_VK_INSTANCE_FUNCS(TEK_LOAD_I)
#undef TEK_LOAD_I

            // the graphics card: the first discrete one (the PCSX2 renderer's default), else the first
            vkEnumeratePhysicalDevices_(s.instance, &n, nullptr);
            std::vector<VkPhysicalDevice> gpus(n);
            vkEnumeratePhysicalDevices_(s.instance, &n, gpus.data());
            for (VkPhysicalDevice g : gpus)
            {
                VkPhysicalDeviceProperties p;
                vkGetPhysicalDeviceProperties_(g, &p);
                if (!s.gpu || p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
                {
                    s.gpu = g;
                    s.gpuName = p.deviceName;
                    if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
                        break;
                }
            }
            if (!s.gpu)
                return why = "no Vulkan graphics card", false;
            vkGetPhysicalDeviceMemoryProperties_(s.gpu, &s.memProps);

            // queues: graphics (the game queue), and three compute ones for frame generation (async compute, present,
            // image acquire), as AMD's sample does
            vkGetPhysicalDeviceQueueFamilyProperties_(s.gpu, &n, nullptr);
            std::vector<VkQueueFamilyProperties> fams(n);
            vkGetPhysicalDeviceQueueFamilyProperties_(s.gpu, &n, fams.data());
            for (uint32_t i = 0; i < n; ++i)
            {
                if (s.gfxFamily == UINT32_MAX && (fams[i].queueFlags & VK_QUEUE_GRAPHICS_BIT))
                    s.gfxFamily = i;
                if (s.computeFamily == UINT32_MAX && (fams[i].queueFlags & VK_QUEUE_COMPUTE_BIT) && !(fams[i].queueFlags & VK_QUEUE_GRAPHICS_BIT))
                    s.computeFamily = i;
            }
            if (s.gfxFamily == UINT32_MAX)
                return why = "no graphics queue", false;
            const uint32_t computeCount = s.computeFamily == UINT32_MAX ? 0u : std::min<uint32_t>(3u, fams[s.computeFamily].queueCount);

            uint32_t en = 0;
            vkEnumerateDeviceExtensionProperties_(s.gpu, nullptr, &en, nullptr);
            std::vector<VkExtensionProperties> dexts(en);
            vkEnumerateDeviceExtensionProperties_(s.gpu, nullptr, &en, dexts.data());
            std::vector<const char *> dwant = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
            void *chain = nullptr;
            // features: everything the card has (what FSR's shaders may need: 16-bit, int8, subgroup size control,
            // cooperative matrix, float8 ...), as AMD's sample turns on what it finds
            static VkPhysicalDeviceVulkan11Features f11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
            static VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
            static VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
            static VkPhysicalDeviceCooperativeMatrixFeaturesKHR fcm{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR};
            static VkPhysicalDeviceShaderFloat8FeaturesEXT ff8{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT};
            static VkPhysicalDeviceAntiLagFeaturesAMD fal{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ANTI_LAG_FEATURES_AMD};
            static VkPhysicalDeviceShaderImageAtomicInt64FeaturesEXT fia{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_IMAGE_ATOMIC_INT64_FEATURES_EXT};
            static VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR fcd{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR};
            static VkPhysicalDeviceShaderBfloat16FeaturesKHR fbf{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_BFLOAT16_FEATURES_KHR};
            auto link = [&](void *feature, VkBaseOutStructure *hdr) { hdr->pNext = static_cast<VkBaseOutStructure *>(chain); chain = feature; };
            link(&f11, reinterpret_cast<VkBaseOutStructure *>(&f11));
            link(&f12, reinterpret_cast<VkBaseOutStructure *>(&f12));
            link(&f13, reinterpret_cast<VkBaseOutStructure *>(&f13));
            auto optional = [&](const char *ext, void *feature)
            {
                if (!hasExt(dexts, ext))
                    return false;
                dwant.push_back(ext);
                if (feature)
                    link(feature, reinterpret_cast<VkBaseOutStructure *>(feature));
                return true;
            };
            optional(VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME, &fcm);
            optional(VK_EXT_SHADER_FLOAT8_EXTENSION_NAME, &ff8);
            optional(VK_KHR_SHADER_BFLOAT16_EXTENSION_NAME, &fbf);
            optional(VK_EXT_SHADER_IMAGE_ATOMIC_INT64_EXTENSION_NAME, &fia);
            optional(VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME, &fcd);
            s.haveAntiLagExt = optional(VK_AMD_ANTI_LAG_EXTENSION_NAME, &fal);
            s.haveHdrMetadataExt = optional(VK_EXT_HDR_METADATA_EXTENSION_NAME, nullptr);
            VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            f2.pNext = chain;
            vkGetPhysicalDeviceFeatures2_(s.gpu, &f2);
            f2.features.robustBufferAccess = VK_FALSE;
            s.haveAntiLagExt = s.haveAntiLagExt && fal.antiLag;

            const float prio[3] = {1.0f, 1.0f, 1.0f};
            VkDeviceQueueCreateInfo q[2] = {};
            q[0] = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
            q[0].queueFamilyIndex = s.gfxFamily;
            q[0].queueCount = 1;
            q[0].pQueuePriorities = prio;
            uint32_t qn = 1;
            if (computeCount > 0)
            {
                q[1] = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
                q[1].queueFamilyIndex = s.computeFamily;
                q[1].queueCount = computeCount;
                q[1].pQueuePriorities = prio;
                qn = 2;
            }
            VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
            dci.pNext = &f2;
            dci.queueCreateInfoCount = qn;
            dci.pQueueCreateInfos = q;
            dci.enabledExtensionCount = static_cast<uint32_t>(dwant.size());
            dci.ppEnabledExtensionNames = dwant.data();
            if (vkCreateDevice_(s.gpu, &dci, nullptr, &s.device) != VK_SUCCESS)
                return why = "Vulkan device failed", false;
#define TEK_LOAD_D(name) name##_ = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr_(s.device, #name));
            TEK_VK_DEVICE_FUNCS(TEK_LOAD_D)
#undef TEK_LOAD_D
            if (s.haveAntiLagExt)
                vkAntiLagUpdateAMD_ = reinterpret_cast<PFN_vkAntiLagUpdateAMD>(vkGetDeviceProcAddr_(s.device, "vkAntiLagUpdateAMD"));
            if (s.haveHdrMetadataExt)
                vkSetHdrMetadataEXT_ = reinterpret_cast<PFN_vkSetHdrMetadataEXT>(vkGetDeviceProcAddr_(s.device, "vkSetHdrMetadataEXT"));
            vkGetDeviceQueue_(s.device, s.gfxFamily, 0, &s.gfxQueue);
            for (uint32_t i = 0; i < 3; ++i)
                if (computeCount > 0)
                    vkGetDeviceQueue_(s.device, s.computeFamily, std::min(i, computeCount - 1u), &s.fgQueues[i]);
            std::fprintf(stderr, "[vkout] Vulkan on \"%s\": %u compute queue(s) for frame generation, anti-lag %s, cooperative matrix %s, float8 %s\n",
                         s.gpuName.c_str(), computeCount, s.haveAntiLagExt ? "yes" : "no", fcm.cooperativeMatrix ? "yes" : "no",
                         ff8.shaderFloat8 ? "yes" : "no");

            VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            cp.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            cp.queueFamilyIndex = s.gfxFamily;
            vkCreateCommandPool_(s.device, &cp, nullptr, &s.pool);
            VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            ca.commandPool = s.pool;
            ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            ca.commandBufferCount = kFrames;
            vkAllocateCommandBuffers_(s.device, &ca, s.cmd);
            for (int i = 0; i < kFrames; ++i)
            {
                VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
                fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
                vkCreateFence_(s.device, &fi, nullptr, &s.fence[i]);
                VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
                vkCreateSemaphore_(s.device, &si, nullptr, &s.acquired[i]);
            }
            return true;
        }

        // ---- the child window -------------------------------------------------------------------------------------
        LRESULT CALLBACK childProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
        {
            switch (msg)
            {
            case WM_NCHITTEST:
                return HTTRANSPARENT; // the mouse belongs to the game window
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT:
                ValidateRect(hwnd, nullptr);
                return 0;
            case WM_SETCURSOR:
                return FALSE;
            default:
                return DefWindowProcW(hwnd, msg, wp, lp);
            }
        }

        bool makeChild(HWND parent, std::string &why)
        {
            State &s = S();
            RECT client{};
            if (!parent || !GetClientRect(parent, &client))
                return why = "no game window", false;
            HINSTANCE instance = GetModuleHandleW(nullptr);
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.style = CS_OWNDC;
            wc.lpfnWndProc = childProc;
            wc.hInstance = instance;
            wc.lpszClassName = L"TeKCompsVkOutput";
            RegisterClassExW(&wc);
            SetWindowLongPtrW(parent, GWL_STYLE, GetWindowLongPtrW(parent, GWL_STYLE) | WS_CLIPCHILDREN);
            const int w = std::max<LONG>(1, client.right), h = std::max<LONG>(1, client.bottom);
            s.child = CreateWindowExW(WS_EX_NOPARENTNOTIFY, wc.lpszClassName, L"", WS_CHILD | WS_VISIBLE | WS_DISABLED | WS_CLIPSIBLINGS,
                                      0, 0, w, h, parent, nullptr, instance, nullptr);
            if (!s.child)
                return why = "child window failed", false;
            s.parent = parent;
            s.placed = RECT{0, 0, w, h};
            VkWin32SurfaceCreateInfoKHR si{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
            si.hinstance = instance;
            si.hwnd = s.child;
            if (vkCreateWin32SurfaceKHR_(s.instance, &si, nullptr, &s.surface) != VK_SUCCESS)
                return why = "Vulkan surface failed", false;
            VkBool32 ok = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR_(s.gpu, s.gfxFamily, s.surface, &ok);
            if (!ok)
                return why = "the graphics queue can't present to the window", false;
            return true;
        }

        // ---- the swapchain ----------------------------------------------------------------------------------------
        void destroySwapImagesState()
        {
            State &s = S();
            for (VkSemaphore sem : s.renderDone)
                vkDestroySemaphore_(s.device, sem, nullptr);
            s.renderDone.clear();
            s.swapImages.clear();
            s.swapLayouts.clear();
        }

        bool fetchSwapImages()
        {
            State &s = S();
            uint32_t n = 0;
            auto getImages = s.fgSwapchain ? s.fgFuncs.pOutGetSwapchainImagesKHR : vkGetSwapchainImagesKHR_;
            getImages(s.device, s.swapchain, &n, nullptr);
            s.swapImages.resize(n);
            getImages(s.device, s.swapchain, &n, s.swapImages.data());
            s.swapLayouts.assign(n, VK_IMAGE_LAYOUT_UNDEFINED);
            for (uint32_t i = 0; i < n; ++i)
            {
                VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
                VkSemaphore sem;
                vkCreateSemaphore_(s.device, &si, nullptr, &sem);
                s.renderDone.push_back(sem);
            }
            return n > 0;
        }

        bool makeSwapchain(uint32_t w, uint32_t h, std::string &why)
        {
            State &s = S();
            VkSurfaceCapabilitiesKHR caps;
            vkGetPhysicalDeviceSurfaceCapabilitiesKHR_(s.gpu, s.surface, &caps);
            uint32_t n = 0;
            vkGetPhysicalDeviceSurfaceFormatsKHR_(s.gpu, s.surface, &n, nullptr);
            std::vector<VkSurfaceFormatKHR> formats(n);
            vkGetPhysicalDeviceSurfaceFormatsKHR_(s.gpu, s.surface, &n, formats.data());
            VkSurfaceFormatKHR pick{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
            bool hdr = false, sdrFound = false;
            for (const auto &f : formats)
            {
                if (s.opt.hdr && f.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 && f.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT)
                    hdr = true;
                if (f.format == VK_FORMAT_B8G8R8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
                    sdrFound = true;
            }
            if (hdr)
                pick = {VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT};
            else if (!sdrFound && !formats.empty())
                pick = formats[0];
            if (s.opt.hdr && !hdr)
                s.hdrWhy = s.haveColorspaceExt ? "the screen doesn't offer HDR10 now (turn on \"Use HDR\" in Windows' display settings)"
                                               : "the Vulkan driver lacks VK_EXT_swapchain_colorspace";
            s.swapHdr = hdr;
            s.swapFormat = pick.format;

            uint32_t pn = 0;
            vkGetPhysicalDeviceSurfacePresentModesKHR_(s.gpu, s.surface, &pn, nullptr);
            std::vector<VkPresentModeKHR> modes(pn);
            vkGetPhysicalDeviceSurfacePresentModesKHR_(s.gpu, s.surface, &pn, modes.data());
            VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
            if (!s.opt.vsync)
                for (VkPresentModeKHR m : {VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR})
                    if (std::find(modes.begin(), modes.end(), m) != modes.end())
                    {
                        mode = m;
                        break;
                    }

            VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
            ci.surface = s.surface;
            ci.minImageCount = std::max(caps.minImageCount, 3u);
            if (caps.maxImageCount)
                ci.minImageCount = std::min(ci.minImageCount, caps.maxImageCount);
            ci.imageFormat = pick.format;
            ci.imageColorSpace = pick.colorSpace;
            ci.imageExtent = {std::clamp(w, caps.minImageExtent.width, std::max(caps.minImageExtent.width, caps.maxImageExtent.width)),
                              std::clamp(h, caps.minImageExtent.height, std::max(caps.minImageExtent.height, caps.maxImageExtent.height))};
            ci.imageArrayLayers = 1;
            ci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                            (caps.supportedUsageFlags & (VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT));
            ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
            ci.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
            ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
            ci.presentMode = mode;
            ci.clipped = VK_TRUE;
            ci.oldSwapchain = s.swapchain;
            s.swapchainInfo = ci;

            destroySwapImagesState();
            VkResult r;
            if (s.fgSwapchain)
                r = s.fgFuncs.pOutCreateSwapchainFFXAPI(s.device, &ci, nullptr, &s.swapchain, s.fgSwapchain);
            else
            {
                VkSwapchainKHR made = VK_NULL_HANDLE;
                r = vkCreateSwapchainKHR_(s.device, &ci, nullptr, &made);
                if (s.swapchain)
                    vkDestroySwapchainKHR_(s.device, s.swapchain, nullptr);
                s.swapchain = made;
            }
            if (r != VK_SUCCESS)
                return why = "swapchain failed (" + std::to_string(r) + ")", false;
            s.swapW = ci.imageExtent.width;
            s.swapH = ci.imageExtent.height;
            if (!fetchSwapImages())
                return why = "no swapchain images", false;
            if (s.swapHdr)
            {
                VkHdrMetadataEXT md{VK_STRUCTURE_TYPE_HDR_METADATA_EXT};
                md.displayPrimaryRed = {0.708f, 0.292f};
                md.displayPrimaryGreen = {0.170f, 0.797f};
                md.displayPrimaryBlue = {0.131f, 0.046f};
                md.whitePoint = {0.3127f, 0.3290f};
                md.maxLuminance = 1000.0f;
                md.minLuminance = 0.001f;
                md.maxContentLightLevel = static_cast<float>(s.opt.paperWhite);
                md.maxFrameAverageLightLevel = static_cast<float>(s.opt.paperWhite);
                auto setMd = s.fgSwapchain ? s.fgFuncs.pOutSetHdrMetadataEXT : vkSetHdrMetadataEXT_;
                if (setMd)
                    setMd(s.device, 1, &s.swapchain, &md);
            }
            // the output picture at the swapchain's size (written by the output pass, copied into the swapchain image)
            S().device ? (void)0 : (void)0;
            freeImage(s.out);
            if (!makeImage(s.out, s.swapW, s.swapH, s.swapHdr ? VK_FORMAT_A2B10G10R10_UNORM_PACK32 : VK_FORMAT_R8G8B8A8_UNORM,
                           VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT))
                return why = "output image failed", false;
            freeBuffer(s.shot);
            if (s.shotDir)
                makeBuffer(s.shot, static_cast<VkDeviceSize>(s.swapW) * s.swapH * 4u, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
            std::fprintf(stderr, "[vkout] swapchain %ux%u %s, %s, %zu images%s\n", s.swapW, s.swapH,
                         s.swapHdr ? "HDR10 (A2B10G10R10, ST.2084)" : "SDR (B8G8R8A8)",
                         mode == VK_PRESENT_MODE_FIFO_KHR ? "vsync" : mode == VK_PRESENT_MODE_IMMEDIATE_KHR ? "no vsync (immediate)" : "mailbox",
                         s.swapImages.size(), s.fgSwapchain ? ", frame generation swapchain" : "");
            return true;
        }

        // ---- FSR --------------------------------------------------------------------------------------------------
        bool loadFfx(std::string &why)
        {
            State &s = S();
            const std::filesystem::path dir = std::filesystem::current_path() / "fsr";
            s.ffx.dll = LoadLibraryExW((dir / "amd_fidelityfx_loader_vk.dll").wstring().c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
            if (!s.ffx.dll)
                return why = "fsr\\amd_fidelityfx_loader_vk.dll is missing", false;
            s.ffx.create = reinterpret_cast<PfnFfxCreateContext>(GetProcAddress(s.ffx.dll, "ffxCreateContext"));
            s.ffx.destroy = reinterpret_cast<PfnFfxDestroyContext>(GetProcAddress(s.ffx.dll, "ffxDestroyContext"));
            s.ffx.configure = reinterpret_cast<PfnFfxConfigure>(GetProcAddress(s.ffx.dll, "ffxConfigure"));
            s.ffx.query = reinterpret_cast<PfnFfxQuery>(GetProcAddress(s.ffx.dll, "ffxQuery"));
            s.ffx.dispatch = reinterpret_cast<PfnFfxDispatch>(GetProcAddress(s.ffx.dll, "ffxDispatch"));
            if (!s.ffx.create || !s.ffx.destroy || !s.ffx.configure || !s.ffx.query || !s.ffx.dispatch)
                return why = "the FSR loader lacks its calls", false;
            return true;
        }

        VkDeviceContext deviceContext()
        {
            State &s = S();
            return VkDeviceContext{s.device, s.gpu, vkGetDeviceProcAddr_};
        }

        // the versions the FSR runtime offers for an effect (the first is the one used)
        std::string versionsOf(uint64_t createType)
        {
            State &s = S();
            VkDeviceContext dc = deviceContext();
            ffxQueryDescGetVersions q{};
            q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
            q.createDescType = createType;
            q.device = &dc;
            uint64_t count = 0;
            q.outputCount = &count;
            if (s.ffx.query(nullptr, &q.header) != FFX_API_RETURN_OK || count == 0)
                return {};
            std::vector<uint64_t> ids(count);
            std::vector<const char *> names(count);
            q.versionIds = ids.data();
            q.versionNames = names.data();
            s.ffx.query(nullptr, &q.header);
            std::string all;
            for (uint64_t i = 0; i < count; ++i)
                all += (i ? ", " : "") + std::string(names[i] ? names[i] : "?");
            return all;
        }

        bool makeUpscaler(uint32_t renderW, uint32_t renderH, uint32_t outW, uint32_t outH, std::string &why)
        {
            State &s = S();
            if (s.upscaler && renderW <= s.upMaxRenderW && renderH <= s.upMaxRenderH && outW <= s.upMaxW && outH <= s.upMaxH)
                return true;
            if (s.upscaler)
            {
                vkDeviceWaitIdle_(s.device);
                s.ffx.destroy(&s.upscaler, nullptr);
                s.upscaler = nullptr;
            }
            ffxCreateBackendVKDesc backend{};
            backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
            backend.deviceContext = deviceContext();
            ffxCreateContextDescUpscale desc{};
            desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
            desc.header.pNext = &backend.header;
            desc.flags = 0;
            s.upMaxRenderW = std::max(renderW, s.upMaxRenderW);
            s.upMaxRenderH = std::max(renderH, s.upMaxRenderH);
            s.upMaxW = std::max({outW, s.upMaxW, s.upMaxRenderW});
            s.upMaxH = std::max({outH, s.upMaxH, s.upMaxRenderH});
            desc.maxRenderSize = {s.upMaxRenderW, s.upMaxRenderH};
            desc.maxUpscaleSize = {s.upMaxW, s.upMaxH};
            desc.fpMessage = ffxMessage;
            const ffxReturnCode_t r = s.ffx.create(&s.upscaler, &desc.header, nullptr);
            if (r != FFX_API_RETURN_OK)
            {
                s.upscaler = nullptr;
                return why = "FSR upscaler context failed (" + std::to_string(r) + ")", false;
            }
            std::fprintf(stderr, "[vkout] FSR upscaling ready: render up to %ux%u, output up to %ux%u\n", s.upMaxRenderW, s.upMaxRenderH,
                         s.upMaxW, s.upMaxH);
            return true;
        }

        bool makeFgContext(std::string &why);
        bool makeFgContextFor(ffxContext &out, uint32_t w, uint32_t h, VkFormat format, std::string &why);
        void dropFgContext()
        {
            State &s = S();
            if (!s.frameGen)
                return;
            ffxConfigureDescFrameGeneration cfg{};
            cfg.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
            cfg.swapChain = s.swapchain;
            cfg.frameGenerationEnabled = false;
            s.ffx.configure(&s.frameGen, &cfg.header);
            s.ffx.destroy(&s.frameGen, nullptr);
            s.frameGen = nullptr;
            s.fgEnabledNow = false;
        }

        bool makeFrameGeneration(std::string &why)
        {
            State &s = S();
            if (!s.fgQueues[0] || !s.fgQueues[1] || !s.fgQueues[2])
                return why = "the graphics card has no separate compute queues for it", false;
            auto queueInfo = [&](VkQueue q, uint32_t fam) { return VkQueueInfoFFXAPI{q, fam, nullptr}; };
            ffxCreateContextDescFrameGenerationSwapChainVK sc{};
            sc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FGSWAPCHAIN_VK;
            sc.physicalDevice = s.gpu;
            sc.device = s.device;
            sc.swapchain = &s.swapchain;
            sc.createInfo = s.swapchainInfo;
            sc.createInfo.oldSwapchain = s.swapchain;
            sc.gameQueue = queueInfo(s.gfxQueue, s.gfxFamily);
            sc.asyncComputeQueue = queueInfo(s.fgQueues[0], s.computeFamily);
            sc.presentQueue = queueInfo(s.fgQueues[1], s.computeFamily);
            sc.imageAcquireQueue = queueInfo(s.fgQueues[2], s.computeFamily);
            ffxCreateContextDescFrameGenerationSwapChainVersionVK ver{};
            ver.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_VK;
            ver.version = FFX_FRAMEGENERATION_SWAPCHAIN_VK_VERSION;
            sc.header.pNext = &ver.header;
            vkDeviceWaitIdle_(s.device);
            destroySwapImagesState();
            ffxReturnCode_t r;
            {
                TekSlowStep t("frame generation swapchain", true); // Dec 14: which half of the ~20 s first start
                r = s.ffx.create(&s.fgSwapchain, &sc.header, nullptr);
            }
            if (r != FFX_API_RETURN_OK)
            {
                s.fgSwapchain = nullptr;
                why = "frame generation swapchain failed (" + std::to_string(r) + ")";
                // the old swapchain was destroyed by the call: make a plain one again
                s.swapchain = VK_NULL_HANDLE;
                std::string w2;
                makeSwapchain(s.swapW, s.swapH, w2);
                return false;
            }
            s.fgFuncs = {};
            s.fgFuncs.header.type = FFX_API_QUERY_DESC_TYPE_FGSWAPCHAIN_FUNCTIONS_VK;
            s.ffx.query(&s.fgSwapchain, &s.fgFuncs.header);
            if (!s.fgFuncs.pOutAcquireNextImageKHR || !s.fgFuncs.pOutQueuePresentKHR || !s.fgFuncs.pOutGetSwapchainImagesKHR)
                return why = "frame generation swapchain gave no functions", false;
            fetchSwapImages();
            TekSlowStep t("frame generation context", true);
            return makeFgContext(why);
        }

        // the frame generation context (not the swapchain): its display size is fixed, so it is made again on a resize
        bool makeFgContextFor(ffxContext &out, uint32_t w, uint32_t h, VkFormat format, std::string &why)
        {
            State &s = S();
            ffxCreateBackendVKDesc backend{};
            backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
            backend.deviceContext = deviceContext();
            ffxCreateContextDescFrameGeneration fg{};
            fg.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
            fg.header.pNext = &backend.header;
            fg.flags = 0;
            fg.displaySize = {w, h};
            fg.maxRenderSize = {std::max(w, 5120u), std::max(h, 3584u)};
            fg.backBufferFormat = ffxApiGetSurfaceFormatVK(format);
            const ffxReturnCode_t r = s.ffx.create(&out, &fg.header, nullptr);
            if (r != FFX_API_RETURN_OK)
            {
                out = nullptr;
                return why = "frame generation context failed (" + std::to_string(r) + ")", false;
            }
            return true;
        }

        bool makeFgContext(std::string &why)
        {
            State &s = S();
            if (s.warmFg && s.warmW == s.swapW && s.warmH == s.swapH)
            {
                s.frameGen = s.warmFg; // made in the background at this size
                s.warmFg = nullptr;
                std::fprintf(stderr, "[vkout] frame generation context: the one made in the background\n");
            }
            else
            {
                if (s.warmFg) // the window changed size meanwhile: the shaders are built, so this one is quick
                {
                    s.ffx.destroy(&s.warmFg, nullptr);
                    s.warmFg = nullptr;
                }
                if (!makeFgContextFor(s.frameGen, s.swapW, s.swapH, s.swapFormat, why))
                    return false;
            }
            // test: TEK_FFX_DEBUG=1 sends AMD's runtime messages (errors, warnings) to the log
            if (const char *dbg = std::getenv("TEK_FFX_DEBUG"); dbg && dbg[0] == '1')
            {
                ffxConfigureDescGlobalDebug gd{};
                gd.header.type = FFX_API_CONFIGURE_DESC_TYPE_GLOBALDEBUG;
                gd.fpMessage = ffxMessage;
                gd.debugLevel = 0xFFFFFFFFu;
                const ffxReturnCode_t dr = s.ffx.configure(&s.frameGen, &gd.header);
                const ffxReturnCode_t dr2 = s.ffx.configure(&s.fgSwapchain, &gd.header);
                std::fprintf(stderr, "[vkout] AMD debug messages on (frame generation %d, swapchain %d)\n", dr, dr2);
            }
            return true;
        }

        // FSR builds most of its shaders at the first dispatch, not at create: one is recorded into a command buffer that
        // is never submitted. Its own context, pool and pictures: nothing shared with the window's thread but the device.
        void warmUpscaler()
        {
            State &s = S();
            const uint32_t rw = 640, rh = 448, ow = std::max(s.warmPicW, rw), oh = std::max(s.warmPicH, rh);
            ffxCreateBackendVKDesc backend{};
            backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
            backend.deviceContext = deviceContext();
            ffxCreateContextDescUpscale desc{};
            desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
            desc.header.pNext = &backend.header;
            desc.maxRenderSize = {rw, rh};
            desc.maxUpscaleSize = {ow, oh};
            desc.fpMessage = ffxMessage;
            ffxContext up = nullptr;
            if (s.ffx.create(&up, &desc.header, nullptr) != FFX_API_RETURN_OK)
                return; // the real start says why
            Image color, depth, motion, out;
            VkCommandPool pool = VK_NULL_HANDLE;
            VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            cp.queueFamilyIndex = s.gfxFamily;
            const VkImageUsageFlags use = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            if (makeImage(color, rw, rh, VK_FORMAT_R8G8B8A8_UNORM, use) && makeImage(depth, rw, rh, VK_FORMAT_R32_SFLOAT, use) &&
                makeImage(motion, rw, rh, VK_FORMAT_R16G16_SFLOAT, use) && makeImage(out, ow, oh, VK_FORMAT_R16G16B16A16_SFLOAT, use) &&
                vkCreateCommandPool_(s.device, &cp, nullptr, &pool) == VK_SUCCESS)
            {
                VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
                ai.commandPool = pool;
                ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
                ai.commandBufferCount = 1;
                VkCommandBuffer cb = VK_NULL_HANDLE;
                if (vkAllocateCommandBuffers_(s.device, &ai, &cb) == VK_SUCCESS)
                {
                    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                    vkBeginCommandBuffer_(cb, &bi);
                    ffxDispatchDescUpscale d{};
                    d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
                    d.commandList = cb;
                    d.color = ffxRes(color, FFX_API_RESOURCE_STATE_COMPUTE_READ);
                    d.depth = ffxRes(depth, FFX_API_RESOURCE_STATE_COMPUTE_READ);
                    d.motionVectors = ffxRes(motion, FFX_API_RESOURCE_STATE_COMPUTE_READ);
                    d.output = ffxRes(out, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
                    d.motionVectorScale = {static_cast<float>(rw), static_cast<float>(rh)};
                    d.renderSize = {rw, rh};
                    d.upscaleSize = {ow, oh};
                    d.enableSharpening = s.opt.sharpness > 0.0f; // FSR picks its shaders by this and the flags
                    d.sharpness = s.opt.sharpness;
                    d.frameTimeDelta = 16.7f;
                    d.preExposure = 1.0f;
                    d.reset = true;
                    d.cameraNear = 0.1f;
                    d.cameraFar = 1000.0f;
                    d.cameraFovAngleVertical = 1.0f;
                    d.viewSpaceToMetersFactor = 1.0f;
                    d.flags = FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
                    s.ffx.dispatch(&up, &d.header);
                    vkEndCommandBuffer_(cb); // never submitted
                }
            }
            if (pool)
                vkDestroyCommandPool_(s.device, pool, nullptr);
            s.ffx.destroy(&up, nullptr);
            freeImage(color);
            freeImage(depth);
            freeImage(motion);
            freeImage(out);
        }

        void warmMain()
        {
            State &s = S();
#if defined(_WIN32)
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
            if (s.opt.fsr4)
            {
                TekSlowStep t("FSR shaders (in the background)", true);
                warmUpscaler();
            }
            if (s.warmFgWanted)
            {
                TekSlowStep t("frame generation shaders (in the background)", true);
                makeFgContextFor(s.warmFg, s.warmW, s.warmH, s.swapFormat, s.warmWhy);
            }
            s.warm.store(2, std::memory_order_release);
        }

        ffxReturnCode_t fgDispatchCallback(ffxDispatchDescFrameGeneration *params, void *user)
        {
            State &s = S();
            const ffxReturnCode_t r = s.ffx.dispatch(reinterpret_cast<ffxContext *>(user), &params->header);
            static int logged = 0;
            if (logged < 3)
            {
                ++logged;
                std::fprintf(stderr, "[vkout] frame generation dispatch: %u generated, result %d, frame %llu\n", params->numGeneratedFrames, r,
                             static_cast<unsigned long long>(params->frameID));
            }
            return r;
        }

        // ---- shots (test runs) ------------------------------------------------------------------------------------
        void saveShot(int frame)
        {
            State &s = S();
            if (!s.shot.mapped)
                return;
            const uint32_t w = s.swapW, h = s.swapH;
            auto px = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(w) * h * 4u);
            const uint8_t *in = static_cast<const uint8_t *>(s.shot.mapped);
            if (s.swapHdr)
            {
                // the PQ picture shown as its code values (a check that it is there, not a tone-mapped view)
                for (size_t i = 0; i < static_cast<size_t>(w) * h; ++i)
                {
                    uint32_t v;
                    std::memcpy(&v, in + i * 4, 4);
                    (*px)[i * 4 + 0] = static_cast<uint8_t>(((v >> 0) & 1023u) >> 2);
                    (*px)[i * 4 + 1] = static_cast<uint8_t>(((v >> 10) & 1023u) >> 2);
                    (*px)[i * 4 + 2] = static_cast<uint8_t>(((v >> 20) & 1023u) >> 2);
                    (*px)[i * 4 + 3] = 255;
                }
            }
            else
            {
                std::memcpy(px->data(), in, px->size());
                for (size_t i = 3; i < px->size(); i += 4)
                    (*px)[i] = 255;
            }
            char path[1024];
            std::snprintf(path, sizeof(path), "%s/vkshot-%03d.png", s.shotDir, frame);
            std::thread([px, w, h, p = std::string(path)]
                        {
                            TekRlImage img{px->data(), static_cast<int>(w), static_cast<int>(h), 1, kRlPixelFormatRgba8};
                            ExportImage(img, p.c_str());
                        })
                .detach();
        }

    }

    // How the game's camera numbers map to the picture (measured with TEK_VK_MVCHECK, see mvCheck below):
    // sx / sy = the picture's x / y against the camera's, transpose = the rows are camera -> world, lag = the picture
    // shows the camera of that many pictures before. TEK_VK_MOTION_CONV="sx,sy,transpose,lag" overrides.
    struct MotionConvention
    {
        int sx = 1, sy = -1, transpose = 0, lag = 0;
    };
    const MotionConvention &motionConvention()
    {
        static const MotionConvention c = []
        {
            MotionConvention m;
            if (const char *v = std::getenv("TEK_VK_MOTION_CONV"))
                std::sscanf(v, "%d,%d,%d,%d", &m.sx, &m.sy, &m.transpose, &m.lag);
            m.sx = m.sx < 0 ? -1 : 1;
            m.sy = m.sy < 0 ? -1 : 1;
            m.lag = std::clamp(m.lag, 0, 3);
            return m;
        }();
        return c;
    }

    namespace
    {
        void camDelta(const Camera &now, const Camera &before, float out[12], int transpose)
        {
            // rows world -> camera: D = R_before * R_now^T (a direction in the camera now -> in the camera before);
            // rows camera -> world (transpose): D = R_before^T * R_now
            for (int r = 0; r < 3; ++r)
            {
                for (int c = 0; c < 3; ++c)
                {
                    float v = 0.0f;
                    for (int k = 0; k < 3; ++k)
                        v += transpose ? before.rot[k * 3 + r] * now.rot[k * 3 + c] : before.rot[r * 3 + k] * now.rot[c * 3 + k];
                    out[r * 4 + c] = v;
                }
                out[r * 4 + 3] = 0.0f;
            }
        }

        // where a picture point (ndc -1..1) was in the picture before, by the camera's turn; false = behind the camera
        bool predict(const float D[12], const Camera &now, const Camera &before, int sx, int sy, float x, float y, float &px, float &py)
        {
            const float d[3] = {x * now.tanX * sx, y * now.tanY * sy, 1.0f};
            const float p0 = D[0] * d[0] + D[1] * d[1] + D[2] * d[2];
            const float p1 = D[4] * d[0] + D[5] * d[1] + D[6] * d[2];
            const float p2 = D[8] * d[0] + D[9] * d[1] + D[10] * d[2];
            if (p2 <= 1e-4f)
                return false;
            px = p0 / (p2 * before.tanX) * sx;
            py = p1 / (p2 * before.tanY) * sy;
            return true;
        }

        // TEK_VK_MVCHECK=1 (tests): each new picture is predicted from the one before it by the camera's turn, with each
        // of the 16 ways the numbers could map (signs, transpose, lag 0/1), on a grid of points; the average color
        // error of each against no motion at all is logged every 5 s ([mvcheck]), counting only pictures where the view
        // turned. The best way is the one the motion vectors use (motionConvention).
        struct MvCheck
        {
            std::vector<uint8_t> prevGray;
            uint32_t w = 0, h = 0;
            Camera cams[4]; // cams[0] = this picture's newest camera, [1] the one before ...
            int camsHave = 0;
            double err[20] = {};
            int samples = 0, pictures = 0, seen = 0, validCams = 0;
            float maxTurn = 0.0f;
            double predDx = 0, predDy = 0, realDx = 0, realDy = 0;
            double regionDx[4] = {}, regionDy[4] = {}, turnDeg = 0;
            std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
        };

        void mvCheck(const uint8_t *rgba, uint32_t w, uint32_t h, const Camera &camNow)
        {
            static MvCheck c;
            const uint32_t gw = w / 2, gh = h / 2;
            std::vector<uint8_t> gray(static_cast<size_t>(gw) * gh);
            for (uint32_t y = 0; y < gh; ++y)
                for (uint32_t x = 0; x < gw; ++x)
                {
                    const uint8_t *p = rgba + (static_cast<size_t>(y * 2) * w + x * 2) * 4;
                    gray[static_cast<size_t>(y) * gw + x] = static_cast<uint8_t>((p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8);
                }
            for (int i = 3; i > 0; --i)
                c.cams[i] = c.cams[i - 1];
            c.cams[0] = camNow;
            c.camsHave = std::min(c.camsHave + 1, 4);
            ++c.seen;
            if (camNow.valid)
                ++c.validCams;
            if (c.w == gw && c.h == gh && c.camsHave >= 3 && camNow.valid)
            {
                // only pictures where the view turned 0.05-15 degrees
                float D0[12];
                camDelta(c.cams[0], c.cams[1], D0, 0);
                const float cosA = (D0[0] + D0[5] + D0[10] - 1.0f) * 0.5f;
                c.maxTurn = std::max(c.maxTurn, std::acos(std::clamp(cosA, -1.0f, 1.0f)) * 57.29578f);
                if (cosA < std::cos(0.05f * 3.14159265f / 180.0f) && cosA > std::cos(15.0f * 3.14159265f / 180.0f))
                {
                    ++c.pictures;
                    auto at = [&](const std::vector<uint8_t> &g, float nx, float ny, int &v)
                    {
                        const int x = static_cast<int>((nx * 0.5f + 0.5f) * gw), y = static_cast<int>((ny * 0.5f + 0.5f) * gh);
                        if (x < 0 || y < 0 || x >= static_cast<int>(gw) || y >= static_cast<int>(gh))
                            return false;
                        v = g[static_cast<size_t>(y) * gw + x];
                        return true;
                    };
                    // the picture's real whole shift (searched, half-resolution pixels) against the camera's prediction at
                    // the center with the convention in use
                    {
                        const MotionConvention &mc = motionConvention();
                        float D[12], px = 0.0f, py = 0.0f;
                        camDelta(c.cams[mc.lag], c.cams[mc.lag + 1], D, mc.transpose);
                        if (predict(D, c.cams[mc.lag], c.cams[mc.lag + 1], mc.sx, mc.sy, 0.0f, 0.0f, px, py))
                        {
                            // picture pixel now at center came from (px, py): content moved by -(p) * size / 2
                            c.predDx += -px * gw * 0.5f;
                            c.predDy += -py * gh * 0.5f;
                        }
                        double bestErr = 1e30;
                        int bestDx = 0, bestDy = 0;
                        for (int dy = -8; dy <= 8; ++dy)
                            for (int dx = -24; dx <= 24; ++dx)
                            {
                                double e = 0.0;
                                for (uint32_t y = gh / 8; y < gh * 7 / 8; y += 6)
                                    for (uint32_t x = gw / 8; x < gw * 7 / 8; x += 6)
                                        e += std::abs(static_cast<int>(gray[static_cast<size_t>(y) * gw + x]) -
                                                      static_cast<int>(c.prevGray[static_cast<size_t>(y - dy) * gw + (x - dx)]));
                                if (e < bestErr)
                                {
                                    bestErr = e;
                                    bestDx = dx;
                                    bestDy = dy;
                                }
                            }
                        c.realDx += bestDx;
                        c.realDy += bestDy;
                        // the same search in four parts of the picture: center (the Punisher), left middle, top left,
                        // top right (walls / far things): parallax shows as different shifts
                        static const float rg[4][4] = {{0.40f, 0.60f, 0.35f, 0.70f}, {0.05f, 0.30f, 0.35f, 0.70f}, {0.05f, 0.35f, 0.05f, 0.30f}, {0.65f, 0.95f, 0.05f, 0.30f}};
                        for (int r = 0; r < 4; ++r)
                        {
                            const uint32_t x0 = static_cast<uint32_t>(rg[r][0] * gw), x1 = static_cast<uint32_t>(rg[r][1] * gw);
                            const uint32_t y0 = std::max<uint32_t>(8u, static_cast<uint32_t>(rg[r][2] * gh)), y1 = static_cast<uint32_t>(rg[r][3] * gh);
                            double be = 1e30;
                            int bx = 0, by = 0;
                            for (int dy = -8; dy <= 8; ++dy)
                                for (int dx = -24; dx <= 24; ++dx)
                                {
                                    double e = 0.0;
                                    for (uint32_t y = y0; y < y1; y += 3)
                                        for (uint32_t x = std::max<uint32_t>(x0, 24u); x < std::min<uint32_t>(x1, gw - 24u); x += 3)
                                            e += std::abs(static_cast<int>(gray[static_cast<size_t>(y) * gw + x]) -
                                                          static_cast<int>(c.prevGray[static_cast<size_t>(y - dy) * gw + (x - dx)]));
                                    if (e < be)
                                    {
                                        be = e;
                                        bx = dx;
                                        by = dy;
                                    }
                                }
                            c.regionDx[r] += bx;
                            c.regionDy[r] += by;
                        }
                        c.turnDeg += std::acos(std::clamp(cosA, -1.0f, 1.0f)) * 57.29578;
                    }
                    for (int gy = 2; gy < 22; ++gy)
                        for (int gx = 2; gx < 30; ++gx)
                        {
                            const float nx = gx / 16.0f - 1.0f, ny = gy / 12.0f - 1.0f;
                            int cur = 0, was = 0;
                            at(gray, nx, ny, cur);
                            if (!at(c.prevGray, nx, ny, was))
                                continue;
                            double e[20];
                            e[16] = std::abs(cur - was);
                            {
                                // the convention in use with the shift scaled down (0.125, 0.25, 0.5)
                                const MotionConvention &mc = motionConvention();
                                float D[12], px = nx, py = ny;
                                camDelta(c.cams[mc.lag], c.cams[mc.lag + 1], D, mc.transpose);
                                predict(D, c.cams[mc.lag], c.cams[mc.lag + 1], mc.sx, mc.sy, nx, ny, px, py);
                                const float ks[3] = {0.125f, 0.25f, 0.5f};
                                for (int k = 0; k < 3; ++k)
                                {
                                    int p = was;
                                    at(c.prevGray, nx + (px - nx) * ks[k], ny + (py - ny) * ks[k], p);
                                    e[17 + k] = std::abs(cur - p);
                                }
                            }
                            bool all = true;
                            for (int v = 0; v < 16 && all; ++v)
                            {
                                const int sx = (v & 1) ? -1 : 1, sy = (v & 2) ? -1 : 1, tr = (v >> 2) & 1, lag = (v >> 3) & 1;
                                float D[12], px, py;
                                camDelta(c.cams[lag], c.cams[lag + 1], D, tr);
                                int p = 0;
                                all = predict(D, c.cams[lag], c.cams[lag + 1], sx, sy, nx, ny, px, py) && at(c.prevGray, px, py, p);
                                e[v] = std::abs(cur - p);
                            }
                            if (!all)
                                continue;
                            for (int v = 0; v < 20; ++v)
                                c.err[v] += e[v];
                            ++c.samples;
                        }
                }
            }
            c.prevGray.swap(gray);
            c.w = gw;
            c.h = gh;
            if (std::chrono::steady_clock::now() - c.last >= std::chrono::seconds(5))
            {
                c.last = std::chrono::steady_clock::now();
                if (c.samples > 0)
                {
                    int order[16];
                    for (int i = 0; i < 16; ++i)
                        order[i] = i;
                    std::sort(order, order + 16, [&](int a, int b) { return c.err[a] < c.err[b]; });
                    std::string line;
                    for (int i = 0; i < 4; ++i)
                    {
                        const int v = order[i];
                        char buf[96];
                        std::snprintf(buf, sizeof(buf), "%s%d,%d,%d,%d=%.2f", i ? "  " : "", (v & 1) ? -1 : 1, (v & 2) ? -1 : 1, (v >> 2) & 1,
                                      (v >> 3) & 1, c.err[v] / c.samples);
                        line += buf;
                    }
                    std::fprintf(stderr, "[mvcheck] regions (half-res px a picture) center %.2f,%.2f left %.2f,%.2f top-left %.2f,%.2f top-right %.2f,%.2f; "
                                         "camera turn %.3f deg a picture = %.2f px at the center (tanX %.3f); camera updates a picture %.2f\n",
                                 c.regionDx[0] / c.pictures, c.regionDy[0] / c.pictures, c.regionDx[1] / c.pictures, c.regionDy[1] / c.pictures,
                                 c.regionDx[2] / c.pictures, c.regionDy[2] / c.pictures, c.regionDx[3] / c.pictures, c.regionDy[3] / c.pictures,
                                 c.turnDeg / c.pictures, std::tan(c.turnDeg / c.pictures / 57.29578) / camNow.tanX * gw * 0.5, camNow.tanX,
                                 c.seen ? static_cast<double>(g_cameraUpdates.exchange(0)) / c.seen : 0.0);
                    std::fprintf(stderr, "[mvcheck] %d turning pictures, %d points: no motion %.2f; best sx,sy,transpose,lag: %s; "
                                         "shift a picture (half-res px): real %.2f, %.2f predicted %.2f, %.2f; scaled x0.125 %.2f x0.25 %.2f x0.5 %.2f\n",
                                 c.pictures, c.samples, c.err[16] / c.samples, line.c_str(), c.realDx / c.pictures, c.realDy / c.pictures,
                                 c.predDx / c.pictures, c.predDy / c.pictures, c.err[17] / c.samples, c.err[18] / c.samples, c.err[19] / c.samples);
                }
                else
                    std::fprintf(stderr, "[mvcheck] nothing to count: %d pictures, %d with a camera, largest turn %.3f degrees\n", c.seen,
                                 c.validCams, c.maxTurn);
                std::fill(std::begin(c.err), std::end(c.err), 0.0);
                c.samples = c.pictures = c.seen = c.validCams = 0;
                c.maxTurn = 0.0f;
                c.predDx = c.predDy = c.realDx = c.realDy = c.turnDeg = 0.0;
                for (int r = 0; r < 4; ++r)
                    c.regionDx[r] = c.regionDy[r] = 0.0;
            }
        }
    }

    // =================================================================================================================
    const Options &options()
    {
        static const Options o = []
        {
            Options x;
            // v1.0.6 (Dec 10, NVIDIA reports): AMD's DLLs (fsr\amd_fidelityfx_*.dll) and Anti-Lag 2 only on an AMD card
            x.fsr4 = envOn("TEK_FSR4") && amdOnlyUnavailable().empty();
            if (envOn("TEK_FSR4") && !x.fsr4)
                std::fprintf(stderr, "[vkout] FSR 4 off: %s\n", amdOnlyUnavailable().c_str());
            x.quality = std::clamp(static_cast<int>(envNum("TEK_FSR4_QUALITY", 0)), 0, 4);
            x.sharpness = static_cast<float>(std::clamp(envNum("TEK_FSR4_SHARPNESS", 0.3), 0.0, 1.0));
            x.motion = static_cast<int>(envNum("TEK_VK_MOTION", 0)); // measured Dec 5: camera vectors lose to zero (orbit parallax)
            // frameGenUnavailable() says why it can't run here (Windows 10, no fsr folder); off by default (TeK, Dec 5)
            x.frameGen = envOn("TEK_FRAMEGEN") && frameGenUnavailable().empty();
            // Anti-Lag 2 only with frame generation (TeK, Dec 5), on by itself then; TEK_ANTILAG=0 turns it off (latency tests)
            {
                const char *al = std::getenv("TEK_ANTILAG");
                x.antiLag = x.frameGen && !(al && al[0] == '0');
            }
            x.hdr = envOn("TEK_HDR");
            x.paperWhite = std::clamp(static_cast<int>(envNum("TEK_HDR_PAPER_WHITE", 200)), 80, 400);
            // v1.0.11 item 21: the setting itself (settings.toml's vsync; VENDETTA_VSYNC still wins there). Before, only
            // VENDETTA_VSYNC was read here, so "VSync off" in F1 never reached the Vulkan output.
            x.vsync = ps2_host_settings::get().vsync;
            return x;
        }();
        return o;
    }

    bool wanted()
    {
        static const bool on = envOn("TEK_VK_OUTPUT");
        return on;
    }

    float qualityRatio(int quality)
    {
        static const float r[5] = {1.0f, 1.5f, 1.7f, 2.0f, 3.0f};
        return r[std::clamp(quality, 0, 4)];
    }

    int fsrRenderScale(int scaleAsked)
    {
        const Options &o = options();
        if (!wanted() || !o.fsr4)
            return scaleAsked;
        int outH = GetSystemMetrics(SM_CYSCREEN);
        if (const char *size = std::getenv("TEK_WINDOW_SIZE"); size && *size)
        {
            int w = 0, h = 0;
            if (std::sscanf(size, "%dx%d", &w, &h) == 2 && h > 0)
                outH = h;
        }
        const int most = std::clamp(outH / 448, 2, 8); // the picture never taller than the output
        const int want = o.quality == 0 ? most : static_cast<int>(std::lround(outH / qualityRatio(o.quality) / 448.0));
        const int scale = std::clamp(want, 2, most);
        std::fprintf(stderr, "[vkout] FSR quality %d (x%.1f) at output height %d: PCSX2 scale %dx (%dx%d), asked %dx\n", o.quality,
                     qualityRatio(o.quality), outH, scale, 640 * scale, 448 * scale, scaleAsked);
        return scale;
    }

    std::string amdOnlyUnavailable()
    {
        static const std::string why = []
        {
            if (tek_pc::isAmd())
                return std::string();
            const unsigned v = tek_pc::mainGpu().vendor;
            return std::string("AMD graphics cards only; this PC: ") + (v ? tek_pc::vendorName(v) : "unknown card");
        }();
        return why;
    }

    std::string frameGenUnavailable()
    {
        static const std::string why = []
        {
            if (const std::string amd = amdOnlyUnavailable(); !amd.empty())
                return amd;
            OSVERSIONINFOEXW osv{};
            osv.dwOSVersionInfoSize = sizeof(osv);
            using RtlGetVersionFn = LONG(WINAPI *)(OSVERSIONINFOEXW *);
            auto rtl = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
            if (rtl)
                rtl(&osv);
            if (osv.dwBuildNumber != 0 && osv.dwBuildNumber < 22000)
                return std::string("needs Windows 11");
            std::error_code ec;
            if (!std::filesystem::exists(std::filesystem::current_path() / "fsr" / "amd_fidelityfx_framegeneration_vk.dll", ec))
                return std::string("the fsr folder is missing");
            // (Dec 5 it was locked "not ready yet": it crashed when the window got its size. Fixed Dec 7, 2026: it starts
            // on the first shown picture and is made again from scratch on a resize. Tested: 120 shown / 60 real in
            // menus and gameplay, two resizes, the F1 menu, 77 ms input lag with the HUD texture pack.)
            return std::string();
        }();
        return why;
    }

    // TeKComps (Dec 7 night, TeK: frame generation turns the Vulkan output on by itself; if Vulkan can't start, frame
    // generation is greyed out with the reason): can this PC start Vulkan at all? Once per run: load vulkan-1.dll, make
    // a Vulkan 1.3 instance, count the graphics cards, let it all go again. Test: TEK_FAKE_NO_VULKAN=1.
    std::string vulkanUnavailable()
    {
        if (S().active)
            return std::string();
        if (!S().whyNot.empty())
            return "the Vulkan output could not start: " + S().whyNot;
        static const std::string why = []
        {
            if (const char *fake = std::getenv("TEK_FAKE_NO_VULKAN"); fake && *fake == '1')
                return std::string("no Vulkan on this PC (test)");
            HMODULE dll = LoadLibraryW(L"vulkan-1.dll");
            if (!dll)
                return std::string("no Vulkan on this PC");
            std::string r;
            auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(dll, "vkGetInstanceProcAddr"));
            auto create = gipa ? reinterpret_cast<PFN_vkCreateInstance>(gipa(nullptr, "vkCreateInstance")) : nullptr;
            if (!create)
                r = "Vulkan could not start";
            else
            {
                VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
                app.pApplicationName = "TeKComps Punisher (Vulkan check)";
                app.apiVersion = VK_API_VERSION_1_3;
                VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
                ici.pApplicationInfo = &app;
                VkInstance inst = VK_NULL_HANDLE;
                if (create(&ici, nullptr, &inst) != VK_SUCCESS)
                    r = "Vulkan 1.3 could not start";
                else
                {
                    auto enumDev = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(gipa(inst, "vkEnumeratePhysicalDevices"));
                    auto destroy = reinterpret_cast<PFN_vkDestroyInstance>(gipa(inst, "vkDestroyInstance"));
                    uint32_t n = 0;
                    if (!enumDev || enumDev(inst, &n, nullptr) != VK_SUCCESS || n == 0)
                        r = "no Vulkan graphics card";
                    if (destroy)
                        destroy(inst, nullptr);
                }
            }
            FreeLibrary(dll);
            std::fprintf(stderr, "[vkout] Vulkan check: %s\n", r.empty() ? "Vulkan can start" : r.c_str());
            return r;
        }();
        return why;
    }

    bool active() { return S().active; }
    const std::string &whyNot() { return S().whyNot; }

    bool preparing() { return S().warm.load(std::memory_order_relaxed) == 1; }

    std::string statusLine()
    {
        State &s = S();
        if (!s.active)
            return s.whyNot.empty() ? std::string("normal picture output (FSR 4 and frame generation need Picture output: Vulkan)")
                                    : "normal picture output (the Vulkan output could not start: " + s.whyNot + ")";
        std::string line = "Vulkan output on " + s.gpuName;
        if (s.warm.load(std::memory_order_relaxed) == 1)
            line += " (AMD FSR being prepared: first start of this version only)";
        if (s.opt.fsr4)
            line += s.fsrWhy.empty() ? ", FSR upscaling " + s.fsrVersion + " (quality mode " + std::to_string(s.opt.quality) + ")"
                                     : ", FSR upscaling OFF: " + s.fsrWhy;
        line += (s.frameGen || s.fgPending) ? ", frame generation (" + s.fgVersion + ")" : (s.opt.frameGen ? ", frame generation OFF: " + s.fgWhy : "");
        line += (s.opt.antiLag && vkAntiLagUpdateAMD_) ? ", Anti-Lag 2" : (s.opt.antiLag ? ", Anti-Lag 2 OFF: " + s.alWhy : "");
        line += s.swapHdr ? ", HDR10 (" + std::to_string(s.opt.paperWhite) + " nits paper white)" : (s.opt.hdr ? ", HDR OFF: " + s.hdrWhy : "");
        return line;
    }


    // A crash note in the log (Dec 7): the fault address and its module, then every stack value that points into a
    // loaded module (return addresses), so a crash inside a driver or AMD's DLLs shows who called it.
    namespace
    {
        void moduleOf(uint64_t addr, char *out, size_t n)
        {
            HMODULE m = nullptr;
            out[0] = 0;
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCSTR>(addr), &m) && m)
            {
                char path[MAX_PATH] = {};
                GetModuleFileNameA(m, path, MAX_PATH);
                const char *base = std::strrchr(path, '\\');
                std::snprintf(out, n, "%s+0x%llx", base ? base + 1 : path,
                              static_cast<unsigned long long>(addr - reinterpret_cast<uint64_t>(m)));
            }
        }
        LONG WINAPI crashNote(EXCEPTION_POINTERS *ep)
        {
            ps2_pad_rumble::stopAllNow(); // Dec 9 (v1.0.3): a crash leaves no controller vibrating
            const CONTEXT *c = ep->ContextRecord;
            char mod[512];
            moduleOf(c->Rip, mod, sizeof(mod));
            std::fprintf(stderr, "[crash] exception 0x%08lx at 0x%llx (%s), thread %lu" "\n", ep->ExceptionRecord->ExceptionCode,
                         static_cast<unsigned long long>(c->Rip), mod[0] ? mod : "no module", GetCurrentThreadId());
            const uint64_t *sp = reinterpret_cast<const uint64_t *>(c->Rsp);
            int shown = 0;
            for (int i = 0; i < 512 && shown < 24; ++i)
            {
                uint64_t v = 0;
                SIZE_T got = 0;
                if (!ReadProcessMemory(GetCurrentProcess(), sp + i, &v, sizeof(v), &got) || got != sizeof(v))
                    break;
                moduleOf(v, mod, sizeof(mod));
                if (mod[0])
                {
                    std::fprintf(stderr, "[crash]   stack+0x%x: %s" "\n", i * 8, mod);
                    ++shown;
                }
            }
            std::fflush(stderr);
            tek_pc::writeCrashDump(ep); // v1.0.6: a minidump + crash-<time>.txt in the logs folder
            return EXCEPTION_CONTINUE_SEARCH;
        }
    }
    void installCrashNote()
    {
        static bool done = false;
        if (!done)
        {
            done = true;
            SetUnhandledExceptionFilter(crashNote);
        }
    }

    bool start(void *parentHwnd)
    {
        installCrashNote();
        State &s = S();
        s.opt = options();
        s.shotDir = std::getenv("TEK_SHOT_DIR");
        if (s.shotDir && !*s.shotDir)
            s.shotDir = nullptr;
        s.shotEvery = envNum("TEK_SHOT_SECONDS", 5.0);
        std::string why;
        if (!makeDevice(why) || !makeChild(static_cast<HWND>(parentHwnd), why) || !makePipelines(why))
        {
            s.whyNot = why;
            std::fprintf(stderr, "[vkout] not started: %s (copy mode as before)\n", why.c_str());
            if (s.child)
            {
                DestroyWindow(s.child);
                s.child = nullptr;
            }
            return false;
        }
        RECT client{};
        GetClientRect(s.parent, &client);
        if (!makeSwapchain(std::max<LONG>(1, client.right), std::max<LONG>(1, client.bottom), why))
        {
            s.whyNot = why;
            std::fprintf(stderr, "[vkout] not started: %s (copy mode as before)\n", why.c_str());
            DestroyWindow(s.child);
            s.child = nullptr;
            return false;
        }
        for (int i = 0; i < kFrames; ++i)
            makeBuffer(s.staging[i], 5120u * 3584u * 4u, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);

        const bool wantFfx = s.opt.fsr4 || s.opt.frameGen;
        std::string ffxWhy;
        const bool ffxOk = wantFfx && loadFfx(ffxWhy);
        if (s.opt.fsr4)
        {
            if (!ffxOk)
                s.fsrWhy = ffxWhy;
            else
            {
                const std::string versions = versionsOf(FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE);
                s.fsrVersion = versions.substr(0, versions.find(','));
                std::fprintf(stderr, "[vkout] FSR upscaler versions on this card: %s (using the first)\n", versions.c_str());
                if (s.fsrVersion.find("4.") == std::string::npos)
                    std::fprintf(stderr, "[vkout] note: FSR 4 (ML) is not offered here; the upscaler is %s\n", s.fsrVersion.c_str());
            }
        }
        if (s.opt.frameGen)
        {
            if (!ffxOk)
                s.fgWhy = ffxWhy;
            else
            {
                OSVERSIONINFOEXW osv{sizeof(osv)};
                using RtlGetVersionFn = LONG(WINAPI *)(OSVERSIONINFOEXW *);
                auto rtl = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
                if (rtl)
                    rtl(&osv);
                if (osv.dwBuildNumber != 0 && osv.dwBuildNumber < 22000)
                    s.fgWhy = "needs Windows 11 (this is build " + std::to_string(osv.dwBuildNumber) + ")";
                else
                {
                    // Made on the first shown picture, not here: the child window gets its real size (the picture's
                    // place) only then, and AMD's swapchain crashed when re-made in place before its first present
                    // (Dec 7, 2026: crash in amd_fidelityfx_framegeneration_vk.dll from makeSwapchain).
                    s.fgPending = true;
                    const std::string versions = versionsOf(FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION);
                    s.fgVersion = versions.substr(0, versions.find(','));
                    std::fprintf(stderr, "[vkout] frame generation versions on this card: %s (using the first; starts with the first picture)\n",
                                 versions.c_str());
                }
            }
            if (!s.fgWhy.empty())
                std::fprintf(stderr, "[vkout] frame generation OFF: %s\n", s.fgWhy.c_str());
        }
        if (s.opt.antiLag && !s.frameGen && !s.fgPending)
            s.opt.antiLag = false; // only together with frame generation
        if (s.opt.antiLag && !vkAntiLagUpdateAMD_)
            s.alWhy = "the driver doesn't offer VK_AMD_anti_lag";
        s.active = true;
        std::fprintf(stderr, "[vkout] %s\n", statusLine().c_str());
        return true;
    }

    // Dec 14 (v1.0.10): TeK's freeze (Dec 11: Vulkan + FSR 4 + frame generation, Windows closed the game as "not
    // responding", exit 0xCFFFFFFF) left no trace in the log. Now a wait on the graphics card says so every 2 s instead
    // of waiting silently, the first starts of the heavy AMD steps are logged with their time, and any of them taking
    // over half a second is logged, so the last line of a frozen game's log names the step.
    static void tekWaitFence(VkDevice device, VkFence fence, const char *what)
    {
        uint32_t waited = 0;
        while (vkWaitForFences_(device, 1, &fence, VK_TRUE, 2000000000ull) == VK_TIMEOUT)
        {
            waited += 2;
            std::fprintf(stderr, "[vkout] still waiting for the graphics card (%s) after %u s\n", what, waited);
        }
    }

    void submitFrame(const uint8_t *rgba, uint32_t width, uint32_t height)
    {
        State &s = S();
        if (!s.active || !rgba || width == 0 || height == 0 || static_cast<VkDeviceSize>(width) * height * 4u > s.staging[0].size)
            return;
        const int fi = s.frameIndex;
        tekWaitFence(s.device, s.fence[fi], "picture done");
        std::memcpy(s.staging[fi].mapped, rgba, static_cast<size_t>(width) * height * 4u);
        if (width != s.srcW || height != s.srcH)
        {
            vkDeviceWaitIdle_(s.device);
            freeImage(s.src);
            freeImage(s.motion);
            freeImage(s.depth);
            makeImage(s.src, width, height, VK_FORMAT_R8G8B8A8_UNORM,
                      VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT);
            for (int i = 0; i < 4; ++i)
                if (!s.small[i].image)
                    makeImage(s.small[i], 640u >> i, 448u >> i, VK_FORMAT_R8G8B8A8_UNORM,
                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
            makeImage(s.motion, width, height, VK_FORMAT_R16G16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
            makeImage(s.depth, width, height, VK_FORMAT_R32_SFLOAT,
                      VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
            s.srcW = width;
            s.srcH = height;
            s.cut = true;
            std::fprintf(stderr, "[vkout] picture %ux%u\n", width, height);
        }
        Camera camNow;
        {
            std::lock_guard<std::mutex> lock(s.camMutex);
            camNow = s.camNow;
        }
        for (int i = 3; i > 0; --i)
            s.picCams[i] = s.picCams[i - 1];
        s.picCams[0] = camNow;
        s.picCam = s.picCams[motionConvention().lag];
        static const bool check = envOn("TEK_VK_MVCHECK");
        if (check)
            mvCheck(rgba, width, height, camNow);
        s.pendingUpload = true;
    }

    void markInput()
    {
        State &s = S();
        if (!s.active || !s.opt.antiLag || !vkAntiLagUpdateAMD_)
            return;
        VkAntiLagPresentationInfoAMD pi{VK_STRUCTURE_TYPE_ANTI_LAG_PRESENTATION_INFO_AMD};
        pi.stage = VK_ANTI_LAG_STAGE_INPUT_AMD;
        pi.frameIndex = ++s.antiLagFrame;
        VkAntiLagDataAMD d{VK_STRUCTURE_TYPE_ANTI_LAG_DATA_AMD};
        d.mode = VK_ANTI_LAG_MODE_ON_AMD;
        d.maxFPS = 0;
        d.pPresentationInfo = &pi;
        vkAntiLagUpdateAMD_(s.device, &d);
    }

    void setCamera(const float rotRows[9], const float position[3], float tanHalfX, float tanHalfY)
    {
        State &s = S();
        g_cameraUpdates.fetch_add(1, std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(s.camMutex);
        std::memcpy(s.camNow.rot, rotRows, sizeof(s.camNow.rot));
        std::memcpy(s.camNow.pos, position, sizeof(s.camNow.pos));
        s.camNow.tanX = tanHalfX;
        s.camNow.tanY = tanHalfY;
        s.camNow.valid = true;
    }

    void noteCut() { S().cut = true; }

    int shownPerSecond() { return S().shownPerSecond.load(); }

    void setVsync(bool on)
    {
        State &s = S();
        if (!s.active || s.opt.vsync == on)
            return;
        s.opt.vsync = on;
        s.needResize = true; // the swapchain is made again with the present mode chosen anew
        std::fprintf(stderr, "[vkout] vsync %s (live)\n", on ? "on" : "off");
    }

    void setArea(float x, float y, float w, float h, bool blurSides)
    {
        State &s = S();
        s.area[0] = x;
        s.area[1] = y;
        s.area[2] = w;
        s.area[3] = h;
        s.areaSet = w > 0.0f && h > 0.0f;
        s.sides = blurSides;
    }

    void present(float x, float y, float w, float h, float screenW, float screenH, bool show, bool fresh)
    {
        State &s = S();
        if (!s.active)
            return;
        // place the child over the shape's area (v1.0.11; before: over the picture) and the picture inside it (scaled
        // from raylib's screen to the client area)
        RECT client{};
        GetClientRect(s.parent, &client);
        const double sx = screenW > 0.0f ? static_cast<double>(client.right) / screenW : 1.0;
        const double sy = screenH > 0.0f ? static_cast<double>(client.bottom) / screenH : 1.0;
        float ax = x, ay = y, aw = w, ah = h;
        if (s.areaSet && s.area[2] >= w && s.area[3] >= h)
        {
            ax = s.area[0];
            ay = s.area[1];
            aw = s.area[2];
            ah = s.area[3];
        }
        s.pic[0] = aw > 0.0f ? (x - ax) / aw : 0.0f;
        s.pic[1] = ah > 0.0f ? (y - ay) / ah : 0.0f;
        s.pic[2] = aw > 0.0f ? w / aw : 1.0f;
        s.pic[3] = ah > 0.0f ? h / ah : 1.0f;
        RECT r{static_cast<LONG>(std::lround(ax * sx)), static_cast<LONG>(std::lround(ay * sy)), static_cast<LONG>(std::lround((ax + aw) * sx)),
               static_cast<LONG>(std::lround((ay + ah) * sy))};
        r.right = std::max(r.right, r.left + 1);
        r.bottom = std::max(r.bottom, r.top + 1);
        if (std::memcmp(&r, &s.placed, sizeof(r)) != 0)
        {
            SetWindowPos(s.child, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            if ((r.right - r.left) != (s.placed.right - s.placed.left) || (r.bottom - r.top) != (s.placed.bottom - s.placed.top))
                s.needResize = true;
            s.placed = r;
        }
        if (show != s.shown)
        {
            ShowWindow(s.child, show ? SW_SHOWNA : SW_HIDE);
            s.shown = show;
            s.cut = true; // after the menu: FSR's history and frame generation start fresh
        }
        // frame generation off while hidden (the menu); the swapchain keeps presenting the real pictures
        const bool fgWanted = s.frameGen && show;
        if (!show || s.srcW == 0)
            return;
        if (!fresh && !s.pendingUpload && !s.needResize)
            return; // nothing new: the last picture stays on screen
        const auto now = std::chrono::steady_clock::now();

        if (s.needResize)
        {
            vkDeviceWaitIdle_(s.device);
            std::string why;
            s.needResize = false;
            // With frame generation, AMD's in-place re-create (pOutCreateSwapchainFFXAPI) crashed inside
            // amd_fidelityfx_framegeneration_vk.dll (Dec 7, 2026, twice). So: frame generation is taken down through
            // the loader, a plain swapchain is made at the new size and frame generation is made again on it.
            const bool hadFg = s.fgSwapchain != nullptr;
            if (hadFg)
            {
                // the same order as shutdown(), which closes cleanly with frame generation on
                dropFgContext();
                destroySwapImagesState();
                const auto destroyFn = s.fgFuncs.pOutDestroySwapchainFFXAPI;
                s.ffx.destroy(&s.fgSwapchain, nullptr);
                std::fprintf(stderr, "[vkout] resize: frame generation swapchain context %s after destroy\n", s.fgSwapchain ? "kept" : "cleared");
                if (destroyFn)
                    destroyFn(s.device, s.swapchain, nullptr, s.fgSwapchain);
                s.fgSwapchain = nullptr;
                s.fgFuncs = {};
                s.swapchain = VK_NULL_HANDLE;
            }
            if (!makeSwapchain(static_cast<uint32_t>(r.right - r.left), static_cast<uint32_t>(r.bottom - r.top), why))
            {
                std::fprintf(stderr, "[vkout] resize failed: %s\n", why.c_str());
                return;
            }
            if (hadFg)
            {
                bool fgAgain = false;
                {
                    TekSlowStep t("frame generation after a resize", false);
                    fgAgain = makeFrameGeneration(s.fgWhy);
                }
                if (fgAgain)
                    std::fprintf(stderr, "[vkout] frame generation made again at %ux%u\n", s.swapW, s.swapH);
                else
                    std::fprintf(stderr, "[vkout] frame generation OFF after the resize: %s\n", s.fgWhy.c_str());
            }
            s.haveUpscaled = false;
            s.cut = true;
        }
        // v1.0.11 item 15: AMD's shaders are built on a worker first (TEK_FFX_WARM=0: on this thread, as before)
        static const bool warmOn = !(std::getenv("TEK_FFX_WARM") && std::getenv("TEK_FFX_WARM")[0] == '0');
        if (warmOn && s.warm.load() == 0 && (s.fgPending || (s.opt.fsr4 && s.ffx.dll && s.fsrWhy.empty())))
        {
            s.warmW = s.swapW; // the first shown picture: the window has its real size now
            s.warmH = s.swapH;
            s.warmPicW = s.picW ? s.picW : s.swapW;
            s.warmPicH = s.picH ? s.picH : s.swapH;
            s.warmFgWanted = s.fgPending;
            s.warm.store(1);
            std::fprintf(stderr, "[vkout] AMD FSR is prepared in the background (plain pictures meanwhile)\n");
            s.warmThread = std::thread(warmMain);
        }
        const bool warming = s.warm.load(std::memory_order_acquire) == 1;
        if (s.warm.load(std::memory_order_acquire) == 2)
        {
            s.warmThread.join();
            s.warm.store(3);
            s.cut = true;
            std::fprintf(stderr, "[vkout] AMD FSR prepared: switching it on\n");
        }
        if (s.fgPending && !warming)
        {
            s.fgPending = false;
            vkDeviceWaitIdle_(s.device);
            bool fgMade = false;
            {
                TekSlowStep t("frame generation start", true);
                fgMade = makeFrameGeneration(s.fgWhy);
            }
            if (fgMade)
                std::fprintf(stderr, "[vkout] frame generation started at %ux%u\n", s.swapW, s.swapH);
            else
            {
                std::fprintf(stderr, "[vkout] frame generation OFF: %s\n", s.fgWhy.c_str());
                s.opt.antiLag = false;
            }
            s.cut = true;
        }

        const int fi = s.frameIndex;
        // test: TEK_FG_TRACE=n logs each step of the first n frames (finding where frame generation stops)
        static const int traceFrames = std::getenv("TEK_FG_TRACE") ? std::atoi(std::getenv("TEK_FG_TRACE")) : 0;
        static int tracedFrames = 0;
        const bool trace = tracedFrames < traceFrames;
        if (trace)
            ++tracedFrames;
        auto step = [&](const char *what)
        {
            if (trace)
                std::fprintf(stderr, "[fgtrace] frame %d: %s\n", tracedFrames, what);
        };
        step("wait fence");
        tekWaitFence(s.device, s.fence[fi], "picture done");
        // Low latency (tek_low_latency.h): one frame in flight, the other one finished too
        if (tek_live::values().lowLatency.load(std::memory_order_relaxed))
            tekWaitFence(s.device, s.fence[(fi + 1) % kFrames], "the other picture done");
        if (s.shotPending && s.shotPendingFrame == fi)
        {
            s.shotPending = false;
            saveShot(++s.shotCount);
        }

        uint32_t imageIndex = 0;
        auto acquire = s.fgSwapchain ? s.fgFuncs.pOutAcquireNextImageKHR : vkAcquireNextImageKHR_;
        step("acquire");
        VkResult ar;
        {
            TekSlowStep t("getting a screen picture (acquire)", false);
            ar = acquire(s.device, s.swapchain, UINT64_MAX, s.acquired[fi], VK_NULL_HANDLE, &imageIndex);
        }
        step(ar == VK_SUCCESS ? "acquired" : "acquire not VK_SUCCESS");
        if (ar == VK_ERROR_OUT_OF_DATE_KHR)
        {
            s.needResize = true;
            return;
        }
        vkResetFences_(s.device, 1, &s.fence[fi]);
        VkCommandBuffer cb = s.cmd[fi];
        vkResetCommandBuffer_(cb, 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer_(cb, &bi);

        const bool newPicture = s.pendingUpload;
        if (newPicture)
        {
            toLayout(cb, s.src, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {s.srcW, s.srcH, 1};
            vkCmdCopyBufferToImage_(cb, s.staging[fi].buffer, s.src.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
            toLayout(cb, s.src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            s.pendingUpload = false;
        }
        const double ms = s.lastPresent.time_since_epoch().count() ? std::chrono::duration<double, std::milli>(now - s.lastPresent).count() : 16.7;
        s.lastPresent = now;
        s.frameMs = std::clamp(ms, 1.0, 100.0);

        // camera: this picture's and the last shown one's; a big jump = a cut (a new view)
        const Camera cam = s.picCam;
        bool reset = s.cut.exchange(false) || !cam.valid || !s.camShown.valid;
        float delta[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
        if (!reset)
        {
            camDelta(cam, s.camShown, delta, motionConvention().transpose);
            const float cosAngle = (delta[0] + delta[5] + delta[10] - 1.0f) * 0.5f;
            if (cosAngle < std::cos(0.35f)) // turned more than 20 degrees between two pictures: a new view
                reset = true;
        }
        // v1.0.11: the picture's place in the swapchain (the window covers the shape's area)
        {
            const auto px = [](float f, uint32_t size) { return static_cast<uint32_t>(std::clamp<long>(std::lround(f * size), 0, static_cast<long>(size))); };
            s.picX = px(s.pic[0], s.swapW);
            s.picY = px(s.pic[1], s.swapH);
            s.picW = std::max<uint32_t>(1u, std::min(px(s.pic[2], s.swapW), s.swapW - s.picX));
            s.picH = std::max<uint32_t>(1u, std::min(px(s.pic[3], s.swapH), s.swapH - s.picY));
            static uint32_t logged[4] = {};
            const uint32_t now4[4] = {s.picX, s.picY, s.picW, s.picH};
            if (std::memcmp(logged, now4, sizeof(now4)) != 0)
            {
                std::memcpy(logged, now4, sizeof(now4));
                std::fprintf(stderr, "[vkout] picture %ux%u at %u,%u in the %ux%u swapchain%s\n", s.picW, s.picH, s.picX, s.picY, s.swapW,
                             s.swapH, s.sides ? " (blurred sides)" : "");
            }
        }
        const bool useFfx = s.upscaler || s.frameGen;
        // FSR only upscales: a picture bigger than the window (a small window) is scaled down plainly instead
        const bool fits = s.srcW <= s.picW && s.srcH <= s.picH;
        if (s.opt.fsr4 && !fits && newPicture)
        {
            static uint32_t loggedW = 0, loggedH = 0;
            if (loggedW != s.swapW || loggedH != s.swapH)
            {
                loggedW = s.swapW;
                loggedH = s.swapH;
                std::fprintf(stderr, "[vkout] FSR paused: the picture %ux%u is bigger than its place %ux%u (scaled down plainly)\n", s.srcW,
                             s.srcH, s.picW, s.picH);
            }
        }
        const bool wantUpscale = !warming && s.opt.fsr4 && s.ffx.dll && s.fsrWhy.empty() && fits;
        if (wantUpscale && !s.upscaler && newPicture)
        {
            std::string why;
            static int upscalerStarts = 0;
            bool upMade = false;
            {
                TekSlowStep t("FSR upscaling start", upscalerStarts++ < 3);
                upMade = makeUpscaler(s.srcW, s.srcH, s.picW, s.picH, why);
            }
            if (!upMade)
            {
                s.fsrWhy = why;
                std::fprintf(stderr, "[vkout] FSR upscaling OFF: %s\n", why.c_str());
            }
        }
        if ((s.upscaler || s.frameGen) && newPicture)
        {
            // motion vectors (and the flat depth) at the picture's size
            if (s.depth.layout == VK_IMAGE_LAYOUT_UNDEFINED || reset)
            {
                toLayout(cb, s.depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                VkClearColorValue farPlane{};
                farPlane.float32[0] = 1.0f;
                VkImageSubresourceRange rr{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                vkCmdClearColorImage_(cb, s.depth.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &farPlane, 1, &rr);
            }
            toLayout(cb, s.depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            toLayout(cb, s.motion, VK_IMAGE_LAYOUT_GENERAL);
            VkDescriptorImageInfo mi{VK_NULL_HANDLE, s.motion.view, VK_IMAGE_LAYOUT_GENERAL};
            VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            wr.dstSet = s.mvSet[fi];
            wr.descriptorCount = 1;
            wr.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            wr.pImageInfo = &mi;
            vkUpdateDescriptorSets_(s.device, 1, &wr, 0, nullptr);
            struct
            {
                float r0[4], r1[4], r2[4], tans[4];
                float size[2], signs[2], on, pad[3];
            } pcm{};
            std::memcpy(pcm.r0, delta + 0, 16);
            std::memcpy(pcm.r1, delta + 4, 16);
            std::memcpy(pcm.r2, delta + 8, 16);
            pcm.tans[0] = cam.tanX;
            pcm.tans[1] = cam.tanY;
            pcm.tans[2] = s.camShown.valid ? s.camShown.tanX : cam.tanX;
            pcm.tans[3] = s.camShown.valid ? s.camShown.tanY : cam.tanY;
            pcm.size[0] = static_cast<float>(s.srcW);
            pcm.size[1] = static_cast<float>(s.srcH);
            pcm.signs[0] = static_cast<float>(motionConvention().sx);
            pcm.signs[1] = static_cast<float>(motionConvention().sy);
            pcm.on = (s.opt.motion != 0 && !reset) ? 1.0f : 0.0f;
            vkCmdBindPipeline_(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.mvPipe);
            vkCmdBindDescriptorSets_(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.mvPipeLayout, 0, 1, &s.mvSet[fi], 0, nullptr);
            vkCmdPushConstants_(cb, s.mvPipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pcm), &pcm);
            vkCmdDispatch_(cb, (s.srcW + 7) / 8, (s.srcH + 7) / 8, 1);
            toLayout(cb, s.motion, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }

        // FSR upscaling: the new picture -> the swapchain's size
        const Image *shown = &s.src;
        if (s.upscaler && fits)
        {
            if (!s.upscaled.image || s.upscaled.info.extent.width != s.picW || s.upscaled.info.extent.height != s.picH)
            {
                freeImage(s.upscaled);
                makeImage(s.upscaled, s.picW, s.picH, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
                reset = true;
            }
            if (newPicture)
            {
                std::string why;
                TekSlowStep t("FSR upscaling for a new picture size", false);
                makeUpscaler(s.srcW, s.srcH, s.picW, s.picH, why);
                toLayout(cb, s.upscaled, VK_IMAGE_LAYOUT_GENERAL);
                ffxDispatchDescUpscale d{};
                d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
                d.commandList = cb;
                d.color = ffxRes(s.src, FFX_API_RESOURCE_STATE_COMPUTE_READ);
                d.depth = ffxRes(s.depth, FFX_API_RESOURCE_STATE_COMPUTE_READ);
                d.motionVectors = ffxRes(s.motion, FFX_API_RESOURCE_STATE_COMPUTE_READ);
                d.output = ffxRes(s.upscaled, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
                d.jitterOffset = {0.0f, 0.0f};
                d.motionVectorScale = {static_cast<float>(s.srcW), static_cast<float>(s.srcH)};
                d.renderSize = {s.srcW, s.srcH};
                d.upscaleSize = {s.picW, s.picH};
                d.enableSharpening = s.opt.sharpness > 0.0f;
                d.sharpness = s.opt.sharpness;
                d.frameTimeDelta = static_cast<float>(s.frameMs);
                d.preExposure = 1.0f;
                d.reset = reset;
                d.cameraNear = 0.1f;
                d.cameraFar = 1000.0f;
                d.cameraFovAngleVertical = 2.0f * std::atan(cam.tanY);
                d.viewSpaceToMetersFactor = 1.0f;
                d.flags = FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
                static int dispatchesTimed = 0;
                ffxReturnCode_t ur;
                {
                    TekSlowStep t("FSR upscale", dispatchesTimed++ < 2);
                    ur = s.ffx.dispatch(&s.upscaler, &d.header);
                }
                static int logged = 0;
                if (logged < 2 || ur != FFX_API_RETURN_OK)
                {
                    if (logged < 20)
                        std::fprintf(stderr, "[vkout] FSR upscale %ux%u -> %ux%u: result %d%s\n", s.srcW, s.srcH, s.picW, s.picH, ur,
                                     reset ? " (reset)" : "");
                    ++logged;
                }
                s.haveUpscaled = ur == FFX_API_RETURN_OK;
            }
            if (s.haveUpscaled)
            {
                toLayout(cb, s.upscaled, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                shown = &s.upscaled;
            }
        }

        // output pass: -> s.out (swapchain size), filters, HDR
        // v1.0.11: the blurred sides' small picture: the new picture halved four times (each a 2x2 average)
        if (s.sides && newPicture && s.small[3].image)
        {
            Image *from = &s.src;
            for (int i = 0; i < 4; ++i)
            {
                toLayout(cb, *from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                toLayout(cb, s.small[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                VkImageBlit b{};
                b.srcSubresource = b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                b.srcOffsets[1] = {static_cast<int32_t>(from->info.extent.width), static_cast<int32_t>(from->info.extent.height), 1};
                b.dstOffsets[1] = {static_cast<int32_t>(s.small[i].info.extent.width), static_cast<int32_t>(s.small[i].info.extent.height), 1};
                vkCmdBlitImage_(cb, from->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.small[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b,
                                VK_FILTER_LINEAR);
                from = &s.small[i];
            }
            toLayout(cb, s.src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
        if (s.small[3].image)
            toLayout(cb, s.small[3], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        toLayout(cb, s.out, VK_IMAGE_LAYOUT_GENERAL);
        {
            const bool nearestScale = std::getenv("VENDETTA_FILTER") && std::string(std::getenv("VENDETTA_FILTER")) == "nearest";
            VkDescriptorImageInfo ii[3] = {{nearestScale && shown == &s.src ? s.nearest : s.linear, shown->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                           {VK_NULL_HANDLE, s.out.view, VK_IMAGE_LAYOUT_GENERAL},
                                           {s.linear, s.small[3].image ? s.small[3].view : shown->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
            VkWriteDescriptorSet wr[3] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET},
                                          {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
            wr[0].dstSet = wr[1].dstSet = wr[2].dstSet = s.outSet[fi];
            wr[2].dstBinding = 2;
            wr[2].descriptorCount = 1;
            wr[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            wr[2].pImageInfo = &ii[2];
            wr[0].dstBinding = 0;
            wr[0].descriptorCount = 1;
            wr[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            wr[0].pImageInfo = &ii[0];
            wr[1].dstBinding = 1;
            wr[1].descriptorCount = 1;
            wr[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            wr[1].pImageInfo = &ii[1];
            vkUpdateDescriptorSets_(s.device, 3, wr, 0, nullptr);
            struct
            {
                float dstSize[2];
                int mode, hdr;
                float paperWhite;
                int bgr;
                float lines, pad;
                float picOff[2], picSize[2];
                int sides;
                float pad2;
            } pco{};
            pco.picOff[0] = static_cast<float>(s.picX);
            pco.picOff[1] = static_cast<float>(s.picY);
            pco.picSize[0] = static_cast<float>(s.picW);
            pco.picSize[1] = static_cast<float>(s.picH);
            pco.sides = s.sides ? 1 : 0;
            pco.dstSize[0] = static_cast<float>(s.swapW);
            pco.dstSize[1] = static_cast<float>(s.swapH);
            pco.mode = tek_live::values().pictureFilter.load(std::memory_order_relaxed);
            pco.hdr = s.swapHdr ? 1 : 0;
            pco.paperWhite = static_cast<float>(s.opt.paperWhite);
            pco.bgr = (!s.swapHdr && s.swapFormat == VK_FORMAT_B8G8R8A8_UNORM) ? 1 : 0;
            pco.lines = 224.0f;
            vkCmdBindPipeline_(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.swapHdr ? s.outPipeHdr : s.outPipeSdr);
            vkCmdBindDescriptorSets_(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.outPipeLayout, 0, 1, &s.outSet[fi], 0, nullptr);
            vkCmdPushConstants_(cb, s.outPipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pco), &pco);
            vkCmdDispatch_(cb, (s.swapW + 7) / 8, (s.swapH + 7) / 8, 1);
        }
        toLayout(cb, s.out, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkImage swapImage = s.swapImages[imageIndex];
        barrier(cb, swapImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageCopy ic{};
        ic.srcSubresource = ic.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        ic.extent = {s.swapW, s.swapH, 1};
        vkCmdCopyImage_(cb, s.out.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, swapImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ic);
        // test pictures: the presented (real) picture
        if (s.shotDir && s.shot.buffer &&
            std::chrono::duration<double>(now - s.lastShot).count() >= s.shotEvery && !s.shotPending)
        {
            s.lastShot = now;
            VkBufferImageCopy bc{};
            bc.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            bc.imageExtent = {s.swapW, s.swapH, 1};
            vkCmdCopyImageToBuffer_(cb, s.out.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.shot.buffer, 1, &bc);
            s.shotPending = true;
            s.shotPendingFrame = fi;
        }
        barrier(cb, swapImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);

        // frame generation: configure, then prepare (AMD's required order), on this command buffer
        if (s.frameGen)
        {
            ffxConfigureDescFrameGeneration cfg{};
            cfg.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
            cfg.swapChain = s.swapchain;
            cfg.frameGenerationCallback = fgDispatchCallback;
            cfg.frameGenerationCallbackUserContext = &s.frameGen;
            cfg.frameGenerationEnabled = fgWanted;
            cfg.allowAsyncWorkloads = false;
            cfg.generationRect = {0, 0, static_cast<int32_t>(s.swapW), static_cast<int32_t>(s.swapH)};
            cfg.frameID = ++s.fgFrameId;
            const ffxReturnCode_t cr = s.ffx.configure(&s.frameGen, &cfg.header);
            ffxDispatchDescFrameGenerationPrepareV2 prep{};
            prep.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
            prep.frameID = s.fgFrameId;
            prep.commandList = cb;
            prep.renderSize = {s.srcW, s.srcH};
            prep.jitterOffset = {0.0f, 0.0f};
            prep.motionVectorScale = {static_cast<float>(s.srcW), static_cast<float>(s.srcH)};
            prep.frameTimeDelta = static_cast<float>(s.frameMs);
            prep.reset = reset;
            prep.cameraNear = 0.1f;
            prep.cameraFar = 1000.0f;
            prep.cameraFovAngleVertical = 2.0f * std::atan(cam.tanY);
            prep.viewSpaceToMetersFactor = 1.0f;
            prep.depth = ffxRes(s.depth, FFX_API_RESOURCE_STATE_COMPUTE_READ);
            prep.motionVectors = ffxRes(s.motion, FFX_API_RESOURCE_STATE_COMPUTE_READ);
            for (int i = 0; i < 3; ++i)
            {
                prep.cameraPosition[i] = cam.pos[i];
                prep.cameraRight[i] = cam.rot[0 * 3 + i];
                prep.cameraUp[i] = cam.rot[1 * 3 + i];
                prep.cameraForward[i] = cam.rot[2 * 3 + i];
            }
            const ffxReturnCode_t pr = s.ffx.dispatch(&s.frameGen, &prep.header);
            static int logged = 0;
            if (logged < 2 || cr != FFX_API_RETURN_OK || pr != FFX_API_RETURN_OK)
            {
                if (logged < 20)
                    std::fprintf(stderr, "[vkout] frame generation frame %llu: configure %d, prepare %d, %s\n",
                                 static_cast<unsigned long long>(s.fgFrameId), cr, pr, fgWanted ? "on" : "off (hidden)");
                ++logged;
            }
            if (fgWanted != s.fgEnabledNow)
            {
                s.fgEnabledNow = fgWanted;
                std::fprintf(stderr, "[vkout] frame generation %s\n", fgWanted ? "on" : "off (menu / hidden)");
            }
        }
        vkEndCommandBuffer_(cb);

        const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &s.acquired[fi];
        si.pWaitDstStageMask = &waitStage;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &s.renderDone[imageIndex];
        step("submit");
        vkQueueSubmit_(s.gfxQueue, 1, &si, s.fence[fi]);

        if (s.opt.antiLag && vkAntiLagUpdateAMD_)
        {
            VkAntiLagPresentationInfoAMD pi{VK_STRUCTURE_TYPE_ANTI_LAG_PRESENTATION_INFO_AMD};
            pi.stage = VK_ANTI_LAG_STAGE_PRESENT_AMD;
            pi.frameIndex = s.antiLagFrame;
            VkAntiLagDataAMD d{VK_STRUCTURE_TYPE_ANTI_LAG_DATA_AMD};
            d.mode = VK_ANTI_LAG_MODE_ON_AMD;
            d.pPresentationInfo = &pi;
            vkAntiLagUpdateAMD_(s.device, &d);
        }
        VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &s.renderDone[imageIndex];
        pi.swapchainCount = 1;
        pi.pSwapchains = &s.swapchain;
        pi.pImageIndices = &imageIndex;
        auto presentFn = s.fgSwapchain ? s.fgFuncs.pOutQueuePresentKHR : vkQueuePresentKHR_;
        step("present");
        static int fgPresentsTimed = 0;
        VkResult prr;
        {
            TekSlowStep t(s.fgSwapchain ? "showing the picture (frame generation)" : "showing the picture",
                          s.fgSwapchain && fgPresentsTimed++ < 3);
            prr = presentFn(s.gfxQueue, &pi);
        }
        if (trace)
            std::fprintf(stderr, "[fgtrace] frame %d: presented, result %d\n", tracedFrames, prr);
        if (prr == VK_ERROR_OUT_OF_DATE_KHR || prr == VK_SUBOPTIMAL_KHR)
            s.needResize = true;
        s.camShown = cam;
        s.frameIndex = (fi + 1) % kFrames;

        // presents per second: with frame generation the swapchain's own count (real + generated)
        ++s.presentsThisSecond;
        if (std::chrono::duration<double>(now - s.secondStart).count() >= 1.0)
        {
            static uint64_t lastCount = 0;
            int shownNow = s.presentsThisSecond;
            if (s.fgSwapchain && s.fgFuncs.pOutGetLastPresentCountFFXAPI)
            {
                const uint64_t c = s.fgFuncs.pOutGetLastPresentCountFFXAPI(s.swapchain);
                if (c < lastCount) // a new frame generation swapchain (after a resize) counts from 0 again
                    lastCount = 0;
                shownNow = static_cast<int>(c - lastCount);
                lastCount = c;
            }
            s.shownPerSecond = shownNow;
            static int logged = 0;
            if (std::getenv("TEK_VK_LOG") || logged < 3)
            {
                ++logged;
                std::fprintf(stderr, "[vkout] shown %d/s (real %d/s)\n", shownNow, s.presentsThisSecond);
            }
            s.presentsThisSecond = 0;
            s.secondStart = now;
        }
    }

    void shutdown()
    {
        State &s = S();
        if (!s.active)
            return;
        s.active = false;
        if (s.warm.load() == 1)
        {
            // quit during the first start: the driver can't be interrupted, and the process ends in a moment anyway
            std::fprintf(stderr, "[vkout] closing while AMD's shaders are still being built: left to Windows\n");
            s.warmThread.detach();
            if (s.child)
                ShowWindow(s.child, SW_HIDE);
            return;
        }
        if (s.warmThread.joinable())
            s.warmThread.join();
        if (s.warmFg)
        {
            s.ffx.destroy(&s.warmFg, nullptr);
            s.warmFg = nullptr;
        }
        vkDeviceWaitIdle_(s.device);
        if (s.frameGen)
        {
            ffxConfigureDescFrameGeneration cfg{};
            cfg.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
            cfg.swapChain = s.swapchain;
            cfg.frameGenerationEnabled = false;
            s.ffx.configure(&s.frameGen, &cfg.header);
            s.ffx.destroy(&s.frameGen, nullptr);
        }
        if (s.upscaler)
            s.ffx.destroy(&s.upscaler, nullptr);
        destroySwapImagesState();
        if (s.fgSwapchain)
        {
            s.ffx.destroy(&s.fgSwapchain, nullptr);
            if (s.fgFuncs.pOutDestroySwapchainFFXAPI)
                s.fgFuncs.pOutDestroySwapchainFFXAPI(s.device, s.swapchain, nullptr, s.fgSwapchain);
        }
        else if (s.swapchain)
            vkDestroySwapchainKHR_(s.device, s.swapchain, nullptr);
        s.swapchain = VK_NULL_HANDLE;
        if (s.surface)
            vkDestroySurfaceKHR_(s.instance, s.surface, nullptr);
        if (s.child)
            DestroyWindow(s.child);
        s.child = nullptr;
        std::fprintf(stderr, "[vkout] shut down\n");
    }
}
