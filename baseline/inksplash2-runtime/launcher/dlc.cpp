// The DLC (Octo Expansion) added to an install that was made without it, from the player's own .nsp files and prod.keys:
// inksplash2-extract --dlc writes them next to the game's data, then they take their place in <install>/game/data/aoc, one
// folder per DLC named by its title id. The game lists that folder when it starts (runtime/hle_fs.cpp): nothing is compiled.
#include "shell.h"

#include <algorithm>
#include <thread>

namespace {
vector<string> g_files;   // chosen, not installed yet
string g_keys, g_msg;
bool g_bad = false;

fs::path data_of(const string& game) { return u8path(game) / "data"; }
bool filled(const fs::path& dir) {
    std::error_code ec;
    return fs::is_directory(dir, ec) && !fs::is_empty(dir, ec);
}
// Octo Expansion is add-on content 101 of the game, in every region (the others are gear given with orders and Nintendo Switch Online)
bool have_octo(const string& game) {
    std::error_code ec;
    for (auto it = fs::directory_iterator(data_of(game) / "aoc", ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        string n = path_str(it->path().filename());
        if (n.size() == 16 && n.compare(13, 3, "065") == 0 && filled(it->path() / "romfs")) return true;
    }
    return false;
}
bool octo(bool again = false) {   // (looked up now and then: the card is drawn at every frame)
    static double at = -10;
    static bool yes = false;
    if (again || page_opened() || anim::now() - at > 5) at = anim::now(), yes = have_octo(ipath(I.game));
    return yes;
}
// Windows: an antivirus or the search indexer can hold a new file for a moment
bool wipe(const fs::path& p) {
    std::error_code ec;
    for (int i = 0;; i++) {
        fs::remove_all(p, ec);
        if (!fs::exists(p, ec)) return true;
        if (!plat::is_windows() || i >= 20) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
}
string base_id(const string& dir) {   // the installed game's title id, "0" when the extraction's notes are gone
    string s = read_file(dir + "/work/data/info.txt");
    size_t a = s.find("base=");
    string id = a == string::npos ? "" : trim(s.substr(a + 5, s.find('\n', a) - a - 5));
    return id.size() == 16 && id.find_first_not_of("0123456789ABCDEFabcdef") == string::npos ? id : "0";
}

int add(Job& j, const string& dir, const string& game, const vector<string>& files, const string& keys) {
    std::error_code ec;
    int64_t size = 0;
    for (auto& f : files) {
        auto n = fs::file_size(u8path(f), ec);
        if (!ec) size += (int64_t)n;
    }
    fs::path data = data_of(game), tmp = data / "dlc.tmp";
    wipe(tmp);   // (one that was cut short)
    int64_t need = size + (512ll << 20), have = (int64_t)plat::free_bytes(game);
    if (have < need) {
        j.push("@@error " + TF("move.space", human((double)need).c_str(), human((double)have).c_str()));
        return 1;
    }
    string url, sha;
    if (!mf_file("extract", url, sha)) {
        j.push(string("@@error ") + T("check.no_tool"));
        return 1;
    }
    string exe = dir + "/cache/" + url.substr(url.rfind('/') + 1);
    if (int rc = download(j, url, sha, exe)) return rc;
    plat::set_executable(exe);
    j.push(string("@@step 1 1 ") + T("dlc.files"));   // (its progress starts from 0)
    vector<string> argv = {exe, "--keys", keys, "--dlc", base_id(dir), "--out", path_str(tmp)};
    argv.insert(argv.end(), files.begin(), files.end());
    int rc = job_run(j, argv);
    vector<string> ids;
    {
        std::lock_guard<std::mutex> l(j.mu);
        for (auto& m : j.machine) if (starts_with(m, "dlc\t")) ids.push_back(trim(m.substr(4)));
    }
    if (rc == 0 && !j.cancelled) {
        fs::create_directories(data / "aoc", ec);
        for (auto& id : ids) {   // (one that is there already is replaced: its files may be damaged)
            fs::path to = data / "aoc" / u8path(id), old = tmp / u8path("old-" + id);
            bool had = fs::exists(to, ec);
            ec.clear();
            if (!had || rename_patient(to, old, ec)) {
                if (rename_patient(tmp / "aoc" / u8path(id), to, ec)) continue;
                std::error_code e2;
                if (had) rename_patient(old, to, e2);
            }
            j.push("@@error " + TF("move.fail", path_str(to).c_str(), ec.message().c_str()));
            rc = 1;
            break;
        }
    }
    wipe(tmp);
    return j.cancelled ? 130 : rc;
}

void start() {
    string dir = I.dir, game = ipath(I.game), keys = g_keys;
    vector<string> files = g_files;
    g_msg.clear();
    if (!job_start(T("job.dlc"), [=](Job& j) -> int { return add(j, dir, game, files, keys); }, [](Job& j) {
        bool good = j.status == 0, stopped = j.cancelled;
        string err;
        { std::lock_guard<std::mutex> l(j.mu); err = j.error_text; }
        plat::on_main([=] {
            octo(true);
            g_bad = !good && !stopped;
            if (good) {
                g_files.clear();
                g_msg = T("dlc.done");
                std::error_code ec;
                if (fs::exists(u8path(I.dir + "/work/android/libgame.so"), ec)) g_msg += string("\n") + T("dlc.phone");
                C.set("prep_built", "");   // ("Prepare the shaders", when wanted, looks at the DLC's too)
                g_job.done = false;
                toast(TK_OK, T("dlc.done"));
            } else if (stopped) g_job.done = false;
            else g_msg = err.empty() ? T("job.failed_h") : err;
        });
    })) toast(TK_INFO, T("job.busy"));
}

void chosen(const vector<string>& got) {
    for (auto& f : got)
        if (std::find(g_files.begin(), g_files.end(), f) == g_files.end()) g_files.push_back(f);
    g_msg.clear();
    std::error_code ec;
    if (!g_keys.empty() || g_files.empty()) return;
    for (const fs::path& p : {u8path(g_files[0]).parent_path() / "prod.keys", u8path(plat::home_dir()) / ".switch" / "prod.keys"})   // (where the tools that use it look for it)
        if (fs::is_regular_file(p, ec)) { g_keys = path_str(p); break; }
}
// one chosen file: a cross to take it out, its name; true: taken out
bool file_line(const string& path) {
    ImGui::PushID(path.c_str());
    bool out = icon_btn("x", ICO_X, nullptr, 30);
    ImGui::SameLine();
    ImVec2 p = ImGui::GetCursorScreenPos();
    string name = elide(path_str(u8path(path).filename()), ImGui::GetContentRegionAvail().x);
    text_at(ImGui::GetWindowDrawList(), ImVec2(p.x, p.y + (px(30) - ImGui::GetFontSize()) / 2), U(COL_TEXT), name);
    ImGui::Dummy(ImVec2(ImGui::CalcTextSize(name.c_str()).x, px(30)));
    tip(path.c_str());
    ImGui::PopID();
    return out;
}
}  // namespace

int dlc_cli(const vector<string>& files, const string& keys) {   // (--add-dlc: no window)
    g_job_echo = true;
    g_job.reset(T("job.dlc"));
    int rc = add(g_job, I.dir, ipath(I.game), files, keys);
    fprintf(stderr, "dlc: %s (%d)\n", rc == 0 ? "ok" : "failed", rc);
    return rc;
}

void dlc_card() {
    const char* shot = g_shot_page >= 0 ? getenv("INKSPLASH_SHOT_DLC") : nullptr;   // (the tests' pictures: "no", "files", "done", "bad")
    if (shot && g_files.empty() && !strcmp(shot, "files")) g_files = {"/home/player/Octo Expansion.nsp", "/home/player/Octo gear.nsp"}, g_keys = "/home/player/prod.keys";
    if (shot && !strcmp(shot, "done")) g_msg = string(T("dlc.done")) + "\n" + T("dlc.phone");
    if (shot && !strcmp(shot, "bad")) g_msg = TF("fp.not_dlc", "Splatoon 2.nsp", "-"), g_bad = true;
    if (card_begin("t_dlc")) {
        sticker("DLC", COL_PINK);
        bool busy = G.running || G.starting || job_busy(), yes = shot ? !strcmp(shot, "done") : octo();
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(px(24), px(24)));
        icon_at(ImGui::GetWindowDrawList(), ImVec2(p.x + px(12), p.y + px(12)), 24, U(yes ? COL_OK : COL_DIM), yes ? ICO_CHECK_CIRCLE : ICO_CIRCLE_DASHED);
        ImGui::SameLine();
        { Font f(T_STRONG); ImGui::TextUnformatted(T(yes ? "dlc.yes" : "dlc.no")); }
        label_dim(T("dlc.help"));
        gap(4);
        vector<string> got;
        if (picked("dlc_files", got)) chosen(got);
        if (picked("dlc_keys", got) && !got.empty()) g_keys = got[0], g_msg.clear();
        string near_ = g_files.empty() ? plat::home_dir() : path_str(u8path(g_files[0]).parent_path());
        ImGui::BeginDisabled(busy);
        if (g_files.empty()) {
            if (btn(T("dlc.add"), ICO_PLUS)) pick_file("dlc_files", "DLC", "nsp;NSP", true, near_);
        } else {
            title_sub(T("dlc.files"), T("files.dlc_help"));
            for (size_t i = 0; i < g_files.size(); i++)
                if (file_line(g_files[i])) { g_files.erase(g_files.begin() + (long)i); break; }
            if (btn(T("files.add"), ICO_PLUS, B_SOFT, ImVec2(0, 0), true)) pick_file("dlc_files", "DLC", "nsp;NSP", true, near_);
            gap(8);
            title_sub("prod.keys", T("files.keys_help"));
            if (!g_keys.empty() && file_line(g_keys)) g_keys.clear();
            if (g_keys.empty() && btn((string(T("c.browse")) + "##dlckeys").c_str(), ICO_FOLDER_OPEN, B_SOFT, ImVec2(0, 0), true)) pick_file("dlc_keys", T("files.keys_filter"), "keys", false, near_);
            gap(8);
            ImGui::BeginDisabled(g_keys.empty() || g_files.empty());
            if (btn(T("dlc.go"), ICO_DOWNLOAD_SIMPLE, B_INK)) start();
            ImGui::EndDisabled();
            flow(T("c.cancel"), false);
            if (btn((string(T("c.cancel")) + "##dlc").c_str(), nullptr, B_GHOST)) g_files.clear(), g_msg.clear();
        }
        ImGui::EndDisabled();
        if (!g_msg.empty()) {
            ImGui::PushTextWrapPos(0);
            text_col(g_bad ? COL_BAD : COL_OK, "%s", g_msg.c_str());
            ImGui::PopTextWrapPos();
        }
    }
    card_end();
}
