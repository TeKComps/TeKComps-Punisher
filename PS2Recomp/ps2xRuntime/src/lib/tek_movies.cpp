#include <cctype>
// TeKComps: HD movies over the game's own movie player (tek_movies.h). Dec 7, 2026.
#include "runtime/tek_blur_sides.h"
#include "runtime/tek_movies.h"
#include "raylib.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tek_movies
{
    namespace
    {
        double clockSeconds()
        {
            using namespace std::chrono;
            static const steady_clock::time_point t0 = steady_clock::now();
            return duration<double>(steady_clock::now() - t0).count();
        }

        bool wanted()
        {
            static const bool on = []
            {
                const char *e = std::getenv("TEK_HD_MOVIES");
                return !(e && e[0] == '0');
            }();
            return on;
        }

        std::string gameDir()
        {
            std::string d = GetApplicationDirectory();
            if (!d.empty() && d.back() != '\\' && d.back() != '/')
                d.push_back('\\');
            return d;
        }

        // One movie being shown: ffmpeg's pictures are read on a thread and handed to the main thread by time.
        struct Movie
        {
            std::string name, file;
            int w = 0, h = 0;
            double fps = 30.0;
            tek_movies_proc::Proc *proc = nullptr;
            std::thread reader;
            std::atomic<bool> stopping{false};
            std::atomic<double> clockStart{-1.0}; // set on the game's first movie step
            std::atomic<double> lastStep{-1.0};   // the game's last movie step
            std::mutex m;
            std::vector<unsigned char> ready; // the newest picture due on screen
            bool readyNew = false;
            int readyIndex = -1;
            std::atomic<bool> ended{false};
        };

        std::mutex g_mutex; // guards g_movie (the pointer)
        std::shared_ptr<Movie> g_movie;
        std::atomic<bool> g_active{false};

        void readLoop(std::shared_ptr<Movie> mv)
        {
            const size_t bytes = static_cast<size_t>(mv->w) * mv->h * 4u;
            std::vector<unsigned char> buf(bytes);
            static const bool log = std::getenv("TEK_HD_MOVIES_LOG") != nullptr;
            for (int i = 0; !mv->stopping.load(); ++i)
            {
                if (!tek_movies_proc::readExact(mv->proc, buf.data(), bytes))
                    break;
                const double due = i / mv->fps;
                // wait for the game's movie clock (it starts on the game's first movie step)
                for (;;)
                {
                    if (mv->stopping.load())
                        return;
                    const double start = mv->clockStart.load();
                    if (start >= 0.0 && clockSeconds() - start >= due)
                        break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
                const double late = clockSeconds() - mv->clockStart.load() - due;
                if (late > 2.0 / mv->fps)
                    continue; // fell behind (a stall): drop this picture, the next one is closer to its time
                {
                    std::lock_guard<std::mutex> lock(mv->m);
                    mv->ready.swap(buf);
                    if (buf.size() != bytes)
                        buf.resize(bytes);
                    mv->readyNew = true;
                    mv->readyIndex = i;
                }
                if (log && i % 30 == 0)
                    std::fprintf(stderr, "[hdmovie] %s picture %d at %.3f s (%.1f ms late)\n", mv->name.c_str(), i, due, late * 1000.0);
            }
            mv->ended.store(true);
        }

        void stopMovie(std::shared_ptr<Movie> mv, const char *why)
        {
            if (!mv)
                return;
            mv->stopping.store(true);
            tek_movies_proc::stop(mv->proc); // ends ffmpeg: the reader's pipe read returns
            mv->proc = nullptr;
            if (mv->reader.joinable())
                mv->reader.join();
            // (Dec 7) how long it played, for the refresh-rate tests: the game's movie clock since its first step, and
            // the last picture handed to the screen
            const double start = mv->clockStart.load();
            int last = -1;
            {
                std::lock_guard<std::mutex> lock(mv->m);
                last = mv->readyIndex;
            }
            std::fprintf(stderr, "[hdmovie] %s: %s (played %.2f s, last picture %d = %.2f s)\n", mv->name.c_str(), why,
                         start >= 0.0 ? clockSeconds() - start : 0.0, last, last >= 0 ? last / mv->fps : 0.0);
        }

        // the replacement for "brief\bf_nyc~1.bik": movies\brief\bf_nyc~1.<any extension>
        std::string findReplacement(const std::string &guestName)
        {
            std::string rel = guestName;
            std::replace(rel.begin(), rel.end(), '/', '\\');
            const size_t dot = rel.find_last_of('.');
            const std::string stem = dot == std::string::npos ? rel : rel.substr(0, dot);
            for (const char *ext : {".mkv", ".mp4", ".webm", ".avi", ".mov"})
            {
                const std::string path = gameDir() + "movies\\" + stem + ext;
                std::error_code ec;
                if (std::filesystem::is_regular_file(path, ec))
                    return path;
            }
            return {};
        }

        std::string ffmpegExe(const char *which)
        {
            return gameDir() + "ffmpeg\\" + which;
        }
    }

    namespace
    {
        std::atomic<double> g_bikStartedAt{-1.0}, g_bikSteppedAt{-1.0};
        std::atomic<bool> g_bikIsIntro{false}; // TeK, Dec 9: the intro always plays to the end (no skipping)
        double bikNow()
        {
            using namespace std::chrono;
            static const steady_clock::time_point t0 = steady_clock::now();
            return duration<double>(steady_clock::now() - t0).count();
        }
    }

    bool gameMoviePlaying(double &secondsIn, bool &noSkip)
    {
        noSkip = g_bikIsIntro.load(std::memory_order_relaxed);
        const double now = bikNow(), stepped = g_bikSteppedAt.load(std::memory_order_relaxed);
        const double started = g_bikStartedAt.load(std::memory_order_relaxed);
        if (stepped < 0.0 || started < 0.0 || now - stepped > 2.0)
            return false;
        secondsIn = now - started;
        return true;
    }

    void onMovieStart(const char *guestName)
    {
        g_bikStartedAt.store(-1.0, std::memory_order_relaxed); // the first step of this movie sets it (noteFrame)
        g_bikSteppedAt.store(-1.0, std::memory_order_relaxed);
        {
            std::string n = guestName ? guestName : "";
            for (auto &c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            g_bikIsIntro.store(n.find("intro.bik") != std::string::npos, std::memory_order_relaxed);
        }
        std::shared_ptr<Movie> old;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            old = std::move(g_movie);
            g_active.store(false);
        }
        if (old)
            stopMovie(old, "a new movie started");
        if (!wanted() || !guestName || !*guestName)
            return;
        const std::string file = findReplacement(guestName);
        if (file.empty())
            return;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(ffmpegExe("ffmpeg.exe"), ec) || !std::filesystem::is_regular_file(ffmpegExe("ffprobe.exe"), ec))
        {
            std::fprintf(stderr, "[hdmovie] %s has a replacement, but ffmpeg\\ffmpeg.exe or ffprobe.exe is missing: the game's own movie plays\n",
                         guestName);
            return;
        }
        // size and frame rate
        auto mv = std::make_shared<Movie>();
        mv->name = guestName;
        mv->file = file;
        {
            const std::string cmd = "\"" + ffmpegExe("ffprobe.exe") + "\" -v error -select_streams v:0 -show_entries stream=width,height,r_frame_rate -of csv=p=0 \"" +
                                    file + "\"";
            tek_movies_proc::Proc *p = tek_movies_proc::start(cmd.c_str());
            const std::string out = p ? tek_movies_proc::readAllText(p) : std::string();
            tek_movies_proc::stop(p);
            int num = 0, den = 1;
            if (std::sscanf(out.c_str(), "%d,%d,%d/%d", &mv->w, &mv->h, &num, &den) < 3 || mv->w <= 0 || mv->h <= 0 || mv->w > 7680 ||
                mv->h > 4320)
            {
                std::fprintf(stderr, "[hdmovie] %s: could not read %s (ffprobe said \"%s\"): the game's own movie plays\n", guestName, file.c_str(),
                             out.c_str());
                return;
            }
            mv->fps = (num > 0 && den > 0) ? static_cast<double>(num) / den : 30.0;
        }
        const std::string cmd = "\"" + ffmpegExe("ffmpeg.exe") + "\" -v error -nostdin -i \"" + file + "\" -an -sn -f rawvideo -pix_fmt rgba -";
        mv->proc = tek_movies_proc::start(cmd.c_str());
        if (!mv->proc)
        {
            std::fprintf(stderr, "[hdmovie] %s: ffmpeg did not start: the game's own movie plays\n", guestName);
            return;
        }
        mv->reader = std::thread(readLoop, mv);
        std::fprintf(stderr, "[hdmovie] %s -> %s (%dx%d, %.2f pictures/s)\n", guestName, file.c_str(), mv->w, mv->h, mv->fps);
        std::lock_guard<std::mutex> lock(g_mutex);
        g_movie = std::move(mv);
    }

    void noteFrame()
    {
        {
            const double now = bikNow();
            g_bikSteppedAt.store(now, std::memory_order_relaxed);
            double none = -1.0;
            g_bikStartedAt.compare_exchange_strong(none, now, std::memory_order_relaxed);
        }
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_movie)
            return;
        const double now = clockSeconds();
        double expected = -1.0;
        g_movie->clockStart.compare_exchange_strong(expected, now);
        g_movie->lastStep.store(now);
    }

    bool active() { return g_active.load(std::memory_order_relaxed); }

    void draw(float x, float y, float w, float h)
    {
        static Texture2D tex{};
        std::shared_ptr<Movie> mv;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            mv = g_movie;
        }
        if (!mv)
        {
            g_active.store(false);
            return;
        }
        // the game's movie ended or was skipped (its player stopped stepping) or the file ran out
        const double now = clockSeconds();
        const double last = mv->lastStep.load();
        // 2 s, not 0.35 (TeK, Dec 9: "my intro does not always play"): loading as the intro starts froze the game
        // thread for 0.35 s (ffmpeg starting, disc reads), and that ended the HD intro after 1 s.
        const bool gameDone = last >= 0.0 && now - last > 2.0;
        if (gameDone) // (a replacement shorter than the game's movie holds its last picture until then)
        {
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                if (g_movie == mv)
                    g_movie.reset();
            }
            g_active.store(false);
            stopMovie(mv, "the game's movie ended");
            return;
        }
        {
            std::lock_guard<std::mutex> lock(mv->m);
            if (mv->readyIndex < 0)
                return; // nothing due yet: the game's own picture shows
            if (!tex.id || tex.width != mv->w || tex.height != mv->h)
            {
                if (tex.id)
                    UnloadTexture(tex);
                Image img{mv->ready.data(), mv->w, mv->h, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
                tex = LoadTextureFromImage(img);
                SetTextureFilter(tex, TEXTURE_FILTER_BILINEAR);
                mv->readyNew = false;
            }
            else if (mv->readyNew)
            {
                UpdateTexture(tex, mv->ready.data());
                mv->readyNew = false;
            }
        }
        g_active.store(true);
        // over the game's picture, keeping the movie's shape (black around it)
        // v1.0.11 item 18: the sides from the HD movie's own picture; they cover the game's picture too, so no black box then
        if (!tek_blur_sides::draw(tex, Rectangle{0, 0, static_cast<float>(mv->w), static_cast<float>(mv->h)}, Rectangle{x, y, w, h},
                                  static_cast<float>(GetRenderWidth()), static_cast<float>(GetRenderHeight())))
            DrawRectangle(static_cast<int>(x), static_cast<int>(y), static_cast<int>(w), static_cast<int>(h), BLACK);
        const float scale = std::min(w / mv->w, h / mv->h);
        const float dw = mv->w * scale, dh = mv->h * scale;
        DrawTexturePro(tex, Rectangle{0, 0, static_cast<float>(mv->w), static_cast<float>(mv->h)},
                       Rectangle{x + (w - dw) * 0.5f, y + (h - dh) * 0.5f, dw, dh}, Vector2{0, 0}, 0.0f, WHITE);
    }
}
