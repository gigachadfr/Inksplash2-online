// Inksplash2 launcher: window and loop; install wizard or launcher depending on install.json next to the program.
//   Inksplash2 [--wizard] [--dir INSTALL_DIR] [--lang CODE] [--shot out.png [--page N] [--lang-menu] [--frames N]] [--version]
//   Inksplash2 [--dir INSTALL_DIR] --move DIR   (no window)
//   Inksplash2 --install DIR [--base GAME --update UPDATE --dlc DLC... --keys prod.keys]   (no window)
#include "common.h"
#include "embed.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include <SDL3/SDL_main.h>

#include <algorithm>

#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#ifndef INKSPLASH_LAUNCHER_VERSION
#define INKSPLASH_LAUNCHER_VERSION "dev"
#endif
const char* kVersion = INKSPLASH_LAUNCHER_VERSION;
int g_shot_page = -1;
bool g_shot_lang_menu = false;

static void save_png(const string& path) {
    SDL_Surface* s = SDL_RenderReadPixels(g_ren, nullptr);
    if (!s) return;
    if (SDL_Surface* c = SDL_ConvertSurface(s, SDL_PIXELFORMAT_ABGR8888)) {
        stbi_write_png(path.c_str(), c->w, c->h, 4, c->pixels, c->pitch);
        SDL_DestroySurface(c);
    }
    SDL_DestroySurface(s);
}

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
    int shot_frames = 10;
    bool force_wizard = false;
    string setenv_lang;   // --lang CODE (tests: the screenshots of each language)
    for (int i = 1; i < argc; i++) {
        string a = argv[i];
        if (a == "--shot" && i + 1 < argc) shot = argv[++i];
        else if (a == "--page" && i + 1 < argc) g_shot_page = atoi(argv[++i]);
        else if (a == "--frames" && i + 1 < argc) shot_frames = atoi(argv[++i]);
        else if (a == "--dir" && i + 1 < argc) dir = argv[++i];
        else if (a == "--wizard") force_wizard = true;
        else if (a == "--lang" && i + 1 < argc) setenv_lang = argv[++i];
        else if (a == "--lang-menu") g_shot_lang_menu = true;
        else if (a == "--open" && i + 1 < argc) g_open_file = argv[++i];   // (a .inkshaders file: the file association)
        else if (a.size() > 11 && a.compare(a.size() - 11, 11, ".inkshaders") == 0) g_open_file = a;   // (dropped on the exe)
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
    bool launcher = !force_wizard && load_install(dir);
    lg("start %s (%s, %s)", kVersion, launcher ? "launcher" : "wizard", dir.c_str());

    SDL_SetAppMetadata("Inksplash2", kVersion, "inksplash2");
    SDL_SetHint(SDL_HINT_APP_ID, "inksplash2-launcher");
    if (!shot.empty()) SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_WindowFlags wf = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | (shot.empty() ? 0 : SDL_WINDOW_HIDDEN);
    g_win = SDL_CreateWindow(launcher ? "Inksplash2" : T("wiz.window"), 1100, 720, wf);
    if (!g_win) {
        fprintf(stderr, "window: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetWindowMinimumSize(g_win, 860, 600);
    g_ren = SDL_CreateRenderer(g_win, shot.empty() ? nullptr : "software");
    if (!g_ren) {
        fprintf(stderr, "renderer: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(g_ren, 1);
    set_window_icon();
    float ds = SDL_GetWindowDisplayScale(g_win);
    g_scale = std::clamp(ds > 0 ? ds : 1.f, 0.8f, 2.5f) * 0.85f;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.IniFilename = nullptr;
    style();
    ImGui::GetStyle().ScaleAllSizes(g_scale);
    load_fonts();
    ImGui_ImplSDL3_InitForSDLRenderer(g_win, g_ren);
    ImGui_ImplSDLRenderer3_Init(g_ren);

    if (launcher) launcher_init();
    else wizard_init();

    int frame = 0;
    bool quit = false;
    string next;
    while (!quit) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (launcher && launcher_event(e)) continue;
            ImGui_ImplSDL3_ProcessEvent(&e);
            if (e.type == SDL_EVENT_QUIT || (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && e.window.windowID == SDL_GetWindowID(g_win))) {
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
        if (SDL_GetWindowFlags(g_win) & SDL_WINDOW_HIDDEN && shot.empty()) {   // (hidden while the game runs)
            if (launcher) launcher_frame_hidden(quit);
            SDL_Delay(100);
            continue;
        }
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        ImGui::PushFont(F_body);
        if (launcher) launcher_frame();
        else wizard_frame();
        ImGui::PopFont();
        ImGui::Render();
        SDL_SetRenderDrawColor(g_ren, 19, 17, 28, 255);
        SDL_RenderClear(g_ren);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), g_ren);
        if (!shot.empty() && frame >= shot_frames) {
            save_png(shot);
            quit = true;
        }
        SDL_RenderPresent(g_ren);
        frame++;
        if (!launcher && wizard_finished(next)) quit = true;
    }
    C.save();
    if (launcher && next.empty()) next = launcher_relaunch_target();
    if (g_job.running) job_cancel();
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(g_ren);
    SDL_DestroyWindow(g_win);
    SDL_Quit();
    if (!next.empty()) {
        lg("open launcher %s", next.c_str());
        std::error_code ec;   // (not from this one's folder: Windows cannot delete a folder a program was started in)
        fs::current_path(u8path(next).parent_path(), ec);
        plat::spawn_detached({next});
    }
    lg("exit");
    return 0;
}
