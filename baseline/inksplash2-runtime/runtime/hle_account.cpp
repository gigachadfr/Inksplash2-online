// HLE: nn::account with one local user (preselected at launch, like a single-profile console).
#include "hle.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <mutex>
#include <map>

// ---- online identity (Inksplash2 server, Discord login)
// The launcher's login step writes the account file (INKSPLASH_ACCOUNT_FILE), "key=value" lines:
//   nsa_id=<16 hex digits>   the network service account id our server assigned
//   name=<nickname>          shown in game (Discord name), at most 16 characters and 32 bytes
//   token=<id token>         short-lived token our server signed; the NEX login hands it back to the server
// Online needs INKSPLASH_SERVER_IP (hle_net.cpp) and this file; without them the user has no linked account.
namespace {
struct OnlineAccount { bool ok = false; u64 nsa_id = 0; std::string name, token; };
std::mutex g_acc_m;
OnlineAccount g_acc;
bool g_acc_loaded;
}
static const OnlineAccount& online_account(bool reload = false) {
    std::lock_guard<std::mutex> l(g_acc_m);
    if (g_acc_loaded && !reload) return g_acc;
    g_acc_loaded = true;
    g_acc = OnlineAccount{};
    const char* ip = getenv("INKSPLASH_SERVER_IP");
    const char* path = getenv("INKSPLASH_ACCOUNT_FILE");
    if (!ip || !*ip) return g_acc;
    if (!path || !*path) { printf("[account] online: no INKSPLASH_ACCOUNT_FILE (log in first)\n"); return g_acc; }
    FILE* f = fopen(path, "r");
    if (!f) { printf("[account] online: %s missing (log in first)\n", path); return g_acc; }
    char line[8192];
    while (fgets(line, sizeof line, f)) {
        size_t n = strcspn(line, "\r\n"); line[n] = 0;
        char* eq = strchr(line, '='); if (!eq) continue;
        *eq = 0; const char* v = eq + 1;
        if (!strcmp(line, "nsa_id")) g_acc.nsa_id = strtoull(v, nullptr, 16);
        else if (!strcmp(line, "name")) g_acc.name = v;
        else if (!strcmp(line, "token")) g_acc.token = v;
    }
    fclose(f);
    g_acc.ok = g_acc.nsa_id && !g_acc.token.empty();
    printf("[account] online account %s: %s (nsa id %016llx)\n", g_acc.ok ? "ready" : "INCOMPLETE", g_acc.name.c_str(),
           (unsigned long long)g_acc.nsa_id);
    return g_acc;
}
// (hle_online.cpp: friends / presence requests to our server)
std::string inks_account_token() { return online_account().token; }
u64 inks_account_nsa() { return online_account().nsa_id; }
static const char* online_nickname() { const OnlineAccount& a = online_account(); return a.name.empty() ? nullptr : a.name.c_str(); }

static const u64 kUid[2] = { 0x0123456789ABCDEFull, 0x0FEDCBA987654321ull };   // nn::account::Uid {u64,u64}

HLE_AS(acc_Initialize, "_ZN2nn7account10InitializeEv") { }
// UserHandle is {u64 id, u64 ptr, u64 ...}; we only need it to be non-null and recognisable
HLE_AS(acc_TryOpenPreselectedUser, "_ZN2nn7account22TryOpenPreselectedUserEPNS0_10UserHandleE") {
    u64* h = (u64*)c->x[0]; h[0] = kUid[0]; h[1] = kUid[1]; h[2] = 1;
    c->x[0] = 1;
}
HLE_AS(acc_CloseUser, "_ZN2nn7account9CloseUserERKNS0_10UserHandleE") { }
HLE_AS(acc_GetUserId, "_ZN2nn7account9GetUserIdEPNS0_3UidERKNS0_10UserHandleE") {
    u64* u = (u64*)c->x[0]; u[0] = kUid[0]; u[1] = kUid[1]; c->x[0] = 0;
}
HLE_AS(acc_GetUserExistence, "_ZN2nn7account16GetUserExistenceEPbRKNS0_3UidE") { *(u8*)c->x[0] = 1; c->x[0] = 0; }
HLE_AS(acc_GetNickname, "_ZN2nn7account11GetNicknameEPNS0_8NicknameERKNS0_3UidE") {   // Nickname = char[33]
    char* n = (char*)c->x[0]; memset(n, 0, 33);
    const char* nm = online_nickname();
    memcpy(n, nm ? nm : "Link", strnlen(nm ? nm : "Link", 32)); c->x[0] = 0;
}

// ---- other local-user calls
HLE_AS(acc_OpenPreselectedUser, "_ZN2nn7account19OpenPreselectedUserEPNS0_10UserHandleE") {
    u64* h = (u64*)c->x[0]; h[0] = kUid[0]; h[1] = kUid[1]; h[2] = 1;
}
HLE_AS(acc_OpenUser, "_ZN2nn7account8OpenUserEPNS0_10UserHandleERKNS0_3UidE") {
    u64* h = (u64*)c->x[0]; h[0] = kUid[0]; h[1] = kUid[1]; h[2] = 1; c->x[0] = 0;
}
HLE_AS(acc_ListAllUsers, "_ZN2nn7account12ListAllUsersEPiPNS0_3UidEi") {
    int* n = (int*)c->x[0]; u64* u = (u64*)c->x[1]; int max = (int)c->x[2];
    if (u && max > 0) { u[0] = kUid[0]; u[1] = kUid[1]; }
    if (n) *n = max > 0 ? 1 : 0;
    c->x[0] = 0;
}
// no profile picture (account "user has no image" style failure)
HLE_AS(acc_LoadProfileImage, "_ZN2nn7account16LoadProfileImageEPmPvmRKNS0_3UidE") {
    if (c->x[0]) *(u64*)c->x[0] = 0;
    c->x[0] = (u64)((20u << 9) | 124);
}

// ---- network service account (our server's account)
static std::map<u64, u32> g_async;   // AsyncContext* -> result
static void async_set(u64 ctx, u32 r) { std::lock_guard<std::mutex> l(g_acc_m); g_async[ctx] = r; }
static constexpr u32 kAccNsaUnavailable = (280u << 9) | 124;   // "network service account not available"
HLE_AS(acc_IsNsaAvailable, "_ZN2nn7account32IsNetworkServiceAccountAvailableEPbRKNS0_10UserHandleE") {
    *(u8*)c->x[0] = online_account().ok ? 1 : 0; c->x[0] = 0;
}
HLE_AS(acc_EnsureNsaAvailable, "_ZN2nn7account36EnsureNetworkServiceAccountAvailableERKNS0_10UserHandleE") {
    c->x[0] = online_account().ok ? 0 : kAccNsaUnavailable;
}
HLE_AS(acc_GetNsaId, "_ZN2nn7account26GetNetworkServiceAccountIdEPNS0_23NetworkServiceAccountIdERKNS0_10UserHandleE") {
    const OnlineAccount& a = online_account();
    *(u64*)c->x[0] = a.nsa_id; c->x[0] = a.ok ? 0 : kAccNsaUnavailable;
}
// The id token "cache" is the account file, re-read each time the game asks for a fresh one (the launcher refreshes it).
HLE_AS(acc_EnsureIdTokenCacheAsync, "_ZN2nn7account44EnsureNetworkServiceAccountIdTokenCacheAsyncEPNS0_12AsyncContextERKNS0_10UserHandleE") {
    const OnlineAccount& a = online_account(true);
    printf("[account] id token requested: %s\n", a.ok ? "ok" : "no account");
    if (c->x[0]) async_set(c->x[0], a.ok ? 0 : kAccNsaUnavailable);
    c->x[0] = a.ok ? 0 : kAccNsaUnavailable;
}
HLE_AS(acc_LoadIdTokenCache, "_ZN2nn7account37LoadNetworkServiceAccountIdTokenCacheEPmPcmRKNS0_10UserHandleE") {
    const OnlineAccount& a = online_account();
    u64* out = (u64*)c->x[0]; char* buf = (char*)c->x[1]; u64 cap = c->x[2];
    if (!a.ok) { if (out) *out = 0; c->x[0] = kAccNsaUnavailable; return; }
    u64 n = a.token.size() < cap ? a.token.size() : cap ? cap - 1 : 0;
    if (buf && cap) { memcpy(buf, a.token.data(), n); buf[n] = 0; }
    if (out) *out = n;
    c->x[0] = 0;
}
// AsyncContext: every request completes immediately; its result is kept host-side (the guest object is not touched).
void hle_sysevent_init(u64 ev, bool autoclear);
void hle_sysevent_signal(u64 ev);
HLE_AS(acc_AsyncCtor, "_ZN2nn7account12AsyncContextC1Ev") { async_set(c->x[0], 0); }
HLE_AS(acc_AsyncDtor, "_ZN2nn7account12AsyncContextD1Ev") { std::lock_guard<std::mutex> l(g_acc_m); g_async.erase(c->x[0]); }
HLE_AS(acc_AsyncHasDone, "_ZN2nn7account12AsyncContext7HasDoneEPb") { *(u8*)c->x[1] = 1; c->x[0] = 0; }
HLE_AS(acc_AsyncGetResult, "_ZN2nn7account12AsyncContext9GetResultEv") {
    std::lock_guard<std::mutex> l(g_acc_m); auto it = g_async.find(c->x[0]); c->x[0] = it == g_async.end() ? 0 : it->second;
}
HLE_AS(acc_AsyncCancel, "_ZN2nn7account12AsyncContext6CancelEv") { c->x[0] = 0; }
HLE_AS(acc_AsyncGetSystemEvent, "_ZN2nn7account12AsyncContext14GetSystemEventEPNS_2os11SystemEventE") {
    hle_sysevent_init(c->x[1], false); hle_sysevent_signal(c->x[1]); c->x[0] = 0;
}
