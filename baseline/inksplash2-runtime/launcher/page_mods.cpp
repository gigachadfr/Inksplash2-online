// The mods: sounds of the game replaced (modlib.h, ../runtime/hle_mods.cpp). Three tabs: those of this PC, those the players share
// (server: mods.go), and making one: choose a sound of the game, give a file, listen, save, send it.
// Route: tab "" / "all" / "make" / "pick" (the game's sounds, to choose some); id: a shared mod's page.
// One file may replace several sounds: in the draft it is one entry, in the mod its sounds name the same file.
#include "shell.h"
#include "modlib.h"
#include "sound_names.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <set>

namespace {
ImVec4 white(float a = 1) { return ImVec4(1, 1, 1, a); }
string mb(double bytes) { return human(bytes); }
string secs(double s) {
    if (s < 60) return fmt_dec(s, s < 10 ? 2 : 1) + " s";
    char b[24];
    snprintf(b, sizeof b, "%d:%02d", (int)s / 60, (int)s % 60);
    return b;
}
uint64_t id_num(const string& s) { return strtoull(s.c_str(), nullptr, 16); }

// the kinds of sounds, from the names the game gives them
enum Kind { S_ALL, S_HEARD, S_MUSIC, S_WEAPON, S_VOICE, S_UI, S_STEP, S_OTHER, S_CHOSEN, S_COUNT };
const char* const kKind[] = {"mods.k_all", "mods.k_heard", "mods.k_music", "mods.k_weapon", "mods.k_voice", "mods.k_ui", "mods.k_step", "mods.k_other", "mods.k_chosen"};
const char* const kKindIcon[] = {ICO_LIST, ICO_CLOCK, ICO_MUSIC_NOTES, ICO_SWORD, ICO_MEGAPHONE, ICO_MONITOR, ICO_SNEAKER, ICO_WAVEFORM, ICO_CHECK};
Kind kind_of(const string& n) {
    const auto has = [&](std::initializer_list<const char*> l) { for (const char* x : l) if (n.find(x) != string::npos) return true; return false; };
    if (starts_with(n, "STRM_") || starts_with(n, "Jingle")) return S_MUSIC;
    if (has({"Voice", "VOcto", "Vocto", "Passenger", "DENWA", "Radio", "radio"})) return S_VOICE;
    if (starts_with(n, "Foot")) return S_STEP;
    if (has({"Lyt", "CmnUI", "Cursor", "Decide", "Cancel", "Matching", "PlayerMake", "Menu", "Window"})) return S_UI;
    if (has({"Shot", "Spray", "Charge", "Bomb", "Umbrella", "Twins", "inkHit", "Blaster", "Slosher", "Spinner", "Weapon", "Brush", "Missile", "JetPack", "Barrel", "Paint", "Sprinkler", "Shield"}) ||
        (n.size() > 2 && n[0] == 'S' && n[1] == 'p' && isupper((unsigned char)n[2]))) return S_WEAPON;
    return S_OTHER;
}

void icon_box(ImDrawList* dl, ImVec2 p, float s, SDL_Texture* t, const string& id) {
    if (t) { picture(dl, t, p, ImVec2(p.x + s, p.y + s), s * 0.22f); return; }
    static const ImVec4 pairs[][2] = {{{0.56f, 0.42f, 1, 1}, {1, 0.31f, 0.64f, 1}}, {{0.18f, 0.86f, 0.98f, 1}, {0.56f, 0.42f, 1, 1}}, {{1, 0.56f, 0.16f, 1}, {1, 0.31f, 0.64f, 1}}, {{0.27f, 0.93f, 0.55f, 1}, {0.18f, 0.86f, 0.98f, 1}}};
    unsigned h = 0;
    for (char c : id) h = h * 31 + (unsigned char)c;
    const auto& q = pairs[h % 4];
    grad_rect(dl, p, ImVec2(p.x + s, p.y + s), alpha(q[0], 0.85f), alpha(q[1], 0.85f), s * 0.22f);
    icon_at(dl, ImVec2(p.x + s / 2, p.y + s / 2), s / g_scale * 0.5f, U(white(0.95f)), ICO_MUSIC_NOTES);
}
// a round play / stop button with the time gone by around it; true: pressed to play
bool play_btn(const char* id, const string& key, float size) {
    const bool on = sound_is(key);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool hit = icon_btn(id, on ? ICO_STOP : ICO_PLAY, "", size, on);
    if (on) {
        const ImVec2 c(p.x + px(size) / 2, p.y + px(size) / 2);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PathArcTo(c, px(size) / 2 + px(2), -1.5708f, -1.5708f + 6.2832f * sound_at(key), 40);
        dl->PathStroke(U(theme().a), px(2.4f), 0);
    }
    if (hit && on) { sound_stop(); return false; }
    return hit;
}
const SndInfo* game_sound(const string& name) {
    const SoundIndex* ix = game_sounds();
    const int i = ix ? ix->find(name) : -1;
    return i < 0 ? nullptr : &ix->all[(size_t)i];
}
void play_game_sound(const string& name) {
    const SndInfo* s = game_sound(name);
    if (!s) { toast(TK_BAD, T(game_sounds_none() ? "mods.no_game" : "mods.err_play")); return; }
    const SoundIndex* ix = game_sounds();
    sound_play_later("game:" + name, [ix, s] { return pcm_of_game(*ix, *s); }, 1);
}
void play_mod_sound(const string& key, const string& file, const string& name) {
    sound_play_later(key, [file, name] {
        const auto d = ModPack::load(file);
        ModPack p;
        if (p.read(d.data(), d.size()))
            for (auto& s : p.sounds) if (s.name == name) {
                Pcm x = pcm_from_qoa(d.data() + s.at, s.size);
                for (auto& v : x.s) v = (int16_t)std::clamp((int)std::lround(v * s.gain), -32768, 32767);
                return x;
            }
        return Pcm();
    }, 1);
}

// ---------------------------------------------------------------- shared mods: taking one
std::map<string, bool> g_taking;
int rev_of(const LocalMod& m) { return atoi(m.p.version.c_str()); }
void take(const J& m) {
    const string id = m["id"].str(), to = mods_dir() + "/" + id + ".part";
    if (!ModPack::id_ok(id) || g_taking[id]) return;
    std::error_code ec;
    fs::create_directories(u8path(mods_dir()), ec);
    g_taking[id] = true;
    const string name = m["name"].str();
    net::file("/api/app/mods/" + id + "/file", to, [id, to, name](int st) {
        g_taking[id] = false;
        string got, why = st == 200 ? mod_add(to, true, &got) : st == 0 ? "err.server" : "mods.err_file";
        std::error_code e;
        fs::remove(u8path(to), e);
        if (why.empty() && got != id) why = "mods.err_file";
        toast(why.empty() ? TK_OK : TK_BAD, why.empty() ? TF("mods.taken", name.c_str()) : string(T(why.c_str())));
        net::refresh("/api/app/mods");
    });
}
void take_button(const J& m, float w, bool small) {   // install, update, or already there
    const string id = m["id"].str();
    const LocalMod* l = mod_local(id);
    if (g_taking[id]) {
        ImGui::BeginDisabled();
        btn(T("mods.taking"), ICO_HOURGLASS_MEDIUM, B_SOFT, ImVec2(w, 0), small);
        ImGui::EndDisabled();
    } else if (!l) { if (btn(T("mods.take"), ICO_DOWNLOAD_SIMPLE, B_INK, ImVec2(w, 0), small)) take(m); }
    else if (rev_of(*l) && rev_of(*l) < (int)m["rev"].i()) { if (btn(T("mods.update"), ICO_ARROW_CLOCKWISE, B_INK, ImVec2(w, 0), small)) take(m); }
    else if (btn(T(l->on ? "mods.is_on" : "mods.is_off"), l->on ? ICO_CHECK : ICO_POWER, B_SOFT, ImVec2(w, 0), small)) { const bool on = !l->on; mod_set(id, on); }
}

void import_file(const string& f) {
    string id;
    const string why = mod_add(f, true, &id);
    const LocalMod* m = why.empty() ? mod_local(id) : nullptr;
    toast(why.empty() ? TK_OK : TK_BAD, why.empty() ? TF("mods.taken", m ? m->p.name.c_str() : "") : string(T(why.c_str())));
}

// ---------------------------------------------------------------- the draft: a mod being made
struct DraftFor {                 // a sound of the game this file replaces
    string name;
    float gain = 1;               // as loud as that one
    bool measured = false;
};
struct DraftSound {
    unsigned uid = 0;
    vector<DraftFor> to;          // never empty; a sound of the game is in one entry only
    string from;                  // the player's file
    vector<uint8_t> qoa;
    PcmRef pcm;
    double loud = -1;             // pcm's own loudness, once measured
    float vol = 1;                // the player's own choice over the gains
    bool loops = false, exact = false, busy = false, measuring = false;
    bool kept = false;            // read from a mod, where gain and volume are one number: taken apart when an original has been measured
    float a = 0, b = 0;           // the loop, in seconds
    unsigned turn = 0;
    float len() const { return pcm && pcm->rate ? (float)pcm->samples() / (float)pcm->rate : 0; }
};
struct Draft {
    string id;                    // "": never saved
    char name[64] = "", about[2001] = "";
    vector<uint8_t> icon;
    int icon_n = 0;
    std::deque<DraftSound> s;
    bool changed = false;
} g_d;
unsigned g_turn = 1;
std::set<string> g_sel;           // the sounds chosen in the list
unsigned g_pick_uid = 0;          // the entry whose sounds are being chosen; 0: for a new one
vector<string> g_give_names;      // what the file being chosen is for: new ones, or
unsigned g_give_uid = 0;          // an entry that gets another file
bool g_sending = false;

template <class C, class F> void drop_if(C& c, F f) { c.erase(std::remove_if(c.begin(), c.end(), f), c.end()); }
DraftSound* draft_by(unsigned uid) { for (auto& s : g_d.s) if (s.uid == uid) return &s; return nullptr; }
DraftSound* draft_sound(const string& name) { for (auto& s : g_d.s) for (auto& t : s.to) if (t.name == name) return &s; return nullptr; }
int draft_count() { int n = 0; for (auto& s : g_d.s) n += (int)s.to.size(); return n; }
void draft_clear() { g_d = Draft(); g_sel.clear(); g_pick_uid = 0; sound_stop(); }
void draft_detach(const std::set<string>& names, unsigned but) {   // these leave the other entries
    for (auto& s : g_d.s) if (s.uid != but) drop_if(s.to, [&](auto& t) { return names.count(t.name) > 0; });
    drop_if(g_d.s, [](auto& s) { return s.to.empty(); });
}
void measure(unsigned uid) {   // as loud as the originals, once both are known (asked again until then: tab_make)
    DraftSound* s = draft_by(uid);
    const SoundIndex* ix = game_sounds();
    if (!s || !ix || !s->pcm || s->busy || s->measuring) return;
    s->loops = std::any_of(s->to.begin(), s->to.end(), [](auto& t) { const SndInfo* g = game_sound(t.name); return g && g->loop; });
    vector<std::pair<string, const SndInfo*>> todo;
    for (auto& t : s->to) {
        if (t.measured != s->kept) continue;   // (of a mod that was read, one is enough)
        if (const SndInfo* g = game_sound(t.name)) todo.push_back({t.name, g});
        else t.measured = true;
        if (s->kept && !todo.empty()) break;
    }
    if (todo.empty()) { s->kept = false; return; }
    s->measuring = true;
    const unsigned turn = s->turn;
    const PcmRef mine = s->pcm;
    const double loud = s->loud;
    background([=]() -> std::function<void()> {
        const double b = loud >= 0 ? loud : pcm_loudness(*mine);
        std::map<string, float> k;
        for (auto& [n, g] : todo) { const double a = pcm_loudness(pcm_of_game(*ix, *g)); k[n] = a > 0 && b > 0 ? (float)std::clamp(a / b, 0.05, 4.0) : 1.f; }
        return [=] {
            DraftSound* d = draft_by(uid);
            if (!d || d->turn != turn) return;
            d->measuring = false, d->loud = b;
            if (d->kept) {
                d->kept = false;
                for (auto& t : d->to) if (t.name == k.begin()->first && t.gain > 0) {
                    const float f = k.begin()->second / t.gain;
                    for (auto& o : d->to) o.gain *= f;
                    d->vol = std::clamp(d->vol / f, 0.f, 3.f);
                    break;
                }
            } else for (auto& t : d->to) if (const auto i = k.find(t.name); i != k.end()) t.gain = i->second, t.measured = true;
        };
    });
}
void give_file(unsigned uid, const string& path) {   // to an entry
    DraftSound* s = draft_by(uid);
    if (!s) return;
    s->busy = true, s->measuring = false;
    const unsigned turn = s->turn = ++g_turn;
    background([=]() -> std::function<void()> {
        string error;
        auto p = std::make_shared<Pcm>(pcm_from_file(path, error));
        auto q = std::make_shared<vector<uint8_t>>();
        if (error.empty()) *q = qoa::encode(p->s.data(), p->samples(), p->ch, p->rate);
        return [=] {
            DraftSound* d = draft_by(uid);
            if (!d || d->turn != turn) return;
            d->busy = false;
            if (!error.empty()) {
                toast(TK_BAD, T(error.c_str()));
                if (d->qoa.empty()) drop_if(g_d.s, [&](auto& x) { return x.uid == uid; });
                return;
            }
            d->from = path_str(u8path(path).filename());
            d->pcm = p, d->qoa = std::move(*q), d->loud = -1;
            d->vol = 1, d->exact = d->kept = false, d->a = 0, d->b = d->len();
            std::set<string> names;
            for (auto& t : d->to) t.gain = 1, t.measured = false, names.insert(t.name);
            draft_detach(names, uid);   // (only now: a file that cannot be read changes nothing)
            g_d.changed = true;
            measure(uid);
        };
    });
}
void give_new(const vector<string>& names, const string& path) {
    if (names.empty()) return;
    if (DraftSound* s = draft_sound(names[0]); s && names.size() == 1 && s->to.size() == 1) { give_file(s->uid, path); return; }
    DraftSound x;
    x.uid = ++g_turn;
    for (auto& n : names) x.to.push_back({n});
    g_d.s.push_back(x);
    give_file(x.uid, path);
}
void ask_file() { pick_file("mods_file", T("mods.audio_files"), "wav;mp3;flac;ogg;oga;opus;aif;aiff", false, plat::home_dir()); }
bool file_given() {
    vector<string> got;
    if (!picked("mods_file", got) || got.empty()) return false;
    if (g_give_uid) give_file(g_give_uid, got[0]);
    else give_new(g_give_names, got[0]);
    g_give_uid = 0, g_give_names.clear();
    return true;
}
void open_pick(unsigned uid) {   // the list; uid: to choose what this entry replaces
    g_sel.clear();
    g_pick_uid = uid;
    if (const DraftSound* s = draft_by(uid)) for (auto& t : s->to) g_sel.insert(t.name);
    go(PG_MODS, 0, "pick");
}
bool pick_fits() {   // a mod has room for them
    std::set<string> all = g_sel;
    for (auto& s : g_d.s) if (!g_pick_uid || s.uid != g_pick_uid) for (auto& t : s.to) all.insert(t.name);
    if (all.size() <= (size_t)ModPack::kMaxSounds) return true;
    toast(TK_BAD, TF("mods.err_most", (int)ModPack::kMaxSounds));
    return false;
}
void pick_apply() {   // what the entry replaces from now on
    DraftSound* s = draft_by(g_pick_uid);
    if (!s || g_sel.empty()) return;
    vector<DraftFor> to;
    std::set<string> left = g_sel;
    for (auto& t : s->to) if (left.erase(t.name)) to.push_back(t);
    for (auto& n : left) to.push_back({n});
    s->to = to;
    if (s->measuring) s->measuring = false, s->turn = ++g_turn;
    draft_detach(g_sel, g_pick_uid);
    g_d.changed = true;
    measure(g_pick_uid);
}
void draft_open(const LocalMod& m) {
    draft_clear();
    const auto d = std::make_shared<vector<uint8_t>>(ModPack::load(ModList::file(mods_dir(), m.p.id)));
    ModPack p;
    if (!p.read(d->data(), d->size())) return;
    g_d.id = p.id;
    snprintf(g_d.name, sizeof g_d.name, "%s", p.name.c_str());
    snprintf(g_d.about, sizeof g_d.about, "%s", p.about.c_str());
    if (p.icon_size) g_d.icon.assign(d->begin() + (long)p.icon_at, d->begin() + (long)(p.icon_at + p.icon_size)), g_d.icon_n = (int)++g_turn;
    std::map<std::array<size_t, 4>, unsigned> known;   // (the sounds that share a file and its loop: one entry)
    for (auto& s : p.sounds) {
        unsigned& uid = known[{(size_t)s.at, (size_t)s.size, (size_t)s.loop_start, (size_t)s.loop_end}];
        if (DraftSound* w = draft_by(uid)) {
            w->to.push_back({s.name, w->vol > 0 ? (float)s.gain / w->vol : 1, true});
            continue;
        }
        DraftSound x;
        x.uid = uid = ++g_turn;
        x.to.push_back({s.name, 1, true});
        x.qoa.assign(d->begin() + (long)s.at, d->begin() + (long)(s.at + s.size));
        x.vol = (float)s.gain, x.kept = true;
        x.busy = true;
        x.turn = ++g_turn;
        const float ls = (float)s.loop_start, le = (float)s.loop_end;
        const unsigned id = x.uid, turn = x.turn;
        g_d.s.push_back(x);
        background([=]() -> std::function<void()> {
            auto pcm = std::make_shared<const Pcm>(pcm_from_qoa(d->data() + s.at, s.size));
            return [=] {
                DraftSound* w = draft_by(id);
                if (!w || w->turn != turn) return;
                w->busy = false, w->pcm = pcm;
                const float rate = (float)std::max(1, pcm->rate);
                w->a = ls / rate, w->b = le / rate;
                w->exact = ls > 0 || le + 1 < (float)pcm->samples();
                measure(id);
            };
        });
    }
}
size_t draft_size() { size_t n = g_d.icon.size() + 1000; for (auto& s : g_d.s) n += s.qoa.size() + 200 * s.to.size(); return n; }
float full_gain(const DraftSound& s, const DraftFor& t) { return std::clamp(t.gain * s.vol, 0.f, 4.f); }
bool draft_save() {   // into the folder, on
    if (g_d.id.empty()) g_d.id = mod_new_id();
    string j = "{\"format\":1,\"kind\":\"audio\",\"id\":\"" + g_d.id + "\",\"name\":" + json_quote(trim(g_d.name)) + ",\"author\":" + json_quote(account().name) + ",\"version\":\"\",\"description\":" + json_quote(trim(g_d.about)) + ",\"sounds\":[";
    vector<std::pair<string, vector<uint8_t>>> f(1);
    f[0].first = "mod.json";
    if (!g_d.icon.empty()) f.push_back({"icon.png", g_d.icon});
    int i = 0, k = 0;
    for (auto& s : g_d.s) {
        const string file = "sounds/" + std::to_string(i++) + ".qoa";
        char b[96];
        const uint32_t n = s.pcm ? s.pcm->samples() : 0, rate = s.pcm ? (uint32_t)s.pcm->rate : 0;
        const uint32_t from = s.exact ? std::min(n, (uint32_t)(s.a * (float)rate)) : 0, to = s.exact ? std::min(n, (uint32_t)(s.b * (float)rate)) : 0;
        for (auto& t : s.to) {
            const float g = full_gain(s, t);
            snprintf(b, sizeof b, ",\"gain\":%d.%04d,\"loop_start\":%u,\"loop_end\":%u}", (int)g, (int)(g * 10000) % 10000, from, to);
            j += (k++ ? ",{" : "{") + string("\"name\":") + json_quote(t.name) + ",\"file\":\"" + file + "\"" + b;
        }
        f.push_back({file, s.qoa});
    }
    j += "]}";
    f[0].second.assign(j.begin(), j.end());
    const auto d = ModPack::write(f);
    std::error_code ec;
    fs::create_directories(u8path(mods_dir()), ec);
    const string t = mods_dir() + "/" + g_d.id + ".part";
    string why = write_file(t, string(d.begin(), d.end())) ? mod_add(t, true) : "mods.err_write";
    fs::remove(u8path(t), ec);
    if (!why.empty()) { toast(TK_BAD, T(why.c_str())); return false; }
    mod_mine_add(g_d.id);
    g_d.changed = false;
    return true;
}
void send_mod(const string& id) {
    g_sending = true;
    net::upload("/api/app/mods", ModList::file(mods_dir(), id), "", [](const net::Res& r) {
        g_sending = false;
        if (r.status == 200) toast(TK_OK, T("mods.sent"));
        else toast(TK_BAD, T(r.status == 0 ? "err.server" : r.status == 429 ? "mods.err_many" : r.status == 413 ? "mods.err_big" : r.status == 401 ? "mods.sign_in" : r.status == 409 ? "mods.err_owner" : "mods.err_refused"));
        net::refresh("/api/app/mods");
    });
}
void ask_send(const string& id) {
    if (!account().in) { toast(TK_INFO, T("mods.sign_in")); return; }
    confirm(T("mods.send_rules"), [id] { send_mod(id); });
}

// ---------------------------------------------------------------- tab 1: mine
void local_row(const LocalMod& m, bool all_on, bool first, bool last, bool many) {
    ImGui::PushID(m.p.id.c_str());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, h = px(m.lost ? 92 : 78), s = px(58), al = m.on && all_on ? 1.f : 0.5f;
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), U(white(0.05f)), px(16));
    icon_box(dl, ImVec2(p.x + px(10), p.y + (h - s) / 2), s, mod_icon(m, 128), m.p.id);
    float x = p.x + w - px(12);
    const auto put = [&](float size, float width) { x -= width; ImGui::SetCursorScreenPos(ImVec2(x, p.y + (h - size) / 2)); };
    bool on = m.on;
    put(px(28), px(50));
    if (toggle("on", &on)) mod_set(m.p.id, on);
    x -= px(10);
    const string id = m.p.id, name = m.p.name;
    put(px(34), px(34));
    if (icon_btn("rm", ICO_TRASH, T("mods.remove"), 34)) confirm(TF("mods.remove_q", name.c_str()), [id] { mod_remove(id); });
    if (mod_mine(id)) {
        put(px(34), px(36));
        if (icon_btn("edit", ICO_PENCIL, T("mods.edit"), 34)) { draft_open(m); go(PG_MODS, 0, "make"); }
    }
    if (many && w > px(520)) {
        put(px(34), px(36));
        ImGui::BeginDisabled(last);
        if (icon_btn("down", ICO_ARROW_DOWN, T("mods.down"), 34)) mod_move(id, 1);
        ImGui::EndDisabled();
        put(px(34), px(36));
        ImGui::BeginDisabled(first);
        if (icon_btn("up", ICO_ARROW_UP, T("mods.up"), 34)) mod_move(id, -1);
        ImGui::EndDisabled();
    }
    const float tx = p.x + px(80), tw = x - px(12) - tx;
    float y = p.y + (h - px(m.lost ? 62 : 44)) / 2;
    text_fit(dl, ImVec2(tx, y), U(COL_TEXT, al), name, F_bold, 18, tw);
    string sub = m.p.author.empty() ? "" : TF("mods.by", m.p.author.c_str()) + "  ·  ";
    sub += TF("mods.sounds", (int)m.p.sounds.size()) + "  ·  " + mb((double)m.size);
    { Font f(T_SMALL); text_at(dl, ImVec2(tx, y + px(24)), U(COL_DIM, 0.5f + al / 2), elide(sub, tw)); }
    if (m.lost) { Font f(T_TINY); text_at(dl, ImVec2(tx, y + px(47)), U(COL_ORANGE), elide(TF("mods.lost", m.lost, m.lost_to.c_str()), tw)); }
    row_end(ImVec2(p.x, p.y + h + px(8)), w);
    ImGui::PopID();
}
void tab_mine() {
    const ModFolder& f = mods_local();
    vector<string> got;
    if (picked("mods_import", got)) for (auto& x : got) import_file(x);
    set_card("mods_top", nullptr, COL_PURPLE);
    bool on = f.on;
    if (set_toggle(T("mods.all"), T("mods.all_h"), &on)) mods_set_all(on);
    gap(4);
    if (btn(T("mods.import"), ICO_FOLDER_OPEN, B_SOFT, ImVec2(0, 0), true)) pick_file("mods_import", "Inksplash2 mod", "inkmod", true, plat::home_dir());
    flow(T("mods.folder"), true, true);
    if (btn(T("mods.folder"), ICO_ARROW_SQUARE_OUT, B_SOFT, ImVec2(0, 0), true)) {
        std::error_code ec;
        fs::create_directories(u8path(mods_dir()), ec);
        plat::open_path(mods_dir());
    }
    card_end();
    gap(8);
    card_begin("mods_list");
    if (f.mods.empty()) {
        gap(10);
        empty_state(ICO_PUZZLE_PIECE, T("mods.none"), T("mods.none_h"));
        const float bw = btn_width(T("mods.see_all"), true);
        ImGui::SetCursorPosX((ImGui::GetWindowWidth() - bw) / 2);
        if (btn(T("mods.see_all"), ICO_GLOBE, B_INK)) go(PG_MODS, 0, "all");
        gap(10);
    }
    const vector<LocalMod> mods = f.mods;   // (a button may change the list)
    for (size_t i = 0; i < mods.size(); i++) local_row(mods[i], f.on, i == 0, i + 1 == mods.size(), mods.size() > 1);
    if (mods.size() > 1) label_dim(T("mods.order_h"));
    card_end();
    gap(4);
    label_dim(T("mods.live_h"));
}

// ---------------------------------------------------------------- tab 2: the players' mods
char g_search[64];
SDL_Texture* shared_icon(const J& m, int side) {
    if (!m["icon"].b()) return nullptr;
    const string id = m["id"].str(), rev = std::to_string(m["rev"].i());
    return net::image("/api/app/mods/" + id + "/icon?rev=" + rev, "mod-" + id + "-" + rev + ".png", side);
}
bool matches(const J& m, const string& q, const SoundSearch& by_sound) {
    if (q.empty() || lower(m["name"].str()).find(q) != string::npos || lower(m["by"].str()).find(q) != string::npos) return true;
    for (size_t i = 0; i < m["sounds"].size(); i++) if (by_sound(m["sounds"].at(i)["name"].str())) return true;
    return false;
}
void shared_card(const J& m, float w) {
    const string id = m["id"].str();
    ImGui::PushID(id.c_str());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = px(196), s = px(76);
    ImGui::SetNextItemAllowOverlap();
    if (ImGui::InvisibleButton("open", ImVec2(w, h), ImGuiButtonFlags_EnableNav)) go(PG_MODS, id_num(id), "all");
    const float hv = anim::to(ImGui::GetItemID(), ImGui::IsItemHovered() || ImGui::IsItemFocused() ? 1.f : 0.f);
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), U(mix(COL_CARD, COL_CARD2, 0.4f + 0.6f * hv), 0.94f), px(20));
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), U(mix(ImVec4(1, 1, 1, 0.08f), theme().a, hv * 0.6f)), px(20), px(1.2f), 0);
    icon_box(dl, ImVec2(p.x + px(14), p.y + px(14)), s, shared_icon(m, 160), id);
    const float x = p.x + px(104), tw = p.x + w - px(14) - x;
    text_fit(dl, ImVec2(x, p.y + px(15)), U(COL_TEXT), m["name"].str(), F_bold, 18, tw);
    { Font f(T_SMALL); text_at(dl, ImVec2(x, p.y + px(40)), U(COL_DIM), elide(TF("mods.by", m["by"].str("?").c_str()), tw)); }
    float sx = x;
    const auto stat = [&](const char* icon, const string& v) {
        Font f(T_TINY);
        icon_at(dl, ImVec2(sx + px(8), p.y + px(75)), 15, U(COL_DIM), icon);
        text_at(dl, ImVec2(sx + px(20), p.y + px(67)), U(COL_DIM), v);
        sx += px(32) + ImGui::CalcTextSize(v.c_str()).x;
    };
    stat(ICO_WAVEFORM, fmt_num((int64_t)m["sounds"].size()));
    stat(ICO_DOWNLOAD_SIMPLE, fmt_num(m["downloads"].i()));
    stat(ICO_ARCHIVE, mb(m["size"].num()));
    string about = m["about"].str(), line;
    for (char c : about) line += c == '\n' ? ' ' : c;
    if (line.empty()) for (size_t i = 0; i < m["sounds"].size() && i < 6; i++) line += (i ? ", " : "") + sound_title(m["sounds"].at(i)["name"].str());
    { Font f(T_SMALL); text_at(dl, ImVec2(p.x + px(16), p.y + px(102)), U(COL_TEXT, 0.75f), elide(line, w - px(32))); }
    ImGui::SetCursorScreenPos(ImVec2(p.x + px(14), p.y + h - px(52)));
    take_button(m, w - px(28), false);
    row_end(ImVec2(p.x, p.y + h + px(8)), w);
    ImGui::PopID();
}
const J* find_mod(const J& list, uint64_t id) { for (size_t i = 0; i < list.size(); i++) if (id_num(list.at(i)["id"].str()) == id) return &list.at(i); return nullptr; }
void sound_rows(const J& m) {
    const string id = m["id"].str(), rev = std::to_string(m["rev"].i());
    const LocalMod* l = mod_local(id);
    const bool same = l && rev_of(*l) == (int)m["rev"].i();
    const string kept = same ? ModList::file(mods_dir(), id) : state("cache/web/mod-" + id + "-" + rev + ".inkmod");
    game_sounds();
    for (size_t i = 0; i < m["sounds"].size(); i++) {
        const J& s = m["sounds"].at(i);
        const string name = s["name"].str(), key = "mod:" + id + rev + "/" + name;
        ImGui::PushID((int)i);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (i) dl->AddLine(p, ImVec2(p.x + w, p.y), U(COL_LINE), px(1));
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + px(8)));
        if (play_btn("mine", key, 38)) {
            std::error_code ec;
            if (fs::exists(u8path(kept), ec)) play_mod_sound(key, kept, name);
            else net::file("/api/app/mods/" + id + "/file", kept, [=](int st) { if (st == 200) play_mod_sound(key, kept, name); else toast(TK_BAD, T("err.server")); });
        }
        const float bw = btn_width(T("mods.original"), true, true);
        ImGui::SetCursorScreenPos(ImVec2(p.x + w - bw, p.y + px(10)));
        const bool on = sound_is("game:" + name);
        if (btn(T("mods.original"), on ? ICO_STOP : ICO_PLAY, B_GHOST, ImVec2(bw, 0), true)) { if (on) sound_stop(); else play_game_sound(name); }
        const float tx = p.x + px(52), tw = w - px(64) - bw;
        { Font f(F_bold, 16.5f); text_at(dl, ImVec2(tx, p.y + px(9)), U(COL_TEXT), elide(sound_title(name), tw)); }
        { Font f(T_TINY); text_at(dl, ImVec2(tx, p.y + px(31)), U(COL_DIM), elide(name + "  ·  " + T(kKind[kind_of(name)]) + "  ·  " + secs(s["seconds"].num()), tw)); }
        row_end(ImVec2(p.x, p.y + px(54)), w);
        ImGui::PopID();
    }
}
void mod_detail(const J& r) {
    const J* m = find_mod(r["mods"], route().id);
    if (!m) { card_begin("none"); empty_state(ICO_PUZZLE_PIECE, T("mods.gone"), ""); card_end(); return; }
    const string id = (*m)["id"].str();
    const LocalMod* l = mod_local(id);
    card_begin("head");
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, s = px(w < px(560) ? 96 : 140), x = p.x + s + px(20), tw = w - s - px(20);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    icon_box(dl, p, s, shared_icon(*m, 0), id);
    text_fit(dl, ImVec2(x, p.y + px(2)), U(COL_TEXT), (*m)["name"].str(), F_black, 28, tw);
    ImGui::SetCursorScreenPos(ImVec2(x - px(14), p.y + px(38)));   // (its words under the title's)
    if (btn((TF("mods.by", (*m)["by"].str("?").c_str()) + "##by").c_str(), ICO_USER, B_GHOST, ImVec2(0, 0), true)) go(PG_PROFILE, (*m)["pid"].u());
    { Font f(T_SMALL);
      text_at(dl, ImVec2(x, p.y + px(76)), U(COL_DIM), elide(TF("mods.sounds", (int)(*m)["sounds"].size()) + "  ·  " + mb((*m)["size"].num()) + "  ·  " + TF("mods.downloads", (int)(*m)["downloads"].i()) + "  ·  " + fmt_day(iso_time((*m)["at"].str())), tw)); }
    row_end(ImVec2(p.x, p.y + std::max(s, px(100)) + px(12)), w);
    if (!(*m)["about"].str().empty()) { ImGui::PushTextWrapPos(0); ImGui::TextUnformatted((*m)["about"].str().c_str()); ImGui::PopTextWrapPos(); gap(8); }
    take_button(*m, 0, false);
    if (l) {
        flow(T("mods.remove"));
        if (btn(T("mods.remove"), ICO_TRASH, B_GHOST)) mod_remove(id);
    }
    static char why[200];
    if ((*m)["pid"].u() != account().pid) {
        flow(T("mods.report"));
        if (btn(T("mods.report"), ICO_FLAG, B_GHOST)) why[0] = 0, ImGui::OpenPopup("report");
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(18), px(16)));
    if (ImGui::BeginPopup("report")) {
        title_sub(T("mods.report"), T("mods.report_h"));
        input("##why", why, sizeof why, T("mods.report_why"), px(380));
        gap(6);
        if (btn(T("mods.report_go"), ICO_PAPER_PLANE_TILT, B_INK)) {
            net::call("POST", "/api/app/mods/" + id + "/report", "{\"text\":" + json_quote(why) + "}", [](const net::Res& q) { toast(q.status == 200 ? TK_OK : TK_BAD, T(q.status == 200 ? "mods.reported" : "err.server")); });
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    card_end();
    gap(8);
    set_card("sounds", "mods.replaces", COL_PURPLE);
    sound_rows(*m);
    card_end();
}
void tab_all() {
    if (!account().in) { page_need_account(); return; }
    const net::Res& r = net::get("/api/app/mods", 60);
    if (!r.have()) { page_no_data(r); return; }
    if (route().id) { mod_detail(r.j); return; }
    if (const int64_t n = r.j["waiting"].i()) {   // (an administrator)
        card_begin("wait");
        text_col(COL_ORANGE, "%s", TF("mods.waiting", (int)n).c_str());
        if (btn(T("mods.waiting_go"), ICO_ARROW_SQUARE_OUT, B_INK, ImVec2(0, 0), true)) plat::open_url(I.server + "/admin/mods");
        card_end();
        gap(6);
    }
    const J& all = r.j["mods"];
    static int sort_ = 0;
    const float W = ImGui::GetContentRegionAvail().x, sw = px(300);
    const bool one_line = W > px(700);
    input("##search", g_search, sizeof g_search, T("mods.search"), one_line ? W - sw - px(14) : 0);
    if (one_line) ImGui::SameLine(0, px(14));
    segmented("sort", {T("mods.newest"), T("mods.popular")}, &sort_, one_line ? sw : 0, 40);
    gap(8);
    vector<const J*> v;
    const string q = lower(trim(g_search));
    const SoundSearch by_sound(q);
    for (size_t i = 0; i < all.size(); i++) if (matches(all.at(i), q, by_sound)) v.push_back(&all.at(i));
    if (sort_) std::stable_sort(v.begin(), v.end(), [](const J* a, const J* b) { return (*a)["downloads"].i() > (*b)["downloads"].i(); });
    if (v.empty()) {
        card_begin("none");
        gap(10);
        empty_state(ICO_PUZZLE_PIECE, T(q.empty() ? "mods.all_none" : "mods.not_found"), q.empty() ? T("mods.all_none_h") : "");
        if (q.empty()) {
            const float bw = btn_width(T("mods.tab_make"), true);
            ImGui::SetCursorPosX((ImGui::GetWindowWidth() - bw) / 2);
            if (btn(T("mods.tab_make"), ICO_PLUS, B_INK)) go(PG_MODS, 0, "make");
        }
        gap(10);
        card_end();
        return;
    }
    Grid g(300, 4);
    for (const J* m : v) { g.next(); shared_card(*m, g.w); }
    g.end();
}

// ---------------------------------------------------------------- the game's sounds, to choose some
void page_pick() {
    static char q[64];
    static int kind = S_ALL;
    static bool opened = false;   // (the sounds may be read only later)
    opened |= page_opened();
    const SoundIndex* ix = game_sounds();
    if (!ix) {
        card_begin("none");
        if (game_sounds_none()) empty_state(ICO_WARNING, T("mods.no_game"), "");
        else { const ImVec2 p = ImGui::GetCursorScreenPos(); const float w = ImGui::GetContentRegionAvail().x; spinner(ImGui::GetWindowDrawList(), ImVec2(p.x + w / 2, p.y + px(60)), px(18), theme().a); ImGui::Dummy(ImVec2(w, px(120))); }
        card_end();
        return;
    }
    if (file_given()) { g_sel.clear(); go_back(); return; }
    const bool entry = g_pick_uid && draft_by(g_pick_uid);
    if (!entry) g_pick_uid = 0;
    if (opened) opened = false, kind = sounds_heard().empty() ? S_ALL : S_HEARD;
    label_dim(T("mods.pick_h"), T_BODY);
    gap(4);
    const float W = ImGui::GetContentRegionAvail().x, cw = px(250);
    input("##find", q, sizeof q, T("mods.pick_search"), W - cw - px(12));
    ImGui::SameLine(0, px(12));
    vector<std::pair<string, string>> kinds;
    for (int k = 0; k < S_COUNT; k++) if ((k != S_HEARD || !sounds_heard().empty()) && (k != S_CHOSEN || !g_sel.empty())) kinds.push_back({std::to_string(k), string(kKindIcon[k]) + "  " + T(kKind[k])});
    if (kind == S_CHOSEN && g_sel.empty()) kind = S_ALL;
    string kv = std::to_string(kind);
    if (combo("kind", kinds, kv, cw)) kind = atoi(kv.c_str());
    gap(6);
    static vector<string> v;
    static string was = "?";
    const string now = std::to_string(kind) + "/" + lower(trim(q)) + "/" + std::to_string(ix->all.size()) + "/" + (kind == S_HEARD && !sounds_heard().empty() ? sounds_heard()[0].second : "");
    if (now != was) {
        was = now;
        v.clear();
        const SoundSearch f(trim(q));
        const auto add = [&](const string& n) { if ((v.empty() || v.back() != n) && f(n)) v.push_back(n); };
        if (kind == S_HEARD) for (auto& h : sounds_heard()) { if (ix->find(h.second) >= 0) add(h.second); }
        else for (auto& s : ix->all) if (kind == S_ALL || (kind == S_CHOSEN ? g_sel.count(s.name) > 0 : kind_of(s.name) == kind)) add(s.name);
    }
    const ImVec2 row = ImGui::GetCursorScreenPos();
    { Font f(T_TINY); text_at(ImGui::GetWindowDrawList(), ImVec2(row.x, row.y + px(9)), U(COL_DIM), elide(TF("mods.pick_n", (int)v.size()), W - px(190))); }
    if (v.size() > 1 && v.size() <= (size_t)ModPack::kMaxSounds) {
        const bool all = std::all_of(v.begin(), v.end(), [](auto& n) { return g_sel.count(n) > 0; });
        const char* t = T(all ? "mods.pick_none" : "mods.pick_all");
        ImGui::SetCursorScreenPos(ImVec2(row.x + W - btn_width(t, true, true), row.y));
        if (btn(t, all ? ICO_X : ICO_CHECK, B_GHOST, ImVec2(0, 0), true)) for (auto& n : v) { if (all) g_sel.erase(n); else g_sel.insert(n); }
    }
    row_end(ImVec2(row.x, row.y + px(38)), W);
    const float seen = ImGui::GetWindowDrawList()->GetClipRectMax().y;
    card_begin("list");
    if (v.empty()) empty_state(ICO_MAGNIFYING_GLASS, T("mods.not_found"), "");
    const float rh = px(52), w = ImGui::GetContentRegionAvail().x;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    // (up to 3,800 rows: only those in sight are drawn)
    const float top = ImGui::GetWindowDrawList()->GetClipRectMin().y, bottom = ImGui::GetWindowDrawList()->GetClipRectMax().y;
    const int i0 = std::max(0, (int)((top - at.y) / rh)), i1 = std::min((int)v.size(), (int)((bottom - at.y) / rh) + 2);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool many = entry || !g_sel.empty();   // (then the bar below has the button)
    const float bw = many ? 0 : btn_width(T("mods.replace"), true, true);
    for (int i = i0; i < i1; i++) {
        const string& n = v[(size_t)i];
        const SndInfo* s = game_sound(n);
        if (!s) continue;
        ImGui::PushID(n.c_str());
        const ImVec2 p(at.x, at.y + rh * (float)i);
        if (i) dl->AddLine(p, ImVec2(p.x + w, p.y), U(COL_LINE), px(1));
        const float tx = p.x + px(88), tw = w - bw - px(104);
        bool on = g_sel.count(n) > 0;
        ImGui::SetCursorScreenPos(ImVec2(p.x + px(2), p.y + px(11)));
        bool flip = check("##on", &on);
        ImGui::SetCursorScreenPos(ImVec2(tx, p.y + px(2)));
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        flip |= ImGui::InvisibleButton("row", ImVec2(std::max(px(20), tw), rh - px(4)));
        ImGui::PopItemFlag();
        if (flip) { if (!g_sel.erase(n)) g_sel.insert(n); }
        ImGui::SetCursorScreenPos(ImVec2(p.x + px(40), p.y + px(8)));
        if (play_btn("play", "game:" + n, 36)) play_game_sound(n);
        if (!many) {
            const bool has = draft_sound(n) != nullptr;
            ImGui::SetCursorScreenPos(ImVec2(p.x + w - bw, p.y + px(9)));
            if (btn(T("mods.replace"), has ? ICO_CHECK : ICO_PLUS, has ? B_GHOST : B_SOFT, ImVec2(bw, 0), true)) { g_give_uid = 0, g_give_names = {n}; if (draft_sound(n) || draft_count() < ModPack::kMaxSounds) ask_file(); else toast(TK_BAD, TF("mods.err_most", (int)ModPack::kMaxSounds)); }
        }
        { Font f(F_bold, 16.5f); text_at(dl, ImVec2(tx, p.y + px(7)), U(COL_TEXT), elide(sound_title(n), tw)); }
        Font f(T_TINY);
        string sub = n + "  ·  " + T(kKind[kind_of(n)]) + "  ·  " + secs(s->rate ? (double)s->end / s->rate : 0);
        if (s->loop) sub += string("  ·  ") + T("mods.loops");
        text_at(dl, ImVec2(tx, p.y + px(29)), U(COL_DIM), elide(sub, tw));
        ImGui::PopID();
    }
    row_end(ImVec2(at.x, at.y + rh * (float)v.size()), w);
    card_end();
    if (!many) return;
    // what is chosen: under the list, or over its end while it goes on below
    gap(6);
    const ImVec2 end = ImGui::GetCursorScreenPos();
    const float bh = px(66);
    ImGui::SetCursorScreenPos(ImVec2(end.x, std::min(end.y, seen - bh - px(4))));
    card_begin("bar", W, bh, 3);
    {
        ImDrawList* d = ImGui::GetWindowDrawList();
        const ImVec2 a = ImGui::GetWindowPos(), b(a.x + W, a.y + bh);
        d->AddRectFilled(a, b, U(COL_CARD2, 1), px(20));
        d->AddRect(a, b, U(theme().a, 0.55f), px(20), px(1.4f), 0);
        const string go_on = T(entry ? "mods.pick_done" : "mods.replace_all");
        const float gw = btn_width(go_on.c_str(), true, true), cl = entry ? 0 : px(40), y = a.y + (bh - px(34)) / 2;
        { Font f(F_bold, 16.5f); text_at(d, ImVec2(a.x + px(20), a.y + px(24)), U(COL_TEXT), elide(TF("mods.chosen", (int)g_sel.size()), W - gw - cl - px(50))); }
        if (!entry) { ImGui::SetCursorScreenPos(ImVec2(b.x - px(16) - gw - cl, y)); if (icon_btn("clear", ICO_X, T("mods.pick_none"), 34)) g_sel.clear(); }
        ImGui::SetCursorScreenPos(ImVec2(b.x - px(16) - gw, y));
        ImGui::BeginDisabled(g_sel.empty());
        if (btn(go_on.c_str(), entry ? ICO_CHECK : ICO_FOLDER_OPEN, B_INK, ImVec2(gw, 0), true) && pick_fits()) {
            if (entry) pick_apply(), go_back();
            else g_give_uid = 0, g_give_names.assign(g_sel.begin(), g_sel.end()), ask_file();
        }
        ImGui::EndDisabled();
    }
    card_end();
    row_end(ImVec2(end.x, end.y + bh + px(4)), W);
}

// ---------------------------------------------------------------- tab 3: making one
void draft_row(DraftSound& s, int* gone, int i) {
    ImGui::PushID((int)s.uid);
    const string first = s.to[0].name, key = "draft:" + std::to_string(s.uid);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const bool wide = w > px(640);
    const float h = px(wide ? 76 : 122) + (s.loops ? px(s.exact ? 84 : 42) : 0);
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), U(white(0.05f)), px(16));
    ImGui::SetCursorScreenPos(ImVec2(p.x + px(12), p.y + px(17)));
    ImGui::BeginDisabled(s.busy || !s.pcm);
    if (play_btn("play", key, 42)) sound_play(key, s.pcm, full_gain(s, s.to[0]));
    ImGui::EndDisabled();
    float x = p.x + w - px(10);
    const auto small_btn = [&](const char* id, const char* icon, const char* t) { x -= px(36); ImGui::SetCursorScreenPos(ImVec2(x, p.y + px(21))); return icon_btn(id, icon, t, 34, false); };
    if (small_btn("rm", ICO_TRASH, T("mods.sound_rm"))) *gone = i;
    if (small_btn("file", ICO_FOLDER_OPEN, T("mods.other_file"))) g_give_uid = s.uid, ask_file();
    ImGui::BeginDisabled(s.busy);
    if (small_btn("more", ICO_PLUS, T("mods.more_sounds"))) open_pick(s.uid);
    ImGui::EndDisabled();
    const bool orig = sound_is("game:" + first);
    if (small_btn("orig", orig ? ICO_STOP : ICO_GAME_CONTROLLER, T("mods.original_h"))) { if (orig) sound_stop(); else play_game_sound(first); }
    const float vw = px(210), vx = wide ? x - px(12) - vw : p.x + px(66);
    const float tx = p.x + px(66), tw = (wide ? vx - px(16) : x - px(10)) - tx;
    const string more = s.to.size() > 1 ? "+" + std::to_string(s.to.size() - 1) : "";
    { Font f(F_bold, 17); const float nw = more.empty() ? 0 : ImGui::CalcTextSize(more.c_str()).x + px(8); text_at(dl, ImVec2(tx, p.y + px(16)), U(COL_TEXT), elide(sound_title(first), tw - nw)); if (nw > 0) text_at(dl, ImVec2(tx + std::min(ImGui::CalcTextSize(sound_title(first).c_str()).x, tw - nw) + px(8), p.y + px(16)), U(theme().a), more); }
    string names;
    for (size_t k = 0; k < s.to.size() && k < 12; k++) names += (k ? ", " : "") + s.to[k].name;
    { Font f(T_SMALL); text_at(dl, ImVec2(tx, p.y + px(39)), U(COL_DIM), elide(s.busy ? string(T("mods.reading")) : (s.from.empty() ? "" : s.from + "  ·  ") + secs(s.len()) + "  ·  " + names, tw)); }
    ImGui::SetCursorScreenPos(ImVec2(vx, p.y + px(wide ? 22 : 74)));
    float v = s.vol * 100;
    icon_at(dl, ImVec2(vx + px(8), p.y + px(wide ? 38 : 90)), 17, U(COL_DIM), ICO_SPEAKER_HIGH);
    ImGui::SetCursorScreenPos(ImVec2(vx + px(24), p.y + px(wide ? 22 : 74)));
    if (slider("##vol", &v, 0, 200, "%.0f %%", vw - px(24))) s.vol = v / 100, g_d.changed = true;
    tip(T("mods.volume_h"));
    if (s.loops) {
        float y = p.y + px(wide ? 72 : 118);
        ImGui::SetCursorScreenPos(ImVec2(tx, y));
        if (check(T("mods.loop_exact"), &s.exact)) { g_d.changed = true; if (s.exact && s.b <= s.a) s.a = 0, s.b = s.len(); }
        tip(T("mods.loop_h"));
        if (s.exact) {
            y += px(38);
            const float half = (w - px(66) - px(12)) / 2 - px(8), len = std::max(0.1f, s.len());
            char fmt[] = "%.2f s";
            for (int k = 0; k < 2; k++) {
                float& t = k ? s.b : s.a;
                Font f(T_SMALL);
                const string n = T(k ? "mods.loop_to" : "mods.loop_from");
                const float nw = ImGui::CalcTextSize(n.c_str()).x, x0 = tx + (half + px(16)) * (float)k;
                text_at(dl, ImVec2(x0, y + px(8)), U(COL_DIM), n);
                ImGui::SetCursorScreenPos(ImVec2(x0 + nw + px(10), y));
                ImGui::PushID(k);
                if (slider("##l", &t, 0, len, fmt, half - nw - px(10))) { g_d.changed = true; if (k) s.b = std::max(s.b, s.a + 0.05f); else s.a = std::min(s.a, s.b - 0.05f); s.a = std::max(0.f, s.a); }
                ImGui::PopID();
            }
        }
    }
    row_end(ImVec2(p.x, p.y + h + px(8)), w);
    ImGui::PopID();
}
void sent_card() {   // what became of those I sent
    if (!account().in) return;
    const net::Res& r = net::get("/api/app/mods", 60);
    const J& mine = r.j["mine"];
    if (!mine.size()) return;
    gap(8);
    set_card("sent", "mods.sent_t", COL_CYAN);
    for (size_t i = 0; i < mine.size(); i++) {
        const J& m = mine.at(i);
        const string id = m["id"].str(), st = m["state"].str(), name = m["name"].str();
        ImGui::PushID(id.c_str());
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (i) dl->AddLine(p, ImVec2(p.x + w, p.y), U(COL_LINE), px(1));
        const ImVec4 c = st == "live" ? COL_OK : st == "wait" ? COL_ORANGE : COL_BAD;
        icon_at(dl, ImVec2(p.x + px(14), p.y + px(29)), 24, U(c), st == "live" ? ICO_CHECK_CIRCLE : st == "wait" ? ICO_HOURGLASS_MEDIUM : ICO_X_CIRCLE);
        ImGui::SetCursorScreenPos(ImVec2(p.x + w - px(34), p.y + px(12)));
        if (icon_btn("rm", ICO_TRASH, T("mods.withdraw"), 34))
            confirm(TF("mods.withdraw_q", name.c_str()), [id] { net::call("DELETE", "/api/app/mods/" + id, "", [](const net::Res& q) { toast(q.status == 200 ? TK_OK : TK_BAD, T(q.status == 200 ? "mods.withdrawn" : "err.server")); net::refresh("/api/app/mods"); }); });
        const float tw = w - px(90);
        { Font f(F_bold, 17); text_at(dl, ImVec2(p.x + px(38), p.y + px(9)), U(COL_TEXT), elide(name, tw)); }
        string sub = st == "live" ? TF("mods.st_live", (int)m["downloads"].i()) : st == "wait" ? string(T("mods.st_wait")) : m["why"].str().empty() ? string(T("mods.st_no")) : TF("mods.st_no_why", m["why"].str().c_str());
        { Font f(T_SMALL); text_at(dl, ImVec2(p.x + px(38), p.y + px(32)), U(c), elide(sub, tw)); }
        row_end(ImVec2(p.x, p.y + px(58)), w);
        ImGui::PopID();
    }
    card_end();
}
void tab_make() {
    if (!C.on("mods_creator")) C.set("mods_creator", "1");   // (the game writes down the sounds it plays from now on: game.cpp)
    game_sounds();
    file_given();
    vector<string> got;
    if (picked("mods_picture", got) && !got.empty()) {
        const Bitmap b = bitmap_shrink(bitmap_from_file(got[0]), 256);
        if (b.w > 0) g_d.icon = bitmap_png(b), g_d.icon_n = (int)++g_turn, g_d.changed = true;
        else toast(TK_BAD, T("mods.err_picture"));
    }
    label_dim(T("mods.make_h"), T_BODY);
    gap(4);
    set_card("what", "mods.what", COL_PURPLE);
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x, s = px(116);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (ImGui::InvisibleButton("pic", ImVec2(s, s), ImGuiButtonFlags_EnableNav)) pick_file("mods_picture", T("mods.pictures"), "png;jpg;jpeg", false, plat::home_dir());
        const bool hv = ImGui::IsItemHovered();
        tip(T("mods.picture_h"));
        SDL_Texture* t = nullptr;
        if (!g_d.icon.empty()) { const auto d = g_d.icon; t = tex_get("draft-icon:" + std::to_string(g_d.icon_n), [d] { return bitmap_from_memory(d.data(), d.size()); }); }
        if (t) icon_box(dl, p, s, t, "");
        else {
            dl->AddRectFilled(p, ImVec2(p.x + s, p.y + s), U(white(hv ? 0.11f : 0.06f)), px(24));
            icon_at(dl, ImVec2(p.x + s / 2, p.y + s / 2 - px(10)), 34, U(COL_DIM), ICO_IMAGE);
            Font f(T_TINY);
            text_center(dl, ImVec2(p.x, p.y + s - px(40)), ImVec2(p.x + s, p.y + s - px(14)), U(COL_DIM), elide(T("mods.picture"), s - px(12)));
        }
        const float x = p.x + s + px(18), tw = w - s - px(18);
        ImGui::SetCursorScreenPos(ImVec2(x, p.y));
        if (input("##name", g_d.name, 61, T("mods.name"), tw)) g_d.changed = true;
        ImGui::SetCursorScreenPos(ImVec2(x, p.y + px(48)));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(14), px(8)));
        if (ImGui::InputTextMultiline("##about", g_d.about, sizeof g_d.about, ImVec2(tw, s - px(48)), ImGuiInputTextFlags_WordWrap)) g_d.changed = true;
        ImGui::PopStyleVar();
        if (!g_d.about[0] && !ImGui::IsItemActive()) { Font f(T_BODY); text_at(dl, ImVec2(x + px(14), p.y + px(56)), U(COL_DIM, 0.8f), elide(T("mods.about"), tw - px(28))); }
        dl->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), U(white(0.09f)), px(12), px(1.2f), 0);
        row_end(ImVec2(p.x, p.y + s + px(4)), w);
    }
    card_end();
    gap(8);
    set_card("sounds", "mods.sounds_t", COL_PINK);
    if (g_d.s.empty()) label_dim(T("mods.sounds_none"), T_BODY), gap(4);
    int gone = -1, i = 0;
    for (auto& s : g_d.s) {
        if (s.kept || std::any_of(s.to.begin(), s.to.end(), [](auto& t) { return !t.measured; })) measure(s.uid);
        draft_row(s, &gone, i++);
    }
    if (gone >= 0) { sound_stop(); g_d.s.erase(g_d.s.begin() + gone); g_d.changed = true; }
    if (btn(T("mods.add_sound"), ICO_PLUS, g_d.s.empty() ? B_INK : B_SOFT)) open_pick(0);
    card_end();
    gap(8);
    card_begin("end");
    const size_t size = draft_size();
    const bool busy = std::any_of(g_d.s.begin(), g_d.s.end(), [](auto& s) { return s.busy || s.measuring; }), big = size > 30u << 20;
    int letters = 0;
    for (char c : trim(g_d.name)) letters += ((unsigned char)c & 0xc0) != 0x80;
    const bool ready = !busy && letters >= 3 && !g_d.s.empty();
    string say = letters < 3 ? T("mods.need_name") : g_d.s.empty() ? T("mods.need_sound") : big ? T("mods.err_big") : TF("mods.total", mb((double)size).c_str());
    label_dim(say);
    ImGui::BeginDisabled(!ready || size > (size_t)ModPack::kMaxFile);
    if (btn(T("mods.save"), ICO_CHECK, B_INK) && draft_save()) toast(TK_OK, T("mods.saved"));
    ImGui::EndDisabled();
    flow(T(g_sending ? "mods.sending" : "mods.send"));
    ImGui::BeginDisabled(!ready || big || g_sending);
    if (btn(T(g_sending ? "mods.sending" : "mods.send"), ICO_PAPER_PLANE_TILT, B_SECOND) && draft_save()) ask_send(g_d.id);
    ImGui::EndDisabled();
    if (g_d.s.size() || g_d.name[0]) {
        flow(T("mods.new"));
        if (btn(T("mods.new"), ICO_BROOM, B_GHOST)) { if (g_d.changed) confirm(T("mods.new_q"), draft_clear); else draft_clear(); }
    }
    card_end();
    sent_card();
}
void shot_draft() {   // (the tests' pictures: a draft with two sounds)
    const char* e = getenv("INKSPLASH_SHOT_MODS");
    if (g_shot_page < 0 || !e || !g_d.s.empty()) return;
    snprintf(g_d.name, sizeof g_d.name, "Lobby jazz");
    snprintf(g_d.about, sizeof g_d.about, "Une version jazz du lobby, enregistrée à la maison.");
    for (string f = e; !f.empty();) {   // NAME=FILE,NAME+NAME=FILE
        const string one = f.substr(0, f.find(','));
        f = one.size() < f.size() ? f.substr(one.size() + 1) : "";
        vector<string> names;
        for (string n = one.substr(0, one.find('=')); !n.empty();) { const size_t k = n.find('+'); names.push_back(n.substr(0, k)); n = k == string::npos ? "" : n.substr(k + 1); }
        give_new(names, one.substr(one.find('=') + 1));
    }
}
}  // namespace

void mods_import(const string& file) { go(PG_MODS); import_file(file); }
void mods_leave() { sound_stop(); }
void page_mods() {
    const string tab = route().tab;
    if (page_opened()) shot_draft();
    if (tab == "pick") { page_pick(); return; }
    if (!route().id) {
        int sel = tab == "all" ? 1 : tab == "make" ? 2 : 0;
        const int was = sel;
        const bool icons = ImGui::GetContentRegionAvail().x < px(620);
        const auto name = [&](const char* icon, const char* t) { return icons ? string(T(t)) : string(icon) + "  " + T(t); };
        segmented("tab", {name(ICO_PUZZLE_PIECE, "mods.tab_mine"), name(ICO_GLOBE, "mods.tab_all"), name(ICO_PENCIL, "mods.tab_make")}, &sel, 0, 46);
        if (sel != was) go(PG_MODS, 0, sel == 1 ? "all" : sel == 2 ? "make" : "");
        gap(6);
    }
    if (tab == "all") tab_all();
    else if (tab == "make") tab_make();
    else tab_mine();
}
