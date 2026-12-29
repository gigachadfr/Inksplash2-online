// Install wizard: Welcome -> install folder -> game files -> install -> done (shortcuts).
// The install itself is tools/install/setup.py: the wizard only brings Python and the project's sources first.
#include "embed.h"
#include "net.h"
#include "widgets.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
enum Page { P_WELCOME, P_FOLDER, P_FILES, P_INSTALL, P_DONE };
const char* kPageNames[] = {"wiz.p_welcome", "wiz.p_folder", "wiz.p_files", "wiz.p_install", "wiz.p_done"};   // (i18n.txt)

struct FileInfo {
    string kind, tid, ver, msg;   // from inksplash2-extract --check
};
struct State {
    Page page = P_WELCOME;
    char dir[1024] = "";
    string base, update, keys;
    vector<string> dlc;
    std::map<string, FileInfo> info;   // by path
    bool checked = false;               // info is up to date with the chosen files
    string check_error;
    bool sc_desktop = true, sc_menu = true;
    string shortcut_msg;
    bool finished = false;
    string launcher;                    // DIR/Inksplash2(.exe)
} S;

const char* kEuBase = "0100F8F0000A2000";   // Splatoon 2 (Europe): the only tested version (5.5.2)
const char* kUsBase = "01003BC0000A0000";
const char* kJpBase = "01003C700009C000";

string g_demo;   // (the pictures of the website's install guide, server/tools/guide.py: "windows" or "linux", else empty)
bool on_windows() { return g_demo.empty() ? plat::is_windows() : g_demo == "windows"; }

string dir_s() { return trim(S.dir); }
string cache_dir() { return dir_s() + "/cache"; }
bool extracted() {
    std::error_code ec;
    return fs::exists(u8path(dir_s() + "/work/.done_extract"), ec);
}

// install folder checks: "" when fine
string folder_problem(bool* hard) {
    *hard = g_demo.empty();
    if (!*hard) return "";
    string d = dir_s();
    if (d.empty()) return T("fold.choose");
    for (unsigned char c : d)
        if (c >= 0x80 || c == ' ') return T("fold.ascii");
    fs::path p = u8path(d);
    if (!p.is_absolute()) return T("fold.absolute");
    std::error_code ec;
    fs::path probe = p;
    while (!probe.empty() && !fs::exists(probe, ec)) {
        fs::path up = probe.parent_path();
        if (up == probe) break;
        probe = up;
    }
    if (fs::exists(p, ec) && !fs::is_directory(p, ec)) return T("fold.is_file");
    uint64_t free = plat::free_bytes(path_str(probe));
    if (!extracted() && free < (25ull << 30))
        return TF("fold.space", human((double)free).c_str());
    *hard = false;
    if (fs::exists(p / "install.json", ec)) return T("fold.installed");
    if (fs::exists(p, ec) && !fs::is_empty(p, ec) && !fs::exists(p / "work", ec)) return T("fold.not_empty");
    return "";
}

string file_name(const string& p) { return path_str(u8path(p).filename()); }

// ---------------------------------------------------------------- jobs

// inksplash2-extract into cache/ (setup.py finds it there), then --check on the chosen files
void start_check() {
    S.checked = false;
    S.check_error.clear();
    S.info.clear();
    vector<string> files;
    if (!S.base.empty()) files.push_back(S.base);
    if (!S.update.empty()) files.push_back(S.update);
    for (auto& d : S.dlc) files.push_back(d);
    string keys = S.keys, cache = cache_dir();
    job_start(T("check.title"), [files, keys, cache](Job& j) -> int {
        string url, sha;
        if (!mf_file("extract", url, sha)) {
            j.push(string("@@error ") + T("check.no_tool"));
            return 1;
        }
        string exe = cache + "/" + url.substr(url.rfind('/') + 1);
        if (int rc = download(j, url, sha, exe)) return rc;
        plat::set_executable(exe);
        vector<string> argv = {exe, "--keys", keys, "--check"};
        argv.insert(argv.end(), files.begin(), files.end());
        return job_run(j, argv);
    }, [](Job& j) {
        std::lock_guard<std::mutex> g(j.mu);
        for (auto& m : j.machine) {
            if (!starts_with(m, "file\t")) continue;
            vector<string> f;
            size_t a = 5;
            for (;;) {
                size_t b = m.find('\t', a);
                f.push_back(m.substr(a, b == string::npos ? string::npos : b - a));
                if (b == string::npos) break;
                a = b + 1;
            }
            if (f.size() >= 5) S.info[f[0]] = {f[1], f[2], f[3], f.size() > 5 ? f[5] : f[4]};
        }
        if (j.status != 0 && S.info.empty())
            S.check_error = j.error_text.empty() ? T("check.failed") : j.error_text;
        S.checked = true;
    });
}

// the install (wizard page and --install): Python, the project's sources, then setup.py
int install_body(Job& j, const string& d, const string& base, const string& update, const string& keys,
                 const vector<string>& dlc, bool need_files) {
        string cache = d + "/cache";
        string py = plat::is_windows() ? cache + "/python/python.exe" : cache + "/python/python/bin/python3";
        std::error_code ec;
        fs::create_directories(u8path(cache), ec);
        if (ec) {
            j.push("@@error " + TF("inst.mkdir", cache.c_str(), ec.message().c_str()));
            return 1;
        }
        // 1. Python (embedded build on Windows, python-build-standalone on Linux)
        if (!fs::exists(u8path(py), ec)) {
            j.push("@@step 1 3 Python");
            string url, sha;
            if (!mf_file("python", url, sha)) {
                j.push(string("@@error ") + T("inst.no_python"));
                return 1;
            }
            string arc = cache + "/" + url.substr(url.rfind('/') + 1);
            for (size_t i; (i = arc.find("%2B")) != string::npos;) arc.replace(i, 3, "+");
            if (int rc = download(j, url, sha, arc)) return rc;
            string tmp = cache + "/python.tmp";
            fs::remove_all(u8path(tmp), ec);
            fs::create_directories(u8path(tmp), ec);
            if (int rc = job_run(j, {sys_tool("tar"), "-xf", arc, "-C", tmp})) {
                j.push(string("@@error ") + T("inst.untar"));
                return rc;
            }
            fs::rename(u8path(tmp), u8path(cache + "/python"), ec);
            if (ec || !fs::exists(u8path(py), ec)) {
                j.push(string("@@error ") + T("inst.py_missing"));
                return 1;
            }
        }
        Env env = {{"PYTHONUTF8", "1"}, {"PYTHONUNBUFFERED", "1"}, {"-PYTHONHOME", ""}, {"-PYTHONPATH", ""}};
        // 2. the project (update.py: the latest version from GitHub into DIR/src); INKSPLASH_DEV_SOURCE: a local tree
        string src = d + "/src";
        const char* dev = getenv("INKSPLASH_DEV_SOURCE");
        if (dev && *dev) {
            src = dev;
            j.push("  " + TF("inst.local_src", src.c_str()));
        } else {
            j.push("@@step 2 3 Inksplash2 (GitHub)");
            string up = cache + "/update.py";
            write_file(up, string((const char*)k_update_py, k_update_py_len));
            bool have = fs::exists(u8path(src + "/tools/install/setup.py"), ec);
            if (int rc = job_run(j, {py, "-I", up, "--install", d}, env)) {
                if (!have) return rc;
                j.push(string("  ") + T("inst.keep_src"));
            }
        }
        // 3. the install itself (setup.py: steps 1 to 5)
        vector<string> argv = {py, "-I", src + "/tools/install/setup.py", "--install", d, "--progress", "--launcher", plat::exe_path()};
        if (need_files) {
            argv.insert(argv.end(), {"--keys", keys, "--base", base});
            if (!update.empty()) argv.insert(argv.end(), {"--update", update});
            for (auto& x : dlc) argv.insert(argv.end(), {"--dlc", x});
        }
        int rc = job_run(j, argv, env, d);
        if (rc == 0 && !fs::exists(u8path(d + "/install.json"), ec)) {
            j.push(string("@@error ") + T("inst.incomplete"));
            return 1;
        }
        return rc;
}

void start_install() {
    string d = dir_s(), base = S.base, update = S.update, keys = S.keys;
    vector<string> dlc = S.dlc;
    bool need_files = !extracted();
    job_start(T("inst.title"), [=](Job& j) -> int { return install_body(j, d, base, update, keys, dlc, need_files); }, [](Job& j) {
        if (j.status == 0) {
            S.launcher = dir_s() + "/" + plat::exe_name("Inksplash2");
            S.page = P_DONE;
        }
    });
}

// ---------------------------------------------------------------- pages
void bullet(const char* icon, const string& t, const ImVec4& c) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + px(36), p.y + px(36)), U(c, 0.18f), px(11));
    icon_at(dl, ImVec2(p.x + px(18), p.y + px(18)), 21, U(lighter(c, 0.1f)), icon);
    float w = ImGui::GetContentRegionAvail().x - px(48);
    ImVec2 ts = ImGui::CalcTextSize(t.c_str(), nullptr, false, w);
    float h = std::max(px(36), ts.y);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(p.x + px(48), p.y + (h - ts.y) / 2), U(COL_TEXT), t.c_str(), nullptr, w);
    ImGui::Dummy(ImVec2(px(48) + w, h));
}
void line(const char* icon, const ImVec4& c, const string& t) {   // (a result)
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float w = ImGui::GetContentRegionAvail().x - px(30);
    ImVec2 ts = ImGui::CalcTextSize(t.c_str(), nullptr, false, w);
    icon_at(dl, ImVec2(p.x + px(11), p.y + px(12)), 21, U(c), icon);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(p.x + px(30), p.y), U(c), t.c_str(), nullptr, w);
    ImGui::Dummy(ImVec2(w, ts.y));
}
bool file_error(const FileInfo& f) { return f.kind == "error" || f.kind == "other"; }
void file_row(const char* label, const char* help, string& value, const char* id, const char* filt, const char* pat) {
    ImGui::PushID(id);
    vector<string> got;
    if (picked(id, got)) {
        value = got[0];
        S.checked = false;
    }
    card_begin("row", 0, 0, 2);
    title_sub(label, help);
    if (btn(T("c.browse"), ICO_FOLDER_OPEN, value.empty() ? B_INK : B_SOFT, ImVec2(0, 0), true)) pick_file(id, filt, pat, false, value.empty() ? plat::home_dir() : path_str(u8path(value).parent_path()));
    ImGui::SameLine();
    if (value.empty()) {
        ImGui::BeginGroup();
        gap(5);
        label_dim(T("c.no_file"));
        ImGui::EndGroup();
    } else {
        if (icon_btn("x", ICO_X, nullptr, 34)) value.clear(), S.checked = false;
        ImGui::SameLine();
        ImGui::BeginGroup();
        gap(5);
        auto it = S.info.find(value);
        if (S.checked && it != S.info.end()) {
            bool err = file_error(it->second);
            tag((err ? it->second.msg : string(T(("kind." + it->second.kind).c_str())) + " " + it->second.msg).c_str(), err ? COL_BAD : COL_OK, err ? ICO_WARNING_CIRCLE : ICO_CHECK_CIRCLE);
            ImGui::SameLine();
        }
        { Font f(T_STRONG); ImGui::TextUnformatted(elide(file_name(value), ImGui::GetContentRegionAvail().x).c_str()); }
        ImGui::EndGroup();
        tip(value.c_str());
    }
    card_end();
    ImGui::PopID();
}

// problems of the checked files: errors (block) and warnings
void file_problems(vector<string>& errs, vector<string>& warns) {
    auto get = [](const string& p) -> const FileInfo* {
        auto it = S.info.find(p);
        return it == S.info.end() ? nullptr : &it->second;
    };
    if (const FileInfo* b = get(S.base)) {
        if (b->kind != "base") errs.push_back(TF("fp.not_base", file_name(S.base).c_str(), b->msg.c_str()));
        else if (b->tid == kUsBase || b->tid == kJpBase) warns.push_back(T("fp.us_jp"));
        else if (b->tid != kEuBase) errs.push_back(TF("fp.not_splat", file_name(S.base).c_str(), b->tid.c_str()));
    }
    if (const FileInfo* u = get(S.update)) {
        if (u->kind != "update") errs.push_back(TF("fp.not_update", file_name(S.update).c_str(), u->msg.c_str()));
        else if (u->msg != "5.5.2") warns.push_back(TF("fp.old_update", u->msg.c_str()));
    } else if (S.update.empty()) {
        warns.push_back(T("fp.no_update"));
    }
    for (auto& d : S.dlc)
        if (const FileInfo* f = get(d); f && f->kind != "dlc") errs.push_back(TF("fp.not_dlc", file_name(d).c_str(), f->msg.c_str()));
}

void page_welcome() {
    heading(T("wel.title"), T("wel.sub"));
    { Font f(T_H3); ImGui::TextUnformatted(T("wel.will")); }
    bullet(ICO_PACKAGE, T("wel.b1"), theme().a);
    bullet(ICO_WRENCH, T("wel.b2"), COL_PURPLE);
    bullet(ICO_GAME_CONTROLLER, T("wel.b3"), COL_PINK);
    gap(14);
    { Font f(T_H3); ImGui::TextUnformatted(T("wel.need")); }
    uint64_t ram = plat::ram_bytes();
    bullet(ICO_FILE_TEXT, T("wel.n1"), COL_CYAN);
    bullet(ICO_LOCK, T("wel.n2"), COL_CYAN);
    bullet(ICO_HARD_DRIVES, T("wel.n3"), COL_CYAN);
    bullet(ICO_MEMORY, TF("wel.n4", human((double)ram).c_str()), COL_CYAN);
    if (ram && ram < (12ull << 30)) line(ICO_WARNING, COL_WARN, T("wel.low_ram"));
    gap(10);
    label_dim(T("wel.private"));
}

void page_folder() {
    heading(T("fold.title"), T("fold.sub"));
    vector<string> got;
    if (picked("dir", got)) snprintf(S.dir, sizeof S.dir, "%s", got[0].c_str());
    float bw = btn_width(T("c.browse"), true);
    input("##dir", S.dir, sizeof S.dir, "", ImGui::GetContentRegionAvail().x - bw - px(10));
    ImGui::SameLine(0, px(10));
    if (btn(T("c.browse"), ICO_FOLDER_OPEN)) pick_folder("dir", dir_s().empty() ? plat::home_dir() : dir_s());
    gap(8);
    bool hard;
    string p = folder_problem(&hard);
    if (!p.empty()) line(hard ? ICO_WARNING_CIRCLE : ICO_WARNING, hard ? COL_BAD : COL_WARN, p);
    else line(ICO_CHECK_CIRCLE, COL_OK, T("fold.ok"));
    if (extracted()) line(ICO_CHECK_CIRCLE, COL_OK, T("fold.extracted"));
}

void page_files() {
    heading(T("files.title"), T("files.sub"));
    if (extracted()) {
        line(ICO_CHECK_CIRCLE, COL_OK, T("files.extracted"));
        return;
    }
    // what the check says, first: the page scrolls
    if (g_job.running) {
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        { Font f(T_STRONG); ImGui::TextUnformatted(T("files.checking")); }
        p.y += px(28);
        ink_bar(ImGui::GetWindowDrawList(), p, ImVec2(p.x + w, p.y + px(10)), g_job.prog_total > 0 ? (float)((double)g_job.prog_done / (double)g_job.prog_total) : -1, theme().a, theme().b);
        gap(20);
    } else if (S.checked) {
        vector<string> errs, warns;
        file_problems(errs, warns);
        if (!S.check_error.empty()) errs.insert(errs.begin(), S.check_error);
        for (auto& e : errs) line(ICO_WARNING_CIRCLE, COL_BAD, e);
        for (auto& w : warns) line(ICO_WARNING, COL_WARN, w);
        if (errs.empty()) line(ICO_CHECK_CIRCLE, COL_OK, T("files.checked"));
        gap(6);
    } else if (!S.base.empty() && !S.keys.empty()) {
        line(ICO_INFO, COL_CYAN, T("files.next_checks"));
        gap(6);
    }
    file_row(T("files.base"), T("files.base_help"), S.base, "base", T("files.base_filter"), "nsp;xci;NSP;XCI");
    file_row(T("files.update"), T("files.update_help"), S.update, "update", T("files.update_filter"), "nsp;NSP");
    // DLC: a list
    vector<string> got;
    if (picked("dlc", got)) {
        for (auto& g : got)
            if (std::find(S.dlc.begin(), S.dlc.end(), g) == S.dlc.end()) S.dlc.push_back(g);
        S.checked = false;
    }
    card_begin("dlc", 0, 0, 2);
    title_sub(T("files.dlc"), T("files.dlc_help"));
    if (btn((string(T("files.add")) + "##dlc").c_str(), ICO_PLUS, B_SOFT, ImVec2(0, 0), true)) pick_file("dlc", "DLC", "nsp;NSP", true, S.base.empty() ? plat::home_dir() : path_str(u8path(S.base).parent_path()));
    for (size_t i = 0; i < S.dlc.size(); i++) {
        ImGui::PushID((int)i);
        auto it = S.info.find(S.dlc[i]);
        bool known = S.checked && it != S.info.end(), good = known && it->second.kind == "dlc", gone = icon_btn("x", ICO_X, nullptr, 28);
        ImGui::SameLine();
        ImGui::BeginGroup();
        gap(1);
        string lab = elide(file_name(S.dlc[i]), ImGui::GetContentRegionAvail().x - px(50));
        if (known) tag(lab.c_str(), good ? COL_OK : COL_BAD, good ? ICO_CHECK_CIRCLE : ICO_WARNING_CIRCLE);
        else ImGui::TextUnformatted(lab.c_str());
        ImGui::EndGroup();
        ImGui::PopID();
        if (gone) {
            S.dlc.erase(S.dlc.begin() + (long)i);
            S.checked = false;
            break;
        }
    }
    card_end();
    file_row("prod.keys", T("files.keys_help"), S.keys, "keys", T("files.keys_filter"), "keys");
}

void page_install() {
    if (!g_job.running && !g_job.done && g_shot_page < 0) start_install();
    heading(T("inst.title"), g_job.running ? T("inst.running") : nullptr);
    if (!g_job.running && g_job.status != 0) {
        line(ICO_WARNING_CIRCLE, COL_BAD, g_job.cancelled ? T("inst.cancelled") : T("inst.failed"));
        gap(6);
    }
    job_panel(0);
}

void page_done() {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x, t = anim::t();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 c(p.x + w / 2, p.y + px(84));
    float in = anim::spring(ImGui::GetID("okk"), 1, 160, 12);
    fx_glow(dl, c, px(170), theme().a, 0.4f);
    fx_splat(dl, c, px(92) * in, theme().a, 0, 0.2f + 0.03f * std::sin(t));
    fx_splat(dl, ImVec2(c.x + px(80), c.y - px(40)), px(36) * in, theme().b, 2, 1.f);
    fx_splat(dl, ImVec2(c.x - px(86), c.y + px(34)), px(30) * in, COL_PURPLE, 3, 2.f);
    icon_at(dl, c, 66 * in, U(over(theme().a)), ICO_CHECK, false);
    ImGui::Dummy(ImVec2(w, px(180)));
    heading(T("done.title"), T("done.sub"));
    label_dim(TF("done.folder", dir_s().c_str()));
    gap(12);
    check(T("done.desktop"), &S.sc_desktop);
    check(on_windows() ? T("done.menu_win") : T("done.menu_linux"), &S.sc_menu);
    if (!S.shortcut_msg.empty()) label_dim(S.shortcut_msg);
}

void make_shortcuts() {
    if (!S.sc_desktop && !S.sc_menu) return;
    string icon = dir_s() + "/icon.png";
    write_file(icon, string((const char*)k_icon_png, k_icon_png_len));
    S.shortcut_msg = plat::make_shortcuts(S.launcher, S.sc_desktop, S.sc_menu, icon);
    lg("shortcuts: %s", S.shortcut_msg.c_str());
}

// can the user go on from this page? (the "Suivant" button)
bool can_next(string& why) {
    bool hard;
    switch (S.page) {
    case P_FOLDER:
        folder_problem(&hard);
        if (hard) why = "dossier";
        return !hard;
    case P_FILES:
        if (extracted()) return true;
        if (S.base.empty() || S.keys.empty()) {
            why = T("files.need");
            return false;
        }
        return !g_job.running;
    default:
        return !g_job.running;
    }
}
}  // namespace

// Inksplash2-Setup --install DIR [--base GAME --update UPDATE --dlc DLC... --keys prod.keys]: the same install without
// the window (tests, headless machines); the output goes to the terminal
int wizard_headless(const vector<string>& a) {
    string d, base, update, keys;
    vector<string> dlc;
    for (size_t i = 0; i + 1 < a.size(); i++) {
        if (a[i] == "--install") d = a[++i];
        else if (a[i] == "--base") base = a[++i];
        else if (a[i] == "--update") update = a[++i];
        else if (a[i] == "--keys") keys = a[++i];
        else if (a[i] == "--dlc") dlc.push_back(a[++i]);
    }
    snprintf(S.dir, sizeof S.dir, "%s", d.c_str());
    bool hard;
    string p = folder_problem(&hard);
    if (!p.empty()) fprintf(stderr, "%s\n", p.c_str());
    if (hard) return 2;
    bool need = !extracted();
    if (need && (base.empty() || keys.empty())) {
        fprintf(stderr, "--base and --keys are needed (the game is not extracted in %s yet)\n", d.c_str());
        return 2;
    }
    g_job_echo = true;
    g_job.reset(T("inst.title"));
    int rc = install_body(g_job, dir_s(), base, update, keys, dlc, need);
    fprintf(stderr, "install: %s (%d)\n", rc == 0 ? "ok" : "failed", rc);
    return rc;
}

// the files chosen and checked, an install under way: nothing is read or written
static void demo_state() {
    snprintf(S.dir, sizeof S.dir, "%s", on_windows() ? "C:\\Inksplash2" : "/home/player/Games/Inksplash2");
    S.base = "Splatoon 2.nsp", S.update = "Splatoon 2 - 5.5.2.nsp", S.dlc = {"Octo Expansion.nsp"}, S.keys = "prod.keys";
    S.info[S.base] = {"base", kEuBase, "0", "1.0.0"}, S.info[S.update] = {"update", "", "", "5.5.2"}, S.info[S.dlc[0]] = {"dlc", "", "", ""};
    S.checked = true;
    if (S.page != P_INSTALL) return;
    for (int i = 1; i <= 4; i++) g_job.push("@@step " + std::to_string(i) + " 5 " + T(("setup.step" + std::to_string(i)).c_str()));
    g_job.push("@@progress 612 1480");
    g_job.running = true;
}

void wizard_init() {
    snprintf(S.dir, sizeof S.dir, "%s", plat::default_install_dir().c_str());
    if (g_shot_page < 0) return;
    S.page = (Page)g_shot_page;   // (tests: --shot --page N)
    if (const char* d = getenv("INKSPLASH_SHOT_WIZARD")) g_demo = d, demo_state();
}

bool wizard_finished(string& launcher_path) {
    if (!S.finished) return false;
    launcher_path = S.launcher;
    return true;
}

void wizard_frame() {
    plat::desktop_pump();
    tex_pump();
    theme_frame();
    ImGuiIO& io = ImGui::GetIO();
    backdrop_draw(anim::to(0x71A40002u, S.page == P_WELCOME ? 0.55f : 0.f, 6));
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::Begin("##wizard", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar(2);
    ImGui::PushFont(F_reg, px(19));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float W = io.DisplaySize.x, H = io.DisplaySize.y, m = px(16);

    // on the left: the name, the steps, the language
    float sw = px(W < px(980) ? 218 : 262);
    ImVec2 a(m, m), b(m + sw, H - m);
    fx_shadow(dl, a, b, px(24), px(22), 0.45f);
    backdrop_glass(dl, a, b, px(24), 0.66f);
    {
    Rounded cut(dl, a, b, px(24));
    fx_splat(dl, ImVec2(a.x + px(10), b.y - px(30)), px(90), theme().a, 1, 0.4f, 0.30f);
    fx_dots(dl, b, px(200), theme().b, 0.14f, true, true);
    }
    ImVec2 lc(a.x + px(48), a.y + px(52));
    if (SDL_Texture* t = icon_texture(nullptr, nullptr)) {
        Tilt q(dl, lc, -8);
        picture(dl, t, ImVec2(lc.x - px(27), lc.y - px(27)), ImVec2(lc.x + px(27), lc.y + px(27)), px(13));
    }
    { Font f(F_black, 25);
      float tw = ImGui::CalcTextSize("Inksplash").x;
      text_at(dl, ImVec2(a.x + px(84), a.y + px(28)), U(COL_TEXT), "Inksplash");
      text_at(dl, ImVec2(a.x + px(85) + tw, a.y + px(28)), U(theme().a), "2"); }
    { Font f(T_TINY); string t = TF("wiz.subtitle", g_demo.empty() ? kVersion : "V2"); dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(a.x + px(85), a.y + px(57)), U(COL_DIM), t.c_str(), nullptr, sw - px(94)); }
    float y0 = a.y + px(126), step = px(62);
    dl->AddRectFilled(ImVec2(a.x + px(41), y0), ImVec2(a.x + px(44), y0 + step * 4), U(ImVec4(1, 1, 1, 0.14f)), px(2));
    float done = anim::to(ImGui::GetID("steps"), (float)S.page, 8);
    grad_rect(dl, ImVec2(a.x + px(41), y0), ImVec2(a.x + px(44), y0 + step * done), theme().a, theme().b, px(2), false);
    for (int i = 0; i < 5; i++) {
        ImVec2 c(a.x + px(42.5f), y0 + step * (float)i);
        bool past = i < S.page, now = i == S.page;
        float o = anim::spring(ImGui::GetID(kPageNames[i]), now ? 1.f : 0.f, 260, 18);
        ImVec4 co = past ? theme().a : now ? theme().b : ImVec4(0.37f, 0.32f, 0.50f, 1);
        if (now) fx_glow(dl, c, px(50), co, 0.6f);
        dl->AddCircleFilled(c, px(16) + px(4) * o, U(co), 40);
        if (past) icon_at(dl, c, 18, U(over(co)), ICO_CHECK, false);
        else { Font f(F_black, 17); text_center(dl, ImVec2(c.x - px(16), c.y - px(16)), ImVec2(c.x + px(16), c.y + px(16)), U(now ? over(co) : COL_DIM), std::to_string(i + 1)); }
        float z = now ? 19.f : 17.f;
        text_fit(dl, ImVec2(c.x + px(34), c.y - px(z) / 2), U(now ? COL_TEXT : past ? mix(COL_DIM, COL_TEXT, 0.6f) : COL_DIM), T(kPageNames[i]), F_bold, z, sw - px(84));
    }
    ImGui::SetCursorScreenPos(ImVec2(a.x + px(16), b.y - px(56)));
    if (lang_button(true, sw - px(32))) SDL_SetWindowTitle(g_win, T("wiz.window"));

    // the page
    ImVec2 p0(b.x + px(18), m), p1(W - m, H - m - px(74));
    fx_shadow(dl, p0, p1, px(24), px(22), 0.45f);
    backdrop_glass(dl, p0, p1, px(24), 0.74f);
    static Page shown = P_WELCOME;
    static double at = 0;
    if (shown != S.page) shown = S.page, at = anim::now(), anim::wake(0.5f);
    float in = anim::reduced() ? 1 : ease_out((float)(anim::now() - at) * 4);
    ImGui::SetCursorScreenPos(ImVec2(p0.x + px(24) * (1 - in), p0.y));
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, in);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(30), px(26)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(10), px(10)));
    ImGui::PushID(S.page);
    ImGui::BeginChild("page", ImVec2(p1.x - p0.x, p1.y - p0.y), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoScrollWithMouse);
    smooth_scroll();
    switch (S.page) {
    case P_WELCOME: page_welcome(); break;
    case P_FOLDER: page_folder(); break;
    case P_FILES: page_files(); break;
    case P_INSTALL: page_install(); break;
    case P_DONE: page_done(); break;
    }
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::PopStyleVar(3);

    // the way on, at the bottom
    float by = H - m - px(56);
    auto place = [&](const char* label, bool icon, float extra = 0) {   // (from the right)
        float w = std::max(px(180), btn_width(label, icon) + extra);
        ImGui::SetCursorScreenPos(ImVec2(p1.x - w, by));
        return ImVec2(w, px(50));
    };
    bool back_ok = (S.page == P_FOLDER || S.page == P_FILES || (S.page == P_INSTALL && !g_job.running)) && !g_job.running;
    if (S.page != P_WELCOME && S.page != P_DONE) {
        ImGui::SetCursorScreenPos(ImVec2(p0.x, by));
        ImGui::BeginDisabled(!back_ok);
        if (btn(T("c.back"), ICO_ARROW_LEFT, B_GHOST, ImVec2(0, px(50)))) {
            if (S.page == P_INSTALL) g_job.done = false;
            S.page = (Page)(S.page - 1);
        }
        ImGui::EndDisabled();
    }
    string why;
    switch (S.page) {
    case P_WELCOME:
        if (btn(T("wiz.start"), ICO_ROCKET_LAUNCH, B_INK, place(T("wiz.start"), true))) S.page = P_FOLDER;
        break;
    case P_FOLDER:
    case P_FILES: {
        bool ok = can_next(why);
        ImGui::BeginDisabled(!ok);
        if (btn(T("c.next"), ICO_ARROW_RIGHT, B_INK, place(T("c.next"), true))) {
            if (S.page == P_FOLDER) {
                S.page = P_FILES;
            } else if (extracted()) {
                g_job.done = false;
                S.page = P_INSTALL;
            } else if (!S.checked) {
                start_check();
            } else {
                vector<string> errs, warns;
                file_problems(errs, warns);
                if (!S.check_error.empty()) errs.push_back(S.check_error);
                if (errs.empty()) {
                    g_job.done = false;
                    S.page = P_INSTALL;
                }
            }
        }
        ImGui::EndDisabled();
        if (!ok && !why.empty() && why != "dossier" && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", why.c_str());
        break;
    }
    case P_INSTALL:
        if (g_job.running) {
            if (btn(T("c.cancel"), nullptr, B_SOFT, place(T("c.cancel"), false))) confirm(T("inst.confirm_cancel"), [] { job_cancel(); });
        } else if (g_job.status != 0) {
            if (btn(T("c.retry"), ICO_ARROW_CLOCKWISE, B_INK, place(T("c.retry"), true))) g_job.done = false;
        }
        break;
    case P_DONE:
        if (btn(T("done.open"), ICO_PLAY, B_INK, place(T("done.open"), true, px(40)))) {
            make_shortcuts();
            // shaders compiled by an older install (the git version kept its game files in windows/game, next to
            // windows/Splatoon2/cache): found from the folders of the files given, copied in
            for (const string& f : {S.base, S.update, S.keys}) {
                if (f.empty()) continue;
                fs::path d = u8path(f).parent_path();
                if (!import_shader_cache(path_str(d), dir_s() + "/game", true).empty() ||
                    !import_shader_cache(path_str(d.parent_path()), dir_s() + "/game", true).empty())
                    break;
            }
            S.finished = true;
        }
        break;
    }
    draw_confirm();
    ImGui::PopFont();
    ImGui::End();
}
