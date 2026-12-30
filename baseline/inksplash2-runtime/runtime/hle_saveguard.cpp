// The save and the server (server/cmd/inksplash2-server/saveguard.go): is this a save the game wrote?
// Online only. While the game starts, the fingerprint of save.dat goes to the server; a save it has never seen is sent whole, and
// comes back put right when it holds things nobody can have earned since the last one. The file as it was stays in
// <userdata>/save-before-fix/. After that, the fingerprint of each save the game writes is told to the server.
// No answer (offline, a slow line): the game plays on with the save there is.
#include "hle.h"
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include "osd_text.h"

int inks_api(const char* method, const char* path, const std::string& token, const std::string& body, std::string* resp);   // hle_ssl.cpp
std::string inks_sha256(const std::string& s);   // hle_ssl.cpp
std::string inks_account_token();                // hle_account.cpp
const char* fs_user_dir();                       // hle_fs.cpp
const char* osd_text(int t);                     // hle_menu.cpp

namespace {
namespace fs = std::filesystem;
typedef std::chrono::steady_clock Clock;
const size_t kSize = 560528;
std::mutex g_m;
std::condition_variable g_cv;
bool g_started, g_done, g_sending, g_late, g_dirty;
std::string g_from;   // the save this game started from, then the last one the server was told of
Clock::time_point g_fixed_at;
bool g_fixed;

fs::path save_path() { return fs::u8path(std::string(fs_user_dir())) / "save" / "save.dat"; }
bool read_file(const fs::path& p, std::string& out) {
#ifdef _WIN32
    FILE* f = _wfopen(p.c_str(), L"rb");
#else
    FILE* f = fopen(p.c_str(), "rb");
#endif
    if (!f) return false;
    out.resize(kSize + 1);
    out.resize(fread(&out[0], 1, out.size(), f));
    fclose(f);
    return out.size() == kSize;
}
bool write_file(const fs::path& p, const std::string& d) {   // (whole or not at all)
    fs::path t = p; t += ".tmp";
#ifdef _WIN32
    FILE* f = _wfopen(t.c_str(), L"wb");
#else
    FILE* f = fopen(t.c_str(), "wb");
#endif
    if (!f) return false;
    bool ok = fwrite(d.data(), 1, d.size(), f) == d.size();
    ok = fclose(f) == 0 && ok;
    std::error_code ec;
    if (ok) fs::rename(t, p, ec);
    if (!ok || ec) { fs::remove(t, ec); return false; }
    return true;
}
bool put_right(const std::string& was, const std::string& now) {
    std::error_code ec;
    const fs::path dir = fs::u8path(std::string(fs_user_dir())) / "save-before-fix";
    fs::create_directories(dir, ec);
    char n[64]; const time_t t = time(nullptr); strftime(n, sizeof n, "save-%Y%m%d-%H%M%S.dat", localtime(&t));
    return write_file(dir / n, was) && write_file(save_path(), now);
}
std::string first_line(const std::string& s) { return s.substr(0, s.find('\n')); }

void check(const std::string& tok) {
    std::string file, a;
    if (!read_file(save_path(), file)) return;   // (a new game)
    const std::string sha = inks_sha256(file);
    { std::lock_guard<std::mutex> l(g_m); g_from = sha; }
    int st = inks_api("POST", "/api/save/guard", tok, "check " + sha + "\n", &a);
    std::string w = st == 200 ? first_line(a) : "";
    if (w == "ok send") {   // (this one is fine; the server only wants to see where the player is)
        { std::lock_guard<std::mutex> l(g_m); g_done = true; }
        g_cv.notify_all();
        inks_api("POST", "/api/save/guard", tok, "file " + sha + "\n" + file, &a);
        return;
    }
    if (w != "send") { printf("[save] %s\n", w == "ok" ? "known to the server" : "not checked (no answer from the server)"); return; }
    { std::lock_guard<std::mutex> l(g_m); g_sending = true; }
    g_cv.notify_all();
    st = inks_api("POST", "/api/save/guard", tok, "file " + sha + "\n" + file, &a);
    w = st == 200 ? first_line(a) : "";
    if (w.compare(0, 6, "fixed ") != 0) { printf("[save] %s\n", w == "ok" ? "new to the server, fine" : "not checked (no answer from the server)"); return; }
    const std::string now = a.substr(w.size() + 1);
    std::lock_guard<std::mutex> l(g_m);   // (the game does not read the file meanwhile)
    if (now.size() != kSize || g_late) { printf("[save] put right too late, next time\n"); return; }
    if (!put_right(file, now)) { printf("[save] put right, but it cannot be written\n"); return; }
    printf("[save] this save had been edited, put right: %s\n", w.c_str() + 6);
    g_from = inks_sha256(now);
    g_fixed = true; g_fixed_at = Clock::now();
}
void worker() {
    const std::string tok = inks_account_token();
    check(tok);
    std::unique_lock<std::mutex> l(g_m);
    g_done = true;
    g_cv.notify_all();
    for (int wait = 0;;) {
        if (wait) g_cv.wait_for(l, std::chrono::seconds(wait));
        else g_cv.wait(l, [] { return g_dirty; });
        g_dirty = false;
        const std::string from = g_from;
        l.unlock();
        std::this_thread::sleep_for(std::chrono::milliseconds(300));   // (the game writes in a few steps)
        std::string file, a;
        wait = 0;
        if (read_file(save_path(), file)) {
            const std::string sha = inks_sha256(file);
            if (from.empty()) { l.lock(); g_from = sha; continue; }   // (a new game's first save: looked at next time)
            if (sha != from) {
                const int st = inks_api("POST", "/api/save/guard", tok, "seal " + sha + " " + from + "\n", &a);
                if (st == 200) { l.lock(); g_from = sha; continue; }
                if (st == 0 || st >= 500) wait = 60;
            }
        }
        l.lock();
    }
}
}  // namespace

void saveguard_start() {   // (hle_fs.cpp: the game mounts its files, well before its save)
    if (!getenv("INKSPLASH_SERVER_IP") || inks_account_token().empty()) return;
    std::lock_guard<std::mutex> l(g_m);
    if (g_started) return;
    g_started = true;
    std::thread(worker).detach();
}
void saveguard_before_load() {   // the game is about to read its save: wait for the answer, not for long
    std::unique_lock<std::mutex> l(g_m);
    if (!g_started || g_done || g_late) return;
    const auto t0 = Clock::now();
    auto done = [] { return g_done; };
    if (!g_cv.wait_for(l, std::chrono::seconds(5), [] { return g_done || g_sending; }) || !g_cv.wait_for(l, std::chrono::seconds(12), done)) g_late = true;
    printf("[save] checked in %.1f s%s\n", std::chrono::duration<double>(Clock::now() - t0).count(), g_late ? " (no answer yet: playing on)" : "");
}
void saveguard_written() {   // the game wrote save.dat
    std::lock_guard<std::mutex> l(g_m);
    if (!g_started) return;
    g_dirty = true;
    g_cv.notify_all();
}
const char* saveguard_notice() {   // (hle_osd.cpp)
    std::lock_guard<std::mutex> l(g_m);
    return g_fixed && Clock::now() - g_fixed_at < std::chrono::seconds(60) ? osd_text(OT_SAVE_FIXED) : nullptr;
}
