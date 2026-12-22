#pragma once
// TeKComps (Dec 5 late night): direct present. PCSX2's renderer shows the picture itself in a child window of the game
// window (its own Direct3D 11 swap chain), instead of every picture going graphics card -> CPU -> graphics card through
// the bridge's snapshot (~5 ms of the PCSX2 thread a frame). The base for HDR and frame generation.
// Off by default: TEK_DIRECT_PRESENT=1 or settings.toml [graphics] present = "direct".
// The child sits exactly over the picture's place (our shape / widescreen / stretch rules stay ours: PCSX2 fills the
// child). While something of ours must show over the picture (the F1 menu, the splash) the child is hidden and the
// window shows a still copy of the last picture instead.
#include <cstdint>
#include <functional>

namespace tek_direct
{
    bool wanted(); // TEK_DIRECT_PRESENT=1

    // ---- the window's thread ----
    // Makes the child window PCSX2 draws into (parent = the game window's HWND). False: copy mode stays.
    bool createSurface(void *parentHwnd);
    // Before createSurface: V-Sync on this path blocks PCSX2, and through its queue the game. Reads the exact rate of the
    // window's screen; a screen as fast as the game: the game clock follows it; a slower one: V-Sync stays off.
    void fitClock(void *parentHwnd);
    // Each frame: the picture's place in raylib's screen coordinates (screenW x screenH), and whether it is seen.
    void place(float x, float y, float w, float h, float screenW, float screenH, bool show);
    void destroySurface();
    // A still copy of the last picture is wanted (the window shows it while the child is hidden).
    void requestStill();

    // ---- the PCSX2 bridge's thread ----
    // Waits until the window thread made the surface (or gave up). True: the handles and the child's size.
    bool waitSurface(void *&hwnd, void *&hinstance, uint32_t &width, uint32_t &height, uint32_t timeoutMs);
    // A new child size since the last call.
    bool takeResize(uint32_t &width, uint32_t &height);
    // The renderer's way to make a still copy (set by the bridge renderer, called by requestStill).
    void setStillHandler(std::function<void()> handler);

    // ---- both ----
    void setActive(bool on); // PCSX2 really presents directly (created in direct mode)
    bool active();
    void setFailed();        // direct present couldn't start: copy mode, and the child is taken away
    bool failed();
    void notePresent();      // a picture was presented (the window's FPS count)
    uint64_t presents();
}
