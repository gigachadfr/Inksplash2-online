// "Play on a phone": the Android version of the player's own game. tools/install/android.py compiles its code for the phone (a task of the
// launcher, that gives way to a game or an update and goes on by itself); then inksplash2-login -send shows a code and sends the game to
// the phone that gives it, over the Internet or through a USB cable (server/send). That goes on whatever page is shown, and holds while
// the player is in a game.
#include "shell.h"

#include <algorithm>
#include <cstring>

namespace {
enum Step { S_NONE, S_MAKE, S_SCAN, S_CODE, S_CHECK, S_SEND, S_WAIT, S_SERVER, S_DONE, S_FAILED };
struct State {
    Step step = S_NONE;
    string code, phone, way, cable, error;
    int64_t have = 0, total = 0;
    double speed = 0;      // bytes a second
} g;
std::mutex g_mu;           // (g: also written by the sender's thread)
std::unique_ptr<plat::Child> g_child;
bool g_want = false;       // asked for: made again after what interrupted it
std::atomic<int> g_play{-1};   // stopped for the game: online or not
std::atomic<bool> g_making{false};
string g_adb;
double g_t0 = 0, g_next = 0;
int64_t g_b0 = 0;
bool g_held = false;

string script() { return ipath(I.source) + "/tools/install/android.py"; }
string library() { return I.dir + "/work/android/libgame.so"; }
int abi() {
    string t = read_file(ipath(I.source) + "/android/game/game_abi.h");
    size_t at = t.find("#define GAME_ABI ");
    return at == string::npos ? 0 : atoi(t.c_str() + at + 17);
}
State now() { std::lock_guard<std::mutex> l(g_mu); return g; }
void fail(const string& why) {
    std::lock_guard<std::mutex> l(g_mu);
    g.step = S_FAILED, g.error = why;
}

void line(const string& l) {   // (from the sender's thread)
    if (!starts_with(l, "@@")) { lg("phone: %s", l.c_str()); return; }
    size_t sp = l.find(' ');
    string k = l.substr(2, sp == string::npos ? string::npos : sp - 2), v = sp == string::npos ? "" : trim(l.substr(sp + 1));
    long long a = 0, b = 0;
    bool two = sscanf(v.c_str(), "%lld %lld", &a, &b) == 2;
    std::lock_guard<std::mutex> q(g_mu);
    if (k == "scan" && two) g.step = S_SCAN, g.have = a, g.total = b;
    else if (k == "code") g.step = S_CODE, g.code = v, g.phone.clear(), g.have = g.total = 0;
    else if (k == "phone") g.phone = v, g.step = S_CHECK;
    else if (k == "way") g.way = v;
    else if (k == "cable") g.cable = v;
    else if (k == "wait") g.step = v == "server" ? S_SERVER : S_WAIT, g_t0 = 0;
    else if (k == "progress" && two) {
        double t = (double)SDL_GetTicks() / 1000;
        if (g.step != S_SEND || g_t0 == 0) g_t0 = t, g_b0 = a, g.speed = 0;
        else if (t - g_t0 > 2) {
            double s = (double)(a - g_b0) / (t - g_t0);
            g.speed = g.speed > 0 ? g.speed * 0.6 + s * 0.4 : s;
            g_t0 = t, g_b0 = a;
        }
        g.step = S_SEND, g.have = a, g.total = b;
    } else if (k == "done") g.step = S_DONE;
    else if (k == "error") g.step = S_FAILED, g.error = v;
    if (k != "progress" && k != "scan") lg("phone: %s", k == "code" ? "code" : l.c_str());   // (the code stays out of the log)
    if (g.step == S_DONE) plat::on_main([] { note_add("build", "phone-" + std::to_string(now_s()), T("phone.done"), T("phone.done_h"), PG_SETTINGS, 0, "install"); });
}

void send() {
    vector<string> a = {ipath(I.login), "-server", I.server, "-state", online_dir(), "-send", ipath(I.game), "-lib", library(), "-abi", std::to_string(abi()), "-hashes", state("cache/phone-files.json")};
    if (!g_adb.empty()) a.push_back("-adb"), a.push_back(g_adb);
    if (getenv("INKSPLASH_INSECURE")) a.push_back("-insecure");
    std::error_code ec;
    fs::create_directories(u8path(state("cache")), ec);
    { std::lock_guard<std::mutex> l(g_mu); g = State(); g.step = S_SCAN; }
    g_t0 = 0, g_held = false;
    g_child = std::make_unique<plat::Child>();
    if (!g_child->start(a, line)) g_child.reset(), fail("inksplash2-login");
}
void end() {
    if (g_child) g_child->stop();
    g_child.reset();
    g_want = false;
    std::lock_guard<std::mutex> l(g_mu);
    g = State();
}

void make() {
    if (G.running || G.starting || job_busy()) return;
    bool cable = C.on("phone_cable");
    { std::lock_guard<std::mutex> l(g_mu); g = State(); g.step = S_MAKE; }
    g_want = true, g_play = -1, g_making = true;
    if (!job_start(T("phone.building"), [cable](Job& j) -> int {
        vector<string> a = {ipath(I.python), "-I", script(), "--install", I.dir, "--progress"};
        if (cable) a.push_back("--cable");
        return job_run(j, a, {{"PYTHONUTF8", "1"}, {"PYTHONUNBUFFERED", "1"}, {"-PYTHONHOME", ""}, {"-PYTHONPATH", ""}}, I.dir);
    }, [](Job& j) {
        int st = j.status;
        bool stopped = j.cancelled;
        string adb, err;
        {
            std::lock_guard<std::mutex> l(j.mu);
            for (auto& m : j.machine) if (starts_with(m, "adb ")) adb = trim(m.substr(4));
            err = j.error_text;
        }
        plat::on_main([=] {
            g_making = false;
            if (st == JOB_GAVE_WAY) return;   // (an update, a repair: phone_frame starts again after it)
            if (int online = g_play.exchange(-1); online >= 0) {
                g_job.done = false;
                paused_for_game("phone");
                game_start(online);
                return;
            }
            g_want = false;
            if (st == 0) {
                g_job.done = false;
                g_adb = adb;
                send();
            } else if (stopped) g_job.done = false, end();
            else fail(err.empty() ? T("job.failed_h") : err);
        });
    }, true)) g_making = false, end();
}

// the code, a box a letter
void code_boxes(const string& c) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float room = ImGui::GetContentRegionAvail().x, gap_ = px(8), w = std::min(px(56), (room - 6 * gap_) / 6), h = w * 1.22f, x = p.x;
    Font f(F_black, w / g_scale * 0.66f);
    for (size_t i = 0; i < c.size(); i++) {
        ImVec2 a(x, p.y), b(x + w, p.y + h);
        dl->AddRectFilled(a, b, U(ImVec4(0.05f, 0.035f, 0.09f, 0.9f)), px(12));
        dl->AddRect(a, b, U(theme().a, 0.55f), px(12), px(1.5f));
        text_center(dl, a, b, U(theme().a), c.substr(i, 1));
        x += w + gap_ + (i == 2 ? gap_ : 0);
    }
    ImGui::Dummy(ImVec2(x - p.x, h));
}
void status(const char* icon, const ImVec4& c, bool turns, const string& t) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(px(24), px(24)));
    ImVec2 mid(p.x + px(12), p.y + px(12));
    if (turns) spinner(ImGui::GetWindowDrawList(), mid, px(9), c);
    else icon_at(ImGui::GetWindowDrawList(), mid, 24, U(c), icon);
    ImGui::SameLine();
    Font f(T_STRONG);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(t.c_str());
    ImGui::PopTextWrapPos();
}
void bar(float f) {
    ImVec2 q = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    ImGui::Dummy(ImVec2(w, px(12)));
    ink_bar(ImGui::GetWindowDrawList(), q, ImVec2(q.x + w, q.y + px(12)), f < 0 ? -1 : anim::to(ImGui::GetID("phonebar"), std::clamp(f, 0.f, 1.f), 5), theme().a, theme().b);
}
}  // namespace

bool phone_making() { return g_making; }
bool phone_can() { std::error_code ec; return I.ok && !I.server.empty() && fs::exists(u8path(script()), ec); }
void phone_pause(bool online) {   // Play while the phone's version is compiled: later
    if (!g_making) return;
    g_play = online ? 1 : 0;
    job_cancel();
}
void phone_leave() { if (g_child) g_child->stop(); g_child.reset(); }
void phone_frame() {
    if (g_want && !g_making && !g_job.running && !G.running && !G.starting && !rebuild_paused() && anim::now() > g_next) g_next = anim::now() + 3, make();
    bool hold = G.running || G.starting;
    if (g_child && hold != g_held) {   // (nothing is sent while the player is in a game)
        g_held = hold;
        g_child->write(hold ? "hold\n" : "go\n");
        std::lock_guard<std::mutex> l(g_mu);
        g_t0 = 0, g.speed = 0;
    }
    if (g_child && !g_child->alive()) {
        g_child->stop();
        g_child.reset();
        State s = now();
        if (s.step != S_DONE && s.step != S_FAILED) fail("inksplash2-login");
    }
}

void phone_card() {
    State s = now();
    if (const char* t = getenv("INKSPLASH_SHOT_PHONE"); t && g_shot_page >= 0) {   // (the tests' pictures)
        s.step = (Step)atoi(t), s.code = "K7PXRW", s.phone = "Samsung SM-S942B", s.way = "direct", s.cable = "off";
        s.have = 2911000000, s.total = 7712000000, s.speed = 31.5e6, s.error = "abi";
    } else if (!phone_can()) return;
    if (card_begin("t_phone")) {
        sticker(T("phone.title"), theme().b);
        bool busy = G.running || G.starting || job_busy();
        float f = s.total > 0 ? (float)((double)s.have / (double)s.total) : -1;
        const char* name = s.phone.empty() ? "Android" : s.phone.c_str();
        string how;
        if (s.way == "cable" || s.way == "direct" || s.way == "relay") how = T(("phone.w_" + s.way).c_str());
        string cable = s.cable == "on" ? "phone.cable_on" : s.cable == "refused" ? "phone.cable_no" : s.cable == "off" ? "phone.cable_off" : "";
        if (s.step == S_NONE || s.step == S_DONE || s.step == S_FAILED) {
            if (s.step == S_DONE) {
                status(ICO_CHECK_CIRCLE, COL_OK, false, T("phone.done"));
                label_dim(T("phone.done_h"));
            } else if (s.step == S_FAILED) {
                const string& e = s.error;
                status(ICO_WARNING_CIRCLE, COL_BAD, false, e == "abi" || e == "changed" || e == "replaced" || e == "account" ? string(T(("phone.e_" + e).c_str())) : TF("phone.e_other", e.c_str()));
            } else {
                label_dim(T("phone.help"));
                gap(4);
                ImGui::PushTextWrapPos(0);
                ImGui::TextUnformatted(T("phone.app"));
                ImGui::PopTextWrapPos();
                string at = I.server + "/android";
                size_t cut = at.find("://");
                { Font q(T_H3); text_col(theme().a, "%s", (cut == string::npos ? at : at.substr(cut + 3)).c_str()); }
                ImGui::SameLine(0, px(12));
                if (icon_btn("phonelink", ICO_COPY, T("c.copy_link"), 30)) copy_text(at);
                label_dim(T("phone.app_h"));
                gap(4);
                ImGui::PushTextWrapPos(0);
                ImGui::TextUnformatted(T("phone.make"));
                ImGui::TextUnformatted(T("phone.same"));
                ImGui::PopTextWrapPos();
            }
            gap(4);
            bool c = C.on("phone_cable");
            if (check(T("phone.cable"), &c)) C.set("phone_cable", c ? "1" : "0");
            if (c) label_dim(T("phone.cable_h"));
            gap(4);
            if (!signed_in() && !(g_shot_page >= 0 && getenv("INKSPLASH_SHOT_PHONE"))) {
                text_col(COL_WARN, "%s", T("phone.login"));
                ImGui::BeginDisabled(busy || login_running());
                if (btn(T("login.discord"), ICO_DISCORD_LOGO, B_DISCORD)) start_login(false);
                ImGui::EndDisabled();
            } else {
                ImGui::BeginDisabled(busy);
                if (btn(T("phone.go"), ICO_DEVICE_MOBILE, B_INK)) make();
                ImGui::EndDisabled();
            }
        } else {
            bool hold = G.running || G.starting;
            if (s.step == S_MAKE) {
                string step;
                float all = g_making ? job_progress(&step) : -1;
                status(ICO_PAUSE, g_making ? theme().a : COL_WARN, g_making, T(g_making ? "phone.building" : hold ? "phone.hold" : "job.busy"));
                bar(all);
                if (g_making && !step.empty()) label_dim(step);
            } else if (s.step == S_SCAN) {
                status(nullptr, theme().a, true, T("phone.scan"));
                bar(f);
            } else if (s.step == S_CODE || s.step == S_SERVER) {
                if (s.step == S_SERVER) status(nullptr, COL_WARN, true, T("phone.server"));
                else {
                    { Font q(T_H3); ImGui::TextUnformatted(T("phone.code")); }
                    gap(4);
                    code_boxes(s.code);
                    gap(4);
                    label_dim(T("phone.code_h"));
                }
                if (!cable.empty()) label_dim(T(cable.c_str()));
            } else {
                if (hold) status(ICO_PAUSE, COL_WARN, false, T("phone.hold"));
                else if (s.step == S_WAIT) status(nullptr, COL_WARN, true, T("phone.waiting"));
                else status(nullptr, theme().a, true, TF(s.step == S_CHECK ? "phone.checking" : "phone.sending", name));
                bar(s.step == S_CHECK ? -1 : f);
                if (s.step != S_CHECK) {
                    string t = TF("phone.of", human((double)s.have, 1000).c_str(), human((double)s.total, 1000).c_str());
                    if (s.speed > 1000 && !hold && s.step == S_SEND) t += " · " + human(s.speed, 1000) + "/s · " + TF("phone.left", fmt_left((int64_t)((double)(s.total - s.have) / s.speed) + 30).c_str());
                    label_dim(t);
                }
                if (!how.empty() && s.step != S_WAIT) label_dim(how);
            }
            gap(6);
            if (btn(T("phone.stop"), ICO_STOP)) {
                if (s.step == S_MAKE) {
                    if (g_making) job_cancel();
                    else end();
                } else if (s.phone.empty()) end();
                else confirm(T("phone.confirm_stop"), [] { end(); });
            }
        }
    }
    card_end();
}
