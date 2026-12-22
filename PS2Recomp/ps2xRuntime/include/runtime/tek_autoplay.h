#pragma once
// TEST ONLY (v1.0.12, TEK_AUTOPLAY=1): a test player for The Punisher that really goes through a level. Off without the
// switch. It only READS the game's memory and presses the ordinary pad, so the game's own controls do everything.
// - The way: the level's own path mesh (faces at [0x1C14724], count [0x1C14720], 0xBC bytes each: corners +0x10, edge
//   midpoints +0x34, middle +0x58, neighbors +0x64, closed when +0xA8 is 0). Rooms are separate pieces, joined by doors.
// - Doors: objects (table 0x4EC6E0, 2048 entries) of type 5 with 0x4000000 at +0x254. Kick = SQUARE, use = CROSS.
//   What can be used right now: [0x53A2E0 + 0x1344] (an object's number, +0x10).
// - People: type 0; health +0xD4; +0xD8 is 0 for enemies, 4 for innocents (never shot at), 2 for the player.
// Log lines start with [play]; the last "[play] sum" line says what was covered.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <queue>
#include <set>
#include <string>
#include <vector>

namespace tek_autoplay
{
inline bool enabled()
{
    static const bool on = [] { const char *e = std::getenv("TEK_AUTOPLAY"); return e && *e && *e != '0'; }();
    return on;
}
// what the pad code reads: bit 63 = active, then buttons (pressed = 1), RX RY LX LY
inline std::atomic<uint64_t> g_pad{0};
inline double (*g_clock)() = nullptr; // (the offline check has its own clock)
enum : uint16_t { L2 = 0x0100, R2 = 0x0200, L1 = 0x0400, R1 = 0x0800, Triangle = 0x1000, Circle = 0x2000, Cross = 0x4000, Square = 0x8000 };

struct V3 { float x = 0, y = 0, z = 0; };
inline float flat(const V3 &a, const V3 &b) { return std::hypot(a.x - b.x, a.z - b.z); }

class Player
{
public:
    void tick(uint8_t *ram, uint32_t state, uint32_t camera)
    {
        m = ram;
        const double t = now();
        if (state != 0x20u)
        {
            if (m_seen && state != m_lastState)
                std::fprintf(stderr, "[play] %.1f s: the game left the level screen (state 0x%x)\n", t, state);
            if (state == 0x1Au && m_seen) // the section starts again (Game Over) or another level loads: nothing learned holds
            {
                for (Door &d : m_doors)
                    d.open = d.tried = false;
                forget();
                m_banned.clear(), m_skip.clear(), m_way.clear();
                m_crossing = m_detour = m_offMesh = false;
                m_goal = m_exit = -1, m_foe = 0, m_goAt = m_planAt = -1, m_stillAt = m_turnAt = t;
                m_restarts += state != m_lastState;
            }
            m_lastState = state;
            // after a level: go on through its screens, but never press anything in the menus (2 and 4)
            const bool press = m_seen && state != 2u && state != 4u && std::fmod(t, 1.5) < 0.2;
            put(press ? Cross : 0, 128, 128, 128, 128, m_seen);
            return;
        }
        m_lastState = state;
        const uint32_t p = u32(0x4B17C8u);
        if (!p || !camera)
            return;
        const V3 at = v3(p + 0x18u);
        if (!std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(at.z))
            return;
        if (u32(0x1C14720u) != m_count || u32(0x1C14724u) != m_base || std::strncmp(m_level.c_str(), reinterpret_cast<const char *>(ram + 0x4E3430u), 23) != 0)
        {
            if (m_wait++ < 90) // let the level finish setting itself up
                return;
            build(t);
        }
        if (m_faces.empty())
            return;
        play(t, p, at, camera);
    }

private:
    struct Face { V3 c[3], mid[3], center; int n[3]; int piece = -1; bool seen = false; };
    struct Link { int to; float cost; int door; V3 at; }; // a way that is not a shared edge
    struct Door { uint32_t id; V3 at; bool passed = false, tried = false, open = false; }; // open: gone through since the last (re)start
    uint8_t *m = nullptr;
    std::vector<Face> m_faces;
    std::vector<std::vector<Link>> m_links;
    std::vector<Door> m_doors;
    std::vector<char> m_pieceSeen;
    std::map<uint64_t, double> m_banned; // from-to -> until
    std::map<uint32_t, double> m_skip;   // people left alone until, things used until
    std::set<uint32_t> m_down;
    std::string m_level;
    uint32_t m_count = 0, m_base = 0, m_lastState = 0, m_foe = 0;
    int m_pieces = 0, m_wait = 0, m_goal = -1, m_face = -1, m_kicks = 0, m_uses = 0, m_unstick = 0, m_shots = 0, m_prevPiece = -1;
    bool m_seen = false;
    float m_pitchSign = 1.0f, m_foeHp = 0, m_walked = 0;
    double m_planAt = -1, m_sumAt = 0, m_stillAt = 0, m_turnAt = 0, m_foeAt = 0, m_doorAt = 0, m_goalAt = 0, m_fireAt = 0, m_sideUntil = 0, m_messageUntil = 0, m_pitchAt = 0, m_foeLook = 0;
    V3 m_last, m_stillPos, m_turnFwd;
    float m_pitchErr = 0, m_side = 1;
    std::vector<int> m_prev, m_prevLink;
    std::vector<float> m_cost;
    struct Point { V3 first; int second = -1, a = -1, b = -1; }; // a place to walk to; second >= 0: part of a way across (a door,
                                                                 // or 100000 + for a gap) from face a to face b
    std::vector<Point> m_way;
    bool m_crossing = false; // on the way across: nothing is planned anew until it is done or has failed
    double m_crossAt = 0;

    static double now()
    {
        if (g_clock)
            return g_clock();
        static const auto t0 = std::chrono::steady_clock::now();
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }
    uint32_t u32(uint32_t a) const { uint32_t v; std::memcpy(&v, m + (a & 0x1FFFFFFu), 4); return v; }
    float f32(uint32_t a) const { float v; std::memcpy(&v, m + (a & 0x1FFFFFFu), 4); return v; }
    V3 v3(uint32_t a) const { return {f32(a), f32(a + 4u), f32(a + 8u)}; }
    static bool ok(uint32_t o) { return o >= 0x100000u && o < 0x1FFF000u; }
    static void put(uint32_t buttons, int rx, int ry, int lx, int ly, bool active)
    {
        auto b = [](int v) { return static_cast<uint64_t>(std::clamp(v, 0, 255)); };
        g_pad.store((active ? 1ull << 63 : 0ull) | (static_cast<uint64_t>(buttons & 0xFFFFu) << 32) | b(rx) << 24 | b(ry) << 16 | b(lx) << 8 | b(ly));
    }
    uint32_t object(uint32_t i) const { const uint32_t o = u32(0x4EC6E0u + 4u * i); return ok(o) ? o : 0u; }
    uint32_t byId(uint32_t id) const
    {
        if (id == 0xFFFFFFFFu || (id & 0xFFFFu) >= 0x800u)
            return 0u;
        const uint32_t o = object(id & 0xFFFFu);
        return o && u32(o + 0x10u) == id ? o : 0u;
    }
    bool closed(int f) const { return u32(m_base + 0xBCu * static_cast<uint32_t>(f) + 0xA8u) == 0u; }

    // the closest point of a face on the floor plan
    static V3 closest(const Face &f, const V3 &p)
    {
        auto side = [&](const V3 &a, const V3 &b) { return (b.x - a.x) * (p.z - a.z) - (b.z - a.z) * (p.x - a.x); };
        const float s0 = side(f.c[0], f.c[1]), s1 = side(f.c[1], f.c[2]), s2 = side(f.c[2], f.c[0]);
        if ((s0 >= 0 && s1 >= 0 && s2 >= 0) || (s0 <= 0 && s1 <= 0 && s2 <= 0))
        {
            const V3 &A = f.c[0], &B = f.c[1], &C = f.c[2]; // the height there (stairs are long sloped faces)
            const float det = (B.z - C.z) * (A.x - C.x) + (C.x - B.x) * (A.z - C.z);
            if (std::fabs(det) < 1e-6f)
                return {p.x, f.center.y, p.z};
            const float u = ((B.z - C.z) * (p.x - C.x) + (C.x - B.x) * (p.z - C.z)) / det, v = ((C.z - A.z) * (p.x - C.x) + (A.x - C.x) * (p.z - C.z)) / det;
            return {p.x, u * A.y + v * B.y + (1.0f - u - v) * C.y, p.z};
        }
        V3 best = f.center;
        float bd = 1e9f;
        for (int i = 0; i < 3; ++i)
        {
            const V3 &a = f.c[i], &b = f.c[(i + 1) % 3];
            const float dx = b.x - a.x, dz = b.z - a.z, l = dx * dx + dz * dz;
            const float k = l > 0 ? std::clamp(((p.x - a.x) * dx + (p.z - a.z) * dz) / l, 0.0f, 1.0f) : 0.0f;
            const V3 q{a.x + dx * k, a.y + (b.y - a.y) * k, a.z + dz * k};
            if (const float d = flat(q, p); d < bd)
                bd = d, best = q;
        }
        return best;
    }
    int faceAt(const V3 &p, float reach = 4.0f, float up = 1.6f) const
    {
        int best = -1;
        float bd = 1e9f;
        for (size_t i = 0; i < m_faces.size(); ++i)
        {
            const V3 q = closest(m_faces[i], p);
            const float dy = std::fabs(q.y - p.y);
            if (dy > up)
                continue;
            if (const float d = flat(q, p) + dy * 0.3f; d < bd)
                bd = d, best = static_cast<int>(i);
        }
        return bd < reach ? best : -1;
    }

    void build(double t)
    {
        if (m_seen)
            summary(t, "sum");
        m_wait = 0;
        m_count = u32(0x1C14720u);
        m_base = u32(0x1C14724u);
        m_level.assign(reinterpret_cast<const char *>(m + 0x4E3430u), strnlen(reinterpret_cast<const char *>(m + 0x4E3430u), 23));
        m_faces.clear(), m_links.clear(), m_doors.clear(), m_banned.clear(), m_skip.clear(), m_down.clear();
        m_way.clear(), m_crossing = false, m_offMesh = m_detour = false, forget(), m_floorY = 1e9f, m_goAt = -1, m_exit = -1, m_detours = m_gaveUp = m_restarts = 0;
        m_goal = m_face = m_prevPiece = -1, m_foe = 0, m_kicks = m_uses = m_unstick = m_shots = 0, m_walked = 0, m_seen = true, m_planAt = -1;
        m_stillAt = m_turnAt = m_goalAt = m_sumAt = t;
        if (m_count == 0u || m_count > 20000u || !ok(m_base))
        {
            std::fprintf(stderr, "[play] %s has no path mesh: nothing to follow\n", m_level.c_str());
            return;
        }
        m_faces.resize(m_count);
        for (uint32_t i = 0; i < m_count; ++i)
        {
            const uint32_t a = m_base + 0xBCu * i;
            Face &f = m_faces[i];
            f.center = v3(a + 0x58u);
            for (uint32_t k = 0; k < 3; ++k)
            {
                f.c[k] = v3(a + 0x10u + 12u * k);
                f.mid[k] = v3(a + 0x34u + 12u * k);
                const uint32_t n = u32(a + 0x64u + 4u * k);
                f.n[k] = n >= m_base && (n - m_base) / 0xBCu < m_count ? static_cast<int>((n - m_base) / 0xBCu) : -1;
            }
        }
        m_pieces = 0;
        for (size_t i = 0; i < m_faces.size(); ++i)
        {
            if (m_faces[i].piece >= 0)
                continue;
            std::vector<int> todo{static_cast<int>(i)};
            m_faces[i].piece = m_pieces;
            while (!todo.empty())
            {
                const int x = todo.back();
                todo.pop_back();
                for (int n : m_faces[static_cast<size_t>(x)].n)
                    if (n >= 0 && m_faces[static_cast<size_t>(n)].piece < 0)
                        m_faces[static_cast<size_t>(n)].piece = m_pieces, todo.push_back(n);
            }
            ++m_pieces;
        }
        m_pieceSeen.assign(static_cast<size_t>(m_pieces), 0);
        m_links.resize(m_faces.size());
        for (uint32_t i = 0; i < 0x800u; ++i)
            if (const uint32_t o = object(i); o && u32(o + 0xCu) == 5u && (u32(o + 0x254u) & 0x4000000u))
                m_doors.push_back({u32(o + 0x10u), v3(o + 0x18u)});
        int doorLinks = 0, gapLinks = 0;
        std::set<std::pair<int, int>> joined;
        for (size_t d = 0; d < m_doors.size(); ++d)
        {
            const V3 at = m_doors[d].at;
            struct Side { float d; int face; float x, z; };
            std::vector<Side> sides;
            for (size_t i = 0; i < m_faces.size(); ++i)
            {
                const V3 q = closest(m_faces[i], at);
                if (q.y < at.y - 2.4f || q.y > at.y + 0.6f)
                    continue;
                if (const float dist = flat(q, at); dist < 3.6f)
                    sides.push_back({dist, static_cast<int>(i), dist > 0.01f ? (q.x - at.x) / dist : 0.0f, dist > 0.01f ? (q.z - at.z) / dist : 0.0f});
            }
            // the nearest floor on two opposite sides of the door; the same room on both sides = not a join
            float best = 1e9f;
            int a = -1, b = -1;
            for (size_t i = 0; i < sides.size(); ++i)
                for (size_t j = i + 1; j < sides.size(); ++j)
                    if (const float sum = sides[i].d + sides[j].d; sum < best && (sides[i].d < 0.2f || sides[j].d < 0.2f || sides[i].x * sides[j].x + sides[i].z * sides[j].z < -0.8f))
                        best = sum, a = sides[i].face, b = sides[j].face;
            if (a < 0 || m_faces[static_cast<size_t>(a)].piece == m_faces[static_cast<size_t>(b)].piece)
                continue;
            const int pa = m_faces[static_cast<size_t>(a)].piece, pb = m_faces[static_cast<size_t>(b)].piece;
            join(a, b, 4.0f, static_cast<int>(d), at);
            joined.insert(std::minmax(pa, pb));
            ++doorLinks;
            if (std::getenv("TEK_AUTOPLAY_DEBUG"))
                std::fprintf(stderr, "[play] door %x joins room %d and %d (%.1f m apart)\n", m_doors[d].id, pa, pb, best);
        }
        // Pieces without a door between them: stairs, gaps, windows and rooms the mesh leaves out. The nearest place on the
        // same floor for each pair; used when it is a step (2.6 m), and up to 14 m when the two are not joined any other way
        struct Gap { float d; int a, b; V3 at; };
        std::map<std::pair<int, int>, Gap> gap;
        for (size_t i = 0; i < m_faces.size(); ++i)
            for (int k = 0; k < 3; ++k)
                if (m_faces[i].n[k] < 0)
                    for (size_t j = 0; j < m_faces.size(); ++j)
                    {
                        if (m_faces[j].piece == m_faces[i].piece || std::fabs(m_faces[j].center.y - m_faces[i].center.y) > 4.0f || flat(m_faces[j].center, m_faces[i].center) > 30.0f)
                            continue;
                        const V3 a = m_faces[i].mid[k], b = closest(m_faces[j], a);
                        const float dist = flat(a, b);
                        if (dist > 14.0f || std::fabs(a.y - b.y) > 1.2f)
                            continue;
                        const auto pair = std::minmax(m_faces[i].piece, m_faces[j].piece);
                        auto it = gap.find(pair);
                        if (it == gap.end() || dist < it->second.d)
                            gap[pair] = {dist, static_cast<int>(i), static_cast<int>(j), b};
                    }
        std::vector<int> group(static_cast<size_t>(m_pieces));
        for (int i = 0; i < m_pieces; ++i)
            group[static_cast<size_t>(i)] = i;
        auto top = [&](int x) { while (group[static_cast<size_t>(x)] != x) x = group[static_cast<size_t>(x)]; return x; };
        for (auto &pr : joined)
            group[static_cast<size_t>(top(pr.first))] = top(pr.second);
        std::vector<std::pair<std::pair<int, int>, Gap>> gaps(gap.begin(), gap.end());
        std::sort(gaps.begin(), gaps.end(), [](const auto &x, const auto &y) { return x.second.d < y.second.d; });
        for (auto &g : gaps)
        {
            const bool apart = top(g.first.first) != top(g.first.second);
            if (joined.count(g.first) || !(g.second.d < 2.6f || apart))
                continue;
            join(g.second.a, g.second.b, 8.0f + g.second.d, -1, g.second.at);
            group[static_cast<size_t>(top(g.first.first))] = top(g.first.second);
            ++gapLinks;
            if (std::getenv("TEK_AUTOPLAY_DEBUG"))
                std::fprintf(stderr, "[play] gap joins room %d and %d (%.1f m)\n", g.first.first, g.first.second, g.second.d);
        }
        std::fprintf(stderr, "[play] %.1f s: level %s: %u floor pieces in %d rooms, %zu doors (%d join two rooms), %d gaps\n", t, m_level.c_str(), m_count, m_pieces,
                     m_doors.size(), doorLinks, gapLinks);
    }
    void join(int a, int b, float cost, int door, V3 at)
    {
        m_links[static_cast<size_t>(a)].push_back({b, cost, door, at});
        m_links[static_cast<size_t>(b)].push_back({a, cost, door, at});
    }
    static uint64_t key(int a, int b) { return static_cast<uint64_t>(static_cast<uint32_t>(a)) << 32 | static_cast<uint32_t>(b); }

    void spread(int from, double t)
    {
        const size_t n = m_faces.size();
        m_cost.assign(n, 1e9f), m_prev.assign(n, -1), m_prevLink.assign(n, -1);
        std::priority_queue<std::pair<float, int>, std::vector<std::pair<float, int>>, std::greater<>> q;
        m_cost[static_cast<size_t>(from)] = 0;
        q.push({0.0f, from});
        while (!q.empty())
        {
            const auto [c, x] = q.top();
            q.pop();
            if (c > m_cost[static_cast<size_t>(x)])
                continue;
            auto go = [&](int to, float cost, int link)
            {
                if (auto b = m_banned.find(key(x, to)); b != m_banned.end() && t < b->second)
                    return;
                const float nc = c + cost + (closed(to) ? 3.0f : 0.0f);
                if (nc < m_cost[static_cast<size_t>(to)])
                    m_cost[static_cast<size_t>(to)] = nc, m_prev[static_cast<size_t>(to)] = x, m_prevLink[static_cast<size_t>(to)] = link, q.push({nc, to});
            };
            const Face &f = m_faces[static_cast<size_t>(x)];
            for (int to : f.n)
                if (to >= 0)
                    go(to, flat(f.center, m_faces[static_cast<size_t>(to)].center) + 0.1f, -1);
            const auto &ls = m_links[static_cast<size_t>(x)];
            for (size_t i = 0; i < ls.size(); ++i)
                go(ls[i].to, flat(f.center, m_faces[static_cast<size_t>(ls[i].to)].center) + ls[i].cost, static_cast<int>(i));
        }
    }
    std::vector<int> route(int to) const
    {
        std::vector<int> r;
        for (int x = to; x >= 0; x = m_prev[static_cast<size_t>(x)])
            r.push_back(x);
        std::reverse(r.begin(), r.end());
        return r;
    }
    void plan(int to)
    {
        m_way.clear();
        const std::vector<int> r = route(to);
        for (size_t i = 1; i < r.size(); ++i)
        {
            const Face &a = m_faces[static_cast<size_t>(r[i - 1])];
            const int l = m_prevLink[static_cast<size_t>(r[i])];
            if (l >= 0)
            {
                const Link &k = m_links[static_cast<size_t>(r[i - 1])][static_cast<size_t>(l)];
                const int id = k.door >= 0 ? k.door : 100000 + r[i];
                m_way.push_back({{k.at.x, a.center.y, k.at.z}, id, r[i - 1], r[i]});
                m_way.push_back({closest(m_faces[static_cast<size_t>(r[i])], k.at), id, r[i - 1], r[i]});
                m_way.push_back({m_faces[static_cast<size_t>(r[i])].center, -1});
            }
            else
                for (int k = 0; k < 3; ++k)
                    if (a.n[k] == r[i])
                    {
                        m_way.push_back({a.mid[k], -1});
                        break;
                    }
        }
        m_way.push_back({m_faces[static_cast<size_t>(to)].center, -1});
        // straight to the farthest point that can be reached over the floor, but never past a doorway
        size_t first = 0;
        while (first + 1 < m_way.size() && passed(m_way[first], m_way[first + 1], m_last))
            ++first;
        size_t far = first;
        for (size_t i = first + 1; i < m_way.size() && i < first + 24 && m_way[i - 1].second < 0 && m_way[i].second < 0; ++i)
            if (clear(m_last, m_way[i].first))
                far = i;
        m_way.erase(m_way.begin(), m_way.begin() + static_cast<std::ptrdiff_t>(far));
    }
    static bool passed(const Point &w, const Point &next, const V3 &at) // reached, or already past it on the way to the next
    {
        return flat(w.first, at) < 0.45f || (w.second >= 0 && w.second == next.second && flat(at, next.first) < flat(w.first, next.first) && flat(w.first, at) < 2.0f);
    }
    bool clear(const V3 &a, const V3 &b) const
    {
        const int piece = m_faces[static_cast<size_t>(m_face)].piece, n = static_cast<int>(flat(a, b) / 0.3f) + 1;
        int last = m_face;
        for (int i = 1; i <= n; ++i)
        {
            const float k = static_cast<float>(i) / static_cast<float>(n);
            const V3 p{a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.z + (b.z - a.z) * k};
            auto on = [&](int f)
            {
                const V3 q = closest(m_faces[static_cast<size_t>(f)], p);
                return flat(q, p) < 0.12f && std::fabs(q.y - p.y) < 1.6f;
            };
            if (on(last))
                continue;
            bool found = false;
            for (int x : m_faces[static_cast<size_t>(last)].n)
                if (x >= 0 && !found && on(x))
                    last = x, found = true;
            for (size_t f = 0; f < m_faces.size() && !found; ++f)
                if (m_faces[f].piece == piece && on(static_cast<int>(f)))
                    last = static_cast<int>(f), found = true;
            if (!found)
                return false;
        }
        return true;
    }
    bool pickGoal()
    {
        int room = -1, spot = -1;
        for (size_t i = 0; i < m_faces.size(); ++i)
        {
            if (m_faces[i].seen || m_cost[i] >= 1e8f)
                continue;
            const int f = static_cast<int>(i);
            if (!m_pieceSeen[static_cast<size_t>(m_faces[i].piece)] && (room < 0 || m_cost[i] < m_cost[static_cast<size_t>(room)]))
                room = f;
            if (m_cost[i] > 5.0f && (spot < 0 || m_cost[i] < m_cost[static_cast<size_t>(spot)]))
                spot = f;
        }
        m_goal = room >= 0 && (spot < 0 || m_cost[static_cast<size_t>(room)] < m_cost[static_cast<size_t>(spot)] + 25.0f) ? room : spot;
        return m_goal >= 0;
    }

    void play(double t, uint32_t p, const V3 &at, uint32_t camera)
    {
        const V3 right = v3(camera + 0x24u), fwd = v3(camera + 0x3Cu);
        const float step = flat(at, m_last);
        if (step < 3.0f)
            m_walked += step;
        // doors walked through: the step crosses the doorway
        for (Door &d : m_doors)
            if (!d.open && flat(d.at, at) < 0.8f && at.y > d.at.y - 2.4f && at.y < d.at.y + 0.6f)
            {
                d.open = true;
                if (d.passed)
                    continue;
                d.passed = true;
                std::fprintf(stderr, "[play] %.1f s: went through door %x at %.1f %.1f %.1f\n", t, d.id, d.at.x, d.at.y, d.at.z);
            }
        m_last = at;
        int here = faceAt(at, 60.0f); // (some start rooms are not on the mesh: go to the nearest floor that is)
        const bool level = here >= 0;
        if (!level) // a raised start, 3 m above the first mapped floor (harb2nd1)
            here = faceAt(at, 60.0f, 9.0f);
        if (here >= 0)
        {
            m_face = here;
            const Face &h = m_faces[static_cast<size_t>(here)];
            // really on the mesh, not next to it behind a wall: on at 0.3 m, off again beyond 1.2 m
            const float away = flat(closest(h, at), at) + (level ? 0.0f : 5.0f);
            if (away < 0.3f && m_offMesh)
            {
                std::fprintf(stderr, "[play] %.1f s: on the mapped floor at %.1f %.1f %.1f (%zu blocked spots learned)\n", t, at.x, at.y, at.z, m_blocked.size());
                m_offMesh = false, m_planAt = -1, m_goalAt = t;
            }
            else if (away > 1.2f && !m_offMesh && !m_crossing)
            {
                m_offMesh = true, forget(), m_floorY = 1e9f, m_goAt = -1, m_exit = -1;
                std::fprintf(stderr, "[play] %.1f s: off the mapped floor at %.1f %.1f %.1f: looking for a way\n", t, at.x, at.y, at.z);
            }
            const bool onIt = !m_offMesh && away < 1.2f;
            if (onIt && h.piece != m_prevPiece)
            {
                m_prevPiece = h.piece;
                if (!m_pieceSeen[static_cast<size_t>(h.piece)])
                {
                    m_pieceSeen[static_cast<size_t>(h.piece)] = 1;
                    std::fprintf(stderr, "[play] %.1f s: entered room %d at %.1f %.1f %.1f\n", t, h.piece, at.x, at.y, at.z);
                }
            }
            for (Face &f : m_faces)
                if (onIt && !f.seen && std::fabs(closest(f, at).y - at.y) < 1.6f && (&f == &h || (f.piece == h.piece && flat(closest(f, at), at) < 1.2f)))
                    f.seen = true;
        }
        if (m_face < 0)
            return;
        if (t - m_sumAt >= 5.0)
            m_sumAt = t, summary(t, "now", &at);

        // a message or a scene has the controls: nothing turned and nothing moved for 2.5 s although asked to
        if (flat(at, m_stillPos) > 0.35f || std::fabs(at.y - m_stillPos.y) > 0.35f)
            m_stillPos = at, m_stillAt = t, m_unstickStage = 0;
        if (std::fabs(fwd.x - m_turnFwd.x) + std::fabs(fwd.z - m_turnFwd.z) > 0.02f)
            m_turnFwd = fwd, m_turnAt = t;
        if (t - m_stillAt > 2.5 && t - m_turnAt > 2.5 && t > m_messageUntil)
        {
            m_messageUntil = t + 1.2;
            m_unstickStage = 0;
        }
        if (t < m_messageUntil)
        {
            put(m_messageUntil - t > 0.9 ? Cross : 0, 220, 128, 128, 128, true); // the turn shows when the controls are back
            return;
        }

        if (m_crossing)
        {
            const Point &w = m_way.front();
            const bool there = here >= 0 && m_faces[static_cast<size_t>(here)].piece == m_faces[static_cast<size_t>(w.b)].piece && flat(closest(m_faces[static_cast<size_t>(here)], at), at) < 0.3f;
            if (there || t - m_crossAt > 14.0)
            {
                if (!there)
                {
                    m_banned[key(w.a, w.b)] = t + 60.0;
                    std::fprintf(stderr, "[play] %.1f s: could not get across at %.1f %.1f %.1f\n", t, at.x, at.y, at.z);
                }
                m_crossing = false, m_planAt = -1;
                m_way.clear();
            }
        }
        if (!m_crossing && !m_way.empty() && m_way.front().second >= 0)
            m_crossing = true, m_crossAt = t;
        if (m_crossing && t - m_foeLook > 0.4)
            m_foeLook = t, spread(m_face, t), chooseFoe(t, p, at);
        if (!m_crossing && !m_detour && (m_planAt < 0 || t - m_planAt > 0.4))
        {
            m_planAt = t;
            spread(m_face, t);
            chooseFoe(t, p, at);
            if (m_foe)
            {
                const int f = faceAt(v3(m_foe + 0x18u));
                if (f >= 0 && m_cost[static_cast<size_t>(f)] < 1e8f)
                    plan(f);
            }
            else
            {
                if (m_offMesh)
                    m_goalAt = t;
                if (m_goal < 0 || m_faces[static_cast<size_t>(m_goal)].seen || m_cost[static_cast<size_t>(m_goal)] >= 1e8f || t - m_goalAt > 45.0)
                {
                    if (m_goal >= 0 && t - m_goalAt > 45.0)
                        m_faces[static_cast<size_t>(m_goal)].seen = true, m_gaveUp++; // could not get there: leave it
                    m_goalAt = t;
                    if (!pickGoal())
                    {
                        if (std::getenv("TEK_AUTOPLAY_DEBUG"))
                        {
                            std::map<int, std::pair<int, int>> left; // room -> unseen and reachable, unseen
                            for (size_t i = 0; i < m_faces.size(); ++i)
                                if (!m_faces[i].seen)
                                    left[m_faces[i].piece].first += m_cost[i] < 1e8f, ++left[m_faces[i].piece].second;
                            for (auto &l : left)
                                std::fprintf(stderr, "[play] left: room %d, %d of %d in reach\n", l.first, l.second.first, l.second.second);
                            std::fprintf(stderr, "[play] standing on face %d of room %d, %zu ways banned\n", m_face, m_faces[static_cast<size_t>(m_face)].piece, m_banned.size());
                        }
                        m_banned.clear(); // everything open was seen: try the ways that failed again
                    }
                }
                if (m_goal >= 0)
                    plan(m_goal);
                else
                    m_way.clear();
            }
        }

        uint32_t buttons = 0;
        V3 look = fwd, go{};
        bool move = false;
        int door = -1;
        while (m_way.size() > 1 && (!m_crossing || m_way[1].second >= 0) && passed(m_way[0], m_way[1], at))
            m_way.erase(m_way.begin());
        for (const auto &w : m_way)
        {
            if (flat(w.first, at) < 0.1f)
                break;
            const float d = flat(w.first, at);
            go = {(w.first.x - at.x) / d, 0, (w.first.z - at.z) / d};
            look = go;
            door = w.second < 100000 ? w.second : -1;
            move = true;
            break;
        }
        const bool exploring = m_offMesh && !m_crossing;
        if (exploring) // not on the mesh: feel the way to it
        {
            // the way out of such a room is mostly a door: to the nearest one first, 25 s each, then to any mapped floor
            if (m_exit >= 0 && (m_doors[static_cast<size_t>(m_exit)].open || t > m_exitUntil))
                m_exit = -1, m_goAt = -1, m_visits.clear();
            if (m_exit < 0)
            {
                float bd = 25.0f;
                for (size_t i = 0; i < m_doors.size(); ++i)
                    if (Door &d = m_doors[i]; !d.tried && !d.open && d.at.y > at.y - 0.6f && d.at.y < at.y + 2.4f && flat(d.at, at) < bd)
                        bd = flat(d.at, at), m_exit = static_cast<int>(i);
                if (m_exit >= 0)
                    m_doors[static_cast<size_t>(m_exit)].tried = true, m_exitUntil = t + 25.0;
            }
            go = look = explore(t, at, m_exit >= 0 ? &m_doors[static_cast<size_t>(m_exit)].at : nullptr);
            move = go.x != 0 || go.z != 0, door = m_exit;
        }
        // something in the way (a door that swung open, furniture): around it, to the farthest point of the way in this room
        if (move && !exploring && !m_detour && t - m_stillAt > 1.0 && !m_way.empty() && !(m_foe && flat(v3(m_foe + 0x18u), at) < 5.0f))
        {
            size_t i = 0;
            if (m_crossing)
                while (i + 1 < m_way.size() && m_way[i + 1].second >= 0)
                    ++i;
            else
                while (i + 1 < m_way.size() && m_way[i + 1].second < 0 && flat(m_way[i].first, at) < 3.0f)
                    ++i;
            if (flat(m_way[i].first, at) > 0.6f)
                m_detour = true, m_detourTo = m_way[i].first, m_detourUntil = t + 12.0, m_goAt = -1, m_visits.clear(), ++m_detours;
        }
        if (m_detour)
        {
            const bool there = flat(m_detourTo, at) < 0.6f;
            if (!exploring && !there && t < m_detourUntil)
            {
                const V3 way = explore(t, at, &m_detourTo);
                if (way.x != 0 || way.z != 0)
                    go = look = way, move = true;
            }
            if (exploring || there || t >= m_detourUntil)
            {
                m_detour = false, m_planAt = -1;
                if (!there && !exploring && m_goal >= 0)
                {
                    const std::vector<int> r = route(m_goal);
                    if (m_crossing)
                        m_banned[key(m_way.front().a, m_way.front().b)] = t + 60.0;
                    else if (r.size() > 1)
                        m_banned[key(r[0], r[1])] = t + 60.0;
                    m_crossing = false, m_goal = -1;
                    std::fprintf(stderr, "[play] %.1f s: no way around at %.1f %.1f %.1f: trying another way\n", t, at.x, at.y, at.z);
                }
            }
        }
        float pitch = 0;
        if (m_foe)
        {
            const V3 e = v3(m_foe + 0x18u);
            const float d = std::max(0.5f, flat(e, at));
            look = {(e.x - at.x) / d, 0, (e.z - at.z) / d};
            pitch = std::atan2(e.y - at.y - 0.35f, d);
            if (d < 5.0f && !exploring && !m_detour)
                move = false;
        }
        const float cross = right.x * look.x + right.z * look.z, along = fwd.x * look.x + fwd.z * look.z;
        const float turn = std::atan2(cross, along) * 57.29578f;
        const float err = (pitch - std::asin(std::clamp(fwd.y, -1.0f, 1.0f))) * 57.29578f;
        int rx = 128, ry = 128;
        if (std::fabs(turn) > 2.0f)
            rx = 128 + static_cast<int>((turn > 0 ? 1.0f : -1.0f) * std::min(127.0f, 42.0f + std::fabs(turn) * 2.5f));
        if (std::fabs(err) > 2.5f)
            ry = 128 - static_cast<int>(m_pitchSign * (err > 0 ? 1.0f : -1.0f) * std::min(90.0f, 42.0f + std::fabs(err) * 2.0f));
        if (std::fabs(err) > 6.0f && t - m_pitchAt > 0.7) // is up really up? (the invert setting)
        {
            if (m_pitchErr * err > 0 && std::fabs(err) > std::fabs(m_pitchErr) + 3.0f)
                m_pitchSign = -m_pitchSign;
            m_pitchErr = err, m_pitchAt = t;
        }
        // an enemy in front: fire
        if (m_foe && std::fabs(turn) < 5.0f && std::fabs(err) < 8.0f && !innocentInLine(p, at, look))
        {
            if (t - m_fireAt > 0.3)
                m_fireAt = t, ++m_shots;
            if (t - m_fireAt < 0.12)
                buttons |= R1;
        }
        // what can be used here: a door is kicked, then tried with CROSS and TRIANGLE; other things are used once
        const uint32_t useId = u32(0x53A2E0u + 0x1344u);
        if (const uint32_t o = byId(useId); o && !m_foe)
        {
            const uint32_t kind = u32(o + 0xCu);
            const bool isDoor = kind == 5u && (u32(o + 0x254u) & 0x4000000u);
            const bool wanted = isDoor ? (door >= 0 || t - m_stillAt > 0.4) : (kind == 5u || kind == 2u) && t > m_skip[useId] &&
                                                                                          std::none_of(m_doors.begin(), m_doors.end(), [&](const Door &d) { return d.id == useId; }); // (an open door: left alone)
            if (wanted && t - m_doorAt > 1.3)
            {
                m_doorAt = t;
                m_doorTry = useId == m_doorId ? m_doorTry + 1 : 0;
                m_doorId = useId;
                if (isDoor)
                    forget(); // it may be open now
                m_press = isDoor ? (m_doorTry % 3 == 0 ? Square : m_doorTry % 3 == 1 ? Cross : Triangle) : Cross;
                isDoor ? ++m_kicks : ++m_uses;
                if (!isDoor)
                    m_skip[useId] = t + 600.0;
                if (m_doorTry < 3)
                    std::fprintf(stderr, "[play] %.1f s: %s %x at %.1f %.1f %.1f with %s\n", t, isDoor ? "door" : kind == 5u ? "thing" : "item", useId, f32(o + 0x18u),
                                 f32(o + 0x1Cu), f32(o + 0x20u), m_press == Square ? "SQUARE" : m_press == Cross ? "CROSS" : "TRIANGLE");
            }
        }
        if (t - m_doorAt < 0.15)
            buttons |= m_press;
        // not getting on: step aside, then take another way
        if (move && t - m_stillAt > 2.0 + 1.6 * m_unstickStage)
        {
            ++m_unstickStage, ++m_unstick;
            m_side = -m_side;
            if (!exploring && !m_detour)
                m_sideUntil = t + 0.7;
            if (m_unstickStage % 3 == 2)
                m_doorAt = t, m_press = m_unstickStage % 2 ? Cross : Square; // a door that is not offered, a thing to climb
            if (m_unstickStage >= 5 && !m_detour && !exploring && !m_way.empty() && !m_foe && m_goal >= 0)
            {
                const std::vector<int> r = route(m_goal);
                if (m_crossing)
                    m_banned[key(m_way.front().a, m_way.front().b)] = t + 60.0;
                else
                    for (size_t i = 1; i < r.size() && i < 4; ++i)
                        if (i == 1 || m_prevLink[static_cast<size_t>(r[i])] >= 0)
                            m_banned[key(r[i - 1], r[i])] = t + 60.0;
                m_crossing = false;
                std::fprintf(stderr, "[play] %.1f s: no way on at %.1f %.1f %.1f: trying another way\n", t, at.x, at.y, at.z);
                m_unstickStage = 0, m_stillAt = t, m_planAt = -1, m_goal = -1;
            }
        }
        int lx = 128, ly = 128;
        if (move)
        {
            float a = go.x * fwd.x + go.z * fwd.z, b = go.x * right.x + go.z * right.z;
            if (t < m_sideUntil)
                b = m_side, a = -0.3f;
            const float l = std::max(0.01f, std::hypot(a, b));
            lx = 128 + static_cast<int>(127.0f * b / l), ly = 128 - static_cast<int>(127.0f * a / l);
        }
        put(buttons, rx, ry, lx, ly, true);
    }
    // Off the mesh: a map of 0.5 m squares, all taken as free until walking into one fails. The shortest way over it to any
    // mapped floor of this height, planned anew as walls are found, gets out of any room that has a way out.
    void forget() { m_blocked.clear(), m_visits.clear(); }
    static uint64_t square(int x, int z) { return static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32 | static_cast<uint32_t>(z); }
    V3 explore(double t, const V3 &at, const V3 *target = nullptr) // target: there instead (around things that stand in the way)
    {
        constexpr float size = 0.5f;
        constexpr int reach = 60; // squares each way
        auto cell = [&](float v) { return static_cast<int>(std::floor(v / size)); };
        if (std::fabs(at.y - m_floorY) > 1.0f) // another height: another map
        {
            m_floorY = at.y;
            m_floor.clear(), forget();
            bool low = false;
            for (const float high : {1.6f, 6.0f}) // nothing mapped at this height: the floor below or above him (a ramp or stairs lead there)
            for (const Face &f : m_faces)
            {
                if (high > 2.0f && low)
                    break;
                if (std::fabs(f.center.y - at.y) > 6.0f)
                    continue;
                const auto [x0, x1] = std::minmax({f.c[0].x, f.c[1].x, f.c[2].x});
                const auto [z0, z1] = std::minmax({f.c[0].z, f.c[1].z, f.c[2].z});
                for (int x = cell(x0); x <= cell(x1); ++x)
                    for (int z = cell(z0); z <= cell(z1); ++z)
                    {
                        const V3 c{(static_cast<float>(x) + 0.5f) * size, at.y, (static_cast<float>(z) + 0.5f) * size}, q = closest(f, c);
                        if (flat(q, c) < 0.2f && std::fabs(q.y - at.y) < high)
                            m_floor.insert(square(x, z)), low |= high < 2.0f && std::abs(x - cell(at.x)) <= reach && std::abs(z - cell(at.z)) <= reach;
                    }
            }
        }
        const int cx = cell(at.x), cz = cell(at.z);
        if (!target)
            m_floor.erase(square(cx, cz)); // here, and still not on the mesh: this square is not it
        const float got = (at.x - m_goFrom.x) * m_go.x + (at.z - m_goFrom.z) * m_go.z;
        if (m_goAt >= 0 && (t - m_goAt > 0.35 || got > 0.45f))
        {
            if (got < 0.18f && t - m_doorAt > 1.3) // hardly moved that way: something is there
            {
                int bx = cell(at.x + m_go.x * 0.5f), bz = cell(at.z + m_go.z * 0.5f);
                if (bx == cx && bz == cz)
                    std::fabs(m_go.x) > std::fabs(m_go.z) ? bx += m_go.x > 0 ? 1 : -1 : bz += m_go.z > 0 ? 1 : -1;
                m_blocked.insert(square(bx, bz));
            }
            m_goAt = -1;
        }
        if (m_goAt >= 0)
            return m_go;
        std::map<uint64_t, uint64_t> from;
        std::priority_queue<std::pair<float, uint64_t>, std::vector<std::pair<float, uint64_t>>, std::greater<>> q;
        std::map<uint64_t, float> cost;
        const uint64_t start = square(cx, cz);
        cost[start] = 0;
        q.push({0.0f, start});
        uint64_t end = ~0ull;
        while (!q.empty())
        {
            const auto [c, k] = q.top();
            q.pop();
            if (c > cost[k])
                continue;
            const int x = static_cast<int>(k >> 32), z = static_cast<int>(k & 0xFFFFFFFFu);
            if (k != start && (target ? std::hypot((static_cast<float>(x) + 0.5f) * size - target->x, (static_cast<float>(z) + 0.5f) * size - target->z) < 0.5f : m_floor.count(k) != 0))
            {
                end = k;
                break;
            }
            for (int dx = -1; dx <= 1; ++dx)
                for (int dz = -1; dz <= 1; ++dz)
                {
                    const uint64_t n = square(x + dx, z + dz);
                    if ((dx != 0) == (dz != 0) || std::abs(x + dx - cx) > reach || std::abs(z + dz - cz) > reach || m_blocked.count(n))
                        continue; // (straight moves only: a diagonal one slides along a wall and hides it)
                    const auto v = m_visits.find(n);
                    const float nc = c + (target && !m_floor.count(n) ? 2.5f : 1.0f) + (v == m_visits.end() ? 0.0f : 0.6f * static_cast<float>(v->second));
                    if (auto it = cost.find(n); it == cost.end() || nc < it->second)
                        cost[n] = nc, from[n] = k, q.push({nc, n});
                }
        }
        if (end == ~0ull) // walled in on every side it knows of: forget it and feel again
        {
            std::fprintf(stderr, "[play] %.1f s: no way out found from %.1f %.1f %.1f (%zu blocked spots), starting over\n", t, at.x, at.y, at.z, m_blocked.size());
            if (t - m_closedAt > 6.0) // a person or a kick can look like a wall: first only what is right here
            {
                for (int x = -3; x <= 3; ++x)
                    for (int z = -3; z <= 3; ++z)
                        m_blocked.erase(square(cx + x, cz + z));
                m_closedAt = t;
                return {};
            }
            forget();
            m_detourUntil = 0; // (a detour: failed)
            return {};
        }
        if (target && end == start)
            return {};
        while (from.count(end) && from[end] != start)
            end = from[end];
        const V3 to{(static_cast<float>(static_cast<int>(end >> 32)) + 0.5f) * size, at.y, (static_cast<float>(static_cast<int>(end & 0xFFFFFFFFu)) + 0.5f) * size};
        // straight along the axis it is a step on, a little toward the middle of the row
        const float ax = to.x - at.x, az = to.z - at.z;
        const bool alongX = static_cast<int>(end >> 32) != cx;
        const V3 way = alongX ? V3{ax > 0 ? 1.0f : -1.0f, 0, std::clamp(az * 0.8f, -0.3f, 0.3f)} : V3{std::clamp(ax * 0.8f, -0.3f, 0.3f), 0, az > 0 ? 1.0f : -1.0f};
        const float d = std::hypot(way.x, way.z);
        ++m_visits[start];
        m_go = {way.x / d, 0, way.z / d}, m_goFrom = at, m_goAt = t;
        return m_go;
    }
    bool innocentInLine(uint32_t p, const V3 &at, const V3 &aim) const // (a killed innocent is Game Over)
    {
        for (uint32_t i = 0; i < 0x800u; ++i)
        {
            const uint32_t o = object(i);
            if (!o || o == p || o == m_foe || u32(o + 0xCu) != 0u || u32(o + 0xD8u) == 0u || !(f32(o + 0xD4u) > 0.0f))
                continue;
            const V3 e = v3(o + 0x18u);
            const float dx = e.x - at.x, dz = e.z - at.z, ahead = dx * aim.x + dz * aim.z;
            if (ahead > 0.0f && ahead < 25.0f && std::fabs(e.y - at.y) < 2.5f && std::fabs(dx * aim.z - dz * aim.x) < 0.8f + 0.12f * ahead)
                return true;
        }
        return false;
    }
    void chooseFoe(double t, uint32_t p, const V3 &at)
    {
        if (m_foe)
        {
            const uint32_t o = byId(m_foeId);
            const float hp = o ? f32(o + 0xD4u) : 0.0f;
            if (!o || hp <= 0.0f)
            {
                m_down.insert(m_foeId);
                std::fprintf(stderr, "[play] %.1f s: enemy %x down (%zu so far)\n", t, m_foeId, m_down.size());
                m_foe = 0;
            }
            else if (hp != m_foeHp)
                m_foeHp = hp, m_foeAt = t;
            else if (t - m_foeAt > (m_offMesh ? 3.0 : 4.5)) // not hit for a while (behind something): go on
                m_skip[m_foeId] = t + 25.0, m_foe = 0;
        }
        uint32_t best = 0;
        float bd = 20.0f;
        for (uint32_t i = 0; i < 0x800u; ++i)
        {
            const uint32_t o = object(i);
            if (!o || o == p || u32(o + 0xCu) != 0u || u32(o + 0xD8u) != 0u || !(f32(o + 0xD4u) > 0.0f))
                continue;
            const uint32_t id = u32(o + 0x10u);
            if (auto s = m_skip.find(id); s != m_skip.end() && t < s->second)
                continue;
            const V3 e = v3(o + 0x18u);
            const float d = flat(e, at);
            if (!(d < bd) || std::fabs(e.y - at.y) > 2.0f)
                continue;
            const int f = faceAt(e);
            if (f < 0 || m_cost[static_cast<size_t>(f)] > d * 1.35f + 2.0f) // a wall or a door in between
                continue;
            bd = d, best = o;
        }
        if (best && best != m_foe)
            m_foeId = u32(best + 0x10u), m_foeHp = f32(best + 0xD4u), m_foeAt = t;
        m_foe = best;
    }
    void summary(double t, const char *what, const V3 *at = nullptr)
    {
        size_t seen = 0, rooms = 0, doors = 0;
        for (const Face &f : m_faces)
            seen += f.seen;
        for (char c : m_pieceSeen)
            rooms += c;
        for (const Door &d : m_doors)
            doors += d.passed;
        std::fprintf(stderr, "[play] %s %.1f s %s: rooms %zu/%d, floor %zu/%zu, doors walked through %zu/%zu, walked %.0f m, enemies down %zu, trigger %d, door presses %d, used %d, unstuck %d, went around %d, gave up %d, restarts %d",
                     what, t, m_level.c_str(), rooms, m_pieces, seen, m_faces.size(), doors, m_doors.size(), m_walked, m_down.size(), m_shots, m_kicks, m_uses, m_unstick, m_detours, m_gaveUp, m_restarts);
        if (at)
            std::fprintf(stderr, ", at %.1f %.1f %.1f, %s", at->x, at->y, at->z, m_foe ? "fighting" : m_goal >= 0 ? "walking" : "nowhere left to go");
        if (static const bool debug = std::getenv("TEK_AUTOPLAY_DEBUG") != nullptr; debug && at && m_face >= 0)
        {
            std::fprintf(stderr, " | face %d room %d, goal %d", m_face, m_faces[static_cast<size_t>(m_face)].piece, m_goal);
            if (m_goal >= 0)
                std::fprintf(stderr, " room %d at %.1f %.1f %.1f cost %.0f", m_faces[static_cast<size_t>(m_goal)].piece, m_faces[static_cast<size_t>(m_goal)].center.x, m_faces[static_cast<size_t>(m_goal)].center.y,
                             m_faces[static_cast<size_t>(m_goal)].center.z, m_cost.empty() ? -1.0f : m_cost[static_cast<size_t>(m_goal)]);
            std::fprintf(stderr, ", foe %x, crossing %d, way %zu:", m_foe, m_crossing, m_way.size());
            for (size_t i = 0; i < m_way.size() && i < 5; ++i)
                std::fprintf(stderr, " (%.1f %.1f %.1f %d)", m_way[i].first.x, m_way[i].first.y, m_way[i].first.z, m_way[i].second);
        }
        std::fprintf(stderr, "\n");
    }
    bool m_offMesh = false;
    std::map<uint64_t, int> m_visits;
    std::set<uint64_t> m_blocked, m_floor; // squares walked into in vain, squares with mapped floor
    float m_floorY = 1e9f;
    V3 m_go, m_goFrom;
    double m_goAt = -1, m_detourUntil = 0, m_exitUntil = 0, m_closedAt = -100;
    int m_exit = -1;
    bool m_detour = false;
    V3 m_detourTo;
    int m_detours = 0;
    int m_unstickStage = 0, m_doorTry = 0, m_gaveUp = 0, m_restarts = 0;
    uint32_t m_doorId = 0, m_foeId = 0;
    uint16_t m_press = 0;
};

// once a frame on the game's thread
inline void tick(uint8_t *ram, uint32_t camera)
{
    if (!enabled())
        return;
    static Player player;
    int32_t top;
    std::memcpy(&top, ram + 0x42C8C8u, 4);
    uint32_t state = 0;
    if (top >= 0 && top <= 64)
        std::memcpy(&state, ram + 0x4B2FB0u + 4u * static_cast<uint32_t>(top), 4);
    player.tick(ram, state, camera);
}
} // namespace tek_autoplay
