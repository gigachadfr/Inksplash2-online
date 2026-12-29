// Updates and repairs: looking for them by itself from time to time, building in the background while the launcher is
// used, stopping the build to let the player play and taking it up again, moving the install.
#include "shell.h"
#include "embed.h"

#include <thread>

std::atomic<int> g_upd{0};
std::atomic<bool> g_relaunch{false}, g_moving{false};
string g_move_to;

namespace {
std::mutex g_mu;
string g_sha;            // of the version available
std::atomic<bool> g_rebuild{false};     // the current task is a rebuild
std::atomic<bool> g_pause{false};       // it was stopped for the game
std::atomic<bool> g_leaving{false};     // the launcher closes: what is left of the build is done at the next start
std::atomic<bool> g_play_after{false};  // the game starts once the task has ended
bool g_paused = false, g_play_online = true;
string g_kind;           // "update" / "repair": what was stopped

Env py_env() { return {{"PYTHONUTF8", "1"}, {"PYTHONUNBUFFERED", "1"}, {"-PYTHONHOME", ""}, {"-PYTHONPATH", ""}}; }
string update_py() {   // (the sources' own; the one inside this program when they are not there: a stopped update)
    std::error_code ec;
    string p = ipath(I.source) + "/tools/install/update.py";
    if (fs::exists(u8path(p), ec)) return p;
    p = I.dir + "/cache/update.py";
    write_file(p, string((const char*)k_update_py, k_update_py_len));
    return p;
}
string setup_py() { return ipath(I.source) + "/tools/install/setup.py"; }
// after update.py: the setup.py of the sources it just updated (DIR/src), whatever install.json says (an install made
// from other sources, INKSPLASH_DEV_SOURCE, moves to DIR/src: its setup.py writes the new source into install.json)
string updated_setup_py() {
    string p = I.dir + "/src/tools/install/setup.py";
    std::error_code ec;
    return fs::exists(u8path(p), ec) ? p : setup_py();
}
string mark() { return I.dir + "/cache/pending-build"; }   // (a build that has to be finished: also after the launcher was closed)
}  // namespace

bool job_is_rebuild() { return g_rebuild && g_job.running; }
bool rebuild_paused() { return g_paused; }
void rebuild_leave() { g_leaving = true; }
void paused_for_game(const char* what) { g_paused = true, g_kind = what; }
const char* paused_what() { return g_kind.c_str(); }

void check_updates() {
    if (g_upd == 1 || job_busy()) return;
    g_upd = 1;
    C.set("last_check", std::to_string(now_s()));
    std::thread([] {
        string sha;
        int rc = plat::run({ipath(I.python), "-I", update_py(), "--install", I.dir, "--check"}, py_env(), "", [&](const string& l) {
            if (starts_with(l, "@@update ")) sha = trim(l.substr(9));
        });
        lg("update check: %d %s", rc, sha.c_str());
        {
            std::lock_guard<std::mutex> g(g_mu);
            g_sha = sha.substr(0, sha.find(' '));
        }
        g_upd = rc == 10 ? 3 : rc == 0 ? 2 : 4;
        plat::on_main([] {});
    }).detach();
}

// update.py (new sources) then setup.py (rebuilds what changed, new launcher); repair = setup.py only
void start_rebuild(bool update) {
    if (G.running || G.starting) return;
    std::error_code ec;
    if (!job_start(T(update ? "job.update" : "job.repair"), [update](Job& j) -> int {
            write_file(mark(), update ? "update\n" : "repair\n");
            if (update) {
                j.push(string("@@step 1 6 ") + T("job.sources"));
                if (int rc = job_run(j, {ipath(I.python), "-I", update_py(), "--install", I.dir}, py_env())) return rc;
            }
            return job_run(j, {ipath(I.python), "-I", update ? updated_setup_py() : setup_py(), "--install", I.dir, "--progress"}, py_env(), I.dir);
        }, [update](Job& j) {
            std::error_code e;
            bool ok = j.status == 0, stopped = g_pause.exchange(false);
            if (ok || (!stopped && !g_leaving)) fs::remove(u8path(mark()), e);
            plat::on_main([ok, stopped, update] {
                g_rebuild = false;
                if (stopped) {
                    g_job.done = false;
                    g_paused = true;
                    g_kind = update ? "update" : "repair";
                    game_start(g_play_online);
                    return;
                }
                if (!ok) {
                    if (!g_job.cancelled) note_add("build", "build-" + std::to_string(now_s()), T("note.build_bad"), T("note.build_bad_h"), PG_SETTINGS, 0, "install");
                    if (g_play_after.exchange(false)) game_start(g_play_online);
                    return;
                }
                load_install(I.dir);
                g_upd = 2;
                note_add("build", "build-" + std::to_string(now_s()), T(update ? "note.build_ok" : "note.repair_ok"), T("note.build_ok_h"), PG_PLAY);
                // the launcher itself may have been replaced (setup.py renames the running one to .old): the new one takes over
                if (g_play_after.exchange(false)) C.set("play_after", g_play_online ? "online" : "offline");
                if (!window_in_use() && (SDL_GetWindowFlags(g_win) & SDL_WINDOW_HIDDEN)) C.set("start_hidden", "1");
                C.save();
                g_relaunch = true;
                quit_launcher();
            });
        }))
        toast(TK_INFO, T("job.busy"));
    else
        g_rebuild = true, g_paused = false;
}

void rebuild_pause_for_game(bool online) {
    if (phone_making()) { phone_pause(online); return; }
    if (job_yields()) { prep_pause(online); return; }
    if (!job_is_rebuild()) return;
    g_play_online = online;
    int st = g_job.step, n = g_job.steps;
    if ((n == 5 && st == 5) || (n == 6 && st == 1)) {   // (files are being put in place: a few seconds, then the game)
        g_play_after = true;
        toast(TK_INFO, T("job.play_soon"));
        return;
    }
    g_pause = true;
    job_cancel();
}

void start_move(const string& to) {
    g_moving = true;
    net::stop();
    bool ok = job_start(T("job.move"), [to](Job& j) -> int { return move_run(j, to); }, [to](Job& j) {
        bool good = j.status == 0;
        plat::on_main([good, to] {
            g_moving = false;
            if (!good) { net::start(); return; }
            g_move_to = to;
            g_relaunch = true;
            quit_launcher();
        });
    });
    if (!ok) g_moving = false;
}

void updates_frame() {
    if (g_shot_page >= 0) return;
    phone_frame();
    static int seen = 0;
    static bool first = true;
    if (first) {   // (what the launcher was asked to do before it was replaced, or closed)
        first = false;
        string p = C.get("play_after");
        if (!p.empty()) {
            C.kv.erase("play_after");
            C.dirty = true;
            game_start(p == "online");
        } else if (string k = trim(read_file(mark())); k == "update" || k == "repair") {
            toast(TK_INFO, T("job.resumed"));
            start_rebuild(k == "update");
        }
    }
    int u = g_upd;
    if (u != seen && u == 3) {
        string sha;
        {
            std::lock_guard<std::mutex> g(g_mu);
            sha = g_sha;
        }
        note_add("update", "update-" + sha.substr(0, 12), T("home.update_ready"), T("note.update_h"), PG_PLAY);
    }
    seen = u;
    if (G.running || G.starting) return;
    if (g_paused && !g_job.running) {   // (the game has ended: the build goes on)
        g_paused = false;
        if (g_kind != "prepare" && g_kind != "phone") {
            start_rebuild(g_kind == "update");
            return;
        }
    }
    if (job_busy()) return;
    prep_frame();
    int64_t last = atoll(C.get("last_check", "0").c_str());
    if (C.on("check_updates", true) && u != 1 && now_s() - last > 3600) check_updates();
    static double idle = 0;   // "install by itself": after two minutes without the launcher in front
    if (window_in_use() || u != 3 || !C.on("auto_update", false)) idle = anim::now();
    else if (anim::now() - idle > 120) idle = anim::now() + 3600, start_rebuild(true);
}
