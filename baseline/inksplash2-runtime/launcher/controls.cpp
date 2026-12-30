// Settings, Controls: the controller (a drawing that lights up with the one in hand, a button per action), keyboard and
// mouse, gyroscope and rumble. A click on a slot waits for the new button or key: controls_event gets it before the
// interface does, so any of them can be chosen (Esc, Enter, Tab...). The actions and their defaults are the game's own:
// runtime/pad_keys.h, runtime/kbm_keys.h.
#include "shell.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../runtime/kbm_keys.h"
#include "../runtime/pad_keys.h"

namespace {
// ---------------------------------------------------------------- the controller in hand
SDL_Gamepad* g_pad = nullptr;
double g_pad_used = -10, g_pad_look = -10;
uint64_t g_held = 0;              // its buttons down, as kPadButtons bits
float g_axis[6] = {};             // sticks -1..1 (y down), triggers 0..1
enum Look { LK_XBOX, LK_PS, LK_SWITCH };

vector<std::pair<SDL_JoystickID, string>> pads() {
    vector<std::pair<SDL_JoystickID, string>> v;
    int n = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&n)) {
        for (int i = 0; i < n; i++) {
            const char* s = SDL_GetGamepadNameForID(ids[i]);
            v.push_back({ids[i], s ? s : "?"});
        }
        SDL_free(ids);
    }
    return v;
}
void pad_frame() {   // (the page is shown: the pad the game would take, opened)
    g_pad_used = anim::now();
    if (g_pad && !SDL_GamepadConnected(g_pad)) SDL_CloseGamepad(g_pad), g_pad = nullptr;
    if (anim::now() - g_pad_look > 1) {
        g_pad_look = anim::now();
        string want = lower(C.get("INKSPLASH_PAD_NAME"));
        SDL_JoystickID pick = 0;
        for (auto& p : pads())
            if (!pick || (!want.empty() && lower(p.second).find(want) != string::npos)) {
                pick = p.first;
                if (!want.empty() && lower(p.second).find(want) != string::npos) break;
            }
        if (g_pad && SDL_GetGamepadID(g_pad) != pick) SDL_CloseGamepad(g_pad), g_pad = nullptr;
        if (!g_pad && pick) {
            g_pad = SDL_OpenGamepad(pick);
            if (g_pad && SDL_GamepadHasSensor(g_pad, SDL_SENSOR_GYRO)) SDL_SetGamepadSensorEnabled(g_pad, SDL_SENSOR_GYRO, true);
        }
    }
    g_held = 0;
    std::fill(g_axis, g_axis + 6, 0.f);
    if (!g_pad) return;
    static const SDL_GamepadButton sb[] = {SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_WEST,
        SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
        SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_BACK,
        SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_DPAD_DOWN};
    for (int i = 0; i < 16; i++)
        if (sb[i] != SDL_GAMEPAD_BUTTON_INVALID && SDL_GetGamepadButton(g_pad, sb[i])) g_held |= kPadButtons[i].bit;
    static const SDL_GamepadAxis sa[] = {SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER};
    for (int i = 0; i < 6; i++) g_axis[i] = (float)SDL_GetGamepadAxis(g_pad, sa[i]) / 32767.f;
    if (g_axis[4] > 0.12f) g_held |= 1u << 8;
    if (g_axis[5] > 0.12f) g_held |= 1u << 9;
    bool still = !g_held;
    for (float a : g_axis) still = still && std::fabs(a) < 0.12f;
    if (!still) anim::wake(0.1f);
}
Look look_of_pad() {
    string v = C.get("pad_names");
    if (v == "xbox") return LK_XBOX;
    if (v == "ps") return LK_PS;
    if (v == "switch") return LK_SWITCH;
    if (!g_pad) return LK_SWITCH;
    switch (SDL_GetGamepadType(g_pad)) {
    case SDL_GAMEPAD_TYPE_PS3: case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5: return LK_PS;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return LK_SWITCH;
    default: return LK_XBOX;
    }
}
string button_name(int b, Look k) {
    static const char* const n[3][12] = {
        {"B", "A", "Y", "X", "LS", "RS", "LB", "RB", "LT", "RT", "Menu", "View"},
        {"pad.circle", "pad.cross", "pad.triangle", "pad.square", "L3", "R3", "L1", "R1", "L2", "R2", "Options", "Create"},
        {"A", "B", "X", "Y", "pad.ls", "pad.rs", "L", "R", "ZL", "ZR", "+", "−"}};
    static const char* const d[4] = {"pad.left", "pad.up", "pad.right", "pad.down"};
    return b >= 12 ? T(d[b - 12]) : T(n[k][b]);
}

// ---------------------------------------------------------------- waiting for a button or a key
enum Wait { W_NONE, W_PAD, W_KEY };
Wait g_wait = W_NONE;
int g_action = -1, g_slot = 0, g_got = -1;
double g_until = 0;
string g_msg;
void wait_for(Wait w, int action, int slot) {
    g_wait = w;
    g_action = action;
    g_slot = slot;
    g_got = -1;
    g_until = anim::now() + 8;
    g_msg.clear();
    if (w == W_PAD) ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;   // (its buttons do not move the interface meanwhile)
}
double g_nav_back = 0;
void wait_end() {
    g_wait = W_NONE;
    g_action = -1;
    g_nav_back = anim::now() + 0.3;
}

string key_name(int code) {
    if (code > kKbmMouse) return T(("key.m" + std::to_string(code - kKbmMouse)).c_str());
    SDL_Scancode sc = (SDL_Scancode)code;
    string id = "key." + std::to_string(code), t = T(id.c_str());   // (Space, Enter, the arrows...: translated)
    if (t != id) return t;
    SDL_Keycode k = SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false);   // (what is printed on this keyboard's key)
    string n = SDL_GetKeyName(k);
    if (n.empty()) n = SDL_GetScancodeName(sc);
    return n.empty() ? "#" + std::to_string(code) : n;
}
void put(const char* key, const string& v) {
    if (v.empty()) C.kv.erase(key), C.dirty = true;
    else C.set(key, v);
}
// code goes to action's slot; it leaves the action that had it. msg: which one
template <class Name, class Label>
void assign(vector<vector<int>>& all, int action, int slot, int code, Name name, Label label) {
    auto& mine = all[(size_t)action];
    for (size_t i = 0; i < all.size(); i++) {
        auto& v = all[i];
        auto it = std::find(v.begin(), v.end(), code);
        if (it == v.end() || ((int)i == action && (int)(it - v.begin()) == slot)) continue;
        v.erase(it);
        if ((int)i != action) g_msg = TF("keys.moved", name(code).c_str(), label((int)i).c_str());
    }
    if (slot < (int)mine.size()) mine[(size_t)slot] = code;
    else mine.push_back(code);
}

// ---------------------------------------------------------------- one action and its slots
// returns the slot clicked, or -1; clear: the slot whose cross was clicked
int bind_row(const string& label, const vector<string>& names, int slots, int wait_slot, bool lit, bool changed, int& clear) {
    int clicked = -1;
    clear = -1;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float W = ImGui::GetContentRegionAvail().x, H = px(42), sw = px(112), g = px(6);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float l = anim::to(ImGui::GetID("lit"), lit ? 1.f : 0.f, lit ? 40.f : 9.f);
    if (l > 0.01f) grad_rect(dl, ImVec2(p.x - px(8), p.y), ImVec2(p.x + W + px(8), p.y + H), alpha(theme().a, 0.30f * l), alpha(theme().b, 0.10f * l), px(10));
    float lw = W - (sw + g) * (float)slots;
    if (changed) dl->AddCircleFilled(ImVec2(p.x + px(3), p.y + H / 2), px(3), U(theme().a), 12);
    { Font f(F_reg, fit_size(label, F_reg, 18, lw - px(18))); text_at(dl, ImVec2(p.x + px(12), p.y + (H - ImGui::GetFontSize()) / 2), U(mix(COL_TEXT, theme().a, l)), elide(label, lw - px(18))); if (ImGui::IsMouseHoveringRect(p, ImVec2(p.x + lw, p.y + H)) && ImGui::CalcTextSize(label.c_str()).x > lw - px(18)) ImGui::SetTooltip("%s", label.c_str()); }
    for (int s = 0; s < slots; s++) {
        ImGui::PushID(s);
        bool set = s < (int)names.size(), wait = wait_slot == s;
        ImVec2 a(p.x + W - (sw + g) * (float)(slots - s) + g, p.y + px(4)), b(a.x + sw, p.y + H - px(4));
        ImGui::SetCursorScreenPos(a);
        ImGui::SetNextItemAllowOverlap();
        if (ImGui::InvisibleButton("##s", ImVec2(sw, b.y - a.y), ImGuiButtonFlags_EnableNav)) clicked = s;
        bool hv = ImGui::IsItemHovered();
        ImGuiID id = ImGui::GetItemID();
        float h = anim::to(id, hv ? 1.f : 0.f), w = anim::to(id + 1, wait ? 1.f : 0.f), press = ImGui::IsItemActive() ? px(2) : 0;
        // a key cap: its side, then its top
        if (set || wait) dl->AddRectFilled(ImVec2(a.x, a.y + px(3)), ImVec2(b.x, b.y + px(2)), U(ImVec4(0, 0, 0, 0.45f)), px(9));
        ImVec2 a1(a.x, a.y + press), b1(b.x, b.y - px(1) + press);
        dl->AddRectFilled(a1, b1, U(set || wait ? mix(ImVec4(0.25f, 0.21f, 0.35f, 1), ImVec4(0.33f, 0.28f, 0.45f, 1), h) : ImVec4(1, 1, 1, 0.035f + 0.05f * h)), px(9));
        if (w > 0.01f) {
            grad_rect(dl, a1, b1, alpha(theme().a, w), alpha(theme().b, w), px(9));
            float left = std::clamp((float)(g_until - anim::now()) / 8.f, 0.f, 1.f);
            dl->AddRectFilled(ImVec2(a1.x + px(8), b1.y - px(5)), ImVec2(a1.x + px(8) + (sw - px(16)) * left, b1.y - px(3)), U(over(theme().a), 0.7f * w), px(1));
            anim::wake(0.1f);
        }
        bool x = set && !wait && (hv || ImGui::IsItemFocused());
        {
            string t = wait ? "…" : set ? names[(size_t)s] : "+";
            Font f(F_bold, fit_size(t, F_bold, 16.5f, sw - px(x ? 34 : 12)));
            text_center(dl, a1, ImVec2(b1.x - (x ? px(18) : 0), b1.y), U(wait ? over(theme().a) : set ? COL_TEXT : COL_DIM, set || wait ? 1.f : 0.35f + 0.6f * h), elide(t, sw - px(x ? 34 : 12)));
        }
        if (x) {
            ImVec2 c(b1.x - px(14), (a1.y + b1.y) / 2);
            ImGui::SetCursorScreenPos(ImVec2(c.x - px(12), c.y - px(12)));
            if (ImGui::InvisibleButton("##x", ImVec2(px(24), px(24)))) clear = s, clicked = -1;
            icon_at(dl, c, 13, U(ImGui::IsItemHovered() ? COL_BAD : COL_DIM), ICO_X, false);
        }
        ImGui::PopID();
    }
    row_end(ImVec2(p.x, p.y + H), W);
    return clicked;
}
void hint_line(const string& wait_text, const char* hint) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float W = ImGui::GetContentRegionAvail().x;
    bool w = !wait_text.empty(), warn = !w && !g_msg.empty();
    string s = w ? wait_text : warn ? g_msg : T(hint);
    Font f(T_SMALL);
    float th = ImGui::CalcTextSize(s.c_str(), nullptr, false, W - px(52)).y, H = std::max(px(40), th + px(18));
    ImVec4 c = w ? theme().a : warn ? COL_WARN : COL_DIM;
    dl->AddRectFilled(p, ImVec2(p.x + W, p.y + H), U(c, w || warn ? 0.14f : 0.06f), px(12));
    icon_at(dl, ImVec2(p.x + px(22), p.y + H / 2), 20, U(c), w ? ICO_TARGET : warn ? ICO_WARNING : ICO_INFO);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(p.x + px(42), p.y + (H - th) / 2), U(w || warn ? COL_TEXT : COL_DIM), s.c_str(), nullptr, W - px(52));
    ImGui::Dummy(ImVec2(W, H));
}

// ---------------------------------------------------------------- the drawing of the controller
struct Spot { int b; float x, y, r; };   // in a box of 400 × 262
int g_hover_button = -1;
int draw_pad(float w, Look k, const vector<int>& marked) {   // returns the button clicked on it, or -1
    float s = w / 400;
    ImVec2 o = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    auto P = [&](float x, float y) { return ImVec2(o.x + x * s, o.y + y * s); };
    int clicked = -1, hover = -1;
    auto lit = [&](int b) { return anim::to(ImGui::GetID(b + 100), g_held & kPadButtons[b].bit ? 1.f : 0.f, g_held & kPadButtons[b].bit ? 60.f : 12.f); };
    auto mark = [&](int b) { return anim::to(ImGui::GetID(b + 200), std::find(marked.begin(), marked.end(), b) != marked.end() || g_hover_button == b ? 1.f : 0.f); };
    auto spot = [&](int b, ImVec2 a, ImVec2 e) {
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(b);
        if (ImGui::InvisibleButton("##b", ImVec2(e.x - a.x, e.y - a.y), 0)) clicked = b;
        if (ImGui::IsItemHovered()) hover = b;
        ImGui::PopID();
    };
    ImVec4 body0(0.22f, 0.18f, 0.32f, 1), body1(0.13f, 0.10f, 0.20f, 1), key(0.32f, 0.27f, 0.44f, 1);
    // triggers and shoulders, behind the body
    for (int side = 0; side < 2; side++) {
        int zb = side ? 9 : 8, lb = side ? 7 : 6;
        auto X = [&](float x) { return side ? 400 - x : x; };
        float t = std::max(g_axis[side ? 5 : 4], lit(zb));
        ImVec2 a = P(std::min(X(62), X(136)), 4 + 5 * t), b = P(std::max(X(62), X(136)), 34);
        dl->AddRectFilled(a, b, U(mix(mix(key, body1, 0.35f), theme().a, std::max(t, 0.55f * mark(zb)))), 12 * s);
        ImVec2 c = P(std::min(X(50), X(142)), 27), d = P(std::max(X(50), X(142)), 48);
        dl->AddRectFilled(c, d, U(mix(key, theme().a, std::max(lit(lb), 0.55f * mark(lb)))), 9 * s);
        spot(zb, a, ImVec2(b.x, P(0, 25).y));
        spot(lb, ImVec2(c.x, P(0, 26).y), ImVec2(d.x, P(0, 42).y));
        ImGui::PushFont(F_black, 12 * s);
        text_center(dl, a, ImVec2(b.x, P(0, 27).y), U(COL_TEXT), button_name(zb, k));
        ImGui::PopFont();
    }
    // the body
    auto shape = [&](float grow) {
        dl->PathClear();
        ImVec2 c = P(200, 130);
        auto Q = [&](float x, float y) { ImVec2 p = P(x, y); return ImVec2(c.x + (p.x - c.x) * grow, c.y + (p.y - c.y) * grow); };
        dl->PathLineTo(Q(100, 42));
        dl->PathLineTo(Q(300, 42));
        dl->PathBezierCubicCurveTo(Q(335, 42), Q(352, 62), Q(362, 95), 14);
        dl->PathBezierCubicCurveTo(Q(376, 140), Q(400, 215), Q(374, 240), 18);
        dl->PathBezierCubicCurveTo(Q(346, 264), Q(314, 216), Q(292, 190), 18);
        dl->PathBezierCubicCurveTo(Q(284, 180), Q(274, 176), Q(262, 176), 8);
        dl->PathLineTo(Q(138, 176));
        dl->PathBezierCubicCurveTo(Q(126, 176), Q(116, 180), Q(108, 190), 8);
        dl->PathBezierCubicCurveTo(Q(86, 216), Q(54, 264), Q(26, 240), 18);
        dl->PathBezierCubicCurveTo(Q(0, 215), Q(24, 140), Q(38, 95), 18);
        dl->PathBezierCubicCurveTo(Q(48, 62), Q(65, 42), Q(100, 42), 14);
    };
    int v0 = dl->VtxBuffer.Size;
    shape(1);
    dl->PathFillConcave(U(body0));
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, P(0, 40), P(0, 240), U(body0) | IM_COL32_A_MASK, U(body1) | IM_COL32_A_MASK);
    shape(1);
    dl->PathStroke(U(mix(COL_LINE, theme().a, 0.35f), 0.9f), 1.6f * s, ImDrawFlags_Closed);
    // sticks and cross: the PlayStation has the cross on top
    ImVec2 up(96, 96), low(146, 142);
    ImVec2 ls = k == LK_PS ? low : up, dp = k == LK_PS ? up : low, rs(254, 142), fc(304, 96);
    auto stick = [&](int b, ImVec2 c, float ax, float ay) {
        float l = std::max(lit(b), 0.6f * mark(b)), mv = std::min(1.f, std::hypot(ax, ay));
        dl->AddCircleFilled(P(c.x, c.y), 25 * s, U(ImVec4(0.05f, 0.04f, 0.09f, 1)), 40);
        dl->AddCircle(P(c.x, c.y), 25 * s, U(mix(key, theme().a, std::max(l, mv))), 40, 2 * s);
        ImVec2 q = P(c.x + ax * 9, c.y + ay * 9);
        dl->AddCircleFilled(q, 17 * s, U(mix(key, theme().a, l)), 36);
        dl->AddCircleFilled(q, 12 * s, U(mix(lighter(key, -0.15f), theme().a, l * 0.8f)), 32);
        spot(b, P(c.x - 22, c.y - 22), P(c.x + 22, c.y + 22));
    };
    stick(4, ls, g_axis[0], g_axis[1]);
    stick(5, rs, g_axis[2], g_axis[3]);
    dl->AddRectFilled(P(dp.x - 8, dp.y - 23), P(dp.x + 8, dp.y + 23), U(key), 4 * s);
    dl->AddRectFilled(P(dp.x - 23, dp.y - 8), P(dp.x + 23, dp.y + 8), U(key), 4 * s);
    static const int dir[4][3] = {{12, -1, 0}, {13, 0, -1}, {14, 1, 0}, {15, 0, 1}};
    for (auto& d : dir) {
        float l = std::max(lit(d[0]), 0.6f * mark(d[0])), cx = dp.x + 15.5f * (float)d[1], cy = dp.y + 15.5f * (float)d[2];
        if (l > 0.01f) dl->AddRectFilled(P(cx - 7.5f, cy - 7.5f), P(cx + 7.5f, cy + 7.5f), U(theme().a, l), 4 * s);
        spot(d[0], P(cx - 8, cy - 8), P(cx + 8, cy + 8));
    }
    // the four face buttons
    static const int face[4][3] = {{0, 1, 0}, {1, 0, 1}, {2, 0, -1}, {3, -1, 0}};
    for (auto& f : face) {
        float l = std::max(lit(f[0]), 0.6f * mark(f[0]));
        ImVec2 c = P(fc.x + 20 * (float)f[1], fc.y + 20 * (float)f[2]);
        dl->AddCircleFilled(ImVec2(c.x, c.y + 2 * s), 11.5f * s, U(ImVec4(0, 0, 0, 0.4f)), 30);
        dl->AddCircleFilled(c, 11.5f * s, U(mix(key, theme().a, l)), 30);
        ImU32 tc = U(mix(COL_TEXT, over(theme().a), l));
        if (k == LK_PS) {
            float r = 5 * s, t = 1.6f * s;
            if (f[0] == 0) dl->AddCircle(c, r, tc, 24, t);
            else if (f[0] == 1) dl->AddLine(ImVec2(c.x - r * 0.8f, c.y - r * 0.8f), ImVec2(c.x + r * 0.8f, c.y + r * 0.8f), tc, t), dl->AddLine(ImVec2(c.x + r * 0.8f, c.y - r * 0.8f), ImVec2(c.x - r * 0.8f, c.y + r * 0.8f), tc, t);
            else if (f[0] == 2) dl->AddTriangle(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y + r * 0.75f), ImVec2(c.x - r, c.y + r * 0.75f), tc, t);
            else dl->AddRect(ImVec2(c.x - r * 0.85f, c.y - r * 0.85f), ImVec2(c.x + r * 0.85f, c.y + r * 0.85f), tc, 0, t, 0);
        } else {
            ImGui::PushFont(F_black, 13 * s);
            text_center(dl, ImVec2(c.x - 11 * s, c.y - 11 * s), ImVec2(c.x + 11 * s, c.y + 11 * s), tc, button_name(f[0], k));
            ImGui::PopFont();
        }
        spot(f[0], ImVec2(c.x - 11 * s, c.y - 11 * s), ImVec2(c.x + 11 * s, c.y + 11 * s));
    }
    // plus and minus
    for (int side = 0; side < 2; side++) {
        int b = side ? 10 : 11;
        float l = std::max(lit(b), 0.6f * mark(b));
        ImVec2 c = P(side ? 230.f : 170.f, 80);
        dl->AddCircleFilled(c, 8.5f * s, U(mix(key, theme().a, l)), 26);
        ImU32 tc = U(mix(COL_TEXT, over(theme().a), l));
        dl->AddLine(ImVec2(c.x - 4 * s, c.y), ImVec2(c.x + 4 * s, c.y), tc, 1.8f * s);
        if (side) dl->AddLine(ImVec2(c.x, c.y - 4 * s), ImVec2(c.x, c.y + 4 * s), tc, 1.8f * s);
        spot(b, ImVec2(c.x - 9 * s, c.y - 9 * s), ImVec2(c.x + 9 * s, c.y + 9 * s));
    }
    g_hover_button = hover;
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy(ImVec2(w, 256 * s));
    return clicked;
}

string act_label(const char* id) { return T((string("act.") + id).c_str()); }
int pad_action(const char* id) {
    int i = 0;
    while (i < kPadActionCount && strcmp(kPadActions[i].id, id)) i++;
    return i;
}
int kbm_action(const char* id) {
    int i = 0;
    while (i < kKbmActionCount && strcmp(kKbmActions[i].id, id)) i++;
    return i;
}

// The dead zones: where each stick is now, the part of its way that does nothing, and the two settings
float dead_own(int side) {   // "Auto": what the game takes for this pad (runtime/hle_hid.cpp: its three ways to read one)
#ifdef _WIN32
    if (g_pad) switch (SDL_GetGamepadType(g_pad)) {
        case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5: return 5000 / 32767.f;
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return 4000 / 32767.f;
        default: break;
    }
#endif
    return (side ? 8689 : 7849) / 32767.f;
}
void dead_zones() {
    static const char* const keys[2] = {"INKSPLASH_DEADZONE_L", "INKSPLASH_DEADZONE_R"};
    static const char* const names[2] = {"s.dead_l", "s.dead_r"};
    static float was[4];
    set_card("dz", "s.dead", COL_CYAN);
    float W = ImGui::GetContentRegionAvail().x, R = px(46);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    for (int i = 0; i < 2; i++) {
        float v = (float)atof(setting_get(keys[i]).c_str()), z = v < -0.005f ? dead_own(i) : v;
        ImVec2 c(p.x + W * (i ? 0.75f : 0.25f), p.y + R + px(6));
        float x = g_axis[2 * i], y = g_axis[2 * i + 1], m = std::hypot(x, y);
        bool moves = g_pad && m > z;
        if (m > 1) x /= m, y /= m;
        dl->AddCircleFilled(c, R, U(ImVec4(0, 0, 0, 0.32f)), 56);
        dl->AddCircle(c, R, U(moves ? theme().a : COL_LINE), 56, px(1.6f));
        dl->AddCircleFilled(c, R * z, U(COL_PINK, 0.26f), 48);
        dl->AddCircle(c, R * z, U(COL_PINK, 0.9f), 48, px(1.4f));
        if (g_pad) dl->AddCircleFilled(ImVec2(c.x + x * R, c.y + y * R), px(4.5f), U(moves ? theme().a : COL_TEXT), 20);
        if (std::fabs(was[2 * i] - x) + std::fabs(was[2 * i + 1] - y) > 0.001f) anim::wake(0.1f);
        was[2 * i] = x, was[2 * i + 1] = y;
        Font f(T_SMALL);
        text_center(dl, ImVec2(c.x - W / 4, c.y + R + px(4)), ImVec2(c.x + W / 4, c.y + R + px(26)), U(COL_DIM), elide(T(names[i]), W / 2 - px(8)));
    }
    ImGui::Dummy(ImVec2(W, 2 * R + px(36)));
    for (int i = 0; i < 2; i++)
        set_row(T(names[i]), "", px(W < px(420) ? 210 : 290), [&](float w) {
            float v = std::round((float)atof(setting_get(keys[i]).c_str()) * 100);
            if (slider("##v", &v, -1, 50, v < -0.5f ? T("o.dead_auto") : "%.0f %%", w)) {
                char b[32];
                int n = (int)std::lround(v);   // (-1: Auto)
                snprintf(b, sizeof b, "%s0.%02d", n < 0 ? "-" : "", std::abs(n));
                setting_set(keys[i], b);
            }
        }, 32);
    {
        Font f(T_SMALL);
        const char* h = T("s.dead_h");
        ImVec2 q = ImGui::GetCursorScreenPos();
        ImVec2 t = ImGui::CalcTextSize(h, nullptr, false, W);
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), q, U(COL_DIM), h, nullptr, W);
        ImGui::Dummy(ImVec2(W, t.y));
    }
    card_end();
}

// ---------------------------------------------------------------- tab: controller
void tab_pad() {
    PadBindings b = pad_bindings(C.get("INKSPLASH_PAD_KEYS").c_str());
    auto save = [&] { put("INKSPLASH_PAD_KEYS", pad_changed(b)); };
    Look k = look_of_pad();
    auto name = [&](int i) { return button_name(i, k); };
    auto label = [&](int i) { return act_label(kPadActions[i].id); };
    if (g_wait == W_PAD && g_got >= 0) {
        assign(b.on, g_action, g_slot, g_got, name, label);
        save();
        wait_end();
    }
    float W = ImGui::GetContentRegionAvail().x;
    bool side = W > px(840);
    float lw = side ? px(400) : W;
    ImVec2 o = ImGui::GetCursorPos();
    ImGui::BeginChild("left", ImVec2(lw, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    set_card("pd", nullptr, COL_TEXT);
    {
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const char* n = g_pad ? SDL_GetGamepadName(g_pad) : nullptr;
        icon_at(dl, ImVec2(p.x + px(13), p.y + px(13)), 24, U(g_pad ? COL_OK : COL_DIM), ICO_GAME_CONTROLLER);
        Font f(T_STRONG);
        text_at(dl, ImVec2(p.x + px(34), p.y + px(3)), U(g_pad ? COL_TEXT : COL_DIM), elide(n ? n : T("pad.none"), ImGui::GetContentRegionAvail().x - px(40)));
        ImGui::Dummy(ImVec2(0, px(28)));
    }
    vector<int> marked;
    if (g_wait == W_PAD && g_slot < (int)b.on[(size_t)g_action].size()) marked.push_back(b.on[(size_t)g_action][(size_t)g_slot]);
    float pw = std::min(ImGui::GetContentRegionAvail().x, px(420));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (ImGui::GetContentRegionAvail().x - pw) / 2);
    int c = draw_pad(pw, k, marked);
    if (c >= 0 && g_wait == W_PAD) g_got = c;   // (with the mouse: a click on the drawing)
    {   // what the button under the mouse, or held, does
        int h = g_hover_button;
        for (int i = 0; i < 16 && h < 0; i++)
            if (g_held & kPadButtons[i].bit) h = i;
        string t = T("pad.try");
        if (h >= 0) {
            t = name(h) + " → ";
            bool any = false;
            for (int i = 0; i < kPadActionCount; i++)
                if (std::find(b.on[(size_t)i].begin(), b.on[(size_t)i].end(), h) != b.on[(size_t)i].end()) t += (any ? ", " : "") + label(i), any = true;
            if (!any) t += T("pad.nothing");
        }
        Font f(T_SMALL);
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        text_center(ImGui::GetWindowDrawList(), p, ImVec2(p.x + w, p.y + px(24)), U(h >= 0 ? COL_TEXT : COL_DIM), elide(t, w));
        ImGui::Dummy(ImVec2(w, px(24)));
    }
    card_end();
    set_card("po", nullptr, COL_TEXT);
    set_row(T("s.pad"), T("s.pad_h2"), px(lw < px(420) ? 340 : 290), [&](float w) {
        vector<std::pair<string, string>> it = {{"", T("pad.first")}};
        for (auto& p : pads())
            if (std::none_of(it.begin(), it.end(), [&](auto& x) { return x.first == p.second; })) it.push_back({p.second, p.second});
        string v = C.get("INKSPLASH_PAD_NAME");
        if (std::none_of(it.begin(), it.end(), [&](auto& x) { return x.first == v; })) it.push_back({v, v});
        if (combo("##pn", it, v, w)) C.set("INKSPLASH_PAD_NAME", v), g_pad_look = -10;
    });
    set_row(T("pad.names"), "", px(lw < px(420) ? 340 : 290), [&](float w) {
        string v = C.get("pad_names");
        if (combo("##nm", {{"", T("cross.auto")}, {"xbox", "Xbox"}, {"ps", "PlayStation"}, {"switch", "Nintendo Switch"}}, v, w)) C.set("pad_names", v);
    });
    if (set_toggle(T("pad.swap"), T("pad.swap_h"), &b.swap_sticks)) save();
    card_end();
    dead_zones();
    ImGui::EndChild();
    float left_end = ImGui::GetCursorPosY();
    if (side) ImGui::SetCursorPos(ImVec2(o.x + lw + px(16), o.y));
    ImGui::BeginChild("right", ImVec2(side ? W - lw - px(16) : W, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    hint_line(g_wait == W_PAD ? TF("pad.wait", label(g_action).c_str()) : "", "pad.hint");
    static const char* const groups[][8] = {{"keys.fight", "shoot", "sub", "special", "squid", "jump", "camera"},
                                            {"keys.menus", "map", "confirm", "l", "ls", "plus", "minus"},
                                            {"keys.dpad", "dup", "ddown", "dleft", "dright"}};
    static const ImVec4* cols[] = {&COL_PINK, &COL_CYAN, &COL_PURPLE};
    uint64_t sent = pad_remap(b, g_held);
    int gi = 0;
    for (auto& g : groups) {
        set_card(g[0], g[0], *cols[gi++]);
        for (int n = 1; n < 8 && g[n]; n++) {
            int a = pad_action(g[n]), clear;
            ImGui::PushID(a);
            vector<string> names;
            for (int x : b.on[(size_t)a]) names.push_back(name(x));
            int s = bind_row(label(a), names, kPadSlots, g_wait == W_PAD && g_action == a ? g_slot : -1, sent & kPadActions[a].button, pad_list(b.on[(size_t)a]) != kPadActions[a].def, clear);
            if (s >= 0) wait_for(W_PAD, a, std::min(s, (int)names.size()));
            if (clear >= 0) b.on[(size_t)a].erase(b.on[(size_t)a].begin() + clear), save(), g_msg.clear();
            ImGui::PopID();
        }
        card_end();
    }
    ImGui::BeginDisabled(C.get("INKSPLASH_PAD_KEYS").empty());
    if (btn(T("keys.defaults"), ICO_ARROW_COUNTER_CLOCKWISE)) put("INKSPLASH_PAD_KEYS", ""), g_msg.clear();
    ImGui::EndDisabled();
    ImGui::EndChild();
    if (side && ImGui::GetCursorPosY() < left_end) ImGui::SetCursorPosY(left_end), ImGui::Dummy(ImVec2(0, 0));
}

// ---------------------------------------------------------------- tab: keyboard and mouse
void tab_keys() {
    set_card("km", nullptr, COL_TEXT);
    {
        int m = setting_get("INKSPLASH_KBM") == "1";
        set_row(T("play.input"), T("s.kbm_h"), px(420), [&](float w) {
            if (segmented("kbm", {T("play.pad"), T("play.kbm")}, &m, w / g_scale)) setting_set("INKSPLASH_KBM", m ? "1" : "0");
        });
        setting_row("INKSPLASH_MOUSE_SENS");
    }
    card_end();
    auto all = kbm_bindings(C.get("INKSPLASH_KEYS").c_str());
    auto save = [&] { put("INKSPLASH_KEYS", kbm_changed(all)); };
    auto label = [](int i) { return act_label(kKbmActions[i].id); };
    if (g_wait == W_KEY && g_got > 0) {
        if (!kbm_valid(g_got)) g_msg = TF("keys.reserved", key_name(g_got).c_str());
        else assign(all, g_action, g_slot, g_got, key_name, label), save();
        wait_end();
    }
    hint_line(g_wait == W_KEY ? TF("keys.wait", label(g_action).c_str()) : "", "keys.hint");
    static const char* const groups[][8] = {{"keys.move", "up", "down", "left", "right", "walk", "jump", "squid"},
                                            {"keys.fight", "shoot", "sub", "special", "camera", "map"},
                                            {"keys.menus", "confirm", "l", "plus", "minus", "free", "chat"},
                                            {"keys.dpad", "dup", "ddown", "dleft", "dright"}};
    static const ImVec4* cols[] = {&COL_ORANGE, &COL_PINK, &COL_CYAN, &COL_PURPLE};
    int nk = 0;
    const bool* ks = SDL_GetKeyboardState(&nk);
    Uint32 mb = SDL_GetMouseState(nullptr, nullptr);
    bool front = window_in_use() && !ImGui::GetIO().WantTextInput;
    auto down = [&](int c) { return front && g_wait == W_NONE && (c > kKbmMouse ? c - kKbmMouse != 1 && c - kKbmMouse <= 5 && (mb & SDL_BUTTON_MASK(c - kKbmMouse)) : c < nk && ks[c]); };
    Grid grid(400, 2);
    int gi = 0;
    for (auto& g : groups) {
        grid.next();
        card_begin(g[0], grid.w);
        sticker(T(g[0]), *cols[gi++]);
        for (int n = 1; n < 8 && g[n]; n++) {
            int a = kbm_action(g[n]), clear;
            ImGui::PushID(a);
            vector<string> names;
            bool lit = false;
            for (int c : all[(size_t)a]) names.push_back(key_name(c)), lit = lit || down(c);
            int s = bind_row(label(a), names, kKbmSlots, g_wait == W_KEY && g_action == a ? g_slot : -1, lit, kbm_list(all[(size_t)a]) != kKbmActions[a].def, clear);
            if (s >= 0) wait_for(W_KEY, a, std::min(s, (int)names.size()));
            if (clear >= 0) all[(size_t)a].erase(all[(size_t)a].begin() + clear), save(), g_msg.clear();
            ImGui::PopID();
        }
        card_end();
    }
    grid.end();
    ImGui::BeginDisabled(C.get("INKSPLASH_KEYS").empty());
    if (btn(T("keys.defaults"), ICO_ARROW_COUNTER_CLOCKWISE)) put("INKSPLASH_KEYS", ""), g_msg.clear();
    ImGui::EndDisabled();
}

// ---------------------------------------------------------------- tab: gyroscope and rumble
void tab_motion() {
    bool gyro = g_pad && SDL_GamepadHasSensor(g_pad, SDL_SENSOR_GYRO);
    set_card("gy", "s.gyro", theme().a);
    setting_row("INKSPLASH_GYRO");
    if (g_pad) {   // a target that follows the pad
        static ImVec2 at(0, 0);
        float d[3] = {};
        if (gyro && SDL_GetGamepadSensorData(g_pad, SDL_SENSOR_GYRO, d, 3)) {
            float dt = anim::dt();
            at.x += (std::fabs(d[1]) > 0.03f ? -d[1] : 0) * dt * 1.6f - at.x * dt * 0.9f;
            at.y += (std::fabs(d[0]) > 0.03f ? -d[0] : 0) * dt * 1.6f - at.y * dt * 0.9f;
            at.x = std::clamp(at.x, -1.f, 1.f);
            at.y = std::clamp(at.y, -1.f, 1.f);
            anim::wake(0.1f);
        }
        ImVec2 p = ImGui::GetCursorScreenPos();
        float W = ImGui::GetContentRegionAvail().x, H = px(130);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        gap(4);
        p.y += px(4);
        dl->AddRectFilled(p, ImVec2(p.x + W, p.y + H), U(ImVec4(0, 0, 0, 0.28f)), px(14));
        ImVec2 c(p.x + W / 2, p.y + H / 2);
        dl->AddLine(ImVec2(c.x, p.y + px(12)), ImVec2(c.x, p.y + H - px(12)), U(COL_LINE), px(1));
        dl->AddLine(ImVec2(p.x + px(12), c.y), ImVec2(p.x + W - px(12), c.y), U(COL_LINE), px(1));
        if (gyro) {
            ImVec2 q(c.x + at.x * (W / 2 - px(24)), c.y + at.y * (H / 2 - px(18)));
            fx_glow(dl, q, px(30), theme().a, 0.6f);
            dl->AddCircle(q, px(12), U(theme().a), 32, px(3));
            dl->AddCircleFilled(q, px(3), U(COL_TEXT), 12);
        }
        Font f(T_TINY);
        text_center(dl, ImVec2(p.x, p.y + H - px(24)), ImVec2(p.x + W, p.y + H - px(4)), U(COL_DIM), T(gyro ? "pad.gyro_try" : "pad.no_gyro"));
        ImGui::Dummy(ImVec2(W, H + px(4)));
    }
    card_end();
    set_card("sg", "s.stick_gyro", COL_PURPLE);
    for (const char* k : {"INKSPLASH_STICK_GYRO", "INKSPLASH_STICK_GYRO_SPEED", "INKSPLASH_STICK_GYRO_INVERT"}) setting_row(k);
    card_end();
    set_card("ru", "s.rumble", COL_PINK);
    setting_row("INKSPLASH_RUMBLE");
    setting_row("INKSPLASH_DS_HAPTICS");
    gap(6);
    ImGui::BeginDisabled(!g_pad);
    if (btn(T("pad.rumble_try"), ICO_VIBRATE)) {
        float v = std::min(1.f, (float)atof(setting_get("INKSPLASH_RUMBLE").c_str()) * 0.4f);
        SDL_RumbleGamepad(g_pad, (Uint16)(v * 65535), (Uint16)(v * 65535), 500);
    }
    ImGui::EndDisabled();
    card_end();
}
int g_tab = 0;
}  // namespace

void controls_page() {
    pad_frame();
    static bool first = true;
    if (first && g_shot_page >= 0) g_tab = (int)std::min<uint64_t>(2, g_shot_id);   // (tests: --id 0..2)
    first = false;
    if (g_wait != W_NONE && anim::now() > g_until) wait_end();
    if (g_wait != W_NONE) anim::wake(0.1f);
    if (segmented("ctab", {T("play.pad"), T("s.kbm"), T("pad.motion")}, &g_tab, 0, 42)) wait_end(), g_msg.clear();
    if (g_tab == 0) tab_pad();
    else if (g_tab == 1) tab_keys();
    else tab_motion();
}

// (main.cpp, before the interface: true = taken) the button, key or mouse button a slot is waiting for
bool controls_event(const SDL_Event& e) {
    ImGuiIO& io = ImGui::GetIO();
    if (g_wait == W_NONE && g_nav_back > 0 && anim::now() > g_nav_back) {   // (the button just chosen was released: the pad moves the interface again)
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
        g_nav_back = 0;
    }
    if (g_pad && anim::now() - g_pad_used > 3) SDL_CloseGamepad(g_pad), g_pad = nullptr;   // (another page: the game may want it)
    if (g_wait == W_NONE || g_got > 0 || (g_wait == W_PAD && g_got >= 0)) return false;
    if (g_wait == W_KEY) {
        if (e.type == SDL_EVENT_KEY_DOWN) g_got = e.key.repeat ? -1 : (int)e.key.scancode;
        else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button <= 5) g_got = kKbmMouse + e.button.button;
        else if (e.type == SDL_EVENT_MOUSE_WHEEL && e.wheel.y != 0) g_got = kKbmMouse + (e.wheel.y > 0 ? 6 : 7);
        else return false;
        anim::wake(0.3f);
        return true;
    }
    if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_ESCAPE) { wait_end(); return true; }
    if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        static const std::pair<int, int> map[] = {{SDL_GAMEPAD_BUTTON_EAST, 0}, {SDL_GAMEPAD_BUTTON_SOUTH, 1}, {SDL_GAMEPAD_BUTTON_NORTH, 2}, {SDL_GAMEPAD_BUTTON_WEST, 3},
            {SDL_GAMEPAD_BUTTON_LEFT_STICK, 4}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK, 5}, {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 6}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 7},
            {SDL_GAMEPAD_BUTTON_START, 10}, {SDL_GAMEPAD_BUTTON_BACK, 11}, {SDL_GAMEPAD_BUTTON_DPAD_LEFT, 12}, {SDL_GAMEPAD_BUTTON_DPAD_UP, 13},
            {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, 14}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, 15}, {SDL_GAMEPAD_BUTTON_TOUCHPAD, 11}};
        for (auto& m : map)
            if (m.first == e.gbutton.button) g_got = m.second;
        return true;
    }
    if (e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && e.gaxis.value > 12000 && (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || e.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)) {
        g_got = e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? 8 : 9;
        return true;
    }
    return false;
}
