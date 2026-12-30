// TotK Linux port: the window / event glue of the LASRecomp Vulkan backend on REAL SDL3 (counterpart of nvn/vulkan/shim_win.c, which
// implements the declare-only SDL3 subset on Win32), plus the same LASRecomp app-layer stand-ins (settings, menu, input, texpatch).
// Linux build only (mkninja_linux.py); nothing globs runtime/linux on Windows.
// (SDL3 window / events on Linux and on Windows; the old Win32-only layer is nvn/vulkan/shim_win.c, not built)
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../nvn/shim/las.h"
#include "../live.h"
// compat_posix.h (force-included) renamed these three; the wrappers below call the real ones
#undef SDL_WaitEventTimeout
#undef SDL_SetWindowTitle
#undef SDL_SavePNG

extern void inksplash_hid_sensor(int type, const float *data, Uint64 ts_ns);   // runtime/hle_hid.cpp
// keyboard / mouse play (runtime/hle_kbm.inc)
extern bool inksplash_mouse_capture(void);
extern void inksplash_key(int scancode, bool down);
extern void inksplash_mouse_button(int button, bool down);
extern void inksplash_mouse_motion(float dx, float dy);
extern void inksplash_mouse_wheel(float y);
extern bool osd_menu_key(int scancode, bool shift, bool repeat);   // hle_menu.cpp: true = the open menu's, not the game's
extern bool osd_menu_mouse(int what, float x, float y);
extern bool osd_menu_cursor(void);
// the text chat (hle_chat.cpp)
extern bool chat_key(int scancode, int key, bool ctrl, bool shift, bool repeat);
extern bool chat_mouse(int what, float x, float y);
extern void chat_text(const char *s, bool finished);   // typed, or still being composed (Japanese...)
extern int chat_typing(int area[4]);                    // 0: no letters wanted; another number: asked for again
extern bool chat_cursor(void);
extern void key_prompts_keymap(void);
extern void inksplash_input_lost(void);

// ------------------------------------------------------------------ window requests from other threads
// device.c calls SDL_SetWindowTitle from the present thread every 0.5 s: the text goes through g_title and is applied by the UI
// thread (the one that pumps events) inside inksplash_wait_event.
static pthread_mutex_t g_title_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_title[256];
static atomic_int g_title_dirty;
static atomic_int g_fs_req = -1;    // -1 none, 0 windowed, 1 fullscreen (SDL_SetWindowFullscreen from another thread)

bool inksplash_set_window_title(SDL_Window *w, const char *title) {
    if (!w) return false;
    pthread_mutex_lock(&g_title_lock);
    snprintf(g_title, sizeof g_title, "%s", title);
    pthread_mutex_unlock(&g_title_lock);
    atomic_store(&g_title_dirty, 1);
    return true;
}

// Fullscreen = SDL's borderless desktop mode (the window covers the display at its native size; the compositor / gamescope can
// scan it out directly). The cursor hides over the game while fullscreen.
bool shim_window_fullscreen(void) {
    SDL_Window *w = ui_window();
    return w && (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN) != 0;
}
// on-screen fps readout (device.c): shown while fullscreen (no title bar there), F3 toggles it in either mode
bool shim_fps_overlay(void) {
    float v = g_live[LV_FPS];   // -1 automatic (fullscreen only), 0 off, 1 on (INKSPLASH_FPS_OVERLAY, the game's menu, F3)
    return v < 0 ? shim_window_fullscreen() : v != 0;
}
static void apply_fullscreen(bool fs) {
    SDL_Window *w = ui_window();
    if (!w || fs == shim_window_fullscreen()) return;
    SDL_SetWindowFullscreen(w, fs);
    if (fs) SDL_HideCursor(); else SDL_ShowCursor();
    fprintf(stderr, "[win] %s\n", fs ? "fullscreen" : "windowed");
}
// from another thread (hle_menu.cpp)
void shim_request_fullscreen(bool fs) { atomic_store(&g_fs_req, fs ? 1 : 0); }

// Keyboard / mouse play: the window holds the mouse (relative motion, no cursor) while it aims.
static void apply_mouse(void) {
    static bool held;
    bool want = inksplash_mouse_capture();
    SDL_Window *w = ui_window();
    if (!w || want == held) return;
    held = want;
    if (!SDL_SetWindowRelativeMouseMode(w, want)) fprintf(stderr, "[win] relative mouse mode: %s\n", SDL_GetError());
    if (!want) SDL_ShowCursor();   // (also in fullscreen, where it is hidden: the player asked for it)
}
// The cursor over the open menu, also in fullscreen, where it is hidden otherwise.
static void apply_cursor(void) {
    static bool shown;
    bool want = osd_menu_cursor() || chat_cursor();
    if (want == shown) return;
    shown = want;
    if (want) SDL_ShowCursor(); else if (shim_window_fullscreen()) SDL_HideCursor();
}
static bool to_menu(int what, float x, float y) {   // (window units -> pixels)
    SDL_Window *w = ui_window();
    float d = w ? SDL_GetWindowPixelDensity(w) : 1;
    return osd_menu_mouse(what, x * d, y * d) || chat_mouse(what, x * d, y * d);
}
static void apply_text(void) {   // letters come from the system only while the chat takes them (also opens a phone's or a Steam Deck's keyboard)
    static int on;
    int a[4];
    SDL_Window *w = ui_window();
    int want = chat_typing(a);
    if (!w || want == on) return;
    if (on && want) SDL_StopTextInput(w);   // (a phone's keyboard, put away by hand and wanted again)
    on = want;
    if (want) {
        float d = SDL_GetWindowPixelDensity(w);
        SDL_Rect r = {(int)(a[0] / d), (int)(a[1] / d), (int)(a[2] / d), (int)(a[3] / d)};
        SDL_SetTextInputArea(w, &r, 0);
        SDL_StartTextInput(w);
    } else SDL_StopTextInput(w);
}

static void apply_requests(void) {
    apply_mouse();
    apply_cursor();
    apply_text();
    int fs = atomic_exchange(&g_fs_req, -1);
    if (fs >= 0) apply_fullscreen(fs != 0);
    if (atomic_exchange(&g_title_dirty, 0)) {
        char t[256];
        pthread_mutex_lock(&g_title_lock);
        memcpy(t, g_title, sizeof t);
        pthread_mutex_unlock(&g_title_lock);
        SDL_SetWindowTitle(ui_window(), t);
    }
}

// The UI loop's event wait (device.c ui_run): pumps SDL (windows, keyboard, gamepads - hle_hid.cpp reads their state through the SDL
// API), handles F11 / Alt+Enter (fullscreen) and F3 (fps readout), and returns only a quit event, like shim_win.c.
bool inksplash_wait_event(SDL_Event *out, Sint32 ms) {
    apply_requests();
    static bool named;
    if (!named) {
        named = true, key_prompts_keymap();
#ifdef __ANDROID__   // SDL 3.2: every wait posts its end-of-poll marker, and the marker wakes the wait: this thread took a whole core
        SDL_SetEventEnabled(SDL_EVENT_POLL_SENTINEL, false);
#endif
    }
    Uint64 end = ms < 0 ? 0 : SDL_GetTicks() + (Uint64)ms;
    for (;;) {
        SDL_Event e;
        Sint32 left = -1;
        if (ms >= 0) { Uint64 now = SDL_GetTicks(); left = now >= end ? 0 : (Sint32)(end - now); }
        if (!SDL_WaitEventTimeout(&e, left)) { apply_requests(); return false; }
        switch (e.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            out->type = SDL_EVENT_QUIT;
            return true;
        case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:   // accelerometer / gyro of the open gamepad -> hle_hid.cpp's motion fusion
            inksplash_hid_sensor((int)e.gsensor.sensor, e.gsensor.data, e.gsensor.sensor_timestamp);
            break;
        case SDL_EVENT_KEY_DOWN:
            if (osd_menu_key((int)e.key.scancode, (e.key.mod & SDL_KMOD_SHIFT) != 0, e.key.repeat)) break;
            if (!(e.key.mod & SDL_KMOD_LALT) && chat_key((int)e.key.scancode, (int)e.key.key, (e.key.mod & SDL_KMOD_CTRL) != 0,
                                                         (e.key.mod & SDL_KMOD_SHIFT) != 0, e.key.repeat)) break;
            if (e.key.repeat) break;
            inksplash_key((int)e.key.scancode, !(e.key.mod & SDL_KMOD_ALT));   // (Alt+Enter, Alt+Tab are not the game's)
            if (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT))) apply_fullscreen(!shim_window_fullscreen());
            else if (e.key.key == SDLK_F3) g_live[LV_FPS] = shim_fps_overlay() ? 0 : 1;
            break;
        case SDL_EVENT_TEXT_INPUT: chat_text(e.text.text, true); break;
        case SDL_EVENT_TEXT_EDITING: chat_text(e.edit.text, false); break;
        case SDL_EVENT_KEYMAP_CHANGED: key_prompts_keymap(); break;
        case SDL_EVENT_KEY_UP: inksplash_key((int)e.key.scancode, false); break;
        case SDL_EVENT_MOUSE_MOTION: if (!to_menu(0, e.motion.x, e.motion.y)) inksplash_mouse_motion(e.motion.xrel, e.motion.yrel); break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (e.button.button == SDL_BUTTON_LEFT && to_menu(e.button.down ? 1 : 2, e.button.x, e.button.y)) break;
            inksplash_mouse_button(e.button.button, e.button.down); break;
        case SDL_EVENT_MOUSE_WHEEL: if (!osd_menu_mouse(3, e.wheel.y, 0) && !chat_mouse(3, e.wheel.y, 0)) inksplash_mouse_wheel(e.wheel.y); break;
        case SDL_EVENT_WINDOW_FOCUS_LOST: inksplash_input_lost(); break;
        default: break;
        }
        apply_requests();
    }
}

// ------------------------------------------------------------------ PNG (only SDL >= 3.4 has SDL_SavePNG)
// Surfaces only carry RGBA8 pixels (SDL_PIXELFORMAT_ABGR8888 = R,G,B,A bytes) for the PNG writer below.
static uint32_t png_crc(uint32_t c, const uint8_t *p, size_t n) {
    static uint32_t t[256];
    if (!t[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t v = i; for (int k = 0; k < 8; k++) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1; t[i] = v; }
    c = ~c;
    while (n--) c = t[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return ~c;
}
static void png_be32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static void png_chunk(FILE *f, const char *type, const uint8_t *data, size_t n) {
    uint8_t b[4]; png_be32(b, (uint32_t)n); fwrite(b, 1, 4, f);
    uint32_t c = png_crc(0, (const uint8_t *)type, 4); c = png_crc(c, data, n);
    fwrite(type, 1, 4, f); fwrite(data, 1, n, f); png_be32(b, c); fwrite(b, 1, 4, f);
}
bool inksplash_save_png(SDL_Surface *s, const char *path) {
    if (!s) return false;
    size_t row = (size_t)s->w * 4 + 1, raw_n = row * s->h;
    uint8_t *raw = malloc(raw_n);
    for (int y = 0; y < s->h; y++) { raw[y * row] = 0; memcpy(raw + y * row + 1, (const uint8_t *)s->pixels + (size_t)y * s->pitch, row - 1); }
    size_t blocks = (raw_n + 65534) / 65535, z_n = 2 + raw_n + blocks * 5 + 4;
    uint8_t *z = malloc(z_n), *q = z;
    *q++ = 0x78; *q++ = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t off = 0; off < raw_n; off += 65535) {
        size_t n = raw_n - off < 65535 ? raw_n - off : 65535;
        *q++ = off + n == raw_n; *q++ = n & 0xFF; *q++ = n >> 8; *q++ = ~n & 0xFF; *q++ = (~n >> 8) & 0xFF;
        memcpy(q, raw + off, n); q += n;
        for (size_t i = 0; i < n; i++) { a = (a + raw[off + i]) % 65521; b = (b + a) % 65521; }
    }
    png_be32(q, (b << 16) | a); q += 4;
    FILE *f = fopen(path, "wb");
    if (!f) { free(raw); free(z); return false; }
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    uint8_t ihdr[13]; png_be32(ihdr, s->w); png_be32(ihdr + 4, s->h); ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = ihdr[11] = ihdr[12] = 0;
    fwrite(sig, 1, 8, f); png_chunk(f, "IHDR", ihdr, 13); png_chunk(f, "IDAT", z, (size_t)(q - z)); png_chunk(f, "IEND", NULL, 0);
    fclose(f); free(raw); free(z);
    return true;
}

// ------------------------------------------------------------------ LASRecomp app layer (same stand-ins as shim_win.c)
// Fullscreen is the default on Linux (the Deck, a TV); INKSPLASH_FULLSCREEN=0 or LARECOMP_WINDOW=WxH start windowed.
Settings g_settings = {.aspect = ASPECT_ORIGINAL, .fullscreen = true, .res_mode = RES_MATCH, .upscaler = UPSCALE_BILINEAR,
                       .antialias = AA_OFF};
void settings_load(void) {
    const char *f = getenv("INKSPLASH_FULLSCREEN");
    g_settings.fullscreen = f ? (*f && strcmp(f, "0") != 0) : true;
    // INKSPLASH_AA=smaa / INKSPLASH_UPSCALE=fsr: as on Windows (shim_win.c settings_load)
    const char *aa = getenv("INKSPLASH_AA"), *up = getenv("INKSPLASH_UPSCALE");
    if (aa && !strcmp(aa, "smaa")) g_settings.antialias = AA_SMAA;
    if (up && !strcmp(up, "fsr")) g_settings.upscaler = UPSCALE_FSR1;
}
void plat_terminate(void) { _exit(0); }
int rt_reboot_requested(void) { return 0; }
void rt_window_icon(SDL_Window *w) { (void)w; }
const char *game_level_name(void) { return "-"; }
void menu_render(void *cb, uint32_t w, uint32_t h) { (void)cb, (void)w, (void)h; }
bool menu_handle_event(const SDL_Event *e) { (void)e; return false; }
void menu_apply_window_requests(SDL_Window *w) { (void)w; }
void menu_test_open(void) {}
void input_handle_event(const SDL_Event *e) { (void)e; }
void input_frame(uint64_t frame) { (void)frame; }
bool input_user_blocked(const SDL_Event *e) { (void)e; return false; }
void ui_size(int *w, int *h) { int a = 0, b = 0; SDL_GetWindowSizeInPixels(ui_window(), &a, &b); *w = a; *h = b; }
// key_prompts.cpp: the game's button pictures as keys, in keyboard and mouse play
bool key_prompts_sheet(const void *p);
int texpatch_identify(const NvnTexture *t) {
    return t->width == 1024 && t->height == 1024 && !nvn_flags_linear(t->flags) && t->layout.fmt && t->layout.fmt->bpb == 4 && t->layout.fmt->bw == 1
           && tegra_total_size(&t->layout) >= 4u << 20 && key_prompts_sheet((const void *)(uintptr_t)t->addr) ? 0 : -1;
}
int texpatch_bottle_kind(int id) { (void)id; return 0; }
bool texpatch_is_item_cursor(int id) { (void)id; return false; }
int texpatch_heart_kind(int id) { (void)id; return 0; }  // (was -1: truthy, so any texture with tp > 0 tinted its draw)
void texpatch_heart_tint(int kind, float tint[8]) { (void)kind; for (int i = 0; i < 8; i++) tint[i] = 1.0f; }
