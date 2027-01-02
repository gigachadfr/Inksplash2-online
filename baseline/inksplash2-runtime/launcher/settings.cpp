// The Settings page: categories on the left, their options on the right. The values are the game's environment variables
// (launcher.ini), the graphics ones the game's own file (recomp_settings.ini, also written by the game's menu: + and -
// together or Shift+Tab; what it changed of the others moves to launcher.ini), and the launcher's own options.
#include "shell.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace {
// ---------------------------------------------------------------- the options
enum Kind { K_CHOICE, K_TOGGLE, K_SLIDER };
struct Opt { const char *val, *name; };
struct Setting {           // (label, help and option names: i18n.txt keys, or literals)
    const char* key;       // environment variable, or a launcher option
    const char *label, *help;
    Kind kind;
    const char* def;
    vector<Opt> opts;      // K_CHOICE
    float mn = 0, mx = 1;  // K_SLIDER
    const char* fmt = "%.2f";
    float shown = 1;       // (slider: value × shown is displayed)
    bool gfx = false;      // in recomp_settings.ini
    bool env = true;       // false: a launcher option
};
const vector<Setting>& settings() {
    static const vector<Setting> v = {
        // graphics: the in-game menu's list (runtime/hle_menu.cpp rows), same file and values
        {"INKSPLASH_RES_SCALE", "s.res", "s.res_h", K_CHOICE, "1",
         {{"0.35", "35 %"}, {"0.5", "50 %"}, {"0.67", "67 %"}, {"0.8", "80 %"}, {"0.9", "90 %"}, {"1", "o.native"}, {"1.5", "150 %"}, {"2", "200 %"}}, 0, 1, "", 1, true},
        {"INKSPLASH_UPSCALE", "s.upscale", "s.upscale_h", K_CHOICE, "", {{"", "o.bilinear"}, {"fsr", "FSR 1"}}, 0, 1, "", 1, true},
        {"INKSPLASH_SHARPEN", "s.sharpen", "", K_CHOICE, "", {{"", "o.off"}, {"1", "o.low"}, {"0.5", "o.medium"}, {"0.2", "o.high"}}, 0, 1, "", 1, true},
        {"INKSPLASH_POTATO", "s.potato", "s.potato_h", K_TOGGLE, "0", {}, 0, 1, "", 1, true},
        {"INKSPLASH_FULLSCREEN", "s.fullscreen", "", K_TOGGLE, "1"},
        {"INKSPLASH_FPS_OVERLAY", "s.fps_overlay", "", K_TOGGLE, "0"},
        {"INKSPLASH_REDRAW", "s.redraw", "s.redraw_h", K_CHOICE, "", {{"30", "30 fps"}, {"", "o.fps_normal"}, {"60", "60 fps"}, {"120", "120 fps"}, {"auto", "o.screen_rate"}}},
        {"INKSPLASH_LANG", "s.game_lang", "s.game_lang_h", K_CHOICE, "",   // ("": the launcher's, i18n.cpp)
         {{"", "o.lang_auto"}, {"ja", "日本語"}, {"en-US", "English (US)"}, {"en-GB", "English (UK)"}, {"fr", "Français"}, {"fr-CA", "Français (Canada)"},
          {"de", "Deutsch"}, {"it", "Italiano"}, {"es", "Español (España)"}, {"es-419", "Español (Latinoamérica)"}, {"nl", "Nederlands"}, {"ru", "Русский"}}},
        // controls (shown by controls.cpp)
        {"INKSPLASH_PAD_NAME", "s.pad", "s.pad_h", K_CHOICE, ""},
        {"INKSPLASH_GYRO", "s.enable", "s.gyro_h", K_TOGGLE, "1"},
        {"INKSPLASH_STICK_GYRO", "s.enable", "s.stick_gyro_h", K_TOGGLE, "1"},
        {"INKSPLASH_STICK_GYRO_SPEED", "s.stick_speed", "", K_SLIDER, "0.35", {}, 0.1f, 1.5f},
        {"INKSPLASH_STICK_GYRO_INVERT", "s.stick_invert", "", K_TOGGLE, "0"},
        {"INKSPLASH_DEADZONE_L", "s.dead_l", "", K_SLIDER, "-0.01", {}, -0.01f, 0.5f, "%.0f %%", 100},   // (below 0: the pad's own; controls.cpp dead_zones)
        {"INKSPLASH_DEADZONE_R", "s.dead_r", "", K_SLIDER, "-0.01", {}, -0.01f, 0.5f, "%.0f %%", 100},
        {"INKSPLASH_RUMBLE", "s.rumble_power", "s.rumble_h", K_SLIDER, "1", {}, 0.f, 4.f, "%.0f %%", 100},
        {"INKSPLASH_DS_HAPTICS", "s.haptics", "", K_TOGGLE, "0"},
        {"INKSPLASH_KBM", "s.kbm", "s.kbm_h", K_TOGGLE, "0"},
        {"INKSPLASH_MOUSE_SENS", "s.mouse_sens", "", K_SLIDER, "2", {}, 0.5f, 6.f, "%.1f"},
        {"INKSPLASH_VOLUME", "s.volume", "", K_SLIDER, "1", {}, 0.f, 2.f, "%.0f %%", 100},
        {"INKSPLASH_RPC", "s.rpc", "s.rpc_h", K_TOGGLE, "1"},
        {"INKSPLASH_TOWN", "s.town", "s.town_h", K_TOGGLE, "1"},
        {"INKSPLASH_CHAT", "s.chat", "s.chat_h", K_CHOICE, "2", {{"2", "o.chat_gifs"}, {"1", "o.chat_text"}, {"0", "o.off"}}},
        {"INKSPLASH_OVERLAYS", "s.overlays", "s.overlays_h", K_TOGGLE, "0"},
        // the launcher
        {"online", "home.play_online", "home.online_sub", K_TOGGLE, "1", {}, 0, 1, "", 1, false, false},
        {"hide_on_play", "s.hide", "s.hide_h", K_TOGGLE, "1", {}, 0, 1, "", 1, false, false},
        {"check_updates", "s.check_upd", "s.check_upd_h", K_TOGGLE, "1", {}, 0, 1, "", 1, false, false},
        {"auto_update", "s.auto_upd", "s.auto_upd_h", K_TOGGLE, "0", {}, 0, 1, "", 1, false, false},
        {"tray", "s.tray", "s.tray_h", K_TOGGLE, "1", {}, 0, 1, "", 1, false, false},
        {"close", "s.close", "", K_CHOICE, "", {{"", "o.close_ask"}, {"stay", "o.close_stay"}, {"quit", "o.close_quit"}}, 0, 1, "", 1, false, false},
        {"reduce_motion", "s.motion", "s.motion_h", K_TOGGLE, "0", {}, 0, 1, "", 1, false, false},
        {"fest_colours", "s.fest_colours", "s.fest_colours_h", K_TOGGLE, "1", {}, 0, 1, "", 1, false, false},
        {"desktop_notes", "s.desk_notes", "s.desk_notes_h", K_TOGGLE, "1", {}, 0, 1, "", 1, false, false},
    };
    return v;
}
const Setting& find(const char* key) {
    for (auto& s : settings())
        if (!strcmp(s.key, key)) return s;
    return settings()[0];
}

// recomp_settings.ini (the game's file: state folder, next to userdata/)
std::map<string, string> g_gfx;
bool g_gfx_dirty = false;
fs::file_time_type g_gfx_time;
string gfx_path() { return state("recomp_settings.ini"); }
void gfx_load() {
    g_gfx.clear();
    std::error_code ec;
    g_gfx_time = fs::last_write_time(u8path(gfx_path()), ec);
    std::ifstream f(u8path(gfx_path()));
    string l;
    while (std::getline(f, l)) {
        l = trim(l);
        size_t eq = l.find('=');
        if (l.empty() || l[0] == '#' || eq == string::npos) continue;
        g_gfx[l.substr(0, eq)] = l.substr(eq + 1);
    }
    // the others, changed in the game's menu: launcher.ini's. (The file wins when the game starts: out of it once the game has closed.)
    for (auto& s : settings()) {
        auto it = s.gfx || !s.env ? g_gfx.end() : g_gfx.find(s.key);
        if (it == g_gfx.end()) continue;
        if (C.get(s.key, s.def) != it->second) C.set(s.key, it->second);
        if (G.running || G.starting) continue;
        g_gfx.erase(it);
        g_gfx_dirty = true;
    }
}
void gfx_save() {
    if (!g_gfx_dirty) return;
    string o = "# Inksplash2: graphics settings, and what the game's menu changed (+ and - together, or Shift+Tab). Read when the game starts.\n";
    for (auto& s : settings())
        if (s.gfx) g_gfx.emplace(s.key, s.def);
    for (auto& kv : g_gfx) o += kv.first + "=" + kv.second + "\n";   // (the game's own keys too)
    write_file(gfx_path(), o);
    std::error_code ec;
    g_gfx_time = fs::last_write_time(u8path(gfx_path()), ec);
    g_gfx_dirty = false;
}
string sval(const Setting& s) {
    if (s.gfx) {
        auto it = g_gfx.find(s.key);
        return it == g_gfx.end() ? s.def : it->second;
    }
    return C.get(s.key, s.def);
}
void sset(const Setting& s, const string& v) {
    if (!s.gfx) {
        C.set(s.key, v);
        if (auto it = g_gfx.find(s.key); it != g_gfx.end()) it->second = v, g_gfx_dirty = true;   // (while the game runs)
        return;
    }
    if (sval(s) == v) return;
    g_gfx[s.key] = v;
    g_gfx_dirty = true;
}
}  // namespace

// ---------------------------------------------------------------- rows (also used by controls.cpp)
static bool g_first_row = true;
void set_card(const char* id, const char* title, const ImVec4& c) {
    card_begin(id);
    if (title) sticker(T(title), c);
    g_first_row = true;
}
// a line of settings: its name and explanation, the control on the right (under them when there is no room)
void set_row(const string& label, const string& help, float cw, const std::function<void(float)>& control, float ch) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float W = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    if (!g_first_row) dl->AddLine(ImVec2(p.x, p.y), ImVec2(p.x + W, p.y), U(COL_LINE), px(1));
    g_first_row = false;
    bool under = cw > px(150) && W < cw + px(210);
    float lw = under ? W : W - cw - px(24), y = p.y + px(9);
    ImVec2 ls, hs(0, 0);
    { Font f(T_BODY); ls = ImGui::CalcTextSize(label.c_str(), nullptr, false, lw); }
    if (!help.empty()) { Font f(T_SMALL); hs = ImGui::CalcTextSize(help.c_str(), nullptr, false, lw); hs.y += px(3); }
    float th = ls.y + hs.y, h = under ? th + px(8) + px(ch) : std::max(th, px(ch)), ty = under ? y : y + (h - th) / 2;
    { Font f(T_BODY); dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(p.x, ty), U(COL_TEXT), label.c_str(), nullptr, lw); }
    if (!help.empty()) { Font f(T_SMALL); dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(p.x, ty + ls.y + px(3)), U(COL_DIM), help.c_str(), nullptr, lw); }
    float w = under ? W : cw;
    ImGui::SetCursorScreenPos(under ? ImVec2(p.x, y + th + px(8)) : ImVec2(p.x + W - cw, y + (h - px(ch)) / 2));
    ImGui::PushID(label.c_str());
    control(w);
    ImGui::PopID();
    row_end(ImVec2(p.x, y + h + px(9)), W);
}
bool set_toggle(const string& label, const string& help, bool* v) {
    bool r = false;
    set_row(label, help, px(50), [&](float) { r = toggle("##t", v); }, 28);
    return r;
}
string setting_get(const char* key) { return sval(find(key)); }
void setting_set(const char* key, const string& v) { sset(find(key), v); }
void setting_row(const char* key) {
    const Setting& s = find(key);
    string v = sval(s), help = *s.help ? T(s.help) : "";
    if (s.kind == K_TOGGLE) {
        bool b = v == "1";
        if (set_toggle(T(s.label), help, &b)) sset(s, b ? "1" : "0");
        return;
    }
    set_row(T(s.label), help, px(290), [&](float w) {
        if (s.kind == K_SLIDER) {
            float f = (float)atof(v.c_str()) * s.shown;
            if (slider("##v", &f, s.mn * s.shown, s.mx * s.shown, s.fmt, w)) {
                char b[32];
                snprintf(b, sizeof b, "%.2f", f / s.shown);
                sset(s, b);
            }
        } else {
            vector<std::pair<string, string>> it;
            for (auto& o : s.opts) it.push_back({o.val, T(o.name)});
            if (combo("##v", it, v, w)) sset(s, v);
        }
    }, s.kind == K_SLIDER ? 32 : 40);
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
    for (const char* k : {"INKSPLASH_KEYS", "INKSPLASH_PAD_KEYS"})
        if (string v = C.get(k); !v.empty()) env.push_back({k, v});
}
void settings_init() { gfx_load(); }
void settings_save() { gfx_save(); }
void settings_frame() {   // the game closed, or its menu changed something: read again
    static bool was = false;
    static double look = 0;
    bool busy = G.running || G.starting, ended = was && !busy;
    was = busy;
    if (!ended && anim::now() - look < 2) return;
    look = anim::now();
    std::error_code ec;
    auto t = fs::last_write_time(u8path(gfx_path()), ec);
    if (!g_gfx_dirty && !ec && (ended || t != g_gfx_time)) gfx_load();
}

// ---------------------------------------------------------------- the graphics card, from the game's last log
string log_value(const char* mark) {
    for (const char* n : {"splat2.log", "splat2.prev.log"}) {
        string t = read_file(state(n), 1 << 20);
        size_t p = t.find(mark);
        if (p == string::npos) continue;
        p += strlen(mark);
        return trim(t.substr(p, t.find('\n', p) - p));
    }
    return "";
}
string gpu_name() {
    static string g;
    static double at = -100;
    if (anim::now() - at > 20) {
        at = anim::now();
        g = log_value("[vk] using ");
        if (size_t c = g.find(" ("); c != string::npos && c > 6) g = g.substr(0, c);
    }
    return g;
}

namespace {
// ---------------------------------------------------------------- categories
struct Preset { const char *id, *res, *up, *sharp, *potato; };
const Preset kPresets[] = {{"potato", "0.5", "", "", "1"}, {"perf", "0.67", "fsr", "0.5", "0"}, {"balanced", "1", "", "", "0"}, {"quality", "1.5", "", "", "0"}};
constexpr int kPresetN = 4;
int preset_now() {
    for (int i = 0; i < kPresetN; i++)
        if (setting_get("INKSPLASH_POTATO") == kPresets[i].potato && setting_get("INKSPLASH_RES_SCALE") == kPresets[i].res && setting_get("INKSPLASH_UPSCALE") == kPresets[i].up && setting_get("INKSPLASH_SHARPEN") == kPresets[i].sharp) return i;
    return -1;
}
int preset_for(const string& gpu) {   // a rough guess from the card's name
    string g = lower(gpu);
    auto has = [&](const char* s) { return g.find(s) != string::npos; };
    if (g.empty()) return -1;
    if ((has("hd graphics") && !has("770")) || has("gt 7") || has("mx1") || has("mx2") || has("940m") || has("920m") || has("930m")) return 0;
    if (has("intel") && !has("arc")) return 1;
    if (has("radeon graphics") || has("radeon(tm) graphics") || has("vega") || has("mx3") || has("mx4") || has("gt 10") || has("gtx 9") || has("vangogh") || has("custom gpu")) return 1;
    if (has("rtx 306") || has("rtx 307") || has("rtx 308") || has("rtx 309") || has("rtx 4") || has("rtx 5") || has("rx 67") || has("rx 68") || has("rx 69") || has("rx 7") || has("rx 9")) return 3;
    return 2;
}
void preset_card(int i, float w, float ph, bool on, bool best) {
    ImVec2 p = ImGui::GetCursorScreenPos(), s(w, ph);
    ImGui::PushID(i);
    if (ImGui::InvisibleButton("##p", s, ImGuiButtonFlags_EnableNav)) {
        // (potato: 30 pictures per second too; leaving it: the game's own rate again)
        if (*kPresets[i].potato == '1') setting_set("INKSPLASH_REDRAW", "30");
        else if (setting_get("INKSPLASH_POTATO") == "1" && setting_get("INKSPLASH_REDRAW") == "30") setting_set("INKSPLASH_REDRAW", "");
        setting_set("INKSPLASH_POTATO", kPresets[i].potato);
        setting_set("INKSPLASH_RES_SCALE", kPresets[i].res);
        setting_set("INKSPLASH_UPSCALE", kPresets[i].up);
        setting_set("INKSPLASH_SHARPEN", kPresets[i].sharp);
    }
    ImGuiID id = ImGui::GetItemID();
    float h = anim::to(id, ImGui::IsItemHovered() ? 1.f : 0.f), o = anim::to(id + 1, on ? 1.f : 0.f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 e(p.x + s.x, p.y + s.y);
    dl->AddRectFilled(p, e, U(ImVec4(1, 1, 1, 0.05f + 0.05f * h)), px(16));
    if (o > 0.01f) {
        grad_rect(dl, p, e, alpha(theme().a, 0.22f * o), alpha(theme().b, 0.22f * o), px(16));
        dl->AddRect(p, e, U(theme().a, o), px(16), px(2), 0);
    }
    static const char* icons[] = {ICO_LEAF, ICO_ROCKET_LAUNCH, ICO_GAUGE, ICO_SPARKLE};
    icon_at(dl, ImVec2(p.x + px(30), p.y + px(30)), 28 + 2 * h, U(mix(COL_TEXT, theme().a, o)), icons[i]);
    string k = string("preset.") + kPresets[i].id;
    text_fit(dl, ImVec2(p.x + px(54), p.y + px(19)), U(COL_TEXT), T(k.c_str()), F_bold, 19, w - px(62));
    { Font f(T_TINY); dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(p.x + px(16), p.y + px(54)), U(COL_DIM), T((k + "_h").c_str()), nullptr, w - px(30)); }
    if (best) {
        Font f(F_bold, 13);
        const char* t = T("preset.advised");
        float tw = ImGui::CalcTextSize(t).x;
        ImVec2 q(e.x - tw - px(20), p.y - px(8));
        grad_rect(dl, q, ImVec2(e.x - px(4), q.y + px(20)), theme().a, theme().b, px(10));
        text_at(dl, ImVec2(q.x + px(8), q.y + px(3)), U(over(theme().a)), t);
    }
    ImGui::PopID();
}
void cat_graphics() {
    set_card("g1", "preset.title", theme().a);
    string gpu = gpu_name();
    int now = preset_now(), best = preset_for(gpu);
    if (!gpu.empty()) label_dim(TF("preset.gpu", gpu.c_str()));
    gap(6);
    float all = ImGui::GetContentRegionAvail().x;
    int cols = all > px(720) ? kPresetN : 2;   // (narrower: two lines, the names stay whole)
    float w = (all - px(12) * (float)(cols - 1)) / (float)cols, ph = px(cols == 2 ? 90 : 112);
    { Font f(T_TINY);
      for (auto& q : kPresets) ph = std::max(ph, px(54 + 16) + ImGui::CalcTextSize(T((string("preset.") + q.id + "_h").c_str()), nullptr, false, w - px(30)).y); }
    ImVec2 p = ImGui::GetCursorScreenPos();
    for (int i = 0; i < kPresetN; i++) {
        ImGui::SetCursorScreenPos(ImVec2(p.x + (float)(i % cols) * (w + px(12)), p.y + (float)(i / cols) * (ph + px(12))));
        preset_card(i, w, ph, now == i, best == i);
    }
    card_end();
    set_card("g2", "preset.custom", COL_PURPLE);
    for (const char* k : {"INKSPLASH_RES_SCALE", "INKSPLASH_UPSCALE", "INKSPLASH_SHARPEN", "INKSPLASH_POTATO"}) setting_row(k);
    card_end();
    label_dim(T("set.sub"));
}
void cat_display() {
    set_card("d1", "sec.display", theme().a);
    for (const char* k : {"INKSPLASH_FULLSCREEN", "INKSPLASH_FPS_OVERLAY", "INKSPLASH_REDRAW"}) setting_row(k);
    card_end();
}
void cat_audio() {
    set_card("a1", "sec.audio", theme().a);
    setting_row("INKSPLASH_VOLUME");
    card_end();
    set_card("a2", nullptr, COL_PURPLE);
    setting_row("INKSPLASH_LANG");
    card_end();
}
void cross_card() {
    const net::Res& r = net::get("/api/app/cross", 120);
    set_card("o2", "cross.title", COL_PINK);
    label_dim(T("cross.help"));
    gap(4);
    static const char* const ids[] = {"auto", "on", "off"};
    string mode = r.j["mode"].str("auto");
    int sel = mode == "on" ? 1 : mode == "off" ? 2 : 0;
    ImGui::BeginDisabled(!r.have());
    if (segmented("cross", {T("cross.auto"), T("cross.on"), T("cross.off")}, &sel, std::min(ImGui::GetContentRegionAvail().x / g_scale, 520.f)))
        net::call("POST", "/api/app/cross", string("{\"mode\":\"") + ids[sel] + "\"}", [](const net::Res& a) {
            net::refresh("/api/app/cross");
            if (a.status == 200) toast(TK_OK, T("cross.saved"));
            else toast(TK_BAD, a.error.empty() ? T("err.server") : a.error);
        });
    ImGui::EndDisabled();
    gap(4);
    label_dim(T(sel == 1 ? "cross.on_h" : sel == 2 ? "cross.off_h" : "cross.auto_h"));
    if (string last = r.j["last"].str(); !last.empty()) label_dim(string(T("cross.last")) + " " + T(last == "kbm" ? "cross.kbm" : "cross.pad"));
    label_dim(T("cross.note"), T_TINY);
    card_end();
}
void cloud_card() {
    set_card("o3", "cloud.title", COL_CYAN);
    bool on = C.on("cloud", true);
    CloudState st = cloud_state();
    if (set_toggle(T("cloud.on"), T("cloud.on_h"), &on)) {
        cloud_enable(on);
        if (!on && account().in) confirm(T("cloud.confirm_erase"), [] { cloud_erase(); });
    }
    if (on) {
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        gap(4);
        ImVec2 c(p.x + px(14), p.y + px(20));
        if (st == CL_BUSY) spinner(dl, c, px(9), COL_CYAN);
        else icon_at(dl, c, 25, U(st == CL_OK ? COL_OK : st == CL_CONFLICT || st == CL_ERROR ? COL_BAD : COL_WARN),
                     st == CL_OK ? ICO_CLOUD_CHECK : st == CL_CONFLICT || st == CL_ERROR ? ICO_WARNING_CIRCLE : st == CL_WAITING ? ICO_CLOUD_ARROW_UP : st == CL_OFF || st == CL_SIGNED_OUT ? ICO_CLOUD_SLASH : ICO_CLOUD);
        { Font f(T_BODY); text_at(dl, ImVec2(p.x + px(36), c.y - ImGui::GetFontSize() / 2), U(COL_TEXT), elide(cloud_text(), ImGui::GetContentRegionAvail().x - px(40))); }
        ImGui::Dummy(ImVec2(0, px(28)));
        if (account().in) {
            ImGui::BeginDisabled(st == CL_BUSY || G.running || G.starting);
            if (btn(T("cloud.sync"), ICO_ARROWS_CLOCKWISE)) cloud_sync_now();
            ImGui::EndDisabled();
            static bool open = false;
            flow(T(open ? "cloud.hide" : "cloud.versions"));
            if (btn(T(open ? "cloud.hide" : "cloud.versions"), ICO_CLOCK, B_GHOST)) open = !open;
            if (open) {
                const J& v = cloud_versions();
                if (!v.size()) label_dim(T("cloud.no_versions"));
                for (size_t i = 0; i < v.size(); i++) {
                    const J& x = v.at(i);
                    string id = x["rev"].str();
                    set_row(fmt_when(iso_time(x["at"].str())), TF("cloud.version_h", x["device"].str("?").c_str(), human(x["size"].num()).c_str()), px(130), [&](float w) {
                        ImGui::PushID(id.c_str());
                        ImGui::BeginDisabled(G.running || G.starting);
                        if (i == 0) {   // (in the middle of the buttons' column)
                            float tw; { Font f(F_bold, 15); tw = ImGui::CalcTextSize(T("cloud.current")).x + px(20); }
                            ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + std::max(0.f, (w - tw) / 2), ImGui::GetCursorPosY() + px(6)));
                            tag(T("cloud.current"), COL_OK);
                        }
                        else if (btn(T("cloud.restore"), nullptr, B_SOFT, ImVec2(w, 0), true)) confirm(T("cloud.confirm_restore"), [id] { cloud_restore(id); });
                        ImGui::EndDisabled();
                        ImGui::PopID();
                    }, 34);
                }
            }
        }
    }
    card_end();
}
void cat_online() {
    const Acct& a = account();
    set_card("o0", "tab.account", theme().a);
    if (a.in) {
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        avatar_draw(dl, ImVec2(p.x + px(28), p.y + px(28)), px(26), net::avatar(a.pid, a.avatar), a.name);
        { Font f(T_H3); text_at(dl, ImVec2(p.x + px(68), p.y + px(6)), U(COL_TEXT), a.name.empty() ? T("acc.unknown") : a.name); }
        { Font f(T_SMALL); text_at(dl, ImVec2(p.x + px(68), p.y + px(33)), U(COL_DIM), elide(T("acc.sub"), ImGui::GetContentRegionAvail().x - px(70))); }
        ImGui::Dummy(ImVec2(0, px(60)));
        ImGui::BeginDisabled(G.running || G.starting);
        if (btn(T("acct.add"), ICO_USER_PLUS)) account_add();
        flow(T("acc.sign_out"));
        if (btn(T("acc.sign_out"), ICO_SIGN_OUT, B_GHOST)) confirm(T("acct.confirm_out"), [] { account_sign_out(account().id); });
        ImGui::EndDisabled();
    } else {
        label_dim(T("login.text"));
        ImGui::BeginDisabled(login_running());
        if (btn(T("login.discord"), ICO_DISCORD_LOGO, B_DISCORD)) start_login(false);
        ImGui::EndDisabled();
    }
    card_end();
    if (a.in) cloud_card();
    if (a.in) cross_card();
    set_card("o4", "sec.online", COL_PURPLE);
    for (const char* k : {"online", "INKSPLASH_TOWN", "INKSPLASH_CHAT", "INKSPLASH_RPC", "INKSPLASH_OVERLAYS"}) setting_row(k);
    card_end();
}
void cat_notifications() {
    set_card("n0", "note.title", theme().a);
    setting_row("desktop_notes");
    card_end();
    set_card("n1", "note.which", COL_PURPLE);
    for (auto& t : note_types()) {
        string k = string("note_") + t.type;
        bool on = C.on(k.c_str(), t.def);
        if (set_toggle(T((string("ntype.") + t.type).c_str()), T((string("ntype.") + t.type + "_h").c_str()), &on)) C.set(k, on ? "1" : "0");
    }
    card_end();
}
void cat_launcher() {
    set_card("l0", nullptr, COL_CYAN);
    set_row(T("lang.title"), T("s.ui_lang_h"), px(290), [&](float w) { lang_button(true, w); });
    card_end();
    set_card("l1", "s.look", theme().a);
    set_row(T("s.ink"), "", px(40) * (float)ink_colours().size(), [&](float) {
        string cur = C.get("ink", ink_colours()[0].id);
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        for (size_t i = 0; i < ink_colours().size(); i++) {
            const InkColour& c = ink_colours()[i];
            ImGui::SetCursorScreenPos(ImVec2(p.x + px(40) * (float)i, p.y));
            ImGui::PushID((int)i);
            if (ImGui::InvisibleButton("##c", ImVec2(px(40), px(40)), ImGuiButtonFlags_EnableNav)) C.set("ink", c.id);
            float h = anim::spring(ImGui::GetItemID(), cur == c.id ? 1.f : ImGui::IsItemHovered() ? 0.5f : 0.f), r = px(11.5f) + px(3) * h;
            ImVec2 m(p.x + px(40) * (float)i + px(20), p.y + px(20));
            grad_rect(dl, ImVec2(m.x - r, m.y - r), ImVec2(m.x + r, m.y + r), c.a, c.b, r);
            if (cur == c.id) dl->AddCircle(m, r + px(3), U(COL_TEXT), 40, px(2));
            ImGui::PopID();
        }
    });
    setting_row("fest_colours");
    setting_row("reduce_motion");
    set_row(T("s.zoom"), "", px(290), [&](float w) {
        static float z = -1;   // (applied when the slider is let go: it moves under the mouse otherwise)
        if (z < 0) z = (float)atof(C.get("ui_zoom", "1").c_str()) * 100;
        slider("##z", &z, 70, 160, "%.0f %%", w);
        if (ImGui::IsItemDeactivated()) {
            char b[16];
            snprintf(b, sizeof b, "%.2f", std::round(z / 5) * 5 / 100);
            z = std::round(z / 5) * 5;
            C.set("ui_zoom", b);
        }
    }, 32);
    card_end();
    set_card("l2", "s.behaviour", COL_PURPLE);
    for (const char* k : {"close", "tray", "hide_on_play"}) setting_row(k);
    card_end();
    set_card("l3", "tools.updates", COL_PINK);
    for (const char* k : {"check_updates", "auto_update"}) setting_row(k);
    card_end();
}

// ---- the game's extra options (options.txt, one NAME=value per line)
void options_card() {
    static char buf[8192];
    static bool loaded = false;
    static string msg;
    set_card("i9", "sec.advanced", COL_ORANGE);
    if (!loaded) {
        loaded = true;
        snprintf(buf, sizeof buf, "%s", read_file(state("options.txt"), sizeof buf - 1).c_str());
    }
    label_dim(T("set.args_help"));
    gap(4);
    ImGui::InputTextMultiline("##args", buf, sizeof buf, ImVec2(-1, px(130)), ImGuiInputTextFlags_AllowTabInput);
    if (ImGui::IsItemDeactivatedAfterEdit()) {   // (saved when the field is left)
        string t = buf;
        if (!t.empty() && t.back() != '\n') t += "\n";
        msg = write_file(state("options.txt"), t) ? T("set.args_saved") : T("set.args_fail");
    }
    if (!msg.empty()) label_dim(msg);
    if (btn(T("set.open_options"), ICO_FILE_TEXT)) {
        string p = state("options.txt");
        std::error_code ec;
        if (!fs::exists(u8path(p), ec)) write_file(p, "# Inksplash2: one NAME=value line per option (# = comment)\n");
        plat::open_path(p);
    }
    flow(T("set.defaults"));
    if (btn(T("set.defaults"), ICO_ARROW_COUNTER_CLOCKWISE, B_GHOST))
        confirm(T("set.confirm_defaults"), [] {   // (the game's options and the buttons; not the account nor the launcher's own choices)
            for (auto& s : settings())
                if (!s.gfx && s.env) C.kv.erase(s.key);
            C.kv.erase("INKSPLASH_KEYS");
            C.kv.erase("INKSPLASH_PAD_KEYS");
            C.dirty = true;
            g_gfx.clear();
            g_gfx_dirty = true;
            toast(TK_OK, T("set.reset_done"));
        });
    card_end();
}

struct Cat { const char *id, *icon, *label; void (*draw)(); };
void cat_install() { tools_page(); options_card(); }
const Cat kCats[] = {
    {"graphics", ICO_SPARKLE, "sec.graphics", cat_graphics},
    {"display", ICO_MONITOR, "sec.display", cat_display},
    {"controls", ICO_GAME_CONTROLLER, "sec.controls", controls_page},
    {"audio", ICO_SPEAKER_HIGH, "sec.sound_lang", cat_audio},
    {"online", ICO_GLOBE, "sec.online", cat_online},
    {"notifications", ICO_BELL, "note.title", cat_notifications},
    {"launcher", ICO_SLIDERS_HORIZONTAL, "sec.launcher", cat_launcher},
    {"privacy", ICO_SHIELD_CHECK, "sec.privacy", telemetry_page},
    {"install", ICO_WRENCH, "sec.install", cat_install},
    {"diag", ICO_PULSE, "sec.diag", diagnostics_page},
};
string g_cat = "graphics";
}  // namespace

void settings_category(const string& id) { g_cat = id; }

void page_settings() {
    if (page_opened() && !route().tab.empty()) g_cat = route().tab;
    int sel = 0, n = (int)IM_ARRAYSIZE(kCats);
    for (int i = 0; i < n; i++)
        if (g_cat == kCats[i].id) sel = i;
    ImVec2 o = ImGui::GetCursorScreenPos();
    float H = ImGui::GetContentRegionAvail().y, W = ImGui::GetContentRegionAvail().x;
    bool narrow = W < px(760);
    float nw = px(narrow ? 58 : 214);
    // the categories
    ImGui::BeginChild("cats", ImVec2(nw, H), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoScrollbar);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiID k = ImGui::GetID("pill");
    float step = std::min(px(47), (H - px(8)) / (float)n), ih = step - px(4);
    float py = anim::spring(k, o.y + step * (float)sel, 320, 28);
    dl->AddRectFilled(ImVec2(o.x, py), ImVec2(o.x + nw, py + ih), U(theme().a, 0.16f), px(13));
    dl->AddRectFilled(ImVec2(o.x, py + ih * 0.25f), ImVec2(o.x + px(4), py + ih * 0.75f), U(theme().a), px(2));
    for (int i = 0; i < n; i++) {
        ImVec2 p(o.x, o.y + step * (float)i);
        ImGui::SetCursorScreenPos(p);
        if (ImGui::InvisibleButton(kCats[i].id, ImVec2(nw, ih), ImGuiButtonFlags_EnableNav)) g_cat = kCats[i].id;
        float h = anim::to(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f), on = anim::to(ImGui::GetItemID() + 1, sel == i ? 1.f : 0.f);
        if (h > 0.01f) dl->AddRectFilled(p, ImVec2(p.x + nw, p.y + ih), U(ImVec4(1, 1, 1, 0.06f * h * (1 - on))), px(13));
        ImVec4 c = mix(mix(COL_DIM, COL_TEXT, 0.4f + 0.6f * h), theme().a, on);
        icon_at(dl, ImVec2(p.x + (narrow ? nw / 2 : px(26)), p.y + ih / 2), 21, U(c), kCats[i].icon);
        if (narrow) tip(T(kCats[i].label));
        else {
            Font f(F_bold, 17.5f);
            text_at(dl, ImVec2(p.x + px(48), p.y + (ih - ImGui::GetFontSize()) / 2), U(mix(c, COL_TEXT, on)), elide(T(kCats[i].label), nw - px(56)));
        }
    }
    ImGui::EndChild();
    // the options
    static double changed = 0;
    static string shown;
    if (shown != g_cat) shown = g_cat, changed = anim::now(), anim::wake(0.4f);
    float in = anim::reduced() ? 1.f : ease_out((float)(anim::now() - changed) * 5.f);
    ImGui::SetCursorScreenPos(ImVec2(o.x + nw + px(18) + px(14) * (1 - in), o.y));
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * in);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(6), px(8)));
    ImGui::BeginChild(kCats[sel].id, ImVec2(W - nw - px(18), H), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    smooth_scroll();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(10), px(12)));
    // (a wide window: the cards keep a readable width)
    float cw = std::min(ImGui::GetContentRegionAvail().x - px(8), px(!strcmp(kCats[sel].id, "controls") ? 1180 : 900));
    ImGui::BeginChild("w", ImVec2(cw, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    kCats[sel].draw();
    ImGui::EndChild();
    gap(20);
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

bool launcher_event(const SDL_Event& e) {
    if (e.type == SDL_EVENT_DROP_FILE && e.drop.data) {   // (a mod or shaders put on the window: like opening the file)
        const string f = e.drop.data, l = lower(f);
        if ((l.size() > 7 && l.substr(l.size() - 7) == ".inkmod") || (l.size() > 11 && l.substr(l.size() - 11) == ".inkshaders")) launcher_message("open " + f);
        return true;
    }
    return controls_event(e) || replay_event(e);
}
