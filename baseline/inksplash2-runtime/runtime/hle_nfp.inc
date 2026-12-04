// amiibo (nn::nfp): a virtual NFC reader on controller 1 (included by hle_hid.cpp).
//
// While the game is looking for an amiibo (StartDetection: the amiibo box in the lobby, the equipment menu...), pressing the
// RIGHT STICK (R3, without L3: L3 + R3 is the graphics menu) opens a file dialog: an amiibo dump (.bin, 532/540/572 bytes,
// NTAG215 pages) or a Flipper Zero .nfc (text, "Page N: .."). The menus search all the time, so the dialog no longer opens
// by itself (user 2026-12-05). Cancelled: nothing is put on the reader; R3 again asks again. Not on a pad-less test
// instance (INKSPLASH_NO_PAD: it replays the player's input). INKSPLASH_AMIIBO=<file>: that file every time, no dialog.
//
// What is read from the file is only what an amiibo stores in clear: its serial number (UID) and the model (character,
// variant, type, model number, series: pages 0x15-0x16). The game data area and the owner settings are encrypted with
// console keys we do not have, so the game's own data lives beside the saves instead: <userdata>/amiibo/<UID>.bin (one per
// amiibo, created by CreateApplicationArea, rewritten by Flush). The dump itself is never written. The amiibo always
// reads as registered, nickname = the file name (an owner Mii is not available: zeroed).
//
// States and results follow the real service (switchbrew "NFC services", nn::nfp module 115).

#include <sys/stat.h>
#include <condition_variable>
const char* fs_user_dir();

namespace nfp_hle {

constexpr u32 kModule = 115;
constexpr u32 R(u32 desc) { return kModule | desc << 9; }
constexpr u32 kDeviceNotFound = R(64), kWrongArgument = R(65), kWrongDeviceState = R(73), kNeedCreate = R(128),
              kAccessIdMismatch = R(152), kAlreadyCreated = R(168), kNotAmiibo = R(178);
enum DeviceState : u32 { kInit = 0, kSearching = 1, kTagFound = 2, kTagRemoved = 3, kMounted = 4, kUnavailable = 5 };
constexpr u32 kAreaMax = 0xD8;
constexpr u64 kHandle = 0x4E46500000000001ull;   // ("NFP" + 1: the one reader; any non-zero value)

struct Tag {
    std::string path, name;   // name = the file name without extension (nickname)
    u8 uid[7];
    u8 model[8];              // amiibo id: character (BE), variant, type, model number (BE), series, 0x02
};
struct Area {                 // <userdata>/amiibo/<UID>.bin
    char magic[4];            // "ISA1"
    u32 access_id, size;
    u16 write_counter, year;
    u8 month, day, pad[2];
    u8 data[kAreaMax];
};

std::mutex mu;
bool g_init;
DeviceState g_state = kInit;
bool g_have_tag, g_mounted, g_have_area, g_area_open;
Tag g_tag;
Area g_area;
std::atomic<int> g_dialog{0};   // 1 open
bool g_rs_was_down;              // (R3 edge)
bool g_hinted;                   // (the "press R3" hint, once per search)
u64 now_ms() { return (u64)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
std::string g_picked;           // (dialog thread -> poll) chosen file, "" = cancelled
bool g_picked_ready;

std::string area_path(const Tag& t) {
    char h[16];
    for (int i = 0; i < 7; i++) snprintf(h + 2 * i, 3, "%02X", t.uid[i]);
    return std::string(fs_user_dir()) + "/amiibo/" + h + ".bin";
}

bool read_file(const std::string& p, std::vector<u8>& out) {
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return false;
    out.clear();
    u8 b[4096];
    for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0 && out.size() < (1u << 20);) out.insert(out.end(), b, b + n);
    fclose(f);
    return true;
}

// .nfc (Flipper Zero): "Page 0: 04 A1 B2 ..." lines -> raw pages
bool parse_flipper(const std::vector<u8>& txt, std::vector<u8>& raw) {
    std::string s(txt.begin(), txt.end());
    if (s.find("Filetype: Flipper NFC") == std::string::npos && s.find("Page 0:") == std::string::npos) return false;
    raw.clear();
    size_t at = 0;
    while ((at = s.find("Page ", at)) != std::string::npos) {
        unsigned pg = 0; int used = 0;
        if (sscanf(s.c_str() + at, "Page %u:%n", &pg, &used) == 1 && used && pg < 256) {
            const char* q = s.c_str() + at + used;
            for (int k = 0; k < 4; k++) {
                unsigned v; int u2 = 0;
                if (sscanf(q, " %2x%n", &v, &u2) != 1) { v = 0; u2 = 0; }
                if (raw.size() < (pg + 1) * 4) raw.resize((pg + 1) * 4);
                raw[pg * 4 + k] = (u8)v;
                q += u2;
            }
        }
        at += 5;
    }
    return raw.size() >= 0x5C;
}

bool load_tag(const std::string& path) {
    std::vector<u8> b, raw;
    if (!read_file(path, b)) { printf("[nfp] amiibo %s: cannot read\n", path.c_str()); return false; }
    if (!parse_flipper(b, raw)) raw = b;
    // an amiibo: NTAG215 dump (532 = 135 pages - signature, 540, 572 with the NFC signature) and the amiibo id ending in 02
    if (raw.size() < 0x5C || raw.size() > 1024 || raw[0x5B] != 0x02) {
        printf("[nfp] %s: not an amiibo dump (%zu bytes)\n", path.c_str(), raw.size());
        return false;
    }
    Tag t;
    t.path = path;
    size_t sl = path.find_last_of("/\\"), dot = path.find_last_of('.');
    t.name = path.substr(sl == std::string::npos ? 0 : sl + 1);
    if (dot != std::string::npos && dot > (sl == std::string::npos ? 0 : sl + 1)) t.name = path.substr(sl + 1, dot - sl - 1);
    const u8 uid[7] = {raw[0], raw[1], raw[2], raw[4], raw[5], raw[6], raw[7]};   // (byte 3 = check byte)
    memcpy(t.uid, uid, 7);
    memcpy(t.model, &raw[0x54], 8);
    g_tag = t;
    g_have_area = false;
    std::vector<u8> a;
    if (read_file(area_path(t), a) && a.size() == sizeof(Area) && !memcmp(a.data(), "ISA1", 4)) {
        memcpy(&g_area, a.data(), sizeof g_area);
        g_have_area = g_area.size <= kAreaMax;
    }
    printf("[nfp] amiibo %s: character %02x%02x variant %u type %u model %02x%02x series %u, game data %s\n", t.name.c_str(),
           t.model[0], t.model[1], t.model[2], t.model[3], t.model[4], t.model[5], t.model[6],
           g_have_area ? "found" : "none yet");
    return true;
}

bool save_area() {
    std::string dir = std::string(fs_user_dir()) + "/amiibo";
#ifdef _WIN32
    CreateDirectoryA(fs_user_dir(), nullptr);
    CreateDirectoryA(dir.c_str(), nullptr);
#else
    mkdir(fs_user_dir(), 0755);
    mkdir(dir.c_str(), 0755);
#endif
    std::string p = area_path(g_tag), tmp = p + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) { printf("[nfp] cannot write %s\n", tmp.c_str()); return false; }
    bool ok = fwrite(&g_area, sizeof g_area, 1, f) == 1;
    ok = fclose(f) == 0 && ok;
#ifdef _WIN32
    ok = ok && MoveFileExA(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING);
#else
    ok = ok && rename(tmp.c_str(), p.c_str()) == 0;
#endif
    printf("[nfp] amiibo %s: game data saved (%s)\n", g_tag.name.c_str(), ok ? p.c_str() : "FAILED");
    return ok;
}

void stamp() {
    time_t now = time(nullptr);
    struct tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &now);
#else
    localtime_r(&now, &tmv);
#endif
    g_area.year = (u16)(tmv.tm_year + 1900); g_area.month = (u8)(tmv.tm_mon + 1); g_area.day = (u8)tmv.tm_mday;
}

// ---- file dialog (own thread: the game keeps polling GetDeviceState meanwhile)
#ifdef _WIN32
typedef BOOL(WINAPI* GetOpenFileNameW_t)(void*);
std::string pick_file() {
    static GetOpenFileNameW_t fn = (GetOpenFileNameW_t)(void*)GetProcAddress(LoadLibraryW(L"comdlg32.dll"), "GetOpenFileNameW");
    if (!fn) return "";
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    wchar_t file[1024] = L"";
    struct {   // OPENFILENAMEW
        DWORD lStructSize; HWND hwndOwner; HINSTANCE hInstance; LPCWSTR lpstrFilter; LPWSTR lpstrCustomFilter;
        DWORD nMaxCustFilter, nFilterIndex; LPWSTR lpstrFile; DWORD nMaxFile; LPWSTR lpstrFileTitle; DWORD nMaxFileTitle;
        LPCWSTR lpstrInitialDir, lpstrTitle; DWORD Flags; WORD nFileOffset, nFileExtension; LPCWSTR lpstrDefExt;
        LPARAM lCustData; void* lpfnHook; LPCWSTR lpTemplateName; void* pvReserved; DWORD dwReserved, FlagsEx;
    } ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = GetForegroundWindow();
    ofn.lpstrFilter = L"amiibo (*.bin, *.nfc)\0*.bin;*.nfc\0Tous les fichiers\0*.*\0";
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = file; ofn.nMaxFile = 1024;
    ofn.lpstrTitle = L"Inksplash2 : choisis un amiibo";
    ofn.Flags = 0x00001000 | 0x00000800 | 0x00080000 | 0x00000008;   // FILEMUSTEXIST PATHMUSTEXIST EXPLORER NOCHANGEDIR
    if (!fn(&ofn)) return "";
    char out[4096];
    int n = WideCharToMultiByte(CP_UTF8, 0, file, -1, out, sizeof out, nullptr, nullptr);
    return n > 0 ? std::string(out) : std::string();
}
#else
// The desktop's file picker (xdg-desktop-portal, through SDL) with the game window as its parent, like Discord's: the
// compositor knows it is the game's dialog and floats it over the game, fullscreen included (user 2026-12-03, Hyprland
// tiled the plain zenity window and left fullscreen). SDL shows it from the thread that pumps events (device.c ui_run);
// this dialog thread waits for the answer. No portal: zenity / kdialog below.
extern "C" SDL_Window* ui_window(void);
struct PortalPick { std::mutex m; std::condition_variable cv; bool done = false, failed = false; std::string path; };
static void portal_answer(void* ud, const char* const* files, int) {
    auto* pp = (PortalPick*)ud;
    std::lock_guard<std::mutex> lk(pp->m);
    if (!files) { pp->failed = true; printf("[nfp] file picker (portal): %s\n", SDL_GetError()); }
    else if (files[0]) pp->path = files[0];
    pp->done = true;
    pp->cv.notify_all();
}
static void portal_show(void* ud) {   // (main thread)
    static const SDL_DialogFileFilter filters[] = {{"amiibo (.bin, .nfc)", "bin;nfc"}, {"Tous les fichiers", "*"}};
    SDL_ShowOpenFileDialog(portal_answer, ud, ui_window(), filters, 2, nullptr, false);
}
static bool pick_file_portal(std::string& out) {
    if (getenv("INKSPLASH_NO_PORTAL")) return false;
    auto* pp = new PortalPick;   // (leaked if SDL never answers: the dialog thread stays parked, harmless)
    if (!SDL_RunOnMainThread(portal_show, pp, false)) { delete pp; return false; }
    std::unique_lock<std::mutex> lk(pp->m);
    pp->cv.wait(lk, [&] { return pp->done; });
    bool ok = !pp->failed;
    out = pp->path;
    lk.unlock();
    delete pp;
    return ok;
}
std::string pick_file() {
    std::string picked;
    if (pick_file_portal(picked)) return picked;
    const char* cmds[] = {
        "zenity --file-selection --title='Inksplash2 : choisis un amiibo' --file-filter='amiibo | *.bin *.nfc' "
        "--file-filter='Tous les fichiers | *' 2>/dev/null",
        "kdialog --title 'Inksplash2 : choisis un amiibo' --getopenfilename \"$HOME\" 'amiibo (*.bin *.nfc)' 2>/dev/null"};
    for (const char* cmd : cmds) {
        std::string tool(cmd, strchr(cmd, ' '));
        if (system(("command -v " + tool + " >/dev/null 2>&1").c_str()) != 0) continue;
        FILE* p = popen(cmd, "r");
        if (!p) continue;
        char buf[4096] = "";
        if (!fgets(buf, sizeof buf, p)) buf[0] = 0;
        pclose(p);
        std::string s(buf);
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
        return s;
    }
    printf("[nfp] no file dialog (install zenity or kdialog), or set INKSPLASH_AMIIBO=<file>\n");
    return "";
}
#endif

void open_dialog() {   // (mu held)
    if (g_dialog.exchange(1)) return;
    printf("[nfp] R3: amiibo file dialog\n");
    fflush(stdout);
    std::thread([] {
        std::string f = pick_file();
        std::lock_guard<std::mutex> lk(mu);
        g_picked = f;
        g_picked_ready = true;
        g_dialog = 0;
    }).detach();
}

void poll() {   // (mu held) a chosen file goes on the reader while the game is still searching
    if (!g_picked_ready) return;
    g_picked_ready = false;
    if (g_picked.empty()) {
        printf("[nfp] no amiibo chosen (R3 to try again)\n");
        return;
    }
    if (g_state == kSearching && load_tag(g_picked)) g_have_tag = true, g_state = kTagFound;
}

}  // namespace nfp_hle

using namespace nfp_hle;

HLE_AS(nfp_Initialize, "_ZN2nn3nfp10InitializeEv") {
    std::lock_guard<std::mutex> lk(mu);
    if (!g_init) printf("[nfp] amiibo reader ready (controller 1)\n");
    g_init = true;
    c->x[0] = 0;
}
HLE_AS(nfp_GetState, "_ZN2nn3nfp8GetStateEv") { c->x[0] = g_init ? 1 : 0; }   // 1 Initialized
HLE_AS(nfp_ListDevices, "_ZN2nn3nfp11ListDevicesEPNS0_12DeviceHandleEPii") {
    if (!g_init || (s32)c->x[2] < 1) { if (c->x[1]) *(s32*)c->x[1] = 0; c->x[0] = kDeviceNotFound; return; }
    *(u64*)c->x[0] = kHandle;
    *(s32*)c->x[1] = 1;
    c->x[0] = 0;
}
HLE_AS(nfp_GetNpadId, "_ZN2nn3nfp9GetNpadIdEPjRKNS0_12DeviceHandleE") { *(u32*)c->x[0] = 0; c->x[0] = 0; }   // No1
HLE_AS(nfp_GetDeviceState, "_ZN2nn3nfp14GetDeviceStateERKNS0_12DeviceHandleE") {
    std::lock_guard<std::mutex> lk(mu);
    {   // R3 (right stick click, without L3) while the game searches: the file dialog
        static const bool no_pad = getenv("INKSPLASH_NO_PAD") != nullptr;
        u64 b = g_pad_buttons.load();
        bool down = (b & BtnRS) && !(b & BtnLS);
        if (down && !g_rs_was_down && g_state == kSearching && !no_pad && !g_have_tag) open_dialog();
        g_rs_was_down = down;
    }
    poll();
    c->x[0] = g_state;
}
HLE_AS(nfp_StartDetection, "_ZN2nn3nfp14StartDetectionERKNS0_12DeviceHandleE") {
    std::lock_guard<std::mutex> lk(mu);
    g_state = kSearching;
    g_have_tag = g_mounted = g_area_open = false;
    if (const char* e = getenv("INKSPLASH_AMIIBO"); e && *e) {
        if (load_tag(e)) g_have_tag = true, g_state = kTagFound;
    } else if (!g_hinted) {
        g_hinted = true;
        printf("[nfp] the game is looking for an amiibo: R3 (right stick) to choose a file\n");
    }
    c->x[0] = 0;
}
HLE_AS(nfp_StopDetection, "_ZN2nn3nfp13StopDetectionERKNS0_12DeviceHandleE") {
    std::lock_guard<std::mutex> lk(mu);
    g_state = kInit;
    g_have_tag = g_mounted = g_area_open = false;
    g_hinted = false;
    c->x[0] = 0;
}
HLE_AS(nfp_Mount, "_ZN2nn3nfp5MountERKNS0_12DeviceHandleENS0_9ModelTypeENS0_11MountTargetE") {
    std::lock_guard<std::mutex> lk(mu);
    if (!g_have_tag || (g_state != kTagFound && g_state != kMounted)) { c->x[0] = kWrongDeviceState; return; }
    g_state = kMounted; g_mounted = true; g_area_open = false;
    c->x[0] = 0;
}
HLE_AS(nfp_GetTagInfo, "_ZN2nn3nfp10GetTagInfoEPNS0_7TagInfoERKNS0_12DeviceHandleE") {
    std::lock_guard<std::mutex> lk(mu);
    if (!g_have_tag || (g_state != kTagFound && g_state != kMounted)) { c->x[0] = kWrongDeviceState; return; }
    u8* o = (u8*)c->x[0];
    memset(o, 0, 0x58);
    memcpy(o, g_tag.uid, 7);
    o[10] = 7;                   // uuid length
    *(u32*)(o + 0x20) = 1;       // protocol: type A
    *(u32*)(o + 0x24) = 2;       // tag type: type 2
    c->x[0] = 0;
}
HLE_AS(nfp_GetModelInfo, "_ZN2nn3nfp12GetModelInfoEPNS0_9ModelInfoERKNS0_12DeviceHandleE") {
    std::lock_guard<std::mutex> lk(mu);
    if (!g_mounted) { c->x[0] = kWrongDeviceState; return; }
    u8* o = (u8*)c->x[0];
    memset(o, 0, 0x40);
    // character id: the tag's two bytes as they are (little-endian read: Inkling 08 00 -> 0x0008). Read big-endian
    // (0x0800) Splatoon 2 said "not an amiibo compatible with Splatoon 2" (2026-12-03). Model number: big-endian.
    *(u16*)(o + 0) = (u16)(g_tag.model[0] | g_tag.model[1] << 8);
    o[2] = g_tag.model[2];                                            // variant
    o[3] = g_tag.model[3];                                            // type (figure, card, yarn)
    *(u16*)(o + 4) = (u16)(g_tag.model[4] << 8 | g_tag.model[5]);   // model number
    o[6] = g_tag.model[6];                                            // series
    c->x[0] = 0;
}
HLE_AS(nfp_GetCommonInfo, "_ZN2nn3nfp13GetCommonInfoEPNS0_10CommonInfoERKNS0_12DeviceHandleE") {
    std::lock_guard<std::mutex> lk(mu);
    if (!g_mounted) { c->x[0] = kWrongDeviceState; return; }
    u8* o = (u8*)c->x[0];
    memset(o, 0, 0x40);
    if (g_have_area) { *(u16*)o = g_area.year; o[2] = g_area.month; o[3] = g_area.day; *(u16*)(o + 4) = g_area.write_counter; }
    else { *(u16*)o = 2017; o[2] = 7; o[3] = 21; }
    o[6] = 0;                       // version
    *(u32*)(o + 8) = kAreaMax;      // application area size
    c->x[0] = 0;
}
HLE_AS(nfp_GetRegisterInfo, "_ZN2nn3nfp15GetRegisterInfoEPNS0_12RegisterInfoERKNS0_12DeviceHandleE") {
    std::lock_guard<std::mutex> lk(mu);
    if (!g_mounted) { c->x[0] = kWrongDeviceState; return; }
    u8* o = (u8*)c->x[0];
    memset(o, 0, 0x100);            // owner Mii (0x58 bytes): none
    *(u16*)(o + 0x58) = 2017; o[0x5A] = 7; o[0x5B] = 21;   // registration date
    snprintf((char*)o + 0x5C, 0x29, "%.10s", g_tag.name.c_str());   // nickname (10 characters)
    c->x[0] = 0;
}
HLE_AS(nfp_OpenApplicationArea, "_ZN2nn3nfp19OpenApplicationAreaERKNS0_12DeviceHandleEj") {
    std::lock_guard<std::mutex> lk(mu);
    u32 id = (u32)c->x[1];
    if (!g_mounted) { c->x[0] = kWrongDeviceState; return; }
    if (!g_have_area) { c->x[0] = kNeedCreate; return; }
    if (g_area.access_id != id) { c->x[0] = kAccessIdMismatch; return; }
    g_area_open = true;
    c->x[0] = 0;
}
HLE_AS(nfp_GetApplicationArea, "_ZN2nn3nfp18GetApplicationAreaEPvPmRKNS0_12DeviceHandleEm") {
    std::lock_guard<std::mutex> lk(mu);
    if (!g_mounted || !g_area_open) { c->x[0] = kWrongDeviceState; return; }
    u64 n = c->x[3] < g_area.size ? c->x[3] : g_area.size;
    memcpy((void*)c->x[0], g_area.data, n);
    if (c->x[1]) *(u64*)c->x[1] = n;
    c->x[0] = 0;
}
HLE_AS(nfp_SetApplicationArea, "_ZN2nn3nfp18SetApplicationAreaERKNS0_12DeviceHandleEPKvm") {
    std::lock_guard<std::mutex> lk(mu);
    if (!g_mounted || !g_area_open) { c->x[0] = kWrongDeviceState; return; }
    if (c->x[2] > kAreaMax) { c->x[0] = kWrongArgument; return; }
    memset(g_area.data, 0, kAreaMax);
    memcpy(g_area.data, (const void*)c->x[1], c->x[2]);
    g_area.size = (u32)c->x[2];
    c->x[0] = 0;
}
HLE_AS(nfp_CreateApplicationArea, "_ZN2nn3nfp21CreateApplicationAreaERKNS0_12DeviceHandleERKNS0_25ApplicationAreaCreateInfoE") {
    std::lock_guard<std::mutex> lk(mu);
    if (!g_mounted) { c->x[0] = kWrongDeviceState; return; }
    if (g_have_area) { c->x[0] = kAlreadyCreated; return; }
    const u8* ci = (const u8*)c->x[1];   // {u32 access id, pad, void* initial data, u32 size}
    u32 id = *(const u32*)ci, n = *(const u32*)(ci + 0x10);
    const void* init = *(void* const*)(ci + 8);
    if (n > kAreaMax) { c->x[0] = kWrongArgument; return; }
    memset(&g_area, 0, sizeof g_area);
    memcpy(g_area.magic, "ISA1", 4);
    g_area.access_id = id;
    g_area.size = kAreaMax;
    if (init && n) memcpy(g_area.data, init, n);
    g_area.write_counter = 1;
    stamp();
    g_have_area = save_area();
    c->x[0] = g_have_area ? 0 : R(88);   // (write failed)
}
HLE_AS(nfp_Flush, "_ZN2nn3nfp5FlushERKNS0_12DeviceHandleE") {
    std::lock_guard<std::mutex> lk(mu);
    if (!g_mounted) { c->x[0] = kWrongDeviceState; return; }
    if (g_have_area) { g_area.write_counter++; stamp(); if (!save_area()) { c->x[0] = R(88); return; } }
    c->x[0] = 0;
}
// amiibo settings applets: no applet here. Owner/nickname: the amiibo already reads as registered (updated = false);
// game data eraser: deletes our game data file; restorer: nothing to restore.
HLE_AS(nfp_StartNicknameAndOwnerSettings,
       "_ZN2nn3nfp29StartNicknameAndOwnerSettingsEPNS0_12DeviceHandleEPbPNS0_12RegisterInfoERKNS0_24AmiiboSettingsStartParamERKNS0_7TagInfoE") {
    if (c->x[0]) *(u64*)c->x[0] = kHandle;
    if (c->x[1]) *(u8*)c->x[1] = 0;
    c->x[0] = 0;
}
HLE_AS(nfp_StartGameDataEraser, "_ZN2nn3nfp19StartGameDataEraserEPNS0_12DeviceHandleERKNS0_24AmiiboSettingsStartParamERKNS0_7TagInfoE") {
    std::lock_guard<std::mutex> lk(mu);
    if (c->x[0]) *(u64*)c->x[0] = kHandle;
    if (g_have_area) {
        remove(area_path(g_tag).c_str());
        g_have_area = g_area_open = false;
        printf("[nfp] amiibo %s: game data erased\n", g_tag.name.c_str());
    }
    c->x[0] = 0;
}
HLE_AS(nfp_StartRestorer, "_ZN2nn3nfp13StartRestorerEPNS0_12DeviceHandleERKNS0_24AmiiboSettingsStartParamERKNS0_7TagInfoE") {
    if (c->x[0]) *(u64*)c->x[0] = kHandle;
    c->x[0] = 0;
}

// ---- album (screenshots the game saves itself: the amiibo photo, 2026-12-03). The real calls go to the capture service
// over IPC (none here: "ConnectToNamedPort(sm:)" then a null call). The picture (RGBA, 1280x720) becomes a PNG in
// <userdata>/album/. Sharing (SaveAndShareScreenshot) only saves.
extern "C" void vk_save_png(const char* path, const uint8_t* rgba, uint32_t w, uint32_t h);
static u32 album_save(const void* px, u64 size, u32 image_size) {
    u32 w = 1280, h = 720;   // ImageSize 0 = 1280x720 (the only one)
    if (image_size != 0 || size < (u64)w * h * 4) { printf("[album] screenshot: size %llu, image size %u: not saved\n", (unsigned long long)size, image_size); return 0; }
    std::string dir = std::string(fs_user_dir()) + "/album";
#ifdef _WIN32
    CreateDirectoryA(fs_user_dir(), nullptr);
    CreateDirectoryA(dir.c_str(), nullptr);
#else
    mkdir(fs_user_dir(), 0755);
    mkdir(dir.c_str(), 0755);
#endif
    std::vector<u8> rgba((const u8*)px, (const u8*)px + (size_t)w * h * 4);
    for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;   // (alpha is not meaningful in a game screenshot)
    time_t now = time(nullptr);
    struct tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &now);
#else
    localtime_r(&now, &tmv);
#endif
    char name[64];
    strftime(name, sizeof name, "/Splatoon2_%Y%m%d_%H%M%S.png", &tmv);
    vk_save_png((dir + name).c_str(), rgba.data(), w, h);
    printf("[album] screenshot saved: %s%s\n", dir.c_str(), name);
    return 0;
}
HLE_AS(album_Initialize, "_ZN2nn5album10InitializeEv") { c->x[0] = 0; }
HLE_AS(album_SaveScreenshot, "_ZN2nn5album14SaveScreenshotEPKvmNS0_9ImageSizeENS0_17AlbumReportOptionE") {
    c->x[0] = album_save((const void*)c->x[0], c->x[1], (u32)c->x[2]);
}
HLE_AS(album_SaveAndShareScreenshot,
       "_ZN2nn5album22SaveAndShareScreenshotEPNS0_7ShareIdEPKvmNS0_9ImageSizeENS0_17AlbumReportOptionERKNS_7account3UidE") {
    if (c->x[0]) memset((void*)c->x[0], 0, 0x10);   // ShareId: none
    c->x[0] = album_save((const void*)c->x[1], c->x[2], (u32)c->x[3]);
}
HLE_AS(album_GetSharePostedLastUrl, "_ZN2nn5album21GetSharePostedLastUrlEPcmRKNS0_7ShareIdE") {
    if (c->x[0] && c->x[1]) *(char*)c->x[0] = 0;
    c->x[0] = 0;
}
