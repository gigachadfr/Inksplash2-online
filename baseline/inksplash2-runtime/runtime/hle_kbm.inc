// Keyboard / mouse play (INKSPLASH_KBM=1, the launcher's "Keyboard and mouse"), the same on Linux and Windows. Included by
// hle_hid.cpp. Keys, buttons and mouse motion come from the window's events (linux/shim_sdl3.c, UI thread).
//
// Aim: Splatoon 2 aims with the pad's gyro, so the mouse turns a virtual pad: yaw about the vertical, pitch about the pad's x
// axis. Each sensor read hands out exactly the rotation the mouse made since the last one (kbm_six_axis): no stick curve, no
// maximum speed, nothing lost when the frame rate changes. The game's own motion control options do not matter
// (kbm_motion_option): the speed is INKSPLASH_MOUSE_SENS alone.
//
// The mouse is held by the window while playing; the "free" key (F8) makes it the touch screen, for drawing, and takes it back.
// Keys and mouse buttons per action: kbm_keys.h (the launcher's Keys page, INKSPLASH_KEYS).
#include "kbm_keys.h"
extern "C" void key_prompts_used(bool keys);   // key_prompts.cpp: whose buttons the game shows
static bool kbm_on() {
    const bool on = g_live[LV_KBM] > 0;   // (changes in the game's menu)
    static std::atomic<int> told{-1};
    if (told.exchange(on) != on) printf("[hid] keyboard / mouse play %s (INKSPLASH_KBM)%s\n", on ? "on" : "off", on ? "" : "; the mouse is the touch screen");
    return on;
}
bool inks_kbm_on() { return kbm_on(); }   // (hle_online.cpp: told to the server)
static std::atomic<bool> g_kbm_free{false};
extern "C" bool inksplash_mouse_capture(void) { return kbm_on() && !g_kbm_free && !osd_menu_is_open() && !chat_is_open(); }

static u64 kbm_now_ms() { return (u64)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
// A key or button counts for at least 40 ms: a quick click between two polls of the game (33 ms in the Square) is not lost.
struct KbmKey {
    std::atomic<bool> down{false}; std::atomic<u64> at{0};
    void set(bool d) { if (d && !down) at = kbm_now_ms(); down = d; }
    bool get(u64 now) const { u64 t = at; return down || (t && now - t < 40); }
};
static KbmKey g_kbm_key[kKbmMouse + kKbmMouseMax + 1];   // by key code (kbm_keys.h)
static const std::vector<int>& kbm_keys(const char* id) {
    static const std::vector<std::vector<int>> all = [] {
        const char* e = getenv("INKSPLASH_KEYS");
        if (e && *e) printf("[hid] keys changed by the player: %s\n", e);
        return kbm_bindings(e);
    }();
    for (int i = 0; i < kKbmActionCount; i++) if (!strcmp(kKbmActions[i].id, id)) return all[(size_t)i];
    static const std::vector<int> none;
    return none;
}
static void kbm_code(int code, bool down) {
    g_kbm_key[code].set(down);
    if (!down) return;
    key_prompts_used(true);
    for (int k : kbm_keys("free"))
        if (k == code) {
            g_kbm_free = !g_kbm_free;
            printf("[hid] mouse %s\n", g_kbm_free ? "free: touch screen" : "aims");
        }
    if (code > kKbmMouse)   // (keys: linux/shim_sdl3.c, chat_key)
        for (int k : kbm_keys("chat")) if (k == code) chat_open_key();
}
extern "C" void inksplash_key(int sc, bool down) { if (kbm_on() && sc > 0 && sc < 256) kbm_code(sc, down); }
extern "C" void inksplash_mouse_button(int b, bool down) {   // SDL: 1 left, 2 middle, 3 right, 4 / 5 side
    if (!kbm_on() || b < 1 || b > 5) return;
    if (g_kbm_free && b == 1) down = false;   // (free: the left button is the finger)
    kbm_code(kKbmMouse + b, down);
}
extern "C" void inksplash_mouse_wheel(float y) {   // one notch = one press
    if (!kbm_on() || y == 0) return;
    kbm_code(kKbmMouse + (y > 0 ? 6 : 7), true);
    g_kbm_key[kKbmMouse + (y > 0 ? 6 : 7)].down = false;
}
extern "C" void inksplash_input_lost(void) {   // the window lost the keyboard
    for (auto& k : g_kbm_key) k.down = false, k.at = 0;
}

// In menus nothing follows the aim: there the mouse is the right stick (turn the character, look around). Known from the game's own
// camera, which does not turn while the mouse does (kbm_follow).
static std::atomic<bool> g_aim_idle{false};
static std::atomic<float> g_rs_x{0}, g_rs_y{0};   // mouse counts not handed out yet
static std::mutex g_aim_mu;
static double g_aim_yaw, g_aim_pitch;   // revolutions, where the virtual pad should point (yaw + = left, pitch + = up)
static void kbm_turn(double yaw, double pitch) {
    std::lock_guard<std::mutex> l(g_aim_mu);
    g_aim_yaw += yaw;
    g_aim_pitch += pitch;
}
extern "C" void inksplash_mouse_motion(float dx, float dy) {
    if (!kbm_on() || g_kbm_free) return;
    const double k = g_live[LV_MOUSE] * 0.02 / 360;   // per mouse count
    kbm_turn(-dx * k, -dy * k);
    if (g_aim_idle) g_rs_x = g_rs_x + dx, g_rs_y = g_rs_y + dy;
    static float moved;   // (a table that shakes is not a mouse in use)
    static u64 since;
    if (u64 now = kbm_now_ms(); now - since > 300) since = now, moved = 0;
    if ((moved += fabsf(dx) + fabsf(dy)) > 60) moved = 0, key_prompts_used(true);
    static const bool log = getenv("INKSPLASH_KBM_LOG") != nullptr;
    if (log) printf("[hid] mouse %+.1f %+.1f -> yaw %.2f, pitch %.2f degrees\n", dx, dy, g_aim_yaw * 360, g_aim_pitch * 360);
}

// ---- the game's side of the aim (main 5.5.2)
// Camera options (Cmn::Def::CtrlOption, 0x4c bytes: +0 right stick sensitivity, +4 motion sensitivity, both -1..1, +8 motion
// controls on, +9 / +0xa inverted axes) are read by the players' manager (**0x7102cfdcf8, made for each scene) through three
// pointers: +0x678 handheld mode, +0x680 TV mode, +0x688 the one in use. In keyboard / mouse play they point to our copy, with
// motion controls on and a neutral sensitivity. The save and the options menu stay the player's.
//
// Pitch: the camera (Game::PlayerBehindCamera, 0x103e33c, limits 0x1042864) takes the pad's own tilt plus an offset, set when
// the camera is reset (start, Y, back from a splat) so that the tilt of the moment looks straight ahead. Straight ahead is a
// pad raised by 15 degrees (25 in handheld mode); it follows the pad up to 44 degrees above and 28 below. A hand feels where
// that ends, a mouse does not: the tilt asked for is kept inside, so aiming comes back at once. The offset itself stops at
// 45 degrees: it is brought back to 0 slowly, the virtual pad turning by as much, which the player does not see.
//
// Turn: while walking sideways the camera slowly turns towards the way the player walks, which spares a pad's right stick and
// only pulls the aim away from a mouse. Its share per step is min(weight, +0x2b0, +0x2b4) of PlayerBehindCamera::calcControl
// (0x1040130), which both rise by 1/90 a step from the 0 a camera reset gives them: kept at 0 for our own camera, it never
// starts. Resetting the camera, rails and launch pads turn it elsewhere and stay.
static bool kbm_version() {   // (the function that reads "motion controls on": the addresses below are this version's)
    static const bool ok = ld64(0x7101011c88ull) == 0xf9434508f9424808ull;
    return ok;
}
extern "C" u64 g_rt_heap_base;   // (hle_os_mem.cpp)
extern "C" u64 kernel_heap_size(void);
static void kbm_follow(const float* look) {   // look: where our camera looks (x, z), null: there is none. g_aim_mu held
    static double yaw0, head0;
    static bool had = false;
    if (!look) { g_aim_idle = true; had = false; return; }
    const double head = atan2(look[0], look[1]) * 57.29577951, turned = remainder(head - head0, 360);
    if (!had || fabs(turned) > 0.3) { g_aim_idle = false; }
    else if (fabs(g_aim_yaw - yaw0) * 360 <= 6) return;
    else g_aim_idle = true;   // (6 degrees asked, none made)
    had = true;
    yaw0 = g_aim_yaw; head0 = head;
}
static bool kbm_in_heap(u64 a, u64 n) { return !(a & 7) && a >= g_rt_heap_base && a + n <= g_rt_heap_base + kernel_heap_size(); }
// The game's camera options, a page for the handheld and one for the TV: +0 right stick speed, +4 motion speed (-1 to 1), +8 motion
// controls on, +9, +10 inverted axes. The game's manager points to them; while the mouse aims, to our copies (mine).
static constexpr u64 kKbmPage = 0x4c;
alignas(16) static u8 g_kbm_pages[2 * kKbmPage];
static u64 g_kbm_theirs[2];   // the game's own
static u64 kbm_options_mgr() {   // 0: none, or being made
    const u64 var = kbm_version() ? ld64(0x7102cfdcf8ull) : 0, mgr = var ? ld64(var) : 0;
    return mgr && ld64(mgr + 0x678) && ld64(mgr + 0x680) == ld64(mgr + 0x678) + kKbmPage ? mgr : 0;
}
static void kbm_motion_option(double secs) {   // secs: since the last call. g_aim_mu held
    static constexpr u64 kSize = kKbmPage;
    u8* const mine = g_kbm_pages;
    u64* const theirs = g_kbm_theirs;
    if (!kbm_version()) return;
    const u64 me = (u64)mine, var = ld64(0x7102cfdcf8ull), mgr = var ? ld64(var) : 0;
    if (!mgr) { kbm_follow(nullptr); return; }
    if (!kbm_options_mgr()) return;
    const u64 hand = ld64(mgr + 0x678), cur = ld64(mgr + 0x688);
    const bool made = hand != me, handheld = cur == hand;
    if (made) { theirs[0] = hand; theirs[1] = hand + kSize; }
    for (int i = 0; i < 2; i++) {
        u8 o[kSize];
        memcpy(o, (const void*)theirs[i], kSize);
        memset(o + 4, 0, 4);
        o[8] = 1;
        if (memcmp(o, mine + i * kSize, kSize)) memcpy(mine + i * kSize, o, kSize);
    }
    const double ahead = handheld ? 25 : 15;
    if (made) {
        static bool told;
        if (!told) printf("[hid] mouse aim: motion controls on for this run (the game's option: %s, not changed)\n", ld8(cur + 8) ? "on" : "off");
        told = true;
        st64(mgr + 0x678, me);
        st64(mgr + 0x680, me + kSize);
        st64(mgr + 0x688, handheld ? me : me + kSize);
        g_aim_pitch = ahead / 360;   // (a new scene looks straight ahead)
    }
    float look[2];
    bool cam_ok = false;
    const s32 own = (s32)ld32(mgr + 0x5c8);   // (the player of this console: index, count, list)
    if (own >= 0 && own < (s32)ld32(mgr + 0x624) && own < (s32)ld32(mgr + 0x630)) {
        // (this runs beside the game's thread, which may be making or deleting a scene: only follow what is in its memory)
        const u64 list = ld64(mgr + 0x638), player = kbm_in_heap(list, 8 * (u64)own + 8) ? ld64(list + 8 * (u64)own) : 0;
        const u64 cam = kbm_in_heap(player, 0x11f0) ? ld64(player + 0x11e8) : 0;
        if (kbm_in_heap(cam, 0x2b8) && ld64(cam) == player) {
            st32(cam + 0x2b0, 0);
            st32(cam + 0x2b4, 0);
            { u32 v = ld32(cam + 0x25c); memcpy(look, &v, 4); v = ld32(cam + 0x264); memcpy(look + 1, &v, 4); cam_ok = true; }
            static const bool trace = getenv("INKSPLASH_KBM_LOG") != nullptr;
            static double t;
            if (trace && (t += secs) >= 0.25) {
                printf("[hid] aim: camera looks at %.2f degrees, mouse yaw %.2f\n", atan2(look[0], look[1]) * 57.29577951, g_aim_yaw * 360);
                fflush(stdout);
                t = 0;
            }
        }
    }
    kbm_follow(cam_ok ? look : nullptr);
    const u64 at = ld64(0x7102d2cbf8ull) + 4;   // msaPitchOfstDeg[1]: the player's own camera
    float ofst; { u32 v = ld32(at); memcpy(&ofst, &v, 4); }
    static const bool log = getenv("INKSPLASH_KBM_LOG") != nullptr;
    static float was;
    if (log && (made || (ofst != 0 && was == 0))) printf("[hid] aim: %s, pad %.2f, camera offset %.2f degrees\n", made ? "new scene" : "camera reset", g_aim_pitch * 360, ofst);
    was = ofst;
    if (ofst != 0) {
        const double most = 20 * secs, step = ofst > most ? most : ofst < -most ? -most : ofst;
        const float left = (float)(ofst - step);
        u32 v; memcpy(&v, &left, 4); st32(at, v);
        g_aim_pitch += step / 360;
        ofst = left;
    }
    const double lo = (ahead - 28 - ofst) / 360, hi = (ahead + 44 - ofst) / 360;
    g_aim_pitch = g_aim_pitch < lo ? lo : g_aim_pitch > hi ? hi : g_aim_pitch;
}

static void kbm_right_stick(HostInput* in) {
    static double x, y;
    static u64 last;
    const u64 now = kbm_now_ms();
    const double keep = exp(-(double)std::min<u64>(now - last, 1000) / 50);   // (soft: a mouse moves in jumps)
    last = now;
    x = x * keep + g_rs_x.exchange(0) * 1100; y = y * keep - g_rs_y.exchange(0) * 1100;
    if (!g_aim_idle) x = y = 0;
    if (fabs(x) < 1500 && fabs(y) < 1500) return;
    in->rx = (s32)fmax(-32767, fmin(32767, x)); in->ry = (s32)fmax(-32767, fmin(32767, y));
}
static void kbm_read(HostInput* in) {
    const u64 now = kbm_now_ms();
    auto held = [&](const char* id) { for (int k : kbm_keys(id)) if (g_kbm_key[k].get(now)) return true; return false; };
    for (auto& a : kKbmActions) if (a.button && held(a.id)) in->buttons |= a.button;
    int mx = held("right") - held("left"), my = held("up") - held("down");
    if (mx || my) {   // (keys win over the pad's stick while held)
        float k = 32767.0f * (held("walk") ? 0.45f : 1.0f) / sqrtf((float)(mx * mx + my * my));
        in->lx = (s32)lrintf(mx * k); in->ly = (s32)lrintf(my * k);
    }
}
