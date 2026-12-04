// Discord Rich Presence (included from hle_online.cpp): what the player is doing, on their Discord profile.
// Discord's local IPC (no SDK): Linux "discord-ipc-N" Unix sockets in $XDG_RUNTIME_DIR (and the Flatpak / Snap /
// Vesktop subfolders), Windows "\\.\pipe\discord-ipc-N". Frames: u32 opcode, u32 length, JSON. Handshake (op 0)
// {"v":1,"client_id"}, then SET_ACTIVITY (op 1) whenever the activity changes. Nothing happens without Discord; the
// thread retries every 15 s. INKSPLASH_RPC=0 turns it off; INKSPLASH_DISCORD_APP=<application id> to use another app.
//
// The activity comes from the game's own friend presence (UserPresence app values, committed above): Mode (Coop,
// cRegular, cGachi, cLeague, cPrivate, cFes), InGame (1 in a match / a shift), Full. Online, the server's
// /api/web/now gives the Salmon Run stage (and its picture) and the logo.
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

namespace rpc {
constexpr const char* kDefaultApp = "1575567620760141907";   // (the Inksplash2 Discord application, public id)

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
// read with a timeout (PeekNamedPipe polling): false on error or nothing after ms
bool read_all(void* p, size_t n, int ms) {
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
// one frame (op, payload); false on error / timeout
bool read_frame(u32& op, std::string& out, int ms) {
    u32 hdr[2];
    if (!read_all(hdr, sizeof hdr, ms) || hdr[1] > (1u << 20)) return false;
    op = hdr[0];
    out.resize(hdr[1]);
    return hdr[1] == 0 || read_all(&out[0], hdr[1], 2000);
}
void drain() {   // (answers to SET_ACTIVITY: read and dropped, so the socket never fills)
    u32 op; std::string s;
    while (read_frame(op, s, 0)) { if (op == 2) { printf("[rpc] Discord closed the connection: %s\n", s.c_str()); disconnect(); return; } }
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
// value of "key":"..." in a flat JSON object (our server's answers)
std::string json_str(const std::string& j, const char* key) {
    std::string k = std::string("\"") + key + "\":\"";
    size_t p = j.find(k);
    if (p == std::string::npos) return "";
    std::string o;
    for (p += k.size(); p < j.size() && j[p] != '"'; p++) {
        if (j[p] == '\\' && p + 1 < j.size()) {
            p++;
            if (j[p] == 'u' && p + 4 < j.size()) {   // \uXXXX (BMP) -> UTF-8
                unsigned cp = (unsigned)strtoul(j.substr(p + 1, 4).c_str(), nullptr, 16); p += 4;
                if (cp < 0x80) o += (char)cp;
                else if (cp < 0x800) { o += (char)(0xC0 | cp >> 6); o += (char)(0x80 | (cp & 63)); }
                else { o += (char)(0xE0 | cp >> 12); o += (char)(0x80 | (cp >> 6 & 63)); o += (char)(0x80 | (cp & 63)); }
                continue;
            }
            o += j[p] == 'n' ? '\n' : j[p];
        } else o += j[p];
    }
    return o;
}

struct Now { std::string site, logo, coop_stage, coop_image, fest; };

struct Activity {
    std::string details, state, large, large_text, small, small_text;
    bool operator==(const Activity& o) const {
        return details == o.details && state == o.state && large == o.large && small == o.small;
    }
};

std::string app_value(const std::vector<std::pair<std::string, std::string>>& app, const char* k) {
    for (auto& kv : app) if (kv.first == k) return kv.second;
    return "";
}

Activity build(bool online, bool play, const std::vector<std::pair<std::string, std::string>>& app, const Now& now) {
    Activity a;
    a.large = now.logo.empty() ? "" : now.logo;
    a.large_text = "Inksplash2";
    std::string mode = app_value(app, "Mode"), in_game = app_value(app, "InGame"), full = app_value(app, "Full");
    if (!online) { a.details = "Hors ligne"; return a; }
    if (!play || mode.empty()) {
        a.details = "Dans la place";
        a.state = now.fest.empty() ? "En ligne" : "Festival : " + now.fest;
        return a;
    }
    bool ig = in_game == "1";
    if (mode == "Coop") {
        a.details = "Salmon Run";
        a.state = ig ? "En session" : "Salle d'attente";
        if (!now.coop_stage.empty()) {
            a.state += " · " + now.coop_stage;
            if (!now.coop_image.empty()) { a.small = a.large; a.small_text = a.large_text; a.large = now.coop_image; a.large_text = now.coop_stage; }
        }
        return a;
    }
    static const struct { const char* mode; const char* name; } kModes[] = {
        {"cRegular", "Guerre de territoire"}, {"cGachi", "Match Pro"}, {"cLeague", "Match de Ligue"},
        {"cPrivate", "Match privé"}, {"cFes", "Festival"}, {"cGachiX", "Match X"}};
    a.details = "En ligne";
    for (auto& m : kModes) if (mode == m.mode) a.details = m.name;
    a.state = ig ? "En match" : (full == "1" ? "Salle pleine" : "Salle d'attente");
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
    if (!site.empty()) j += ",\"buttons\":[{\"label\":\"Site Inksplash2\",\"url\":\"" + esc(site) + "\"}]";
    return j + "}";
}

void thread_main() {
    const char* app_env = getenv("INKSPLASH_DISCORD_APP");
    std::string app_id = app_env && *app_env ? app_env : kDefaultApp;
    bool online = getenv("INKSPLASH_SERVER_IP") && !inks_account_token().empty();
    Now now;
    auto last_now = std::chrono::steady_clock::now() - std::chrono::hours(1);
    auto last_try = last_now;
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
        if (online && t - last_now > std::chrono::minutes(5)) {   // (the Salmon Run stage changes every ~2 days)
            last_now = t;
            std::string body;
            if (inks_api("GET", "/api/web/now", "", "", &body) == 200)
                now = Now{json_str(body, "site"), json_str(body, "logo"), json_str(body, "coop_stage"), json_str(body, "coop_image"), json_str(body, "fest")};
        }
        bool play; std::vector<std::pair<std::string, std::string>> app;
        { std::lock_guard<std::mutex> l(g_fr_m); play = g_pres_play; app = g_pres_app; }
        Activity a = build(online, play, app, now);
        std::string key = a.details + "|" + a.state.substr(0, a.state.find(" · "));
        if (key != last_key) { last_key = key; start = (long long)time(nullptr); }   // (the timer restarts with each activity)
        if (!have_sent || !(a == sent)) {
            std::string j = "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(process_id()) +
                            ",\"activity\":" + activity_json(a, start, now.site) + "},\"nonce\":\"" + std::to_string(++nonce) + "\"}";
            if (!send_frame(1, j)) { printf("[rpc] Discord connection lost\n"); disconnect(); continue; }
            sent = a; have_sent = true;
        }
        drain();
    }
}

void start() {
    const char* e = getenv("INKSPLASH_RPC");
    if (e && *e == '0') return;
    static std::once_flag once;
    std::call_once(once, [] { std::thread(thread_main).detach(); });
}
} // namespace rpc
