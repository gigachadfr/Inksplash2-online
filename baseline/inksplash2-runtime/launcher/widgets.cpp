// Colours, fonts, drawing effects and controls of the launcher (widgets.h).
#include "widgets.h"
#include "embed.h"
#include "imgui_internal.h"

#include <set>
#include <algorithm>
#include <cmath>
#include <cstring>

static ImTextureRef tr(SDL_Texture* t) { return ImTextureRef((ImTextureID)(intptr_t)t); }

// ---------------------------------------------------------------- colours
const ImVec4 COL_BG(0.071f, 0.055f, 0.118f, 1), COL_CARD(0.133f, 0.102f, 0.204f, 1), COL_CARD2(0.180f, 0.137f, 0.275f, 1),
    COL_TEXT(0.965f, 0.949f, 0.988f, 1), COL_LINE(1, 1, 1, 0.08f), COL_CYAN(0.18f, 0.86f, 0.98f, 1), COL_ORANGE(1.f, 0.56f, 0.16f, 1);
const ImVec4 COL_INK(0.776f, 0.957f, 0.196f, 1), COL_PINK(1.f, 0.31f, 0.64f, 1), COL_PURPLE(0.56f, 0.42f, 1.f, 1),
    COL_WARN(1.f, 0.70f, 0.25f, 1), COL_BAD(1.f, 0.37f, 0.42f, 1), COL_OK(0.40f, 0.92f, 0.56f, 1), COL_DIM(0.70f, 0.66f, 0.79f, 1);

ImVec4 mix(const ImVec4& a, const ImVec4& b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
}
ImVec4 alpha(const ImVec4& c, float a) { return ImVec4(c.x, c.y, c.z, c.w * a); }
ImVec4 lighter(const ImVec4& c, float k) {
    ImVec4 w = k >= 0 ? ImVec4(1, 1, 1, c.w) : ImVec4(0, 0, 0, c.w);
    return mix(c, w, std::fabs(k));
}
ImU32 U(const ImVec4& c, float a) { return ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, c.w * a)); }
ImVec4 over(const ImVec4& c) {
    return c.x * 0.30f + c.y * 0.59f + c.z * 0.11f > 0.52f ? ImVec4(0.07f, 0.05f, 0.11f, 1) : ImVec4(1, 1, 1, 1);
}
ImVec4 hex_col(const string& s, const ImVec4& other) {
    unsigned r, g, b;
    if (s.size() != 7 || sscanf(s.c_str(), "#%02x%02x%02x", &r, &g, &b) != 3) return other;
    return ImVec4(r / 255.f, g / 255.f, b / 255.f, 1);
}

const vector<InkColour>& ink_colours() {
    static const vector<InkColour> v = {
        {"lime", COL_INK, ImVec4(0.27f, 0.93f, 0.55f, 1)},
        {"pink", COL_PINK, ImVec4(1.f, 0.50f, 0.36f, 1)},
        {"cyan", COL_CYAN, ImVec4(0.36f, 0.56f, 1.f, 1)},
        {"purple", ImVec4(0.68f, 0.52f, 1.f, 1), ImVec4(1.f, 0.40f, 0.84f, 1)},
        {"orange", ImVec4(1.f, 0.66f, 0.16f, 1), ImVec4(1.f, 0.40f, 0.40f, 1)},
        {"mint", ImVec4(0.36f, 0.97f, 0.76f, 1), ImVec4(0.20f, 0.76f, 0.98f, 1)},
    };
    return v;
}
static Theme g_theme{COL_INK, ImVec4(0.27f, 0.93f, 0.55f, 1)};
static bool g_fest = false;
static ImVec4 g_fest_a, g_fest_b;
const Theme& theme() { return g_theme; }
void theme_fest(bool on, const ImVec4& a, const ImVec4& b) { g_fest = on; g_fest_a = a; g_fest_b = b; }
static ImVec4 on_dark(ImVec4 c) {   // a team's colour as an accent: a dark blue or red would not be read on our dark panels
    const float least = 0.42f;
    auto lum = [&] { return c.x * 0.30f + c.y * 0.59f + c.z * 0.11f; };
    float top = std::max({c.x, c.y, c.z}), l = lum();
    if (l >= least) return c;
    if (top > 0.01f) {   // (first more vivid, then paler)
        float k = std::min(1 / top, least / std::max(l, 0.001f));
        c = ImVec4(c.x * k, c.y * k, c.z * k, c.w);
        l = lum();
    }
    return l >= least ? c : mix(c, ImVec4(1, 1, 1, c.w), (least - l) / (1 - l));
}
void theme_frame() {
    Theme want{ink_colours()[0].a, ink_colours()[0].b};
    string id = C.get("ink", "lime");
    for (auto& c : ink_colours())
        if (id == c.id) want = {c.a, c.b};
    if (g_fest && C.on("fest_colours", true)) want = {on_dark(g_fest_a), on_dark(g_fest_b)};
    float* cur = &g_theme.a.x;
    const float* w = &want.a.x;
    for (int i = 0; i < 8; i++) cur[i] = anim::to(0x7E3E0000u + (ImGuiID)i, w[i], 5.f);
    ImVec4* c = ImGui::GetStyle().Colors;
    c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrab] = c[ImGuiCol_PlotHistogram] = c[ImGuiCol_NavCursor] = g_theme.a;
    c[ImGuiCol_TextSelectedBg] = alpha(g_theme.a, 0.35f);
}

// ---------------------------------------------------------------- style and fonts
ImFont *F_reg, *F_bold, *F_black, *F_ico;

void style() {
    ImGuiStyle s;
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = px(22); s.ChildRounding = px(18); s.PopupRounding = px(16); s.FrameRounding = px(12); s.GrabRounding = px(12);
    s.ScrollbarRounding = px(6); s.ScrollbarSize = px(12); s.FramePadding = ImVec2(px(14), px(9)); s.ItemSpacing = ImVec2(px(10), px(10));
    s.ItemInnerSpacing = ImVec2(px(8), px(6)); s.WindowPadding = ImVec2(px(20), px(18));
    s.WindowBorderSize = 1; s.ChildBorderSize = 0; s.PopupBorderSize = 1; s.FrameBorderSize = 0; s.DisabledAlpha = 0.45f;
    s.CircleTessellationMaxError = 0.2f; s.CurveTessellationTol = 1.f;
    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0, 0, 0, 0);   // (backdrop.cpp draws what is behind)
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = ImVec4(0.125f, 0.098f, 0.196f, 0.985f);
    c[ImGuiCol_Border] = ImVec4(1, 1, 1, 0.10f);
    c[ImGuiCol_FrameBg] = ImVec4(1, 1, 1, 0.07f); c[ImGuiCol_FrameBgHovered] = ImVec4(1, 1, 1, 0.11f); c[ImGuiCol_FrameBgActive] = ImVec4(1, 1, 1, 0.14f);
    c[ImGuiCol_Button] = ImVec4(1, 1, 1, 0.08f); c[ImGuiCol_ButtonHovered] = ImVec4(1, 1, 1, 0.14f); c[ImGuiCol_ButtonActive] = ImVec4(1, 1, 1, 0.20f);
    c[ImGuiCol_Header] = ImVec4(1, 1, 1, 0.09f); c[ImGuiCol_HeaderHovered] = ImVec4(1, 1, 1, 0.13f); c[ImGuiCol_HeaderActive] = ImVec4(1, 1, 1, 0.18f);
    c[ImGuiCol_Separator] = COL_LINE;
    c[ImGuiCol_Text] = COL_TEXT; c[ImGuiCol_TextDisabled] = COL_DIM;
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0); c[ImGuiCol_ScrollbarGrab] = ImVec4(1, 1, 1, 0.14f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(1, 1, 1, 0.24f); c[ImGuiCol_ScrollbarGrabActive] = ImVec4(1, 1, 1, 0.32f);
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.04f, 0.02f, 0.08f, 0.70f);
    s.FontSizeBase = px(19);
    ImGui::GetStyle() = s;
}

void load_fonts() {   // (embedded; glyphs are drawn when they are first needed, any size)
    ImGuiIO& io = ImGui::GetIO();
    auto add = [&](const unsigned char* d, size_t n, bool merge, float dy, float scale) {
        ImFontConfig cfg;
        cfg.FontDataOwnedByAtlas = false;
        cfg.MergeMode = merge;
        cfg.GlyphOffset.y = dy;
        cfg.ExtraSizeScale = scale;
        return io.Fonts->AddFontFromMemoryTTF((void*)d, (int)n, 20.f, &cfg);
    };
    auto text = [&](const unsigned char* d, size_t n, const unsigned char* jp, size_t jn) {
        ImFont* f = add(d, n, false, 0, 1);
        add(k_font_icons, k_font_icons_len, true, 2.7f, 0.94f);          // (centred on the capitals)
        add(jp, jn, true, 0, 1.1f);
        add(k_font_other, k_font_other_len, true, 0, 1);                  // (Greek, Vietnamese... in players' names)
        if (jp != k_font_jp) add(k_font_jp, k_font_jp_len, true, 0, 1.1f);   // (the characters the bold cut does not have)
        return f;
    };
    F_reg = text(k_font_reg, k_font_reg_len, k_font_jp, k_font_jp_len);
    F_bold = text(k_font_bold, k_font_bold_len, k_font_jp_bold, k_font_jp_bold_len);
    F_black = text(k_font_black, k_font_black_len, k_font_jp_bold, k_font_jp_bold_len);
    F_ico = add(k_font_icons_fill, k_font_icons_fill_len, false, 0, 1);
}

Font::Font(Txt t) {
    struct { ImFont* f; float s; } v[] = {{F_reg, 14.5f}, {F_reg, 16.5f}, {F_reg, 19}, {F_bold, 19}, {F_bold, 22}, {F_black, 28}, {F_black, 40}, {F_black, 64}};
    ImGui::PushFont(v[t].f, px(v[t].s));
}

// ---------------------------------------------------------------- effects: small pictures made at the first use
static SDL_Texture* g_fx[FX_COUNT];
void fx_free() {
    for (auto& t : g_fx) {
        if (t) SDL_DestroyTexture(t);
        t = nullptr;
    }
}
SDL_Texture* texture_from_rgba(const void* p, int w, int h) {
    SDL_Texture* t = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
    if (!t) return nullptr;
    SDL_UpdateTexture(t, nullptr, p, w * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
    return t;
}
static float smin(float a, float b, float k) {   // (the union of two shapes, melted together)
    float h = std::max(k - std::fabs(a - b), 0.f) / k;
    return std::min(a, b) - h * h * k * 0.25f;
}
static SDL_Texture* make_fx(Fx id) {
    const int n = id == FX_SHADOW ? 64 : 256;
    vector<uint8_t> px4((size_t)(n * n) * 4, 255);
    struct Lobe { float x, y, r0, r1; };
    vector<Lobe> lobes;
    vector<ImVec4> drops;
    float core = 0.40f;
    if (id >= FX_SPLAT0 && id <= FX_SPLAT3) {
        uint32_t s = 0x9E37u * (uint32_t)(id + 3) + 77u;
        auto rnd = [&] { s = s * 1664525u + 1013904223u; return (float)((s >> 8) & 0xffff) / 65535.f; };
        int k = 9 + (id - FX_SPLAT0) * 2;
        for (int i = 0; i < k; i++) {
            float an = (i + 0.35f * (rnd() - 0.5f)) * 6.2832f / k, d = 0.50f + 0.34f * rnd();
            lobes.push_back({std::cos(an) * d, std::sin(an) * d, 0.045f + 0.03f * rnd(), 0.055f + 0.075f * rnd()});
            if (rnd() > 0.45f) {
                float d2 = std::min(0.90f, d + 0.16f + 0.10f * rnd()), an2 = an + 0.10f * (rnd() - 0.5f);
                drops.push_back(ImVec4(std::cos(an2) * d2, std::sin(an2) * d2, 0.020f + 0.03f * rnd(), 0));
            }
        }
        core = 0.38f + 0.04f * rnd();
    }
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            float u = (x + 0.5f) / n * 2 - 1, v = (y + 0.5f) / n * 2 - 1, a = 0;
            if (id == FX_GLOW) {
                float r = std::min(1.f, std::sqrt(u * u + v * v));
                a = (1 - r) * (1 - r) * (1 + 2 * r) * 0.9f;   // (smooth to 0 at the edge)
            } else if (id == FX_SHADOW) {   // (the soft outline of a rounded square: the middle half is full)
                float dx = std::max(std::fabs(u) - 0.42f, 0.f), dy = std::max(std::fabs(v) - 0.42f, 0.f), d = std::min(1.f, std::sqrt(dx * dx + dy * dy) / 0.58f);
                a = (1 - d) * (1 - d) * (1 + 2 * d);
            } else if (id == FX_DOTS) {     // (halftone: dots that shrink away from the corner)
                const int c = 16;
                float cx = (x / c + 0.5f) * c, cy = (y / c + 0.5f) * c, far = (cx + cy) / (1.15f * n);
                float r = std::max(0.f, 1 - far) * c * 0.62f, d = std::hypot(x + 0.5f - cx, y + 0.5f - cy);
                a = std::clamp(r - d + 0.5f, 0.f, 1.f);
            } else {
                float d = std::hypot(u, v) - core;
                for (auto& l : lobes) {
                    float L = l.x * l.x + l.y * l.y, h = std::clamp((u * l.x + v * l.y) / L, 0.f, 1.f);
                    d = smin(d, std::hypot(u - l.x * h, v - l.y * h) - l.r0, 0.16f);
                    d = smin(d, std::hypot(u - l.x, v - l.y) - l.r1, 0.07f);
                }
                for (auto& q : drops) d = std::min(d, std::hypot(u - q.x, v - q.y) - q.z);
                a = std::clamp(0.5f - d * n / 2, 0.f, 1.f);
            }
            px4[(size_t)(y * n + x) * 4 + 3] = (uint8_t)std::lround(a * 255);
        }
    SDL_Texture* t = texture_from_rgba(px4.data(), n, n);
    if (t && id == FX_GLOW) SDL_SetTextureBlendMode(t, SDL_BLENDMODE_ADD);
    return t;
}
static SDL_Texture* fx(Fx id) {
    if (!g_fx[id]) g_fx[id] = make_fx(id);
    return g_fx[id];
}

// While one of these lives, ink, dots and glows are cut by the card's rounded corners (a clip rectangle would leave them square).
static vector<ImVec2> g_round;
Rounded::Rounded(ImDrawList* dl, ImVec2 a, ImVec2 b, float round) {
    dl->PathRect(a, b, round);
    g_round.assign(dl->_Path.Data, dl->_Path.Data + dl->_Path.Size);
    dl->PathClear();
}
Rounded::~Rounded() { g_round.clear(); }
static void fx_image(ImDrawList* dl, SDL_Texture* t, ImVec2 c, ImVec2 ux, ImVec2 uy, ImU32 col, bool fx_ = false, bool fy = false) {   // ux, uy: from the middle to the sides
    float r2 = ux.x * ux.x + ux.y * ux.y, q2 = uy.x * uy.x + uy.y * uy.y;
    if (r2 < 0.01f || q2 < 0.01f || !(col & IM_COL32_A_MASK)) return;
    auto uv = [&](ImVec2 l) { return ImVec2(0.5f + (fx_ ? -0.5f : 0.5f) * l.x, 0.5f + (fy ? -0.5f : 0.5f) * l.y); };
    auto at = [&](ImVec2 l) { return ImVec2(c.x + ux.x * l.x + uy.x * l.y, c.y + ux.y * l.x + uy.y * l.y); };
    if (g_round.empty()) {
        const ImVec2 q[4] = {ImVec2(-1, -1), ImVec2(1, -1), ImVec2(1, 1), ImVec2(-1, 1)};
        dl->AddImageQuad(tr(t), at(q[0]), at(q[1]), at(q[2]), at(q[3]), uv(q[0]), uv(q[1]), uv(q[2]), uv(q[3]), col);
        return;
    }
    static vector<ImVec2> v, w;   // the box, seen from the image (-1 … 1), cut by its four sides
    v.clear();
    for (ImVec2 p : g_round) {
        p.x -= c.x; p.y -= c.y;
        v.push_back(ImVec2((p.x * ux.x + p.y * ux.y) / r2, (p.x * uy.x + p.y * uy.y) / q2));
    }
    for (int side = 0; side < 4 && v.size() > 2; side++) {
        auto in = [&](ImVec2 p) { return 1 - (side == 0 ? p.x : side == 1 ? -p.x : side == 2 ? p.y : -p.y); };
        w.clear();
        for (size_t i = 0; i < v.size(); i++) {
            ImVec2 p = v[i], n = v[(i + 1) % v.size()];
            float dp = in(p), dn = in(n);
            if (dp >= 0) w.push_back(p);
            if ((dp >= 0) != (dn >= 0)) { float k = dp / (dp - dn); w.push_back(ImVec2(p.x + (n.x - p.x) * k, p.y + (n.y - p.y) * k)); }
        }
        v.swap(w);
    }
    if (v.size() < 3) return;
    dl->PushTexture(tr(t));
    dl->PrimReserve((int)(v.size() - 2) * 3, (int)v.size());
    unsigned base = dl->_VtxCurrentIdx;
    for (size_t i = 2; i < v.size(); i++) dl->PrimWriteIdx((ImDrawIdx)base), dl->PrimWriteIdx((ImDrawIdx)(base + i - 1)), dl->PrimWriteIdx((ImDrawIdx)(base + i));
    for (ImVec2 l : v) dl->PrimWriteVtx(at(l), uv(l), col);
    dl->PopTexture();
}
void fx_glow(ImDrawList* dl, ImVec2 c, float r, const ImVec4& co, float a) {
    if (a > 0.003f) fx_image(dl, fx(FX_GLOW), c, ImVec2(r, 0), ImVec2(0, r), U(ImVec4(co.x, co.y, co.z, 1), a));
}
void fx_shadow(ImDrawList* dl, ImVec2 a, ImVec2 b, float round, float spread, float al) {   // nine pieces, the corners not stretched
    ImTextureRef t = tr(fx(FX_SHADOW));
    ImU32 c = U(ImVec4(0.02f, 0.01f, 0.05f, 1), al);
    float e = std::min({spread + round, (b.x - a.x) / 2 + spread, (b.y - a.y) / 2 + spread});
    float xs[4] = {a.x - spread, a.x - spread + e, b.x + spread - e, b.x + spread}, ys[4] = {a.y - spread, a.y - spread + e, b.y + spread - e, b.y + spread};
    const float uv[4] = {0, 0.5f, 0.5f, 1}, in[2] = {0.485f, 0.515f};   // (the middle: a little width, the software renderer needs some)
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++)
            if (xs[i + 1] > xs[i] && ys[j + 1] > ys[j]) dl->AddImage(t, ImVec2(xs[i], ys[j]), ImVec2(xs[i + 1], ys[j + 1]), ImVec2(i == 1 ? in[0] : uv[i], j == 1 ? in[0] : uv[j]), ImVec2(i == 1 ? in[1] : uv[i + 1], j == 1 ? in[1] : uv[j + 1]), c);
}
void fx_splat(ImDrawList* dl, ImVec2 c, float r, const ImVec4& co, int which, float rot, float a) {
    float s = std::sin(rot) * r, k = std::cos(rot) * r;
    fx_image(dl, fx((Fx)(FX_SPLAT0 + (which & 3))), c, ImVec2(k, s), ImVec2(-s, k), U(co, a));
}
void fx_dots(ImDrawList* dl, ImVec2 q, float s, const ImVec4& co, float a, bool fx_, bool fy) {
    fx_image(dl, fx(FX_DOTS), ImVec2(fx_ ? q.x - s / 2 : q.x + s / 2, fy ? q.y - s / 2 : q.y + s / 2), ImVec2(s / 2, 0), ImVec2(0, s / 2), U(co, a), fx_, fy);
}
void grad_rect(ImDrawList* dl, ImVec2 a, ImVec2 b, const ImVec4& c0, const ImVec4& c1, float round, bool hor, int flags) {
    if (b.x - a.x < 0.5f || b.y - a.y < 0.5f) return;   // (nothing to see; a gradient of no length gives no colour)
    int v0 = dl->VtxBuffer.Size;
    if (c0.w == c1.w) {
        dl->AddRectFilled(a, b, U(c0), round, flags);
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, a, hor ? ImVec2(b.x, a.y) : ImVec2(a.x, b.y), U(c0) | IM_COL32_A_MASK, U(c1) | IM_COL32_A_MASK);
    } else {   // (the alpha changes too: no rounding)
        ImU32 u0 = U(c0), u1 = U(c1);
        dl->AddRectFilledMultiColor(a, b, u0, hor ? u1 : u0, u1, hor ? u0 : u1);
    }
}
void text_at(ImDrawList* dl, ImVec2 p, ImU32 c, const string& s) { dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), p, c, s.c_str(), s.c_str() + s.size()); }
void text_center(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 c, const string& s) {
    ImVec2 t = ImGui::CalcTextSize(s.c_str());
    text_at(dl, ImVec2(std::floor((a.x + b.x - t.x) / 2), std::floor((a.y + b.y - t.y) / 2)), c, s);
}
static bool line_icon(const char* i) {   // (their filled shape is a square with the sign in it, or thin lines)
    static const std::set<string> all = {ICO_X, ICO_CHECK, ICO_PLUS, ICO_MINUS, ICO_LINK, ICO_DOTS_THREE, ICO_DOTS_THREE_VERTICAL, ICO_LIST, ICO_PULSE, ICO_SCRIBBLE_LOOP, ICO_WAVEFORM, ICO_TEXT_AA,
        ICO_TRANSLATE, ICO_CARET_LEFT, ICO_CARET_RIGHT, ICO_CARET_UP, ICO_CARET_DOWN, ICO_ARROW_LEFT, ICO_ARROW_RIGHT, ICO_ARROW_SQUARE_OUT, ICO_ARROWS_OUT, ICO_ARROWS_LEFT_RIGHT, ICO_ARROWS_CLOCKWISE,
        ICO_ARROW_CLOCKWISE, ICO_ARROW_COUNTER_CLOCKWISE, ICO_DOWNLOAD_SIMPLE, ICO_UPLOAD_SIMPLE, ICO_SIGN_IN, ICO_SIGN_OUT, ICO_PATH, ICO_SLIDERS_HORIZONTAL, ICO_POWER, ICO_MAGNIFYING_GLASS, ICO_CROSSHAIR, ICO_SPINNER_GAP, ICO_SWAP};
    return all.count(i) > 0;
}
void icon_at(ImDrawList* dl, ImVec2 c, float size, ImU32 co, const char* icon, bool filled) {
    if (filled && line_icon(icon)) filled = false, size *= 0.92f;
    float s = std::max(1.f, px(size));
    ImFont* f = filled ? F_ico : F_reg;
    ImVec2 t = f->CalcTextSizeA(s, FLT_MAX, 0, icon);
    dl->AddText(f, s, ImVec2(std::floor(c.x - t.x / 2 + 0.5f), std::floor(c.y - s / 2 + (filled ? 0 : s * 0.02f) + 0.5f)), co, icon);
}
string elide(const string& s, float w) {
    if (ImGui::CalcTextSize(s.c_str()).x <= w) return s;
    string o = s;
    while (!o.empty()) {
        do o.pop_back();
        while (!o.empty() && ((unsigned char)o.back() & 0xC0) == 0x80);   // (UTF-8: a whole character)
        if (!o.empty() && ((unsigned char)o.back() & 0xC0) == 0xC0) o.pop_back();
        if (ImGui::CalcTextSize((o + "…").c_str()).x <= w) break;
    }
    return trim(o) + "…";
}
void picture(ImDrawList* dl, SDL_Texture* t, ImVec2 a, ImVec2 b, float round, ImU32 tint, int flags) {
    float w = 1, h = 1, bw = b.x - a.x, bh = b.y - a.y;
    if (!t || bw <= 0 || bh <= 0) return;
    SDL_GetTextureSize(t, &w, &h);
    float k = std::max(bw / w, bh / h), u = bw / (w * k) / 2, v = bh / (h * k) / 2;
    float al = ImGui::GetStyle().Alpha;
    tint = (tint & ~IM_COL32_A_MASK) | ((ImU32)(((tint >> IM_COL32_A_SHIFT) & 255) * al) << IM_COL32_A_SHIFT);
    dl->AddImageRounded(tr(t), a, b, ImVec2(0.5f - u, 0.5f - v), ImVec2(0.5f + u, 0.5f + v), tint, round, flags);
}
void picture_fit(ImDrawList* dl, SDL_Texture* t, ImVec2 a, ImVec2 b, ImU32 tint) {
    float w = 1, h = 1;
    if (!t) return;
    SDL_GetTextureSize(t, &w, &h);
    float k = std::min((b.x - a.x) / w, (b.y - a.y) / h);
    ImVec2 c((a.x + b.x) / 2, (a.y + b.y) / 2);
    picture(dl, t, ImVec2(c.x - w * k / 2, c.y - h * k / 2), ImVec2(c.x + w * k / 2, c.y + h * k / 2), 0, tint);
}
Tilt::~Tilt() {
    float s = std::sin(deg * 0.0174533f), k = std::cos(deg * 0.0174533f);
    for (int i = first; i < dl->VtxBuffer.Size; i++) {
        ImVec2& p = dl->VtxBuffer[i].pos;
        float x = p.x - c.x, y = p.y - c.y;
        p = ImVec2(c.x + x * k - y * s, c.y + x * s + y * k);
    }
}

// ---------------------------------------------------------------- controls
static string shown(const char* label) {
    const char* h = strstr(label, "##");
    return h ? string(label, h) : string(label);
}
void gap(float h) {   // (h more than the usual space)
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + px(h) - ImGui::GetStyle().ItemSpacing.y);
    ImGui::Dummy(ImVec2(0, 0));
}
// Not SetCursorScreenPos() alone after the last item: at 125 % or 150 % the point falls between two pixels, just past what
// ImGui counted, and it then shows its red message for programmers over the page.
void row_end(ImVec2 at, float w) {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0));
    ImGui::SetCursorScreenPos(ImVec2(at.x, std::floor(at.y)));
    ImGui::Dummy(ImVec2(w, 0));
    ImGui::PopStyleVar();
}
void label_dim(const string& s, Txt t) {
    Font f(t);
    ImGui::PushStyleColor(ImGuiCol_Text, COL_DIM);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(s.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}
void tip(const char* text) {
    if (!text || !*text || !ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled)) return;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(12), px(8)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, px(10));
    if (ImGui::BeginTooltip()) {
        {
            Font f(T_SMALL);
            ImGui::PushTextWrapPos(px(340));
            ImGui::TextUnformatted(text);
            ImGui::PopTextWrapPos();
        }
        ImGui::EndTooltip();
    }
    ImGui::PopStyleVar(2);
}

float btn_width(const char* label, bool icon, bool small) {
    ImGui::PushFont(F_bold, px(small ? 16.5f : 19));
    float w = ImGui::CalcTextSize(label, nullptr, true).x + px(small ? 28 : 40) + (icon ? px(small ? 22 : 28) : 0);
    ImGui::PopFont();
    return w;
}
void flow(const char* label, bool icon, bool small) {
    float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + btn_width(label, icon, small) <= right + 1) ImGui::SameLine();
}
float fit_size(const string& s, ImFont* f, float size, float w) {
    float z = size;
    for (; z > size * 0.78f; z -= 0.5f) {
        Font t(f, z);
        if (ImGui::CalcTextSize(s.c_str()).x <= w) break;
    }
    return z;
}
void text_fit(ImDrawList* dl, ImVec2 p, ImU32 c, const string& s, ImFont* f, float size, float w) {
    float z = fit_size(s, f, size, w);
    Font t(f, z);
    text_at(dl, ImVec2(p.x, p.y + px(size - z) / 2), c, elide(s, w));
}
bool btn(const char* label, const char* icon, BtnKind k, ImVec2 size, bool small) {
    string s = shown(label);
    ImGui::PushFont(F_bold, px(small ? 16.5f : 19));
    ImVec2 ts = ImGui::CalcTextSize(s.c_str());
    float isz = small ? 18.f : 21.f, iw = icon ? px(isz + (s.empty() ? 0 : 7)) : 0;
    if (size.x == 0) size.x = ts.x + iw + px(small ? 28 : 40);
    else if (size.x < 0) size.x = ImGui::GetContentRegionAvail().x + size.x + 1;
    if (size.y == 0) size.y = px(small ? 34 : 44);
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool r = ImGui::InvisibleButton(label, size, ImGuiButtonFlags_EnableNav);
    ImGuiID id = ImGui::GetItemID();
    float h = anim::to(id, ImGui::IsItemHovered() ? 1.f : 0.f), d = anim::spring(id + 1, ImGui::IsItemActive() ? 1.f : 0.f, 500, 26);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float in = px(1.5f) * d;
    ImVec2 a(p.x + in, p.y + in - px(1) * h), b(p.x + size.x - in, p.y + size.y - in - px(1) * h);
    float round = std::min(size.y / 2, px(16));
    ImVec4 text = COL_TEXT;
    const Theme& th = theme();
    switch (k) {
    case B_INK: case B_SECOND: case B_DANGER: case B_DISCORD: {
        ImVec4 c0 = k == B_INK ? th.a : k == B_SECOND ? COL_PURPLE : k == B_DANGER ? COL_BAD : ImVec4(0.345f, 0.396f, 0.949f, 1);
        ImVec4 c1 = k == B_INK ? th.b : k == B_SECOND ? COL_PINK : lighter(c0, -0.12f);
        if (h > 0.01f) fx_shadow(dl, a, ImVec2(b.x, b.y + px(3)), round, px(12), 0.35f * h);
        grad_rect(dl, a, b, lighter(c0, 0.14f * h), lighter(c1, 0.14f * h), round);
        text = over(mix(c0, c1, 0.5f));
        break;
    }
    case B_GHOST:
        if (h > 0.01f) dl->AddRectFilled(a, b, U(ImVec4(1, 1, 1, 0.08f * h)), round);
        text = mix(COL_DIM, COL_TEXT, h);
        break;
    default:
        dl->AddRectFilled(a, b, U(ImVec4(1, 1, 1, 0.09f + 0.07f * h)), round);
        dl->AddRect(a, b, U(ImVec4(1, 1, 1, 0.08f + 0.08f * h)), round, px(1), 0);
    }
    float x = std::floor((a.x + b.x - ts.x - iw) / 2), y = (a.y + b.y) / 2;
    dl->PushClipRect(a, b, true);
    if (icon) icon_at(dl, ImVec2(x + px(isz) / 2, y), isz, U(text), icon);
    text_at(dl, ImVec2(x + iw, std::floor(y - ts.y / 2)), U(text), s);
    dl->PopClipRect();
    ImGui::PopFont();
    return r;
}
bool icon_btn(const char* id, const char* icon, const char* tt, float size, bool on, const ImVec4* tint) {
    ImVec2 p = ImGui::GetCursorScreenPos(), s(px(size), px(size));
    bool r = ImGui::InvisibleButton(id, s, ImGuiButtonFlags_EnableNav);
    ImGuiID k = ImGui::GetItemID();
    float h = anim::to(k, ImGui::IsItemHovered() || on ? 1.f : 0.f), sc = std::max(0.3f, anim::spring(k ^ 0x5C0A1E55u, ImGui::IsItemActive() ? 0.86f : 1.f, 520, 20));   // (its own key: k + 1 is 0 at rest for the other buttons)
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 c(p.x + s.x / 2, p.y + s.y / 2);
    dl->AddRectFilled(p, ImVec2(p.x + s.x, p.y + s.y), U(ImVec4(1, 1, 1, 0.05f + 0.10f * h)), px(size) * 0.36f);
    icon_at(dl, c, size * 0.54f * sc, U(tint ? *tint : on ? theme().a : mix(COL_DIM, COL_TEXT, 0.35f + 0.65f * h)), icon);
    tip(tt);
    return r;
}
bool toggle(const char* id, bool* v) {
    ImVec2 p = ImGui::GetCursorScreenPos(), s(px(50), px(28));
    bool r = ImGui::InvisibleButton(id, s, ImGuiButtonFlags_EnableNav);
    if (r) *v = !*v;
    ImGuiID k = ImGui::GetItemID();
    float x = anim::spring(k, *v ? 1.f : 0.f, 420, 26), h = anim::to(k + 1, ImGui::IsItemHovered() ? 1.f : 0.f), c = std::clamp(x, 0.f, 1.f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 b(p.x + s.x, p.y + s.y);
    grad_rect(dl, p, b, mix(ImVec4(0.27f, 0.23f, 0.37f, 1), theme().a, c), mix(ImVec4(0.27f, 0.23f, 0.37f, 1), theme().b, c), s.y / 2);
    float R = s.y / 2 - px(3.5f) + px(1) * h;
    dl->AddCircleFilled(ImVec2(p.x + s.y / 2 + (s.x - s.y) * x, p.y + s.y / 2), R, U(mix(ImVec4(0.86f, 0.83f, 0.93f, 1), ImVec4(1, 1, 1, 1), c)), 32);
    return r;
}
bool segmented(const char* id, const vector<string>& items, int* sel, float width, float height) {
    ImGui::PushID(id);
    ImGui::PushFont(F_bold, px(height >= 48 ? 18.5f : 17));
    size_t n = items.size();
    vector<float> w(n);
    float total = 0, pad = px(height * 0.45f), H = px(height), m = px(4);
    for (size_t i = 0; i < n; i++) total += w[i] = ImGui::CalcTextSize(items[i].c_str()).x + pad * 2;
    if (width < 0 || (width == 0 && total + 2 * m > ImGui::GetContentRegionAvail().x)) width = ImGui::GetContentRegionAvail().x / g_scale;
    if (width > 0) {
        float k = (px(width) - 2 * m - total) / (float)n;
        for (auto& x : w) x += k;
        total = px(width) - 2 * m;
    }
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 e(p.x + total + 2 * m, p.y + H);
    dl->AddRectFilled(p, e, U(ImVec4(0.05f, 0.03f, 0.09f, 0.62f)), H / 2);
    dl->AddRect(p, e, U(ImVec4(1, 1, 1, 0.10f)), H / 2, px(1), 0);
    float sx = 0;
    for (int i = 0; i < *sel && i < (int)n; i++) sx += w[(size_t)i];
    ImGuiID k = ImGui::GetID("slide");
    if (n) {
        float x = anim::spring(k, sx, 340, 27), ww = anim::to(k + 1, w[(size_t)std::clamp(*sel, 0, (int)n - 1)], 18);
        grad_rect(dl, ImVec2(p.x + m + x, p.y + m), ImVec2(p.x + m + x + ww, e.y - m), theme().a, theme().b, (H - 2 * m) / 2);
    }
    bool changed = false;
    float x = p.x + m;
    for (size_t i = 0; i < n; i++) {
        ImGui::SetCursorScreenPos(ImVec2(x, p.y));
        ImGui::PushID((int)i);
        if (ImGui::InvisibleButton("##s", ImVec2(w[i], H), ImGuiButtonFlags_EnableNav) && *sel != (int)i) *sel = (int)i, changed = true;
        float on = anim::to(ImGui::GetItemID(), *sel == (int)i ? 1.f : 0.f, 16), h = anim::to(ImGui::GetItemID() + 1, ImGui::IsItemHovered() ? 1.f : 0.f);
        text_center(dl, ImVec2(x, p.y), ImVec2(x + w[i], e.y), U(mix(mix(COL_DIM, COL_TEXT, h), over(mix(theme().a, theme().b, 0.5f)), on)), elide(items[i], w[i] - px(8)));
        ImGui::PopID();
        x += w[i];
    }
    ImGui::PopFont();
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(e.x - p.x, H));
    ImGui::PopID();
    return changed;
}
bool slider(const char* id, float* v, float mn, float mx, const char* fmt, float width) {
    float H = px(32), vw = px(58);
    if (width <= 0) width = ImGui::GetContentRegionAvail().x + width;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(width, H), ImGuiButtonFlags_EnableNav);
    bool changed = false;
    float bw = width - vw, r = px(9), f = std::clamp((*v - mn) / (mx - mn), 0.f, 1.f), nv = *v;
    if (ImGui::IsItemActive() && ImGui::IsMouseDown(0)) nv = mn + (mx - mn) * std::clamp((ImGui::GetIO().MousePos.x - p.x - r) / (bw - 2 * r), 0.f, 1.f);
    if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible) {   // (keyboard, controller)
        float st = (mx - mn) / 40;
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft)) nv = std::max(mn, *v - st);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight)) nv = std::min(mx, *v + st);
        ImGui::SetItemKeyOwner(ImGuiKey_LeftArrow);
        ImGui::SetItemKeyOwner(ImGuiKey_RightArrow);
    }
    if (nv != *v) *v = nv, changed = true;
    ImGuiID k = ImGui::GetItemID();
    float x = anim::to(k, f, ImGui::IsItemActive() ? 40.f : 16.f), h = anim::to(k + 1, ImGui::IsItemHovered() || ImGui::IsItemActive() ? 1.f : 0.f), cy = p.y + H / 2;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float gx = p.x + r + (bw - 2 * r) * x;
    dl->AddRectFilled(ImVec2(p.x, cy - px(4)), ImVec2(p.x + bw, cy + px(4)), U(ImVec4(1, 1, 1, 0.12f)), px(4));
    grad_rect(dl, ImVec2(p.x, cy - px(4)), ImVec2(gx, cy + px(4)), theme().a, theme().b, px(4));
    dl->AddCircleFilled(ImVec2(gx, cy), r + px(2) * h, U(ImVec4(1, 1, 1, 1)), 32);
    dl->AddCircleFilled(ImVec2(gx, cy), px(4), U(theme().b), 24);
    char b[32];
    snprintf(b, sizeof b, fmt, *v);
    if (fmt_dec(0.5, 1)[1] == ',')
        for (char* c = b; *c; c++)
            if (*c == '.') *c = ',';
    Font ft(F_bold, 17);
    ImVec2 ts = ImGui::CalcTextSize(b);
    text_at(dl, ImVec2(p.x + width - ts.x, cy - ts.y / 2), U(COL_TEXT), b);
    return changed;
}
bool combo(const char* id, const vector<std::pair<string, string>>& items, string& v, float width) {
    ImGui::PushID(id);
    float H = px(40);
    if (width <= 0) width = ImGui::GetContentRegionAvail().x + width;
    ImVec2 p = ImGui::GetCursorScreenPos(), e(p.x + width, p.y + H);
    if (ImGui::InvisibleButton("##b", ImVec2(width, H), ImGuiButtonFlags_EnableNav)) ImGui::OpenPopup("##l");
    bool open = ImGui::IsPopupOpen("##l"), changed = false;
    ImGuiID k = ImGui::GetItemID();
    float h = anim::to(k, ImGui::IsItemHovered() || open ? 1.f : 0.f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, e, U(ImVec4(1, 1, 1, 0.07f + 0.05f * h)), px(12));
    dl->AddRect(p, e, U(mix(ImVec4(1, 1, 1, 0.09f), alpha(theme().a, 0.8f), open ? 1.f : 0.25f * h)), px(12), px(1.2f), 0);
    string cur = v;
    for (auto& i : items)
        if (i.first == v) cur = i.second;
    ImVec2 ts = ImGui::CalcTextSize(cur.c_str());
    text_at(dl, ImVec2(p.x + px(14), p.y + (H - ts.y) / 2), U(COL_TEXT), elide(cur, width - px(50)));
    icon_at(dl, ImVec2(e.x - px(20), p.y + H / 2), 17, U(COL_DIM), open ? ICO_CARET_UP : ICO_CARET_DOWN, false);
    ImGui::SetNextWindowPos(ImVec2(p.x, e.y + px(6)));
    ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0), ImVec2(std::max(width, px(260)), px(340)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(7), px(7)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, px(2)));
    if (ImGui::BeginPopup("##l")) {
        for (size_t i = 0; i < items.size(); i++) {
            ImGui::PushID((int)i);
            ImVec2 q = ImGui::GetCursorScreenPos();
            float rw = ImGui::GetContentRegionAvail().x, rh = px(36);
            if (ImGui::InvisibleButton("##i", ImVec2(std::max(rw, px(60)), rh), ImGuiButtonFlags_EnableNav)) {
                changed = v != items[i].first;
                v = items[i].first;
                ImGui::CloseCurrentPopup();
            }
            bool sel = v == items[i].first, hv = ImGui::IsItemHovered() || ImGui::IsItemFocused();
            if (sel && ImGui::IsWindowAppearing()) ImGui::SetScrollHereY();
            ImDrawList* pd = ImGui::GetWindowDrawList();
            if (hv) pd->AddRectFilled(q, ImVec2(q.x + rw, q.y + rh), U(ImVec4(1, 1, 1, 0.10f)), px(9));
            text_at(pd, ImVec2(q.x + px(10), q.y + (rh - ImGui::GetFontSize()) / 2), U(sel ? theme().a : COL_TEXT), elide(items[i].second, rw - px(38)));
            if (sel) icon_at(pd, ImVec2(q.x + rw - px(16), q.y + rh / 2), 17, U(theme().a), ICO_CHECK, false);
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
    ImGui::PopID();
    return changed;
}
bool input(const char* id, char* buf, size_t n, const char* hint, float width, int flags, ImGuiInputTextCallback each) {
    ImGui::SetNextItemWidth(width == 0 ? -1 : width);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(14), (px(40) - ImGui::GetFontSize()) / 2));
    bool r = ImGui::InputTextWithHint(id, hint ? hint : "", buf, n, flags, each);
    ImGui::PopStyleVar();
    ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    float f = anim::to(ImGui::GetItemID() + 7, ImGui::IsItemActive() ? 1.f : 0.f);
    ImGui::GetWindowDrawList()->AddRect(a, b, U(mix(ImVec4(1, 1, 1, 0.09f), theme().a, f)), px(12), px(1.2f + 0.6f * f), 0);
    return r;
}
bool check(const char* label, bool* v) {
    float H = px(30), s = px(24);
    ImVec2 p = ImGui::GetCursorScreenPos(), ts = ImGui::CalcTextSize(label, nullptr, true);
    bool r = ImGui::InvisibleButton(label, ImVec2(s + px(10) + ts.x, H), ImGuiButtonFlags_EnableNav);
    if (r) *v = !*v;
    ImGuiID k = ImGui::GetItemID();
    float on = anim::spring(k, *v ? 1.f : 0.f, 480, 24), h = anim::to(k + 1, ImGui::IsItemHovered() ? 1.f : 0.f), c = std::clamp(on, 0.f, 1.f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 a(p.x, p.y + (H - s) / 2), b(p.x + s, a.y + s);
    dl->AddRectFilled(a, b, U(ImVec4(1, 1, 1, 0.08f + 0.05f * h)), px(8));
    dl->AddRect(a, b, U(ImVec4(1, 1, 1, 0.18f + 0.12f * h)), px(8), px(1.4f), 0);
    if (c > 0.01f) {
        float in = s / 2 * (1 - on);
        grad_rect(dl, ImVec2(a.x + in, a.y + in), ImVec2(b.x - in, b.y - in), theme().a, theme().b, px(8) * c);
        icon_at(dl, ImVec2((a.x + b.x) / 2, (a.y + b.y) / 2), 17 * on, U(over(theme().a)), ICO_CHECK, false);
    }
    text_at(dl, ImVec2(b.x + px(10), p.y + (H - ts.y) / 2), U(COL_TEXT), shown(label));
    return r;
}
void sticker(const char* text, const ImVec4& c) {
    Font f(F_black, 20);
    ImVec2 ts = ImGui::CalcTextSize(text), p = ImGui::GetCursorScreenPos(), s(ts.x + px(24), ts.y + px(8));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    p.y += px(2);
    {
        Tilt t(dl, ImVec2(p.x, p.y + s.y / 2), -1.6f);
        dl->AddRectFilled(ImVec2(p.x + px(3), p.y + px(3)), ImVec2(p.x + s.x + px(3), p.y + s.y + px(3)), U(ImVec4(0, 0, 0, 0.35f)), px(9));
        dl->AddRectFilled(p, ImVec2(p.x + s.x, p.y + s.y), U(c), px(9));
        text_at(dl, ImVec2(p.x + px(12), p.y + px(4)), U(over(c)), text);
    }
    ImGui::Dummy(ImVec2(s.x + px(4), s.y + px(8)));
}
void tag(const char* text, const ImVec4& c, const char* icon) {
    Font f(F_bold, 15);
    ImVec2 ts = ImGui::CalcTextSize(text), p = ImGui::GetCursorScreenPos();
    float iw = icon ? px(19) : 0;
    ImVec2 s(ts.x + px(20) + iw, px(25));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + s.x, p.y + s.y), U(c, 0.20f), s.y / 2);
    if (icon) icon_at(dl, ImVec2(p.x + px(17), p.y + s.y / 2), 15, U(lighter(c, 0.15f)), icon);
    text_at(dl, ImVec2(p.x + px(10) + iw, p.y + (s.y - ts.y) / 2), U(lighter(c, 0.15f)), text);
    ImGui::Dummy(s);
}
void count_badge(ImDrawList* dl, ImVec2 c, int n) {
    if (n <= 0) return;
    Font f(F_bold, 13.5f);
    string s = n > 99 ? "99+" : std::to_string(n);
    ImVec2 ts = ImGui::CalcTextSize(s.c_str());
    float h = px(18), w = std::max(h, ts.x + px(10));
    ImVec2 a(c.x - w / 2, c.y - h / 2), b(c.x + w / 2, c.y + h / 2);
    dl->AddRectFilled(ImVec2(a.x - px(2), a.y - px(2)), ImVec2(b.x + px(2), b.y + px(2)), U(COL_BG), h);
    grad_rect(dl, a, b, COL_PINK, COL_BAD, h / 2);
    text_center(dl, a, b, U(ImVec4(1, 1, 1, 1)), s);
}
void spinner(ImDrawList* dl, ImVec2 c, float r, const ImVec4& co) {
    anim::wake(0.1f);
    float t = (float)anim::now() * 5.f;
    dl->PathArcTo(c, r, t, t + 4.4f, 28);
    dl->PathStroke(U(co), std::max(px(2), r * 0.22f), 0);
}
void ink_bar(ImDrawList* dl, ImVec2 a, ImVec2 b, float frac, const ImVec4& c0, const ImVec4& c1) {
    float H = b.y - a.y, W = b.x - a.x, r = H / 2;
    dl->AddRectFilled(a, b, U(ImVec4(1, 1, 1, 0.10f)), r);
    if (frac < 0) {   // (how far is not known: a band goes by)
        anim::wake(0.1f);
        float k = std::fmod((float)anim::now() * 0.55f, 1.35f) - 0.35f;
        float x0 = std::max(a.x, a.x + W * k), x1 = std::min(b.x, a.x + W * (k + 0.35f));
        if (x1 - x0 > H) grad_rect(dl, ImVec2(x0, a.y), ImVec2(x1, b.y), c0, c1, r);
        return;
    }
    float x = a.x + std::max(H, W * std::min(1.f, frac));
    if (frac <= 0) return;
    grad_rect(dl, a, ImVec2(x, b.y), c0, c1, r);
    if (frac < 1) {   // (a light runs along what is filled)
        anim::wake(0.1f);
        float k = std::fmod((float)anim::now() * 0.5f, 1.f), gx = a.x + (x - a.x) * k;
        dl->PushClipRect(a, ImVec2(x, b.y), true);
        fx_glow(dl, ImVec2(gx, (a.y + b.y) / 2), H * 3, ImVec4(1, 1, 1, 1), 0.35f * std::sin(k * 3.1416f));
        dl->PopClipRect();
    }
}
void centered(Txt t, const string& s, const ImVec4& co) {
    if (s.empty()) return;
    Font f(t);
    float w = ImGui::GetContentRegionAvail().x, mw = std::min(w, px(520));
    const char *q = s.c_str(), *e = q + s.size();
    while (q < e) {
        const char* n = ImGui::GetFont()->CalcWordWrapPosition(ImGui::GetFontSize(), q, e, mw);
        if (n == q) n++;
        ImVec2 ts = ImGui::CalcTextSize(q, n), o = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddText(ImVec2(std::floor(o.x + (w - ts.x) / 2), o.y), U(co), q, n);
        ImGui::Dummy(ImVec2(w, ts.y - ImGui::GetStyle().ItemSpacing.y + px(3)));
        for (q = n; q < e && (*q == ' ' || *q == '\n'); q++) {}
    }
}
void empty_state(const char* icon, const string& title, const string& text) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float w = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos(), c(p.x + w / 2, p.y + px(62));
    fx_splat(dl, c, px(62), COL_PURPLE, 1, 0.4f, 0.28f);
    icon_at(dl, c, 38, U(COL_TEXT, 0.92f), icon);
    ImGui::Dummy(ImVec2(w, px(126)));
    centered(T_H3, title, COL_TEXT);
    centered(T_SMALL, text, COL_DIM);
    gap(16);
}
void title_sub(const string& t, const string& s) {
    { Font f(T_H3); ImGui::TextUnformatted(t.c_str()); }
    if (!s.empty()) {
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() - px(7));
        label_dim(s);
    }
}
void avatar_draw(ImDrawList* dl, ImVec2 c, float r, SDL_Texture* t, const string& name, float a) {
    if (t) {
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * a);
        picture(dl, t, ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), r);
        ImGui::PopStyleVar();
        return;
    }
    uint32_t h = 2166136261u;   // (no picture yet: the first letter on a colour made from the name)
    for (unsigned char x : name) h = (h ^ x) * 16777619u;
    const ImVec4 cs[] = {COL_PINK, COL_PURPLE, COL_CYAN, COL_ORANGE, ImVec4(0.27f, 0.93f, 0.55f, 1), COL_BAD};
    ImVec4 co = cs[h % 6];
    int v0 = dl->VtxBuffer.Size;
    dl->AddCircleFilled(c, r, U(co, a), 40);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), U(co) | IM_COL32_A_MASK, U(lighter(co, -0.35f)) | IM_COL32_A_MASK);
    size_t n = 1;
    while (n < name.size() && ((unsigned char)name[n] & 0xC0) == 0x80) n++;
    string l = name.empty() ? "?" : name.substr(0, n);
    if (l.size() == 1) l[0] = (char)toupper((unsigned char)l[0]);
    ImGui::PushFont(F_black, r * 1.05f);
    text_center(dl, ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), U(ImVec4(1, 1, 1, 1), a), l);
    ImGui::PopFont();
}

// ---------------------------------------------------------------- cards and columns
static void card_shadow(ImDrawList* dl, ImGuiWindow* w, ImVec2 a, ImVec2 b, float r, float spread, float al) {   // (w: the window the card is in)
    while ((w->ChildFlags & ImGuiChildFlags_AutoResizeY) && w->ParentWindow) w = w->ParentWindow;   // (a column: what scrolls is around it)
    float top = w->InnerRect.Min.y - (w->Scroll.y <= 0.5f ? spread : 0), end = w->InnerRect.Max.y + (w->Scroll.y >= w->ScrollMax.y - 0.5f ? spread : 0);
    dl->PushClipRect(ImVec2(0, std::max(0.f, top)), ImVec2(ImGui::GetIO().DisplaySize.x, end), false);
    fx_shadow(dl, a, b, r, spread, al);
    dl->PopClipRect();
}
bool card_begin(const char* id, float w, float h, int look) {
    ImDrawList* under = ImGui::GetWindowDrawList();
    ImGuiWindow* in = ImGui::GetCurrentWindow();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(18), px(16)));
    ImGuiChildFlags cf = ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened | (h == 0 ? ImGuiChildFlags_AutoResizeY : 0);
    ImGuiWindowFlags wf = h == 0 || look == 3 ? ImGuiWindowFlags_NoScrollbar : 0;
    bool open = ImGui::BeginChild(id, ImVec2(w, h), cf, wf);
    ImGui::PopStyleVar();
    ImVec2 a = ImGui::GetWindowPos(), s = ImGui::GetWindowSize(), b(a.x + s.x, a.y + s.y);
    float r = px(18);
    if (look == 1) {
        card_shadow(under, in, a, b, r, px(18), 0.45f);
        backdrop_glass(under, a, b, r);
    } else if (look == 2) {
        under->AddRectFilled(a, b, U(ImVec4(1, 1, 1, 0.045f)), r);
    } else {
        card_shadow(under, in, a, b, r, px(16), 0.38f);
        grad_rect(under, a, b, alpha(COL_CARD2, 0.94f), alpha(COL_CARD, 0.94f), r, false);
        under->AddRect(a, b, U(COL_LINE), r, px(1), 0);
    }
    return open;
}
void card_end() { ImGui::EndChild(); }

Grid::Grid(float min_w, int max_cols, float g) {
    float W = ImGui::GetContentRegionAvail().x;
    gap_ = px(g);
    cols = std::clamp((int)((W + gap_) / (px(min_w) + gap_)), 1, max_cols);
    w = std::floor((W - gap_ * (float)(cols - 1)) / (float)cols);
    x0 = ImGui::GetCursorPosX();
    y.assign((size_t)cols, ImGui::GetCursorPosY());
}
void Grid::next() {   // (each card goes under the shortest column)
    if (i > 0) y[(size_t)last()] = ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y + gap_;
    int c = (int)(std::min_element(y.begin(), y.end()) - y.begin());
    cur = c;
    ImGui::SetCursorPos(ImVec2(x0 + (float)c * (w + gap_), y[(size_t)c]));
    i++;
}
void Grid::end() {
    if (i > 0) y[(size_t)last()] = ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y + gap_;
    ImGui::SetCursorPos(ImVec2(x0, *std::max_element(y.begin(), y.end())));
    ImGui::Dummy(ImVec2(0, 0));
}

void smooth_scroll() {
    struct S { float want, seen; };
    static std::map<ImGuiID, S> all;
    ImGuiContext& g = *GImGui;
    ImGuiWindow* w = g.CurrentWindow;
    S& s = all.try_emplace(w->ID, S{w->Scroll.y, w->Scroll.y}).first->second;
    if (std::fabs(w->Scroll.y - s.seen) > 1.5f || ImGui::IsWindowAppearing()) s.want = w->Scroll.y;   // (scroll bar, keyboard, another page)
    float wheel = g.IO.MouseWheel;
    if (wheel != 0 && !g.IO.KeyCtrl && !g.IO.KeyShift) {
        ImGuiWindow* h = g.HoveredWindow;
        while (h && h != w && !(h->ScrollMax.y > 0 && !(h->Flags & ImGuiWindowFlags_NoScrollWithMouse))) h = h->ParentWindow;   // (a list inside the page scrolls itself)
        if (h == w) s.want -= wheel * px(110);
    }
    s.want = std::clamp(s.want, 0.f, w->ScrollMax.y);
    float y = w->Scroll.y + (s.want - w->Scroll.y) * (anim::reduced() ? 1.f : 1 - std::exp(-16.f * anim::dt()));
    if (std::fabs(s.want - y) < 0.6f) y = s.want;
    else anim::wake(0.05f);
    if (y != w->Scroll.y) ImGui::SetScrollY(y);
    s.seen = std::floor(y + 0.5f);
}
