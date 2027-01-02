// The Square online: the other players walk in our Square, and we in theirs (notes/ONLINE_SQUARE.md; the server's side is
// server/cmd/inksplash2-server/town.go). Off unless the player turns it on (live.h LV_TOWN).
//
// Nothing of the game draws another player in the Square, but it has 25 "fake" ones (NpcPlaza), dressed from the same record of a player
// (0x1a0 bytes) that the game has for us. They become the real ones here, one each ("puppets"): the game keeps drawing them, their name,
// their drawing and the menu of the A button, and this file moves them. Their squid is a model of the local player's, hung where the
// game hangs the phone or the drink they hold.
//
// Threads: the connection (converse), and the game's own, in the functions that the game calls for these characters (through their tables:
// nothing has to be translated again). Addresses: main 5.5.2, from 0x7100000000.
#include "hle.h"
#include "live.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>
extern "C" void guest_call(Ctx* c, u64 addr);
struct InksTls;   // hle_ssl.cpp
InksTls* inks_tls_open(const std::string& public_host, std::string* name_out);
int inks_tls_read(InksTls* t, void* buf, int n, int wait_ms);
bool inks_tls_write(InksTls* t, const std::string& s);
void inks_tls_close(InksTls* t);
std::string inks_account_token();   // hle_account.cpp

namespace {
constexpr u64 M = 0x7100000000ull;
constexpr int kSheet = 0x1a0, kMove = 14, kPlaces = 32;
double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
bool on() { return g_live[LV_TOWN] > 0; }
constexpr double kPi = 3.14159265358979323846;   // (M_PI is not there on Windows)
bool g_talk = getenv("INKSPLASH_TOWN_LOG") != nullptr;   // (everything that happens, in the log)

// ---------------------------------------------------------------- what goes over the network
// The animations of the local player in the Square. What is not in the list: the first one (or the first of the squid's)
const char* const kAnims[] = {"Wait", "Walk_Plaza", "Run_Plaza", "Jump00_St", "Jump00", "Jump00_Ed", "ToSquid", "ToHuman", "Sqd_Wait", "Sqd_Walk",
                              "Sqd_Jump_St", "Sqd_Jump", "Sqd_Jump_Ed", "Sqd_ToHuman", "Sqd_ToSquid"};
constexpr int kSquid = 8, kAnimCount = (int)(sizeof kAnims / sizeof *kAnims);
struct Move { double t = 0; float x = 0, y = 0, z = 0, yaw = 0, rate = 1; int anim = 0; bool squid = false; };
std::string pack(const Move& m, u32 ms) {
    auto pos = [](float v) { return (int16_t)std::lround(std::clamp(v, -800.f, 800.f) * 40); };
    const int16_t p[3] = {pos(m.x), pos(m.y), pos(m.z)};
    const u16 t = (u16)ms, yaw = (u16)(int)std::lround(m.yaw * (32768 / kPi));
    std::string s(kMove, '\0');
    memcpy(&s[0], &t, 2); memcpy(&s[2], p, 6); memcpy(&s[8], &yaw, 2);
    s[10] = (char)m.anim; s[11] = (char)(int)std::lround(std::clamp(m.rate, 0.f, 7.9f) * 32); s[12] = (char)(m.squid ? 1 : 0);
    return s;
}
Move unpack(const u8* b, u16* ms) {
    int16_t p[3]; u16 yaw; Move m;
    memcpy(ms, b, 2); memcpy(p, b + 2, 6); memcpy(&yaw, b + 8, 2);
    m.x = p[0] / 40.f; m.y = p[1] / 40.f; m.z = p[2] / 40.f; m.yaw = (float)((int16_t)yaw * (kPi / 32768));
    m.squid = b[12] & 1; m.anim = b[10] < kAnimCount ? b[10] : 0; m.rate = b[11] / 32.f;
    return m;
}
struct Peer {
    bool here = false; int rev = 0; u8 sheet[kSheet];        // rev: counts the changes of the sheet
    std::deque<Move> way; u16 ms = 0; double clock = 0, late = 0;   // clock: the sender's, in seconds; late: ours minus theirs
    u64 id() const { u64 v; memcpy(&v, sheet + 0x138, 8); return v; }
    u64 key() const { u64 v; memcpy(&v, sheet + 0x140, 8); return v; }
    void add(const u8* b, bool first) {
        u16 t; Move m = unpack(b, &t); const double now = now_s();
        if (first || way.empty()) { way.clear(); clock = 0; late = now; }
        else { clock += (u16)(t - ms) / 1000.0; if (now - late - clock > 30) late = now - clock; }   // (the 16 bits went round while nothing moved)
        ms = t; m.t = clock;
        late = std::min(late + 0.001, now - clock);
        if (!way.empty() && m.t - way.back().t > 0.3) { Move still = way.back(); still.t = m.t - 0.1; way.push_back(still); }
        way.push_back(m);
        while (way.size() > 60) way.pop_front();
    }
};
std::mutex g_mu;                                             // everything from here to g_town
Peer g_peers[kPlaces];
std::atomic<int> g_me{-1};                                   // our place in the town, -1: in none
std::string g_sheet; int g_sheet_rev = 0;                    // ours
Move g_mine; bool g_mine_ok = false;
std::atomic<double> g_tick{-100};                            // the last time the Square was calculated: later than that, we are elsewhere

void received(const std::string& m) {
    const u8* b = (const u8*)m.data(); const size_t n = m.size();
    if (!n) return;
    std::lock_guard<std::mutex> l(g_mu);
    if (b[0] == 'W' && n >= 4) {
        for (auto& p : g_peers) p.here = false;
        g_me = (int)b[2];
        printf("[town] in a town of %d, place %d\n", b[3], b[2]);
    } else if (b[0] == 'P' && n == 2 + kSheet + kMove && b[1] < kPlaces) {
        Peer& p = g_peers[b[1]];
        if (!p.here || memcmp(p.sheet, b + 2, kSheet)) { memcpy(p.sheet, b + 2, kSheet); p.rev++; }
        p.add(b + 2 + kSheet, !p.here);
        p.here = true;
        if (g_talk) printf("[town] place %d: here (sheet %d)\n", b[1], p.rev);
    } else if (b[0] == 'Q' && n >= 2 && b[1] < kPlaces) {
        g_peers[b[1]].here = false;
        if (g_talk) printf("[town] place %d: gone\n", b[1]);
    } else if (b[0] == 'T')
        for (size_t i = 1; i + 1 + kMove <= n; i += 1 + kMove)
            if (b[i] < kPlaces && g_peers[b[i]].here) g_peers[b[i]].add(b + i + 1, false);
}

// ---------------------------------------------------------------- the connection
u32 characters() { const u64 cls = ld64(0x7102d2b698ull); return cls ? ld32(cls + 0x40) : 0; }   // how many fake players there are: none outside the Square
std::mt19937& dice() { static std::mt19937 r{std::random_device{}()}; return r; }   // (this thread only)
bool send_frame(InksTls* t, int op, const std::string& s) {
    std::string f(1, (char)(0x80 | op));
    if (s.size() < 126) f += (char)(0x80 | s.size());
    else { f += (char)(0x80 | 126); f += (char)(s.size() >> 8); f += (char)s.size(); }
    const u32 m = dice()();
    const char k[4] = {(char)m, (char)(m >> 8), (char)(m >> 16), (char)(m >> 24)};
    f.append(k, 4);
    for (size_t i = 0; i < s.size(); i++) f += (char)(s[i] ^ k[i & 3]);
    return inks_tls_write(t, f);
}
// One connection, from its start to its end. Returns the HTTP status when it was refused, 0 no server, 101 it worked
int converse() {
    const std::string token = inks_account_token();
    if (token.empty()) return 401;
    std::string name, in, key, whole;
    InksTls* t = inks_tls_open("", &name);
    if (!t) return 0;
    for (int i = 0; i < 22; i++) key += "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"[dice()() & 63];
    key[21] = "AQgw"[dice()() & 3];
    char b[16384];
    bool ok = inks_tls_write(t, "GET /api/town HTTP/1.1\r\nHost: " + name + "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: " +
                                key + "==\r\nAuthorization: Bearer " + token + "\r\nUser-Agent: Inksplash2\r\n\r\n");
    size_t e = std::string::npos;
    for (double until = now_s() + 15; ok && now_s() < until && (e = in.find("\r\n\r\n")) == std::string::npos;) {
        const int n = inks_tls_read(t, b, sizeof b, 500);
        if (n < 0 || in.size() > 65536) ok = false; else in.append(b, (size_t)n);
    }
    const int status = e == std::string::npos || in.compare(0, 5, "HTTP/") ? 0 : atoi(in.c_str() + in.find(' ') + 1);
    if (status != 101) { inks_tls_close(t); return status; }
    printf("[town] connected\n");
    in.erase(0, e + 4);
    double heard = now_s(), said = 0, asked = 0;
    bool here = false; int rev = -1; std::string last;
    while (ok && on()) {
        const double now = now_s();
        const double quiet = now - g_tick;                           // the X menu stops the Square: still there, standing. Its characters are gone with it in a shop
        const bool there = quiet < 1.5 || (here && characters() >= 12);
        std::string sheet, move; int r = 0;
        {
            std::lock_guard<std::mutex> l(g_mu);
            r = g_sheet_rev;
            if (there && r && r != rev) sheet = "S" + g_sheet;
            if (quiet > 0.3) { g_mine.anim = g_mine.squid ? kSquid : 0; g_mine.rate = 1; g_mine.t = now; }
            if (there && g_mine_ok) move = pack(g_mine, (u32)(u64)(g_mine.t * 1000));
            if (!there) for (auto& p : g_peers) p.here = false;
        }
        if (ok && !sheet.empty()) { ok = send_frame(t, 2, sheet); rev = r; }
        // 15 times a second at most, and nothing while we stand still
        if (ok && !move.empty() && rev > 0 && now - said > 0.06 && (!here || move.compare(2, kMove - 2, last, 2, kMove - 2))) { ok = send_frame(t, 2, "M" + move); last = move; said = now; }
        if (ok && there != here && (!there || (rev > 0 && !last.empty()))) { here = there; asked = here ? now : 0; ok = send_frame(t, 2, std::string("A") + (char)(here ? 1 : 0)); }
        if (asked && g_me >= 0) asked = 0;
        if (asked && now - asked > 10) { inks_tls_close(t); return 404; }   // (a server from before the towns takes this for a match)
        if (!ok) break;
        const int n = inks_tls_read(t, b, sizeof b, here ? 15 : 250);
        if (n < 0 || now_s() - heard > 75) break;                    // (the server says something every 25 s)
        if (!n) continue;
        heard = now_s();
        in.append(b, (size_t)n);
        while (in.size() >= 2) {
            const u8 f = (u8)in[0], l = (u8)in[1];
            size_t len = l & 127, at = 2;
            if (len == 126) { if (in.size() < 4) break; len = (size_t)(u8)in[2] << 8 | (u8)in[3]; at = 4; }
            if ((l & 128) || (l & 127) == 127 || whole.size() + len > 65536) { ok = false; break; }   // (never that long)
            if (in.size() < at + len) break;
            const std::string body = in.substr(at, len);
            in.erase(0, at + len);
            const int op = f & 15;
            if (op == 8) { ok = false; break; }
            if (op == 9) { if (!(ok = send_frame(t, 10, body.substr(0, 125)))) break; continue; }
            if (op > 2) continue;
            if (op) whole.clear();
            whole += body;
            if (f & 128) { received(whole); whole.clear(); }
        }
    }
    inks_tls_close(t);
    return 101;
}
void connection() {
    double wait = 2; int refused = -1;
    for (;;) {
        while (!on() || now_s() - g_tick > 1) std::this_thread::sleep_for(std::chrono::milliseconds(200));   // (the first time: from the Square)
        const double from = now_s();
        const int st = converse();
        {
            std::lock_guard<std::mutex> l(g_mu);
            for (auto& p : g_peers) p.here = false;
            g_me = -1;
        }
        if (st == 101) printf("[town] disconnected\n"); else if (st != refused) printf("[town] no town: answer %d\n", st);
        refused = st;
        if (st == 101 && now_s() - from > 60) wait = 2;
        else if (st >= 400) wait = std::max(wait, 60.0);             // (an older server, a sign-in that is over)
        for (double until = now_s() + wait + (dice()() % 1000) / 1000.0; now_s() < until && on();) std::this_thread::sleep_for(std::chrono::milliseconds(250));
        wait = std::min(wait * 2, 120.0);
    }
}

// ---------------------------------------------------------------- the game's side (its main thread only)
u64 call(Ctx* c, u64 off, u64 a0 = 0, u64 a1 = 0, u64 a2 = 0, u64 a3 = 0, u64 a4 = 0, u64 a5 = 0) {
    c->x[0] = a0; c->x[1] = a1; c->x[2] = a2; c->x[3] = a3; c->x[4] = a4; c->x[5] = a5;
    guest_call(c, M + off); return c->x[0];
}
u64 callf(Ctx* c, u64 off, float f, u64 a0) { c->v[0].d[0] = c->v[0].d[1] = 0; c->v[0].f[0] = f; return call(c, off, a0); }
u64 vcall(Ctx* c, u64 obj, u64 slot) { c->x[0] = obj; guest_call(c, ld64(ld64(obj) + slot)); return c->x[0]; }
float ldf(u64 a) { const u32 v = ld32(a); float f; memcpy(&f, &v, 4); return f; }
void stf(u64 a, float f) { u32 v; memcpy(&v, &f, 4); st32(a, v); }
u64 guest(const void* p) { return (u64)(uintptr_t)p; }
struct Str {   // a name as the game passes them (sead::SafeString)
    u64 o[2];
    explicit Str(const char* t) { o[0] = ld64(0x7102cfce28ull) + 0x10; o[1] = guest(t); }
    operator u64() const { return guest(o); }
};

// The fake players of the Square
std::vector<u64> npcs() {
    std::vector<u64> r; const u64 cls = ld64(0x7102d2b698ull);
    if (!cls || (int)ld32(cls + 0x40) <= 0) return r;
    for (u64 n = ld64(cls + 0x38); n && n != cls + 0x30 && r.size() < 64; n = ld64(ld64(n + 0x10) + 0x2d0)) r.push_back(ld64(n + 0x10));
    return r;
}
// One that is ours now
struct Puppet {
    u64 npc; int place, rev;                 // place: whose it is, -1: nobody's (hidden)
    u64 squid, ctl; bool octo;               // the squid's model and what plays its animations
    int setup; bool squid_now; int anim;     // rev: of the sheet it wears, 0 or less: still its own
    Move at;
    float turned = 0;
    std::vector<u64> old; u64 old_body = 0;  // what it wore before, hidden once it has the rest on
};
std::vector<Puppet> g_pup;
Puppet* puppet(u64 npc) { for (auto& p : g_pup) if (p.npc == npc) return &p; return nullptr; }
constexpr u32 kMark = 0x6e776f54;            // in the unused end of the name of a puppet's sheet: gone when the Square is loaded again
bool talking(u64 npc) { return ld32(npc + 0x8b0) == 3; }

const char* anim_name(u64 skel, u32 id) {    // (as the game finds it: 0xf47f78)
    const u32 n = id >> 16;
    if (id >= 0xffff0000u || (id & 0xffff) == 0xffff || n >= ld32(skel + 0x60)) return nullptr;
    const u64 e = ld64(ld64(ld64(skel + 0x68) + 0x28ull * n));
    return e ? (const char*)(uintptr_t)(ld64(e + 0x10) + 2) : nullptr;
}
int anim_code(const char* s, int other) { for (int i = 0; s && i < kAnimCount; i++) if (!strcmp(s, kAnims[i])) return i; return other; }

// What the others must know of us
void look_at_me() {
    static std::string had; static double since, frame_at; static float frame; static int was;
    const double now = now_s();
    const u64 own = ld64(ld64(0x7102cfcf88ull)), list = own ? ld64(own + 0x38) : 0, sh = list ? ld64(list + 8) : 0;
    const u64 pm = ld64(ld64(0x7102cfd910ull)) ? ld64(ld64(ld64(0x7102cfd910ull)) + 0x3c0) : 0;
    const u64 all = pm ? ld64(pm + 0x638) : 0; const int k = pm ? (int)ld32(pm + 0x5c8) : -1;
    const u64 me = all && k >= 0 && k < 16 ? ld64(all + 8 * (u64)k) : 0;
    const u64 body = me ? ld64(me + 0x338) : 0, models = me ? ld64(me + 0x2f8) : 0, squid = models ? ld64(models + 8) : 0;
    if (!sh || !body || !ld32(sh)) return;
    Move m; const u64 mtx = body + 0x58;
    m.x = ldf(mtx + 12); m.y = ldf(mtx + 28); m.z = ldf(mtx + 44); m.yaw = atan2f(ldf(mtx + 8), ldf(mtx + 40));
    if (!std::isfinite(m.x + m.y + m.z + m.yaw)) return;
    const u64 parts = ld64(body + 0x30), part = ld32(body + 0x28) && parts ? ld64(parts) : 0;
    m.squid = part && !(ld16(part + 0xc) & 1) && squid;
    const u64 sk = ld64((m.squid ? squid : body) + 0xd0), tracks = sk ? ld64(sk + 0x48) : 0;
    u64 best = 0; float w = 0;
    for (u64 i = 0; tracks && i < std::min<u64>(ld32(sk + 0x40), 2); i++) {
        const u64 t = tracks + 0xa8 * i; const u32 id = ld32(t);
        if (id < 0xffff0000u && (id & 0xffff) != 0xffff && ldf(t + 0x10) > w) { w = ldf(t + 0x10); best = t; }
    }
    m.anim = m.squid ? kSquid : 0;
    if (best) m.anim = anim_code(anim_name(sk, ld32(best)), m.anim);
    const u64 fr = best ? ld64(best + 0x20) : 0;                     // its speed: how far it went since the last time
    static float rate = 1;
    if (fr) {
        const float f = ldf(fr), len = ldf(fr + 8); float d = f - frame;
        if (d < 0) d += len;
        const double steps = std::max(1.0, std::round((now - frame_at) * 30));
        if (m.anim != was) rate = 1; else if (d >= 0 && d < 8 * steps && steps < 5) rate += ((float)(d / steps) - rate) * 0.3f;
        frame = f; frame_at = now; was = m.anim;
    }
    m.rate = m.anim == 1 || m.anim == 2 || m.anim == kSquid + 1 ? std::round(rate * 8) / 8 : 1;
    std::string s((const char*)(uintptr_t)sh, kSheet);
    if (s != had) { had = s; since = now; }
    std::lock_guard<std::mutex> l(g_mu);
    if (s != g_sheet && now - since > 0.4) { g_sheet = s; g_sheet_rev++; if (g_talk) printf("[town] our sheet: %d\n", g_sheet_rev); }   // (not the steps in between)
    m.t = now; g_mine = m; g_mine_ok = true;
}

// Where a player is now: a little in the past, between two messages
Move where(Peer& p, double now) {
    if (p.way.empty()) return {};
    const double t = now - p.late - 0.2;
    while (p.way.size() > 2 && p.way[1].t <= t) p.way.pop_front();
    const Move &a = p.way[0], &b = p.way.size() > 1 ? p.way[1] : a;
    if (t <= a.t || &a == &b) return a;
    if (t >= b.t) return b;
    const float k = (float)((t - a.t) / (b.t - a.t)), dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
    if (dx * dx + dy * dy + dz * dz > 400) return b;                 // (moved by the game: not across the Square)
    Move m = a;
    m.x += dx * k; m.y += dy * k; m.z += dz * k;
    m.yaw += std::remainder(b.yaw - a.yaw, (float)(2 * kPi)) * k;
    return m;
}

u64 scene_heap(Ctx* c) { return call(c, 0x19f4314); }
bool room_left(Ctx* c) { const u64 h = scene_heap(c); return h && (long long)vcall(c, h, 0x78) > (64ll << 20); }   // (a new look costs 4 MB of it, back when the Square is left)

// The hair and the gear it wears: objects with a model each (+0x338), in 15 lists
std::vector<u64> parts_of(u64 npc) {
    std::vector<u64> r; const u64 m = ld64(npc + 0x5e0);
    for (u64 l = m + 0x4c0; m && l < m + 0x628; l += 0x18)
        for (u64 e = ld64(l + 8); e && e != l && r.size() < 64; e = ld64(e + 8)) r.push_back(ld64(e + 0x10));
    return r;
}
void hide_old(Ctx* c, Puppet& p) {
    const auto now = parts_of(p.npc);
    std::vector<u64> on;
    for (u64 o : now) on.push_back(ld64(o + 0x338));
    for (u64 m : p.old) if (m && std::find(on.begin(), on.end(), m) == on.end()) call(c, 0x17dea7c, m, 0, 0);
    if (p.old_body && p.old_body != ld64(p.npc + 0x338)) call(c, 0x17dea7c, p.old_body, 0, 0);
    p.old.clear(); p.old_body = 0;
}
// What does not exist in this game (a newer one's, or a made-up number) would stop it: their first hair, the first clothes of the game
void only_known(Ctx* c, u8* info) {
    const u64 tables = ld64(ld64(0x7102cfd4c0ull));
    auto at = [&](int o) -> s32& { return *(s32*)(info + o); };
    if (at(0x3c) < 0 || at(0x3c) > 3) at(0x3c) = 0;
    if (!call(c, 0x8a174, ld64(tables + 0x30), (u64)at(0x3c), (u64)(u32)at(0x40))) { static const int first[4] = {0, 2, 50, 51}; at(0x40) = first[at(0x3c)]; }
    for (int k = 0; k < 3; k++)
        if (!call(c, 0x997c, ld64(tables + 0x38), (u64)k, (u64)(u32)at(0x64 + 0x20 * k))) { static const int first[3] = {1, 2, 1}; at(0x64 + 0x20 * k) = first[k]; }
}
void dress(Ctx* c, Puppet& p, const Peer& who) {
    alignas(16) u8 info[kSheet];
    p.old.clear(); for (u64 o : parts_of(p.npc)) p.old.push_back(ld64(o + 0x338));
    p.old_body = ld64(p.npc + 0x338);
    memcpy(info, who.sheet, kSheet);
    memcpy(info + 0x30, &kMark, 4);
    only_known(c, info);
    u64 post = 0;
    if (const u64 got = ld64(0x7102cfeac0ull); got && ld64(got) && who.key())   // their drawing, when the Square has it
        for (int l = 0; l < 3 && !post; l++) post = call(c, 0xcf754, ld64(got), (u64)l, who.key());
    if (ld32(p.npc + 0x8b0) != 1) call(c, 0x19f8578, p.npc + 0x8a0, 1);          // standing, nowhere to go or to sit
    st32(p.npc + 0xa10, 0); st64(p.npc + 0xac8, 0); st64(p.npc + 0xac0, 0);
    st32(p.npc + 0xad4, post ? 2 : 0); st64(p.npc + 0xad8, post);
    if (const u64 snd = ld64(p.npc + 0x7e0)) call(c, 0x1991e3c, snd);   // (its sounds and effects, as 0xf426b4: the game only frees the last ones, and would crash at the next loading)
    call(c, 0xf42ce8, p.npc, guest(info));
    const u64 h = scene_heap(c);
    st64(p.npc + 0x5e0, call(c, 0xdc870, p.npc, h));                 // (what holds the gear: with the same one, what it already has stays on the old body)
    call(c, 0xf42e7c, p.npc, h, h);
    p.setup = 1; p.rev = who.rev; p.anim = -1;
    if (g_talk) printf("[town] place %d is character %llx%s, %lld MB left\n", p.place, (unsigned long long)p.npc, post ? " (drawing)" : "", (long long)vcall(c, h, 0x78) >> 20);
}
// Which character becomes this player: the one that already is (the game knew them from a match or their drawing), one that nobody
// uses any more, one that walks around, then the others. Not those who hold something
Puppet* take(const Peer& who, const std::vector<u64>& all) {
    auto same = [&](u64 n) { const u64 i = n + 0x5e8; return (who.id() && ld64(i + 0x138) == who.id()) || (who.key() && ld64(i + 0x140) == who.key()); };
    Puppet* best = nullptr;
    for (auto& p : g_pup) if (p.place < 0 && !talking(p.npc) && ld64(p.npc + 0xae8) == p.squid && (!best || same(p.npc))) best = &p;
    if (best && same(best->npc)) return best;
    u64 pick = 0; int score = 0;
    for (u64 n : all) {
        if (puppet(n) || talking(n) || ld64(n + 0xae8)) continue;
        const int s = same(n) ? 4 : best ? 0 : ld32(n + 0xa10) ? 1 : ld32(n + 0xad4) == 4 ? 3 : 2;
        if (s > score) { score = s; pick = n; }
    }
    if (!pick) return best;
    g_pup.push_back({pick, -1, -1, 0, 0, false, 0, false, -1, {}, 0, {}, 0});
    return &g_pup.back();
}
// The squid (or the octopus) of a puppet, made like the phone that some of them hold (0xf47170), and drawn where that is (+0xaf0)
void make_squid(Ctx* c, Puppet& p) {
    const bool octo = ld32(p.npc + 0x5e8 + 0x3c) >= 2; const u64 body = ld64(p.npc + 0x330);
    if (!p.squid || p.octo != octo) {
        if (p.squid) call(c, 0x17dea7c, p.squid, 0, 0);
        const u64 heaps = ld64(ld64(0x7102cfe100ull)), was = call(c, 0x171fac0, heaps, scene_heap(c));
        alignas(16) u64 res[2] = {}, moves[2] = {}; alignas(16) u32 opt[8] = {}, room[4] = {};
        Str name(octo ? "Player_Octopus" : "Player_Squid"), anims(octo ? "Player_Octopus_anim" : "Player_Squid_anim");
        call(c, 0x196ea8c, guest(res), name); call(c, 0x196ea8c, guest(moves), anims);
        call(c, 0x17dd4e4, guest(opt)); opt[1] = ld32(ld64(0x7102cff7d8ull)); ((u8*)opt)[0x18] = ld8(ld64(0x7102cff7e0ull));
        call(c, 0x17e0988, guest(room)); room[1] = 6;
        c->x[6] = 1; c->x[7] = 0;
        p.squid = call(c, 0x10efc8, ld32(p.npc + 0x328), name, guest(res), guest(moves), guest(opt), guest(room)); p.octo = octo;
        call(c, 0x17ddeec, p.squid, ld64(ld64(ld64(ld64(0x7102cfd910ull)) + 0x448) + 0x30));   // (among what is drawn: 0x135b588)
        p.ctl = call(c, 0x170626c, 0x38);
        call(c, 0x5c26e8, p.ctl, body, ~0ull, 0);
        call(c, 0x5c2808, p.ctl, p.squid);
        call(c, 0x75f6c, p.ctl, body, ld64(p.npc + 0x38) != 0, 0);
        call(c, 0x171fac0, heaps, was);
    }
    call(c, 0x110ae8, p.squid, p.npc + 0x5e8 + 0xcc);                    // (its ink)
    st64(p.npc + 0xae8, p.squid); st64(p.npc + 0xaf0, p.squid); st32(p.npc + 0xae0, ~0u);
}
void people(Ctx* c, u64 mgr) {
    const auto all = npcs();
    std::erase_if(g_pup, [&](const Puppet& p) { return std::find(all.begin(), all.end(), p.npc) == all.end() || ld32(p.npc + 0x5e8 + 0x30) != kMark; });
    if (all.size() < 12 || ld32(mgr + 0x8b04) != 8) return;               // (the game dresses them all itself first, in several steps: 0xf40094)
    for (u64 n : all) if (!puppet(n) && ld32(n + 0x7d0) != 4) return;    // (the Square is not ready)
    for (auto& p : g_pup) if (p.setup) {
        call(c, 0xf42868, p.npc);
        if (!(call(c, 0xf427d8, p.npc) & 1)) { p.setup++; return; }      // (one at a time)
        p.setup = 0; hide_old(c, p); make_squid(c, p);
    }
    std::lock_guard<std::mutex> l(g_mu);
    for (auto& p : g_pup) if (p.place >= 0 && !g_peers[p.place].here && !talking(p.npc)) p.place = -1;   // (in the menu of who leaves: until it is closed)
    for (int i = 0; i < kPlaces; i++) {
        Peer& w = g_peers[i];
        if (!w.here) continue;
        Puppet* p = nullptr;
        for (auto& q : g_pup) if (q.place == i) p = &q;
        if (p && (p->rev == w.rev || talking(p->npc))) continue;         // (the menu shows what they wore: the new clothes when it is closed)
        if (!p) { if (!(p = take(w, all))) continue; p->place = i; }
        else if (!room_left(c)) { p->rev = w.rev; continue; }
        if (p->rev <= 0 || memcmp((void*)(uintptr_t)(p->npc + 0x5e8 + 0x34), w.sheet + 0x34, kSheet - 0x34)
            || memcmp((void*)(uintptr_t)(p->npc + 0x5e8), w.sheet, 0x30)) dress(c, *p, w);   // (not when they only come back from a shop)
        p->rev = w.rev;
        return;
    }
    for (u64 n : all) {                                                  // a fake player who is here for real: only one of them
        const u64 id = ld64(n + 0x5e8 + 0x138), key = ld64(n + 0x5e8 + 0x140);
        if ((!id && !key) || puppet(n) || talking(n)) continue;
        for (auto& w : g_peers) if (w.here && ((id && w.id() == id) || (key && w.key() == key))) {
            st32(n + 0x5e8 + 0x30, kMark); g_pup.push_back({n, -1, 0, 0, 0, false, 0, false, -1, {}, 0, {}, 0});
            if (g_talk) printf("[town] character %llx hidden: here for real\n", (unsigned long long)n);
            break;
        }
    }
}
// A puppet's place, pose and squid at each picture
void drive(Ctx* c, Puppet& p) {
    const u64 npc = p.npc, ctl = ld64(npc + 0x4d8);
    if (p.place >= 0) {
        std::lock_guard<std::mutex> l(g_mu);
        if (g_peers[p.place].here) p.at = where(g_peers[p.place], now_s());
    }
    const bool gone = p.place < 0 || p.setup;
    stf(npc + 0x39c, p.at.x); stf(npc + 0x3a0, gone ? -900 : p.at.y); stf(npc + 0x3a4, p.at.z);
    // (looked at with the A button and standing: turned to us, like the fake ones; as soon as they move, their own way again)
    const u64 t = ld64(npc + 0x8f0); const bool still = talking(npc) && p.at.anim == 0 && !p.at.squid;
    p.turned = std::clamp(p.turned + (still ? 0.1f : -0.2f), 0.f, 1.f);
    const float to = atan2f(ldf(t + 0x18c + 24), ldf(t + 0x18c + 32)), yaw = p.turned > 0 ? p.at.yaw + std::remainder(to - p.at.yaw, (float)(2 * kPi)) * p.turned : p.at.yaw;
    const float cy = cosf(yaw), sy = sinf(yaw), r[9] = {cy, 0, -sy, 0, 1, 0, sy, 0, cy};
    for (int i = 0; i < 9; i++) stf(npc + 0x378 + 4 * (u64)i, r[i]);
    st32(npc + 0x580, 0); st32(npc + 0x584, 0); st32(npc + 0x588, 0);   // (no speed of its own: neither its walk nor a fall that goes on)
    if (const u64 body = ld64(npc + 0x5c0)) { call(c, 0x5e5aa0, body, 0); stf(npc + 0xad0, 1); }   // (nobody pushes us around, nor stands in a door: 0xf47704 would give it back)
    if (gone || ld32(npc + 0x7d0) != 4 || !ctl) return;
    p.squid_now = p.at.squid && p.squid;
    const int a = p.at.squid && !p.squid ? 0 : p.at.anim;
    const u64 k = a >= kSquid ? p.ctl : ctl;
    if (!k) return;
    Str name(kAnims[a]);
    if (a != p.anim || !(call(c, 0x5c2908, k, name) & 1)) { call(c, 0x5c28bc, k, name, 4); p.anim = a; }
    callf(c, 0x5c28f8, p.at.rate, k);
}

GuestFn o_mgr, o_wait_in, o_wait, o_talk_in, o_talk, o_hit, o_show, o_leave;
void mgr(Ctx* __restrict c) {
    const u64 self = c->x[0];
    o_mgr(c);
    if (!on() && g_pup.empty()) return;
    static std::once_flag once; std::call_once(once, [] { std::thread(connection).detach(); });
    if (on() && characters() >= 12) { look_at_me(); g_tick = now_s(); }   // (a match has this manager too, with nobody in it: not the Square)
    people(c, self);
}
void wait_in(Ctx* __restrict c) { if (Puppet* p = puppet(c->x[0])) call(c, 0xf514b0, ld64(p->npc + 0x8f0)); else o_wait_in(c); }   // (their menu can be opened again)
void wait(Ctx* __restrict c) { if (Puppet* p = puppet(c->x[0])) drive(c, *p); else o_wait(c); }
// The menu of the A button. The game's own: the character turns to us and does not move until it is closed, and the camera looks at the place
// it was given at the start (the talkable's matrix, read at each picture). Here the place follows the player, who goes on walking
void talk_in(Ctx* __restrict c) { if (Puppet* p = puppet(c->x[0])) call(c, 0xf50fd8, ld64(p->npc + 0x8f0)); else o_talk_in(c); }
void talk(Ctx* __restrict c) {
    Puppet* p = puppet(c->x[0]);
    if (!p) { o_talk(c); return; }
    drive(c, *p);
    const u64 t = ld64(p->npc + 0x8f0);
    stf(t + 0x168, p->at.x); stf(t + 0x178, p->at.y); stf(t + 0x188, p->at.z);
}
void show(Ctx* __restrict c) {                                            // (s0: how solid, x0: who, w1: hidden)
    Puppet* p = puppet(c->x[0]); const float a = c->v[0].f[0]; const u64 hide = c->x[1] & 1;
    if (!p || !p->squid || p->setup) { o_show(c); return; }
    const u64 npc = p->npc; const bool sq = p->squid_now;
    c->x[1] = hide | sq; o_show(c);
    call(c, 0x17dea7c, ld64(npc + 0x338), !hide && !sq, 0);
    call(c, 0x17dea7c, p->squid, !hide && sq, 0);
    (void)a;
}
void leave(Ctx* __restrict c) {                                           // (the Square is left: the next ones will often be at the same addresses)
    const u64 npc = c->x[0];
    if (std::erase_if(g_pup, [&](const Puppet& p) { return p.npc == npc; }) && g_talk) printf("[town] character %llx is gone with the Square\n", (unsigned long long)npc);
    o_leave(c);
}
void hit(Ctx* __restrict c) { if (!puppet(c->x[0])) o_hit(c); }          // (bumped into: the fake ones jump aside)
bool swap(u64 off, GuestFn to, GuestFn& was) { was = g_ftab[off >> 2]; if (was) g_ftab[off >> 2] = to; else printf("[town] %llx not found\n", (unsigned long long)off); return was; }
}   // namespace
void town_install() {
    swap(0xf3feb4, mgr, o_mgr); swap(0xf47c28, wait_in, o_wait_in); swap(0xf47f78, wait, o_wait);
    swap(0xf48198, talk_in, o_talk_in); swap(0xf48234, talk, o_talk); swap(0xf482f0, hit, o_hit); swap(0xf48524, show, o_show); swap(0xf426b4, leave, o_leave);
}
