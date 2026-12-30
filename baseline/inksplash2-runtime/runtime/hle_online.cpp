// HLE: the console online services Splatoon 2 touches besides NEX/Pia: friends (presence, play history), pctl
// (parental controls: free communication allowed). Friends: our server (below); no friend notifications.
#include "hle.h"
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <mutex>
#include <chrono>
#include <condition_variable>
#include <thread>
#include <vector>
#include <atomic>
#include <map>

void hle_sysevent_init(u64 ev, bool autoclear);

HLE_AS(pctl_CheckFreeCommunicationPermission, "_ZN2nn4pctl32CheckFreeCommunicationPermissionEb") { c->x[0] = 1; }

// ---- friends (our server, server/cmd/inksplash2-server/friends.go): every other player on the server is a friend;
// presence = online + "online play" (DeclareOpenOnlinePlaySession) + the app values the game commits (Splatoon 2:
// SessionId, Mode, Attr, Full, InGame, FestTeam, MapId, Picture: a friend in a private battle room is joined through
// its SessionId). A background thread refreshes the list every 5 s and pushes our presence when it changes.
// nn::friends::Friend (0x200 bytes, game-allocated) is ours to lay out: the game reads it only through the SDK accessors
// below. 0x00 magic, 0x08 network service account id, 0x10 nickname (0x21), 0x40 FriendPresence {u32 status,
// u32 0, then "key\0value\0...\0" in 0xC0 bytes}.
int inks_api(const char* method, const char* path, const std::string& token, const std::string& body, std::string* resp);
std::string inks_account_token();
bool inks_kbm_on();   // (hle_kbm.inc)
namespace {
struct FriendRec { u64 nsa = 0, pid = 0; int status = 0; std::string name; std::vector<std::pair<std::string, std::string>> app; };
std::mutex g_fr_m;
std::condition_variable g_fr_cv;
std::vector<FriendRec> g_friends;
std::vector<std::pair<std::string, std::string>> g_pres_pending, g_pres_app;
bool g_pres_play, g_pres_dirty;
constexpr u64 kFriendMagic = 0x2046524B4E49ull;   // "INKRF "
std::string to_hex(const std::string& s) { static const char* d = "0123456789abcdef"; std::string o; for (unsigned char ch : s) { o += d[ch >> 4]; o += d[ch & 15]; } return o; }
std::string from_hex(const std::string& h) { std::string o; for (size_t i = 0; i + 1 < h.size(); i += 2) o += (char)strtoul(h.substr(i, 2).c_str(), nullptr, 16); return o; }
// Profile pictures are fetched by their own thread as soon as the friend list is known: the game asks for them on its main thread
// when the friends screen is set up, and each request took 0.5-0.9 s (session of 2026-12-23: 3.2 s frozen for 4 friends).
std::mutex g_av_m;
std::condition_variable g_av_cv;
std::map<u64, std::string> g_av;                                       // fetched pictures
std::map<u64, std::chrono::steady_clock::time_point> g_av_asked;       // last try
std::vector<u64> g_av_queue;                                           // the last one goes first
void av_thread(std::string tok) {
    std::unique_lock<std::mutex> l(g_av_m);
    for (;;) {
        g_av_cv.wait(l, [] { return !g_av_queue.empty(); });
        u64 nsa = g_av_queue.back();
        g_av_queue.pop_back();
        if (g_av.count(nsa)) continue;
        l.unlock();
        char path[64]; snprintf(path, sizeof path, "/api/avatar/%016llx", (unsigned long long)nsa);
        std::string body;
        bool ok = inks_api("GET", path, tok, "", &body) == 200 && body.size() > 4 && (u8)body[0] == 0xFF && (u8)body[1] == 0xD8;
        l.lock();
        if (ok) g_av[nsa] = body;
    }
}
void av_want(u64 nsa, const std::string& tok) {   // (tried again after 5 min when it failed)
    std::lock_guard<std::mutex> l(g_av_m);
    if (!nsa || g_av.count(nsa)) return;
    auto now = std::chrono::steady_clock::now();
    auto it = g_av_asked.find(nsa);
    if (it != g_av_asked.end() && now - it->second < std::chrono::minutes(5)) return;
    g_av_asked[nsa] = now;
    static bool started;
    if (!started) { started = true; std::thread(av_thread, tok).detach(); }
    g_av_queue.push_back(nsa);
    g_av_cv.notify_one();
}
void fr_fetch(const std::string& tok) {
    std::string body;
    int st = inks_api("GET", "/api/friends", tok, "", &body);
    if (st != 200) { static int n; if (n++ < 5) printf("[friends] friend list: HTTP %d\n", st); return; }
    std::vector<FriendRec> v;
    size_t p = 0;
    while (p < body.size()) {
        size_t e = body.find('\n', p); if (e == std::string::npos) e = body.size();
        std::string line = body.substr(p, e - p); p = e + 1;
        char kind[4] = {}, a[512] = {}, b[512] = {}; unsigned long long pid = 0; int status = 0;
        if (line.size() > 2 && line[0] == 'F' && sscanf(line.c_str(), "F %511s %llu %d %511s", a, &pid, &status, b) >= 3) {
            FriendRec r; r.nsa = strtoull(a, nullptr, 16); r.pid = pid; r.status = status; r.name = from_hex(b);
            v.push_back(r);
        } else if (line.size() > 2 && line[0] == 'A' && !v.empty() && sscanf(line.c_str(), "%3s %511s %511s", kind, a, b) >= 2) {
            v.back().app.push_back({from_hex(a), from_hex(b)});
        }
    }
    for (size_t i = v.size() < 100 ? v.size() : 100; i-- > 0;) av_want(v[i].nsa, tok);   // (the first friend last = fetched first)
    std::lock_guard<std::mutex> l(g_fr_m);
    static size_t last_n = ~0ull; static int last_online = -1;
    int online = 0; for (auto& r : v) online += r.status > 0;
    if (v.size() != last_n || online != last_online) printf("[friends] %zu friends, %d online\n", v.size(), online);
    last_n = v.size(); last_online = online;
    g_friends.swap(v);
}
// ---- Ranked / League schedules: the game draws them itself from VSSetting's seeds (they are not in the BCAT files),
// for the current and the next month, into its VSSetting manager (main 5.5.2: *(*(*0x7102cfd5e8) + 0x30), 0x33358
// bytes; filled by 0x32e248 -> 0x32ee28). Each month object: u32 capacity, u64 phases (+8), u32 phase count (+0x10);
// a phase (0x78 bytes): u64 start, u64 end (+8), u32 hours (+0x10), then one 0x18-byte entry per kind {u32 rule,
// u32 stage count, u32 stage[3], ...}: +0x14 Regular, +0x2c Ranked (Gachi), +0x44 League, +0x5c Splatfest (Turf War on
// the 2 regular stages + the special one; seen in a report 2026-12-05). Sent in the order 0x14, 0x2c, 0x5c, 0x44. They are
// sent to the server when they change (POST /api/schedule/report); the server checks them against the Turf War
// phases it knows from the BCAT files before keeping them (schedule.go). INKSPLASH_NO_ROT_REPORT=1: off.
extern "C" u64 g_rt_heap_base;
extern "C" u64 kernel_heap_size(void);
static bool rot_ptr_ok(u64 p, u64 len) {
    const u64 img = 0x7100000000ull, img_end = img + 0x3000000ull;
    const u64 hb = g_rt_heap_base, he = hb + kernel_heap_size();
    return p && !(p & 3) && ((p >= img && p + len <= img_end) || (hb && p >= hb && p + len <= he));
}
static std::string rot_snapshot() {
    u64 slot = *(const u64*)0x7102cfd5e8ull;   // (a GOT-like pointer to the singleton holder)
    if (!rot_ptr_ok(slot, 8)) return "";
    u64 holder = *(const u64*)slot;
    if (!rot_ptr_ok(holder + 0x30, 8)) return "";
    u64 mgr = *(const u64*)(holder + 0x30);
    if (!rot_ptr_ok(mgr, 0x33358)) return "";
    std::string out;
    for (u64 off : {0x32158ull, 0x32160ull}) {
        u64 m = *(const u64*)(mgr + off);
        if (!rot_ptr_ok(m, 0x18)) return "";
        u32 cap = *(const u32*)m, n = *(const u32*)(m + 0x10);
        u64 ph = *(const u64*)(m + 8);
        if (n == 0 || n > cap || n > 800 || !rot_ptr_ok(ph, (u64)n * 0x78)) return "";
        for (u32 i = 0; i < n; i++) {
            const u8* p = (const u8*)(ph + (u64)i * 0x78);
            char line[256];
            int k = snprintf(line, sizeof line, "P %llu %llu %u", (unsigned long long)*(const u64*)p,
                             (unsigned long long)*(const u64*)(p + 8), *(const u32*)(p + 0x10));
            for (u32 e : {0x14u, 0x2cu, 0x5cu, 0x44u}) {
                const u32* w = (const u32*)(p + e);
                k += snprintf(line + k, sizeof line - k, " %u %u %d %d", w[0], w[1], (int)w[2], (int)w[3]);
            }
            out += line;
            out += "\n";
        }
    }
    return out;
}
static void rot_report(const std::string& tok) {
    static const bool off = getenv("INKSPLASH_NO_ROT_REPORT") && *getenv("INKSPLASH_NO_ROT_REPORT") == '1';
    static std::string last;
    static int tries;
    if (off || tries > 20) return;
    std::string snap = rot_snapshot();
    if (snap.empty() || snap == last) return;
    if (rot_snapshot() != snap) return;   // (being regenerated: next time)
    int st = inks_api("POST", "/api/schedule/report", tok, snap, nullptr);
    if (st == 204) { last = snap; printf("[sched] Ranked / League schedules sent (%zu bytes)\n", snap.size()); }
    else { tries++; printf("[sched] schedule report: HTTP %d\n", st); }
}

// Tells the server whether this run is in keyboard / mouse mode: matchmaking follows each account's cross-device setting
// (server: crossinput.go). Again every 5 s until it is taken; an older server does not know it (404).
static void input_report(const std::string& tok) {
    static int done = -1, last = -1;   // done: what the server knows
    const bool kbm = inks_kbm_on();    // (can change in the game's menu)
    if (done == kbm || done == 2) return;
    int st = inks_api("POST", "/api/input", tok, kbm ? "kbm 1\n" : "kbm 0\n", nullptr);
    if (st == 204) done = kbm; else if (st == 404) done = 2;
    if (st != last || st == 204) printf("[online] controls told to the server (%s): HTTP %d\n", kbm ? "keyboard / mouse" : "pad", st);
    last = st;
}

void fr_thread() {
    std::string tok = inks_account_token();
    for (;;) {
        input_report(tok);
        std::string push;
        {
            std::unique_lock<std::mutex> l(g_fr_m);
            g_fr_cv.wait_for(l, std::chrono::seconds(5), [] { return g_pres_dirty; });
            if (g_pres_dirty) {
                g_pres_dirty = false;
                push = std::string("play ") + (g_pres_play ? "1" : "0") + "\n";
                for (auto& kv : g_pres_app) push += "A " + to_hex(kv.first) + " " + to_hex(kv.second) + "\n";
            }
        }
        if (!push.empty()) { int st = inks_api("POST", "/api/presence", tok, push, nullptr); if (st != 204) printf("[friends] presence: HTTP %d\n", st); }
        fr_fetch(tok);
        rot_report(tok);
    }
}
bool fr_start() {   // (online only: a server and an account token)
    static int on = -1;
    if (on < 0) {
        on = getenv("INKSPLASH_SERVER_IP") && !inks_account_token().empty();
        if (on) std::thread(fr_thread).detach();
    }
    return on;
}
void fr_presence_changed() { if (!fr_start()) return; std::lock_guard<std::mutex> l(g_fr_m); g_pres_dirty = true; g_fr_cv.notify_one(); }
void fr_fill(u8* f, const FriendRec& r) {
    memset(f, 0, 0x200);
    *(u64*)f = kFriendMagic;
    *(u64*)(f + 8) = r.nsa;
    snprintf((char*)f + 0x10, 0x21, "%s", r.name.c_str());
    *(u32*)(f + 0x40) = (u32)r.status;
    size_t o = 0x48;
    for (auto& kv : r.app) {
        if (o + kv.first.size() + kv.second.size() + 3 > 0x108) break;
        memcpy(f + o, kv.first.c_str(), kv.first.size() + 1); o += kv.first.size() + 1;
        memcpy(f + o, kv.second.c_str(), kv.second.size() + 1); o += kv.second.size() + 1;
    }
}
} // namespace

namespace rpc { void start(); }   // (discord_rpc.inc, at the end of this file)
HLE_AS(fr_Initialize, "_ZN2nn7friends10InitializeEv") { fr_start(); rpc::start(); }
HLE_AS(fr_SetAllocator, "_ZN2nn7friends12SetAllocatorEPFPvmEPFvS1_mE") { }
HLE_AS(fr_FriendCtor, "_ZN2nn7friends6FriendC1Ev") { memset((void*)c->x[0], 0, 0x200); }
// GetFriendList(int* count, Friend* out, const Uid&, int offset, int max, const FriendFilter& filter): filter.presenceStatus
// (u32 at +0): 0 any, 1 online, 2 online play, 3 online or online play
HLE_AS(fr_GetFriendList, "_ZN2nn7friends13GetFriendListEPiPNS0_6FriendERKNS_7account3UidEiiRKNS0_12FriendFilterE") {
    int* count = (int*)c->x[0]; u8* out = (u8*)c->x[1];
    int offset = (int)c->x[3], max = (int)c->x[4];
    u32 want = c->x[5] ? *(u32*)c->x[5] : 0;
    fr_start();
    std::lock_guard<std::mutex> l(g_fr_m);
    int n = 0, seen = 0;
    for (auto& r : g_friends) {
        if ((want == 1 && r.status != 1) || (want == 2 && r.status != 2) || (want == 3 && r.status == 0)) continue;
        if (seen++ < offset) continue;
        if (n >= max) break;
        fr_fill(out + (size_t)n * 0x200, r);
        n++;
    }
    if (count) *count = n;
    static int logged; if (logged++ < 8) printf("[friends] GetFriendList(filter %u, offset %d, max %d) -> %d\n", want, offset, max, n);
    c->x[0] = 0;
}
// UpdateFriendInfo(Friend* out, const Uid&, const NetworkServiceAccountId* ids, int count)
HLE_AS(fr_UpdateFriendInfo, "_ZN2nn7friends16UpdateFriendInfoEPNS0_6FriendERKNS_7account3UidEPKNS3_23NetworkServiceAccountIdEi") {
    u8* out = (u8*)c->x[0]; const u64* ids = (const u64*)c->x[2]; int n = (int)c->x[3];
    std::lock_guard<std::mutex> l(g_fr_m);
    for (int i = 0; i < n; i++) {
        FriendRec off; off.nsa = ids[i];
        const FriendRec* r = &off;
        for (auto& f : g_friends) if (f.nsa == ids[i]) { r = &f; break; }
        fr_fill(out + (size_t)i * 0x200, *r);
    }
    c->x[0] = 0;
}
HLE_AS(fr_GetPresence, "_ZNK2nn7friends6Friend11GetPresenceEv") { c->x[0] = c->x[0] + 0x40; }
HLE_AS(fr_PresenceGetStatus, "_ZNK2nn7friends14FriendPresence9GetStatusEv") { c->x[0] = *(u32*)c->x[0]; }
HLE_AS(fr_PresenceGetAppValue, "_ZNK2nn7friends14FriendPresence11GetAppValueEPKc") {
    static const char empty[1] = "";
    const char* p = (const char*)c->x[0] + 8; const char* end = (const char*)c->x[0] + 0xC8;
    const char* key = (const char*)c->x[1];
    u64 r = (u64)empty;
    while (p < end && *p) {
        const char* v = p + strlen(p) + 1;
        if (v >= end) break;
        if (key && !strcmp(p, key)) { r = (u64)v; break; }
        p = v + strlen(v) + 1;
    }
    c->x[0] = r;
}
// GetProfileImage(size_t* outSize, void* buf, size_t bufSize): the friend's Discord avatar from our server (a 256x256
// JPEG, cached per account), else a plain grey JPEG. (The SDK version calls a system service we don't have: crash.)
static const unsigned char kDefaultProfileJpeg[] = {
    0xff,0xd8,0xff,0xdb,0x00,0x84,0x00,0x14,0x0e,0x0f,0x12,0x0f,0x0d,0x14,0x12,0x10,0x12,0x17,0x15,0x14,0x18,0x1e,0x32,0x21,
    0x1e,0x1c,0x1c,0x1e,0x3d,0x2c,0x2e,0x24,0x32,0x49,0x40,0x4c,0x4b,0x47,0x40,0x46,0x45,0x50,0x5a,0x73,0x62,0x50,0x55,0x6d,
    0x56,0x45,0x46,0x64,0x88,0x65,0x6d,0x77,0x7b,0x81,0x82,0x81,0x4e,0x60,0x8d,0x97,0x8c,0x7d,0x96,0x73,0x7e,0x81,0x7c,0x01,
    0x15,0x17,0x17,0x1e,0x1a,0x1e,0x3b,0x21,0x21,0x3b,0x7c,0x53,0x46,0x53,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,
    0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,
    0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0x7c,0xff,0xc0,0x00,0x11,0x08,0x01,0x00,0x01,
    0x00,0x03,0x01,0x22,0x00,0x02,0x11,0x01,0x03,0x11,0x01,0xff,0xc4,0x01,0xa2,0x00,0x00,0x01,0x05,0x01,0x01,0x01,0x01,0x01,
    0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x10,0x00,0x02,0x01,
    0x03,0x03,0x02,0x04,0x03,0x05,0x05,0x04,0x04,0x00,0x00,0x01,0x7d,0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,
    0x06,0x13,0x51,0x61,0x07,0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,0x24,0x33,0x62,
    0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,
    0x45,0x46,0x47,0x48,0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6a,0x73,0x74,
    0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,
    0xa3,0xa4,0xa5,0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,0xc6,0xc7,0xc8,
    0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,
    0xf4,0xf5,0xf6,0xf7,0xf8,0xf9,0xfa,0x01,0x00,0x03,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x00,0x00,0x00,0x00,0x00,
    0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x11,0x00,0x02,0x01,0x02,0x04,0x04,0x03,0x04,0x07,0x05,0x04,
    0x04,0x00,0x01,0x02,0x77,0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,0x13,0x22,0x32,
    0x81,0x08,0x14,0x42,0x91,0xa1,0xb1,0xc1,0x09,0x23,0x33,0x52,0xf0,0x15,0x62,0x72,0xd1,0x0a,0x16,0x24,0x34,0xe1,0x25,0xf1,
    0x17,0x18,0x19,0x1a,0x26,0x27,0x28,0x29,0x2a,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4a,0x53,
    0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x82,
    0x83,0x84,0x85,0x86,0x87,0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,0xa8,
    0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,
    0xd6,0xd7,0xd8,0xd9,0xda,0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,0xf9,0xfa,0xff,
    0xda,0x00,0x0c,0x03,0x01,0x00,0x02,0x11,0x03,0x11,0x00,0x3f,0x00,0x9e,0x8a,0x28,0xaa,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,0x28,0x00,0xa2,0x8a,
    0x28,0x00,0xa2,0x8a,0x28,0x03,0xff,0xd9
};
std::string inks_account_token();
HLE_AS(fr_GetProfileImage, "_ZNK2nn7friends6Friend15GetProfileImageEPmPvm") {
    u64 nsa = *(u64*)(c->x[0] + 8);
    u64* out_size = (u64*)c->x[1]; u8* buf = (u8*)c->x[2]; u64 cap = c->x[3];
    std::string img;
    {
        std::lock_guard<std::mutex> l(g_av_m);
        auto it = g_av.find(nsa);
        if (it != g_av.end()) img = it->second;
    }
    static int logged;
    if (logged++ < 12) printf("[friends] profile picture: %s\n", img.empty() ? "not here yet, grey one" : "ready");
    if (img.empty() && nsa && fr_start()) av_want(nsa, inks_account_token());   // (never waited for: this is the game's main thread)
    if (img.empty()) img.assign((const char*)kDefaultProfileJpeg, sizeof kDefaultProfileJpeg);
    u64 n = img.size() < cap ? img.size() : cap;
    if (buf) memcpy(buf, img.data(), n);
    if (out_size) *out_size = n;
    c->x[0] = 0;
}
HLE_AS(fr_IsFavorite, "_ZNK2nn7friends6Friend10IsFavoriteEv") { c->x[0] = 0; }
HLE_AS(fr_GetAccountId, "_ZNK2nn7friends6Friend12GetAccountIdEv") { c->x[0] = *(u64*)(c->x[0] + 8); }
HLE_AS(fr_GetNickname, "_ZNK2nn7friends6Friend11GetNicknameEv") { c->x[0] = c->x[0] + 0x10; }
// PlayHistoryRegistrationKey = 0x40 bytes (opaque, signed by the friends service on a console)
HLE_AS(fr_GetPlayHistoryRegistrationKey, "_ZN2nn7friends29GetPlayHistoryRegistrationKeyEPNS0_26PlayHistoryRegistrationKeyERKNS_7account3UidEb") {
    memset((void*)c->x[0], 0, 0x40); c->x[0] = 0;
}
HLE_AS(fr_AddPlayHistory, "_ZN2nn7friends14AddPlayHistoryERKNS_7account3UidERKNS0_26PlayHistoryRegistrationKeyERKNS0_15InAppScreenNameESA_") { c->x[0] = 0; }
HLE_AS(fr_DeclareOpen, "_ZN2nn7friends28DeclareOpenOnlinePlaySessionERKNS_7account3UidE") {
    { std::lock_guard<std::mutex> l(g_fr_m); g_pres_play = true; } fr_presence_changed(); c->x[0] = 0;
}
HLE_AS(fr_DeclareClose, "_ZN2nn7friends29DeclareCloseOnlinePlaySessionERKNS_7account3UidE") {
    { std::lock_guard<std::mutex> l(g_fr_m); g_pres_play = false; } fr_presence_changed(); c->x[0] = 0;
}
HLE_AS(fr_NqCtor, "_ZN2nn7friends17NotificationQueueC1Ev") { }
HLE_AS(fr_NqDtor, "_ZN2nn7friends17NotificationQueueD1Ev") { }
HLE_AS(fr_NqInitialize, "_ZN2nn7friends17NotificationQueue10InitializeERKNS_7account3UidE") { c->x[0] = 0; }
HLE_AS(fr_NqGetSystemEvent, "_ZN2nn7friends17NotificationQueue14GetSystemEventEv") {   // never signalled: no notification
    static u8 ev[0x40]; static bool init; if (!init) { init = true; hle_sysevent_init((u64)ev, false); }
    c->x[0] = (u64)ev;
}
HLE_AS(fr_NqPop, "_ZN2nn7friends17NotificationQueue3PopEPNS0_16NotificationInfoE") { c->x[0] = (u64)((3u << 9) | 121); }  // (empty)
HLE_AS(fr_PresenceCtor, "_ZN2nn7friends12UserPresenceC1Ev") { }
HLE_AS(fr_PresenceInitialize, "_ZN2nn7friends12UserPresence10InitializeERKNS_7account3UidE") {
    { std::lock_guard<std::mutex> l(g_fr_m); g_pres_pending.clear(); } c->x[0] = 0;
}
HLE_AS(fr_PresenceSetAppValue, "_ZN2nn7friends12UserPresence11SetAppValueEPKcS3_") {
    const char* k = (const char*)c->x[1]; const char* v = (const char*)c->x[2];
    if (k) {
        std::lock_guard<std::mutex> l(g_fr_m);
        bool set = false;
        for (auto& kv : g_pres_pending) if (kv.first == k) { kv.second = v ? v : ""; set = true; }
        if (!set) g_pres_pending.push_back({k, v ? v : ""});
    }
    c->x[0] = 0;
}
HLE_AS(fr_PresenceCommit, "_ZN2nn7friends12UserPresence6CommitEv") {
    { std::lock_guard<std::mutex> l(g_fr_m); g_pres_app = g_pres_pending; } fr_presence_changed(); c->x[0] = 0;
}

// ---------------------------------------------------------------- bcat (delivery cache)
// The delivery cache is a host directory: INKSPLASH_BCAT_DIR/<directory>/<file> (our server's content, synced by the
// launcher). A sync "completes" at once. No directory -> an empty cache (what an offline console has).
#include <openssl/evp.h>
#include <dirent.h>
#include <sys/stat.h>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include <algorithm>
static constexpr u32 kBcatNotFound = (2u << 9) | 122;
static std::string bcat_root() { const char* e = getenv("INKSPLASH_BCAT_DIR"); return e && *e ? e : ""; }
static bool bcat_name_ok(const char* s) { return s && *s && !strchr(s, '/') && strcmp(s, ".") && strcmp(s, ".."); }
namespace {
struct BcatFile { std::string path; };
struct BcatDir { std::string path; };
std::mutex g_bcat_m;
std::map<u64, BcatFile> g_bfile;
std::map<u64, BcatDir> g_bdir;
}
// A festival's special stage (the third stage, Shifty Station) comes in fesdata as Fld_<stage>_Vss.szs (layout) and
// Fld_<stage>.Nin_NX_NVN.szs (model). Our festivals only hold their names (23 / 30 bytes, no stage in it): the game did not
// check, and every battle or recon on that stage crashed all its players at loading (f_19f751c, 2026-12-25). The player's
// own game files have that stage: a stage file that is no Yaz0 archive is taken from there.
const char* fs_rom_dir();
static std::string bcat_file(const std::string& dir, const std::string& name) {
    const std::string p = dir + "/" + name;
    if (name.compare(0, 4, "Fld_")) return p;
    char magic[4] = {};
    if (FILE* f = fopen(p.c_str(), "rb")) { if (fread(magic, 1, 4, f) != 4) magic[0] = 0; fclose(f); }
    if (!memcmp(magic, "Yaz0", 4)) return p;
    const bool layout = name.size() > 8 && !name.compare(name.size() - 8, 8, "_Vss.szs");
    const std::string own = std::string(fs_rom_dir()) + (layout ? "/Map/" : "/Model/") + name;
    struct stat st;
    return stat(own.c_str(), &st) == 0 ? own : p;
}
HLE_AS(bcat_Initialize, "_ZN2nn4bcat10InitializeEv") { }
HLE_AS(bcat_Mount, "_ZN2nn4bcat25MountDeliveryCacheStorageEv") {
    printf("[bcat] mount delivery cache: %s\n", bcat_root().empty() ? "(empty, no INKSPLASH_BCAT_DIR)" : bcat_root().c_str());
    c->x[0] = 0;
}
HLE_AS(bcat_Unmount, "_ZN2nn4bcat27UnmountDeliveryCacheStorageEv") { }
HLE_AS(bcat_ProgressCtor, "_ZN2nn4bcat21DeliveryCacheProgressC1Ev") { }
HLE_AS(bcat_ProgressDtor, "_ZN2nn4bcat21DeliveryCacheProgressD1Ev") { }
HLE_AS(bcat_RequestSync, "_ZN2nn4bcat24RequestSyncDeliveryCacheEPNS0_21DeliveryCacheProgressE") { c->x[0] = 0; }
HLE_AS(bcat_ProgressUpdate, "_ZN2nn4bcat21DeliveryCacheProgress6UpdateEv") { }
HLE_AS(bcat_ProgressStatus, "_ZNK2nn4bcat21DeliveryCacheProgress9GetStatusEv") { c->x[0] = 9; }   // Done
HLE_AS(bcat_ProgressResult, "_ZNK2nn4bcat21DeliveryCacheProgress9GetResultEv") { c->x[0] = 0; }
HLE_AS(bcat_ProgressWhole, "_ZNK2nn4bcat21DeliveryCacheProgress18GetWholeDownloadedEv") { c->x[0] = 0; }
// EnumerateDeliveryCacheDirectory(int* count, DirectoryName* names (char[32] each), int max)
HLE_AS(bcat_EnumerateDirs, "_ZN2nn4bcat31EnumerateDeliveryCacheDirectoryEPiPNS0_13DirectoryNameEi") {
    int* n = (int*)c->x[0]; char* out = (char*)c->x[1]; int max = (int)c->x[2], k = 0;
    std::string root = bcat_root();
    if (DIR* d = root.empty() ? nullptr : opendir(root.c_str())) {
        while (dirent* e = readdir(d)) {
            if (e->d_name[0] == '.' || strlen(e->d_name) >= 32 || k >= max) continue;
            memset(out + 32 * k, 0, 32); strcpy(out + 32 * k, e->d_name); k++;
        }
        closedir(d);
    }
    if (n) *n = k;
    c->x[0] = 0;
}
HLE_AS(bcat_DirCtor, "_ZN2nn4bcat22DeliveryCacheDirectoryC1Ev") { }
HLE_AS(bcat_DirDtor, "_ZN2nn4bcat22DeliveryCacheDirectoryD1Ev") { std::lock_guard<std::mutex> l(g_bcat_m); g_bdir.erase(c->x[0]); }
HLE_AS(bcat_DirOpen, "_ZN2nn4bcat22DeliveryCacheDirectory4OpenERKNS0_13DirectoryNameE") {
    const char* name = (const char*)c->x[1];
    std::string root = bcat_root(), p = root + "/" + std::string(name, strnlen(name, 32));
    struct stat st;
    bool ok = !root.empty() && bcat_name_ok(name) && stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    printf("[bcat] open directory %.32s: %s\n", name, ok ? "ok" : "not found");
    if (ok) { std::lock_guard<std::mutex> l(g_bcat_m); g_bdir[c->x[0]] = BcatDir{p}; }
    c->x[0] = ok ? 0 : kBcatNotFound;
}
static void md5_file(const std::string& p, u8 out[16]) {
    memset(out, 0, 16);
    FILE* f = fopen(p.c_str(), "rb"); if (!f) return;
    EVP_MD_CTX* m = EVP_MD_CTX_new(); EVP_DigestInit_ex(m, EVP_md5(), nullptr);
    u8 b[65536]; size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) EVP_DigestUpdate(m, b, n);
    unsigned len = 16; EVP_DigestFinal_ex(m, out, &len); EVP_MD_CTX_free(m); fclose(f);
}
// Read(int* count, DeliveryCacheDirectoryEntry* entries {char name[32]; s64 size; u8 digest[16]} = 0x38, int max)
HLE_AS(bcat_DirRead, "_ZN2nn4bcat22DeliveryCacheDirectory4ReadEPiPNS0_27DeliveryCacheDirectoryEntryEi") {
    int* n = (int*)c->x[1]; u8* out = (u8*)c->x[2]; int max = (int)c->x[3], k = 0;
    std::string p;
    { std::lock_guard<std::mutex> l(g_bcat_m); auto it = g_bdir.find(c->x[0]); if (it != g_bdir.end()) p = it->second.path; }
    std::vector<std::string> names;
    if (DIR* d = p.empty() ? nullptr : opendir(p.c_str())) {
        while (dirent* e = readdir(d)) if (e->d_name[0] != '.' && strlen(e->d_name) < 32) names.push_back(e->d_name);
        closedir(d);
    }
    std::sort(names.begin(), names.end());
    for (auto& nm : names) {
        if (k >= max) break;
        u8* e = out + 0x38 * k; memset(e, 0, 0x38);
        strcpy((char*)e, nm.c_str());
        const std::string file = bcat_file(p, nm);
        struct stat st; if (stat(file.c_str(), &st) == 0) *(s64*)(e + 32) = st.st_size;
        md5_file(file, e + 40);
        k++;
    }
    if (n) *n = k;
    c->x[0] = p.empty() ? kBcatNotFound : 0;
}
HLE_AS(bcat_FileCtor, "_ZN2nn4bcat17DeliveryCacheFileC1Ev") { }
HLE_AS(bcat_FileDtor, "_ZN2nn4bcat17DeliveryCacheFileD1Ev") { std::lock_guard<std::mutex> l(g_bcat_m); g_bfile.erase(c->x[0]); }
HLE_AS(bcat_FileOpen, "_ZN2nn4bcat17DeliveryCacheFile4OpenERKNS0_13DirectoryNameERKNS0_8FileNameE") {
    const char* dn = (const char*)c->x[1]; const char* fn = (const char*)c->x[2];
    std::string root = bcat_root();
    std::string p = root + "/" + std::string(dn, strnlen(dn, 32)) + "/" + std::string(fn, strnlen(fn, 32));
    struct stat st;
    bool ok = !root.empty() && bcat_name_ok(dn) && bcat_name_ok(fn) && stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
    printf("[bcat] open %.32s/%.32s: %s\n", dn, fn, ok ? "ok" : "not found");
    if (ok) {
        const std::string own = bcat_file(root + "/" + std::string(dn, strnlen(dn, 32)), std::string(fn, strnlen(fn, 32)));
        if (own != p) printf("[bcat] %.32s: the game's own stage is used\n", fn);
        std::lock_guard<std::mutex> l(g_bcat_m); g_bfile[c->x[0]] = BcatFile{own};
    }
    c->x[0] = ok ? 0 : kBcatNotFound;
}
// Read(u64* outSize, s64 offset, void* buf, u64 size)
HLE_AS(bcat_FileRead, "_ZN2nn4bcat17DeliveryCacheFile4ReadEPmlPvm") {
    std::string p;
    { std::lock_guard<std::mutex> l(g_bcat_m); auto it = g_bfile.find(c->x[0]); if (it != g_bfile.end()) p = it->second.path; }
    u64* out = (u64*)c->x[1]; s64 off = (s64)c->x[2]; void* buf = (void*)c->x[3]; u64 size = c->x[4];
    if (out) *out = 0;
    FILE* f = p.empty() ? nullptr : fopen(p.c_str(), "rb");
    if (!f) { c->x[0] = kBcatNotFound; return; }
    fseek(f, off, SEEK_SET);
    size_t n = fread(buf, 1, size, f); fclose(f);
    if (out) *out = n;
    c->x[0] = 0;
}
// Digest (16 bytes) comes back in x0:x1
HLE_AS(bcat_FileDigest, "_ZN2nn4bcat17DeliveryCacheFile9GetDigestEv") {
    std::string p;
    { std::lock_guard<std::mutex> l(g_bcat_m); auto it = g_bfile.find(c->x[0]); if (it != g_bfile.end()) p = it->second.path; }
    u8 d[16]; if (p.empty()) memset(d, 0, 16); else md5_file(p, d);
    memcpy(&c->x[0], d, 8); memcpy(&c->x[1], d + 8, 8);
}

// ---------------------------------------------------------------- ldn (local wireless)
// Pia brings up ldn even for internet play and checks its state. Local wireless play itself is not supported: the
// library initialises, scans find nothing, creating or joining a network fails.
static int g_ldn_state;   // 0 None, 1 Initialized, 2 AccessPoint, 3 AccessPointCreated, 4 Station, 5 StationConnected
static constexpr u32 kLdnUnavailable = (32u << 9) | 203;
HLE_AS(ldn_Initialize, "_ZN2nn3ldn10InitializeEv") { g_ldn_state = 1; c->x[0] = 0; }
HLE_AS(ldn_Finalize, "_ZN2nn3ldn8FinalizeEv") { g_ldn_state = 0; }
HLE_AS(ldn_GetState, "_ZN2nn3ldn8GetStateEv") { c->x[0] = (u64)g_ldn_state; }
HLE_AS(ldn_MakeIpv4Address, "_ZN2nn3ldn15MakeIpv4AddressEhhhh") {
    c->x[0] = ((u32)(u8)c->x[0] << 24) | ((u32)(u8)c->x[1] << 16) | ((u32)(u8)c->x[2] << 8) | (u8)c->x[3];
}
HLE_AS(ldn_MakeBroadcastAddress, "_ZN2nn3ldn20MakeBroadcastAddressENS0_11Ipv4AddressENS0_10SubnetMaskE") {
    c->x[0] = (u32)c->x[0] | ~(u32)c->x[1];
}
HLE_AS(ldn_AttachStateChangeEvent, "_ZN2nn3ldn22AttachStateChangeEventEPNS_2os15SystemEventTypeE") { hle_sysevent_init(c->x[0], true); }
HLE_AS(ldn_OpenAccessPoint, "_ZN2nn3ldn15OpenAccessPointEv") { c->x[0] = kLdnUnavailable; }
HLE_AS(ldn_CloseAccessPoint, "_ZN2nn3ldn16CloseAccessPointEv") { c->x[0] = 0; }
HLE_AS(ldn_OpenStation, "_ZN2nn3ldn11OpenStationEv") { c->x[0] = kLdnUnavailable; }
HLE_AS(ldn_CloseStation, "_ZN2nn3ldn12CloseStationEv") { c->x[0] = 0; }
HLE_AS(ldn_DestroyNetwork, "_ZN2nn3ldn14DestroyNetworkEv") { c->x[0] = 0; }
HLE_AS(ldn_Disconnect, "_ZN2nn3ldn10DisconnectEv") { c->x[0] = 0; }
HLE_AS(ldn_Scan, "_ZN2nn3ldn4ScanEPNS0_11NetworkInfoEPiiRKNS0_10ScanFilterEi") { if (c->x[1]) *(int*)c->x[1] = 0; c->x[0] = 0; }
HLE_AS(ldn_GetDisconnectReason, "_ZN2nn3ldn19GetDisconnectReasonEv") { c->x[0] = 0; }

// ---------------------------------------------------------------- err (error viewer): log what the game reports
HLE_AS(err_ShowErrorResult, "_ZN2nn3err9ShowErrorENS_6ResultE") {
    u32 r = (u32)c->x[0];
    printf("[err] ShowError(result 0x%x = %04u-%04u)\n", r, 2000 + (r & 0x1ff), (r >> 9) & 0x1fff); fflush(stdout);
}
HLE_AS(err_ShowErrorCode, "_ZN2nn3err9ShowErrorENS0_9ErrorCodeE") {
    printf("[err] ShowError(code %04u-%04u)\n", (u32)c->x[0], (u32)(c->x[0] >> 32)); fflush(stdout);
}
// guest call chain (frame records x29 -> {prev x29, lr}): where the game built an error
static void guest_backtrace(Ctx* c) {
    u64 fp = c->x[29];
    printf("[err]   called from %llx", (unsigned long long)c->x[30]);
    for (int i = 0; i < 16 && fp && (fp & 7) == 0; i++) {
        u64 lr = ((u64*)fp)[1], prev = ((u64*)fp)[0];
        if (!lr || prev <= fp) { if (lr) printf(" < %llx", (unsigned long long)lr); break; }
        printf(" < %llx", (unsigned long long)lr);
        fp = prev;
    }
    printf("\n");
}
HLE_AS(err_ResultVariantFromCode, "_ZN2nn3err18ErrorResultVariantC1ERKNS0_9ErrorCodeE") {
    const u32* e = (const u32*)c->x[1];
    printf("[err] error code %04u-%04u (lr %llx)\n", e[0], e[1], (unsigned long long)c->x[30]);
    guest_backtrace(c);
    // (Splatoon 2: the converter at main+0x1a5f538 keeps the source result at [x19+4])
    if (c->x[19] > 0x10000) printf("[err]   source result %08x %08x %08x\n", ((u32*)c->x[19])[0], ((u32*)c->x[19])[1], ((u32*)c->x[19])[2]);
    fflush(stdout);
}
HLE_AS(err_ResultVariantFromResult, "_ZN2nn3err18ErrorResultVariantC1ERKNS_6ResultE") {
    u32 r = *(const u32*)c->x[1];
    printf("[err] error result 0x%x = %04u-%04u (lr %llx)\n", r, 2000 + (r & 0x1ff), (r >> 9) & 0x1fff, (unsigned long long)c->x[30]);
    fflush(stdout);
}

// ---------------------------------------------------------------- os random (WebSocket keys, NEX nonces, Pia ids)
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
HLE_AS(os_GenerateRandomBytes, "_ZN2nn2os19GenerateRandomBytesEPvm") {
    BCryptGenRandom(nullptr, (PUCHAR)c->x[0], (ULONG)c->x[1], BCRYPT_USE_SYSTEM_PREFERRED_RNG);
}
#else
#include <sys/random.h>
HLE_AS(os_GenerateRandomBytes, "_ZN2nn2os19GenerateRandomBytesEPvm") {
    u8* p = (u8*)c->x[0]; size_t n = c->x[1];
    while (n) { ssize_t r = getrandom(p, n, 0); if (r <= 0) break; p += r; n -= (size_t)r; }
}
#endif

// ---------------------------------------------------------------- nn::crypto::DecryptAes128Cbc
// AES-128-CBC (no padding) with the key / IV the game passes, through OpenSSL instead of the lifted SDK code. Same
// result; INKSPLASH_DUMP_SAVE=<dir> also writes every decrypted buffer to <dir>/decrypt_<n>_<size>.bin (looking inside the
// save without any key: the game decrypts it).
HLE_AS(crypto_DecryptAes128Cbc, "_ZN2nn6crypto16DecryptAes128CbcEPvmPKvmS3_mS3_m") {
    u8* dst = (u8*)c->x[0]; u64 dst_size = c->x[1];
    const u8* key = (const u8*)c->x[2]; u64 key_size = c->x[3];
    const u8* iv = (const u8*)c->x[4]; u64 iv_size = c->x[5];
    const u8* src = (const u8*)c->x[6]; u64 src_size = c->x[7];
    u64 n = (src_size < dst_size ? src_size : dst_size) & ~15ull;
    if (key_size != 16 || iv_size != 16 || !n) { c->x[0] = 0; return; }
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    int outl = 0, fin = 0;
    EVP_DecryptInit_ex(ctx, EVP_aes_128_cbc(), nullptr, key, iv);
    EVP_CIPHER_CTX_set_padding(ctx, 0);
    EVP_DecryptUpdate(ctx, dst, &outl, src, (int)n);
    EVP_DecryptFinal_ex(ctx, dst + outl, &fin);
    EVP_CIPHER_CTX_free(ctx);
    if (const char* d = getenv("INKSPLASH_DUMP_SAVE")) {
        static std::atomic<int> k{0};
        char path[1024]; snprintf(path, sizeof path, "%s/decrypt_%02d_%llx.bin", d, k++, (unsigned long long)n);
        if (FILE* f = fopen(path, "wb")) { fwrite(dst, 1, n, f); fclose(f); printf("[crypto] decrypted %llu bytes -> %s\n", (unsigned long long)n, path); }
    }
    c->x[0] = n;
}

// ---- matchmaking countdown (2026-12-04, 2026-12-06): 0x36e150 is the online matching sequence's cMatching state (main
// 5.5.2; state ids: 0xc cMatching, 0x10 cMatchClosing, 0x18 cTimeout). It moves to cMatchClosing when FUN_710036d574 holds:
// a full session, or the "close now" flag [this+0xb8] bit 0x100 (the game then starts with the players present: at least
// 2 stations, all ready for 30 frames). The countdown the game shows at the top right is the timer object [this+0x70]
// (+0x18: frames left, +0x24: running flags); Salmon Run's sequence raises "close now" when its timer reaches 0
// (0x373a64), versus matchmaking goes to cTimeout instead (0x36e2e0), and the match never started without 8 players.
// Hooked (gen.py --hook 36e150): when that timer is at 0 the host raises "close now", and cTimeout is held off (the timer
// reads 1 frame during the state's own update) so every client waits for the host's close; nothing starts before the
// countdown ends (a full session still starts at once, as in the game). INKSPLASH_MATCH_COUNTDOWN=0: the game's behaviour.
// Only a countdown seen running in this stay in cMatching can end (2026-12-29): the players of a battle come back here with
// the timer of the previous round, still at 0 until the host's new one arrives (0x37a06c publishes it through the session's
// clones, a frame or more later). Taken for an ended countdown, the next battle started at once and the session was open to
// other players for 1-2 s instead of 90. Should no new countdown come within a second, the host starts it.
// Nobody else at the end: a battle alone, unless the server knows of other players in the same mode (GET /api/match/others,
// asked shortly before): then the game searches again by itself (state 0x19 cDisconnectReAutoMatch, then 2), up to 4 times.
// Two groups one battle out of step never met otherwise.
namespace {
u64 fes_call(Ctx* c, u32 fn, u64 a = 0, u64 b = 0);
std::atomic<int> g_others{-1};   // -1: not asked, or the server has not answered
void ask_others() {
    g_others = -1;
    std::thread([] {
        std::string body, tok = inks_account_token();
        if (!tok.empty() && inks_api("GET", "/api/match/others", tok, "", &body) == 200) g_others = atoi(body.c_str());
    }).detach();
}
}
#ifdef __ANDROID__
void (*f_36e150_orig)(Ctx* __restrict);   // (rt_main.cpp game_lib_load)
#else
void f_36e150_orig(Ctx* __restrict c) __attribute__((weak));
#endif
void gw_waiting(Ctx* c, u64 me);
void gw_test_why(Ctx* c, u64 me);   // hle_greatwar.cpp
void hook_f_36e150(Ctx* __restrict c) {
    if (!f_36e150_orig) return;
    gw_waiting(c, c->x[0]);
    gw_test_why(c, c->x[0]);
    using clk = std::chrono::steady_clock;
    static const bool on = [] {
        const char* e = getenv("INKSPLASH_MATCH_COUNTDOWN");
        bool v = !(e && *e && atoi(e) == 0);
        printf("[match] matchmaking countdown: %s\n", v ? "the match starts with the players present when the game's countdown ends"
                                                         : "off (the game's behaviour: full sessions only, timeout at 0)");
        return v;
    }();
    static u64 seq = 0;
    static clk::time_point t0, last, restarted;
    static bool ran = false, asked = false;
    static int again = 0;
    const u64 me = c->x[0];
    const auto now = clk::now();
    if (me != seq || now - last > std::chrono::seconds(1)) {   // (a new stay in cMatching)
        if (now - last > std::chrono::minutes(2)) again = 0;
        seq = me; t0 = restarted = now;
        ran = asked = false;
    }
    last = now;
    const u64 tm = on ? ld64(me + 0x70) : 0;
    const u32 fl = tm ? ld32(tm + 0x24) : 0, left = tm ? ld32(tm + 0x18) : 0;
    const bool running = tm && (fl >> 24) && (fl & 0xff);
    if (running && left) ran = true;
    static const char* const tcd = getenv("INKSPLASH_TEST_COUNTDOWN");   // (tests: at most this many frames before the battle)
    static clk::time_point tcd_at;
    if (tcd && tm && left > (u32)atoi(tcd) + 60 && now - tcd_at > std::chrono::seconds(2)) {
        tcd_at = now;
        const Ctx keep = *c;
        st32(tm + 0x10, (u32)atoi(tcd));
        fes_call(c, 0x37a06c, tm);
        *c = keep;
    }
    const bool ended = running && !left && ran, stale = running && !left && !ran;
    if (stale && now - restarted > std::chrono::seconds(1)) {
        if (restarted == t0) printf("[match] no new countdown after %.1f s: starting it\n", std::chrono::duration<double>(now - t0).count());
        restarted = now;
        const Ctx keep = *c;
        st32(tm + 0x10, 5400);
        fes_call(c, 0x37a06c, tm);   // (the host's clone only)
        *c = keep;
    }
    {   // the timer as the game keeps it, every ~10 s in cMatching (the first reports check the offsets above)
        static u64 calls = 0;
        static int nlog = 0;
        if (tm && calls++ % 600 == 0 && nlog < 40) {
            nlog++;
            printf("[match] game countdown: %u of %u frames left, flags %08x, players %u-%u\n", left, ld32(tm + 0x10), fl,
                   ld32(me + 0x7c), ld32(me + 0x80));
        }
    }
    auto alone = [&] { const Ctx keep = *c; const u32 n = (u32)fes_call(c, 0x19f294c); *c = keep; return n <= 1; };
    if (ran && !asked && left < 300 && alone()) { asked = true; ask_others(); }
    if (ended && asked && again < 4 && g_others > 0 && alone()) {
        again++;
        printf("[match] nobody came, %d other player(s) in this mode: searching again (%d)\n", g_others.load(), again);
        ran = asked = false;
        const Ctx keep = *c;
        fes_call(c, 0x19f8578, me + 8, 0x19);
        *c = keep;
        return;
    }
    // safety net: the game's own timeout test above is what fires; should it never hold (a countdown the game does not run),
    // the old rule after 200 s in cMatching (the game's countdowns are 90 s), logged, so matches still start below 8 players
    const bool late = on && !ended && now - t0 >= std::chrono::seconds(200);
    if (ended || late) {
        u32 f = ld32(me + 0xb8);
        if (!(f & 0x100)) {
            st32(me + 0xb8, f | 0x100);   // (read by FUN_710036d574 on the host only)
            printf(ended ? "[match] countdown over: the match starts with the players present\n"
                         : "[match] 200 s in matchmaking without the game's countdown ending: the match starts with the players present\n");
        }
    }
    if (ended || stale) st32(tm + 0x18, 1);   // (not cTimeout while the close, or the new countdown, is pending)
    f_36e150_orig(c);
    if ((ended || stale) && ld32(tm + 0x18) == 1) st32(tm + 0x18, 0);   // (the display stays at 0)
}

// ---- Splatfest with teams of fewer than 4 (2026-12-25). In a Splatfest the same sequence has two steps: a team of one camp
// is gathered in cMatching, then its host looks for the other camp's team (cMoveJointReady 0xd, cMoveJoint 0xe,
// cJointMatching 0xf: game mode 13 on the server). Every step wants full teams: entering 0xd with fewer than [this+0x80] = 4
// players is error 0x30d4c ("a communication error"), a team whose size is not [this+0x80] is a lost team mate (0x1a), and
// 0xf waits for [this+0x84] = 8 players, all of them "ready" (= seeing 8). With few players online no Splatfest battle ever
// started, whatever the countdown above did. So, for a sequence with that second step ([this+0x8a]):
//  - 0xd takes the players present when the team was closed as the team's size;
//  - 0xf is complete when the two teams are joined and every player of the joint session is connected (full teams: the same
//    8 as before). Nobody on the other side before the countdown's end: the game's own "not enough players" message.
// These states are only called through the function table, so they are replaced there (no gen.py --hook, main unchanged).
// 0xe and 0xf are the game's code (0x36b82c, 0x36b964) call for call, with the two sizes above.
namespace {
u64 fes_call(Ctx* c, u32 fn, u64 a, u64 b) {
    const u64 lr = c->x[30];
    c->x[0] = a; c->x[1] = b;
    call_ind(c, FTAB_BASE + fn);
    c->x[30] = lr;
    return c->x[0];
}
bool fes_test(Ctx* c, u32 fn, u64 a = 0, u64 b = 0) { return fes_call(c, fn, a, b) & 1; }
u64 fes_session() { return ld64(ld64(ld64(FTAB_BASE + 0x2cff338)) + 0x458); }     // the network session object
u32 fes_present(Ctx* c) { return (u32)fes_call(c, 0x19f294c); }                   // connected stations
u32 fes_participants(Ctx* c) { return (u32)fes_call(c, 0x19f2984); }              // players of the joint session (server)
GuestFn fes_orig_ready, fes_orig_move, fes_orig_match;
u32 fes_full = 4;                                                                 // [this+0x80] before it was lowered

void fes_state(Ctx* c, u64 me, u32 state) {
    if (state != 0x11) st32(me + 0x80, fes_full);                                 // (back to the search: a full team again)
    fes_call(c, 0x19f8578, me + 8, state);
}

// The joint session's steps (0x36d250). It reads a team size of 2 as League pairs, which need 4 teams: hidden from it once
// both teams are in, so a team of 2 needs one opponent team like any other.
void fes_joint_step(Ctx* c, u64 me) {
    const u32 n = ld32(me + 0x80);
    if (n == 2 && (s32)fes_call(c, 0x1949328, fes_session(), 0) >= 2) st32(me + 0x80, 4);
    fes_call(c, 0x36d250, me);
    st32(me + 0x80, n);
}

void fes_enter_ready(Ctx* c) {                                                    // 0xd, entry (0x36b6b0)
    const u64 me = c->x[0];
    const u32 n = ld32(me + 0x9c), full = ld32(me + 0x80);
    fes_full = full;
    const bool small = ld8(me + 0x8a) && n >= 1 && n < full;
    if (small) {
        st32(me + 0x80, n);
        printf("[match] Splatfest: a team of %u goes looking for opponents\n", n);
    }
    fes_orig_ready(c);
    if (small && n == 2) st32(fes_session() + 0xf8, 2);                           // (teams in a battle: 4 with League pairs)
}

void fes_move(Ctx* c) {                                                           // 0xe (0x36b82c)
    const u64 me = c->x[0];
    if (!ld8(me + 0x8a)) return fes_orig_move(c);
    if (fes_test(c, 0x399b24) || !fes_test(c, 0x36d484, me)) { st32(me + 0xac, 0); return; }
    if (!ld32(me + 0xac)) {
        c->sp -= 0x20;
        const u64 tmp = c->sp + 8;
        fes_call(c, 0x370164, tmp);
        fes_call(c, 0x370a88, ld64(me + 0x58), tmp);
        c->sp += 0x20;
        fes_call(c, (u32)(ld64(ld64(me) + 0x10) - FTAB_BASE), me);
        fes_call(c, 0x39977c, 1);
    }
    const u32 frames = ld32(me + 0xac);
    st32(me + 0xac, frames + 1);
    if ((s32)frames < 0x13) return;
    if (fes_test(c, 0x19f29a0)) {
        const u64 tm = ld64(me + 0x70);
        if (!ld8(tm + 0x26)) { fes_call(c, 0x37a058, tm); st8(tm + 0x25, 1); st8(tm + 0x26, 1); }
        fes_joint_step(c, me);
    }
    if (fes_test(c, 0x36da68, me)) {
        fes_call(c, 0x370b50, ld64(me + 0x58), 0);
        st32(me + 0xb8, ld32(me + 0xb8) & ~0x800u);
        fes_call(c, 0x39977c, 2);
        fes_call(c, 0x19f8578, me + 8, 0xf);
    } else if (fes_test(c, 0x36d988, me)) {
        fes_state(c, me, 0x1a);
    }
    if ((s32)ld32(me + 0xac) >= 0xe10) fes_call(c, 0x19f31a0, 0x30d4b);
}

void fes_match(Ctx* c) {                                                          // 0xf (0x36b964)
    const u64 me = c->x[0];
    if (!ld8(me + 0x8a)) return fes_orig_match(c);
    const u32 full = ld32(me + 0x84);
    // both teams here, whatever their sizes: everyone in the joint session is connected, and it is more than our own team
    const u32 total = fes_present(c);
    const bool all = total > ld32(me + 0x80) && total == fes_participants(c);
    const u32 want = std::min(std::min(ld32(me + 0x7c), full), all ? total : 8u);
    bool check = false, fixed = false;
    if (fes_test(c, 0x19f29a0)) {
        const u64 tm = ld64(me + 0x70);
        if (!ld8(tm + 0x26)) { st8(tm + 0x25, 1); fes_call(c, 0x37a0a4, tm); st8(tm + 0x26, 1); }
        if (fes_test(c, 0x399a58)) {
            fes_joint_step(c, me);
            st32(me + 0x84, want);
            const bool complete = fes_test(c, 0x36d6c8, me);                      // (step 4 = joined, everyone ready)
            st32(me + 0x84, full);
            if (complete) {
                printf("[match] Splatfest: both teams are here, %u players\n", total);
                fes_call(c, 0x399ad4, 0, 1);
                fixed = fes_test(c, 0x399a88, 0);
            } else check = true;
        }
    } else if (fes_test(c, 0x399a58)) {
        fixed = fes_test(c, 0x399a88, 0);
        check = !fixed;
    }
    if (check && fes_test(c, 0x36d988, me)) fes_state(c, me, 0x1a);
    if (fixed) {
        fes_state(c, me, 0x11);
    } else {
        const u64 tm = ld64(me + 0x70);
        const u32 fl = ld32(tm + 0x24);
        if ((fl >> 24) && (fl & 0xff) && ld32(tm + 0x18) == 0) fes_state(c, me, 0x18);
    }
    fes_call(c, 0x36cf20, me);
    const u32 n = std::max(fes_present(c), want);
    fes_call(c, 0x370b50, ld64(me + 0x58), ld32(ld64(me + 0x60) + 0xd50) == n && ld32(me + 0x9c) == n);
}
}   // namespace

// ---- the news of the two idols at the start (2026-12-29). The game shows them each time it is started. Here: once per
// rotation, so not again when the game is started again before the stages change. The plaza's title page (0x1168c44, once A is
// pressed) asks 0x114cfc4 whether there is news to show; its last answer is yes when the plaza was opened by a start of the game
// (kind 1 at [0x7102cfcf88] + 0x1428). That kind is hidden from it when the news of this rotation were already seen; news of a
// Splatfest or of Salmon Run, the first start and a rotation that changes during the game (0x1149794) are answered before and
// stay as they are. INKSPLASH_NEWS_ONCE=0: the game's behaviour.
const char* fs_user_dir();   // (hle_fs.cpp)
namespace {
GuestFn news_orig_title, news_orig_start;
long long news_seen = -1;   // the last rotation whose news were shown (stages change every 2 hours, UTC)
long long news_rotation() { return (long long)time(nullptr) / 7200; }
std::string news_file() { return std::string(fs_user_dir()) + "/news_seen.txt"; }
int plaza_state(u64 plaza) { const u64 sm = plaza ? ld64(plaza + 0x340) : 0; return sm ? (int)ld32(sm + 0x10) : -1; }   // (5: cNews)
void news_shown() {
    news_seen = news_rotation();
    if (FILE* f = fopen(news_file().c_str(), "w")) { fprintf(f, "%lld\n", news_seen); fclose(f); }
}
void news_title(Ctx* c) {
    const u64 link = ld64(c->x[0] + 0x10), plaza = link ? ld64(link + 0x20) : 0;
    const u64 p = ld64(0x7102cfcf88ull), start = p ? ld64(p) : 0;
    const int before = plaza_state(plaza);
    const bool skip = start && ld32(start + 0x1428) == 1 && news_seen == news_rotation();
    if (skip) st32(start + 0x1428, 0);
    news_orig_title(c);
    if (skip && ld32(start + 0x1428) == 0) st32(start + 0x1428, 1);
    const int now = plaza_state(plaza);
    if (now == before) return;
    if (now == 5) news_shown();
    else if (skip) printf("[news] the news of this rotation were already seen: straight to the Square\n");
}
void news_start(Ctx* c) {
    const u64 plaza = c->x[0];
    news_orig_start(c);
    if (plaza_state(plaza) == 5) news_shown();
}
void news_install() {
    if (const char* e = getenv("INKSPLASH_NEWS_ONCE"); e && *e == '0') return;
    GuestFn &title = g_ftab[0x1168c44 >> 2], &start = g_ftab[0x1149794 >> 2];
    if (!title || !start) { printf("[news] the plaza's title page was not found\n"); return; }
    if (FILE* f = fopen(news_file().c_str(), "r")) { if (fscanf(f, "%lld", &news_seen) != 1) news_seen = -1; fclose(f); }
    news_orig_title = title; news_orig_start = start;
    title = news_title; start = news_start;
}
}   // namespace

// ---- texts that stayed empty for the rest of the game (2026-12-30, on two busy cores). The letters are drawn by a thread of their own
// (UpdateTextureCacheThread). 0x18646dc sends it a message (from 0x18647a8, by sead::Thread's table), then notes "at work" in the
// thread's object (+0x108) and "asked" in its own (+0x54: letters to draw, +0x55: asked); the thread clears "at work" when it is done.
// When the main thread loses its processor between the message and the note, the thread is done before: "at work" stays for good and no
// letter is ever drawn again. On the console the main thread is not interrupted there. Here the notes are written before the message,
// and the game is told that it was not sent, so that it does not write them again. INKSPLASH_TEST_LETTERS=<0 | 1>: the game's own way (0)
// or this one (1), with the main thread held after each message.
namespace {
GuestFn letters_orig_send;
int letters_test = -1;
void letters_send(Ctx* c) {
    const u64 self = c->x[19], thread = c->x[0];
    if (c->x[30] != 0x71018647acull || ld64(self + 0x40) != thread) return letters_orig_send(c);
    if (letters_test == 0) { letters_orig_send(c); std::this_thread::sleep_for(std::chrono::milliseconds(30)); return; }
    const auto asked = ld16(self + 0x54);
    st8(thread + 0x108, 1);
    st16(self + 0x54, 0x100);
    letters_orig_send(c);
    if (!(c->x[0] & 1)) { st8(thread + 0x108, 0); st16(self + 0x54, (u16)asked); }   // (its queue is full: again at the next frame, as before)
    else if (letters_test == 1) std::this_thread::sleep_for(std::chrono::milliseconds(30));
    c->x[0] = 0;
}
void letters_install() {
    if (const char* e = getenv("INKSPLASH_TEST_LETTERS"); e && *e) letters_test = atoi(e);
    GuestFn& send = g_ftab[0x1733388 >> 2];
    if (!send) { printf("[text] the letters' thread was not found\n"); return; }
    letters_orig_send = send; send = letters_send;
}
}   // namespace

// rt_main.cpp, once the function table is filled. INKSPLASH_FEST_SMALL_TEAMS=0: the game's behaviour (teams of 4 only).
void online_install_states() {
    news_install();
    letters_install();
    if (const char* e = getenv("INKSPLASH_FEST_SMALL_TEAMS"); e && *e == '0') return;
    GuestFn &ready = g_ftab[0x36b6b0 >> 2], &move = g_ftab[0x36b82c >> 2], &match = g_ftab[0x36b964 >> 2];
    if (!ready || !move || !match) { printf("[match] Splatfest states not found: teams of 4 only\n"); return; }
    fes_orig_ready = ready; fes_orig_move = move; fes_orig_match = match;
    ready = fes_enter_ready; move = fes_move; match = fes_match;
}

// ---- plaza posts over other players' heads (2026-12-05): the Square's people manager (0xf4448c builds its lists when the
// Square loads) takes the players to show from the save (recent players, [this+0x10]; and [this+0x30]) and later adds
// the downloaded posts ([this+0x50], 0xf44d6c), dropping every post whose player (key at +0x140 of the 0x1a0-byte
// player record) is already in the save's lists. Only those post players carry the drawing (kind 2, 0xf3f78c looks
// the post up by that key); a recent player never does. With few players online, the posters are the recent players
// too, and no drawing was ever shown. Hooked (gen.py --hook f4448c): after the lists are built, the save's entries
// for players with a downloaded post (the posts manager's lists 0-2, key at +0x160 of each) are dropped instead, so
// those players come as post players, with their drawing.
#ifdef __ANDROID__
void (*f_f4448c_orig)(Ctx* __restrict);   // (rt_main.cpp game_lib_load)
#else
void f_f4448c_orig(Ctx* __restrict c) __attribute__((weak));
#endif
void hook_f_f4448c(Ctx* __restrict c) {
    if (!f_f4448c_orig) return;
    const u64 self = c->x[0];
    f_f4448c_orig(c);
    const u64 got = ld64(0x7102cfeac0ull);                  // the posts manager (Cmn::CoconutMgr side, main 5.5.2)
    const u64 mgr = got ? ld64(got) : 0;
    const u64 pm = mgr ? ld64(mgr + 0x248) : 0;
    if (!self || !pm) return;
    std::vector<u64> keys;
    for (int l = 0; l < 3; l++) {
        const u64 list = pm + 0x68 + l * 0x10;
        const int n = (int)ld32(list);
        const u64 arr = ld64(list + 8);
        for (int i = 0; i < n && i < 64 && arr; i++)
            if (u64 s = ld64(arr + i * 8)) keys.push_back(ld64(s + 0x160));
    }
    if (keys.empty()) return;
    int dropped = 0;
    for (u64 lst : {self + 0x10, self + 0x30}) {                // {int count, int capacity, u64 items, u64 free nodes}
        int n = (int)ld32(lst);
        const u64 arr = ld64(lst + 8);
        for (int i = 0; i < n && arr;) {
            const u64 e = ld64(arr + i * 8);
            if (!e || std::find(keys.begin(), keys.end(), ld64(e + 0x140)) == keys.end()) { i++; continue; }
            st64(e, ld64(lst + 0x10));                          // (the node back to the free list, like the game does)
            st64(lst + 0x10, e);
            for (int j = i; j + 1 < n; j++) st64(arr + j * 8, ld64(arr + (j + 1) * 8));
            st32(lst, (u32)--n);
            dropped++;
        }
    }
    if (dropped) printf("[plaza] %d recent player(s) with a post come as post players (drawing shown)\n", dropped);
}

#include "discord_rpc.inc"
