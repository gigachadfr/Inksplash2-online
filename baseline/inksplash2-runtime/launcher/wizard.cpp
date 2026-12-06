// Install wizard: Welcome -> install folder -> game files -> install -> done (shortcuts).
// The install itself is tools/install/setup.py: the wizard only brings Python and the project's sources first.
#include "common.h"
#include "embed.h"

#include <algorithm>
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

string dir_s() { return trim(S.dir); }
string cache_dir() { return dir_s() + "/cache"; }
bool extracted() {
    std::error_code ec;
    return fs::exists(u8path(dir_s() + "/work/.done_extract"), ec);
}

// install folder checks: "" when fine
string folder_problem(bool* hard) {
    *hard = true;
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
void bullet(const char* t) {   // (BulletText does not wrap)
    ImGui::Bullet();
    ImGui::TextWrapped("%s", t);
}

void file_row(const char* label, const char* help, string& value, const char* id, const char* filt, const char* pat) {
    ImGui::PushFont(F_h2);
    ImGui::TextUnformatted(label);
    ImGui::PopFont();
    ImGui::PushFont(F_small);
    text_col(COL_DIM, "%s", help);
    ImGui::PopFont();
    vector<string> got;
    if (picked(id, got)) {
        value = got[0];
        S.checked = false;
    }
    ImGui::PushID(id);
    if (ImGui::Button(T("c.browse"))) pick_file(id, filt, pat, false, value.empty() ? plat::home_dir() : path_str(u8path(value).parent_path()));
    ImGui::SameLine();
    if (value.empty()) {
        text_col(COL_DIM, "%s", T("c.no_file"));
    } else {
        ImGui::TextUnformatted(file_name(value).c_str());
        auto it = S.info.find(value);
        if (S.checked && it != S.info.end()) {
            ImGui::SameLine();
            const FileInfo& f = it->second;
            bool err = f.kind == "error" || f.kind == "other";
            chip(err ? f.msg.c_str() : (string(T(("kind." + f.kind).c_str())) + " " + f.msg).c_str(), err ? COL_BAD : COL_OK);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("×")) {
            value.clear();
            S.checked = false;
        }
    }
    ImGui::PopID();
    ImGui::Dummy(ImVec2(0, 4 * g_scale));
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
    ImGui::TextWrapped("%s", T("wel.will"));
    bullet(T("wel.b1"));
    bullet(T("wel.b2"));
    bullet(T("wel.b3"));
    ImGui::Dummy(ImVec2(0, 8 * g_scale));
    ImGui::PushFont(F_h2);
    ImGui::TextUnformatted(T("wel.need"));
    ImGui::PopFont();
    uint64_t ram = plat::ram_bytes();
    bullet(T("wel.n1"));
    bullet(T("wel.n2"));
    bullet(T("wel.n3"));
    bullet(TF("wel.n4", human((double)ram).c_str()).c_str());
    if (ram && ram < (12ull << 30)) text_col(COL_WARN, "%s", T("wel.low_ram"));
    ImGui::Dummy(ImVec2(0, 8 * g_scale));
    ImGui::PushFont(F_small);
    text_col(COL_DIM, "%s", T("wel.private"));
    ImGui::PopFont();
}

void page_folder() {
    heading(T("fold.title"), T("fold.sub"));
    vector<string> got;
    if (picked("dir", got)) snprintf(S.dir, sizeof S.dir, "%s", got[0].c_str());
    ImGui::SetNextItemWidth(-200 * g_scale);
    ImGui::InputText("##dir", S.dir, sizeof S.dir);
    ImGui::SameLine();
    if (ImGui::Button(T("c.browse"), ImVec2(-1, 0))) pick_folder("dir", dir_s().empty() ? plat::home_dir() : dir_s());
    bool hard;
    string p = folder_problem(&hard);
    if (!p.empty()) text_col(hard ? COL_BAD : COL_WARN, "%s", p.c_str());
    else text_col(COL_OK, "%s", T("fold.ok"));
    if (extracted()) text_col(COL_OK, "%s", T("fold.extracted"));
}

void page_files() {
    heading(T("files.title"), T("files.sub"));
    if (extracted()) {
        text_col(COL_OK, "%s", T("files.extracted"));
        return;
    }
    ImGui::BeginChild("files", ImVec2(0, -100 * g_scale), false);
    file_row(T("files.base"), T("files.base_help"), S.base, "base", T("files.base_filter"), "nsp;xci;NSP;XCI");
    file_row(T("files.update"), T("files.update_help"), S.update, "update", T("files.update_filter"), "nsp;NSP");
    // DLC: a list
    ImGui::PushFont(F_h2);
    ImGui::TextUnformatted(T("files.dlc"));
    ImGui::PopFont();
    ImGui::PushFont(F_small);
    text_col(COL_DIM, "%s", T("files.dlc_help"));
    ImGui::PopFont();
    vector<string> got;
    if (picked("dlc", got)) {
        for (auto& g : got)
            if (std::find(S.dlc.begin(), S.dlc.end(), g) == S.dlc.end()) S.dlc.push_back(g);
        S.checked = false;
    }
    if (ImGui::Button((string(T("files.add")) + "##dlc").c_str())) pick_file("dlc", "DLC", "nsp;NSP", true, S.base.empty() ? plat::home_dir() : path_str(u8path(S.base).parent_path()));
    for (size_t i = 0; i < S.dlc.size(); i++) {
        ImGui::PushID((int)i);
        ImGui::SameLine();
        string lab = file_name(S.dlc[i]);
        auto it = S.info.find(S.dlc[i]);
        if (S.checked && it != S.info.end()) chip((lab + (it->second.kind == "dlc" ? "" : " ✗")).c_str(), it->second.kind == "dlc" ? COL_OK : COL_BAD);
        else ImGui::TextUnformatted(lab.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("×")) {
            S.dlc.erase(S.dlc.begin() + (long)i);
            S.checked = false;
            ImGui::PopID();
            break;
        }
        ImGui::PopID();
    }
    ImGui::Dummy(ImVec2(0, 4 * g_scale));
    file_row("prod.keys", T("files.keys_help"), S.keys, "keys", T("files.keys_filter"), "keys");
    ImGui::EndChild();

    // check result
    if (g_job.running) {
        ImGui::ProgressBar(g_job.prog_total > 0 ? (float)((double)g_job.prog_done / (double)g_job.prog_total) : -1.f * (float)ImGui::GetTime(),
                           ImVec2(-1, 0), T("files.checking"));
    } else if (S.checked) {
        vector<string> errs, warns;
        file_problems(errs, warns);
        if (!S.check_error.empty()) errs.insert(errs.begin(), S.check_error);
        for (auto& e : errs) text_col(COL_BAD, "✗ %s", e.c_str());
        for (auto& w : warns) text_col(COL_WARN, "! %s", w.c_str());
        if (errs.empty()) text_col(COL_OK, "%s", T("files.checked"));
    } else if (!S.base.empty() && !S.keys.empty()) {
        text_col(COL_DIM, "%s", T("files.next_checks"));
    }
}

void page_install() {
    if (!g_job.running && !g_job.done && g_shot_page < 0) start_install();
    heading(T("inst.title"), g_job.running ? T("inst.running") : nullptr);
    job_panel(-70 * g_scale);
    if (!g_job.running && g_job.status != 0) {
        text_col(COL_BAD, "%s", g_job.cancelled ? T("inst.cancelled") : T("inst.failed"));
    }
}

void page_done() {
    heading(T("done.title"), T("done.sub"));
    ImGui::TextWrapped("%s", TF("done.folder", dir_s().c_str()).c_str());
    ImGui::Dummy(ImVec2(0, 8 * g_scale));
    ImGui::Checkbox(T("done.desktop"), &S.sc_desktop);
    ImGui::Checkbox(plat::is_windows() ? T("done.menu_win") : T("done.menu_linux"), &S.sc_menu);
    if (!S.shortcut_msg.empty()) text_col(COL_DIM, "%s", S.shortcut_msg.c_str());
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

void wizard_init() {
    snprintf(S.dir, sizeof S.dir, "%s", plat::default_install_dir().c_str());
    if (g_shot_page >= 0) S.page = (Page)g_shot_page;   // (tests: --shot --page N)
}

bool wizard_finished(string& launcher_path) {
    if (!S.finished) return false;
    launcher_path = S.launcher;
    return true;
}

void wizard_frame() {
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("##wizard", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus);

    // header: icon, title, steps
    int iw, ih;
    if (SDL_Texture* t = icon_texture(&iw, &ih)) {
        float s = 56 * g_scale;
        ImGui::Image((ImTextureID)(intptr_t)t, ImVec2(s, s));
        ImGui::SameLine();
    }
    ImGui::BeginGroup();
    ImGui::PushFont(F_h1);
    ImGui::TextUnformatted("Inksplash2");
    ImGui::PopFont();
    ImGui::PushFont(F_small);
    text_col(COL_DIM, "%s", TF("wiz.subtitle", kVersion).c_str());
    ImGui::PopFont();
    ImGui::EndGroup();
    // the language (top right)
    {
        float bw = 27 * g_scale + ImGui::GetStyle().FramePadding.x * 2;
        ImGui::SameLine(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - bw);
        if (lang_button(false)) SDL_SetWindowTitle(g_win, T("wiz.window"));
    }
    ImGui::Dummy(ImVec2(0, 4 * g_scale));
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x, seg = w / 5;
        ImGui::PushFont(F_small);
        for (int i = 0; i < 5; i++) {
            ImVec4 c = i < S.page ? COL_INK : i == S.page ? COL_PINK : ImVec4(0.30f, 0.27f, 0.40f, 1);
            dl->AddRectFilled(ImVec2(p.x + seg * i + 2, p.y), ImVec2(p.x + seg * (i + 1) - 2, p.y + 5 * g_scale), ImGui::GetColorU32(c), 3);
            dl->AddText(ImVec2(p.x + seg * i + 2, p.y + 10 * g_scale), ImGui::GetColorU32(i <= S.page ? ImVec4(1, 1, 1, 1) : COL_DIM), T(kPageNames[i]));
        }
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(w, 34 * g_scale));
    }

    float bar = 64 * g_scale;
    ImGui::BeginChild("page", ImVec2(0, -bar), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    switch (S.page) {
    case P_WELCOME: page_welcome(); break;
    case P_FOLDER: page_folder(); break;
    case P_FILES: page_files(); break;
    case P_INSTALL: page_install(); break;
    case P_DONE: page_done(); break;
    }
    ImGui::EndChild();

    // bottom bar
    ImGui::Dummy(ImVec2(0, 2 * g_scale));
    float bw = 190 * g_scale;
    float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    bool back_ok = (S.page == P_FOLDER || S.page == P_FILES || (S.page == P_INSTALL && !g_job.running)) && !g_job.running;
    if (S.page != P_WELCOME && S.page != P_DONE) {
        ImGui::BeginDisabled(!back_ok);
        if (ImGui::Button(T("c.back"), ImVec2(bw, 0))) {
            if (S.page == P_INSTALL) g_job.done = false;
            S.page = (Page)(S.page - 1);
        }
        ImGui::EndDisabled();
    }
    ImGui::SameLine(right - (S.page == P_DONE ? bw * 1.4f : bw));
    string why;
    switch (S.page) {
    case P_WELCOME:
        if (big_button(T("wiz.start"), COL_INK, ImVec2(bw, 0))) S.page = P_FOLDER;
        break;
    case P_FOLDER:
    case P_FILES: {
        bool ok = can_next(why);
        ImGui::BeginDisabled(!ok);
        if (big_button(T("c.next"), COL_INK, ImVec2(bw, 0))) {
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
            if (ImGui::Button(T("c.cancel"), ImVec2(bw, 0))) confirm(T("inst.confirm_cancel"), [] { job_cancel(); });
        } else if (g_job.status != 0) {
            if (big_button(T("c.retry"), COL_PINK, ImVec2(bw, 0))) g_job.done = false;
        }
        break;
    case P_DONE:
        if (big_button(T("done.open"), COL_INK, ImVec2(bw * 1.4f, 0))) {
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
    ImGui::End();
}
