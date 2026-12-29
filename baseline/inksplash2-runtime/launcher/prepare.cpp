// The game's shaders, built before playing: "inksplash2 --prepare-shaders" (runtime/nvn/vulkan/prep_run.h) does it, behind everything
// else on the PC. It gives way to a game, an update or any other task, then goes on by itself; what is done stays done.
// launcher.ini "prep": not there: never answered, 1: wanted (kept up to date after updates and driver changes), 0: no.
#include "shell.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <fstream>

namespace {
struct State {
    bool list = false;      // this version of the game can do it
    bool file = false, stale = false;   // something is prepared; for another driver or card
    int ready = 0, total = 0, failed = 0;
    uint64_t bytes = 0;
    bool complete() const { return file && !stale && total > 0 && ready + failed >= total; }
};
State g_st;
double g_st_at = -100;
std::atomic<int> g_ready{0}, g_total{0}, g_failed{0}, g_built{0};
std::atomic<int64_t> g_left{-1};      // seconds, -1: not known yet
std::atomic<int> g_play{-1};          // stopped for the game: online or not
std::atomic<bool> g_open{false};      // started, and what came of it not looked at yet
const uint64_t kRoom = 1600ull << 20;   // what it may take on the disk

const State& look(bool now = false) {
    if (!now && anim::now() - g_st_at < 2) return g_st;
    g_st_at = anim::now();
    std::error_code ec;
    State s;
    string game = ipath(I.game), at = game + "/cache/prepared.";
    s.list = I.ok && fs::exists(u8path(game + "/shaders.list"), ec);
    string t = read_file(at + "txt");
    s.stale = starts_with(t, "stale");
    s.file = fs::exists(u8path(at + "bin"), ec);
    if (s.file) s.bytes = fs::file_size(u8path(at + "bin"), ec);
    if (!s.stale) sscanf(t.c_str(), "%d %d %d", &s.ready, &s.total, &s.failed);
    return g_st = s;
}

int run(Job& j, const string& exe, const string& game, const Env& env) {
    std::ofstream log(u8path(state("prepare.log")), std::ios::binary | std::ios::trunc);
    std::error_code ec;
    int last = -1, same = 0, before = 0;
    std::deque<std::pair<double, int>> seen;   // (the last minute: how fast it goes)
    for (;;) {
        string err;
        int rc = plat::run({exe, "--prepare-shaders"}, env, game, [&](const string& l) {
            int a = 0, b = 0, c = 0, d = 0;
            if (sscanf(l.c_str(), "@@PREP scan %d %d", &a, &b) == 2) {
                std::lock_guard<std::mutex> g(j.mu);
                j.step_text = T("prep.scan");
                j.prog_done = a, j.prog_total = b;
            } else if (sscanf(l.c_str(), "@@PREP build %d %d %d %d", &a, &b, &c, &d) == 4) {
                double s = (double)SDL_GetTicks() / 1000;
                g_ready = a, g_total = b, g_failed = d, g_built = before + c;
                seen.push_back({s, a + d});
                while (seen.size() > 2 && s - seen.front().first > 60) seen.pop_front();
                double dt = s - seen.front().first;
                int dn = a + d - seen.front().second;
                g_left = dt > 8 && dn > 0 ? (int64_t)((b - a - d) * dt / dn) : -1;
                std::lock_guard<std::mutex> g(j.mu);
                j.step_text = g_left >= 0 ? TF("prep.left", fmt_left(g_left).c_str()) : string(T("prep.building"));
                j.prog_done = std::min(a + d, b), j.prog_total = b;
            } else if (starts_with(l, "@@PREP error ")) {
                err = trim(l.substr(13));
            } else if (!starts_with(l, "@@")) {
                log << l << "\n";
                log.flush();
            }
        }, &j.pid, true);
        if (j.cancelled) {   // (stopped here, not by the driver: no program is suspected)
            fs::remove(u8path(game + "/cache/prepared.try"), ec);
            return 130;
        }
        log << "[launcher] ended with " << rc << " " << err << "\n";
        if (rc == 0) return 0;
        if (!err.empty()) {
            j.push("@@error " + string(T(err == "write" ? "prep.err_write" : "prep.err_files")));
            return rc;
        }
        // 8: it asks for a new process (prep_run.h). Else the graphics driver died on a shader: started again, it tries the ones it was on
        // alone and leaves the culprit aside
        int done = g_ready + g_failed;
        before = g_built;
        same = done > last ? 0 : same + 1;
        last = done;
        if (same >= 6) {
            j.push("@@error " + string(T("prep.err_driver")));
            return rc;
        }
        if (rc != 8) j.push(T("prep.again"));
    }
}
}  // namespace

void prep_start() {
    if (G.running || G.starting || g_job.running) return;
    const State& s = look(true);
    if (!s.list) return;
    string game = ipath(I.game), exe = ipath(I.exe);
    if (plat::free_bytes(game) + s.bytes < kRoom) {
        C.set("prep", "0");
        toast(TK_BAD, TF("prep.no_room", human((double)kRoom).c_str()));
        return;
    }
    C.set("prep", "1");
    Env env = game_env();
    env_set(env, "INKSPLASH_RPC", "0");
    g_ready = s.stale ? 0 : s.ready, g_total = s.total, g_failed = s.failed, g_left = -1, g_built = 0, g_play = -1;
    string built = I.built;
    g_open = true;
    if (!job_start(T("prep.title"), [=](Job& j) -> int { return run(j, exe, game, env); }, [built](Job& j) {
        int st = j.status;
        bool stopped = j.cancelled;
        if (st == JOB_GAVE_WAY) { g_open = false; return; }
        plat::on_main([=] {
            g_open = false;
            look(true);
            if (int online = g_play.exchange(-1); online >= 0) {
                g_job.done = false;
                paused_for_game("prepare");
                game_start(online);
                return;
            }
            if (st == 0) C.set("prep_built", built);
            else C.set("prep", "0");
            if (st == 0 && g_built > 200) note_add("build", "prep-" + std::to_string(now_s()), T("prep.done"), T("prep.done_h"), PG_PLAY);
            else if (stopped) g_job.done = false, toast(TK_INFO, T("prep.stopped"));
        });
    }, true)) g_open = false;
}
void prep_pause(bool online) {
    if (!job_yields() || phone_making()) return;
    g_play = online ? 1 : 0;
    job_cancel();
}
void prep_frame() {
    static double next = 0;
    if (next == 0) next = anim::now() + 3;   // (let the launcher open first)
    if (C.get("prep") != "1" || g_open || g_job.running || G.running || G.starting || anim::now() < next) return;
    next = anim::now() + 3;
    const State& s = look();
    if (!s.list || (s.complete() && C.get("prep_built") == I.built)) return;
    if (SDL_GetPowerInfo(nullptr, nullptr) == SDL_POWERSTATE_ON_BATTERY) return;   // (not by itself on a battery)
    if (s.stale) toast(TK_INFO, T("prep.stale"));
    prep_start();
}
bool prep_missing() {
    const State& s = look();
    return s.list && !s.complete() && C.get("prep") != "1";
}
bool prep_offer() {
    return C.get("prep").empty() && !g_job.running && !G.running && !G.starting && look().list && !look().complete();
}
void prep_card() {
    const State& s = look();
    if (!s.list) return;
    if (card_begin("t_prep")) {
        sticker(T("prep.card"), COL_ORANGE);
        label_dim(T("prep.help"));
        gap(2);
        bool run = job_yields() && !phone_making(), paused = rebuild_paused() && !strcmp(paused_what(), "prepare");
        int ready = run ? g_ready.load() : s.ready, total = run ? g_total.load() : s.total;
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(px(24), px(24)));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 mid(p.x + px(12), p.y + px(12));
        if (run) spinner(dl, mid, px(9), theme().a);
        else icon_at(dl, mid, 24, U(s.complete() ? COL_OK : s.stale || paused ? COL_WARN : COL_DIM), s.complete() ? ICO_CHECK_CIRCLE : s.stale ? ICO_WARNING_CIRCLE : paused ? ICO_PAUSE : ICO_CLOCK);
        ImGui::SameLine();
        string t = run ? (g_left >= 0 ? TF("prep.left", fmt_left(g_left).c_str()) : string(T(total ? "prep.building" : "prep.scan")))
                 : s.stale ? T("prep.stale") : s.complete() ? T("prep.ready") : paused ? T("prep.paused") : ready ? T("prep.partial") : T("prep.none");
        { Font f(T_STRONG); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(t.c_str()); ImGui::PopTextWrapPos(); }
        if (total > 0 && !s.stale) {
            if (!s.complete() || run) {
                ImVec2 q = ImGui::GetCursorScreenPos();
                float w = ImGui::GetContentRegionAvail().x;
                ImGui::Dummy(ImVec2(w, px(12)));
                ink_bar(dl, q, ImVec2(q.x + w, q.y + px(12)), anim::to(ImGui::GetID("prepbar"), std::clamp((float)ready / (float)total, 0.f, 1.f), 5), theme().a, theme().b);
            }
            label_dim(TF("prep.count", fmt_num(ready).c_str(), fmt_num(total).c_str(), human((double)s.bytes).c_str()));
        }
        gap(4);
        bool busy = G.running || G.starting || job_busy();
        if (run) {
            if (btn(T("prep.stop"), ICO_STOP)) job_cancel();
        } else {
            ImGui::BeginDisabled(busy);
            const char* l = T(s.complete() ? "prep.check" : ready ? "prep.go_on" : "prep.start");
            if (btn(l, s.complete() ? ICO_ARROWS_CLOCKWISE : ICO_LIGHTNING, s.complete() ? B_SOFT : B_INK)) prep_start();
            if (s.file) {
                flow(T("prep.erase"));
                if (btn(T("prep.erase"), ICO_TRASH, B_GHOST)) confirm(T("prep.confirm_erase"), [] {
                    std::error_code ec;
                    for (const char* n : {"bin", "idx", "txt", "try", "code"}) fs::remove(u8path(ipath(I.game) + "/cache/prepared." + n), ec);
                    C.set("prep", "0");
                    look(true);
                });
            }
            ImGui::EndDisabled();
        }
    }
    card_end();
}
