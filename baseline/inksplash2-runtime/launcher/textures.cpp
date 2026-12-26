// Pictures loaded in the background and kept while they are shown (net.h).
#include "net.h"
#include "widgets.h"
#include "stb_image.h"

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <thread>
#include <unordered_map>

namespace {
struct Entry {
    SDL_Texture* t = nullptr;
    bool asked = false, failed = false;
    double seen = 0;
    size_t bytes = 0;
};
std::unordered_map<string, Entry> g_tex;
std::mutex g_mu;
std::condition_variable g_cv;
std::deque<std::pair<string, std::function<Bitmap()>>> g_todo;
std::deque<std::pair<string, Bitmap>> g_done;
vector<std::thread> g_threads;
bool g_stop = false;
size_t g_bytes = 0;

void worker() {
    for (;;) {
        std::pair<string, std::function<Bitmap()>> w;
        {
            std::unique_lock<std::mutex> l(g_mu);
            g_cv.wait(l, [] { return g_stop || !g_todo.empty(); });
            if (g_stop) return;
            w = std::move(g_todo.back());   // (the last asked is what is on screen)
            g_todo.pop_back();
        }
        Bitmap b = w.second();
        {
            std::lock_guard<std::mutex> l(g_mu);
            g_done.emplace_back(w.first, std::move(b));
        }
        SDL_Event e{};
        e.type = SDL_EVENT_USER;
        SDL_PushEvent(&e);
    }
}
}  // namespace

Bitmap bitmap_from_file(const string& path) {
    string d = read_file(path, 32 << 20);
    Bitmap b;
    int n;
    if (d.empty()) return b;
    if (unsigned char* p = stbi_load_from_memory((const stbi_uc*)d.data(), (int)d.size(), &b.w, &b.h, &n, 4)) {
        b.px.assign(p, p + (size_t)b.w * (size_t)b.h * 4);
        stbi_image_free(p);
    }
    return b;
}
Bitmap bitmap_shrink(const Bitmap& b, int side) {
    if (side <= 0 || (b.w <= side && b.h <= side)) return b;
    Bitmap o;
    double k = (double)std::max(b.w, b.h) / side;
    o.w = std::max(1, (int)(b.w / k));
    o.h = std::max(1, (int)(b.h / k));
    o.px.resize((size_t)o.w * (size_t)o.h * 4);
    for (int y = 0; y < o.h; y++)
        for (int x = 0; x < o.w; x++) {
            int x0 = x * b.w / o.w, x1 = std::max(x0 + 1, (x + 1) * b.w / o.w), y0 = y * b.h / o.h, y1 = std::max(y0 + 1, (y + 1) * b.h / o.h);
            uint32_t s[4] = {}, n = 0;
            for (int j = y0; j < y1; j++)
                for (int i = x0; i < x1; i++, n++) {
                    const uint8_t* p = &b.px[((size_t)j * (size_t)b.w + (size_t)i) * 4];
                    for (int c = 0; c < 3; c++) s[c] += p[c] * (uint32_t)p[3];
                    s[3] += p[3];
                }
            uint8_t* q = &o.px[((size_t)y * (size_t)o.w + (size_t)x) * 4];
            for (int c = 0; c < 3; c++) q[c] = (uint8_t)(s[3] ? s[c] / s[3] : 0);
            q[3] = (uint8_t)(s[3] / n);
        }
    return o;
}

SDL_Texture* tex_get(const string& key, const std::function<Bitmap()>& load) {
    Entry& e = g_tex[key];
    e.seen = anim::now();
    if (e.t || e.failed) return e.t;
    if (!e.asked) {
        e.asked = true;
        std::lock_guard<std::mutex> l(g_mu);
        if (g_threads.empty())
            for (int i = 0; i < 2; i++) g_threads.emplace_back(worker);
        g_todo.emplace_back(key, load);
        g_cv.notify_one();
    }
    return nullptr;
}
bool tex_failed(const string& key) {
    auto it = g_tex.find(key);
    return it != g_tex.end() && it->second.failed;
}
void tex_forget(const string& p) {
    for (auto it = g_tex.begin(); it != g_tex.end();) {
        if (!starts_with(it->first, p) || (it->second.asked && !it->second.t && !it->second.failed)) { ++it; continue; }
        if (it->second.t) SDL_DestroyTexture(it->second.t), g_bytes -= it->second.bytes;
        it = g_tex.erase(it);
    }
}
void tex_pump() {
    for (int n = 0; n < 12; n++) {   // (a few per frame)
        std::pair<string, Bitmap> d;
        {
            std::lock_guard<std::mutex> l(g_mu);
            if (g_done.empty()) break;
            d = std::move(g_done.front());
            g_done.pop_front();
        }
        Entry& e = g_tex[d.first];
        if (d.second.w > 0) e.t = texture_from_rgba(d.second.px.data(), d.second.w, d.second.h);
        e.failed = !e.t;
        e.bytes = d.second.px.size();
        if (e.t) g_bytes += e.bytes;
        anim::wake(0.4f);
    }
    if (g_bytes > (160u << 20))   // (what was not shown for ten seconds)
        for (auto it = g_tex.begin(); it != g_tex.end();) {
            if (it->second.t && anim::now() - it->second.seen > 10) {
                SDL_DestroyTexture(it->second.t);
                g_bytes -= it->second.bytes;
                it = g_tex.erase(it);
            } else {
                ++it;
            }
        }
}
void tex_stop() {
    {
        std::lock_guard<std::mutex> l(g_mu);
        g_stop = true;
        g_todo.clear();
    }
    g_cv.notify_all();
    for (auto& t : g_threads) t.join();
    g_threads.clear();
    for (auto& [k, e] : g_tex)
        if (e.t) SDL_DestroyTexture(e.t);
    g_tex.clear();
}
