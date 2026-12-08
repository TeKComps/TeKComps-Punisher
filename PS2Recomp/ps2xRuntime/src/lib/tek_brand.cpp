// TeKComps branding on the title screen: see include/runtime/tek_brand.h
#include "runtime/tek_brand.h"
#include "runtime/tek_version.h"
#include "runtime/tek_live_settings.h"
#include "raylib.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <chrono>
#include <cmath>
#include <deque>
#include <mutex>
#include <utility>
#include <vector>

namespace tek_brand
{
    namespace
    {
        // 0 before the front end, 1 the title screen is up, 2 gone (pressed / a level)
        std::atomic<int> g_phase{0};
        std::atomic<bool> g_wasPressed{false};

        bool wanted()
        {
            static const bool on = []
            {
                const char *e = std::getenv("TEK_TITLE_TAG");
                return !(e && e[0] == '0');
            }();
            return on;
        }
    }

    void noteCreditsFile(const char *upperPath); // the credits card (below)

    void noteFile(const char *upperPath)
    {
        if (upperPath)
            noteCreditsFile(upperPath);
        if (!upperPath || !wanted())
            return;
        if (std::strstr(upperPath, "\\DATA\\SHIPPING\\"))
        {
            if (g_phase.exchange(2) == 1)
                std::fprintf(stderr, "[brand] title tag off (a level is loading)\n");
        }
        else if (std::strstr(upperPath, "\\DATA\\EXTRAS\\"))
        {
            int expected = 0;
            if (g_phase.compare_exchange_strong(expected, 1))
                std::fprintf(stderr, "[brand] title screen: the TeKComps Edition tag shows until the first button\n");
        }
    }

    void noteCreditsButton(); // the credits card (below)

    void notePadButtons(uint16_t buttons)
    {
        const bool pressed = buttons != 0xFFFFu;
        const bool was = g_wasPressed.exchange(pressed);
        if (pressed && !was)
            noteCreditsButton();
        if (pressed && !was && g_phase.load() == 1)
        {
            g_phase.store(2);
            std::fprintf(stderr, "[brand] title tag off (button 0x%04X)\n", static_cast<unsigned>(~buttons & 0xFFFFu));
        }
    }

    void drawTitleTag(float screenWidth, float screenHeight)
    {
        if (!wanted())
            return;
        static double shownAt = -1.0, goneAt = -1.0;
        const int phase = g_phase.load();
        if (phase == 0 || (phase == 2 && shownAt < 0.0))
            return;
        const double now = GetTime();
        if (shownAt < 0.0)
            shownAt = now;
        if (phase == 2 && goneAt < 0.0)
            goneAt = now;
        double a = std::clamp((now - shownAt - 0.3) / 0.6, 0.0, 1.0); // fades in over 0.6 s
        if (goneAt >= 0.0)
            a = std::min(a, 1.0 - std::clamp((now - goneAt) / 0.3, 0.0, 1.0));
        a = a * a * (3.0 - 2.0 * a);
        static Texture2D mark{};
        static Font font{};
        static bool loaded = false, fontOk = false;
        if (!loaded)
        {
            loaded = true;
            const std::filesystem::path p = std::filesystem::path("tekcomps") / "brand" / "tek-mark-512.png";
            std::error_code ec;
            if (std::filesystem::exists(p, ec))
            {
                mark = LoadTexture(p.string().c_str());
                if (mark.id)
                {
                    GenTextureMipmaps(&mark);
                    SetTextureFilter(mark, TEXTURE_FILTER_TRILINEAR);
                }
            }
            const std::filesystem::path roboto = std::filesystem::path("pcsx2-gs-bridge") / "resources" / "fonts" / "Roboto-Regular.ttf";
            if (std::filesystem::exists(roboto, ec))
            {
                font = LoadFontEx(roboto.string().c_str(), 64, nullptr, 0);
                fontOk = font.texture.id != 0;
                if (fontOk)
                {
                    GenTextureMipmaps(&font.texture);
                    SetTextureFilter(font.texture, TEXTURE_FILTER_TRILINEAR);
                }
            }
        }
        if (a <= 0.0)
            return;

        auto paint = [&]() {
        // lower right: the TEK mark, then "TeKComps Edition" with the version under it; about 7% of the height
        const float unit = screenHeight / 1080.0f;
        const float logoH = 64.0f * unit, margin = 28.0f * unit;
        const float size1 = 22.0f * unit, size2 = 16.0f * unit;
        const char *line1 = "TeKComps Edition";
        char line2[48];
        std::snprintf(line2, sizeof(line2), "%s", tek_version::kVersion);
        const Vector2 m1 = fontOk ? MeasureTextEx(font, line1, size1, size1 * 0.06f) : Vector2{static_cast<float>(MeasureText(line1, static_cast<int>(size1))), size1};
        const Vector2 m2 = fontOk ? MeasureTextEx(font, line2, size2, size2 * 0.06f) : Vector2{static_cast<float>(MeasureText(line2, static_cast<int>(size2))), size2};
        const float textW = std::max(m1.x, m2.x);
        const float right = screenWidth - margin, bottom = screenHeight - margin;
        const float textX = right - textW;
        const float logoX = textX - 10.0f * unit - logoH;
        const float logoY = bottom - logoH;
        const unsigned char al = static_cast<unsigned char>(a * 235.0);
        // a soft dark plate so it reads on any picture
        DrawRectangleRounded(Rectangle{logoX - 12.0f * unit, logoY - 8.0f * unit, right - logoX + 24.0f * unit, logoH + 16.0f * unit},
                             0.35f, 8, Color{0, 0, 0, static_cast<unsigned char>(a * 120.0)});
        if (mark.id)
            DrawTexturePro(mark, Rectangle{0, 0, static_cast<float>(mark.width), static_cast<float>(mark.height)},
                           Rectangle{logoX, logoY, logoH, logoH}, Vector2{0, 0}, 0.0f, Color{255, 255, 255, al});
        const float textTop = logoY + (logoH - (m1.y + m2.y + 2.0f * unit)) * 0.5f;
        const Color white{242, 244, 250, al}, dim{180, 182, 194, static_cast<unsigned char>(a * 210.0)};
        if (fontOk)
        {
            DrawTextEx(font, line1, Vector2{textX, textTop}, size1, size1 * 0.06f, white);
            DrawTextEx(font, line2, Vector2{textX, textTop + m1.y + 2.0f * unit}, size2, size2 * 0.06f, dim);
        }
        else
        {
            DrawText(line1, static_cast<int>(textX), static_cast<int>(textTop), static_cast<int>(size1), white);
            DrawText(line2, static_cast<int>(textX), static_cast<int>(textTop + size1 + 2.0f * unit), static_cast<int>(size2), dim);
        }

        };
        paint();

        // test picture: the tag alone on a see-through background, window-sized (window captures of a test window
        // behind others come out black); lay it over the game's own picture of that moment to see both
        static bool shotDone = false;
        if (!shotDone && now - shownAt >= 1.5)
        {
            shotDone = true;
            if (const char *shot = std::getenv("TEK_TITLE_TAG_SHOT"); shot && *shot)
            {
                RenderTexture2D rt = LoadRenderTexture(static_cast<int>(screenWidth), static_cast<int>(screenHeight));
                BeginTextureMode(rt);
                ClearBackground(BLANK);
                paint();
                EndTextureMode();
                Image img = LoadImageFromTexture(rt.texture);
                ImageFlipVertical(&img);
                ExportImage(img, shot);
                UnloadImage(img);
                UnloadRenderTexture(rt);
                std::fprintf(stderr, "[brand] title tag picture saved to %s\n", shot);
            }
        }
    }
}

namespace tek_brand
{
    namespace
    {
        constexpr uint64_t kLoadBytes = 3ull * 1024 * 1024; // in the last second: a load, not streaming
        struct Range { uint32_t first, end; };
        std::mutex g_rangeMutex;
        std::vector<Range> g_levelRanges; // \DATA\SHIPPING\ files seen so far
        // reads in level files: a ring of (time, bytes) for the last second
        std::mutex g_readMutex;
        std::deque<std::pair<double, uint64_t>> g_reads;
        std::atomic<double> g_lastBulkAt{-100.0};
        std::atomic<double> g_bulkSince{-1.0};

        double clockSeconds()
        {
            using namespace std::chrono;
            static const steady_clock::time_point t0 = steady_clock::now();
            return duration<double>(steady_clock::now() - t0).count();
        }
        bool spinnerWanted()
        {
            static const bool on = []
            {
                const char *e = std::getenv("TEK_LOAD_SPINNER");
                // on by default (tested Dec 7, 2026: shows while a level loads); TEK_LOAD_SPINNER=0 turns it off
                return !(e && e[0] == '0');
            }();
            return on;
        }
    }

    void noteCreditsRange(const char *upperPath, uint32_t firstSector, uint32_t sectors); // the credits card (below)
    void noteCreditsRead(uint64_t firstSector);

    void noteFileRange(const char *upperPath, uint32_t firstSector, uint32_t sectors)
    {
        if (upperPath)
            noteCreditsRange(upperPath, firstSector, sectors);
        if (!upperPath || !spinnerWanted() || !std::strstr(upperPath, "\\DATA\\SHIPPING\\"))
            return;
        std::lock_guard<std::mutex> lock(g_rangeMutex);
        for (const Range &r : g_levelRanges)
            if (r.first == firstSector)
                return;
        g_levelRanges.push_back(Range{firstSector, firstSector + sectors});
    }

    void noteDiscRead(uint64_t firstSector, uint64_t bytes)
    {
        noteCreditsRead(firstSector);
        if (!spinnerWanted())
            return;
        bool inLevel = false;
        {
            std::lock_guard<std::mutex> lock(g_rangeMutex);
            for (const Range &r : g_levelRanges)
                if (firstSector >= r.first && firstSector < r.end)
                {
                    inLevel = true;
                    break;
                }
        }
        if (!inLevel)
            return;
        const double now = clockSeconds();
        uint64_t total = 0;
        {
            std::lock_guard<std::mutex> lock(g_readMutex);
            g_reads.emplace_back(now, bytes);
            while (!g_reads.empty() && g_reads.front().first < now - 1.0)
                g_reads.pop_front();
            for (const auto &r : g_reads)
                total += r.second;
        }
        if (total >= kLoadBytes)
        {
            if (g_lastBulkAt.load() < now - 0.8)
                g_bulkSince.store(now);
            g_lastBulkAt.store(now);
        }
    }

    void drawLoadSpinner(float screenWidth, float screenHeight)
    {
        if (!spinnerWanted())
            return;
        static double fade = 0.0, lastFrame = -1.0, shownAt = -1.0;
        static bool on = false;
        static double loggedFrom = -1.0;
        const double now = clockSeconds();
        const double dt = lastFrame < 0.0 ? 0.0 : std::min(0.1, now - lastFrame);
        lastFrame = now;
        const double since = g_bulkSince.load(), last = g_lastBulkAt.load();
        const bool loading = since >= 0.0 && now - last < 0.8 && now - since >= 0.5;
        if (loading && !on)
        {
            on = true;
            shownAt = now;
            loggedFrom = since;
            std::fprintf(stderr, "[brand] loading: spinner on\n");
        }
        else if (!loading && on && now - shownAt >= 1.0)
        {
            on = false;
            std::fprintf(stderr, "[brand] loading: spinner off after %.1f s\n", now - loggedFrom);
        }
        fade = std::clamp(fade + (on ? dt : -dt) / 0.3, 0.0, 1.0);
        if (fade <= 0.0)
            return;
        static Texture2D mark{};
        static bool loaded = false;
        if (!loaded)
        {
            loaded = true;
            const std::filesystem::path p = std::filesystem::path("tekcomps") / "brand" / "tek-mark-512.png";
            std::error_code ec;
            if (std::filesystem::exists(p, ec))
            {
                mark = LoadTexture(p.string().c_str());
                if (mark.id)
                {
                    GenTextureMipmaps(&mark);
                    SetTextureFilter(mark, TEXTURE_FILTER_TRILINEAR);
                }
            }
        }
        auto paint = [&](double a)
        {
            const float unit = screenHeight / 1080.0f;
            const float r = 34.0f * unit, margin = 30.0f * unit;
            const Vector2 c{screenWidth - margin - r, screenHeight - margin - r};
            DrawCircleV(c, r + 6.0f * unit, Color{0, 0, 0, static_cast<unsigned char>(a * 120.0)});
            if (mark.id)
            {
                const float m = r * 1.25f;
                DrawTexturePro(mark, Rectangle{0, 0, static_cast<float>(mark.width), static_cast<float>(mark.height)},
                               Rectangle{c.x - m * 0.5f, c.y - m * 0.5f, m, m}, Vector2{0, 0}, 0.0f,
                               Color{255, 255, 255, static_cast<unsigned char>(a * 235.0)});
            }
            // the turning ring: a faint full circle and a bright 100-degree arc going round once a second
            const float start = static_cast<float>(std::fmod(now * 360.0, 360.0));
            DrawRing(c, r - 2.5f * unit, r, 0.0f, 360.0f, 64, Color{255, 255, 255, static_cast<unsigned char>(a * 40.0)});
            DrawRing(c, r - 2.5f * unit, r, start, start + 100.0f, 32,
                     Color{91, 155, 255, static_cast<unsigned char>(a * 230.0)});
        };
        paint(fade * fade * (3.0 - 2.0 * fade));
        // test: TEK_LOAD_SPINNER_SHOT=<file.png> saves the spinner alone (on dark gray) once, 0.5 s after it first shows
        static bool shotDone = false;
        if (!shotDone && on && now - shownAt >= 0.5)
        {
            shotDone = true;
            if (const char *shot = std::getenv("TEK_LOAD_SPINNER_SHOT"); shot && *shot)
            {
                RenderTexture2D rt = LoadRenderTexture(static_cast<int>(screenWidth), static_cast<int>(screenHeight));
                BeginTextureMode(rt);
                ClearBackground(Color{40, 40, 44, 255});
                paint(1.0);
                EndTextureMode();
                Image img = LoadImageFromTexture(rt.texture);
                ImageFlipVertical(&img);
                ExportImage(img, shot);
                UnloadImage(img);
                UnloadRenderTexture(rt);
                std::fprintf(stderr, "[brand] spinner picture saved to %s\n", shot);
            }
        }
    }
}
// ---- the credits card (tek_brand.h) -------------------------------------------------------------------------
namespace tek_brand
{
    namespace
    {
        bool creditsWanted()
        {
            static const bool on = []
            {
                const char *e = std::getenv("TEK_CREDITS_CARD");
                return !(e && e[0] == '0');
            }();
            return on;
        }
        // 0 nothing, 1 the credits movie is playing, 2 it ended: the card shows, 3 the card was shown
        std::atomic<int> g_credits{0};
        std::atomic<double> g_creditsLastRead{-1.0};
        std::atomic<bool> g_creditsButton{false};
        std::mutex g_creditsMutex;
        std::vector<Range> g_creditsRanges;

        bool isCredits(const char *upperPath) { return std::strstr(upperPath, "\\MOVIES\\CREDIT") != nullptr; }
    }

    void noteCreditsFile(const char *upperPath)
    {
        if (!creditsWanted())
            return;
        if (isCredits(upperPath))
        {
            const int was = g_credits.exchange(1);
            g_creditsLastRead.store(clockSeconds());
            if (was != 1)
                std::fprintf(stderr, "[brand] credits movie started (%s)\n", upperPath);
        }
        else if (std::strstr(upperPath, "\\MOVIES\\"))
        {
            // another movie after the credits movie: it ended (or was skipped)
            int expected = 1;
            if (g_credits.compare_exchange_strong(expected, 2))
                std::fprintf(stderr, "[brand] credits movie ended (next file %s): credits card\n", upperPath);
        }
    }

    void noteCreditsRange(const char *upperPath, uint32_t firstSector, uint32_t sectors)
    {
        if (!creditsWanted() || !isCredits(upperPath))
            return;
        std::lock_guard<std::mutex> lock(g_creditsMutex);
        for (const Range &r : g_creditsRanges)
            if (r.first == firstSector)
                return;
        g_creditsRanges.push_back(Range{firstSector, firstSector + sectors});
    }

    void noteCreditsRead(uint64_t)
    {
        // not used: the title's music keeps reading the disc after the movie ends, so reads can't tell when it ended;
        // the movie's own per-frame calls do (noteMovieFrame)
    }

    void noteCreditsButton() { g_creditsButton.store(true); }

    void noteMovieFrame()
    {
        if (g_credits.load(std::memory_order_relaxed) == 1)
            g_creditsLastRead.store(clockSeconds());
    }

    void drawCreditsCard(float screenWidth, float screenHeight)
    {
        if (!creditsWanted())
            return;
        const double now = clockSeconds();
        static double shownAt = -1.0, closeAt = -1.0, lastFrame = -1.0;
        static const double testAt = []
        {
            const char *e = std::getenv("TEK_CREDITS_CARD_AT");
            return (e && *e) ? std::atof(e) : -1.0;
        }();
        static double firstFrame = -1.0;
        if (firstFrame < 0.0)
            firstFrame = now;
        if (testAt >= 0.0 && now - firstFrame >= testAt)
        {
            int expected = 0;
            if (g_credits.compare_exchange_strong(expected, 2))
                std::fprintf(stderr, "[brand] credits card (test, TEK_CREDITS_CARD_AT)\n");
        }
        // the movie's disc reads stopped (it ended or was skipped and nothing else was opened yet); a paused game
        // (F1 menu, background pause) stops the reads too, so that time does not count
        static double pausedSince = -1.0;
        if (tek_live::paused())
        {
            if (pausedSince < 0.0)
                pausedSince = now;
        }
        else if (pausedSince >= 0.0)
        {
            if (g_credits.load() == 1)
                g_creditsLastRead.store(g_creditsLastRead.load() + (now - pausedSince));
            pausedSince = -1.0;
        }
        if (pausedSince < 0.0 && g_credits.load() == 1 && now - g_creditsLastRead.load() > 1.0)
        {
            int expected = 1;
            if (g_credits.compare_exchange_strong(expected, 2))
                std::fprintf(stderr, "[brand] credits movie ended (its frames stopped): credits card\n");
        }
        if (g_credits.load() != 2)
        {
            lastFrame = now;
            return;
        }
        if (shownAt < 0.0)
        {
            shownAt = now;
            closeAt = -1.0;
            g_creditsButton.store(false);
        }
        if (closeAt < 0.0)
        {
            if (now - shownAt >= 9.0)
                closeAt = now;
            else if (g_creditsButton.exchange(false) && now - shownAt >= 1.5)
            {
                closeAt = now;
                std::fprintf(stderr, "[brand] credits card closed by a button after %.1f s\n", now - shownAt);
            }
        }
        double a = std::clamp((now - shownAt) / 0.8, 0.0, 1.0);
        if (closeAt >= 0.0)
            a = std::min(a, 1.0 - std::clamp((now - closeAt) / 0.6, 0.0, 1.0));
        if (closeAt >= 0.0 && now - closeAt >= 0.6)
        {
            g_credits.store(3);
            shownAt = -1.0;
            std::fprintf(stderr, "[brand] credits card done\n");
            return;
        }
        a = a * a * (3.0 - 2.0 * a);
        lastFrame = now;

        static Texture2D tile{};
        static Font font{}, bold{};
        static bool loaded = false, fontOk = false, boldOk = false;
        if (!loaded)
        {
            loaded = true;
            std::error_code ec;
            const std::filesystem::path p = std::filesystem::path("tekcomps") / "brand" / "tek-logo-1024.png";
            if (std::filesystem::exists(p, ec))
            {
                tile = LoadTexture(p.string().c_str());
                if (tile.id)
                {
                    GenTextureMipmaps(&tile);
                    SetTextureFilter(tile, TEXTURE_FILTER_TRILINEAR);
                }
            }
            const std::filesystem::path fonts = std::filesystem::path("pcsx2-gs-bridge") / "resources" / "fonts";
            const std::filesystem::path regular = fonts / "Roboto-Regular.ttf";
            if (std::filesystem::exists(regular, ec))
            {
                font = LoadFontEx(regular.string().c_str(), 96, nullptr, 0);
                fontOk = font.texture.id != 0;
                if (fontOk)
                {
                    GenTextureMipmaps(&font.texture);
                    SetTextureFilter(font.texture, TEXTURE_FILTER_TRILINEAR);
                }
            }
            for (const char *name : {"Roboto-Bold.ttf", "Roboto-Medium.ttf"})
            {
                const std::filesystem::path b = fonts / name;
                if (!boldOk && std::filesystem::exists(b, ec))
                {
                    bold = LoadFontEx(b.string().c_str(), 96, nullptr, 0);
                    boldOk = bold.texture.id != 0;
                    if (boldOk)
                    {
                        GenTextureMipmaps(&bold.texture);
                        SetTextureFilter(bold.texture, TEXTURE_FILTER_TRILINEAR);
                    }
                }
            }
            if (!boldOk && fontOk)
            {
                bold = font;
                boldOk = true;
            }
        }

        auto paint = [&](double alpha)
        {
            const float unit = screenHeight / 1080.0f;
            const unsigned char al = static_cast<unsigned char>(alpha * 255.0);
            DrawRectangle(0, 0, static_cast<int>(screenWidth), static_cast<int>(screenHeight), Color{0, 0, 0, static_cast<unsigned char>(alpha * 200.0)});
            const float cx = screenWidth * 0.5f;
            float y = screenHeight * 0.5f - 250.0f * unit;
            const float logo = 190.0f * unit;
            if (tile.id)
                DrawTexturePro(tile, Rectangle{0, 0, static_cast<float>(tile.width), static_cast<float>(tile.height)},
                               Rectangle{cx - logo * 0.5f, y, logo, logo}, Vector2{0, 0}, 0.0f, Color{255, 255, 255, al});
            y += logo + 26.0f * unit;
            auto line = [&](const char *text, const Font &f, bool ok, float size, Color c, float gap)
            {
                const float spacing = size * 0.04f;
                const Vector2 m = ok ? MeasureTextEx(f, text, size, spacing) : Vector2{static_cast<float>(MeasureText(text, static_cast<int>(size))), size};
                if (ok)
                    DrawTextEx(f, text, Vector2{cx - m.x * 0.5f, y}, size, spacing, c);
                else
                    DrawText(text, static_cast<int>(cx - m.x * 0.5f), static_cast<int>(y), static_cast<int>(size), c);
                y += m.y + gap * unit;
            };
            const Color white{242, 244, 250, al}, dim{176, 180, 194, static_cast<unsigned char>(alpha * 230.0)};
            const Color red{232, 52, 58, al};
            line("TeKComps Edition", bold, boldOk, 54.0f * unit, white, 4.0f);
            line(tek_version::kVersion, font, fontOk, 24.0f * unit, dim, 22.0f);
            line("PC version by TeK, built with Claude", font, fontOk, 30.0f * unit, white, 30.0f);
            line("The Punisher (2005) by Volition, published by THQ. The Punisher is a Marvel character.", font, fontOk, 21.0f * unit, dim, 6.0f);
            line("Made with PS2Recomp, PCSX2 and other open-source parts: see LICENSES AND CREDITS.txt", font, fontOk, 21.0f * unit, dim, 34.0f);
            line("Thanks for playing", bold, boldOk, 34.0f * unit, red, 0.0f);
        };
        paint(a);

        static bool shotDone = false;
        if (!shotDone && now - shownAt >= 2.0)
        {
            shotDone = true;
            if (const char *shot = std::getenv("TEK_CREDITS_CARD_SHOT"); shot && *shot)
            {
                RenderTexture2D rt = LoadRenderTexture(static_cast<int>(screenWidth), static_cast<int>(screenHeight));
                BeginTextureMode(rt);
                ClearBackground(Color{30, 34, 40, 255}); // a stand-in for the game's picture behind it
                paint(1.0);
                EndTextureMode();
                Image img = LoadImageFromTexture(rt.texture);
                ImageFlipVertical(&img);
                ExportImage(img, shot);
                UnloadImage(img);
                UnloadRenderTexture(rt);
                std::fprintf(stderr, "[brand] credits card picture saved to %s\n", shot);
            }
        }
    }
}