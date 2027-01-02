// The Square online: the other players walk in our Square, and we in theirs (notes/ONLINE_SQUARE.md; the server's side is
// server/cmd/inksplash2-server/town.go). On unless the player turns it off (live.h LV_TOWN).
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
#include <utility>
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
// (the numbers are what goes over the network: only add at the end)
const char* const kAnims[] = {"Wait", "Walk_Plaza", "Run_Plaza", "Jump00_St", "Jump00", "Jump00_Ed", "ToSquid", "ToHuman", "Sqd_Wait", "Sqd_Walk",
                              "Sqd_Jump_St", "Sqd_Jump", "Sqd_Jump_Ed", "Sqd_ToHuman", "Sqd_ToSquid",
                              "Jump01_St", "Jump01", "Jump01_Ed", "Jump02_St", "Jump02", "Jump02_Ed", "Run", "Walk", "Wait_Nrml", "SlipSlope", "Exit_ToHuman",
                              "Exit_ToHuman_First", "Jet00", "Jet_Ed", "Jet00_ToHuman", "Sqd_Dive", "Sqd_JumpRoll", "Sqd_Exit_ToHuman", "Sqd_Jet_St", "Sqd_Jet",
                              "Sqd_Jet_Ed", "Sqd_Jet_ToHuman", "Sqd_WaitStandby", "Sqd_ToHumanStandby", "Sqd_Surprise"};
constexpr int kSquid = 8, kAnimCount = (int)(sizeof kAnims / sizeof *kAnims);
bool squid_anim(int a) { return !strncmp(kAnims[a], "Sqd_", 4); }
// In how many pictures the local player goes from one animation to the other. (The fake players take 20: what they never do in a hurry)
float blend(int was, int a) {
    if (a == 6 || a == 7 || squid_anim(a) || was < 0 || squid_anim(was)) return 0;
    if (!strncmp(kAnims[a], "Jump", 4)) return 2;
    return !strncmp(kAnims[was], "Jump", 4) ? 6 : 9;
}
bool steps(int a) { return !strncmp(kAnims[a], "Walk", 4) || !strncmp(kAnims[a], "Run", 3) || a == kSquid + 1; }   // (played as fast as they go)
struct Move { double t = 0; float x = 0, y = 0, z = 0, yaw = 0, rate = 1; int anim = 0; bool squid = false, half = false; };   // half: the shape of ink between the two
std::string pack(const Move& m) {
    auto pos = [](float v) { return (int16_t)std::lround(std::clamp(v, -800.f, 800.f) * 40); };
    const int16_t p[3] = {pos(m.x), pos(m.y), pos(m.z)};
    const u64 when = (u64)(m.t * 256000); const u16 t = (u16)(when >> 8), yaw = (u16)(int)std::lround(m.yaw * (32768 / kPi));
    std::string s(kMove, '\0');
    memcpy(&s[0], &t, 2); memcpy(&s[2], p, 6); memcpy(&s[8], &yaw, 2);
    s[10] = (char)m.anim; s[11] = (char)(int)std::lround(std::clamp(m.rate, 0.f, 7.9f) * 32); s[12] = (char)((m.squid ? 1 : 0) | (m.half ? 2 : 0)); s[13] = (char)when;
    return s;
}
Move unpack(const u8* b, u32* when) {
    int16_t p[3]; u16 yaw; Move m;
    u16 ms; memcpy(&ms, b, 2); *when = (u32)ms << 8 | b[13]; memcpy(p, b + 2, 6); memcpy(&yaw, b + 8, 2);
    m.x = p[0] / 40.f; m.y = p[1] / 40.f; m.z = p[2] / 40.f; m.yaw = (float)((int16_t)yaw * (kPi / 32768));
    m.squid = b[12] & 1; m.half = b[12] & 2; m.anim = b[10] < kAnimCount ? b[10] : 0; m.rate = b[11] / 32.f;
    return m;
}
struct Peer {
    bool here = false; int rev = 0; u8 sheet[kSheet];        // rev: counts the changes of the sheet
    std::deque<Move> way; u32 when = 0; double clock = 0;    // clock: the sender's, in seconds
    // What is shown is `lag` behind what we could know at best (ours minus the sender's clock). It follows the connection: as much as the
    // longest wait for news of the last seconds, no more, and it changes too slowly to be seen
    double lag = 0, best = 0; std::deque<std::pair<double, double>> waits;
    Move shown; float off[3] = {}; double shown_at = 0; bool dry = false, halted = false;   // halted: it said that it stopped
    u64 id() const { u64 v; memcpy(&v, sheet + 0x138, 8); return v; }
    u64 key() const { u64 v; memcpy(&v, sheet + 0x140, 8); return v; }
    static bool same(const Move& a, const Move& b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.yaw == b.yaw && a.anim == b.anim && a.squid == b.squid && a.half == b.half; }
    void add(const u8* b, bool first, double now) {
        u32 t; Move m = unpack(b, &t);
        if (first || way.empty()) { way.clear(); waits.clear(); clock = 0; best = now; lag = now + 0.15; shown_at = 0; dry = halted = false; }
        else {
            const double step = ((t - when) & 0xffffff) / 256000.0, turn = 65.536;
            if (step > turn - 5) { Move& e = way.back(); m.t = e.t; if (!same(m, e)) e = m; return; }   // (dated just before the last one: not a whole turn later)
            clock += step + turn * std::max(0.0, std::round((now - best - clock - step) / turn));   // (the count goes round while nothing moves)
        }
        when = t; m.t = clock; best = std::min(best + 0.00005, now - clock);
        if (!way.empty() && m.t <= way.back().t) { if (!same(m, way.back())) { m.t = way.back().t; way.back() = m; } return; }
        if (!way.empty()) {
            const double gap = m.t - way.back().t;
            if (gap > (halted ? 0.06 : 0.5)) { Move still = way.back(); still.t = m.t - 0.034; way.push_back(still); }   // (it says nothing while it stands still)
            else if (!halted) waits.push_back({now, now - way.back().t});
            halted = same(m, way.back()) && m.anim != 1 && m.anim != 2;
        }
        while (!waits.empty() && now - waits.front().first > 8) waits.pop_front();
        way.push_back(m);
        while (way.size() > 120) way.pop_front();
    }
    double wanted() const { double w = best + 0.10; for (auto& x : waits) w = std::max(w, x.second + 0.02); return std::min(w, best + 0.6); }
};
std::mutex g_mu;                                             // everything from here to g_town
Peer g_peers[kPlaces];
std::atomic<int> g_me{-1};                                   // our place in the town, -1: in none
std::string g_sheet; int g_sheet_rev = 0;                    // ours
Move g_mine; bool g_mine_ok = false; std::deque<Move> g_said;   // g_said: what we did and did not send yet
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
        p.add(b + 2 + kSheet, !p.here, now_s());
        p.here = true;
        if (g_talk) printf("[town] place %d: here (sheet %d)\n", b[1], p.rev);
    } else if (b[0] == 'Q' && n >= 2 && b[1] < kPlaces) {
        g_peers[b[1]].here = false;
        if (g_talk) printf("[town] place %d: gone\n", b[1]);
    } else if (b[0] == 'T') {
        const double now = now_s();
        for (size_t i = 1; i + 1 + kMove <= n; i += 1 + kMove)
            if (b[i] < kPlaces && g_peers[b[i]].here) g_peers[b[i]].add(b + i + 1, false, now);
    }
}

// ---------------------------------------------------------------- the connection
u32 characters() { const u64 cls = ld64(0x7102d2b698ull); return cls ? ld32(cls + 0x40) : 0; }   // how many fake players there are: none outside the Square
std::mt19937& dice() { static std::mt19937 r{std::random_device{}()}; return r; }   // (this thread only)
void frames(const std::string& s, std::string& out, int op = 2) {
    std::string f(1, (char)(0x80 | op));
    if (s.size() < 126) f += (char)(0x80 | s.size());
    else { f += (char)(0x80 | 126); f += (char)(s.size() >> 8); f += (char)s.size(); }
    const u32 m = dice()();
    const char k[4] = {(char)m, (char)(m >> 8), (char)(m >> 16), (char)(m >> 24)};
    f.append(k, 4);
    for (size_t i = 0; i < s.size(); i++) f += (char)(s[i] ^ k[i & 3]);
    out += f;
}
bool send_frame(InksTls* t, int op, const std::string& s) { std::string f; frames(s, f, op); return inks_tls_write(t, f); }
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
    bool here = false; int rev = -1; std::string last, out;
    while (ok && on()) {
        const double now = now_s();
        const double quiet = now - g_tick;                           // the X menu stops the Square: still there, standing. Its characters are gone with it in a shop
        const bool there = quiet < 1.5 || (here && characters() >= 12);
        std::string sheet; int r = 0; std::deque<Move> said_now;
        {
            std::lock_guard<std::mutex> l(g_mu);
            r = g_sheet_rev;
            if (there && r && r != rev) sheet = "S" + g_sheet;
            if (quiet > 0.3 && g_mine_ok && g_mine.anim != (g_mine.squid ? kSquid : 0)) { g_mine.half = false; g_mine.anim = g_mine.squid ? kSquid : 0; g_mine.rate = 1; g_mine.t = std::max(now, g_mine.t); g_said.push_back(g_mine); }
            if (there && !here && g_mine_ok && last.empty()) said_now.push_back(g_mine);
            else if (there && now - said > 0.045) said_now.swap(g_said);
            if (!there) for (auto& p : g_peers) p.here = false;
        }
        if (ok && !sheet.empty()) { ok = send_frame(t, 2, sheet); rev = r; }
        // 20 times a second at most, with everything done since; nothing while we stand still
        if (ok && rev > 0 && !said_now.empty()) { for (auto& m : said_now) frames(last = "M" + pack(m), out); ok = inks_tls_write(t, out); out.clear(); said = now; }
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
    u64 half = 0, half_body = 0; int kind = -1; std::vector<std::pair<u32, u32>> joints;   // the shape of ink between the two, and which joints follow the body's
    int setup = 0; bool squid_now = false, half_now = false; int anim = -1;     // rev: of the sheet it wears, 0 or less: still its own
    Move at;
    float turned = 0; double stood = 0;      // stood: since when it stands still
    std::vector<u64> old; u64 old_body = 0;  // what it wore before, hidden once it has the rest on
};
std::vector<Puppet> g_pup;
Puppet* puppet(u64 npc) { for (auto& p : g_pup) if (p.npc == npc) return &p; return nullptr; }
constexpr u32 kMark = 0x6e776f54, kMarkAt = 4;   // in a puppet's sheet, where nothing is ever: gone when the Square is loaded again
bool talking(u64 npc) { return ld32(npc + 0x8b0) == 3; }

const char* anim_name(u64 skel, u32 id) {    // (as the game finds it: 0xf47f78)
    const u32 n = id >> 16;
    if (id >= 0xffff0000u || (id & 0xffff) == 0xffff || n >= ld32(skel + 0x60)) return nullptr;
    const u64 e = ld64(ld64(ld64(skel + 0x68) + 0x28ull * n));
    return e ? (const char*)(uintptr_t)(ld64(e + 0x10) + 2) : nullptr;
}
int anim_code(const char* s, int other) {
    for (int i = 0; s && i < kAnimCount; i++) if (!strcmp(s, kAnims[i])) return i;
    if (!s || strncmp(s, "Jump", 4) || other < 0) return other;
    return strstr(s, "_St") ? 3 : strstr(s, "_Ed") ? 5 : 4;          // (another jump: the plain one, not somebody who stands in the air)
}

// The animation that counts most in a model: its name and where it is
struct Play { const char* name = nullptr; u64 frame = 0; float weight = 0; u32 id = 0; };
Play playing(u64 model) {
    const u64 sk = model ? ld64(model + 0xd0) : 0, tracks = sk ? ld64(sk + 0x48) : 0; Play p;
    for (u64 i = 0; tracks && i < std::min<u64>(ld32(sk + 0x40), 2); i++) {
        const u64 t = tracks + 0xa8 * i; const u32 id = ld32(t);
        if (id < 0xffff0000u && (id & 0xffff) != 0xffff && ldf(t + 0x10) > p.weight) p = {anim_name(sk, id), ld64(t + 0x20), ldf(t + 0x10), id};
    }
    return p;
}
FILE* g_trace = [] { const char* f = getenv("INKSPLASH_TOWN_TRACE"); return f ? fopen(f, "w") : nullptr; }();   // (tests: every picture, what we do and what the others are shown doing)
void trace(const char* who, double t, float x, float y, float z, float yaw, u64 model, int form, int more) {
    const Play p = playing(model);
    fprintf(g_trace, "%s %.4f %.3f %.3f %.3f %.3f %s %.2f %d %d\n", who, t, x, y, z, yaw, p.name ? p.name : "-", p.frame ? ldf(p.frame) : 0, form, more);
}

// The time of the picture. The game calculates 60 times a second but not at regular times (12 ms, then 20): steps of its own clock, slowly
// brought back to ours, or whoever runs would be seen running by jerks
double g_now = 0;
void next_picture() {
    static double step = 1 / 60.0, before = 0; const double real = now_s();
    step += (std::clamp(real - before, 0.004, 0.1) - step) * 0.02; before = real;
    g_now += step;
    const double off = real - g_now;
    if (fabs(off) > 0.15) g_now = real; else g_now += off * 0.04;
}

// What the others must know of us
void look_at_me() {
    static std::string had; static double since; static float frame; static int was;
    const double now = g_now;
    const u64 own = ld64(ld64(0x7102cfcf88ull)), list = own ? ld64(own + 0x38) : 0, sh = list ? ld64(list + 8) : 0;
    const u64 pm = ld64(ld64(0x7102cfd910ull)) ? ld64(ld64(ld64(0x7102cfd910ull)) + 0x3c0) : 0;
    const u64 all = pm ? ld64(pm + 0x638) : 0; const int k = pm ? (int)ld32(pm + 0x5c8) : -1;
    const u64 me = all && k >= 0 && k < 16 ? ld64(all + 8 * (u64)k) : 0;
    const u64 body = me ? ld64(me + 0x338) : 0, models = me ? ld64(me + 0x2f8) : 0, squid = models ? ld64(models + 8) : 0;
    if (!sh || !body || !ld32(sh)) return;
    Move m; const u64 mtx = body + 0x58;
    m.x = ldf(mtx + 12); m.y = ldf(mtx + 28); m.z = ldf(mtx + 44); m.yaw = atan2f(ldf(mtx + 8), ldf(mtx + 40));
    if (!std::isfinite(m.x + m.y + m.z + m.yaw)) return;
    auto visible = [](u64 model) { const u64 parts = ld32(model + 0x28) ? ld64(model + 0x30) : 0, part = parts ? ld64(parts) : 0; return part && (ld16(part + 0xc) & 1); };
    m.squid = squid && visible(squid); m.half = !m.squid && !visible(body);
    const Play now_on = playing(m.squid ? squid : body);
    if (g_trace) trace("me", now, m.x, m.y, m.z, m.yaw, m.squid ? squid : body, m.squid + 2 * m.half, 0);
    m.anim = anim_code(now_on.name, m.squid ? kSquid : 0);
    if (g_talk && now_on.name && anim_code(now_on.name, -1) < 0) { static std::string told; if (told != now_on.name) printf("[town] unknown animation: %s\n", (told = now_on.name).c_str()); }
    const u64 fr = now_on.frame;                     // its speed: how far it went since the last time
    static float rate = 1;
    if (fr) {
        const float f = ldf(fr), len = ldf(fr + 8); float d = f - frame;
        if (d < 0) d += len;
        static int seen; seen = m.anim != was ? 0 : seen + 1;
        if (!seen) rate = 1; else if (d >= 0 && d < 8) rate += (d - rate) * (seen == 1 ? 1 : 0.3f);
        frame = f; was = m.anim;
    }
    m.rate = steps(m.anim) ? std::round(rate * 8) / 8 : std::round(rate * 16) / 16;
    std::string s((const char*)(uintptr_t)sh, kSheet);
    if (s != had) { had = s; since = now; }
    std::lock_guard<std::mutex> l(g_mu);
    if (s != g_sheet && now - since > 0.4) { g_sheet = s; g_sheet_rev++; if (g_talk) printf("[town] our sheet: %d\n", g_sheet_rev); }   // (not the steps in between)
    // Said: every change of what we are doing, even for one picture, our place 30 times a second, and once more when we stop
    static Move told; static bool still = true;
    const bool other = !g_mine_ok || m.anim != told.anim || m.squid != told.squid || m.half != told.half, moved = !Peer::same(m, told) || m.rate != told.rate;
    m.t = now; g_mine = m; g_mine_ok = true;
    if (!other && now - told.t < 0.03) return;
    if (moved || !still) { g_said.push_back(m); told = m; still = !moved; }
    while (g_said.size() > 90) g_said.pop_front();
}

// Where a player is now: a little in the past, between two places known
Move where(Peer& p, double now) {
    if (p.way.empty()) return {};
    const double dt = p.shown_at ? std::clamp(now - p.shown_at, 0.0, 0.1) : 1, want = p.wanted();
    const bool idle = p.way.size() == 1 && !p.dry;                    // (nobody sees the clock move then)
    p.lag = idle || fabs(want - p.lag) > 1 ? want : p.lag + std::clamp(want - p.lag, -0.05 * dt, 0.15 * dt);
    const double t = now - p.lag;
    while (p.way.size() > 2 && p.way[1].t <= t) p.way.pop_front();
    if (p.way.size() == 2 && p.way[1].t <= t && (Peer::same(p.way[0], p.way[1]) || t - p.way[1].t > 0.5)) p.way.pop_front();
    const Move &a = p.way[0], &b = p.way.size() > 1 ? p.way[1] : a;
    Move m = a; const float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z; bool dry = false;
    const bool far = dx * dx + dy * dy + dz * dz > 400;               // (moved by the game: not across the Square)
    if (&a == &b || t <= a.t) ;
    else if (t < b.t) {
        const float k = far ? 0 : (float)((t - a.t) / (b.t - a.t));
        m.x += dx * k; m.y += dy * k; m.z += dz * k;
        m.yaw += std::remainder(b.yaw - a.yaw, (float)(2 * kPi)) * k;
    } else {                                                          // no news in time: on, the same way, for a moment
        m = b; dry = !Peer::same(a, b);
        if (const float k = far || b.t - a.t < 0.005 ? 0 : (float)(std::min(t - b.t, 0.25) / (b.t - a.t)); k > 0) { m.x += dx * k; m.z += dz * k; }
    }
    if (p.shown_at && (p.dry || dry)) {                               // the real place, when it comes, is somewhere else: there little by little
        const float was[3] = {p.shown.x, p.shown.y, p.shown.z}, is[3] = {m.x, m.y, m.z};
        if (p.dry && !dry) for (int i = 0; i < 3; i++) p.off[i] = was[i] - is[i];
    }
    float o2 = 0; for (float& o : p.off) { o *= (float)std::pow(0.02, dt / 0.5); o2 += o * o; }
    if (o2 > 400 || !p.shown_at) for (float& o : p.off) o = 0;
    p.dry = dry; p.shown_at = now;
    m.x += p.off[0]; m.y += p.off[1]; m.z += p.off[2];
    p.shown = m;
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
    memcpy(info + kMarkAt, &kMark, 4);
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
    for (auto& p : g_pup) if (p.place < 0 && !talking(p.npc) && (ld64(p.npc + 0xae8) == p.squid || ld64(p.npc + 0xae8) == p.half) && (!best || same(p.npc))) best = &p;
    if (best && same(best->npc)) return best;
    u64 pick = 0; int score = 0;
    for (u64 n : all) {
        if (puppet(n) || talking(n) || ld64(n + 0xae8)) continue;
        const int s = same(n) ? 4 : best ? 0 : ld32(n + 0xa10) ? 1 : ld32(n + 0xad4) == 4 ? 3 : 2;
        if (s > score) { score = s; pick = n; }
    }
    if (!pick) return best;
    Puppet q{}; q.npc = pick; q.place = q.rev = -1; g_pup.push_back(q);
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
// The shape of ink that the game shows while a player changes (Player00_Hlf..): no animation of its own, its joints follow the body's. As
// for the local player: made in 0x10ec034, moved in 0x10ee0b8
void make_half(Ctx* c, Puppet& p) {
    const int kind = (int)ld32(p.npc + 0x5e8 + 0x3c) & 3;
    if (!p.half || p.kind != kind) {
        if (p.half) call(c, 0x17dea7c, p.half, 0, 0);
        const u64 heaps = ld64(ld64(0x7102cfe100ull)), was = call(c, 0x171fac0, heaps, scene_heap(c));
        char file[24]; snprintf(file, sizeof file, "Player%02d_Hlf", kind);
        alignas(16) u64 res[2] = {}; alignas(16) u32 opt[8] = {}; Str name(file);
        call(c, 0x196ea8c, guest(res), name);
        call(c, 0x17dd4e4, guest(opt)); opt[1] = ld32(ld64(0x7102cff7d8ull)); ((u8*)opt)[0x18] = ld8(ld64(0x7102cff7e0ull));
        p.half = call(c, 0x10eb80, ld32(p.npc + 0x328), name, guest(res), guest(opt), 0); p.kind = kind; p.half_body = 0;
        if (p.half) { call(c, 0x17de84c, p.half, 0xffc, 1); call(c, 0x17ddeec, p.half, ld64(ld64(ld64(ld64(0x7102cfd910ull)) + 0x448) + 0x30)); call(c, 0x17dea7c, p.half, 0, 0); }
        call(c, 0x171fac0, heaps, was);
    }
    if (p.half) call(c, 0x110ae8, p.half, p.npc + 0x5e8 + 0xcc);
}
u64 skeleton(u64 model, u64 i) { return ld64(ld64(ld64(model + 0x40) + 8 * i)); }
void follow(Ctx* c, Puppet& p) {
    const u64 body = ld64(p.npc + 0x338), half = p.half;
    if (!half || !body) return;
    if (p.half_body != body) {
        p.half_body = body; p.joints.clear();
        for (u32 i = 0; i < ld32(body + 0x38); i++) {
            const u64 sk = skeleton(body, i); const u32 n = (u32)vcall(c, sk, 0x30);
            for (u32 j = 0; j < n && j < 512; j++) {
                alignas(16) u64 name[2] = {};
                c->x[0] = sk; c->x[1] = j; c->x[8] = guest(name); guest_call(c, ld64(ld64(sk) + 0x40));
                const u32 to = (u32)call(c, 0x17de8d0, half, guest(name));
                if (to < 0xffff0000u && (to & 0xffff) != 0xffff) p.joints.push_back({j << 16 | i, to});
            }
        }
        if (g_talk) printf("[town] half model %llx: %d joints\n", (unsigned long long)p.half, (int)p.joints.size());
    }
    st8(half + 0xa0, ld8(half + 0xa0) | 1);
    for (int i = 0; i < 12; i++) st32(half + 0x58 + 4 * (u64)i, ld32(body + 0x58 + 4 * (u64)i));
    for (int i = 0; i < 3; i++) st32(half + 0x88 + 4 * (u64)i, ld32(body + 0x88 + 4 * (u64)i));
    call(c, 0x17e0684, half);
    for (auto& [from, to] : p.joints) {
        alignas(16) float m[12]; u32 at = to; const u64 sk = skeleton(body, from & 0xffff);
        c->x[0] = sk; c->x[1] = guest(m); c->x[2] = from >> 16; guest_call(c, ld64(ld64(sk) + 0x70));
        call(c, 0x17de9a8, half, guest(&at), guest(m));
    }
}
void people(Ctx* c, u64 mgr) {
    const auto all = npcs();
    std::erase_if(g_pup, [&](const Puppet& p) { return std::find(all.begin(), all.end(), p.npc) == all.end() || ld32(p.npc + 0x5e8 + kMarkAt) != kMark; });
    if (all.size() < 12 || ld32(mgr + 0x8b04) != 8) return;               // (the game dresses them all itself first, in several steps: 0xf40094)
    for (u64 n : all) if (!puppet(n) && ld32(n + 0x7d0) != 4) return;    // (the Square is not ready)
    for (auto& p : g_pup) if (p.setup) {
        call(c, 0xf42868, p.npc);
        if (!(call(c, 0xf427d8, p.npc) & 1)) { p.setup++; return; }      // (one at a time)
        p.setup = 0; hide_old(c, p); make_squid(c, p); make_half(c, p);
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
        if (p->rev <= 0 || memcmp((void*)(uintptr_t)(p->npc + 0x5e8 + kMarkAt + 4), w.sheet + kMarkAt + 4, kSheet - kMarkAt - 4)) dress(c, *p, w);   // (not when they only come back from a shop)
        p->rev = w.rev;
        return;
    }
    for (u64 n : all) {                                                  // a fake player who is here for real: only one of them
        const u64 id = ld64(n + 0x5e8 + 0x138), key = ld64(n + 0x5e8 + 0x140);
        if ((!id && !key) || puppet(n) || talking(n)) continue;
        for (auto& w : g_peers) if (w.here && ((id && w.id() == id) || (key && w.key() == key))) {
            st32(n + 0x5e8 + kMarkAt, kMark); Puppet q{}; q.npc = n; q.place = -1; g_pup.push_back(q);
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
        if (g_peers[p.place].here) p.at = where(g_peers[p.place], g_now);
    }
    const bool gone = p.place < 0 || p.setup;
    stf(npc + 0x39c, p.at.x); stf(npc + 0x3a0, gone ? -900 : p.at.y); stf(npc + 0x3a4, p.at.z);
    // (looked at with the A button and standing: turned to us, like the fake ones; as soon as they move, their own way again)
    // (not in the short stops between two steps or two jumps)
    const u64 t = ld64(npc + 0x8f0); if (p.at.anim || p.at.squid || p.at.half) p.stood = g_now;
    const bool still = talking(npc) && g_now - p.stood > 0.5;
    p.turned = std::clamp(p.turned + (still ? 0.05f : -0.1f), 0.f, 1.f);
    const float to = atan2f(ldf(t + 0x18c + 24), ldf(t + 0x18c + 32)), yaw = p.turned > 0 ? p.at.yaw + std::remainder(to - p.at.yaw, (float)(2 * kPi)) * p.turned * p.turned * (3 - 2 * p.turned) : p.at.yaw;
    const float cy = cosf(yaw), sy = sinf(yaw), r[9] = {cy, 0, -sy, 0, 1, 0, sy, 0, cy};
    for (int i = 0; i < 9; i++) stf(npc + 0x378 + 4 * (u64)i, r[i]);
    st32(npc + 0x580, 0); st32(npc + 0x584, 0); st32(npc + 0x588, 0);   // (no speed of its own: neither its walk nor a fall that goes on)
    if (const u64 body = ld64(npc + 0x5c0)) { call(c, 0x5e5aa0, body, 0); stf(npc + 0xad0, 1); }   // (nobody pushes us around, nor stands in a door: 0xf47704 would give it back)
    if (gone || ld32(npc + 0x7d0) != 4 || !ctl) return;
    p.squid_now = p.at.squid && p.squid; p.half_now = p.at.half && p.half && !p.squid_now;
    const int a = squid_anim(p.at.anim) && (!p.squid || !p.at.squid) ? 0 : p.at.anim;
    const u64 k = squid_anim(a) ? p.ctl : ctl;
    if (!k) return;
    Str name(kAnims[a]);
    if (a != p.anim || !(call(c, 0x5c2908, k, name) & 1)) { c->v[0].d[0] = c->v[0].d[1] = 0; c->v[0].f[0] = blend(p.anim, a); call(c, 0x9ffa5c, ld64(k + 0x28), name); p.anim = a; }
    callf(c, 0x5c28f8, p.at.rate, k);
}

// The places with something to do (the mailbox, the food truck, Judd, the amiibo box..): an area each, which only gets the A button when nobody
// is nearer than its middle. The fake players never stop there; a real one who draws at the mailbox stands in front of it, and would keep everybody away
double g_at_place = -100;                                                // the last time we were in one
// Before the game looks for who is nearest (0xf32c44): in such a place, not them. They are back on its list by themselves (0xf50c28)
void mind_places(Ctx* c) {
    if (g_now - g_at_place < 0.1) for (auto& p : g_pup) if (!talking(p.npc) && ld64(p.npc + 0x8f0)) call(c, 0xf32c04, ld64(p.npc + 0x8f0) + 0xb8);
}

GuestFn o_move, o_mgr, o_wait_in, o_wait, o_talk_in, o_talk, o_hit, o_show, o_leave, o_place;
void place(Ctx* __restrict c) {
    const u64 self = c->x[0];
    o_place(c);
    if (g_pup.empty()) return;
    const u64 me = call(c, 0x10e6d2c, ld64(ld64(0x7102cfdcf8ull))); const u8 mine = ld8(self + 0x5d0);   // (mine: nobody is nearer, 0xf32c44)
    if (!me) return;
    st8(self + 0x5d0, 1); if (call(c, 0xdc0690, self, me) & 1) g_at_place = g_now;
    st8(self + 0x5d0, mine);
}
void mgr(Ctx* __restrict c) {
    const u64 self = c->x[0];
    mind_places(c); c->x[0] = self;
    o_mgr(c);
    if (!on() && g_pup.empty()) return;
    static std::once_flag once; std::call_once(once, [] { std::thread(connection).detach(); });
    next_picture();
    if (on() && characters() >= 12) { look_at_me(); g_tick = now_s(); }   // (a match has this manager too, with nobody in it: not the Square)
    people(c, self);
    if (g_trace) for (auto& p : g_pup) if (p.place >= 0 && !p.setup)
        trace(("p" + std::to_string(p.place)).c_str(), g_now, ldf(p.npc + 0x39c), ldf(p.npc + 0x3a0), ldf(p.npc + 0x3a4), atan2f(ldf(p.npc + 0x390), ldf(p.npc + 0x398)),
              p.squid_now ? p.squid : ld64(p.npc + 0x338), p.squid_now + 2 * p.half_now, talking(p.npc));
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
    const u64 npc = p->npc; const bool sq = p->squid_now, half = p->half_now;
    const u64 held = half ? p->half : p->squid; st64(npc + 0xae8, held); st64(npc + 0xaf0, held);   // (only what is there gets drawn)
    c->x[0] = npc; c->x[1] = hide | sq | half; c->v[0].f[0] = a; o_show(c);
    call(c, 0x17dea7c, ld64(npc + 0x338), !hide && !sq && !half, 0);
    if (p->half) { if (half) { follow(c, *p); c->v[0].d[0] = c->v[0].d[1] = 0; c->v[0].f[0] = a; call(c, 0x17df724, p->half, ~0ull, 0); call(c, 0x17df7d8, p->half, a > 0, 0); }
        call(c, 0x17dea7c, p->half, !hide && half, 0);
    }
    call(c, 0x17dea7c, p->squid, !hide && sq, 0);
}
void move(Ctx* __restrict c) {                                            // (the walls and the posts, wider for the fake players than for us: where a player went, there was room)
    const u64 npc = c->x[0]; o_move(c);
    if (Puppet* p = puppet(npc); p && p->place >= 0 && !p->setup) { stf(npc + 0x39c, p->at.x); stf(npc + 0x3a0, p->at.y); stf(npc + 0x3a4, p->at.z); }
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
    swap(0xf347d8, move, o_move); swap(0xf3feb4, mgr, o_mgr); swap(0xf47c28, wait_in, o_wait_in); swap(0xf47f78, wait, o_wait);
    swap(0xf48198, talk_in, o_talk_in); swap(0xf48234, talk, o_talk); swap(0xf482f0, hit, o_hit); swap(0xf48524, show, o_show); swap(0xf426b4, leave, o_leave); swap(0xdc04b0, place, o_place);
}
