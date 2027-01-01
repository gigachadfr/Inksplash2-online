// A battle seen from above: the players' paths, the ink on the ground, splats, falls and specials, 60 frames per second.
// The same data and rules as the website's viewer (server/.../static/replay.js). The stage and its ink are put together
// on another thread, only when they change, in one picture that the page draws turned towards the first team's base.
// Also a Salmon Run shift (server/.../coopreplay.go): its waves, the Salmonids and the eggs on top of the same things.
#include "shell.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <thread>

namespace {
const ImVec4 kTeam[2] = {ImVec4(1.f, 0.31f, 0.64f, 1), ImVec4(0.776f, 0.957f, 0.196f, 1)};
const ImVec4 kGrey(0.66f, 0.62f, 0.74f, 1);
const uint8_t kFlat[3] = {0x5d, 0x56, 0x6d};
ImVec4 white(float a = 1) { return ImVec4(1, 1, 1, a); }
// the teams' colours: this battle's own, as the game showed them (battles recorded before 2026-12-29: kTeam)
ImVec4 g_team[2] = {kTeam[0], kTeam[1]}, g_team_text[2] = {kTeam[0], kTeam[1]};   // (text: lighter when a dark one could not be read)
ImVec4 team_col(int t) { return t == 0 || t == 1 ? g_team[t] : kGrey; }
ImVec4 team_text(int t) { return t == 0 || t == 1 ? g_team_text[t] : kGrey; }
ImVec4 readable(ImVec4 t, float least) {   // (never too dark to be seen)
    for (int k = 0; k < 12 && t.x * 0.3f + t.y * 0.59f + t.z * 0.11f < least; k++) t = mix(t, ImVec4(1, 1, 1, 1), 0.12f);
    return t;
}
void team_colours(const J& c) {
    for (size_t i = 0; i < 2; i++) {
        unsigned v = 0;
        bool ok = c.size() == 2 && sscanf(c.at(0).str().c_str(), "#%6x", &v) == 1 && sscanf(c.at(1).str().c_str(), "#%6x", &v) == 1;
        g_team[i] = kTeam[i];
        if (ok && sscanf(c.at(i).str().c_str(), "#%6x", &v) == 1) g_team[i] = ImVec4((float)(v >> 16 & 255) / 255, (float)(v >> 8 & 255) / 255, (float)(v & 255) / 255, 1);
        g_team_text[i] = readable(g_team[i], 0.42f);
    }
}
// always the same "random" number for n: the same drops when a moment is seen again
float rnd(float n) { float x = std::sin(n * 127.1f + 11.7f) * 43758.5453f; return x - std::floor(x); }

// ---------------------------------------------------------------- the picture of the ground
struct Wanted {
    int side = 0;            // its longest side, in pixels
    bool simple = true, inked = true;
    int pic = -1;            // the ink's picture shown, and how much of the next one already
    float more = 0;
    bool operator==(const Wanted& o) const { return side == o.side && simple == o.simple && inked == o.inked && pic == o.pic && more == o.more; }
};
class Ground {
public:
    std::string map_file, relief_file, ink_data;   // (set before start)
    float area[4] = {}, ink_area[4] = {};
    int side = 0;                                  // the ink's cells per side
    struct Pic { int f; size_t a, b; };
    vector<Pic> pics;
    float tint[2][3] = {};                         // the teams' ink, 0..255
    struct Cover { float f, c[2]; };               // at frame f, the cells each team covers

    void read_ink() {   // "INK1", u16 side, u16 count, then per picture u16 frame, u32 size, data
        const uint8_t* d = (const uint8_t*)ink_data.data();
        size_t n = ink_data.size();
        if (n < 8 || memcmp(d, "INK1", 4)) return;
        side = d[4] | d[5] << 8;
        size_t count = d[6] | d[7] << 8, o = 8;
        for (size_t i = 0; i < count && o + 6 <= n; i++) {
            size_t size = d[o + 2] | d[o + 3] << 8 | (size_t)d[o + 4] << 16 | (size_t)d[o + 5] << 24;
            if (size > n - o - 6) break;
            pics.push_back({d[o] | d[o + 1] << 8, o + 6, o + 6 + size});
            o += 6 + size;
        }
        if (side < 8 || side > 2048) pics.clear();
    }
    void start() { thread_ = std::thread([this] { run(); }); }
    ~Ground() {
        {
            std::lock_guard<std::mutex> l(mu_);
            stop_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
    }
    void want(const Wanted& w) {
        std::lock_guard<std::mutex> l(mu_);
        if (w == want_) return;
        want_ = w;
        fresh_ = true;
        cv_.notify_all();
    }
    bool take(Bitmap& b, float shares[2]) {   // a new picture is ready
        std::lock_guard<std::mutex> l(mu_);
        if (!ready_) return false;
        ready_ = false;
        b = std::move(out_);
        shares[0] = shares_[0], shares[1] = shares_[1];
        return true;
    }
    bool take_curve(vector<Cover>& c) {
        std::lock_guard<std::mutex> l(mu_);
        if (curve_.empty()) return false;
        c = std::move(curve_);
        curve_.clear();
        return true;
    }
private:
    std::thread thread_;
    std::mutex mu_;
    std::condition_variable cv_;
    bool stop_ = false, fresh_ = false, ready_ = false;
    Wanted want_;
    Bitmap out_;
    float shares_[2] = {};
    vector<Cover> curve_;
    // (the thread's own)
    Bitmap map0_, relief0_, map_, relief_;
    vector<uint8_t> now_, next_;
    int at_ = -2, next_at_ = -1, made_ = 0;
    bool measured_ = false;

    void apply(vector<uint8_t>& cells, int i) {
        const uint8_t* b = (const uint8_t*)ink_data.data();
        size_t o = pics[(size_t)i].a, end = pics[(size_t)i].b, c = 0;
        while (o < end) {
            uint32_t v = 0;
            int s = 0;
            while (o < end && b[o] > 127 && s < 28) v |= (uint32_t)(b[o++] & 127) << s, s += 7;
            if (o < end) v |= (uint32_t)b[o++] << s;
            size_t run = v >> 2;
            if (c + run > cells.size()) run = cells.size() - c;
            if ((v & 3) < 3) memset(cells.data() + c, (int)(v & 3), run);
            c += run;
        }
    }
    void measure() {   // the whole battle, for the curve under the time line
        vector<uint8_t> cells((size_t)side * (size_t)side, 0);
        vector<Cover> c;
        for (size_t i = 0; i < pics.size(); i++) {
            apply(cells, (int)i);
            size_t n[3] = {};
            for (uint8_t v : cells) n[v < 3 ? v : 0]++;
            c.push_back({(float)pics[i].f, {(float)n[1], (float)n[2]}});
            std::lock_guard<std::mutex> l(mu_);
            if (stop_) return;
        }
        std::lock_guard<std::mutex> l(mu_);
        curve_ = std::move(c);
    }
    void ink_to(int i) {   // now_: picture i; next_: the one after
        if (i == at_) return;
        if (i == next_at_ && i >= 0) now_ = next_;
        else {
            now_.assign((size_t)side * (size_t)side, 0);
            for (int t = 0; t <= i; t++) apply(now_, t);
        }
        at_ = i;
        next_at_ = -1;
        next_ = now_;
        if (i + 1 < (int)pics.size()) apply(next_, i + 1), next_at_ = i + 1;
    }
    void compose(const Wanted& w, Bitmap& out, float shares[2]) {
        if (map_.w == 0 || made_ != w.side) {
            made_ = w.side;
            map_ = bitmap_shrink(map0_, w.side);
            relief_ = bitmap_shrink(relief0_, w.side);
        }
        out = map_;
        bool inked = w.inked && !pics.empty();
        int W = map_.w, H = map_.h;
        shares[0] = shares[1] = -1;
        struct At { int a, b; float f; };
        vector<At> ax((size_t)W), ay((size_t)H);
        if (inked) {
            ink_to(w.pic);
            auto axis = [&](vector<At>& v, int n, float a0, float a1, float i0, float i1) {
                for (int k = 0; k < n; k++) {
                    float u = ((a0 + ((float)k + 0.5f) / (float)n * (a1 - a0)) - i0) / (i1 - i0) * (float)side - 0.5f, fl = std::floor(u);
                    v[(size_t)k] = {std::clamp((int)fl, 0, side - 1), std::clamp((int)fl + 1, 0, side - 1), u - fl};
                }
            };
            axis(ax, W, area[0], area[2], ink_area[0], ink_area[2]);
            axis(ay, H, area[1], area[3], ink_area[1], ink_area[3]);
            size_t n0[3] = {}, n1[3] = {};
            for (uint8_t c : now_) n0[c < 3 ? c : 0]++;
            for (uint8_t c : next_) n1[c < 3 ? c : 0]++;
            for (int t = 0; t < 2; t++) shares[t] = (float)n0[t + 1] + ((float)n1[t + 1] - (float)n0[t + 1]) * w.more;
        }
        const bool flat = w.simple && relief_.w == W && relief_.h == H, over = relief_.w == W && relief_.h == H && (w.simple || inked);
        const auto& tc = tint;
        for (int y = 0; y < H; y++) {
            uint8_t* p = &out.px[(size_t)y * (size_t)W * 4];
            const uint8_t* rl = over ? &relief_.px[(size_t)y * (size_t)W * 4] : nullptr;
            const uint8_t *r0 = nullptr, *r1 = nullptr, *q0 = nullptr, *q1 = nullptr;
            float fy = 0;
            if (inked) {
                size_t S = (size_t)side;
                r0 = &now_[(size_t)ay[(size_t)y].a * S], r1 = &now_[(size_t)ay[(size_t)y].b * S];
                q0 = &next_[(size_t)ay[(size_t)y].a * S], q1 = &next_[(size_t)ay[(size_t)y].b * S];
                fy = ay[(size_t)y].f;
            }
            for (int x = 0; x < W; x++, p += 4) {
                if (p[3] < 4) continue;
                if (flat) p[0] = kFlat[0], p[1] = kFlat[1], p[2] = kFlat[2];
                if (inked) {
                    const At& k = ax[(size_t)x];
                    uint8_t c[8] = {r0[k.a], r0[k.b], r1[k.a], r1[k.b], q0[k.a], q0[k.b], q1[k.a], q1[k.b]};
                    float cov[2] = {0, 0};
                    if (c[0] == c[1] && c[0] == c[2] && c[0] == c[3] && !memcmp(c, c + 4, 4)) {
                        if (c[0] == 1 || c[0] == 2) cov[c[0] - 1] = 1;
                    } else {
                        const float wt[4] = {(1 - k.f) * (1 - fy), k.f * (1 - fy), (1 - k.f) * fy, k.f * fy};
                        for (int j = 0; j < 4; j++) {
                            if (c[j] == 1 || c[j] == 2) cov[c[j] - 1] += wt[j] * (1 - w.more);
                            if (c[j + 4] == 1 || c[j + 4] == 2) cov[c[j + 4] - 1] += wt[j] * w.more;
                        }
                    }
                    float sum = cov[0] + cov[1];
                    if (sum > 0.01f) {   // (a clear edge, a little darker: ink rather than a blurred tint)
                        float e = std::clamp((sum - 0.30f) / 0.30f, 0.f, 1.f), rim = 0.80f + 0.20f * std::clamp((sum - 0.55f) / 0.35f, 0.f, 1.f), m = cov[0] / sum, light = 0;
                        if (sum < 0.98f) {   // (thick ink: light on its upper left edge, dark on the other)
                            auto in = [&](int j) { return w.more < 0.5f ? c[j] == 1 || c[j] == 2 : c[j + 4] == 1 || c[j + 4] == 2; };
                            light = (float)(in(1) + in(3) - in(0) - in(2) + in(2) + in(3) - in(0) - in(1)) * 0.25f;
                        }
                        rim += light > 0 ? light * 0.45f : light * 0.12f;
                        m = std::clamp((m - 0.35f) / 0.30f, 0.f, 1.f);
                        e = e * e * (3 - 2 * e);
                        for (int j = 0; j < 3; j++) p[j] = (uint8_t)((float)p[j] + (std::min(255.f, (tc[1][j] + (tc[0][j] - tc[1][j]) * m) * rim) - (float)p[j]) * e);
                    }
                }
                if (rl) {
                    const uint8_t* q = rl + (size_t)x * 4;
                    if (int a = q[3])
                        for (int j = 0; j < 3; j++) p[j] = (uint8_t)((p[j] * (255 - a) + q[j] * a + 127) / 255);
                }
            }
        }
    }
    void run() {
        map0_ = bitmap_from_file(map_file);
        if (!relief_file.empty()) relief0_ = bitmap_from_file(relief_file);
        if (relief0_.w != map0_.w || relief0_.h != map0_.h) relief0_ = Bitmap();
        for (;;) {
            Wanted w;
            {
                std::unique_lock<std::mutex> l(mu_);
                cv_.wait(l, [this] { return stop_ || (fresh_ && want_.side > 0); });
                if (stop_) return;
                w = want_;
                fresh_ = false;
            }
            if (!map0_.w) return;
            Bitmap b;
            float s[2];
            compose(w, b, s);
            {
                std::lock_guard<std::mutex> l(mu_);
                out_ = std::move(b);
                shares_[0] = s[0], shares_[1] = s[1];
                ready_ = true;
            }
            SDL_Event e{};
            e.type = SDL_EVENT_USER;
            SDL_PushEvent(&e);
            if (!measured_ && !pics.empty()) measured_ = true, measure(), SDL_PushEvent(&e);
        }
    }
};

// ---------------------------------------------------------------- the battle
struct FV { float f, v; };
struct Pos { float f, x, z; };
struct Player {
    int slot = 0, team = -1;
    uint64_t pid = 0;
    int64_t weapon = 0;
    string name;
    vector<Pos> pos;
    vector<FV> painted, ink, special;
    vector<std::pair<float, float>> down, supers;
    struct Span { float f, to; };
    struct Jump { float f, up, to; };
    vector<Span> squid;    // in the form of a squid
    vector<Jump> jumps;    // super jumps: asked for, in the air, landed
    vector<float> scored;
    vector<FV> golden, power, carry, weapons;   // (a shift's)
    int64_t special_id = 0;
};
struct Event { float f; char t; int s, o; string w; int v = 0; };   // t: h hit, d death, w water, o out, s special; a shift: e eggs (v), b boss (v its number), W wave (v), C wave cleared
struct Wave { int n; float start, end; int quota, tide, event; vector<FV> got; };
struct Actor { string kind; int boss; float from, to; vector<Pos> pos; };   // a Salmonid, a golden egg, the basket
struct Battle {
    uint64_t id = 0;
    int stage = -1;
    string rule;
    int64_t start = 0;
    float frames = 0;
    vector<Player> all;
    vector<Event> events, list;    // list: those told on the right
    int turn[4] = {1, 0, 0, 1};    // across = a x + b z, down = c x + d z
    float bw = 1, bh = 1;
    ImVec2 mid;                    // the place shown in the middle
    bool coop = false;             // a Salmon Run shift
    vector<Wave> waves;
    vector<Actor> actors;
    string missing;
    bool has_map = false, has_ink = false, has_relief = false;
    float area[4] = {}, ink_area[4] = {}, land = 0;
    int waiting = 0;
    std::unique_ptr<Ground> ground;
    SDL_Texture* tex = nullptr;
    float shares[2] = {-1, -1};
    vector<Ground::Cover> curve;
    ~Battle() { if (tex) SDL_DestroyTexture(tex); }
    const Player* by(int slot) const {
        for (auto& p : all)
            if (p.slot == slot) return &p;
        return nullptr;
    }
};
std::unique_ptr<Battle> g_b;
float g_frame = 0;
bool g_playing = false, g_paths = false, g_ink = true;
int g_speed = 0, g_style = 0;
double g_flash = -10, g_ended = -10;
const char* g_flash_icon = ICO_PLAY;

template <class L> int at_or_before(const L& l, float f) {   // index of the last entry at or before frame f, -1: none
    int a = 0, b = (int)l.size();
    while (a < b) {
        int m = (a + b) / 2;
        if (l[(size_t)m].f <= f) a = m + 1;
        else b = m;
    }
    return a - 1;
}
float value(const vector<FV>& l, float f) {
    if (l.empty()) return 0;
    int i = at_or_before(l, f);
    if (i < 0) return l[0].v;
    if ((size_t)i + 1 >= l.size() || l[(size_t)i + 1].f == l[(size_t)i].f) return l[(size_t)i].v;
    const FV &a = l[(size_t)i], &b = l[(size_t)i + 1];
    return a.v + (b.v - a.v) * (f - a.f) / (b.f - a.f);
}
float step(const vector<FV>& l, float f) {   // (a number that jumps)
    int i = at_or_before(l, f);
    return i < 0 ? 0 : l[(size_t)i].v;
}
ImVec2 position(const Player& p, float f) {
    int i = at_or_before(p.pos, f);
    if (i < 0) return ImVec2(p.pos[0].x, p.pos[0].z);
    const Pos& a = p.pos[(size_t)i];
    if ((size_t)i + 1 >= p.pos.size() || p.pos[(size_t)i + 1].f == a.f) return ImVec2(a.x, a.z);
    const Pos& b = p.pos[(size_t)i + 1];
    float d = b.f - a.f, k = (f - a.f) / d;
    // a curve through the recorded positions (a straight line over long gaps and jumps back to the base)
    if (i > 0 && (size_t)i + 2 < p.pos.size() && d <= 90) {
        const Pos &q = p.pos[(size_t)i - 1], &n = p.pos[(size_t)i + 2];
        auto near = [](const Pos& u, const Pos& v) { return v.f > u.f && v.f - u.f <= 90 && std::fabs(v.x - u.x) <= 250 && std::fabs(v.z - u.z) <= 250; };
        if (near(q, a) && near(a, b) && near(b, n)) {
            float k2 = k * k, k3 = k2 * k, h0 = 2 * k3 - 3 * k2 + 1, h1 = k3 - 2 * k2 + k, h2 = 3 * k2 - 2 * k3, h3 = k3 - k2, u = d / (b.f - q.f), w = d / (n.f - a.f);
            return ImVec2(h0 * a.x + h1 * (b.x - q.x) * u + h2 * b.x + h3 * (n.x - a.x) * w, h0 * a.z + h1 * (b.z - q.z) * u + h2 * b.z + h3 * (n.z - a.z) * w);
        }
    }
    return ImVec2(a.x + (b.x - a.x) * k, a.z + (b.z - a.z) * k);
}
// where p goes around frame f (on the screen, a unit vector): the last clear movement, else the middle of the stage
ImVec2 heading(const Player& p, float f, const int* t) {
    for (int b = 0; b < 300; b += 15) {
        ImVec2 u = position(p, f - (float)b - 8), v = position(p, f - (float)b + 8);
        float dx = v.x - u.x, dz = v.y - u.y, d = std::sqrt(dx * dx + dz * dz);
        if (d > 3 && d < 300) return ImVec2(((float)t[0] * dx + (float)t[1] * dz) / d, ((float)t[2] * dx + (float)t[3] * dz) / d);
    }
    return ImVec2(p.team ? -1.f : 1.f, 0);
}
bool firing(const Player& p, float f) { return !p.ink.empty() && value(p.ink, f + 12) - value(p.ink, f - 12) < -0.012f; }   // (the tank goes down)
bool is_down(const Player& p, float f) {
    for (auto& d : p.down)
        if (f >= d.first && f < d.second) return true;
    return false;
}
int64_t weapon_at(const Player& p, float f) {   // (a shift: another one each wave)
    return p.weapons.empty() ? p.weapon : (int64_t)p.weapons[(size_t)std::max(0, at_or_before(p.weapons, f))].v;
}
string clock_text(float f) {
    int s = (int)(f / 60);
    char b[16];
    snprintf(b, sizeof b, "%d:%02d", s / 60, s % 60);
    return b;
}
const int kTurns[4][4] = {{1, 0, 0, 1}, {0, -1, 1, 0}, {-1, 0, 0, -1}, {0, 1, -1, 0}};
void layout_shift(Battle& b) {   // (no bases that face each other: all that was walked, the longer side across)
    float x0 = 1e9f, z0 = 1e9f, x1 = -1e9f, z1 = -1e9f, first = b.waves.empty() ? 0 : b.waves[0].start;
    auto see = [&](const Pos& k) { x0 = std::min(x0, k.x), x1 = std::max(x1, k.x), z0 = std::min(z0, k.z), z1 = std::max(z1, k.z); };
    for (auto& p : b.all)
        for (auto& k : p.pos)
            if (k.f >= first) see(k);
    for (auto& a : b.actors)
        for (auto& k : a.pos) see(k);
    if (x1 < x0) x0 = z0 = -1000, x1 = z1 = 1000;
    x0 -= 90, z0 -= 90, x1 += 90, z1 += 90;
    if (b.area[2] > b.area[0]) x0 = std::max(x0, b.area[0]), z0 = std::max(z0, b.area[1]), x1 = std::min(x1, b.area[2]), z1 = std::min(z1, b.area[3]);
    float w = std::max(150.f, x1 - x0) / 2, h = std::max(150.f, z1 - z0) / 2;
    bool turned = h > w * 1.1f;
    std::copy(kTurns[turned], kTurns[turned] + 4, b.turn);
    if (turned) std::swap(w, h);
    b.bw = w, b.bh = std::max(h, w * 0.42f);
    b.mid = ImVec2((x0 + x1) / 2, (z0 + z1) / 2);
}
void layout(Battle& b) {   // a quarter turn that puts the first team's base on the left, like the game's own map
    float base[2][3] = {}, x0 = 1e9f, z0 = 1e9f, x1 = -1e9f, z1 = -1e9f;
    for (auto& p : b.all) {
        if (p.pos.empty() || p.team < 0) continue;
        if (p.team < 2) base[p.team][0] += p.pos[0].x, base[p.team][1] += p.pos[0].z, base[p.team][2]++;
        for (auto& k : p.pos) x0 = std::min(x0, k.x), x1 = std::max(x1, k.x), z0 = std::min(z0, k.z), z1 = std::max(z1, k.z);
    }
    float dx, dz;
    if (base[0][2] > 0 && base[1][2] > 0) dx = base[1][0] / base[1][2] - base[0][0] / base[0][2], dz = base[1][1] / base[1][2] - base[0][1] / base[0][2];
    else if (base[0][2] > 0) dx = -base[0][0] / base[0][2], dz = -base[0][1] / base[0][2];
    else dx = base[1][0] / std::max(1.f, base[1][2]), dz = base[1][1] / std::max(1.f, base[1][2]);
    const int* best = kTurns[0];
    for (auto& t : kTurns)
        if ((float)t[0] * dx + (float)t[1] * dz > (float)best[0] * dx + (float)best[1] * dz) best = t;
    std::copy(best, best + 4, b.turn);
    float rx = std::max(std::fabs(x0), std::fabs(x1)) + 90, rz = std::max(std::fabs(z0), std::fabs(z1)) + 90;
    b.bw = (float)std::abs(best[0]) * rx + (float)std::abs(best[1]) * rz;
    b.bh = std::max((float)std::abs(best[2]) * rx + (float)std::abs(best[3]) * rz, b.bw * 0.42f);
}
void files_ready(uint64_t id) {
    if (!g_b || g_b->id != id || --g_b->waiting > 0) return;
    std::error_code ec;
    Ground& g = *g_b->ground;
    if (!fs::exists(u8path(g.map_file), ec)) { g_b->has_map = false; return; }
    if (!g.relief_file.empty() && !fs::exists(u8path(g.relief_file), ec)) g.relief_file.clear();
    g_b->has_relief = !g.relief_file.empty();
    if (g_b->has_ink) {
        g.ink_data = read_file(state("cache/web/ink-" + std::to_string(id) + ".bin"), 16 << 20);
        g.read_ink();
        g_b->has_ink = !g.pics.empty();
    }
    g.start();
}
void fetch(uint64_t id, const string& what, const string& name) {
    std::error_code ec;
    string f = state("cache/web/" + name);
    g_b->waiting++;
    if (fs::exists(u8path(f), ec)) { files_ready(id); return; }
    net::file("/api/app/replay/" + std::to_string(id) + "/" + what, f, [id](int) { files_ready(id); });
}
void open_battle(uint64_t id, const J& d) {
    g_b = std::make_unique<Battle>();
    Battle& b = *g_b;
    b.id = id;
    b.stage = (int)d["stage_id"].i(-1);
    b.rule = d["rule"].str();
    b.start = iso_time(d["start"].str());
    b.frames = (float)d["frames"].num();
    team_colours(d["colours"]);
    auto series = [](const J& l) {
        vector<FV> v;
        for (auto& x : l.a) v.push_back({(float)x.at(0).num(), (float)x.at(1).num()});
        return v;
    };
    for (auto& x : d["players"].a) {
        Player p;
        p.slot = (int)x["slot"].i(), p.team = (int)x["team"].i(-1), p.pid = x["pid"].u(), p.weapon = x["weapon_id"].i(-1), p.name = x["name"].str();
        for (auto& k : x["pos"].a) p.pos.push_back({(float)k.at(0).num(), (float)k.at(1).num(), (float)k.at(3).num()});
        p.painted = series(x["painted"]), p.ink = series(x["ink"]), p.special = series(x["special"]);
        for (auto& k : x["squid"].a) p.squid.push_back({(float)k.at(0).num(), (float)k.at(1).num()});
        for (auto& k : x["jumps"].a) p.jumps.push_back({(float)k.at(0).num(), (float)k.at(1).num(), (float)k.at(2).num()});
        if (const J& c = x["coop"]) p.golden = series(c["golden"]), p.power = series(c["power"]), p.carry = series(c["carry"]), p.weapons = series(c["weapons"]), p.special_id = c["special_id"].i();
        if (p.pos.empty()) b.missing += (b.missing.empty() ? "" : ", ") + p.name;
        b.all.push_back(std::move(p));
    }
    std::map<int, int> open;   // (slot -> the death still running)
    for (auto& e : d["events"].a) {
        string t = e["t"].str();
        float f = (float)e["f"].num();
        int s = (int)e["s"].i(-1), o = (int)e["o"].i(-1);
        Player *p = nullptr, *q = nullptr;
        for (auto& x : b.all) {
            if (x.slot == s) p = &x;
            if (x.slot == o) q = &x;
        }
        if (char c = t == "egg" ? 'e' : t == "boss" ? 'b' : t == "wave" ? 'W' : t == "clear" ? 'C' : 0) {
            b.list.push_back({f, c, s, o, "", (int)e["v"].num()});
            continue;
        }
        char k = t == "hit" ? 'h' : t == "death" ? 'd' : t == "water" ? 'w' : t == "out" ? 'o' : t == "special" ? 's' : 0;
        if (k) b.events.push_back({f, k, s, o, e["w"].str()});
        if (k && k != 'h') b.list.push_back(b.events.back());
        if (!p) continue;
        if (k == 'd' || k == 'w' || k == 'o') {
            if (!open.count(s)) open[s] = (int)p->down.size(), p->down.push_back({f, b.frames + 1});
            if (k == 'd' && q) q->scored.push_back(f);
        } else if (t == "spawn" && open.count(s)) p->down[(size_t)open[s]].second = f, open.erase(s);
        else if (k == 's') p->supers.push_back({f, b.frames});
        else if (t == "special_end" && !p->supers.empty()) p->supers.back().second = f;
    }
    const J& m = d["map"];
    b.has_map = (bool)m;
    b.has_ink = b.has_map && !d["ink"].str().empty();
    b.land = (float)m["ground"].num();
    for (size_t i = 0; i < 4; i++) b.area[i] = (float)m["area"].at(i).num(), b.ink_area[i] = (float)d["ink_area"].at(i).num();
    if (const J& c = d["coop"]) {
        b.coop = true;
        for (auto& x : c["waves"].a) b.waves.push_back({(int)x["n"].i(), (float)x["start"].num(), (float)x["end"].num(), (int)x["quota"].i(), (int)x["tide"].i(-1), (int)x["event"].i(), series(x["got"])});
        for (auto& x : c["actors"].a) {
            Actor a{x["k"].str(), (int)x["b"].i(), (float)x["from"].num(), (float)x["to"].num(), {}};
            const J& l = x["pos"];
            for (size_t i = 0; i + 2 < l.size(); i += 3) a.pos.push_back({(float)l.at(i).num(), (float)l.at(i + 1).num(), (float)l.at(i + 2).num()});
            if (!a.pos.empty()) b.actors.push_back(std::move(a));
        }
        layout_shift(b);
    } else layout(b);
    if (b.has_map) {
        b.ground = std::make_unique<Ground>();
        string key = "map-", raw = m["code"].str() + "-" + m["ver"].str();
        for (char c : raw) key += isalnum((unsigned char)c) || c == '-' ? c : '_';
        b.ground->map_file = state("cache/web/" + key + ".png");
        bool relief = !m["relief"].str().empty();
        if (relief) b.ground->relief_file = state("cache/web/" + key + "-relief.png");
        std::copy(b.area, b.area + 4, b.ground->area);
        for (int i = 0; i < 2; i++) b.ground->tint[i][0] = g_team[i].x * 255, b.ground->tint[i][1] = g_team[i].y * 255, b.ground->tint[i][2] = g_team[i].z * 255;
        std::copy(b.ink_area, b.ink_area + 4, b.ground->ink_area);
        b.waiting = 1;   // (until every request is made)
        fetch(id, "map", key + ".png");
        if (relief) fetch(id, "relief", key + "-relief.png");
        if (b.has_ink) fetch(id, "ink", "ink-" + std::to_string(id) + ".bin");
        files_ready(id);
    }
}
void seek(float f) {
    float was = g_frame, end = g_b ? g_b->frames : 0.f;
    g_frame = std::clamp(f, 0.f, end);
    if (g_frame >= end && was < end) g_ended = anim::now(), anim::wake(1.2f);
    anim::wake(0.3f);
}
void play(bool on) {
    if (g_b && on && g_frame >= g_b->frames) g_frame = 0;
    g_playing = on;
    g_flash = anim::now();
    g_flash_icon = on ? ICO_PLAY : ICO_PAUSE;
    anim::wake(0.8f);
}

// ---------------------------------------------------------------- drawing
struct View {
    ImVec2 c;
    float k;
    const int* t;
    ImVec2 m;   // (the place in the middle)
    ImVec2 at(ImVec2 p) const { p.x -= m.x, p.y -= m.y; return ImVec2(c.x + ((float)t[0] * p.x + (float)t[1] * p.y) * k, c.y + ((float)t[2] * p.x + (float)t[3] * p.y) * k); }
};
void trail(ImDrawList* dl, const View& v, const Player& p, float from, float to, float a, float w) {
    static vector<ImVec2> pts;
    ImU32 c = U(team_col(p.team), a);
    pts.clear();
    auto flush = [&] {
        if (pts.size() > 1) dl->AddPolyline(pts.data(), (int)pts.size(), c, w, 0);
        pts.clear();
    };
    auto add = [&](float f, ImVec2 q) {
        if (is_down(p, f)) { flush(); return; }
        ImVec2 s = v.at(q);
        if (pts.empty() || std::fabs(s.x - pts.back().x) + std::fabs(s.y - pts.back().y) > px(1.5f)) pts.push_back(s);
    };
    add(std::max(from, p.pos[0].f), position(p, from));
    for (size_t i = (size_t)std::max(0, at_or_before(p.pos, from)) + 1; i < p.pos.size() && p.pos[i].f <= to; i++)
        if (p.pos[i].f > from) add(p.pos[i].f, ImVec2(p.pos[i].x, p.pos[i].z));
    add(to, position(p, to));
    flush();
}
bool covered(const Battle& b, float s[2]) {   // the part of the ground under each team's ink, 0..1
    if (b.shares[0] < 0 || b.land <= 0 || !b.ground || !b.ground->side) return false;
    float cell = (b.ink_area[2] - b.ink_area[0]) * (b.ink_area[3] - b.ink_area[1]) / (float)(b.ground->side * b.ground->side);
    for (int i = 0; i < 2; i++) s[i] = b.shares[i] * cell / b.land;
    if (float all = s[0] + s[1]; all > 1) s[0] /= all, s[1] /= all;   // (the ink is a little wider than the ground under it)
    return true;
}
void lined_text(ImDrawList* dl, ImVec2 o, const ImVec4& c, const string& t, float a = 1, float w = 1.8f) {   // with a dark line around
    for (int i = 0; i < 8; i++) {
        float an = (float)i * 0.785f;
        text_at(dl, ImVec2(o.x + std::cos(an) * px(w), o.y + std::sin(an) * px(w)), U(ImVec4(0.06f, 0.047f, 0.086f, 0.85f * a)), t);
    }
    text_at(dl, o, U(c, a), t);
}
// shots that hit: drops from one player to the other. t: 0..1
void jet(ImDrawList* dl, ImVec2 a, ImVec2 b, const ImVec4& c, float t, float seed, float R) {
    for (int i = 0; i < 9; i++) {
        float n = (float)i, k = t * 1.5f - n * 0.06f;
        if (k < 0 || k > 1) continue;
        dl->AddCircleFilled(ImVec2(a.x + (b.x - a.x) * k + (rnd(seed + n) - 0.5f) * R * 0.5f, a.y + (b.y - a.y) * k + (rnd(seed + n + 40) - 0.5f) * R * 0.5f), R * (0.16f + 0.16f * rnd(seed + n + 80)), U(c));
    }
    if (t > 0.45f) dl->AddCircle(b, R * (0.9f + t * 0.8f), U(c, 1 - t), 40, px(3));
}
// the ink a player shoots: drops that leave the weapon, one every 3 frames
void spray(ImDrawList* dl, const View& v, const Player& p, float R) {
    float b = std::floor(g_frame / 3) * 3;
    for (int i = 0; i < 9; i++) {
        float f = b - (float)i * 3, age = (g_frame - f) / 27;
        if (f < 0 || age > 1) continue;
        ImVec2 h = heading(p, f, v.t), s = v.at(position(p, f));
        float side = (rnd(f + (float)p.slot * 50) - 0.5f) * 0.7f, r = R * (1.1f + age * 2.3f);
        dl->AddCircleFilled(ImVec2(s.x + (h.x - h.y * side) * r, s.y + (h.y + h.x * side) * r), R * (0.30f - 0.14f * age) * (0.7f + 0.6f * rnd(f + 9)), U(team_col(p.team), 1 - age * age));
    }
}
// a splat: a splash of the other team's ink, drops around it. d: frames since
void burst(ImDrawList* dl, ImVec2 s, const ImVec4& c, float d, float seed, float R) {
    float grow = 1 - std::pow(1 - std::min(1.f, d / 14), 3.f), fade = std::min(1.f, (260 - d) / 110);
    if (fade <= 0) return;
    const int n = 11;
    ImVec2 pt[n * 2];
    for (int k = 0; k < n * 2; k++) {
        float a = (float)k / (n * 2) * 6.2832f, r = R * grow * (k % 2 ? 1.05f + 0.25f * rnd(seed + (float)k) : 1.6f + 1.1f * rnd(seed + (float)k));
        pt[k] = ImVec2(s.x + std::cos(a) * r, s.y + std::sin(a) * r);
    }
    dl->PathClear();
    dl->PathLineTo(pt[0]);
    for (int k = 1; k <= n * 2; k++) {   // (sides that bend towards the middle)
        ImVec2 u = pt[k - 1], w = pt[k % (n * 2)], m((u.x + w.x) / 2, (u.y + w.y) / 2);
        dl->PathBezierQuadraticCurveTo(ImVec2(m.x + (s.x - m.x) * 0.16f, m.y + (s.y - m.y) * 0.16f), w, 5);
    }
    dl->PathFillConcave(U(c, fade * 0.95f));
    for (int i = 0; i < 8; i++) {
        float j = (float)i, a = rnd(seed + j * 3) * 6.28f, r = R * (1.6f + 2.6f * rnd(seed + j * 5)) * grow;
        dl->AddCircleFilled(ImVec2(s.x + std::cos(a) * r, s.y + std::sin(a) * r), R * (0.14f + 0.2f * rnd(seed + j * 7)), U(c, fade * 0.95f));
    }
    for (int l = g_b->coop ? 2 : 0; l < 2; l++) {   // (a cross; a shift: the lifebuoy is there)
        float w = l ? px(3.5f) : px(7), z = px(l ? 6 : 7);
        ImU32 col = U(l ? white() : ImVec4(0.06f, 0.047f, 0.086f, 0.85f), fade);
        dl->AddLine(ImVec2(s.x - z, s.y - z), ImVec2(s.x + z, s.y + z), col, w);
        dl->AddLine(ImVec2(s.x + z, s.y - z), ImVec2(s.x - z, s.y + z), col, w);
    }
}
// ---------------------------------------------------------------- squids, super jumps, splats (as on the site: static/replay.js)
ImVec4 pale(ImVec4 c, float k) { return ImVec4(c.x + (1 - c.x) * k, c.y + (1 - c.y) * k, c.z + (1 - c.z) * k, c.w); }
// a squid seen from above: a which way (radians), r its size, wag how its arms wave (-1..1)
void squid(ImDrawList* dl, ImVec2 s, float a, float r, const ImVec4& c, float wag, float alpha) {
    const float ca = std::cos(a) * r, sa = std::sin(a) * r;
    auto at = [&](float x, float y) { return ImVec2(s.x + x * ca - y * sa, s.y + x * sa + y * ca); };
    const float q[][4] = {{1.05f, -.5f, .52f, -1.02f}, {.3f, -.98f, .3f, -.56f}, {-.1f, -.72f, -.5f, -.56f},   // a fin, the neck
                          {-1, -.62f + wag * .2f, -1.5f, -.66f + wag * .34f}, {-1.25f, -.3f + wag * .2f, -.86f, -.26f + wag * .1f},   // the long arm, back to the body
                          {-1.1f, wag * .2f, -1.22f, wag * .3f}, {-1.02f, .14f + wag * .15f, -.86f, .26f + wag * .1f},                // the short ones
                          {-1.25f, .3f + wag * .2f, -1.5f, .66f + wag * .34f}, {-1, .62f + wag * .2f, -.5f, .56f},
                          {-.1f, .72f, .3f, .56f}, {.3f, .98f, .52f, 1.02f}, {1.05f, .5f, 1.55f, 0}};
    for (int l = 0; l < 2; l++) {
        dl->PathClear();
        dl->PathLineTo(at(1.55f, 0));
        for (auto& k : q) dl->PathBezierQuadraticCurveTo(at(k[0], k[1]), at(k[2], k[3]), 5);
        dl->_Path.pop_back();   // (the tip again)
        std::reverse(dl->_Path.begin(), dl->_Path.end());   // (ImGui fills clockwise shapes only)
        if (l) dl->PathFillConcave(U(c, alpha));
        else dl->PathStroke(U(ImVec4(0.063f, 0.047f, 0.086f, 0.85f), alpha), r * 0.3f, ImDrawFlags_Closed);
    }
    for (float k : {-1.f, 1.f}) {
        dl->AddEllipseFilled(at(-.06f, k * .27f), ImVec2(r * .25f, r * .21f), U(white(), alpha), a, 20);
        dl->AddCircleFilled(at(.02f, k * .25f), r * .11f, U(ImVec4(0.09f, 0.063f, 0.12f, 1), alpha), 12);
    }
}
float form(const Player& p, float f) {   // how much of a squid p is at frame f, 0..1: the change takes 8 frames
    int i = at_or_before(p.squid, f);
    return i < 0 ? 0 : std::clamp(std::min((f - p.squid[(size_t)i].f) / 8, 1 - (f - p.squid[(size_t)i].to) / 8), 0.f, 1.f);
}
const Player::Jump* jump(const Player& p, float f, float after = 0) {   // the super jump p is in; until after it, too
    int i = at_or_before(p.jumps, f);
    return i >= 0 && f < p.jumps[(size_t)i].to + after ? &p.jumps[(size_t)i] : nullptr;
}
float aloft(const Player::Jump& j, float f) { float k = (f - j.up) / std::max(1.f, j.to - j.up); return k <= 0 || k >= 1 ? 0 : 4 * k * (1 - k); }   // its height, 0..1
float leap_height(const View& v, const Player& p, const Player::Jump& j, float R) {   // the top of its way, in pixels
    ImVec2 a = v.at(position(p, j.up)), b = v.at(position(p, j.to));
    return std::hypot(b.x - a.x, b.y - a.y) * 0.18f + R * 2.2f;
}
// a squid that swims: waves that widen behind it
void wake(ImDrawList* dl, const View& v, const Player& p, float R, float k) {
    const ImVec4 c = pale(team_col(p.team), 0.6f);
    float b = std::floor(g_frame / 7) * 7;
    for (int i = 0; i < 5; i++) {
        float f = b - (float)i * 7, age = (g_frame - f) / 35;
        if (f < 0 || age >= 1 || form(p, f) < 0.5f || is_down(p, f) || jump(p, f)) continue;
        ImVec2 o = position(p, f), q = position(p, f - 6);
        if (std::hypot(o.x - q.x, o.y - q.y) < 4) continue;   // (it does not move)
        ImVec2 s = v.at(o), h = heading(p, f, v.t);
        float an = std::atan2(h.y, h.x), r = R * (0.7f + age * 1.15f);
        for (float w : {-1.f, 1.f}) {
            dl->PathClear();
            dl->PathArcTo(s, r, an + w * 1.15f, an + w * 2.5f, 14);
            dl->PathStroke(U(c, (1 - age) * 0.85f * k), px(2.6f * (1 - age) + 0.6f), 0);
        }
        dl->AddCircleFilled(ImVec2(s.x + (rnd(f) - 0.5f) * R * 1.9f, s.y + (rnd(f + 3) - 0.5f) * R * 1.9f), R * 0.2f * (1 - age), U(team_col(p.team), (1 - age) * 0.85f * k));
    }
}
// a super jump on the ground: the place it lands at, its way, the landing
void leap(ImDrawList* dl, const View& v, const Player& p, const Player::Jump& j, float R) {
    const ImVec4 c = team_col(p.team), light = pale(c, 0.6f);
    ImVec2 a = v.at(position(p, j.up)), b = v.at(position(p, j.to));
    float d = g_frame - j.to, high = leap_height(v, p, j, R);
    if (d < 0) {
        float in = std::min(1.f, (g_frame - j.f) / 12), z = R * 1.55f;   // (the game's own sign: a ring that turns, arrows that close in)
        dl->AddCircle(b, z, U(ImVec4(0.063f, 0.047f, 0.086f, 0.7f), in), 48, px(6));
        for (int i = 0; i < 9; i++) {
            float an = (float)i * 0.698f + g_frame / 2.5f / z * px(1);
            dl->PathClear();
            dl->PathArcTo(b, z, an, an + 0.45f, 6);
            dl->PathStroke(U(light, in), px(3), 0);
        }
        float k = std::fmod(g_frame, 30.f) / 30, x = R * (1.25f - 0.6f * k);
        for (int i = 0; i < 4; i++) {
            float an = 0.7854f + (float)i * 1.5708f, ca = std::cos(an), sa = std::sin(an);
            auto at = [&](float u, float w) { return ImVec2(b.x + u * ca - w * sa, b.y + u * sa + w * ca); };
            dl->AddTriangleFilled(at(x - R * 0.42f, 0), at(x, -R * 0.3f), at(x, R * 0.3f), U(light, in * (1 - k * 0.6f)));
        }
        if (g_frame < j.up) {   // it gathers its strength: rings that close on it
            k = (g_frame - j.f) / std::max(1.f, j.up - j.f);
            for (int i = 0; i < 3; i++) {
                x = std::fmod(k * 2.4f + (float)i / 3, 1.f);
                dl->AddCircle(a, R * (3.1f - 2.2f * x), U(light, x * 0.9f), 48, px(1 + 2.5f * x));
            }
            return;
        }
        const int n = 26;   // its way through the air, behind it
        float h = (g_frame - j.up) / std::max(1.f, j.to - j.up);
        for (int i = 0; i < n; i++) {
            k = h - (float)i * 0.016f;
            if (k <= 0) break;
            ImVec2 s = v.at(position(p, j.up + k * (j.to - j.up)));
            dl->AddCircleFilled(ImVec2(s.x, s.y - high * 4 * k * (1 - k)), R * 0.62f * (1 - (float)i / n) + px(1), U(c));
        }
        d = g_frame - j.up;
        if (d < 24) k = d / 24, dl->AddCircle(a, R * (1 + 2.2f * k), U(light, 1 - k), 48, px(5 * (1 - k) + 1));
    } else if (d < 32) {   // the landing: a wave, drops all around
        float k = d / 32, h = 1 - (1 - k) * (1 - k);
        dl->AddCircle(b, R * (1 + 2.9f * h), U(light, 1 - k), 56, px(7 * (1 - k) + 1));
        for (int i = 0; i < 14; i++) {
            float n = (float)i, an = n / 14 * 6.2832f + rnd(j.to + n) * 0.4f, y = R * (1.1f + (1.6f + 1.5f * rnd(j.to + n * 3)) * h);
            dl->AddCircleFilled(ImVec2(b.x + std::cos(an) * y, b.y + std::sin(an) * y), R * (0.16f + 0.2f * rnd(j.to + n * 7)) * (1 - k * 0.6f), U(c, 1 - k));
        }
    }
}
// a splat, over everybody: a flash, the pieces of the one who was splatted, then the soul that leaves, as in the game
void soul(ImDrawList* dl, ImVec2 s, const ImVec4& c, const ImVec4& own, float d, float seed, float R) {
    if (d < 26) {
        float k = d / 26, r = 1 - (1 - k) * (1 - k);
        dl->AddCircle(s, R * (0.8f + 3.6f * r), U(white(), (1 - k) * 0.9f), 56, px(8 * (1 - k) + 1));
        if (d < 7) dl->AddCircleFilled(s, R * (1.3f + d * 0.16f), U(white(), 1 - d / 7), 40);
        for (int i = 0; i < 12; i++) {
            float n = (float)i, an = n / 12 * 6.2832f + rnd(seed + n) * 0.5f, l = R * (0.6f + (2 + 2.4f * rnd(seed + n * 5)) * r);
            dl->AddCircleFilled(ImVec2(s.x + std::cos(an) * l, s.y + std::sin(an) * l), R * (0.16f + 0.2f * rnd(seed + n * 9)) * (1.1f - k), U(i % 3 ? c : own, 1 - k * k));
        }
    }
    if (d >= 12 && d < 100) {
        float k = (d - 12) / 88, a = std::min({1.f, k * 6, (1 - k) * 2.2f});
        squid(dl, ImVec2(s.x + std::sin(d / 9) * R * 0.35f, s.y - R * (0.6f + 3.4f * k)), -1.5708f + std::sin(d / 9) * 0.16f, R * (0.62f + 0.2f * std::min(1.f, k * 5)), pale(own, 0.35f), std::sin(d / 5), a * 0.92f);
    }
}
// ---------------------------------------------------------------- Salmon Run: the Salmonids, the eggs, the waves
const ImVec4 kEgg(1.f, 0.784f, 0.24f, 1), kSteel(0.604f, 0.64f, 0.71f, 1), kSteel2(0.43f, 0.463f, 0.537f, 1), kDark(0.063f, 0.047f, 0.086f, 0.85f), kHurt(1.f, 0.70f, 0.65f, 1);
size_t wave_at(const Battle& b, float f) {
    size_t i = b.waves.size();
    while (i > 1 && f < b.waves[i - 1].start - 900) i--;
    return i ? i - 1 : 0;
}
ImVec2 spot(const Actor& a, float f) {   // straight lines between the moments it moved
    int i = std::max(0, at_or_before(a.pos, f));
    const Pos& p = a.pos[(size_t)i];
    if ((size_t)i + 1 >= a.pos.size() || a.pos[(size_t)i + 1].f <= p.f) return ImVec2(p.x, p.z);
    const Pos& q = a.pos[(size_t)i + 1];
    float k = std::clamp((f - p.f) / (q.f - p.f), 0.f, 1.f);
    return ImVec2(p.x + (q.x - p.x) * k, p.z + (q.z - p.z) * k);
}
void ring(ImDrawList* dl, ImVec2 s, float r, const ImVec4& c, float w = 2) {
    dl->AddCircleFilled(s, r, U(c), 40);
    dl->AddCircle(s, r, U(kDark), 40, px(w));
}
void egg(ImDrawList* dl, ImVec2 s, float r) {
    dl->AddEllipseFilled(s, ImVec2(r * 0.8f, r), U(kEgg), 0, 28);
    dl->AddEllipse(s, ImVec2(r * 0.8f, r), U(ImVec4(0.27f, 0.15f, 0, 0.9f)), 0, 28, std::max(px(1), r * 0.22f));
    dl->AddEllipseFilled(ImVec2(s.x - r * 0.25f, s.y - r * 0.35f), ImVec2(r * 0.18f, r * 0.28f), U(white(0.85f)), 0.5f, 12);
}
// a fish that swims: h which way, r its size
void fish(ImDrawList* dl, ImVec2 s, ImVec2 h, float r, const ImVec4& c, float seed) {
    float wag = std::sin(g_frame / 5 + seed) * 0.35f * r, w = std::max(px(1.2f), r * 0.16f), an = std::atan2(h.y, h.x);
    auto P = [&](float x, float y) { return ImVec2(s.x + h.x * x - h.y * y, s.y + h.y * x + h.x * y); };
    ImVec2 t[4] = {P(-r * 0.7f, 0), P(-r * 1.65f, -r * 0.62f + wag), P(-r * 1.35f, wag * 0.6f), P(-r * 1.65f, r * 0.62f + wag)};
    dl->AddConcavePolyFilled(t, 4, U(c));
    dl->AddPolyline(t, 4, U(kDark), w, ImDrawFlags_Closed);
    dl->AddEllipseFilled(s, ImVec2(r * 1.15f, r * 0.68f), U(c), an, 28);
    dl->AddEllipse(s, ImVec2(r * 1.15f, r * 0.68f), U(kDark), an, 28, w);
    for (int i = -1; i < 2; i += 2) {
        dl->AddCircleFilled(P(r * 0.55f, (float)i * r * 0.27f), r * 0.19f, U(white()), 14);
        dl->AddCircleFilled(P(r * 0.61f, (float)i * r * 0.27f), r * 0.09f, U(kDark), 10);
    }
}
// what makes each boss known from above
void boss_shape(ImDrawList* dl, const View& v, const Actor& o, ImVec2 s, ImVec2 h, float r, float seed) {
    const ImVec4 c = readable(g_team[1], 0.3f);
    const float an = std::atan2(h.y, h.x), f = g_frame;
    auto P = [&](float x, float y) { return ImVec2(s.x + h.x * x - h.y * y, s.y + h.y * x + h.x * y); };
    auto turn = [&](float a, float l) { return ImVec2(s.x + std::cos(a) * l, s.y + std::sin(a) * l); };
    if (o.boss == 13) {   // Steel Eel: a long metal body along its way
        static vector<ImVec2> pts;
        pts.clear();
        pts.push_back(s);
        for (int i = 6; i <= 264; i += 6) {
            ImVec2 q = v.at(spot(o, std::max(o.from, f - (float)i)));
            if (std::hypot(q.x - pts.back().x, q.y - pts.back().y) > px(3)) pts.push_back(q);
        }
        for (int i = 0; i < 2; i++) {
            const ImU32 col = U(i ? kSteel : ImVec4(kDark.x, kDark.y, kDark.z, 1));
            const float w = r * (i ? 0.85f : 1.15f);
            if (pts.size() > 1) dl->AddPolyline(pts.data(), (int)pts.size(), col, w, 0);
            for (auto& q : pts) dl->AddCircleFilled(q, w / 2, col, 20);
        }
        fish(dl, s, h, r * 0.85f, c, seed);
        return;
    }
    if (o.boss == 14) {   // Stinger: its pots
        const float q[4] = {1.15f, 0.9f, 0.66f, 0.42f};
        for (int i = 0; i < 4; i++) ring(dl, ImVec2(s.x + std::sin(f / 14 + (float)i) * (float)i * px(0.6f), s.y), r * q[i], i & 1 ? kSteel2 : kSteel);
        ring(dl, s, r * 0.22f, c, 1.5f);
        return;
    }
    if (o.boss == 15) {   // Maws: a mouth
        ring(dl, s, r * 1.1f, c);
        ring(dl, s, r * 0.72f, ImVec4(0.227f, 0.06f, 0.10f, 1), 1);
        for (int i = 0; i < 10; i++) {
            float a = (float)i * 0.6283f;
            dl->AddTriangleFilled(turn(a - 0.2f, r * 0.74f), turn(a, r * 0.4f), turn(a + 0.2f, r * 0.74f), U(white()));
        }
        return;
    }
    if (o.boss == 21) {   // Drizzler: its umbrella
        const float a0 = f / 40;
        for (int k = 0; k < 2; k++) {
            dl->PathClear();
            dl->PathLineTo(turn(a0, r * 1.3f));
            for (int i = 1; i <= 8; i++) dl->PathBezierQuadraticCurveTo(turn(a0 + (float)i * 0.7854f - 0.39f, r * 0.95f), turn(a0 + (float)i * 0.7854f, r * 1.3f), 6);
            if (k) dl->PathStroke(U(kDark), px(2), 0);
            else dl->PathFillConcave(U(kSteel));
        }
        for (int i = 0; i < 4; i++) dl->AddLine(turn(a0 + (float)i * 0.7854f, r * 1.25f), turn(a0 + (float)i * 0.7854f, -r * 1.25f), U(kDark), px(1.2f));
        ring(dl, s, r * 0.3f, c, 1.5f);
        return;
    }
    if (o.boss == 16) {   // Griller: a wheel of steel, its beam in front
        dl->AddLine(s, P(r * 5, 0), U(ImVec4(1, 0.235f, 0.235f, 0.6f)), px(2));
        ring(dl, s, r * 1.25f, kSteel);
        for (int i = 0; i < 6; i++) dl->AddLine(turn(f / 9 + (float)i * 1.0472f, r * 0.55f), turn(f / 9 + (float)i * 1.0472f, r * 1.15f), U(ImVec4(0.294f, 0.32f, 0.39f, 1)), r * 0.22f);
        ring(dl, s, r * 0.42f, c, 1.5f);
        return;
    }
    if (o.boss == 9)   // Flyfish: a launcher on each side
        for (int k = -1; k < 2; k += 2) {
            float y0 = (float)k * r * 0.98f - r * 0.36f, y1 = y0 + r * 0.72f;
            ImVec2 q[4] = {P(-r * 0.55f, y0), P(r * 0.55f, y0), P(r * 0.55f, y1), P(-r * 0.55f, y1)};
            dl->AddConvexPolyFilled(q, 4, U(kSteel));
            dl->AddPolyline(q, 4, U(kDark), px(2), ImDrawFlags_Closed);
        }
    fish(dl, s, h, r, o.boss == 3 ? kEgg : c, seed);
    if (o.boss == 12)   // Scrapper: its plate
        for (int i = 0; i < 2; i++) {
            dl->PathClear();
            dl->PathArcTo(s, r * 1.3f, an - (i ? 0.8f : 0.88f), an + (i ? 0.8f : 0.88f), 24);
            dl->PathStroke(U(i ? kSteel : kDark), r * (i ? 0.26f : 0.42f), 0);
        }
    if (o.boss == 6) ring(dl, P(-r * 0.1f, 0), r * (0.52f + 0.12f * std::sin(f / 10)), ImVec4(0.72f, 0.94f, 0.29f, 1));   // Steelhead: its bomb
    if (o.boss == 3)
        for (int i = 0; i < 4; i++) dl->AddCircleFilled(turn(f / 25 + (float)i * 1.57f, r * 1.6f), r * 0.12f, U(ImVec4(1, 0.95f, 0.77f, 1)), 10);
}
void centred(ImDrawList* dl, ImVec2 s, const ImVec4& c, const string& t, float size) {
    Font f(F_bold, size);
    lined_text(dl, ImVec2(s.x - ImGui::CalcTextSize(t.c_str()).x / 2, s.y), c, t);
}
void draw_actors(ImDrawList* dl, const View& v, float R, bool names) {
    const Battle& b = *g_b;
    const float f = g_frame;
    struct Late { const Actor* o; ImVec2 s, h; float r, seed; };
    static vector<Late> late;
    late.clear();
    for (size_t n = 0; n < b.actors.size(); n++) {
        const Actor& o = b.actors[n];
        const float d = f - o.to, seed = (float)n;
        if (f < o.from || d > 40) continue;
        ImVec2 s = v.at(spot(o, std::min(f, o.to)));
        if (o.kind == "CoopIkuraBank") {   // the basket
            if (d >= 0) continue;
            float r = R * 1.25f;
            dl->AddCircleFilled(s, r * 1.5f + std::sin(f / 20) * px(1.5f), U(kEgg, 0.16f), 40);
            dl->AddCircleFilled(s, r, U(ImVec4(0.227f, 0.17f, 0.086f, 1)), 40);
            for (int i = 0; i < 16; i++) {
                dl->PathClear();
                dl->PathArcTo(s, r, (float)i * 0.3927f, (float)i * 0.3927f + 0.25f, 5);
                dl->PathStroke(U(kEgg), px(3), 0);
            }
            egg(dl, ImVec2(s.x - r * 0.3f, s.y + r * 0.12f), r * 0.34f);
            egg(dl, ImVec2(s.x + r * 0.3f, s.y + r * 0.12f), r * 0.34f);
            egg(dl, ImVec2(s.x, s.y - r * 0.25f), r * 0.34f);
            continue;
        }
        if (o.kind == "CoopGoldenIkura") {
            if (d >= 0) continue;
            float a = std::max(0.f, 1 - (f - o.from) / 14);
            dl->AddCircleFilled(s, R * 1.1f, U(kEgg, 0.22f), 32);
            egg(dl, ImVec2(s.x, s.y - std::sin(a * 3.1416f) * R - a * R * 0.4f), R * 0.52f);
            continue;
        }
        const float small = o.kind == "SakelienSmall" ? 0.42f : o.kind == "SakelienStandard" ? 0.62f : o.kind == "SakelienLarge" ? 0.95f : 0, r = R * (small > 0 ? small : 1.3f);
        if (d >= 0) {   // splatted (or gone with the wave)
            bool over_ = false;
            for (auto& w : b.waves) over_ |= std::fabs(o.to - w.end) < 240;
            if (over_) continue;
            float a = 1 - d / 40;
            for (int i = 0; i < 9; i++) {
                float k = (float)i, an = rnd(seed + k * 3) * 6.28f, l = r * (0.5f + 2.2f * rnd(seed + k * 5)) * (1 - a * a);
                dl->AddCircleFilled(ImVec2(s.x + std::cos(an) * l, s.y + std::sin(an) * l), r * (0.2f + 0.3f * rnd(seed + k * 7)) * a + px(1), U(g_team[0], a));
            }
            continue;
        }
        ImVec2 h((float)v.t[0], (float)v.t[2]);
        for (int i = 0; i < 240; i += 20) {
            ImVec2 p = spot(o, std::max(o.from, f - (float)i - 20)), q = spot(o, std::max(o.from, f - (float)i));
            float dx = q.x - p.x, dz = q.y - p.y, l = std::hypot(dx, dz);
            if (l > 2) { h = ImVec2(((float)v.t[0] * dx + (float)v.t[1] * dz) / l, ((float)v.t[2] * dx + (float)v.t[3] * dz) / l); break; }
        }
        if (small > 0) fish(dl, s, h, r, readable(g_team[1], 0.3f), seed);
        else late.push_back({&o, s, h, r, seed});
    }
    for (auto& l : late) {   // the bosses on top, with their names
        const bool gold = l.o->boss == 3;
        dl->AddCircleFilled(l.s, l.r * 1.9f, U(gold ? kEgg : ImVec4(1, 0.275f, 0.235f, 1), gold ? 0.25f : 0.2f), 40);
        dl->AddCircle(l.s, l.r * 1.9f, U(gold ? kEgg : ImVec4(1, 0.43f, 0.35f, 0.85f)), 40, px(2));
        boss_shape(dl, v, *l.o, l.s, l.h, l.r, l.seed);
        if (names && l.o->boss) centred(dl, ImVec2(l.s.x, l.s.y + l.r * 1.9f + px(3)), gold ? kEgg : kHurt, name_of("coop_enemies", l.o->boss, ""), 13);
    }
}
// a player who waits for help: a lifebuoy
void buoy(ImDrawList* dl, ImVec2 s, const Player& p, float R) {
    const ImVec4 red(1, 0.357f, 0.24f, 1);
    s.y += std::sin(g_frame / 16 + (float)p.slot) * px(2);
    for (int i = 0; i < 8; i++) {
        dl->PathClear();
        dl->PathArcTo(s, R * 0.85f, (float)i * 0.7854f, (float)(i + 1) * 0.7854f, 8);
        dl->PathStroke(U(i & 1 ? white() : red), R * 0.55f, 0);
    }
    float k = std::fmod(g_frame, 60.f) / 60;
    dl->AddCircle(s, R * (1.6f + k), U(red, 1 - k), 40, px(2));
    centred(dl, ImVec2(s.x, s.y + R + px(8)), kHurt, p.name, 14);
}
struct Look { const char* icon; ImVec4 c; };
Look look(const Event& x, bool by) {   // an event's picture (by: a player splatted by another)
    if (by) return {ICO_CROSSHAIR, COL_TEXT};
    return x.t == 's' ? Look{ICO_SPARKLE, COL_WARN} : x.t == 'd' ? Look{ICO_SKULL, COL_BAD} : x.t == 'e' ? Look{ICO_EGG, kEgg} : x.t == 'b' ? Look{ICO_FISH, kHurt} : Look{ICO_DROP, COL_CYAN};
}
string wave_text(int n) { return TF("replay.wave", n); }
// the wave, its time and its eggs, top left
void hud(ImDrawList* dl, ImVec2 a, float W) {
    const Battle& b = *g_b;
    if (b.waves.empty()) return;
    const Wave& w = b.waves[wave_at(b, g_frame)];
    const float z = W < px(560) ? 0.78f : 1, f = std::clamp(g_frame, w.start, w.end), h = px(42) * z;
    const int left = (int)std::ceil((w.end - f) / 60), got = (int)step(w.got, g_frame);
    const string s[3] = {wave_text(w.n + 1), std::to_string(left), std::to_string(got) + " / " + (w.quota ? std::to_string(w.quota) : "–")};
    const float size[3] = {16, 27, 23};
    float wd[3], ht[3];
    for (int i = 0; i < 3; i++) {
        Font q(F_black, size[i] * z);
        ImVec2 t = ImGui::CalcTextSize(s[i].c_str());
        wd[i] = i == 1 ? std::max(t.x, ImGui::CalcTextSize("100").x) : t.x;
        ht[i] = t.y;
    }
    const ImVec2 o(a.x + px(6), a.y + px(6));
    const float all = wd[0] + wd[1] + wd[2] + px(74) * z;
    dl->AddRectFilled(o, ImVec2(o.x + all, o.y + h), U(ImVec4(0.08f, 0.063f, 0.114f, 0.88f)), px(14) * z);
    float x[3] = {o.x + px(13) * z, o.x + px(25) * z + wd[0], o.x + px(60) * z + wd[0] + wd[1]};
    const ImVec4 c[3] = {ImVec4(1, 0.70f, 0.48f, 1), left <= 10 && g_frame > w.start ? COL_BAD : white(), w.quota && got >= w.quota ? ImVec4(0.776f, 0.957f, 0.196f, 1) : white()};
    for (int i = 0; i < 3; i++) {
        Font q(F_black, size[i] * z);
        if (i == 1) x[1] += (wd[1] - ImGui::CalcTextSize(s[1].c_str()).x) / 2;
        text_at(dl, ImVec2(x[i], o.y + (h - px(3) - ht[i]) / 2), U(c[i]), s[i]);
    }
    egg(dl, ImVec2(o.x + px(45) * z + wd[0] + wd[1], o.y + h / 2 - px(1)), px(10) * z);
    const float k = w.quota ? std::clamp((float)got / (float)w.quota, 0.f, 1.f) : 0, y = o.y + h - px(4), l = all - px(24);
    dl->AddRectFilled(ImVec2(o.x + px(12), y), ImVec2(o.x + px(12) + l, y + px(3)), U(white(0.14f)));
    if (k > 0) dl->AddRectFilled(ImVec2(o.x + px(12), y), ImVec2(o.x + px(12) + l * k, y + px(3)), U(kEgg));
    string more = w.tide == 0 ? T("replay.tide0") : w.tide == 2 ? T("replay.tide2") : "";
    if (w.event >= 1 && w.event <= 6) more += (more.empty() ? "" : "  ·  ") + string(T(("replay.event" + std::to_string(w.event)).c_str()));
    if (!more.empty()) {
        Font q(F_bold, 14 * z);
        lined_text(dl, ImVec2(o.x + px(10), o.y + h + px(6)), ImVec4(0.62f, 0.815f, 1, 1), more);
    }
}
// the last splats and specials, top right
void feed(ImDrawList* dl, ImVec2 a, ImVec2 e) {
    const Battle& b = *g_b;
    static const float speeds[] = {1, 2, 4, 8};
    float slow = std::max(1.f, speeds[g_speed] / 2), y = a.y + px(6), h = px(28);
    int shown = 0, most = e.x - a.x < px(560) ? 2 : 4;
    Font f(F_bold, 14);
    for (size_t i = b.list.size(); i-- > 0 && shown < most;) {
        const Event& x = b.list[i];
        float d = (g_frame - x.f) / slow;
        if (d < 0) continue;
        if (d >= 260) break;
        const Player *p = b.by(x.s), *q = b.by(x.o);
        if (x.t == 'W' || x.t == 'C' || (!p && x.t != 'b')) continue;
        shown++;
        bool by = x.t == 'd' && q;
        const string who = x.t == 'b' ? name_of("coop_enemies", x.v, "") : p->name, plus = x.t == 'e' ? "+" + std::to_string(x.v) : "";
        float k = std::min(1.f, d / 10), o = std::min(1.f, (260 - d) / 40) * k, ic = px(22);
        float w1 = by ? ImGui::CalcTextSize(q->name.c_str()).x + px(6) : 0, w2 = ImGui::CalcTextSize(who.c_str()).x, w = px(24) + w1 + ic + w2 + (plus.empty() ? 0 : ImGui::CalcTextSize(plus.c_str()).x + px(6)), x0 = e.x - px(6) - w + (1 - k) * (1 - k) * px(60);
        dl->AddRectFilled(ImVec2(x0, y), ImVec2(x0 + w, y + h), U(ImVec4(0.08f, 0.063f, 0.114f, 0.88f), o), h / 2);
        float cx = x0 + px(12), ty = y + (h - ImGui::GetFontSize()) / 2;
        if (by) text_at(dl, ImVec2(cx, ty), U(team_text(q->team), o), q->name), cx += w1;
        const Look k2 = look(x, by);
        icon_at(dl, ImVec2(cx + px(7), y + h / 2), 15, U(k2.c, o), k2.icon);
        text_at(dl, ImVec2(cx + ic, ty), U(p ? team_text(p->team) : kHurt, o), who);
        if (!plus.empty()) text_at(dl, ImVec2(cx + ic + w2 + px(6), ty), U(kEgg, o), plus);
        y += px(33) * k;
    }
}
// the start, the last minute, and at the end how much each team covers
void banner(ImDrawList* dl, ImVec2 a, ImVec2 e) {
    const Battle& b = *g_b;
    float left = b.frames - g_frame, W = e.x - a.x, k = 0;
    const char* big = nullptr;
    string text;
    if (b.coop) {
        for (auto& x : b.list)
            if ((x.t == 'W' || x.t == 'C') && g_frame >= x.f && g_frame - x.f < 110) text = x.t == 'W' ? wave_text(x.v) : T("replay.clear"), big = text.c_str(), k = (g_frame - x.f) / 110;
    } else if (g_frame > 0 && g_frame < 70) big = T("replay.go"), k = g_frame / 70;
    else if (left < 3600 && left > 3480 && b.frames > 5400) big = T("replay.minute"), k = (3600 - left) / 120;
    if (big) {
        float t = std::min(1.f, k * 6);
        Font f(F_black, std::min(54.f, W / px(1) / 11) * (1.6f - 0.6f * t));
        ImVec2 s = ImGui::CalcTextSize(big);
        lined_text(dl, ImVec2((a.x + e.x - s.x) / 2, (a.y + e.y - s.y) / 2), white(), big, std::min(1.f, (1 - k) * 5) * t, 3);
    }
    float s[2];
    if (b.coop || left > 0 || !g_ink || !covered(b, s)) return;
    float t = std::clamp((float)(anim::now() - g_ended) / 0.9f, 0.f, 1.f), z = std::clamp(W / px(700), 0.5f, 1.f), y = e.y - px(58) * z, w = std::min(W * 0.84f, px(620)), x = (a.x + e.x - w) / 2, all = std::max(0.01f, s[0] + s[1]);
    if (t < 1) anim::wake(0.1f);
    k = 1 - (1 - t) * (1 - t) * (1 - t);
    int win = s[0] > s[1] ? 0 : 1;
    dl->AddRectFilled(ImVec2(a.x, y - px(54) * z), ImVec2(e.x, y + px(50) * z), U(ImVec4(0.063f, 0.047f, 0.086f, 0.82f)), px(16));
    for (int i = 0; i < 2; i++) {
        float l = w * s[i] / all * k, x0 = i ? x + w - l : x;
        if (l > 1) dl->AddRectFilled(ImVec2(x0, y + px(16) * z), ImVec2(x0 + l, y + px(36) * z), U(team_col(i)), px(5));
        char n[32];
        snprintf(n, sizeof n, "≈ %.1f %%", s[i] * k * 100);
        Font f(F_black, (i == win ? 42.f : 32.f) * z);
        ImVec2 q = ImGui::CalcTextSize(n);
        text_at(dl, ImVec2(i ? x + w - q.x : x, y + px(10) * z - q.y), U(team_text(i)), n);
    }
}
void draw_map(ImDrawList* dl, ImVec2 a, ImVec2 e) {
    Battle& b = *g_b;
    float W = e.x - a.x, H = e.y - a.y;
    View v{ImVec2((a.x + e.x) / 2, (a.y + e.y) / 2), std::min(W / (2 * b.bw), H / (2 * b.bh)), b.turn, b.mid};
    dl->PushClipRect(a, e, true);
    // the ground
    if (b.ground && b.has_map) {
        float mw = (b.area[2] - b.area[0]) * v.k, mh = (b.area[3] - b.area[1]) * v.k;
        static int side = 0;
        int want = (int)std::clamp(std::max(mw, mh), 300.f, 1700.f);
        if (std::abs(want - side) > side / 8) side = want;
        Wanted w;
        w.side = side;
        w.simple = g_style == 0;
        w.inked = g_ink && b.has_ink;
        if (w.inked && !b.waiting) {
            const auto& pics = b.ground->pics;
            struct P { float f; };
            int i = -1;
            for (size_t k = 0; k < pics.size() && (float)pics[k].f <= g_frame; k++) i = (int)k;
            w.pic = i;
            if ((size_t)(i + 1) < pics.size()) {
                float t0 = i < 0 ? 0 : (float)pics[(size_t)i].f;
                w.more = std::round(std::clamp((g_frame - t0) / std::max(1.f, (float)pics[(size_t)i + 1].f - t0), 0.f, 1.f) * 8) / 8;
            }
        }
        b.ground->want(w);
        Bitmap got;
        if (b.ground->take(got, b.shares) && got.w) {
            float tw = 0, th = 0;
            if (b.tex) SDL_GetTextureSize(b.tex, &tw, &th);
            if (!b.tex || (int)tw != got.w || (int)th != got.h) {
                if (b.tex) SDL_DestroyTexture(b.tex);
                b.tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, got.w, got.h);
                SDL_SetTextureBlendMode(b.tex, SDL_BLENDMODE_BLEND);
            }
            SDL_UpdateTexture(b.tex, nullptr, got.px.data(), got.w * 4);
        }
        if (b.tex) {
            const float* r = b.area;
            dl->AddImageQuad(ImTextureRef((ImTextureID)(intptr_t)b.tex), v.at(ImVec2(r[0], r[1])), v.at(ImVec2(r[2], r[1])), v.at(ImVec2(r[2], r[3])), v.at(ImVec2(r[0], r[3])),
                             ImVec2(0, 0), ImVec2(1, 0), ImVec2(1, 1), ImVec2(0, 1), U(white()));
        } else spinner(dl, v.c, px(16), theme().a);
    } else {
        for (int g = -2000; g <= 2000; g += 100) {
            ImVec2 q = v.at(ImVec2((float)g, (float)g));
            ImU32 c = U(white(g ? 0.05f : 0.13f));
            dl->AddLine(ImVec2(q.x, a.y), ImVec2(q.x, e.y), c);
            dl->AddLine(ImVec2(a.x, q.y), ImVec2(e.x, q.y), c);
        }
    }
    float R = std::clamp(W / 55, px(12), px(19)), f = g_frame;
    if (b.coop) draw_actors(dl, v, R, W > px(460));
    for (auto& p : b.all) {   // where each one starts
        if (p.pos.empty() || p.team < 0 || b.coop) continue;
        ImVec2 q = v.at(ImVec2(p.pos[0].x, p.pos[0].z));
        dl->AddCircleFilled(q, R * 1.7f, U(team_col(p.team), 0.13f), 40);
        dl->AddCircle(q, R * 1.7f, U(team_col(p.team), 0.45f), 40, px(1.5f));
    }
    for (auto& p : b.all) {
        if (p.pos.empty() || p.team < 0) continue;
        if (g_paths) trail(dl, v, p, 0, f, 0.30f, px(2.5f));
        for (int s = 0; s < 6; s++) trail(dl, v, p, std::max(0.f, f - (float)(6 - s) * 60), std::max(0.f, f - (float)(5 - s) * 60), 0.14f + (float)s * 0.11f, px(2.5f + (float)s * 0.6f));
    }
    for (auto& x : b.events) {   // what has just happened
        float d = f - x.f;
        if (d < 0) break;
        const Player *p = b.by(x.s), *q = b.by(x.o);
        if (x.t == 'h' && d < 16 && p && q && !p->pos.empty() && !q->pos.empty()) jet(dl, v.at(position(*p, x.f)), v.at(position(*q, x.f)), team_col(p->team), d / 16, x.f, R);
        if ((x.t == 'd' || x.t == 'w' || x.t == 'o') && d < 260 && p && !p->pos.empty()) burst(dl, v.at(position(*p, x.f - 1)), q ? team_col(q->team) : ImVec4(0.435f, 0.66f, 1, 1), d, x.f + (float)x.s, R);
    }
    auto alive = [&](const Player& p) { return !p.pos.empty() && p.team >= 0 && !is_down(p, f); };
    for (auto& p : b.all) {
        if (p.pos.empty() || p.team < 0) continue;
        const auto* j = jump(p, f, 32);
        float k = form(p, f);
        if (j && !is_down(p, std::min(f, j->to))) leap(dl, v, p, *j, R);
        if (!alive(p) || (j && f < j->to)) continue;
        if (k > 0) wake(dl, v, p, R, k);
        if (k < 0.5f && firing(p, f)) spray(dl, v, p, R);
    }
    if (b.coop && f < b.frames)
        for (auto& p : b.all)
            for (auto& d : p.down)
                if (!p.pos.empty() && f >= d.first && f < d.second) { buoy(dl, v.at(position(p, d.first - 1)), p, R); break; }
    for (auto& p : b.all) {
        if (!alive(p)) continue;
        ImVec2 s = v.at(position(p, f)), h = heading(p, f, v.t);
        ImVec4 c = team_col(p.team);
        float since = -1, g = std::clamp(value(p.special, f), 0.f, 1.f);
        const auto* j = jump(p, f);
        float k_ = form(p, f), high = 0, r = R;
        if (j && f > j->up) {   // in the air: larger, above its shadow
            high = aloft(*j, f);
            dl->AddEllipseFilled(s, ImVec2(R * (1 - 0.35f * high), R * (0.62f - 0.2f * high)), U(ImVec4(0.04f, 0.027f, 0.06f, 0.45f)), 0, 28);
            float top = leap_height(v, p, *j, R);
            ImVec2 was = v.at(position(p, f - 2));
            s.y -= high * top, was.y -= aloft(*j, f - 2) * top;
            h = ImVec2(s.x - was.x, s.y - was.y);
            if (float l = std::hypot(h.x, h.y); l > 0.01f) h.x /= l, h.y /= l;
            r = R * (1 + 0.55f * high);
            k_ = std::max(k_, std::min({1.f, (f - j->up) / 6, (j->to - f) / 10}));
        } else if (j) k_ = std::max(k_, std::min(1.f, (f - j->f) / 8));
        for (auto& u : p.supers)
            if (f >= u.first && f < u.second) since = f - u.first;
        if (since >= 0) {   // the special: rays that turn, in a light
            fx_glow(dl, s, R * 3.2f, c, 0.7f);
            for (int i = 0; i < 9; i++) {
                float an = f / 45 + (float)i * 0.698f, cx = std::cos(an), cy = std::sin(an), l = R * 2.7f, w = R * 0.42f;
                dl->AddTriangleFilled(s, ImVec2(s.x + cx * l - cy * w, s.y + cy * l + cx * w), ImVec2(s.x + cx * l + cy * w, s.y + cy * l - cx * w), U(c, 0.36f));
            }
            dl->AddCircleFilled(s, R * 1.55f + std::sin(f / 8) * px(2), U(c, 0.4f), 40);
        }
        for (auto& d : p.down)
            if (f >= d.second && f - d.second < 45) {   // back from the base
                float k = (f - d.second) / 45;
                dl->AddCircle(s, R * (3.6f - 2.4f * k), U(c, 1 - k * 0.5f), 48, px(1 + 4 * k));
            }
        if (k_ > 0) squid(dl, s, std::atan2(h.y, h.x), r * (0.55f + 0.45f * k_), pale(c, 0.22f), std::sin(f / 4 + (float)p.slot), std::min(1.f, k_ * 2));
        if (k_ < 1) {   // a player on two legs: the way it goes, the weapon in its disc
            float q = R * (1 - k_);
            ImVec2 tip_(s.x + h.x * q * 1.62f, s.y + h.y * q * 1.62f), l(s.x + (h.x * 0.86f + h.y * 0.62f) * q, s.y + (h.y * 0.86f - h.x * 0.62f) * q), r(s.x + (h.x * 0.86f - h.y * 0.62f) * q, s.y + (h.y * 0.86f + h.x * 0.62f) * q);
            dl->AddTriangle(tip_, r, l, U(ImVec4(0.063f, 0.047f, 0.086f, 0.8f)), px(3));
            dl->AddTriangleFilled(tip_, r, l, U(c));
            dl->AddCircleFilled(s, q, U(ImVec4(0.114f, 0.09f, 0.16f, 1)), 40);
            if (SDL_Texture* t = game_weapon(weapon_at(p, f))) picture_fit(dl, t, ImVec2(s.x - q * 0.82f, s.y - q * 0.82f), ImVec2(s.x + q * 0.82f, s.y + q * 0.82f), U(white()));
            dl->AddCircle(s, q, U(c), 40, px(3));
        }
        if (g > 0.02f && since < 0 && k_ < 0.5f) {   // the special gauge around it
            dl->PathClear();
            dl->PathArcTo(s, R + px(3.5f), -1.5708f, -1.5708f + 6.2832f * g, 40);
            dl->PathStroke(U(COL_WARN), g >= 1 ? px(3.5f + std::sin(f / 6)) : px(2.5f), 0);
        }
        if (step(p.carry, f) > 0) egg(dl, ImVec2(s.x + R * 0.85f, s.y - R * 0.95f + std::sin(f / 9) * px(1)), R * 0.55f);
        if (W > px(460) || b.all.size() < 5) {
            Font ft(F_bold, W < px(560) ? 13 : 15);
            ImVec2 ts = ImGui::CalcTextSize(p.name.c_str());
            lined_text(dl, ImVec2(s.x - ts.x / 2, s.y + (k_ > 0.5f ? r * 1.35f : R) + px(4)), white(), p.name);
        }
        if (since >= 0 && since < 100) {
            float k = std::min(1.f, since / 10);
            Font ft(F_bold, 13 + 2 * k);
            string t = T("replay.special");
            ImVec2 ts = ImGui::CalcTextSize(t.c_str());
            lined_text(dl, ImVec2(s.x - ts.x / 2, s.y - R * 2 - px(18) * k), COL_WARN, t, std::min(1.f, (100 - since) / 25));
        }
    }
    for (auto& x : b.events) {
        float d = f - x.f;
        if (d < 0) break;
        const Player *p = b.by(x.s), *q = b.by(x.o);
        if ((x.t == 'd' || x.t == 'w' || x.t == 'o') && d < 100 && p && !p->pos.empty()) soul(dl, v.at(position(*p, x.f - 1)), q ? team_col(q->team) : ImVec4(0.435f, 0.66f, 1, 1), team_col(p->team), d, x.f + (float)x.s, R);
    }
    if (b.coop) hud(dl, a, W);
    feed(dl, a, e);
    banner(dl, a, e);
    dl->PopClipRect();
}
void share_bar(ImDrawList* dl, ImVec2 a, float w) {   // how much of the ground each team covers
    Battle& b = *g_b;
    float s[2];
    if (b.coop || !covered(b, s)) return;
    for (int i = 0; i < 2; i++) s[i] = anim::to(ImGui::GetID(i ? "share1" : "share0"), s[i], 8);
    int pc[2] = {(int)std::lround(s[0] * 100), 0};
    pc[1] = std::min(100 - pc[0], (int)std::lround(s[1] * 100));
    float h = px(34);
    ImVec2 e(a.x + w, a.y + h);
    dl->AddRectFilled(a, e, U(ImVec4(0.06f, 0.04f, 0.10f, 0.86f)), h / 2);
    float in = px(4), bw = w - 2 * in, x0 = a.x + in, x1 = e.x - in, y0 = a.y + in, y1 = e.y - in;
    if (s[0] > 0.01f) dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + std::max(y1 - y0, bw * std::min(1.f, s[0])), y1), U(team_col(0)), h / 2);
    if (s[1] > 0.01f) dl->AddRectFilled(ImVec2(x1 - std::max(y1 - y0, bw * std::min(1.f, s[1])), y0), ImVec2(x1, y1), U(team_col(1)), h / 2);
    Font f(F_black, 17);
    for (int i = 0; i < 2; i++) {
        string t = "≈ " + std::to_string(pc[i]) + " %";
        float tw = ImGui::CalcTextSize(t.c_str()).x;
        bool inside = bw * s[i] > tw + px(6);
        float in2 = std::min(px(12), (bw * s[i] - tw) / 2), bl = s[i] > 0.01f ? std::max(y1 - y0, bw * s[i]) : 0, x = i == 0 ? (inside ? x0 + in2 : x0 + bl + px(9)) : (inside ? x1 - in2 - tw : x1 - bl - px(9) - tw);
        text_at(dl, ImVec2(x, a.y + (h - ImGui::GetFontSize()) / 2), U(inside ? over(team_col(i)) : bw * (1 - s[0] - s[1]) < tw + px(20) ? over(team_col(1 - i)) : team_text(i)), t);
    }
    ImGui::SetCursorScreenPos(a);
    ImGui::Dummy(ImVec2(w, h));
    tip(T("replay.share"));
}
void player_card(const Player& p, float w) {
    ImGui::PushID(p.slot);
    ImVec2 q = ImGui::GetCursorScreenPos();
    float h = px(56);
    ImVec2 e(q.x + w, q.y + h);
    bool dead = is_down(p, g_frame), hv = false;
    if (p.pid) {
        if (ImGui::InvisibleButton("##c", ImVec2(w, h))) go(PG_PROFILE, p.pid == account().pid ? 0 : p.pid);
        hv = ImGui::IsItemHovered();
    } else ImGui::Dummy(ImVec2(w, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec4 c = team_col(p.team);
    float o = anim::to(ImGui::GetID("dead"), dead ? 0.45f : 1.f, 18), x = q.x + px(56);
    dl->AddRectFilled(q, e, U(white(hv ? 0.11f : 0.06f)), px(13));
    dl->AddRectFilled(ImVec2(q.x, q.y + px(10)), ImVec2(q.x + px(4), e.y - px(10)), U(c, o), px(2), ImDrawFlags_RoundCornersRight);
    const int64_t weapon = weapon_at(p, g_frame);
    const bool coop = g_b->coop;
    if (SDL_Texture* t = game_weapon(weapon)) picture_fit(dl, t, ImVec2(q.x + px(9), q.y + px(7)), ImVec2(q.x + px(51), q.y + px(49)), U(white(o)));
    if (dead) icon_at(dl, ImVec2(q.x + px(30), q.y + h / 2), 26, U(COL_BAD), coop ? ICO_LIFEBUOY : ICO_SKULL);
    int kills = 0, deaths = 0;
    for (float f : p.scored) kills += f <= g_frame;
    for (auto& d : p.down) deaths += d.first <= g_frame;
    float rx = e.x - px(10);
    { Font f(F_bold, 14.5f);
      string s = std::to_string(coop ? (int)step(p.golden, g_frame) : kills) + " / " + std::to_string(deaths);
      float tw = ImGui::CalcTextSize(s.c_str()).x;
      text_at(dl, ImVec2(rx - tw, q.y + px(8)), U(COL_TEXT, o), s);
      icon_at(dl, ImVec2(rx - tw - px(11), q.y + px(16)), 14, U(coop ? kEgg : c, o), coop ? ICO_EGG : ICO_CROSSHAIR);
      string t = fmt_num((int64_t)step(coop ? p.power : p.painted, g_frame));
      float uw = ImGui::CalcTextSize(t.c_str()).x;
      text_at(dl, ImVec2(rx - uw, q.y + px(30)), U(COL_DIM, o), t);
      icon_at(dl, ImVec2(rx - uw - px(11), q.y + px(38)), 14, U(coop ? ImVec4(1.f, 0.42f, 0.25f, 1) : COL_DIM, o), coop ? ICO_EGG : ICO_DROP);
      if (hv && ImGui::GetIO().MousePos.x > rx - std::max(tw, uw) - px(24)) tip(T(ImGui::GetIO().MousePos.y < q.y + h / 2 ? (coop ? "coop.golden" : "replay.kills") : coop ? "coop.eggs" : "vs.inked"));
      rx -= std::max(tw, uw) + px(26); }
    { Font f(F_bold, 15.5f); text_at(dl, ImVec2(x, q.y + px(7)), U(COL_TEXT, o), elide(p.name, rx - x)); }
    if (coop) {   // the weapon of this wave, the special
        float lx = x;
        if (SDL_Texture* t = p.special_id > 0 ? game_special(p.special_id) : nullptr) picture_fit(dl, t, ImVec2(x - px(2), q.y + px(28)), ImVec2(x + px(22), q.y + px(50)), U(white(o))), lx += px(27);
        Font f(T_TINY);
        text_at(dl, ImVec2(lx, q.y + px(31)), U(COL_DIM, o), elide(name_of("weapons", weapon, ""), rx - lx));
        ImGui::PopID();
        return;
    }
    float bars[2] = {dead ? 0 : value(p.ink, g_frame), value(p.special, g_frame)};
    for (int i = 0; i < 2; i++) {
        float y = q.y + px(31 + 10 * (float)i), v = std::clamp(bars[i], 0.f, 1.f);
        dl->AddRectFilled(ImVec2(x, y), ImVec2(rx, y + px(6)), U(white(0.12f)), px(3));
        if (v > 0.02f) dl->AddRectFilled(ImVec2(x, y), ImVec2(x + std::max(px(6), (rx - x) * v), y + px(6)), U(i ? COL_WARN : c, i && v >= 1 ? 0.75f + 0.25f * std::sin(g_frame / 6) : o), px(3));
    }
    if (hv && ImGui::GetIO().MousePos.x > x && ImGui::GetIO().MousePos.x < rx && ImGui::GetIO().MousePos.y > q.y + px(28)) tip(T(ImGui::GetIO().MousePos.y < q.y + px(39) ? "replay.ink" : "replay.gauge"));
    ImGui::PopID();
}
void events_list(float w) {
    Battle& b = *g_b;
    int now = -1;
    for (size_t i = 0; i < b.list.size(); i++)
        if (b.list[i].f <= g_frame) now = (int)i;
    static int was = -1;
    float h = px(32);
    if (now != was) {   // (the current one stays in sight)
        was = now;
        float y = (float)std::max(0, now) * h - ImGui::GetWindowHeight() / 2 + h;
        if (!ImGui::IsWindowHovered()) ImGui::SetScrollY(std::max(0.f, y));
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (size_t i = 0; i < b.list.size(); i++) {
        const Event& x = b.list[i];
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::PushID((int)i);
        if (ImGui::InvisibleButton("##e", ImVec2(w, h), ImGuiButtonFlags_EnableNav)) seek(x.f - 90);
        bool hv = ImGui::IsItemHovered(), cur = (int)i == now;
        ImGui::PopID();
        if (!ImGui::IsRectVisible(p, ImVec2(p.x + w, p.y + h))) continue;
        float o = x.f > g_frame ? 0.45f : 1.f;
        if (hv || cur) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), U(cur ? alpha(theme().a, 0.16f) : white(0.07f)), px(9));
        { Font f(T_TINY); text_at(dl, ImVec2(p.x + px(8), p.y + px(8)), U(COL_DIM, o), clock_text(x.f)); }
        Font f(F_bold, 15);
        const Player *s = b.by(x.s), *k = b.by(x.o);
        float cx = p.x + px(46), right = p.x + w - px(8), y = p.y + px(7);
        auto name = [&](const Player* q, float room) {
            string n = elide(q ? q->name : "?", room);
            text_at(dl, ImVec2(cx, y), U(q ? team_text(q->team) : kGrey, o), n);
            cx += ImGui::CalcTextSize(n.c_str()).x + px(6);
        };
        if (x.t == 'W' || x.t == 'C') text_at(dl, ImVec2(cx, y), U(ImVec4(1, 0.70f, 0.48f, 1), o), elide(x.t == 'W' ? wave_text(x.v) : T("replay.clear"), right - cx));
        else if (x.t == 'b' || x.t == 'e') {
            const Look l = look(x, false);
            icon_at(dl, ImVec2(cx + px(7), p.y + h / 2), 15, U(l.c, o), l.icon);
            cx += px(20);
            if (x.t == 'e') name(s, (right - cx) * 0.75f);
            else {
                string n = elide(name_of("coop_enemies", x.v, ""), (right - cx) * 0.75f);
                text_at(dl, ImVec2(cx, y), U(kHurt, o), n);
                cx += ImGui::CalcTextSize(n.c_str()).x + px(6);
            }
            Font g(T_TINY);
            text_at(dl, ImVec2(cx, y + px(1)), U(x.t == 'e' ? kEgg : COL_DIM, o), elide(x.t == 'e' ? "+" + std::to_string(x.v) : T("replay.boss"), right - cx));
        } else if (x.t == 'd' && k) {
            name(k, (right - cx) * 0.42f);
            icon_at(dl, ImVec2(cx + px(7), p.y + h / 2), 15, U(COL_TEXT, o), ICO_CROSSHAIR);
            cx += px(20);
            name(s, (right - cx) * 0.75f);
        } else {
            icon_at(dl, ImVec2(cx + px(7), p.y + h / 2), 15, U(x.t == 's' ? COL_WARN : x.t == 'd' ? COL_BAD : COL_CYAN, o), x.t == 's' ? ICO_SPARKLE : x.t == 'd' ? ICO_SKULL : ICO_DROP);
            cx += px(20);
            name(s, (right - cx) * 0.6f);
            Font g(T_TINY);
            text_at(dl, ImVec2(cx, y + px(1)), U(COL_DIM, o), elide(x.t == 's' ? T("replay.special") : x.t == 'w' ? T("replay.water") : x.t == 'o' ? T("replay.out") : "", right - cx));
        }
        if (hv && x.t == 'd' && !x.w.empty()) tip(x.w.c_str());
    }
    ImGui::PopStyleVar();
}
bool timeline(float w) {
    Battle& b = *g_b;
    ImVec2 p = ImGui::GetCursorScreenPos();
    if (b.ground) b.ground->take_curve(b.curve);
    bool graph = b.coop || (!b.curve.empty() && b.land > 0);
    float h = px(graph ? 46 : 34), cy = p.y + (graph ? px(39) : h / 2);
    ImGui::InvisibleButton("##time", ImVec2(w, h));
    bool act = ImGui::IsItemActive(), hv = ImGui::IsItemHovered() || act;
    float mx = std::clamp((ImGui::GetIO().MousePos.x - p.x) / w, 0.f, 1.f);
    if (act) seek(mx * b.frames);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float t = px(hv ? 5 : 4), k = b.frames > 0 ? g_frame / b.frames : 0;
    if (b.coop) {   // each wave, and how its eggs came in
        const float y0 = p.y + px(10), y1 = p.y + px(32), u = w / std::max(1.f, b.frames);
        dl->AddRectFilled(ImVec2(p.x, y0), ImVec2(p.x + w, y1), U(white(0.05f)), px(5));
        for (auto& v : b.waves) {
            const float x0 = p.x + std::max(0.f, v.start) * u, x1 = p.x + std::min(b.frames, v.end) * u;
            dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), U(COL_ORANGE, 0.20f));
            for (size_t i = 0; i < v.got.size() && v.quota; i++) {
                const float g0 = std::clamp(p.x + v.got[i].f * u, x0, x1), g1 = i + 1 < v.got.size() ? std::clamp(p.x + v.got[i + 1].f * u, x0, x1) : x1, top = y1 - (y1 - y0) * std::min(1.f, v.got[i].v / (float)v.quota);
                if (g1 > g0 && top < y1) dl->AddRectFilled(ImVec2(g0, top), ImVec2(g1, y1), U(kEgg, 0.75f));
            }
        }
    } else if (graph) {   // the whole battle: the ground of team 0 from below, of team 1 from above
        float y0 = p.y + px(10), y1 = p.y + px(32), cell = (b.ink_area[2] - b.ink_area[0]) * (b.ink_area[3] - b.ink_area[1]) / (float)(b.ground->side * b.ground->side) / b.land;
        dl->AddRectFilled(ImVec2(p.x, y0), ImVec2(p.x + w, y1), U(white(0.05f)), px(5));
        float step = std::max(1.f, std::floor(px(2))), left = std::floor(p.x), bottom = std::floor(y1);
        size_t n = 0;
        for (float x = left; x < p.x + w; x += step) {   // (columns on whole pixels: no seams)
            float f = (x - p.x) / w * b.frames;
            while (n < b.curve.size() && b.curve[n].f <= f) n++;
            const Ground::Cover zero{0, {0, 0}}, &u = n ? b.curve[n - 1] : zero, &v = n < b.curve.size() ? b.curve[n] : u;
            float m = v.f > u.f ? std::clamp((f - u.f) / (v.f - u.f), 0.f, 1.f) : 0, a = f > g_frame ? 0.42f : 0.85f, x1 = std::min(x + step, p.x + w);
            float h0 = std::round((y1 - y0) * std::min(1.f, (u.c[0] + (v.c[0] - u.c[0]) * m) * cell)), h1 = std::round((y1 - y0) * std::min(1.f, (u.c[1] + (v.c[1] - u.c[1]) * m) * cell));
            if (h0 > 0) dl->AddRectFilled(ImVec2(x, bottom - h0), ImVec2(x1, bottom), U(team_col(0), a));
            if (h1 > 0) dl->AddRectFilled(ImVec2(x, std::floor(y0)), ImVec2(x1, std::floor(y0) + h1), U(team_col(1), a));
        }
    }
    dl->AddRectFilled(ImVec2(p.x, cy - t), ImVec2(p.x + w, cy + t), U(white(0.14f)), t);
    if (k > 0.002f) grad_rect(dl, ImVec2(p.x, cy - t), ImVec2(p.x + std::max(2 * t, w * k), cy + t), theme().a, theme().b, t);
    for (auto& x : b.list) {
        const Player* q = b.by(x.s);
        if (x.t == 'C') continue;
        float ex = p.x + w * x.f / std::max(1.f, b.frames);
        ImU32 c = U(x.t == 'e' ? kEgg : q ? team_col(q->team) : kGrey, 0.95f);
        if (x.t == 's' || x.t == 'e') dl->AddCircleFilled(ImVec2(ex, p.y + px(4)), px(2.6f), c, 12);
        else dl->AddRectFilled(ImVec2(ex - px(1.2f), p.y), ImVec2(ex + px(1.2f), p.y + px(8)), c, px(1));
    }
    dl->AddCircleFilled(ImVec2(p.x + w * k, cy), px(hv ? 9 : 7.5f), U(white()), 32);
    if (hv && !act) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(10), px(6)));
        ImGui::SetTooltip("%s", clock_text(mx * b.frames).c_str());
        ImGui::PopStyleVar();
    }
    return act;
}
}  // namespace

bool replay_event(const SDL_Event& e) {
    if (route().page != PG_REPLAY || !g_b || ImGui::GetIO().WantTextInput) return false;
    if (e.type == SDL_EVENT_KEY_DOWN && !(e.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI))) {
        if (e.key.key == SDLK_SPACE) { if (!e.key.repeat) play(!g_playing); return true; }
        if (e.key.key == SDLK_LEFT) { seek(g_frame - 300); return true; }
        if (e.key.key == SDLK_RIGHT) { seek(g_frame + 300); return true; }
    }
    if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        if (e.gbutton.button == SDL_GAMEPAD_BUTTON_NORTH) { play(!g_playing); return true; }
        if (e.gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) { seek(g_frame - 300); return true; }
        if (e.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) { seek(g_frame + 300); return true; }
    }
    return false;
}
void replay_leave() {
    g_b.reset();
    g_playing = false;
}
void pages_free() { g_b.reset(); }
bool replay_is_shift() { return g_b && g_b->coop; }

void page_replay() {
    if (!account().in) { page_need_account(); return; }
    uint64_t id = route().id;
    const net::Res& r = net::get("/api/app/replay/" + std::to_string(id), 3600);
    if (!r.have() || !r.j["players"].size()) {
        if (r.status >= 400) {
            card_begin("bad");
            empty_state(ICO_WARNING_CIRCLE, T("replay.error"), "");
            card_end();
        } else page_no_data(r);
        return;
    }
    if (!g_b || g_b->id != id) {
        open_battle(id, r.j);
        g_frame = 0;
        g_playing = false;
        const string& t = route().tab;   // (a moment, in seconds: tests)
        if (t.size() > 1 && t[0] == 't') g_frame = std::min(g_b->frames, (float)atof(t.c_str() + 1) * 60);
        if (t.find("full") != string::npos) g_style = 1;
        if (t.find("paths") != string::npos) g_paths = true;
    }
    Battle& b = *g_b;
    static const float speeds[] = {1, 2, 4, 8};
    if (g_playing) {
        g_frame = std::min(b.frames, g_frame + std::min(anim::dt(), 0.25f) * 60 * speeds[g_speed]);
        if (g_frame >= b.frames) g_playing = false, g_ended = anim::now(), anim::wake(1.2f);
        anim::wake(0.1f);
    }
    ImVec2 o = ImGui::GetCursorScreenPos();
    float W = ImGui::GetContentRegionAvail().x, H = ImGui::GetContentRegionAvail().y - px(4);
    bool side = W > px(640);
    float sw = side ? std::clamp(W * 0.27f, px(250), px(330)) : 0, mw = W - sw - (side ? px(16) : 0);
    bool two = mw < px(720);   // (the choices on a second line)
    float ch = px(two ? 112 : 62), mh = H - ch - px(10);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // the map
    ImVec2 e(o.x + mw, o.y + mh);
    fx_shadow(dl, o, e, px(22), px(20), 0.5f);
    dl->AddRectFilled(o, e, U(ImVec4(0.07f, 0.055f, 0.105f, 0.97f)), px(22));
    draw_map(dl, ImVec2(o.x + px(10), o.y + px(52)), ImVec2(e.x - px(10), e.y - px(12)));
    dl->AddRect(o, e, U(COL_LINE), px(22), px(1), 0);
    ImGui::SetCursorScreenPos(ImVec2(o.x, o.y + px(50)));
    if (ImGui::InvisibleButton("map", ImVec2(mw, std::max(px(10), mh - px(50))))) play(!g_playing);
    if (float a = 1 - (float)(anim::now() - g_flash) * 2.2f; a > 0 || (!g_playing && g_frame == 0)) {
        if (!g_playing && g_frame == 0) a = 1;
        ImVec2 c((o.x + e.x) / 2, (o.y + e.y) / 2 + px(20));
        dl->AddCircleFilled(c, px(40) + px(16) * (1 - a), U(ImVec4(0.05f, 0.03f, 0.09f, 0.75f * a)), 48);
        icon_at(dl, c, 42, U(white(a)), !g_playing && g_frame == 0 ? ICO_PLAY : g_flash_icon);
    }
    // which battle, the shares
    string title = name_of(b.coop ? "coop_stages" : "stages", b.stage) + (b.rule.empty() ? "" : "  ·  " + b.rule);
    { Font f(T_STRONG); text_at(dl, ImVec2(o.x + px(20), o.y + px(8)), U(COL_TEXT), elide(title, b.coop ? mw - px(90) : mw * 0.5f - px(20))); }
    { Font f(T_TINY); text_at(dl, ImVec2(o.x + px(20), o.y + px(31)), U(COL_DIM), fmt_when(b.start)); }
    float bar = std::min(px(330), mw * 0.42f);
    share_bar(dl, ImVec2(e.x - bar - px(66), o.y + px(10)), bar);
    ImGui::SetCursorScreenPos(ImVec2(e.x - px(50), o.y + px(8)));
    if (icon_btn("link", ICO_LINK, T("c.copy_link"), 38)) copy_text(I.server + "/replay/" + std::to_string(id));
    // the controls
    ImVec2 q(o.x, o.y + mh + px(10)), qe(o.x + mw, o.y + H);
    dl->AddRectFilled(q, qe, U(COL_CARD, 0.94f), px(20));
    dl->AddRect(q, qe, U(COL_LINE), px(20), px(1), 0);
    float y = q.y + px(9);
    ImGui::SetCursorScreenPos(ImVec2(q.x + px(10), y));
    ImVec4 ink = over(theme().a);
    grad_rect(dl, ImVec2(q.x + px(10), y), ImVec2(q.x + px(54), y + px(44)), theme().a, theme().b, px(22));
    if (ImGui::InvisibleButton("play", ImVec2(px(44), px(44)), ImGuiButtonFlags_EnableNav)) play(!g_playing);
    icon_at(dl, ImVec2(q.x + px(32), y + px(22)), 23, U(ink), g_playing ? ICO_PAUSE : ICO_PLAY);
    tip(T(g_playing ? "replay.pause" : "replay.play"));
    float x = q.x + px(64);
    { Font f(F_bold, 16.5f);
      string t = clock_text(g_frame) + " / " + clock_text(b.frames);
      text_at(dl, ImVec2(x, y + px(13)), U(COL_TEXT), t);
      x += ImGui::CalcTextSize("0:00 / 0:00").x + px(16); }
    auto choices = [&](float cx, float cy, bool draw) {   // speed, map style, ink, paths; returns the width used
        float x0 = cx;
        auto put = [&](float w) { if (draw) ImGui::SetCursorScreenPos(ImVec2(cx, cy)); cx += w + px(8); };
        float sw2 = px(188);
        put(sw2);
        if (draw) segmented("speed", {"×1", "×2", "×4", "×8"}, &g_speed, 188, 38);
        if (b.has_relief || !draw) {
            put(px(38));
            if (draw && icon_btn("style", ICO_MAP_TRIFOLD, T(g_style ? "replay.full" : "replay.simple"), 38, g_style == 1)) g_style = !g_style;
        }
        put(px(38));
        if (draw) {
            ImGui::BeginDisabled(!b.has_ink);
            if (icon_btn("ink", ICO_DROP, T(b.has_ink ? "replay.ground" : "replay.no_ink"), 38, g_ink && b.has_ink)) g_ink = !g_ink;
            ImGui::EndDisabled();
        }
        put(px(38));
        if (draw && icon_btn("paths", ICO_PATH, T("replay.paths"), 38, g_paths)) g_paths = !g_paths;
        return cx - x0 - px(8);
    };
    float cw = choices(0, 0, false), tw = qe.x - px(16) - x - (two ? 0 : cw + px(16));
    ImGui::SetCursorScreenPos(ImVec2(x, y + (b.curve.empty() && !b.coop ? px(5) : -px(1))));
    timeline(tw);
    if (two) choices(q.x + px(10), y + px(52), true);
    else choices(qe.x - px(12) - cw, y + px(3), true);
    if (!side) return;
    // the players, the highlights
    float sx = o.x + mw + px(16);
    ImGui::SetCursorScreenPos(ImVec2(sx, o.y));
    size_t n = 0;
    for (auto& p : b.all) n += p.team == 0 || p.team == 1;
    float need = px(62) * (float)n + px(46), eh = std::max(px(150), H - need - px(12)), ph = H - eh - px(12);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(6), px(6)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(10), px(10)));
    ImGui::BeginChild("players", ImVec2(sw, ph), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollWithMouse);
    { ImDrawList* bg = ImGui::GetWindowDrawList();
      ImVec2 a = ImGui::GetWindowPos();
      bg->PushClipRectFullScreen();
      bg->AddRectFilled(a, ImVec2(a.x + sw, a.y + ph), U(COL_CARD, 0.94f), px(20));
      bg->PopClipRect(); }
    smooth_scroll();
    for (int t = 0; t < 2; t++)
        for (auto& p : b.all)
            if (p.team == t) player_card(p, ImGui::GetContentRegionAvail().x);
    if (!b.missing.empty()) label_dim(string(T("replay.missing")) + " " + b.missing, T_TINY);
    ImGui::EndChild();
    ImVec2 l0(sx, o.y + ph + px(12));
    dl->AddRectFilled(l0, ImVec2(sx + sw, o.y + H), U(COL_CARD, 0.94f), px(20));
    { Font f(T_STRONG); text_at(dl, ImVec2(l0.x + px(16), l0.y + px(10)), U(COL_TEXT), T("replay.events")); }
    ImGui::SetCursorScreenPos(ImVec2(l0.x + px(8), l0.y + px(38)));
    ImGui::BeginChild("events", ImVec2(sw - px(14), eh - px(48)), ImGuiChildFlags_NavFlattened);
    events_list(ImGui::GetContentRegionAvail().x - px(4));
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
}
