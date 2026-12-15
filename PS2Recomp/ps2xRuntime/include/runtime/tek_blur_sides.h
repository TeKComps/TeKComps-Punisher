#pragma once
// TeKComps v1.0.11 (Dec 15, 2026), item 18: the 4:3 screens' sides (title, menus, loading, movies) get a blurred, darker
// copy of the picture instead of black, TeK's choice. Window thread only. Written by the PUNISHER FABLE session.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include "raylib.h"
#include "runtime/ps2_widescreen.h"
#include "runtime/tek_live_settings.h"

namespace tek_blur_sides
{
    inline const char *kSmallFs = R"(#version 330
in vec2 fragTexCoord;
uniform sampler2D texture0;
uniform vec2 cell;   // one output pixel, in the source's texture coordinates
out vec4 finalColor;
void main()
{
    vec3 sum = vec3(0.0);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            sum += texture(texture0, fragTexCoord + ((vec2(x, y) + 0.5) / 8.0 - 0.5) * cell).rgb;
    finalColor = vec4(sum / 64.0, 1.0);
}
)";
    inline const char *kBlurFs = R"(#version 330
in vec2 fragTexCoord;
uniform sampler2D texture0;
uniform vec2 dir;
out vec4 finalColor;
void main()
{
    vec3 sum = vec3(0.0);
    float total = 0.0;
    for (int i = -8; i <= 8; ++i)
    {
        float w = exp(-float(i * i) / 32.0);
        sum += texture(texture0, fragTexCoord + dir * float(i)).rgb * w;
        total += w;
    }
    finalColor = vec4(sum / total, 1.0);
}
)";

    // Draws the sides for a picture that will cover `dst`. Returns false (nothing drawn) when there are none to fill.
    // The whole target-shape area is painted, so call it before the sharp picture.
    inline bool draw(const Texture2D &tex, Rectangle src, Rectangle dst, float screenW, float screenH)
    {
        const tek_live::Values &v = tek_live::values();
        const float target = ps2_widescreen::targetAspect(); // 0 = shape "4:3": black bars, as chosen
        if (!v.blurSides.load(std::memory_order_relaxed) || target <= 0.0f || v.stretch.load(std::memory_order_relaxed) ||
            ps2_widescreen::wideNow() || !tex.id || dst.width < 1.0f || dst.height < 1.0f)
            return false;
        // the same area gameplay fills, so nothing jumps when play starts
        const float h = std::round(std::min(screenH, screenW / target)), w = std::round(std::min(screenW, h * target));
        if (w <= dst.width + 2.0f)
            return false;

        constexpr int kW = 160, kH = 120;
        static Shader s_small{}, s_blur{};
        static RenderTexture2D s_rt[2]{};
        static int s_cellLoc = -1, s_dirLoc = -1;
        static bool s_tried = false, s_ok = false;
        if (!s_tried)
        {
            s_tried = true;
            s_small = LoadShaderFromMemory(nullptr, kSmallFs);
            s_blur = LoadShaderFromMemory(nullptr, kBlurFs);
            for (RenderTexture2D &rt : s_rt)
            {
                rt = LoadRenderTexture(kW, kH);
                SetTextureFilter(rt.texture, TEXTURE_FILTER_BILINEAR);
                SetTextureWrap(rt.texture, TEXTURE_WRAP_CLAMP);
            }
            s_cellLoc = GetShaderLocation(s_small, "cell");
            s_dirLoc = GetShaderLocation(s_blur, "dir");
            s_ok = IsShaderValid(s_small) && IsShaderValid(s_blur) && s_cellLoc >= 0 && s_dirLoc >= 0 &&
                   IsRenderTextureValid(s_rt[0]) && IsRenderTextureValid(s_rt[1]);
            std::fprintf(stderr, "[present] blurred sides: %s\n", s_ok ? "ready" : "not available, black sides");
        }
        if (!s_ok)
            return false;

        const Rectangle all{0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH)};
        const Rectangle flipped{0.0f, 0.0f, static_cast<float>(kW), -static_cast<float>(kH)}; // render textures are upside down
        BeginTextureMode(s_rt[0]);
        BeginShaderMode(s_small);
        const float cell[2] = {src.width / tex.width / kW, src.height / tex.height / kH};
        SetShaderValue(s_small, s_cellLoc, cell, SHADER_UNIFORM_VEC2);
        DrawTexturePro(tex, src, all, Vector2{0, 0}, 0.0f, WHITE);
        EndShaderMode();
        EndTextureMode();
        for (int pass = 0; pass < 4; ++pass) // across, down, across, down; ends in s_rt[0]
        {
            const float dir[2] = {(pass & 1) ? 0.0f : 1.0f / kW, (pass & 1) ? 1.0f / kH : 0.0f};
            BeginTextureMode(s_rt[(pass + 1) & 1]);
            BeginShaderMode(s_blur);
            SetShaderValue(s_blur, s_dirLoc, dir, SHADER_UNIFORM_VEC2);
            DrawTexturePro(s_rt[pass & 1].texture, flipped, all, Vector2{0, 0}, 0.0f, WHITE);
            EndShaderMode();
            EndTextureMode();
        }
        // as wide as the area, top and bottom cut off evenly (the picture keeps its shape)
        const float keep = std::clamp((dst.width / dst.height) / (w / h), 0.1f, 1.0f);
        const Rectangle cut{0.0f, kH * (1.0f - keep) * 0.5f, static_cast<float>(kW), -kH * keep};
        DrawTexturePro(s_rt[0].texture, cut, Rectangle{std::floor((screenW - w) * 0.5f), std::floor((screenH - h) * 0.5f), w, h},
                       Vector2{0, 0}, 0.0f, Color{115, 115, 115, 255}); // 45 % as bright
        return true;
    }
}
