// A battle seen from above: the players' paths, the ink on the ground, splats, falls and specials, 60 frames per second.
// The same data and rules as the website's viewer (server/.../static/replay.js). The stage and its ink are put together
// on another thread, only when they change, in one picture that the page draws turned towards the first team's base.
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
void team_colours(const J& c) {
    for (size_t i = 0; i < 2; i++) {
        unsigned v = 0;
        bool ok = c.size() == 2 && sscanf(c.at(0).str().c_str(), "#%6x", &v) == 1 && sscanf(c.at(1).str().c_str(), "#%6x", &v) == 1;
        g_team[i] = kTeam[i];
        if (ok && sscanf(c.at(i).str().c_str(), "#%6x", &v) == 1) g_team[i] = ImVec4((float)(v >> 16 & 255) / 255, (float)(v >> 8 & 255) / 255, (float)(v & 255) / 255, 1);
        ImVec4 t = g_team[i];
        for (int k = 0; k < 12 && t.x * 0.3f + t.y * 0.59f + t.z * 0.11f < 0.42f; k++) t = mix(t, ImVec4(1, 1, 1, 1), 0.12f);
        g_team_text[i] = t;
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
    vector<float> scored;
};
struct Event { float f; char t; int s, o; string w; };   // t: h hit, d death, w water, o out, s special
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
string clock_text(float f) {
    int s = (int)(f / 60);
    char b[16];
    snprintf(b, sizeof b, "%d:%02d", s / 60, s % 60);
    return b;
}
void layout(Battle& b) {   // a quarter turn that puts the first team's base on the left, like the game's own map
    static const int turns[4][4] = {{1, 0, 0, 1}, {0, -1, 1, 0}, {-1, 0, 0, -1}, {0, 1, -1, 0}};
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
    const int* best = turns[0];
    for (auto& t : turns)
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
    layout(b);
    const J& m = d["map"];
    b.has_map = (bool)m;
    b.has_ink = b.has_map && !d["ink"].str().empty();
    b.land = (float)m["ground"].num();
    for (size_t i = 0; i < 4; i++) b.area[i] = (float)m["area"].at(i).num(), b.ink_area[i] = (float)d["ink_area"].at(i).num();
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
    ImVec2 at(ImVec2 p) const { return ImVec2(c.x + ((float)t[0] * p.x + (float)t[1] * p.y) * k, c.y + ((float)t[2] * p.x + (float)t[3] * p.y) * k); }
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
    for (int l = 0; l < 2; l++) {
        float w = l ? px(3.5f) : px(7), z = px(l ? 6 : 7);
        ImU32 col = U(l ? white() : ImVec4(0.06f, 0.047f, 0.086f, 0.85f), fade);
        dl->AddLine(ImVec2(s.x - z, s.y - z), ImVec2(s.x + z, s.y + z), col, w);
        dl->AddLine(ImVec2(s.x + z, s.y - z), ImVec2(s.x - z, s.y + z), col, w);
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
        if (!p) continue;
        shown++;
        bool by = x.t == 'd' && q;
        float k = std::min(1.f, d / 10), o = std::min(1.f, (260 - d) / 40) * k, ic = px(22);
        float w1 = by ? ImGui::CalcTextSize(q->name.c_str()).x + px(6) : 0, w = px(24) + w1 + ic + ImGui::CalcTextSize(p->name.c_str()).x, x0 = e.x - px(6) - w + (1 - k) * (1 - k) * px(60);
        dl->AddRectFilled(ImVec2(x0, y), ImVec2(x0 + w, y + h), U(ImVec4(0.08f, 0.063f, 0.114f, 0.88f), o), h / 2);
        float cx = x0 + px(12), ty = y + (h - ImGui::GetFontSize()) / 2;
        if (by) text_at(dl, ImVec2(cx, ty), U(team_text(q->team), o), q->name), cx += w1;
        icon_at(dl, ImVec2(cx + px(7), y + h / 2), 15, U(by ? COL_TEXT : x.t == 's' ? COL_WARN : x.t == 'd' ? COL_BAD : COL_CYAN, o), by ? ICO_CROSSHAIR : x.t == 's' ? ICO_SPARKLE : x.t == 'd' ? ICO_SKULL : ICO_DROP);
        text_at(dl, ImVec2(cx + ic, ty), U(team_text(p->team), o), p->name);
        y += px(33) * k;
    }
}
// the start, the last minute, and at the end how much each team covers
void banner(ImDrawList* dl, ImVec2 a, ImVec2 e) {
    const Battle& b = *g_b;
    float left = b.frames - g_frame, W = e.x - a.x, k = 0;
    const char* big = nullptr;
    if (g_frame > 0 && g_frame < 70) big = T("replay.go"), k = g_frame / 70;
    else if (left < 3600 && left > 3480 && b.frames > 5400) big = T("replay.minute"), k = (3600 - left) / 120;
    if (big) {
        float t = std::min(1.f, k * 6);
        Font f(F_black, std::min(54.f, W / px(1) / 11) * (1.6f - 0.6f * t));
        ImVec2 s = ImGui::CalcTextSize(big);
        lined_text(dl, ImVec2((a.x + e.x - s.x) / 2, (a.y + e.y - s.y) / 2), white(), big, std::min(1.f, (1 - k) * 5) * t, 3);
    }
    float s[2];
    if (left > 0 || !g_ink || !covered(b, s)) return;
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
    View v{ImVec2((a.x + e.x) / 2, (a.y + e.y) / 2), std::min(W / (2 * b.bw), H / (2 * b.bh)), b.turn};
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
    for (auto& p : b.all) {   // where each one starts
        if (p.pos.empty() || p.team < 0) continue;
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
    for (auto& p : b.all)
        if (alive(p) && firing(p, f)) spray(dl, v, p, R);
    for (auto& p : b.all) {
        if (!alive(p)) continue;
        ImVec2 s = v.at(position(p, f)), h = heading(p, f, v.t);
        ImVec4 c = team_col(p.team);
        float since = -1, g = std::clamp(value(p.special, f), 0.f, 1.f);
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
        {   // the way the player goes
            ImVec2 tip_(s.x + h.x * R * 1.62f, s.y + h.y * R * 1.62f), l(s.x + (h.x * 0.86f + h.y * 0.62f) * R, s.y + (h.y * 0.86f - h.x * 0.62f) * R), r(s.x + (h.x * 0.86f - h.y * 0.62f) * R, s.y + (h.y * 0.86f + h.x * 0.62f) * R);
            dl->AddTriangle(tip_, r, l, U(ImVec4(0.063f, 0.047f, 0.086f, 0.8f)), px(3));
            dl->AddTriangleFilled(tip_, r, l, U(c));
        }
        dl->AddCircleFilled(s, R, U(ImVec4(0.114f, 0.09f, 0.16f, 1)), 40);
        if (SDL_Texture* t = game_weapon(p.weapon)) picture_fit(dl, t, ImVec2(s.x - R * 0.82f, s.y - R * 0.82f), ImVec2(s.x + R * 0.82f, s.y + R * 0.82f), U(white()));
        dl->AddCircle(s, R, U(c), 40, px(3));
        if (g > 0.02f && since < 0) {   // the special gauge around it
            dl->PathClear();
            dl->PathArcTo(s, R + px(3.5f), -1.5708f, -1.5708f + 6.2832f * g, 40);
            dl->PathStroke(U(COL_WARN), g >= 1 ? px(3.5f + std::sin(f / 6)) : px(2.5f), 0);
        }
        if (W > px(460) || b.all.size() < 5) {
            Font ft(F_bold, W < px(560) ? 13 : 15);
            ImVec2 ts = ImGui::CalcTextSize(p.name.c_str());
            lined_text(dl, ImVec2(s.x - ts.x / 2, s.y + R + px(4)), white(), p.name);
        }
        if (since >= 0 && since < 100) {
            float k = std::min(1.f, since / 10);
            Font ft(F_bold, 13 + 2 * k);
            string t = T("replay.special");
            ImVec2 ts = ImGui::CalcTextSize(t.c_str());
            lined_text(dl, ImVec2(s.x - ts.x / 2, s.y - R * 2 - px(18) * k), COL_WARN, t, std::min(1.f, (100 - since) / 25));
        }
    }
    feed(dl, a, e);
    banner(dl, a, e);
    dl->PopClipRect();
}
void share_bar(ImDrawList* dl, ImVec2 a, float w) {   // how much of the ground each team covers
    Battle& b = *g_b;
    float s[2];
    if (!covered(b, s)) return;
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
    if (SDL_Texture* t = game_weapon(p.weapon)) picture_fit(dl, t, ImVec2(q.x + px(9), q.y + px(7)), ImVec2(q.x + px(51), q.y + px(49)), U(white(o)));
    if (dead) icon_at(dl, ImVec2(q.x + px(30), q.y + h / 2), 26, U(COL_BAD), ICO_SKULL);
    int kills = 0, deaths = 0;
    for (float f : p.scored) kills += f <= g_frame;
    for (auto& d : p.down) deaths += d.first <= g_frame;
    float rx = e.x - px(10);
    { Font f(F_bold, 14.5f);
      string s = std::to_string(kills) + " / " + std::to_string(deaths);
      float tw = ImGui::CalcTextSize(s.c_str()).x;
      text_at(dl, ImVec2(rx - tw, q.y + px(8)), U(COL_TEXT, o), s);
      icon_at(dl, ImVec2(rx - tw - px(11), q.y + px(16)), 14, U(c, o), ICO_CROSSHAIR);
      int i = at_or_before(p.painted, g_frame);
      string t = fmt_num(i < 0 ? 0 : (int64_t)p.painted[(size_t)i].v);
      float uw = ImGui::CalcTextSize(t.c_str()).x;
      text_at(dl, ImVec2(rx - uw, q.y + px(30)), U(COL_DIM, o), t);
      icon_at(dl, ImVec2(rx - uw - px(11), q.y + px(38)), 14, U(COL_DIM, o), ICO_DROP);
      rx -= std::max(tw, uw) + px(26); }
    { Font f(F_bold, 15.5f); text_at(dl, ImVec2(x, q.y + px(7)), U(COL_TEXT, o), elide(p.name, rx - x)); }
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
        if (x.t == 'd' && k) {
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
    bool graph = !b.curve.empty() && b.land > 0;
    float h = px(graph ? 46 : 34), cy = p.y + (graph ? px(39) : h / 2);
    ImGui::InvisibleButton("##time", ImVec2(w, h));
    bool act = ImGui::IsItemActive(), hv = ImGui::IsItemHovered() || act;
    float mx = std::clamp((ImGui::GetIO().MousePos.x - p.x) / w, 0.f, 1.f);
    if (act) seek(mx * b.frames);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float t = px(hv ? 5 : 4), k = b.frames > 0 ? g_frame / b.frames : 0;
    if (graph) {   // the whole battle: the ground of team 0 from below, of team 1 from above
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
        float ex = p.x + w * x.f / std::max(1.f, b.frames);
        ImU32 c = U(q ? team_col(q->team) : kGrey, 0.95f);
        if (x.t == 's') dl->AddCircleFilled(ImVec2(ex, p.y + px(4)), px(2.6f), c, 12);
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
    string title = name_of("stages", b.stage) + (b.rule.empty() ? "" : "  ·  " + b.rule);
    { Font f(T_STRONG); text_at(dl, ImVec2(o.x + px(20), o.y + px(8)), U(COL_TEXT), elide(title, mw * 0.5f - px(20))); }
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
    ImGui::SetCursorScreenPos(ImVec2(x, y + (b.curve.empty() ? px(5) : -px(1))));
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
