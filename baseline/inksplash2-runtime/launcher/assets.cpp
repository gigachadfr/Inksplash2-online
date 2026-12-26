// The game's pictures and names, by the numbers the server gives (matches, gear, orders, schedules). The names come from the
// server (kept on this PC), the pictures from the player's own files (gamefiles.cpp).
#include "shell.h"
#include "gamefiles.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace {
std::unordered_map<string, string> g_name, g_pic;   // "weapons/40" -> its name, its picture's name in the game's files
void tables() {
    const net::Res& r = net::get("/api/app/names?lang=" + g_lang, 6 * 3600);
    static string lang;
    static unsigned rev = 0;
    if (lang == g_lang && rev == r.rev) return;
    if (!r.have()) return;
    lang = g_lang;
    rev = r.rev;
    g_name.clear();
    g_pic.clear();
    for (int k = 0; k < 2; k++)
        for (auto& [t, m] : r.j[k ? "images" : "names"].o)
            for (auto& [id, v] : m.o) (k ? g_pic : g_name)[t + "/" + id] = v.s;
}
string find(std::unordered_map<string, string>& m, const char* table, int64_t id) {
    tables();
    auto it = m.find(string(table) + "/" + std::to_string(id));
    return it == m.end() ? "" : it->second;
}
void root() {
    static bool done = false;
    if (done) return;
    done = true;
    gamefiles::set_root(ipath(I.game) + "/data");
}
SDL_Texture* from(const string& archive, const string& name, int side = 0, const string& other_archive = "", const string& other = "") {
    if (name.empty()) return nullptr;
    root();
    return tex_get("game:" + archive + "/" + name + (side ? "@" + std::to_string(side) : ""), [=] {
        Bitmap b = gamefiles::picture(archive, name);
        if (!b.w && !other.empty()) b = gamefiles::picture(other_archive, other);
        if (std::all_of(b.px.begin(), b.px.end(), [](uint8_t x) { return x == 255; })) return Bitmap();   // (a few are left white by the game)
        return bitmap_shrink(b, side);
    });
}
// sub and special weapons: a part drawn in the ink's colour, another one over it
SDL_Texture* inked(const char* prefix, const string& name) {
    if (name.empty()) return nullptr;
    root();
    return tex_get("game:ink/" + string(prefix) + name, [=] {
        Bitmap a = gamefiles::picture("SubSpeIcon_00", prefix + name + "00"), b = gamefiles::picture("SubSpeIcon_00", prefix + name + "01");
        if (!a.w) return b;
        const float dark[3] = {60, 120, 10}, light[3] = {214, 255, 70};
        for (size_t i = 0; i + 3 < a.px.size(); i += 4) {
            uint8_t* p = &a.px[i];
            float k = p[0] / 255.f, A = p[3] / 255.f;
            float c[3];
            for (int j = 0; j < 3; j++) c[j] = dark[j] + (light[j] - dark[j]) * k;
            if (b.px.size() == a.px.size()) {
                const uint8_t* q = &b.px[i];
                float B = q[3] / 255.f, O = B + A * (1 - B);
                for (int j = 0; j < 3; j++) c[j] = O > 0 ? (q[j] * B + c[j] * A * (1 - B)) / O : 0;
                A = O;
            }
            for (int j = 0; j < 3; j++) p[j] = (uint8_t)c[j];
            p[3] = (uint8_t)(A * 255);
        }
        return a;
    });
}
}  // namespace

const J& names() { return net::get("/api/app/names?lang=" + g_lang, 6 * 3600).j["names"]; }
string name_of(const char* table, int64_t id, const char* other) {
    string s = find(g_name, table, id);
    if (!s.empty()) return s;
    if (!strcmp(table, "weapons") && id < 0) return T(id == -2 ? "weapon.random_gold" : "weapon.random");
    return other ? other : "#" + std::to_string(id);
}
SDL_Texture* game_weapon(int64_t id) {
    string n = find(g_pic, "weapons", id);
    return n.empty() ? nullptr : from("WeaponIcon_00", "Wst_" + n, 0, "MsnWpnIcon_00", "Wst_" + n);
}
SDL_Texture* game_gear(int kind, int64_t id) {
    static const char* const tables[] = {"gear_head", "gear_clothes", "gear_shoes"};
    static const char* const heads[] = {"Hed_", "Clt_", "Shs_"};
    if (kind < 0 || kind > 2) return nullptr;
    string n = find(g_pic, tables[kind], id);
    return n.empty() ? nullptr : from("GearIcon_00", heads[kind] + n);
}
SDL_Texture* game_ability(int64_t id) { return id == 255 ? from("SkillIcon_00", "Unknown") : from("SkillIcon_00", find(g_pic, "abilities", id)); }
SDL_Texture* game_sub(int64_t id) { return inked("Wsb_", find(g_pic, "subs", id)); }
SDL_Texture* game_special(int64_t id) { return inked("Wsp_", find(g_pic, "specials", id)); }
SDL_Texture* game_stage(int64_t id) {   // ("Ditch02_Vss": the picture is "Fld_Ditch_Vss")
    string n = find(g_pic, "stages", id);
    size_t u = n.rfind('_');
    if (u == string::npos) return nullptr;
    string base = n.substr(0, u), kind = n.substr(u);
    while (!base.empty() && base.back() >= '0' && base.back() <= '9') base.pop_back();
    return from("StageIcon_01", starts_with(n, "Deli") ? "Fes_Deli_Vss" : "Fld_" + base + kind);   // (Splatfest stages: one picture for all)
}
