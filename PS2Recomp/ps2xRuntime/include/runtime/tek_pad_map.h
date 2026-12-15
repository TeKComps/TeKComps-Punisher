#pragma once
// TeKComps v1.0.11 (Dec 15, 2026), item 20: controller buttons can be remapped (F1 > Controls > Controller buttons,
// settings.toml [controller] cross = "A" ...). One table for every controller: each of the 14 game buttons has one
// controller button; Start and Select stay fixed (pause must always work). Plan by the PUNISHER FABLE session.
#include <array>

namespace tek_pad_map
{
    constexpr int kCount = 14;
    // index = the button pictures' order (tek_fontIcons): up down right left cross square triangle circle L1 L2 L3 R1 R2 R3
    using Map = std::array<int, kCount>; // game button i -> index into kPhys (default: i)
    struct Phys
    {
        const char *id;    // saved name: DPAD_UP ... A B X Y LB LT LS RB RT RS
        const char *label; // shown in F1
        int button;        // raylib GAMEPAD_BUTTON_*
    };
    extern const Phys kPhys[kCount];
    extern const char *const kGame[kCount]; // UP DOWN RIGHT LEFT CROSS SQUARE TRIANGLE CIRCLE L1 L2 L3 R1 R2 R3
    Map current();
}
