// Audio mods (modpack.h) applied while the game plays. Nothing of the player's files is touched: a voice of the audio renderer is known
// by its first bytes (sound_index.h), and what it gives is replaced by the mod's sound, at the same volume and through the same effects.
// The game plays many short sounds higher or lower than recorded: ours is heard as its author made it, and follows what changes while it lasts
// (a loop follows the game's pitch). The original is still read underneath: the game keeps its own time, and it comes back in place when the mod is turned off.
//  - the original loops: ours loops too (loop_start, loop_end). It does not: ours is played once, and may be longer (the voice is held).
//  - several mods for one sound: the first of the list.
// INKSPLASH_MODS_DIR: the folder (the launcher gives it); 0: none. INKSPLASH_MODS_HEARD=1 (somebody makes a mod in the launcher): the
// sounds played are written down in heard.txt, the last one first, "TIMES NAME".
#include "hle.h"
#include "mods.h"
#include "sound_index.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <thread>

std::string inksplash_data_home();   // hle_fs.cpp
const char* fs_rom_dir();
std::string fs_aoc_dir();
namespace mods {
namespace {
struct Set {                                     // what is on; made by the watcher, never changed afterwards
    std::vector<std::shared_ptr<Loaded>> on;     // the first one wins
    std::unordered_map<int, std::pair<std::shared_ptr<Loaded>, const ModSound*>> by_sound;
};
std::shared_ptr<const Set> g_set;                // (audio_lock)
uint32_t g_gen = 1;                              // (audio_lock)
SoundIndex g_index;                              // ready once g_ready
std::atomic<bool> g_ready{false};
const bool g_note = getenv("INKSPLASH_MODS_HEARD") && !strcmp(getenv("INKSPLASH_MODS_HEARD"), "1");
std::vector<int> g_heard;                        // (audio_lock) since the watcher last looked

std::mutex g_mu;                                 // what follows
std::condition_variable g_wake;
ModList g_list;
std::map<std::string, Info> g_info;              // by id
std::atomic<uint32_t> g_list_gen{1};
bool g_changed;                                  // by the menu: to be saved

std::string env(const char* k) { const char* e = getenv(k); return e ? e : ""; }
const std::string& folder() {
    static const std::string d = [] {
        if (getenv("INKSPLASH_MODS_DIR")) return env("INKSPLASH_MODS_DIR") == "0" ? std::string() : env("INKSPLASH_MODS_DIR");
#ifdef _WIN32
        std::string u = env("INKSPLASH_USERDATA");
        while (u.size() > 1 && (u.back() == '/' || u.back() == '\\')) u.pop_back();
        const size_t s = u.find_last_of("/\\");
        return s == std::string::npos ? std::string("mods") : u.substr(0, s) + "/mods";
#else
        return inksplash_data_home() + "/mods";
#endif
    }();
    return d;
}
std::string stamp() {   // (cheap: looked at twice a second)
    std::string s;
    std::error_code ec;
    for (std::filesystem::directory_iterator d(std::filesystem::u8path(folder()), ec), e; !ec && d != e; d.increment(ec)) {
        std::error_code e2;
        if (d->path().extension() == ".inkmod" || d->path().filename() == "mods.txt")
            s += path_u8(d->path().filename()) + " " + std::to_string((long long)d->last_write_time(e2).time_since_epoch().count()) + " " + std::to_string((long long)d->file_size(e2)) + "\n";
    }
    return s;
}
void write_heard() {
    static std::map<std::string, std::pair<int, uint64_t>> all;    // times, when (counted)
    static uint64_t when;
    static bool changed;
    static std::chrono::steady_clock::time_point last;
    std::vector<int> now;
    { std::lock_guard<std::mutex> l(audio_lock()); now.swap(g_heard); }
    for (int i : now) { auto& a = all[g_index.all[(size_t)i].name]; a.first++; a.second = ++when; changed = true; }
    if (!changed || std::chrono::steady_clock::now() - last < std::chrono::seconds(4)) return;
    changed = false;
    last = std::chrono::steady_clock::now();
    std::vector<std::pair<uint64_t, std::string>> v;
    for (auto& [n, a] : all) v.push_back({a.second, std::to_string(a.first) + " " + n});
    std::sort(v.rbegin(), v.rend());
    if (v.size() > 500) v.resize(500);
    const auto p = std::filesystem::u8path(folder() + "/heard.txt"), t = std::filesystem::u8path(folder() + "/heard.txt.new");
    std::error_code ec;
    { std::ofstream f(t); for (auto& x : v) f << x.second << "\n"; f.close(); if (!f) return; }
    std::filesystem::rename(t, p, ec);
}
void watch() {
    std::string seen = "?";
    std::map<std::string, std::pair<std::string, std::shared_ptr<Loaded>>> kept;   // by id: its file's date and size, and the mod when it is on
    std::vector<std::shared_ptr<Loaded>> old;                                      // turned off, maybe still being played
    for (;;) {
        {
            std::unique_lock<std::mutex> l(g_mu);
            g_wake.wait_for(l, std::chrono::milliseconds(500), [] { return g_changed; });
            if (g_changed) { g_changed = false; if (!g_list.save(folder())) printf("[mods] can't write %s/mods.txt\n", folder().c_str()); }
        }
        old.erase(std::remove_if(old.begin(), old.end(), [](auto& s) { return s.use_count() == 1; }), old.end());   // (freed here, not by the audio)
        if (g_note && g_ready) write_heard();
        const std::string now = stamp();
        if (now == seen) continue;
        seen = now;
        ModList list;
        list.load(folder());
        if (list.mods.empty() && !g_ready && !g_note) continue;
        if (!g_ready) {
            const auto t0 = std::chrono::steady_clock::now();
            if (!g_index.open(folder() + "/sounds.idx", SoundIndex::sound_roots(fs_rom_dir(), fs_aoc_dir()))) { printf("[mods] the game's sounds were not found\n"); return; }
            printf("[mods] %zu sounds of the game known in %d ms\n", g_index.all.size(), (int)std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            g_ready = true;
        }
        auto set = std::make_shared<Set>();
        std::map<std::string, Info> info;
        for (auto& m : list.mods) {
            const std::string f = ModList::file(folder(), m.id);
            std::error_code ec;
            const auto p = std::filesystem::u8path(f);
            const std::string date = std::to_string((long long)std::filesystem::last_write_time(p, ec).time_since_epoch().count()) + " " + std::to_string((long long)std::filesystem::file_size(p, ec));
            auto& k = kept[m.id];
            const bool want = list.on && m.on, known = k.first == date;
            if (!known || (want && !k.second)) {
                auto x = std::make_shared<Loaded>();
                x->data = ModPack::load(f);
                if (!x->pack.read(x->data.data(), x->data.size()) || x->pack.id != m.id) { printf("[mods] %s: refused (%s)\n", m.id.c_str(), x->pack.error.c_str()); k = {date, nullptr}; continue; }
                k = {date, x};
                info[m.id] = {m.id, x->pack.name, x->pack.author, (int)x->pack.sounds.size(), m.on};
            } else {
                std::lock_guard<std::mutex> l(g_mu);
                auto it = g_info.find(m.id);
                if (it == g_info.end()) continue;   // (refused before)
                info[m.id] = it->second; info[m.id].on = m.on;
            }
            if (!want) { k.second.reset(); continue; }
            set->on.push_back(k.second);
            int n = 0;
            for (auto& s : k.second->pack.sounds) {
                const int id = g_index.find(s.name);
                for (int i = id; i >= 0 && i < (int)g_index.all.size() && g_index.all[(size_t)i].name == s.name; i++) n += set->by_sound.emplace(i, std::make_pair(k.second, &s)).second;
            }
            printf("[mods] on: %s, %zu sounds (%d places)\n", k.second->pack.name.c_str(), k.second->pack.sounds.size(), n);
        }
        if (set->on.empty()) printf("[mods] none on, %zu there\n", list.mods.size());
        {
            std::lock_guard<std::mutex> l(g_mu);
            if (!g_changed) g_list = list;       // (the menu was not touched meanwhile)
            g_info = info;
            g_list_gen++;
        }
        std::shared_ptr<const Set> was;
        {
            std::lock_guard<std::mutex> l(audio_lock());
            was = g_set;
            g_set = set;
            g_gen++;
        }
        if (was) old.insert(old.end(), was->on.begin(), was->on.end());
    }
}
// what the mods that are on have for this voice
std::pair<std::shared_ptr<Loaded>, const ModSound*> wanted(const Play& p) {
    if (g_set) for (int s : p.sound) {
        if (s < 0) break;
        auto it = g_set->by_sound.find(s);
        if (it != g_set->by_sound.end()) return it->second;
    }
    return {nullptr, nullptr};
}
void take(Play& p, const std::shared_ptr<Loaded>& mod, const ModSound* what) {
    p.mod = mod; p.what = what; p.pos = 0;
    if (what && !p.r.open(mod->data.data() + what->at, what->size)) { p.mod.reset(); p.what = nullptr; }
}
float crom(float a, float b, float c, float d, float t) { return b + 0.5f * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a))); }
}

void start() {
    static std::once_flag once;
    std::call_once(once, [] { if (!folder().empty()) std::thread(watch).detach(); });
}
void begin(Play& p, const void* data, size_t size) {
    p.fresh = false;
    if (!g_ready || !data) return;
    const auto* hits = g_index.which((const uint8_t*)data, size);
    if (!hits) return;
    int n = 0, chans = 0, first = 0;
    for (int same = 1; same >= 0 && !n; same--)          // (the right length first; a stream's first block always has it)
        for (auto& h : *hits) {
            if ((h.size == size) != (same == 1)) continue;
            const SndInfo& s = g_index.all[(size_t)h.sound];
            if (n && p.sound[n - 1] == h.sound) { chans |= 1 << (h.ch & 1); continue; }
            if (n == 4) break;
            if (!n) { p.loop = s.loop; p.end = s.end; p.of = (int)s.ch.size(); first = h.ch; }
            p.sound[n++] = h.sound;
            chans |= 1 << (h.ch & 1);
        }
    if (!n) return;
    static uint32_t turn;                                // (left and right are the same: one each)
    p.ch = chans == 3 && p.of == 2 ? (int)(turn++ & 1) : first;
    if (g_note && g_heard.size() < 4096 && !p.ch) g_heard.push_back(p.sound[0]);
    p.gen = g_gen;
    const auto w = wanted(p);
    take(p, w.first, w.second);
    p.mix = p.what ? 1.0f : 0.0f;
    static const bool log = getenv("INKSPLASH_MODS_LOG") != nullptr;
    if (log) {
        const SndInfo& s = g_index.all[(size_t)p.sound[0]];
        std::string c;
        for (auto& h : *hits) if (h.sound == p.sound[0]) c += (c.empty() ? "" : ",") + std::to_string(h.ch);
        printf("[mods] played %s (%s of %d)%s\n", s.name.c_str(), c.c_str(), p.of, p.what ? " -> replaced" : "");
    }
}
bool holds(const Play& p) {
    return p.what && p.mix > 0 && !p.loop && p.end && p.heard + 14 >= p.end && p.pos < p.r.samples && p.held < 48000u * 60;
}
void render(Play& p, float* out, int n, double pitch, int rate) {
    if (p.sound[0] < 0) return;
    float to = p.what ? 1.0f : 0.0f;
    if (p.gen != g_gen) {                                // the list changed
        const auto w = wanted(p);
        if (w.first == p.mod && w.second == p.what) p.gen = g_gen;
        else if (p.mix > 0) to = 0;                      // (this one fades first, the next frame takes the other)
        else {
            p.gen = g_gen;
            if (p.loop || !w.second) take(p, w.first, w.second);   // (a short sound that has begun stays what it was)
            to = p.what ? 1.0f : 0.0f;
        }
    }
    if (!p.what) return;
    if (!p.loop && p.heard + 14 >= p.end) p.held += (uint64_t)n;
    if (p.base == 0) p.base = p.loop || pitch <= 0 ? 1 : pitch;
    const double step = std::min(8.0, p.r.rate * std::max(0.0, pitch / p.base) / rate);
    const double from = p.what->loop_start, till = p.loop ? p.what->loop_end : p.r.samples;
    if (p.shared < 0) p.shared = p.share;
    const float g0 = p.mix, g1 = to, s0 = p.shared * p.what->gain, s1 = p.share * p.what->gain;
    const auto at = [&](int64_t i) {
        if (i < 0) return 0.0f;
        if (p.loop && i >= (int64_t)till) i = (int64_t)from + (i - (int64_t)till) % (int64_t)(till - from);
        return p.of > 1 || p.r.ch < 2 ? p.r.at((uint32_t)i, p.ch & 1) : (p.r.at((uint32_t)i, 0) + p.r.at((uint32_t)i, 1)) * 0.5f;
    };
    float a = 0, b = 0, c = 0, d = 0;
    int64_t have = -10;
    for (int i = 0; i < n; i++) {
        const int64_t k = (int64_t)p.pos;
        if (k != have) {
            if (k == have + 1) { a = b; b = c; c = d; d = at(k + 2); }
            else { a = at(k - 1); b = at(k); c = at(k + 1); d = at(k + 2); }
            have = k;
        }
        const float f = (float)(i + 1) / (float)n, m = g0 + (g1 - g0) * f;
        out[i] = out[i] * (1 - m) + crom(a, b, c, d, (float)(p.pos - (double)k)) * (s0 + (s1 - s0) * f) * m;
        p.pos += step;
        if (p.loop && p.pos >= till) { p.pos -= till - from; have = -10; }
        else if (!p.loop && p.pos > till) p.pos = till;
    }
    p.mix = g1; p.shared = p.share;
    if (g1 == 0) { p.mod.reset(); p.what = nullptr; }
}

std::vector<Info> list(bool* all_on) {
    std::lock_guard<std::mutex> l(g_mu);
    std::vector<Info> v;
    if (all_on) *all_on = g_list.on;
    for (auto& m : g_list.mods) { auto it = g_info.find(m.id); if (it != g_info.end()) { v.push_back(it->second); v.back().on = m.on; } }
    return v;
}
void set(const std::string& id, bool on) {
    std::lock_guard<std::mutex> l(g_mu);
    if (id.empty()) g_list.on = on;
    for (auto& m : g_list.mods) if (m.id == id) m.on = on;
    g_changed = true;
    g_list_gen++;
    g_wake.notify_all();
}
uint32_t generation() { return g_list_gen; }
}
