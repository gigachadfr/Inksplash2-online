// Great War: a Salmon Run shift with more than four players in one game (notes/GREAT_WAR.md).
//
// Main 5.5.2. The players of a match come from ten sheets (*(*0x7102cfcf88 + 0x38) + 8 + slot * 8; +0x14 present, +0x16 name,
// +0x38 team: 0 plays, 2 watches). When a shift is set up, 0x1b3ec8 gives the work clothes to the first four sheets and makes every
// other one a spectator. Hooked (gen.py --hook 1b3ec8): the others stay in the crew, with the clothes of the slot they share.
#include "hle.h"
#include "osd_paint.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

extern "C" void guest_call(Ctx* c, u64 addr);   // rt_main.cpp

// An item on the ground remembers the last request of each of four players (+0x768): the host answers a request once. The slots above
// shared the first place, and a player whose request met another's there got no answer, waited for it and never picked up anything again.
// They have their own here (patches_main.txt 7052dc; emptied where the game empties the four).
static std::mutex g_asked_m;
static std::unordered_map<u64, std::array<u32, 6>> g_asked;
u64 gw_item_asked(u64 item, u32 slot) {
    std::lock_guard<std::mutex> l(g_asked_m);
    const auto [it, fresh] = g_asked.try_emplace(item);
    if (fresh) it->second.fill(~0u);
    return (u64)(uintptr_t)&it->second[slot - 4];
}
void gw_item_new(u64 item) {
    std::lock_guard<std::mutex> l(g_asked_m);
    if (auto it = g_asked.find(item); it != g_asked.end()) it->second.fill(~0u);
}

namespace {
constexpr u64 kCmn = 0x7102cfcf88ull, kSheet = 0x1a0;
constexpr int kSlots = 10;
u64 sheets() { const u64 g = ld64(kCmn), m = g ? ld64(g) : 0; return m ? ld64(m + 0x38) : 0; }
u64 sheet(int i) { const u64 s = sheets(); return s && i >= 0 && i < kSlots ? ld64(s + 8 + 8 * (u64)i) : 0; }

// INKSPLASH_TEST_CREW=N: the shift is filled up to N players with ones nobody plays, to see what the game does with them
int test_crew() {
    static const int n = [] { const char* e = getenv("INKSPLASH_TEST_CREW"); return e ? std::clamp(atoi(e), 0, kSlots) : 0; }();
    return n;
}
u32 g_dummies = 0;   // slots nobody plays
void fill(int want) {
    g_dummies = 0;
    const u64 own = sheet(0);
    if (!own || !ld8(own + 0x14)) return;
    for (int i = 1; i < want; i++) {
        const u64 s = sheet(i);
        if (!s || ld8(s + 0x14)) continue;
        g_dummies |= 1u << i;
        for (u64 o = 0x14; o < kSheet; o++) st8(s + o, ld8(own + o));
        const char16_t name[] = u"Crew 0";
        for (int k = 0; k < 7; k++) st16(s + 0x16 + 2 * (u64)k, k == 5 ? u'0' + i : name[k]);
    }
}
// the numbers of a player (patches_main.txt): state 1 in play, 2 down; +0xfc the frame of the last word from this player; +4 power eggs...
u64 numbers(int slot) {
    const u64 d = ld64(0x7102da2248ull);
    return !d || slot < 0 || slot >= kSlots ? 0 : slot < 4 ? d + 0x36c + 0x114 * (u64)slot : d + 0xbc0 + 0x114 * (u64)(slot - 4);
}
u64 players() { const u64 g = ld64(0x7102cfdcf8ull); return g ? ld64(g) : 0; }
void show(const char* when) {
    char line[256]; int n = 0;
    for (int i = 0; i < kSlots; i++)
        if (const u64 s = sheet(i)) n += snprintf(line + n, sizeof line - (size_t)n, " %d:%d/%d", i, ld8(s + 0x14), ld32(s + 0x38));
    printf("[gwar] %s, sheets (present/team):%s\n", when, line);
}

int g_crew = 0;   // players of the shift being played (set up by hook_f_1b3ec8), 0 elsewhere

float ldf(u64 a) { const u32 v = ld32(a); float f; memcpy(&f, &v, 4); return f; }
void stf(u64 a, float f) { u32 v; memcpy(&v, &f, 4); st32(a, v); }

// The places where players start: ten 3x4 matrices a team from +0x348, "there is one" from +0x7a8. A Salmon Run map has four of them;
// the others go between these.
GuestFn starts_orig;
void starts(Ctx* __restrict c) {
    const u64 self = c->x[0];
    starts_orig(c);
    if (g_crew <= 4) return;
    std::vector<int> have;
    for (int i = 0; i < kSlots; i++) if (ld8(self + 0x7a8 + (u64)i)) have.push_back(i);
    if (have.empty()) return;
    const int n = (int)have.size();
    for (int i = 0, k = 0; i < kSlots; i++) {
        if (ld8(self + 0x7a8 + (u64)i)) continue;
        const u64 to = self + 0x348 + 0x30 * (u64)i, a = self + 0x348 + 0x30 * (u64)have[(size_t)(k % n)], b = self + 0x348 + 0x30 * (u64)have[(size_t)((k + 1 + k / n) % n)];
        for (u64 o = 0; o < 0x30; o += 4) st32(to + o, ld32(a + o));
        const float t = n > 1 ? 0.5f : 0.f;
        for (u64 o : {0xcull, 0x1cull, 0x2cull}) stf(to + o, ldf(a + o) + (ldf(b + o) - ldf(a + o)) * t);
        if (k++ >= 0) st8(self + 0x7a8 + (u64)i, 1);
    }
    printf("[gwar] %d start places, %d of the map:", kSlots, n);
    for (int i = 0; i < kSlots; i++) printf(" %.0f,%.0f,%.0f", ldf(self + 0x354 + 0x30 * (u64)i), ldf(self + 0x364 + 0x30 * (u64)i), ldf(self + 0x374 + 0x30 * (u64)i));
    printf("\n");
}

// A call to one of the game's functions from here (address in main). The registers a function may change are the caller's business:
// used only at the end of a function of the game, or in its place.
u64 call(Ctx* c, u64 off, u64 a0 = 0, u64 a1 = 0, u64 a2 = 0) {
    c->x[0] = a0; c->x[1] = a1; c->x[2] = a2;
    guest_call(c, 0x7100000000ull + off);
    return c->x[0];
}
u64 vcall(Ctx* c, u64 obj, u64 slot, u64 a1 = 0) {   // a virtual function
    c->x[0] = obj; c->x[1] = a1;
    guest_call(c, ld64(ld64(obj) + slot));
    return c->x[0];
}
struct Scratch {   // a piece of the game's stack
    Ctx* c; u64 at;
    explicit Scratch(Ctx* ctx) : c(ctx), at(ctx->sp - 0x80) { c->sp -= 0x80; for (u64 o = 0; o < 0x80; o += 8) st64(at + o, 0); }
    ~Scratch() { c->sp += 0x80; }
};

// The channels ("clones" of the network library) of a shift. The game has ten a kind for what every mode needs (position, shots,
// damage...), four a kind for what only a shift has: a player's numbers, the items, the objects of the map. A group is {the host's,
// four players'}; patches_main.txt makes room for ten, the six others are made here, numbered after all of the game's (so a shift of
// four stays what it is, with any version of the program at the other end).
constexpr struct { int at; u64 size, make, name; } kKinds[] = {   // place in the object, a clone's size, its constructor, its name
    {0, 0x138, 0x7478a0, 0x243728d}, {4, 0x668, 0x716954, 0x2435fe8}, {6, 0x13a8, 0x7032d4, 0x2435dd0}};
constexpr int kMore = 6;
u64 group_clone(u64 groups, int kind, int slot) { const u64 g = groups ? ld64(groups + 8 * (u64)kKinds[kind].at) : 0; return g ? ld64(g + 8 + 8 * (u64)slot) : 0; }
void more_clones(Ctx* c, u64 groups, u64 registrar, u32 id) {
    for (const auto& k : kKinds)
        for (int i = 4; i < kSlots; i++) {
            const u64 g = ld64(groups + 8 * (u64)k.at);
            st64(g + 8 + 8 * (u64)i, 0);
            if (g_crew <= 4) continue;
            const u64 p = call(c, 0x170626c, k.size);
            call(c, k.make, p, id++, 0x7100000000ull + k.name);
            vcall(c, p, 0x20);
            st64(g + 8 + 8 * (u64)i, p);
            vcall(c, registrar, 0x28, p);
        }
    if (g_crew > 4) printf("[gwar] channels of a shift: %d more, the last is %#x\n", 3 * kMore, id - 1);
}
int own_slot() { const u64 g = ld64(0x7102cfd910ull), m = g ? ld64(g) : 0, n = m ? ld64(m + 0x440) : 0; return n ? (int)ld32(n + 0x404) : -1; }

// what slots 4 to 9 say of themselves: 0x16 bytes, +0 power eggs, +2 carried, +4 and +0xc four golden egg counts (one a slot), +0x14
// state, +0x15 wave. These slots put their own two counts at slot & 3.
GuestFn send_orig, recv_orig;
void send(Ctx* __restrict c) {
    const u64 self = c->x[0];
    send_orig(c);
    const int own = own_slot();
    if (g_crew <= 4 || own < 4) return;
    const u64 clone = ld64(ld64(self + 0x10) + 8 + 8 * (u64)own), n = numbers(own);
    if (!clone || !n) return;
    const u8 wave = (u8)call(c, 0x75e284);
    Scratch m(c);
    st16(m.at, (u16)ld32(n + 4)); st16(m.at + 2, (u16)ld32(n + 8));
    st16(m.at + 4 + 2 * (u64)(own & 3), (u16)ld32(n + 0xc)); st16(m.at + 0xc + 2 * (u64)(own & 3), (u16)ld32(n + 0x10));
    st8(m.at + 0x14, (u8)ld32(n)); st8(m.at + 0x15, wave);
    call(c, 0x747960, clone, m.at);
}
void recv_more(Ctx* c, u64 self) {
    const u64 dir = ld64(0x7102da2248ull);
    const int own = own_slot();
    if (!dir) return;
    for (int i = 4; i < kSlots; i++) {
        const u64 clone = ld64(ld64(self + 0x10) + 8 + 8 * (u64)i), n = numbers(i);
        if (i == own || !clone) continue;
        const u64 who = call(c, 0x7605c0, (u64)i);
        if (!who || (call(c, 0x101125c, who) & 1) || !(call(c, 0x7479c8, clone) & 1)) continue;
        Scratch m(c);
        call(c, 0x74796c, clone, m.at, m.at + 0x40);
        const u32 frame = (u32)call(c, 0xa0dc50, ld64(ld64(0x7102cfd910ull)), ld32(m.at + 0x40));
        st32(n + 0xfc, frame); st32(n, (u32)(s8)ld8(m.at + 0x14)); st32(n + 4, ld16(m.at)); st32(n + 0x10, ld16(m.at + 0xc + 2 * (u64)(i & 3)));
        if ((u32)call(c, 0x75e284) != (u32)(s8)ld8(m.at + 0x15)) continue;   // (of another wave)
        const int carried = (int)ld32(n + 8), brought = (int)ld32(n + 0xc), now = ld16(m.at + 4 + 2 * (u64)(i & 3));
        call(c, 0x73d218, dir, (u64)i, ld16(m.at + 2));
        if (carried < (int)ld32(n + 8)) call(c, 0x73d2c8, dir, (u64)i);
        st32(n + 0xc, (u32)now);
        if (brought < now) call(c, 0x73d3ac, dir, (u64)i);
    }
}
// INKSPLASH_TEST_EGG=SLOT: the host drops a golden egg on this player every 5 s (what a dead boss does); "all": on everyone in turn
void test_egg(Ctx* c) {
    static const bool all = [] { const char* e = getenv("INKSPLASH_TEST_EGG"); return e && !strcmp(e, "all"); }();
    static int slot = [] { const char* e = getenv("INKSPLASH_TEST_EGG"); return e ? std::clamp(atoi(e), 0, kSlots - 1) : -1; }();
    static u32 last = 0;
    const u64 match = ld64(ld64(0x7102cfd910ull)), pm = players();
    if (slot < 0 || !match || own_slot() != 0) return;
    const u32 now = ld32(match + 0x454);
    if (now < 1500 || (now >= last && now < last + (all ? 60 : 300))) return;
    const u64 rule = ld64(0x7102daeac0ull);   // (between two waves the other games refuse it)
    if (!rule || (int)ld32(rule + 0x34) < 300 || (int)ld32(rule + 0x34) > 5900) return;
    last = now;
    if (all) slot = (slot + 1) % std::max(1, (int)ld32(pm + 0x624));
    const u64 list = ld64(pm + 0x638), who = slot < (int)ld32(pm + 0x624) ? ld64(list + 8 * (u64)slot) : 0;
    if (!who) return;
    Scratch m(c);
    st32(m.at, ld32(who + 0x748)); stf(m.at + 4, ldf(who + 0x74c) + 15.f); st32(m.at + 8, ld32(who + 0x750));
    stf(m.at + 0x1c, 1.f); st32(m.at + 0x24, 1); st64(m.at + 0x28, ~0ull);
    c->x[3] = 0;
    const u64 egg = call(c, 0x75eb88, m.at + 0x60, m.at, 1);
    printf("[gwar] test: a golden egg on slot %d: %s\n", slot, egg ? "dropped" : "refused");
}
// The icons of the players above slot four, next to the game's own four at the top of the screen (osd_crew below draws them)
struct CrewNow { int first = 0, n = 0, own = -1, show = 0; float ink[3] = {}; struct { int state, egg; char name[8]; } who[kSlots] = {}; };
std::mutex g_now_m;
CrewNow g_now;
std::atomic<long long> g_now_at{0};
long long ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void look() {
    CrewNow v;
    const u64 rule = ld64(0x7102daeac0ull), pm = players(), pal = ld64(0x7102d5e4d0ull), used = pal ? ld64(pal + 0x30) : 0;
    if (!rule || !pm) return;
    v.show = (int)ld32(rule + 0x28) >= 0 && (int)ld32(rule + 0x34) > 0;   // (from the first wave's countdown to the end of the last)
    v.first = 4; v.n = g_crew; v.own = (int)ld32(pm + 0x5c8);
    for (u64 i = 0; used && i < 3; i++) v.ink[i] = std::clamp(ldf(used + 0x190 + 4 * i) * 1.2f, 0.f, 1.f);
    for (int i = v.first; i < v.n; i++) {
        const u64 s = sheet(i), n = numbers(i);
        if (!s || !n) continue;
        auto& w = v.who[i];
        w.state = (int)ld32(n); w.egg = (int)ld32(n + 8) > 0;
        u32 u = ld16(s + 0x16);   // the first letter of the name, as UTF-8
        if (u >= 0xd800 && u < 0xdc00) u = 0x10000 + ((u - 0xd800) << 10) + (ld16(s + 0x18) - 0xdc00u);
        char* o = w.name;
        if (u < 0x80) { if (u >= 'a' && u <= 'z') u -= 32; *o++ = (char)u; }
        else if (u < 0x800) { *o++ = (char)(0xc0 | u >> 6); *o++ = (char)(0x80 | (u & 63)); }
        else if (u < 0x10000) { *o++ = (char)(0xe0 | u >> 12); *o++ = (char)(0x80 | (u >> 6 & 63)); *o++ = (char)(0x80 | (u & 63)); }
        else { *o++ = (char)(0xf0 | u >> 18); *o++ = (char)(0x80 | (u >> 12 & 63)); *o++ = (char)(0x80 | (u >> 6 & 63)); *o++ = (char)(0x80 | (u & 63)); }
    }
    { std::lock_guard<std::mutex> l(g_now_m); g_now = v; }
    g_now_at = ms();
}
void recv(Ctx* __restrict c) {   // (once a frame in a shift: what the other players sent)
    const u64 self = c->x[0];
    recv_orig(c);
    if (g_crew > 4) { recv_more(c, self); look(); }
    test_egg(c);
    const u64 pm = players();
    if (!pm || !g_dummies) return;
    const int own = (int)ld32(pm + 0x5c8);
    const u64 me = numbers(own), match = ld64(ld64(0x7102cfd910ull));
    const u32 now = match ? ld32(match + 0x454) : 0;   // the match's frame
    for (int i = 0; me && i < kSlots; i++)
        if (const u64 n = numbers(i); i != own && n && (g_dummies >> i & 1)) { st32(n, ld32(me)); st32(n + 0xfc, now); }
}
}

// rt_main.cpp, once the function table is filled
void greatwar_install() {
    GuestFn &r = g_ftab[0x744e94 >> 2], &p = g_ftab[0xa1ed9c >> 2], &s = g_ftab[0x744d20 >> 2];
    if (!r || !p || !s) { printf("[gwar] functions not found: crews of four only\n"); return; }
    recv_orig = r; r = recv; send_orig = s; s = send;
    starts_orig = p; p = starts;
}

#ifdef __ANDROID__   // (rt_main.cpp game_lib_load)
#define ORIG(f) void (*f_##f##_orig)(Ctx* __restrict)
#else
#define ORIG(f) void f_##f##_orig(Ctx* __restrict c) __attribute__((weak))
#endif
ORIG(1b3ec8); ORIG(19f31a0); ORIG(64b140); ORIG(64b2d4); ORIG(715974); ORIG(7003e8); ORIG(19f2c30); ORIG(19f2bd0); ORIG(19f2bec); ORIG(19f2c74); ORIG(19f32e0); ORIG(36aa74); ORIG(73c3fc); ORIG(73f994); ORIG(1491304); ORIG(1745278); ORIG(750404);
#ifdef __ANDROID__
// The phone's game library (made on the PC) has them when it was made since the Great War: without them it is played as before
#include <dlfcn.h>
void greatwar_lib(void* lib) {
    struct { const char* name; void (**to)(Ctx* __restrict); } all[] = {
        {"_Z13f_1b3ec8_origP3Ctx", &f_1b3ec8_orig}, {"_Z13f_64b140_origP3Ctx", &f_64b140_orig}, {"_Z13f_64b2d4_origP3Ctx", &f_64b2d4_orig}, {"_Z13f_715974_origP3Ctx", &f_715974_orig}, {"_Z13f_7003e8_origP3Ctx", &f_7003e8_orig}, {"_Z13f_36aa74_origP3Ctx", &f_36aa74_orig}, {"_Z13f_73c3fc_origP3Ctx", &f_73c3fc_orig}, {"_Z13f_73f994_origP3Ctx", &f_73f994_orig}, {"_Z14f_1491304_origP3Ctx", &f_1491304_orig}, {"_Z14f_1745278_origP3Ctx", &f_1745278_orig}, {"_Z13f_750404_origP3Ctx", &f_750404_orig}};
    int found = 0;
    for (auto& a : all) if (void* p = dlsym(lib, a.name)) { *a.to = (void (*)(Ctx* __restrict))p; found++; }
    if (found != (int)std::size(all)) printf("[gwar] %d of %d functions in the game library: no Great War\n", found, (int)std::size(all));
}
#endif

// INKSPLASH_TEST_SWAP=5: two real games are enough to try a slot above 4. From the setting up of the shift on, the second player is in
// this slot, for both games: the sheets change places, and so do the numbers the game knows the players' machines by.
namespace {
int g_swap = 0;
int test_swap() { static const int n = [] { const char* e = getenv("INKSPLASH_TEST_SWAP"); return e ? std::clamp(atoi(e), 0, kSlots - 1) : 0; }(); return n; }
int machine(int slot) { return g_swap && slot == g_swap ? 1 : slot; }   // (1 itself stays: the game also goes through the machines one by one)
void swap_sheets(int with) {
    const u64 a = sheet(1), b = sheet(with);
    g_swap = 0;
    if (!with || !a || !b) return;
    if (ld8(a + 0x14) && !ld8(b + 0x14))
        for (u64 o = 0x14; o < kSheet; o++) { const u8 t = ld8(a + o); st8(a + o, ld8(b + o)); st8(b + o, t); }
    g_swap = with;
}
void with_index(Ctx* c, void (*f)(Ctx* __restrict)) {   // (the argument is a pointer to a machine's number)
    if (!g_swap) return f(c);
    Scratch m(c);
    st8(m.at, (u8)machine((s8)ld8(c->x[0])));
    c->x[0] = m.at;
    f(c);
}
}
void hook_f_19f2c30(Ctx* __restrict c) { f_19f2c30_orig(c); if (g_swap && (u8)c->x[0] == 1) c->x[0] = (u8)g_swap; }   // own number
void hook_f_19f2bd0(Ctx* __restrict c) {   // has it left? (1354df0 asks for a player; the others go through all the machines: nobody is behind a dummy)
    if (g_swap && c->x[30] != 0x7101354e2cull && (g_dummies >> (ld8(c->x[0]) & 31) & 1)) { c->x[0] = 1; return; }
    with_index(c, f_19f2bd0_orig);
}
void hook_f_19f2c74(Ctx* __restrict c) { f_19f2c74_orig(c); if (g_swap && (int)c->x[0] <= g_swap && (int)c->x[0] > 1) c->x[0] = (u64)g_swap + 1; }   // how many machines
void hook_f_19f32e0(Ctx* __restrict c) {
    printf("[gwar] machine %d is thrown out, asked at %llx\n", (s8)ld8(c->x[0]), (unsigned long long)c->x[30]);
    f_19f32e0_orig(c);
}
void hook_f_19f2bec(Ctx* __restrict c) { with_index(c, f_19f2bec_orig); }                                       // its machine

// the channels of a shift: made, then each opened (own) or listened to (the machine of this slot)
void hook_f_64b140(Ctx* __restrict c) {
    const u64 groups = c->x[0], registrar = c->x[1]; const u32 id = (u32)c->x[2];
    f_64b140_orig(c);
    const u32 of_the_game = (u32)call(c, 0x661abc) + 0xf;
    more_clones(c, groups, registrar, id + of_the_game);
}
void hook_f_64b2d4(Ctx* __restrict c) {
    const u64 groups = c->x[0];
    f_64b2d4_orig(c);
    if (g_crew <= 4) return;
    const int own = (s8)call(c, 0x19f2c30);
    for (int k = 0; k < 3; k++)
        for (int i = 4; i < kSlots; i++) {
            const u64 clone = group_clone(groups, k, i);
            Scratch m(c);
            st8(m.at, (u8)i);
            const u64 station = clone ? call(c, 0x19f2bec, m.at) : 0;
            if (station) { if (own == i) call(c, 0x194521c, clone); else call(c, 0x1945298, clone, station); }
            if (station && !k) printf("[gwar] slot %d: %s\n", i, own == i ? "this machine" : "another machine");
        }
}
void hook_f_715974(Ctx* __restrict c) {   // objects of the map: the others' events
    const u64 self = c->x[0];
    f_715974_orig(c);
    if (g_crew <= 4) return;
    const int own = own_slot();
    for (int i = 4; i < kSlots; i++)
        if (const u64 clone = ld64(ld64(self + 0x10) + 8 + 8 * (u64)i)) {
            Scratch m(c);
            for (st32(m.at, ~0u); call(c, 0x716bf8, clone, m.at) & 1; st32(m.at, ~0u))
                if (i != own) if (const u64 o = call(c, 0x72e690, ld32(m.at), 1)) call(c, 0x728a50, o, m.at);
        }
}
void hook_f_73c3fc(Ctx* __restrict c) {   // nobody carries an egg any more
    const u64 dir = c->x[0];
    f_73c3fc_orig(c);
    if (g_crew <= 4) return;
    for (int i = 4; i < kSlots; i++) {
        st32(dir + 0xbc0 + 0x114 * (u64)(i - 4) + 8, 0);
        if (const u64 who = call(c, 0x7605c0, (u64)i)) call(c, 0xff0eb0, who, 0);
    }
}
// The end of a wave: the game writes a sheet of the wave with four players at the most (numbers of slot 0 for a slot above 3). A game
// whose own player is not on it gives this player no pay: "did nothing". The sheet stays of four, the own player is always on it.
void hook_f_73f994(Ctx* __restrict c) {
    const u64 rec = c->x[0];
    f_73f994_orig(c);
    const u64 dir = ld64(0x7102da2248ull);
    if (g_crew <= 4 || !dir) return;
    const s32 waves = (s32)ld32(rec + 0x28);
    const u64 wave = waves > 0 ? ld64(ld64(rec + 0x30) + 8 * (u64)(waves - 1)) : 0;
    if (!wave) return;
    const s32 n = std::min((s32)ld32(wave + 0x30), 4), own = (s32)call(c, 0x760668);
    auto line = [&](s32 i) { return ld64(ld64(wave + 0x38) + 8 * (u64)i); };
    auto write = [&](u64 at, s32 slot) {
        const u64 from = dir + (slot < 4 ? 0x36c + 0x114 * (u64)slot : 0xbc0 + 0x114 * (u64)(slot - 4));
        for (u64 o = 0; o < 0x114; o += 4) st32(at + o, ld32(from + o));
        st32(at + 0x114, (u32)slot);
        // (the game's own limits: 9999 power eggs, no more golden eggs than there were)
        if ((s32)ld32(at + 4) > 9999) st32(at + 4, 9999);
        if ((s32)ld32(at + 0xc) > (s32)ld32(wave + 0x24)) st32(at + 0xc, ld32(wave + 0x24));
        if ((s32)ld32(at + 0x10) > (s32)ld32(wave + 0x28)) st32(at + 0x10, ld32(wave + 0x28));
    };
    bool there = false;
    for (s32 i = 0; i < n; i++) {
        const s32 slot = (s32)ld32(line(i) + 0x114);
        there |= slot == own;
        if (slot >= 4 && slot < kSlots) write(line(i), slot);
    }
    if (!there && n == 4 && own >= 0 && own < kSlots) write(line(3), own);
}
// The four players of the results (a ring of four: +0 where, +8 size, +0xc first, +0x10 how many): the first ones found, and the own
// player only if there is room. A player above slot four saw somebody else in the own place. In: the own one, for the last.
void gw_own_in_four(Ctx* c, u64 list, bool own_first) {   // (also called in 74f1b4, which makes the list itself, twice: patches_main.txt)
    if (g_crew <= 4) return;
    const s32 size = (s32)ld32(list + 8), first = (s32)ld32(list + 0xc), n = (s32)ld32(list + 0x10);
    if (size < 1 || n != size || first < 0 || first >= size) return;
    const s32 slot = (s32)call(c, 0x760668);
    const u64 own = slot >= 0 && slot < kSlots ? call(c, 0x7605c0, (u64)slot) : 0;
    if (!own) return;
    for (s32 i = 0; i < size; i++) if (ld64(ld64(list) + 8 * (u64)i) == own) return;
    const s32 last = (first + size - 1) % size;
    st64(ld64(list) + 8 * (u64)last, own);
    if (own_first) st32(list + 0xc, (u32)last);
}
void hook_f_750404(Ctx* __restrict c) {
    const u64 list = c->x[0];
    const bool own_first = c->x[1] & 1;
    f_750404_orig(c);
    gw_own_in_four(c, list, own_first);
}
void hook_f_7003e8(Ctx* __restrict c) {   // items: the host reads the ten (patches_main.txt), the others empty theirs
    const u64 self = c->x[0];
    f_7003e8_orig(c);
    if (g_crew <= 4) return;
    for (int i = 4; i < kSlots; i++)
        if (const u64 clone = ld64(ld64(self + 0x10) + 8 + 8 * (u64)i)) {
            Scratch m(c);
            do { st64(m.at, ~0ull); st8(m.at + 8, 0xff); } while (call(c, 0x703558, clone, m.at) & 1);
        }
}
void hook_f_1b3ec8(Ctx* __restrict c) {
    if (!f_1b3ec8_orig) return;
    const u32 scene = (u32)c->x[0];
    g_crew = 0; g_dummies = 0;
    if (scene != 1) { g_swap = 0; return f_1b3ec8_orig(c); }
    show("shift set up");
    swap_sheets(test_swap());
    if (test_crew() > 4) fill(test_crew());
    int team[kSlots];
    for (int i = 0; i < kSlots; i++) { const u64 s = sheet(i); team[i] = s && ld8(s + 0x14) ? (int)ld32(s + 0x38) : -1; }
    f_1b3ec8_orig(c);
    int crew = 0, first[4];
    for (int i = 0; i < kSlots; i++) {
        if (team[i] != 0) continue;
        const u64 s = sheet(i);
        if (crew < 4) first[crew] = i;
        else {   // (made a spectator by the game)
            const u64 from = sheet(first[crew % 4]);
            for (u64 o = 0x64; o < 0xcc; o++) st8(s + o, ld8(from + o));   // gear, ink tank, clothes
            st32(s + 0x38, 0);
        }
        crew++;
    }
    g_crew = crew;
    if (crew > 4) show("crew of more than four");
}

// what makes the game show "A communication error has occurred" (the log only)
void hook_f_19f31a0(Ctx* __restrict c) {
    static u32 last = 0;
    if ((u32)c->x[0] != last) printf("[net] the game's error %#x, asked at %llx\n", last = (u32)c->x[0], (unsigned long long)c->x[30]);
    if (f_19f31a0_orig) f_19f31a0_orig(c);
}

// Salmon Run menu: the third button, "Online Lounge" (the phone app's lounges, which do not exist here), is Great War. It takes the way
// of the first button (a crew with whoever comes), and the search asks for up to ten players instead of four. The server only puts
// together players who ask for the same number, so these crews and the usual ones do not mix. (Attribute 4 of a session must not be used
// for that: the game also draws the weapons from it.)
// INKSPLASH_GREAT_WAR=0: the button of the original. =1: every search is a Great War (for tests).
static int great_war_env() { static const int v = [] { const char* e = getenv("INKSPLASH_GREAT_WAR"); return e && *e ? atoi(e) : -1; }(); return v; }
static bool g_great_war = false;   // (chosen in the menu; stays for "Again!")
static bool great_war() { return great_war_env() == 1 || g_great_war; }
void hook_f_1491304(Ctx* __restrict c) {   // which button of the menu was chosen
    f_1491304_orig(c);
    const u32 button = (u32)c->x[0];
    if (button > 2 || !great_war_env()) return;
    if (g_great_war != (button == 2)) printf("[gwar] %s chosen in the menu\n", button == 2 ? "Great War" : "the usual Salmon Run");
    g_great_war = button == 2;
    if (g_great_war) c->x[0] = 0;
}
// The texts of the button, written over the original's (never longer) when the game opens the file that holds them.
static void great_war_text(u64 file, u64 at, u64 end, bool title) {
    u64 n = 0;
    while (at + 2 * n + 2 <= end && ld16(at + 2 * n)) n++;
    if (at + 2 * n + 2 > end || n < 2) return;
    std::u16string text;
    if (title) {
        text = u"Great War";
        for (u64 i = 0; i < n; i++) if (ld16(at + 2 * i) == u'\n') text = u"Great\nWar";
    } else {
        const u32 two = ld32(at), four = ld32(at + 4);
        auto starts_with = [&](const char16_t* w) { return two == ((u32)w[0] | (u32)w[1] << 16) && (!w[2] || (u16)four == w[2]); };
        text = starts_with(u"Jo") ? u"Jusqu'à 10 joueurs par partie !" : starts_with(u"Spr") ? u"Bis zu 10 in einer Schicht!" : starts_with(u"Spe") ? u"Tot 10 spelers per dienst!"
             : starts_with(u"Ju") ? u"¡Hasta 10 en un turno!" : starts_with(u"Gi") ? u"Fino a 10 in un turno!" : starts_with(u"Иг") ? u"До 10 игроков в одной смене!"
             : starts_with(u"友だ") ? u"最大10人でバイト！" : u"Up to 10 players in one shift!";
    }
    if (text.size() > n) return;
    for (u64 i = 0; i < n; i++) st16(at + 2 * i, i < text.size() ? text[i] : 0);
}
void hook_f_1745278(Ctx* __restrict c) {   // a file of texts is opened (MsgStdBn: sections LBL1, the names, and TXT2, the texts)
    const u64 file = c->x[0];
    if (great_war_env() && file && ld32(file) == 0x5367734d && ld32(file + 4) == 0x6e426474) {
        u64 names = 0, texts = 0, texts_size = 0;
        const u64 end = file + ld32(file + 0x12);
        for (u64 p = file + 0x20; p + 16 < end; p += 16 + ((ld32(p + 4) + 15ull) & ~15ull)) {
            if (ld32(p) == 0x314c424c) names = p + 16;
            if (ld32(p) == 0x32545854) texts = p + 16, texts_size = ld32(p + 4);
        }
        static const char* const kLabels[2] = {"L_ModeButton_02-T_ModeName_00", "L_ModeButton_02-T_Exp_00"};
        if (names && texts) for (u32 k = 0; k < 2; k++) {
            const size_t len = strlen(kLabels[k]);
            u32 h = 0;
            for (size_t i = 0; i < len; i++) h = h * 0x492 + (u8)kLabels[k][i];
            const u32 groups = ld32(names);
            if (!groups) break;
            const u64 group = names + 4 + 8ull * (h % groups);
            u64 at = names + ld32(group + 4);
            for (u32 left = ld32(group); left; left--, at += 5 + ld8(at)) {
                bool same = ld8(at) == len;
                for (size_t i = 0; same && i < len; i++) same = ld8(at + 1 + i) == (u8)kLabels[k][i];
                const u32 id = ld32(at + 1 + ld8(at));
                if (same && id < ld32(texts)) great_war_text(file, texts + ld32(texts + 4 + 4ull * id), texts + texts_size, k == 0);
            }
        }
    }
    f_1745278_orig(c);
}
void hook_f_36aa74(Ctx* __restrict c) {   // (the search is set up: +0 kind, +4 +8 +0xc numbers of players...)
    const u64 what = c->x[1];
    printf("[gwar] search set up: kind %u, players %u %u %u\n", ld32(what), ld32(what + 4), ld32(what + 8), ld32(what + 0xc));
    const bool ours = great_war() && ld32(what + 8) == 4;
    static const u32 most = [] { const char* e = getenv("INKSPLASH_GREAT_WAR_MAX"); return e ? (u32)std::clamp(atoi(e), 4, kSlots) : (u32)kSlots; }();
    if (ours) { st32(what + 4, most); st32(what + 8, most); }
    f_36aa74_orig(c);
}

// INKSPLASH_TEST_GOTO=1: from the Square straight to the search for a Great War, without the menus (bench: many games at once).
// Called by the game's controller reading (hle_hid.cpp), on its main thread.
void gw_test_tick(Ctx* c) {
    static const bool on = [] { const char* e = getenv("INKSPLASH_TEST_GOTO"); return e && *e == '1'; }();
    static int gone = 0;   // (again when the game comes back to the Square: the notice after a cut connection does it)
    static int ticks = 0, scene = -1;
    if (!on) return;
    const u64 seq = ld64(ld64(0x7102cfeea0ull)), names = ld64(ld64(0x7102cfefc0ull)), all = ld64(ld64(0x7102cfcf88ull));
    if (!seq || !names || !all) return;
    const int now = (int)ld32(seq + 0x340);
    const Ctx keep = *c;
    if (now != scene) {
        const u64 entry = vcall(c, names, 0x18, (u64)now), name = entry ? ld64(entry) : 0;
        printf("[gwar] test: scene %d %s\n", now, name ? (const char*)name : "?");
        scene = now; ticks = 0; *c = keep;
    }
    const char* e = getenv("INKSPLASH_TEST_GOTO_SCENE");
    if (gone > 2 || now != (e ? atoi(e) : 16) || ++ticks < 1200) return;
    gone++; ticks = 0;
    for (u64 o : {0x3c8, 0x3cc, 0x3d0}) st32(all + o, ~0u);
    for (u64 o : {0x794, 0x784, 0x778, 0x77c, 0x788, 0x78c, 0x790, 0x75c, 0x76c, 0x140c}) st32(all + o, 0);
    st16(all + 0x798, 0); st8(all + 0x759, 0); st8(all + 0x792, 0); st32(all + 0x774, 1); st32(all + 0x738, 1);
    g_great_war = true;
    { Scratch m(c); st64(m.at, ld64(0x7102cfce28ull) + 0x10); st64(m.at + 8, 0x7100000000ull + 0x241b664ull); printf("[gwar] test: to the search\n"); call(c, 0x19f3f88, m.at, 0); }
    *c = keep;
}

// The search, each frame, before the game's own work (0x36e150, hle_online.cpp). A machine says it is ready when its waiting screen shows
// as many names as there are players (+0x9c, counted by the screen: its virtual function +0x260). This screen has four lines.
void gw_waiting(Ctx* c, u64 me) {
    if (!great_war() || ld32(me + 0x9c) != 4) return;
    const u32 known = ld32(ld64(me + 0x60) + 0xd50);   // (players whose names have arrived)
    if (known > 4 && known <= (u32)kSlots) st32(me + 0x9c, known);
}

// Why a crew does not start (the host's test, 0x36d574, step by step): every 3 s while INKSPLASH_TEST_GOTO=1. me: the search sequence.
void gw_test_why(Ctx* c, u64 me) {
    static const bool on = getenv("INKSPLASH_TEST_GOTO") != nullptr;
    static int calls = 0;
    if (!on || calls++ % 180) return;
    const Ctx keep = *c;
    const u32 here = (u32)call(c, 0x19f294c);
    printf("[gwar] waiting: %u here, wants %u-%u, flags %#x, matched %d", here, ld32(me + 0x7c), ld32(me + 0x80), ld32(me + 0xb8), (int)(call(c, 0x1949650, ld64(ld64(ld64(0x7102cff338ull)) + 0x458)) & 1));
    const u64 list = ld64(ld64(ld64(ld64(0x7102d01a60ull)) + 0x28) + 0xf0);
    printf(", on the screen %u, counted %u, list of %u:", ld32(ld64(me + 0x60) + 0xd50), ld32(me + 0x9c), ld32(list + 0x58));
    for (u64 i = 0; i < ld32(list + 0x58) && i < here; i++) {
        const u64 who = ld64(ld64(list + 0x60) + 8 * i) + 0x10, info = call(c, 0x3995a4, who);
        if (!info) { printf(" [%d none]", (int)i); continue; }
        const int a = call(c, 0x3653a0, info) & 1, b = call(c, 0x3653ec, info) & 1, d = call(c, 0x365428, info) & 1, e = call(c, 0x370d9c, ld64(me + 0x58), who) & 1;
        const int f = (int)call(c, 0x3650cc, info), g = (int)call(c, 0x365230, info);
        printf(" [%d %d%d%d%d state %d sees %d]", (int)i, a, b, d, e, f, g);
    }
    printf(", last %d\n", (int)(call(c, 0x39954c) & 1));
    *c = keep;
}

// The row of icons goes on for the players above slot four. Render thread (device.c). In the picture of 1280 x 720 the game's own are
// 48 apart, the fourth at 202, 142. rect: where the picture is in the window (fractions).
extern "C" const uint32_t* osd_crew(int sw, int sh, const float rect[4], int* w, int* h, float* x, float* y, uint32_t* gen) {
    static Canvas c;
    static CrewNow drawn;
    static float at = 0;
    static uint32_t count = 0;
    if (ms() - g_now_at > 400) return nullptr;
    CrewNow v;
    { std::lock_guard<std::mutex> l(g_now_m); v = g_now; }
    if (!v.show || v.n <= v.first) return nullptr;
    const float k = rect[3] * (float)sh / 720.f;
    const int n = v.n - v.first;
    if (k != at || !count || memcmp(&v, &drawn, sizeof v)) {
        at = k; drawn = v; count++;
        c.reset((int)ceilf((48 * n + 22) * k), (int)ceilf(62 * k));
        c.box(0, 13 * k, (48 * n + 18) * k, 49 * k, 14 * k, {0.09f, 0.07f, 0.07f, 0.62f});
        const Col ink = {v.ink[0], v.ink[1], v.ink[2], 1}, dark = {v.ink[0] * 0.32f, v.ink[1] * 0.32f, v.ink[2] * 0.32f, 1}, grey = {0.42f, 0.40f, 0.43f, 1};
        for (int i = 0; i < n; i++) {
            const auto& p = v.who[v.first + i];
            const bool down = p.state == 2, me = v.first + i == v.own;
            const float cx = (24 + 48 * (float)i) * k, cy = 31 * k;
            // a squid: the pointed head, the body, the ends of the tentacles; first larger and dark (white for the own player), then in ink
            for (int pass = 0; pass < 2; pass++) {
                const float g = pass ? 0 : 2.6f * k;
                const Col col = pass ? (down ? grey : ink) : me ? Col{1, 1, 1, 1} : down ? Col{0.12f, 0.11f, 0.12f, 1} : dark;
                for (float t = 0; t <= 1; t += 1 / (15 * k)) {   // (the head, row by row)
                    const float half = (t < 0.72f ? 19 * t / 0.72f : 19 - 13 * (t - 0.72f) / 0.28f) * k;
                    c.line(cx - half, cy + (-22 + 19 * t) * k, cx + half, cy + (-22 + 19 * t) * k, 2.2f * k + 2 * g, col);
                }
                c.box(cx - 12.5f * k - g, cy - 6 * k - g, cx + 12.5f * k + g, cy + 13 * k + g, 5 * k + g, col);
                for (int q = -1; q <= 1; q++) c.box(cx + (8.4f * (float)q - 4) * k - g, cy + 8 * k - g, cx + (8.4f * (float)q + 4) * k + g, cy + 20 * k + g, 4 * k + g, col);
            }
            const std::string name = p.name;
            const float size = 17 * k, wide = osd_text_width(OF_BLACK, size, name);
            c.text(OF_BLACK, size, cx - wide / 2 + 0.8f * k, cy + 1.8f * k, {0, 0, 0, 0.55f}, name);
            c.text(OF_BLACK, size, cx - wide / 2, cy + 1 * k, down ? Col{0.78f, 0.77f, 0.79f, 1} : Col{1, 1, 1, 1}, name);
            if (down) { c.line(cx - 14 * k, cy + 13 * k, cx + 14 * k, cy - 13 * k, 6 * k, {0.10f, 0.09f, 0.10f, 1}); c.line(cx - 14 * k, cy + 13 * k, cx + 14 * k, cy - 13 * k, 3.4f * k, {0.96f, 0.30f, 0.26f, 1}); }
            if (p.egg) {   // a golden egg is carried (where the game shows it)
                const float ex = cx - 2 * k, ey = cy + 20 * k, r = 9.5f * k;
                c.box(ex - r, ey - r, ex + r, ey + r, r, {0.16f, 0.13f, 0.02f, 1});
                c.box(ex - r + 1.4f * k, ey - r + 1.4f * k, ex + r - 1.4f * k, ey + r - 1.4f * k, r, {0.98f, 0.93f, 0.10f, 1}, {0.93f, 0.80f, 0.05f, 1});
                c.box(ex - 2.6f * k, ey - 4.4f * k, ex + 2.6f * k, ey + 4.4f * k, 2.6f * k, {0.30f, 0.24f, 0.02f, 1});
            }
        }
    }
    *w = c.w; *h = c.h; *gen = count;
    *x = rect[0] * (float)sw + 226 * k; *y = rect[1] * (float)sh + 111 * k;
    return c.px.data();
}
