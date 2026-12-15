// TeKComps: the Vulkan output is Windows only (tek_vk_output.cpp); elsewhere it is never on.
#include "runtime/tek_vk_output.h"

namespace tek_vkout
{
    const Options &options()
    {
        static const Options o;
        return o;
    }
    bool wanted() { return false; }
    float qualityRatio(int) { return 1.0f; }
    int fsrRenderScale(int s) { return s; }
    std::string frameGenUnavailable() { return "Windows only"; }
    std::string amdOnlyUnavailable() { return "Windows only"; }
    bool start(void *) { return false; }
    bool active() { return false; }
    const std::string &whyNot()
    {
        static const std::string why = "Windows only";
        return why;
    }
    std::string statusLine() { return "off (Windows only)"; }
    bool preparing() { return false; }
    void submitFrame(const uint8_t *, uint32_t, uint32_t) {}
    void present(float, float, float, float, float, float, bool, bool) {}
    void markInput() {}
    void shutdown() {}
    int shownPerSecond() { return 0; }
    void setCamera(const float[9], const float[3], float, float) {}
    void noteCut() {}
}
