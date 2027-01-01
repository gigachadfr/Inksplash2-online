// A Salmon Run shift, for the website's and the launcher's replays. The game records its own replay file for battles only
// (hle_inkrec.cpp), so for a shift the positions are read where the game keeps them, from the start of the first wave's
// countdown to the shift's end. The ink's pictures are taken as in a battle; both are sent together.
//
// Recording (little-endian): "COR1", u8 this console's slot, u8 players, u32 start (unix time), then records:
//	u8 'K', u8 kind, u8 length, name       a kind of actor: the game's class name (CoopEnemySakelienGolden, CoopGoldenIkura...)
//	u8 'W', u16 frame, u8 wave (0..), u16 first frame, u16 last frame, u16 quota
//	u8 'B', u16 frame, u16 golden eggs delivered in this wave
//	u8 'C', u16 frame, u8 slot, u16 golden eggs, u16 power eggs (this shift's), u8 times down, u8 specials used in this wave,
//	        u16 weapon, u8 special weapon
//	u8 'L', u16 frame, u8 slot, u8 state (low 4 bits: 1 in play, 2 down; 16: carries a golden egg, 32: a squid, 64: in a super jump), i16 x 3 position * 16
//	u8 'A', u16 frame, u16 id, u8 kind     an actor appears
//	u8 'P', u16 frame, u16 id, i16 x 3     where it is (only when it moves: between two of them, a straight line)
//	u8 'G', u16 frame, u16 id              it is gone
//	u8 'E', u16 frame                      the end
//
// Main 5.5.2: *0x7102daeac0 the shift (+0x28 wave, +0x2c its first frame, +0x30 its last one, +0x34 frames left; *(+0x20) the
// rule: +0xd8 delivered, +0xdc quota); *0x7102da2248 the players' numbers (+0xb50: 1 in play, 2 everybody down; from +0x36c, 0x114
// bytes a slot: +0 state, +4 power eggs, +8 carries, +0xc golden eggs, +0x14 times down, +0x100 weapon, +0x108 special,
// +0x10c specials used; a Great War's slots 4 to 11 from +0xbc0, hle_greatwar.cpp); **0x7102cfd910 the match (+0x454 frame); **0x7102cfdcf8 the players (+0x5c8 own slot, +0x624 how many,
// +0x638 list; a player's +0x480 slot, +0x748 position). Actor classes: a tree from 0x7102d54678 (+0x10 first child, +0x18 next one, a
// child's +0x20 its class, +0x50 name, +0x40 actors, +0x38 the first one's node; a node's +0x10 the actor, whose +0x2d0 is the next
// node). An actor: +0x38 not 0 while it is in play, +0x39c position.
#include "hle.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

extern "C" u64 g_rt_heap_base;
extern "C" u64 kernel_heap_size(void);

bool player_form(u64 p, bool* squid, u32* from, u32* to);   // (hle_inkrec.cpp)

namespace {
constexpr u32 kPlayers = 6, kActors = 15, kMaxBytes = 900000;   // frames between two looks
constexpr u64 kStride = 0x114;
constexpr u32 kSlots = 12;
bool ok(u64 p, u64 len) {
    const u64 img = 0x7100000000ull, hb = g_rt_heap_base;
    return p && !(p & 7) && ((p >= img && p + len <= img + 0x3000000ull) || (hb && p >= hb && p + len <= hb + kernel_heap_size()));
}
u64 at(u64 p) { return ok(p, 8) ? ld64(p) : 0; }
float f32(u64 p) { const u32 v = ld32(p); float f; memcpy(&f, &v, 4); return f; }

using i16 = int16_t;
struct Pos { i16 v[3]; };
bool position(u64 p, Pos& o) {
    for (int i = 0; i < 3; i++) {
        const float f = f32(p + 4 * (u64)i);
        if (!(f > -2040 && f < 2040)) return false;
        o.v[i] = (i16)lrintf(f * 16);
    }
    return true;
}
bool moved(const Pos& a, const Pos& b) { return abs(a.v[0] - b.v[0]) > 16 || abs(a.v[1] - b.v[1]) > 48 || abs(a.v[2] - b.v[2]) > 16; }

struct Kind { u64 cls; int n; std::string name; };
struct Actor { u64 a; u16 id; Pos p; u32 seen, told; bool here; };
struct Player { bool any; u8 state; Pos p; u32 seen, told; u32 num[7]; };
struct Rec {
    std::string out;
    std::vector<Kind> kinds;
    std::vector<std::vector<Actor>> actors;   // (by kind; the game keeps them all from the start: it only wakes them)
    Player pl[kSlots];
    u32 wave[4], got, ids, next_p, next_a, last, over, still;   // still: pictures shown since the match's frame last changed
    std::chrono::steady_clock::time_point ticked;
} r;
bool g_on;
std::string g_done;

void put(u32 v, int n) { for (int i = 0; i < n; i++) r.out += (char)(v >> (8 * i)); }
void rec(char t, u32 f) { r.out += t; put(f, 2); }
void put(const Pos& p) { for (i16 v : p.v) put((u16)v, 2); }

void classes(u64 c, int depth, int& budget) {
    if (!ok(c, 0x58) || depth > 12 || --budget < 0) return;
    const u64 n = ld64(c + 0x50);
    if (n) {
        char b[40] = {};
        for (int i = 0; i < 39 && ((n >= 0x7100000000ull && n + (u64)i < 0x7103000000ull) || ok((n + (u64)i) & ~7ull, 8)); i++)
            if (!(b[i] = (char)ld8(n + (u64)i))) break;
        const int count = (int)ld32(c + 0x40);
        if (count > 0 && count <= 200 && r.kinds.size() < 40 &&
            ((!strncmp(b, "CoopEnemySake", 13) && !strstr(b, "Bullet")) || !strcmp(b, "CoopGoldenIkura") || !strcmp(b, "CoopIkuraBank")))
            r.kinds.push_back({c, count, b});
    }
    u64 k = ld64(c + 0x10);
    for (int i = 0; i < 200 && ok(k, 0x28); i++) {
        const u64 q = ld64(k + 0x20);
        classes(q, depth + 1, budget);
        k = at(q + 0x18);
    }
}
void begin(u32 f) {
    r = Rec{};
    r.last = f; r.next_p = r.next_a = f; r.got = ~0u; r.wave[0] = ~0u;
    const u64 m = at(at(0x7102cfdcf8ull));
    r.out = "COR1";
    put(ok(m, 0x640) ? std::min(ld32(m + 0x5c8), 255u) : 0, 1);
    put(ok(m, 0x640) ? std::min(ld32(m + 0x624), 255u) : 0, 1);
    put((u32)time(nullptr), 4);
    int budget = 4000;
    classes(0x7102d54678ull, 0, budget);
    for (size_t k = 0; k < r.kinds.size(); k++) {
        r.out += 'K'; put((u32)k, 1); put((u32)r.kinds[k].name.size(), 1); r.out += r.kinds[k].name;
        std::vector<Actor> l;
        u64 n = ld64(r.kinds[k].cls + 0x38);
        for (int i = 0; i < r.kinds[k].n && ok(n, 0x18); i++) {
            const u64 a = ld64(n + 0x10);
            if (!ok(a, 0x3b0)) break;
            l.push_back({a, 0, {}, 0, 0, false});
            n = ld64(a + 0x2d0);
            if (n == r.kinds[k].cls + 0x30) break;
        }
        r.actors.push_back(std::move(l));
    }
    g_on = true;
}
void end(u32 f, const char* why) {
    rec('E', f);
    size_t n = 0;
    for (auto& l : r.actors) n += l.size();
    printf("[coop] shift recorded: %u s, %u waves, %u actors seen of %zu, %zu bytes (%s)\n", f / 60, r.wave[0] + 1, r.ids, n, r.out.size(), why);
    g_on = false;
    g_done = std::move(r.out);
    r = Rec{};
}
void players(u32 f, u64 d) {
    const u64 m = at(at(0x7102cfdcf8ull)), l = ok(m, 0x640) ? ld64(m + 0x638) : 0;
    const u32 n = l ? std::min(ld32(m + 0x624), kSlots) : 0;
    for (u32 i = 0; i < n; i++) {
        const u64 p = at(l + 8 * i);
        if (!ok(p, 0x758)) continue;
        const u32 s = ld32(p + 0x480);
        if (s >= kSlots) continue;
        Player& q = r.pl[s];
        const u64 b = d + (s < 4 ? 0x36c + kStride * s : 0xbc0 + kStride * (s - 4));
        const u32 st = ld32(b), num[7] = {ld32(b + 0xc), ld32(b + 4), ld32(b + 0x14), ld32(b + 0x10c), ld32(b + 0x100), ld32(b + 0x108), 0};
        if (!q.any || memcmp(num, q.num, sizeof num)) {
            memcpy(q.num, num, sizeof num);
            rec('C', f); put(s, 1); put(std::min(num[0], 0xffffu), 2); put(std::min(num[1], 0xffffu), 2); put(std::min(num[2], 255u), 1); put(std::min(num[3], 255u), 1);
            put(std::min(num[4], 0xffffu), 2); put(std::min(num[5], 255u), 1);
        }
        bool squid = false;
        u32 from, to;
        const bool jump = ok(p, 0x1360) && player_form(p, &squid, &from, &to) && f >= from && f <= to;
        const u8 state = (u8)((st & 15) | (ld32(b + 8) ? 16 : 0) | (squid ? 32 : 0) | (jump ? 64 : 0));
        Pos o;
        if (!position(p + 0x748, o)) continue;
        if (o.v[1] < -900 * 16) o = q.p;   // (down: the game puts the player far below)
        const bool go = !q.any || state != q.state || moved(o, q.p);
        auto tell = [&](u32 at_f, u8 how, const Pos& w) { rec('L', at_f); put(s, 1); put(how, 1); put(w); q.told = at_f; };
        if (go) {
            if (q.any && q.told != q.seen) tell(q.seen, q.state, q.p);
            tell(f, state, o);
            q.any = true; q.state = state; q.p = o;
        }
        q.seen = f;
    }
}
void actors(u32 f) {
    for (size_t k = 0; k < r.actors.size(); k++)
        for (Actor& a : r.actors[k]) {
            Pos o;
            auto tell = [&](u32 at_f, const Pos& w) { rec('P', at_f); put(a.id, 2); put(w); a.told = at_f; };
            if (!ld64(a.a + 0x38) || !position(a.a + 0x39c, o)) {
                if (a.here) {
                    if (a.told != a.seen) tell(a.seen, a.p);
                    rec('G', f); put(a.id, 2);
                    a.here = false;
                }
                continue;
            }
            if (!a.here) {
                if (r.ids >= 0xffff) continue;
                a.here = true; a.id = (u16)r.ids++;
                rec('A', f); put(a.id, 2); put((u32)k, 1);
                a.p = o;
                tell(f, o);
            } else if (moved(o, a.p)) {
                if (a.told != a.seen) tell(a.seen, a.p);
                a.p = o;
                tell(f, o);
            }
            a.seen = f;
        }
}
}   // namespace

// Render thread, every present: the shift's frame while it is recorded, -1 otherwise
int cooprec_frame() {
    const u64 s = at(0x7102daeac0ull), d = at(0x7102da2248ull), m = at(at(0x7102cfd910ull));
    const auto now = std::chrono::steady_clock::now();
    if (!ok(s, 0x40) || !ok(d, 0x1268) || !ok(m, 0x458)) {
        if (g_on) end(r.last, "left");
        return -1;
    }
    const u32 f = ld32(m + 0x454), wave = ld32(s + 0x28), first = ld32(s + 0x2c), last = ld32(s + 0x30), left = ld32(s + 0x34);
    if (!g_on) {
        if (wave != 0 || f >= first || first > 2000 || left < 5000 || left > 7000 || ld32(d + 0xb50) != 1) return -1;
        begin(f);
        r.ticked = now;
    }
    if (f == r.last && f != r.next_p) {
        if (++r.still < 120 || now - r.ticked < std::chrono::seconds(3)) return (int)f;   // (a long freeze alone is not an end)
        end(f, "stopped");
        return -1;
    }
    if (f < r.last || f >= 0xff00 || wave > 4) { end(r.last, "over"); return -1; }
    r.last = f; r.ticked = now; r.still = 0;
    if (r.out.size() > kMaxBytes) { end(f, "full"); return -1; }
    const u64 rule = ld64(s + 0x20);
    if (ok(rule, 0xe0)) {
        const u32 w[4] = {wave, first, last, ld32(rule + 0xdc)}, got = ld32(rule + 0xd8);
        if (memcmp(w, r.wave, sizeof w)) {
            memcpy(r.wave, w, sizeof w);
            rec('W', f); put(wave, 1); put(first, 2); put(last, 2); put(std::min(w[3], 0xffffu), 2);
        }
        if (got != r.got) { r.got = got; rec('B', f); put(std::min(got, 0xffffu), 2); }
    }
    if (f >= r.next_p) { players(f, d); r.next_p = f + kPlayers; }
    if (f >= r.next_a) { actors(f); r.next_a = f + kActors; }
    if (ld32(d + 0xb50) == 1) r.over = 0;
    else if (!r.over) r.over = f;
    if (r.over && f > r.over + 240) { end(f, "failed"); return -1; }
    if (wave == 2 && f > last + 420) { end(f, "complete"); return -1; }
    return (int)f;
}
// The recording that has just ended (once)
bool cooprec_take(std::string& out) {
    if (g_done.empty()) return false;
    out = std::move(g_done);
    g_done.clear();
    return true;
}
