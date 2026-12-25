// The launcher: Accueil (Play, account, updates, crash report), Compte (Discord sign-in), Paramètres, Outils.
#include "common.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <thread>

#include "../runtime/kbm_keys.h"   // (keyboard / mouse play: the actions and their default keys, shared with the game)
#include "embed.h"       // (k_icon_png: the .inkshaders icon on Linux)
#include "stb_image.h"   // (zlib decode: shader cache files; the implementation is in ui.cpp)
extern "C" unsigned char* stbi_zlib_compress(unsigned char* data, int data_len, int* out_len, int quality);   // (stb_image_write, main.cpp)

namespace {
enum Tab { T_HOME, T_ACCOUNT, T_SETTINGS, T_TOOLS };
Tab g_tab = T_HOME;

// ---------------------------------------------------------------- settings
enum Kind { K_CHOICE, K_TOGGLE, K_SLIDER, K_TEXT };
struct Opt { const char* val; const char* name; };
struct Setting {           // (section, label, help and option names: i18n.txt keys, or literals)
    const char* section;
    const char* key;      // environment variable (or a launcher key)
    const char* label;
    const char* help;
    Kind kind;
    const char* def;
    vector<Opt> opts;     // K_CHOICE
    float mn = 0, mx = 1; // K_SLIDER
    bool gfx = false;     // in recomp_settings.ini (the game's own menu: L3 + R3 / F10), not launcher.ini
    bool env = true;      // false: a launcher option
};
const vector<Setting>& settings() {
    static const vector<Setting> v = {
        // graphics: the in-game menu's list (runtime/hle_osd.cpp menu_items), same file and values. (Not here: the
        // runtime's Dynamic resolution, 3D upscaler, Frame rate and Skip opening, Tears of the Kingdom's.)
        {"sec.graphics", "INKSPLASH_RES_SCALE", "s.res", "s.res_h", K_CHOICE, "1",
         {{"0.67", "67 %"}, {"0.8", "80 %"}, {"0.9", "90 %"}, {"1", "o.native"}, {"1.5", "150 %"}, {"2", "200 %"}}, 0, 1, true},
        {"sec.graphics", "INKSPLASH_UPSCALE", "s.upscale", "s.upscale_h", K_CHOICE, "", {{"", "o.bilinear"}, {"fsr", "FSR 1"}}, 0, 1, true},
        {"sec.graphics", "INKSPLASH_SHARPEN", "s.sharpen", "", K_CHOICE, "", {{"", "o.off"}, {"1", "o.low"}, {"0.5", "o.medium"}, {"0.2", "o.high"}}, 0, 1, true},
        // display
        {"sec.display", "INKSPLASH_FULLSCREEN", "s.fullscreen", "", K_TOGGLE, "1"},
        {"sec.display", "INKSPLASH_FPS_OVERLAY", "s.fps_overlay", "", K_TOGGLE, "0"},
        {"sec.display", "INKSPLASH_REDRAW", "s.redraw", "s.redraw_h", K_CHOICE, "",
         {{"", "o.off"}, {"60", "60 fps"}, {"120", "120 fps"}, {"auto", "o.screen_rate"}}},
        // language ("": the launcher's, i18n.cpp)
        {"sec.language", "INKSPLASH_LANG", "s.game_lang", "s.game_lang_h", K_CHOICE, "",
         {{"", "o.lang_auto"}, {"ja", "日本語"}, {"en-US", "English (US)"}, {"en-GB", "English (UK)"}, {"fr", "Français"}, {"fr-CA", "Français (Canada)"},
          {"de", "Deutsch"}, {"it", "Italiano"}, {"es", "Español (España)"}, {"es-419", "Español (Latinoamérica)"}, {"nl", "Nederlands"}, {"ru", "Русский"}}},
        // controls
        {"sec.controls", "INKSPLASH_PAD_NAME", "s.pad", "s.pad_h", K_TEXT, ""},
        {"sec.controls", "INKSPLASH_GYRO", "s.gyro", "s.gyro_h", K_TOGGLE, "1"},
        {"sec.controls", "INKSPLASH_STICK_GYRO", "s.stick_gyro", "s.stick_gyro_h", K_TOGGLE, "1"},
        {"sec.controls", "INKSPLASH_STICK_GYRO_SPEED", "s.stick_speed", "", K_SLIDER, "0.35", {}, 0.1f, 1.5f},
        {"sec.controls", "INKSPLASH_STICK_GYRO_INVERT", "s.stick_invert", "", K_TOGGLE, "0"},
        {"sec.controls", "INKSPLASH_RUMBLE", "s.rumble", "s.rumble_h", K_SLIDER, "1", {}, 0.f, 4.f},
        {"sec.controls", "INKSPLASH_DS_HAPTICS", "s.haptics", "", K_TOGGLE, "0"},
        {"sec.controls", "INKSPLASH_KBM", "s.kbm", "s.kbm_h", K_TOGGLE, "0"},
        {"sec.controls", "INKSPLASH_MOUSE_SENS", "s.mouse_sens", "", K_SLIDER, "2", {}, 0.5f, 6.f},
        // audio
        {"sec.audio", "INKSPLASH_VOLUME", "s.volume", "", K_SLIDER, "1", {}, 0.f, 2.f},
        // online
        {"sec.online", "INKSPLASH_RPC", "s.rpc", "s.rpc_h", K_TOGGLE, "1"},
        {"sec.online", "INKSPLASH_OVERLAYS", "s.overlays", "s.overlays_h", K_TOGGLE, "0"},
        // launcher
        {"sec.launcher", "hide_on_play", "s.hide", "s.hide_h", K_TOGGLE, "1", {}, 0, 1, false, false},
        {"sec.launcher", "check_updates", "s.check_upd", "", K_TOGGLE, "1", {}, 0, 1, false, false},
    };
    return v;
}

bool g_keys_page = false;   // (the Settings tab shows the Keys page)

// recomp_settings.ini (the game's file: state folder, next to userdata/)
std::map<string, string> g_gfx;
bool g_gfx_dirty = false;
string gfx_path() { return state("recomp_settings.ini"); }
void gfx_load() {
    g_gfx.clear();
    std::ifstream f(u8path(gfx_path()));
    string l;
    while (std::getline(f, l)) {
        l = trim(l);
        size_t eq = l.find('=');
        if (l.empty() || l[0] == '#' || eq == string::npos) continue;
        g_gfx[l.substr(0, eq)] = l.substr(eq + 1);
    }
}
void gfx_save() {
    if (!g_gfx_dirty) return;
    string o = "# Inksplash2 graphics settings (in game: L3 + R3 or F10). Read when the game starts.\n";
    for (auto& s : settings())
        if (s.gfx) {
            auto it = g_gfx.find(s.key);
            o += string(s.key) + "=" + (it == g_gfx.end() ? s.def : it->second) + "\n";
        }
    write_file(gfx_path(), o);
    g_gfx_dirty = false;
}
string sval(const Setting& s) {
    if (s.gfx) {
        auto it = g_gfx.find(s.key);
        return it == g_gfx.end() ? s.def : it->second;
    }
    if (!strcmp(s.key, "INKSPLASH_LANG")) return C.get(s.key, "");
    return C.get(s.key, s.def);
}
void sset(const Setting& s, const string& v) {
    if (s.gfx) {
        if (sval(s) != v) {
            g_gfx[s.key] = v;
            g_gfx_dirty = true;
        }
    } else {
        C.set(s.key, v);
    }
}

// ---------------------------------------------------------------- updates
std::atomic<bool> g_relaunch{false};   // (an update or a repair finished: restart the launcher)
std::atomic<int> g_upd{0};   // 0 unknown, 1 checking, 2 up to date, 3 available, 4 failed
string g_upd_sha;
Env py_env() { return {{"PYTHONUTF8", "1"}, {"PYTHONUNBUFFERED", "1"}, {"-PYTHONHOME", ""}, {"-PYTHONPATH", ""}}; }
string update_py() { return ipath(I.source) + "/tools/install/update.py"; }
string setup_py() { return ipath(I.source) + "/tools/install/setup.py"; }
// after update.py: the setup.py of the sources it just updated (DIR/src), whatever install.json says (an install made
// from other sources, INKSPLASH_DEV_SOURCE, moves to DIR/src: its setup.py writes the new source into install.json)
string updated_setup_py() {
    string p = I.dir + "/src/tools/install/setup.py";
    std::error_code ec;
    return fs::exists(u8path(p), ec) ? p : setup_py();
}

void check_updates() {
    if (g_upd == 1) return;
    g_upd = 1;
    std::thread([] {
        string sha;
        int rc = plat::run({ipath(I.python), "-I", update_py(), "--install", I.dir, "--check"}, py_env(), "", [&](const string& l) {
            if (starts_with(l, "@@update ")) sha = trim(l.substr(9));
        });
        lg("update check: %d %s", rc, sha.c_str());
        g_upd_sha = sha;
        g_upd = rc == 10 ? 3 : rc == 0 ? 2 : 4;
    }).detach();
}
// update.py (new sources) then setup.py (rebuilds what changed, new launcher); repair = setup.py only
void start_rebuild(bool update) {
    job_start(T(update ? "job.update" : "job.repair"), [update](Job& j) -> int {
        if (update) {
            j.push(string("@@step 1 6 ") + T("job.sources"));
            if (int rc = job_run(j, {ipath(I.python), "-I", update_py(), "--install", I.dir}, py_env())) return rc;
        }
        int rc = job_run(j, {ipath(I.python), "-I", update ? updated_setup_py() : setup_py(), "--install", I.dir, "--progress"}, py_env(), I.dir);
        return rc;
    }, [](Job& j) {
        if (j.status == 0) {
            load_install(I.dir);
            g_upd = 2;
            // the launcher itself may have been replaced (setup.py renames the running one to .old): start the new one
            // and close this one (this thread is the job's; SDL_PushEvent is thread-safe)
            g_relaunch = true;
            SDL_Event q{};
            q.type = SDL_EVENT_QUIT;
            SDL_PushEvent(&q);
        }
    });
}

// the install to another folder (move.cpp), then its launcher instead of this one
string g_move_to, g_move_problem;
std::atomic<bool> g_moving{false};
void start_move(const string& to) {
    g_moving = true;
    bool ok = job_start(T("job.move"), [to](Job& j) -> int { return move_run(j, to); }, [to](Job& j) {
        g_moving = false;
        if (j.status != 0) return;
        g_move_to = to;
        g_relaunch = true;
        SDL_Event q{};
        q.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&q);
    });
    if (!ok) g_moving = false;
}

// ---------------------------------------------------------------- account
bool g_login_job = false;   // (the current job is a sign-in: its link is offered)
void start_login(bool relogin) {
    g_login_job = true;
    job_start(T(relogin ? "job.relogin" : "job.login"), [relogin](Job& j) -> int {
        vector<string> a = {ipath(I.login), "-server", I.server, "-state", state("online")};
        if (relogin) a.push_back("-relogin");
        return job_run(j, a);
    });
}
void sign_out() {
    std::error_code ec;
    for (const char* f : {"online/credential", "online/account.txt", "online/online.env"}) fs::remove(u8path(state(f)), ec);
    lg("signed out");
}

// ---------------------------------------------------------------- tools
string backup_saves() {
    std::error_code ec;
    fs::path src = u8path(state("userdata"));
    if (!fs::exists(src, ec)) return T("tools.no_saves");
    fs::path dst = u8path(state("backups")) / ("userdata-" + now_stamp());
    fs::create_directories(dst.parent_path(), ec);
    fs::copy(src, dst, fs::copy_options::recursive, ec);
    if (ec) return TF("tools.copy_fail", ec.message().c_str());
    return TF("tools.copied", path_str(dst).c_str());
}
string g_tool_msg, g_shader_msg;

// ---- shader caches of an older install (2026-12-06): the git version ran the game from windows/Splatoon2 (Play.bat), so its
// cache is windows/Splatoon2/cache; a launcher install runs it from <install>/game. The runtime's cache files are keyed by
// content (spirv/<hash>.spv, code/<hash>.bin|.c1) or are record streams it dedupes (precompile.bin: an older one is appended),
// plus the driver's pipeline cache (the larger one is kept). The picked folder may be the old repository, its windows or
// Splatoon2 folder, another install, a build folder or the cache folder itself.
static bool is_cache_dir(const fs::path& d) {
    std::error_code ec;
    return fs::exists(d / "precompile.bin", ec) || fs::is_directory(d / "spirv", ec) || fs::is_directory(d / "code", ec);
}
static fs::path find_cache(const fs::path& p) {
    for (const fs::path& c : {p, p / "cache", p / "Splatoon2" / "cache", p / "windows" / "Splatoon2" / "cache", p / "game" / "cache",
                              p.parent_path() / "Splatoon2" / "cache", p.parent_path() / "cache"})
        if (is_cache_dir(c)) return c;
    return {};
}
string import_shader_cache_(const string& from, const string& game_dir, bool quiet) {
    std::error_code ec;
    fs::path src = find_cache(u8path(from)), dst = u8path(game_dir) / "cache";
    if (src.empty()) return quiet ? string() : TF("tools.sh_none", from.c_str());
    if (fs::exists(dst, ec) && fs::equivalent(src, dst, ec)) return quiet ? string() : T("tools.sh_same");
    fs::create_directories(dst, ec);
    string key = path_str(fs::weakly_canonical(src, ec)), marks = read_file(path_str(dst / "imported.txt"), 1 << 20);
    bool again = ("\n" + marks).find("\n" + key + "\n") != string::npos;
    int n = 0;
    for (auto it = fs::recursive_directory_iterator(src, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        fs::path rel = fs::relative(it->path(), src, ec), to = dst / rel;
        string r = path_str(rel.generic_string());
        if (ec || r.rfind("miss/", 0) == 0 || r == "imported.txt" || r.find(".tmp") != string::npos) { ec.clear(); continue; }
        fs::create_directories(to.parent_path(), ec);
        if (!fs::exists(to, ec)) {
            if (fs::copy_file(it->path(), to, ec)) n++;
        } else if (r == "precompile.bin") {
            if (again) continue;   // (already appended once)
            std::ifstream in(it->path(), std::ios::binary);
            std::ofstream out(to, std::ios::binary | std::ios::app);
            if (in && out) { out << in.rdbuf(); n++; }
        } else if (r.rfind("vk_pipelines", 0) == 0 && fs::file_size(it->path(), ec) > fs::file_size(to, ec)) {
            if (fs::copy_file(it->path(), to, fs::copy_options::overwrite_existing, ec)) n++;
        }
        ec.clear();
    }
    if (!again) {
        std::ofstream mk(dst / "imported.txt", std::ios::app);
        mk << key << "\n";
    }
    return TF("tools.sh_done", n, path_str(src).c_str());
}

// ---- the shader cache as one file (.inkshaders), to carry it to another install or PC: "INKSHD1\n", then per file a u16
// path length, the path (UTF-8, '/'), u64 size, u64 stored size (== size: stored raw, else zlib), the data; a 0 length
// ends it. Only what any install can use: precompile.bin, archive_shaders.bin, code/, spirv/; not the driver's pipeline
// cache (vk_pipelines*.bin, archive_warm.bin: tied to the GPU and driver, rebuilt from precompile.bin at the next start).
static const char kShdMagic[8] = {'I', 'N', 'K', 'S', 'H', 'D', '1', '\n'};
static bool shd_portable(const string& r) {
    return r == "precompile.bin" || r == "archive_shaders.bin" || r.rfind("code/", 0) == 0 || r.rfind("spirv/", 0) == 0;
}
static void put_u(std::ostream& o, uint64_t v, int n) { for (int i = 0; i < n; i++) o.put((char)(v >> (8 * i))); }
static uint64_t get_u(std::istream& in, int n) {
    uint64_t v = 0;
    for (int i = 0; i < n; i++) v |= (uint64_t)(uint8_t)in.get() << (8 * i);
    return v;
}
static string fmt_mb(uint64_t b) { char s[32]; snprintf(s, sizeof s, "%.0f", b / 1048576.0); return s; }

int shader_export_run(Job& j, const string& game, const string& to) {
    {
        std::error_code ec;
        fs::path src = u8path(game) / "cache";
        vector<std::pair<fs::path, string>> files;
        uint64_t total = 0;
        for (auto it = fs::recursive_directory_iterator(src, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            string r = path_str(fs::relative(it->path(), src, ec).generic_string());
            if (ec || !shd_portable(r) || r.find(".tmp") != string::npos) { ec.clear(); continue; }
            files.push_back({it->path(), r});
            total += fs::file_size(it->path(), ec);
        }
        if (files.empty()) { j.push("@@error " + string(T("tools.sh_empty"))); return 1; }
        j.prog_total = (int64_t)total;
        j.push(TF("tools.sh_exporting", (int)files.size(), fmt_mb(total).c_str()));
        fs::path out = u8path(to), part = u8path(to + ".part");
        {
            std::ofstream o(part, std::ios::binary | std::ios::trunc);
            if (!o) { j.push("@@error " + TF("tools.sh_write_fail", to.c_str())); return 1; }
            o.write(kShdMagic, 8);
            for (auto& f : files) {
                if (j.cancelled) break;
                std::ifstream in(f.first, std::ios::binary);
                string b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                int zn = 0;
                unsigned char* z = b.size() > 64 && b.size() < (1u << 30)
                                       ? stbi_zlib_compress((unsigned char*)b.data(), (int)b.size(), &zn, 5) : nullptr;
                bool packed = z && (size_t)zn < b.size();
                put_u(o, f.second.size(), 2);
                o.write(f.second.data(), (std::streamsize)f.second.size());
                put_u(o, b.size(), 8);
                put_u(o, packed ? (uint64_t)zn : b.size(), 8);
                if (packed) o.write((const char*)z, zn);
                else o.write(b.data(), (std::streamsize)b.size());
                free(z);
                j.prog_done += (int64_t)b.size();
            }
            put_u(o, 0, 2);
            if (!o) { j.push("@@error " + TF("tools.sh_write_fail", to.c_str())); fs::remove(part, ec); return 1; }
        }
        if (j.cancelled) { fs::remove(part, ec); return 1; }
        fs::rename(part, out, ec);
        if (ec) { j.push("@@error " + TF("tools.sh_write_fail", to.c_str())); return 1; }
        j.push(TF("tools.sh_exported", fmt_mb(fs::file_size(out, ec)).c_str(), to.c_str()));
        return 0;
    }
}
void start_shader_export(const string& to) {
    string game = ipath(I.game);
    job_start(T("job.sh_export"), [game, to](Job& j) -> int { return shader_export_run(j, game, to); });
}

int shader_import_file_run(Job& j, const string& game, const string& from) {
    {
        std::error_code ec;
        std::ifstream in(u8path(from), std::ios::binary);
        char m[8] = {};
        in.read(m, 8);
        if (!in || memcmp(m, kShdMagic, 8)) { j.push("@@error " + TF("tools.sh_bad_file", from.c_str())); return 1; }
        j.prog_total = (int64_t)fs::file_size(u8path(from), ec);
        fs::path tmp = u8path(game) / ("cache-import-" + now_stamp());   // (then merged like an older install's cache)
        fs::create_directories(tmp, ec);
        int n = 0;
        bool bad = false;
        for (;;) {
            if (j.cancelled) { bad = true; break; }
            uint64_t ln = get_u(in, 2);
            if (!in) { bad = true; break; }
            if (ln == 0) break;
            string r(ln, '\0');
            in.read(&r[0], (std::streamsize)ln);
            uint64_t size = get_u(in, 8), stored = get_u(in, 8);
            if (!in || !shd_portable(r) || r.find("..") != string::npos || r.find('\\') != string::npos || size > (1ull << 31) ||
                stored > (1ull << 31)) { bad = true; break; }
            string b(stored, '\0');
            in.read(&b[0], (std::streamsize)stored);
            if (!in) { bad = true; break; }
            string data;
            if (stored == size) data.swap(b);
            else {
                int outn = 0;
                char* d = stbi_zlib_decode_malloc_guesssize(b.data(), (int)b.size(), (int)size, &outn);
                if (!d || (uint64_t)outn != size) { free(d); bad = true; break; }
                data.assign(d, (size_t)outn);
                free(d);
            }
            fs::path to = tmp / u8path(r);
            fs::create_directories(to.parent_path(), ec);
            std::ofstream o(to, std::ios::binary | std::ios::trunc);
            o.write(data.data(), (std::streamsize)data.size());
            n++;
            j.prog_done = (int64_t)in.tellg();
        }
        string msg;
        if (!bad) {
            msg = import_shader_cache_(path_str(tmp), game, false);
            string t = path_str(tmp);
            size_t at = msg.find(t);
            if (at != string::npos) msg.replace(at, t.size(), from);   // (the file, not the temporary folder)
        }
        fs::remove_all(tmp, ec);
        if (bad) { j.push("@@error " + TF("tools.sh_bad_file", from.c_str())); return 1; }
        j.push(msg);
        return 0;
    }
}
void start_shader_import_file(const string& from) {
    string game = ipath(I.game);
    job_start(T("job.sh_import"), [game, from](Job& j) -> int { return shader_import_file_run(j, game, from); });
}

// ---------------------------------------------------------------- widgets
void section(const char* t) {
    ImGui::Dummy(ImVec2(0, 6 * g_scale));
    ImGui::PushFont(F_h2);
    ImGui::PushStyleColor(ImGuiCol_Text, COL_INK);
    ImGui::TextUnformatted(T(t));
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::Separator();
}
void setting_row(const Setting& s) {
    ImGui::PushID(s.key);
    float lw = ImGui::GetContentRegionAvail().x * 0.48f;
    ImGui::BeginGroup();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T(s.label));
    if (s.help && *s.help) {
        ImGui::PushFont(F_small);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + lw - 10 * g_scale);
        text_col(COL_DIM, "%s", T(s.help));
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
    }
    ImGui::EndGroup();
    ImGui::SameLine(lw);
    ImGui::SetNextItemWidth(-1);
    string v = sval(s);
    switch (s.kind) {
    case K_CHOICE: {
        const char* cur = v.c_str();
        for (auto& o : s.opts)
            if (v == o.val) cur = T(o.name);
        if (ImGui::BeginCombo("##v", cur)) {
            for (auto& o : s.opts)
                if (ImGui::Selectable(T(o.name), v == o.val)) sset(s, o.val);
            ImGui::EndCombo();
        }
        break;
    }
    case K_TOGGLE: {
        bool b = v == "1";
        if (ImGui::Checkbox("##v", &b)) sset(s, b ? "1" : "0");
        break;
    }
    case K_SLIDER: {
        float f = (float)atof(v.c_str());
        if (ImGui::SliderFloat("##v", &f, s.mn, s.mx, "%.2f")) {
            char b[32];
            snprintf(b, sizeof b, "%.2f", f);
            sset(s, b);
        }
        break;
    }
    case K_TEXT: {
        char b[256];
        snprintf(b, sizeof b, "%s", v.c_str());
        if (ImGui::InputText("##v", b, sizeof b)) sset(s, trim(b));
        break;
    }
    }
    ImGui::PopID();
}

// ---------------------------------------------------------------- pages
void job_overlay() {
    // a long task (update, repair, sign-in): its progress over the page
    heading(g_job.title.c_str(), g_job.running ? nullptr : T(g_job.status == 0 ? "c.done" : "c.failed"));
    string link;
    {
        std::lock_guard<std::mutex> g(g_job.mu);
        link = g_job.link;
    }
    if (g_job.running && !link.empty() && g_login_job) {
        text_col(COL_WARN, "%s", T("home.browser_login"));
        if (ImGui::Button(T("home.open_login"))) plat::open_url(link);
    }
    job_panel(-60 * g_scale);
    if (g_job.running) {
        if (ImGui::Button(T("c.cancel"), ImVec2(180 * g_scale, 0))) job_cancel();
    } else if (ImGui::Button(T("c.close"), ImVec2(180 * g_scale, 0))) {
        g_job.done = false;
        g_login_job = false;
    }
}

void page_home() {
    ImGui::PushFont(F_title);
    ImGui::TextUnformatted("Splatoon 2");
    ImGui::PopFont();
    ImGui::PushFont(F_small);
    text_col(COL_DIM, "Inksplash2 · %s", kVersion);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 10 * g_scale));

    // update banner
    if (g_upd == 3) {
        // (the button on the right, both vertically centred in the banner)
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(COL_PURPLE.x * 0.35f, COL_PURPLE.y * 0.35f, COL_PURPLE.z * 0.35f, 1));
        float bh = ImGui::GetFrameHeight() + 8 * g_scale, pad = 14 * g_scale;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad * 1.4f, pad));
        ImGui::BeginChild("upd", ImVec2(0, bh + pad * 2), ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::PushFont(F_h2);
        float bw = ImGui::CalcTextSize(T("home.update")).x + 60 * g_scale;
        ImGui::PopFont();
        float top = ImGui::GetCursorPosY(), right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosY(top + (bh - ImGui::GetTextLineHeight()) / 2);
        ImGui::TextUnformatted(T("home.update_ready"));
        ImGui::SameLine(right - bw);
        ImGui::SetCursorPosY(top);
        ImGui::BeginDisabled(G.running || G.starting);
        if (big_button(T("home.update"), COL_PURPLE, ImVec2(bw, bh))) start_rebuild(true);
        ImGui::EndDisabled();
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }

    bool online = C.on("online", true);
    // account
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.16f, 0.14f, 0.23f, 1));
    ImGui::BeginChild("acct", ImVec2(0, 96 * g_scale), ImGuiChildFlags_AlwaysUseWindowPadding);
    string name = account_name();
    ImGui::PushFont(F_h2);
    if (!online) ImGui::TextUnformatted(T("home.offline"));
    else if (signed_in() && !name.empty()) ImGui::TextUnformatted(TF("home.signed_in", name.c_str()).c_str());
    else ImGui::TextUnformatted(T("home.not_signed_in"));
    ImGui::PopFont();
    ImGui::PushFont(F_small);
    text_col(COL_DIM, "%s", T(!online ? "home.offline_sub" : signed_in() ? "home.online_sub" : "home.login_sub"));
    ImGui::PopFont();
    ImGui::EndChild();
    ImGui::PopStyleColor();
    if (ImGui::Checkbox(T("home.play_online"), &online)) C.set("online", online ? "1" : "0");

    ImGui::Dummy(ImVec2(0, 10 * g_scale));
    if (G.starting || G.running) {
        string st, link;
        {
            std::lock_guard<std::mutex> g(G.mu);
            st = G.status;
            link = G.link;
        }
        ImGui::PushFont(F_h2);
        text_col(COL_INK, "%s", T(st.c_str()));
        ImGui::PopFont();
        if (!link.empty()) {
            text_col(COL_WARN, "%s", T("home.browser_login"));
            if (ImGui::Button(T("home.open_login"))) plat::open_url(link);
        }
        if (G.running && ImGui::Button(T("home.stop"), ImVec2(240 * g_scale, 0)))
            confirm(T("home.confirm_stop"), [] { game_stop(); });
    } else {
        bool ok = !g_job.running;
        ImGui::BeginDisabled(!ok);
        if (big_button(T("home.play"), COL_INK, ImVec2(ImGui::GetContentRegionAvail().x, 86 * g_scale))) {
            G.ended = false;
            game_start(online);
        }
        ImGui::EndDisabled();
    }

    // after a crash
    if (G.ended && G.crashed && !G.running) {
        ImGui::Dummy(ImVec2(0, 10 * g_scale));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.30f, 0.10f, 0.13f, 1));
        ImGui::BeginChild("crash", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY);
        ImGui::PushFont(F_h2);
        ImGui::TextWrapped("%s", TF("home.crash", (int)G.code).c_str());
        ImGui::PopFont();
        string sl;
        {
            std::lock_guard<std::mutex> g(G.mu);
            sl = G.short_log;
        }
        ImGui::PushFont(F_small);
        text_col(COL_DIM, "%s", TF("home.log", sl.c_str()).c_str());
        ImGui::PopFont();
        if (signed_in() && !I.server.empty() && big_button(T("home.send_report"), COL_PINK, ImVec2(260 * g_scale, 0))) send_report();
        ImGui::SameLine();
        if (ImGui::Button(T("home.open_folder"))) plat::open_path(state(""));
        ImGui::SameLine();
        if (ImGui::Button(T("home.ignore"))) G.ended = false;
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
}

void page_account() {
    heading(T("tab.account"), T("acc.sub"));
    string name = account_name();
    if (signed_in()) {
        ImGui::PushFont(F_h2);
        ImGui::TextUnformatted(TF("home.signed_in", name.empty() ? T("acc.unknown") : name.c_str()).c_str());
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, 6 * g_scale));
        if (ImGui::Button(T("acc.switch"), ImVec2(260 * g_scale, 0))) start_login(true);
        ImGui::SameLine();
        if (ImGui::Button(T("acc.sign_out"), ImVec2(220 * g_scale, 0))) confirm(T("acc.confirm_out"), [] { sign_out(); });
    } else {
        text_col(COL_DIM, "%s", T("acc.not_yet"));
        if (big_button(T("acc.sign_in"), COL_PURPLE, ImVec2(380 * g_scale, 0))) start_login(false);
    }
    ImGui::Dummy(ImVec2(0, 14 * g_scale));
    if (!I.server.empty()) {
        section("acc.cross");
        ImGui::PushFont(F_small);
        ImGui::PushTextWrapPos(0);
        text_col(COL_DIM, "%s", T("acc.cross_sub"));
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        if (ImGui::Button(T("acc.open_cross"))) plat::open_url(I.server + "/compte");
        section("acc.site");
        ImGui::PushFont(F_small);
        text_col(COL_DIM, "%s", T("acc.site_sub"));
        ImGui::PopFont();
        if (ImGui::Button(T("acc.open_site"))) plat::open_url(I.server);
    }
}

// ---- Keys (keyboard / mouse play): INKSPLASH_KEYS in launcher.ini. A click on a key waits for the new one: launcher_event
// gets it before the interface does, so any key or mouse button can be chosen (Esc, Enter, Tab...).
int g_key_action = -1, g_key_slot = 0, g_key_got = 0;   // waiting for action / slot; the code received
Uint64 g_key_until = 0;
string g_key_msg;
string key_name(int code) {
    if (code > kKbmMouse) return T(("key.m" + std::to_string(code - kKbmMouse)).c_str());
    SDL_Scancode sc = (SDL_Scancode)code;
    string id = "key." + std::to_string(code), t = T(id.c_str());   // (Space, Enter, the arrows...: translated)
    if (t != id) return t;
    SDL_Keycode k = SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false);   // (what is printed on this keyboard's key)
    string n = SDL_GetKeyName(k);
    if (n.empty()) n = SDL_GetScancodeName(sc);
    return n.empty() ? "#" + std::to_string(code) : n;
}
void page_keys() {
    static const char* const groups[][8] = {{"keys.move", "up", "down", "left", "right", "walk", "jump", "squid"},
                                            {"keys.fight", "shoot", "sub", "special", "camera", "map"},
                                            {"keys.menus", "confirm", "l", "plus", "minus", "free"},
                                            {"keys.dpad", "dup", "ddown", "dleft", "dright"}};
    auto all = kbm_bindings(C.get("INKSPLASH_KEYS").c_str());
    auto save = [&] {
        string v = kbm_changed(all);
        if (v.empty()) C.kv.erase("INKSPLASH_KEYS"), C.dirty = true;
        else C.set("INKSPLASH_KEYS", v);
    };
    auto index = [](const char* id) { int i = 0; while (i < kKbmActionCount && strcmp(kKbmActions[i].id, id)) i++; return i; };
    auto label = [](int i) { return string(T((string("act.") + kKbmActions[i].id).c_str())); };
    if (g_key_action >= 0 && g_key_got) {
        int code = g_key_got;
        auto& mine = all[(size_t)g_key_action];
        if (!kbm_valid(code)) {
            g_key_msg = TF("keys.reserved", key_name(code).c_str());
        } else {
            g_key_msg.clear();
            for (int i = 0; i < kKbmActionCount; i++) {   // a key does one thing: taken from the action that had it
                auto& v = all[(size_t)i];
                auto it = std::find(v.begin(), v.end(), code);
                if (it == v.end()) continue;
                if (i == g_key_action && (int)(it - v.begin()) == g_key_slot) continue;
                v.erase(it);
                if (i != g_key_action) g_key_msg = TF("keys.moved", key_name(code).c_str(), label(i).c_str());
            }
            if (g_key_slot < (int)mine.size()) mine[(size_t)g_key_slot] = code;
            else mine.push_back(code);
            save();
        }
        g_key_action = -1;
    }
    if (g_key_action >= 0 && SDL_GetTicks() > g_key_until) g_key_action = -1;

    heading(T("keys.title"), T("keys.sub"));
    if (ImGui::Button(T("c.back"), ImVec2(160 * g_scale, 0))) g_keys_page = false, g_key_action = -1, g_key_msg.clear();
    ImGui::SameLine();
    if (ImGui::Button(T("keys.defaults"))) {
        all = kbm_bindings(nullptr);
        save();
        g_key_action = -1;
        g_key_msg.clear();
    }
    ImGui::AlignTextToFramePadding();
    if (g_key_action >= 0) text_col(COL_WARN, "%s", TF("keys.wait", label(g_key_action).c_str()).c_str());
    else text_col(g_key_msg.empty() ? COL_DIM : COL_WARN, "%s", g_key_msg.empty() ? T("keys.hint") : g_key_msg.c_str());
    ImGui::BeginChild("keys", ImVec2(0, 0), false);
    const float w = ImGui::GetContentRegionAvail().x, x1 = w * 0.42f, bw = (w - x1) / kKbmSlots - 8 * g_scale, xw = ImGui::GetFrameHeight();
    for (auto& g : groups) {
        section(g[0]);
        for (int n = 1; n < 8 && g[n]; n++) {
            const int a = index(g[n]);
            ImGui::PushID(a);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label(a).c_str());
            for (int slot = 0; slot < kKbmSlots; slot++) {
                ImGui::PushID(slot);
                ImGui::SameLine(x1 + slot * (bw + 8 * g_scale));
                const bool wait = g_key_action == a && g_key_slot == slot, set = slot < (int)all[(size_t)a].size();
                const string t = wait ? "…" : set ? key_name(all[(size_t)a][(size_t)slot]) : "—";
                if (wait) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.45f, 0.32f, 0.72f, 1));
                if (ImGui::Button((t + "##k").c_str(), ImVec2(bw - (set ? xw + 4 * g_scale : 0), 0))) {
                    g_key_action = a;
                    g_key_slot = slot;
                    g_key_got = 0;
                    g_key_until = SDL_GetTicks() + 8000;
                }
                if (wait) ImGui::PopStyleColor();
                if (set) {
                    ImGui::SameLine(0, 4 * g_scale);
                    if (ImGui::Button("×", ImVec2(xw, 0))) {
                        all[(size_t)a].erase(all[(size_t)a].begin() + slot);
                        save();
                        g_key_action = -1;
                        g_key_msg.clear();
                    }
                }
                ImGui::PopID();
            }
            ImGui::PopID();
        }
    }
    ImGui::Dummy(ImVec2(0, 20 * g_scale));
    ImGui::EndChild();
}

void page_settings() {
    if (g_keys_page) { page_keys(); return; }
    heading(T("tab.settings"), T("set.sub"));
    ImGui::BeginChild("set", ImVec2(0, 0), false);
    const char* last = "";
    for (auto& s : settings()) {
        if (strcmp(last, s.section)) section(s.section);
        last = s.section;
        setting_row(s);
        if (!strcmp(s.key, "INKSPLASH_MOUSE_SENS")) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(T("keys.title"));
            ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.48f);
            if (ImGui::Button(T("keys.open"), ImVec2(-1, 0))) g_keys_page = true;
        }
    }
    section("sec.advanced");
    ImGui::PushFont(F_small);
    text_col(COL_DIM, "%s", T("set.adv_text"));
    ImGui::PopFont();
    {   // the game's extra options (options.txt, one NAME=value per line), edited here; saved when the field is left
        static char buf[8192];
        static bool loaded = false;
        static string saved_msg;
        if (!loaded) {
            loaded = true;
            snprintf(buf, sizeof buf, "%s", read_file(state("options.txt"), sizeof buf - 1).c_str());
        }
        ImGui::PushFont(F_small);
        text_col(COL_DIM, "%s", T("set.args_help"));
        ImGui::PopFont();
        ImGui::InputTextMultiline("##args", buf, sizeof buf, ImVec2(-1, 130 * g_scale), ImGuiInputTextFlags_AllowTabInput);
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            string t = buf;
            if (!t.empty() && t.back() != '\n') t += "\n";
            saved_msg = write_file(state("options.txt"), t) ? T("set.args_saved") : T("set.args_fail");
        }
        if (!saved_msg.empty()) text_col(COL_DIM, "%s", saved_msg.c_str());
    }
    if (ImGui::Button(T("set.open_options"))) {
        string p = state("options.txt");
        std::error_code ec;
        if (!fs::exists(u8path(p), ec)) write_file(p, "# Inksplash2: one NAME=value line per option (# = comment)\n");
        plat::open_path(p);
    }
    ImGui::SameLine();
    if (ImGui::Button(T("set.defaults")))
        confirm(T("set.confirm_defaults"), [] {
            for (auto& s : settings())
                if (!s.gfx) C.kv.erase(s.key);
            C.kv.erase("INKSPLASH_KEYS");
            C.dirty = true;
            g_gfx.clear();
            g_gfx_dirty = true;
        });
    ImGui::Dummy(ImVec2(0, 20 * g_scale));
    ImGui::EndChild();
    gfx_save();
}

void page_tools() {
    heading(T("tab.tools"));
    section("tools.folders");
    if (ImGui::Button(T("tools.saves"))) plat::open_path(state("userdata"));
    ImGui::SameLine();
    if (ImGui::Button(T("tools.logs"))) plat::open_path(state(""));
    ImGui::SameLine();
    if (ImGui::Button(T("tools.install_dir"))) plat::open_path(I.dir);
    section("tools.move_t");
    ImGui::PushFont(F_small);
    ImGui::PushTextWrapPos(0);
    text_col(COL_DIM, "%s", TF("tools.move_h", I.dir.c_str()).c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    ImGui::BeginDisabled(G.running || G.starting || g_job.running || g_upd == 1);   // (1: update.py runs from the install)
    if (ImGui::Button(T("tools.move"))) pick_folder("move", path_str(u8path(I.dir).parent_path()));
    ImGui::EndDisabled();
    {
        vector<string> got;
        if (picked("move", got) && !got.empty()) {
            string to = move_target(got[0], g_move_problem);
            if (g_move_problem.empty()) confirm(TF("move.confirm", I.dir.c_str(), to.c_str()), [to] { start_move(to); });
        }
        string n = move_note();
        ImGui::PushTextWrapPos(0);
        if (!g_move_problem.empty()) text_col(COL_BAD, "%s", g_move_problem.c_str());
        else if (!n.empty()) text_col(COL_OK, "%s", n.c_str());
        ImGui::PopTextWrapPos();
    }
    section("tools.saves");
    if (ImGui::Button(T("tools.backup"))) g_tool_msg = backup_saves();
    if (!g_tool_msg.empty()) text_col(COL_DIM, "%s", g_tool_msg.c_str());
    section("tools.shaders");
    ImGui::PushFont(F_small);
    ImGui::PushTextWrapPos(0);
    text_col(COL_DIM, "%s", T("tools.sh_help"));
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    ImGui::BeginDisabled(G.running || G.starting || g_job.running);
    if (ImGui::Button(T("tools.sh_export"))) pick_save("shexp", T("tools.sh_filter"), "inkshaders", path_str(u8path(plat::home_dir()) / "inksplash2-shaders.inkshaders"));
    ImGui::SameLine();
    if (ImGui::Button(T("tools.sh_import_file"))) pick_file("shimp", T("tools.sh_filter"), "inkshaders", false, plat::home_dir());
    ImGui::SameLine();
    if (ImGui::Button(T("tools.sh_import"))) pick_folder("shaders", plat::home_dir());
    ImGui::EndDisabled();
    {
        vector<string> got;
        if (picked("shaders", got) && !got.empty()) g_shader_msg = import_shader_cache_(got[0], ipath(I.game), false);
        if (picked("shexp", got) && !got.empty()) {
            string to = got[0];
            if (to.size() < 11 || to.compare(to.size() - 11, 11, ".inkshaders") != 0) to += ".inkshaders";
            start_shader_export(to);
        }
        if (picked("shimp", got) && !got.empty()) start_shader_import_file(got[0]);
    }
    if (!g_shader_msg.empty()) text_col(COL_DIM, "%s", g_shader_msg.c_str());
    section("tools.updates");
    ImGui::TextUnformatted(T(("upd." + std::to_string(g_upd.load())).c_str()));
    ImGui::BeginDisabled(g_job.running || G.running || G.starting);
    if (ImGui::Button(T("tools.check"))) check_updates();
    ImGui::SameLine();
    if (ImGui::Button(T(g_upd == 3 ? "home.update" : "tools.force"))) start_rebuild(true);
    ImGui::SameLine();
    if (ImGui::Button(T("tools.repair"))) confirm(T("tools.confirm_repair"), [] { start_rebuild(false); });
    ImGui::EndDisabled();
    section("tools.about");
    ImGui::PushFont(F_small);
    text_col(COL_DIM, "%s", TF("tools.about1", kVersion, I.built.c_str(), I.server.c_str()).c_str());
    text_col(COL_DIM, "%s", TF("tools.about2", I.dir.c_str()).c_str());
    text_col(COL_DIM, "%s", TF("tools.about3", state("").c_str()).c_str());
    ImGui::PopFont();
}

bool nav_button(const char* label, Tab t) {
    bool sel = g_tab == t;
    ImGui::PushStyleColor(ImGuiCol_Button, sel ? ImVec4(0.26f, 0.20f, 0.42f, 1) : ImVec4(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.f, 0.5f));
    ImGui::PushFont(F_h2);
    bool r = ImGui::Button((string("  ") + T(label) + "##" + label).c_str(), ImVec2(-1, 52 * g_scale));
    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (r) g_tab = t, g_keys_page = false, g_key_action = -1;
    return r;
}
}  // namespace

// (the wizard imports an older install's shader cache found next to the game files it was given)
string import_shader_cache(const string& from, const string& game_dir, bool quiet) { return import_shader_cache_(from, game_dir, quiet); }
string g_open_file;
int shader_file_cli(bool export_, const string& file) {   // (--export-shaders / --import-shaders-file: no window)
    Job j;
    g_job_echo = true;
    return export_ ? shader_export_run(j, ipath(I.game), file) : shader_import_file_run(j, ipath(I.game), file);
}

// every setting as the launcher shows it (the default too: the runtime's own default can differ, e.g. the frame rate
// counter is on in fullscreen when INKSPLASH_FPS_OVERLAY is unset); an empty value is left out
void settings_env(Env& env) {
    for (auto& s : settings()) {
        if (!s.env || s.gfx || !strcmp(s.key, "INKSPLASH_LANG")) continue;
        string v = sval(s);
        if (v.empty()) continue;
        bool found = false;
        for (auto& kv : env)
            if (kv.first == s.key) {
                kv.second = v;
                found = true;
            }
        if (!found) env.push_back({s.key, v});
    }
    if (string k = C.get("INKSPLASH_KEYS"); !k.empty()) env.push_back({"INKSPLASH_KEYS", k});
}

// (main.cpp, before the interface: true = taken) the key or mouse button a "Keys" row is waiting for
bool launcher_event(const SDL_Event& e) {
    if (g_key_action < 0 || g_key_got) return false;
    if (e.type == SDL_EVENT_KEY_DOWN) g_key_got = e.key.repeat ? 0 : (int)e.key.scancode;
    else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button <= 5) g_key_got = kKbmMouse + e.button.button;
    else if (e.type == SDL_EVENT_MOUSE_WHEEL && e.wheel.y != 0) g_key_got = kKbmMouse + (e.wheel.y > 0 ? 6 : 7);
    else return false;
    return true;
}

// after an update or a repair: the launcher to start once this one has closed (main.cpp), else ""
string launcher_relaunch_target() {
    if (!g_relaunch) return "";
    string p = (g_move_to.empty() ? I.dir : g_move_to) + "/" + plat::exe_name("Inksplash2");
    std::error_code ec;
    if (fs::exists(u8path(p), ec)) return p;
    p = plat::exe_path();   // (a launcher outside the install folder: itself)
    return p.size() > 4 && p.compare(p.size() - 4, 4, ".old") == 0 ? p.substr(0, p.size() - 4) : p;
}

void launcher_init() {   // (launcher.ini: loaded by main.cpp)
    gfx_load();
    std::error_code ec;
    fs::remove(u8path(plat::exe_path() + ".old"), ec);   // (left by an update of the launcher while it ran)
    if (C.on("check_updates", true) && g_shot_page < 0) check_updates();
    if (g_shot_page >= 0) g_tab = (Tab)g_shot_page;   // (tests: --shot --page N; 4: the Keys page)
    if (g_shot_page == 4) g_tab = T_SETTINGS, g_keys_page = true;
    if (g_shot_page < 0) {   // .inkshaders files: this launcher's icon, opened by it (written again only when it changed)
        string icon = I.dir + "/icon.png";
        if (read_file(icon, 1 << 22) != string((const char*)k_icon_png, k_icon_png_len)) write_file(icon, string((const char*)k_icon_png, k_icon_png_len));
        plat::register_file_type(plat::exe_path(), icon, T("tools.sh_filter"));
        if (move_finish()) g_tab = T_TOOLS;   // (this install was just moved here: the old folder goes)
    }
    if (!g_open_file.empty()) {   // (a .inkshaders file opened with the launcher: imported, on the Tools page)
        g_tab = T_TOOLS;
        start_shader_import_file(g_open_file);
        g_open_file.clear();
    }
}

static bool g_quit_after_game = false, g_hidden = false;
void launcher_quit_request(bool& quit) {
    if (g_moving) {
        quit = false;
        confirm(T("move.confirm_stop"), [] { if (g_moving) job_cancel(); });
        return;
    }
    if (G.running || G.starting) {   // (closing while the game runs: hidden, then closed when the game ends)
        SDL_HideWindow(g_win);
        g_hidden = true;
        g_quit_after_game = true;
        quit = false;
    }
}
// the window follows the game: hidden while it runs (option), back when it ends (or closed, after a close request,
// unless the game crashed: the report is offered first)
static void follow_game(bool& quit) {
    static bool was_running = false;
    bool running = G.running;
    if (running && !was_running && C.on("hide_on_play", true)) {
        SDL_HideWindow(g_win);
        g_hidden = true;
    }
    if (!running && !G.starting && was_running) {
        if (g_quit_after_game && !G.crashed) {
            quit = true;
        } else if (g_hidden) {
            SDL_ShowWindow(g_win);
            SDL_RaiseWindow(g_win);
        }
        g_hidden = false;
        g_quit_after_game = false;
    }
    was_running = running;
}
void launcher_frame_hidden(bool& quit) { follow_game(quit); }

void launcher_frame() {
    bool unused = false;
    follow_game(unused);

    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("##launcher", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus);
    // sidebar
    float sw = 250 * g_scale;
    ImGui::BeginChild("nav", ImVec2(sw, 0), true);
    int iw, ih;
    if (SDL_Texture* t = icon_texture(&iw, &ih)) {
        float s = 96 * g_scale;
        ImGui::SetCursorPosX((sw - s) * 0.5f);
        ImGui::Image((ImTextureID)(intptr_t)t, ImVec2(s, s));
    }
    ImGui::PushFont(F_h2);
    float tw = ImGui::CalcTextSize("Inksplash2").x;
    ImGui::SetCursorPosX((sw - tw) * 0.5f);
    ImGui::TextUnformatted("Inksplash2");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 12 * g_scale));
    nav_button("tab.home", T_HOME);
    nav_button("tab.account", T_ACCOUNT);
    nav_button("tab.settings", T_SETTINGS);
    nav_button("tab.tools", T_TOOLS);
    // the language, at the bottom of the sidebar
    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), ImGui::GetWindowHeight() - ImGui::GetFrameHeight() - ImGui::GetStyle().WindowPadding.y));
    lang_button(true);
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("main", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    if (g_job.running || g_job.done) {
        job_overlay();
    } else {
        switch (g_tab) {
        case T_HOME: page_home(); break;
        case T_ACCOUNT: page_account(); break;
        case T_SETTINGS: page_settings(); break;
        case T_TOOLS: page_tools(); break;
        }
    }
    ImGui::EndChild();
    draw_confirm();
    ImGui::End();
    C.save();
}
