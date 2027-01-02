// Players: a profile (gear, battles with both teams, Salmon Run, drawings; one's own also has the accounts of this PC) and
// the friends.
#include "shell.h"

#include <algorithm>
#include <cmath>
#include <set>

void copy_text(const string& s) {
    SDL_SetClipboardText(s.c_str());
    toast(TK_OK, T("friends.copied"));
}
void friend_op(const char* op, uint64_t pid, const string& code) {
    string body = code.empty() ? "{\"pid\":" + std::to_string(pid) + "}" : "{\"code\":" + json_quote(code) + "}";
    net::call("POST", string("/api/app/friends/") + op, body, [](const net::Res& r) {
        string t = r.j["text"].str(r.error.c_str());
        toast(r.status == 200 ? TK_OK : TK_BAD, t.empty() ? T("err.server") : t);
        net::refresh("/api/app/friends");
        net::refresh("/api/app/profile/");
    });
}

namespace {
int64_t at(const J& x, const char* k) { return iso_time(x[k].str()); }
ImVec4 white(float a = 1) { return ImVec4(1, 1, 1, a); }

// an icon and a figure; returns the width used
float stat(ImDrawList* dl, ImVec2 p, const char* icon, const ImVec4& c, const string& v, const string& small = "") {
    icon_at(dl, ImVec2(p.x + px(9), p.y + px(10)), 18, U(c), icon);
    float x = p.x + px(23);
    { Font f(F_bold, 16.5f); text_at(dl, ImVec2(x, p.y), U(COL_TEXT), v); x += ImGui::CalcTextSize(v.c_str()).x; }
    if (!small.empty()) { Font f(T_TINY); text_at(dl, ImVec2(x + px(3), p.y + px(3)), U(COL_DIM), small); x += px(3) + ImGui::CalcTextSize(small.c_str()).x; }
    return x - p.x;
}
void hover_tip(ImVec2 p, ImVec2 s, const char* text) {
    if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p, ImVec2(p.x + s.x, p.y + s.y))) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(12), px(8)));
        ImGui::SetTooltip("%s", text);
        ImGui::PopStyleVar();
    }
}
void weapon_tile(ImDrawList* dl, ImVec2 p, float s, int64_t id) {
    dl->AddRectFilled(p, ImVec2(p.x + s, p.y + s), U(ImVec4(0.05f, 0.03f, 0.10f, 0.45f)), s * 0.26f);
    if (SDL_Texture* t = game_weapon(id)) picture_fit(dl, t, ImVec2(p.x + s * 0.05f, p.y + s * 0.05f), ImVec2(p.x + s * 0.95f, p.y + s * 0.95f), U(white()));
    else icon_at(dl, ImVec2(p.x + s / 2, p.y + s / 2), s / g_scale * 0.5f, U(COL_DIM), ICO_SWORD);
}
void ability(ImDrawList* dl, ImVec2 c, float r, int64_t id) {   // (255: a slot still locked)
    dl->AddCircleFilled(c, r, U(ImVec4(0.05f, 0.03f, 0.10f, 0.92f)), 40);
    if (SDL_Texture* t = game_ability(id)) picture_fit(dl, t, ImVec2(c.x - r * 0.94f, c.y - r * 0.94f), ImVec2(c.x + r * 0.94f, c.y + r * 0.94f), U(white()));
    else icon_at(dl, c, r / g_scale * 1.1f, U(COL_DIM), id == 255 ? ICO_LOCK : ICO_STAR);
    hover_tip(ImVec2(c.x - r, c.y - r), ImVec2(2 * r, 2 * r), id == 255 ? "?" : name_of("abilities", id).c_str());
}
const char* const kSlots[] = {"gear.head", "gear.clothes", "gear.shoes"};
const char* const kGearTables[] = {"gear_head", "gear_clothes", "gear_shoes"};
const char* const kGearIcons[] = {ICO_BASEBALL_CAP, ICO_T_SHIRT, ICO_SNEAKER};
void gear_picture(ImDrawList* dl, ImVec2 p, float s, int kind, int64_t id) {
    dl->AddRectFilled(p, ImVec2(p.x + s, p.y + s), U(white(0.09f)), px(15));
    if (SDL_Texture* t = game_gear(kind, id)) picture_fit(dl, t, ImVec2(p.x + px(3), p.y + px(3)), ImVec2(p.x + s - px(3), p.y + s - px(3)), U(white()));
    else icon_at(dl, ImVec2(p.x + s / 2, p.y + s / 2), s / g_scale * 0.5f, U(COL_TEXT, 0.35f), kGearIcons[std::clamp(kind, 0, 2)]);
}
void gear_card(const J& gear, uint64_t owner) {
    set_card("gear", "profile.gear", COL_PURPLE);
    label_dim(T("profile.gear_last"));
    for (size_t i = 0; i < gear.size(); i++) {
        const J& g = gear.at(i);
        int kind = (int)std::clamp<int64_t>(g["kind"].i(), 0, 2);
        int64_t id = g["id"].i(), price = g["price"].i();
        ImGui::PushID((int)i);
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x, s = px(84);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        gear_picture(dl, p, s, kind, id);
        float x = p.x + s + px(14), tw = w - s - px(14);
        { Font f(T_TINY); text_at(dl, ImVec2(x, p.y), U(COL_DIM), T(kSlots[kind])); }
        { Font f(F_bold, 17); text_at(dl, ImVec2(x, p.y + px(16)), U(COL_TEXT), elide(name_of(kGearTables[kind], id), tw)); }
        const J& ab = g["ab"];
        float cx = x + px(18);
        for (size_t k = 0; k < ab.size(); k++) {
            float r = px(k ? 13.5f : 18);
            ability(dl, ImVec2(cx, p.y + px(60)), r, ab.at(k).i(255));
            cx += k ? px(31) : px(37);
        }
        ImGui::Dummy(ImVec2(w, s));
        if (price > 0) {
            if (btn(TF("order.button", (int)price).c_str(), ICO_SHOPPING_BAG, B_SOFT, ImVec2(w, 0), true))
                net::call("POST", "/api/app/order", "{\"pid\":" + std::to_string(owner) + ",\"kind\":" + std::to_string(kind) + "}", [](const net::Res& r) {
                    string t = r.j["text"].str(r.error.c_str());
                    toast(r.status == 200 ? TK_OK : TK_BAD, t.empty() ? T("err.server") : t);
                    net::refresh("/api/app/profile/");
                });
            tip(T("order.hint"));
        }
        if (i + 1 < gear.size()) gap(4);
        ImGui::PopID();
    }
    card_end();
}
void order_card(const J& o) {
    if (!o) return;
    int kind = (int)std::clamp<int64_t>(o["kind"].i(), 0, 2);
    set_card("order", "order.title", COL_ORANGE);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x, s = px(84), x = p.x + s + px(14), tw = w - s - px(14);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    gear_picture(dl, p, s, kind, o["id"].i());
    { Font f(F_bold, 17); text_at(dl, ImVec2(x, p.y + px(2)), U(COL_TEXT), elide(name_of(kGearTables[kind], o["id"].i()), tw)); }
    { Font f(T_TINY);
      string from = o["from_name"].str();
      text_at(dl, ImVec2(x, p.y + px(24)), U(COL_DIM), elide(from.empty() ? T(kSlots[kind]) : TF("order.from", from.c_str()), tw)); }
    ability(dl, ImVec2(x + px(17), p.y + px(63)), px(17), o["skill"].i(255));
    icon_at(dl, ImVec2(x + px(54), p.y + px(63)), 19, U(COL_ORANGE), ICO_COINS);
    { Font f(F_bold, 17); text_at(dl, ImVec2(x + px(68), p.y + px(53)), U(COL_TEXT), fmt_num(o["price"].i())); }
    ImGui::Dummy(ImVec2(w, s));
    label_dim(T("order.pickup"), T_TINY);
    if (btn(T("order.cancel"), ICO_X, B_GHOST, ImVec2(0, 0), true))
        net::call("DELETE", "/api/app/order", "", [](const net::Res& r) {
            toast(r.status == 200 ? TK_OK : TK_BAD, r.j["text"].str(T("err.server")));
            net::refresh("/api/app/profile/");
        });
    card_end();
}

// ---------------------------------------------------------------- battles
std::set<string> g_open;   // the rows showing their teams
string g_kind;             // "": every mode
int g_shown = 12, g_shown_coop = 8;

const char* mode_icon(const string& k) { return k == "mode.fest" ? ICO_CONFETTI : k == "mode.league" ? ICO_USERS_THREE : k == "mode.ranked" ? ICO_TROPHY : k == "mode.x" ? ICO_CROWN : ICO_DROP; }
string score_text(const J& b, int i) {
    int64_t v = b["score"].at((size_t)i).i();
    return b["turf"].b() ? fmt_dec((double)v / 10, 1) + " %" : std::to_string(v);
}
void team_rows(const char* title, const J& team, const ImVec4& c, bool first_is_me, float w) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + px(30) + px(46) * (float)std::max<size_t>(1, team.size()) + px(6)), U(c, 0.10f), px(14));
    { Font f(F_bold, 15.5f); text_at(dl, ImVec2(p.x + px(12), p.y + px(8)), U(lighter(c, 0.15f)), title); }
    float y = p.y + px(30);
    for (size_t i = 0; i < team.size(); i++, y += px(46)) {
        const J& m = team.at(i);
        uint64_t pid = m.at(1).u();
        bool me = first_is_me && i == 0;
        ImGui::PushID((int)i);
        ImGui::SetCursorScreenPos(ImVec2(p.x + px(4), y));
        if (pid) {
            if (ImGui::InvisibleButton("##p", ImVec2(w - px(8), px(44)), ImGuiButtonFlags_EnableNav)) go(PG_PROFILE, pid == account().pid ? 0 : pid);
        } else ImGui::Dummy(ImVec2(w - px(8), px(44)));
        float h = anim::to(ImGui::GetID("##h"), pid && ImGui::IsItemHovered() ? 1.f : 0.f);
        ImGui::PopID();
        dl->AddRectFilled(ImVec2(p.x + px(4), y), ImVec2(p.x + w - px(4), y + px(44)), U(me ? alpha(c, 0.16f) : white(0.07f * h)), px(11));
        weapon_tile(dl, ImVec2(p.x + px(8), y + px(3)), px(38), m.at(2).i());
        // the figures from the right, the name in what is left
        string k = std::to_string(m.at(3).i()), a = m.at(4).i() ? "(" + std::to_string(m.at(4).i()) + ")" : "";
        float x = p.x + w - px(178);
        bool tight = w < px(330);
        if (tight) x = p.x + w - px(118);
        stat(dl, ImVec2(x, y + px(12)), ICO_CROSSHAIR, theme().a, k, a);
        stat(dl, ImVec2(x + px(64), y + px(12)), ICO_SKULL, COL_BAD, std::to_string(m.at(5).i()));
        if (!tight) stat(dl, ImVec2(x + px(112), y + px(12)), ICO_DROP, COL_CYAN, fmt_num(m.at(7).i()));
        float nw = x - (p.x + px(54)) - px(8);
        { Font f(F_bold, 16); text_at(dl, ImVec2(p.x + px(54), y + px(4)), U(me ? lighter(c, 0.2f) : COL_TEXT), elide(m.at(0).str(), nw)); }
        { Font f(T_TINY); text_at(dl, ImVec2(p.x + px(54), y + px(24)), U(COL_DIM), elide(name_of("weapons", m.at(2).i()), nw)); }
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y));
    ImGui::Dummy(ImVec2(w, px(30) + px(46) * (float)std::max<size_t>(1, team.size()) + px(6)));
}
void battle_row(const J& b, const string& key) {
    ImGui::PushID(key.c_str());
    bool win = b["win"].b(), open = g_open.count(key) > 0;
    uint64_t replay = b["replay"].u();
    const J &team = b["team"], &other = b["other"], &me = team.at(0);
    float w = ImGui::GetContentRegionAvail().x, h = px(88);
    ImVec4 c = win ? theme().a : COL_PINK;
    size_t rows = std::max(team.size(), other.size());
    bool side = w > px(560);
    float full = px(30) + px(46) * (float)std::max<size_t>(1, rows) + px(6), extra = side ? full : px(36) * 2 + px(46) * (float)(team.size() + other.size()) + px(8);
    ImGuiID id = ImGui::GetID("row");
    float o = anim::to(id, open ? 1.f : 0.f, 15), H = h + (extra + px(12)) * o;
    ImVec2 p = ImGui::GetCursorScreenPos(), e(p.x + w, p.y + H);
    if (!ImGui::IsRectVisible(p, e)) {
        ImGui::Dummy(ImVec2(w, H));
        ImGui::PopID();
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetNextItemAllowOverlap();
    if (ImGui::InvisibleButton("##row", ImVec2(w, h), ImGuiButtonFlags_EnableNav)) {
        if (open) g_open.erase(key);
        else g_open.insert(key);
    }
    float hv = anim::to(id + 1, ImGui::IsItemHovered() ? 1.f : 0.f), rd = px(16);
    dl->AddRectFilled(p, e, U(white(0.05f + 0.035f * hv + 0.02f * o)), rd);
    dl->AddRect(p, e, U(mix(white(0.06f), alpha(c, 0.55f), hv)), rd, px(1), 0);
    // the stage, the result over it
    float tw = px(w > px(620) ? 138 : 104);
    ImVec2 t0(p.x + px(8), p.y + px(8)), t1(p.x + px(8) + tw, p.y + h - px(8));
    if (SDL_Texture* t = game_stage(b["stage"].i(-1))) picture(dl, t, t0, t1, px(11), U(ImVec4(0.92f, 0.92f, 0.92f, 1)));
    else grad_rect(dl, t0, t1, ImVec4(0.30f, 0.20f, 0.48f, 1), ImVec4(0.16f, 0.12f, 0.27f, 1), px(11), false);
    {
        Font f(F_black, 15.5f);
        string r = T(win ? "vs.win" : "vs.lose");
        ImVec2 ts = ImGui::CalcTextSize(r.c_str());
        ImVec2 a(t0.x - px(3), t0.y + px(6));
        Tilt q(dl, a, -2);
        dl->AddRectFilled(a, ImVec2(a.x + ts.x + px(18), a.y + ts.y + px(6)), U(c), px(7));
        text_at(dl, ImVec2(a.x + px(9), a.y + px(3)), U(over(c)), r);
    }
    // on the right: open / close, the replay
    float rx = e.x - px(12);
    { ImVec2 q(rx - px(12), p.y + h / 2);
      Tilt r(dl, q, 180 * o);
      icon_at(dl, q, 17, U(mix(COL_DIM, COL_TEXT, hv)), ICO_CARET_DOWN, false); }
    rx -= px(34);
    bool wide = w > px(620);
    if (replay) {
        float bw = wide ? btn_width(T("replay.link"), true, true) : px(36);
        ImGui::SetCursorScreenPos(ImVec2(rx - bw, p.y + (h - px(wide ? 34 : 36)) / 2));
        if (wide ? btn(T("replay.link"), ICO_PLAY, B_SECOND, ImVec2(bw, 0), true) : icon_btn("replay", ICO_PLAY, T("replay.link"), 36, true)) go(PG_REPLAY, replay);
        rx -= bw + px(14);
    } else rx -= px(4);
    float x = t1.x + px(16);
    if (wide) {   // the score
        float sw = px(150), sx = rx - sw;
        string a = score_text(b, 0), z = score_text(b, 1);
        Font f(F_black, 18.5f);
        float aw = ImGui::CalcTextSize(a.c_str()).x, zw = ImGui::CalcTextSize(z.c_str()).x;
        text_at(dl, ImVec2(sx, p.y + px(20)), U(win ? c : COL_TEXT), a);
        text_at(dl, ImVec2(sx + sw - zw, p.y + px(20)), U(win ? COL_DIM : c), z);
        (void)aw;
        double va = b["score"].at(0).num(), vz = b["score"].at(1).num(), sum = va + vz;
        float k = sum > 0 ? (float)(va / sum) : 0.5f, by = p.y + px(48);
        dl->AddRectFilled(ImVec2(sx, by), ImVec2(sx + sw, by + px(8)), U(white(0.14f)), px(4));
        float kx = std::clamp(sw * k, px(4), sw - px(4));
        dl->AddRectFilled(ImVec2(sx, by), ImVec2(sx + kx - px(1.5f), by + px(8)), U(win ? c : COL_DIM), px(4));
        dl->AddRectFilled(ImVec2(sx + kx + px(1.5f), by), ImVec2(sx + sw, by + px(8)), U(win ? COL_DIM : c, win ? 0.5f : 1.f), px(4));
        rx = sx - px(16);
    }
    float cw = rx - x;
    string mode = T(b["kind"].str("mode.regular").c_str()), rule = b["rule"].str();
    string rn = rule.empty() ? "" : name_of("rules", 0, "");
    if (!rule.empty())
        if (const J& r = names()["rules"]; r) rn = r[rule].str();
    { Font f(F_bold, 17); text_at(dl, ImVec2(x, p.y + px(10)), U(COL_TEXT), elide(rn.empty() ? mode : rn, cw)); }
    { Font f(T_TINY); text_at(dl, ImVec2(x, p.y + px(32)), U(COL_DIM), elide(name_of("stages", b["stage"].i(-1)) + " · " + fmt_ago(at(b, "at")), cw)); }
    float y = p.y + px(55), sx = x + px(36);
    weapon_tile(dl, ImVec2(x - px(2), y - px(5)), px(30), me.at(2).i());
    struct S { const char* icon; ImVec4 c; string v, s; const char* tip; } st[] = {
        {ICO_CROSSHAIR, theme().a, std::to_string(me.at(3).i()), me.at(4).i() ? "(" + std::to_string(me.at(4).i()) + ")" : "", "vs.kills"},
        {ICO_SKULL, COL_BAD, std::to_string(me.at(5).i()), "", "vs.deaths"},
        {ICO_SPARKLE, COL_WARN, std::to_string(me.at(6).i()), "", "vs.specials"},
        {ICO_DROP, COL_CYAN, fmt_num(me.at(7).i()) + " p", "", "vs.inked"}};
    for (auto& s : st) {
        if (sx + px(56) > x + cw) break;
        float u = stat(dl, ImVec2(sx, y), s.icon, s.c, s.v, s.s);
        hover_tip(ImVec2(sx, y), ImVec2(u, px(22)), T(s.tip));
        sx += u + px(14);
    }
    // both teams
    if (o > 0.01f) {
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * o);
        ImGui::PushClipRect(ImVec2(p.x, p.y + h), e, true);
        float gw = px(10), cw2 = side ? (w - px(20) - gw) / 2 : w - px(20);
        ImGui::SetCursorScreenPos(ImVec2(p.x + px(10), p.y + h));
        ImGui::PushID("mine");
        team_rows(T("vs.my_team"), team, theme().a, true, cw2);
        ImGui::PopID();
        if (side) ImGui::SetCursorScreenPos(ImVec2(p.x + px(10) + cw2 + gw, p.y + h));
        else ImGui::SetCursorScreenPos(ImVec2(p.x + px(10), p.y + h + px(36) + px(46) * (float)team.size() + px(8)));
        ImGui::PushID("other");
        team_rows(T("vs.opponents"), other, COL_PINK, false, cw2);
        ImGui::PopID();
        ImGui::PopClipRect();
        ImGui::PopStyleVar();
    }
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(w, H));
    ImGui::PopID();
}
void more_button(size_t left, int* shown) {
    if (!left) return;
    float bw = btn_width(TF("profile.see_more", (int)left).c_str(), true);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (ImGui::GetContentRegionAvail().x - bw) / 2);
    if (btn((TF("profile.see_more", (int)left) + "##more").c_str(), ICO_CARET_DOWN)) *shown += 20;
}
void battles_tab(const net::Res& r) {
    const J& l = r.j["battles"];
    if (!l.size()) {
        card_begin("none");
        empty_state(ICO_DROP, T("profile.recent"), T("vs.none"));
        card_end();
        return;
    }
    vector<string> kinds;
    for (size_t i = 0; i < l.size(); i++)
        if (string k = l.at(i)["kind"].str(); std::find(kinds.begin(), kinds.end(), k) == kinds.end()) kinds.push_back(k);
    if (std::find(kinds.begin(), kinds.end(), g_kind) == kinds.end()) g_kind.clear();
    if (kinds.size() > 1) {   // one mode only
        vector<string> t = {T("profile.all_modes")};
        int sel = 0;
        float room = ImGui::GetContentRegionAvail().x, need = 0;
        { Font f(F_bold, 17); for (auto& k : kinds) need += ImGui::CalcTextSize(T(k.c_str())).x + px(64); }
        for (size_t i = 0; i < kinds.size(); i++) {
            t.push_back(string(mode_icon(kinds[i])) + (need < room - px(110) ? string("  ") + T(kinds[i].c_str()) : ""));
            if (g_kind == kinds[i]) sel = (int)i + 1;
        }
        if (segmented("kind", t, &sel)) g_kind = sel ? kinds[(size_t)sel - 1] : "", g_shown = 12;
        gap(2);
    }
    size_t n = 0, total = 0;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(8), px(10)));
    for (size_t i = 0; i < l.size(); i++) {
        const J& b = l.at(i);
        if (!g_kind.empty() && b["kind"].str() != g_kind) continue;
        if (total++ >= (size_t)g_shown) continue;
        battle_row(b, b["at"].str() + b["replay"].str() + b["kind"].str());
        n++;
    }
    more_button(total - n, &g_shown);
    ImGui::PopStyleVar();
}

// ---------------------------------------------------------------- Salmon Run
void shift_row(const J& s, const string& key) {
    ImGui::PushID(key.c_str());
    bool open = g_open.count(key) > 0;
    const J &kills = s["kills"], &team = s["team"];
    float w = ImGui::GetContentRegionAvail().x, h = px(100);
    int per = std::max(1, (int)((w - px(24)) / px(150)));
    ImGuiID id = ImGui::GetID("row");
    float o = anim::to(id, open ? 1.f : 0.f, 15);
    // with whom (up to nine others: on several lines), then the pay
    vector<string> with;
    if (team.size() && o > 0) {
        Font f(T_SMALL);
        string t, all, pay = fmt_num(s["score"].i()) + " pts · " + std::to_string(s["pay"].i()) + " %";
        for (size_t i = 0; i < team.size(); i++) t += (i ? ", " : "") + team.at(i).str();
        all = TF("coop.with", t.c_str());
        auto wide = [&](const string& x) { return ImGui::CalcTextSize(x.c_str()).x > w - px(28); };
        if (!wide(all + "   ·   " + pay)) with = {all + "   ·   " + pay};
        else {
            string line;
            for (size_t at = 0; at < all.size();) {   // (cut between two names)
                size_t cut = all.find(", ", at);
                cut = cut == string::npos ? all.size() : cut + 2;
                string piece = all.substr(at, cut - at);
                if (!line.empty() && wide(line + piece)) with.push_back(line), line.clear();
                line += piece;
                at = cut;
            }
            with.push_back(line);
            with.push_back(pay);
        }
    }
    float extra = px(12) + px(34) * (float)((kills.size() + (size_t)per - 1) / (size_t)per) + (with.empty() ? 0 : px(9) + px(21) * (float)with.size()) + px(6), H = h + extra * o;
    ImVec2 p = ImGui::GetCursorScreenPos(), e(p.x + w, p.y + H);
    if (!ImGui::IsRectVisible(p, e)) {
        ImGui::Dummy(ImVec2(w, H));
        ImGui::PopID();
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetNextItemAllowOverlap();   // (the replay's button is on it)
    if (ImGui::InvisibleButton("##row", ImVec2(w, h), ImGuiButtonFlags_EnableNav)) {
        if (open) g_open.erase(key);
        else g_open.insert(key);
    }
    float hv = anim::to(id + 1, ImGui::IsItemHovered() ? 1.f : 0.f), rd = px(16);
    dl->AddRectFilled(p, e, U(white(0.05f + 0.035f * hv + 0.02f * o)), rd);
    dl->AddRect(p, e, U(mix(white(0.06f), alpha(COL_ORANGE, 0.55f), hv)), rd, px(1), 0);
    float tw = px(w > px(620) ? 150 : 108);
    ImVec2 t0(p.x + px(8), p.y + px(8)), t1(t0.x + tw, p.y + h - px(8));
    if (SDL_Texture* t = game_stage(s["stage"].i(-1))) picture(dl, t, t0, t1, px(11), U(ImVec4(0.92f, 0.92f, 0.92f, 1)));
    else grad_rect(dl, t0, t1, ImVec4(0.46f, 0.26f, 0.12f, 1), ImVec4(0.22f, 0.13f, 0.10f, 1), px(11), false);
    { ImVec2 q(e.x - px(24), p.y + h / 2);
      Tilt r(dl, q, 180 * o);
      icon_at(dl, q, 17, U(mix(COL_DIM, COL_TEXT, hv)), ICO_CARET_DOWN, false); }
    float rx = e.x - px(46), x = t1.x + px(16);
    if (const uint64_t replay = s["replay"].u()) {
        const bool wide = w > px(760);
        const float bw = wide ? btn_width(T("replay.link"), true, true) : px(36);
        ImGui::SetCursorScreenPos(ImVec2(rx - bw, p.y + (h - px(wide ? 34 : 36)) / 2));
        if (wide ? btn(T("replay.link"), ICO_PLAY, B_SECOND, ImVec2(bw, 0), true) : icon_btn("replay", ICO_PLAY, T("replay.link"), 36, true)) go(PG_REPLAY, replay);
        rx -= bw + px(14);
    }
    // the grade
    int64_t ch = s["change"].i();
    if (w > px(560)) {
        string g = name_of("coop_grades", s["grade"].i(), ""), n = std::to_string(s["points"].i());
        Font f(F_black, 25);
        float nw = ImGui::CalcTextSize(n.c_str()).x;
        text_at(dl, ImVec2(rx - nw, p.y + px(32)), U(COL_TEXT), n);
        { Font q(T_TINY);
          float gw = ImGui::CalcTextSize(g.c_str()).x;
          text_at(dl, ImVec2(rx - gw, p.y + px(14)), U(COL_DIM), g);
          string d = (ch > 0 ? "+" : "") + std::to_string(ch);
          Font b(F_bold, 16);
          ImVec4 dc = ch > 0 ? COL_OK : ch < 0 ? COL_BAD : COL_DIM;
          float dw = ImGui::CalcTextSize(d.c_str()).x;
          icon_at(dl, ImVec2(rx - dw - px(11), p.y + px(74)), 15, U(dc), ch > 0 ? ICO_CARET_UP : ch < 0 ? ICO_CARET_DOWN : ICO_MINUS, false);
          text_at(dl, ImVec2(rx - dw, p.y + px(64)), U(dc), d); }
        rx -= px(112);
    }
    float cw = rx - x;
    { Font f(F_bold, 17); text_at(dl, ImVec2(x, p.y + px(9)), U(COL_TEXT), elide(name_of("coop_stages", s["stage"].i(-1), "Salmon Run"), cw)); }
    { Font f(T_TINY); text_at(dl, ImVec2(x, p.y + px(30)), U(COL_DIM), elide(fmt_ago(at(s, "at")), cw)); }
    // the waves gone through
    { Font f(T_TINY);
      float q = x + ImGui::CalcTextSize(elide(fmt_ago(at(s, "at")), cw).c_str()).x + px(14);
      for (int i = 0; i < 3 && q + px(14) * (float)(i + 1) < x + cw; i++) dl->AddCircleFilled(ImVec2(q + px(14) * (float)i, p.y + px(38)), px(4.5f), U(i < (int)s["waves"].i() ? COL_ORANGE : white(0.18f)), 16); }
    float y = p.y + px(56), sx = x;
    struct S { const char* icon; ImVec4 c; string v; const char* tip; } st[] = {
        {ICO_EGG, COL_WARN, fmt_num(s["golden"].i()), "coop.golden"}, {ICO_EGG, ImVec4(1.f, 0.42f, 0.25f, 1), fmt_num(s["power"].i()), "coop.eggs"}, {ICO_CROSSHAIR, theme().a, "", "coop.bosses_title"}};
    int64_t bosses = 0;
    for (size_t i = 0; i < kills.size(); i++) bosses += kills.at(i).at(1).i();
    st[2].v = fmt_num(bosses);
    for (auto& q : st) {
        if (sx + px(50) > x + cw) break;
        float u = stat(dl, ImVec2(sx, y + px(3)), q.icon, q.c, q.v);
        hover_tip(ImVec2(sx, y), ImVec2(u, px(24)), T(q.tip));
        sx += u + px(14);
    }
    const J& ws = s["weapons"];
    sx += px(6);
    for (size_t i = 0; i < ws.size() && sx + px(34) < x + cw; i++, sx += px(36)) {
        weapon_tile(dl, ImVec2(sx, y - px(4)), px(33), ws.at(i).i());
        hover_tip(ImVec2(sx, y - px(4)), ImVec2(px(33), px(33)), name_of("weapons", ws.at(i).i()).c_str());
    }
    if (int64_t sp = s["special"].i(); sp > 0 && sx + px(38) < x + cw) {
        if (SDL_Texture* t = game_special(sp)) picture_fit(dl, t, ImVec2(sx + px(4), y - px(4)), ImVec2(sx + px(37), y + px(29)), U(white()));
        hover_tip(ImVec2(sx, y - px(4)), ImVec2(px(37), px(33)), name_of("specials", sp).c_str());
    }
    if (o > 0.01f) {
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * o);
        dl->PushClipRect(ImVec2(p.x, p.y + h), e, true);
        float ky = p.y + h + px(2), kw = (w - px(24)) / (float)per;
        for (size_t i = 0; i < kills.size(); i++) {
            ImVec2 q(p.x + px(12) + kw * (float)(i % (size_t)per), ky + px(34) * (float)(i / (size_t)per));
            dl->AddRectFilled(q, ImVec2(q.x + kw - px(6), q.y + px(28)), U(COL_ORANGE, 0.12f), px(9));
            Font f(F_bold, 15);
            string n = "×" + std::to_string(kills.at(i).at(1).i());
            float nw = ImGui::CalcTextSize(n.c_str()).x;
            text_at(dl, ImVec2(q.x + kw - px(16) - nw, q.y + px(5)), U(COL_ORANGE), n);
            text_at(dl, ImVec2(q.x + px(10), q.y + px(5)), U(COL_TEXT), elide(name_of("coop_enemies", kills.at(i).at(0).i()), kw - px(34) - nw));
        }
        for (size_t i = 0; i < with.size(); i++) {
            Font f(T_SMALL);
            text_at(dl, ImVec2(p.x + px(14), e.y - px(9) - px(21) * (float)(with.size() - i)), U(COL_DIM), elide(with[i], w - px(28)));
        }
        dl->PopClipRect();
        ImGui::PopStyleVar();
    }
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(w, H));
    ImGui::PopID();
}
void salmon_tab(const net::Res& r) {
    const J& l = r.j["coop"];
    if (!l.size()) {
        card_begin("none");
        empty_state(ICO_FISH, T("coop.recent"), T("coop.none"));
        card_end();
        return;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(8), px(10)));
    size_t n = std::min(l.size(), (size_t)g_shown_coop);
    for (size_t i = 0; i < n; i++) shift_row(l.at(i), "c" + l.at(i)["at"].str());
    more_button(l.size() - n, &g_shown_coop);
    ImGui::PopStyleVar();
}

// ---------------------------------------------------------------- the accounts of this PC
void accounts_tab() {
    bool busy = G.running || G.starting;
    Grid g(330, 3);
    for (auto& a : accounts()) {
        bool cur = a.id == account().id;
        g.next();
        ImGui::PushID(a.id.c_str());
        card_begin("acct", g.w);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos(), wp = ImGui::GetWindowPos();
        float w = ImGui::GetContentRegionAvail().x;
        if (cur) dl->AddRect(ImVec2(wp.x + px(1), wp.y + px(1)), ImVec2(wp.x + ImGui::GetWindowWidth() - px(1), wp.y + ImGui::GetWindowHeight() - px(1)), U(theme().a), px(18), px(2), 0);
        avatar_draw(dl, ImVec2(p.x + px(32), p.y + px(32)), px(30), net::avatar(a.pid, a.avatar), a.name);
        { Font f(T_H3); text_at(dl, ImVec2(p.x + px(76), p.y + px(8)), U(COL_TEXT), elide(a.name.empty() ? T("acc.unknown") : a.name, w - px(80))); }
        { Font f(T_SMALL); text_at(dl, ImVec2(p.x + px(76), p.y + px(35)), U(cur && a.in ? theme().a : COL_DIM), T(!a.in ? "home.not_signed_in" : cur ? "acct.in_use" : "acct.ready")); }
        ImGui::Dummy(ImVec2(w, px(72)));
        ImGui::BeginDisabled(busy);
        string id = a.id;
        bool stop = false;
        if (!a.in) {
            if (cur ? btn(T("nav.login"), ICO_DISCORD_LOGO, B_DISCORD, ImVec2(0, 0), true) : btn(T("acct.use"), ICO_USER_SWITCH, B_INK, ImVec2(0, 0), true)) {
                if (cur) start_login(false);
                else account_use(id);
                stop = true;
            }
        } else if (!cur) {
            if (btn(T("acct.use"), ICO_USER_SWITCH, B_INK, ImVec2(0, 0), true)) account_use(id), stop = true;
        }
        if (!stop && a.in) {
            if (!cur) ImGui::SameLine();
            if (btn(T("acc.sign_out"), nullptr, B_GHOST, ImVec2(0, 0), true)) confirm(T("acct.confirm_out"), [id] { account_sign_out(id); });
        } else if (!stop && !id.empty()) {
            ImGui::SameLine();
            if (btn(T("acct.forget"), nullptr, B_GHOST, ImVec2(0, 0), true)) confirm(T("acct.confirm_forget"), [id] { account_forget(id); });
        }
        ImGui::EndDisabled();
        card_end();
        ImGui::PopID();
        if (stop) break;   // (the list has just changed)
    }
    g.next();
    card_begin("add", g.w);
    title_sub(T("acct.add"), T("acct.add_h"));
    ImGui::BeginDisabled(busy || login_running() || job_busy());
    if (btn(T("login.discord"), ICO_DISCORD_LOGO, B_DISCORD, ImVec2(0, 0), true)) account_add();
    ImGui::EndDisabled();
    card_end();
    g.end();
    if (busy) label_dim(T("acct.not_now"));
    gap(2);
    if (btn(T("account.title"), ICO_SLIDERS_HORIZONTAL)) go(PG_SETTINGS, 0, "online");
}

// ---------------------------------------------------------------- the top of a profile
struct Figures { int n = 0, wins = 0; double kills = 0, ink = 0; };
Figures figures(const J& l) {   // over the last battles
    Figures f;
    for (size_t i = 0; i < l.size() && i < 50; i++) {
        const J &b = l.at(i), &me = b["team"].at(0);
        f.n++;
        f.wins += b["win"].b();
        f.kills += me.at(3).num();
        f.ink += me.at(7).num();
    }
    return f;
}
void hero(const J& d, const J& battles) {
    const J& P = d["player"];
    bool me = d["me"].b();
    uint64_t pid = P["pid"].u();
    string name = P["name"].str(), code = P["friend_code"].str();
    Figures f = figures(battles);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float W = ImGui::GetContentRegionAvail().x, h = px(186), rd = px(22);
    bool tall = W < px(900);   // (the figures go on their own line)
    if (tall) h += px(76);
    ImVec2 p = ImGui::GetCursorScreenPos(), e(p.x + W, p.y + h);
    fx_shadow(dl, p, e, rd, px(22), 0.45f);
    backdrop_glass(dl, p, e, rd, 0.62f);
    float t = anim::t();
    {
    Rounded cut(dl, p, e, rd);
    fx_glow(dl, ImVec2(p.x + px(90), p.y + px(80)), px(300), theme().a, 0.30f);
    fx_splat(dl, ImVec2(p.x + px(86), p.y + px(96)), px(108), theme().a, 0, 0.3f + 0.04f * std::sin(t * 0.7f), 0.95f);
    fx_splat(dl, ImVec2(p.x + px(176), p.y + px(20)), px(48), theme().b, 2, 1.f + 0.05f * std::cos(t * 0.6f), 0.95f);
    fx_splat(dl, ImVec2(p.x + px(18), p.y + h - px(8)), px(54), theme().b, 3, 2.f, 0.95f);
    fx_dots(dl, e, px(230), theme().b, 0.16f, true, true);
    }
    ImVec2 ac(p.x + px(92), p.y + px(92));
    float ar = px(60);
    dl->AddCircleFilled(ac, ar + px(5), U(COL_BG), 64);
    ImGui::SetCursorScreenPos(ImVec2(ac.x - ar, ac.y - ar));
    player_row_avatar(P, ar);
    float x = p.x + px(190), room = e.x - x - px(20), fw = tall ? W - px(40) : std::min(px(470), room * 0.56f);
    float nw = tall ? room : room - fw - px(14);
    { Font g(F_black, 38);
      string n = name;
      if (ImGui::CalcTextSize(n.c_str()).x > nw) {
          Font s(F_black, 28);
          text_at(dl, ImVec2(x, p.y + px(32)), U(COL_TEXT), elide(n, nw));
      } else text_at(dl, ImVec2(x, p.y + px(26)), U(COL_TEXT), n); }
    { Font g(T_BODY);
      dl->AddCircleFilled(ImVec2(x + px(6), p.y + px(86)), px(5), U(presence_colour(P["status"].str())), 20);
      text_at(dl, ImVec2(x + px(20), p.y + px(75)), U(mix(COL_DIM, COL_TEXT, 0.5f)), elide(presence_text(P) + "   ·   " + T("profile.joined") + " " + fmt_day(at(P, "created")), nw - px(20))); }
    // the figures
    struct F { string v; const char* l; };
    vector<F> fs = {{fmt_num(d["friends"].i()), "nav.friends"}};
    if (f.n) {
        fs.push_back({std::to_string((int)std::lround(100.0 * f.wins / f.n)) + " %", "rank.wins"});
        fs.push_back({fmt_dec(f.kills / f.n, 1), "profile.avg_splats"});
        fs.push_back({fmt_num((int64_t)std::llround(f.ink / f.n)) + " p", "profile.avg_ink"});
    }
    float cell = fw / (float)std::max<size_t>(3, fs.size()), fx = tall ? p.x + px(20) : e.x - px(20) - cell * (float)fs.size(), fy = tall ? p.y + px(186) : p.y + px(30);
    for (size_t i = 0; i < fs.size(); i++) {
        ImVec2 a(fx + cell * (float)i + px(5), fy), b(a.x + cell - px(10), a.y + px(62));
        dl->AddRectFilled(a, b, U(white(0.08f)), px(14));
        { Font g(F_black, 22); text_center(dl, ImVec2(a.x, a.y + px(8)), ImVec2(b.x, a.y + px(34)), U(COL_TEXT), fs[i].v); }
        { Font g(T_TINY); text_center(dl, ImVec2(a.x, a.y + px(36)), ImVec2(b.x, a.y + px(54)), U(COL_DIM), elide(T(fs[i].l), cell - px(16))); }
    }
    if (f.n) hover_tip(ImVec2(fx + cell, fy), ImVec2(cell * (float)(fs.size() - 1), px(62)), TF("profile.figures", f.n).c_str());
    // what can be done
    ImGui::SetCursorScreenPos(ImVec2(x, p.y + px(120)));
    ImGui::BeginGroup();
    if (me) {
        if (!code.empty()) {
            if (btn((code + "##code").c_str(), ICO_COPY, B_SOFT)) copy_text(code);
            tip(T("friends.your_code"));
            ImGui::SameLine();
        }
        static bool once = g_shot_menu == "name";   // (test pictures)
        if (d["name_max"] && (icon_btn("name", ICO_PENCIL, T("name.change"), 40) || once))   // (an older server: no nickname to change)
            once = false, name_ask(name, d["discord_name"].str(), d["own_name"].b(), (int)d["name_max"].i());
        ImGui::SameLine();
    } else if (d["friend"].b()) {
        ImGui::BeginGroup();
        gap(4);
        tag(T("profile.are_friends"), COL_OK, ICO_HANDSHAKE);
        ImGui::EndGroup();
        ImGui::SameLine();
    } else if (d["pending"].b()) {
        if (btn((string(T("profile.pending")) + "##pend").c_str(), ICO_HOURGLASS_MEDIUM)) go(PG_FRIENDS);
        ImGui::SameLine();
    } else {
        if (btn(T("profile.request"), ICO_USER_PLUS, B_INK)) friend_op("request", pid);
        ImGui::SameLine();
    }
    if (icon_btn("link", ICO_LINK, T("c.copy_link"), 40)) copy_text(I.server + "/profil/" + std::to_string(pid));
    if (!me && d["friend"].b()) {
        ImGui::SameLine();
        if (icon_btn("rm", ICO_USER_MINUS, T("friends.remove"), 40)) confirm(TF("friends.confirm_remove", name.c_str()), [pid] { friend_op("remove", pid); });
    }
    ImGui::EndGroup();
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(W, h));
}
}  // namespace

void page_profile() {
    uint64_t id = route().id;
    static int tab = 0;
    if (page_opened()) {
        const string& t = route().tab;
        tab = t == "salmon" ? 1 : t == "posts" ? 2 : t == "accounts" ? 3 : 0;
        g_shown = 12, g_shown_coop = 8;
        g_kind.clear();
        g_open.clear();
        if (g_shot_page >= 0 && t == "open") g_open.insert("");   // (tests: the first battle opened, below)
    }
    if (!account().in) {
        page_need_account();
        if (accounts().size() > 1) accounts_tab();
        return;
    }
    string path = std::to_string(id);
    const net::Res& r = net::get("/api/app/profile/" + path, 45);
    if (!r.have()) { page_no_data(r); return; }
    const net::Res& b = net::get("/api/app/battles/" + path, 60);
    if (g_open.erase("") && b.j["battles"].size()) {
        const J& f = b.j["battles"].at(0);
        g_open.insert(f["at"].str() + f["replay"].str() + f["kind"].str());
        if (b.j["coop"].size()) g_open.insert("c" + b.j["coop"].at(0)["at"].str());
    }
    bool me = r.j["me"].b();
    hero(r.j, b.j["battles"]);
    gap(6);
    float W = ImGui::GetContentRegionAvail().x;
    bool icons = W < px(700);
    auto label = [&](const char* icon, const string& t) { return icons ? string(icon) : string(icon) + "  " + t; };
    vector<string> tabs = {label(ICO_DROP, T("profile.recent")), label(ICO_FISH, "Salmon Run"), label(ICO_PAINT_BRUSH, T("profile.posts"))};
    if (me) tabs.push_back(label(ICO_USER_SWITCH, T("profile.accounts")));
    if (tab >= (int)tabs.size()) tab = 0;
    segmented("tab", tabs, &tab, 0, 46);
    gap(4);
    if (tab == 3) { accounts_tab(); return; }
    if (tab == 2) {
        const J& posts = r.j["posts"];
        if (!posts.size()) {
            card_begin("none");
            empty_state(ICO_PAINT_BRUSH, T("plaza.none"), me ? T("plaza.hint") : "");
            card_end();
            return;
        }
        drawings_grid(posts);
        return;
    }
    const J &gear = r.j["gear"], &order = r.j["order"];
    bool side = W > px(900) && tab == 0 && (gear.size() || (me && order)), had = false;
    ImVec2 o = ImGui::GetCursorPos();
    float gw = side ? px(316) : W, yb = o.y;
    auto gear_col = [&] {
        if (gear.size()) gear_card(gear, r.j["player"]["pid"].u()), had = true;
        if (order) order_card(order), had = true;
    };
    if (side) {
        ImGui::SetCursorPos(ImVec2(o.x + W - gw, o.y));
        ImGui::BeginChild("gearcol", ImVec2(gw, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        gear_col();
        ImGui::EndChild();
        yb = ImGui::GetCursorPosY();
        ImGui::SetCursorPos(o);
    }
    ImGui::BeginChild("list", ImVec2(side ? W - gw - px(18) : W, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (!b.have()) page_no_data(b);
    else if (tab == 0) battles_tab(b);
    else salmon_tab(b);
    ImGui::EndChild();
    if (side) ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), yb));
    else if (tab == 0) gear_col();
    ImGui::Dummy(ImVec2(0, 0));
}

// ---------------------------------------------------------------- friends
namespace {
enum RowKind { R_FRIEND, R_IN, R_OUT };
void person(const J& p, RowKind k, float w) {
    uint64_t pid = p["pid"].u();
    ImGui::PushID(std::to_string(pid).c_str());
    ImVec2 q = ImGui::GetCursorScreenPos();
    float h = px(72);
    ImVec2 e(q.x + w, q.y + h);
    ImGui::SetNextItemAllowOverlap();
    if (ImGui::InvisibleButton("##row", ImVec2(w, h), ImGuiButtonFlags_EnableNav)) go(PG_PROFILE, pid);
    float hv = anim::to(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f);
    string st = p["status"].str("offline"), name = p["name"].str();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec4 c = k == R_IN ? COL_ORANGE : k == R_OUT ? COL_PURPLE : presence_colour(st);
    dl->AddRectFilled(q, e, U(white(0.05f + 0.045f * hv)), px(17));
    dl->AddRect(q, e, U(mix(white(0.06f), alpha(c, 0.6f), hv)), px(17), px(1), 0);
    ImGui::SetCursorScreenPos(ImVec2(q.x + px(12) + px(2) * hv, q.y + (h - px(48)) / 2));
    player_row_avatar(p, px(24), k == R_FRIEND);
    float bx = e.x - px(12);
    auto place = [&](float bw, float bh) {
        bx -= bw;
        ImGui::SetCursorScreenPos(ImVec2(bx, q.y + (h - bh) / 2));
        bx -= px(8);
    };
    if (k == R_IN) {
        place(px(36), px(36));
        if (icon_btn("no", ICO_X, T("friends.decline"), 36)) friend_op("decline", pid);
        float bw = btn_width(T("friends.accept"), true, true);
        place(bw, px(34));
        if (btn(T("friends.accept"), ICO_CHECK, B_INK, ImVec2(bw, 0), true)) friend_op("accept", pid);
    } else if (k == R_OUT) {
        float bw = btn_width(T("friends.cancel"), false, true);
        place(bw, px(34));
        if (btn(T("friends.cancel"), nullptr, B_GHOST, ImVec2(bw, 0), true)) friend_op("decline", pid);
    } else {
        place(px(36), px(36));
        if (icon_btn("menu", ICO_DOTS_THREE_VERTICAL, T("friends.options"), 36)) ImGui::OpenPopup("##m");
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(8), px(8)));
        if (ImGui::BeginPopup("##m")) {
            if (btn(T("friends.remove"), ICO_USER_MINUS, B_GHOST, ImVec2(0, 0), true)) {
                ImGui::CloseCurrentPopup();
                confirm(TF("friends.confirm_remove", name.c_str()), [pid] { friend_op("remove", pid); });
            }
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar();
    }
    float x = q.x + px(74), tw = bx - x;
    { Font f(F_bold, 18); text_at(dl, ImVec2(x, q.y + px(15)), U(COL_TEXT), elide(name, tw)); }
    { Font f(T_SMALL);
      string t = k == R_OUT ? TF("friends.sent", fmt_ago(iso_time(p["requested_at"].str())).c_str()) : k == R_IN ? fmt_ago(iso_time(p["requested_at"].str())) : presence_text(p);
      text_at(dl, ImVec2(x, q.y + px(38)), U(k == R_FRIEND && st != "offline" ? c : COL_DIM), elide(t, tw)); }
    ImGui::SetCursorScreenPos(q);
    ImGui::Dummy(ImVec2(w, h));
    ImGui::PopID();
}
void people(const char* id, const string& title, const ImVec4& c, const J& list, RowKind k, const char* none = nullptr, const char* filter = nullptr) {
    if (!list.size() && !none) return;
    card_begin(id);
    sticker(title.c_str(), c);
    gap(2);
    if (!list.size()) empty_state(ICO_USERS_THREE, "", none);
    Grid g(330, 3, 10);
    string want = filter ? lower(filter) : "";
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(8), px(10)));
    for (size_t i = 0; i < list.size(); i++) {
        if (!want.empty() && lower(list.at(i)["name"].str()).find(want) == string::npos) continue;
        g.next();
        person(list.at(i), k, g.w);
    }
    g.end();
    ImGui::PopStyleVar();
    card_end();
}
}  // namespace

void page_friends() {
    if (!account().in) { page_need_account(); return; }
    const net::Res& r = net::get("/api/app/friends", 30);
    static string seen;   // (the feed tells when something moved: friends coming online, requests)
    if (string h = feed()["hash"].str(); h != seen) seen = h, net::refresh("/api/app/friends");
    if (!r.have()) { page_no_data(r); return; }
    const J& d = r.j;
    people("in", TF("friends.incoming", (int)d["incoming"].size()), COL_ORANGE, d["incoming"], R_IN);
    // adding someone, one's own code
    Grid g(340, 2);
    g.next();
    card_begin("add", g.w);
    sticker(T("friends.add"), COL_PINK);
    static char code[40];
    float bw = btn_width(T("friends.send"), true);
    bool tight = ImGui::GetContentRegionAvail().x - std::max(bw, btn_width(T("friends.copy"), true)) < px(190);   // (the buttons go under the codes)
    bool send = input("##code", code, sizeof code, "SW-1234-5678-9012", ImGui::GetContentRegionAvail().x - (tight ? 0 : bw + px(8)), ImGuiInputTextFlags_EnterReturnsTrue);
    if (!tight) ImGui::SameLine();
    send |= btn(T("friends.send"), ICO_USER_PLUS, B_INK, ImVec2(tight ? -1 : bw, 0));
    if (send && code[0]) {
        friend_op("request", 0, trim(code));
        code[0] = 0;
    }
    label_dim(TF("friends.discord_hint", "/friend add @member"), T_TINY);
    card_end();
    g.next();
    card_begin("code", g.w);
    sticker(T("friends.your_code"), theme().a);
    { ImVec2 p = ImGui::GetCursorScreenPos();
      string mine = d["me"]["friend_code"].str();
      float w = ImGui::GetContentRegionAvail().x, cbw = btn_width(T("friends.copy"), true), cw = tight ? w : w - cbw - px(8);
      ImDrawList* dl = ImGui::GetWindowDrawList();
      dl->AddRectFilled(p, ImVec2(p.x + cw, p.y + px(42)), U(ImVec4(0.05f, 0.03f, 0.09f, 0.55f)), px(12));
      { Font f(F_bold, 19); text_center(dl, p, ImVec2(p.x + cw, p.y + px(42)), U(theme().a), elide(mine, cw - px(12))); }
      ImGui::SetCursorScreenPos(tight ? ImVec2(p.x, p.y + px(50)) : ImVec2(p.x + w - cbw, p.y));
      if (btn(T("friends.copy"), ICO_COPY, B_SOFT, ImVec2(tight ? -1 : cbw, 0))) copy_text(mine); }
    label_dim(TF("friends.code_hint", "/friend code"), T_TINY);
    card_end();
    g.end();
    static char find[40];
    if (d["friends"].size() > 9) input("##find", find, sizeof find, T("friends.find"), px(320));
    else find[0] = 0;
    people("mine", TF("friends.mine", (int)d["friends"].size()), theme().a, d["friends"], R_FRIEND, T("friends.none"), find);
    people("out", TF("friends.outgoing", (int)d["outgoing"].size()), COL_PURPLE, d["outgoing"], R_OUT);
}
