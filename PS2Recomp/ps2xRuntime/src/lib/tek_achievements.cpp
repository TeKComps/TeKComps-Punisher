// TeKComps: local achievements (see include/runtime/tek_achievements.h).
#include "runtime/tek_achievements.h"
#include "runtime/tek_brand.h"
#include "runtime/tek_live_settings.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <sstream>
#include <vector>

namespace tek_achievements
{
    namespace
    {
        struct Def
        {
            const char *id;
            const char *folder; // \DATA\SHIPPING\<folder>\ (nullptr: not a level)
            const char *title;
            const char *description;
            bool hidden;
            Icon icon;
        };

        // the levels in the game's own order. Titles and descriptions are TeKComps' own words, with no level names
        // (release rule 3, Dec 8: nothing from the game's text ships)
        const Def kDefs[] = {
            {"level_nycrack", "NYCRACK", "First Night Out", "Reach level 1 of 16.", false, IconLevel},
            {"level_chop", "CHOP", "Spare Parts", "Reach level 2 of 16.", false, IconLevel},
            {"level_bar", "BAR", "Last Call", "Reach level 3 of 16.", false, IconLevel},
            {"level_zoo", "ZOO", "Feeding Time", "Reach level 4 of 16.", false, IconLevel},
            {"level_mort", "MORT", "Final Arrangements", "Reach level 5 of 16.", false, IconLevel},
            {"level_mansion", "MANSION", "House Call", "Reach level 6 of 16.", false, IconLevel},
            {"level_harbor", "HARBOR", "Down by the Water", "Reach level 7 of 16.", false, IconLevel},
            {"level_drgboat", "DRGBOAT", "All Aboard", "Reach level 8 of 16.", false, IconLevel},
            {"level_apart", "APART", "Home Invasion", "Reach level 9 of 16.", false, IconLevel},
            {"level_jungle", "JUNGLE", "Island Heat", "Reach level 10 of 16.", false, IconLevel},
            {"level_fisk", "FISK", "Hostile Takeover", "Reach level 11 of 16.", false, IconLevel},
            {"level_harb2nd", "HARB2ND", "Back on the Water", "Reach level 12 of 16.", false, IconLevel},
            {"level_meat", "MEAT", "Cold Storage", "Reach level 13 of 16.", false, IconLevel},
            {"level_stark", "STARK", "Top Floor", "Reach level 14 of 16.", false, IconLevel},
            {"level_dclub", "DCLUB", "Last Dance", "Reach level 15 of 16.", false, IconLevel},
            {"level_prison", "PRISON", "Lockdown", "Reach level 16 of 16.", false, IconLevel},
            {"all_levels", nullptr, "Every level", "Reach all 16 levels.", false, IconAllLevels},
            {"credits", nullptr, "Roll the credits", "See the credits movie.", true, IconCredits},
        };
        constexpr int kCount = static_cast<int>(sizeof(kDefs) / sizeof(kDefs[0]));
        constexpr int kLevels = 16;
        constexpr int kAllLevels = 16;
        constexpr int kCredits = 17;

        std::mutex s_mutex;
        bool s_loaded = false;
        int64_t s_earned[kCount] = {};
        int s_toastIndex = -1;
        std::chrono::steady_clock::time_point s_toastAt{};
        std::vector<int> s_toastQueue; // more than one at once: one after another
        std::atomic<bool> s_chimeWanted{false};

        std::filesystem::path filePath()
        {
            if (const char *test = std::getenv("TEK_ACHIEVEMENTS_FILE"); test && *test)
                return std::filesystem::path(test);
            return std::filesystem::path("tekcomps") / "achievements.txt";
        }

        void loadLocked()
        {
            if (s_loaded)
                return;
            s_loaded = true;
            std::ifstream in(filePath());
            std::string line;
            int found = 0;
            while (std::getline(in, line))
            {
                std::istringstream fields(line);
                std::string id;
                long long when = 0;
                if (!(fields >> id) || id.empty() || id[0] == '#')
                    continue;
                fields >> when;
                for (int i = 0; i < kCount; ++i)
                    if (id == kDefs[i].id && s_earned[i] == 0)
                    {
                        s_earned[i] = when > 0 ? when : 1;
                        ++found;
                    }
            }
            std::fprintf(stderr, "[achievements] %d of %d earned (%s)\n", found, kCount, filePath().string().c_str());
        }

        int levelsReachedLocked()
        {
            int n = 0;
            for (int i = 0; i < kLevels; ++i)
                n += s_earned[i] != 0;
            return n;
        }

        void unlockLocked(int index)
        {
            if (index < 0 || index >= kCount || s_earned[index] != 0)
                return;
            const int64_t now = std::chrono::duration_cast<std::chrono::seconds>(
                                    std::chrono::system_clock::now().time_since_epoch()).count();
            s_earned[index] = now;
            std::error_code error;
            const std::filesystem::path path = filePath();
            if (path.has_parent_path())
                std::filesystem::create_directories(path.parent_path(), error);
            const bool fresh = !std::filesystem::exists(path, error);
            std::ofstream out(path, std::ios::app);
            if (out)
            {
                if (fresh)
                    out << "# TeKComps: The Punisher - local achievements (id, time earned). Delete this file to start over.\n";
                out << kDefs[index].id << '\t' << now << '\n';
            }
            int earned = 0;
            for (int i = 0; i < kCount; ++i)
                earned += s_earned[i] != 0;
            std::fprintf(stderr, "[achievements] earned: %s (%s), %d / %d%s\n", kDefs[index].title, kDefs[index].id, earned,
                         kCount, out ? "" : " - could not save it");
            s_toastQueue.push_back(index);
        }

        void earnLocked(int index)
        {
            loadLocked();
            if (s_earned[index] != 0)
                return;
            unlockLocked(index);
            if (index < kLevels && levelsReachedLocked() == kLevels)
                unlockLocked(kAllLevels);
        }

        // the toast queue: the next one starts when the one showing is over
        void advanceLocked(std::chrono::steady_clock::time_point now)
        {
            const double age = s_toastIndex < 0 ? 1e9 : std::chrono::duration<double>(now - s_toastAt).count();
            if (age >= kToastSeconds && !s_toastQueue.empty())
            {
                s_toastIndex = s_toastQueue.front();
                s_toastQueue.erase(s_toastQueue.begin());
                s_toastAt = now;
                s_chimeWanted.store(true, std::memory_order_relaxed);
            }
            else if (age >= kToastSeconds)
                s_toastIndex = -1;
        }
    }

    void noteFile(const char *path)
    {
        if (!path || !*path)
            return;
        std::string upper(path);
        for (char &c : upper)
            c = c == '/' ? '\\' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        tek_brand::noteFile(upper.c_str()); // the title screen's TeKComps Edition tag (tek_brand.h)
        int index = -1;
        if (const size_t at = upper.find("\\SHIPPING\\"); at != std::string::npos)
        {
            const size_t start = at + 10;
            const size_t end = upper.find('\\', start);
            if (end == std::string::npos)
                return;
            const std::string folder = upper.substr(start, end - start);
            for (int i = 0; i < kLevels; ++i)
                if (folder == kDefs[i].folder)
                    index = i;
        }
        else if (upper.find("MOVIES\\CREDIT") != std::string::npos)
            index = kCredits;
        if (index < 0)
            return;
        std::lock_guard<std::mutex> lock(s_mutex);
        earnLocked(index);
    }

    void noteMovie(const char *name)
    {
        if (!name)
            return;
        std::string upper(name);
        for (char &c : upper)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        // the credits card (tek_brand.h): movies come through the game's play-movie function, not a file open
        tek_brand::noteFile(("\\DATA\\MOVIES\\" + upper).c_str());
        if (upper.find("CREDIT") == std::string::npos)
            return;
        std::lock_guard<std::mutex> lock(s_mutex);
        earnLocked(kCredits);
    }

    std::vector<Entry> list()
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        loadLocked();
        std::vector<Entry> out;
        out.reserve(kCount);
        const int levels = levelsReachedLocked();
        for (int i = 0; i < kCount; ++i)
        {
            Entry e{kDefs[i].id, kDefs[i].title, kDefs[i].description, s_earned[i], kDefs[i].hidden, s_earned[i] != 0 ? 1 : 0,
                    1, kDefs[i].icon, i < kLevels ? i + 1 : 0};
            if (i == kAllLevels)
            {
                e.goal = kLevels;
                e.progress = levels;
            }
            out.push_back(e);
        }
        return out;
    }

    int earnedCount()
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        loadLocked();
        int n = 0;
        for (int i = 0; i < kCount; ++i)
            n += s_earned[i] != 0;
        return n;
    }

    int totalCount() { return kCount; }

    bool toastNow(int &index, double &age)
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        const auto now = std::chrono::steady_clock::now();
        advanceLocked(now);
        if (s_toastIndex < 0)
            return false;
        index = s_toastIndex;
        age = std::chrono::duration<double>(now - s_toastAt).count();
        return true;
    }

    bool toast(std::string &title, float &alpha)
    {
        int index = -1;
        double age = 0.0;
        if (!toastNow(index, age))
            return false;
        constexpr double kFade = 0.6;
        title = kDefs[index].title;
        alpha = static_cast<float>(age < kFade ? age / kFade : age > kToastSeconds - kFade ? (kToastSeconds - age) / kFade : 1.0);
        return true;
    }

    namespace
    {
        // TeKComps polish: the unlock sound can be one of the game's own: tekcomps\sounds\achievement.wav (16-bit PCM,
        // mono or stereo, any rate), written from TeK's own disc by tools\achievements\make-achievement-assets.ps1
        // (the game's "popup appears" sound; never in git). [sound] achievement_sound / TEK_ACHIEVEMENT_SOUND:
        // "game" (default: the WAV if it is there, else the chime), "chime", or "off" ("0").
        struct Wav
        {
            std::vector<int16_t> mono; // mixed down
            int rate = 0;
        };
        Wav loadWav(const std::filesystem::path &path)
        {
            Wav w;
            std::ifstream in(path, std::ios::binary);
            std::vector<char> d((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            auto u32 = [&](size_t at) { uint32_t x = 0; if (at + 4 <= d.size()) std::memcpy(&x, d.data() + at, 4); return x; };
            auto u16 = [&](size_t at) { uint16_t x = 0; if (at + 2 <= d.size()) std::memcpy(&x, d.data() + at, 2); return x; };
            if (d.size() < 44 || std::memcmp(d.data(), "RIFF", 4) != 0 || std::memcmp(d.data() + 8, "WAVE", 4) != 0)
                return w;
            int channels = 0, bits = 0;
            for (size_t at = 12; at + 8 <= d.size();)
            {
                const uint32_t size = u32(at + 4);
                if (std::memcmp(d.data() + at, "fmt ", 4) == 0)
                {
                    channels = u16(at + 10);
                    w.rate = static_cast<int>(u32(at + 12));
                    bits = u16(at + 22);
                    if (u16(at + 8) != 1)
                        bits = 0; // not plain PCM
                }
                else if (std::memcmp(d.data() + at, "data", 4) == 0 && bits == 16 && channels >= 1 && channels <= 2)
                {
                    const size_t frames = std::min<size_t>(size, d.size() - at - 8) / (2u * channels);
                    w.mono.resize(frames);
                    for (size_t f = 0; f < frames; ++f)
                    {
                        int sum = 0;
                        for (int c = 0; c < channels; ++c)
                            sum += static_cast<int16_t>(u16(at + 8 + (f * channels + c) * 2));
                        w.mono[f] = static_cast<int16_t>(sum / channels);
                    }
                    break;
                }
                at += 8 + size + (size & 1u);
            }
            if (w.rate <= 0)
                w.mono.clear();
            return w;
        }
    }

    void mixChime(int16_t *stereo, size_t frames, int rate)
    {
        // 0 off, 1 the chime, 2 the game's sound
        // v1.0.11 item 21: live (F1 > Audio): the wav is always loaded here (first call, before any unlock), the
        // choice read each time
        static const Wav loaded = []
        {
            Wav w = loadWav(std::filesystem::path("tekcomps") / "sounds" / "achievement.wav");
            std::fprintf(stderr, "[achievements] unlock sound: %s\n",
                         w.mono.empty() ? "the chime (no tekcomps\\sounds\\achievement.wav)" : "the game's own (tekcomps\\sounds\\achievement.wav)");
            return w;
        }();
        static const Wav none;
        const int choice = tek_live::values().achievementSound.load(std::memory_order_relaxed);
        const Wav &wav = choice == 0 ? loaded : none; // empty = the chime
        static size_t position = SIZE_MAX; // frames into the chime, SIZE_MAX = not playing
        static int s_lastChoice = choice;
        if (choice != s_lastChoice)
        {
            s_lastChoice = choice;
            position = SIZE_MAX; // the two sounds have different lengths
        }
        if (choice == 2 || !stereo || rate <= 0)
        {
            s_chimeWanted.store(false, std::memory_order_relaxed);
            return;
        }
        if (s_chimeWanted.exchange(false, std::memory_order_relaxed))
        {
            position = 0;
            std::fprintf(stderr, "[achievements] unlock sound: %s (%.2f s)\n", wav.mono.empty() ? "chime" : "game sound",
                         wav.mono.empty() ? 0.55 : static_cast<double>(wav.mono.size()) / wav.rate);
        }
        if (position == SIZE_MAX)
            return;
        if (!wav.mono.empty())
        {
            // the game's sound, resampled (linear) to the output rate, a little under full level
            constexpr double kGain = 0.85;
            const double step = static_cast<double>(wav.rate) / rate;
            for (size_t i = 0; i < frames; ++i, ++position)
            {
                const double src = position * step;
                const size_t k = static_cast<size_t>(src);
                if (k + 1 >= wav.mono.size())
                {
                    position = SIZE_MAX;
                    return;
                }
                const double frac = src - static_cast<double>(k);
                const double v = (wav.mono[k] * (1.0 - frac) + wav.mono[k + 1] * frac) * kGain;
                for (int c = 0; c < 2; ++c)
                    stereo[i * 2u + c] = static_cast<int16_t>(std::clamp(stereo[i * 2u + c] + v, -32768.0, 32767.0));
            }
            return;
        }
        // two soft bell notes (C6 then G6): a sine plus a little of its octave, quick attack, smooth decay
        constexpr double kPi = 3.14159265358979;
        constexpr double kNote2 = 0.11, kLength = 0.55, kLevel = 5200.0;
        const double sr = static_cast<double>(rate);
        for (size_t i = 0; i < frames; ++i, ++position)
        {
            const double t = static_cast<double>(position) / sr;
            if (t >= kLength)
            {
                position = SIZE_MAX;
                return;
            }
            auto bell = [&](double start, double hz)
            {
                const double u = t - start;
                if (u < 0.0)
                    return 0.0;
                const double attack = std::min(1.0, u / 0.006);
                const double decay = std::exp(-u * 7.5);
                return attack * decay * (std::sin(2.0 * kPi * hz * u) + 0.25 * std::sin(4.0 * kPi * hz * u));
            };
            const double tail = std::min(1.0, (kLength - t) / 0.05); // no click at the end
            const double v = (bell(0.0, 1046.5) * 0.8 + bell(kNote2, 1568.0)) * kLevel * tail;
            for (int c = 0; c < 2; ++c)
            {
                const double mixed = stereo[i * 2u + c] + v;
                stereo[i * 2u + c] = static_cast<int16_t>(std::clamp(mixed, -32768.0, 32767.0));
            }
        }
    }
}

namespace tek_intro
{
    bool onMovie(const char *name)
    {
        if (!name)
            return false;
        std::string file(name);
        if (const size_t slash = file.find_last_of("\\/:"); slash != std::string::npos)
            file = file.substr(slash + 1);
        if (const size_t semi = file.find(';'); semi != std::string::npos)
            file.resize(semi);
        for (char &ch : file)
            ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        static std::mutex mutex;
        static std::vector<std::string> seen;
        static int skipped = 0;
        static const bool wanted = []
        {
            const char *e = std::getenv("TEK_SKIP_INTRO");
            return e && *e && *e != '0';
        }();
        bool skipIt = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            const bool first = std::find(seen.begin(), seen.end(), file) == seen.end();
            if (first)
                seen.push_back(file);
            const bool intro = file == "INTRO.BIK" || file == "PINTRO.BIK" || file == "INTRO" || file == "PINTRO";
            // only the start-up chain: the first movie, or an intro movie right after a skipped one (Dec 7: the
            // Extras now offer PINTRO.BIK as a trailer, and choosing it must play it)
            static std::chrono::steady_clock::time_point lastSkip;
            const auto now = std::chrono::steady_clock::now();
            const bool bootChain = seen.size() == 1 || (skipped > 0 && now - lastSkip < std::chrono::seconds(3));
            skipIt = wanted && intro && first && skipped < 2 && bootChain;
            if (skipIt)
            {
                ++skipped;
                lastSkip = now;
            }
            std::fprintf(stderr, "[movies] %s%s\n", name, skipIt ? ": skipped (skip_intro)" : "");
        }
        tek_achievements::noteMovie(file.c_str());
        return skipIt;
    }
}
