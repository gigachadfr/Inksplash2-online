// Great War: a Salmon Run shift with more than four players in one game (notes/GREAT_WAR.md).
//
// Main 5.5.2. The players of a match come from ten sheets (*(*0x7102cfcf88 + 0x38) + 8 + slot * 8; +0x14 present, +0x16 name,
// +0x38 team: 0 plays, 2 watches). When a shift is set up, 0x1b3ec8 gives the work clothes to the first four sheets and makes every
// other one a spectator. Hooked (gen.py --hook 1b3ec8): the others stay in the crew, with the clothes of the slot they share.
#include "hle.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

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
void fill(int want) {
    const u64 own = sheet(0);
    if (!own || !ld8(own + 0x14)) return;
    for (int i = 1; i < want; i++) {
        const u64 s = sheet(i);
        if (!s || ld8(s + 0x14)) continue;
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

GuestFn recv_orig;
void recv(Ctx* __restrict c) {   // (once a frame in a shift: what the other players sent)
    recv_orig(c);
    const u64 pm = players();
    if (!pm || test_crew() < 2) return;
    const int own = (int)ld32(pm + 0x5c8);
    const u64 me = numbers(own), match = ld64(ld64(0x7102cfd910ull));
    const u32 now = match ? ld32(match + 0x454) : 0;   // the match's frame
    for (int i = 0; me && i < test_crew(); i++)
        if (const u64 n = numbers(i); i != own && n) { st32(n, ld32(me)); st32(n + 0xfc, now); }
}
}

// rt_main.cpp, once the function table is filled
void greatwar_install() {
    GuestFn &r = g_ftab[0x744e94 >> 2], &p = g_ftab[0xa1ed9c >> 2];
    if (!r || !p) { printf("[gwar] functions not found: crews of four only\n"); return; }
    recv_orig = r; r = recv;
    starts_orig = p; p = starts;
}

#ifdef __ANDROID__
void (*f_1b3ec8_orig)(Ctx* __restrict);   // (rt_main.cpp game_lib_load)
#else
void f_1b3ec8_orig(Ctx* __restrict c) __attribute__((weak));
#endif
void hook_f_1b3ec8(Ctx* __restrict c) {
    if (!f_1b3ec8_orig) return;
    const u32 scene = (u32)c->x[0];
    g_crew = 0;
    if (scene != 1) return f_1b3ec8_orig(c);
    show("shift set up");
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
#ifdef __ANDROID__
void (*f_19f31a0_orig)(Ctx* __restrict);
#else
void f_19f31a0_orig(Ctx* __restrict c) __attribute__((weak));
#endif
void hook_f_19f31a0(Ctx* __restrict c) {
    static u32 last = 0;
    if ((u32)c->x[0] != last) printf("[net] the game's error %#x, asked at %llx\n", last = (u32)c->x[0], (unsigned long long)c->x[30]);
    if (f_19f31a0_orig) f_19f31a0_orig(c);
}
