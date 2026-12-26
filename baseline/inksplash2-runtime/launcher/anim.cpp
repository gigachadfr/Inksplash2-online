// Animations: values that slide to their target, by widget id. The window is only drawn again while something moves
// (main.cpp asks moving() and ambient_on()).
#include "widgets.h"

#include <cmath>
#include <unordered_map>

namespace anim {
namespace {
struct V { float x = 0, v = 0; int frame = 0; };
std::unordered_map<ImGuiID, V> g;
float g_dt = 1 / 60.f;
double g_now = 0, g_t = 0, g_wake = 0;
Uint64 g_last = 0;
bool g_moving = false, g_ambient = false, g_calm = false;
int g_frame = 0;
}  // namespace

bool reduced() { return C.on("reduce_motion", false); }
void calm(bool on) { g_calm = on; }

void begin_frame(float fixed) {
    Uint64 n = SDL_GetTicksNS();
    double real = g_last ? (double)(n - g_last) / 1e9 : 1 / 60.0;
    g_dt = fixed > 0 ? fixed : (float)std::min(0.05, real);   // (after a pause, what slides does not jump)
    g_last = n;
    g_now += fixed > 0 ? fixed : real;   // (also the clock of the timers: the real time, even when the window sleeps)
    if (!reduced() && !g_calm) g_t += g_dt;
    g_moving = g_ambient = false;
    if (++g_frame % 2000 == 0)   // (values of widgets not seen for a while)
        for (auto it = g.begin(); it != g.end();) it = g_frame - it->second.frame > 2000 ? g.erase(it) : std::next(it);
}
float dt() { return g_dt; }
double now() { return g_now; }
float t() { return (float)g_t; }
void wake(float s) { g_wake = std::max(g_wake, g_now + s); }
bool moving() { return g_moving || g_now < g_wake; }
void ambient() { g_ambient = true; }
bool ambient_on() { return g_ambient && !reduced() && !g_calm; }

float from(ImGuiID id, float start, float target, float speed) {
    auto [it, made] = g.try_emplace(id);
    V& a = it->second;
    if (made) a.x = start;
    a.frame = g_frame;
    if (reduced()) return a.x = target;
    a.x += (target - a.x) * (1 - std::exp(-speed * g_dt));
    if (std::fabs(target - a.x) < 0.001f * std::max(1.f, std::fabs(target))) a.x = target;
    else g_moving = true;
    return a.x;
}
float to(ImGuiID id, float target, float speed) { return from(id, target, target, speed); }

float spring(ImGuiID id, float target, float k, float c) {
    auto [it, made] = g.try_emplace(id);
    V& a = it->second;
    if (made) a.x = target;
    a.frame = g_frame;
    if (reduced()) return a.x = target;
    float left = g_dt;
    while (left > 0) {
        float h = std::min(left, 1 / 240.f);
        a.v += (-k * (a.x - target) - c * a.v) * h;
        a.x += a.v * h;
        left -= h;
    }
    if (std::fabs(a.x - target) < 0.0015f && std::fabs(a.v) < 0.02f) a.x = target, a.v = 0;
    else g_moving = true;
    return a.x;
}
void set(ImGuiID id, float v) { g[id] = V{v, 0, g_frame}; }
}  // namespace anim

float ease_out(float x) { x = 1 - std::min(1.f, std::max(0.f, x)); return 1 - x * x * x; }
