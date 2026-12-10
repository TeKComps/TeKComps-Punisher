#include "runtime/ps2_splash.h"
#include "raylib.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

// TeKComps intro (Dec 5 night, TeK: "a short animated TeKComps logo splash, about 3 seconds, smooth, with a subtle
// sound, skippable with any key/click"). TeK's glitch TEK (tekcomps\brand\tek-mark-512.png, made by
// tools\branding\make-brand-assets.ps1) comes in as three color copies that snap together on the loudest moment of
// TeK's own recorded sound (tekcomps\brand\intro-tek.wav, tools\branding\make-intro-sound.ps1), then "TeKComps"
// fades in under it, then everything fades to black and the game's own intro (Volition / THQ) plays in full.
// v1.0.6 (TeK, Dec 10: "for the public ver take out my sound ... and make it look better for the user. all my builds i
// want to keep that"): the public package has no intro-tek.wav; then the sound is intro-public.wav (made from sine
// waves and noise, tools\branding\make_public_intro_sound.py) with its hit lined up on the logo's snap (measured from
// the file), and the public look: a soft blue glow behind the logo and "Press any key to skip". With intro-tek.wav
// (TeK's builds) everything is as before.
namespace ps2_splash
{
    namespace
    {
        // the timeline in seconds from the first frame drawn
        constexpr double kSoundAt = 0.25; // the sound starts here...
        constexpr double kHitAt = 0.37;   // ...so its loudest moment (0.12 s into it) lands on the logo's snap
        constexpr double kWordAt = 0.75;  // "TeKComps" fades in
        constexpr double kOutAt = 2.55;   // the TV-off ending starts
        constexpr double kFadeOut = 0.45; // done at 3.0 s
        constexpr double kSkipFade = 0.30;

        enum class State
        {
            NotStarted, // the window hasn't drawn it yet
            Running,
            Done // finished, skipped, or off
        };

        std::atomic<State> g_state{State::NotStarted};
        std::mutex g_mutex;
        std::condition_variable g_doneCv;
        std::atomic<int64_t> g_hitNs{0};        // steady clock time of the logo's snap (0 = not yet): the sound's hit lands here
        std::atomic<bool> g_soundStop{false};   // skipped: fade the sound out quickly

        const std::filesystem::path kBrand = std::filesystem::path("tekcomps") / "brand";

        std::filesystem::path pictureFile()
        {
            const char *env = std::getenv("TEK_SPLASH");
            if (env && *env && std::string(env) != "1")
                return std::filesystem::path(env);
            std::error_code ec;
            if (std::filesystem::exists(kBrand / "tek-mark-512.png", ec))
                return kBrand / "tek-mark-512.png";
            return std::filesystem::path("tekcomps") / "splash.png"; // the older still splash
        }

        bool wanted()
        {
            static const bool on = []
            {
                const char *env = std::getenv("TEK_SPLASH");
                if (env && env[0] == '0' && env[1] == '\0')
                {
                    std::fprintf(stderr, "[splash] off (TEK_SPLASH=0)\n");
                    return false;
                }
                std::error_code ec;
                if (!std::filesystem::exists(pictureFile(), ec))
                {
                    std::fprintf(stderr, "[splash] off: no picture at %s\n", pictureFile().string().c_str());
                    return false;
                }
                return true;
            }();
            return on;
        }

        void finish(const char *why)
        {
            if (g_state.exchange(State::Done) != State::Done)
            {
                std::fprintf(stderr, "[splash] %s\n", why);
                std::lock_guard<std::mutex> lock(g_mutex);
                g_doneCv.notify_all();
            }
        }

        // the test runs don't read the PC's keys
        bool keysRead()
        {
            static const bool on = []
            {
                const char *v = std::getenv("VENDETTA_NO_HOST_INPUT");
                return !(v && v[0] != '0');
            }();
            return on;
        }

        bool anyPress()
        {
            if (GetKeyPressed() != 0)
                return true;
            for (int b = 0; b < 3; ++b)
                if (IsMouseButtonPressed(b))
                    return true;
            return IsGamepadAvailable(0) && GetGamepadButtonPressed() != 0;
        }

        int64_t nowNs()
        {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        // the intro sound as 48 kHz-or-any stereo int16 (16-bit PCM WAV, mono or stereo)
        struct Sound
        {
            std::vector<int16_t> lr;
            int rate = 0;
            double hitAt = kHitAt - kSoundAt; // seconds into the sound of its hit (TeK's: 0.12 s, as before)
        };

        // TeK's builds have his recorded sound; the public package doesn't (and gets the public look)
        bool publicLook()
        {
            static const bool pub = []
            {
                std::error_code ec;
                return !std::filesystem::exists(kBrand / "intro-tek.wav", ec);
            }();
            return pub;
        }
        Sound loadSound()
        {
            Sound s;
            std::filesystem::path path = kBrand / "intro-tek.wav";
            std::error_code ec;
            if (!std::filesystem::exists(path, ec))
                path = kBrand / "intro-public.wav";
            if (!std::filesystem::exists(path, ec))
                path = kBrand / "intro.wav";
            std::ifstream in(path, std::ios::binary);
            std::vector<char> d((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            auto u32 = [&](size_t at) { uint32_t x = 0; if (at + 4 <= d.size()) std::memcpy(&x, d.data() + at, 4); return x; };
            auto u16 = [&](size_t at) { uint16_t x = 0; if (at + 2 <= d.size()) std::memcpy(&x, d.data() + at, 2); return x; };
            if (d.size() < 44 || std::memcmp(d.data(), "RIFF", 4) != 0 || std::memcmp(d.data() + 8, "WAVE", 4) != 0)
            {
                std::fprintf(stderr, "[splash] no intro sound (%s)\n", path.string().c_str());
                return s;
            }
            int channels = 0, bits = 0;
            for (size_t at = 12; at + 8 <= d.size();)
            {
                const uint32_t size = u32(at + 4);
                if (std::memcmp(d.data() + at, "fmt ", 4) == 0)
                {
                    channels = u16(at + 10);
                    s.rate = static_cast<int>(u32(at + 12));
                    bits = u16(at + 8) == 1 ? u16(at + 22) : 0;
                }
                else if (std::memcmp(d.data() + at, "data", 4) == 0 && bits == 16 && channels >= 1 && channels <= 2)
                {
                    const size_t frames = std::min<size_t>(size, d.size() - at - 8) / (2u * channels);
                    s.lr.resize(frames * 2u);
                    for (size_t f = 0; f < frames; ++f)
                        for (int c = 0; c < 2; ++c)
                            s.lr[f * 2u + c] = static_cast<int16_t>(u16(at + 8 + (f * channels + std::min(c, channels - 1)) * 2));
                    break;
                }
                at += 8 + size + (size & 1u);
            }
            if (s.rate <= 0)
                s.lr.clear();
            // not TeK's sound: its hit = its loudest 10 ms in the first 1.5 s (lands on the logo's snap)
            if (!s.lr.empty() && path.filename() != "intro-tek.wav")
            {
                const size_t win = static_cast<size_t>(s.rate / 100), frames = s.lr.size() / 2;
                const size_t end = std::min(frames, static_cast<size_t>(s.rate * 3 / 2));
                double best = -1.0;
                for (size_t at = 0; at + win <= end; at += win / 2)
                {
                    double e = 0.0;
                    for (size_t j = at; j < at + win; ++j)
                        e += static_cast<double>(s.lr[j * 2]) * s.lr[j * 2] + static_cast<double>(s.lr[j * 2 + 1]) * s.lr[j * 2 + 1];
                    if (e > best)
                    {
                        best = e;
                        s.hitAt = static_cast<double>(at + win / 2) / s.rate;
                    }
                }
                std::fprintf(stderr, "[splash] the sound's hit is %.3f s in: lined up with the logo's snap\n", s.hitAt);
            }
            std::fprintf(stderr, "[splash] intro sound: %s (%.2f s)\n", s.lr.empty() ? "none (not 16-bit PCM)" : path.string().c_str(),
                         s.lr.empty() ? 0.0 : static_cast<double>(s.lr.size() / 2) / s.rate);
            return s;
        }

        double smooth(double x)
        {
            x = std::clamp(x, 0.0, 1.0);
            return x * x * (3.0 - 2.0 * x);
        }
    }

    void paintFrame(const Texture2D &logo, const Font &font, bool fontLoaded, float screenWidth, float screenHeight,
                    double t, double outStart, double outLen);

    bool active()
    {
        return wanted() && g_state.load() != State::Done;
    }

    void draw(float screenWidth, float screenHeight)
    {
        if (g_state.load() == State::Done)
            return;
        if (!wanted())
        {
            finish("not shown");
            return;
        }
        static Texture2D logo{};
        static Font font{};
        static bool fontLoaded = false;
        static double start = 0.0;
        static double fadeOutFrom = -1.0; // set when skipped
        if (g_state.load() == State::NotStarted)
        {
            logo = LoadTexture(pictureFile().string().c_str());
            if (logo.id == 0)
            {
                finish("off: the picture didn't load");
                return;
            }
            GenTextureMipmaps(&logo);
            SetTextureFilter(logo, TEXTURE_FILTER_TRILINEAR);
            // the PCSX2 renderer's own Roboto (next to the bridge) for the words; raylib's font if missing
            const std::filesystem::path roboto = std::filesystem::path("pcsx2-gs-bridge") / "resources" / "fonts" / "Roboto-Regular.ttf";
            std::error_code ec;
            if (std::filesystem::exists(roboto, ec))
            {
                font = LoadFontEx(roboto.string().c_str(), 128, nullptr, 0);
                fontLoaded = font.texture.id != 0;
                if (fontLoaded)
                {
                    GenTextureMipmaps(&font.texture);
                    SetTextureFilter(font.texture, TEXTURE_FILTER_TRILINEAR);
                }
            }
            start = GetTime();
            g_hitNs.store(nowNs() + static_cast<int64_t>(kHitAt * 1e9));
            g_state.store(State::Running);
            std::fprintf(stderr, "[splash] showing %s (%dx%d)\n", pictureFile().string().c_str(), logo.width, logo.height);
            // TEK_SPLASH_RENDER=<folder>: draw the whole intro at 60 frames a second, 1920x1080, into
            // <folder>\f000.png ... (for a video of it: tools\branding\make-intro-video.ps1). Takes a while; the
            // window waits meanwhile.
            if (const char *dir = std::getenv("TEK_SPLASH_RENDER"); dir && *dir)
            {
                std::error_code ec;
                std::filesystem::create_directories(dir, ec);
                RenderTexture2D rt = LoadRenderTexture(1920, 1080);
                const int frames = static_cast<int>((kOutAt + kFadeOut) * 60.0) + 6;
                for (int i = 0; i < frames; ++i)
                {
                    BeginTextureMode(rt);
                    paintFrame(logo, font, fontLoaded, 1920.0f, 1080.0f, i / 60.0, kOutAt, kFadeOut);
                    EndTextureMode();
                    Image img = LoadImageFromTexture(rt.texture);
                    ImageFlipVertical(&img);
                    char name[32];
                    std::snprintf(name, sizeof(name), "f%03d.png", i);
                    ExportImage(img, (std::filesystem::path(dir) / name).string().c_str());
                    UnloadImage(img);
                }
                UnloadRenderTexture(rt);
                std::fprintf(stderr, "[splash] rendered %d frames (60/s) to %s\n", frames, dir);
                start = GetTime();
                g_hitNs.store(nowNs() + static_cast<int64_t>(kHitAt * 1e9));
            }
        }

        const double t = GetTime() - start;
        if (fadeOutFrom < 0.0 && keysRead() && anyPress())
        {
            fadeOutFrom = std::min(t, kOutAt); // skipped: fade out from here
            g_soundStop.store(true);
        }
        const double outStart = fadeOutFrom >= 0.0 ? fadeOutFrom : kOutAt;
        const double outLen = fadeOutFrom >= 0.0 ? kSkipFade : kFadeOut;
        if (t >= outStart + outLen)
        {
            UnloadTexture(logo);
            if (fontLoaded)
                UnloadFont(font);
            finish(fadeOutFrom >= 0.0 ? "skipped" : "done");
            DrawRectangle(0, 0, static_cast<int>(screenWidth), static_cast<int>(screenHeight), BLACK);
            return;
        }

        // test: TEK_SPLASH_SHOT=<name.png> also draws these moments into an off-screen picture and saves each as
        // <name>-<ms>.png (window captures of a test window behind others come out black)
        static const double kShots[] = {0.12, 0.37, 0.6, 1.1, 1.5, 2.2, 2.68, 2.85};
        static size_t nextShot = 0;
        while (nextShot < std::size(kShots) && t >= kShots[nextShot])
        {
            const double at = kShots[nextShot++];
            if (const char *shot = std::getenv("TEK_SPLASH_SHOT"); shot && *shot)
            {
                std::string base(shot);
                if (base.size() > 4 && base.compare(base.size() - 4, 4, ".png") == 0)
                    base.resize(base.size() - 4);
                const std::string file = base + "-" + std::to_string(static_cast<int>(at * 1000.0 + 0.5)) + "ms.png";
                RenderTexture2D rt = LoadRenderTexture(static_cast<int>(screenWidth), static_cast<int>(screenHeight));
                BeginTextureMode(rt);
                paintFrame(logo, font, fontLoaded, screenWidth, screenHeight, at, outStart, outLen);
                EndTextureMode();
                Image img = LoadImageFromTexture(rt.texture);
                ImageFlipVertical(&img);
                ExportImage(img, file.c_str());
                UnloadImage(img);
                UnloadRenderTexture(rt);
                std::fprintf(stderr, "[splash] test picture %.2f s saved to %s\n", at, file.c_str());
            }
        }
        paintFrame(logo, font, fontLoaded, screenWidth, screenHeight, t, outStart, outLen);
    }

    void paintFrame(const Texture2D &logo, const Font &font, bool fontLoaded, float screenWidth, float screenHeight,
                    double t, double outStart, double outLen)
    {
        DrawRectangle(0, 0, static_cast<int>(screenWidth), static_cast<int>(screenHeight), BLACK);
        const bool skipped = outLen < kFadeOut;
        const double outP = std::clamp((t - outStart) / outLen, 0.0, 1.0); // 0 -> 1 while it leaves
        if (outP >= 1.0)
            return;
        const double fade = skipped ? 1.0 - smooth(outP) : 1.0;
        // the end (not when skipped): an old TV switching off. The picture squashes to a bright line (first 45%),
        // the line shrinks to a dot (to 85%), the dot fades.
        float sy = 1.0f, sx = 1.0f;
        double lineGlow = 0.0;
        if (!skipped && outP > 0.0)
        {
            sy = static_cast<float>(1.0 - smooth(outP / 0.45) * 0.996);
            sx = static_cast<float>(1.0 - smooth((outP - 0.45) / 0.40) * 0.99);
            lineGlow = smooth(outP / 0.30) * (1.0 - smooth((outP - 0.80) / 0.20));
        }

        // the logo: 42% of the window's height, a little above the middle; zooms in from 125% while it comes together,
        // a small punch on the snap, then a slow push in
        const double in = smooth(t / kHitAt);
        const double after = std::max(0.0, t - kHitAt);
        const bool hit = t >= kHitAt;
        const float zoomIn = 1.0f + 0.25f * static_cast<float>(1.0 - in);
        const float punch = 1.0f + (hit ? 0.06f * static_cast<float>(std::exp(-after * 9.0)) : 0.0f);
        const float push = 1.0f + 0.05f * static_cast<float>(smooth(after / 2.4));
        const float baseH = std::min(screenHeight * 0.42f, screenWidth * 0.6f);
        const float h = baseH * zoomIn * punch * push * sy;
        const float w = h / std::max(sy, 0.001f) * sx * static_cast<float>(logo.width) / static_cast<float>(std::max(1, logo.height));
        const float cx = screenWidth * 0.5f, cy = screenHeight * 0.43f;
        const Rectangle src{0.0f, 0.0f, static_cast<float>(logo.width), static_cast<float>(logo.height)};
        const unsigned char a = static_cast<unsigned char>(255.0 * fade * in + 0.5);

        // the public look: a soft blue glow behind the logo, brightest on the snap, then a calm low glow
        if (publicLook())
        {
            const double g = (hit ? 0.10 + 0.22 * std::exp(-after * 4.0) : 0.10 * in) * fade * sy;
            if (g > 0.003)
            {
                const unsigned char ga = static_cast<unsigned char>(255.0 * std::min(1.0, g));
                DrawCircleGradient(static_cast<int>(cx), static_cast<int>(cy), baseH * 0.95f * push * sx, Color{70, 110, 255, ga},
                                   Color{0, 0, 0, 0});
            }
        }

        // color split: wide before the snap, then a soft "breathing" of 0.3-0.9% of the width, wider in the bursts
        const bool burst = (t > 1.05 && t < 1.14) || (t > 1.86 && t < 1.93);
        double spread = (1.0 - in) * 0.10 * w + (hit ? w * (0.003 + 0.006 * (0.5 + 0.5 * std::sin(after * 5.0))) : 2.0);
        if (burst)
            spread += w * 0.025;
        const bool glitchNow = !hit || burst;
        BeginBlendMode(BLEND_ADDITIVE);
        const Color tints[3] = {Color{255, 0, 0, a}, Color{0, 255, 0, a}, Color{0, 0, 255, a}};
        const float offs[3] = {static_cast<float>(-spread), 0.0f, static_cast<float>(spread)};
        constexpr int kSlices = 24;
        const int step = static_cast<int>(t * 25.0);
        for (int k = 0; k < 3; ++k)
        {
            for (int s = 0; s < kSlices; ++s)
            {
                // a slice jumps sideways when its little hash says so in this 40 ms step
                const uint32_t hsh = static_cast<uint32_t>((s * 73856093) ^ (step * 19349663) ^ (k * 83492791));
                float jump = 0.0f;
                if (glitchNow && (hsh % 6u) == 0u)
                    jump = (static_cast<float>(hsh % 200u) / 100.0f - 1.0f) * w * (hit ? 0.06f : 0.05f * static_cast<float>(1.0 - in * 0.5));
                const Rectangle ss{0.0f, src.height * s / kSlices, src.width, src.height / kSlices};
                const Rectangle dd{cx - w * 0.5f + offs[k] + jump, cy - h * 0.5f + h * s / kSlices, w, h / kSlices + 0.5f};
                DrawTexturePro(logo, ss, dd, Vector2{0.0f, 0.0f}, 0.0f, tints[k]);
            }
        }
        // the snap: a short white flash of the logo's own shape
        if (hit && after < 0.35)
        {
            const unsigned char fa = static_cast<unsigned char>(120.0 * std::exp(-after * 10.0) * fade);
            DrawTexturePro(logo, src, Rectangle{cx - w * 0.5f, cy - h * 0.5f, w, h}, Vector2{0.0f, 0.0f}, 0.0f, Color{fa, fa, fa, 255});
        }
        // a light sweep across the letters, 1.25 - 1.85 s: thin upright strips of the logo added again in white, the
        // brightest under a band that moves left to right (it only lights where the letters are)
        if (t > 1.25 && t < 1.85 && outP <= 0.0)
        {
            const double p = smooth((t - 1.25) / 0.6);
            const float band = static_cast<float>(-0.2 + 1.4 * p); // across the logo, 0..1
            constexpr int kStrips = 64;
            for (int s = 0; s < kStrips; ++s)
            {
                const float x = (s + 0.5f) / kStrips;
                const float d = (x - band) / 0.07f;
                const float k = std::exp(-d * d);
                if (k < 0.02f)
                    continue;
                const unsigned char v = static_cast<unsigned char>(110.0f * k * static_cast<float>(fade));
                const Rectangle ss{src.width * s / kStrips, 0.0f, src.width / kStrips, src.height};
                const Rectangle dd{cx - w * 0.5f + w * s / kStrips, cy - h * 0.5f, w / kStrips + 0.5f, h};
                DrawTexturePro(logo, ss, dd, Vector2{0.0f, 0.0f}, 0.0f, Color{v, v, v, 255});
            }
        }
        EndBlendMode();

        // the shockwave on the snap: a thin ring that grows and fades
        if (hit && after < 0.6)
        {
            const float r = baseH * (0.35f + 1.1f * static_cast<float>(smooth(after / 0.6)));
            const unsigned char ra = static_cast<unsigned char>(90.0 * (1.0 - smooth(after / 0.6)) * fade);
            DrawRing(Vector2{cx, cy}, r, r + std::max(2.0f, screenHeight * 0.003f), 0.0f, 360.0f, 96, Color{255, 255, 255, ra});
        }

        // the TV-off line and dot
        if (lineGlow > 0.0)
        {
            const float lw = screenWidth * 0.5f * sx, lh = std::max(2.0f, screenHeight * 0.003f);
            const unsigned char la = static_cast<unsigned char>(255.0 * lineGlow);
            DrawRectangleRec(Rectangle{cx - lw * 0.5f, cy - lh * 0.5f, lw, lh}, Color{235, 240, 255, la});
            DrawRectangleRec(Rectangle{cx - lw * 0.5f, cy - lh * 2.5f, lw, lh * 5.0f}, Color{120, 150, 255, static_cast<unsigned char>(la * 0.25)});
        }

        // "TeKComps" decodes letter by letter (scrambled characters settle into place), then a small "presents"
        const double wa = smooth((t - kWordAt) / 0.25) * fade * (outP > 0.0 && !skipped ? 1.0 - smooth(outP / 0.3) : 1.0);
        if (wa > 0.0)
        {
            static const char kWord[] = "TeKComps";
            static const char kGlyphs[] = "ABCDEFGHJKLMNPQRSTUVWXYZ0123456789#%&*+=?";
            std::string word = kWord;
            const int step2 = static_cast<int>(t * 30.0);
            for (size_t i = 0; i < word.size(); ++i)
            {
                const double settle = kWordAt + 0.08 + 0.065 * static_cast<double>(i);
                if (t < settle)
                    word[i] = kGlyphs[(step2 * 7 + static_cast<int>(i) * 13) % (sizeof(kGlyphs) - 1)];
            }
            const float size = std::max(22.0f, screenHeight * 0.06f);
            const float spacing = size * 0.10f;
            const float y = cy + baseH * push * 0.5f + screenHeight * 0.02f;
            const Color white{242, 244, 250, static_cast<unsigned char>(wa * 255.0)};
            const double pa = smooth((t - (kWordAt + 0.7)) / 0.4) * wa;
            const Color dim{170, 172, 184, static_cast<unsigned char>(pa * 230.0)};
            const char *line = "presents";
            const float size2 = std::max(14.0f, screenHeight * 0.024f);
            if (fontLoaded)
            {
                // measured on the real word so the scrambled letters don't make it jump
                const Vector2 m = MeasureTextEx(font, kWord, size, spacing);
                DrawTextEx(font, word.c_str(), Vector2{cx - m.x * 0.5f, y}, size, spacing, white);
                const Vector2 m2 = MeasureTextEx(font, line, size2, size2 * 0.25f);
                DrawTextEx(font, line, Vector2{cx - m2.x * 0.5f, y + m.y + screenHeight * 0.008f}, size2, size2 * 0.25f, dim);
            }
            else
            {
                const int s = static_cast<int>(size), s2 = static_cast<int>(size2);
                DrawText(word.c_str(), static_cast<int>(cx - MeasureText(kWord, s) * 0.5f), static_cast<int>(y), s, white);
                DrawText(line, static_cast<int>(cx - MeasureText(line, s2) * 0.5f), static_cast<int>(y + s * 1.1f), s2, dim);
            }
        }

        // the public look: "Press any key to skip", small and dim at the bottom (in at 0.6 s, out with the rest)
        if (publicLook())
        {
            const double ka = smooth((t - 0.6) / 0.4) * fade * (outP > 0.0 && !skipped ? 1.0 - smooth(outP / 0.25) : 1.0);
            if (ka > 0.0)
            {
                const char *hint = "Press any key to skip";
                const float hs = std::max(13.0f, screenHeight * 0.019f);
                const Color hc{150, 154, 168, static_cast<unsigned char>(ka * 190.0)};
                const float hy = screenHeight * 0.93f - hs;
                if (fontLoaded)
                {
                    const Vector2 m = MeasureTextEx(font, hint, hs, hs * 0.12f);
                    DrawTextEx(font, hint, Vector2{cx - m.x * 0.5f, hy}, hs, hs * 0.12f, hc);
                }
                else
                    DrawText(hint, static_cast<int>(cx - MeasureText(hint, static_cast<int>(hs)) * 0.5f), static_cast<int>(hy),
                             static_cast<int>(hs), hc);
            }
        }
    }

    void mixSound(int16_t *stereo, size_t frames, int rate)
    {
        static const Sound sound = []
        {
            if (!wanted())
                return Sound{};
            return loadSound();
        }();
        static double position = -1.0; // in the sound's frames; -1 = not started
        static bool finishedSound = false;
        static float stopGain = 1.0f;
        if (finishedSound || sound.lr.empty() || !stereo || rate <= 0)
            return;
        const int64_t hitNs = g_hitNs.load(std::memory_order_relaxed);
        if (hitNs == 0)
            return;
        const int64_t startNs = hitNs - static_cast<int64_t>(sound.hitAt * 1e9);
        const double step = static_cast<double>(sound.rate) / rate;
        if (position < 0.0)
        {
            const double late = static_cast<double>(nowNs() - startNs) / 1e9; // < 0: not yet
            if (late < -static_cast<double>(frames) / rate)
                return;
            // the audio may have started later than the picture: begin where the sound should be by now
            position = std::max(0.0, late) * sound.rate;
            std::fprintf(stderr, "[splash] intro sound playing (%.0f ms after its time)\n", std::max(0.0, late) * 1000.0);
        }
        const size_t total = sound.lr.size() / 2;
        for (size_t i = 0; i < frames; ++i, position += step)
        {
            if (g_soundStop.load(std::memory_order_relaxed))
                stopGain = std::max(0.0f, stopGain - 1.0f / (0.12f * rate)); // skipped: out in 120 ms
            const size_t k = static_cast<size_t>(position);
            if (k + 1 >= total || stopGain <= 0.0f)
            {
                finishedSound = true;
                return;
            }
            const double frac = position - static_cast<double>(k);
            for (int c = 0; c < 2; ++c)
            {
                const double v = (sound.lr[k * 2 + c] * (1.0 - frac) + sound.lr[(k + 1) * 2 + c] * frac) * stopGain;
                stereo[i * 2u + c] = static_cast<int16_t>(std::clamp(stereo[i * 2u + c] + v, -32768.0, 32767.0));
            }
        }
    }

    void waitUntilDone(double maxSeconds)
    {
        if (!wanted())
            return;
        const auto t0 = std::chrono::steady_clock::now();
        std::unique_lock<std::mutex> lock(g_mutex);
        const bool done = g_doneCv.wait_for(lock, std::chrono::duration<double>(maxSeconds),
                                            [] { return g_state.load() == State::Done; });
        const double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (waited >= 0.05 || !done)
            std::fprintf(stderr, "[splash] the game's intro waited %.1f s for the splash%s\n", waited,
                         done ? "" : " (gave up)");
    }
}
