// On-screen text for runtime options and the frame rate, in the look of the menu (hle_menu.cpp, osd_paint.h): premultiplied RGBA blocks
// that device.c (vk_frame_end) blends into the window image before present. Only the render thread calls these.
#include <stdint.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "osd_paint.h"
#include "osd_text.h"

extern "C" volatile int g_skip_opening, g_title_phase, g_in_opening, g_skip_hold_ms;   // hle_fs.cpp, hle_hid.cpp
extern "C" volatile uint64_t g_in_opening_since;
extern "C" uint64_t nvn_present_count(void);
extern "C" int vk_precompile_recorded_progress(int* done, int* total);   // exec.c shader precompile (recorded phase)
extern "C" int vk_shader_backlog(void);   // exec.c: the game's shader work queued or running
extern "C" int vk_precompile_warmup_progress(int* done, int* total);     // exec.c, INKSPLASH_WARMUP only
const char* osd_menu_hint();                                              // hle_menu.cpp: how to open it, until it was opened once
const char* saveguard_notice();                                           // hle_saveguard.cpp
const char* osd_text(int t);                                              // hle_menu.cpp: osd_text.h, in the language of the game

// one rendered text block (banner, fps readout)
struct OsdBlock { Canvas c; int font_h = 0; uint32_t gen = 0; std::string text; };
static OsdBlock g_banner, g_fps;

static void render(OsdBlock& o, const std::string& t, int font_h, Col fg) {
    const float f = (float)font_h, w = osd_text_width(OF_BOLD, f, t) + 1.3f * f, h = roundf(1.75f * f);
    o.c.reset((int)ceilf(w), (int)h);
    o.c.box(0, 0, w, h, h * 0.36f, {0.071f, 0.055f, 0.118f, 0.80f});
    o.c.ring(0, 0, w, h, h * 0.36f, {1, 1, 1, 0.10f}, 1);
    o.c.text(OF_BOLD, f, 0.65f * f, h / 2, fg, t);
    o.text = t; o.font_h = font_h;
    o.gen++;
}

// The banner for a window image target_h pixels tall, or null when nothing is shown. RGBA, rows of *w pixels.
extern "C" const uint32_t* osd_banner(int target_h, int* w, int* h, uint32_t* gen) {
    static const bool off = getenv("INKSPLASH_OSD") && getenv("INKSPLASH_OSD")[0] == '0';
    std::string t;
    if (g_in_opening) {   // in-game skip (hle_hid.cpp skip_restart): hint for the first 20 s in the opening, countdown while Minus is held
        if (g_skip_hold_ms > 0) {
            char b[160];
            snprintf(b, sizeof b, "Skipping to Great Sky Island in %.1f s... (release Minus to cancel)", (1500 - g_skip_hold_ms) / 1000.0);
            t = b;
        } else if (nvn_present_count() - g_in_opening_since < 600) {
            t = "Skip to Great Sky Island: F2 or hold Minus (restarts into a new game)";
        }
    } else if (g_title_phase) {
        t = g_skip_opening ? "Skip opening: ON   (F2 / Minus to change)" : "Skip opening: OFF   (F2 / Minus to change)";
    }
    {   // shader precompile progress (exec.c): its own banner while nothing else shows
        int d = 0, n = 0;
        if (t.empty() && vk_precompile_recorded_progress(&d, &n) && n) {   // (cache loads: "Loading", not compiling)
            char b[160];
            snprintf(b, sizeof b, osd_text(OT_SHADERS), d * 100 / n);
            t = b;
        }
    }
    {   // the game waits for shaders (first launch on a PC whose driver compiles slowly, e.g. AMD on Windows: the
        // picture can hold for minutes on a loading screen): show that work is going on, and how much is left
        int q = vk_shader_backlog();
        static int shown;   // (hysteresis: on from 12 queued, off under 4)
        shown = q >= 12 || (shown && q >= 4);
        if (t.empty() && shown) {
            char b[192];
            snprintf(b, sizeof b, osd_text(OT_COMPILING), q);
            t = b;
        }
    }
    {   // INKSPLASH_WARMUP (warmup.sh): the warm-up's progress replaces everything else (the title screen is all that runs)
        int d = 0, n = 0;
        if (vk_precompile_warmup_progress(&d, &n) && n) {
            char b[128];
            snprintf(b, sizeof b, "Shader warm-up: %d / %d (%d %%) - press A to play now, it keeps compiling in the background",
                     d, n, d * 100 / n);
            t = b;
        }
    }
    if (t.empty()) if (const char* m = saveguard_notice()) t = m;
    if (t.empty()) if (const char* m = osd_menu_hint()) t = m;
    if (off || t.empty()) return nullptr;
    int fh = target_h / 34 < 14 ? 14 : target_h / 34;
    if (t != g_banner.text || fh != g_banner.font_h) {
        render(g_banner, t, fh, g_skip_opening ? Col{0.55f, 0.92f, 0.55f, 1} : Col{0.965f, 0.949f, 0.988f, 1});
    }
    *w = g_banner.c.w; *h = g_banner.c.h; *gen = g_banner.gen;
    return g_banner.c.px.data();
}

// fps readout (device.c, top right while fullscreen or after F3): `text` changes every 0.5 s. Render thread only, like osd_banner.
extern "C" const uint32_t* osd_fps(const char* text, int target_h, int* w, int* h, uint32_t* gen) {
    if (!text || !*text) return nullptr;
    int fh = target_h / 48 < 12 ? 12 : target_h / 48;
    if (g_fps.text != text || fh != g_fps.font_h) {
        render(g_fps, text, fh, {0.965f, 0.949f, 0.988f, 1});
    }
    *w = g_fps.c.w; *h = g_fps.c.h; *gen = g_fps.gen;
    return g_fps.c.px.data();
}
