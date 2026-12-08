#pragma once
// Widescreen for games drawn for a 4:3 TV: the game's view is widened by game-specific code (its projection), which
// marks each frame it draws that way; the window then shows those frames at the target shape and everything else
// (menus, movies) at 4:3. The game's frame buffer keeps its size: a wide frame is drawn squeezed into it and stretched
// back by the window.
//
// VENDETTA_WIDESCREEN=<w>:<h> (e.g. 16:9, 21:9, 16:10) or 1 (= 16:9); unset / 0 = off.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include "runtime/tek_live_settings.h"

namespace ps2_widescreen
{
    // The shape (width / height) wide frames are shown at; 0 = widescreen off.
    // TeKComps: live (the F1 menu's Display > Shape), read from VENDETTA_WIDESCREEN at start (tek_live_settings.h)
    inline float targetAspect()
    {
        return tek_live::values().wideAspect.load(std::memory_order_relaxed);
    }

    namespace detail
    {
        inline std::atomic<int64_t> &lastWideFrame()
        {
            static std::atomic<int64_t> value{INT64_MIN / 2};
            return value;
        }
        inline int64_t nowMs()
        {
            return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count();
        }
    }

    // Game code: the frame being drawn is wide.
    inline void markWideFrame() { detail::lastWideFrame().store(detail::nowMs(), std::memory_order_relaxed); }

    // A wide frame was drawn in the last `holdMs` milliseconds (the window shows the target shape).
    inline bool wideNow(int64_t holdMs = 250)
    {
        return targetAspect() > 0.0f && detail::nowMs() - detail::lastWideFrame().load(std::memory_order_relaxed) <= holdMs;
    }

    // TeKComps: the game's 3-D scene is being drawn (its projection ran), at any shape: the HUD options (scale,
    // opacity, hidden) then apply to the 2-D layer drawn over it, also at 4:3. Menus and movies have no scene.
    namespace detail
    {
        inline std::atomic<int64_t> &lastSceneFrame()
        {
            static std::atomic<int64_t> value{INT64_MIN / 2};
            return value;
        }
    }
    inline void markSceneFrame() { detail::lastSceneFrame().store(detail::nowMs(), std::memory_order_relaxed); }
    inline bool hudAdjustNow(int64_t holdMs = 250)
    {
        const tek_live::Values &v = tek_live::values();
        const bool adjusted = v.hudScale.load(std::memory_order_relaxed) != 100 || v.hudOpacity.load(std::memory_order_relaxed) < 100 ||
                              !v.hudVisible.load(std::memory_order_relaxed);
        return adjusted && detail::nowMs() - detail::lastSceneFrame().load(std::memory_order_relaxed) <= holdMs;
    }
}
