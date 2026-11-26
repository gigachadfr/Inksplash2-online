// HLE: the console online services Splatoon 2 touches besides NEX/Pia: friends (presence, play history), pctl
// (parental controls: free communication allowed). Friends are not implemented yet: empty list, nothing to notify.
#include "hle.h"
#include <cstring>
#include <cstdio>

void hle_sysevent_init(u64 ev, bool autoclear);

HLE_AS(pctl_CheckFreeCommunicationPermission, "_ZN2nn4pctl32CheckFreeCommunicationPermissionEb") { c->x[0] = 1; }

HLE_AS(fr_Initialize, "_ZN2nn7friends10InitializeEv") { }
HLE_AS(fr_SetAllocator, "_ZN2nn7friends12SetAllocatorEPFPvmEPFvS1_mE") { }
HLE_AS(fr_FriendCtor, "_ZN2nn7friends6FriendC1Ev") { }
HLE_AS(fr_GetFriendList, "_ZN2nn7friends13GetFriendListEPiPNS0_6FriendERKNS_7account3UidEiiRKNS0_12FriendFilterE") {
    if (c->x[0]) *(int*)c->x[0] = 0; c->x[0] = 0;
}
HLE_AS(fr_UpdateFriendInfo, "_ZN2nn7friends16UpdateFriendInfoEPNS0_6FriendERKNS_7account3UidEPKNS3_23NetworkServiceAccountIdEi") { c->x[0] = 0; }
// PlayHistoryRegistrationKey = 0x40 bytes (opaque, signed by the friends service on a console)
HLE_AS(fr_GetPlayHistoryRegistrationKey, "_ZN2nn7friends29GetPlayHistoryRegistrationKeyEPNS0_26PlayHistoryRegistrationKeyERKNS_7account3UidEb") {
    memset((void*)c->x[0], 0, 0x40); c->x[0] = 0;
}
HLE_AS(fr_AddPlayHistory, "_ZN2nn7friends14AddPlayHistoryERKNS_7account3UidERKNS0_26PlayHistoryRegistrationKeyERKNS0_15InAppScreenNameESA_") { c->x[0] = 0; }
HLE_AS(fr_DeclareOpen, "_ZN2nn7friends28DeclareOpenOnlinePlaySessionERKNS_7account3UidE") { c->x[0] = 0; }
HLE_AS(fr_DeclareClose, "_ZN2nn7friends29DeclareCloseOnlinePlaySessionERKNS_7account3UidE") { c->x[0] = 0; }
HLE_AS(fr_NqCtor, "_ZN2nn7friends17NotificationQueueC1Ev") { }
HLE_AS(fr_NqDtor, "_ZN2nn7friends17NotificationQueueD1Ev") { }
HLE_AS(fr_NqInitialize, "_ZN2nn7friends17NotificationQueue10InitializeERKNS_7account3UidE") { c->x[0] = 0; }
HLE_AS(fr_NqGetSystemEvent, "_ZN2nn7friends17NotificationQueue14GetSystemEventEv") {   // never signalled: no notification
    static u8 ev[0x40]; static bool init; if (!init) { init = true; hle_sysevent_init((u64)ev, false); }
    c->x[0] = (u64)ev;
}
HLE_AS(fr_NqPop, "_ZN2nn7friends17NotificationQueue3PopEPNS0_16NotificationInfoE") { c->x[0] = (u64)((3u << 9) | 121); }  // (empty)
HLE_AS(fr_PresenceCtor, "_ZN2nn7friends12UserPresenceC1Ev") { }
HLE_AS(fr_PresenceInitialize, "_ZN2nn7friends12UserPresence10InitializeERKNS_7account3UidE") { c->x[0] = 0; }
HLE_AS(fr_PresenceSetAppValue, "_ZN2nn7friends12UserPresence11SetAppValueEPKcS3_") { c->x[0] = 0; }
HLE_AS(fr_PresenceCommit, "_ZN2nn7friends12UserPresence6CommitEv") { c->x[0] = 0; }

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
        struct stat st; if (stat((p + "/" + nm).c_str(), &st) == 0) *(s64*)(e + 32) = st.st_size;
        md5_file(p + "/" + nm, e + 40);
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
    if (ok) { std::lock_guard<std::mutex> l(g_bcat_m); g_bfile[c->x[0]] = BcatFile{p}; }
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
