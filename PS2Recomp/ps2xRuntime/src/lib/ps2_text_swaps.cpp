// TeKComps: PC words (see runtime/ps2_text_swaps.h).
#include "runtime/ps2_text_swaps.h"
#include "runtime/tek_live_settings.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <thread>

namespace ps2_text_swaps
{
    namespace
    {
        constexpr size_t kRamBytes = 32u * 1024u * 1024u;
        constexpr size_t kMaxString = 4096; // a prefix match's string ends within this

        struct Swap
        {
            std::string from;
            std::string to;      // what is written now (the template with the keys filled in)
            std::string pattern; // the template, with {TOKENS} for the keys
            bool prefix = false; // "old..." = the start of a string
            bool fits = true;    // false: the filled-in text is longer than the old one (left out)
            uint64_t applied = 0;
            // Dec 8 (release rule 3): a default names the game's line by a fingerprint, "fnv1a64:<bytes>:<16 hex>"
            // (FNV-1a 64 of the line, or of its first <bytes> with "..."), so no game text ships. The real text is
            // found in the player's own game memory (resolve) and only then used like a typed-in old text.
            bool hashed = false;
            bool resolved = true;
            size_t keyLen = 0;
            uint64_t keyHash = 0;
            std::string needle; // what applyPc looks for (empty = not found yet)

            size_t oldSize() const { return hashed ? keyLen : from.size(); }
        };

        constexpr uint64_t kFnvOffset = 0xcbf29ce484222325ull;
        constexpr uint64_t kFnvPrime = 0x100000001b3ull;

        uint64_t fnv1a64(const char *p, size_t n)
        {
            uint64_t h = kFnvOffset;
            for (size_t i = 0; i < n; ++i)
                h = (h ^ static_cast<uint8_t>(p[i])) * kFnvPrime;
            return h;
        }

        void makeNeedle(Swap &s)
        {
            s.needle = !s.resolved ? std::string()
                       : s.prefix  ? s.from
                                   : std::string(1, '\0') + s.from + std::string(1, '\0');
        }

        // TeKComps polish (Dec 5): the keys in the PC words follow settings.toml [keys] (and the F1 menu's rebinding,
        // live). {PRESS_<ACTION>} = "Press E" for a key, "Left click" for a mouse button, "Wheel up" for the wheel;
        // {<ACTION>} = "E" / "Left click"; {MOVE} = "W A S D", {MOVE_FB} = "W and S", {MOVE_LIST} = "W, A, S or D"
        // (MOVE_FORWARD, MOVE_LEFT, MOVE_BACK, MOVE_RIGHT). defaultsOnly: the default layout's keys (to recognize the
        // file the older build wrote).
        std::string keyOf(const char *action, bool defaultsOnly)
        {
            if (defaultsOnly)
                return tek_live::keyLabel(tek_live::defaultBinding(action));
            return tek_live::keyLabel(tek_live::bindingOrDefault(action));
        }

        std::string expand(const std::string &text, bool defaultsOnly = false)
        {
            std::string out;
            for (size_t i = 0; i < text.size();)
            {
                const size_t close = text[i] == '{' ? text.find('}', i) : std::string::npos;
                if (close == std::string::npos)
                {
                    out += text[i++];
                    continue;
                }
                const std::string token = text.substr(i + 1, close - i - 1);
                i = close + 1;
                if (token == "MOVE" || token == "MOVE_FB" || token == "MOVE_LIST")
                {
                    const std::string f = keyOf("MOVE_FORWARD", defaultsOnly), l = keyOf("MOVE_LEFT", defaultsOnly),
                                      b = keyOf("MOVE_BACK", defaultsOnly), r = keyOf("MOVE_RIGHT", defaultsOnly);
                    out += token == "MOVE" ? f + " " + l + " " + b + " " + r
                         : token == "MOVE_FB" ? f + " and " + b
                                              : f + ", " + l + ", " + b + " or " + r;
                }
                else if (token.rfind("PRESS_", 0) == 0)
                {
                    const std::string key = keyOf(token.substr(6).c_str(), defaultsOnly);
                    const bool mouse = key.find("click") != std::string::npos || key.rfind("Wheel", 0) == 0;
                    out += mouse ? key : "Press " + key;
                }
                else
                    out += keyOf(token.c_str(), defaultsOnly);
            }
            return out;
        }

        // fill in the keys; a text that no longer fits is left out (the game's own words stay there)
        void fill(std::vector<Swap> &swaps)
        {
            for (Swap &s : swaps)
            {
                s.to = expand(s.pattern);
                const bool fits = s.to.size() <= s.oldSize();
                if (!fits && s.fits)
                    std::cerr << "[tekcomps] PC words: left out (with these keys longer than the game's text): \"" << s.from
                              << "\" -> \"" << s.to << "\"" << std::endl;
                s.fits = fits;
            }
        }

        // One place in RAM the PC words were written to: put back when a controller is used.
        struct Written
        {
            uint32_t addr = 0;
            std::string original; // the game's bytes (the string and the zero bytes after it, same length as now)
            std::string now;      // what was written
        };

        std::atomic<void (*)(uint8_t *, bool)> g_modeHook{nullptr};

        // never destroyed: the thread may still run while the program exits
        std::mutex &defaultsMutex()
        {
            static std::mutex *m = new std::mutex();
            return *m;
        }
        std::vector<std::pair<std::string, std::string>> &defaults()
        {
            static auto *d = new std::vector<std::pair<std::string, std::string>>();
            return *d;
        }

        std::string trim(const std::string &s)
        {
            size_t a = 0, b = s.size();
            while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
                ++a;
            while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n'))
                --b;
            return s.substr(a, b - a);
        }

        Swap makeSwap(const std::string &from, const std::string &pattern)
        {
            Swap s{from, pattern, pattern};
            if (s.from.size() > 3 && s.from.compare(s.from.size() - 3, 3, "...") == 0)
            {
                s.from.resize(s.from.size() - 3);
                s.prefix = true;
            }
            // fnv1a64:<bytes>:<16 hex digits>
            if (s.from.rfind("fnv1a64:", 0) == 0)
            {
                const size_t colon = s.from.find(':', 8);
                if (colon != std::string::npos && s.from.size() - colon - 1 == 16)
                {
                    char *e1 = nullptr, *e2 = nullptr;
                    const std::string lenText = s.from.substr(8, colon - 8), hashText = s.from.substr(colon + 1);
                    const unsigned long long len = std::strtoull(lenText.c_str(), &e1, 10);
                    const unsigned long long h = std::strtoull(hashText.c_str(), &e2, 16);
                    if (e1 && !*e1 && e2 && !*e2 && len > 0 && len < kMaxString)
                    {
                        s.hashed = true;
                        s.resolved = false;
                        s.keyLen = static_cast<size_t>(len);
                        s.keyHash = h;
                    }
                }
            }
            makeNeedle(s);
            return s;
        }

        void writeDefaults(const std::filesystem::path &file, const std::vector<std::pair<std::string, std::string>> &d)
        {
            std::error_code ec;
            if (file.has_parent_path())
                std::filesystem::create_directories(file.parent_path(), ec);
            std::ofstream out(file, std::ios::binary);
            out << "# TeKComps PC words: the game's own words changed for the PC while you play with the keyboard and\r\n"
                   "# mouse. When a controller is used, the game's own words come back (and go again on the next key).\r\n"
                   "# One line each: old => new. The old text must match a whole line of the game's text exactly\r\n"
                   "# (capitals too); an old text ending in ... matches the start of a line and keeps the rest.\r\n"
                   "# The new text can't be longer than the old (a line that gets too long is left out).\r\n"
                   "# Keys follow settings.toml [keys] and the F1 menu: {PRESS_USE} = \"Press E\" (or \"Left click\" for a\r\n"
                   "# mouse button), {USE} = \"E\", {MOVE} = \"W A S D\", {MOVE_FB} = \"W and S\", {MOVE_LIST} = \"W, A, S or D\".\r\n"
                   "# Any action name from [keys] works: {PRESS_CROSS}, {PRESS_SQUARE}, {PRESS_R1} ... Delete a line to keep\r\n"
                   "# the game's text; delete this file to get the defaults back.\r\n"
                   "# TeKComps ships none of the game's text: a default names the game's line by its fingerprint,\r\n"
                   "# fnv1a64:<bytes>:<hex> (with ... = the start of a line), found in your own game while you play.\r\n"
                   "# Your own lines can use the game's words as they are.\r\n";
            for (const auto &[from, to] : d)
                out << from << " => " << to << "\r\n";
        }

        std::vector<Swap> load()
        {
            std::vector<Swap> list;
            const char *env = std::getenv("TEK_TEXT_SWAPS");
            if (env && std::strcmp(env, "0") == 0)
                return list;
            std::vector<std::pair<std::string, std::string>> d;
            {
                std::lock_guard<std::mutex> lock(defaultsMutex());
                d = defaults();
            }
            std::error_code ec;
            // Dec 5 polish: the words with key tokens live in pc-words-keys.txt; pc-words.txt (fixed keys) stays as the
            // older builds wrote it, so those builds keep working (they can't fill in {MOVE}). A pc-words.txt changed by
            // hand (not the old defaults) is still used until pc-words-keys.txt exists.
            std::filesystem::path file = (env && *env) ? std::filesystem::path(env)
                                                       : std::filesystem::path("tekcomps") / "pc-words-keys.txt";
            if (!(env && *env) && !std::filesystem::exists(file, ec))
            {
                const std::filesystem::path legacy = std::filesystem::path("tekcomps") / "pc-words.txt";
                std::ifstream in(legacy, std::ios::binary);
                std::vector<Swap> old;
                std::string line;
                while (in && std::getline(in, line))
                {
                    line = trim(line);
                    const size_t arrow = line.find("=>");
                    if (line.empty() || line[0] == '#' || arrow == std::string::npos)
                        continue;
                    Swap s = makeSwap(trim(line.substr(0, arrow)), trim(line.substr(arrow + 2)));
                    if (!s.from.empty())
                        old.push_back(s);
                }
                bool same = old.size() == d.size();
                for (size_t i = 0; same && i < d.size(); ++i)
                {
                    const Swap def = makeSwap(d[i].first, d[i].second);
                    const bool sameOld = def.hashed ? old[i].from.size() == def.keyLen &&
                                                          fnv1a64(old[i].from.data(), old[i].from.size()) == def.keyHash
                                                    : old[i].from == def.from;
                    same = sameOld && old[i].prefix == def.prefix && old[i].pattern == expand(def.pattern, true);
                }
                if (!old.empty() && !same)
                {
                    std::cerr << "[tekcomps] PC words: using your changed " << legacy.string() << " (fixed keys; delete "
                              << "it or make " << file.string() << " to have the keys follow your bindings)" << std::endl;
                    file = legacy;
                }
            }
            if (!std::filesystem::exists(file, ec))
            {
                if (d.empty())
                    return list;
                writeDefaults(file, d);
                for (const auto &[from, to] : d)
                    list.push_back(makeSwap(from, to));
                std::cerr << "[tekcomps] PC words: " << list.size() << " (defaults; wrote " << file.string() << ")" << std::endl;
            }
            else
            {
                std::ifstream in(file, std::ios::binary);
                std::string line;
                while (std::getline(in, line))
                {
                    line = trim(line);
                    if (line.empty() || line[0] == '#')
                        continue;
                    const size_t arrow = line.find("=>");
                    if (arrow == std::string::npos)
                        continue;
                    Swap s = makeSwap(trim(line.substr(0, arrow)), trim(line.substr(arrow + 2)));
                    if (s.from.empty())
                        continue;
                    list.push_back(s);
                }
                std::cerr << "[tekcomps] PC words: " << list.size() << " from " << file.string() << std::endl;
            }
            fill(list);
            return list;
        }

        bool wanted()
        {
            const tek_live::Values &v = tek_live::values();
            return v.pcWords.load(std::memory_order_relaxed) &&
                   v.lastDevice.load(std::memory_order_relaxed) == tek_live::Keyboard;
        }

        bool sameBytes(const uint8_t *ram, const Written &w, const std::string &bytes)
        {
            return std::memcmp(ram + w.addr, bytes.data(), bytes.size()) == 0;
        }

        // PC words: look for each old text and write the new one (keeping the game's bytes)
        void applyPc(uint8_t *ram, std::vector<Swap> &swaps, std::vector<Written> &written)
        {
            // places written before: still ours? (the game may have loaded new text there)
            written.erase(std::remove_if(written.begin(), written.end(), [ram](const Written &w)
                                         { return !sameBytes(ram, w, w.now); }),
                          written.end());
            char *const base = reinterpret_cast<char *>(ram);
            char *const end = base + kRamBytes;
            for (size_t i = 0; i < swaps.size(); ++i)
            {
                Swap &s = swaps[i];
                if (!s.fits || s.needle.empty())
                    continue;
                const std::string &p = s.needle;
                const std::boyer_moore_horspool_searcher searcher(p.begin(), p.end());
                for (char *begin = base;;)
                {
                    char *hit = std::search(begin, end, searcher);
                    if (hit == end)
                        break;
                    char *text = s.prefix ? hit : hit + 1;
                    begin = hit + p.size() - (s.prefix ? 0 : 1);
                    // the whole string: up to its zero byte
                    size_t len = s.from.size();
                    if (s.prefix)
                    {
                        const char *z = static_cast<const char *>(std::memchr(text, 0, std::min<size_t>(kMaxString, end - text)));
                        if (!z)
                            continue;
                        len = static_cast<size_t>(z - text);
                    }
                    std::string original(text, len);
                    if (original.compare(0, s.from.size(), s.from) != 0)
                        continue; // changed meanwhile
                    std::string now = s.to + original.substr(s.from.size());
                    now.resize(len, '\0');
                    std::memcpy(text, now.data(), len);
                    written.push_back({static_cast<uint32_t>(text - base), std::move(original), std::move(now)});
                    if (s.applied++ < 3u)
                        std::cerr << "[tekcomps] PC words at 0x" << std::hex << (text - base) << std::dec << ": \""
                                  << s.from << (s.prefix ? "...\"" : "\"") << " -> \"" << s.to << "\"" << std::endl;
                }
            }
        }

        // Fingerprinted defaults: one pass over the game's memory; every line (starting after a zero byte or an @) whose
        // bytes (or first bytes, for a start-of-line key) have the fingerprint becomes that swap's old text.
        size_t resolve(const uint8_t *ram, std::vector<Swap> &swaps)
        {
            std::vector<uint8_t> lenWanted(kMaxString + 1, 0);
            size_t open = 0;
            for (const Swap &s : swaps)
                if (!s.resolved)
                {
                    lenWanted[s.keyLen] = 1;
                    ++open;
                }
            if (!open)
                return 0;
            size_t found = 0;
            const char *const base = reinterpret_cast<const char *>(ram);
            const char *const end = base + kRamBytes;
            for (const char *p = base; p < end && found < open;)
            {
                if (*p == 0 || *p == '@')
                {
                    ++p;
                    continue;
                }
                // the line: up to the next zero byte
                const char *z = static_cast<const char *>(std::memchr(p, 0, end - p));
                const char *lineEnd = z ? z : end;
                const size_t lineLen = static_cast<size_t>(lineEnd - p);
                const bool atStart = p == base || p[-1] == 0 || p[-1] == '@';
                if (atStart && lineLen >= 8)
                {
                    uint64_t h = kFnvOffset;
                    const size_t upTo = std::min(lineLen, kMaxString);
                    for (size_t n = 1; n <= upTo; ++n)
                    {
                        const uint8_t c = static_cast<uint8_t>(p[n - 1]);
                        if (c < 0x20 && c != '\t' && c != '\n' && c != '\r')
                            break; // not text (code, pictures ...)
                        h = (h ^ c) * kFnvPrime;
                        if (!lenWanted[n])
                            continue;
                        for (Swap &s : swaps)
                        {
                            if (s.resolved || s.keyLen != n || s.keyHash != h || (!s.prefix && n != lineLen))
                                continue;
                            s.from.assign(p, n);
                            s.resolved = true;
                            makeNeedle(s);
                            ++found;
                            std::cerr << "[tekcomps] PC words: found fnv1a64:" << n << ":" << std::hex << h << std::dec
                                      << (s.prefix ? "..." : "") << " at 0x" << std::hex << (p - base) << std::dec << std::endl;
                        }
                    }
                }
                // next line (an @ inside a line starts a part too)
                const char *at = static_cast<const char *>(std::memchr(p, '@', lineLen));
                p = at ? at + 1 : lineEnd;
            }
            return found;
        }

        // the game's own words: put back every place still holding what we wrote
        size_t restoreOwn(uint8_t *ram, std::vector<Written> &written)
        {
            size_t restored = 0;
            for (const Written &w : written)
            {
                if (!sameBytes(ram, w, w.now))
                    continue;
                std::memcpy(ram + w.addr, w.original.data(), w.original.size());
                ++restored;
            }
            written.clear();
            return restored;
        }

        void run(uint8_t *ram)
        {
            std::vector<Swap> swaps = load();
            std::vector<Written> written;
            int lastMode = -1;
            auto lastPass = std::chrono::steady_clock::now() - std::chrono::seconds(10);
            uint32_t generation = tek_live::values().bindingsGeneration.load(std::memory_order_relaxed);
            for (;;)
            {
                // a key was rebound: put the old words back and write them again with the new keys
                const uint32_t g = tek_live::values().bindingsGeneration.load(std::memory_order_relaxed);
                bool rebound = false;
                if (g != generation)
                {
                    generation = g;
                    const size_t n = restoreOwn(ram, written);
                    fill(swaps);
                    rebound = true;
                    std::cerr << "[tekcomps] PC words: keys changed, " << n << " places written again" << std::endl;
                    for (const Swap &s : swaps)
                        if (s.pattern.find('{') != std::string::npos && s.fits)
                            std::cerr << "[tekcomps] PC words now: \"" << s.from << "\" -> \"" << s.to << "\"" << std::endl;
                }
                const bool pc = wanted();
                const auto now = std::chrono::steady_clock::now();
                const bool changed = static_cast<int>(pc) != lastMode || rebound;
                if (changed || now - lastPass >= std::chrono::seconds(1))
                {
                    lastPass = now;
                    if (pc)
                    {
                        static int timed = 0;
                        const auto t0 = std::chrono::steady_clock::now();
                        const size_t found = resolve(ram, swaps);
                        if (timed < 5 && std::any_of(swaps.begin(), swaps.end(), [](const Swap &s) { return s.hashed; }))
                        {
                            ++timed;
                            std::cerr << "[tekcomps] PC words: fingerprint pass "
                                      << std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count()
                                      << " us" << std::endl;
                        }
                        if (found)
                            fill(swaps);
                        applyPc(ram, swaps, written);
                    }
                    else
                    {
                        const size_t n = restoreOwn(ram, written);
                        if (changed && lastMode >= 0)
                            std::cerr << "[tekcomps] PC words: the game's own words (controller), " << n << " put back" << std::endl;
                    }
                    if (changed && pc && lastMode >= 0)
                        std::cerr << "[tekcomps] PC words: on (keyboard / mouse), " << written.size() << " places" << std::endl;
                    if (auto hook = g_modeHook.load(std::memory_order_acquire))
                        hook(ram, pc);
                    lastMode = pc ? 1 : 0;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        }
    }

    void setDefaults(std::vector<std::pair<std::string, std::string>> swaps)
    {
        std::lock_guard<std::mutex> lock(defaultsMutex());
        defaults() = std::move(swaps);
    }

    void setModeHook(void (*hook)(uint8_t *rdram, bool pcWords))
    {
        g_modeHook.store(hook, std::memory_order_release);
    }

    bool pcWordsWanted() { return wanted(); }

    void tick(uint8_t *rdram)
    {
        static std::atomic<bool> started{false};
        if (!rdram || started.load(std::memory_order_relaxed) || started.exchange(true))
            return;
        std::thread([rdram]
                    { run(rdram); })
            .detach();
    }
}
