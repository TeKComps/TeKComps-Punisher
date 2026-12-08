#pragma once
// TeKComps "Low latency" ([graphics] low_latency, on by default; TEK_LOW_LATENCY=0 off; live from the F1 menu): at
// most ONE frame waits in the graphics card's queue for the window. Copy mode (raylib's OpenGL window): a GL fence after
// each swap, waited on before the next frame is drawn (GL 3.2 sync objects, loaded at run time). The Vulkan output
// (tek_vk_output.cpp): one frame in flight instead of two. Logged once: "[lowlatency] ...".
namespace tek_lowlat
{
    void beforeDraw(); // the window's thread, right before BeginDrawing
    void afterSwap();  // right after EndDrawing (the swap)
}
