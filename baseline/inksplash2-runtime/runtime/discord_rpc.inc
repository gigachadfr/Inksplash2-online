// Discord Rich Presence (included from hle_online.cpp): what the player is doing, on their Discord profile.
// Discord's local IPC (no SDK): Linux "discord-ipc-N" Unix sockets in $XDG_RUNTIME_DIR (and the Flatpak / Snap /
// Vesktop subfolders), Windows "\\.\pipe\discord-ipc-N". Frames: u32 opcode, u32 length, JSON. Handshake (op 0)
// {"v":1,"client_id"}, then SET_ACTIVITY (op 1) whenever the activity changes. Nothing happens without Discord; the
// thread retries every 15 s. INKSPLASH_RPC=0 turns it off; INKSPLASH_DISCORD_APP=<application id> to use another app.
//
// What the player does:
//   - online play: the game's friend presence (UserPresence app values, committed above): Mode (Coop, cRegular,
//     cGachi, cLeague, cPrivate, cFes), InGame (1 in a match / a shift), Full;
//   - where they are: the stage model the game loads (hle_fs.cpp calls rpc_map_opened for "Model/Fld_<code>..."),
//     named from the game's own English texts (Message/CommonMsg_USen: VSStageName, CoopStageName, MissionName,
//     WorldName, Octa_StageInfo), read from the player's files at start: Octo Canyon (hub, missions), Octo Expansion
//     (stations), the Square, the shooting range, and the stage of a match;
//   - online, the server gives the logo and the operator's stage pictures (/static/logo.png, /stage/code/<code>).
// Texts are in English (Discord profiles are seen by everyone).
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#endif
#include <ctime>
#include <fstream>
#include <map>
#include <set>

bool hle_fs_host_path(const char* p, std::string* out);

namespace rpc {
constexpr const char* kDefaultApp = "1575567620760141907";   // (the Inksplash2 Discord application, public id)

// ---------------------------------------------------------------- the game's texts (Yaz0 > SARC > MSBT)
std::vector<u8> yaz0(const std::vector<u8>& b) {
    if (b.size() < 16 || memcmp(b.data(), "Yaz0", 4) != 0) return b;
    u32 size = (u32)b[4] << 24 | (u32)b[5] << 16 | (u32)b[6] << 8 | b[7];
    std::vector<u8> out; out.reserve(size);
    size_t i = 16;
    while (out.size() < size && i < b.size()) {
        u8 code = b[i++];
        for (int bit = 0; bit < 8 && out.size() < size && i < b.size(); bit++) {
            if (code & (0x80 >> bit)) { out.push_back(b[i++]); continue; }
            if (i + 1 >= b.size()) return {};
            u8 b1 = b[i], b2 = b[i + 1]; i += 2;
            size_t dist = ((size_t)(b1 & 15) << 8 | b2) + 1, n = b1 >> 4;
            if (n == 0) { if (i >= b.size()) return {}; n = (size_t)b[i++] + 0x12; } else n += 2;
            if (dist > out.size()) return {};
            for (size_t k = 0; k < n; k++) out.push_back(out[out.size() - dist]);
        }
    }
    return out;
}
u32 le32(const u8* p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
u16 le16(const u8* p) { return (u16)(p[0] | p[1] << 8); }

// SARC: file name -> (offset, size) in the archive (little-endian archives only)
std::map<std::string, std::pair<u32, u32>> sarc(const std::vector<u8>& b) {
    std::map<std::string, std::pair<u32, u32>> out;
    if (b.size() < 0x20 || memcmp(b.data(), "SARC", 4) != 0 || b[6] != 0xFF) return out;
    u32 data = le32(&b[0xC]);
    size_t sfat = 0x14;
    u16 n = le16(&b[sfat + 6]);
    size_t names = sfat + 12 + 16 * (size_t)n + 8;
    for (u16 k = 0; k < n; k++) {
        size_t e = sfat + 12 + 16 * (size_t)k;
        if (e + 16 > b.size()) break;
        u32 attr = le32(&b[e + 4]), s = le32(&b[e + 8]), t = le32(&b[e + 12]);
        if (!(attr >> 24)) continue;
        size_t no = names + (attr & 0xFFFF) * 4;
        if (no >= b.size()) continue;
        std::string name((const char*)&b[no], strnlen((const char*)&b[no], b.size() - no));
        if ((size_t)data + t <= b.size() && s <= t) out[name] = {data + s, t - s};
    }
    return out;
}

void put_utf8(std::string& o, u32 cp) {
    if (cp < 0x80) o += (char)cp;
    else if (cp < 0x800) { o += (char)(0xC0 | cp >> 6); o += (char)(0x80 | (cp & 63)); }
    else { o += (char)(0xE0 | cp >> 12); o += (char)(0x80 | (cp >> 6 & 63)); o += (char)(0x80 | (cp & 63)); }
}

// MSBT (UTF-16LE): label -> text (control tags dropped, line breaks as spaces)
std::map<std::string, std::string> msbt(const u8* b, size_t len) {
    std::map<std::string, std::string> out;
    if (len < 0x20 || memcmp(b, "MsgStdBn", 8) != 0 || b[8] != 0xFF) return out;
    u16 nsec = le16(b + 0xE);
    size_t o = 0x20;
    std::map<std::string, u32> labels; std::vector<std::string> texts;
    for (u16 k = 0; k < nsec && o + 16 <= len; k++) {
        u32 size = le32(b + o + 4); size_t d = o + 16;
        if (d + size > len) break;
        if (!memcmp(b + o, "LBL1", 4) && size >= 4) {
            u32 nb = le32(b + d);
            for (u32 i = 0; i < nb && d + 4 + 8 * (size_t)i + 8 <= len; i++) {
                u32 cnt = le32(b + d + 4 + 8 * i), off = le32(b + d + 8 + 8 * i);
                size_t p = d + off;
                for (u32 j = 0; j < cnt && p < d + size; j++) {
                    u8 ln = b[p];
                    if (p + 1 + ln + 4 > len) break;
                    labels[std::string((const char*)b + p + 1, ln)] = le32(b + p + 1 + ln);
                    p += 1 + ln + 4;
                }
            }
        } else if (!memcmp(b + o, "TXT2", 4) && size >= 4) {
            u32 cnt = le32(b + d);
            for (u32 i = 0; i < cnt; i++) {
                u32 s = le32(b + d + 4 + 4 * i), e = i + 1 < cnt ? le32(b + d + 8 + 4 * i) : size;
                std::string t;
                for (size_t q = d + s; q + 1 < d + e && q + 1 < len;) {
                    u16 ch = le16(b + q); q += 2;
                    if (ch == 0) break;
                    if (ch == 0xE) { if (q + 6 > len) break; q += 6 + le16(b + q + 4); continue; }   // tag: group, type, size, params
                    if (ch == 0xF) { q += 4; continue; }
                    if (ch == '\n') ch = ' ';
                    put_utf8(t, ch);
                }
                texts.push_back(t);
            }
        }
        o = (d + size + 15) & ~(size_t)15;
    }
    for (auto& l : labels) if (l.second < texts.size()) out[l.first] = texts[l.second];
    return out;
}

struct Texts {
    std::map<std::string, std::string> vs, coop, mission, world, octa;
    bool loaded = false;
};
Texts g_texts;

void load_texts() {
    g_texts.loaded = true;
    for (const char* f : {"content:/Message/CommonMsg_USen.release.szs", "content:/Message/CommonMsg_USen.szs",
                          "content:/Message/CommonMsg_EUen.release.szs", "content:/Message/CommonMsg_EUen.szs"}) {
        std::string hp;
        if (!hle_fs_host_path(f, &hp)) continue;
        std::ifstream in(hp, std::ios::binary);
        if (!in) continue;
        std::vector<u8> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::vector<u8> arc = yaz0(raw);
        for (auto& e : sarc(arc)) {
            std::string n = e.first.substr(e.first.rfind('/') + 1);
            std::map<std::string, std::string>* dst = n == "VSStageName.msbt" ? &g_texts.vs : n == "CoopStageName.msbt" ? &g_texts.coop :
                n == "MissionName.msbt" ? &g_texts.mission : n == "WorldName.msbt" ? &g_texts.world : n == "Octa_StageInfo.msbt" ? &g_texts.octa : nullptr;
            if (dst) *dst = msbt(arc.data() + e.second.first, e.second.second);
        }
        printf("[rpc] names: %zu stages, %zu missions, %zu Octo Expansion stations (%s)\n", g_texts.vs.size(), g_texts.mission.size(),
               g_texts.octa.size(), f);
        return;
    }
    printf("[rpc] no English message file: places shown without names\n");
}

std::string find(const std::map<std::string, std::string>& m, const std::string& k) {
    auto it = m.find(k);
    return it == m.end() ? "" : it->second;
}

// ---------------------------------------------------------------- where the player is (stage models)
enum class Place { None, Square, Canyon, CanyonMission, Octo, Versus, Coop, Range, Tutorial };
struct Where { Place place = Place::None; std::string code, name, sector; };
std::mutex g_where_m;
Where g_where;
std::string g_sector;   // (last Octo Canyon sector visited: its missions belong to it)

Where classify(const std::string& code_in) {
    std::string code = code_in;
    if (code.size() > 5 && code.compare(code.size() - 5, 5, "_Octa") == 0) code.erase(code.size() - 5);   // (DLC models)
    Where w; w.code = code_in;
    auto has = [&](const char* s) { return code.find(s) != std::string::npos; };
    std::string trimmed = code;   // (models of missions drop the map's trailing "00")
    while (!trimmed.empty() && isdigit((unsigned char)trimmed.back())) trimmed.pop_back();
    if (code.rfind("Plaza", 0) == 0 || code.rfind("Room_", 0) == 0) w.place = Place::Square;   // (Room_*: the Square's shops)
    else if (code.rfind("BaseCamp", 0) == 0 || code == "CentralStation") w.place = Place::Octo;   // (the Octo Expansion hub, Deepsea Metro: shared models)
    else if (code.rfind("World", 0) == 0) {
        w.place = Place::Canyon;
        w.name = find(g_texts.world, code.substr(0, 7));
    } else if (has("Deli_Octa") || code.rfind("Oct", 0) == 0 || has("CentralStation") || has("_Octa")) {
        w.place = Place::Octo;
        for (const std::string& k : {code, trimmed, code + "00"}) {
            if (w.name.empty()) w.name = find(g_texts.octa, "Fld_" + k + "_OctMsn00");
            if (w.name.empty()) w.name = find(g_texts.vs, k);
        }
    } else if (!find(g_texts.coop, code).empty() || !find(g_texts.coop, code + "00").empty() || code.rfind("Shake", 0) == 0) {
        w.place = Place::Coop;
        w.name = find(g_texts.coop, code);
        if (w.name.empty()) w.name = find(g_texts.coop, code + "00");
    } else if (has("ShootingRange") || has("Shr")) w.place = Place::Range;
    else if (has("Tutorial")) w.place = Place::Tutorial;
    else if (!find(g_texts.vs, code).empty()) { w.place = Place::Versus; w.name = find(g_texts.vs, code); }
    else {
        for (const std::string& k : {code, code + "00", trimmed + "00", trimmed})
            if (w.name.empty()) w.name = find(g_texts.mission, k);
        size_t sub = w.name.find(" ~");   // ("Spinning Campground ~ Ink Me Out, Ink Me In ~": the subtitle is too long)
        if (sub != std::string::npos) w.name.erase(sub);
        if (!w.name.empty() || code.rfind("Boss", 0) == 0) w.place = Place::CanyonMission;
    }
    return w;
}

// content:/Env/<area>.szs: each area's lighting (Plaza00, Fld_World01, BaseCampOcta00, Fld_<mission>...): only names
// that are a known place count (Default, MiniMap, SkyParam... are shared)
void env_opened(const char* path) {
    const char* f = strstr(path, "Env/");
    if (!f) return;
    std::string code(f + 4);
    code = code.substr(0, code.find('.'));
    if (code.rfind("Fld_", 0) == 0) code.erase(0, 4);
    if (code.rfind("BaseCampOcta", 0) == 0) code = "BaseCamp" + code.substr(12);
    if (code.rfind("Shop", 0) == 0) code = "Plaza00";
    Where w = classify(code);
    if (w.place == Place::None) return;
    std::lock_guard<std::mutex> l(g_where_m);
    if (w.place == Place::Canyon && !w.name.empty()) g_sector = w.name;
    if (w.place == Place::CanyonMission) w.sector = g_sector;
    // (a level's Env names it less precisely than its model: keep the model's name when both say the same place)
    if (w.place == g_where.place && !g_where.name.empty() && w.name.empty()) return;
    if (w.code != g_where.code) printf("[rpc] now in %s (%s, from its lighting)\n", code.c_str(), w.name.empty() ? "-" : w.name.c_str());
    g_where = w;
}

void map_opened(const char* path) {
    const char* f = strstr(path, "Model/Fld_");
    if (!f) return;
    std::string code(f + 10);
    code = code.substr(0, code.find('.'));
    for (const char* suf : {"_Jmp", "_Patch", "_Far", "_Low"}) {
        size_t p = code.rfind(suf);
        if (p != std::string::npos && p + strlen(suf) == code.size()) code.erase(p);
    }
    if (code.empty()) return;
    Where w = classify(code);
    if (w.place == Place::None) { printf("[rpc] stage model %s: unknown place\n", code.c_str()); return; }
    std::lock_guard<std::mutex> l(g_where_m);
    if (w.place == Place::Canyon && !w.name.empty()) g_sector = w.name;
    if (w.place == Place::CanyonMission) w.sector = g_sector;
    if (w.code != g_where.code) printf("[rpc] now in %s (%s)\n", code.c_str(), w.name.empty() ? "-" : w.name.c_str());
    g_where = w;
}

// ---------------------------------------------------------------- IPC
#ifdef _WIN32
HANDLE g_pipe = INVALID_HANDLE_VALUE;
bool connected() { return g_pipe != INVALID_HANDLE_VALUE; }
void disconnect() { if (connected()) { CloseHandle(g_pipe); g_pipe = INVALID_HANDLE_VALUE; } }
bool open_ipc() {
    for (int i = 0; i < 10; i++) {
        char name[64]; snprintf(name, sizeof name, "\\\\.\\pipe\\discord-ipc-%d", i);
        HANDLE h = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) { g_pipe = h; return true; }
    }
    return false;
}
bool write_all(const void* p, size_t n) {
    DWORD w = 0;
    return WriteFile(g_pipe, p, (DWORD)n, &w, nullptr) && w == n;
}
bool read_all(void* p, size_t n, int ms) {   // (PeekNamedPipe polling: false on error or nothing after ms)
    char* d = (char*)p;
    for (int waited = 0; n > 0;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(g_pipe, nullptr, 0, nullptr, &avail, nullptr)) return false;
        if (avail == 0) { if (waited >= ms) return false; Sleep(20); waited += 20; continue; }
        DWORD r = 0;
        if (!ReadFile(g_pipe, d, (DWORD)(n < avail ? n : avail), &r, nullptr) || r == 0) return false;
        d += r; n -= r;
    }
    return true;
}
int process_id() { return (int)GetCurrentProcessId(); }
#else
int g_fd = -1;
bool connected() { return g_fd >= 0; }
void disconnect() { if (g_fd >= 0) { close(g_fd); g_fd = -1; } }
bool open_ipc() {
    std::vector<std::string> bases;
    for (const char* e : {"XDG_RUNTIME_DIR", "TMPDIR", "TMP", "TEMP"}) if (const char* v = getenv(e)) if (*v) bases.push_back(v);
    bases.push_back("/tmp");
    static const char* subs[] = {"", "app/com.discordapp.Discord/", "app/com.discordapp.DiscordCanary/", "snap.discord/",
                                 ".flatpak/dev.vencord.Vesktop/xdg-run/", "app/dev.vencord.Vesktop/"};
    for (auto& b : bases)
        for (const char* s : subs)
            for (int i = 0; i < 10; i++) {
                std::string path = b + "/" + s + "discord-ipc-" + std::to_string(i);
                sockaddr_un a{}; a.sun_family = AF_UNIX;
                if (path.size() >= sizeof a.sun_path) continue;
                memcpy(a.sun_path, path.c_str(), path.size() + 1);
                int fd = socket(AF_UNIX, SOCK_STREAM, 0);
                if (fd < 0) return false;
                fcntl(fd, F_SETFD, FD_CLOEXEC);
                if (connect(fd, (sockaddr*)&a, sizeof a) == 0) { g_fd = fd; return true; }
                close(fd);
            }
    return false;
}
bool write_all(const void* p, size_t n) {
    const char* d = (const char*)p;
    while (n > 0) {
        ssize_t w = send(g_fd, d, n, MSG_NOSIGNAL);
        if (w <= 0) return false;
        d += w; n -= (size_t)w;
    }
    return true;
}
bool read_all(void* p, size_t n, int ms) {
    char* d = (char*)p;
    while (n > 0) {
        pollfd pf{g_fd, POLLIN, 0};
        if (poll(&pf, 1, ms) <= 0) return false;
        ssize_t r = recv(g_fd, d, n, 0);
        if (r <= 0) return false;
        d += r; n -= (size_t)r;
    }
    return true;
}
int process_id() { return (int)getpid(); }
#endif

bool send_frame(u32 op, const std::string& json) {
    u32 hdr[2] = {op, (u32)json.size()};
    return write_all(hdr, sizeof hdr) && write_all(json.data(), json.size());
}
bool read_frame(u32& op, std::string& out, int ms) {
    u32 hdr[2];
    if (!read_all(hdr, sizeof hdr, ms) || hdr[1] > (1u << 20)) return false;
    op = hdr[0];
    out.resize(hdr[1]);
    return hdr[1] == 0 || read_all(&out[0], hdr[1], 2000);
}
void drain() {   // (answers to SET_ACTIVITY: read so the socket never fills; errors logged, the first answer too)
    u32 op; std::string s;
    static int answers;
    while (read_frame(op, s, 0)) {
        if (op == 2) { printf("[rpc] Discord closed the connection: %s\n", s.c_str()); disconnect(); return; }
        bool err = s.find("\"evt\":\"ERROR\"") != std::string::npos;
        if (err || answers++ < 1) printf("[rpc] Discord %s: %.600s\n", err ? "refused the activity" : "answer", s.c_str());
    }
}

std::string esc(const std::string& s) {
    std::string o;
    for (unsigned char ch : s) {
        switch (ch) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        default: if (ch < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", ch); o += b; } else o += (char)ch; }
    }
    return o;
}
std::string json_str(const std::string& j, const char* key) {   // "key":"..." in our server's flat JSON
    std::string k = std::string("\"") + key + "\":\"";
    size_t p = j.find(k);
    if (p == std::string::npos) return "";
    std::string o;
    for (p += k.size(); p < j.size() && j[p] != '"'; p++) {
        if (j[p] == '\\' && p + 1 < j.size()) {
            p++;
            if (j[p] == 'u' && p + 4 < j.size()) { put_utf8(o, (u32)strtoul(j.substr(p + 1, 4).c_str(), nullptr, 16)); p += 4; continue; }
            o += j[p] == 'n' ? '\n' : j[p];
        } else o += j[p];
    }
    return o;
}

// ---------------------------------------------------------------- the activity
struct Server { std::string site, logo; bool fest = false; };

struct Activity {
    std::string details, state, large, large_text, small, small_text;
    bool operator==(const Activity& o) const { return details == o.details && state == o.state && large == o.large && small == o.small; }
};

std::string app_value(const std::vector<std::pair<std::string, std::string>>& app, const char* k) {
    for (auto& kv : app) if (kv.first == k) return kv.second;
    return "";
}

// stage picture on the server for a map code ("" when the operator has none; checked once per code)
std::string stage_picture(const Server& srv, const std::string& code) {
    static std::map<std::string, bool> known;
    if (srv.site.empty() || code.empty()) return "";
    auto it = known.find(code);
    if (it == known.end()) {
        std::string body;
        it = known.emplace(code, inks_api("GET", ("/stage/code/" + code).c_str(), "", "", &body) == 200).first;
    }
    return it->second ? srv.site + "/stage/code/" + code : "";
}

Activity build(bool online, bool play, const std::vector<std::pair<std::string, std::string>>& app, const Where& where, const Server& srv) {
    Activity a;
    a.large = srv.logo;
    a.large_text = "Inksplash2";
    auto picture = [&](const std::string& code, const std::string& name) {
        std::string pic = stage_picture(srv, code);
        if (pic.empty()) return;
        a.small = a.large; a.small_text = a.large_text;
        a.large = pic; a.large_text = name;
    };
    std::string mode = app_value(app, "Mode");
    bool in_game = app_value(app, "InGame") == "1", full = app_value(app, "Full") == "1";
    if (online && play && !mode.empty()) {   // online play: lobbies, matches, shifts
        if (mode == "Coop") {
            a.details = "Salmon Run";
            a.state = in_game ? "On a shift" : "In the lobby";
            if (in_game && where.place == Place::Coop && !where.name.empty()) { a.state += " · " + where.name; picture(where.code, where.name); }
            return a;
        }
        static const struct { const char* mode; const char* name; } kModes[] = {
            {"cRegular", "Turf War"}, {"cGachi", "Ranked Battle"}, {"cLeague", "League Battle"},
            {"cPrivate", "Private Battle"}, {"cFes", "Splatfest Battle"}, {"cGachiX", "X Battle"}};
        a.details = "Online";
        for (auto& m : kModes) if (mode == m.mode) a.details = m.name;
        if (in_game) {
            a.state = "In a match";
            if (where.place == Place::Versus && !where.name.empty()) { a.state += " · " + where.name; picture(where.code, where.name); }
        } else a.state = full ? "Lobby full" : "In the lobby";
        return a;
    }
    switch (where.place) {   // single player, and the Square
    case Place::Canyon:
        a.details = "Octo Canyon";
        a.state = where.name.empty() ? "Tentakeel Outpost" : where.name;
        return a;
    case Place::CanyonMission:
        a.details = where.sector.empty() ? "Octo Canyon" : "Octo Canyon · " + where.sector;
        a.state = where.name.empty() ? "On a mission" : where.name;
        if (where.code.rfind("Boss", 0) == 0 && where.name.empty()) a.state = "Boss battle";
        return a;
    case Place::Octo:
        a.details = "Octo Expansion";
        a.state = where.name.empty() ? "Deepsea Metro" : where.name;
        return a;
    case Place::Range: a.details = "Shooting range"; break;
    case Place::Tutorial: a.details = "Tutorial"; break;
    case Place::Versus:
        a.details = "Recon";   // (a battle stage outside online play)
        a.state = where.name;
        picture(where.code, where.name);
        return a;
    default:
        a.details = "In Inkopolis Square";
        break;
    }
    a.state = online ? (srv.fest ? "Splatfest is on!" : "Online") : "Offline";
    return a;
}

std::string activity_json(const Activity& a, long long start, const std::string& site) {
    std::string j = "{\"details\":\"" + esc(a.details) + "\"";
    if (!a.state.empty()) j += ",\"state\":\"" + esc(a.state) + "\"";
    j += ",\"timestamps\":{\"start\":" + std::to_string(start) + "}";
    if (!a.large.empty()) {
        j += ",\"assets\":{\"large_image\":\"" + esc(a.large) + "\",\"large_text\":\"" + esc(a.large_text) + "\"";
        if (!a.small.empty()) j += ",\"small_image\":\"" + esc(a.small) + "\",\"small_text\":\"" + esc(a.small_text) + "\"";
        j += "}";
    }
    if (!site.empty()) j += ",\"buttons\":[{\"label\":\"Inksplash2 website\",\"url\":\"" + esc(site) + "\"}]";
    return j + "}";
}

void thread_main() {
    const char* app_env = getenv("INKSPLASH_DISCORD_APP");
    std::string app_id = app_env && *app_env ? app_env : kDefaultApp;
    bool online = getenv("INKSPLASH_SERVER_IP") && !inks_account_token().empty();
    Server srv;
    auto last_srv = std::chrono::steady_clock::now() - std::chrono::hours(1);
    auto last_try = last_srv;
    Activity sent; bool have_sent = false;
    long long start = (long long)time(nullptr);
    std::string last_key;
    int nonce = 0;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(2));
        auto t = std::chrono::steady_clock::now();
        if (!connected()) {
            if (t - last_try < std::chrono::seconds(15)) continue;
            last_try = t;
            if (!open_ipc()) continue;
            u32 op; std::string resp;
            if (!send_frame(0, "{\"v\":1,\"client_id\":\"" + esc(app_id) + "\"}") || !read_frame(op, resp, 5000) || op != 1) {
                printf("[rpc] Discord handshake failed%s%s\n", resp.empty() ? "" : ": ", resp.c_str());
                disconnect(); continue;
            }
            printf("[rpc] connected to Discord (Rich Presence)\n");
            have_sent = false;
        }
        if (online && t - last_srv > std::chrono::minutes(5)) {
            last_srv = t;
            std::string body;
            if (inks_api("GET", "/api/web/now", "", "", &body) == 200) {
                srv.site = json_str(body, "site"); srv.logo = json_str(body, "logo");
                srv.fest = body.find("\"fest\":") != std::string::npos;
            }
        }
        bool play; std::vector<std::pair<std::string, std::string>> app;
        { std::lock_guard<std::mutex> l(g_fr_m); play = g_pres_play; app = g_pres_app; }
        Where where;
        { std::lock_guard<std::mutex> l(g_where_m); where = g_where; }
        Activity a = build(online, play, app, where, srv);
        std::string key = a.details + "|" + a.state.substr(0, a.state.find(" · "));
        if (key != last_key) { last_key = key; start = (long long)time(nullptr); }   // (the timer restarts with each activity)
        if (!have_sent || !(a == sent)) {
            std::string j = "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(process_id()) +
                            ",\"activity\":" + activity_json(a, start, srv.site) + "},\"nonce\":\"" + std::to_string(++nonce) + "\"}";
            if (!send_frame(1, j)) { printf("[rpc] Discord connection lost\n"); disconnect(); continue; }
            sent = a; have_sent = true;
        }
        drain();
    }
}

bool enabled() { const char* e = getenv("INKSPLASH_RPC"); return !(e && *e == '0'); }

void start() {
    if (!enabled()) return;
    static std::once_flag once;
    std::call_once(once, [] { std::thread(thread_main).detach(); });
}
} // namespace rpc

// hle_fs.cpp: files the game opens on its rom mount (stage models; with INKSPLASH_RPC_TRACE=1, every distinct path,
// logged once: to find what tells the levels apart)
void rpc_file_opened(const char* path) {
    static const bool trace = getenv("INKSPLASH_RPC_TRACE") && *getenv("INKSPLASH_RPC_TRACE") == '1';
    if (!trace) return;
    static std::mutex m;
    static std::set<std::string> seen;
    std::lock_guard<std::mutex> l(m);
    bool every = strstr(path, "/Env/") || strstr(path, "Model/Fld_");   // (these each time: do they load again on return?)
    if (seen.size() < 20000 && (seen.insert(path).second || every)) printf("[rpc-trace] %s\n", path);
}
void rpc_map_opened(const char* path) {
    bool model = strstr(path, "Model/Fld_") != nullptr, env = strstr(path, "/Env/") != nullptr;
    bool plaza_music = strstr(path, "/Stream/") && strstr(path, "Plaza");
    if ((!model && !env && !plaza_music) || !rpc::enabled()) return;
    static std::once_flag once;
    std::call_once(once, [] { rpc::load_texts(); });
    if (plaza_music) {
        // The Square stays loaded: going back to it opens no model / Env file, but its music and ambience are streamed
        // from disk (Stream/Plaza*.bfstm, BaseNoise_Plaza): back in the Square.
        std::lock_guard<std::mutex> l(rpc::g_where_m);
        if (rpc::g_where.place != rpc::Place::Square) {
            printf("[rpc] now in the Square (its music: %s)\n", strrchr(path, '/') + 1);
            rpc::g_where = rpc::Where{};
            rpc::g_where.place = rpc::Place::Square;
            rpc::g_where.code = "Plaza00";
        }
        return;
    }
    if (model) rpc::map_opened(path); else rpc::env_opened(path);
}
