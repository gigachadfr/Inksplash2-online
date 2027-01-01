// Inksplash2 launcher: window and loop; install wizard or launcher depending on install.json next to the program.
//   Inksplash2 [--wizard] [--dir INSTALL_DIR] [--lang CODE] [--version]
//   tests: --shot out.png [--page N] [--tab NAME] [--id N] [--size WxH] [--frames N] [--every N: out-0001.png...] [--lang-menu]
//   Inksplash2 [--dir INSTALL_DIR] --move DIR   (no window)
//   Inksplash2 --install DIR [--base GAME --update UPDATE --dlc DLC... --keys prod.keys]   (no window)
#include "common.h"
#include "embed.h"
#include "widgets.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#ifndef INKSPLASH_LAUNCHER_VERSION
#define INKSPLASH_LAUNCHER_VERSION "dev"
#endif
const char* kVersion = INKSPLASH_LAUNCHER_VERSION;
#ifdef INKSPLASH_DEV_BUILD
const bool kDevBuild = true;
#else
const bool kDevBuild = false;
#endif
int g_shot_page = -1;
bool g_shot_lang_menu = false;
uint64_t g_shot_id = 0;
string g_shot_tab, g_shot_menu;

static void save_png(const string& path) {
    SDL_Surface* s = SDL_RenderReadPixels(g_ren, nullptr);
    if (!s) return;
    if (SDL_Surface* c = SDL_ConvertSurface(s, SDL_PIXELFORMAT_ABGR8888)) {
        stbi_write_png(path.c_str(), c->w, c->h, 4, c->pixels, c->pitch);
        SDL_DestroySurface(c);
    }
    SDL_DestroySurface(s);
}

#ifdef IMGUI_ENABLE_TEST_ENGINE
// (development builds) Two elements of a page with the same identifier: ImGui only tells when the mouse is on one of them, in a red box.
// Here every element drawn is checked, and the log names both ("[id-conflict]").
#include "imgui_internal.h"
#include <unordered_map>
#include <unordered_set>
void ImGuiTestEngineHook_ItemAdd(ImGuiContext* ctx, ImGuiID id, const ImRect& bb, const ImGuiLastItemData* item) {
    static std::unordered_map<ImGuiID, ImRect> seen;
    static std::unordered_set<ImGuiID> told;
    static int at = -1;
    if (at != ctx->FrameCount) at = ctx->FrameCount, seen.clear();
    if (!id || (item && (item->ItemFlags & ImGuiItemFlags_AllowDuplicateId))) return;
    auto r = seen.emplace(id, bb);
    if (r.second) return;
    const ImRect& o = r.first->second;
    if (o.Min == bb.Min && o.Max == bb.Max) return;   // (ImGui's own text field of several lines registers itself twice, on the same spot)
    if (!told.insert(id).second) return;
    fprintf(stderr, "[id-conflict] %08x in %s: %.0f,%.0f %.0fx%.0f and %.0f,%.0f %.0fx%.0f\n", id, ctx->CurrentWindow ? ctx->CurrentWindow->Name : "?",
            o.Min.x, o.Min.y, o.GetWidth(), o.GetHeight(), bb.Min.x, bb.Min.y, bb.GetWidth(), bb.GetHeight());
}
void ImGuiTestEngineHook_ItemInfo(ImGuiContext*, ImGuiID, const char*, ImGuiItemStatusFlags) {}
void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}
const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) { return nullptr; }
#endif

#ifdef INKSPLASH_DEV_BUILD
// --script FILE (development builds only): plays clicks and keys in a real launcher, for the tests. One order a line:
// pick ID FILE|FILE (the answer of a file dialog) | wait MS | click X Y | move X Y | scroll DY | text T | key NAME | shot FILE.png | go PAGE [ID [TAB]] | size W H | close | quit
static vector<string> g_script;
static size_t g_script_at = 0;
static Uint64 g_script_next = 0;
static string g_script_shot;
static float g_script_x, g_script_y;
static int g_script_up = 0;
static void script_mouse(bool down) {
    SDL_Event e{};
    e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.windowID = SDL_GetWindowID(g_win);
    e.button.button = SDL_BUTTON_LEFT;
    e.button.down = down;
    e.button.clicks = 1;
    e.button.x = g_script_x, e.button.y = g_script_y;
    SDL_PushEvent(&e);
}
void pick_answer(const string& id, const vector<string>& files);   // (ui.cpp)
static void script_step() {
    if (g_script.empty() || SDL_GetTicks() < g_script_next || !g_script_shot.empty()) return;
    anim::wake(0.2f);
    if (g_script_up == 2) { script_mouse(true); g_script_up = 1; g_script_next = SDL_GetTicks() + 60; return; }
    if (g_script_up == 1) { script_mouse(false); g_script_up = 0; g_script_next = SDL_GetTicks() + 250; return; }
    if (g_script_at >= g_script.size()) return;
    string l = g_script[g_script_at++], c = l.substr(0, l.find(' ')), a = l.size() > c.size() ? l.substr(c.size() + 1) : "";
    g_script_next = SDL_GetTicks() + 30;
    SDL_Event e{};
    if (c == "pick") {
        size_t at = a.find(' ');
        vector<string> files;
        for (string r = at == string::npos ? "" : a.substr(at + 1); !r.empty();) {
            size_t b = r.find('|');
            files.push_back(r.substr(0, b));
            r = b == string::npos ? "" : r.substr(b + 1);
        }
        pick_answer(a.substr(0, at), files);
    } else if (c == "wait") g_script_next = SDL_GetTicks() + (Uint64)atoi(a.c_str());
    else if (c == "click" || c == "move") {
        sscanf(a.c_str(), "%f %f", &g_script_x, &g_script_y);
        e.type = SDL_EVENT_MOUSE_MOTION;
        e.motion.windowID = SDL_GetWindowID(g_win);
        e.motion.x = g_script_x, e.motion.y = g_script_y;
        SDL_PushEvent(&e);
#ifdef _WIN32
        SDL_WarpMouseInWindow(g_win, g_script_x, g_script_y);   // (there the interface follows the real pointer)
#endif
        g_script_up = c == "click" ? 2 : 0;
        g_script_next = SDL_GetTicks() + 80;
    } else if (c == "scroll") {
        e.type = SDL_EVENT_MOUSE_WHEEL;
        e.wheel.windowID = SDL_GetWindowID(g_win);
        e.wheel.y = (float)atof(a.c_str());
        SDL_PushEvent(&e);
    } else if (c == "text") {
        static string keep;
        keep = a;
        e.type = SDL_EVENT_TEXT_INPUT;
        e.text.windowID = SDL_GetWindowID(g_win);
        e.text.text = keep.c_str();
        SDL_PushEvent(&e);
    } else if (c == "key") {
        for (bool down : {true, false}) {
            e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
            e.key.windowID = SDL_GetWindowID(g_win);
            e.key.key = SDL_GetKeyFromName(a.c_str());
            e.key.scancode = SDL_GetScancodeFromName(a.c_str());
            e.key.down = down;
            SDL_PushEvent(&e);
        }
    } else if (c == "go") {
        int p = 0;
        unsigned long long id = 0;
        char tab[64] = "";
        sscanf(a.c_str(), "%d %llu %63s", &p, &id, tab);
        launcher_go(p, id, tab);
    } else if (c == "drop") {   // (a file put on the window)
        static string keep;
        keep = a;
        e.type = SDL_EVENT_DROP_FILE;
        e.drop.windowID = SDL_GetWindowID(g_win);
        e.drop.data = keep.c_str();
        SDL_PushEvent(&e);
    } else if (c == "size") {
        int w = 1280, h = 800;
        sscanf(a.c_str(), "%d %d", &w, &h);
        SDL_SetWindowSize(g_win, w, h);
    } else if (c == "shot") g_script_shot = a;
    else if (c == "close") {
        e.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
        e.window.windowID = SDL_GetWindowID(g_win);
        SDL_PushEvent(&e);
    } else if (c == "quit") {
        e.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&e);
    }
}
#endif

static void set_window_icon() {
    int w, h, n;
    unsigned char* px = stbi_load_from_memory(k_icon_png, (int)k_icon_png_len, &w, &h, &n, 4);
    if (!px) return;
    if (SDL_Surface* s = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_ABGR8888, px, w * 4)) {
        SDL_SetWindowIcon(g_win, s);
        SDL_DestroySurface(s);
    }
    stbi_image_free(px);
}

int main(int argc, char** argv) {
    string shot, dir;
    int shot_frames = 45, shot_every = 0, shot_w = 1200, shot_h = 760;
    bool force_wizard = false;
    string setenv_lang;   // --lang CODE (tests: the screenshots of each language)
    for (int i = 1; i < argc; i++) {
        string a = argv[i];
        if (a == "--shot" && i + 1 < argc) shot = argv[++i];
        else if (a == "--page" && i + 1 < argc) g_shot_page = atoi(argv[++i]);
        else if (a == "--frames" && i + 1 < argc) shot_frames = atoi(argv[++i]);
        else if (a == "--every" && i + 1 < argc) shot_every = atoi(argv[++i]);
        else if (a == "--tab" && i + 1 < argc) g_shot_tab = argv[++i];
        else if (a == "--menu" && i + 1 < argc) g_shot_menu = argv[++i];   // (a test picture with a menu or a question open)
        else if (a == "--id" && i + 1 < argc) g_shot_id = strtoull(argv[++i], nullptr, 10);
        else if (a == "--size" && i + 1 < argc) sscanf(argv[++i], "%dx%d", &shot_w, &shot_h);
        else if (a == "--dir" && i + 1 < argc) dir = argv[++i];
        else if (a == "--wizard") force_wizard = true;
        else if (a == "--lang" && i + 1 < argc) setenv_lang = argv[++i];
        else if (a == "--lang-menu") g_shot_lang_menu = true;
        else if (a == "--open" && i + 1 < argc) g_open_file = argv[++i];   // (a .inkshaders file: the file association)
        else if (a.size() > 11 && a.compare(a.size() - 11, 11, ".inkshaders") == 0) g_open_file = a;   // (dropped on the exe)
#ifdef INKSPLASH_DEV_BUILD
        else if (a == "--script" && i + 1 < argc) {
            std::ifstream f(argv[++i]);
            for (string l; std::getline(f, l);)
                if (!l.empty() && l[0] != '#') g_script.push_back(l);
        }
#endif
        else if (a == "--version") {
            printf("%s\n", kVersion);
            return 0;
        }
    }
    C.load(state("launcher.ini"));   // (ui_lang, and the launcher's settings)
    i18n_init();
    if (!setenv_lang.empty()) g_lang = setenv_lang;   // (tests only: not exported, not saved)
    for (int i = 1; i < argc; i++)
        if (string(argv[i]) == "--install") return wizard_headless(vector<string>(argv + 1, argv + argc));
    if (dir.empty()) dir = plat::exe_dir();
    for (int i = 1; i < argc; i++)
        if (string(argv[i]) == "--add-dlc") {   // --add-dlc --keys prod.keys FILE.nsp...: the DLC into this install, no window
            vector<string> files;
            string keys;
            for (int k = i + 1; k < argc; k++) {
                string v = argv[k];
                if ((v == "--dir" || v == "--lang") && k + 1 < argc) k++;
                else if (v == "--keys" && k + 1 < argc) keys = argv[++k];
                else files.push_back(v);
            }
            if (!load_install(dir)) { fprintf(stderr, "no install.json in %s\n", dir.c_str()); return 1; }
            if (files.empty() || keys.empty()) { fprintf(stderr, "usage: --add-dlc --keys prod.keys FILE.nsp...\n"); return 2; }
            return dlc_cli(files, keys);
        }
    for (int i = 1; i + 1 < argc; i++)   // --import-shaders FOLDER: an older install's shader cache into this one's, no window
        if (string(argv[i]) == "--import-shaders") {
            if (!load_install(dir)) { fprintf(stderr, "no install.json in %s\n", dir.c_str()); return 1; }
            printf("%s\n", import_shader_cache(argv[i + 1], ipath(I.game), false).c_str());
            return 0;
        } else if (string(argv[i]) == "--move") {   // (the install to another folder; the old one goes when the new launcher starts)
            if (!load_install(dir)) { fprintf(stderr, "no install.json in %s\n", dir.c_str()); return 1; }
            string problem, to = move_target(argv[i + 1], problem);
            if (!problem.empty()) { fprintf(stderr, "%s\n", problem.c_str()); return 2; }
            g_job_echo = true;
            g_job.reset(T("job.move"));
            return move_run(g_job, to);
        } else if (string(argv[i]) == "--register-file-type") {   // (the .inkshaders association alone, then quit)
            string icon = argv[i + 1];
            plat::register_file_type(plat::exe_path(), icon, T("tools.sh_filter"));
            return 0;
        } else if (string(argv[i]) == "--export-shaders" || string(argv[i]) == "--import-shaders-file") {
            if (!load_install(dir)) { fprintf(stderr, "no install.json in %s\n", dir.c_str()); return 1; }
            return shader_file_cli(string(argv[i]) == "--export-shaders", argv[i + 1]);
        }
    if (!shot.empty() && g_shot_page < 0) g_shot_page = 0;   // (a picture for the tests is never the player's launcher)
    bool launcher = !force_wizard && load_install(dir);
    if (launcher && shot.empty()) {   // (one launcher at a time: this one tells the other what it was asked for)
        std::error_code ec;
        string msg = g_open_file.empty() ? "show" : "open " + path_str(fs::absolute(u8path(g_open_file), ec));
        if (!plat::single_instance(msg, [](const string& m) {
                SDL_Event e{};
                e.type = SDL_EVENT_USER;
                e.user.code = 1;
                e.user.data1 = new string(m);
                SDL_PushEvent(&e);
            })) return 0;
    }
    lg("start %s (%s, %s)", kVersion, launcher ? "launcher" : "wizard", dir.c_str());

    SDL_SetAppMetadata("Inksplash2", kVersion, "inksplash2");
    SDL_SetHint(SDL_HINT_APP_ID, "inksplash2-launcher");
    SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");   // (closing the window is not leaving: launcher_quit_request)
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    // the size it had; the first time, on Windows, the whole screen (maximized: the task bar stays)
    bool maxi = shot.empty() && C.on("win_max", plat::is_windows());
    SDL_WindowFlags wf = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN | (maxi ? SDL_WINDOW_MAXIMIZED : 0);
    float ds = shot.empty() ? SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay()) : 1.f;
#ifdef __linux__
    if (const char* v = SDL_GetCurrentVideoDriver(); v && !strcmp(v, "wayland")) ds = 1;   // (sizes there are before the screen's scale)
#endif
    ds = std::clamp(ds > 0 ? ds : 1.f, 1.f, 3.f);
    int ww = shot.empty() ? atoi(C.get("win_w", "0").c_str()) : shot_w, wh = shot.empty() ? atoi(C.get("win_h", "0").c_str()) : shot_h;
    SDL_Rect room{0, 0, 4096, 4096};
    if (shot.empty()) SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &room);
#ifdef INKSPLASH_DEV_BUILD
    if (!g_script.empty()) room = {0, 0, 4096, 4096};   // (the invisible screen of the tests is small)
#endif
    if (ww < 400 || wh < 300) ww = (int)(1280 * ds), wh = (int)(800 * ds);
    ww = std::min(ww, room.w - 40);
    wh = std::min(wh, room.h - 60);
    g_win = SDL_CreateWindow(launcher ? "Inksplash2" : T("wiz.window"), ww, wh, wf);
    if (!g_win) {
        fprintf(stderr, "window: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetWindowMinimumSize(g_win, std::min((int)(900 * ds), room.w), std::min((int)(600 * ds), room.h));
    const char* shot_ren = getenv("INKSPLASH_SHOT_RENDER");   // (a test picture: "opengles2" with SDL_VIDEODRIVER=offscreen draws it like a window)
    g_ren = SDL_CreateRenderer(g_win, shot.empty() ? nullptr : shot_ren && *shot_ren ? shot_ren : "software");
    if (!g_ren && shot.empty()) g_ren = SDL_CreateRenderer(g_win, "software");   // (no usable graphics driver: slower, but it opens)
    if (!g_ren) {
        fprintf(stderr, "renderer: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(g_ren, 1);
    set_window_icon();

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.ConfigInputTextCursorBlink = false;   // (the window is not drawn again while nothing moves)
    io.IniFilename = nullptr;
#ifndef INKSPLASH_DEV_BUILD
    io.ConfigErrorRecoveryEnableTooltip = io.ConfigErrorRecoveryEnableDebugLog = false;   // (ImGui's messages for programmers)
    io.ConfigDebugHighlightIdConflicts = io.ConfigDebugHighlightIdConflictsShowItemPicker = false;
#endif
#ifdef IMGUI_ENABLE_TEST_ENGINE
    ImGui::GetCurrentContext()->TestEngineHookItems = true;
#endif
    auto scale = [&] {   // the interface follows the screen's scale and the player's zoom (settings)
        float d = shot.empty() ? SDL_GetWindowDisplayScale(g_win) / std::max(0.5f, SDL_GetWindowPixelDensity(g_win)) : 1.f;
        float z = (float)atof(C.get("ui_zoom", "1").c_str());
        return std::clamp(d > 0 ? d : 1.f, 0.75f, 4.f) * std::clamp(z > 0 ? z : 1.f, 0.7f, 1.6f);
    };
    g_scale = scale();
    style();
    load_fonts();
    ImGui_ImplSDL3_InitForSDLRenderer(g_win, g_ren);
    ImGui_ImplSDLRenderer3_Init(g_ren);
    backdrop_init();

    if (launcher) launcher_init();
    else wizard_init();

    int frame = 0;
    bool quit = false;
    string next;
    if (shot.empty() && !(launcher && launcher_start_hidden())) SDL_ShowWindow(g_win);
    Uint64 last = SDL_GetTicksNS();
    while (!quit) {
        const bool hidden = shot.empty() && (SDL_GetWindowFlags(g_win) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED));
        // drawn again at once while something slides, 60 times a second at most for idle motions, else when something happens
        if (shot.empty()) {
            if (hidden) SDL_WaitEventTimeout(nullptr, 1000);
            else if (anim::moving()) {   // (240 pictures a second at most, when the screen does not set the pace)
                if (Uint64 d = SDL_GetTicksNS() - last; d < 4000000) SDL_DelayNS(4000000 - d);
            } else SDL_WaitEventTimeout(nullptr, anim::ambient_on() ? (int)std::max<int64_t>(1, 16 - (int64_t)((SDL_GetTicksNS() - last) / 1000000)) : 500);
        }
        last = SDL_GetTicksNS();
#ifdef INKSPLASH_DEV_BUILD
        script_step();
#endif
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_USER) {   // (an answer of the server, a picture, a click on the desktop: it has its own queue)
                if (e.user.code == 1) {
                    string* m = (string*)e.user.data1;
                    if (launcher) launcher_message(*m);
                    delete m;
                }
                continue;
            }
            anim::wake(0.25f);
            if (launcher && launcher_event(e)) continue;
            ImGui_ImplSDL3_ProcessEvent(&e);
            if (e.type == SDL_EVENT_WINDOW_RESIZED || e.type == SDL_EVENT_WINDOW_MAXIMIZED || e.type == SDL_EVENT_WINDOW_RESTORED) {
                bool mx = SDL_GetWindowFlags(g_win) & SDL_WINDOW_MAXIMIZED;
                int w, h;
                if (shot.empty()) C.set("win_max", mx ? "1" : "0");
                if (shot.empty() && !mx && SDL_GetWindowSize(g_win, &w, &h)) C.set("win_w", std::to_string(w)), C.set("win_h", std::to_string(h));
            }
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_TERMINATING) quit = true;   // (asked by the launcher itself, or the session ends)
            else if (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && e.window.windowID == SDL_GetWindowID(g_win)) {
                quit = true;
                if (launcher) launcher_quit_request(quit);
                else if (g_job.running) {   // (closing during the install: ask first)
                    quit = false;
                    confirm(T("inst.confirm_close"), [] {
                        job_cancel();
                        SDL_Event q{};
                        q.type = SDL_EVENT_QUIT;
                        SDL_PushEvent(&q);
                    });
                }
            }
        }
        if (hidden && (SDL_GetWindowFlags(g_win) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED))) {
            anim::begin_frame();
            if (launcher) launcher_frame_hidden(quit);
            continue;
        }
        if (float z = scale(); std::fabs(z - g_scale) > 0.005f && !ImGui::IsAnyItemActive()) {   // (another screen, the zoom setting)
            g_scale = z;
            style();
        }
        anim::begin_frame(shot.empty() ? 0 : 1 / 30.f);
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        if (!shot.empty()) io.DeltaTime = 1 / 30.f;
        ImGui::NewFrame();
        if (launcher) launcher_frame();
        else wizard_frame();
        ImGui::Render();
        SDL_SetRenderScale(g_ren, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
        SDL_SetRenderDrawColor(g_ren, 18, 14, 30, 255);
        SDL_RenderClear(g_ren);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), g_ren);
        if (!shot.empty() && shot_every && frame % shot_every == 0) {
            char n[16];
            snprintf(n, sizeof n, "-%04d.png", frame);
            save_png(shot.substr(0, shot.rfind('.')) + n);
        }
        if (!shot.empty() && frame >= shot_frames) {
            save_png(shot);
            quit = true;
        }
#ifdef INKSPLASH_DEV_BUILD
        static int frames = 0;
        static Uint64 from = SDL_GetTicks();
        frames++;
        if (!g_script_shot.empty()) {
            printf("%s: %d frames in %d ms\n", g_script_shot.c_str(), frames, (int)(SDL_GetTicks() - from));
            fflush(stdout);
            save_png(g_script_shot), g_script_shot.clear();
            frames = 0;
            from = SDL_GetTicks();
        }
#endif
        SDL_RenderPresent(g_ren);
        frame++;
        if (!shot.empty()) SDL_Delay(4);   // (the pictures loaded by other threads)
        if (!launcher && wizard_finished(next)) quit = true;
    }
    C.save();
    if (launcher && next.empty()) next = launcher_relaunch_target();
    rebuild_leave();
    if (g_job.running) job_cancel();
    if (launcher) launcher_end();
    backdrop_free();
    fx_free();
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(g_ren);
    SDL_DestroyWindow(g_win);
    SDL_Quit();
    plat::single_instance_end();
    if (!next.empty()) {
        lg("open launcher %s", next.c_str());
        std::error_code ec;   // (not from this one's folder: Windows cannot delete a folder a program was started in)
        fs::current_path(u8path(next).parent_path(), ec);
        plat::spawn_detached({next});
    }
    lg("exit");
    return 0;
}
