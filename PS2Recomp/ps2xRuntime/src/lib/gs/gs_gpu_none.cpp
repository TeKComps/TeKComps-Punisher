#include <cstring>
#include <cstdio>
#include <cstdlib>
#include "runtime/gs/gs_gpu.h"

// Built without paraLLEl-GS (no PS2X_PARALLEL_GS_DIR): the CPU renderer only.
std::unique_ptr<GSGpuRenderer> makeGpuRenderer(const GSGpuOptions &options, std::string &whyNot)
{
    if (const char *r = std::getenv("TEK_RENDERER"); !(r && std::strcmp(r, "parallel") == 0))
        if (auto bridge = makePcsx2BridgeRenderer(options, whyNot))
            return bridge;
    whyNot = "built without paraLLEl-GS (configure with -DPS2X_PARALLEL_GS_DIR=<its source tree>)";
    return nullptr;
}
