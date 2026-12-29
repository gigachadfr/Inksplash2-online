// The questions, one at a time: send the report of a crash (after each one), accept keyboard and mouse opponents (a controller player, once),
// and the game's shaders, when the game is started without them. First start of all: keyboard and mouse on when no controller is there.
// launcher.ini "crash_send" auto: reports leave without a question; "cross_asked" 1: answered (or chosen elsewhere); "prep_ask" 0: never ask
// about the shaders again.
#include "shell.h"

#include <algorithm>

namespace {
int g_ask_shaders = -1;   // the game waits for the answer: 1 online, 0 offline
bool g_first = false;     // the first start of all on this PC
bool g_ask_crash = false;

// a window with a question; false while it is closed. After it: ImGui::EndPopup() when true, and PopStyleVar() always
bool ask_window(const char* id, const char* title, const char* text) {
    if (!ImGui::IsPopupOpen(id)) ImGui::OpenPopup(id);
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), 0, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(px(600), io.DisplaySize.x - px(40)), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(28), px(24)));
    if (!ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) return false;
    { Font f(T_H2); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(title); ImGui::PopTextWrapPos(); }
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    return true;
}
bool other_window(const char* id) { return ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) && !ImGui::IsPopupOpen(id); }

void ask_crash() {
    static const char* const id = "##askcrash";
    static double shown = 0;
    bool shot = g_shot_menu == "crash";
    if ((!g_ask_crash && !shot) || other_window(id)) return;
    if (!ImGui::IsPopupOpen(id)) shown = anim::now();
    if (ask_window(id, T("crash.head"), T(report_can() ? "crash.what" : "crash.signed_out"))) {
        gap(10);
        // the player was hitting buttons when the game stopped: what comes in the first second is not an answer
        bool ready = anim::now() - shown > 1.2;
        if (!ready) anim::wake(0.3f);
        int a = 0;
        float w = ImGui::GetContentRegionAvail().x, half = (w - px(12)) / 2;
        if (report_can()) {
            if (btn(T("home.send_report"), ICO_PAPER_PLANE_TILT, B_INK, ImVec2(half, 0))) a = 1;
            ImGui::SameLine(0, px(12));
            if (btn(T("crash.no"), ICO_X, B_SOFT, ImVec2(half, 0))) a = 2;
            gap(2);
            if (btn(T("crash.always"), ICO_CHECK, B_SOFT, ImVec2(w, 0))) a = 3;
        } else {
            if (btn(T("home.open_folder"), ICO_FOLDER_OPEN, B_SOFT, ImVec2(half, 0)) && ready) plat::open_path(state(""));
            ImGui::SameLine(0, px(12));
            if (btn(T("c.close"), nullptr, B_SOFT, ImVec2(half, 0))) a = 2;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) a = 4;   // (later: the Play page keeps the choice)
        if (G.running || G.starting) a = 4, ready = true;  // (started again from the icon next to the clock)
        if (a && ready) {
            g_ask_crash = false;
            ImGui::CloseCurrentPopup();
            if (a == 3) C.set("crash_send", "auto");
            if (a == 1 || a == 3) send_report(true);
            if (a == 2) G.ended = false;
        }
        gap(2);
        if (report_can()) label_dim(T("crash.later"), T_TINY);
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

void ask_cross() {
    static const char* const id = "##askcross";
    bool shot = g_shot_menu == "cross";
    if (!shot) {
        if (g_shot_page >= 0 || C.on("cross_asked") || !account().in || G.running || G.starting || setting_get("INKSPLASH_KBM") == "1" || other_window(id)) return;
        const net::Res& r = net::get("/api/app/cross", 120);
        if (!r.have()) return;   // (asked once the server answers)
        if (r.j["mode"].str("auto") != "auto") {   // (chosen already, here or on the site)
            C.set("cross_asked", "1");
            return;
        }
    }
    if (ask_window(id, T("ask.cross"), T("ask.cross_h"))) {
        gap(10);
        float w = (ImGui::GetContentRegionAvail().x - px(12)) / 2;
        const char* mode = nullptr;
        if (btn(T("ask.cross_no"), ICO_GAME_CONTROLLER, B_SOFT, ImVec2(w, 0))) mode = "off";
        ImGui::SameLine(0, px(12));
        if (btn(T("ask.cross_yes"), ICO_CHECK, B_SOFT, ImVec2(w, 0))) mode = "on";
        if (mode) {
            net::call("POST", "/api/app/cross", string("{\"mode\":\"") + mode + "\"}", [](const net::Res& a) {
                net::refresh("/api/app/cross");
                if (a.status == 200) toast(TK_OK, T("cross.saved"));
                else C.set("cross_asked", ""), toast(TK_BAD, a.error.empty() ? T("err.server") : a.error);
            });
            C.set("cross_asked", "1");
            ImGui::CloseCurrentPopup();
        }
        gap(2);
        label_dim(T("ask.cross_later"), T_TINY);
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

void ask_shaders() {
    static const char* const id = "##askprep";
    bool shot = g_shot_menu == "shaders";
    if ((g_ask_shaders < 0 && !shot) || other_window(id)) return;
    if (ask_window(id, T("ask.prep"), T("ask.prep_h"))) {
        gap(10);
        int a = 0;
        float w = ImGui::GetContentRegionAvail().x;
        if (btn(T("ask.prep_now"), ICO_LIGHTNING, B_INK, ImVec2(w, 0))) a = 1;
        gap(2);
        if (btn(T("ask.prep_play"), ICO_PLAY, B_SOFT, ImVec2(w, 0))) a = 2;
        gap(2);
        if (btn(T("ask.prep_never"), nullptr, B_GHOST, ImVec2(w, 0))) a = 3;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) a = 4;
        if (a) {
            int online = g_ask_shaders;
            g_ask_shaders = -1;
            ImGui::CloseCurrentPopup();
            if (a == 1) prep_start();
            if (a == 3) C.set("prep_ask", "0");
            if ((a == 2 || a == 3) && online >= 0) game_start(online);
        }
        label_dim(T("ask.prep_later"), T_TINY);
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

void first_input() {   // no controller at the very first start: keyboard and mouse too
    static double at = 0;
    if (!g_first) return;
    if (at == 0) at = anim::now();
    if (anim::now() - at < 2.5) { anim::wake(0.3f); return; }   // (the system needs a moment to name what is plugged in)
    g_first = false;
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    SDL_free(ids);
    if (n > 0 || !C.get("INKSPLASH_KBM").empty()) return;
    setting_set("INKSPLASH_KBM", "1");
    toast(TK_INFO, T("ask.no_pad"));
}
}  // namespace

void questions_init() { g_first = C.get("hello").empty() && C.get("INKSPLASH_KBM").empty() && g_shot_page < 0; }
void questions_frame() {
    first_input();
    ask_crash();
    ask_shaders();
    ask_cross();
}
bool report_can() { return account().in && !I.server.empty(); }
void crash_seen() {
    if (C.get("crash_send") == "auto" && report_can()) {
        show_window();
        send_report(true);
        return;
    }
    g_ask_crash = true;
    window_to_front();
}
void report_done(bool ok) { toast(ok ? TK_OK : TK_BAD, T(ok ? "game.report_ok" : "game.report_fail")); }
bool play_asks() { return g_ask_shaders >= 0; }
void play_game(bool online) {   // the Play button: the game, after the question about its shaders when they are not ready
    if (prep_missing() && C.get("prep_ask") != "0") g_ask_shaders = online ? 1 : 0;
    else game_start(online);
}
