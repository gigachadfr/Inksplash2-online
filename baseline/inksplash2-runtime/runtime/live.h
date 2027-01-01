// Settings that can change while the game runs (hle_menu.cpp, the menu over the game): the value in use now. Filled from the
// environment and recomp_settings.ini before main; the menu writes them, everything else only reads them.
#pragma once
enum {
    LV_RES_SCALE,     // INKSPLASH_RES_SCALE (0: "auto", the window's height)
    LV_UPSCALE,       // INKSPLASH_UPSCALE: 1 = FSR 1
    LV_SHARPEN,       // INKSPLASH_SHARPEN in stops, -1 = off
    LV_REDRAW,        // INKSPLASH_REDRAW: pictures per second, 0 = the game's own, 30 = every second step, -1 = the display's rate
    LV_FPS,           // INKSPLASH_FPS_OVERLAY: 0 off, 1 on, -1 = in fullscreen only
    LV_KBM,           // INKSPLASH_KBM
    LV_MOUSE,         // INKSPLASH_MOUSE_SENS
    LV_GYRO,          // INKSPLASH_GYRO
    LV_STICK_GYRO,    // INKSPLASH_STICK_GYRO
    LV_STICK_SPEED,   // INKSPLASH_STICK_GYRO_SPEED
    LV_DEAD_L,        // INKSPLASH_DEADZONE_L: 0..0.5 of the left stick's way that does nothing; below 0: the pad's own (hle_hid.cpp dead_zone)
    LV_DEAD_R,        // INKSPLASH_DEADZONE_R
    LV_RUMBLE,        // INKSPLASH_RUMBLE
    LV_VOLUME,        // INKSPLASH_VOLUME
    LV_POTATO,        // INKSPLASH_POTATO: the costly effects are left out (nvn/vulkan/exec.c potato_skips)
    LV_CHAT,          // INKSPLASH_CHAT: 0 off, 1 text only, 2 with GIFs
    LV_TOWN,          // INKSPLASH_TOWN: the other players in the Square (hle_town.cpp)
    LV_COUNT
};
#ifdef __cplusplus
extern "C" {
#endif
extern volatile float g_live[LV_COUNT];
#ifdef __cplusplus
}
#endif
