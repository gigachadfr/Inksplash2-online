// The game's button pictures as the player's own keys and mouse buttons, while keyboard and mouse are used.
//
// Splatoon 2 writes every button (menus, battle, dialogues) with one picture font, GambitPic: 1024x1024 pixels, 10 x 10 cells of 100
// pixels, one pixel apart, stored upside down. Where that picture goes to the graphics card (nvn/vulkan/textures.c, texpatch_*), the
// cells of the buttons that have a key are painted again here: a key with the name printed on this keyboard, or a mouse with its
// button lit. The game's files and memory are not touched; back on the controller, its own picture is sent again.
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include "kbm_keys.h"
#include "live.h"
#include "osd_paint.h"

// ---------------------------------------------------------------- what is shown: the device used last
static std::atomic<bool> g_keys{true};      // keys (when keyboard and mouse play is on), else the controller's buttons
static std::atomic<uint32_t> g_gen{1};
static std::atomic<double> g_at[2];         // when the controller / the keyboard and mouse were used last
static double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
extern "C" void key_prompts_used(bool keys) {   // a press, or a clear movement. Any thread
    const double t = now_s();
    g_at[keys] = t;
    if (g_keys == keys || t - g_at[!keys] < 1.5) return;   // (both in use, a gyro pad beside the mouse: no going back and forth)
    g_keys = keys;
    g_gen++;
}
static bool shown() { return g_live[LV_KBM] > 0 && g_keys; }
extern "C" uint32_t texpatch_generation(void) {   // (render thread, for that one picture)
    static bool was;
    if (shown() != was) { was = !was; g_gen++; }
    return g_gen;
}

// ---------------------------------------------------------------- the names of the keys
static std::mutex g_mu;
static std::map<int, std::string> g_printed;   // scancode: what this keyboard has printed on the key
static const std::vector<std::vector<int>>& bindings() {
    static const std::vector<std::vector<int>> all = kbm_bindings(getenv("INKSPLASH_KEYS"));
    return all;
}
extern "C" void key_prompts_keymap(void) {   // window thread, at the start and when the keyboard's layout changes
    std::map<int, std::string> m;
    for (auto& keys : bindings())
        for (int k : keys)
            if (k < kKbmMouse) {
                const char* n = SDL_GetKeyName(SDL_GetKeyFromScancode((SDL_Scancode)k, SDL_KMOD_NONE, false));
                if (!n || !*n) n = SDL_GetScancodeName((SDL_Scancode)k);
                m[k] = n && *n ? n : "?";
            }
    std::lock_guard<std::mutex> l(g_mu);
    if (m != g_printed) { g_printed = m; g_gen++; }
}
std::string key_prompts_name(const char* action) {   // (hle_chat.cpp) what is printed on its first key, "" when it has none
    for (int i = 0; i < kKbmActionCount; i++)
        if (!strcmp(kKbmActions[i].id, action)) {
            std::lock_guard<std::mutex> l(g_mu);
            for (int k : bindings()[(size_t)i]) if (auto it = g_printed.find(k); it != g_printed.end()) return it->second;
        }
    return "";
}
enum Sign { S_TEXT, S_UP, S_DOWN, S_LEFT, S_RIGHT, S_ENTER, S_BACK, S_SPACE, S_MOUSE };
struct Name { Sign sign; std::string text; int button; };
static Name name_of(int code) {
    if (code > kKbmMouse) return {S_MOUSE, "", code - kKbmMouse};
    static const bool fr = [] { const char* l = getenv("INKSPLASH_LANG"); return l && !strncmp(l, "fr", 2); }();
    switch (code) {
    case 40: return {S_ENTER, "", 0};
    case 42: return {S_BACK, "", 0};
    case 44: return {S_SPACE, "", 0};
    case 79: return {S_RIGHT, "", 0};
    case 80: return {S_LEFT, "", 0};
    case 81: return {S_DOWN, "", 0};
    case 82: return {S_UP, "", 0};
    case 41: return {S_TEXT, "ESC", 0};
    case 43: return {S_TEXT, "TAB", 0};
    case 57: return {S_TEXT, "CAPS", 0};
    case 73: return {S_TEXT, "INS", 0};
    case 74: return {S_TEXT, "HOME", 0};
    case 75: return {S_TEXT, "PGUP", 0};
    case 76: return {S_TEXT, "DEL", 0};
    case 77: return {S_TEXT, "END", 0};
    case 78: return {S_TEXT, "PGDN", 0};
    case 88: return {S_ENTER, "", 0};   // (the keypad's)
    case 224: case 228: return {S_TEXT, "CTRL", 0};
    case 225: case 229: return {S_TEXT, fr ? "MAJ" : "SHIFT", 0};
    case 226: return {S_TEXT, "ALT", 0};
    case 230: return {S_TEXT, "ALTGR", 0};
    case 227: case 231: return {S_TEXT, "WIN", 0};
    }
    std::string s;
    { std::lock_guard<std::mutex> l(g_mu); auto it = g_printed.find(code); if (it != g_printed.end()) s = it->second; }
    if (!s.compare(0, 7, "Keypad ")) s = "N" + s.substr(7);
    std::string up;   // (capitals; at most 5 characters)
    int n = 0;
    for (const char *p = s.c_str(), *e = p + s.size(); p < e && n < 5; n++) {
        const char* q = p;
        uint32_t c = osd_utf8(p, e);
        if ((c >= 'a' && c <= 'z') || (c >= 0xe0 && c <= 0xfe && c != 0xf7) || (c >= 0x430 && c <= 0x44f)) c -= 0x20;
        else if (c >= 0x450 && c <= 0x45f) c -= 0x50;
        else { up.append(q, p); continue; }
        if (c < 0x80) up += (char)c;
        else up += (char)(0xc0 | c >> 6), up += (char)(0x80 | (c & 0x3f));
    }
    return {S_TEXT, up.empty() ? "?" : up, 0};
}

// ---------------------------------------------------------------- the pictures
static const Col kInk{1, 1, 1, 1}, kDark{0.09f, 0.09f, 0.09f, 1}, kEdge{0, 0, 0, 1};
static Col grey(int v) { return {v / 255.0f, v / 255.0f, v / 255.0f, 1}; }
struct Look { bool pressed = false, orange = false, lit = false, green = false; };

static void arrow(Canvas& c, float x, float y, float s, int dir, Col col) {   // a full triangle; dir: Sign
    const float dx = dir == S_LEFT ? -1 : dir == S_RIGHT ? 1 : 0, dy = dir == S_UP ? -1 : dir == S_DOWN ? 1 : 0;
    for (float t = 0; t <= 1; t += 0.5f / s) {   // (slices, narrower towards the tip)
        const float k = (t - 0.45f) * s, half = (1 - t) * s * 0.62f;
        c.line(x + dx * k - dy * half, y + dy * k - dx * half, x + dx * k + dy * half, y + dy * k + dx * half, 1.6f, col);
    }
}
static OsdFont font_of(const std::string& s) { for (char c : s) if (c & 0x80) return OF_BOLD; return OF_BLACK; }   // (which holds all letters)
static float sign_width(const Name& n, float size) {
    return n.sign == S_TEXT ? osd_text_width(font_of(n.text), size, n.text) : n.sign == S_ENTER || n.sign == S_BACK ? size : n.sign == S_SPACE ? size * 1.5f : size * 0.6f;
}
static void sign(Canvas& c, const Name& n, float x, float y, float size, float most, Col col) {   // centred
    const float s = size / 27;
    switch (n.sign) {
    case S_TEXT: {
        const OsdFont f = font_of(n.text);
        float w = osd_text_width(f, size, n.text);
        if (w > most) size *= most / w, w = most;
        c.text(f, size, x - w / 2, y, col, n.text);
        break;
    }
    case S_ENTER:
        c.line(x + 11 * s, y - 8 * s, x + 11 * s, y + 3 * s, 4.6f * s, col);
        c.line(x + 11 * s, y + 3 * s, x - 7 * s, y + 3 * s, 4.6f * s, col);
        arrow(c, x - 8 * s, y + 3 * s, 13 * s, S_LEFT, col);
        break;
    case S_BACK:
        c.line(x + 12 * s, y, x - 5 * s, y, 4.6f * s, col);
        arrow(c, x - 7 * s, y, 14 * s, S_LEFT, col);
        break;
    case S_SPACE:
        c.line(x - 15 * s, y - 2 * s, x - 15 * s, y + 6 * s, 4.4f * s, col);
        c.line(x - 15 * s, y + 6 * s, x + 15 * s, y + 6 * s, 4.4f * s, col);
        c.line(x + 15 * s, y + 6 * s, x + 15 * s, y - 2 * s, 4.4f * s, col);
        break;
    default: arrow(c, x, y, 17 * s, n.sign, col);
    }
}
static void cap(Canvas& c, float x0, float y0, float x1, float y1, float r, const Look& l) {   // y1: without its edge
    const float edge = l.pressed ? 1.5f : 4;
    Col a = grey(20), b = grey(62);
    if (l.orange) a = {1, 0.62f, 0.08f, 1}, b = {1, 0.42f, 0, 1};
    if (l.lit) a = grey(255), b = grey(214);
    if (l.green) a = {0.45f, 1, 0.45f, 1}, b = {0.05f, 0.82f, 0.10f, 1};
    c.box(x0, y0, x1, y1 + edge, r, l.lit || l.green ? grey(70) : l.orange ? Col{0.55f, 0.16f, 0, 1} : kEdge);
    c.box(x0, y0, x1, y1, r, a, b);
}
static void key(Canvas& c, const Name& n, float cx, float cy, float most, const Look& l) {
    const float size = 29, w = std::min(most, std::max(45.0f, sign_width(n, size) + 17)), dy = l.pressed ? 3 : 0;
    cap(c, cx - w / 2, cy - 23 + dy, cx + w / 2, cy + 20 + dy, 10, l);
    sign(c, n, cx, cy - 1.5f + dy, size, w - 11, kInk);
}
// a mouse, one button lit: 1 left, 2 middle, 3 right, 4 / 5 at the side, 6 / 7 the wheel up / down, 0 none
static void mouse(Canvas& c, float cx, float cy, int button, const Look& l) {
    const float dy = l.pressed ? 2 : 0, x0 = cx - 20, x1 = cx + 20, y0 = cy - 30 + dy, y1 = cy + 27 + dy, split = y0 + 24;
    if (button == 4 || button == 5)
        for (int i = 0; i < 2; i++) {
            const float y = split + 3 + 13 * (1 - i);
            c.box(x0 - 6, y - 1.5f, x0 + 6, y + 12, 4, kEdge);
            c.box(x0 - 4.5f, y, x0 + 4, y + 10.5f, 3, button == 4 + i ? kInk : grey(80));
        }
    cap(c, x0, y0, x1, y1, 19, l);
    auto half = [&](bool right, Col col) {   // a button: a corner of the body, a little inside its edge
        for (int y = (int)y0; y < (int)split - 1; y++)
            for (int x = (int)x0; x < (int)x1; x++) {
                if (right ? x < cx + 1 : x >= cx - 1) continue;
                const float v = 0.5f - Canvas::sd_box(x + 0.5f, y + 0.5f, x0 + 2.5f, y0 + 2.5f, x1 - 2.5f, y1, 16.5f);
                c.put(x, y, col, v < 0 ? 0 : v > 1 ? 1 : v);
            }
    };
    if (button == 1) half(false, kInk);
    if (button == 3) half(true, kInk);
    c.line(x0 + 1.5f, split, x1 - 1.5f, split, 1.8f, kEdge);
    c.line(cx, y0 + 1, cx, split, 1.8f, kEdge);
    const bool wheel = button == 2 || button == 6 || button == 7;
    c.box(cx - 5.5f, y0 + 5, cx + 5.5f, y0 + 22, 5.5f, kEdge);
    if (wheel) c.box(cx - 5, y0 + 4, cx + 5, y0 + 22, 5, kInk);
    else c.box(cx - 3.2f, y0 + 7, cx + 3.2f, y0 + 19.5f, 3.2f, grey(110));
    if (button == 6 || button == 7) arrow(c, cx, split + 16, 17, button == 6 ? S_UP : S_DOWN, kInk);
}
static void keys4(Canvas& c, const int code[4], float cx, float cy, float k, int lit, const Look& how) {   // up, down, left, right; k: a key's size
    static const float at[4][2] = {{0, -1}, {0, 0}, {-1, 0}, {1, 0}};
    for (int i = 0; i < 4; i++) {
        const float x = cx + at[i][0] * (k + 1.6f), y = cy + at[i][1] * (k + 3.4f) + k / 2 + 2;
        Look l = how;
        l.lit = lit == i && !how.green;
        l.green = lit == i && how.green;
        cap(c, x - k / 2, y - k / 2, x + k / 2, y + k / 2 - 1, k * 0.24f, l);
        if (code[i] > kKbmMouse || !code[i]) continue;
        sign(c, name_of(code[i]), x, y - 0.5f, k * 0.72f, k - 4, lit == i ? kDark : kInk);
    }
}

struct Cell { short at; const char* action; short most; char lit; bool pressed, orange; };   // at: the font's glyph number
static const Cell kCells[] = {
    {0, "confirm", 62}, {1, "jump", 62}, {2, "map", 62}, {3, "camera", 62}, {6, "plus", 62}, {7, "minus", 62},
    {11, "l", 80}, {12, "sub", 80}, {13, "squid", 76}, {14, "shoot", 76},
    {68, "confirm", 62, 0, true}, {69, "jump", 62, 0, true}, {70, "map", 62, 0, true}, {71, "camera", 62, 0, true}, {73, "plus", 62, 0, true}, {74, "minus", 62, 0, true},
    {76, "l", 80, 0, true}, {77, "sub", 80, 0, true}, {78, "squid", 76, 0, true}, {79, "shoot", 76, 0, true},
    {36, "squid", 72, 0, false, true}, {37, "shoot", 72, 0, false, true},
    // the sticks: left the four keys; right its click (the special), tilted the mouse moved that way
    {9, "up", 0, -1}, {81, "up", 0, 0}, {82, "up", 0, 1}, {83, "up", 0, 2}, {84, "up", 0, 3},
    {10, "special", 76}, {85, "", 0, 0}, {86, "special", 76, 0, true}, {87, "", 0, 2}, {88, "", 0, 3},
    {4, "dup", 0, -1}, {42, "dup", 0, 1},   // the +Control Pad, and with its "down" shown
};
static void paint(const Cell& s, Canvas& c, bool& any) {
    auto index = [](const char* id) { for (int i = 0; i < kKbmActionCount; i++) if (!strcmp(kKbmActions[i].id, id)) return i; return -1; };
    auto first = [&](int i) { auto& v = bindings()[(size_t)i]; return v.empty() ? 0 : v[0]; };
    any = true;
    Look l;
    l.pressed = s.pressed;
    l.orange = s.orange;
    const int a = index(s.action);
    if (a < 0) {   // the mouse, moved
        const Sign d = (Sign)(S_UP + s.lit);
        mouse(c, 50, d == S_UP ? 62 : 57, 0, l);
        const float x = d == S_LEFT ? 14 : d == S_RIGHT ? 86 : 50, y = d == S_UP ? 16 : 57;
        arrow(c, x, y, 21, d, kEdge);
        arrow(c, x, y, 14, d, kInk);
        return;
    }
    if (!strcmp(s.action, "up") || !strcmp(s.action, "dup")) {
        const int code[4] = {first(a), first(a + 1), first(a + 2), first(a + 3)};
        any = code[0] && code[1] && code[2] && code[3];
        if (!any) return;
        if (s.at == 42) l.green = true;
        if (*s.action == 'u') keys4(c, code, 50, 55, 25, s.lit, l);
        else keys4(c, code, s.at == 42 ? 41 : 50, s.at == 42 ? 50 : 54, 21, s.lit, l);
        return;
    }
    const int k = first(a);
    if (!k) { any = false; return; }   // (no key: the controller's button stays)
    if (k > kKbmMouse) mouse(c, 50, 58, k - kKbmMouse, l);
    else key(c, name_of(k), 50, 59, s.most, l);
}

// ---------------------------------------------------------------- textures.c
extern "C" bool key_prompts_sheet(const void* p) {   // is it that picture? (4 MB of the game's memory)
    uint64_t h = 0xcbf29ce484222325ull;
    for (int o = 0; o < 4 << 20; o += 1024) { uint64_t v; memcpy(&v, (const uint8_t*)p + o, 8); h = (h ^ v) * 0x100000001b3ull; }
    const bool yes = h == 0x193902dfa704db1ull;
    if (yes) printf("[prompts] the button pictures: found\n");
    return yes;
}
extern "C" void texpatch_apply(int id, uint32_t lv, uint8_t* out, uint32_t w, uint32_t h, uint32_t row) {
    if (id != 0 || lv || w != 1024 || h != 1024 || !shown()) return;
    static uint32_t made_gen;
    static std::vector<std::vector<uint8_t>> made;   // 100 x 100 RGBA per cell, not premultiplied; empty: left alone
    const double t0 = now_s();
    static uint32_t names;   // (painted again only when the names changed)
    uint32_t now = 1;
    { std::lock_guard<std::mutex> l(g_mu); for (auto& kv : g_printed) for (char ch : kv.second) now = now * 31 + (uint8_t)ch; }
    if (made.empty() || names != now) {
        names = now;
        made.clear();
        for (auto& s : kCells) {
            Canvas c;
            c.reset(100, 100);
            bool any = true;
            paint(s, c, any);
            made.emplace_back();
            if (!any) continue;
            auto& o = made.back();
            o.resize(40000);
            for (int i = 0; i < 10000; i++) {
                const uint8_t* p = (const uint8_t*)&c.px[(size_t)i];
                for (int k = 0; k < 3; k++) o[(size_t)i * 4 + k] = p[3] ? (uint8_t)std::min(255, (p[k] * 255 + p[3] / 2) / p[3]) : 0;
                o[(size_t)i * 4 + 3] = p[3];
            }
        }
    }
    size_t n = 0;
    for (size_t i = 0; i < made.size(); i++) {
        if (made[i].empty()) continue;
        n++;
        const int x = kCells[i].at % 10 * 101, y = kCells[i].at / 10 * 101;
        for (int j = 0; j < 100; j++) memcpy(out + (size_t)(1023 - y - j) * row + (size_t)x * 4, &made[i][(size_t)j * 400], 400);
    }
    if (made_gen != g_gen) printf("[prompts] %zu buttons shown as keys (%.1f ms)\n", n, (now_s() - t0) * 1e3);
    made_gen = g_gen;
}
