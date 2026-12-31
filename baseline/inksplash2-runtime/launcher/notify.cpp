// Notifications: the bell's list (kept in notes.json), short messages, the desktop's own when the window is not in use.
// They come from the launcher itself (updates, builds, saves) and from the server's feed: one request that stays open and is
// answered when something changes (friends, requests, order, Splatfest, news). notify.json: what each account has seen.
#include "shell.h"
#include "embed.h"

#include <algorithm>
#include <set>

bool g_notes_open = false;

namespace {
std::deque<Note> g_notes;   // newest first, those of every account
string who_now() { return account().in ? account().id.empty() ? "first" : account().id : "out"; }
bool mine(const Note& n) { return n.who.empty() || n.who == who_now(); }
bool g_loaded = false;
int g_during_game = 0;
string notes_path() { return state("notes.json"); }
void save_notes() {
    if (g_shot_page >= 0) return;
    string o = "[";
    for (auto& n : g_notes) {
        if (n.type == "online") continue;   // (true for a few minutes only: never kept)
        o += string(o.size() > 1 ? ",\n " : "\n ") + "{\"id\":" + json_quote(n.id) + ",\"type\":" + json_quote(n.type) + ",\"title\":" + json_quote(n.title) + ",\"text\":" + json_quote(n.text) +
             ",\"at\":" + std::to_string(n.at) + ",\"read\":" + (n.read ? "true" : "false") + ",\"page\":" + std::to_string((int)n.page) + ",\"arg\":" + std::to_string(n.arg) + ",\"tab\":" + json_quote(n.tab) + ",\"who\":" + json_quote(n.who) + "}";
    }
    write_file(notes_path(), o + "\n]\n");
}
void load_notes() {
    if (g_loaded) return;
    g_loaded = true;
    J j = json_parse(read_file(notes_path()));
    for (size_t i = 0; i < j.size(); i++) {
        const J& x = j.at(i);
        Note n;
        n.id = x["id"].str(), n.type = x["type"].str(), n.title = x["title"].str(), n.text = x["text"].str(), n.tab = x["tab"].str(), n.who = x["who"].str();
        n.at = x["at"].i(), n.read = x["read"].b(), n.arg = x["arg"].u();
        n.page = (Page)std::clamp<int64_t>(x["page"].i(), 0, PG_COUNT - 1);
        if (n.type != "online" && !(n.read && now_s() - n.at > 14 * 86400)) g_notes.push_back(n);   // (read two weeks ago: gone)
    }
}
// "is online": nothing during a game nor after it, one line per friend, gone after a quarter of an hour or when they leave
void drop_online(uint64_t pid) {   // (0: the old ones)
    auto old = [&](const Note& n) { return n.type == "online" && (pid ? n.arg == pid : now_s() - n.at > 900); };
    g_notes.erase(std::remove_if(g_notes.begin(), g_notes.end(), old), g_notes.end());
}
string icon_file() {   // (the notification's picture, on Linux)
    static string f;
    if (!f.empty()) return f;
    f = state("cache/icon.png");
    std::error_code ec;
    fs::create_directories(u8path(state("cache")), ec);
    if (!fs::exists(u8path(f), ec)) write_file(f, string((const char*)k_icon_png, k_icon_png_len));
    return f;
}
void on_desktop(const string& title, const string& text, Page page, uint64_t arg, const string& tab) {
    if (g_shot_page >= 0 || !C.on("desktop_notes", true)) return;
    plat::notify(title, text, icon_file(), [=] {
        show_window();
        go(page, arg, tab);
    });
}
}  // namespace

const vector<NoteType>& note_types() {
    static const vector<NoteType> v = {{"update", ICO_DOWNLOAD_SIMPLE, true}, {"build", ICO_WRENCH, true}, {"request", ICO_USER_PLUS, true}, {"accepted", ICO_HANDSHAKE, true}, {"online", ICO_WIFI_HIGH, false},
                                       {"fest", ICO_CONFETTI, true}, {"order", ICO_SHOPPING_BAG, true}, {"save", ICO_CLOUD, true}, {"mods", ICO_PUZZLE_PIECE, true}, {"news", ICO_MEGAPHONE, true}};
    return v;
}
static ImVec4 type_colour(const string& t) {
    return t == "update" ? COL_PURPLE : t == "build" ? COL_ORANGE : t == "request" || t == "accepted" ? COL_PINK : t == "online" ? COL_OK : t == "fest" ? theme().a : t == "order" ? COL_ORANGE : t == "save" ? COL_CYAN : t == "mods" ? COL_PURPLE : theme().b;
}
int notes_unread() {
    int n = 0;
    load_notes();
    for (auto& x : g_notes) n += !x.read && mine(x);
    return n;
}
void notes_read_all() {
    bool any = false;
    for (auto& n : g_notes)
        if (!n.read && mine(n)) any = n.read = true;
    if (any) save_notes();
}
void notes_clear() {
    g_notes.erase(std::remove_if(g_notes.begin(), g_notes.end(), mine), g_notes.end());
    save_notes();
}
void note_add(const string& type, const string& id, const string& title, const string& text, Page page, uint64_t arg, const string& tab) {
    load_notes();
    for (auto& n : g_notes)
        if (n.id == id) return;
    bool def = true;
    for (auto& t : note_types())
        if (type == t.type) def = t.def;
    if (!C.on("note_" + type, def)) return;
    if (type == "online") {
        if (G.running || G.starting || plat::runs("inksplash2")) return;
        drop_online(arg);
    }
    bool all = type == "update" || type == "build" || type == "news" || type == "fest";
    g_notes.push_front({id, type, title, text, now_s(), false, page, arg, tab, all ? "" : who_now()});
    while (g_notes.size() > 60) g_notes.pop_back();
    save_notes();
    anim::wake(1);
    if (G.running) { g_during_game++; return; }   // (nothing over the game: told when it ends)
    const char* icon = nullptr;
    for (auto& t : note_types())
        if (type == t.type) icon = t.icon;
    if (window_in_use()) toast(TK_INFO, title, icon, type_colour(type));
    else on_desktop(title, text, page, arg, tab);
}

// ---------------------------------------------------------------- the feed
namespace {
J g_feed;
bool g_asking = false;
double g_ask_at = 0;
int g_fails = 0;
unsigned g_turn = 0;       // (goes up with each account: answers to the one before are dropped)
string g_who = "-";
J g_seen;                  // notify.json
bool g_seen_loaded = false;

string seen_path() { return state("notify.json"); }
struct Seen {              // of one account
    std::set<uint64_t> in, friends;
    std::map<uint64_t, bool> on;
    string fest, order;
    std::set<string> mods;   // what became of those I sent: "ID live 2"
    int64_t mods_wait = 0;
    int64_t news = -1;
    bool known = false;
};
Seen g_s;
void seen_load(const string& who) {
    if (!g_seen_loaded) g_seen = json_parse(read_file(seen_path())), g_seen_loaded = true;
    g_s = Seen();
    const J& x = g_seen[who];
    g_s.known = (bool)x;
    for (size_t i = 0; i < x["in"].size(); i++) g_s.in.insert(x["in"].at(i).u());
    for (size_t i = 0; i < x["friends"].size(); i++) g_s.friends.insert(x["friends"].at(i).u());
    g_s.fest = x["fest"].str();
    g_s.order = x["order"].str();
    g_s.news = x["news"].i(-1);
    for (size_t i = 0; i < x["mods"].size(); i++) g_s.mods.insert(x["mods"].at(i).str());
    g_s.mods_wait = x["mods_wait"].i();
}
string dump(const J& j) {
    switch (j.k) {
    case J::STR: return json_quote(j.s);
    case J::NUM: return j.s;
    case J::BOOL: return j.s.empty() ? "false" : "true";
    case J::ARR: { string o = "["; for (auto& x : j.a) o += (o.size() > 1 ? "," : "") + dump(x); return o + "]"; }
    case J::OBJ: { string o = "{"; for (auto& [k, x] : j.o) o += (o.size() > 1 ? "," : "") + json_quote(k) + ":" + dump(x); return o + "}"; }
    default: return "null";
    }
}
void seen_save(const string& who) {
    if (g_shot_page >= 0) return;
    auto ids = [](const std::set<uint64_t>& s) { string o = "["; for (uint64_t x : s) o += (o.size() > 1 ? "," : "") + std::to_string(x); return o + "]"; };
    string mods = "[";
    for (auto& m : g_s.mods) mods += (mods.size() > 1 ? "," : "") + json_quote(m);
    J x = json_parse("{\"mods\":" + mods + "],\"mods_wait\":" + std::to_string(g_s.mods_wait) + ",\"in\":" + ids(g_s.in) + ",\"friends\":" + ids(g_s.friends) + ",\"fest\":" + json_quote(g_s.fest) + ",\"order\":" + json_quote(g_s.order) + ",\"news\":" + std::to_string(g_s.news) + "}");
    if (g_seen.k != J::OBJ) g_seen = J(), g_seen.k = J::OBJ;
    bool found = false;
    for (auto& [k, v] : g_seen.o)
        if (k == who) v = x, found = true;
    if (!found) g_seen.o.push_back({who, x});
    write_file(seen_path(), dump(g_seen));
}

void compare(const J& f) {   // what changed since the last time
    const J& fr = f["friends"];
    bool first = !g_s.known;
    if (fr) {
        const J& me = fr["me"];
        string u = me["avatar_url"].str(), v;
        u = u.substr(0, u.find('?'));
        for (char c : u.substr(u.rfind('/') == string::npos ? 0 : u.rfind('/') + 1)) {
            if (!isalnum((unsigned char)c) && c != '_') break;
            v += c;
        }
        account_seen(me["name"].str(), me["pid"].u(), v.substr(0, 40));
        std::set<uint64_t> in, friends;
        for (size_t i = 0; i < fr["incoming"].size(); i++) {
            const J& p = fr["incoming"].at(i);
            in.insert(p["pid"].u());
            if (!g_s.in.count(p["pid"].u()))
                note_add("request", "request-" + who_now() + "-" + std::to_string(p["pid"].u()) + "-" + p["requested_at"].str(), TF("note.request", p["name"].str().c_str()), T("note.request_h"), PG_FRIENDS);
        }
        for (size_t i = 0; i < fr["friends"].size(); i++) {
            const J& p = fr["friends"].at(i);
            uint64_t pid = p["pid"].u();
            bool on = p["status"].str("offline") != "offline";
            friends.insert(pid);
            if (!first && !g_s.friends.count(pid) && !g_s.in.count(pid))   // (a request I sent, not one I accepted)
                note_add("accepted", "accepted-" + who_now() + "-" + std::to_string(pid) + "-" + p["friends_since"].str(), TF("note.accepted", p["name"].str().c_str()), T("note.accepted_h"), PG_PROFILE, pid);
            auto it = g_s.on.find(pid);
            if (it != g_s.on.end() && !it->second && on)
                note_add("online", "online-" + std::to_string(pid) + "-" + std::to_string(now_s() / 600), TF("note.online", p["name"].str().c_str()), presence_text(p), PG_PROFILE, pid);
            if (!on) drop_online(pid);
            g_s.on[pid] = on;
        }
        g_s.in = in;
        g_s.friends = friends;
        string o = f["order"] ? std::to_string(f["order"]["kind"].i()) + "/" + std::to_string(f["order"]["id"].i()) + "@" + f["order"]["at"].str() : "";
        if (!first && !o.empty() && o != g_s.order) {
            static const char* const tables[] = {"gear_head", "gear_clothes", "gear_shoes"};
            note_add("order", "order-" + o, T("order.title"), TF("note.order_h", name_of(tables[std::clamp<int64_t>(f["order"]["kind"].i(), 0, 2)], f["order"]["id"].i()).c_str()), PG_PROFILE);
        }
        g_s.order = o;
    }
    if (const J& x = f["mods"]; x) {   // mine: ID -> "live 2 NAME", "refused 3 NAME"
        std::set<string> now;
        for (auto& [id, v] : x["mine"].o) {
            const string s = v.str();
            const size_t a = s.find(' '), b = a == string::npos ? a : s.find(' ', a + 1);
            if (b == string::npos) continue;
            const string key = id + " " + s.substr(0, b), name = s.substr(b + 1);
            now.insert(key);
            if (first || g_s.mods.count(key)) continue;
            if (starts_with(s, "live ")) note_add("mods", "mod-" + key, TF("note.mod_live", name.c_str()), T("note.mod_live_h"), PG_MODS, strtoull(id.c_str(), nullptr, 16), "all");
            else note_add("mods", "mod-" + key, TF("note.mod_no", name.c_str()), T("note.mod_no_h"), PG_MODS, 0, "make");
            net::refresh("/api/app/mods");
        }
        g_s.mods = now;
        const int64_t n = x["waiting"].i();   // (an administrator's)
        if (n > g_s.mods_wait) note_add("mods", "mods-wait-" + std::to_string(now_s()), TF("note.mod_wait", (int)n), T("note.mod_wait_h"), PG_MODS, 0, "all"), net::refresh("/api/app/mods");
        g_s.mods_wait = n;
    }
    if (const J& x = f["fest"]; x) {
        string st = x["state"].str(), k = std::to_string(x["id"].i()) + ":" + st;
        if (k != g_s.fest && x["teams"].size() >= 2 && (st == "announced" || st == "running" || st == "results")) {
            string teams = x["teams"].at(0).str() + " " + T("fest.versus") + " " + x["teams"].at(1).str();
            string when = st == "announced" ? fmt_when(iso_time(x["start"].str())) : st == "running" ? TF("fest.running_ends", fmt_left(iso_time(x["end"].str()) - now_s()).c_str()) : string(T("fest.results_ingame"));
            note_add("fest", "fest-" + k, TF(st == "announced" ? "note.fest_soon" : st == "running" ? "note.fest_on" : "note.fest_over", teams.c_str()), when, PG_FESTIVAL);
        }
        g_s.fest = k;
    }
    int64_t last = g_s.news;
    for (size_t i = 0; i < f["news"].size(); i++) {
        const J& n = f["news"].at(i);
        int64_t id = n["id"].i();
        if (g_s.news >= 0 && id > g_s.news) note_add("news", "news-" + std::to_string(id), n["title"].str(), n["text"].str(), PG_PLAY);
        last = std::max(last, id);
    }
    g_s.news = std::max<int64_t>(last, 0);
    g_s.known = true;
    seen_save(who_now());
}
void ask() {
    string wait = g_feed["hash"].str();
    unsigned turn = g_turn;
    g_asking = true;
    static string lang;
    if (lang != g_lang) wait.clear(), lang = g_lang;   // (the Splatfest's teams in the new language)
    net::call("GET", "/api/app/feed?lang=" + g_lang + (wait.empty() ? "" : "&wait=" + wait), "", [turn](const net::Res& r) {
        if (turn != g_turn) return;
        g_asking = false;
        if (r.status != 200 || !r.have()) {
            g_ask_at = anim::now() + std::min(120, 10 << std::min(4, g_fails++));
            return;
        }
        g_fails = 0;
        g_ask_at = anim::now() + 0.5;
        if (r.j["hash"].str() == g_feed["hash"].str()) return;
        g_feed = r.j;
        compare(g_feed);
        anim::wake(0.5f);
    });
}
}  // namespace

const J& feed() { return g_feed; }
void notify_frame() {
    load_notes();
    static bool was = false;
    if (was && !G.running && g_during_game) {   // what came while the game ran, at once
        string t = TF("note.while_playing", g_during_game);
        if (window_in_use()) toast(TK_INFO, t);
        else on_desktop("Inksplash2", t, PG_PLAY, 0, "");
        g_during_game = 0;
    }
    was = G.running;
    static double next_drop = 0;
    if (anim::now() >= next_drop) next_drop = anim::now() + 30, drop_online(0);
    string who = who_now();
    static bool had = false;
    if (who != g_who || (!had && net::available())) {   // (another account, or the connection's program started again)
        g_who = who;
        g_turn++;
        g_asking = false;
        g_ask_at = 0;
        g_feed = J();
        seen_load(who);
    }
    had = net::available();
    if (had && !g_asking && anim::now() >= g_ask_at) ask();
    // colours of a Splatfest while it runs
    const J& f = g_feed["fest"];
    bool on = f["state"].str() == "running" && f["colors"].size() >= 2;
    theme_fest(on && C.on("fest_colours", true), on ? hex_col(f["colors"].at(0).str(), COL_INK) : COL_INK, on ? hex_col(f["colors"].at(1).str(), COL_PINK) : COL_PINK);
}

// ---------------------------------------------------------------- the bell's list
void notes_panel(ImVec2 anchor) {
    if (g_notes_open) {
        ImGui::OpenPopup("notes");
        g_notes_open = false;
    }
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(anchor, ImGuiCond_Always, ImVec2(1, 0));
    ImGui::SetNextWindowSizeConstraints(ImVec2(px(410), px(120)), ImVec2(px(410), std::min(px(620), io.DisplaySize.y - anchor.y - px(20))));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(14), px(14)));
    if (ImGui::BeginPopup("notes", ImGuiWindowFlags_NoMove)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        { Font f(T_H3); text_at(dl, ImVec2(p.x + px(4), p.y + px(4)), U(COL_TEXT), T("note.title")); }
        ImGui::SetCursorScreenPos(ImVec2(p.x + w - px(76), p.y));
        if (icon_btn("cfg", ICO_GEAR_SIX, T("note.which"), 34)) {
            go(PG_SETTINGS, 0, "notifications");
            ImGui::CloseCurrentPopup();
        }
        ImGui::SetCursorScreenPos(ImVec2(p.x + w - px(34), p.y));
        bool none = std::none_of(g_notes.begin(), g_notes.end(), mine);
        ImGui::BeginDisabled(none);
        if (icon_btn("clear", ICO_TRASH, T("note.clear"), 34)) notes_clear();
        ImGui::EndDisabled();
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + px(42)));
        if (none) empty_state(ICO_BELL, T("note.none"), "");
        static int shown = 0;
        if (ImGui::IsWindowAppearing()) shown = notes_unread();
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(8), px(6)));
        int i = 0;
        const Note* chosen = nullptr;
        for (auto& n : g_notes) {
            if (!mine(n)) continue;
            ImGui::PushID(n.id.c_str());
            Font fb(T_SMALL);
            const char* icon = ICO_INFO;
            for (auto& t : note_types())
                if (n.type == t.type) icon = t.icon;
            ImVec4 c = type_colour(n.type);
            float tw = w - px(66);
            ImVec2 ts = n.text.empty() ? ImVec2(0, 0) : ImGui::CalcTextSize(n.text.c_str(), nullptr, false, tw), hs;
            { Font f(T_STRONG); hs = ImGui::CalcTextSize(n.title.c_str(), nullptr, false, tw - px(14)); }
            float h = px(12) + hs.y + (n.text.empty() ? 0 : ts.y + px(3)) + px(28);
            ImVec2 q = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("##n", ImVec2(w, h), ImGuiButtonFlags_EnableNav)) chosen = &n;
            float hv = anim::to(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f);
            bool fresh = i < shown;
            dl->AddRectFilled(q, ImVec2(q.x + w, q.y + h), U(fresh ? alpha(c, 0.13f + 0.06f * hv) : ImVec4(1, 1, 1, 0.045f + 0.05f * hv)), px(14));
            ImVec2 ic(q.x + px(28), q.y + px(30));
            dl->AddCircleFilled(ic, px(18), U(c, 0.22f), 36);
            icon_at(dl, ic, 21, U(lighter(c, 0.12f)), icon);
            float y = q.y + px(11), x = q.x + px(56);
            { Font f(T_STRONG); dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(x, y), U(COL_TEXT), n.title.c_str(), nullptr, tw - px(14)); }
            y += hs.y + px(2);
            if (!n.text.empty()) dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(x, y), U(COL_DIM), n.text.c_str(), nullptr, tw);
            { Font f(T_TINY); text_at(dl, ImVec2(x, q.y + h - px(23)), U(COL_DIM, 0.75f), fmt_ago(n.at)); }
            if (fresh) dl->AddCircleFilled(ImVec2(q.x + w - px(14), q.y + px(16)), px(4), U(c), 16);
            ImGui::PopID();
            i++;
        }
        ImGui::PopStyleVar();
        if (chosen) {
            go(chosen->page, chosen->arg, chosen->tab);
            ImGui::CloseCurrentPopup();
        }
        notes_read_all();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}
