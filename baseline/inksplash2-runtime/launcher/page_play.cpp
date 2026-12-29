// The Play page: the button, how to play (controller or keyboard and mouse, online or not), what is on right now. And what
// other pages share: players' pictures and presence, stage pictures, the invitation to sign in.
#include "shell.h"

#include <algorithm>
#include <cmath>

// ---------------------------------------------------------------- shared by pages
ImVec4 presence_colour(const string& s) { return s == "playing" ? theme().a : s == "online" ? COL_OK : ImVec4(0.58f, 0.54f, 0.68f, 1); }
string presence_text(const J& p) {
    string s = p["status"].str("offline");
    if (s != "offline") return T(("status." + s).c_str());
    int64_t t = iso_time(p["last_seen"].str());
    return t > 0 ? TF("friends.seen", fmt_ago(t).c_str()) : T("status.offline");
}
static string avatar_version(const J& p) {   // (".../avatars/ID/HASH.png?size=128": HASH changes when the picture does)
    string u = p["avatar_url"].str(), v;
    u = u.substr(0, u.find('?'));
    for (char c : u.substr(u.rfind('/') == string::npos ? 0 : u.rfind('/') + 1)) {
        if (!isalnum((unsigned char)c) && c != '_') break;
        v += c;
    }
    return v.substr(0, 40);
}
void player_row_avatar(const J& p, float r, bool dot) {
    ImVec2 q = ImGui::GetCursorScreenPos(), c(q.x + r, q.y + r);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    string st = p["status"].str("offline");
    avatar_draw(dl, c, r, net::avatar(p["pid"].u(), avatar_version(p)), p["name"].str(), 1);
    if (dot) {
        ImVec2 d(c.x + r * 0.72f, c.y + r * 0.72f);
        float s = std::max(px(5), r * 0.24f);
        dl->AddCircleFilled(d, s + px(2.5f), U(mix(COL_CARD, COL_CARD2, 0.5f)), 24);
        dl->AddCircleFilled(d, s, U(presence_colour(st)), 24);
    }
    ImGui::Dummy(ImVec2(2 * r, 2 * r));
}
bool stage_card(int64_t stage, float w, float h, const string& name) {
    ImVec2 p = ImGui::GetCursorScreenPos(), e(p.x + w, p.y + h);
    ImGui::PushID((int)stage);
    bool r = ImGui::InvisibleButton("##stage", ImVec2(w, h));
    float hv = anim::to(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f, 9);
    ImGui::PopID();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float rd = px(13);
    if (SDL_Texture* t = game_stage(stage)) {
        float k = 0.5f / (1 + 0.07f * hv), tw = 1, th = 1;   // (it comes closer under the mouse)
        SDL_GetTextureSize(t, &tw, &th);
        float s = std::max(w / tw, h / th), u = w / (tw * s) * k, v = h / (th * s) * k;
        dl->AddImageRounded(ImTextureRef((ImTextureID)(intptr_t)t), p, e, ImVec2(0.5f - u, 0.5f - v), ImVec2(0.5f + u, 0.5f + v), U(ImVec4(1, 1, 1, 1)), rd);
    } else {
        grad_rect(dl, p, e, ImVec4(0.30f, 0.20f, 0.48f, 1), ImVec4(0.16f, 0.12f, 0.27f, 1), rd, false);
        icon_at(dl, ImVec2((p.x + e.x) / 2, (p.y + e.y) / 2 - px(8)), 30, U(COL_TEXT, 0.20f), ICO_MAP_TRIFOLD);
    }
    if (!name.empty()) {
        Font f(F_bold, h > px(100) ? 17 : 15);
        string n = elide(name, w - px(20));
        float fs = ImGui::GetFontSize(), y = e.y - fs - px(9);
        int v0 = dl->VtxBuffer.Size;
        dl->AddRectFilled(ImVec2(p.x, e.y - fs - px(34)), e, U(ImVec4(0.04f, 0.02f, 0.08f, 0.92f)), rd, ImDrawFlags_RoundCornersBottom);
        for (int i = v0; i < dl->VtxBuffer.Size; i++) {   // (a shade that fades upwards)
            ImDrawVert& q = dl->VtxBuffer[i];
            float a = std::clamp((q.pos.y - (e.y - fs - px(34))) / px(24), 0.f, 1.f);
            q.col = (q.col & ~IM_COL32_A_MASK) | (ImU32)((float)(q.col >> IM_COL32_A_SHIFT) * a) << IM_COL32_A_SHIFT;
        }
        text_at(dl, ImVec2(p.x + px(11), y), U(COL_TEXT), n);
    }
    dl->AddRect(p, e, U(mix(ImVec4(1, 1, 1, 0.10f), theme().a, hv * 0.8f)), rd, px(1 + 0.8f * hv), 0);
    return r;
}
void page_need_account() {
    card_begin("need");
    gap(18);
    empty_state(ICO_DISCORD_LOGO, T("home.not_signed_in"), T("login.text"));
    float bw = btn_width(T("login.discord"), true);
    ImGui::SetCursorPosX((ImGui::GetWindowWidth() - bw) / 2);
    ImGui::BeginDisabled(login_running());
    if (btn(T("login.discord"), ICO_DISCORD_LOGO, B_DISCORD)) start_login(false);
    ImGui::EndDisabled();
    gap(6);
    centered(T_SMALL, T("login.friends"), COL_DIM);
    gap(20);
    card_end();
}

// ---------------------------------------------------------------- the play button
namespace {
struct Drop { ImVec2 at, v; float r, rot, life; int kind; bool second; };
vector<Drop> g_drops;
void burst(ImVec2 c, float w) {   // ink flies out of the button
    if (anim::reduced()) return;
    uint32_t s = (uint32_t)(anim::now() * 1000) | 1;
    auto rnd = [&] { s = s * 1664525u + 1013904223u; return (float)(s >> 8) / 16777216.f; };
    for (int i = 0; i < 26; i++) {
        float a = 6.283f * rnd(), sp = px(180 + 420 * rnd());
        g_drops.push_back({ImVec2(c.x + std::cos(a) * w * 0.3f, c.y + std::sin(a) * px(26)), ImVec2(std::cos(a) * sp, std::sin(a) * sp - px(120)), px(8 + 26 * rnd()), 6.28f * rnd(), 0.65f + 0.5f * rnd(), (int)(rnd() * 4), rnd() > 0.5f});
    }
}
void draw_drops() {
    if (g_drops.empty()) return;
    anim::wake(0.1f);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    float dt = anim::dt();
    for (auto& d : g_drops) {
        d.at.x += d.v.x * dt;
        d.at.y += d.v.y * dt;
        d.v.y += px(900) * dt;
        d.life -= dt;
        fx_splat(dl, d.at, d.r, d.second ? theme().b : theme().a, d.kind, d.rot, std::clamp(d.life * 3, 0.f, 1.f));
    }
    g_drops.erase(std::remove_if(g_drops.begin(), g_drops.end(), [](const Drop& d) { return d.life <= 0; }), g_drops.end());
}

bool play_button(ImVec2 p, ImVec2 s, const char* label, const string& sub, const char* icon, bool enabled, bool busy) {
    ImGui::SetCursorScreenPos(p);
    ImGui::BeginDisabled(!enabled);
    bool r = ImGui::InvisibleButton("play", s, ImGuiButtonFlags_EnableNav);
    ImGui::EndDisabled();
    ImGuiID id = ImGui::GetItemID();
    float h = anim::to(id, enabled && ImGui::IsItemHovered() ? 1.f : 0.f, 12), d = anim::spring(id + 1, ImGui::IsItemActive() ? 1.f : 0.f, 480, 20), on = anim::to(id + 2, enabled || busy ? 1.f : 0.45f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float br = 0.5f + 0.5f * std::sin(anim::t() * 1.7f), in = px(3) * d - px(3) * h;
    ImVec2 a(p.x + in, p.y + in), b(p.x + s.x - in, p.y + s.y - in), c((a.x + b.x) / 2, (a.y + b.y) / 2);
    const Theme& th = theme();
    dl->PushClipRectFullScreen();
    fx_glow(dl, c, s.x * (0.72f + 0.05f * br + 0.06f * h), th.a, (0.34f + 0.12f * br + 0.22f * h) * on);
    // ink under it, that moves a little
    float t = anim::t();
    fx_splat(dl, ImVec2(a.x + px(18), b.y - px(14)), px(66 + 5 * h), th.b, 1, 0.5f + 0.05f * std::sin(t * 0.8f), 0.95f * on);
    fx_splat(dl, ImVec2(b.x - px(16), a.y + px(40)), px(58 + 4 * h), th.a, 2, 1.1f + 0.05f * std::cos(t * 0.7f), 0.95f * on);
    fx_splat(dl, ImVec2(b.x - px(90), b.y - px(4)), px(42 + 4 * h), th.b, 3, 2.4f + 0.06f * std::sin(t * 0.6f), 0.9f * on);
    dl->PopClipRect();
    float rd = px(26);
    fx_shadow(dl, a, ImVec2(b.x, b.y + px(5)), rd, px(20), 0.45f);
    grad_rect(dl, a, b, lighter(mix(th.a, COL_CARD2, 1 - on), 0.10f * h), lighter(mix(th.b, COL_CARD2, 1 - on), 0.10f * h), rd);
    // a light goes across it
    if (enabled && !anim::reduced()) {
        float k = std::fmod(t * 0.22f, 1.f) * 2.2f - 0.6f;
        float R = s.y * 0.9f, near = std::clamp(std::min(k, 1 - k) * (b.x - a.x) / R, 0.f, 1.f);   // (it fades at both ends: no edge where it is cut)
        if (near > 0) {
            dl->PushClipRect(ImVec2(a.x + rd * 0.35f, a.y), ImVec2(b.x - rd * 0.35f, b.y), true);
            fx_glow(dl, ImVec2(a.x + (b.x - a.x) * k, c.y), R, ImVec4(1, 1, 1, 1), 0.30f * near * near);
            dl->PopClipRect();
        }
    }
    dl->AddRect(ImVec2(a.x + px(1.5f), a.y + px(1.5f)), ImVec2(b.x - px(1.5f), b.y - px(1.5f)), U(ImVec4(1, 1, 1, 0.28f)), rd, px(1.5f), 0);
    ImVec4 ink = over(mix(th.a, th.b, 0.4f));
    Font f(F_black, 38);
    float isz = 44, tw = ImGui::CalcTextSize(label).x, w0 = px(isz + 14) + tw, x = c.x - w0 / 2 + px(2) * h, dy = sub.empty() ? 0 : px(9);
    if (x < a.x + px(16)) x = a.x + px(16);
    if (busy) spinner(dl, ImVec2(x + px(isz) / 2, c.y - dy), px(15), ink);
    else icon_at(dl, ImVec2(x + px(isz) / 2, c.y - dy), isz + 3 * h, U(ink), icon);
    text_at(dl, ImVec2(x + px(isz + 14), c.y - dy - ImGui::GetFontSize() / 2), U(ink), elide(label, b.x - x - px(isz + 26)));
    if (!sub.empty()) {
        Font g(F_bold, 15.5f);
        text_center(dl, ImVec2(a.x, b.y - px(30)), ImVec2(b.x, b.y - px(9)), U(ink, 0.80f), elide(sub, s.x - px(40)));
    }
    if (r) burst(c, s.x);
    return r;
}

bool two_lines(const char* id, const vector<string>& items, int* sel, float w, float h) {   // the pill, one choice above the other
    ImGui::PushID(id);
    Font f(F_bold, 17);
    ImVec2 p = ImGui::GetCursorScreenPos(), e(p.x + w, p.y + h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float m = px(5), rh = (h - 2 * m) / (float)items.size(), rd = px(26);
    dl->AddRectFilled(p, e, U(ImVec4(0.05f, 0.03f, 0.09f, 0.62f)), rd);
    dl->AddRect(p, e, U(ImVec4(1, 1, 1, 0.10f)), rd, px(1), 0);
    float y = p.y + m + rh * anim::spring(ImGui::GetID("slide"), (float)*sel, 340, 27);
    grad_rect(dl, ImVec2(p.x + m, y), ImVec2(e.x - m, y + rh), theme().a, theme().b, rd - m);
    bool changed = false;
    for (int i = 0; i < (int)items.size(); i++) {
        ImVec2 a(p.x + m, p.y + m + rh * (float)i);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##s", ImVec2(w - 2 * m, rh), ImGuiButtonFlags_EnableNav) && *sel != i) *sel = i, changed = true;
        float on = anim::to(ImGui::GetItemID(), *sel == i ? 1.f : 0.f, 16), hv = anim::to(ImGui::GetItemID() + 1, ImGui::IsItemHovered() ? 1.f : 0.f);
        text_at(dl, ImVec2(a.x + px(17), a.y + (rh - ImGui::GetFontSize()) / 2), U(mix(mix(COL_DIM, COL_TEXT, hv), over(mix(theme().a, theme().b, 0.5f)), on)), elide(items[(size_t)i], w - px(34)));
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(w, h));
    ImGui::PopID();
    return changed;
}

// ---------------------------------------------------------------- what is on, on the right
bool side_head(const char* title, const ImVec4& c, const string& right) {   // a card's title; true when it is clicked
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    bool r = ImGui::InvisibleButton(title, ImVec2(w, px(26)), ImGuiButtonFlags_EnableNav);
    float h = anim::to(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f);
    dl->AddRectFilled(ImVec2(p.x, p.y + px(4)), ImVec2(p.x + px(5), p.y + px(21)), U(c), px(3));
    float rw = 0, tw;
    { Font f(F_bold, 18.5f); tw = ImGui::CalcTextSize(title).x; }
    { Font f(F_bold, 15); rw = right.empty() ? 0 : ImGui::CalcTextSize(right.c_str()).x + px(20); }
    bool tight = tw > w - rw - px(20);   // (both a little smaller rather than cut)
    if (!right.empty()) {
        Font f(F_bold, tight ? 13.f : 15.f);
        rw = ImGui::CalcTextSize(right.c_str()).x + px(20);
        text_at(dl, ImVec2(p.x + w - rw + px(4) - px(2) * h, p.y + px(5)), U(COL_DIM), right);
    }
    icon_at(dl, ImVec2(p.x + w - px(7) + px(2) * h, p.y + px(13)), 15, U(mix(COL_DIM, COL_TEXT, h)), ICO_CARET_RIGHT, false);
    Font f(F_bold, tight ? 16.5f : 18.5f);
    text_at(dl, ImVec2(p.x + px(14), p.y + px(tight ? 3.f : 2.f)), U(COL_TEXT), elide(title, w - rw - px(18)));
    return r;
}
const J& current(const J& list) {   // (the period we are in)
    static const J none;
    int64_t n = now_s();
    for (size_t i = 0; i < list.size(); i++)
        if (iso_time(list.at(i)["start"].str()) <= n && n < iso_time(list.at(i)["end"].str())) return list.at(i);
    return none;
}
void two_stages(const J& st, float h) {
    float w = ImGui::GetContentRegionAvail().x, g = px(8);
    size_t n = std::min<size_t>(2, st.size());
    ImVec2 p = ImGui::GetCursorScreenPos();
    for (size_t i = 0; i < n; i++) {
        float cw = (w - g * (float)(n - 1)) / (float)n;
        ImGui::SetCursorScreenPos(ImVec2(p.x + (float)i * (cw + g), p.y));
        ImGui::PushID((int)i);   // (two stages this version does not know have the same number)
        if (stage_card(st.at(i)["id"].i(-1), cw, h, name_of("stages", st.at(i)["id"].i(-1), st.at(i)["name"].str().c_str()))) go(PG_ROTATIONS);
        ImGui::PopID();
    }
}
void side_rotation(const J& rot) {
    const J& t = current(rot["turf"]);
    card_begin("s_turf", 0, 0, 1);
    if (!t) {
        if (side_head(T("turf.title"), theme().a, "")) go(PG_ROTATIONS);
        label_dim(T("sched.unavailable"));
        card_end();
        return;
    }
    int64_t left = iso_time(t["end"].str()) - now_s();
    if (side_head(T("turf.title"), theme().a, left < 48 * 3600 ? fmt_left(left) : "")) go(PG_ROTATIONS);
    gap(6);
    two_stages(t["stages"], px(84));
    struct { const char* key; const char* title; ImVec4 c; } l[] = {{"ranked", "mode.ranked", COL_ORANGE}, {"league", "mode.league", COL_PINK}};
    if (rot["ranked_known"].b())
        for (auto& m : l)
            if (const J& r = current(rot[m.key]); r) {   // one line each
                ImVec2 p = ImGui::GetCursorScreenPos();
                float w = ImGui::GetContentRegionAvail().x;
                ImDrawList* dl = ImGui::GetWindowDrawList();
                gap(4);
                dl->AddCircleFilled(ImVec2(p.x + px(6), p.y + px(14)), px(4), U(m.c), 16);
                string names;
                for (size_t i = 0; i < r["stages"].size(); i++) names += (i ? " · " : "") + name_of("stages", r["stages"].at(i)["id"].i(), r["stages"].at(i)["name"].str().c_str());
                { Font f(F_bold, 15.5f); text_at(dl, ImVec2(p.x + px(18), p.y + px(5)), U(COL_TEXT), elide(string(T(m.title)) + " · " + r["mode"].str(), w - px(20))); }
                { Font f(T_TINY); text_at(dl, ImVec2(p.x + px(18), p.y + px(25)), U(COL_DIM), elide(names, w - px(20))); }
                ImGui::Dummy(ImVec2(w, px(38)));
            }
    card_end();
}
void side_salmon(const J& rot) {
    const J& all = rot["coop"];
    const J* c = nullptr;
    for (size_t i = 0; i < all.size() && !c; i++)
        if (iso_time(all.at(i)["end"].str()) > now_s()) c = &all.at(i);
    card_begin("s_coop", 0, 0, 1);
    if (!c) {
        if (side_head("Salmon Run", COL_ORANGE, "")) go(PG_ROTATIONS);
        label_dim(T(all.size() ? "salmon.none" : "sched.unavailable"));
        card_end();
        return;
    }
    int64_t s = iso_time((*c)["start"].str()), e = iso_time((*c)["end"].str());
    bool open = s <= now_s();
    if (side_head("Salmon Run", COL_ORANGE, open ? fmt_left(e - now_s()) : TF("salmon.in", fmt_left(s - now_s()).c_str()))) go(PG_ROTATIONS);
    gap(6);
    float w = ImGui::GetContentRegionAvail().x;
    const J& st = (*c)["stage"];
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * (open ? 1.f : 0.80f));
    if (stage_card(st["id"].i(-1), w, px(84), name_of("coop_stages", st["id"].i(-1), st["name"].str().c_str()))) go(PG_ROTATIONS);
    gap(-4);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const J& ws = (*c)["weapons"];
    size_t n = std::min<size_t>(4, ws.size());
    float g = px(8), iw = (w - g * 3) / 4, ih = px(50);
    for (size_t i = 0; i < n; i++) {
        int64_t id = ws.at(i)["id"].i(-1);
        ImVec2 a(p.x + (float)i * (iw + g), p.y), b(a.x + iw, a.y + ih);
        dl->AddRectFilled(a, b, U(ImVec4(1, 1, 1, 0.09f)), px(12));
        if (SDL_Texture* t = game_weapon(id)) picture_fit(dl, t, ImVec2(a.x + px(3), a.y + px(2)), ImVec2(b.x - px(3), b.y - px(2)), U(ImVec4(1, 1, 1, 1)));
        else icon_at(dl, ImVec2((a.x + b.x) / 2, (a.y + b.y) / 2), 25, U(id == -2 ? COL_ORANGE : id < 0 ? theme().a : COL_DIM), id < 0 ? ICO_QUESTION : ICO_SWORD);
        ImGui::SetCursorScreenPos(a);
        ImGui::Dummy(ImVec2(iw, ih));
        tip(name_of("weapons", id, ws.at(i)["name"].str().c_str()).c_str());
    }
    ImGui::PopStyleVar();
    card_end();
}
void side_friends() {
    if (!account().in) return;
    const J& fr = feed()["friends"]["friends"];
    vector<const J*> on;
    for (size_t i = 0; i < fr.size(); i++)
        if (fr.at(i)["status"].str() != "offline") on.push_back(&fr.at(i));
    card_begin("s_friends", 0, 0, 1);
    if (side_head(T("home.friends_online"), COL_PINK, on.empty() ? "" : std::to_string(on.size()))) go(PG_FRIENDS);
    if (on.empty()) {
        label_dim(T("home.no_friends_online"));
        card_end();
        return;
    }
    gap(4);
    for (size_t i = 0; i < on.size() && i < 4; i++) {
        const J& f = *on[i];
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        ImGui::PushID((int)i);
        if (ImGui::InvisibleButton("##f", ImVec2(w, px(44)), ImGuiButtonFlags_EnableNav)) go(PG_PROFILE, f["pid"].u());
        float h = anim::to(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(ImVec2(p.x - px(6), p.y), ImVec2(p.x + w + px(6), p.y + px(44)), U(ImVec4(1, 1, 1, 0.08f * h)), px(12));
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + px(5)));
        player_row_avatar(f, px(17));
        { Font q(F_bold, 16.5f); text_at(dl, ImVec2(p.x + px(46), p.y + px(4)), U(COL_TEXT), elide(f["name"].str(), w - px(50))); }
        { Font q(T_TINY); text_at(dl, ImVec2(p.x + px(46), p.y + px(24)), U(presence_colour(f["status"].str())), presence_text(f)); }
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + px(44)));
        ImGui::Dummy(ImVec2(w, 0));
        ImGui::PopID();
    }
    card_end();
}
void side_fest(const J& f) {
    string st = f["state"].str();
    if (!f || st == "past" || st == "upcoming" || f["teams"].size() < 2) return;
    int64_t s = iso_time(f["start"].str()), e = iso_time(f["end"].str());
    const J &ta = f["teams"].at(0), &tb = f["teams"].at(1);
    ImVec4 a = hex_col(ta["color"].str(), COL_INK), b = hex_col(tb["color"].str(), COL_PINK);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x, h = px(92);
    if (ImGui::InvisibleButton("fest", ImVec2(w, h), ImGuiButtonFlags_EnableNav)) go(PG_FESTIVAL);
    float hv = anim::to(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 q(p.x + w, p.y + h);
    bool whole = p.y >= dl->GetClipRectMin().y - 1 && q.y <= dl->GetClipRectMax().y + 1;   // (then its shadow may go past the list's edge)
    if (whole) dl->PushClipRectFullScreen();
    fx_shadow(dl, p, q, px(18), px(18), 0.45f);
    if (whole) dl->PopClipRect();
    grad_rect(dl, p, q, lighter(a, 0.08f * hv), lighter(b, 0.08f * hv), px(18));
    dl->PushClipRect(p, q, true);
    fx_splat(dl, ImVec2(p.x + w * 0.5f, p.y + h * 0.40f), px(58), COL_BG, 0, 0.3f, 0.9f);
    dl->PopClipRect();
    { Font g(F_black, 22); text_center(dl, ImVec2(p.x + w * 0.38f, p.y + px(12)), ImVec2(p.x + w * 0.62f, p.y + px(60)), U(COL_TEXT), "VS"); }
    { Font g(F_black, 19);
      text_center(dl, ImVec2(p.x + px(6), p.y + px(12)), ImVec2(p.x + w * 0.38f, p.y + px(58)), U(over(a)), elide(ta["short_name"].str(ta["name"].str().c_str()), w * 0.34f));
      text_center(dl, ImVec2(p.x + w * 0.62f, p.y + px(12)), ImVec2(q.x - px(6), p.y + px(58)), U(over(b)), elide(tb["short_name"].str(tb["name"].str().c_str()), w * 0.34f)); }
    Font g(F_bold, 15);
    string t = st == "announced" ? TF("fest.starts_in", fmt_left(s - now_s()).c_str()) : st == "running" ? TF("fest.running_ends", fmt_left(e - now_s()).c_str()) : T(st == "counting" ? "fest.counting" : "fest.results_ready");
    float tw = std::min(w - px(24), ImGui::CalcTextSize(t.c_str()).x + px(24));
    ImVec2 k(p.x + (w - tw) / 2, q.y - px(32));
    dl->AddRectFilled(k, ImVec2(k.x + tw, k.y + px(24)), U(COL_BG, 0.85f), px(12));
    text_center(dl, k, ImVec2(k.x + tw, k.y + px(24)), U(COL_TEXT), elide(t, tw - px(12)));
}

// ---------------------------------------------------------------- banners, top left
void banner(const char* id, const ImVec4& c, const char* icon, const string& title, const string& text, const std::function<void(float)>& buttons) {
    float w = std::min(ImGui::GetContentRegionAvail().x, px(620));
    ImVec2 p = ImGui::GetCursorScreenPos();
    float in = anim::from(ImGui::GetID(id), 0, 1, 7);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * in);
    ImGui::SetCursorScreenPos(ImVec2(p.x - px(24) * (1 - in), p.y));
    card_begin(id, w, 0, 1);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 q = ImGui::GetCursorScreenPos(), wp = ImGui::GetWindowPos();
    dl->AddRectFilled(ImVec2(wp.x, wp.y + px(14)), ImVec2(wp.x + px(5), wp.y + ImGui::GetWindowHeight() - px(14)), U(c), px(3), ImDrawFlags_RoundCornersRight);
    icon_at(dl, ImVec2(q.x + px(16), q.y + px(16)), 30, U(c), icon);
    ImGui::SetCursorScreenPos(ImVec2(q.x + px(44), q.y));
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(0);
    { Font f(T_STRONG); ImGui::TextUnformatted(title.c_str()); }
    ImGui::PopTextWrapPos();
    if (!text.empty()) label_dim(text);
    if (buttons) gap(4), buttons(ImGui::GetContentRegionAvail().x);
    ImGui::EndGroup();
    card_end();
    ImGui::PopStyleVar();
}
void banners() {
    if (g_upd == 3 && !job_busy() && !rebuild_paused())
        banner("b_upd", COL_PURPLE, ICO_DOWNLOAD_SIMPLE, T("home.update_ready"), T("note.update_h"), [](float) {
            ImGui::BeginDisabled(G.running || G.starting);
            if (btn(T("home.update"), ICO_DOWNLOAD_SIMPLE, B_SECOND, ImVec2(0, 0), true)) start_rebuild(true);
            ImGui::EndDisabled();
        });
    if (cloud_state() == CL_CONFLICT && !G.running && !G.starting)
        banner("b_save", COL_CYAN, ICO_CLOUD, T("cloud.two"), T("cloud.two_note"), [](float) {
            if (btn(T("cloud.choose"), ICO_ARROWS_LEFT_RIGHT, B_INK, ImVec2(0, 0), true)) cloud_sync_now();
        });
    if (prep_offer())
        banner("b_prep", COL_PINK, ICO_LIGHTNING, T("prep.offer"), T("prep.offer_h"), [](float) {
            if (btn(T("prep.start"), ICO_LIGHTNING, B_SECOND, ImVec2(0, 0), true)) prep_start();
            ImGui::SameLine();
            if (btn(T("prep.later"), nullptr, B_GHOST, ImVec2(0, 0), true)) C.set("prep", "0"), toast(TK_INFO, T("prep.later_h"));
        });
    if (G.ended && G.crashed && !G.running && !G.starting) {   // (what the question left open, or became)
        int rep = G.report;
        string sl;
        {
            std::lock_guard<std::mutex> g(G.mu);
            sl = G.short_log;
        }
        string what = rep == REPORT_SENDING ? T("game.report") : rep == REPORT_SENT ? T("game.report_ok") : rep == REPORT_FAILED ? T("game.report_fail") : TF("home.log", sl.c_str());
        banner("b_crash", COL_BAD, ICO_BUG, TF("home.crash", (int)G.code), what, [rep](float) {
            if (report_can() && (rep == REPORT_NONE || rep == REPORT_FAILED)) {
                if (btn(T(rep == REPORT_FAILED ? "c.retry" : "home.send_report"), ICO_PAPER_PLANE_TILT, B_DANGER, ImVec2(0, 0), true)) send_report(true);
                ImGui::SameLine();
            }
            if (btn(T("home.open_folder"), ICO_FOLDER_OPEN, B_SOFT, ImVec2(0, 0), true)) plat::open_path(state(""));
            ImGui::SameLine();
            if (btn(T(rep == REPORT_SENT ? "c.close" : "home.ignore"), nullptr, B_GHOST, ImVec2(0, 0), true)) G.ended = false;
        });
    }
}
}  // namespace

void page_play() {
    const net::Res& r = net::get("/api/app/rotations?lang=" + g_lang, 300);
    const J& rot = r.j;
    ImVec2 o = ImGui::GetCursorScreenPos();
    float W = ImGui::GetContentRegionAvail().x, H = ImGui::GetContentRegionAvail().y, rw = std::clamp(W * 0.33f, px(280), px(372)), lw = W - rw - px(26);
    // the right column
    ImGui::SetCursorScreenPos(ImVec2(o.x + W - rw - px(8), o.y - px(6)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(8), px(6)));
    ImGui::BeginChild("side", ImVec2(rw + px(16), H + px(12)), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    smooth_scroll();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(8), px(12)));
    float wait = 0;
    auto card = [&](const std::function<void()>& f) {   // (one after the other)
        ImGui::PushID((int)(wait * 100));
        float in = anim::reduced() ? 1 : anim::from(ImGui::GetID("in"), -wait * 4, 1, 5);
        in = std::clamp(in, 0.f, 1.f);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * in);
        ImGui::SetCursorPosX(px(8) + px(26) * (1 - in));
        ImGui::BeginGroup();
        f();
        ImGui::EndGroup();
        ImGui::PopStyleVar();
        ImGui::PopID();
        wait += 0.12f;
    };
    card([&] { side_fest(rot["festival"]); });
    card([&] { side_rotation(rot); });
    card([&] { side_salmon(rot); });
    card([&] { side_friends(); });
    ImGui::PopStyleVar();
    ImGui::EndChild();

    // the button and its choices: the pill is beside it when there is room, in two lines if need be, else under it
    bool online = C.on("online", true), busy = G.starting || G.running, stopped = busy && !G.running;
    const string pad = string(ICO_GAME_CONTROLLER) + "  " + T("play.pad"), kbm = string(ICO_KEYBOARD) + "  " + T("play.kbm");
    float one, two;   // (the pill's width: on one line, on two)
    { Font f(F_bold, 18.5f);
      float a1 = ImGui::CalcTextSize(pad.c_str()).x, a2 = ImGui::CalcTextSize(kbm.c_str()).x;
      one = a1 + a2 + px(48 * 0.45f) * 4 + px(8); }
    { Font f(F_bold, 17); two = std::max(ImGui::CalcTextSize(pad.c_str()).x, ImGui::CalcTextSize(kbm.c_str()).x) + px(44); }
    int where = lw >= px(400 + 24) + one ? 0 : lw >= px(330 + 16) + two ? 1 : 2;
    float bw = std::min(where == 1 ? lw - two - px(16) : lw, px(400)), bh = px(104), base = o.y + H - px(6), row = px(48);
    float y0 = base - px(44) - bh - (where == 2 ? row + px(14) : 0);
    string st, link;
    {
        std::lock_guard<std::mutex> g(G.mu);
        st = G.status;
        link = G.link;
    }
    const Acct& a = account();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    fx_glow(dl, ImVec2(o.x + px(190), y0 - px(30)), px(430), COL_BG, 0.85f);   // (the words stay readable on the picture)
    auto over_picture = [&](ImVec2 at, ImU32 c, const string& s) {
        for (ImVec2 d : {ImVec2(px(1), px(1)), ImVec2(0, px(2)), ImVec2(-px(1), px(1))}) text_at(dl, ImVec2(at.x + d.x, at.y + d.y), U(COL_BG, 0.45f), s);
        text_at(dl, at, c, s);
    };
    auto shade = [&](const string& one, const string& two) {   // (behind both lines: the picture has white places)
        float w;
        { Font f(T_H2); w = ImGui::CalcTextSize(one.c_str()).x; }
        { Font f(T_BODY); w = std::min(lw, std::max(w, ImGui::CalcTextSize(two.c_str()).x)); }
        dl->PushClipRectFullScreen();
        fx_shadow(dl, ImVec2(o.x, y0 - px(64)), ImVec2(o.x + w, y0 - px(two.empty() ? 52.f : 30.f)), px(20), px(34), 0.60f);
        dl->PopClipRect();
    };
    if (!busy) {
        string who = !online ? T("home.offline") : a.in && !a.name.empty() ? TF("home.signed_in", a.name.c_str()) : T("home.not_signed_in");
        string more = T(!online ? "home.offline_sub" : a.in ? "home.online_sub" : "home.login_sub");
        shade(who, more);
        { Font f(T_H2); over_picture(ImVec2(o.x, y0 - px(74)), U(COL_TEXT), elide(who, lw)); }
        { Font f(T_BODY); over_picture(ImVec2(o.x, y0 - px(42)), U(mix(COL_DIM, COL_TEXT, 0.5f)), elide(more, lw)); }
    } else {
        shade(T(st.empty() ? "game.playing" : st.c_str()), link.empty() ? "" : T("home.browser_login"));
        { Font f(T_H2); over_picture(ImVec2(o.x, y0 - px(74)), U(theme().a), elide(T(st.empty() ? "game.playing" : st.c_str()), lw)); }
        if (!link.empty()) {
            Font f(T_BODY);
            over_picture(ImVec2(o.x, y0 - px(42)), U(COL_WARN), elide(T("home.browser_login"), lw));
        }
    }
    bool rebuild = job_is_rebuild(), pause = rebuild || job_yields(), can = !busy && (!g_job.running || pause);
    if (play_button(ImVec2(o.x, y0), ImVec2(bw, bh), T(busy ? (stopped ? "game.preparing" : "game.playing") : "home.play"), !busy && rebuild ? T("job.paused_s") : !busy && pause ? T(phone_making() ? "job.paused_s" : "prep.paused_s") : "", ICO_PLAY, can, busy)) {
        G.ended = false;
        if (pause) rebuild_pause_for_game(online);
        else play_game(online);
    }
    if (!busy && !can) tip(T("job.busy"));
    if (busy) {
        ImGui::SetCursorScreenPos(ImVec2(o.x + bw + px(16), y0 + (bh - px(44)) / 2));
        if (!link.empty()) {
            if (btn(T("home.open_login"), ICO_ARROW_SQUARE_OUT, B_DISCORD)) plat::open_url(link);
        } else if (G.running && btn(T("home.stop"), ICO_STOP, B_DANGER)) {
            confirm(T("home.confirm_stop"), [] { game_stop(); });
        }
    }
    // controller only | controller + keyboard and mouse
    int sel = setting_get("INKSPLASH_KBM") == "1" ? 1 : 0, was = sel;
    if (!busy || where == 2) {
        ImGui::SetCursorScreenPos(where == 0 ? ImVec2(o.x + bw + px(24), y0 + (bh - row) / 2) : where == 1 ? ImVec2(o.x + bw + px(16), y0) : ImVec2(o.x, y0 + bh + px(14)));
        ImGui::BeginDisabled(busy);
        if (where == 1) two_lines("input2", {pad, kbm}, &sel, two, bh);
        else segmented("input", {pad, kbm}, &sel, 0, 48);
        ImGui::EndDisabled();
        if (sel != was) setting_set("INKSPLASH_KBM", sel ? "1" : "0");
        tip(T("play.input"));
    }
    ImVec2 q(o.x + px(4), base - px(28));
    ImGui::SetCursorScreenPos(q);
    ImGui::BeginDisabled(busy || I.server.empty());
    if (toggle("online", &online)) C.set("online", online ? "1" : "0");
    ImGui::EndDisabled();
    { Font f(T_STRONG); text_at(dl, ImVec2(q.x + px(60), q.y + px(14) - ImGui::GetFontSize() / 2), U(COL_TEXT), elide(T("home.play_online"), o.x + lw - q.x - px(62))); }
    // whose picture it is
    if (backdrop_has_picture()) {
        Font f(T_TINY);
        string c = TF("play.credit", backdrop_credit());
        text_at(dl, ImVec2(o.x + lw - ImGui::CalcTextSize(c.c_str()).x, base - px(20)), U(COL_TEXT, 0.55f), c);
    }
    // messages, from the top
    ImGui::SetCursorScreenPos(ImVec2(o.x, o.y));
    ImGui::BeginChild("banners", ImVec2(lw, std::max(px(60), y0 - px(90) - o.y)), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
    banners();
    ImGui::EndChild();
    draw_drops();
}
