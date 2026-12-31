// Great War: a Salmon Run shift with more than four players in one game (notes/GREAT_WAR.md).
//
// Main 5.5.2. The players of a match come from ten sheets (*(*0x7102cfcf88 + 0x38) + 8 + slot * 8; +0x14 present, +0x16 name,
// +0x38 team: 0 plays, 2 watches). When a shift is set up, 0x1b3ec8 gives the work clothes to the first four sheets and makes every
// other one a spectator. Hooked (gen.py --hook 1b3ec8): the others stay in the crew, with the clothes of the slot they share.
#include "hle.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>

extern "C" void guest_call(Ctx* c, u64 addr);   // rt_main.cpp

// An item on the ground remembers the last request of each of four players (+0x768): the host answers a request once. The slots above
// shared the first place, and a player whose request met another's there got no answer, waited for it and never picked up anything again.
// They have their own here (patches_main.txt 7052dc; emptied where the game empties the four).
static std::mutex g_asked_m;
static std::unordered_map<u64, std::array<u32, 8>> g_asked;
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
constexpr int kSlots = 12;   // (the game's own tables have ten places: "Slots 10 and 11" below)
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
        char name[16]; snprintf(name, sizeof name, "Crew %d", i);
        for (size_t k = 0; k <= strlen(name); k++) st16(s + 0x16 + 2 * (u64)k, (u8)name[k]);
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

int g_crew = 0;   // players of the shift being played (set up by hook_f_1b3ec8: the highest slot used, plus one), 0 elsewhere
int slots() { return g_crew > 10 ? kSlots : 10; }

// Slots 10 and 11. The game was made for ten players and gives a slot out of a table the table's first place. Where it computes such a
// place (patches_main.txt "side"), these two slots get one elsewhere. A twin is a second object like the game's, whose places 0 and 1 are
// those of slots 10 and 11. A spare table is only two places, emptied when a shift is set up. No twin: the first place, as in the original.
struct Twin { u64 from, size, at; };
std::mutex g_twin_m;
std::vector<Twin> g_twins, g_old_twins;
u64 make_twin(u64 from, u64 size) {   // (the object of the game's that was there before is gone; the memory is used again, never given back: a thread may still read it)
    std::lock_guard<std::mutex> l(g_twin_m);
    std::erase_if(g_twins, [&](const Twin& t) { const bool over = t.from < from + size && from < t.from + t.size; if (over) g_old_twins.push_back(t); return over; });
    u64 at = 0;
    for (size_t i = 0; i < g_old_twins.size(); i++) if (g_old_twins[i].size == size) { at = g_old_twins[i].at; g_old_twins.erase(g_old_twins.begin() + (long)i); break; }
    if (!at) at = (u64)(uintptr_t)new (std::align_val_t(16)) u8[size];
    memset((void*)(uintptr_t)at, 0, size);
    g_twins.push_back({from, size, at});
    return at;
}
u64 twin_of(u64 at) {   // the same place in the twin, 0 without one
    std::lock_guard<std::mutex> l(g_twin_m);
    for (const Twin& t : g_twins) if (at >= t.from && at < t.from + t.size) return t.at + (at - t.from);
    return 0;
}
constexpr size_t kSpare = 64, kSpareSize = 0x60;
struct Spare { u64 table; int kind; alignas(16) u8 mem[kSpareSize]; };
Spare g_spare[kSpare];
size_t g_spares = 0;
u64 spare(u64 table, int kind) {
    std::lock_guard<std::mutex> l(g_twin_m);
    for (size_t i = 0; i < g_spares; i++) if (g_spare[i].table == table && g_spare[i].kind == kind) return (u64)(uintptr_t)g_spare[i].mem;
    if (g_spares == kSpare) return 0;
    Spare& s = g_spare[g_spares++];
    s.table = table; s.kind = kind;
    memset(s.mem, kind == 2 ? 0xff : 0, sizeof s.mem);
    return (u64)(uintptr_t)s.mem;
}
void no_spares() { std::lock_guard<std::mutex> l(g_twin_m); g_spares = 0; }

float ldf(u64 a) { const u32 v = ld32(a); float f; memcpy(&f, &v, 4); return f; }
void stf(u64 a, float f) { u32 v; memcpy(&v, &f, 4); st32(a, v); }

// The places where players start: ten of 0x30 bytes a team from +0x348 (three axes, then the place), "there is one" from +0x7a8. A Salmon Run map has four of them;
// the others go between these.
GuestFn starts_orig;
void starts(Ctx* __restrict c) {
    const u64 self = c->x[0];
    starts_orig(c);
    if (g_crew <= 4) return;
    const int all = slots();
    const u64 far = all > 10 ? spare(self + 0x348, 1) : 0;   // (slots 10 and 11)
    if (all > 10 && !far) return;
    std::vector<int> have;
    std::array<bool, kSlots> there{};
    for (int i = 0; i < 10; i++) if (ld8(self + 0x7a8 + (u64)i)) { have.push_back(i); there[(size_t)i] = true; }
    if (have.empty()) return;
    const int n = (int)have.size();
    const auto entry = [&](int i) { return i < 10 ? self + 0x348 + 0x30 * (u64)i : far + 0x30 * (u64)(i - 10); };
    const auto at = [&](int i, int axis) { return entry(i) + 0x24 + 4 * (u64)axis; };   // (three axes, then the place)
    for (int i = 0; i < all; i++) {   // on the lines between them, each time the place that is the farthest from everybody
        if (there[(size_t)i]) continue;
        float best = -1, spot[3] = {ldf(at(have[0], 0)), ldf(at(have[0], 1)), ldf(at(have[0], 2))};
        for (int a = 0; a < n; a++) for (int b = 0; b < a; b++) for (int q = 1; q < 10; q++) {
            float v[3], room = 1e9f;
            for (int k = 0; k < 3; k++) v[k] = ldf(at(have[(size_t)a], k)) + (ldf(at(have[(size_t)b], k)) - ldf(at(have[(size_t)a], k))) * 0.1f * (float)q;
            for (int o = 0; o < all; o++) {
                if (!there[(size_t)o]) continue;
                float d = 0;
                for (int k = 0; k < 3; k++) d += (v[k] - ldf(at(o, k))) * (v[k] - ldf(at(o, k)));
                room = std::min(room, d);
            }
            if (room > best) { best = room; std::copy(v, v + 3, spot); }
        }
        for (u64 o = 0; o < 0x30; o += 4) st32(entry(i) + o, ld32(entry(have[(size_t)(i % n)]) + o));
        for (int k = 0; k < 3; k++) stf(at(i, k), spot[k]);
        there[(size_t)i] = true;
        if (i < 10) st8(self + 0x7a8 + (u64)i, 1);
    }
    printf("[gwar] %d start places, %d of the map:", all, n);
    for (int i = 0; i < all; i++) printf(" %.0f,%.0f,%.0f", ldf(at(i, 0)), ldf(at(i, 1)), ldf(at(i, 2)));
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
    Ctx* c; u64 size, at;
    explicit Scratch(Ctx* ctx, u64 bytes = 0x80) : c(ctx), size((bytes + 15) & ~15ull), at(ctx->sp - size) { c->sp -= size; for (u64 o = 0; o < size; o += 8) st64(at + o, 0); }
    ~Scratch() { c->sp += size; }
};

// The channels ("clones" of the network library) of a shift. The game has ten a kind for what every mode needs (position, shots,
// damage...), four a kind for what only a shift has: a player's numbers, the items, the objects of the map. A group is {the host's,
// four players'}; patches_main.txt makes room for twelve, the others are made here, numbered after all of the game's (so a shift of
// four stays what it is, with any version of the program at the other end).
constexpr struct { int at; u64 size, make, name; } kKinds[] = {   // place in the object, a clone's size, its constructor, its name
    {0, 0x138, 0x7478a0, 0x243728d}, {4, 0x668, 0x716954, 0x2435fe8}, {6, 0x13a8, 0x7032d4, 0x2435dd0}};
u64 group_clone(u64 groups, int kind, int slot) { const u64 g = groups ? ld64(groups + 8 * (u64)kKinds[kind].at) : 0; return g ? ld64(g + 8 + 8 * (u64)slot) : 0; }
u32 more_clones(Ctx* c, u64 groups, u64 registrar, u32 id) {
    for (const auto& k : kKinds)
        for (int i = 4; i < kSlots; i++) {
            const u64 g = ld64(groups + 8 * (u64)k.at);
            st64(g + 8 + 8 * (u64)i, 0);
            if (g_crew <= 4 || i >= slots()) continue;
            const u64 p = call(c, 0x170626c, k.size);
            call(c, k.make, p, id++, 0x7100000000ull + k.name);
            vcall(c, p, 0x20);
            st64(g + 8 + 8 * (u64)i, p);
            vcall(c, registrar, 0x28, p);
        }
    if (g_crew > 4) printf("[gwar] channels of a shift: %d more, the last is %#x\n", 3 * (slots() - 4), id - 1);
    return id;
}

// The channels every mode has, ten of each kind: for slots 10 and 11 they are made here, after all the others. The manager of the network
// (0x5bd408) holds two lists of ten ("Result" at +0x58, "Player" at +0xb8: room, count, pointers), the object at +0x1a0 (the host's, then ten),
// and 34 groups (the host's at +8, ten at +0x10, each with one or two boxes for what arrives: {its class, the box}).
std::vector<u64> g_extra[2];   // all of the channels of slot 10, of slot 11
u64 g_result_clone[2], g_player_clone[2];
struct Box { u64 at, size, make, name; };
struct Group { u64 size; int boxes; Box box[2]; };
constexpr Group kGroupA = {0x118, 1, {{0x78, 0x24c8, 0xdaf28c, 0x24548d5}, {}}},                                    // manager +0x360
                kGroupB = {0x1c0, 2, {{0x80, 0x26c8, 0xd9c7e4, 0x24553cb}, {0x120, 0x23c8, 0xd9d120, 0x24553de}}},   // the list at +0x398, 32 of them
                kGroupC = {0x1b8, 2, {{0x78, 0x24c8, 0xd6a0dc, 0x24548d5}, {0x118, 0x24c8, 0xd6a9c4, 0x24548e9}}};   // +0x3c8
constexpr u32 kEveryMode = 2 * (2 + 1 + 34);
void more_room(u64 list) {   // (a list of pointers with ten places)
    constexpr u32 room = 16;
    if (ld32(list + 4) >= (u32)kSlots) return;
    const u64 now = ld64(list + 8), n = ld32(list), to = (u64)(uintptr_t)new u64[room]();
    for (u64 i = 0; i < n; i++) st64(to + 8 * i, ld64(now + 8 * i));
    st32(list + 4, room); st64(list + 8, to);
}
void push(u64 list, u64 what) { const u32 n = ld32(list); if (n >= ld32(list + 4)) return; st64(ld64(list + 8) + 8 * (u64)n, what); st32(list, n + 1); }
u64 clone(Ctx* c, u64 manager, int which, u64 size, u64 make, u32 id, u64 a2, u64 a3) {
    const u64 p = call(c, 0x170626c, size);
    c->x[3] = a3;
    call(c, make, p, id, a2);
    vcall(c, p, 0x20);
    vcall(c, manager, 0x28, p);
    g_extra[which].push_back(p);
    return p;
}
void more_group(Ctx* c, u64 manager, u64 group, const Group& g, u32& id) {
    const u64 t = make_twin(group, g.size);
    for (u64 o = 0; o < g.size; o += 8) st64(t + o, ld64(group + o));
    for (int w = 0; w < 2; w++) st64(t + 0x10 + 8 * (u64)w, clone(c, manager, w, 0x60, 0x5bc958, id++, 0x10, 0x7102416342ull));
    for (int w = 0; w < 2; w++)
        for (int b = 0; b < g.boxes; b++) {
            const u64 box = call(c, 0x170626c, g.box[b].size);
            c->x[3] = 0; c->x[4] = 0x7100000000ull + g.box[b].name;
            call(c, g.box[b].make, box, 0x20, 0x20);
            st64(t + g.box[b].at + 0x10 * (u64)w + 8, box);
            call(c, 0x1944bec, ld64(t + 0x10 + 8 * (u64)w), box);
        }
}
void more_channels(Ctx* c, u64 m, u32 id) {
    for (auto& e : g_extra) e.clear();
    if (slots() <= 10) return;
    const u32 first = id;
    more_room(m + 0x58); more_room(m + 0xb8);
    for (int w = 0; w < 2; w++) push(m + 0x58, g_result_clone[w] = clone(c, m, w, 0x68, 0x5bf838, id++, 0x7102423edbull, 0));
    for (int w = 0; w < 2; w++) {
        const u64 p = clone(c, m, w, 0x148, 0x104e2f8, id++, 0x710241b6deull, 0);
        st32(p + 0xe0, (u32)(10 + w));
        push(m + 0xb8, g_player_clone[w] = p);
    }
    const u64 ten = ld64(m + 0x1a0), t = make_twin(ten, 0x58);
    for (int w = 0; w < 2; w++) st64(t + 8 + 8 * (u64)w, clone(c, m, w, 0xb8c8, 0xeab130, id++, 0x71024598b1ull, 0));
    more_group(c, m, ld64(m + 0x360), kGroupA, id);
    for (u64 i = 0, n = ld32(m + 0x398); i < n; i++) more_group(c, m, ld64(ld64(m + 0x3a0) + 8 * i), kGroupB, id);
    more_group(c, m, ld64(m + 0x3c8), kGroupC, id);
    printf("[gwar] channels of slots 10 and 11: %u (%u expected), the last is %#x\n", id - first, kEveryMode, id - 1);
}
int own_slot() { const u64 g = ld64(0x7102cfd910ull), m = g ? ld64(g) : 0, n = m ? ld64(m + 0x440) : 0; return n ? (int)ld32(n + 0x404) : -1; }

// what slots 4 to 11 say of themselves: 0x16 bytes, +0 power eggs, +2 carried, +4 and +0xc four golden egg counts (one a slot), +0x14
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
void recv(Ctx* __restrict c) {   // (once a frame in a shift: what the other players sent)
    const u64 self = c->x[0];
    recv_orig(c);
    if (g_crew > 4) recv_more(c, self);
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
static bool g_game_ok = true;   // (phone) false: a game library from before the Great War, without its hooks nor its larger tables
void greatwar_install() {
    if (!g_game_ok) return;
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
ORIG(1b2e64); ORIG(37a33c); ORIG(37a55c); ORIG(a27c50); ORIG(64b1e8); ORIG(1b3ec8); ORIG(19f31a0); ORIG(64b140); ORIG(64b2d4); ORIG(715974); ORIG(7003e8); ORIG(19f2c30); ORIG(19f2bd0); ORIG(19f2bec); ORIG(19f2c74); ORIG(19f32e0); ORIG(36aa74); ORIG(73c3fc); ORIG(73f994); ORIG(1491304); ORIG(1745278); ORIG(750404); ORIG(1299190); ORIG(128e57c); ORIG(73c6f4); ORIG(1298b08); ORIG(1298b1c); ORIG(14cf7dc); ORIG(14cf288); ORIG(14cf390); ORIG(14cf3c0); ORIG(14cf2a4); ORIG(1293ce4); ORIG(1294004); ORIG(1294030); ORIG(129405c); ORIG(12940a0); ORIG(12940f4); ORIG(1294120); ORIG(1295b0c);
#ifdef __ANDROID__
// The phone's game library (made on the PC) has them when it was made since the Great War: without them it is played as before
#include <dlfcn.h>
void greatwar_lib(void* lib) {
    struct { const char* name; void (**to)(Ctx* __restrict); } all[] = {
        {"_Z13f_1b2e64_origP3Ctx", &f_1b2e64_orig}, {"_Z13f_37a33c_origP3Ctx", &f_37a33c_orig}, {"_Z13f_37a55c_origP3Ctx", &f_37a55c_orig}, {"_Z13f_a27c50_origP3Ctx", &f_a27c50_orig}, {"_Z13f_64b1e8_origP3Ctx", &f_64b1e8_orig}, {"_Z13f_1b3ec8_origP3Ctx", &f_1b3ec8_orig}, {"_Z13f_64b140_origP3Ctx", &f_64b140_orig}, {"_Z13f_64b2d4_origP3Ctx", &f_64b2d4_orig}, {"_Z13f_715974_origP3Ctx", &f_715974_orig}, {"_Z13f_7003e8_origP3Ctx", &f_7003e8_orig}, {"_Z13f_36aa74_origP3Ctx", &f_36aa74_orig}, {"_Z13f_73c3fc_origP3Ctx", &f_73c3fc_orig}, {"_Z13f_73f994_origP3Ctx", &f_73f994_orig}, {"_Z14f_1491304_origP3Ctx", &f_1491304_orig}, {"_Z14f_1745278_origP3Ctx", &f_1745278_orig}, {"_Z14f_1299190_origP3Ctx", &f_1299190_orig}, {"_Z14f_128e57c_origP3Ctx", &f_128e57c_orig}, {"_Z13f_73c6f4_origP3Ctx", &f_73c6f4_orig}, {"_Z14f_1298b08_origP3Ctx", &f_1298b08_orig}, {"_Z14f_1298b1c_origP3Ctx", &f_1298b1c_orig}, {"_Z14f_14cf7dc_origP3Ctx", &f_14cf7dc_orig}, {"_Z14f_14cf288_origP3Ctx", &f_14cf288_orig}, {"_Z14f_14cf390_origP3Ctx", &f_14cf390_orig}, {"_Z14f_14cf3c0_origP3Ctx", &f_14cf3c0_orig}, {"_Z14f_14cf2a4_origP3Ctx", &f_14cf2a4_orig}, {"_Z14f_1293ce4_origP3Ctx", &f_1293ce4_orig}, {"_Z14f_1294004_origP3Ctx", &f_1294004_orig}, {"_Z14f_1294030_origP3Ctx", &f_1294030_orig}, {"_Z14f_129405c_origP3Ctx", &f_129405c_orig}, {"_Z14f_12940a0_origP3Ctx", &f_12940a0_orig}, {"_Z14f_12940f4_origP3Ctx", &f_12940f4_orig}, {"_Z14f_1294120_origP3Ctx", &f_1294120_orig}, {"_Z14f_1295b0c_origP3Ctx", &f_1295b0c_orig}, {"_Z13f_750404_origP3Ctx", &f_750404_orig}};
    int found = 0;
    for (auto& a : all) if (void* p = dlsym(lib, a.name)) { *a.to = (void (*)(Ctx* __restrict))p; found++; }
    g_game_ok = found == (int)std::size(all);
    if (!g_game_ok) printf("[gwar] %d of %d functions in the game library: no Great War\n", found, (int)std::size(all));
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
    more_channels(c, registrar, more_clones(c, groups, registrar, id + of_the_game));
}
u32 gw_channels() { return g_crew > 10 ? 3 * 8 + kEveryMode : 3 * 6; }   // (how many more: patches_main.txt 5bd424)
void hook_f_64b1e8(Ctx* __restrict c) {   // who reads the two lists' channels ("Result" to the manager's +0x1b0, "Player" to its +0x210)
    const u64 m = c->x[1];
    f_64b1e8_orig(c);
    if (slots() <= 10) return;
    more_room(m + 0x1b0); more_room(m + 0x210);
    for (int w = 0; w < 2; w++) {
        const u64 p = call(c, 0x170626c, 0x18);
        call(c, 0x5bf5d0, p, m);
        st64(p + 0x10, g_result_clone[w]);
        push(m + 0x1b0, p);
    }
    for (int w = 0; w < 2; w++) {
        const u64 p = call(c, 0x170626c, 0x58);
        call(c, 0x1049894, p, m);
        call(c, 0x104dbc4, p, g_player_clone[w]);
        push(m + 0x210, p);
    }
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
    for (int w = 0; w < 2 && slots() > 10; w++) {
        Scratch m(c);
        st8(m.at, (u8)(10 + w));
        if (const u64 station = call(c, 0x19f2bec, m.at))
            for (const u64 p : g_extra[w]) { if (own == 10 + w) call(c, 0x194521c, p); else call(c, 0x1945298, p, station); }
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
    no_spares();
    if (scene != 1) { g_swap = 0; return f_1b3ec8_orig(c); }
    show("shift set up");
    swap_sheets(test_swap());
    if (test_crew() > 4) fill(test_crew());
    int team[kSlots];
    for (int i = 0; i < kSlots; i++) { const u64 s = sheet(i); team[i] = s && ld8(s + 0x14) ? (int)ld32(s + 0x38) : -1; }
    f_1b3ec8_orig(c);
    int crew = 0, last = 0, first[4];
    for (int i = 0; i < kSlots; i++) {
        if (team[i] != 0) continue;
        const u64 s = sheet(i);
        if (crew < 4) first[crew] = i;
        else {   // (made a spectator by the game)
            const u64 from = sheet(first[crew % 4]);
            for (u64 o = 0x64; o < 0xcc; o++) st8(s + o, ld8(from + o));   // gear, ink tank, clothes
            st32(s + 0x38, 0);
        }
        crew++; last = i + 1;
    }
    g_crew = crew = std::max(crew, last);   // (somebody may have left before the start: a slot above with fewer players)
    if (crew > 4) show("crew of more than four");
}

// what makes the game show "A communication error has occurred" (the log only)
void hook_f_19f31a0(Ctx* __restrict c) {
    static u32 last = 0;
    if ((u32)c->x[0] != last) printf("[net] the game's error %#x, asked at %llx\n", last = (u32)c->x[0], (unsigned long long)c->x[30]);
    if (f_19f31a0_orig) f_19f31a0_orig(c);
}

// Salmon Run menu: the third button, "Online Lounge" (the phone app's lounges, which do not exist here), is Great War. It takes the way
// of the first button (a crew with whoever comes), and the search asks for up to twelve players instead of four. The server only puts
// together players who ask for the same number, so these crews and the usual ones do not mix. (Attribute 4 of a session must not be used
// for that: the game also draws the weapons from it.)
// INKSPLASH_GREAT_WAR=0: the button of the original. =1: every search is a Great War (for tests).
static int great_war_env() { static const int v = [] { const char* e = getenv("INKSPLASH_GREAT_WAR"); return e && *e ? atoi(e) : -1; }(); return v; }
static bool g_great_war = false;   // (chosen in the menu; stays for "Again!")
static int gw_most() {   // players in a Great War
    static const int most = [] { const char* e = getenv("INKSPLASH_GREAT_WAR_MAX"); return e ? std::clamp(atoi(e), 4, kSlots) : kSlots; }();
    return most;
}
static bool great_war() { return great_war_env() == 1 || g_great_war; }
u32 gw_extra(int kind) { return (kind ? g_crew > 10 : great_war() && gw_most() > 10) ? 2 : 0; }   // (patches_main.txt "lim")

// How many machines a session has room for. The library makes its room once, when the game starts: for twelve (patches_main.txt 39ccfc).
// But the number is also part of what the machines say to each other:
//  - the mesh (+0xa8: a byte of the message to come in, the length of the list of machines) and the protocol of the clones (+0x2c): a
//    machine that says twelve is refused by those that say ten, in every mode (error 2618-0502). Who comes in is compared with what
//    we say: patches_main.txt 15ba7dc.
//  - the two transports of the game (manager *0x2d37200, +0x760 and +0x770): their lists are numbered in rounds of 2n-1; with another n
//    the machines come in but never agree ("A communication error has occurred").
// So all these say ten, and twelve only from the search for a Great War to the end of the shift. The room itself stays for twelve. (The
// library's own number, *0x2d03320 +0x48, stays twelve too: with ten there, nobody connects any more.)
static u64 g_protocol = 0, g_protocol_type = 0;
void gw_protocol(u64 p) { g_protocol_type = ld64(p); g_protocol = p; }   // (153e8d0: it is made)
static bool protocol_lives() {   // (the library lets go of it when the player goes offline: its memory may be something else now)
    if (!g_protocol || ld64(g_protocol) != g_protocol_type) return false;
    const u32 n = ld32(g_protocol + 0x2c);
    return n == 10 || n == 12;
}
struct Count { u64 at; u8 kind; };            // kind 0: n, 1: n+1, 2: 2n, 3: 2n-1
static u32 count_of(u32 n, u8 kind) { return kind == 0 ? n : kind == 1 ? n + 1 : kind == 2 ? 2 * n : 2 * n - 1; }
static const std::vector<Count>& transport_counts() {   // the counts of the two transports (made at the start for twelve, never made again)
    static std::vector<Count> v;
    static bool done = false;
    const u64 m = done ? 0 : ld64(ld64(0x7102d37200ull)), p = m ? ld64(m + 0x760) : 0, r = m ? ld64(m + 0x770) : 0;
    const u64 q = p ? ld64(p + 0xf0) : 0, l = r ? ld64(r + 0xc0) : 0, k = r ? ld64(r + 0xc8) : 0, rounds = l ? ld64(l + 0x4b0) : 0;
    if (!q || !k || !rounds) return v;
    done = true;
    const auto add = [&](u64 base, u8 kind, std::initializer_list<u32> at) { for (u32 o : at) v.push_back({base + o, kind}); };
    add(p, 0, {8, 0x1f4}); add(p, 1, {0x228}); add(p, 2, {0x120, 0x150, 0x180});
    add(q, 0, {0x118, 0x128, 0x160}); add(q, 3, {8, 0xc, 0x2c, 0x3c, 0x4c, 0x5c, 0x6c, 0xec, 0xfc, 0x10c, 0x168});
    add(r, 2, {0xd4, 0x100}); add(r, 3, {0xd0});
    add(l, 0, {0x4b8, 0x520, 0x56c, 0x590}); add(l, 2, {0x10, 0x14, 0x38, 0x48}); add(l, 3, {0x488, 0x498, 0x4a8, 0x4f8, 0x538, 0x544});
    add(k, 2, {0x10, 0x14, 0x38, 0x48});
    for (u32 i = 0; i < 2 * kSlots - 1; i++) add(rounds + 0x70 * i, 0, {0x58}), add(rounds + 0x70 * i, 3, {0x30});
    for (const Count& c : v) if ((ld32(c.at) & 0xffff) != count_of(kSlots, c.kind)) {   // (not what we know: hands off)
        printf("[gwar] the transports are not as expected (%u instead of %u)\n", ld32(c.at) & 0xffff, count_of(kSlots, c.kind));
        v.clear();
        break;
    }
    return v;
}
static void say_machines(u32 n) {
    const auto& counts = transport_counts();
    if (counts.empty()) return;
    static u32 transports = kSlots;
    if (transports != n) for (const Count& c : counts) st16(c.at, (u16)count_of(n, c.kind));   // (one of them is a u16)
    transports = n;
    // The mesh and the protocol are made again, for twelve, each time the player goes online.
    const u64 mesh = ld64(ld64(0x7102d39128ull));
    const u32 now = mesh ? ld16(mesh + 0xa8) : 0;
    if (!protocol_lives() || (now != 10 && now != 12) || (now == n && ld32(g_protocol + 0x2c) == n)) return;
    st16(mesh + 0xa8, (u16)n);
    st32(g_protocol + 0x2c, n);
    printf("[gwar] sessions of %u machines\n", n);
}
static int scene_now() { const u64 seq = ld64(ld64(0x7102cfeea0ull)); return seq ? (int)ld32(seq + 0x340) : -1; }
void gw_tick() {   // each frame
    const int scene = scene_now();
    if (scene > 0) say_machines((scene == 23 || scene == 3) && gw_extra(0) ? 12 : 10);   // ("Match/Coop", "Coop")
}
u64 gw_side(u64 table, u32 which, u32 step, int kind) {   // (patches_main.txt "side": where slot 10 + which has its place; kind 0 in the twin, 1 zeros, 2 minus ones)
    const u64 t = !kind ? twin_of(table) : g_crew > 10 && 2 * step <= kSpareSize ? spare(table, kind) : 0;
    return t ? t + which * step : table;
}
void hook_f_1b2e64(Ctx* __restrict c) {   // the ten sheets of the players: two more
    const u64 all = c->x[0];
    st64(all + 0x58, 0); st64(all + 0x60, 0);
    f_1b2e64_orig(c);
    const Ctx keep = *c;
    for (u32 i = 10; i < (u32)kSlots; i++) {
        const u64 s = call(c, 0x170626c, kSheet);
        call(c, 0x1b218c, s);
        st32(s + 0x10, i);
        st64(all + 8 + 8 * (u64)i, s);
    }
    *c = keep;
}
void hook_f_37a33c(Ctx* __restrict c) {   // a list of names (before the shift): ten entries of 0x138, +0xd50 how many, three lists of pointers to them
    const u64 list = c->x[0];
    f_37a33c_orig(c);
    if (!gw_extra(0)) return;
    const Ctx keep = *c;
    c->x[0] = make_twin(list, 0xd58);
    f_37a33c_orig(c);
    for (u64 o : {0xc30, 0xc90, 0xcf0}) more_room(list + o);
    *c = keep;
}
void hook_f_37a55c(Ctx* __restrict c) {   // it is emptied
    const u64 list = c->x[0], twin = twin_of(list);
    f_37a55c_orig(c);
    if (!twin) return;
    const Ctx keep = *c;
    c->x[0] = twin;
    f_37a55c_orig(c);
    *c = keep;
}
void gw_board_empty(Ctx* c, u64 board) {   // the waiting screen's board: plates 10 and 11, after the game's ten (14d1020)
    for (u64 i = 10; i < ld32(board + 8); i++) if (const u64 plate = ld64(ld64(board + 0x10) + 8 * i)) call(c, 0x19cfe84, plate, 0);
}
void hook_f_a27c50(Ctx* __restrict c) {   // the trails (of rollers and brushes): ten of 0x70 bytes from +0x28
    f_a27c50_orig(c);
    if (g_crew <= 10 || !c->x[0]) return;
    const Ctx keep = *c;
    call(c, 0xa27d14, make_twin(keep.x[0] + 0x28, 0x460));
    *c = keep;
}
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
        text = starts_with(u"Jo") ? u"Jusqu'à 12 joueurs par partie !" : starts_with(u"Spr") ? u"Bis zu 12 in einer Schicht!" : starts_with(u"Spe") ? u"Tot 12 spelers per dienst!"
             : starts_with(u"Ju") ? u"¡Hasta 12 en un turno!" : starts_with(u"Gi") ? u"Fino a 12 in un turno!" : starts_with(u"Иг") ? u"До 12 игроков в одной смене!"
             : starts_with(u"友だ") ? u"最大12人でバイト！" : u"Up to 12 players in one shift!";
    }
    if (text.size() > n) return;
    for (u64 i = 0; i < n; i++) st16(at + 2 * i, i < text.size() ? text[i] : 0);
}
// The first words of the game, "This software may contain product placement and advertisement", say what this project is instead. Ours is
// longer: it goes where the original has a text that only its 2020 demo shows, and the first one is told to be there.
int osd_lang();   // (hle_menu.cpp)
static void first_words(u64 texts, u64 end, u64 entry, const std::vector<u64>& spare) {
    static const char16_t* const k[8] = {
        u"Inksplash2 est une recompilation faite par\ndes fans. Ce projet n'a aucun lien avec\nNintendo, qui ne l'a ni approuvé ni soutenu.\n\nSplatoon est une marque de Nintendo.",
        u"Inksplash2 is a recompilation made by fans.\nThis project is not affiliated with Nintendo,\nnor approved or supported by them.\n\nSplatoon is a trademark of Nintendo.",
        u"Inksplash2 ist eine von Fans erstellte\nRekompilierung. Dieses Projekt steht in keiner\nVerbindung zu Nintendo und wird von Nintendo\nweder genehmigt noch unterstützt.\n\nSplatoon ist eine Marke von Nintendo.",
        u"Inksplash2 è una ricompilazione creata dai fan.\nQuesto progetto non è affiliato a Nintendo,\nné approvato o sostenuto da Nintendo.\n\nSplatoon è un marchio di Nintendo.",
        u"Inksplash2 es una recompilación hecha por\nfans. Este proyecto no está afiliado a Nintendo,\nni cuenta con su aprobación o apoyo.\n\nSplatoon es una marca de Nintendo.",
        u"Inksplash2 is een hercompilatie gemaakt door\nfans. Dit project heeft geen band met Nintendo\nen is niet door Nintendo goedgekeurd of gesteund.\n\nSplatoon is een merk van Nintendo.",
        u"Inksplash2 — это рекомпиляция, созданная\nфанатами. Проект никак не связан с Nintendo,\nне одобрен и не поддерживается ею.\n\nSplatoon — товарный знак Nintendo.",
        u"Inksplash2はファン制作の再コンパイル版です。\n任天堂とは一切関係がなく、\n承認や支援も受けていません。\nSplatoonは任天堂の商標です。"};
    const std::u16string text = k[std::clamp(osd_lang(), 0, 7)];
    for (u64 from : spare) {
        const u64 at = texts + ld32(from);
        u64 n = 0;
        while (at + 2 * n + 2 <= end && ld16(at + 2 * n)) n++;
        if (at + 2 * n + 2 > end || n < text.size()) continue;
        for (u64 i = 0; i <= text.size(); i++) st16(at + 2 * i, i < text.size() ? text[i] : 0);
        st32(entry, ld32(from));
        return;
    }
    printf("[text] no room for the first words\n");
}
void hook_f_1745278(Ctx* __restrict c) {   // a file of texts is opened (MsgStdBn: sections LBL1, the names, and TXT2, the texts)
    const u64 file = c->x[0];
    if (file && ld32(file) == 0x5367734d && ld32(file + 4) == 0x6e426474) {
        u64 names = 0, texts = 0, texts_size = 0;
        const u64 end = file + ld32(file + 0x12);
        for (u64 p = file + 0x20; p + 16 < end; p += 16 + ((ld32(p + 4) + 15ull) & ~15ull)) {
            if (ld32(p) == 0x314c424c) names = p + 16;
            if (ld32(p) == 0x32545854) texts = p + 16, texts_size = ld32(p + 4);
        }
        const auto entry = [&](const char* label) -> u64 {   // where the file says where this text is (0: not in this file)
            const size_t len = strlen(label);
            u32 h = 0;
            for (size_t i = 0; i < len; i++) h = h * 0x492 + (u8)label[i];
            const u32 groups = names && texts ? ld32(names) : 0;
            if (!groups) return 0;
            const u64 group = names + 4 + 8ull * (h % groups);
            u64 at = names + ld32(group + 4);
            for (u32 left = ld32(group); left; left--, at += 5 + ld8(at)) {
                bool same = ld8(at) == len;
                for (size_t i = 0; same && i < len; i++) same = ld8(at + 1 + i) == (u8)label[i];
                const u32 id = ld32(at + 1 + ld8(at));
                if (same && id < ld32(texts)) return texts + 4 + 4ull * id;
            }
            return 0;
        };
        static const char* const kLabels[2] = {"L_ModeButton_02-T_ModeName_00", "L_ModeButton_02-T_Exp_00"};
        if (great_war_env())
            for (u32 k = 0; k < 2; k++) if (const u64 e = entry(kLabels[k])) great_war_text(file, texts + ld32(e), texts + texts_size, k == 0);
        if (const u64 e = entry("Msg_Product_Placement")) {
            std::vector<u64> spare;
            for (const char* l : {"Msg_AfterOpen_Trial", "Msg_Octa_Download_Info_Trial", "Msg_BeforeOpen_Trial"}) if (const u64 x = entry(l)) spare.push_back(x);
            first_words(texts, texts + texts_size, e, spare);
        }
    }
    f_1745278_orig(c);
}
void hook_f_36aa74(Ctx* __restrict c) {   // (the search is set up: +0 kind, +4 +8 +0xc numbers of players...)
    const u64 what = c->x[1];
    printf("[gwar] search set up: kind %u, players %u %u %u\n", ld32(what), ld32(what + 4), ld32(what + 8), ld32(what + 0xc));
    const bool ours = great_war() && ld32(what + 8) == 4;
    const u32 most = (u32)gw_most();
    if (ours) { st32(what + 4, most); st32(what + 8, most); }
    f_36aa74_orig(c);
}

// INKSPLASH_TEST_GOTO=1: from the Square straight to the search for a Great War, without the menus (bench: many games at once).
// Called by the game's controller reading (hle_hid.cpp), on its main thread.
void gw_test_tick(Ctx* c) {
    static const bool on = [] { const char* e = getenv("INKSPLASH_TEST_GOTO"); return e && *e == '1'; }();
    static int gone = 0;   // (again when the game comes back to the Square: the notice after a cut connection does it)
    static int ticks = 0, scene = -1;
    gw_tick();
    // INKSPLASH_TEST_MISSION=<map>: from the Square into this mission of the Octo Expansion, then loaded again every 25 s
    static const char* mission = getenv("INKSPLASH_TEST_MISSION");
    if (mission) {
        static int wait = 0, times = 0;
        const u64 all = ld64(ld64(0x7102cfcf88ull));
        const u64 seq = ld64(ld64(0x7102cfeea0ull));
        if (!all || !seq || (!times && ld32(seq + 0x340) != 16) || ++wait < (times ? 1500 : 300)) return;
        wait = 0;
        const Ctx keep = *c;
        const u64 name = ld64(all + 0x280);
        snprintf((char*)name, ld32(all + 0x288), "%s", mission);
        { Scratch m(c); st64(m.at, ld64(0x7102cfce28ull) + 0x10); st64(m.at + 8, 0x7100000000ull + 0x2416df5ull); printf("[gwar] test: mission %s, load %d\n", mission, ++times); call(c, 0x19f3f88, m.at, 0); }
        *c = keep;
        return;
    }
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

// The bar with the four players at the top of the screen, once more for each four players above. It is a part of the page Coop_MainTV_00
// (N_PlayerIcon_00: its background and four L_Player_0n), so the page is made again, with the rest of it hidden, one line lower. The game
// makes some of its own pages several times in the same way (12a4fc, the names). No picture is added.
namespace {
constexpr int kRows = 3;
u64 g_result[kRows] = {};   // the results' page, in the same way
u64 g_page[kRows] = {};   // row 0: the game's own; the others live and end with it
void each_row(Ctx* c, u64 page, void (*f)(Ctx* c, u64 page)) {   // what was done to the game's own page, for the others
    if (g_crew <= 4 || !page || page != g_page[0]) return;
    const Ctx keep = *c;
    for (int r = 1; r < kRows; r++) if (g_page[r]) { f(c, g_page[r]); *c = keep; }
}
// The blocks of a page (nn::ui2d::Pane): +0x18 what holds it, +0x20 list of what it holds (links at +8), +0x30 place, +0x58 flags
// (1 shown, 0x10 to be placed again), +0xb8 name
constexpr float kRowHeight = 50;
u64 pane(u64 in, const char* name) {
    const u64 head = in + 0x20;
    int n = 0;
    for (u64 l = ld64(head); l && l != head && n++ < 64; l = ld64(l)) {
        const u64 p = l - 8;
        if (!strcmp((const char*)(p + 0xb8), name)) return p;
        if (const u64 q = pane(p, name)) return q;
    }
    return 0;
}
u64 root_of(u64 page) { const u64 lay = ld64(page + 0x190); return lay ? ld64(lay + 0x120) : 0; }
void place(u64 p, float x, float y, float scale = 0) {
    stf(p + 0x30, x); stf(p + 0x34, y);
    if (scale > 0) { stf(p + 0x48, scale); stf(p + 0x4c, scale); }
    st8(p + 0x58, ld8(p + 0x58) | 0x10);
}
// Nothing of the page but this block (and what holds it) is shown. Returns the block
u64 only(u64 page, const char* name) {
    const u64 root = root_of(page), block = root ? pane(root, name) : 0;
    for (u64 p = block; p && p != root; p = ld64(p + 0x18)) {   // from the block up: whatever stands next to it is hidden
        const u64 head = ld64(p + 0x18) + 0x20;
        int n = 0;
        for (u64 l = ld64(head); l && l != head && n++ < 64; l = ld64(l)) if (l - 8 != p) st8(l - 8 + 0x58, ld8(l - 8 + 0x58) & ~1);
    }
    return block;
}
}
void hook_f_1298b08(Ctx* __restrict c) {   // the page opens
    const u64 page = ld64(c->x[0] + 0x130);
    f_1298b08_orig(c);
    each_row(c, page, [](Ctx* c, u64 p) { vcall(c, p, 0x148, 0); });
}
void hook_f_1298b1c(Ctx* __restrict c) {   // it closes
    const u64 page = ld64(c->x[0] + 0x130);
    f_1298b1c_orig(c);
    each_row(c, page, [](Ctx* c, u64 p) { vcall(c, p, 0x158, 0); });
}
void hook_f_1299190(Ctx* __restrict c) {   // the shift's pages are made (x0: what holds them)
    const u64 all = c->x[0];
    f_1299190_orig(c);
    for (u64& p : g_page) p = 0;
    for (u64& p : g_result) p = 0;
    if (g_crew <= 4) return;
    const Ctx keep = *c;
    g_page[0] = ld64(all + 0x130); g_result[0] = ld64(all + 0x180);
    for (int r = 1; r < kRows && r * 4 < g_crew; r++) {
        Scratch m(c);
        st32(m.at, ld32(all + 0xd0)); st32(m.at + 4, 0);
        g_page[r] = call(c, 0x129956c, ld64(all + 0x30), ld64(0x7102cfe340ull), m.at);
        // (+0x3ec: its place in the pile. The page has buttons, the special and the two signals: the uppermost page takes them, so the copies
        // stand below the game's own)
        if (g_page[r]) { call(c, 0x19c7574, g_page[r], ld32(all + 0xd4)); st32(g_page[r] + 0x3ec, ld32(g_page[0] + 0x3ec) - 20 + (u32)r); }
        st32(m.at, ld32(all + 0xd0)); st32(m.at + 4, 0);
        g_result[r] = call(c, 0x129a264, ld64(all + 0x30), ld64(0x7102cfe340ull), m.at);
        if (g_result[r]) { call(c, 0x19c7574, g_result[r], ld32(all + 0xd4)); st32(g_result[r] + 0x3ec, ld32(g_result[0] + 0x3ec) - 20 + (u32)r); }   // (the game's stays above here too: its pay window goes over them)
    }
    printf("[gwar] pages of the shift, the bars: %llx %llx %llx, the results: %llx %llx %llx\n", (unsigned long long)g_page[0], (unsigned long long)g_page[1], (unsigned long long)g_page[2],
           (unsigned long long)g_result[0], (unsigned long long)g_result[1], (unsigned long long)g_result[2]);
    *c = keep;
}
void hook_f_128e57c(Ctx* __restrict c) {   // what of the page is on the screen
    const u64 page = c->x[0];
    static u64 what;
    if (page == g_page[0]) what = c->x[1];
    f_128e57c_orig(c);
    each_row(c, page, [](Ctx* c, u64 p) { c->x[0] = p; c->x[1] = what; f_128e57c_orig(c); });
}
void hook_f_73c6f4(Ctx* __restrict c) {   // each frame: state, egg and weapon of the four (the players above were put in the first place)
    f_73c6f4_orig(c);
    if (g_crew <= 4) return;
    const Ctx keep = *c;
    const u64 all = call(c, 0x75e0b4);
    if (all && g_page[0] && ld64(all + 0x130) == g_page[0]) {
        u32 state[kRows] = {0xff, 0xff, 0xff}, egg[kRows] = {};   // two bits a player; 0 in play, 1 not there for the moment, 2 down, 3 nobody
        const u64 first = call(c, 0x10cf318, 1), end = call(c, 0x10cf318, 0);
        for (u64 a = first; a < end; a += 8) {
            const u64 p = ld64(a);
            if (!(call(c, 0x760614, p) & 1)) continue;
            const u32 slot = ld32(p + 0x480), row = slot / 4, i = slot % 4;
            const u64 n = numbers((int)slot);
            if (row >= kRows || !g_page[row] || !n) continue;
            const bool down = call(c, 0x101125c, p) & 1;
            const u32 now = down ? 2 : ~(u32)call(c, 0x760864, p) & 1;
            state[row] = (state[row] & ~(3u << 2 * i)) | now << 2 * i;
            if (!down && (int)ld32(n + 8) > 0) egg[row] |= 1u << 2 * i;
            call(c, 0x128e118, g_page[row], i, ld32(p + 0x448));
        }
        for (int r = 0; r < kRows; r++) if (g_page[r]) { call(c, 0x128dfb4, g_page[r], state[r]); call(c, 0x128e04c, g_page[r], egg[r]); if (r && only(g_page[r], "N_PlayerIcon_00")) if (const u64 all = pane(root_of(g_page[r]), "N_All_00")) place(all, 0, -kRowHeight * (float)r); }
        // "Boss Salmonid Alert!" stands right under the game's one bar: below the last one
        const u64 note = ld64(all + 0x170), root = note ? root_of(note) : 0;
        if (const u64 p = root ? pane(root, "N_All_00") : 0) {
            static float where = 0;
            if (!where) where = ldf(p + 0x34);
            place(p, ldf(p + 0x30), where - kRowHeight * (float)((g_crew + 3) / 4 - 1));
        }
    }
    *c = keep;
}

// The waiting screen (page Mth_CoopMatch_00): four plates with names, "waiting for players" on the free ones. The board they belong to is
// made for ten (the battles use it; twelve here): +8 how many, +0x10 the plates. The page is made again for more plates, the rest of it hidden, and the
// plates of all of them stand in two columns. patches_main.txt lets the board go through twelve instead of four.
namespace {
u64 g_wait[kRows] = {};
void each_wait(Ctx* c, u64 page, void (*f)(Ctx* c, u64 page)) {
    if (!page || page != g_wait[0]) return;
    const Ctx keep = *c;
    for (int r = 1; r < kRows; r++) if (g_wait[r]) { f(c, g_wait[r]); *c = keep; }
}
void plates() {   // each frame: which are used, where they stand
    const u64 board = ld64(g_wait[0] + 0x4e8);
    if (!board || !ld64(board + 0x10)) return;
    const int room = (int)std::min<u32>(ld32(board + 8), kSlots), most = std::min(room, gw_most()), lines = (most + 1) / 2;
    const float step = std::min(100.f, 470.f / (float)lines), scale = 0.54f;
    for (int r = 0; r < kRows; r++) {
        if (!g_wait[r]) continue;
        const u64 block = r ? only(g_wait[r], "N_MatchingBoard_00") : pane(root_of(g_wait[r]), "N_MatchingBoard_00"), own = ld64(g_wait[r] + 0x4e8);
        if (!block || !own) continue;
        if (r) for (const char* n : {"P_Line_04", "T_Start_00", "T_Progress_00"}) if (const u64 p = pane(block, n)) st8(p + 0x58, ld8(p + 0x58) & ~1);
        for (int i = 0; i < 4; i++) {
            const int k = r * 4 + i;
            char name[] = "L_PlayerName_00"; name[14] = (char)('0' + i);
            const u64 p = pane(block, name), plate = ld64(ld64(own + 0x10) + 8 * (u64)i);
            if (!p) continue;
            if (k >= most || !plate) { st8(p + 0x58, ld8(p + 0x58) & ~1); continue; }
            if (r) st64(ld64(board + 0x10) + 8 * (u64)k, plate);
            place(p, k % 2 ? 121.f : -125.f, 232.f - step * (float)(k / 2), scale);
            stf(p + 0x4c, std::min(0.72f, step / 105.f * 0.86f));   // (higher than wide: the names are easier to read)
        }
    }
}
}
void hook_f_14cf7dc(Ctx* __restrict c) {   // the waiting screen's pages are made (x0: what holds them)
    const u64 all = c->x[0];
    f_14cf7dc_orig(c);
    for (u64& p : g_wait) p = 0;
    if (!great_war() || gw_most() <= 4) return;
    const Ctx keep = *c;
    g_wait[0] = ld64(all + 0x130);
    for (int r = 1; r < kRows && r * 4 < gw_most(); r++) {
        Scratch m(c);
        st32(m.at, ld32(all + 0xd0)); st32(m.at + 4, 0);
        g_wait[r] = call(c, 0x14cf8b4, ld64(all + 0x30), ld64(0x7102cfe340ull), m.at);
        if (g_wait[r]) call(c, 0x19c7574, g_wait[r], ld32(g_wait[0] + 0x218));
    }
    if (const u64 board = g_wait[0] ? ld64(g_wait[0] + 0x4e8) : 0; board && ld64(board + 0x10) && ld32(board + 8) == 10 && gw_extra(0)) {   // (room for twelve: patches_main.txt 14cfce0)
        st64(ld64(board + 0x10) + 0x50, 0); st64(ld64(board + 0x10) + 0x58, 0);
        st32(board + 8, (u32)kSlots);
    }
    printf("[gwar] the waiting screen: %llx %llx %llx\n", (unsigned long long)g_wait[0], (unsigned long long)g_wait[1], (unsigned long long)g_wait[2]);
    *c = keep;
}
void hook_f_14cf288(Ctx* __restrict c) {   // it opens
    const u64 page = ld64(c->x[0] + 0x130);
    static u8 how;
    how = ld8(c->x[1]);
    f_14cf288_orig(c);
    each_wait(c, page, [](Ctx* c, u64 p) { st8(p + 0x540, how); vcall(c, p, 0x158); });
}
void hook_f_14cf390(Ctx* __restrict c) {   // it closes
    const u64 page = ld64(c->x[0] + 0x130);
    f_14cf390_orig(c);
    each_wait(c, page, [](Ctx* c, u64 p) { vcall(c, p, 0x180); });
}
void hook_f_14cf3c0(Ctx* __restrict c) {
    const u64 page = ld64(c->x[0] + 0x130);
    f_14cf3c0_orig(c);
    each_wait(c, page, [](Ctx* c, u64 p) { call(c, 0x42af00, p); });
}
void hook_f_14cf2a4(Ctx* __restrict c) {   // the players known so far, each frame
    if (g_wait[0] && ld64(c->x[0] + 0x130) == g_wait[0]) plates();
    f_14cf2a4_orig(c);
}

// The results (page Coop_Result_00): four plates with a player's name, eggs, rescues. Made again for the players above, only the plates of
// the copies are shown, and all stand in two columns. What the game asks of its page is asked of the copies too. A player's numbers run
// through the whole shift, the sheet of the last wave is a copy of them: those of the players above four are read where they are.
namespace {
void each_result(Ctx* c, u64 page, void (*f)(Ctx* c, u64 page)) {
    if (g_crew <= 4 || !page || page != g_result[0]) return;
    const Ctx keep = *c;
    for (int r = 1; r < kRows; r++) if (g_result[r]) { f(c, g_result[r]); *c = keep; }
}
}
void hook_f_1293ce4(Ctx* __restrict c) {   // the numbers to show (x1: +0 the own player's place, then a player each 0x20 from +0x68)
    const u64 page = c->x[0], what = c->x[1];
    f_1293ce4_orig(c);
    if (g_crew <= 4 || !page || page != g_result[0]) return;
    const Ctx keep = *c;
    u32 shown = 0;
    for (u64 i = 0; i < 4; i++) if (const u64 e = what + 0x68 + 0x20 * i; ld64(e) && ld32(e + 8) < (u32)kSlots) shown |= 1u << ld32(e + 8);
    int slot = 0;
    for (int r = 1; r < kRows; r++) {
        if (!g_result[r]) continue;
        Scratch m(c, 0xf0);
        for (u64 o = 0; o < 0xe8; o += 8) st64(m.at + o, ld64(what + o));
        st32(m.at, ~0u);
        for (u64 i = 0; i < 4; i++) {
            const u64 e = m.at + 0x68 + 0x20 * i;
            for (u64 o = 0; o < 0x20; o += 8) st64(e + o, 0);
            for (; slot < kSlots; slot++) {
                const u64 p = shown >> slot & 1 ? 0 : call(c, 0x7605c0, (u64)slot), n = numbers(slot);
                if (!p || !n || !ld64(p + 0x488)) continue;
                st64(e, ld64(p + 0x488)); st32(e + 8, (u32)slot++);
                st32(e + 0xc, ld32(n + 0x10)); st32(e + 0x10, ld32(n + 4)); st32(e + 0x14, ld32(n + 0x18)); st32(e + 0x18, ld32(n + 0x2c));
                break;
            }
        }
        call(c, 0x1293ce4, g_result[r], m.at);
    }
    *c = keep;
}
#define SAME(at) void hook_f_##at(Ctx* __restrict c) { const u64 page = c->x[0]; f_##at##_orig(c); each_result(c, page, [](Ctx* c, u64 p) { call(c, 0x##at, p); }); }
SAME(1294004) SAME(1294030) SAME(129405c) SAME(12940a0) SAME(12940f4) SAME(1294120)
#undef SAME
void hook_f_1295b0c(Ctx* __restrict c) {   // each frame of a page: what is shown of it, where its plates stand
    const u64 page = c->x[0];
    f_1295b0c_orig(c);
    if (g_crew <= 4 || !page) return;
    const int lines = (g_crew + 1) / 2;
    const float step = std::min(112.f, 540.f / (float)lines);
    for (int r = 0; r < kRows; r++) {
        if (page != g_result[r]) continue;
        // the copies are drawn first: the first of them has the black sheet behind the plates, or it would cover theirs
        const u64 root = root_of(page), sheet = root ? pane(root, "P_WindowBase_00") : 0;
        const u64 block = r ? only(page, "N_Win_02") : root ? pane(root, "N_Win_02") : 0;
        if (sheet) { const u8 f = ld8(sheet + 0x58); st8(sheet + 0x58, r == 1 ? f | 1 : f & ~1); }
        for (int i = 0; block && i < 4; i++) {
            const int k = r * 4 + i;
            char name[] = "L_Name_00"; name[8] = (char)('0' + i);
            if (const u64 p = pane(block, name)) place(p, k % 2 ? 163.f : -131.f, 72.f - step * (float)(k / 2), 0.64f), stf(p + 0x4c, std::min(0.74f, step / 150.f));
        }
    }
}
