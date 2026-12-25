// The install folder moved to another place (Tools page; --move DIR without a window). On the same disk its folders are
// renamed, which takes a moment whatever their size; to another disk everything is copied, and the old folder is only
// deleted by the launcher of the new one, once it runs. Until then a failure or a cancel leaves the install as it was.
// Only what the installer made is moved and deleted (kParts): a player's own files in the folder stay where they are.
// The build keeps its objects: tools/install/moved.py follows the new path at the next update.
#include "common.h"

#include <mutex>
#include <thread>

namespace {
// In the new folder while a move is under way. "copy": what is there are copies, a new try deletes them and starts over.
// "rename": the parts there are the install's only ones (power cut in the middle): never deleted, a new try goes on.
const char* kMark = ".inksplash2-move";

vector<string> parts() {   // (install.json last: a folder with it is a whole install)
    return {"game", "work", "src", "cache", "icon.png", plat::exe_name("Inksplash2"), "install.json"};
}
bool there(const fs::path& p) {   // (a broken link counts)
    std::error_code ec;
    return fs::exists(fs::symlink_status(p, ec));
}
fs::path canon(const fs::path& p) {
    std::error_code ec;
    fs::path c = fs::weakly_canonical(p, ec);
    if (ec) c = p.lexically_normal();
    return c.has_filename() ? c : c.parent_path();   // (no slash at the end)
}
bool inside(const fs::path& p, const fs::path& dir) {   // p is dir or below it (both canonical)
    auto a = p.begin();
    for (auto d = dir.begin(); d != dir.end(); ++d, ++a) {
        if (a == p.end()) return false;
        if (plat::is_windows() ? lower(path_str(*a)) != lower(path_str(*d)) : *a != *d) return false;
    }
    return true;
}
string clean_file() { return state("move_cleanup.txt"); }   // two lines: the old folder, the new one

// deletes the installer's parts of dir, then dir itself when nothing else is in it; false: some could not be
bool remove_parts(const fs::path& dir) {
    bool ok = true;
    std::error_code ec;
    vector<string> v = parts();
    v.push_back(plat::exe_name("Inksplash2") + ".old");
    v.push_back(kMark);
    for (auto& n : v) {
        if (!there(dir / n)) continue;
        fs::remove_all(dir / n, ec);
        if (there(dir / n)) {   // (Windows keeps read-only files)
            for (auto it = fs::recursive_directory_iterator(dir / n, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                std::error_code e2;
                if (!it->is_symlink(e2)) fs::permissions(it->path(), fs::perms::owner_write, fs::perm_options::add, e2);
            }
            fs::remove_all(dir / n, ec);
        }
        if (there(dir / n)) ok = false;
    }
    fs::remove(dir, ec);   // (only an empty folder)
    return ok;
}

// a rename; on Windows an antivirus or the search indexer can hold a file for a moment
bool rename_patient(const fs::path& a, const fs::path& b, std::error_code& ec) {
    for (int i = 0;; i++) {
        fs::rename(a, b, ec);
        if (!ec) return true;
        if (!plat::is_windows() || i >= 20) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
}

struct Item {
    fs::path rel;
    fs::file_type type;
    int64_t size;
};
struct Scan {
    vector<Item> items;
    int64_t bytes = 0;
    string error;
};
Scan scan(Job& j, const fs::path& from, const fs::path& to) {
    Scan s;
    size_t longest = 0;
    auto add = [&](const fs::path& p, const fs::path& rel) {
        std::error_code ec;
        fs::file_status st = fs::symlink_status(p, ec);
        int64_t n = 0;
        if (fs::is_regular_file(st)) n = (int64_t)fs::file_size(p, ec);
        else if (!fs::is_directory(st) && !fs::is_symlink(st)) return;
        if (ec) s.error = TF("move.fail", path_str(p).c_str(), ec.message().c_str());
        else if (plat::is_windows() && plat::is_dir_link(path_str(p))) s.error = TF("move.links", path_str(p).c_str());
        s.items.push_back({rel, st.type(), n});
        s.bytes += n;
        longest = std::max(longest, rel.native().size());
    };
    for (auto& n : parts()) {
        std::error_code ec;
        fs::path p = from / n;
        if (!there(p)) continue;
        add(p, n);
        if (!s.error.empty()) return s;
        if (!fs::is_directory(fs::symlink_status(p, ec))) continue;
        for (auto it = fs::recursive_directory_iterator(p, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec || j.cancelled) break;
            add(it->path(), fs::path(n) / it->path().lexically_relative(p));
            if (!s.error.empty()) return s;
        }
        if (ec) {
            s.error = TF("move.fail", path_str(p).c_str(), ec.message().c_str());
            return s;
        }
    }
    if (plat::is_windows() && to.native().size() + 1 + longest >= 255) s.error = T("move.long");
    return s;
}

// "" when done
string copy_all(Job& j, const Scan& s, const fs::path& from, const fs::path& to) {
    j.prog_total = std::max<int64_t>(s.bytes, 1);
    int64_t done = 0;
    for (auto& it : s.items) {
        if (j.cancelled) return T("move.cancelled");
        std::error_code ec;
        fs::path a = from / it.rel, b = to / it.rel;
        if (it.type == fs::file_type::directory) {
            fs::create_directories(b, ec);
        } else if (it.type == fs::file_type::symlink) {
            fs::copy_symlink(a, b, ec);
        } else {
            string e = plat::copy_file(path_str(a), path_str(b), [&](int64_t n) {
                j.prog_done = done + n;
                return !j.cancelled;
            });
            if (j.cancelled) return T("move.cancelled");
            if (!e.empty()) return TF("move.write_fail", path_str(b).c_str(), e.c_str());
            int64_t n = (int64_t)fs::file_size(b, ec);
            if (!ec && n != it.size) return TF("move.write_fail", path_str(b).c_str(), T("move.changed"));
            done += it.size;
            j.prog_done = done;
        }
        if (ec) return TF("move.write_fail", path_str(b).c_str(), ec.message().c_str());
    }
    plat::flush_disk(path_str(to));   // (the old folder is deleted next: the copy must be on the disk)
    return "";
}

// "" when done; other_disk: nothing was moved, the two folders are not on the same file system after all
string rename_all(const fs::path& from, const fs::path& to, bool& other_disk) {
    vector<string> moved;
    string err, exe = plat::exe_name("Inksplash2");
    for (auto& n : parts()) {
        if (!there(from / n)) continue;
        std::error_code ec;
        if (n == exe) {   // (this program: a copy, the running one cannot always be moved)
            string e = plat::copy_file(path_str(from / n), path_str(to / n), nullptr);
            if (!e.empty()) err = TF("move.write_fail", path_str(to / n).c_str(), e.c_str());
        } else if (rename_patient(from / n, to / n, ec)) {
            moved.push_back(n);
        } else if (moved.empty() && ec == std::errc::cross_device_link) {
            other_disk = true;
            return "";
        } else {
            err = TF("move.fail", path_str(from / n).c_str(), ec.message().c_str());
        }
        if (err.empty()) continue;
        for (auto m = moved.rbegin(); m != moved.rend(); ++m)
            if (!rename_patient(to / *m, from / *m, ec)) {
                lg("move: %s not put back: %s", m->c_str(), ec.message().c_str());
                err += "\n" + TF("move.stuck", path_str(to / *m).c_str(), path_str(from).c_str());
            }
        break;
    }
    if (!err.empty()) {   // (only the launcher's copy goes, and the folder when nothing is left in it)
        std::error_code ec;
        fs::remove(to / exe, ec);
        bool left = false;
        for (auto& n : parts()) left |= there(to / n);
        if (!left) fs::remove(to / kMark, ec);
        fs::remove(to, ec);
    }
    return err;
}
}  // namespace

// where the install would go when the player picks this folder: the folder itself when it is new or empty, else a
// Inksplash2 folder in it. problem: why it cannot be ("" when it can)
string move_target(const string& picked, string& problem) {
    std::error_code ec;
    fs::path p = u8path(trim(picked)).lexically_normal();
    if (!p.has_filename() && p != p.root_path()) p = p.parent_path();
    auto free_to_use = [&](const fs::path& d) { return !there(d) || fs::exists(d / kMark, ec) || (fs::is_directory(d, ec) && fs::is_empty(d, ec)); };
    if (p == p.root_path() || (fs::is_directory(p, ec) && !free_to_use(p))) p /= "Inksplash2";
    string d = path_str(p);
    problem.clear();
    fs::path cur = canon(u8path(I.dir)), c = canon(p);
    if (!p.is_absolute()) problem = T("fold.absolute");
    else if (inside(c, cur)) problem = T(inside(cur, c) ? "move.same" : "move.inside");
    else if (there(p) && !fs::is_directory(p, ec)) problem = T("fold.is_file");
    else if (!free_to_use(p)) problem = TF("move.not_empty", d.c_str());
    for (unsigned char ch : d)
        if (problem.empty() && (ch >= 0x80 || ch == ' ')) problem = string(T("fold.ascii")) + " (" + d + ")";
    return d;
}

int move_run(Job& j, const string& to_s) {
    fs::path from = u8path(I.dir), to = u8path(to_s);
    std::error_code ec;
    auto fail = [&](const string& e) {
        lg("move to %s: %s", to_s.c_str(), e.c_str());
        j.push("@@error " + e);
        if (e.find('\n') == string::npos) j.push(T("move.kept"));
        return 1;
    };
    lg("move %s -> %s", I.dir.c_str(), to_s.c_str());
    j.push(string("@@step 1 3 ") + T("move.s_check"));
    Scan s = scan(j, from, to);
    if (j.cancelled) return fail(T("move.cancelled"));
    if (!s.error.empty()) return fail(s.error);
    j.push(TF("move.size", (int)s.items.size(), human((double)s.bytes).c_str()));

    bool same = plat::same_volume(I.dir, to_s), had = there(to);
    fs::create_directories(to, ec);
    if (ec) return fail(TF("inst.mkdir", to_s.c_str(), ec.message().c_str()));
    string mark = trim(read_file(path_str(to / kMark)));   // (a move that was cut short there)
    if (mark == "copy") {
        remove_parts(to);
        fs::create_directories(to, ec);
    }
    auto set_mark = [&](const char* m) { return write_file(path_str(to / kMark), string(m) + "\n"); };
    // (checked by move_target too, but nothing that was there may be written over or deleted)
    if (mark.empty() && !fs::is_empty(to, ec)) return fail(TF("move.not_empty", to_s.c_str()));
    if (mark == "rename" && !same) return fail(TF("move.not_empty", to_s.c_str()));
    if (!set_mark(same ? "rename" : "copy")) {
        if (!had) fs::remove(to, ec);
        return fail(TF("move.write_fail", to_s.c_str(), T("move.denied")));
    }
    // the shortcuts that start this install (looked up before anything moves)
    string exe = plat::exe_name("Inksplash2");
    bool sc_desktop = false, sc_menu = false;
    plat::shortcuts_to(path_str(from / exe), sc_desktop, sc_menu);

    string err;
    if (same) {
        j.push(string("@@step 2 3 ") + T("move.s_move"));
        bool other_disk = false;
        err = rename_all(from, to, other_disk);
        if (!err.empty()) {
            if (had) fs::create_directories(to, ec);   // (the empty folder that was picked)
            return fail(err);
        }
        same = !other_disk;
    }
    if (!same) {
        set_mark("copy");
        j.push(string("@@step 2 3 ") + T("move.s_copy"));
        int64_t need = s.bytes + (1ll << 30), have = (int64_t)plat::free_bytes(to_s);
        err = have < need ? TF("move.space", human((double)need).c_str(), human((double)have).c_str()) : copy_all(j, s, from, to);
    }
    if (!err.empty()) {
        remove_parts(to);   // (copies: the install itself was only read)
        if (had) fs::create_directories(to, ec);
        return fail(err);
    }
    j.push(string("@@step 3 3 ") + T("move.s_end"));
    // (written before the marker goes: the next launcher that starts finishes the work)
    write_file(clean_file(), path_str(canon(from)) + "\n" + path_str(canon(to)) + "\n");
    fs::remove(to / kMark, ec);
    if (sc_desktop || sc_menu) {
        string e = plat::make_shortcuts(path_str(to / exe), sc_desktop, sc_menu, path_str(to / "icon.png"));
        if (!e.empty()) j.push(e);
    }
    j.push(TF("move.done", to_s.c_str()));
    lg("move done (%s)", same ? "renamed" : "copied");
    return 0;
}

// ---- the end of a move, in the launcher of the new folder: the old one is deleted
static std::mutex g_mu;
static string g_note;
string move_note() {
    std::lock_guard<std::mutex> g(g_mu);
    return g_note;
}
static void note(const string& s) {
    lg("%s", s.c_str());
    std::lock_guard<std::mutex> g(g_mu);
    g_note = s;
}
bool move_finish() {
    string f = read_file(clean_file(), 1 << 16);
    if (f.empty()) return false;
    std::error_code ec;
    size_t a = f.find('\n'), b = f.find('\n', a == string::npos ? a : a + 1);
    fs::path old = u8path(f.substr(0, a)), now = a == string::npos ? fs::path() : u8path(f.substr(a + 1, b == string::npos ? b : b - a - 1));
    fs::path here = canon(u8path(I.dir));
    if (now != here && !fs::equivalent(now, here, ec)) {   // another launcher: the new folder's one does it (when it still exists)
        if (!fs::exists(now / "install.json", ec)) fs::remove(u8path(clean_file()), ec);
        return false;
    }
    string moved = TF("move.done", I.dir.c_str());
    // never the folder in use, one around it or one in it; and only from a whole install
    if (!old.is_absolute() || !there(old) || inside(here, canon(old)) || inside(canon(old), here) || !fs::exists(u8path(ipath(I.exe)), ec)) {
        fs::remove(u8path(clean_file()), ec);
        note(moved);
        return true;
    }
    note(moved + "\n" + TF("move.cleaning", path_str(old).c_str()));
    std::thread([old, moved] {
        bool ok = false;
        for (int i = 0; i < 40 && !(ok = remove_parts(old)); i++)   // (the old launcher takes a moment to close)
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        std::error_code ec;
        fs::remove(u8path(clean_file()), ec);
        note(moved + "\n" + (there(old) ? TF("move.left", path_str(old).c_str()) : string(T("move.cleaned"))));
    }).detach();
    return true;
}
