// The install's tools: folders, moving it, shader caches as files, copies of the saves. (Settings page, "Installation")
#include "shell.h"
#include "stb_image.h"   // (zlib decode; the implementation is in ui.cpp)

#include <algorithm>
#include <cstring>
#include <fstream>

extern "C" unsigned char* stbi_zlib_compress(unsigned char* data, int data_len, int* out_len, int quality);   // (stb_image_write, main.cpp)

string g_open_file;
static string g_move_problem, g_tool_msg, g_shader_msg;

string backup_saves(const string& why) {   // the save of the account in use -> backups/
    std::error_code ec;
    fs::path src = u8path(userdata_dir());
    if (!fs::exists(src, ec)) return "";
    fs::path dst = u8path(state("backups")) / ("userdata-" + now_stamp() + (why.empty() ? "" : "-" + why));
    fs::create_directories(dst.parent_path(), ec);
    if (why.empty()) {
        fs::copy(src, dst, fs::copy_options::recursive, ec);
    } else {   // (before a save is replaced: the save itself, not the pictures)
        fs::create_directories(dst, ec);
        for (const char* d : {"save", "amiibo"})
            if (fs::exists(src / d, ec)) fs::copy(src / d, dst / d, fs::copy_options::recursive, ec);
    }
    if (ec) {
        lg("backup: %s", ec.message().c_str());
        return "!" + ec.message();
    }
    return path_str(dst);
}

// ---- shader caches of an older install (2026-12-06): the git version ran the game from windows/Splatoon2 (Play.bat), so its
// cache is windows/Splatoon2/cache; a launcher install runs it from <install>/game. The runtime's cache files are keyed by
// content (spirv/<hash>.spv, code/<hash>.bin|.c1) or are record streams it dedupes (precompile.bin, code.pack: an older one is appended),
// plus the driver's pipeline cache (the larger one is kept). The picked folder may be the old repository, its windows or
// Splatoon2 folder, another install, a build folder or the cache folder itself.
static bool is_cache_dir(const fs::path& d) {
    std::error_code ec;
    return fs::exists(d / "precompile.bin", ec) || fs::exists(d / "code.pack", ec) || fs::is_directory(d / "spirv", ec) || fs::is_directory(d / "code", ec);
}
static fs::path find_cache(const fs::path& p) {
    for (const fs::path& c : {p, p / "cache", p / "Splatoon2" / "cache", p / "windows" / "Splatoon2" / "cache", p / "game" / "cache",
                              p.parent_path() / "Splatoon2" / "cache", p.parent_path() / "cache"})
        if (is_cache_dir(c)) return c;
    return {};
}
static string import_shader_cache_(const string& from, const string& game_dir, bool quiet) {
    std::error_code ec;
    fs::path src = find_cache(u8path(from)), dst = u8path(game_dir) / "cache";
    if (src.empty()) return quiet ? string() : TF("tools.sh_none", from.c_str());
    if (fs::exists(dst, ec) && fs::equivalent(src, dst, ec)) return quiet ? string() : T("tools.sh_same");
    fs::create_directories(dst, ec);
    string key = path_str(fs::weakly_canonical(src, ec)), marks = read_file(path_str(dst / "imported.txt"), 1 << 20);
    bool again = ("\n" + marks).find("\n" + key + "\n") != string::npos;
    int n = 0;
    bool known = fs::exists(dst / "spirv.keys", ec);   // (this install's game no longer looks at files put in spirv/: runtime/nvn/vulkan/diskcache.h)
    for (auto it = fs::recursive_directory_iterator(src, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        fs::path rel = fs::relative(it->path(), src, ec), to = dst / rel;
        string r = path_str(rel.generic_string());
        if (ec || r.rfind("miss/", 0) == 0 || r == "imported.txt" || r == "code.idx" || (known && r.rfind("spirv/", 0) == 0) || r.find(".tmp") != string::npos) { ec.clear(); continue; }
        fs::create_directories(to.parent_path(), ec);
        if (!fs::exists(to, ec)) {
            if (fs::copy_file(it->path(), to, ec)) n++;
        } else if (r == "precompile.bin" || r == "code.pack") {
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
// ends it. Only what any install can use: precompile.bin, archive_shaders.bin, code.pack, code/ (older versions wrote spirv/ too); not
// the driver's pipeline cache (vk_pipelines*.bin, archive_warm.bin: tied to the GPU and driver, rebuilt from precompile.bin at the next start).
static const char kShdMagic[8] = {'I', 'N', 'K', 'S', 'H', 'D', '1', '\n'};
static bool shd_portable(const string& r) {
    return r == "precompile.bin" || r == "archive_shaders.bin" || r == "code.pack" || r.rfind("code/", 0) == 0;
}
// code.pack without the SPIR-V some of its records are (runtime/nvn/vulkan/diskcache.c CodeRec, kind 2: only of use with this PC's driver cache)
static string pack_code_only(const string& b) {
    struct Rec { uint32_t magic, kind; uint64_t hash; uint32_t size, pad; } r;
    string o;
    for (size_t at = 0; at + sizeof r <= b.size(); at += sizeof r + r.size) {
        memcpy(&r, b.data() + at, sizeof r);
        if (r.magic != 0x44435349u || at + sizeof r + r.size > b.size()) break;
        if (r.kind != 2) o.append(b, at, sizeof r + r.size);
    }
    return o;
}
static void put_u(std::ostream& o, uint64_t v, int n) { for (int i = 0; i < n; i++) o.put((char)(v >> (8 * i))); }
static uint64_t get_u(std::istream& in, int n) {
    uint64_t v = 0;
    for (int i = 0; i < n; i++) v |= (uint64_t)(uint8_t)in.get() << (8 * i);
    return v;
}
static string fmt_mb(uint64_t b) { char s[32]; snprintf(s, sizeof s, "%.0f", b / 1048576.0); return s; }

static int shader_export_run(Job& j, const string& game, const string& to) {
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
                int64_t read = (int64_t)b.size();
                if (f.second == "code.pack") b = pack_code_only(b);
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
                j.prog_done += read;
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
static void start_shader_export(const string& to) {
    string game = ipath(I.game);
    job_start(T("job.sh_export"), [game, to](Job& j) -> int { return shader_export_run(j, game, to); });
}

static int shader_import_file_run(Job& j, const string& game, const string& from) {
    {
        std::error_code ec;
        std::ifstream in(u8path(from), std::ios::binary);
        char m[8] = {};
        in.read(m, 8);
        if (!in || memcmp(m, kShdMagic, 8)) { j.push("@@error " + TF("tools.sh_bad_file", from.c_str())); return 1; }
        j.prog_total = (int64_t)fs::file_size(u8path(from), ec);
        fs::path tmp = u8path(game) / ("cache-import-" + now_stamp());   // (then merged like an older install's cache)
        fs::create_directories(tmp, ec);
        bool bad = false;
        for (;;) {
            if (j.cancelled) { bad = true; break; }
            uint64_t ln = get_u(in, 2);
            if (!in) { bad = true; break; }
            if (ln == 0) break;
            string r(ln, '\0');
            in.read(&r[0], (std::streamsize)ln);
            uint64_t size = get_u(in, 8), stored = get_u(in, 8);
            if (!in || (!shd_portable(r) && r.rfind("spirv/", 0) != 0) || r.find("..") != string::npos || r.find('\\') != string::npos || size > (1ull << 31) ||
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

// (the wizard imports an older install's shader cache found next to the game files it was given)
string import_shader_cache(const string& from, const string& game_dir, bool quiet) { return import_shader_cache_(from, game_dir, quiet); }
int shader_file_cli(bool export_, const string& file) {   // (--export-shaders / --import-shaders-file: no window)
    Job j;
    g_job_echo = true;
    return export_ ? shader_export_run(j, ipath(I.game), file) : shader_import_file_run(j, ipath(I.game), file);
}

// ---------------------------------------------------------------- the page
void tools_page() {
    bool busy = G.running || G.starting || job_busy();
    if (card_begin("t_upd")) {
        sticker(T("tools.updates"), theme().a);
        int u = g_upd;
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(px(24), px(24)));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (u == 1) spinner(dl, ImVec2(p.x + px(12), p.y + px(12)), px(9), theme().a);
        else icon_at(dl, ImVec2(p.x + px(12), p.y + px(12)), 24, U(u == 3 ? theme().a : u == 4 ? COL_WARN : u == 0 ? COL_DIM : COL_OK), u == 3 ? ICO_ROCKET_LAUNCH : u == 4 ? ICO_WARNING_CIRCLE : u == 0 ? ICO_CLOCK : ICO_CHECK_CIRCLE);
        ImGui::SameLine();
        { Font f(T_STRONG); ImGui::TextUnformatted(T(("upd." + std::to_string(u)).c_str())); }
        gap(8);
        ImGui::BeginDisabled(busy);
        if (u == 3) {
            if (btn(T("home.update"), ICO_DOWNLOAD_SIMPLE, B_INK)) start_rebuild(true);
            flow(T("tools.check"));
        }
        if (btn(T("tools.check"), ICO_ARROWS_CLOCKWISE)) check_updates();
        flow(T("tools.repair"));
        if (btn(T("tools.repair"), ICO_WRENCH)) confirm(T("tools.confirm_repair"), [] { start_rebuild(false); });
        if (u != 3) {
            flow(T("tools.force"), false);
            if (btn(T("tools.force"), nullptr, B_GHOST)) start_rebuild(true);
        }
        ImGui::EndDisabled();
    }
    card_end();
    if (card_begin("t_dirs")) {
        sticker(T("tools.folders"), COL_CYAN);
        if (btn(T("tools.saves"), ICO_FOLDER_OPEN)) plat::open_path(userdata_dir());
        flow(T("tools.logs"));
        if (btn(T("tools.logs"), ICO_FOLDER_OPEN)) plat::open_path(state(""));
        flow(T("tools.install_dir"));
        if (btn(T("tools.install_dir"), ICO_FOLDER_OPEN)) plat::open_path(I.dir);
        flow(T("tools.backup"));
        if (btn(T("tools.backup"), ICO_FLOPPY_DISK)) {
            string r = backup_saves("");
            g_tool_msg = r.empty() ? T("tools.no_saves") : r[0] == '!' ? TF("tools.copy_fail", r.c_str() + 1) : TF("tools.copied", r.c_str());
        }
        if (!g_tool_msg.empty()) label_dim(g_tool_msg);
    }
    card_end();
    phone_card();
    dlc_card();
    prep_card();
    if (card_begin("t_sh")) {
        sticker(T("tools.shaders"), COL_PINK);
        label_dim(T("tools.sh_help"));
        ImGui::BeginDisabled(busy);
        if (btn(T("tools.sh_export"), ICO_UPLOAD_SIMPLE)) pick_save("shexp", T("tools.sh_filter"), "inkshaders", path_str(u8path(plat::home_dir()) / "inksplash2-shaders.inkshaders"));
        flow(T("tools.sh_import_file"));
        if (btn(T("tools.sh_import_file"), ICO_DOWNLOAD_SIMPLE)) pick_file("shimp", T("tools.sh_filter"), "inkshaders", false, plat::home_dir());
        flow(T("tools.sh_import"));
        if (btn(T("tools.sh_import"), ICO_ARCHIVE)) pick_folder("shaders", plat::home_dir());
        ImGui::EndDisabled();
        vector<string> got;
        if (picked("shaders", got) && !got.empty()) g_shader_msg = import_shader_cache_(got[0], ipath(I.game), false);
        if (picked("shexp", got) && !got.empty()) {
            string to = got[0];
            if (to.size() < 11 || to.compare(to.size() - 11, 11, ".inkshaders") != 0) to += ".inkshaders";
            start_shader_export(to);
        }
        if (picked("shimp", got) && !got.empty()) start_shader_import_file(got[0]);
        if (!g_shader_msg.empty()) label_dim(g_shader_msg);
    }
    card_end();
    if (card_begin("t_move")) {
        sticker(T("tools.move_t"), COL_ORANGE);
        label_dim(TF("tools.move_h", I.dir.c_str()));
        ImGui::BeginDisabled(busy || g_upd == 1);   // (1: update.py runs from the install)
        if (btn(T("tools.move"), ICO_FOLDER_OPEN)) pick_folder("move", path_str(u8path(I.dir).parent_path()));
        ImGui::EndDisabled();
        vector<string> got;
        if (picked("move", got) && !got.empty()) {
            string to = move_target(got[0], g_move_problem);
            if (g_move_problem.empty()) confirm(TF("move.confirm", I.dir.c_str(), to.c_str()), [to] { start_move(to); });
        }
        string n = move_note();
        if (!g_move_problem.empty()) text_col(COL_BAD, "%s", g_move_problem.c_str());
        else if (!n.empty()) text_col(COL_OK, "%s", n.c_str());
    }
    card_end();
    if (card_begin("t_about")) {
        sticker(T("tools.about"), COL_PURPLE);
        label_dim(TF("tools.about1", kVersion, I.built.c_str(), I.server.c_str()));
        label_dim(TF("tools.about2", I.dir.c_str()));
        label_dim(TF("tools.about3", state("").c_str()));
        if (backdrop_has_picture()) label_dim(TF("play.credit", backdrop_credit()));
        label_dim(T("tools.about_fonts"), T_TINY);
    }
    card_end();
}
