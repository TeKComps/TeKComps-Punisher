// TeKComps (Dec 7): the Extras table as the game reads it (tek_content.h).
#include "runtime/tek_content.h"
#include "runtime/tek_live_settings.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>

namespace tek_content
{
    namespace
    {
        constexpr uint32_t kVppMagic = 0x51890ACEu;
        constexpr uint64_t kSector = 2048u;

        std::mutex g_mutex;
        bool g_tablesInImage = false; // TABLES.VPP's place in a disc image is known
        uint64_t g_tablesImageOffset = 0;

        // the table once built: which file, where in it, the bytes to serve
        bool g_built = false;
        bool g_failed = false;
        std::filesystem::path g_file;
        uint64_t g_start = 0;
        std::string g_bytes;
        std::atomic<int> g_trailerCount{0}; // trailers in the served table (0 = the disc's own table is served)

        std::string upper(std::string s)
        {
            for (char &c : s)
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            return s;
        }

        bool readAt(const std::filesystem::path &file, uint64_t offset, size_t count, std::string &out)
        {
            std::ifstream in(file, std::ios::binary);
            if (!in)
                return false;
            in.seekg(static_cast<std::streamoff>(offset));
            out.assign(count, '\0');
            in.read(&out[0], static_cast<std::streamsize>(count));
            return static_cast<size_t>(in.gcount()) == count;
        }

        uint32_t u32(const std::string &s, size_t at)
        {
            return static_cast<uint32_t>(static_cast<unsigned char>(s[at])) |
                   static_cast<uint32_t>(static_cast<unsigned char>(s[at + 1])) << 8 |
                   static_cast<uint32_t>(static_cast<unsigned char>(s[at + 2])) << 16 |
                   static_cast<uint32_t>(static_cast<unsigned char>(s[at + 3])) << 24;
        }

        // extras.tbl's place inside the archive that starts at `base` in `file` (Volition VPP v3: header 0x800, then
        // n entries of 32 bytes: name[24], size, stored size; data aligned to 0x800)
        bool findEntry(const std::filesystem::path &file, uint64_t base, const char *name, uint64_t &offset, uint32_t &size)
        {
            std::string head;
            if (!readAt(file, base, 12, head) || u32(head, 0) != kVppMagic)
                return false;
            const uint32_t count = u32(head, 8);
            if (count == 0 || count > 20000)
                return false;
            std::string dir;
            if (!readAt(file, base + 0x800, static_cast<size_t>(count) * 32u, dir))
                return false;
            auto align = [](uint64_t x) { return (x + 0x7FFu) & ~static_cast<uint64_t>(0x7FFu); };
            uint64_t pos = align(0x800u + static_cast<uint64_t>(count) * 32u);
            for (uint32_t i = 0; i < count; ++i)
            {
                const char *entryName = dir.data() + i * 32u;
                const uint32_t entrySize = u32(dir, i * 32u + 24u);
                const uint32_t stored = u32(dir, i * 32u + 28u);
                if (strncmp(entryName, name, 24) == 0)
                {
                    offset = base + pos;
                    size = entrySize;
                    return true;
                }
                pos = align(pos + stored);
            }
            return false;
        }

        // ---- the new table ----------------------------------------------------------------------------------------------
        struct Movie
        {
            const char *name;
            const char *file;
            bool originalOnly; // gory: only when the player chose Original
        };

        // The game's parsers have fixed room and don't check it (Dec 7, measured in the code): #Movies 10 entries
        // (0x2655E0 allocates 0x4D8 = 10 x 124 bytes), #Trailers 5 (0x265800, 0x26C). More entries write past the end
        // (an early build listed 14 movies: the list broke off after 8 rows). The disc has 6 movies and 3 trailers (2 of
        // them missing, so left out): 4 movies fit, 4 trailers fit. Entries past the room are left out (the cap below).
        constexpr int kMovieRoom = 10;
        constexpr int kTrailerRoom = 5;

        // cut and left-over movies the disc still has (Punisher cut content.md in TeK's hub); 32 letters at most (the
        // game's list box). Not listed (no room, nothing new to see): BF_MAN~1, BF_HAR~1, BF_JUN~1, the game's own
        // MANSION, HARBOR and JUNGLE level briefings in a 4x bigger, sharper encode. Our own labels, no level names.
        const Movie kExtraMovies[] = {
            {"Early Credits (cut executions)", "credit~1.bik", true},
            {"Briefing: Level 1 (early)", "brief\\bf_nyc~1.bik", false},
            {"Briefing: Level 8 (early)", "brief\\bf_drg~1.bik", false},
            {"Briefing: Level 9 (unmade)", "brief\\bf_apart.bik", false},
        };
        const Movie kExtraTrailers[] = {
            {"Teaser Trailer (2004)", "pattract.bik", false},
            {"Alternate Intro", "pintro.bik", false},
            {"Intro", "intro.bik", false},
            {"Title Screen Demo", "attract.bik", false},
        };

        std::string entry(const char *tag, const char *name, const char *file)
        {
            // the same shape as the game's own entries (every language line present; empty ones are allowed there)
            return std::string(tag) + " En: \"" + name + "\"\r\n\t\tGr: \"\"\r\n\t\tFr: \"\"\r\n\t\tSp: \"\"\r\n\t\tIt: \"\"\r\n$File: \"" +
                   file + "\"\r\n\r\n";
        }

        // one line's text without its line end; the line end kept apart
        struct Line
        {
            std::string text;
            std::string end;
        };

        std::vector<Line> splitLines(const std::string &all)
        {
            std::vector<Line> out;
            size_t at = 0;
            while (at < all.size())
            {
                size_t nl = all.find('\n', at);
                Line l;
                if (nl == std::string::npos)
                {
                    l.text = all.substr(at);
                    at = all.size();
                }
                else
                {
                    size_t textEnd = nl;
                    if (textEnd > at && all[textEnd - 1] == '\r')
                        --textEnd;
                    l.text = all.substr(at, textEnd - at);
                    l.end = all.substr(textEnd, nl + 1 - textEnd);
                    at = nl + 1;
                }
                out.push_back(std::move(l));
            }
            return out;
        }

        bool isComment(const std::string &t)
        {
            size_t i = 0;
            while (i < t.size() && (t[i] == ' ' || t[i] == '\t'))
                ++i;
            return t.compare(i, 2, "//") == 0;
        }

        // spaces and tabs outside quotes squeezed to one space, leading ones dropped (the table reader splits on white
        // space; quoted text is kept exactly)
        std::string squeeze(const std::string &t)
        {
            std::string out;
            bool quoted = false, space = true;
            for (char c : t)
            {
                if (c == '"')
                    quoted = !quoted;
                if (!quoted && (c == ' ' || c == '\t'))
                {
                    if (!space)
                        out += ' ';
                    space = true;
                    continue;
                }
                space = false;
                out += c;
            }
            while (!out.empty() && out.back() == ' ')
                out.pop_back();
            return out;
        }

        std::string build(const std::string &original, bool unlockAll, bool original_, std::string &report)
        {
            const std::vector<Line> lines = splitLines(original);
            std::string out;
            out.reserve(original.size());
            enum Section { Other, Movies, Trailers } section = Other;
            int unlocks = 0, movies = 0, trailers = 0, dropped = 0;
            std::vector<std::string> movieBlock; // the Movies section's lines, kept to put ours before the last entry
            auto emitLine = [&](const std::string &text, const std::string &end)
            {
                const std::string s = squeeze(text);
                if (s.empty())
                    return; // blank lines go (room for the new entries)
                out += s;
                out += end.empty() ? std::string("\r\n") : end;
            };
            std::string trailerEntry; // the trailer entry being read (dropped when its file isn't on the disc)
            int keptTrailers = 0;       // the disc's own trailers kept
            for (size_t i = 0; i < lines.size(); ++i)
            {
                const std::string &t = lines[i].text;
                if (isComment(t))
                    continue; // comments go (room)
                const std::string s = squeeze(t);
                if (s.rfind("#Movies", 0) == 0)
                    section = Movies;
                else if (s.rfind("#Trailers", 0) == 0)
                    section = Trailers;
                if (unlockAll && s.rfind("$Unlocked:", 0) == 0)
                {
                    ++unlocks;
                    continue;
                }
                if (section == Movies)
                {
                    if (s.rfind("#End", 0) == 0)
                    {
                        // the game's "hack": its last movie replaces the first when it unlocks, so ours go before it
                        size_t lastEntry = 0;
                        for (size_t k = 0; k < movieBlock.size(); ++k)
                            if (movieBlock[k].rfind("$Movie Name:", 0) == 0)
                                lastEntry = k;
                        int have = 0;
                        for (const std::string &b : movieBlock)
                            if (b.rfind("$Movie Name:", 0) == 0)
                                ++have;
                        for (size_t k = 0; k < lastEntry; ++k)
                            emitLine(movieBlock[k], "");
                        for (const Movie &m : kExtraMovies)
                            if ((!m.originalOnly || original_) && have + movies < kMovieRoom)
                            {
                                out += entry("$Movie Name:", m.name, m.file);
                                ++movies;
                            }
                        for (size_t k = lastEntry; k < movieBlock.size(); ++k)
                            emitLine(movieBlock[k], "");
                        emitLine(s, lines[i].end);
                        section = Other;
                        continue;
                    }
                    movieBlock.push_back(s);
                    continue;
                }
                if (section == Trailers)
                {
                    const bool newEntry = s.rfind("$Trailer Name:", 0) == 0;
                    const bool end = s.rfind("#End", 0) == 0;
                    if ((newEntry || end) && !trailerEntry.empty())
                    {
                        // fsw.bik and stalker.bik are listed but not on this disc
                        if (trailerEntry.find("\"fsw.bik\"") != std::string::npos ||
                            trailerEntry.find("\"stalker.bik\"") != std::string::npos)
                            ++dropped;
                        else if (keptTrailers < kTrailerRoom)
                        {
                            out += trailerEntry;
                            ++keptTrailers;
                        }
                        trailerEntry.clear();
                    }
                    if (end)
                    {
                        for (const Movie &m : kExtraTrailers)
                            if ((!m.originalOnly || original_) && keptTrailers + trailers < kTrailerRoom)
                            {
                                out += entry("$Trailer Name:", m.name, m.file);
                                ++trailers;
                            }
                        emitLine(s, lines[i].end);
                        section = Other;
                        continue;
                    }
                    if (newEntry || !trailerEntry.empty())
                    {
                        if (!s.empty())
                            trailerEntry += s + "\r\n";
                        continue;
                    }
                    emitLine(t, lines[i].end); // "#Trailers" itself
                    continue;
                }
                emitLine(t, lines[i].end);
            }
            char text[200];
            std::snprintf(text, sizeof(text), "%d movies and %d trailers added, %d trailers left out (named in the disc's list, their files are not on the disc: normal), %d unlock rules dropped",
                          movies, trailers, dropped, unlocks);
            report = text;
            return out;
        }
    }

    void noteFileRange(const char *upperPath, uint32_t firstSector, uint32_t)
    {
        if (!upperPath)
            return;
        const std::string p = upper(upperPath);
        if (p.find("\\DATA\\TABLES.VPP") == std::string::npos)
            return;
        std::lock_guard<std::mutex> lock(g_mutex);
        g_tablesInImage = true;
        g_tablesImageOffset = static_cast<uint64_t>(firstSector) * kSector;
    }

    void patchRead(const std::filesystem::path &file, uint64_t offsetBytes, uint8_t *dst, size_t byteCount)
    {
        if (!dst || byteCount == 0)
            return;
        static const bool off = []
        {
            const char *e = std::getenv("TEK_EXTRAS_PATCH");
            return e && *e == '0';
        }();
        if (off)
            return;
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_built && !g_failed)
        {
            // which archive this read belongs to: the extracted TABLES.VPP itself, or TABLES.VPP inside a disc image
            uint64_t base = 0;
            const std::string name = upper(file.filename().string());
            if (name == "TABLES.VPP")
                base = 0;
            else if (g_tablesInImage && offsetBytes <= g_tablesImageOffset + 0x200000u &&
                     offsetBytes + byteCount >= g_tablesImageOffset)
                base = g_tablesImageOffset;
            else
                return; // not near the tables
            uint64_t at = 0;
            uint32_t size = 0;
            if (!findEntry(file, base, "extras.tbl", at, size))
            {
                g_failed = true;
                std::cerr << "[extras] extras.tbl not found in " << file.string() << " (the game's own Extras)" << std::endl;
                return;
            }
            std::string original;
            if (!readAt(file, at, size, original))
            {
                g_failed = true;
                return;
            }
            const tek_live::Values &v = tek_live::values();
            const bool unlockAll = v.unlockExtras.load();
            const bool originalVersion = v.contentVersion.load() == 2;
            std::string report;
            std::string table = build(original, unlockAll, originalVersion, report);
            if (table.size() > original.size())
            {
                g_failed = true;
                std::cerr << "[extras] the new extras.tbl is " << table.size() << " bytes, more than the disc's "
                          << original.size() << ": the game's own table is used" << std::endl;
                return;
            }
            table.append(original.size() - table.size(), ' '); // the same size: spaces after the last section
            g_file = file;
            g_start = at;
            g_bytes = std::move(table);
            g_built = true;
            {
                int n = 0;
                for (size_t p = g_bytes.find("$Trailer Name:"); p != std::string::npos; p = g_bytes.find("$Trailer Name:", p + 1))
                    ++n;
                g_trailerCount = n;
            }
            std::cerr << "[extras] extras.tbl (" << (originalVersion ? "Original" : "Standard")
                      << (unlockAll ? ", everything unlocked" : "") << "): " << report << std::endl;
            if (const char *dump = std::getenv("TEK_EXTRAS_DUMP"))
            {
                std::ofstream o(dump, std::ios::binary);
                o.write(g_bytes.data(), static_cast<std::streamsize>(g_bytes.size()));
            }
        }
        if (!g_built || file != g_file)
            return;
        const uint64_t a = std::max<uint64_t>(offsetBytes, g_start);
        const uint64_t b = std::min<uint64_t>(offsetBytes + byteCount, g_start + g_bytes.size());
        if (a >= b)
            return;
        std::memcpy(dst + (a - offsetBytes), g_bytes.data() + (a - g_start), static_cast<size_t>(b - a));
    }

    int servedTrailerCount()
    {
        return g_trailerCount.load();
    }
}
