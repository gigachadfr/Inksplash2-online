// The touch controls of the Android app (android/src/.../TouchPad.java, drawn over the game): buttons and left stick, and two hands
// that aim, the finger and the phone's own gyroscope. Both turn the virtual pad of the mouse (hle_kbm.inc), so they add up exactly.
// Included by hle_hid.cpp after hle_kbm.inc. For the server and for the pictures of the buttons this is a pad.
#ifdef __ANDROID__
#include <jni.h>
extern "C" void osd_menu_toggle(void);   // hle_menu.cpp
extern "C" bool osd_menu_mouse(int what, float x, float y);
extern "C" int chat_phone(int what);     // hle_chat.cpp
extern "C" bool chat_finger(int what, float x, float y);
extern "C" void chat_safe(int right);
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
    if (g_live[LV_GYRO] > 0 && !osd_menu_is_open() && !chat_is_open()) kbm_turn(yaw / 360, pitch / 360);
}
JNIEXPORT void JNICALL Java_eu_gigachad_inksplash2_TouchPad_menu(JNIEnv*, jclass) { osd_menu_toggle(); }
// the text chat. what: 0 is there one, 1 open it, 2 close it (true: it was open)
JNIEXPORT jboolean JNICALL Java_eu_gigachad_inksplash2_TouchPad_chat(JNIEnv*, jclass, jint what) { return chat_phone(what) != 0; }
JNIEXPORT void JNICALL Java_eu_gigachad_inksplash2_TouchPad_safe(JNIEnv*, jclass, jint right) { chat_safe(right); }
// the settings menu is open: the finger is its mouse; or the chat's. what: 0 moved, 1 down, 2 up; window pixels
JNIEXPORT jboolean JNICALL Java_eu_gigachad_inksplash2_TouchPad_menuTouch(JNIEnv*, jclass, jint what, jfloat x, jfloat y) {
    if (!osd_menu_is_open()) return chat_finger(what, x, y);
    if (what >= 0) { if (what == 1) osd_menu_mouse(0, x, y); osd_menu_mouse(what, x, y); }
    return true;
}
}
// The game has its own switch, "Motion controls", which the finger needs on (kbm_motion_option): the phone's gyroscope then follows it
// here. That switch and the one of our menu are one: the last one changed counts, and our menu shows it.
extern "C" void osd_gyro_follow(int on, int changed);   // hle_menu.cpp
static void gyro_game_option() {   // on each sensor read. g_aim_mu held
    static int was = -1;
    static u64 page;
    const u64 mgr = kbm_options_mgr();
    if (!mgr) return;
    u64 at = ld64(mgr + 0x678);
    if (at == (u64)g_kbm_pages) at = g_kbm_theirs[0];
    const int hand = ld8(at + 8) != 0, tv = ld8(at + kKbmPage + 8) != 0, now = hand | tv << 1;
    if (now == was && at == page) return;
    const bool changed = was >= 0 && now != was && at == page;
    printf("[hid] the game's motion controls: handheld %s, TV %s%s\n", hand ? "on" : "off", tv ? "on" : "off", changed ? ", changed" : "");
    osd_gyro_follow(changed ? ((now ^ was) & 1 ? hand : tv) : hand && tv, changed);
    was = now; page = at;
}
#else
static constexpr bool touch_on() { return false; }
static void touch_read(HostInput*) {}
#endif
static bool aim_on() { return kbm_on() || touch_on(); }   // the virtual pad is what the game's motion sensor shows
