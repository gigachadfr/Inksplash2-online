// Performance figures of the games played, for the players who say yes (asked once, nothing chosen beforehand): graphics card,
// settings, frame rate, stalls, crash. They carry a random number of this install and nothing about the account; the page shows
// exactly what left and can erase it. And the diagnostics page: this PC, the connection, a report for the people who help.
#include "shell.h"

#include <algorithm>
#include <random>

namespace {
string last_file() { return state("telemetry-last.json"); }
string install_id() {
    string id = C.get("telemetry_id");
    if (id.size() == 32) return id;
    std::random_device rd;
    id.clear();
    char b[9];
    for (int i = 0; i < 4; i++) snprintf(b, sizeof b, "%08x", (unsigned)rd()), id += b;
    C.set("telemetry_id", id);
    return id;
}
string os_name() {
    if (plat::is_windows()) return "Windows";
    string t = read_file("/etc/os-release", 8192);
    return t.find("ID=steamos") != string::npos ? "SteamOS" : "Linux";
}
string pretty(const string& json) {   // one figure per line
    string o;
    int depth = 0;
    bool str = false;
    for (size_t i = 0; i < json.size(); i++) {
        char c = json[i];
        if (c == '"' && (!i || json[i - 1] != '\\')) str = !str;
        if (!str && (c == '{' || c == '}')) {
            depth += c == '{' ? 1 : -1;
            if (c == '{' && depth > 1) o += "\n" + string((size_t)depth * 3 - 3, ' ');
            else if (c == '{') continue;
            continue;
        }
        if (!str && c == ',') { o += "\n" + string((size_t)std::max(0, depth - 1) * 3, ' '); continue; }
        if (c == '"') continue;
        o += c;
        if (!str && c == ':') o += ' ';
    }
    return o;
}
void choose(bool yes) {
    C.set("telemetry", yes ? "1" : "0");
    if (yes) install_id();
}
}  // namespace

// (game thread, once the game's log is complete)
void telemetry_after_game() {
    if (C.get("telemetry") != "1" || g_shot_page >= 0) return;
    string py = ipath(I.python), sum = ipath(I.game) + "/logsum.py", st = state(""), out;
    std::error_code ec;
    if (!fs::exists(u8path(sum), ec) || !fs::exists(u8path(py), ec)) return;
    plat::run({py, "-I", sum, "-json", st + "/splat2.log", st + "/splat2.more.prev.log", st + "/splat2.more.log"}, {}, "", [&](const string& l) { if (starts_with(l, "{")) out = l; });
    if (out.size() < 10 || json_parse(out)["seconds"].i() < 60) return;
    plat::on_main([out] {
        string set;
        for (const char* k : {"INKSPLASH_RES_SCALE", "INKSPLASH_UPSCALE", "INKSPLASH_SHARPEN", "INKSPLASH_FULLSCREEN", "INKSPLASH_REDRAW", "INKSPLASH_POTATO", "INKSPLASH_KBM"})
            set += string(set.empty() ? "" : ",") + json_quote(lower(string(k + 10))) + ":" + json_quote(setting_get(k));
        string b = "{\"id\":" + json_quote(install_id()) + ",\"os\":" + json_quote(os_name()) + ",\"ram_gb\":" + std::to_string((plat::ram_bytes() + (1ull << 29)) >> 30) + ",\"cores\":" + std::to_string(SDL_GetNumLogicalCPUCores()) +
                   ",\"built\":" + json_quote(I.built) + ",\"settings\":{" + set + "}," + out.substr(1);
        write_file(last_file(), b + "\n");
        net::call("POST", "/api/telemetry", b, [](const net::Res& r) { lg("performance figures: %d", r.status); });
    });
}
void telemetry_ask() {   // once; the same weight for both answers
    if (!C.get("telemetry").empty() || (g_shot_page >= 0 && g_shot_menu != "perf") || I.server.empty() || G.running || G.starting) return;
    if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) && !ImGui::IsPopupOpen("##perf")) return;   // (one question at a time)
    static double first = 0;
    if (first == 0) first = anim::now();
    if (anim::now() - first < 2 && g_shot_page < 0) { anim::wake(0.3f); return; }   // (the window is seen first)
    if (!ImGui::IsPopupOpen("##perf")) ImGui::OpenPopup("##perf");
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), 0, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(px(600), io.DisplaySize.x - px(40)), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(28), px(24)));
    if (ImGui::BeginPopupModal("##perf", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        { Font f(T_H2); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(T("tele.ask")); ImGui::PopTextWrapPos(); }
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(T("tele.what"));
        ImGui::PopTextWrapPos();
        gap(4);
        label_dim(T("tele.not"));
        gap(10);
        float w = (ImGui::GetContentRegionAvail().x - px(12)) / 2;
        int a = 0;
        if (btn(T("tele.no"), ICO_X, B_SOFT, ImVec2(w, 0))) a = 2;
        ImGui::SameLine(0, px(12));
        if (btn(T("tele.yes"), ICO_CHECK, B_SOFT, ImVec2(w, 0))) a = 1;
        if (a) {
            choose(a == 1);
            ImGui::CloseCurrentPopup();
        }
        gap(2);
        label_dim(T("tele.later"), T_TINY);
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}
void telemetry_page() {
    set_card("p0", "crash.title", COL_PINK);
    label_dim(T("crash.what"));
    gap(4);
    int how = C.get("crash_send") == "auto", now = how;
    segmented("crash", {T("crash.ask_me"), T("crash.auto")}, &how);
    if (how != now) C.set("crash_send", how ? "auto" : "");
    card_end();
    set_card("p1", "tele.title", theme().a);
    label_dim(T("tele.what"));
    label_dim(T("tele.not"));
    gap(4);
    string v = C.get("telemetry");
    int sel = v == "1" ? 0 : v == "0" ? 1 : -1, was = sel;
    vector<string> yn = {T("tele.yes"), T("tele.no")};
    if (sel < 0) {   // (not answered yet: nothing is chosen)
        if (btn(yn[0].c_str(), ICO_CHECK)) sel = 0;
        ImGui::SameLine();
        if (btn(yn[1].c_str(), ICO_X)) sel = 1;
    } else segmented("yn", yn, &sel);
    if (sel != was) choose(sel == 0);
    card_end();
    set_card("p2", "tele.sent", COL_PURPLE);
    static string last;
    static double at = -100;
    if (anim::now() - at > 3) at = anim::now(), last = trim(read_file(last_file(), 1 << 16));
    if (last.empty()) label_dim(T("tele.none"));
    else {
        label_dim(T("tele.last"));
        static string shown, text;
        if (shown != last) shown = last, text = pretty(last);
        Font f(T_SMALL);
        ImVec2 ts = ImGui::CalcTextSize(text.c_str()), p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + ts.y + px(24)), U(ImVec4(0.05f, 0.03f, 0.09f, 0.55f)), px(14));
        text_at(dl, ImVec2(p.x + px(16), p.y + px(12)), U(COL_TEXT, 0.9f), text);
        ImGui::Dummy(ImVec2(w, ts.y + px(24)));
    }
    gap(4);
    string id = C.get("telemetry_id");
    ImGui::BeginDisabled(id.empty() || !net::available());
    if (btn(T("tele.erase"), ICO_TRASH, B_GHOST))
        confirm(T("tele.confirm_erase"), [id] {
            net::call("DELETE", "/api/telemetry", "{\"id\":" + json_quote(id) + "}", [](const net::Res& r) {
                if (r.status == 200) {
                    std::error_code ec;
                    fs::remove(u8path(last_file()), ec);
                    C.set("telemetry_id", "");   // (another number from now on)
                    at = -100;
                }
                toast(r.status == 200 ? TK_OK : TK_BAD, T(r.status == 200 ? "tele.erased" : "err.server"));
            });
        });
    ImGui::EndDisabled();
    card_end();
}

// ---------------------------------------------------------------- diagnostics
namespace {
struct Fact { const char* label; string v; int ok; };   // ok: 0 nothing to say, 1 fine, 2 to look at
vector<Fact> g_facts;
double g_facts_at = -100;
void facts_card(const char* id, const char* title, const ImVec4& c, const vector<Fact>& l) {
    set_card(id, title, c);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (auto& f : l) {
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x, lw = std::min(px(210), w * 0.42f);
        { Font q(T_SMALL); text_at(dl, ImVec2(p.x, p.y + px(4)), U(COL_DIM), elide(T(f.label), lw - px(10))); }
        float x = p.x + lw;
        if (f.ok) icon_at(dl, ImVec2(x + px(9), p.y + px(14)), 19, U(f.ok == 1 ? COL_OK : COL_WARN), f.ok == 1 ? ICO_CHECK_CIRCLE : ICO_WARNING_CIRCLE), x += px(26);
        { Font q(F_bold, 17); string v = f.v.empty() ? "?" : f.v; text_at(dl, ImVec2(x, p.y + px(4)), U(COL_TEXT), elide(v, p.x + w - x)); if (ImGui::CalcTextSize(v.c_str()).x > p.x + w - x) { ImGui::SetCursorScreenPos(p); ImGui::Dummy(ImVec2(w, px(28))); tip(v.c_str()); ImGui::SetCursorScreenPos(p); } }
        ImGui::Dummy(ImVec2(w, px(30)));
    }
    card_end();
}
}  // namespace
void diagnostics_page() {
    static vector<Fact> pc, link, inst;
    if (anim::now() - g_facts_at > 3 || page_opened()) {
        g_facts_at = anim::now();
        pc.clear(), link.clear(), inst.clear();
        string gpu = gpu_name(), drv = log_value("[vk] driver ");
        if (size_t c = drv.find(" ("); c != string::npos) drv = drv.substr(0, c);
        pc.push_back({"diag.gpu", gpu.empty() ? T("diag.after_game") : gpu, 0});
        if (!drv.empty()) pc.push_back({"diag.driver", drv, 0});
        uint64_t ram = plat::ram_bytes() >> 20;
        pc.push_back({"diag.ram", human((double)(ram << 20)), ram > 7000 ? 1 : 2});
        pc.push_back({"diag.cpu", TF("diag.cores", SDL_GetNumLogicalCPUCores()), 0});
        pc.push_back({"diag.system", os_name(), 0});
        if (const SDL_DisplayMode* m = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(g_win)))
            pc.push_back({"diag.screen", std::to_string((int)((float)m->w * m->pixel_density)) + " × " + std::to_string((int)((float)m->h * m->pixel_density)) + ", " + fmt_dec(m->refresh_rate, 0) + " Hz", 0});
        int n = 0;
        string pads;
        SDL_JoystickID* ids = SDL_GetGamepads(&n);
        for (int i = 0; i < n; i++) pads += (i ? ", " : "") + string(SDL_GetGamepadNameForID(ids[i]) ? SDL_GetGamepadNameForID(ids[i]) : "?");
        SDL_free(ids);
        pc.push_back({"diag.pad", n ? pads : T("diag.no_pad"), n ? 1 : 0});
        link.push_back({"diag.server", T(I.server.empty() ? "diag.no_server" : net::online() ? "home.server_online" : "srv.off"), net::online() ? 1 : 2});
        link.push_back({"diag.account", T(account().in ? "diag.signed_in" : "home.not_signed_in"), account().in ? 1 : 2});
        link.push_back({"cloud.title", cloud_text(), cloud_state() == CL_OK ? 1 : cloud_state() == CL_CONFLICT || cloud_state() == CL_ERROR ? 2 : 0});
        std::error_code ec;
        bool exe = fs::exists(u8path(ipath(I.exe)), ec), data = fs::exists(u8path(ipath(I.game) + "/data/romfs"), ec);
        inst.push_back({"diag.game", T(exe ? "diag.ready" : "diag.missing"), exe ? 1 : 2});
        inst.push_back({"diag.files", T(data ? "diag.ready" : "diag.missing"), data ? 1 : 2});
        inst.push_back({"diag.built", I.built, 0});
        inst.push_back({"diag.launcher", kVersion, 0});
        uint64_t fr = plat::free_bytes(I.dir);
        inst.push_back({"diag.disk", human((double)fr), fr > (10ull << 30) ? 1 : 2});
    }
    facts_card("d1", "diag.pc", theme().a, pc);
    facts_card("d2", "diag.link", COL_CYAN, link);
    facts_card("d3", "sec.install", COL_PURPLE, inst);
    set_card("d4", "diag.help", COL_PINK);
    label_dim(T("diag.help_h"));
    gap(2);
    ImGui::BeginDisabled(!report_can() || G.running || G.report == REPORT_SENDING);
    if (btn(T("home.send_report"), ICO_PAPER_PLANE_TILT, B_INK)) send_report(false);
    ImGui::EndDisabled();
    if (!account().in) tip(T("home.not_signed_in"));
    flow(T("diag.copy"));
    if (btn(T("diag.copy"), ICO_COPY)) {
        string t = "Inksplash2\n";
        for (auto* l : {&pc, &link, &inst})
            for (auto& f : *l) t += string(T(f.label)) + ": " + (f.v.empty() ? "?" : f.v) + "\n";
        copy_text(t);
    }
    flow(T("tools.logs"));
    if (btn(T("tools.logs"), ICO_FOLDER_OPEN, B_GHOST)) plat::open_path(state(""));
    card_end();
}
