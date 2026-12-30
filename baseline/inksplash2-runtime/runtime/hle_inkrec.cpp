// The ink of an online match, for the website's replays. The game's own replay file (hle_ssl.cpp sees it leave: POST /ds/log/<id>/<token>) tells
// where the players were, not where the ink is. While the game records one, a picture of the floor's ink map is taken every
// second of the match (nvn/vulkan/inkmap.h), and all of them follow the replay to our server.
//
// Sent (little-endian): "INK1", u16 cells per side, u16 pictures, then per picture u16 frame of the match, u32 bytes, runs of cells
// (left to right, top to bottom) as variable-length numbers, 7 bits at a time, lowest first: length << 2 | what: 0 no ink,
// 1 / 2 ink of one team, 3 as in the picture before (the first one: no ink).
//
// Before them, to <replay>/colours: the two teams' ink colours, "RRGGBB RRGGBB" (team 0, team 1), as this console showed them.
//
// A Salmon Run shift (hle_cooprec.cpp) goes in one piece at its end, to /api/coop/replay: "COS1", u32 bytes of the recording,
// "RRGGBB RRGGBB" and three zeros, the recording, the pictures as above (none: nothing).
//
// INKSPLASH_NO_INK_REPORT=1: off. INKSPLASH_INK_DUMP=<folder>: keeps what is sent, and the last whole picture (offline tests).
#include "hle.h"
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

int inks_api(const char* method, const char* path, const std::string& token, const std::string& body, std::string* resp);
std::string inks_account_token();
int cooprec_frame();                  // (hle_cooprec.cpp)
bool cooprec_take(std::string& out);
extern "C" u64 g_rt_heap_base;
extern "C" u64 kernel_heap_size(void);

namespace {
constexpr u32 kCell = 2, kEvery = 60, kMaxBytes = 900000;   // map pixels per cell; frames between two pictures
struct Job { u32 frame; const u8* px; u32 w, h; std::atomic<int>* busy; };
std::mutex g_m;
std::condition_variable g_cv;
Job g_job;
bool g_has;                    // a picture to read
std::string g_out;             // this match's pictures
std::vector<u8> g_prev;
u32 g_side, g_count;
bool g_fresh;                  // the next picture is a new match's first
bool g_full;                   // no room for more (each picture needs the one before)
std::string g_send;            // the replay's address on the server, once it is sent
std::string g_colours;         // this match's
std::string g_shift;           // a Salmon Run shift's recording, to be sent with its pictures

bool ptr_ok(u64 p, u64 len) {
    const u64 img = 0x7100000000ull, hb = g_rt_heap_base;
    return p && !(p & 3) && ((p >= img && p + len <= img + 0x3000000ull) || (hb && p >= hb && p + len <= hb + kernel_heap_size()));
}
// The frame of the match being recorded, or -1. Main 5.5.2: *0x7102d2cc68 -> the recorder's slot; the recorder (0x11f6140, every frame)
// has its file at +0x370 and "recording" at +0x368; **0x7102cfd910 -> the match, its frame at +0x454.
int match_frame() {
    const u64 slot = ld64(0x7102d2cc68ull), ms = ld64(0x7102cfd910ull);
    if (!ptr_ok(slot, 8) || !ptr_ok(ms, 8)) return -1;
    const u64 rec = ld64(slot), match = ld64(ms);
    if (!ptr_ok(rec, 0x390) || !ptr_ok(match, 0x458) || !ld8(rec + 0x368) || !ld64(rec + 0x370)) return -1;
    const u32 f = ld32(match + 0x454);
    return f < 0x10000 ? (int)f : -1;
}
// The match's frame, recorded or not; -1: no match
int any_frame() {
    const u64 ms = ld64(0x7102cfd910ull), match = ptr_ok(ms, 8) ? ld64(ms) : 0;
    const u32 f = ptr_ok(match, 0x458) ? ld32(match + 0x454) : 0xffff;
    return f && f < 0xff00 ? (int)f : -1;
}
// The colours of the two teams' ink (1 and 2 in the pictures). Main 5.5.2: *0x7102d5e4d0 -> +0x30 -> the colours in use, four floats
// each: +0x190 team 0, +0x1a0 team 1, +0x1b0 neutral. The game's light makes the ink about a fifth brighter on screen.
std::string team_colours() {
    const u64 p = ld64(0x7102d5e4d0ull), q = ptr_ok(p, 0x38) ? ld64(p + 0x30) : 0;
    if (!ptr_ok(q, 0x1c0)) return "";
    std::string s;
    for (int t = 0; t < 2; t++) {
        int c[3];
        for (int i = 0; i < 3; i++) {
            const u32 v = ld32(q + 0x190 + 16 * t + 4 * i);
            float f;
            memcpy(&f, &v, 4);
            if (!(f >= 0 && f <= 1)) return "";
            c[i] = (int)(fminf(1, f * 1.2f) * 255 + 0.5f);
        }
        char b[16];
        snprintf(b, sizeof b, "%s%02X%02X%02X", t ? " " : "", c[0], c[1], c[2]);
        s += b;
    }
    return s;
}
void put(std::string& s, u32 v, int n) { for (int i = 0; i < n; i++) s += (char)(v >> (8 * i)); }
void run(std::string& s, u32 len, u32 what) {
    u32 v = len << 2 | what;
    for (; v > 127; v >>= 7) s += (char)(v | 128);
    s += (char)v;
}
const char* dump_dir() { const char* d = getenv("INKSPLASH_INK_DUMP"); return d && *d ? d : nullptr; }
void keep(const char* name, const void* p, size_t n) {
    if (FILE* f = fopen((std::string(dump_dir()) + "/" + name).c_str(), "wb")) { fwrite(p, 1, n, f); fclose(f); }
}

void encode(const Job& j, bool fresh) {   // (locked: only g_out and its state)
    const u32 side = j.w / kCell;
    if (fresh || side != g_side) { g_out.clear(); g_count = 0; g_full = false; g_side = side; g_prev.assign((size_t)side * side, 0); }
    if (g_full) return;
    std::string s;
    u32 len = 0, was = 4;
    size_t at = 0;
    for (u32 y = 0; y < side; y++) {
        const u8* row = j.px + (size_t)(y * kCell + kCell / 2) * j.w * 2;
        for (u32 x = 0; x < side; x++, at++) {
            const u8* p = row + (x * kCell + kCell / 2) * 2;
            const u8 c = p[0] < 128 && p[1] < 128 ? 0 : p[0] >= p[1] ? 1 : 2;
            const u32 what = c == g_prev[at] ? 3 : c;
            if (what != was) { if (len) run(s, len, was); was = what; len = 0; }
            len++;
            g_prev[at] = c;
        }
    }
    run(s, len, was);
    if ((g_full = g_out.size() + s.size() + 14 > kMaxBytes)) return;
    put(g_out, j.frame, 2);
    put(g_out, (u32)s.size(), 4);
    g_out += s;
    g_count++;
    if (dump_dir()) keep("last.rg", j.px, (size_t)j.w * j.h * 2);
}

void worker() {
    const std::string tok = inks_account_token();
    std::unique_lock<std::mutex> l(g_m);
    for (;;) {
        g_cv.wait(l, [] { return g_has || !g_send.empty() || !g_shift.empty(); });
        if (g_has) {
            encode(g_job, g_fresh);
            g_fresh = g_has = false;
            *g_job.busy = 0;
            continue;
        }
        if (!g_shift.empty()) {
            g_cv.wait_for(l, std::chrono::seconds(2), [] { return g_has; });   // (its last picture comes a few frames later)
            if (g_has) { encode(g_job, g_fresh); g_fresh = g_has = false; *g_job.busy = 0; }
            std::string rec = std::move(g_shift), body = "COS1";
            g_shift.clear();
            put(body, (u32)rec.size(), 4);
            g_colours.resize(16);
            body += g_colours + rec;
            const u32 n = g_count;
            if (n) { body += "INK1"; put(body, g_side, 2); put(body, n, 2); body += g_out; }
            g_colours.clear(); g_out.clear(); g_count = 0;
            l.unlock();
            if (dump_dir()) keep("sent.shift", body.data(), body.size());
            const int st = inks_api("POST", "/api/coop/replay", tok, body, nullptr);
            printf("[coop] the shift's replay: %zu bytes with %u pictures of its ink: HTTP %d\n", body.size(), n, st);
            l.lock();
            continue;
        }
        const std::string path = g_send + "/ink", colour_path = g_send + "/colours", colours = g_colours;
        g_send.clear();
        g_colours.clear();
        if (!colours.empty()) {
            l.unlock();
            const int st = inks_api("POST", colour_path.c_str(), tok, colours, nullptr);
            printf("[ink] the teams' colours for the replay, %s: HTTP %d\n", colours.c_str(), st);
            l.lock();
        }
        if (!g_count) continue;
        std::string body = "INK1";
        put(body, g_side, 2);
        put(body, g_count, 2);
        body += g_out;
        const u32 n = g_count;
        g_out.clear(); g_count = 0;
        l.unlock();
        if (dump_dir()) keep("sent.ink", body.data(), body.size());
        int st = inks_api("POST", path.c_str(), tok, body, nullptr);
        printf("[ink] %u pictures of the match's ink for its replay, %zu bytes: HTTP %d\n", n, body.size(), st);
        l.lock();
    }
}
bool on() {
    static const int v = [] {
        const char* e = getenv("INKSPLASH_NO_INK_REPORT");
        if ((e && *e == '1') || (!dump_dir() && (!getenv("INKSPLASH_SERVER_IP") || inks_account_token().empty()))) return 0;
        std::thread(worker).detach();
        return 1;
    }();
    return v;
}
}   // namespace

// Render thread, every present: is it time for a picture? The last one is taken when the recording has just ended.
extern "C" int inkrec_due(u32* frame) {
    static int last = -1, next;
    static bool coop;
    if (!on()) return 0;
    int f = match_frame();
    if (f >= 0) coop = false;
    else if (last < 0 || coop) {
        f = cooprec_frame();
        coop = f >= 0;
        std::string rec;
        if (cooprec_take(rec)) { std::lock_guard<std::mutex> l(g_m); g_shift = std::move(rec); g_cv.notify_one(); }
    }
    if (f < 0) {
        if (last < 0) return 0;
        *frame = (u32)last;
        last = -1;
        return 1;
    }
    if (last < 0 || f < last) { next = 0; std::lock_guard<std::mutex> l(g_m); g_fresh = true; }
    last = f;
    if (f < next) return 0;
    if (f >= (int)kEvery) { std::string c = team_colours(); std::lock_guard<std::mutex> l(g_m); if (!c.empty()) g_colours = c; }
    next = f + (int)kEvery;
    *frame = (u32)f;
    return 1;
}
extern "C" void inkrec_take(u32 frame, const u8* px, u32 w, u32 h, std::atomic<int>* busy) {
    std::lock_guard<std::mutex> l(g_m);
    g_job = {frame, px, w, h, busy};
    g_has = true;
    g_cv.notify_one();
}
// The game sends its replay: an HTTP request's first bytes (hle_ssl.cpp)
void inkrec_request(const char* b, int n) {
    std::string s(b, (size_t)(n < 200 ? n : 200));
    size_t a = s.find("/ds/log/"), e = s.find(" HTTP/");
    if (a == std::string::npos || e == std::string::npos || e < a || a > 8 || s.find('?') < e || !on()) return;
    std::lock_guard<std::mutex> l(g_m);
    g_send = s.substr(a, e - a);
    g_cv.notify_one();
}
// A match goes on now, whatever its kind (hle_chat.cpp: the server cannot tell for every kind of session). Render thread, twice a second.
extern "C" int inks_match_running(void) {
    static int last = -1, on = 0;
    static std::chrono::steady_clock::time_point at;
    const int f = any_frame();
    const auto now = std::chrono::steady_clock::now();
    if (f < 0) on = 0;
    else if (f != last) { on = 1; at = now; }
    else if (now - at > std::chrono::seconds(20)) on = 0;   // (the results stay a while)
    last = f;
    return on;
}
