// Languages of the launcher and the install wizard: the game's own (the same codes as INKSPLASH_LANG and the website).
// Texts: i18n.txt, and the website's for the pages both have (server/.../site/i18n.txt; a key of the launcher's own file
// wins). Embedded; one line per key, " | " between the fr en de it es nl ru ja columns, the regional languages use their
// base column. The language: ui_lang in launcher.ini, else the system's (SDL_GetPreferredLocales), else
// English; the flag button at the top right changes it.
#include "common.h"
#include "embed.h"
#include "widgets.h"

#include <algorithm>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <utility>

string g_lang = "en-US";

const vector<UiLang>& ui_langs() {
    static const vector<UiLang> v = {
        {"ja", "日本語", "jp", "ja"},
        {"en-US", "English (US)", "us", "en"},
        {"en-GB", "English (UK)", "gb", "en"},
        {"fr", "Français", "fr", "fr"},
        {"fr-CA", "Français (Canada)", "ca", "fr"},
        {"de", "Deutsch", "de", "de"},
        {"it", "Italiano", "it", "it"},
        {"es", "Español (España)", "es", "es"},
        {"es-419", "Español (Latinoamérica)", "mx", "es"},
        {"nl", "Nederlands", "nl", "nl"},
        {"ru", "Русский", "ru", "ru"},
    };
    return v;
}

const UiLang& ui_lang_info(const string& code) {
    for (auto& l : ui_langs())
        if (code == l.code) return l;
    return ui_langs()[1];
}

namespace {
const char* kCols[] = {"fr", "en", "de", "it", "es", "nl", "ru", "ja"};
constexpr int kNCols = 8;
string plain(const string& s) {   // (the website's texts have emoji the launcher's fonts do not: it draws icons)
    string o;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        size_t n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        string g = s.substr(i, n);
        i += n;
        bool pic = n == 4 || (n == 3 && (g >= "\xE2\x98\x80" && g <= "\xE2\x9E\xBF")) || g == "\xEF\xB8\x8F";
        if (!pic) o += g;
        else while (i < s.size() && s[i] == ' ') i++;
    }
    return trim(o);
}
void add_texts(std::map<string, vector<string>>& m, const string& all, bool site) {
    size_t a = 0;
    while (a < all.size()) {
        size_t b = all.find('\n', a);
        if (b == string::npos) b = all.size();
        string line = all.substr(a, b - a);
        a = b + 1;
        if (trim(line).empty() || line[0] == '#') continue;
        vector<string> f;
        for (size_t p = 0;;) {
            size_t q = line.find(" | ", p);
            f.push_back(trim(line.substr(p, q == string::npos ? string::npos : q - p)));
            if (q == string::npos) break;
            p = q + 3;
        }
        if (f.size() != kNCols + 1) {
            lg("texts: bad line %s", line.c_str());
            continue;
        }
        if (site)
            for (auto& x : f) x = plain(x);
        m[f[0]] = vector<string>(f.begin() + 1, f.end());
    }
}
std::map<string, vector<string>>& catalog() {
    static std::map<string, vector<string>> m = [] {   // (made once, whichever thread asks first)
        std::map<string, vector<string>> x;
        add_texts(x, string((const char*)k_site_i18n_txt, k_site_i18n_txt_len), true);
        add_texts(x, string((const char*)k_i18n_txt, k_i18n_txt_len), false);
        return x;
    }();
    return m;
}
int col_of(const char* base) {
    for (int i = 0; i < kNCols; i++)
        if (!strcmp(kCols[i], base)) return i;
    return 1;
}

// a system locale (language, country) -> one of ours ("" when none)
string match_locale(string lang, string country) {
    lang = lower(lang);
    country = lower(country);
    if (lang == "en") return (country.empty() || country == "us" || country == "ca" || country == "ph") ? "en-US" : "en-GB";
    if (lang == "fr") return country == "ca" ? "fr-CA" : "fr";
    if (lang == "es") return (country.empty() || country == "es") ? "es" : "es-419";
    if (lang == "ja" || lang == "de" || lang == "it" || lang == "nl" || lang == "ru") return lang;
    return "";
}
}  // namespace

const char* T(const char* key) {
    auto& m = catalog();
    auto it = m.find(key);
    if (it == m.end()) return key;   // (not a key: a literal, shown as it is)
    const string& s = it->second[col_of(ui_lang_info(g_lang).base)];
    if (!s.empty()) return s.c_str();
    return it->second[1].empty() ? key : it->second[1].c_str();
}

#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
string TF(const char* key, ...) {
    char b[2048];
    va_list a;
    va_start(a, key);
    vsnprintf(b, sizeof b, T(key), a);
    va_end(a);
    size_t n = strlen(b);
    if (n > 2 && b[n - 1] == '.' && b[n - 2] == '.' && b[n - 3] != '.') b[n - 1] = 0;   // ("... le 5 juil." at the end of a sentence)
    return b;
}

string system_lang() {
    int n = 0;
    string out;
    if (SDL_Locale** ls = SDL_GetPreferredLocales(&n)) {
        for (int i = 0; i < n && out.empty() && ls[i]; i++)
            out = match_locale(ls[i]->language ? ls[i]->language : "", ls[i]->country ? ls[i]->country : "");
        SDL_free(ls);
    }
    return out.empty() ? "en-US" : out;
}

// INKSPLASH_UI_LANG: the interface's language for the programs the launcher runs (setup.py, update.py, the extraction tool)
static void export_lang() {
#ifdef _WIN32
    _putenv_s("INKSPLASH_UI_LANG", g_lang.c_str());
#else
    setenv("INKSPLASH_UI_LANG", g_lang.c_str(), 1);
#endif
}

void i18n_init() {
    string l = C.get("ui_lang");
    bool known = false;
    for (auto& x : ui_langs()) known = known || l == x.code;
    g_lang = known ? l : system_lang();
    export_lang();
    lg("language %s%s", g_lang.c_str(), known ? "" : " (system)");
}

void set_ui_lang(const string& code) {
    if (code == g_lang) return;
    g_lang = code;
    export_lang();
    C.set("ui_lang", code);
    C.save();
    lg("language %s", code.c_str());
}

// ---------------------------------------------------------------- flags (drawn, 3:2)
void draw_flag(ImDrawList* dl, ImVec2 p, ImVec2 s, const char* code) {
    auto col = [](uint32_t rgb) { return IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, 255); };
    auto rect = [&](float x0, float y0, float x1, float y1, uint32_t c) {
        dl->AddRectFilled(ImVec2(p.x + s.x * x0, p.y + s.y * y0), ImVec2(p.x + s.x * x1, p.y + s.y * y1), col(c));
    };
    auto vert = [&](uint32_t a, uint32_t b, uint32_t c) { rect(0, 0, 1.f / 3, 1, a); rect(1.f / 3, 0, 2.f / 3, 1, b); rect(2.f / 3, 0, 1, 1, c); };
    auto hor = [&](uint32_t a, uint32_t b, uint32_t c) { rect(0, 0, 1, 1.f / 3, a); rect(0, 1.f / 3, 1, 2.f / 3, b); rect(0, 2.f / 3, 1, 1, c); };
    ImVec2 c(p.x + s.x / 2, p.y + s.y / 2);
    dl->PushClipRect(p, ImVec2(p.x + s.x, p.y + s.y), true);
    string f = code;
    if (f == "jp") {
        rect(0, 0, 1, 1, 0xffffff);
        dl->AddCircleFilled(c, s.y * 0.3f, col(0xbc002d), 24);
    } else if (f == "us") {
        for (int i = 0; i < 13; i++) rect(0, i / 13.f, 1, (i + 1) / 13.f, i % 2 ? 0xffffff : 0xb22234);
        rect(0, 0, 0.4f, 7 / 13.f, 0x3c3b6e);
    } else if (f == "gb") {
        rect(0, 0, 1, 1, 0x012169);
        float t = s.y * 0.2f;
        dl->AddLine(p, ImVec2(p.x + s.x, p.y + s.y), col(0xffffff), t);
        dl->AddLine(ImVec2(p.x + s.x, p.y), ImVec2(p.x, p.y + s.y), col(0xffffff), t);
        dl->AddLine(p, ImVec2(p.x + s.x, p.y + s.y), col(0xc8102e), t * 0.35f);
        dl->AddLine(ImVec2(p.x + s.x, p.y), ImVec2(p.x, p.y + s.y), col(0xc8102e), t * 0.35f);
        rect(0.41f, 0, 0.59f, 1, 0xffffff);
        rect(0, 0.36f, 1, 0.64f, 0xffffff);
        rect(0.45f, 0, 0.55f, 1, 0xc8102e);
        rect(0, 0.42f, 1, 0.58f, 0xc8102e);
    } else if (f == "fr") {
        vert(0x0055a4, 0xffffff, 0xef4135);
    } else if (f == "ca") {
        rect(0, 0, 1, 1, 0xffffff);
        rect(0, 0, 0.25f, 1, 0xd52b1e);
        rect(0.75f, 0, 1, 1, 0xd52b1e);
        // the leaf, simplified: a diamond with two side lobes and a stem
        float u = s.y * 0.11f;
        ImU32 r = col(0xd52b1e);
        dl->AddQuadFilled(ImVec2(c.x, c.y - 3.2f * u), ImVec2(c.x + 1.6f * u, c.y), ImVec2(c.x, c.y + 2.2f * u), ImVec2(c.x - 1.6f * u, c.y), r);
        dl->AddTriangleFilled(ImVec2(c.x - 3 * u, c.y - 1.4f * u), ImVec2(c.x, c.y - 0.4f * u), ImVec2(c.x - 0.6f * u, c.y + 1.6f * u), r);
        dl->AddTriangleFilled(ImVec2(c.x + 3 * u, c.y - 1.4f * u), ImVec2(c.x + 0.6f * u, c.y + 1.6f * u), ImVec2(c.x, c.y - 0.4f * u), r);
        dl->AddRectFilled(ImVec2(c.x - 0.25f * u, c.y + 1.5f * u), ImVec2(c.x + 0.25f * u, c.y + 3.4f * u), r);
    } else if (f == "de") {
        hor(0x000000, 0xdd0000, 0xffce00);
    } else if (f == "it") {
        vert(0x009246, 0xffffff, 0xce2b37);
    } else if (f == "es") {
        rect(0, 0, 1, 1, 0xaa151b);
        rect(0, 0.25f, 1, 0.75f, 0xf1bf00);
    } else if (f == "mx") {
        vert(0x006847, 0xffffff, 0xce1126);
        dl->AddCircleFilled(c, s.y * 0.12f, col(0x8c5a2b), 16);
    } else if (f == "nl") {
        hor(0xae1c28, 0xffffff, 0x21468b);
    } else if (f == "ru") {
        hor(0xffffff, 0x0039a6, 0xd52b1e);
    }
    dl->PopClipRect();
    dl->AddRect(p, ImVec2(p.x + s.x, p.y + s.y), IM_COL32(255, 255, 255, 60), s.y * 0.12f, 1.f, 0);
}

// the language button: the current flag (and name when wide), a menu of the others; true when the language changed
bool lang_button(bool with_name, float width) {
    bool changed = false;
    ImGui::PushID("lang");
    ImVec2 fs(px(27), px(18)), p = ImGui::GetCursorScreenPos();
    float h = px(40), w = with_name ? (width > 0 ? width : ImGui::GetContentRegionAvail().x) : px(56);
    ImVec2 e(p.x + w, p.y + h);
    if (ImGui::InvisibleButton("##b", ImVec2(w, h), ImGuiButtonFlags_EnableNav) || std::exchange(g_shot_lang_menu, false)) ImGui::OpenPopup("menu");
    bool open = ImGui::IsPopupOpen("menu");
    float v = anim::to(ImGui::GetItemID(), ImGui::IsItemHovered() || open ? 1.f : 0.f);
    tip(T("lang.title"));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const UiLang& cur = ui_lang_info(g_lang);
    dl->AddRectFilled(p, e, U(ImVec4(1, 1, 1, 0.07f + 0.05f * v)), px(12));
    dl->AddRect(p, e, U(mix(ImVec4(1, 1, 1, 0.09f), alpha(theme().a, 0.8f), open ? 1.f : 0.25f * v)), px(12), px(1.2f), 0);
    draw_flag(dl, ImVec2(p.x + px(14), p.y + (h - fs.y) / 2), fs, cur.flag);
    if (with_name) {
        text_at(dl, ImVec2(p.x + px(52), p.y + (h - ImGui::GetFontSize()) / 2), U(COL_TEXT), cur.name);
        icon_at(dl, ImVec2(e.x - px(20), p.y + h / 2), 17, U(COL_DIM), ICO_CARET_DOWN, false);
    }
    bool below = p.y < ImGui::GetIO().DisplaySize.y / 2;   // (where there is room)
    ImGui::SetNextWindowPos(ImVec2(with_name ? p.x : e.x, below ? e.y + px(6) : p.y - px(6)), ImGuiCond_Always, ImVec2(with_name ? 0.f : 1.f, below ? 0.f : 1.f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(px(500), below ? ImGui::GetIO().DisplaySize.y - e.y - px(20) : p.y - px(20)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(7), px(7)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, px(2)));
    if (ImGui::BeginPopup("menu")) {
        float rw = std::max(with_name ? w - px(14) : 0.f, px(276)), rh = px(36);
        for (auto& l : ui_langs()) {
            bool sel = g_lang == l.code;
            ImVec2 q = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton(l.code, ImVec2(rw, rh), ImGuiButtonFlags_EnableNav)) {
                set_ui_lang(l.code);
                changed = true;
                ImGui::CloseCurrentPopup();
            }
            ImDrawList* pd = ImGui::GetWindowDrawList();
            if (ImGui::IsItemHovered() || ImGui::IsItemFocused()) pd->AddRectFilled(q, ImVec2(q.x + rw, q.y + rh), U(ImVec4(1, 1, 1, 0.10f)), px(9));
            draw_flag(pd, ImVec2(q.x + px(8), q.y + (rh - fs.y) / 2), fs, l.flag);
            text_at(pd, ImVec2(q.x + px(46), q.y + (rh - ImGui::GetFontSize()) / 2), U(sel ? theme().a : COL_TEXT), l.name);
            if (sel) icon_at(pd, ImVec2(q.x + rw - px(16), q.y + rh / 2), 17, U(theme().a), ICO_CHECK, false);
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
    ImGui::PopID();
    return changed;
}
