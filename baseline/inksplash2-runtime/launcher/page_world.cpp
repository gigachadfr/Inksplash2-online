// What happens on the server: Schedules, Splatfest, Status. Shown without an account too.
#include "shell.h"

#include <algorithm>
#include <cmath>

void page_no_data(const net::Res& r) {
    if (r.loading || (r.status == -1 && net::available())) {
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        spinner(ImGui::GetWindowDrawList(), ImVec2(p.x + w / 2, p.y + px(120)), px(18), theme().a);
        ImGui::Dummy(ImVec2(w, px(240)));
        return;
    }
    gap(30);
    empty_state(ICO_WIFI_SLASH, T("srv.off"), "");
    float bw = btn_width(T("c.retry"), true);
    ImGui::SetCursorPosX((ImGui::GetWindowWidth() - bw) / 2);
    if (btn(T("c.retry"), ICO_ARROW_CLOCKWISE)) net::refresh("/api/app/");
}

namespace {
int64_t at(const J& x, const char* k) { return iso_time(x[k].str()); }
// ---------------------------------------------------------------- schedules
struct Mode { const char *key, *title; ImVec4 c; const char* icon; };
const Mode kModes[] = {{"turf", "turf.title", ImVec4(0.45f, 0.92f, 0.35f, 1), ICO_DROP}, {"ranked", "mode.ranked", COL_ORANGE, ICO_TROPHY}, {"league", "mode.league", COL_PINK, ICO_USERS_THREE}};

void rotation_column(const J& list, const Mode& m, bool with_rule) {
    int shown = 0;
    int64_t n = now_s();
    card_begin(m.key);
    sticker(T(m.title), m.c);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (size_t i = 0; i < list.size() && shown < 5; i++) {
        const J& r = list.at(i);
        int64_t s = at(r, "start"), e = at(r, "end");
        if (e <= n) continue;
        bool now = s <= n;
        float w = ImGui::GetContentRegionAvail().x;
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::PushID((int)i);
        string when = now ? T("rot.now") : shown == 1 && e - s < 86400 ? T("rot.next") : capital(fmt_when(s));
        string span = e - s < 86400 ? fmt_clock(s) + " – " + fmt_clock(e) : fmt_day(s) + " – " + fmt_day(e);
        { Font f(F_bold, now ? 20 : 16.5f); text_at(dl, ImVec2(p.x, p.y), U(now ? m.c : COL_TEXT), with_rule ? elide(r["mode"].str(), w * 0.62f) : when); }
        { Font f(T_SMALL);
          string t = now ? fmt_left(e - n) : with_rule ? (e - s < 86400 && s - n < 86400 ? span : when) : span;
          ImVec2 ts = ImGui::CalcTextSize(t.c_str());
          float x = p.x + w - ts.x;
          if (now) icon_at(dl, ImVec2(x - px(13), p.y + px(11)), 16, U(COL_DIM), ICO_CLOCK);
          text_at(dl, ImVec2(x, p.y + px(now ? 3 : 1)), U(COL_DIM), t); }
        ImGui::Dummy(ImVec2(w, px(now ? 24 : 20)));
        if (now && e > s) {   // (how much of it has gone)
            ImVec2 q = ImGui::GetCursorScreenPos();
            ink_bar(dl, ImVec2(q.x, q.y - px(3)), ImVec2(q.x + w, q.y + px(2)), std::min(0.999f, (float)(n - s) / (float)(e - s)), m.c, lighter(m.c, 0.25f));
            ImGui::Dummy(ImVec2(w, px(5)));
        }
        const J& st = r["stages"];
        size_t k = std::min<size_t>(2, st.size());
        float g = px(8), cw = (w - g * (float)(k ? k - 1 : 0)) / (float)std::max<size_t>(1, k), h = now ? std::min(px(132), cw * 0.60f) : std::min(px(82), cw * 0.42f);
        ImVec2 q = ImGui::GetCursorScreenPos();
        for (size_t j = 0; j < k; j++) {
            ImGui::SetCursorScreenPos(ImVec2(q.x + (float)j * (cw + g), q.y));
            ImGui::PushID((int)j);
            stage_card(st.at(j)["id"].i(-1), cw, h, name_of("stages", st.at(j)["id"].i(-1), st.at(j)["name"].str().c_str()));
            ImGui::PopID();
        }
        gap(now ? 12 : 8);
        ImGui::PopID();
        shown++;
    }
    if (!shown) label_dim(T("sched.unavailable"));
    card_end();
}
void salmon_card(const J& c, bool big) {
    int64_t s = at(c, "start"), e = at(c, "end"), n = now_s();
    bool open = s <= n;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float w = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    { Font f(F_bold, big ? 19 : 16.5f); text_at(dl, p, U(open ? COL_ORANGE : COL_TEXT), elide(open ? TF("salmon.open_closes", fmt_left(e - n).c_str()) : big ? TF("salmon.opens_in", fmt_left(s - n).c_str()) : capital(fmt_when(s)), w)); }
    ImGui::Dummy(ImVec2(w, px(big ? 24 : 21)));
    { Font f(T_TINY); ImGui::PushStyleColor(ImGuiCol_Text, COL_DIM); ImGui::TextUnformatted((fmt_when(s) + " – " + fmt_when(e)).c_str()); ImGui::PopStyleColor(); }
    const J& st = c["stage"];
    stage_card(st["id"].i(-1), w, big ? std::min(px(210), w * 0.52f) : px(86), name_of("coop_stages", st["id"].i(-1), st["name"].str().c_str()));
    const J& ws = c["weapons"];
    size_t k = std::min<size_t>(4, ws.size());
    float g = px(8), bw = (w - 3 * g) / 4, bh = std::min(bw, px(big ? 92 : 62));
    ImVec2 q = ImGui::GetCursorScreenPos();
    for (size_t i = 0; i < k; i++) {
        int64_t id = ws.at(i)["id"].i(-1);
        ImVec2 a(q.x + (float)i * (bw + g), q.y), b(a.x + bw, a.y + bh);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID((int)i);
        ImGui::InvisibleButton("##w", ImVec2(bw, bh));
        float h = anim::spring(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f), z = px(5) - px(4) * h;
        dl->AddRectFilled(a, b, U(ImVec4(1, 1, 1, 0.07f + 0.05f * std::clamp(h, 0.f, 1.f))), px(13));
        if (SDL_Texture* t = game_weapon(id)) picture_fit(dl, t, ImVec2(a.x + z, a.y + z), ImVec2(b.x - z, b.y - z), U(ImVec4(1, 1, 1, 1)));
        else icon_at(dl, ImVec2((a.x + b.x) / 2, (a.y + b.y) / 2), big ? 40 : 28, U(id == -2 ? COL_ORANGE : id < 0 ? theme().a : COL_DIM), id < 0 ? ICO_QUESTION : ICO_SWORD);
        tip(name_of("weapons", id, ws.at(i)["name"].str().c_str()).c_str());
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(ImVec2(q.x, q.y + bh));
    ImGui::Dummy(ImVec2(w, 0));
}
}  // namespace

void page_rotations() {
    const net::Res& r = net::get("/api/app/rotations?lang=" + g_lang, 300);
    if (!r.have()) { page_no_data(r); return; }
    static int tab = 0;
    if (page_opened()) tab = route().tab == "salmon" || g_shot_id == 1 ? 1 : 0;
    segmented("what", {string(ICO_DROP) + "  " + T("nav.rotations"), string(ICO_FISH) + "  Salmon Run"}, &tab, 0, 46);
    gap(8);
    if (tab == 0) {
        bool known = r.j["ranked_known"].b();
        Grid g(300, known ? 3 : 1);
        if (!known) g.w = std::min(g.w, px(1040));
        for (auto& m : kModes) {
            if (m.key != kModes[0].key && !known) continue;
            g.next();
            ImGui::PushID(m.key);
            ImGui::BeginChild("col", ImVec2(g.w, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            rotation_column(r.j[m.key], m, m.key != kModes[0].key);
            ImGui::EndChild();
            ImGui::PopID();
        }
        g.end();
        if (!known) {
            gap(4);
            ImVec2 p = ImGui::GetCursorScreenPos();
            icon_at(ImGui::GetWindowDrawList(), ImVec2(p.x + px(10), p.y + px(10)), 19, U(COL_DIM), ICO_INFO);
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + px(28));
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::min(px(720), ImGui::GetContentRegionAvail().x));
            { Font f(T_SMALL); ImGui::PushStyleColor(ImGuiCol_Text, COL_DIM); ImGui::TextUnformatted(T("rot.ranked_wait")); ImGui::PopStyleColor(); }
            ImGui::PopTextWrapPos();
        }
        return;
    }
    vector<const J*> l;
    for (size_t i = 0; i < r.j["coop"].size(); i++)
        if (at(r.j["coop"].at(i), "end") > now_s()) l.push_back(&r.j["coop"].at(i));
    if (l.empty()) {
        card_begin("none");
        empty_state(ICO_FISH, T("salmon.none"), "");
        card_end();
        return;
    }
    float W = ImGui::GetContentRegionAvail().x, bw = W > px(820) ? W * 0.52f : W;
    ImVec2 p = ImGui::GetCursorPos();
    card_begin("first", bw);
    salmon_card(*l[0], true);
    card_end();
    float y1 = ImGui::GetCursorPosY();
    if (W > px(820)) ImGui::SetCursorPos(ImVec2(p.x + bw + px(16), p.y));
    ImGui::BeginChild("later", ImVec2(W > px(820) ? W - bw - px(16) : W, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    for (size_t i = 1; i < l.size() && i < 5; i++) {
        ImGui::PushID((int)i);
        card_begin("next");
        salmon_card(*l[i], false);
        card_end();
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), y1));
    ImGui::Dummy(ImVec2(0, 0));
}

// ---------------------------------------------------------------- Splatfest
void page_festival() {
    const net::Res& r = net::get("/api/app/rotations?lang=" + g_lang, 300);
    if (!r.have()) { page_no_data(r); return; }
    const J& f = r.j["festival"];
    string st = f["state"].str();
    bool live = f && st != "past" && st != "upcoming" && f["teams"].size() >= 2;
    if (g_shot_page >= 0 && g_shot_id) st = g_shot_id == 1 ? "announced" : g_shot_id == 2 ? "running" : "counting", live = f["teams"].size() >= 2;   // (tests)
    if (!live) {
        card_begin("none");
        gap(14);
        empty_state(ICO_CONFETTI, T(f ? "fest.none_now" : "fest.none"), T("fest.next_announce"));
        if (f["teams"].size() >= 2) {   // (the last one)
            string s = string(T("fest.last")) + " " + f["teams"].at(0)["name"].str() + " " + T("fest.versus") + " " + f["teams"].at(1)["name"].str() + ", " + TF("fest.ended_on", fmt_day(at(f, "end")).c_str());
            Font q(T_SMALL);
            float w = ImGui::CalcTextSize(s.c_str()).x;
            ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), (ImGui::GetWindowWidth() - w) / 2));
            label_dim(s);
        }
        gap(10);
        card_end();
        return;
    }
    const J &ta = f["teams"].at(0), &tb = f["teams"].at(1);
    ImVec4 a = hex_col(ta["color"].str(), COL_INK), b = hex_col(tb["color"].str(), COL_PINK);
    int64_t s = at(f, "start"), e = at(f, "end"), res = at(f, "result"), n = now_s();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float W = ImGui::GetContentRegionAvail().x, h = std::clamp(ImGui::GetContentRegionAvail().y * 0.48f, px(230), px(380));
    ImVec2 p = ImGui::GetCursorScreenPos(), q(p.x + W, p.y + h);
    // the two camps, their ink fighting in the middle
    fx_shadow(dl, p, q, px(24), px(26), 0.5f);
    float mid = p.x + W * 0.5f, t = anim::t();
    dl->AddRectFilled(p, ImVec2(mid, q.y), U(a), px(24), ImDrawFlags_RoundCornersLeft);
    dl->AddRectFilled(ImVec2(mid, p.y), q, U(b), px(24), ImDrawFlags_RoundCornersRight);
    {
    Rounded cut(dl, p, q, px(24));
    for (int i = 0; i < 6; i++) {
        float y = p.y + h * ((float)i + 0.4f) / 5.6f, k = std::sin(t * 0.6f + (float)i * 1.7f);
        fx_splat(dl, ImVec2(mid + px(14) * k + (i % 2 ? px(18) : -px(18)), y), h * 0.17f, i % 2 ? a : b, i, (float)i + 0.08f * k);
    }
    fx_dots(dl, p, px(220), lighter(a, 0.4f), 0.35f, false, false);
    fx_dots(dl, q, px(220), lighter(b, 0.4f), 0.35f, true, true);
    }
    auto team = [&](const J& x, float x0, float x1, const ImVec4& c) {
        Font g(F_black, std::clamp(W / g_scale / 20, 26.f, 54.f));
        string nm = x["name"].str();
        ImVec2 ts = ImGui::CalcTextSize(nm.c_str(), nullptr, false, x1 - x0);
        ImVec2 c0((x0 + x1) / 2, p.y + h * 0.42f);
        Tilt tl(dl, c0, -3);
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(c0.x - ts.x / 2 + px(3), c0.y - ts.y / 2 + px(4)), U(ImVec4(0, 0, 0, 0.25f)), nm.c_str(), nullptr, x1 - x0);
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(c0.x - ts.x / 2, c0.y - ts.y / 2), U(over(c)), nm.c_str(), nullptr, x1 - x0);
    };
    team(ta, p.x + px(20), mid - h * 0.26f, a);
    team(tb, mid + h * 0.26f, q.x - px(20), b);
    ImVec2 vc(mid, p.y + h * 0.42f);
    float vr = h * (0.19f + 0.006f * std::sin(t * 2));
    fx_splat(dl, vc, vr * 1.55f, COL_BG, 0, t * 0.05f);
    { Font g(F_black, 46); text_center(dl, ImVec2(vc.x - vr, vc.y - vr), ImVec2(vc.x + vr, vc.y + vr), U(COL_TEXT), "VS"); }
    // where it is at
    string big = st == "announced" ? TF("fest.starts_in", fmt_left(s - n).c_str()) : st == "running" ? TF("fest.running_ends", fmt_left(e - n).c_str()) : st == "counting" ? T("fest.counting") : T("fest.results_ingame");
    { Font g(F_black, 25);
      ImVec2 ts = ImGui::CalcTextSize(big.c_str());
      float bw = std::min(W - px(40), ts.x + px(48));
      ImVec2 k(mid - bw / 2, q.y - px(66));
      dl->AddRectFilled(k, ImVec2(k.x + bw, k.y + px(46)), U(COL_BG, 0.92f), px(23));
      text_center(dl, k, ImVec2(k.x + bw, k.y + px(46)), U(COL_TEXT), elide(big, bw - px(30))); }
    ImGui::Dummy(ImVec2(W, h));
    gap(16);
    // its steps
    struct Step { const char* icon; string t, d; bool past, now; };
    Step steps[] = {{ICO_FLAG, T("fest.start"), capital(fmt_when(s)), n >= s, st == "announced"}, {ICO_CONFETTI, T("fest.end"), capital(fmt_when(e)), n >= e, st == "running"},
                    {ICO_TROPHY, T("fest.results_ready"), capital(fmt_when(res)), n >= res, st == "counting" || st == "results"}};
    card_begin("steps");
    dl = ImGui::GetWindowDrawList();
    float w = ImGui::GetContentRegionAvail().x, cw = w / 3;
    ImVec2 o = ImGui::GetCursorScreenPos();
    float y = o.y + px(26);
    dl->AddRectFilled(ImVec2(o.x + cw / 2, y - px(2)), ImVec2(o.x + w - cw / 2, y + px(2)), U(ImVec4(1, 1, 1, 0.12f)), px(2));
    float k = n < s ? 0 : n < e ? 0.5f * (float)(n - s) / (float)std::max<int64_t>(1, e - s) : n < res ? 0.5f + 0.5f * (float)(n - e) / (float)std::max<int64_t>(1, res - e) : 1;
    grad_rect(dl, ImVec2(o.x + cw / 2, y - px(2)), ImVec2(o.x + cw / 2 + (w - cw) * k, y + px(2)), a, b, px(2));
    for (int i = 0; i < 3; i++) {
        ImVec2 c(o.x + cw * ((float)i + 0.5f), y);
        ImVec4 co = steps[i].past || steps[i].now ? mix(a, b, (float)i / 2) : ImVec4(0.32f, 0.27f, 0.43f, 1);
        if (steps[i].now) fx_glow(dl, c, px(48), co, 0.5f + 0.2f * std::sin(t * 2.4f));
        dl->AddCircleFilled(c, px(23), U(co), 48);
        icon_at(dl, c, 24, U(over(co)), steps[i].icon);
        { Font g(T_STRONG); text_center(dl, ImVec2(c.x - cw / 2, y + px(32)), ImVec2(c.x + cw / 2, y + px(56)), U(COL_TEXT), elide(steps[i].t, cw - px(10))); }
        { Font g(T_SMALL); text_center(dl, ImVec2(c.x - cw / 2, y + px(56)), ImVec2(c.x + cw / 2, y + px(78)), U(COL_DIM), elide(steps[i].d, cw - px(10))); }
    }
    ImGui::Dummy(ImVec2(w, px(108)));
    card_end();
    // how it is played
    const J& sp = f["special_stage"];
    Grid g(320, 2);
    g.next();
    card_begin("mode", g.w);
    sticker(T("fest.mode"), a);
    { Font q2(T_H3); ImGui::TextUnformatted(f["mode"].str().c_str()); }
    label_dim(T(st == "announced" || st == "running" ? "fest.choose" : "fest.next_announce"));
    if (st == "announced" || st == "running") {
        gap(4);
        if (btn(T("home.play"), ICO_PLAY, B_INK)) go(PG_PLAY);
    }
    card_end();
    if (sp) {
        g.next();
        card_begin("stage", g.w);
        sticker(T("fest.special_stage"), b);
        stage_card(sp["id"].i(-1), ImGui::GetContentRegionAvail().x, px(150), name_of("stages", sp["id"].i(-1), sp["name"].str().c_str()));
        card_end();
    }
    g.end();
}

// ---------------------------------------------------------------- the server
void page_status() {
    const net::Res& r = net::get("/api/app/status", 15);
    if (!r.have()) { page_no_data(r); return; }
    const J &d = r.j, &s = d["server"];
    bool up = net::online();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // big figures
    struct Fig { const char* icon; ImVec4 c; string v, l; };
    Fig figs[] = {{ICO_WIFI_HIGH, COL_OK, fmt_num(s["online"].i()), T("status.online")}, {ICO_GAME_CONTROLLER, theme().a, fmt_num(s["playing"].i()), T("status.playing")},
                  {ICO_USERS_THREE, COL_CYAN, fmt_num(s["sessions"].i()), T("st.rooms")}, {ICO_USER_CIRCLE, COL_PINK, fmt_num(s["accounts"].i()), T("st.accounts")},
                  {ICO_PAINT_BRUSH, COL_PURPLE, fmt_num(s["posts"].i()), T("profile.posts")}};
    float W = ImGui::GetContentRegionAvail().x, g = px(12);
    int cols = W > px(900) ? 5 : 3;
    float cw = (W - g * (float)(cols - 1)) / (float)cols, h = px(104);
    ImVec2 p = ImGui::GetCursorScreenPos();
    for (int i = 0; i < 5; i++) {
        ImVec2 a(p.x + (float)(i % cols) * (cw + g), p.y + (float)(i / cols) * (h + g)), b(a.x + cw, a.y + h);
        fx_shadow(dl, a, b, px(18), px(14), 0.35f);
        grad_rect(dl, a, b, alpha(COL_CARD2, 0.94f), alpha(COL_CARD, 0.94f), px(18), false);
        {
            Rounded cut(dl, a, b, px(18));
            fx_splat(dl, ImVec2(b.x - px(26), a.y + px(22)), px(46), figs[i].c, i, 0.5f * (float)i, 0.22f);
        }
        icon_at(dl, ImVec2(b.x - px(30), a.y + px(28)), 25, U(figs[i].c), figs[i].icon);
        { Font f(F_black, 38); text_at(dl, ImVec2(a.x + px(18), a.y + px(18)), U(COL_TEXT), figs[i].v); }
        { Font f(T_SMALL); text_at(dl, ImVec2(a.x + px(18), a.y + px(68)), U(COL_DIM), elide(figs[i].l, cw - px(30))); }
    }
    ImGui::Dummy(ImVec2(W, (float)((5 + cols - 1) / cols) * (h + g)));
    Grid gr(360, 2);
    gr.next();
    card_begin("svc", gr.w);
    sticker(T("st.services"), theme().a);
    dl = ImGui::GetWindowDrawList();
    auto svc = [&](const ImVec4& c, const char* name, const string& text) {
        ImVec2 q = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        fx_glow(dl, ImVec2(q.x + px(9), q.y + px(20)), px(13), c, 0.55f);
        dl->AddCircleFilled(ImVec2(q.x + px(9), q.y + px(20)), px(5.5f), U(c), 24);
        { Font f(T_STRONG); text_at(dl, ImVec2(q.x + px(28), q.y), U(COL_TEXT), elide(name, w - px(30))); }
        { Font f(T_SMALL); text_at(dl, ImVec2(q.x + px(28), q.y + px(22)), U(COL_DIM), elide(text, w - px(30))); }
        ImGui::Dummy(ImVec2(w, px(46)));
    };
    int files = (int)s["bcat_files"].i();
    svc(up ? COL_OK : COL_BAD, T("st.game_server"), up ? TF("st.up_since", fmt_left(s["uptime_s"].i()).c_str()) + " · version " + s["version"].str() : T("srv.off"));
    svc(s["discord_login"].b() ? COL_OK : COL_BAD, T("st.discord"), T(s["discord_login"].b() ? "st.available" : "st.not_configured"));
    svc(files >= 3 ? COL_OK : COL_WARN, T("st.bcat"), TF("st.files", files));
    card_end();
    gr.next();
    card_begin("host", gr.w);
    sticker(T("st.machine"), COL_PURPLE);
    dl = ImGui::GetWindowDrawList();
    auto meter = [&](const char* icon, const char* name, float frac, const string& text) {
        ImVec2 q = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        icon_at(dl, ImVec2(q.x + px(12), q.y + px(14)), 22, U(COL_DIM), icon);
        { Font f(T_STRONG); text_at(dl, ImVec2(q.x + px(32), q.y + px(4)), U(COL_TEXT), name); }
        Font f(F_bold, 16.5f);
        ImVec2 ts = ImGui::CalcTextSize(text.c_str());
        text_at(dl, ImVec2(q.x + w - ts.x, q.y + px(5)), U(COL_TEXT), text);
        ImVec4 c = frac > 0.9f ? COL_BAD : frac > 0.7f ? COL_WARN : theme().a;
        float x = anim::from(ImGui::GetID(name), 0, frac, 4);
        dl->AddRectFilled(ImVec2(q.x, q.y + px(32)), ImVec2(q.x + w, q.y + px(41)), U(ImVec4(1, 1, 1, 0.10f)), px(5));
        if (x > 0.004f) grad_rect(dl, ImVec2(q.x, q.y + px(32)), ImVec2(q.x + std::max(px(9), w * std::min(1.f, x)), q.y + px(41)), c, frac > 0.7f ? lighter(c, 0.2f) : theme().b, px(5));
        ImGui::Dummy(ImVec2(w, px(50)));
    };
    double cpu = d["cpu"].num(), mu = d["mem_used"].num(), mt = d["mem_total"].num();
    meter(ICO_CPU, "CPU", (float)cpu / 100, fmt_dec(cpu, 0) + " %");
    if (mt > 0) meter(ICO_MEMORY, "RAM", (float)(mu / mt), fmt_dec(mu, 1) + " / " + fmt_dec(mt, 1) + " " + T("st.gb"));
    label_dim(TF("st.load", d["load"].str().c_str(), fmt_left(d["host_uptime_s"].i()).c_str()));
    card_end();
    gr.end();
}
