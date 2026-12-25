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
static bool kbm_on() {
    static const bool on = [] { const char* e = getenv("INKSPLASH_KBM"); bool v = e && *e && *e != '0';
                                printf("[hid] keyboard / mouse play %s (INKSPLASH_KBM)%s\n", v ? "on" : "off",
                                       v ? "" : "; the mouse is the touch screen"); return v; }();
    return on;
}
bool inks_kbm_on() { return kbm_on(); }   // (hle_online.cpp: told to the server)
static std::atomic<bool> g_kbm_free{false};
extern "C" bool inksplash_mouse_capture(void) { return kbm_on() && !g_kbm_free; }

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
    for (int k : kbm_keys("free"))
        if (k == code) {
            g_kbm_free = !g_kbm_free;
            printf("[hid] mouse %s\n", g_kbm_free ? "free: touch screen" : "aims");
        }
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

static std::mutex g_aim_mu;
static double g_aim_yaw, g_aim_pitch;   // revolutions, where the virtual pad should point (yaw + = left, pitch + = up)
static void kbm_turn(double yaw, double pitch) {
    std::lock_guard<std::mutex> l(g_aim_mu);
    g_aim_yaw += yaw;
    g_aim_pitch += pitch;
}
extern "C" void inksplash_mouse_motion(float dx, float dy) {
    if (!kbm_on() || g_kbm_free) return;
    static const double k = (getenv("INKSPLASH_MOUSE_SENS") ? atof(getenv("INKSPLASH_MOUSE_SENS")) : 2.0) * 0.02 / 360;   // per mouse count
    kbm_turn(-dx * k, -dy * k);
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
static bool kbm_in_heap(u64 a, u64 n) { return !(a & 7) && a >= g_rt_heap_base && a + n <= g_rt_heap_base + kernel_heap_size(); }
static void kbm_motion_option(double secs) {   // secs: since the last call. g_aim_mu held
    static constexpr u64 kSize = 0x4c;
    alignas(16) static u8 mine[2 * kSize];
    static u64 theirs[2];
    if (!kbm_version()) return;
    const u64 me = (u64)mine, var = ld64(0x7102cfdcf8ull), mgr = var ? ld64(var) : 0;
    if (!mgr) return;
    const u64 hand = ld64(mgr + 0x678), tv = ld64(mgr + 0x680), cur = ld64(mgr + 0x688);
    if (!hand || tv != hand + kSize) return;   // (being made)
    const bool made = hand != me, handheld = cur == hand;
    if (made) { theirs[0] = hand; theirs[1] = tv; }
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
    const s32 own = (s32)ld32(mgr + 0x5c8);   // (the player of this console: index, count, list)
    if (own >= 0 && own < (s32)ld32(mgr + 0x624) && own < (s32)ld32(mgr + 0x630)) {
        // (this runs beside the game's thread, which may be making or deleting a scene: only follow what is in its memory)
        const u64 list = ld64(mgr + 0x638), player = kbm_in_heap(list, 8 * (u64)own + 8) ? ld64(list + 8 * (u64)own) : 0;
        const u64 cam = kbm_in_heap(player, 0x11f0) ? ld64(player + 0x11e8) : 0;
        if (kbm_in_heap(cam, 0x2b8) && ld64(cam) == player) {
            st32(cam + 0x2b0, 0);
            st32(cam + 0x2b4, 0);
            static const bool trace = getenv("INKSPLASH_KBM_LOG") != nullptr;
            static double t;
            if (trace && (t += secs) >= 0.25) {
                float look[2]; u32 v = ld32(cam + 0x25c); memcpy(look, &v, 4); v = ld32(cam + 0x264); memcpy(look + 1, &v, 4);
                printf("[hid] aim: camera looks at %.2f degrees, mouse yaw %.2f\n", atan2(look[0], look[1]) * 57.29577951, g_aim_yaw * 360);
                fflush(stdout);
                t = 0;
            }
        }
    }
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
