// The launcher's window: backdrop, side bar, top bar (back, title, bell, account), the page and its history, the strip
// that shows the task in progress, short messages. Entry points for main.cpp at the end.
#include "shell.h"
#include "embed.h"
#include "gamefiles.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <cstring>

// ---------------------------------------------------------------- pages and history
namespace {
Route g_route;
vector<Route> g_hist;
bool g_opened = true, g_opened_next = false;
double g_page_at = 0;
struct NavItem { Page page; const char *icon, *label; };
const NavItem kNav[] = {
    {PG_PLAY, ICO_GAME_CONTROLLER, "nav2.play"}, {PG_ROTATIONS, ICO_MAP_TRIFOLD, "nav.rotations"}, {PG_FESTIVAL, ICO_CONFETTI, "nav.festival"},
    {PG_PROFILE, ICO_USER_CIRCLE, "nav.profile"}, {PG_FRIENDS, ICO_USERS_THREE, "nav.friends"}, {PG_RANKINGS, ICO_TROPHY, "nav.rankings"},
    {PG_PLAZA, ICO_PAINT_BRUSH, "nav.plaza"}, {PG_MODS, ICO_PUZZLE_PIECE, "nav2.mods"}, {PG_ALBUM, ICO_IMAGES_SQUARE, "nav2.album"}, {PG_SETTINGS, ICO_GEAR_SIX, "tab.settings"},
};
void open_route(const Route& r) {
    if (g_route.page == PG_REPLAY) replay_leave();
    if (g_route.page == PG_MODS) mods_leave();
    g_route = r;
    g_opened_next = true;
    g_page_at = anim::now();
    anim::wake(0.6f);
}
}  // namespace
const Route& route() { return g_route; }
bool page_opened() { return g_opened; }
void go(Page p, uint64_t id, const string& tab) {
    Route r{p, id, tab};
    if (r == g_route) return;
    g_hist.push_back(g_route);
    if (g_hist.size() > 40) g_hist.erase(g_hist.begin());
    open_route(r);
}
void go_back() {
    if (g_hist.empty()) return;
    Route r = g_hist.back();
    g_hist.pop_back();
    open_route(r);
}

// ---------------------------------------------------------------- short messages
namespace {
struct ToastT { ToastKind k; string text; double at; int id; const char* icon; ImVec4 c; };
std::deque<ToastT> g_toasts;
int g_toast_n = 0;
void draw_toasts(float bottom) {
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    float y = bottom - px(18), W = ImGui::GetIO().DisplaySize.x;
    while (!g_toasts.empty() && anim::now() - g_toasts.front().at > 5.2) g_toasts.pop_front();
    for (size_t i = g_toasts.size(); i-- > 0;) {
        ToastT& t = g_toasts[i];
        double age = anim::now() - t.at;
        anim::wake(0.1f);
        float in = ease_out((float)age * 4.f), out = 1 - std::clamp((float)(age - 4.7) * 2.f, 0.f, 1.f), a = in * out;
        Font f(T_BODY);
        float mw = std::min(px(430), W - px(120));
        ImVec2 ts = ImGui::CalcTextSize(t.text.c_str(), nullptr, false, mw - px(70));
        ImVec2 s(ts.x + px(68), std::max(px(50), ts.y + px(26))), p(W - px(24) - s.x + px(60) * (1 - in), y - s.y);
        ImVec4 c = t.c.w > 0 ? t.c : t.k == TK_OK ? COL_OK : t.k == TK_BAD ? COL_BAD : COL_CYAN;
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, a);
        fx_shadow(dl, p, ImVec2(p.x + s.x, p.y + s.y), px(16), px(18), 0.55f);
        dl->AddRectFilled(p, ImVec2(p.x + s.x, p.y + s.y), U(mix(ImVec4(0.13f, 0.10f, 0.20f, 0.985f), c, 0.10f)), px(16));
        dl->AddRect(p, ImVec2(p.x + s.x, p.y + s.y), U(c, 0.45f), px(16), px(1.2f), 0);
        icon_at(dl, ImVec2(p.x + px(28), p.y + s.y / 2), 24, U(c), t.icon ? t.icon : t.k == TK_OK ? ICO_CHECK_CIRCLE : t.k == TK_BAD ? ICO_WARNING_CIRCLE : ICO_INFO);
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(p.x + px(50), p.y + (s.y - ts.y) / 2), U(COL_TEXT), t.text.c_str(), nullptr, mw - px(70));
        ImGui::PopStyleVar();
        y -= (s.y + px(10)) * in;
    }
}
}  // namespace
void toast(ToastKind k, const string& text, const char* icon, ImVec4 colour) {
    if (text.empty()) return;
    g_toasts.push_back({k, text, anim::now(), ++g_toast_n, icon, colour});
    if (g_toasts.size() > 4) g_toasts.pop_front();
    anim::wake(6);
}

// ---------------------------------------------------------------- side bar
namespace {
bool nav_item(const NavItem& n, float w, float row, bool wide, int badge) {
    bool on = g_route.page == n.page || (g_route.page == PG_REPLAY && n.page == PG_PROFILE);
    ImVec2 p = ImGui::GetCursorScreenPos(), s(w, row);
    bool r = ImGui::InvisibleButton(n.label, s, ImGuiButtonFlags_EnableNav);
    ImGuiID id = ImGui::GetItemID();
    float h = anim::to(id, ImGui::IsItemHovered() ? 1.f : 0.f), o = anim::to(id + 1, on ? 1.f : 0.f, 16);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (h > 0.01f) dl->AddRectFilled(p, ImVec2(p.x + s.x, p.y + s.y), U(ImVec4(1, 1, 1, 0.08f * h * (1 - o))), px(14));
    ImVec4 c = mix(mix(COL_DIM, COL_TEXT, 0.45f + 0.55f * h), over(mix(theme().a, theme().b, 0.3f)), o);
    float nudge = px(3) * h * (1 - o), cy = p.y + s.y / 2;
    ImVec2 ic(wide ? p.x + px(27) + nudge : p.x + s.x / 2, cy);
    icon_at(dl, ic, std::min(23.f, s.y / g_scale * 0.74f) + 1.5f * h, U(c), n.icon);
    if (wide) {
        Font f(F_bold, 18.5f);
        text_at(dl, ImVec2(p.x + px(50) + nudge, cy - ImGui::GetFontSize() / 2), U(c), elide(T(n.label), w - px(badge ? 84 : 58)));
        count_badge(dl, ImVec2(p.x + s.x - px(20), cy), badge);
    } else {
        count_badge(dl, ImVec2(ic.x + px(12), cy - px(11)), badge);
        tip(T(n.label));
    }
    return r;
}
void sidebar(float x, float y, float w, float h, bool wide) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 a(x, y), b(x + w, y + h);
    fx_shadow(dl, a, b, px(22), px(20), 0.45f);
    backdrop_glass(dl, a, b, px(22), 0.66f);
    {
        Rounded cut(dl, a, b, px(22));
        fx_dots(dl, b, px(190), theme().a, 0.10f, true, true);
    }
    // the logo
    ImGui::SetCursorScreenPos(ImVec2(x, y + px(12)));
    if (ImGui::InvisibleButton("logo", ImVec2(w, px(64)))) go(PG_PLAY);
    float hv = anim::spring(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f, 200, 10);
    float ls = px(46);
    ImVec2 lc(wide ? x + px(40) : x + w / 2, y + px(44));
    if (SDL_Texture* t = icon_texture(nullptr, nullptr)) {
        Tilt q(dl, lc, -10.f + 18.f * hv);
        float k = ls / 2 * (1 + 0.08f * hv);
        picture(dl, t, ImVec2(lc.x - k, lc.y - k), ImVec2(lc.x + k, lc.y + k), px(12));
    }
    if (wide) {
        Font f(F_black, 25);
        const char* n = "Inksplash";
        float tw = ImGui::CalcTextSize(n).x, ty = lc.y - ImGui::GetFontSize() / 2;
        text_at(dl, ImVec2(x + px(70), ty), U(COL_TEXT), n);
        text_at(dl, ImVec2(x + px(70) + tw + px(1), ty), U(theme().a), "2");
    }
    // the pages; the coloured pill slides from one to the next
    const float n_ = (float)IM_ARRAYSIZE(kNav), room = h - px(152);
    const bool tight = room < px(34) * n_;   // (a small window at a big scale: smaller entries, closer to the logo and the server)
    float iy = y + px(tight ? 74 : 92), step = std::min(px(50), (room + px(tight ? 22 : 0)) / n_), rh = std::min(px(46), step - px(2)), m = px(wide ? 12 : 10);
    int sel = -1;
    for (int i = 0; i < (int)IM_ARRAYSIZE(kNav); i++)
        if (kNav[i].page == g_route.page || (g_route.page == PG_REPLAY && kNav[i].page == PG_PROFILE)) sel = i;
    ImGuiID k = ImGui::GetID("navpill");
    float py = anim::spring(k, sel < 0 ? iy : iy + step * (float)sel, 300, 27), pa = anim::to(k + 1, sel < 0 ? 0.f : 1.f);
    if (pa > 0.01f) {
        ImVec2 q0(x + m, py), q1(x + w - m, py + rh);
        fx_glow(dl, ImVec2((q0.x + q1.x) / 2, (q0.y + q1.y) / 2), w * 0.62f, theme().a, 0.30f * pa);
        grad_rect(dl, q0, q1, alpha(theme().a, pa), alpha(theme().b, pa), std::min(px(14), rh * 0.4f));
    }
    for (int i = 0; i < (int)IM_ARRAYSIZE(kNav); i++) {
        ImGui::SetCursorScreenPos(ImVec2(x + m, iy + step * (float)i));
        int badge = kNav[i].page == PG_FRIENDS ? (int)feed()["friends"]["incoming"].size() : 0;
        if (nav_item(kNav[i], w - 2 * m, rh, wide, badge)) go(kNav[i].page);
    }
    // the server, at the bottom
    ImGui::SetCursorScreenPos(ImVec2(x + m, b.y - px(54)));
    if (ImGui::InvisibleButton("server", ImVec2(w - 2 * m, px(42)), ImGuiButtonFlags_EnableNav)) go(PG_STATUS);
    float sh = anim::to(ImGui::GetItemID(), ImGui::IsItemHovered() || g_route.page == PG_STATUS ? 1.f : 0.f);
    ImVec2 s0 = ImGui::GetItemRectMin(), s1 = ImGui::GetItemRectMax();
    dl->AddRectFilled(s0, s1, U(ImVec4(1, 1, 1, 0.05f + 0.06f * sh)), px(13));
    bool up = net::online(), known = net::available();
    ImVec4 c = up ? COL_OK : known ? COL_WARN : COL_DIM;
    ImVec2 d(wide ? s0.x + px(20) : (s0.x + s1.x) / 2, (s0.y + s1.y) / 2);
    if (up) fx_glow(dl, d, px(13) + px(2) * std::sin(anim::t() * 2.2f), c, 0.6f);
    dl->AddCircleFilled(d, px(4.5f), U(c), 20);
    if (wide) {
        Font f(F_bold, 16);
        const J& st = feed()["server"];
        string t = up && st ? TF("home.n_online", fmt_num(st["online"].i()).c_str()) : T(up ? "home.server_online" : "srv.off");
        text_at(dl, ImVec2(s0.x + px(34), d.y - ImGui::GetFontSize() / 2), U(COL_TEXT, 0.92f), elide(t, w - 2 * m - px(44)));
    }
    tip(T("srv.tip"));
}

// ---------------------------------------------------------------- top bar
bool g_account_open = false;
void account_menu(ImVec2 anchor) {
    if (g_account_open) {
        ImGui::OpenPopup("acctmenu");
        g_account_open = false;
    }
    ImGui::SetNextWindowPos(anchor, ImGuiCond_Always, ImVec2(1, 0));
    ImGui::SetNextWindowSize(ImVec2(px(330), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(12), px(12)));
    if (ImGui::BeginPopup("acctmenu", ImGuiWindowFlags_NoMove)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        auto row = [&](const char* id, const char* icon, const string& text, const ImVec4& c) {
            ImVec2 p = ImGui::GetCursorScreenPos(), s(ImGui::GetContentRegionAvail().x, px(40));
            bool r = ImGui::InvisibleButton(id, s, ImGuiButtonFlags_EnableNav);
            float h = anim::to(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f);
            dl->AddRectFilled(p, ImVec2(p.x + s.x, p.y + s.y), U(ImVec4(1, 1, 1, 0.09f * h)), px(11));
            icon_at(dl, ImVec2(p.x + px(22), p.y + s.y / 2), 21, U(c), icon);
            text_at(dl, ImVec2(p.x + px(44), p.y + (s.y - ImGui::GetFontSize()) / 2), U(c), elide(text, s.x - px(54)));
            return r;
        };
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(8), px(2)));
        bool busy = G.running || G.starting;
        for (auto& a : accounts()) {
            bool cur = a.id == account().id;
            ImGui::PushID(a.id.c_str());
            ImVec2 p = ImGui::GetCursorScreenPos(), s(ImGui::GetContentRegionAvail().x, px(58));
            ImGui::BeginDisabled(busy && !cur);
            bool r = ImGui::InvisibleButton("##a", s, ImGuiButtonFlags_EnableNav);
            float h = anim::to(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f);
            dl->AddRectFilled(p, ImVec2(p.x + s.x, p.y + s.y), U(cur ? alpha(theme().a, 0.15f) : ImVec4(1, 1, 1, 0.08f * h)), px(13));
            avatar_draw(dl, ImVec2(p.x + px(30), p.y + s.y / 2), px(19), net::avatar(a.pid, a.avatar), a.name);
            { Font f(T_STRONG); text_at(dl, ImVec2(p.x + px(58), p.y + px(9)), U(COL_TEXT), elide(a.name.empty() ? T("acc.unknown") : a.name, s.x - px(100))); }
            { Font f(T_TINY); text_at(dl, ImVec2(p.x + px(58), p.y + px(32)), U(COL_DIM), T(!a.in ? "home.not_signed_in" : cur ? "acct.in_use" : "acct.use")); }
            if (cur) icon_at(dl, ImVec2(p.x + s.x - px(20), p.y + s.y / 2), 21, U(theme().a), ICO_CHECK_CIRCLE);
            ImGui::EndDisabled();
            if (busy && !cur) tip(T("acct.not_now"));
            if (r) {
                ImGui::CloseCurrentPopup();
                if (cur) go(PG_PROFILE);
                else account_use(a.id);
            }
            ImGui::PopID();
        }
        ImGui::Dummy(ImVec2(0, px(4)));
        if (row("add", ICO_USER_PLUS, T("acct.add"), COL_TEXT)) { ImGui::CloseCurrentPopup(); account_add(); }
        ImGui::Separator();
        if (account().in && row("me", ICO_USER_CIRCLE, T("acct.my_profile"), COL_TEXT)) { ImGui::CloseCurrentPopup(); go(PG_PROFILE); }
        if (row("set", ICO_SLIDERS_HORIZONTAL, T("account.title"), COL_TEXT)) { ImGui::CloseCurrentPopup(); go(PG_SETTINGS, 0, "online"); }
        if (row("lang", ICO_TRANSLATE, string(T("lang.title")) + " · " + ui_lang_info(g_lang).name, COL_TEXT)) { ImGui::CloseCurrentPopup(); go(PG_SETTINGS, 0, "launcher"); }
        if (account().in && row("out", ICO_SIGN_OUT, T("acc.sign_out"), COL_BAD)) {
            ImGui::CloseCurrentPopup();
            string id = account().id;
            if (busy) toast(TK_INFO, T("acct.not_now"));
            else confirm(T("acct.confirm_out"), [id] { account_sign_out(id); });
        }
        ImGui::PopStyleVar();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}
string page_title() {
    switch (g_route.page) {
    case PG_PLAY: return "";
    case PG_STATUS: return T("nav.status");
    case PG_REPLAY: return T(replay_is_shift() ? "replay.shift" : "replay.title");
    default:
        for (auto& n : kNav)
            if (n.page == g_route.page) return T(n.label);
    }
    return "";
}
void topbar(float x, float y, float w) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float cy = y + px(32), lx = x;
    if (float b = anim::to(ImGui::GetID("back_in"), g_hist.empty() ? 0.f : 1.f, 18); b > 0.01f) {
        ImGui::SetCursorScreenPos(ImVec2(lx, cy - px(19)));
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * b);
        if (icon_btn("back", ICO_ARROW_LEFT, T("c.back"))) go_back();
        ImGui::PopStyleVar();
        lx += px(52) * b;
    }
    string t = page_title();
    if (!t.empty()) {
        Font f(F_black, 32);
        float in = ease_out((float)(anim::now() - g_page_at) * 3.2f);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, in);
        text_at(dl, ImVec2(lx + px(14) * (1 - in), cy - ImGui::GetFontSize() / 2), U(COL_TEXT), t);
        ImGui::PopStyleVar();
    }
    // the account, on the right
    const Acct& a = account();
    float right = x + w;
    ImVec2 menu_at(right, cy + px(30));
    if (a.in) {
        Font f(F_bold, 18);
        string n = elide(a.name.empty() ? T("acc.unknown") : a.name, px(170));
        float bw = px(44) + ImGui::CalcTextSize(n.c_str()).x + px(40), bh = px(44);
        ImVec2 p(right - bw, cy - bh / 2), q(right, cy + bh / 2);
        ImGui::SetCursorScreenPos(p);
        if (ImGui::InvisibleButton("account", ImVec2(bw, bh), ImGuiButtonFlags_EnableNav)) g_account_open = true;
        float h = anim::to(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f);
        backdrop_glass(dl, p, q, bh / 2, 0.55f - 0.12f * h);
        ImVec2 ac(p.x + bh / 2, cy);
        dl->AddCircle(ac, px(18.5f), U(net::online() ? theme().a : COL_DIM), 40, px(2));
        avatar_draw(dl, ac, px(16), net::avatar(a.pid, a.avatar), a.name);
        text_at(dl, ImVec2(p.x + px(48), cy - ImGui::GetFontSize() / 2), U(COL_TEXT), n);
        icon_at(dl, ImVec2(q.x - px(20), cy), 16, U(COL_DIM), ICO_CARET_DOWN, false);
        right = p.x;
    } else {
        float bw = btn_width(T("nav.login"), true);
        ImGui::SetCursorScreenPos(ImVec2(right - bw, cy - px(22)));
        ImGui::BeginDisabled(login_running());
        if (btn((string(T("nav.login")) + "##login").c_str(), ICO_DISCORD_LOGO, B_DISCORD, ImVec2(bw, 0))) start_login(false);
        ImGui::EndDisabled();
        right -= bw;
        if (accounts().size() > 1) {
            ImGui::SetCursorScreenPos(ImVec2(right - px(48), cy - px(19)));
            if (icon_btn("accts", ICO_USERS, T("acct.others"))) g_account_open = true;
            right -= px(48);
        }
    }
    account_menu(menu_at);
    // the bell
    ImVec2 bp(right - px(56), cy - px(22));
    ImGui::SetCursorScreenPos(bp);
    int unread = notes_unread();
    if (ImGui::InvisibleButton("bell", ImVec2(px(44), px(44)), ImGuiButtonFlags_EnableNav)) g_notes_open = true;
    float h = anim::to(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f);
    ImVec2 bc(bp.x + px(22), cy);
    backdrop_glass(dl, bp, ImVec2(bp.x + px(44), bp.y + px(44)), px(22), 0.55f - 0.12f * h);
    {
        float ring = 0;
        if (unread && !anim::reduced()) {   // (it rings a little, from time to time)
            float ph = std::fmod(anim::t(), 6.f);
            if (ph < 1.f) ring = 14 * std::sin(ph * 25.f) * (1 - ph), anim::wake(0.1f);
        }
        Tilt q(dl, ImVec2(bc.x, bc.y - px(8)), ring);
        icon_at(dl, bc, 23, U(unread && over(theme().a).x < 0.5f ? theme().a : COL_TEXT), ICO_BELL);   // (a dark team colour would not show)
    }
    count_badge(dl, ImVec2(bc.x + px(13), bc.y - px(13)), unread);
    tip(T("note.title"));
    notes_panel(ImVec2(bp.x + px(44), menu_at.y));
}

// ---------------------------------------------------------------- the task in progress
bool g_job_details = false;
double g_job_done_at = 0;
bool strip_wanted() {
    if (rebuild_paused()) return true;
    if (g_job.running) { g_job_done_at = 0; return true; }
    if (!g_job.done) return false;
    if (g_job_done_at == 0) g_job_done_at = anim::now();
    if (g_job.status == 0 && !g_job_details && anim::now() - g_job_done_at > 4) {   // (it went well: it leaves by itself)
        g_job.done = false;
        return false;
    }
    anim::wake(0.3f);
    return true;
}
void job_strip(float x, float y, float w, float h) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 a(x, y), b(x + w, y + h);
    bool run = g_job.running, paused = rebuild_paused(), bad = !run && !paused && g_job.status != 0;
    fx_shadow(dl, a, b, px(18), px(18), 0.5f);
    backdrop_glass(dl, a, b, px(18), 0.62f);
    float cy = y + h / 2;
    ImVec4 c = bad ? COL_BAD : run ? theme().a : paused ? COL_WARN : COL_OK;
    if (run) spinner(dl, ImVec2(x + px(30), cy), px(10), c);
    else icon_at(dl, ImVec2(x + px(30), cy), 25, U(c), bad ? ICO_WARNING_CIRCLE : paused ? ICO_PAUSE : ICO_CHECK_CIRCLE);
    string title, step, link;
    float f = job_progress(&step);
    {
        std::lock_guard<std::mutex> g(g_job.mu);
        title = g_job.title;
        link = g_job.link;
    }
    bool login = login_running();
    if (paused) title = T(!strcmp(paused_what(), "prepare") ? "prep.paused" : !strcmp(paused_what(), "phone") ? "phone.title" : "job.paused"), step = T("job.paused_h");
    else if (login) step = T("job.login_h");
    else if (!run) step = T(g_job.cancelled ? "job.stopped" : bad ? "job.failed_h" : "c.done");
    if (size_t o = step.find(" ("); o != string::npos && !bad) step.resize(o);   // (what is in brackets: in the details)
    // buttons first (from the right), the texts take what is left
    float rx = b.x - px(12);
    auto button = [&](const char* l, const char* icon, BtnKind k) {
        float bw = btn_width(l, icon != nullptr, true);
        rx -= bw;
        ImGui::SetCursorScreenPos(ImVec2(rx, cy - px(17)));
        rx -= px(8);
        return btn(l, icon, k, ImVec2(bw, 0), true);
    };
    if (run && button(T("c.cancel"), nullptr, B_GHOST)) {
        if (job_is_rebuild()) confirm(T("job.confirm_stop"), [] { job_cancel(); });
        else if (g_moving) confirm(T("move.confirm_stop"), [] { if (g_moving) job_cancel(); });
        else job_cancel();
    }
    if (!run && !paused && button(T("c.close"), nullptr, B_GHOST)) g_job.done = false, g_job_details = false;
    if (login && !link.empty() && button(T("home.open_login"), ICO_ARROW_SQUARE_OUT, B_DISCORD)) plat::open_url(link);
    if (!paused && !login && button(T(g_job_details ? "job.hide" : "job.details"), g_job_details ? ICO_CARET_DOWN : ICO_CARET_UP, B_SOFT)) g_job_details = !g_job_details;
    float tx = x + px(54), tw = rx - tx - px(16), txw = run && !login ? std::min(tw, px(360)) : tw;
    { Font q(T_STRONG); text_at(dl, ImVec2(tx, cy - px(20)), U(COL_TEXT), elide(title, txw)); }
    { Font q(T_SMALL); text_at(dl, ImVec2(tx, cy + px(2)), U(bad ? COL_BAD : COL_DIM), elide(step, txw)); }
    if (run && !login && tw > px(480)) {
        float x0 = tx + txw + px(16), x1 = rx - px(12);
        string pc = f >= 0 ? std::to_string((int)(f * 100)) + " %" : "";
        Font q(F_bold, 17);
        float pw = pc.empty() ? 0 : px(56);
        ink_bar(dl, ImVec2(x0, cy - px(5)), ImVec2(x1 - pw, cy + px(5)), f < 0 ? -1 : anim::to(ImGui::GetID("jobbar"), f, 5), theme().a, theme().b);
        if (pw > 0) text_at(dl, ImVec2(x1 - ImGui::CalcTextSize(pc.c_str()).x, cy - ImGui::GetFontSize() / 2), U(COL_TEXT), pc);
    } else if (run) {
        ink_bar(dl, ImVec2(a.x + px(18), b.y - px(6)), ImVec2(b.x - px(18), b.y - px(3)), f, theme().a, theme().b);
    }
}
void job_details(float x, float bottom, float w, float room) {
    float o = anim::to(ImGui::GetID("jobdet"), g_job_details && (g_job.running || g_job.done) ? 1.f : 0.f, 16);
    if (o < 0.01f) return;
    float h = std::min(px(380), room) * o;
    ImGui::SetNextWindowPos(ImVec2(x, bottom - h));
    ImGui::SetNextWindowSize(ImVec2(w, h));
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, o);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(20), px(16)));
    ImGui::Begin("##jobdetails", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 a(x, bottom - h), b(x + w, bottom);
    backdrop_glass(dl, a, b, px(18), 0.86f);
    job_panel(0);
    ImGui::End();
    ImGui::PopStyleVar(2);
}
}  // namespace

// ---------------------------------------------------------------- the window
namespace {
bool g_hidden = false, g_quit = false, g_asked_close = false, g_quit_after_game = false;
}
bool window_in_use() { return !g_hidden && (SDL_GetWindowFlags(g_win) & SDL_WINDOW_INPUT_FOCUS); }
void show_window() {
    g_quit_after_game = false;
    if (g_hidden || (SDL_GetWindowFlags(g_win) & SDL_WINDOW_HIDDEN)) SDL_ShowWindow(g_win);
    if (SDL_GetWindowFlags(g_win) & SDL_WINDOW_MINIMIZED) SDL_RestoreWindow(g_win);
    SDL_RaiseWindow(g_win);
    g_hidden = false;
    anim::wake(0.5f);
}
// A window that wants the front is often refused it (Windows: only flashes in the task bar; Wayland: the same). So: kept over all the others until
// it has the keyboard, and on Wayland, which has no such thing, opened again when it did not get it, as a new window does.
static double g_front_at = 0;
void window_to_front() {
    SDL_SetWindowAlwaysOnTop(g_win, true);
    show_window();   // (not SDL_HINT_FORCE_RAISEWINDOW: on Windows it takes a maximized window out of that state)
    if (!window_in_use()) SDL_FlashWindow(g_win, SDL_FLASH_UNTIL_FOCUSED);
    g_front_at = anim::now();
}
static void front_frame() {
    if (g_front_at == 0) return;
    if (window_in_use()) {
        SDL_SetWindowAlwaysOnTop(g_win, false);
        SDL_FlashWindow(g_win, SDL_FLASH_CANCEL);
        g_front_at = 0;
        return;
    }
    static double again = 0;
    const char* v = SDL_GetCurrentVideoDriver();
    if (again != g_front_at && v && !strcmp(v, "wayland")) {
        anim::wake(0.3f);
        if (anim::now() - g_front_at < 0.6) return;
        again = g_front_at;
        SDL_HideWindow(g_win);
        SDL_ShowWindow(g_win);
        SDL_RaiseWindow(g_win);
    }
}
static void hide_window() {
    if (plat::tray_visible()) SDL_HideWindow(g_win), g_hidden = true;
    else SDL_MinimizeWindow(g_win);   // (no icon next to the clock on this system: it stays in the task bar)
}
bool launcher_start_hidden() {   // started again by an update while it was next to the clock: it stays there
    if (C.get("start_hidden") != "1") return false;
    C.kv.erase("start_hidden");
    C.save();
    if (!plat::tray_visible()) return false;
    g_hidden = true;
    return true;
}
void quit_launcher() {
    g_quit = true;
    SDL_Event e{};
    e.type = SDL_EVENT_QUIT;
    SDL_PushEvent(&e);
}
static void setup_tray() {
    if (g_shot_page >= 0 || !C.on("tray", true)) { plat::tray_hide(); return; }
    static string lang;
    if (plat::tray_visible() && lang != g_lang) plat::tray_hide();   // (its menu in the new language)
    lang = g_lang;
    if (!plat::tray_visible())
        plat::tray_show("Inksplash2", show_window, {{T("tray.open"), show_window}, {T("home.play"), [] {
                            if (!G.running && !G.starting) play_game(C.on("online", true));
                            if (play_asks()) show_window();
                        }}, {"", nullptr}, {T("tray.updates"), [] { check_updates(); }}, {T("tray.quit"), [] {
                            if (G.running || G.starting) g_quit_after_game = true;
                            else quit_launcher();
                        }}});
}

static void close_question() {   // the first time the window is closed: stay near the clock, or leave
    if (!g_asked_close) return;
    if (!ImGui::IsPopupOpen("##close")) ImGui::OpenPopup("##close");
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), 0, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(px(560), io.DisplaySize.x - px(40)), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(28), px(24)));
    if (ImGui::BeginPopupModal("##close", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        { Font f(T_H2); ImGui::TextUnformatted(T("close.title")); }
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(T(plat::tray_visible() ? "close.text" : "close.text_bar"));
        ImGui::PopTextWrapPos();
        gap(10);
        auto done = [&](const char* v) {
            C.set("close", v);
            g_asked_close = false;
            ImGui::CloseCurrentPopup();
        };
        if (btn(T("close.stay"), ICO_CARET_DOWN, B_INK)) { done("stay"); hide_window(); }
        ImGui::SameLine();
        if (btn(T("close.quit"), ICO_POWER, B_SOFT)) { done("quit"); quit_launcher(); }
        ImGui::SameLine();
        if (btn(T("c.cancel"), nullptr, B_GHOST) || ImGui::IsKeyPressed(ImGuiKey_Escape)) g_asked_close = false, ImGui::CloseCurrentPopup();
        gap(2);
        label_dim(T("close.later"), T_TINY);
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

static void hello() {   // the first start of this version: what is new, in one window
    static int step = -1;
    if (g_shot_page >= 0) return;
    if (step < 0) step = C.get("hello") == "2" ? 9 : 0;
    if (step == 0) {
        step = 9;
        C.set("hello", "2");
        note_add("news", "v2", T("hello.title"), T("hello.text"), PG_SETTINGS, 0, "launcher");
        if (account().in && C.on("cloud", true)) note_add("save", "v2-cloud", T("cloud.title"), T("cloud.hello"), PG_SETTINGS, 0, "online");
    }
    telemetry_ask();
    questions_frame();
}

void launcher_go(int page, uint64_t id, const string& tab) { go((Page)page, id, tab); }
void launcher_init() {   // (launcher.ini: loaded by main.cpp)
    std::error_code ec;
    fs::remove(u8path(plat::exe_path() + ".old"), ec);   // (left by an update of the launcher while it ran)
    static const Page order[] = {PG_PLAY, PG_ROTATIONS, PG_FESTIVAL, PG_PROFILE, PG_FRIENDS, PG_RANKINGS, PG_PLAZA, PG_ALBUM, PG_SETTINGS, PG_STATUS, PG_REPLAY, PG_MODS};
    if (g_shot_page >= 0) g_route = {order[std::min(g_shot_page, (int)PG_COUNT - 1)], g_shot_id, g_shot_tab};
    accounts_load();
    settings_init();
    questions_init();
    if (g_shot_page < 0 && !kDevBuild) {   // .inkshaders files: this launcher's icon, opened by it (written again only when it changed)
        string icon = I.dir + "/icon.png";
        if (read_file(icon, 1 << 22) != string((const char*)k_icon_png, k_icon_png_len)) write_file(icon, string((const char*)k_icon_png, k_icon_png_len));
        plat::register_file_type(plat::exe_path(), icon, T("tools.sh_filter"));
        if (move_finish()) go(PG_SETTINGS, 0, "install");   // (this install was just moved here: the old folder goes)
    }
    if (g_shot_page < 0 && C.on("check_updates", true)) check_updates();
    net::start();
    setup_tray();
    if (!g_open_file.empty()) launcher_message("open " + g_open_file);
    g_page_at = anim::now();
}

void launcher_message(const string& m) {   // another launcher was started: what it was asked for
    static string token;
    if (starts_with(m, "token ")) {
        SDL_SetEnvironmentVariable(SDL_GetEnvironment(), "XDG_ACTIVATION_TOKEN", m.substr(6).c_str(), true);
        return;
    }
    if (starts_with(m, "open ")) {
        if (const string f = m.substr(5); f.size() > 7 && lower(f.substr(f.size() - 7)) == ".inkmod") mods_import(f);
        else {
            go(PG_SETTINGS, 0, "install");
            start_shader_import_file(f);
        }
    }
    if (g_shot_page < 0 && g_win) show_window();
}

void launcher_quit_request(bool& quit) {
    if (g_quit || g_relaunch) return;
    quit = false;
    if (g_moving) {
        show_window();
        confirm(T("move.confirm_stop"), [] { if (g_moving) job_cancel(); });
        return;
    }
    if (G.running || G.starting) {   // (closing while the game runs: out of the way, back when it ends)
        hide_window();
        return;
    }
    string c = C.get("close");
    if (c == "stay") hide_window();
    else if (c == "quit") quit = true;
    else g_asked_close = true, anim::wake(1);
}

// the window follows the game: hidden while it runs (option), back when it ends
static void follow_game() {
    static bool was = false;
    bool running = G.running;
    if (running && !was && C.on("hide_on_play", true)) hide_window();
    if (!running && !G.starting && was) {
        if (g_quit_after_game && !G.crashed) quit_launcher();
        else if (G.crashed) crash_seen();
        else if (C.on("hide_on_play", true)) show_window();
        g_quit_after_game = false;
    }
    was = running;
}
static void background_work() {   // (window shown or not)
    follow_game();
    front_frame();
    settings_frame();
    plat::desktop_pump();
    net::pump();
    notify_frame();
    updates_frame();
    cloud_frame();
    gamefiles::idle();
}
void launcher_frame_hidden(bool& quit) {
    background_work();
    if (g_quit) quit = true;
    C.save();
    settings_save();
}

static void shot_menu() {   // (test pictures: --menu NAME)
    const string& m = g_shot_menu;
    if (m == "close") g_asked_close = true;
    if (m == "perf") telemetry_ask();
    if (m == "cross" || m == "shaders" || m == "crash" || m == "name") questions_frame();
    static bool once = true;
    if (!once) return;
    once = false;
    if (m == "account") g_account_open = true;
    if (m == "notes") {
        note_add("update", "shot1", T("home.update_ready"), T("note.update_h"), PG_PLAY);
        note_add("request", "shot2", TF("note.request", "PinceDeCrabe"), T("note.request_h"), PG_FRIENDS);
        note_add("fest", "shot3", TF("note.fest_on", "Famille contre Amis"), TF("fest.running_ends", fmt_left(90000).c_str()), PG_FESTIVAL);
        g_notes_open = true;
    }
    if (m == "toast") toast(TK_OK, T("cloud.brought")), toast(TK_BAD, T("err.server")), toast(TK_INFO, T("job.busy"));
    if (m == "ask") confirm(T("move.confirm_stop"), [] {});
    if (m == "job" || m == "jobs" || m == "failed") {
        bool bad = m == "failed";
        g_job_details = m != "job";
        job_start(T("home.update"), [bad](Job& j) {
            j.push("@@step 4 5 build");
            for (int i = 0; i < 40; i++) j.push("[" + std::to_string(4120 + i) + "/6480] CXX runtime/obj/code_" + std::to_string(i) + ".o");
            j.push("@@progress 4160 6480");
            if (bad) { j.push("@@error clang++: no space left on device"); return 1; }
            while (!j.cancelled) SDL_Delay(20);
            return 1;
        });
    }
}
void launcher_frame() {
    if (g_shot_page >= 0 && !g_shot_menu.empty()) shot_menu();
    background_work();
    tex_pump();
    setup_tray();
    g_opened = g_opened_next || g_page_at == 0;
    g_opened_next = false;
    sound_frame();
    anim::calm(G.running || (g_job.running && job_is_rebuild()) || !(window_in_use() || g_shot_page >= 0));
    theme_frame();

    ImGuiIO& io = ImGui::GetIO();
    float W = io.DisplaySize.x, H = io.DisplaySize.y, m = px(14);
    float play = anim::to(0x71A40001u, g_route.page == PG_PLAY ? 1.f : 0.f, 7);
    backdrop_draw(play);
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::Begin("##launcher", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(3);
    ImGui::PushFont(F_reg, px(19));
    bool wide = W >= px(1060) && H >= px(640);
    float sw = anim::to(ImGui::GetID("side"), px(wide ? 226 : 70), 16);
    float strip = anim::to(ImGui::GetID("strip"), strip_wanted() ? 1.f : 0.f, 14), sh = px(62), bottom = H - m - (sh + px(10)) * strip;
    sidebar(m, m, sw, H - 2 * m, wide);
    float cx = m + sw + px(22), cw = W - cx - px(22);
    topbar(cx, m, cw);
    // the page: it slides in
    float top = m + px(72), in = ease_out((float)(anim::now() - g_page_at) * 3.6f);
    if (in < 1) anim::wake(0.1f);
    if (anim::reduced()) in = 1;
    bool scrolls = g_route.page != PG_PLAY && g_route.page != PG_REPLAY && g_route.page != PG_SETTINGS;
    ImGui::SetCursorScreenPos(ImVec2(cx - px(8), top));
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, in);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(8), px(6)));
    ImGui::PushID(g_route.page);
    ImGui::PushID((int)(g_route.id & 0x7fffffff));
    ImGui::BeginChild("page", ImVec2(cw + px(8) + px(scrolls ? 16 : 8), bottom - top), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoScrollWithMouse | (scrolls ? 0 : ImGuiWindowFlags_NoScrollbar));
    ImGui::PopStyleVar();
    if (scrolls) smooth_scroll();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + px(22) * (1 - in));
    switch (g_route.page) {
    case PG_PLAY: page_play(); break;
    case PG_ROTATIONS: page_rotations(); break;
    case PG_FESTIVAL: page_festival(); break;
    case PG_PROFILE: page_profile(); break;
    case PG_FRIENDS: page_friends(); break;
    case PG_RANKINGS: page_rankings(); break;
    case PG_PLAZA: page_plaza(); break;
    case PG_ALBUM: page_album(); break;
    case PG_SETTINGS: page_settings(); break;
    case PG_STATUS: page_status(); break;
    case PG_REPLAY: page_replay(); break;
    case PG_MODS: page_mods(); break;
    default: break;
    }
    if (scrolls) gap(26);
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::PopID();
    ImGui::PopStyleVar();
    if (strip > 0.01f) {
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, strip);
        job_strip(cx, H - m - sh * strip - (1 - strip) * px(10), cw, sh);
        ImGui::PopStyleVar();
    }
    // mouse "back" button, Escape
    if (!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) && !io.WantTextInput &&
        (ImGui::IsMouseClicked(3) || (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !g_hist.empty())))
        go_back();
    draw_confirm();
    close_question();
    cloud_dialog();
    hello();
    ImGui::PopFont();
    ImGui::End();
    job_details(cx, H - m - sh - px(8), cw, H - m - sh - px(8) - top);
    draw_toasts(bottom);
    C.save();
    settings_save();
}

// after an update or a repair: the launcher to start once this one has closed (main.cpp), else ""
string launcher_relaunch_target() {
    if (!g_relaunch) return "";
    string p = (g_move_to.empty() ? I.dir : g_move_to) + "/" + plat::exe_name("Inksplash2");
    std::error_code ec;
    if (fs::exists(u8path(p), ec)) return p;
    p = plat::exe_path();   // (a launcher outside the install folder: itself)
    return p.size() > 4 && p.compare(p.size() - 4, 4, ".old") == 0 ? p.substr(0, p.size() - 4) : p;
}
void launcher_end() {
    phone_leave();
    plat::tray_hide();
    if (G.report == REPORT_SENDING) {   // (closed right after "Send": a report has ten seconds to leave)
        SDL_HideWindow(g_win);
        for (int i = 0; i < 100 && G.report == REPORT_SENDING; i++) SDL_Delay(100);
    }
    net::stop();
    tex_stop();
    pages_free();
}
