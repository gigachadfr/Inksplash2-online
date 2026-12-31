// install.json, and starting the game the way Play.bat / inksplash2.sh do: environment, online sign-in, festival title
// logos, logs (rotation, size cap), short log, crash detection and the crash report.
#include "shell.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <thread>

Install I;
Game G;

bool load_install(const string& dir) {
    string j = read_file(dir + "/install.json");
    if (j.empty()) return false;
    I = Install();
    I.dir = dir;
    I.source = json_str(j, "source");
    I.python = json_str(j, "python");
    I.game = json_str(j, "game");
    I.exe = json_str(j, "exe");
    I.login = json_str(j, "login");
    I.server = json_str(j, "server");
    I.repo = json_str(j, "repo");
    I.language = json_str(j, "language");
    I.built = json_str(j, "built");
    I.ok = !I.game.empty() && !I.exe.empty();
    return I.ok;
}
string ipath(const string& rel) {
    if (rel.empty()) return rel;
    fs::path p = u8path(rel);
    return p.is_absolute() ? rel : path_str(u8path(I.dir) / p);
}
string state(const string& rel) { return plat::state_dir() + (rel.empty() ? "" : "/" + rel); }

static Env read_env_file(const string& p) {
    Env e;
    std::ifstream f(u8path(p));
    string l;
    while (std::getline(f, l)) {
        l = trim(l);
        if (l.empty() || l[0] == '#') continue;
        size_t eq = l.find('=');
        if (eq == string::npos) continue;
        string k = trim(l.substr(0, eq)), v = trim(l.substr(eq + 1));
        if (v.size() >= 2 && (v[0] == '"' || v[0] == '\'') && v.back() == v[0]) v = v.substr(1, v.size() - 2);
        if (!k.empty()) e.push_back({k, v});
    }
    return e;
}
void env_set(Env& e, const string& k, const string& v) {
    for (auto& kv : e)
        if (kv.first == k) {
            kv.second = v;
            return;
        }
    e.push_back({k, v});
}

// Writes the game's output to splat2.log; past the cap (INKSPLASH_LOG_CAP_MB, 512 by default) the rest goes to
// splat2.more.log, started over at each half cap (the previous one kept as splat2.more.prev.log), as inksplash2.sh does.
struct LogSink {
    FILE* f = nullptr;
    string dir;
    int64_t n = 0, cap = 0, lim = 0;
    int part = 0;
    bool crash = false;
    static FILE* open_w(const string& p) {
#ifdef _WIN32
        return _wfopen(u8path(p).c_str(), L"wb");
#else
        return fopen(p.c_str(), "wb");
#endif
    }
    void open(const string& d, int64_t cap_bytes) {
        dir = d;
        cap = lim = cap_bytes;
        f = open_w(dir + "/splat2.log");
    }
    void line(const string& l) {
        if (!crash && starts_with(l, "[crash] ")) crash = true;
        if (!f) return;
        fwrite(l.data(), 1, l.size(), f);
        fputc('\n', f);
        n += (int64_t)l.size() + 1;
        if (cap && n >= lim) {
            std::error_code ec;
            if (!part) fprintf(f, "[log] log over %lld MB: continued in splat2.more.log (INKSPLASH_LOG_CAP_MB)\n", (long long)(cap >> 20));
            fclose(f);
            if (part) fs::rename(u8path(dir + "/splat2.more.log"), u8path(dir + "/splat2.more.prev.log"), ec);
            f = open_w(dir + "/splat2.more.log");
            part++;
            lim = cap / 2;
            n = 0;
        }
    }
    void close() {
        if (f) fclose(f);
        f = nullptr;
    }
};

// previous logs: splat2.log -> logs/splat2-<date>.log (10 kept, none over 200 MB) and splat2.prev.log
static void rotate_logs(const string& st) {
    std::error_code ec;
    fs::path d = u8path(st), logs = d / "logs";
    fs::create_directories(logs, ec);
    fs::path cur = d / "splat2.log";
    if (fs::exists(cur, ec)) {
        if (fs::file_size(cur, ec) <= (200u << 20)) fs::copy_file(cur, logs / ("splat2-" + now_stamp() + ".log"), fs::copy_options::overwrite_existing, ec);
        fs::rename(cur, d / "splat2.prev.log", ec);
    }
    vector<fs::path> old;
    for (auto& e : fs::directory_iterator(logs, ec)) {
        string n = path_str(e.path().filename());
        if (!starts_with(n, "splat2-")) continue;
        if (e.file_size(ec) > (200u << 20)) fs::remove(e.path(), ec);
        else old.push_back(e.path());
    }
    std::sort(old.begin(), old.end());
    for (size_t i = 0; i + 10 < old.size(); i++) fs::remove(old[i], ec);
    for (const char* n : {"splat2.more.log", "splat2.more.prev.log", "splat2.short.log"}) fs::remove(d / n, ec);
}

// What a report sends, kept apart when the game crashes: the next game starts these logs over. The short log, and the end of the long one
// (8 MB: the server's limit), in the file it went on in when it is over its cap.
static string report_file(const char* n) { return state("report") + "/" + n; }
static void keep_report() {
    string st = state("");
    std::error_code ec;
    fs::remove_all(u8path(state("report")), ec);
    fs::create_directories(u8path(state("report")), ec);
    const uintmax_t max = 8u << 20;
    string more = st + "/splat2.more.log", log = st + "/splat2.log";
    if (fs::exists(u8path(more), ec) && fs::file_size(u8path(more), ec) > 0) log = more;
    for (auto& f : {std::make_pair(st + "/splat2.short.log", report_file("splat2.short.log")), std::make_pair(log, report_file("splat2.log"))}) {
        std::ifstream in(u8path(f.first), std::ios::binary);
        if (!in) continue;
        in.seekg(0, std::ios::end);
        uintmax_t n = (uintmax_t)in.tellg(), from = n > max - 64 ? n - (max - 64) : 0;
        if (!n) continue;
        in.seekg((std::streamoff)from);
        std::ofstream out(u8path(f.second), std::ios::binary);
        if (from) out << "[report] (start of the log cut)\n";
        out << in.rdbuf();
    }
}

Env game_env() {
    auto hex = [](const ImVec4& c) {
        char b[8];
        snprintf(b, sizeof b, "%02X%02X%02X", (int)(c.x * 255 + 0.5f) & 255, (int)(c.y * 255 + 0.5f) & 255, (int)(c.z * 255 + 0.5f) & 255);
        return string(b);
    };
    string game = ipath(I.game), st = state("");
    Env env = {
        {"INKSPLASH_IMG", game + "/data/img"},
        {"INKSPLASH_ROMFS", game + "/data/romfs"},
        {"INKSPLASH_AOC_DIR", game + "/data/aoc"},
        {"INKSPLASH_USERDATA", userdata_dir()},   // (of the account in use)
        {"INKSPLASH_LANG", C.get("INKSPLASH_LANG").empty() ? g_lang : C.get("INKSPLASH_LANG")},   // ("": the launcher's)
        {"INKSPLASH_LIFT_ALL", "1"},
        {"INKSPLASH_NVN_INT", "0=53"},
        {"INKSPLASH_FPS", "0"},
        {"INKSPLASH_AUX", "bypass"},
        {"INKSPLASH_SHADOW_SCALE", "1"},
        {"LARECOMP_SYNC_SHADERS", "persistent"},
        {"LARECOMP_OCCLUSION", "real"},
        {"INKSPLASH_SETTINGS_FILE", state("recomp_settings.ini")},   // (the same for every account)
        {"INKSPLASH_MODS_DIR", mods_dir()},                          // (the same for every account)
        {"INKSPLASH_MODS_HEARD", C.on("mods_creator") ? "1" : "0"},   // (page_mods.cpp: the sounds of the last game)
        {"INKSPLASH_MENU_INK", hex(theme().a) + "," + hex(theme().b)},
    };
    settings_env(env);   // (the launcher's settings; the graphics ones are in recomp_settings.ini)
    for (auto& kv : read_env_file(st + "/options.txt")) env_set(env, kv.first, kv.second);   // (advanced, as Play.bat)
#ifndef _WIN32
    string lib = game + "/lib";
    const char* old = getenv("LD_LIBRARY_PATH");
    env_set(env, "LD_LIBRARY_PATH", lib + (old && *old ? ":" + string(old) : ""));
#endif
    return env;
}

void game_start(bool online) {
    if (G.running || G.starting) return;
    G.starting = true;
    G.crashed = false;
    G.code = 0;
    if (G.report != REPORT_SENDING) G.report = REPORT_NONE;
    {
        std::lock_guard<std::mutex> g(G.mu);
        G.status = "game.preparing";   // (G.status: an i18n.txt key, shown with T())
        G.link.clear();
        G.lines.clear();
    }
    std::thread([online] {
        auto status = [](const string& s) {
            std::lock_guard<std::mutex> g(G.mu);
            G.status = s;
            lg("game: %s", s.c_str());
        };
        string st = state(""), game = ipath(I.game), py = ipath(I.python), src = ipath(I.source), on = online_dir(), user = userdata_dir();   // (of the account in use)
        std::error_code ec;
        fs::create_directories(u8path(user), ec);
        if (cloud_state() != CL_OFF && cloud_state() != CL_SIGNED_OUT) {   // the newest save, before anything reads it
            status("game.cloud");
            if (!cloud_before_game()) {
                plat::on_main([online] { cloud_play_after(online); });
                std::lock_guard<std::mutex> g(G.mu);
                G.status.clear();
                G.starting = false;
                return;
            }
        }
        Env env = game_env();
        // online: the account and the server's settings (inksplash2-login: Discord in the browser the first time)
        if (online && !I.server.empty()) {
            status("game.connecting");
            int rc = plat::run({ipath(I.login), "-server", I.server, "-state", on}, {}, "", [](const string& l) {
                std::lock_guard<std::mutex> g(G.mu);
                size_t h = l.find("https://");
                if (h != string::npos) G.link = trim(l.substr(h));
                G.lines.push_back(l);
            });
            if (rc == 0) {
                for (auto& kv : read_env_file(on + "/online.env")) env_set(env, kv.first, kv.second);
                fs::create_directories(u8path(on + "/bcat"), ec);
                env_set(env, "INKSPLASH_ACCOUNT_FILE", on + "/account.txt");
                env_set(env, "INKSPLASH_BCAT_DIR", on + "/bcat");
            } else {
                std::lock_guard<std::mutex> g(G.mu);
                G.lines.push_back(T("game.offline"));
            }
            std::lock_guard<std::mutex> g(G.mu);
            G.link.clear();
        }
        // special festivals' title logos, made from the player's romfs (redone only when needed)
        string tl = src + "/tools/patch/title_logo.py";
        if (fs::exists(u8path(tl), ec) && fs::exists(u8path(py), ec)) {
            status("game.logos");
            if (plat::run({py, "-I", tl, "build", game + "/data/romfs", st + "/titlelogo"}, {}, "", nullptr) == 0)
                env_set(env, "INKSPLASH_TITLELOGO_DIR", st + "/titlelogo");
        }
        rotate_logs(st);
        LogSink sink;
        const char* capv = nullptr;
        for (auto& kv : env)
            if (kv.first == "INKSPLASH_LOG_CAP_MB") capv = kv.second.c_str();
        sink.open(st, (int64_t)(capv ? atoll(capv) : 512) << 20);
        status("game.playing");
        G.running = true;
        G.starting = false;
        lg("game start: %s", ipath(I.exe).c_str());
        int code = plat::run({ipath(I.exe)}, env, game, [&](const string& l) { sink.line(l); }, &G.pid, false);
        sink.close();
        lg("game exit: %d%s", code, sink.crash ? " (crash line)" : "");
        // short log (tools/logsum.py): the file to send
        status("game.summary");
        string sum = game + "/logsum.py";
        if (fs::exists(u8path(sum), ec) && fs::exists(u8path(py), ec))
            plat::run({py, "-I", sum, st + "/splat2.log", st + "/splat2.more.prev.log", st + "/splat2.more.log", "-o", st + "/splat2.short.log"}, {}, "", nullptr);
        telemetry_after_game();   // (only for those who said yes)
        {
            std::lock_guard<std::mutex> g(G.mu);
            G.short_log = fs::exists(u8path(st + "/splat2.short.log"), ec) ? st + "/splat2.short.log" : st + "/splat2.log";
            G.status.clear();
        }
        G.code = code;
        bool crashed = (code != 0 && !G.stopped) || sink.crash;
        if (crashed && G.report != REPORT_SENDING) keep_report(), G.report = REPORT_NONE;   // (while the report of the crash before leaves, its files stay)
        G.crashed = crashed;
        G.stopped = false;
        G.running = false;
        G.ended = true;
        plat::on_main([] {});   // (a hidden launcher looks at once, not at its next second)
        cloud_after_game();
    }).detach();
}

void game_stop() {
    if (!G.running) return;
    G.stopped = true;
    plat::kill(G.pid);
}

// The report, sent to the server (inksplash2-login -report) by a thread of its own: after a game the job strip is often taken again at once
// by the build or the shaders it had interrupted.
void send_report(bool last_crash) {
    if (G.report.exchange(REPORT_SENDING) == REPORT_SENDING) return;
    string on = online_dir();   // (of the account in use now)
    std::thread([on, last_crash] {
        if (!last_crash) keep_report();
        int rc = plat::run({ipath(I.login), "-server", I.server, "-state", on, "-report", report_file("splat2.short.log"), "-report", report_file("splat2.log")}, {}, "",
                           [](const string& l) { lg("report: %s", l.c_str()); });
        G.report = rc == 0 ? REPORT_SENT : REPORT_FAILED;
        plat::on_main([rc] { report_done(rc == 0); });
    }).detach();
}
