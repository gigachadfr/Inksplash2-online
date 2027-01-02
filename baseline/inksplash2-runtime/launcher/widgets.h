// The launcher's look: colours, fonts, animations, drawing effects and controls (widgets.cpp, backdrop.cpp).
// Sizes are design pixels: px() turns them into this screen's.
#pragma once
#include "common.h"
#include "icons.h"

inline float px(float v) { return v * g_scale; }

// ---------------------------------------------------------------- colours
extern const ImVec4 COL_BG, COL_CARD, COL_CARD2, COL_TEXT, COL_LINE, COL_CYAN, COL_ORANGE;
struct Theme {
    ImVec4 a, b;   // the ink colour chosen in the settings and its companion (gradients)
};
const Theme& theme();
void theme_frame();   // follows the settings and a running Splatfest, sliding from one colour to the next
struct InkColour { const char* id; ImVec4 a, b; };
const vector<InkColour>& ink_colours();
void theme_fest(bool on, const ImVec4& a, const ImVec4& b);   // the teams' colours while a Splatfest runs
ImU32 U(const ImVec4& c, float a = 1);                          // (× the style's alpha: pages fade in and out)
ImVec4 mix(const ImVec4& a, const ImVec4& b, float t);
ImVec4 alpha(const ImVec4& c, float a);
ImVec4 lighter(const ImVec4& c, float k);
ImVec4 over(const ImVec4& c);   // dark or white text, whichever reads on c
ImVec4 hex_col(const string& css, const ImVec4& other);   // "#rrggbb"

// ---------------------------------------------------------------- fonts
extern ImFont *F_reg, *F_bold, *F_black, *F_ico;
enum Txt { T_TINY, T_SMALL, T_BODY, T_STRONG, T_H3, T_H2, T_H1, T_TITLE };
struct Font {   // for the current scope
    explicit Font(Txt t);
    Font(ImFont* f, float size) { ImGui::PushFont(f, px(size)); }
    ~Font() { ImGui::PopFont(); }
};

// ---------------------------------------------------------------- animations
namespace anim {
void begin_frame(float fixed_dt = 0);   // fixed_dt: tests (every picture the same)
float dt();
double now();
float to(ImGuiID id, float target, float speed = 14.f);              // slides to target, then stays (starts there)
float from(ImGuiID id, float start, float target, float speed = 14.f);   // the same, starting at start the first time
float spring(ImGuiID id, float target, float stiff = 320.f, float damp = 20.f);   // overshoots a little
void set(ImGuiID id, float v);
void wake(float seconds = 0.25f);   // keep drawing for that long
bool moving();                      // something still slides: draw the next frame at once
void ambient();                     // an idle motion is on screen (slower rate, stops when the window is not in use)
bool ambient_on();
float t();                          // the clock of idle motions; stands still with "Reduce animations"
bool reduced();
void calm(bool on);                 // no idle motion now (the game runs, a build uses the processor)
}
float ease_out(float x);

// ---------------------------------------------------------------- drawing
enum Fx { FX_GLOW, FX_SHADOW, FX_SPLAT0, FX_SPLAT1, FX_SPLAT2, FX_SPLAT3, FX_DOTS, FX_COUNT };
void fx_free();
void fx_glow(ImDrawList* dl, ImVec2 c, float r, const ImVec4& col, float a);   // (light added to what is under it)
void fx_shadow(ImDrawList* dl, ImVec2 a, ImVec2 b, float round, float spread, float al);
void fx_splat(ImDrawList* dl, ImVec2 c, float r, const ImVec4& col, int which, float rot, float a = 1);
void fx_dots(ImDrawList* dl, ImVec2 corner, float size, const ImVec4& col, float a, bool flip_x, bool flip_y);
struct Rounded {   // while it lives, splats, dots and glows are cut by this rounded box
    Rounded(ImDrawList* dl, ImVec2 a, ImVec2 b, float round);
    ~Rounded();
};
void grad_rect(ImDrawList* dl, ImVec2 a, ImVec2 b, const ImVec4& c0, const ImVec4& c1, float round, bool horizontal = true, int flags = 0);
void text_at(ImDrawList* dl, ImVec2 p, ImU32 c, const string& s);                  // (the current font)
void text_center(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 c, const string& s);
void icon_at(ImDrawList* dl, ImVec2 center, float size, ImU32 c, const char* icon, bool filled = true);
string elide(const string& s, float w);
void picture(ImDrawList* dl, SDL_Texture* t, ImVec2 a, ImVec2 b, float round, ImU32 tint = IM_COL32_WHITE, int flags = 0);   // fills the box, cropped
void picture_fit(ImDrawList* dl, SDL_Texture* t, ImVec2 a, ImVec2 b, ImU32 tint = IM_COL32_WHITE);                            // whole, centred
struct Tilt {   // what is drawn in the scope is turned around center
    ImDrawList* dl;
    int first;
    float deg;
    ImVec2 c;
    Tilt(ImDrawList* d, ImVec2 center, float degrees) : dl(d), first(d->VtxBuffer.Size), deg(degrees), c(center) {}
    ~Tilt();
};
SDL_Texture* texture_from_rgba(const void* px4, int w, int h);

// backdrop.cpp: what is behind everything
void backdrop_init();
void backdrop_draw(float play);   // play 0..1: the picture itself (Play page) or its blurred, dark form
void backdrop_glass(ImDrawList* dl, ImVec2 a, ImVec2 b, float round, float dark = 0.62f);   // frosted panel over it
bool backdrop_has_picture();
const char* backdrop_credit();
void backdrop_free();

// ---------------------------------------------------------------- controls
enum BtnKind { B_SOFT, B_INK, B_SECOND, B_GHOST, B_DANGER, B_DISCORD };
bool btn(const char* label, const char* icon = nullptr, BtnKind k = B_SOFT, ImVec2 size = ImVec2(0, 0), bool small = false);
float btn_width(const char* label, bool icon, bool small = false);
void flow(const char* label, bool icon = true, bool small = false);   // the next button (this label): on the same line if it fits
float fit_size(const string& s, ImFont* f, float size, float w);   // the size (down to 78 %) at which the text fits
void text_fit(ImDrawList* dl, ImVec2 p, ImU32 c, const string& s, ImFont* f, float size, float w);   // smaller when too long, then cut
bool icon_btn(const char* id, const char* icon, const char* tip, float size = 38, bool on = false, const ImVec4* tint = nullptr);
bool toggle(const char* id, bool* v);
bool segmented(const char* id, const vector<string>& items, int* sel, float width = 0, float height = 40);   // a pill, the choice slides
bool slider(const char* id, float* v, float mn, float mx, const char* fmt, float width);
bool combo(const char* id, const vector<std::pair<string, string>>& items, string& v, float width);   // (value, name)
bool input(const char* id, char* buf, size_t n, const char* hint, float width, int flags = 0, ImGuiInputTextCallback each = nullptr);
bool check(const char* label, bool* v);
void sticker(const char* text, const ImVec4& c);       // the site's tilted title labels
void tag(const char* text, const ImVec4& c, const char* icon = nullptr);
void count_badge(ImDrawList* dl, ImVec2 center, int n);
void tip(const char* text);                             // (for the last item, when the mouse is on it)
void spinner(ImDrawList* dl, ImVec2 center, float r, const ImVec4& c);
void ink_bar(ImDrawList* dl, ImVec2 a, ImVec2 b, float frac, const ImVec4& c0, const ImVec4& c1);   // frac < 0: unknown
void centered(Txt t, const string& s, const ImVec4& c);   // wrapped, each line in the middle
void empty_state(const char* icon, const string& title, const string& text);
void title_sub(const string& title, const string& sub);
void label_dim(const string& s, Txt t = T_SMALL);      // small grey text, wrapped
void gap(float h);
void row_end(ImVec2 at, float w);   // (the next item starts exactly there; the window grows to it)
void avatar_draw(ImDrawList* dl, ImVec2 center, float r, SDL_Texture* t, const string& name, float a = 1);

// a card: rounded panel with its padding, as wide as asked (0: what is left), as high as its content (0) or h
bool card_begin(const char* id, float w = 0, float h = 0, int look = 0);   // look 1: frosted (over the picture), 2: flat, 3: no scroll bar
void card_end();
// columns of cards: grid g(3 columns at least 300 wide)... g.next() before each card
struct Grid {
    int cols, i = 0, cur = 0;
    float w, gap_, x0;
    vector<float> y;
    Grid(float min_w, int max_cols, float gap = 16);
    void next();
    void end();
    int last() const { return cur; }
};
void smooth_scroll();   // (inside a scrolling page: the wheel moves it smoothly)
