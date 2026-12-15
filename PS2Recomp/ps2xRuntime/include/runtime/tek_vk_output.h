#pragma once
// TeKComps (Dec 6): the Vulkan output. The PCSX2 bridge's picture (copy mode: the CPU copy of each frame) is shown
// through our own Vulkan swapchain in a child window that sits exactly over the picture's place in the game window
// (like direct present), so AMD's FSR SDK 2.4 can work on it:
//   - FSR 4 upscaling (ML; RX 7000 / 9000): the PCSX2 picture -> the window's size. Zero motion vectors (camera ones
//     measured worse: see tek_vk_output.cpp), no depth from the bridge.
//   - FSR frame generation (the frame generation swapchain): a generated picture between each two real ones.
//   - AMD Anti-Lag 2 (VK_AMD_anti_lag): only with frame generation (on by itself then).
//   - HDR10: written but NOT used (TeK, Dec 5: no HDR); TEK_HDR stays an untested test switch.
// While something of ours must show over the picture (the F1 menu, the splash), the child is hidden and raylib's
// window shows the picture as before. Off by default: TEK_VK_OUTPUT=1 (settings.toml [graphics] output = "vulkan").
// Any failure at start = copy mode as before, with the reason logged ([vkout]) and shown in the F1 menu.
#include <cstdint>
#include <string>

namespace tek_vkout
{
    // the switches, read once (filled from settings.toml by ps2_host_settings)
    struct Options
    {
        bool fsr4 = false;       // TEK_FSR4=1
        int quality = 0;         // TEK_FSR4_QUALITY 0 native AA, 1 quality, 2 balanced, 3 performance, 4 ultra performance
        float sharpness = 0.3f;  // TEK_FSR4_SHARPNESS 0-1 (0 = no sharpening pass)
        int motion = 0;          // TEK_VK_MOTION 0 = zero motion vectors (default, measured best), 1 = from the camera turn
        bool frameGen = false;   // TEK_FRAMEGEN=1
        bool antiLag = false;    // TEK_ANTILAG=1
        bool hdr = false;        // TEK_HDR=1
        int paperWhite = 200;    // TEK_HDR_PAPER_WHITE nits, 80-400
        bool vsync = true;       // VENDETTA_VSYNC
    };
    const Options &options();
    bool wanted(); // TEK_VK_OUTPUT=1

    // FSR 4 quality mode's upscale ratio (1.0, 1.5, 1.7, 2.0, 3.0): the PCSX2 scale is picked from it at start
    float qualityRatio(int quality);
    // The PCSX2 internal scale for FSR (2-8, whole steps of 640x448): the output height / the mode's ratio / 448,
    // never above the output (FSR only upscales). Output height = TEK_WINDOW_SIZE's, else the main screen's. Returns
    // scaleAsked when the Vulkan output or FSR is off.
    int fsrRenderScale(int scaleAsked);
    // Why frame generation cannot run on this PC, in plain words ("needs Windows 11", "fsr files missing"), or empty.
    std::string frameGenUnavailable();
    // v1.0.6: why AMD's FSR 4 / frame generation / Anti-Lag 2 can't be used ("AMD graphics cards only; this PC:
    // NVIDIA"), or empty on an AMD card (tek_pc::mainGpu(); test: TEK_TEST_GPU)
    std::string amdOnlyUnavailable();
    // Why Vulkan can't start on this PC ("no Vulkan on this PC", "no Vulkan graphics card", the Vulkan output's own
    // reason if it failed), or empty. Checked once per run (Dec 7 night). Test: TEK_FAKE_NO_VULKAN=1.
    std::string vulkanUnavailable();

    // ---- the window's thread ----
    // Makes the child window (parent = the game window's HWND), Vulkan on the same graphics card, and the FSR contexts.
    // False: copy mode as before (why in whyNot()).
    bool start(void *parentHwnd);
    // The "[crash] ..." note in the log for a crash, with either graphics API (Dec 9, v1.0.3: main() installs it at the
    // start; before, only the Vulkan output did, so a crash with D3D11 left nothing in the log). Windows only.
    void installCrashNote();
    bool active();
    const std::string &whyNot();
    // What is really on, for the log and the F1 menu ("FSR 4.1.2 upscaling, frame generation 4.0.2, Anti-Lag 2, HDR10")
    std::string statusLine();
    // A new game picture (RGBA, the bridge's CPU copy). Copied at once.
    void submitFrame(const uint8_t *rgba, uint32_t width, uint32_t height);
    // Each window frame: the picture's place in raylib's screen coordinates, whether it is seen (false while the F1
    // menu / splash shows), and whether a new picture came. Presents when shown.
    void present(float x, float y, float w, float h, float screenW, float screenH, bool show, bool fresh);
    bool preparing(); // v1.0.11: AMD FSR / frame generation shaders still being built on the first start
    // v1.0.11: the area the output window covers (raylib's screen coordinates; the shape's area), called before
    // present(). The window keeps this size while 4:3 and wide pictures take turns inside it, so frame generation
    // is not made again at each change (0.5-2.5 s each, and one crash in AMD's driver). blurSides: the sides beside
    // the picture get the blurred picture (as the copy path does), else black.
    void setArea(float x, float y, float w, float h, bool blurSides);
    // v1.0.11 item 21: VSync changed in the F1 menu (window thread)
    void setVsync(bool on);
    // Anti-Lag 2's input marker: right before the window thread reads the keyboard / mouse / controllers.
    void markInput();
    void shutdown();
    // Presents per second (real + generated) in the last second; real pictures per second.
    int shownPerSecond();

    // ---- the game thread ----
    // The camera after the game's camera update: rows of its rotation (world -> camera) and position, and the
    // projection's tan(half angle) across and up. For the motion vectors and frame generation's camera data.
    void setCamera(const float rotRows[9], const float position[3], float tanHalfX, float tanHalfY);
    // A cut (a new scene, a menu): the next frame resets FSR's history and frame generation.
    void noteCut();
}
