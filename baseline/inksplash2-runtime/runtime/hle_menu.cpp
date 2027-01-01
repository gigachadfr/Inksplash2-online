// The settings menu over the game (user 2026-12-29: "un menu sur shift tab ou + et - sur manette qui ouvre un ui par dessus le
// jeux dans le style du launcher [...] pas qu'il prenne toute la place non plus pour que le joueur voie la diff"): a panel on the
// left, the game goes on behind it and sees no input. Every choice applies at once (g_live, live.h).
//
// Opens and closes with + and - pressed together, or Shift+Tab. Pad: d-pad or left stick, A, L / R for the tabs, B closes.
// Keyboard: arrows, Enter, Tab, Escape. Mouse: click, drag, wheel.
//
// Kept in recomp_settings.ini next to the userdata folder: read here before main, over the environment. The launcher takes over what
// the menu changed when the game is closed (launcher/settings.cpp). INKSPLASH_SETTINGS=0 ignores the file (test runs).
#include "live.h"
#include "mods.h"
#include "osd_paint.h"
#include "osd_text.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "linux/stb_truetype.h"
#include "osd_font.inc"

extern "C" {
bool shim_window_fullscreen(void);          // linux/shim_sdl3.c (both platforms)
void shim_request_fullscreen(bool fs);
void inksplash_input_lost(void);            // hle_kbm.inc: every key up
double vk_display_rate(void);               // nvn/vulkan/device.c
bool vk_redraw_possible(void);
void chat_open_pad(void);                   // hle_chat.cpp
void chat_close(void);
}

// ---------------------------------------------------------------- the settings
volatile float g_live[LV_COUNT] = {1, 0, -1, 0, -1, 0, 2, 1, 1, 0.35f, -0.01f, -0.01f, 1, 1, 0, 2};

enum Kind { K_CHOICE, K_TOGGLE, K_SLIDER };
struct Opt { const char* val; float v; OsdText text; const char* lit; };   // lit: shown as it is, or `text`
struct Row {
    const char* key; int live; Kind kind; OsdText label, help;
    std::vector<Opt> opts;
    float mn, mx, step; const char* fmt; float shown;   // K_SLIDER
};
static const std::vector<Row>& rows() {
    static const std::vector<Row> v = {   // the same values as launcher/settings.cpp
        {"INKSPLASH_RES_SCALE", LV_RES_SCALE, K_CHOICE, OT_RES, OT_RES_H,
         {{"0.35", 0.35f, OT_COUNT, "35 %"}, {"0.5", 0.5f, OT_COUNT, "50 %"}, {"0.67", 0.67f, OT_COUNT, "67 %"}, {"0.8", 0.8f, OT_COUNT, "80 %"}, {"0.9", 0.9f, OT_COUNT, "90 %"}, {"1", 1, OT_COUNT, "100 %"},
          {"1.5", 1.5f, OT_COUNT, "150 %"}, {"2", 2, OT_COUNT, "200 %"}}, 0, 0, 0, "", 1},
        {"INKSPLASH_UPSCALE", LV_UPSCALE, K_CHOICE, OT_UPSCALE, OT_UPSCALE_H, {{"", 0, OT_BILINEAR, nullptr}, {"fsr", 1, OT_COUNT, "FSR 1"}}, 0, 0, 0, "", 1},
        {"INKSPLASH_SHARPEN", LV_SHARPEN, K_CHOICE, OT_SHARPEN, OT_SHARPEN_H,
         {{"", -1, OT_OFF, nullptr}, {"1", 1, OT_LOW, nullptr}, {"0.5", 0.5f, OT_MEDIUM, nullptr}, {"0.2", 0.2f, OT_HIGH, nullptr}}, 0, 0, 0, "", 1},
        {"INKSPLASH_REDRAW", LV_REDRAW, K_CHOICE, OT_REDRAW, OT_REDRAW_H,
         {{"30", 30, OT_COUNT, "30"}, {"", 0, OT_NORMAL, nullptr}, {"60", 60, OT_COUNT, "60"}, {"120", 120, OT_COUNT, "120"}, {"auto", -1, OT_SCREEN, nullptr}}, 0, 0, 0, "", 1},
        {"INKSPLASH_POTATO", LV_POTATO, K_TOGGLE, OT_POTATO, OT_POTATO_H, {}, 0, 0, 0, "", 1},
#ifdef __ANDROID__   // no window, no mouse: the finger and the phone's own gyroscope (hle_touch.inc)
        {"INKSPLASH_FPS_OVERLAY", LV_FPS, K_TOGGLE, OT_FPS, OT_FPS_PHONE_H, {}, 0, 0, 0, "", 1},
        {"INKSPLASH_MOUSE_SENS", LV_MOUSE, K_SLIDER, OT_TOUCH, OT_TOUCH_H, {}, 0.4f, 6, 0.1f, "%.0f %%", 50},
        {"INKSPLASH_GYRO", LV_GYRO, K_TOGGLE, OT_GYRO, OT_GYRO_PHONE_H, {}, 0, 0, 0, "", 1},
#else
        {"INKSPLASH_FPS_OVERLAY", LV_FPS, K_TOGGLE, OT_FPS, OT_FPS_H, {}, 0, 0, 0, "", 1},
        {"INKSPLASH_FULLSCREEN", -1, K_TOGGLE, OT_FULL, OT_FULL_H, {}, 0, 0, 0, "", 1},
        {"INKSPLASH_KBM", LV_KBM, K_TOGGLE, OT_KBM, OT_KBM_H, {}, 0, 0, 0, "", 1},
        {"INKSPLASH_MOUSE_SENS", LV_MOUSE, K_SLIDER, OT_MOUSE, OT_MOUSE_H, {}, 0.5f, 6, 0.1f, "%.1f", 1},
        {"INKSPLASH_GYRO", LV_GYRO, K_TOGGLE, OT_GYRO, OT_GYRO_H, {}, 0, 0, 0, "", 1},
        {"INKSPLASH_STICK_GYRO", LV_STICK_GYRO, K_TOGGLE, OT_STICK, OT_STICK_H, {}, 0, 0, 0, "", 1},
        {"INKSPLASH_STICK_GYRO_SPEED", LV_STICK_SPEED, K_SLIDER, OT_SPEED, OT_SPEED_H, {}, 0.1f, 1.5f, 0.05f, "%.2f", 1},
#endif
        {"INKSPLASH_DEADZONE_L", LV_DEAD_L, K_SLIDER, OT_DEAD_L, OT_DEAD_H, {}, -0.01f, 0.5f, 0.01f, "%.0f %%", 100},   // (left of 0: the pad's own)
        {"INKSPLASH_DEADZONE_R", LV_DEAD_R, K_SLIDER, OT_DEAD_R, OT_DEAD_H, {}, -0.01f, 0.5f, 0.01f, "%.0f %%", 100},
        {"INKSPLASH_RUMBLE", LV_RUMBLE, K_SLIDER, OT_RUMBLE, OT_RUMBLE_H, {}, 0, 4, 0.1f, "%.0f %%", 100},
        {"INKSPLASH_VOLUME", LV_VOLUME, K_SLIDER, OT_VOLUME, OT_VOLUME_H, {}, 0, 2, 0.05f, "%.0f %%", 100},
        {"INKSPLASH_CHAT", LV_CHAT, K_CHOICE, OT_CHAT, OT_CHAT_H,
         {{"0", 0, OT_OFF, nullptr}, {"1", 1, OT_CHAT_TEXT, nullptr}, {"2", 2, OT_CHAT_GIFS, nullptr}}, 0, 0, 0, "", 1},
        {"INKSPLASH_TOWN", LV_TOWN, K_TOGGLE, OT_TOWN, OT_TOWN_H, {}, 0, 0, 0, "", 1},
    };
    return v;
}
#ifdef __ANDROID__
enum { TAB_FIRST = 6 };
#else
enum { TAB_FIRST = 7 };   // rows of the first tab (picture); the others: controls and sound
#endif
static std::map<std::string, std::string> g_file;   // what recomp_settings.ini holds

static std::string settings_path() {
    if (const char* f = getenv("INKSPLASH_SETTINGS_FILE")) return f;
    const char* u = getenv("INKSPLASH_USERDATA");
#ifdef _WIN32
    std::string d = u && *u ? u : "userdata";
#else
    extern std::string inksplash_data_home();   // (hle_fs.cpp: inksplash2, or the old totk-recomp folder)
    std::string d = u && *u ? u : inksplash_data_home() + "/userdata";
#endif
    while (d.size() > 1 && (d.back() == '/' || d.back() == '\\')) d.pop_back();
    size_t s = d.find_last_of("/\\");
    return (s == std::string::npos ? std::string(".") : d.substr(0, s)) + "/recomp_settings.ini";
}
static void env_put(const char* k, const std::string& v) {
#ifdef _WIN32
    _putenv_s(k, v.c_str());   // ("" removes it)
#else
    if (v.empty()) unsetenv(k); else setenv(k, v.c_str(), 1);
#endif
}
static bool settings_off() { const char* o = getenv("INKSPLASH_SETTINGS"); return o && o[0] == '0'; }
static bool value_ok(const Row& r, const std::string& v) {
    if (r.kind == K_TOGGLE) return v == "0" || v == "1";
    if (r.kind == K_CHOICE) { for (auto& o : r.opts) if (v == o.val) return true; return false; }
    char* e = nullptr;
    const double d = strtod(v.c_str(), &e);
    return e != v.c_str() && !*e && d >= r.mn - 0.001 && d <= r.mx + 0.001;
}
// Before main: the other files' statics read the environment after this one at the earliest when main runs.
static struct SettingsLoad {
    SettingsLoad() {
        int n = 0;
        if (!settings_off())
            if (FILE* f = fopen(settings_path().c_str(), "r")) {
                char line[256];
                while (fgets(line, sizeof line, f)) {
                    std::string s(line);
                    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
                    const size_t eq = s.find('=');
                    if (eq == std::string::npos) continue;
                    const std::string k = s.substr(0, eq), v = s.substr(eq + 1);
                    if (k == "menu_seen") g_file[k] = "1";
                    for (auto& r : rows())   // (only the menu's own variables, only values it knows)
                        if (k == r.key && value_ok(r, v)) { env_put(r.key, v); g_file[k] = v; n++; }
                }
                fclose(f);
            }
        auto num = [](const char* k, float def) { const char* e = getenv(k); return e && *e ? (float)atof(e) : def; };
        auto on = [](const char* k, bool def) { const char* e = getenv(k); return e && *e ? (strcmp(e, "0") != 0 ? 1.0f : 0.0f) : def ? 1.0f : 0.0f; };
        auto is = [](const char* k, const char* v) { const char* e = getenv(k); return e && !strcmp(e, v); };
        g_live[LV_RES_SCALE] = is("INKSPLASH_RES_SCALE", "auto") ? 0 : num("INKSPLASH_RES_SCALE", 1);
        g_live[LV_UPSCALE] = is("INKSPLASH_UPSCALE", "fsr");
        g_live[LV_SHARPEN] = num("INKSPLASH_SHARPEN", -1);
        g_live[LV_REDRAW] = is("INKSPLASH_REDRAW", "auto") ? -1 : std::max(0.0f, num("INKSPLASH_REDRAW", 0));
        g_live[LV_POTATO] = on("INKSPLASH_POTATO", false);
        { const char* e = getenv("INKSPLASH_FPS_OVERLAY"); g_live[LV_FPS] = e ? (*e != '0') : -1; }
        g_live[LV_KBM] = on("INKSPLASH_KBM", false);
        g_live[LV_MOUSE] = num("INKSPLASH_MOUSE_SENS", 2);
        g_live[LV_GYRO] = on("INKSPLASH_GYRO", true);
        g_live[LV_STICK_GYRO] = on("INKSPLASH_STICK_GYRO", true);
        g_live[LV_STICK_SPEED] = num("INKSPLASH_STICK_GYRO_SPEED", 0.35f);
        g_live[LV_DEAD_L] = std::min(0.9f, num("INKSPLASH_DEADZONE_L", -0.01f));
        g_live[LV_DEAD_R] = std::min(0.9f, num("INKSPLASH_DEADZONE_R", -0.01f));
        g_live[LV_RUMBLE] = std::min(4.0f, std::max(0.0f, num("INKSPLASH_RUMBLE", 1)));
        g_live[LV_VOLUME] = num("INKSPLASH_VOLUME", 1);
        g_live[LV_CHAT] = num("INKSPLASH_CHAT", 2);
        g_live[LV_TOWN] = on("INKSPLASH_TOWN", false);
        if (n) printf("[settings] %d from %s\n", n, settings_path().c_str());
    }
} g_settings_load;
static void settings_save() {
    if (settings_off()) { printf("[settings] not saved (INKSPLASH_SETTINGS=0)\n"); return; }   // (test runs leave the player's file alone)
    const std::string p = settings_path(), t = p + ".new";
    FILE* f = fopen(t.c_str(), "w");
    if (!f) { printf("[settings] can't write %s\n", t.c_str()); return; }
    fprintf(f, "# Inksplash2: settings changed in the game's menu (+ and - together, or Shift+Tab). Read when the game starts.\n");
    for (auto& kv : g_file) fprintf(f, "%s=%s\n", kv.first.c_str(), kv.second.c_str());
    const bool ok = fclose(f) == 0;
#ifdef _WIN32
    if (ok) remove(p.c_str());
#endif
    if (!ok || rename(t.c_str(), p.c_str())) printf("[settings] can't write %s\n", p.c_str());
    else printf("[settings] saved %s\n", p.c_str());
}

// ---------------------------------------------------------------- the menu
static double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
struct Hit { float x0, y0, x1, y1; int row, part; };   // part: 0 the row, 1 its control's left, 2 right, 3 a slider's bar, 4 a tab (row = tab), 6 the list goes on (row: -1 / +1)
static std::mutex g_mu;            // what is below; painted by the render thread, changed by the input threads
static std::atomic<bool> g_open{false};
static int g_tab, g_row[3] = {0, 0, 0}, g_drag = -1;
static uint32_t g_gen = 1;         // rises with each visible change
static double g_moved = -10;       // when it was last opened or closed
static double g_dirty_at;          // changes not saved yet, since
static bool g_keys = false;        // the keyboard or the mouse was used last (the hints at the bottom)
static std::atomic<bool> g_cursor{false};   // the mouse moved since it opened
static std::vector<Hit> g_hits;
static float g_pic_x, g_pic_y, g_pic_w, g_pic_h;     // where the panel is in the window
static char g_rate[32];

static int lang() {
    static const int l = [] {
        const char* e = getenv("INKSPLASH_LANG");
        const char* k[8] = {"fr", "en", "de", "it", "es", "nl", "ru", "ja"};
        for (int i = 0; e && i < 8; i++) if (!strncmp(e, k[i], 2)) return i;
        return 1;
    }();
    return l;
}
static const char* tx(OsdText t) { return kOsdText[t][lang()]; }
const char* osd_text(int t) { return tx((OsdText)t); }   // (hle_osd.cpp, hle_chat.cpp)
int osd_lang() { return lang(); }
enum { TAB_MODS = 2 };             // its rows are not rows(): all of the mods, then each one (mods.h)
static std::vector<mods::Info> g_mods;
static bool g_mods_on = true;
static uint32_t g_mods_gen;
static int g_mods_top;             // the first one shown
static void mods_look() {          // (its folder changed, or somebody turned one on or off)
    if (g_mods_gen == mods::generation()) return;
    g_mods_gen = mods::generation();
    g_mods = mods::list(&g_mods_on);
    g_gen++;
}
static int tabs() {
#ifdef __ANDROID__
    return g_mods.empty() ? 2 : 3;
#else
    return 3;
#endif
}
static int tab_from(int t) { return t ? TAB_FIRST : 0; }
static int tab_rows(int t) { return t == TAB_MODS ? (int)g_mods.size() + (g_mods.empty() ? 0 : 1) : t ? (int)rows().size() - TAB_FIRST : TAB_FIRST; }
static int room() { return std::max(tab_rows(0), tab_rows(1)); }   // rows the panel has room for
static Row const& cur_row() { return rows()[(size_t)(tab_from(g_tab) + g_row[g_tab])]; }
static float value(const Row& r) { return r.live < 0 ? (shim_window_fullscreen() ? 1.0f : 0.0f) : r.live == LV_FPS && g_live[LV_FPS] < 0 ? (shim_window_fullscreen() ? 1.0f : 0.0f) : g_live[r.live]; }
static bool usable(const Row& r) {
#ifdef __ANDROID__
    if (r.live == LV_MOUSE) return true;   // (the finger)
#endif
    return r.live == LV_MOUSE ? g_live[LV_KBM] > 0 : r.live == LV_STICK_GYRO ? g_live[LV_GYRO] > 0 :
           r.live == LV_STICK_SPEED ? g_live[LV_GYRO] > 0 && g_live[LV_STICK_GYRO] > 0 : true;
}
// How many of a list's choices this PC allows: without a second queue on the graphics card, 30 and the game's own rate only
static int choices(const Row& r) { return r.live == LV_REDRAW && !vk_redraw_possible() ? 2 : (int)r.opts.size(); }
static void apply(const Row& r, float v, const std::string& text) {
    if (r.live < 0) shim_request_fullscreen(v > 0);
    else g_live[r.live] = v;
    g_file[r.key] = text;
    g_dirty_at = now_s();
    g_gen++;
    printf("[settings] %s=%s\n", r.key, text.c_str());
}
static void slide(const Row& r, float v) {
    v = r.mn + r.step * roundf((v - r.mn) / r.step);
    v = v < r.mn ? r.mn : v > r.mx ? r.mx : v;
    if (fabsf(v) < r.step / 10) v = 0;   // (never "-0.00")
    if (fabsf(v - g_live[r.live]) < r.step / 10) return;
    char b[32];
    snprintf(b, sizeof b, "%.2f", v);
    for (char* c = b; *c; c++) if (*c == ',') *c = '.';
    apply(r, v, b);
}
static void change(const Row& r, int d, bool press) {   // d: -1 / +1; press: A, Enter or a click (a list then starts again at its end)
    if (!usable(r)) return;
    if (r.kind == K_TOGGLE) {
        const float v = press ? 1 - value(r) : d > 0 ? 1.0f : 0.0f;
        if (v == value(r)) return;
        apply(r, v, v > 0 ? "1" : "0");
        if (r.live == LV_POTATO)   // (what goes with it; both can be changed again afterwards)
            for (auto& q : rows()) {
#ifdef __ANDROID__
                const char* res = "0.67";
#else
                const char* res = "1";
#endif
                if (q.live == LV_RES_SCALE) apply(q, v > 0 ? 0.5f : (float)atof(res), v > 0 ? "0.5" : res);
                if (q.live == LV_REDRAW) apply(q, v > 0 ? 30.0f : 0.0f, v > 0 ? "30" : "");
            }
    } else if (r.kind == K_SLIDER) {
        if (!press) slide(r, g_live[r.live] + r.step * d);
    } else {
        const int n = choices(r);
        const float v = value(r);
        int at = -1, near = 0;
        for (int i = 0; i < n; i++) {
            if (r.opts[(size_t)i].v == v) at = i;
            if (fabsf(r.opts[(size_t)i].v - v) < fabsf(r.opts[(size_t)near].v - v)) near = i;
        }
        int to = at < 0 ? near : at + d;
        if (to >= n) to = press ? 0 : n - 1;
        if (to < 0) to = 0;
        if (to != at) apply(r, r.opts[(size_t)to].v, r.opts[(size_t)to].val);
    }
}
static void change_mod(int row, int d, bool press) {
    if (row < 0 || row >= tab_rows(TAB_MODS) || (row && !g_mods_on)) return;
    const bool was = row ? g_mods[(size_t)row - 1].on : g_mods_on, on = press ? !was : d > 0;
    if (on == was) return;
    mods::set(row ? g_mods[(size_t)row - 1].id : "", on);
    printf("[mods] %s: %s\n", row ? g_mods[(size_t)row - 1].name.c_str() : "all", on ? "on" : "off");
    mods_look();
}
static void change_cur(int d, bool press) { if (g_tab == TAB_MODS) change_mod(g_row[g_tab], d, press); else change(cur_row(), d, press); }
static void move_row(int d) { const int n = tab_rows(g_tab); if (n) g_row[g_tab] = (g_row[g_tab] + d + n) % n; g_gen++; }
static void set_tab(int t) { if (t == g_tab || t < 0 || t >= tabs()) return; g_tab = t; g_drag = -1; g_gen++; }
static void set_open(bool on, bool keys) {
    if (g_open == on) return;
    g_open = on;
    g_moved = now_s();
    g_keys = keys;
    g_cursor = false;
    g_drag = -1;
    g_gen++;
    mods_look();
    if (g_tab >= tabs()) g_tab = 0;
    printf("[settings] menu %s\n", on ? "opened" : "closed");
    if (on && g_file.emplace("menu_seen", "1").second) g_dirty_at = now_s();
    if (on) { inksplash_input_lost(); chat_close(); }
    else if (g_dirty_at) { g_dirty_at = 0; settings_save(); }
}
static void keys_used(bool k) { if (g_keys != k) { g_keys = k; g_gen++; } }

extern "C" int osd_menu_is_open(void) { return g_open; }
extern "C" void osd_menu_toggle(void) {   // (hle_touch.inc: the phone's back gesture)
    std::lock_guard<std::mutex> l(g_mu);
    set_open(!g_open, false);
}
#ifdef __ANDROID__
// The game's own "Motion controls" (hle_touch.inc): changed by the player, it is this menu's switch that moves; as it was found, it
// only counts while the player never chose here.
extern "C" void osd_gyro_follow(int on, int changed) {
    std::lock_guard<std::mutex> l(g_mu);
    for (auto& r : rows())
        if (r.live == LV_GYRO) {
            if (changed) apply(r, on, on ? "1" : "0");
            else if (!g_file.count(r.key)) { g_live[LV_GYRO] = on; g_gen++; }
        }
}
extern "C" bool osd_menu_cursor(void) { return false; }   // (a finger)
#else
extern "C" bool osd_menu_cursor(void) { return g_open && (g_cursor || g_live[LV_KBM] > 0); }
#endif
extern "C" void osd_menu_rate(double fps) {   // the pictures shown per second (device.c, each half second)
    std::lock_guard<std::mutex> l(g_mu);
    char b[32];
    snprintf(b, sizeof b, "%.0f fps", fps);
    if (strcmp(b, g_rate)) { strcpy(g_rate, b); if (g_open) g_gen++; }
}

// hle_hid.cpp host_input, on each input refresh. True while the menu has the controller: the game then sees nothing.
// + and - are held back for up to 70 ms when one is pressed alone: the other may follow, and the game would have opened its own menu.
extern "C" bool osd_menu_pad(uint64_t* buttons, int lx, int ly) {
    const uint64_t A = 1u << 0, B = 1u << 1, Y = 1u << 3, L = 1u << 6, R = 1u << 7, Plus = 1u << 10, Minus = 1u << 11, Left = 1u << 12, Up = 1u << 13,
                   Right = 1u << 14, Down = 1u << 15, both = Plus | Minus;
    static uint64_t was, late, pulse, swallow;   // late: held back; pulse: a short press handed over; swallow: not the game's until released
    static double late_at, pulse_to, held_at, next;
    static uint64_t dir_was;
    std::lock_guard<std::mutex> l(g_mu);
    const double t = now_s();
    const uint64_t raw = *buttons, pr = raw & ~was;
    was = raw;
    if (g_dirty_at && t - g_dirty_at > 1.5) { g_dirty_at = 0; settings_save(); }
    if ((raw & both) == both && (pr & both)) {
        set_open(!g_open, false);
        late = pulse = 0;
        swallow |= raw;
        return true;
    }
    if (!g_open) {
        if ((pr & both) && !late) { late = pr & both; late_at = t; }
        if (late) {
            if (!(raw & late)) { pulse = late; pulse_to = t + 0.05; late = 0; }
            else if (t - late_at >= 0.07) late = 0;
        }
        swallow &= raw;
        *buttons = (raw & ~late & ~swallow) | (t < pulse_to ? pulse : 0);
        return false;
    }
    uint64_t dir = raw & (Left | Up | Right | Down);
    const int dead = 18000;
    if (abs(lx) > dead || abs(ly) > dead) dir |= abs(lx) > abs(ly) ? (lx > 0 ? Right : Left) : (ly > 0 ? Up : Down);
    uint64_t go = 0;
    if (dir != dir_was) { go = dir & ~dir_was; held_at = t; next = t + 0.38; }
    else if (dir && t >= next) { go = dir; next = t + (t - held_at > 1.5 ? 0.04 : 0.09); }
    dir_was = dir;
    if (go || pr) keys_used(false);
    if (go & Up) move_row(-1);
    if (go & Down) move_row(1);
    if (go & Left) change_cur(-1, false);
    if (go & Right) change_cur(1, false);
    if (pr & A) change_cur(1, true);
    if (pr & L) set_tab(g_tab - 1);
    if (pr & R) set_tab(g_tab + 1);
    if (pr & (B | Y)) { set_open(false, false); swallow = raw; }
    if ((pr & Y) && g_live[LV_CHAT] > 0) chat_open_pad();
    return true;
}
// shim_sdl3.c, window thread. True: the key is the menu's, not the game's. sc: SDL scancode.
extern "C" bool osd_menu_key(int sc, bool shift, bool repeat) {
    enum { Tab = 43, Esc = 41, Enter = 40, Space = 44, KpEnter = 88, RightA = 79, LeftA = 80, DownA = 81, UpA = 82, KW = 26, KA = 4, KS = 22, KD = 7, KQ = 20, KE = 8 };
    std::lock_guard<std::mutex> l(g_mu);
    if (sc == Tab && shift) {
        if (!repeat) set_open(!g_open, true);
        return true;
    }
    if (!g_open || (sc >= 58 && sc <= 69)) return false;   // (F1-F12 keep what they do)
    keys_used(true);
    switch (sc) {
    case UpA: case KW: move_row(-1); break;
    case DownA: case KS: move_row(1); break;
    case LeftA: case KA: change_cur(-1, false); break;
    case RightA: case KD: change_cur(1, false); break;
    case Enter: case KpEnter: case Space: if (!repeat) change_cur(1, true); break;
    case Tab: if (!repeat) set_tab((g_tab + 1) % tabs()); break;
    case KQ: set_tab(g_tab - 1); break;
    case KE: set_tab(g_tab + 1); break;
    case Esc: if (!repeat) set_open(false, true); break;
    }
    return true;
}
// what: 0 moved, 1 left button down, 2 up, 3 wheel (x: notches). x, y: pixels of the window. True: not the game's.
extern "C" bool osd_menu_mouse(int what, float x, float y) {
    if (!g_open) return false;
    std::lock_guard<std::mutex> l(g_mu);
    static float mx, my;
    if (what == 3) { keys_used(true); if (x && g_tab == TAB_MODS) { if (g_row[g_tab] - x >= 0 && g_row[g_tab] - x < tab_rows(g_tab)) move_row(x > 0 ? -1 : 1); } else if (x) change_cur(x > 0 ? 1 : -1, false); return true; }
    x -= g_pic_x; y -= g_pic_y;
    if (what == 0 && !g_cursor) {   // (a pad player's mouse that shakes a little does not show the cursor)
        static float fx, fy; static double ft;
        if (now_s() - ft > 1) { fx = x; fy = y; ft = now_s(); }
        if (fabsf(x - fx) + fabsf(y - fy) < 12) return true;
    }
    g_cursor = true;
    mx = x; my = y;
    if (what == 2) { g_drag = -1; return true; }
    const Hit* h = nullptr;
    for (auto& c : g_hits) if (mx >= c.x0 && mx < c.x1 && my >= c.y0 && my < c.y1 && (!h || c.part)) h = &c;
    auto to_bar = [&](const Hit& b) { const Row& r = rows()[(size_t)b.row]; if (usable(r)) slide(r, r.mn + (r.mx - r.mn) * (mx - b.x0) / (b.x1 - b.x0)); };
    if (what == 0 && g_drag >= 0) { for (auto& c : g_hits) if (c.part == 3 && c.row == g_drag) { to_bar(c); break; } return true; }
#ifdef __ANDROID__
    if (what == 1 && (h ? h->part == 5 : mx < 0 || my < 0 || mx > g_pic_w || my > g_pic_h)) { set_open(false, false); return true; }
#endif
    if (!h) return true;
    if (h->part == 5) return true;
    if (h->part == 6) { if (what == 1) { g_row[g_tab] = std::clamp((h->row < 0 ? g_mods_top - 1 : g_mods_top + room()), 0, tab_rows(g_tab) - 1); g_gen++; } return true; }
    if (g_tab == TAB_MODS && h->part != 4) {
        if (g_row[g_tab] != h->row) { g_row[g_tab] = h->row; g_gen++; }
        if (what == 1) { keys_used(true); if (h->part == 2) change_mod(h->row, 1, true); }
        return true;
    }
    if (h->part != 4 && g_row[g_tab] != h->row - tab_from(g_tab)) { g_row[g_tab] = h->row - tab_from(g_tab); g_gen++; }
    if (what == 1) {
        keys_used(true);
        const Row& r = rows()[(size_t)(h->part == 4 ? 0 : h->row)];
        if (h->part == 4) set_tab(h->row);
        else if (h->part == 1 || h->part == 2) change(r, h->part == 1 ? -1 : 1, r.kind == K_TOGGLE);
        else if (h->part == 3) { g_drag = h->row; to_bar(*h); }
    }
    return true;
}

// ---------------------------------------------------------------- the painter (osd_paint.h)
struct Face { stbtt_fontinfo fi; bool ok = false; float em = 1; };
const std::vector<uint8_t>& osd_game_font();   // hle_chat.cpp
static Face* game_face() {   // (read when a text first needs it: the players' messages)
    static Face* const f = [] {
        Face* a = new Face;
        const std::vector<uint8_t>& d = osd_game_font();
        a->ok = !d.empty() && stbtt_InitFont(&a->fi, d.data(), 0) != 0;
        if (a->ok) a->em = stbtt_ScaleForMappingEmToPixels(&a->fi, 1);
        return a;
    }();
    return f;
}
static Face* face(int i) {   // OsdFont, 3: Japanese
    static Face f[4];
    static const bool made = [] {
        const unsigned char* d[4] = {k_osd_font_500, k_osd_font_700, k_osd_font_900, k_osd_font_jp};
        for (int k = 0; k < 4; k++) {
            f[k].ok = stbtt_InitFont(&f[k].fi, d[k], 0) != 0;
            if (f[k].ok) f[k].em = stbtt_ScaleForMappingEmToPixels(&f[k].fi, 1);
        }
        return true;
    }();
    (void)made;
    return &f[i];
}
uint32_t osd_utf8(const char*& p, const char* e) {
    uint32_t c = (uint8_t)*p++;
    int n = c < 0x80 ? 0 : c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
    if (n) c &= 0x3f >> n;
    while (n-- && p < e) c = c << 6 | ((uint8_t)*p++ & 0x3f);
    return c;
}
struct Glyph { int w = 0, h = 0, x = 0, y = 0; float adv = 0; std::vector<uint8_t> px; };
static const Glyph& glyph(OsdFont f, float size, uint32_t c) {   // (render thread only)
    static std::map<uint64_t, Glyph> all;
    if (all.size() > 3000) all.clear();
    const uint64_t k = (uint64_t)f << 56 | (uint64_t)(uint32_t)lroundf(size * 8) << 24 | c;
    auto it = all.find(k);
    if (it != all.end()) return it->second;
    Glyph g;
    Face* a = face(f);
    int i = a->ok ? stbtt_FindGlyphIndex(&a->fi, (int)c) : 0;
    if (!i) { Face* j = face(3); int q = j->ok ? stbtt_FindGlyphIndex(&j->fi, (int)c) : 0; if (q) a = j, i = q; }
    if (!i && c >= 0x80) { Face* j = game_face(); int q = j->ok ? stbtt_FindGlyphIndex(&j->fi, (int)c) : 0; if (q) a = j, i = q; }
    if (a->ok) {
        const float s = a->em * size;
        int adv = 0, lsb = 0;
        stbtt_GetGlyphHMetrics(&a->fi, i, &adv, &lsb);
        g.adv = adv * s;
        unsigned char* b = stbtt_GetGlyphBitmap(&a->fi, s, s, i, &g.w, &g.h, &g.x, &g.y);
        if (b) { g.px.assign(b, b + (size_t)g.w * g.h); stbtt_FreeBitmap(b, nullptr); }
    }
    return all[k] = std::move(g);
}
static std::recursive_mutex g_font_mu;   // (the menu and key_prompts.cpp: two render threads)
float osd_text_width(OsdFont f, float size, const std::string& s) {
    std::lock_guard<std::recursive_mutex> l(g_font_mu);
    float w = 0;
    for (const char *p = s.c_str(), *e = p + s.size(); p < e;) w += glyph(f, size, osd_utf8(p, e)).adv;
    return w;
}
float Canvas::text(OsdFont f, float size, float x, float y, Col c, const std::string& str, float most) {
    std::lock_guard<std::recursive_mutex> l(g_font_mu);
    std::string s = str;
    float width = osd_text_width(f, size, s);
    if (most > 0 && width > most) {
        size *= std::max(0.78f, most / width);
        while ((width = osd_text_width(f, size, s)) > most + 0.5f && s.size() > 4) {
            size_t n = s.size() - (s.size() > 3 && !s.compare(s.size() - 3, 3, "…") ? 3 : 0);
            do n--; while (n && ((uint8_t)s[n] & 0xc0) == 0x80);
            s = s.substr(0, n) + "…";
        }
    }
    const float base = roundf(y + size * 0.35f);   // (Rubik's capitals: 0.7 em)
    float pen = x;
    for (const char *p = s.c_str(), *e = p + s.size(); p < e;) {
        const Glyph& g = glyph(f, size, osd_utf8(p, e));
        const int gx = (int)lroundf(pen) + g.x, gy = (int)base + g.y;
        for (int j = 0; j < g.h; j++)
            for (int i = 0; i < g.w; i++)
                if (g.px[(size_t)j * g.w + i]) put(gx + i, gy + j, c, g.px[(size_t)j * g.w + i] / 255.0f);
        pen += g.adv;
    }
    return width;
}

// ---------------------------------------------------------------- the panel (render thread)
static const Col kText{0.965f, 0.949f, 0.988f, 1}, kDim{0.70f, 0.66f, 0.79f, 1}, kWhite{1, 1, 1, 1}, kPink{1, 0.31f, 0.64f, 1}, kPurple{0.56f, 0.42f, 1, 1};
static Col g_ink{0.776f, 0.957f, 0.196f, 1}, g_ink2{0.27f, 0.93f, 0.55f, 1};   // the launcher's ink colour (INKSPLASH_MENU_INK=RRGGBB,RRGGBB)
void osd_ink(Col* a, Col* b) {   // (the launcher's choice, read once)
    static const bool read = [] {
        unsigned p[3], q[3];
        const char* e = getenv("INKSPLASH_MENU_INK");
        if (e && sscanf(e, "%2x%2x%2x,%2x%2x%2x", p, p + 1, p + 2, q, q + 1, q + 2) == 6) {
            g_ink = {p[0] / 255.f, p[1] / 255.f, p[2] / 255.f, 1};
            g_ink2 = {q[0] / 255.f, q[1] / 255.f, q[2] / 255.f, 1};
        }
        return true;
    }();
    (void)read;
    if (a) *a = g_ink;
    if (b) *b = g_ink2;
}
static Col on_ink(Col c) { return c.r * 0.30f + c.g * 0.59f + c.b * 0.11f > 0.52f ? Col{0.07f, 0.05f, 0.11f, 1} : kWhite; }

static std::vector<std::string> wrap(OsdFont f, float size, const std::string& s, float most) {
    std::vector<std::string> out;
    std::string line, word;
    auto flush = [&](bool wide) {
        if (!line.empty() && osd_text_width(f, size, line + word) > most) {
            while (!line.empty() && line.back() == ' ') line.pop_back();
            out.push_back(line);
            line.clear();
            if (!wide) while (!word.empty() && word[0] == ' ') word.erase(0, 1);
        }
        line += word;
        word.clear();
    };
    for (const char *p = s.c_str(), *e = p + s.size(); p < e;) {
        const char* a = p;
        const uint32_t c = osd_utf8(p, e);
        const bool jp = c >= 0x2e80, end = c == 0x3001 || c == 0x3002 || c == 0xff09 || c == 0x30fc;   // (no line begins with 、 。 ） ー)
        if (jp && !end) flush(true);
        word.append(a, p);
        if (c == ' ') flush(false);
    }
    flush(false);
    if (!line.empty()) out.push_back(line);
    return out;
}
static std::string value_text(const Row& r) {
    const float v = value(r);
    if (r.kind == K_SLIDER) {
        if ((r.live == LV_DEAD_L || r.live == LV_DEAD_R) && v < -0.005f) return tx(OT_AUTO);
        char b[32];
        snprintf(b, sizeof b, r.fmt, v * r.shown);
        const int l = lang();
        for (char* c = b; *c; c++) if (*c == '.' && l != 1 && l != 7) *c = ',';
        return b;
    }
    for (auto& o : r.opts)
        if (o.v == v) {
            std::string s = o.lit ? o.lit : tx(o.text);
            if (r.live == LV_REDRAW && v < 0) { char b[32]; snprintf(b, sizeof b, " · %.0f", vk_display_rate()); s += b; }
            return s;
        }
    char b[32];
    snprintf(b, sizeof b, "%.0f %%", v * 100);
    return v > 0 ? b : "auto";
}
static float hint(Canvas& c, float k, float x, float y, const char* key, const char* what) {   // a key (null: left / right) and what it does; returns its width
    const float kw = key ? std::max(26 * k, osd_text_width(OF_BOLD, 13.5f * k, key) + 14 * k) : 40 * k;
    c.box(x, y - 12 * k, x + kw, y + 12 * k, 8 * k, {1, 1, 1, 0.14f});
    for (int s = -1; !key && s <= 1; s += 2) {
        const float tip = x + kw / 2 + s * 12 * k;
        c.line(tip, y, tip - s * 4 * k, y - 4 * k, 2 * k, kText);
        c.line(tip, y, tip - s * 4 * k, y + 4 * k, 2 * k, kText);
    }
    if (key) c.text(OF_BOLD, 13.5f * k, x + (kw - osd_text_width(OF_BOLD, 13.5f * k, key)) / 2, y, kText, key);
    return kw + 7 * k + c.text(OF_REG, 14 * k, x + kw + 7 * k, y, kDim, what) + 16 * k;
}
static void paint(Canvas& c, float k) {
    const float M = 20 * k, W = 452 * k, rh = 47 * k, P = 20 * k;
    const int most = room();
    const float rows_y = M + 122 * k, help_y = rows_y + rh * most + 8 * k, H = help_y - M + 100 * k;
    g_hits.clear();
    const float X0 = M, Y0 = M, X1 = M + W, Y1 = M + H, R = 22 * k;
    static Canvas back;   // (what never changes, painted once per size)
    static float back_k;
    if (back_k != k) {
        back_k = k;
        c.reset((int)ceilf(W + 2 * M), (int)ceilf(H + 2 * M));
        c.shadow(X0, Y0 + 3 * k, X1, Y1 + 3 * k, R, 17 * k, 0.45f);
        c.box(X0, Y0, X1, Y1, R, {0.150f, 0.115f, 0.235f, 0.93f}, {0.085f, 0.062f, 0.140f, 0.93f});
        c.glow(X0 + 30 * k, Y0, 230 * k, col_a(g_ink, 0.16f), X0, Y0, X1, Y1, R);
        c.glow(X1, Y0 + 60 * k, 260 * k, col_a(kPurple, 0.20f), X0, Y0, X1, Y1, R);
        c.glow(X1 - 40 * k, Y1, 240 * k, col_a(kPink, 0.12f), X0, Y0, X1, Y1, R);
        c.ring(X0, Y0, X1, Y1, R, {1, 1, 1, 0.13f}, std::max(1.0f, 1.2f * k));
        back = c;
    } else c = back;
    // title, pictures per second
    c.text(OF_BLACK, 27 * k, X0 + P, Y0 + 36 * k, kText, tx(OT_TITLE), W - 150 * k);
    if (*g_rate) {
        const float w = osd_text_width(OF_BOLD, 15 * k, g_rate);
        c.box(X1 - P - w - 24 * k, Y0 + 22 * k, X1 - P, Y0 + 50 * k, 14 * k, col_a(g_ink, 0.18f));
        c.text(OF_BOLD, 15 * k, X1 - P - w - 12 * k, Y0 + 36 * k, g_ink, g_rate);
    }
    // tabs
    {
        const float y0 = Y0 + 64 * k, y1 = Y0 + 104 * k, x0 = X0 + P, x1 = X1 - P, m = 4 * k;
        const OsdText names[3] = {OT_PICTURE, OT_CONTROLS, OT_MODS};
        const int n = tabs();
        float w[3], all = 0;
        for (int i = 0; i < n; i++) all += w[i] = osd_text_width(OF_BOLD, 16 * k, tx(names[i])) + 24 * k;
        const float room = x1 - x0 - 2 * m, more = std::max(0.0f, (room - all) / n), less = std::min(1.0f, room / all);
        c.box(x0, y0, x1, y1, 20 * k, {0.05f, 0.03f, 0.09f, 0.62f});
        c.ring(x0, y0, x1, y1, 20 * k, {1, 1, 1, 0.10f}, std::max(1.0f, k));
        float a = x0 + m;
        for (int i = 0; i < n; i++) {
            const float b = a + w[i] * less + more;
            if (i == g_tab) c.box(a, y0 + m, b, y1 - m, 16 * k, g_ink, g_ink2, true);
            const std::string s = tx(names[i]);
            const float tw = std::min(osd_text_width(OF_BOLD, 16 * k, s), b - a - 16 * k);
            c.text(OF_BOLD, 16 * k, (a + b - tw) / 2, (y0 + y1) / 2, i == g_tab ? on_ink(g_ink) : kDim, s, b - a - 16 * k);
            g_hits.push_back({a, y0, b, y1, i, 4});
            a = b;
        }
    }
    // rows
    const float x0 = X0 + 10 * k, x1 = X1 - 10 * k, cx1 = X1 - P;
    const auto frame = [&](int at, int ix, bool sel, bool line) {   // the row at this place
        const float y0 = rows_y + rh * at, y1 = y0 + rh;
        if (sel) {
            c.box(x0, y0 + 2 * k, x1, y1 - 2 * k, 13 * k, col_a(g_ink, 0.15f));
            c.box(x0, y0 + rh * 0.28f, x0 + 4 * k, y1 - rh * 0.28f, 2 * k, g_ink);
        } else if (line) c.box(X0 + P, y0 - 0.5f * k, X1 - P, y0 + 0.5f * k, 0, {1, 1, 1, 0.07f});
        g_hits.push_back({x0, y0, x1, y1, ix, 0});
    };
    const auto toggle = [&](int at, int ix, bool on, float al) {   // its switch; returns the width
        const float y0 = rows_y + rh * at, y1 = y0 + rh, cy = (y0 + y1) / 2, cw = 50 * k, a = cx1 - cw, h = 14 * k;
        c.box(a, cy - h, cx1, cy + h, h, col_a(on ? g_ink : Col{0.27f, 0.23f, 0.37f, 1}, al), col_a(on ? g_ink2 : Col{0.27f, 0.23f, 0.37f, 1}, al), true);
        const float kx = on ? cx1 - h : a + h, kr = h - 3.5f * k;
        c.box(kx - kr, cy - kr, kx + kr, cy + kr, kr, col_a(on ? kWhite : Col{0.86f, 0.83f, 0.93f, 1}, al));
        g_hits.push_back({a - 8 * k, y0, cx1 + 8 * k, y1, ix, 2});
        return cw;
    };
    const auto label = [&](int at, bool sel, float al, const std::string& s, float cw) {
        c.text(OF_BOLD, 17 * k, X0 + P + 4 * k, rows_y + rh * (at + 0.5f), col_a(sel ? kText : col_mix(kDim, kText, 0.75f), al), s, W - 2 * P - cw - 16 * k);
    };
    std::string about;                                  // what the chosen row does
    float about_w = W - 2 * P - 8 * k;
    if (g_tab == TAB_MODS) {
        const int n = tab_rows(TAB_MODS);
        g_row[g_tab] = std::clamp(g_row[g_tab], 0, std::max(0, n - 1));
        const int at = g_row[g_tab];
        g_mods_top = std::clamp(at < g_mods_top ? at : at >= g_mods_top + most ? at - most + 1 : g_mods_top, 0, std::max(0, n - most));
        for (int i = 0; i < std::min(most, n); i++) {
            const int ix = g_mods_top + i;
            frame(i, ix, ix == at, i && ix - 1 != at);
            const float al = ix && !g_mods_on ? 0.40f : 1.0f;
            const float cw = toggle(i, ix, ix ? g_mods[(size_t)ix - 1].on : g_mods_on, al);
            label(i, ix == at, al, ix ? g_mods[(size_t)ix - 1].name : tx(OT_MODS_ALL), cw);
        }
        if (n > most) {                                 // more of them: which ones are shown, and the way to the others
            const std::string s = std::to_string(g_mods_top + 1) + "-" + std::to_string(g_mods_top + most) + " / " + std::to_string(n);
            const float cy = help_y + 16 * k, sw = osd_text_width(OF_BOLD, 14 * k, s);
            for (int q = 0; q < 2; q++) {
                const float b = cx1 - (1 - q) * 36 * k, a = b - 32 * k, m = (a + b) / 2, d = q ? 3 * k : -3 * k;
                const bool can = q ? g_mods_top + most < n : g_mods_top > 0;
                c.box(a, cy - 14 * k, b, cy + 14 * k, 9 * k, {1, 1, 1, can ? 0.14f : 0.05f});
                c.line(m - 6 * k, cy - d, m, cy + d, 2.2f * k, can ? kText : col_a(kDim, 0.4f));
                c.line(m + 6 * k, cy - d, m, cy + d, 2.2f * k, can ? kText : col_a(kDim, 0.4f));
                if (can) g_hits.push_back({a - 2 * k, cy - 20 * k, b + 2 * k, cy + 20 * k, q ? 1 : -1, 6});
            }
            c.text(OF_BOLD, 14 * k, cx1 - 76 * k - sw, cy, kDim, s);
            about_w -= sw + 92 * k;
        }
        if (!n) {
            float y = rows_y + rh;
            for (auto& l : wrap(OF_BOLD, 17 * k, tx(OT_MODS_NONE), W - 4 * P)) { c.text(OF_BOLD, 17 * k, (X0 + X1 - osd_text_width(OF_BOLD, 17 * k, l)) / 2, y, kDim, l); y += 25 * k; }
        } else if (!at) about = tx(OT_MODS_ALL_H);
        else {
            char b[400];
            const auto& m = g_mods[(size_t)at - 1];
            snprintf(b, sizeof b, tx(OT_MODS_BY), m.author.empty() ? "?" : m.author.c_str(), m.sounds);
            about = b;
        }
    } else for (int i = 0; i < tab_rows(g_tab); i++) {
        const int ix = tab_from(g_tab) + i;
        const Row& r = rows()[(size_t)ix];
        const float y0 = rows_y + rh * i, y1 = y0 + rh, cy = (y0 + y1) / 2;
        const bool sel = i == g_row[g_tab], ok = usable(r);
        const float al = ok ? 1.0f : 0.40f;
        frame(i, ix, sel, i && i - 1 != g_row[g_tab]);
        float cw = 0;
        if (r.kind == K_TOGGLE) cw = toggle(i, ix, value(r) > 0, al);
        else if (r.kind == K_CHOICE) {
            cw = 186 * k;
            const float a = cx1 - cw, h = 16.5f * k;
            c.box(a, cy - h, cx1, cy + h, 11 * k, {1, 1, 1, 0.08f * al});
            c.ring(a, cy - h, cx1, cy + h, 11 * k, {1, 1, 1, 0.11f * al}, std::max(1.0f, k));
            const std::string s = value_text(r);
            const float w = std::min(osd_text_width(OF_BOLD, 16 * k, s), cw - 58 * k);
            c.text(OF_BOLD, 16 * k, a + (cw - w) / 2, cy, col_a(kText, al), s, cw - 58 * k);
            const Col ar = col_a(sel ? g_ink : kDim, al);
            const float v = value(r);
            const bool first = v == r.opts.front().v, last = v == r.opts[(size_t)choices(r) - 1].v;
            for (int q = 0; q < 2; q++) {
                const float tip = q ? cx1 - 13 * k : a + 13 * k, back = q ? -5 * k : 5 * k;
                const Col ac = (q ? last : first) ? col_a(ar, 0.3f) : ar;
                c.line(tip, cy, tip + back, cy - 5 * k, 2.2f * k, ac);
                c.line(tip, cy, tip + back, cy + 5 * k, 2.2f * k, ac);
            }
            g_hits.push_back({a, y0, a + cw / 2, y1, ix, 1});
            g_hits.push_back({a + cw / 2, y0, cx1, y1, ix, 2});
        } else {
            cw = 186 * k;
            const float vw = 56 * k, a = cx1 - cw, b = cx1 - vw - 4 * k, kr = 8.5f * k, f = (value(r) - r.mn) / (r.mx - r.mn);
            const float gx = a + kr + (b - a - 2 * kr) * (f < 0 ? 0 : f > 1 ? 1 : f);
            c.box(a, cy - 3.5f * k, b, cy + 3.5f * k, 3.5f * k, {1, 1, 1, 0.13f * al});
            c.box(a, cy - 3.5f * k, gx, cy + 3.5f * k, 3.5f * k, col_a(g_ink, al), col_a(g_ink2, al), true);
            c.box(gx - kr, cy - kr, gx + kr, cy + kr, kr, col_a(kWhite, ok ? 1 : 0.6f));
            c.box(gx - 3.5f * k, cy - 3.5f * k, gx + 3.5f * k, cy + 3.5f * k, 3.5f * k, col_a(g_ink2, al));
            const std::string s = value_text(r);
            c.text(OF_BOLD, 15.5f * k, cx1 - osd_text_width(OF_BOLD, 15.5f * k, s), cy, col_a(kText, al), s);
            g_hits.push_back({a, y0, b, y1, ix, 3});
        }
        label(i, sel, al, tx(r.label), cw);
        if (sel) about = tx(r.live == LV_REDRAW && !vk_redraw_possible() ? OT_REDRAW_NO : r.help);
    }
    float y = help_y + 14 * k;
    for (auto& l : wrap(OF_REG, 14.5f * k, about, about_w)) {
        c.text(OF_REG, 14.5f * k, X0 + P + 4 * k, y, kDim, l);
        y += 19 * k;
    }
    // the keys
    const float fy = Y1 - 26 * k;
    c.box(X0 + P, fy - 20 * k, X1 - P, fy - 19 * k, 0, {1, 1, 1, 0.08f});
#ifdef __ANDROID__   // a finger's own: a wide button (and the picture beside the panel closes it too)
    const std::string shut = tx(OT_CLOSE);
    c.box(X0 + P, fy - 12 * k, X1 - P, Y1 - 8 * k, 9 * k, {1, 1, 1, 0.13f});
    c.text(OF_BOLD, 16 * k, (X0 + X1 - osd_text_width(OF_BOLD, 16 * k, shut)) / 2, (fy - 12 * k + Y1 - 8 * k) / 2, kText, shut);
    g_hits.push_back({X0 + P, fy - 18 * k, X1 - P, Y1, 0, 5});
    return;
#endif
    float x = X0 + P;
    if (g_keys) {
        x += hint(c, k, x, fy, nullptr, tx(OT_CHANGE));
        x += hint(c, k, x, fy, "Tab", tx(OT_TAB));
        hint(c, k, x, fy, tx(OT_ESC), tx(OT_CLOSE));
    } else {
        x += hint(c, k, x, fy, nullptr, tx(OT_CHANGE));
        x += hint(c, k, x, fy, "L R", tx(OT_TAB));
        x += hint(c, k, x, fy, "B", tx(OT_CLOSE));
        if (g_live[LV_CHAT] > 0) hint(c, k, x, fy, "Y", tx(OT_CHAT));
    }
}

#ifdef __ANDROID__
const char* osd_menu_hint() { return nullptr; }   // (its button is on the screen)
#else
const char* osd_menu_hint() {   // (at the bottom of the screen for the first half minute, until the player has opened it once)
    static const double from = now_s();
    static const bool on = !settings_off() && !g_file.count("menu_seen");
    return on && !g_open && now_s() - from < 30 && !g_file.count("menu_seen") ? tx(OT_HINT) : nullptr;
}
#endif
// The panel for a window of sw x sh (render thread, device.c vk_frame_end), or null when it is closed. *gen changes with the picture.
extern "C" const uint32_t* osd_menu_frame(int sw, int sh, int* w, int* h, float* x, float* y, float* alpha, uint32_t* gen) {
    static Canvas c;
    static uint32_t seen;
    static float was_k;
    std::lock_guard<std::mutex> l(g_mu);
    const float d = (float)(now_s() - g_moved);
    if (!g_open && (d > 0.14f || c.px.empty())) return nullptr;
    if (g_open) mods_look();
    osd_ink(nullptr, nullptr);
    float k = std::min(sh / 1080.0f, sw / 1920.0f);
    k = k < 0.62f ? 0.62f : k;
#ifdef __ANDROID__   // (for fingers; and beside the camera's hole)
    k *= 1.62f;
    const float edge = 0.045f * sw;
#else
    const float edge = 12 * k;
#endif
    static bool full;
    const bool fs = shim_window_fullscreen();   // (F11 while it is open)
    if (g_gen != seen || k != was_k || fs != full) {
        paint(c, k);
        seen = g_gen; was_k = k; full = fs;
        ++*gen;
    }
    float t = g_open ? std::min(1.0f, d / 0.18f) : 1 - std::min(1.0f, d / 0.14f);
    t = 1 - (1 - t) * (1 - t) * (1 - t);
    *w = c.w; *h = c.h;
    *x = roundf(edge - 46 * k * (1 - t)); *y = roundf((sh - c.h) / 2.0f); *alpha = t;
    g_pic_x = *x; g_pic_y = *y; g_pic_w = (float)c.w; g_pic_h = (float)c.h;
    return c.px.data();
}
