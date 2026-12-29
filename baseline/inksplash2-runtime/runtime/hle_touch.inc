// The touch controls of the Android app (android/src/.../TouchPad.java, drawn over the game): buttons and left stick, and two hands
// that aim, the finger and the phone's own gyroscope. Both turn the virtual pad of the mouse (hle_kbm.inc), so they add up exactly.
// Included by hle_hid.cpp after hle_kbm.inc. For the server and for the pictures of the buttons this is a pad.
#ifdef __ANDROID__
#include <jni.h>
extern "C" void osd_menu_toggle(void);   // hle_menu.cpp
extern "C" bool osd_menu_mouse(int what, float x, float y);
static std::atomic<bool> g_touch_on{false};
static std::atomic<u64> g_touch_down{0};
static std::atomic<int> g_touch_lx{0}, g_touch_ly{0};
static std::atomic<u64> g_touch_at[16];   // when each button went down: a quick tap lasts at least 50 ms (the Square reads every 33)
static std::atomic<u64> g_touch_pair_at{0}, g_touch_pair{0};   // "ZL + ZR" (title screen), "L + R": one thumb taps one, then the other
static bool touch_on() { return g_touch_on; }
static void touch_read(HostInput* in) {
    if (!g_touch_on) return;
    const u64 now = kbm_now_ms();
    u64 b = g_touch_down;
    for (int i = 0; i < 16; i++) if (u64 t = g_touch_at[i]; t && now - t < 50) b |= 1ull << i;
    if (now - g_touch_pair_at < 100) b |= g_touch_pair;
    in->buttons |= b;
    if (int x = g_touch_lx, y = g_touch_ly; x || y) { in->lx = x; in->ly = y; }
}
extern "C" {
// the controls are on the screen, or gone because a real pad is in use
JNIEXPORT void JNICALL Java_eu_gigachad_inksplash2_TouchPad_mode(JNIEnv*, jclass, jboolean on) {
    if (g_touch_on.exchange(on) == (bool)on) return;
    g_touch_down = 0; g_touch_lx = 0; g_touch_ly = 0;
    printf("[hid] touch controls %s\n", on ? "on" : "off");
}
JNIEXPORT void JNICALL Java_eu_gigachad_inksplash2_TouchPad_state(JNIEnv*, jclass, jint buttons, jint lx, jint ly) {
    const u64 b = (u64)(u32)buttons & 0xffff, was = g_touch_down.exchange(b);
    const u64 now = kbm_now_ms();
    for (int i = 0; i < 16; i++) if ((b & ~was) >> i & 1) {
        if (i >= 6 && i <= 9)   // L, R, ZL, ZR
            if (const u64 o = g_touch_at[i ^ 1]; o && now - o < 1000) { g_touch_pair = 3ull << (i & ~1); g_touch_pair_at = now; }
        g_touch_at[i] = now;
    }
    g_touch_lx = lx; g_touch_ly = ly;
    if (b & ~was) key_prompts_used(false);
}
// the finger, in degrees (left, up) and in dp for the menus, where nothing follows the aim (right stick)
JNIEXPORT void JNICALL Java_eu_gigachad_inksplash2_TouchPad_drag(JNIEnv*, jclass, jfloat yaw, jfloat pitch, jfloat dx, jfloat dy) {
    const double k = g_live[LV_MOUSE] / 2;   // (the menu's aiming speed: 2 = as it comes)
    kbm_turn(yaw * k / 360, pitch * k / 360);
    if (g_aim_idle) g_rs_x = g_rs_x + dx * 2, g_rs_y = g_rs_y + dy * 2;
}
JNIEXPORT void JNICALL Java_eu_gigachad_inksplash2_TouchPad_tilt(JNIEnv*, jclass, jfloat yaw, jfloat pitch) {
    if (g_live[LV_GYRO] > 0 && !osd_menu_is_open()) kbm_turn(yaw / 360, pitch / 360);
}
JNIEXPORT void JNICALL Java_eu_gigachad_inksplash2_TouchPad_menu(JNIEnv*, jclass) { osd_menu_toggle(); }
// the settings menu is open: the finger is its mouse. what: 0 moved, 1 down, 2 up; window pixels
JNIEXPORT jboolean JNICALL Java_eu_gigachad_inksplash2_TouchPad_menuTouch(JNIEnv*, jclass, jint what, jfloat x, jfloat y) {
    if (!osd_menu_is_open()) return false;
    if (what >= 0) { if (what == 1) osd_menu_mouse(0, x, y); osd_menu_mouse(what, x, y); }
    return true;
}
}
#else
static constexpr bool touch_on() { return false; }
static void touch_read(HostInput*) {}
#endif
static bool aim_on() { return kbm_on() || touch_on(); }   // the virtual pad is what the game's motion sensor shows
