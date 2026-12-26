// The save on the server, for players who use several devices (on unless switched off in the settings): the newest one is
// brought before a game, sent after it. online/cloud.json of each account: the server's version this PC last matched
// ("rev") and the fingerprint of the save at that time ("sha"): what moved since tells who has the newest. When both did, the
// player chooses, and the other save is kept (on the server, or in backups/ here). Nothing is touched while the game runs.
//
// The file sent: "INKSAV1\n", then per file u16 path length, path, u32 size, u32 stored size (zlib, or the same: as it is),
// data; a zero length ends it. save/save.dat and the amiibo; not the album.
#include "shell.h"
#include "stb_image.h"

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <memory>
extern "C" unsigned char* stbi_zlib_compress(unsigned char* data, int data_len, int* out_len, int quality);   // (stb_image_write, main.cpp)

namespace {
const size_t kSaveSize = 560528;   // (save.dat, always)
struct Known { int64_t rev = 0; string sha, who; int64_t at = 0; };

CloudState g_state = CL_UNKNOWN;
string g_error;
unsigned g_turn = 0;       // (goes up with the account and with each run: late answers are dropped)
bool g_first = true;       // the first look after the start or a change of account
double g_retry = 0;
struct Choice {
    bool open = false, play = false, online = false;   // play: the game was about to start
    int64_t rev = 0, at = 0, mine_at = 0;
    string device, sha, who;
} g_ask;

string cloud_file() { return online_dir() + "/cloud.json"; }
string pack_file() { return state("cache/save-" + (account().id.empty() ? string("first") : account().id) + ".sav"); }
Known known() {
    J j = json_parse(read_file(cloud_file()));
    Known k;
    k.rev = j["rev"].i(), k.sha = j["sha"].str(), k.at = j["at"].i(), k.who = j["pid"].str();
    return k;
}
void set_known(int64_t rev, const string& sha, const string& who) {
    write_file(cloud_file(), "{\"rev\":" + std::to_string(rev) + ",\"sha\":" + json_quote(sha) + ",\"at\":" + std::to_string(now_s()) + ",\"pid\":" + json_quote(who) + "}\n");
}
string device_name() {
    if (plat::is_windows()) return "Windows";
    return getenv("SteamDeck") || read_file("/etc/os-release", 4096).find("ID=steamos") != string::npos ? "Steam Deck" : "Linux";
}

// ---- the save as one file
void put(string& o, const void* p, size_t n) { o.append((const char*)p, n); }
bool pack(string& out, string& why) {   // false: nothing to send (why: "" there is no save yet)
    std::error_code ec;
    fs::path root = u8path(userdata_dir());
    string dat = read_file(path_str(root / "save" / "save.dat"), 1 << 22);
    if (dat.empty()) return false;
    if (dat.size() != kSaveSize || dat.find_first_not_of('\0') == string::npos) {
        why = T("cloud.bad_save");
        return false;
    }
    vector<std::pair<string, string>> files = {{"save/save.dat", std::move(dat)}};
    for (auto it = fs::directory_iterator(root / "amiibo", ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        string n = path_str(it->path().filename());
        if (n.size() > 60 || n.find_first_not_of("0123456789ABCDEFabcdef.bin") != string::npos || it->file_size(ec) > 65536) continue;
        files.push_back({"amiibo/" + n, read_file(path_str(it->path()), 65536)});
    }
    std::sort(files.begin(), files.end());
    out = "INKSAV1\n";
    for (auto& [name, data] : files) {
        uint16_t n = (uint16_t)name.size();
        uint32_t size = (uint32_t)data.size(), stored = size;
        int zn = 0;
        unsigned char* z = stbi_zlib_compress((unsigned char*)data.data(), (int)data.size(), &zn, 8);
        if (z && zn > 0 && (uint32_t)zn < size) stored = (uint32_t)zn;
        put(out, &n, 2);
        out += name;
        put(out, &size, 4);
        put(out, &stored, 4);
        if (stored == size) out += data;
        else put(out, z, (size_t)zn);
        free(z);
    }
    out.append(2, '\0');
    return true;
}
bool unpack(const string& in, vector<std::pair<string, string>>& files) {
    if (in.compare(0, 8, "INKSAV1\n")) return false;
    size_t p = 8;
    bool dat = false;
    auto need = [&](size_t n) { return in.size() - p >= n; };
    for (;;) {
        uint16_t n;
        uint32_t size, stored;
        if (!need(2)) return false;
        memcpy(&n, &in[p], 2), p += 2;
        if (!n) break;
        if (!need((size_t)n + 8)) return false;
        string name = in.substr(p, n);
        memcpy(&size, &in[p + n], 4), memcpy(&stored, &in[p + n + 4], 4);
        p += (size_t)n + 8;
        if (!need(stored) || size > (16u << 20)) return false;
        string data;
        if (stored == size) data = in.substr(p, stored);
        else {
            data.resize(size);
            if (stbi_zlib_decode_buffer(data.data(), (int)size, in.data() + p, (int)stored) != (int)size) return false;
        }
        p += stored;
        bool save = name == "save/save.dat";
        if (save && (size != kSaveSize || data.find_first_not_of('\0') == string::npos)) return false;
        dat |= save;
        if (!save && (!starts_with(name, "amiibo/") || name.find_first_not_of("0123456789ABCDEFabcdef.bin", 7) != string::npos || name.size() <= 7)) continue;   // (nothing else is written)
        files.push_back({name, std::move(data)});
    }
    return dat && p == in.size();
}
// puts a version of the server in place, after a copy of what is here
string apply(const string& file) {   // "" done, else why not
    vector<std::pair<string, string>> files;
    if (!unpack(read_file(file, 8 << 20), files)) return T("cloud.bad_file");
    string b = backup_saves("cloud");
    if (!b.empty() && b[0] == '!') return b.substr(1);
    std::error_code ec;
    for (const char* d : {"/save", "/amiibo"}) fs::create_directories(u8path(userdata_dir() + d), ec);
    for (auto& [name, data] : files)
        if (!write_file(userdata_dir() + "/" + name, data) || read_file(userdata_dir() + "/" + name, 8 << 20) != data) return TF("cloud.write_fail", name.c_str());
    // (the ten last copies made here are enough)
    vector<fs::path> old;
    for (auto it = fs::directory_iterator(u8path(state("backups")), ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        string n = path_str(it->path().filename());
        if (starts_with(n, "userdata-") && n.size() > 6 && n.compare(n.size() - 6, 6, "-cloud") == 0) old.push_back(it->path());
    }
    std::sort(old.begin(), old.end());
    for (size_t i = 0; i + 10 < old.size(); i++) fs::remove_all(old[i], ec);
    lg("cloud: save of the server put in place (copy of the other: %s)", b.c_str());
    return "";
}

// ---- one look at the server, and what follows
struct Gate {   // the game thread waits for it; what comes too late must not touch the save any more
    std::mutex mu;
    std::condition_variable cv;
    bool done = false, ok = true, late = false;
};
struct Run {
    unsigned turn = 0;
    bool before = false, ask = false;   // before a game; ask: the choice may be shown now
    string who;                         // the player the server knows (their number)
    std::shared_ptr<Gate> gate;
    std::function<void(bool)> done;     // false: the player has to choose first
};
void finish(const Run& r, CloudState st, bool ok = true, const string& error = "") {
    if (r.turn != g_turn) return;
    g_state = st;
    g_error = error;
    if (st == CL_WAITING) g_retry = anim::now() + 120;
    net::refresh("/api/app/save");
    lg("cloud: state %d%s%s", (int)st, error.empty() ? "" : ": ", error.c_str());
    if (r.done) r.done(ok);
    anim::wake(0.4f);
}
bool may_write(const Run& r) { return r.turn == g_turn && !G.running && (!G.starting || r.before); }
void upload(const Run& r, int64_t from, const string& sha) {
    net::upload("/api/app/save", pack_file(), "{\"If-Match\":\"" + std::to_string(from) + "\",\"X-Inksplash-Device\":" + json_quote(device_name()) + "}", [r, sha](const net::Res& a) {
        if (r.turn != g_turn) return;
        if (a.status == 200) {
            set_known(a.j["rev"].i(), sha, r.who);
            finish(r, CL_OK);
        } else if (a.status == 409 || a.status == 0 || a.status >= 500) finish(r, CL_WAITING);   // (409: another device was faster, the next look sorts it out)
        else finish(r, CL_ERROR, true, a.error.empty() ? "HTTP " + std::to_string(a.status) : a.error);
    });
}
void download(const Run& r, int64_t rev, const string& sha, int64_t newest = 0, const string& newest_sha = "") {   // newest: an older version was asked for
    string to = state("cache/server-save.sav");
    net::file("/api/app/save/" + std::to_string(rev), to, [=](int status) {
        if (r.turn != g_turn) return;
        if (status != 200) { finish(r, CL_WAITING); return; }
        string err;
        {
            std::unique_lock<std::mutex> g;
            if (r.gate) g = std::unique_lock<std::mutex>(r.gate->mu);
            if ((r.gate && r.gate->late) || !may_write(r)) err = "-";
            else if (sha256_file(to) != sha) err = T("cloud.bad_file");
            else err = apply(to);
        }
        std::error_code ec;
        fs::remove(u8path(to), ec);
        if (err == "-") { finish(r, CL_WAITING); return; }
        if (!err.empty()) { finish(r, CL_ERROR, true, err); return; }
        set_known(newest ? newest : rev, newest ? newest_sha : sha, r.who);
        finish(r, newest ? CL_WAITING : CL_OK);
        if (newest) g_retry = 0;   // (it becomes the server's newest)
        if (!r.before) toast(TK_OK, T("cloud.brought"));
    });
}
void look(Run r) {
    r.turn = ++g_turn;
    if (!C.on("cloud", true)) { finish(r, CL_OFF); return; }
    if (!account().in) { finish(r, CL_SIGNED_OUT); return; }
    if (!net::available()) { finish(r, CL_WAITING); return; }
    g_state = CL_BUSY;
    net::call("GET", "/api/app/save", "", [r = std::move(r)](const net::Res& a) mutable {
        if (r.turn != g_turn) return;
        if (a.status == 401) { finish(r, CL_ERROR, true, T("cloud.relogin")); return; }
        if (a.status != 200) { finish(r, a.status == 404 ? CL_ERROR : CL_WAITING, true, a.status == 404 ? T("cloud.old_server") : ""); return; }
        std::error_code ec;
        string data, why, sha;
        bool have = pack(data, why);
        if (!why.empty()) { finish(r, CL_ERROR, true, why); return; }
        if (have) {
            fs::create_directories(u8path(state("cache")), ec);
            if (!write_file(pack_file(), data)) { finish(r, CL_ERROR, true, TF("cloud.write_fail", pack_file().c_str())); return; }
            sha = sha256_file(pack_file());
        }
        r.who = a.j["pid"].str();
        Known k = known();
        if (k.who != r.who) k = {};   // (someone else's: nothing is known about this one)
        int64_t rev = a.j["rev"].i();
        const J& v = a.j["versions"].at(0);
        string there = v["sha"].str();
        bool mine = have && sha != k.sha, theirs = rev != k.rev && rev > 0;
        if (rev > 0 && have && there == sha) {   // (the same save on both sides)
            set_known(rev, sha, r.who);
            finish(r, CL_OK);
        } else if (!have && rev == 0) finish(r, CL_OK);
        else if (!have || (theirs && !mine)) download(r, rev, there);
        else if (rev == 0 || (mine && !theirs)) upload(r, rev, sha);
        else if (!mine && !theirs) finish(r, CL_OK);
        else {   // both moved
            g_ask = {r.ask, r.before, false, rev, iso_time(v["at"].str()), 0, v["device"].str("?"), there, r.who};
            auto t = fs::last_write_time(u8path(userdata_dir() + "/save/save.dat"), ec);
            if (!ec) g_ask.mine_at = now_s() - std::chrono::duration_cast<std::chrono::seconds>(fs::file_time_type::clock::now() - t).count();
            finish(r, CL_CONFLICT, false);
            if (!r.ask) note_add("save", "conflict-" + std::to_string(rev) + "-" + sha.substr(0, 8), T("cloud.two"), T("cloud.two_note"), PG_SETTINGS, 0, "online");
        }
    });
}
}  // namespace

CloudState cloud_state() { return !C.on("cloud", true) ? CL_OFF : !account().in ? CL_SIGNED_OUT : g_state; }
string cloud_text() {
    switch (cloud_state()) {
    case CL_OFF: return T("cloud.st_off");
    case CL_SIGNED_OUT: return T("cloud.st_out");
    case CL_BUSY: return T("cloud.st_busy");
    case CL_WAITING: return T("cloud.st_wait");
    case CL_CONFLICT: return T("cloud.st_conflict");
    case CL_ERROR: return TF("cloud.st_error", g_error.c_str());
    case CL_OK: {
        static double read = -100;
        static int64_t at = 0;
        if (anim::now() - read > 5) read = anim::now(), at = known().at;
        return at ? TF("cloud.st_ok", fmt_ago(at).c_str()) : T("cloud.st_empty");
    }
    default: return T("cloud.st_unknown");
    }
}
const J& cloud_versions() { return net::get("/api/app/save", 60).j["versions"]; }

static std::atomic<bool> g_play_anyway{false};   // (the player wants to play first and choose later: with this PC's save)
bool cloud_before_game() {
    if (!C.on("cloud", true) || g_play_anyway.exchange(false)) return true;
    auto g = std::make_shared<Gate>();
    plat::on_main([g] {
        Run r;
        r.before = r.ask = true;
        r.gate = g;
        r.done = [g](bool ok) {   // (never called with the gate's lock held)
            std::lock_guard<std::mutex> l(g->mu);
            g->done = true;
            g->ok = ok;
            g->cv.notify_all();
        };
        look(r);
    });
    std::unique_lock<std::mutex> l(g->mu);
    if (!g->cv.wait_for(l, std::chrono::seconds(12), [&] { return g->done; })) {   // (a slow or lost connection does not keep anyone from playing)
        g->late = true;
        lg("cloud: no answer before the game");
        return true;
    }
    return g->ok;
}
void cloud_after_game() {
    plat::on_main([] {
        if (!G.running && !G.starting) look({});
        else g_state = CL_WAITING, g_retry = 0;
    });
}
void cloud_sync_now() {
    Run r;
    r.ask = true;
    r.done = [](bool) {
        if (g_state == CL_OK) toast(TK_OK, T("cloud.synced"));
        else if (g_state != CL_CONFLICT) toast(TK_BAD, cloud_text());
    };
    look(r);
}
void cloud_enable(bool on) {
    C.set("cloud", on ? "1" : "0");
    ++g_turn;
    g_state = CL_UNKNOWN;
    g_first = on;
}
void cloud_erase() {   // the copies kept on the server
    net::call("DELETE", "/api/app/save", "", [](const net::Res& a) {
        if (a.status == 200) {
            std::error_code ec;
            fs::remove(u8path(cloud_file()), ec);
        }
        net::refresh("/api/app/save");
        toast(a.status == 200 ? TK_OK : TK_BAD, T(a.status == 200 ? "cloud.erased" : "err.server"));
    });
}
void cloud_account_changed() {
    ++g_turn;
    g_state = CL_UNKNOWN;
    g_first = true;
    g_ask.open = false;
}
void cloud_restore(const string& version) {
    const J& v = cloud_versions();
    for (size_t i = 0; i < v.size(); i++) {
        if (v.at(i)["rev"].str() != version || G.running || G.starting) continue;
        Run r;
        r.turn = ++g_turn;
        r.who = known().who;
        g_state = CL_BUSY;
        download(r, v.at(i)["rev"].i(), v.at(i)["sha"].str(), v.at(0)["rev"].i(), v.at(0)["sha"].str());
        return;
    }
}
void cloud_frame() {
    if (g_shot_page >= 0 && !getenv("INKSPLASH_CLOUD_TEST")) return;
    bool idle = !G.running && !G.starting && g_state != CL_BUSY && cloud_state() != CL_OFF && cloud_state() != CL_SIGNED_OUT;
    if (!idle || !net::available()) return;
    if (g_first && net::online()) {
        g_first = false;
        look({});
    } else if (g_state == CL_WAITING && anim::now() > g_retry) {
        g_retry = anim::now() + 120;
        look({});
    } else if (g_state == CL_OK) {   // (another device just sent one)
        static int64_t seen = 0;
        int64_t rev = feed()["save"].i();
        if (rev && rev != seen) {
            seen = rev;
            if (rev != known().rev) look({});
        }
    }
}
void cloud_dialog() {   // two saves: which one?
    if (g_shot_menu == "cloud") g_ask = {true, false, false, 7, now_s() - 3 * 3600, now_s() - 26 * 3600, "Steam Deck", "", ""};
    if (!g_ask.open) return;
    if (!ImGui::IsPopupOpen("##cloud")) ImGui::OpenPopup("##cloud");
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), 0, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(px(680), io.DisplaySize.x - px(40)), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(28), px(24)));
    if (ImGui::BeginPopupModal("##cloud", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        { Font f(T_H2); ImGui::TextUnformatted(T("cloud.two")); }
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(T("cloud.two_h"));
        ImGui::PopTextWrapPos();
        gap(10);
        int pick = 0;
        float w = (ImGui::GetContentRegionAvail().x - px(14)) / 2, h = px(168);
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        for (int i = 0; i < 2; i++) {
            bool server = i == 1, newer = server ? g_ask.at > g_ask.mine_at : g_ask.mine_at >= g_ask.at;
            ImVec2 a(p.x + (w + px(14)) * (float)i, p.y), b(a.x + w, a.y + h);
            ImVec4 c = server ? COL_CYAN : theme().a;
            dl->AddRectFilled(a, b, U(c, 0.10f), px(18));
            dl->AddRect(a, b, U(c, newer ? 0.8f : 0.25f), px(18), px(1.5f), 0);
            icon_at(dl, ImVec2(a.x + px(32), a.y + px(34)), 30, U(c), server ? ICO_CLOUD : ICO_MONITOR);
            { Font f(T_H3); text_at(dl, ImVec2(a.x + px(58), a.y + px(13)), U(COL_TEXT), elide(server ? TF("cloud.other", g_ask.device.c_str()) : T("cloud.this_pc"), w - px(70))); }
            { Font f(T_SMALL); text_at(dl, ImVec2(a.x + px(58), a.y + px(39)), U(COL_DIM), elide(fmt_when(server ? g_ask.at : g_ask.mine_at), w - px(70))); }
            if (newer) {
                ImGui::SetCursorScreenPos(ImVec2(a.x + px(18), a.y + px(74)));
                tag(T("cloud.newest"), c, ICO_CLOCK);
            }
            ImGui::SetCursorScreenPos(ImVec2(a.x + px(14), b.y - px(56)));
            ImGui::PushID(i);
            if (btn(T("cloud.keep"), ICO_CHECK, newer ? B_INK : B_SOFT, ImVec2(w - px(28), 0))) pick = i + 1;
            ImGui::PopID();
        }
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + px(10)));
        label_dim(T("cloud.two_safe"), T_TINY);
        bool later = btn(T(g_ask.play ? "cloud.play_anyway" : "cloud.later"), nullptr, B_GHOST), leave = ImGui::IsKeyPressed(ImGuiKey_Escape);
        if (pick || later || leave) {
            Choice q = g_ask;
            g_ask.open = false;
            ImGui::CloseCurrentPopup();
            bool online = q.online;
            if (later && q.play && !G.running && !G.starting) g_play_anyway = true, game_start(online);
            if (pick) {
                Run r;
                r.turn = ++g_turn;
                r.done = [q, online](bool) {
                    if (g_state != CL_OK) toast(TK_BAD, cloud_text());
                    else if (q.play && !G.running && !G.starting) game_start(online);
                };
                g_state = CL_BUSY;
                r.who = q.who;
                if (pick == 1) upload(r, q.rev, sha256_file(pack_file()));   // (made from the server's newest: that one stays in its list)
                else download(r, q.rev, q.sha);
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}
void cloud_play_after(bool online) { g_ask.online = online; }   // (game.cpp: the start that was put off)
