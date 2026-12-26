// What players show: rankings, the Plaza's drawings, this PC's album (pictures the game saved). Pictures open in a viewer.
#include "shell.h"

#include <algorithm>
#include <cmath>

namespace {
ImVec4 white(float a = 1) { return ImVec4(1, 1, 1, a); }

// ---------------------------------------------------------------- the viewer: one picture over everything, the others next to it
struct Shown {
    std::function<SDL_Texture*()> tex;
    string title, sub;
    bool drawing = false;        // black lines on paper
    uint64_t pid = 0;            // who made it
    string file;                 // a picture of the album
};
vector<Shown> g_view;
int g_view_i = -1;
double g_view_at = 0;
bool g_album_stale = true;
void view(vector<Shown> v, int i) {
    g_view = std::move(v);
    g_view_i = i;
    g_view_at = anim::now();
    ImGui::OpenPopup("##view");
}
void viewer() {   // (called by the page that opened it)
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 0);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.03f, 0.02f, 0.06f, 0.90f));
    if (ImGui::BeginPopupModal("##view", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        if (g_view_i < 0 || g_view_i >= (int)g_view.size()) {
            ImGui::CloseCurrentPopup();
        } else {
            const Shown v = g_view[(size_t)g_view_i];
            ImDrawList* dl = ImGui::GetWindowDrawList();
            float W = io.DisplaySize.x, H = io.DisplaySize.y, top = px(76), bot = px(86), side = px(84);
            ImVec2 a(side, top), b(W - side, H - bot);
            float in = anim::reduced() ? 1 : ease_out((float)(anim::now() - g_view_at) * 5);
            if (in < 1) anim::wake(0.1f);
            if (SDL_Texture* t = v.tex()) {
                float tw = 1, th = 1;
                SDL_GetTextureSize(t, &tw, &th);
                float k = std::min((b.x - a.x) / tw, (b.y - a.y) / th);
                if (v.drawing) k = std::min(k, px(3.4f));
                k *= 0.94f + 0.06f * in;
                ImVec2 c((a.x + b.x) / 2, (a.y + b.y) / 2), p(c.x - tw * k / 2, c.y - th * k / 2), q(c.x + tw * k / 2, c.y + th * k / 2);
                fx_shadow(dl, p, q, px(14), px(40), 0.7f);
                if (v.drawing) dl->AddRectFilled(ImVec2(p.x - px(18), p.y - px(18)), ImVec2(q.x + px(18), q.y + px(18)), U(ImVec4(0.98f, 0.97f, 0.94f, in)), px(18));
                picture(dl, t, p, q, px(v.drawing ? 4 : 14), U(white(in)));
            } else spinner(dl, ImVec2(W / 2, H / 2), px(20), theme().a);
            { Font f(T_H3); text_at(dl, ImVec2(px(28), px(20)), U(COL_TEXT), elide(v.title, W - px(140))); }
            { Font f(T_SMALL); text_at(dl, ImVec2(px(28), px(47)), U(COL_DIM), elide(v.sub, W - px(140))); }
            ImGui::SetCursorPos(ImVec2(W - px(66), px(18)));
            bool close = icon_btn("close", ICO_X, T("c.close"), 44);
            int n = (int)g_view.size(), step = 0;
            if (n > 1) {
                ImGui::SetCursorPos(ImVec2(px(20), H / 2 - px(26)));
                if (icon_btn("prev", ICO_CARET_LEFT, nullptr, 50)) step = -1;
                ImGui::SetCursorPos(ImVec2(W - px(70), H / 2 - px(26)));
                if (icon_btn("next", ICO_CARET_RIGHT, nullptr, 50)) step = 1;
                Font f(T_SMALL);
                text_center(dl, ImVec2(0, H - px(26)), ImVec2(W, H - px(8)), U(COL_DIM), std::to_string(g_view_i + 1) + " / " + std::to_string(n));
            }
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadL1)) step = -1;
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadR1)) step = 1;
            if (step && n > 1) g_view_i = (g_view_i + step + n) % n, g_view_at = anim::now();
            // what can be done with it
            vector<std::pair<const char*, const char*>> bs;
            if (v.pid) bs.push_back({"nav.profile", ICO_USER_CIRCLE});
            if (!v.file.empty()) bs = {{"album.open", ICO_ARROW_SQUARE_OUT}, {"album.folder", ICO_FOLDER_OPEN}, {"album.delete", ICO_TRASH}};
            float w = 0;
            for (auto& x : bs) w += btn_width(T(x.first), true) + px(10);
            ImGui::SetCursorPos(ImVec2((W - w) / 2, H - bot + px(12)));
            for (auto& x : bs) {
                if (btn(T(x.first), x.second, B_SOFT)) {
                    string k = x.first;
                    if (k == "nav.profile") go(PG_PROFILE, v.pid == account().pid ? 0 : v.pid), close = true;
                    else if (k == "album.open") plat::open_path(v.file);
                    else if (k == "album.folder") plat::open_path(userdata_dir() + "/album");
                    else {
                        close = true;
                        string f = v.file;
                        confirm(T("album.confirm_delete"), [f] {
                            std::error_code ec;
                            fs::remove(u8path(f), ec);
                            g_album_stale = true;
                        });
                    }
                }
                ImGui::SameLine(0, px(10));
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight)) close = true;
            if (ImGui::IsMouseClicked(0) && !ImGui::IsAnyItemHovered() && (io.MousePos.x < side || io.MousePos.x > W - side || io.MousePos.y < top || io.MousePos.y > H - bot)) close = true;
            if (close) ImGui::CloseCurrentPopup(), g_view_i = -1;
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
}

// ---------------------------------------------------------------- drawings
SDL_Texture* drawing(uint64_t id) { return net::image("/api/app/post/" + std::to_string(id), "post-" + std::to_string(id) + ".png"); }
bool drawing_tile(const J& p, float w) {
    uint64_t id = p["id"].u();
    ImGui::PushID(std::to_string(id).c_str());
    float ph = std::floor(w * 120 / 320), h = ph + px(46);
    ImVec2 a = ImGui::GetCursorScreenPos(), e(a.x + w, a.y + h);
    bool r = ImGui::InvisibleButton("##d", ImVec2(w, h), ImGuiButtonFlags_EnableNav);
    float hv = anim::spring(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f, 260, 16);
    if (ImGui::IsRectVisible(a, e)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        float up = px(4) * hv, turn = (float)((int)(id % 5) - 2) * 0.35f * (1 - hv);
        a.y -= up, e.y -= up;
        fx_shadow(dl, a, e, px(14), px(14) + px(8) * std::max(0.f, hv), 0.40f);
        Tilt t(dl, ImVec2((a.x + e.x) / 2, (a.y + e.y) / 2), turn);
        dl->AddRectFilled(a, e, U(ImVec4(0.98f, 0.97f, 0.94f, 1)), px(14));
        ImVec2 q(e.x, a.y + ph);
        if (SDL_Texture* x = drawing(id)) picture(dl, x, ImVec2(a.x + px(4), a.y + px(4)), ImVec2(q.x - px(4), q.y), px(11), U(white()), ImDrawFlags_RoundCornersTop);
        else spinner(dl, ImVec2((a.x + q.x) / 2, (a.y + q.y) / 2), px(11), COL_PURPLE);
        ImVec4 ink(0.13f, 0.09f, 0.20f, 1);
        dl->AddLine(ImVec2(a.x + px(12), q.y + px(2)), ImVec2(e.x - px(12), q.y + px(2)), U(ink, 0.12f), px(1));
        float dw;
        { Font f(T_TINY);
          string d = fmt_ago(iso_time(p["at"].str()));
          dw = ImGui::CalcTextSize(d.c_str()).x;
          text_at(dl, ImVec2(e.x - dw - px(14), q.y + px(15)), U(ink, 0.55f), d); }
        Font f(F_bold, 17);
        text_at(dl, ImVec2(a.x + px(14), q.y + px(12)), U(ink), elide(p["name"].str(), w - dw - px(40)));
    }
    ImGui::PopID();
    return r;
}
vector<Shown> drawings(const J& l) {
    vector<Shown> v;
    for (size_t i = 0; i < l.size(); i++) {
        const J& p = l.at(i);
        uint64_t id = p["id"].u();
        v.push_back({[id] { return drawing(id); }, p["name"].str(), fmt_when(iso_time(p["at"].str())), true, p["pid"].u(), ""});
    }
    return v;
}
}  // namespace

void drawings_grid(const J& posts) {
    Grid g(290, 5);
    for (size_t i = 0; i < posts.size(); i++) {
        g.next();
        if (drawing_tile(posts.at(i), g.w)) view(drawings(posts), (int)i);
    }
    g.end();
    viewer();
}
void page_plaza() {
    if (!account().in) { page_need_account(); return; }
    const net::Res& r = net::get("/api/app/plaza", 120);
    if (!r.have()) { page_no_data(r); return; }
    label_dim(T("plaza.lead"), T_BODY);
    gap(6);
    if (!r.j.size()) {
        card_begin("none");
        empty_state(ICO_PAINT_BRUSH, T("plaza.none"), T("plaza.hint"));
        card_end();
        return;
    }
    drawings_grid(r.j);
    gap(6);
    label_dim(T("plaza.hint"));
}

// ---------------------------------------------------------------- the album
namespace {
struct Photo { string file, title; int64_t at; int64_t stamp; };
vector<Photo> g_album;
double g_album_at = -100;
void album_load() {
    static string from;
    string dir = userdata_dir() + "/album";
    if (!g_album_stale && from == dir && anim::now() - g_album_at < 8) return;
    from = dir;
    g_album_stale = false;
    g_album_at = anim::now();
    g_album.clear();
    std::error_code ec;
    for (auto it = fs::directory_iterator(u8path(dir), ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        string n = path_str(it->path().filename()), l = lower(n);
        if (l.size() < 5 || (l.compare(l.size() - 4, 4, ".png") && l.compare(l.size() - 4, 4, ".jpg"))) continue;
        Photo p{dir + "/" + n, n, 0, (int64_t)it->last_write_time(ec).time_since_epoch().count()};
        int Y, M, D, h, m, s;   // ("Splatoon2_20261203_184258.png")
        size_t u = n.find("_20");
        if (u != string::npos && sscanf(n.c_str() + u, "_%4d%2d%2d_%2d%2d%2d", &Y, &M, &D, &h, &m, &s) == 6) {
            tm t{};
            t.tm_year = Y - 1900, t.tm_mon = M - 1, t.tm_mday = D, t.tm_hour = h, t.tm_min = m, t.tm_sec = s, t.tm_isdst = -1;
            p.at = (int64_t)mktime(&t);
        }
        g_album.push_back(p);
    }
    std::sort(g_album.begin(), g_album.end(), [](const Photo& a, const Photo& b) { return a.at != b.at ? a.at > b.at : a.title > b.title; });
}
SDL_Texture* photo(const Photo& p, int side) {
    string f = p.file;
    return tex_get("album:" + f + "@" + std::to_string(side) + "/" + std::to_string(p.stamp), [f, side] { return bitmap_shrink(bitmap_from_file(f), side); });
}
}  // namespace
void page_album() {
    if (page_opened()) g_album_stale = true;
    album_load();
    if (g_album.empty()) {
        card_begin("none");
        empty_state(ICO_IMAGES_SQUARE, T("album.none"), T("album.none_h"));
        card_end();
        viewer();
        return;
    }
    label_dim(TF("album.count", (int)g_album.size()), T_BODY);
    ImGui::SameLine();
    float bw = btn_width(T("album.folder"), true, true);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - bw);
    if (btn((string(T("album.folder")) + "##f").c_str(), ICO_FOLDER_OPEN, B_SOFT, ImVec2(bw, 0), true)) plat::open_path(userdata_dir() + "/album");
    gap(4);
    Grid g(250, 6);
    for (size_t i = 0; i < g_album.size(); i++) {
        g.next();
        ImGui::PushID((int)i);
        float w = g.w, h = std::floor(w * 9 / 16);
        ImVec2 a = ImGui::GetCursorScreenPos(), e(a.x + w, a.y + h);
        bool open = ImGui::InvisibleButton("##p", ImVec2(w, h), ImGuiButtonFlags_EnableNav);
        float hv = anim::spring(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f, 260, 16), z = px(4) * hv;
        if (ImGui::IsRectVisible(a, e)) {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            a = ImVec2(a.x - z, a.y - z), e = ImVec2(e.x + z, e.y + z);
            fx_shadow(dl, a, e, px(15), px(14), 0.42f);
            if (SDL_Texture* t = photo(g_album[i], 640)) picture(dl, t, a, e, px(15), U(white()));
            else {
                dl->AddRectFilled(a, e, U(COL_CARD2), px(15));
                spinner(dl, ImVec2((a.x + e.x) / 2, (a.y + e.y) / 2), px(12), theme().a);
            }
            dl->AddRect(a, e, U(mix(white(0.10f), theme().a, std::clamp(hv, 0.f, 1.f))), px(15), px(1.4f), 0);
            if (g_album[i].at) {
                Font f(F_bold, 14.5f);
                string d = fmt_when(g_album[i].at);
                float tw = ImGui::CalcTextSize(d.c_str()).x;
                dl->AddRectFilled(ImVec2(a.x + px(8), e.y - px(32)), ImVec2(a.x + px(24) + tw, e.y - px(8)), U(ImVec4(0.05f, 0.03f, 0.10f, 0.80f)), px(10));
                text_at(dl, ImVec2(a.x + px(16), e.y - px(28)), U(COL_TEXT), d);
            }
        }
        ImGui::PopID();
        if (open) {
            vector<Shown> v;
            for (auto& p : g_album) v.push_back({[p] { return photo(p, 0); }, p.at ? fmt_when(p.at) : p.title, p.title, false, 0, p.file});
            view(std::move(v), (int)i);
        }
    }
    g.end();
    viewer();
}

// ---------------------------------------------------------------- rankings
namespace {
const ImVec4 kMedal[] = {ImVec4(1.f, 0.80f, 0.22f, 1), ImVec4(0.80f, 0.84f, 0.92f, 1), ImVec4(0.93f, 0.58f, 0.33f, 1)};
void podium(const J& l, const char* unit) {   // the first three
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float W = ImGui::GetContentRegionAvail().x, w = std::min(W, px(720)), cw = w / 3, H = px(286);
    ImVec2 o = ImGui::GetCursorScreenPos();
    o.x += (W - w) / 2;
    static const int order[] = {1, 0, 2};
    static const float heights[] = {122, 88, 66};
    float base = o.y + H;
    for (int k = 0; k < 3; k++) {
        int i = order[k];
        if ((size_t)i >= l.size()) continue;
        const J& e = l.at((size_t)i);
        const ImVec4& c = kMedal[i];
        uint64_t pid = e["pid"].u();
        ImGui::PushID(i);
        float up = anim::reduced() ? 1 : std::clamp(anim::from(ImGui::GetID("up"), -0.5f * (float)(2 - i), 1, 5), 0.f, 1.f);
        float h = px(heights[i]) * up, x0 = o.x + cw * (float)k + px(6), x1 = x0 + cw - px(12), cx = (x0 + x1) / 2, y = base - h;
        ImGui::SetCursorScreenPos(ImVec2(x0, y - px(150)));
        bool hv = false;
        if (pid) {
            if (ImGui::InvisibleButton("##p", ImVec2(x1 - x0, std::max(px(20), base - (y - px(150)))), ImGuiButtonFlags_EnableNav)) go(PG_PROFILE, pid == account().pid ? 0 : pid);
            hv = ImGui::IsItemHovered();
        }
        float t = anim::to(ImGui::GetID("h"), hv ? 1.f : 0.f);
        grad_rect(dl, ImVec2(x0, y), ImVec2(x1, base), alpha(lighter(c, 0.06f * t), 0.95f), alpha(lighter(c, -0.42f), 0.95f), px(16), false, ImDrawFlags_RoundCornersTop);
        { Font f(F_black, i ? 40 : 54); text_center(dl, ImVec2(x0, y), ImVec2(x1, base), U(over(c), 0.80f), std::to_string(i + 1)); }
        float r = px(i ? 32 : 40), ay = y - r - px(56);
        if (!i) fx_glow(dl, ImVec2(cx, ay), px(120), c, 0.5f + 0.12f * std::sin(anim::t() * 2));
        dl->AddCircleFilled(ImVec2(cx, ay), r + px(4), U(c), 48);
        ImGui::SetCursorScreenPos(ImVec2(cx - r, ay - r));
        player_row_avatar(e, r, false);
        if (!i) {
            Tilt q(dl, ImVec2(cx, ay), 5 * std::sin(anim::t() * 1.3f));
            icon_at(dl, ImVec2(cx, ay - r - px(15)), 36, U(c), ICO_CROWN);
        }
        { Font f(F_bold, i ? 17 : 19); text_center(dl, ImVec2(x0, y - px(50)), ImVec2(x1, y - px(28)), U(COL_TEXT), elide(e["name"].str(), x1 - x0)); }
        { Font f(F_bold, 16); text_center(dl, ImVec2(x0, y - px(28)), ImVec2(x1, y - px(8)), U(c), elide(fmt_num(e["value"].i()) + " " + unit, x1 - x0)); }
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(ImVec2(o.x - (W - w) / 2, o.y));
    ImGui::Dummy(ImVec2(W, H));
}
void rank_row(int row, const J& e, const char* unit, bool mine) {
    uint64_t pid = e["pid"].u();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x, h = px(54);
    int pos = (int)e["pos"].i();
    ImGui::PushID(row);   // (not the rank: players who are level share it)
    bool hv = false;
    ImGui::PushID("b");
    if (pid) {
        if (ImGui::InvisibleButton("##r", ImVec2(w, h), ImGuiButtonFlags_EnableNav)) go(PG_PROFILE, pid == account().pid ? 0 : pid);
        hv = ImGui::IsItemHovered();
    } else ImGui::Dummy(ImVec2(w, h));
    ImGui::PopID();
    float t = anim::to(ImGui::GetID("h"), hv ? 1.f : 0.f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), U(mine ? alpha(theme().a, 0.16f) : white(0.045f + 0.05f * t)), px(14));
    if (mine) dl->AddRect(p, ImVec2(p.x + w, p.y + h), U(theme().a, 0.6f), px(14), px(1.2f), 0);
    { Font f(F_black, 19); text_center(dl, p, ImVec2(p.x + px(54), p.y + h), U(pos <= 3 ? kMedal[pos - 1] : COL_DIM), std::to_string(pos)); }
    ImGui::SetCursorScreenPos(ImVec2(p.x + px(56), p.y + (h - px(36)) / 2));
    player_row_avatar(e, px(18), false);
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(w, h));
    string v = fmt_num(e["value"].i()), u = unit;
    float uw, vw;
    { Font f(T_TINY); uw = ImGui::CalcTextSize(u.c_str()).x; text_at(dl, ImVec2(p.x + w - px(16) - uw, p.y + px(21)), U(COL_DIM), u); }
    { Font f(F_black, 20); vw = ImGui::CalcTextSize(v.c_str()).x; text_at(dl, ImVec2(p.x + w - px(22) - uw - vw, p.y + px(16)), U(COL_TEXT), v); }
    float x = p.x + px(104), tw = p.x + w - px(40) - uw - vw - x;
    { Font f(F_bold, 17); text_at(dl, ImVec2(x, p.y + px(7)), U(COL_TEXT), elide(e["name"].str(), tw)); }
    { Font f(T_TINY); text_at(dl, ImVec2(x, p.y + px(29)), U(COL_DIM), TF("rank.battles", (int)e["battles"].i())); }
    ImGui::PopID();
}
void league_table(const J& all) {
    if (!all.size()) {
        card_begin("none");
        empty_state(ICO_USERS_THREE, T("rank.league"), T("rank.league_none"));
        card_end();
        return;
    }
    Grid g(360, 3);
    for (size_t i = 0; i < all.size(); i++) {
        const J& l = all.at(i);
        g.next();
        ImGui::PushID((int)i);
        card_begin("lg", g.w);
        title_sub(l["id"].str(), fmt_when(iso_time(l["updated"].str())));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        for (size_t k = 0; k < l["teams"].size(); k++) {
            const J& t = l["teams"].at(k);
            ImVec2 p = ImGui::GetCursorScreenPos();
            float w = ImGui::GetContentRegionAvail().x, h = px(44);
            int pos = (int)t["pos"].i();
            dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), U(white(0.05f)), px(12));
            { Font f(F_black, 18); text_center(dl, p, ImVec2(p.x + px(44), p.y + h), U(pos >= 1 && pos <= 3 ? kMedal[pos - 1] : COL_DIM), std::to_string(pos)); }
            Font f(F_bold, 16);
            string v = fmt_num(t["point"].i()) + " " + T("rank.unit_league"), n;
            for (size_t j = 0; j < t["members"].size(); j++) n += (j ? ", " : "") + t["members"].at(j).str();
            float vw = ImGui::CalcTextSize(v.c_str()).x;
            text_at(dl, ImVec2(p.x + w - vw - px(12), p.y + px(13)), U(COL_TEXT), v);
            text_at(dl, ImVec2(p.x + px(48), p.y + px(13)), U(COL_TEXT), elide(n, w - vw - px(70)));
            ImGui::Dummy(ImVec2(w, h));
        }
        card_end();
        ImGui::PopID();
    }
    g.end();
}
}  // namespace
void page_rankings() {
    if (!account().in) { page_need_account(); return; }
    const net::Res& r = net::get("/api/app/rankings", 120);
    if (!r.have()) { page_no_data(r); return; }
    const J& boards = r.j["boards"];
    static int board = 0, period = 1;
    if (page_opened() && g_shot_page >= 0 && g_shot_id) board = (int)g_shot_id % 10, period = (int)g_shot_id / 10;
    float W = ImGui::GetContentRegionAvail().x;
    bool icons = W < px(760);
    vector<string> tabs;
    for (size_t i = 0; i < boards.size(); i++) {
        string k = boards.at(i)["key"].str(), ic = k == "rank.ink" ? ICO_DROP : k == "rank.wins" ? ICO_TROPHY : ICO_CROSSHAIR;
        tabs.push_back(icons ? ic : ic + "  " + T(k.c_str()));
    }
    tabs.push_back(icons ? string(ICO_USERS_THREE) : string(ICO_USERS_THREE) + "  " + T("mode.league"));
    board = std::clamp(board, 0, (int)tabs.size() - 1);
    segmented("board", tabs, &board, 0, 46);
    if ((size_t)board >= boards.size()) {
        gap(6);
        league_table(r.j["league"]);
        gap(4);
        label_dim(T("rank.later"));
        return;
    }
    const J &b = boards.at((size_t)board), &ps = b["periods"];
    vector<string> pt;
    for (size_t i = 0; i < ps.size(); i++) pt.push_back(T(ps.at(i)["key"].str().c_str()));
    period = std::clamp(period, 0, std::max(0, (int)pt.size() - 1));
    segmented("period", pt, &period);
    const J& l = ps.at((size_t)period)["entries"];
    const char* unit = T(b["unit"].str().c_str());
    ImGui::PushID(board * 10 + period);
    if (!l.size()) {
        card_begin("none");
        empty_state(ICO_TROPHY, T("rank.none"), "");
        card_end();
    } else {
        podium(l, unit);
        card_begin("list");
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(8), px(6)));
        for (size_t i = l.size() > 3 ? 3 : 0; i < l.size(); i++) rank_row((int)i, l.at(i), unit, l.at(i)["pid"].u() == account().pid && account().pid);
        ImGui::PopStyleVar();
        card_end();
    }
    ImGui::PopID();
    gap(4);
    label_dim(T("rank.lead"));
}
