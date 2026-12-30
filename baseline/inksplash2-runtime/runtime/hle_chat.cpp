// The text chat over the game: a panel on the right, and the last messages while it is closed. The server (server/cmd/
// inksplash2-server/chat.go) puts everyone in one conversation, and the players of a match, both teams, in their own while it lasts.
//
// Opens with the "chat" key (kbm_keys.h: Y), or Y in the settings menu on a controller. Enter sends, Tab opens the GIFs, Escape
// closes. While it is open the keyboard and the mouse are the chat's; the controller stays the game's, unless it opened the chat.
//
// GIFs: searched on KLIPY and loaded from it directly, as it asks (docs.klipy.com); the key comes from our server. Favourites are
// kept with the account, and can be made from links (KLIPY's, and Tenor's: where Discord's older favourites are). A link to
// a GIF of KLIPY, Tenor, Giphy or a Discord message, sent alone or in a message, shows as the GIF.
//
// Threads: the connection; two for GIFs (made when first needed); the painter, which draws the panel into a buffer. The render thread
// only takes the finished picture (chat_frame), the input threads only change the state.
#include "gif_play.h"
#include "json_lite.h"
#include "kbm_keys.h"
#include "live.h"
#include "osd_paint.h"
#include "osd_text.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <memory>
#include <mutex>
#include <random>
#include <thread>

struct InksTls;   // hle_ssl.cpp
InksTls* inks_tls_open(const std::string& public_host, std::string* name_out);
int inks_tls_read(InksTls* t, void* buf, int n, int wait_ms);
bool inks_tls_write(InksTls* t, const std::string& s);
void inks_tls_close(InksTls* t);
std::string inks_account_token();                        // hle_account.cpp
int inks_api(const char* method, const char* path, const std::string& token, const std::string& body, std::string* resp);   // hle_ssl.cpp
std::string key_prompts_name(const char* action);        // key_prompts.cpp
const char* osd_text(int t);                             // hle_menu.cpp
extern "C" int inks_match_running(void);                 // hle_inkrec.cpp
extern "C" void inksplash_input_lost(void);              // hle_kbm.inc

namespace {
double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
std::string fmt(int t, int n) { char b[400]; snprintf(b, sizeof b, osd_text(t), n); return b; }
std::string fmt(int t, const std::string& s) { char b[400]; snprintf(b, sizeof b, osd_text(t), s.c_str()); return b; }

// ---------------------------------------------------------------- the state
struct Gif { std::string url, slug, title; int w = 0, h = 0; };
struct Msg {
    long long id = 0, at = 0; uint64_t pid = 0; std::string name, text; Gif gif;
    double came = -100;                                  // when it arrived here (not for what was said before)
    std::vector<std::string> lines; float k = 0; bool head = true; float tall = 0;   // (layout)
};
struct Cell { Gif show, send; };                         // the same GIF: small for the picker, larger for the message
struct Media { int state = 0; GifPlay gif; double due = 0, seen = 0; size_t bytes = 0; int missed = 0; };   // 0 wanted, 1 loading, 2 ready, 3 cannot be read
enum What { NONE, FIELD, SEND, GIFS, CLOSE, MSG, STAR, CELL, TAB, MUTE, DEL, SILENCE, FAVMSG, DOWN, MUTEDS, UNMUTE, SAY, CLEAR };
struct Hit { float x0, y0, x1, y1; What what; long long id; bool operator==(const Hit& o) const { return what == o.what && id == o.id; } };
struct Place { float x, y, w, h; };

std::mutex g_mu;                                         // everything below, but the atomics
std::condition_variable g_paint_cv, g_work_cv;
std::atomic<bool> g_open{false}, g_pad{false}, g_pointer{false}, g_battle{false};
#if defined(__ANDROID__) && !defined(CHAT_PHONE)
#define CHAT_PHONE 1                                                  // (also defined by a test on a PC)
#endif
#ifdef CHAT_PHONE
constexpr bool kPhone = true;                                         // fingers, and a keyboard that covers half the picture: only when asked for
#else
constexpr bool kPhone = false;
#endif
std::atomic<bool> g_touch{false}, g_here_too{false};                  // opened by a finger; the chat's threads run
std::atomic<int> g_letters{0};                                        // the system's text input: 0 not wanted, else a new number each time it is asked for
std::atomic<int> g_right{0};                                          // pixels of the window the camera's hole takes
int letters_next() { static int n; return ++n; }
std::atomic<int> g_sw{0}, g_sh{0};
std::atomic<double> g_moved{-10};
uint32_t g_gen = 1;
double g_opened_at = 0;
bool g_here = false;                                     // connected
int g_refused = 0;                                       // the server's last answer, when it was not a conversation
std::deque<std::string> g_out;                           // to be sent
uint64_t g_me = 0;
bool g_admin = false, g_match = false;
int g_people = 0, g_most = 200;
std::string g_key, g_cid;                                // KLIPY
std::deque<Msg> g_log;
std::vector<Gif> g_favs;
std::vector<std::pair<uint64_t, std::string>> g_muted;
bool g_show_muted = false;
struct Field { std::string s; size_t at = 0; } g_say, g_find;   // what is being written, and where (bytes)
std::string g_composing;
std::string g_note; double g_note_at = -100; int g_added = 0;   // (a line above the field; the favourites it counts)
bool g_gifs = false; int g_tab = 0;                      // the picker; 0 KLIPY, 1 favourites
std::vector<Cell> g_cells; int g_page = 0; bool g_more = false, g_asking = false, g_failed = false; std::string g_asked = "\1"; double g_typed = 0;
int g_sel = -1; long long g_picked = 0;
float g_up = 0, g_gifs_down = 0;                         // scrolled: the messages (up from the last one), the picker
long long g_laid = 0; bool g_fresh_below = false;
std::vector<Hit> g_hits; std::vector<Place> g_places;
Hit g_over{0, 0, 0, 0, NONE, 0};
float g_x = 0, g_y = 0, g_mx = -1, g_my = -1;            // where the panel is, the mouse in it
float g_page_tall = 100, g_field[4] = {0, 0, 1, 1};
double g_seen_hint = 0;
std::map<std::string, std::shared_ptr<Media>> g_media;
struct Job { int kind; std::string a, b; int page; std::string c; };
enum { J_LIST, J_LINK_FAV, J_LINK_SAY, J_SHARE };
std::deque<Job> g_jobs;
bool g_workers = false;

bool on() { return g_live[LV_CHAT] > 0; }
bool gifs_on() { return g_live[LV_CHAT] > 1; }
void changed() { g_gen++; g_paint_cv.notify_one(); }
void note(const std::string& s) { g_note = s; g_note_at = now_s(); g_added = 0; changed(); }
void note_added(int n) {
    const int all = (now_s() - g_note_at > 5 ? 0 : g_added) + n;
    note(fmt(OT_GIF_ADDED, all));
    g_added = all;
}
void tell(const std::string& s) { g_out.push_back(s); while (g_out.size() > 50) g_out.pop_front(); }

// ---------------------------------------------------------------- addresses
const char* const kMedia[] = {"static.klipy.com", "static1.klipy.com", "static2.klipy.com", "media.tenor.com", "media1.tenor.com", "c.tenor.com"};
bool split(const std::string& url, std::string& host, std::string& path) {
    if (url.size() > 500 || url.compare(0, 8, "https://")) return false;
    for (unsigned char c : url) if (c <= ' ' || c >= 0x7f || c == '"' || c == '\\' || c == '<' || c == '>') return false;
    const size_t s = url.find('/', 8);
    host = url.substr(8, s == std::string::npos ? s : s - 8);
    path = s == std::string::npos ? "/" : url.substr(s);
    if (host.empty() || host.size() > 100) return false;
    for (char& c : host) { c = (char)tolower((unsigned char)c); if (!isalnum((unsigned char)c) && c != '.' && c != '-') return false; }
    return true;
}
bool ends(const std::string& s, const char* e) { const size_t n = strlen(e); return s.size() >= n && !s.compare(s.size() - n, n, e); }
std::vector<std::string> parts(const std::string& path) {  // "/a/b/c" -> a, b, c
    std::vector<std::string> v;
    for (size_t p = 1; p < path.size();) { const size_t e = std::min(path.find('/', p), path.size()); v.push_back(path.substr(p, e - p)); p = e + 1; }
    return v;
}
bool made_of(const std::string& s, size_t least, size_t most, bool digits, const char* also = "") {
    return s.size() >= least && s.size() <= most && std::all_of(s.begin(), s.end(), [&](unsigned char c) { return digits ? c >= '0' && c <= '9' : isalnum(c) || (c && strchr(also, c)); });
}
const char* const kDiscord = "cdn.discordapp.com";
bool media_url(const std::string& url) {
    std::string h, p;
    if (!split(url, h, p) || p.find_first_of("?#") != std::string::npos) return false;
    if (h == "media.giphy.com") { const auto v = parts(p); return v.size() == 3 && v[0] == "media" && made_of(v[1], 5, 40, false) && v[2] == "200.gif"; }
    if (h == kDiscord) {                                 // (an attachment without its signature: worker())
        const auto v = parts(p);
        if (v.size() != 4 || v[0] != "attachments" || !made_of(v[1], 15, 22, true) || !made_of(v[2], 15, 22, true) || !made_of(v[3], 5, 300, false, "._%()~-")) return false;
    }
    for (char& c : p) c = (char)tolower((unsigned char)c);
    return ends(p, ".gif") && (h == kDiscord || std::any_of(std::begin(kMedia), std::end(kMedia), [&](const char* m) { return h == m; }));
}
// Giphy's links hold the GIF's number: giphy.com/gifs/some-words-NUMBER, media2.giphy.com/media/v1.xyz/NUMBER/giphy.gif, i.giphy.com/NUMBER.gif.
// The size 200 pixels high keeps every picture, for a fraction of the original's weight.
std::string giphy(const std::string& h, const std::string& path) {
    const auto v = parts(path);
    std::string id;
    if (h == "giphy.com") {
        if (v.size() < 2 || (v[0] != "gifs" && v[0] != "stickers" && v[0] != "clips" && v[0] != "embed" && v[0] != "media")) return "";
        id = v[1].substr(v[1].rfind('-') + 1);           // (no '-': all of it)
    } else if (v.size() >= 3 && v[0] == "media") id = v[v.size() - 2];
    else if (h == "i.giphy.com" && v.size() == 1) id = v[0].substr(0, v[0].find('.'));
    return made_of(id, 5, 40, false) ? "https://media.giphy.com/media/" + id + "/200.gif" : "";
}
// A pasted link. 1: a GIF's own address, in g; 2: a page that leads to one (KLIPY, Tenor); 0: something else
int link_kind(std::string url, Gif& g) {
    if (!url.compare(0, 7, "http://")) url = "https://" + url.substr(7);
    if (const size_t q = url.find_first_of("?#"); q != std::string::npos) url.resize(q);
    std::string h, p;
    if (!split(url, h, p)) return 0;
    if (!h.compare(0, 4, "www.")) h = h.substr(4);
    if (h == "media.discordapp.net") url = std::string("https://") + kDiscord + p;
    else if (h == "giphy.com" || ends(h, ".giphy.com")) url = giphy(h, p);
    if (media_url(url)) { g = Gif{url, "", "", 0, 0}; return 1; }
    g.url = url;
    if (h == "klipy.com" && (p.find("/gifs/") != std::string::npos || p.find("/gif/") != std::string::npos)) return 2;
    return h == "tenor.com" && (p.find("/view/") != std::string::npos || (parts(p).size() == 1 && ends(p, ".gif"))) ? 2 : 0;   // (the second: its short links)
}
// The next link of a text, from p: where it starts and ends. False: no more
bool next_link(const std::string& s, size_t p, size_t& a, size_t& e) {
    a = s.find("http", p);
    if (a == std::string::npos) return false;
    e = std::min(s.find_first_of(" \t\r\n\"'<>),;|", a), s.size());
    return true;
}
std::string escaped(const std::string& s) {
    std::string o;
    char b[4];
    for (unsigned char c : s) if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c; else { snprintf(b, sizeof b, "%%%02X", c); o += b; }
    return o;
}
std::string gif_json(const Gif& g) {
    return "{\"url\":" + Json::quote(g.url) + ",\"slug\":" + Json::quote(g.slug) + ",\"title\":" + Json::quote(g.title) + ",\"w\":" + std::to_string(g.w) +
           ",\"h\":" + std::to_string(g.h) + "}";
}
Gif gif_from(const Json& j) {
    Gif g{j["url"].str, j["slug"].str, j["title"].str, (int)j["w"].i(), (int)j["h"].i()};
    if (!media_url(g.url)) g.url.clear();
    if (g.w < 1 || g.h < 1 || g.w > 4096 || g.h > 4096) g.w = g.h = 0;
    return g;
}

// ---------------------------------------------------------------- HTTPS for the GIFs: one connection kept per thread
struct Https {
    InksTls* t = nullptr;
    std::string host, rest, to;                          // (to: where the last answer sends)
    ~Https() { inks_tls_close(t); }
    void drop() { inks_tls_close(t); t = nullptr; rest.clear(); }
    bool more(double until) {
        char b[16384];
        while (now_s() < until) {
            const int n = inks_tls_read(t, b, sizeof b, 500);
            if (n < 0) return false;
            if (n > 0) { rest.append(b, (size_t)n); return true; }
        }
        return false;
    }
    // the answer's status (0: none) and body, of `most` bytes at the most
    int ask(const std::string& h, const std::string& path, const std::string* post, size_t most, std::string& body, const char* also = "") {
        for (int turn = 0; turn < 2; turn++) {
            const bool old = t && host == h;
            if (!old) { drop(); host = h; t = inks_tls_open(h, nullptr); if (!t) return 0; }
            std::string rq = std::string(post ? "POST " : "GET ") + path + " HTTP/1.1\r\nHost: " + h + "\r\nUser-Agent: Inksplash2\r\nAccept: */*\r\nAccept-Encoding: identity\r\n";
            if (post) rq += "Content-Type: application/json\r\nContent-Length: " + std::to_string(post->size()) + "\r\n";
            rq += std::string(also) + "Connection: keep-alive\r\n\r\n";
            if (post) rq += *post;
            const double until = now_s() + 20;
            size_t e = std::string::npos;
            bool ok = inks_tls_write(t, rq);
            while (ok && (e = rest.find("\r\n\r\n")) == std::string::npos) ok = rest.size() < 65536 && more(until);
            if (!ok) { const bool none = rest.empty(); drop(); if (old && none) continue; return 0; }   // (a kept connection the server had closed: once more)
            std::string head = rest.substr(0, e);
            rest.erase(0, e + 4);
            const std::string as_is = head;
            for (char& c : head) c = (char)tolower((unsigned char)c);
            const size_t sp = head.find(' ');
            const int status = sp == std::string::npos ? 0 : atoi(head.c_str() + sp + 1);
            auto field = [&](const char* name) { const size_t a = head.find(std::string("\r\n") + name + ":"); return a == std::string::npos ? std::string() : head.substr(a + 3 + strlen(name), head.find("\r\n", a + 2) - a - 3 - strlen(name)); };
            to.clear();
            if (const size_t a = head.find("\r\nlocation:"); a != std::string::npos) {
                const size_t b = as_is.find_first_not_of(' ', a + 11);
                to = as_is.substr(b, as_is.find("\r\n", b) - b);
            }
            body.clear();
            bool whole = true;
            if (field("transfer-encoding").find("chunked") != std::string::npos) {
                for (;;) {
                    size_t le;
                    while ((le = rest.find("\r\n")) == std::string::npos) if (rest.size() > 100 || !more(until)) { drop(); return 0; }
                    const size_t n = strtoul(rest.c_str(), nullptr, 16);
                    if (n > most || body.size() + n > most) { drop(); return 0; }
                    while (rest.size() < le + 2 + n + 2) if (!more(until)) { drop(); return 0; }
                    body.append(rest, le + 2, n);
                    rest.erase(0, le + 2 + n + 2);
                    if (!n) break;
                }
            } else if (const std::string cl = field("content-length"); !cl.empty()) {
                const size_t n = strtoul(cl.c_str(), nullptr, 10);
                if (n > most) { drop(); return 0; }
                while (rest.size() < n) if (!more(until)) { drop(); return 0; }
                body = rest.substr(0, n);
                rest.erase(0, n);
            } else if (status != 204 && status != 304) {
                whole = false;
                while (rest.size() < most && more(until)) {}
                body.swap(rest);
            }
            if (!whole || field("connection").find("close") != std::string::npos) drop();
            return status;
        }
        return 0;
    }
};

// ---------------------------------------------------------------- KLIPY
const char* locale() {
    static const char* const l[8] = {"fr_FR", "en_US", "de_DE", "it_IT", "es_ES", "nl_NL", "ru_RU", "ja_JP"};
    return l[osd_lang()];
}
// one GIF of an answer: each comes in several sizes
bool cell_from(const Json& it, Cell& c) {
    struct V { Gif g; long long bytes; };
    std::vector<V> v;
    for (const char* size : {"xs", "sm", "md", "hd"}) {
        const Json& f = it["file"][size]["gif"];
        V x{Gif{f["url"].str, it["slug"].str, it["title"].str, (int)f["width"].i(), (int)f["height"].i()}, f["size"].i()};
        if (x.g.w > 0 && x.g.h > 0 && x.g.w <= 1024 && x.g.h <= 1024 && media_url(x.g.url)) v.push_back(x);
    }
    if (v.empty()) return false;
    std::sort(v.begin(), v.end(), [](const V& a, const V& b) { return a.g.w * a.g.h < b.g.w * b.g.h; });
    auto choose = [&](int w, int h, long long bytes) {
        for (auto& x : v) if (x.g.w >= w || x.g.h >= h) return x.bytes <= bytes ? x.g : v[0].g;
        return v.back().g;
    };
    c.show = choose(170, 170, 3 << 20);
    c.send = choose(240, 200, 5 << 20);
    return true;
}
void ask_list(bool from_start) {                         // g_mu held
    if (g_key.empty()) return;
    const std::string q = g_find.s;
    if (from_start) { g_cells.clear(); g_page = 0; g_more = true; g_gifs_down = 0; g_sel = g_pad ? 0 : -1; g_asked = q; g_failed = false; g_places.clear(); }
    if (g_asking || !g_more) { if (!from_start) return; }
    g_asking = true;
    g_jobs.push_back({J_LIST, g_asked, "", g_page + 1, ""});
    g_work_cv.notify_one();
}
bool add_fav(const Gif& g) {                             // g_mu held
    if (g.url.empty() || std::any_of(g_favs.begin(), g_favs.end(), [&](const Gif& f) { return f.url == g.url; })) return false;
    g_favs.insert(g_favs.begin(), g);
    tell("{\"t\":\"fav\",\"on\":true,\"gif\":" + gif_json(g) + "}");
    return true;
}
void drop_fav(const std::string& url) {
    for (auto& f : g_favs) if (f.url == url) { tell("{\"t\":\"fav\",\"on\":false,\"gif\":" + gif_json(f) + "}"); break; }
    std::erase_if(g_favs, [&](const Gif& f) { return f.url == url; });
}
bool is_fav(const std::string& url) { return std::any_of(g_favs.begin(), g_favs.end(), [&](const Gif& f) { return f.url == url; }); }
void say_gif(const Gif& g, const std::string& q, const std::string& text = "") {   // g_mu held
    if (!g_here) { note(osd_text(OT_CHAT_WAIT)); return; }
    tell("{\"t\":\"say\"," + (text.empty() ? "" : "\"text\":" + Json::quote(text) + ",") + "\"gif\":" + gif_json(g) + "}");
    if (!g.slug.empty() && !g_key.empty()) { g_jobs.push_back({J_SHARE, g.slug, q, 0, ""}); g_work_cv.notify_one(); }   // (KLIPY asks to be told)
    g_up = 0;
}
void say_text(const std::string& s) {                    // g_mu held
    if (!g_here) { note(osd_text(OT_CHAT_WAIT)); return; }
    tell("{\"t\":\"say\",\"text\":" + Json::quote(s) + "}");
}
void work_list(Https& net, const Job& j, const std::string& key, const std::string& cid) {
    std::string path = "/api/v1/" + escaped(key) + "/gifs/" + (j.a.empty() ? "trending?" : "search?q=" + escaped(j.a) + "&") + "page=" + std::to_string(j.page) +
                       "&per_page=24&customer_id=" + escaped(cid) + "&locale=" + locale() + "&content_filter=high&format_filter=gif", body;
    const int st = net.ask("api.klipy.com", path, nullptr, 4 << 20, body);
    const Json a = Json::parse(body);
    const Json& d = a["data"];
    std::lock_guard<std::mutex> l(g_mu);
    if (j.a != g_asked || j.page != g_page + 1) return;  // (another search since)
    g_asking = false;
    if (st != 200 || d["data"].kind != Json::Arr) {
        printf("[chat] GIF search: answer %d\n", st);
        g_failed = true; g_more = false;
    } else {
        for (auto& it : d["data"].arr) { Cell c; if (cell_from(it, c)) g_cells.push_back(std::move(c)); }
        g_page = j.page;
        g_more = d["has_next"].b() && g_cells.size() < 480;
    }
    changed();
}
// A page's link -> the GIF it shows. KLIPY: its interface; Tenor: the picture the page declares for previews (og:image and the like).
bool resolve(Https& net, const std::string& url, const std::string& key, const std::string& cid, Gif& g) {
    std::string host, path, body;
    if (!split(url, host, path)) return false;
    if (host.find("klipy.com") != std::string::npos) {
        while (path.size() > 1 && path.back() == '/') path.pop_back();
        const std::string slug = path.substr(path.rfind('/') + 1);
        if (key.empty() || slug.empty()) return false;
        if (net.ask("api.klipy.com", "/api/v1/" + escaped(key) + "/gifs/items?slugs=" + escaped(slug) + "&customer_id=" + escaped(cid), nullptr, 1 << 20, body) != 200) return false;
        const Json a = Json::parse(body);
        const Json& d = a["data"];
        const Json& list = d.kind == Json::Arr ? d : d["data"];
        Cell c;
        if (list.arr.empty() || !cell_from(list.arr[0], c)) return false;
        g = c.send;
        return true;
    }
    int st = net.ask("tenor.com", path, nullptr, 6 << 20, body);
    if ((st == 301 || st == 302 || st == 308) && split(net.to, host, path) && host == "tenor.com") st = net.ask(host, path, nullptr, 6 << 20, body);
    if (st != 200) return false;
    for (size_t p = 0; (p = body.find("https://media", p)) != std::string::npos; p += 8) {
        const std::string u = body.substr(p, body.find_first_of("\"' )<>\\?&", p) - p);
        if (media_url(u)) { g = Gif{u, "", "", 0, 0}; return true; }
    }
    return false;
}
// A GIF's file. Discord's need an address signed for the day: our server asks Discord for it.
bool fetch(Https& net, const std::string& url, std::string& body) {
    std::string host, path;
    if (!split(url, host, path)) return false;
    if (host == kDiscord) {
        std::string a;
        const int st = inks_api("GET", ("/api/chat/media?u=" + escaped(url)).c_str(), inks_account_token(), "", &a);
        const std::string to = st == 200 ? Json::parse(a)["url"].str : "";
        if (to.compare(0, url.size() + 1, url + "?") || !split(to, host, path)) { printf("[chat] a Discord GIF without its address: answer %d\n", st); return false; }
        // Discord makes it as small as it is shown, when it is told both sides (another shape would be cut): they are in the file's first bytes
        const int st2 = net.ask(host, path, nullptr, 12 << 20, body, "Range: bytes=0-9\r\n");
        if ((st2 == 206 || st2 == 200) && body.size() >= 10 && !body.compare(0, 4, "GIF8")) {
            auto side = [&](size_t i) { return (float)((uint8_t)body[i] | (uint8_t)body[i + 1] << 8); };
            const float w = side(6), h = side(8), k = std::min(400 / std::max(w, 1.0f), 260 / std::max(h, 1.0f));
            if (k < 1) {
                const std::string small = path + (path.back() == '&' ? "" : "&") + "width=" + std::to_string(std::max(1, (int)lroundf(w * k))) + "&height=" + std::to_string(std::max(1, (int)lroundf(h * k)));
                if (net.ask("media.discordapp.net", small, nullptr, 12 << 20, body) == 200) return true;
            }
        }
    }
    return net.ask(host, path, nullptr, 12 << 20, body) == 200;
}
void worker() {
    Https net;
    std::unique_lock<std::mutex> l(g_mu);
    for (;;) {
        if (!g_jobs.empty()) {
            const Job j = g_jobs.front();
            g_jobs.pop_front();
            const std::string key = g_key, cid = g_cid;
            l.unlock();
            if (j.kind == J_LIST) work_list(net, j, key, cid);
            else if (j.kind == J_SHARE) {
                std::string body, post = "{\"customer_id\":" + Json::quote(cid) + ",\"q\":" + Json::quote(j.b) + "}";
                net.ask("api.klipy.com", "/api/v1/" + escaped(key) + "/gifs/share/" + escaped(j.a), &post, 1 << 20, body);
            } else {
                Gif g;
                const bool ok = resolve(net, j.a, key, cid, g);
                std::lock_guard<std::mutex> m(g_mu);
                if (j.kind == J_LINK_SAY) { if (ok) say_gif(g, "", j.b); else say_text(j.c); }   // (no GIF there: the message as it was written)
                else if (!ok) note(osd_text(OT_CHAT_BAD));
                else if (add_fav(g)) note_added(1);
                changed();
            }
            l.lock();
            continue;
        }
        // the picture looked at last
        std::shared_ptr<Media> m;
        std::string url;
        const double t = now_s();
        for (auto& x : g_media) if (!x.second->state && t - x.second->seen < 2 && (!m || x.second->seen > m->seen)) m = x.second, url = x.first;
        if (!m) { g_work_cv.wait_for(l, std::chrono::seconds(30)); continue; }
        m->state = 1;
        l.unlock();
        std::string body;
        GifPlay g;
        const bool ok = fetch(net, url, body);
        const size_t bytes = body.size();
        const bool good = ok && g.open(std::move(body));
        l.lock();
        m->gif = std::move(g);
        m->bytes = bytes + m->gif.px.size() * 4;
        m->state = good ? 2 : 3;
        m->missed = good ? 0 : ok ? 99 : m->missed + 1;
        m->due = now_s() + m->gif.delay_ms / 1000.0;
        // forget what nobody has looked at for the longest, past 96 MB
        size_t all = 0;
        for (auto& x : g_media) all += x.second->bytes;
        while (all > (96u << 20)) {
            auto old = g_media.end();
            for (auto it = g_media.begin(); it != g_media.end(); ++it) if (it->second->state >= 2 && now_s() - it->second->seen > 2 && (old == g_media.end() || it->second->seen < old->second->seen)) old = it;
            if (old == g_media.end()) break;
            all -= old->second->bytes;
            g_media.erase(old);
        }
        changed();
    }
}
void need_workers() {
    if (g_workers) return;
    g_workers = true;
    for (int i = 0; i < 2; i++) std::thread(worker).detach();
}
Media* media(const std::string& url) {                   // g_mu held: the painter asks for what it shows
    auto& m = g_media[url];
    if (!m) m = std::make_shared<Media>();
    m->seen = now_s();
    if (m->state == 3 && m->missed < 4 && m->seen - m->due > 30 * m->missed) m->state = 0;   // (it did not come: again, three times)
    if (!m->state) {
        need_workers();
        g_work_cv.notify_one();
    }
    return m.get();
}

// ---------------------------------------------------------------- the conversation (WebSocket, RFC 6455)
Msg msg_from(const Json& j) {
    Msg m;
    m.id = j["id"].i(); m.at = j["at"].i(); m.pid = j["pid"].u();
    m.name = j["name"].str; m.text = j["text"].str;
    if (j["gif"].kind == Json::Obj) m.gif = gif_from(j["gif"]);
    return m;
}
void received(const std::string& s) {
    const Json j = Json::parse(s);
    const std::string& t = j["t"].str;
    std::lock_guard<std::mutex> l(g_mu);
    if (t == "hello") {
        g_here = true;
        g_me = j["me"].u(); g_admin = j["admin"].b(); g_most = std::clamp((int)j["max"].i(), 20, 1000);
        g_key = j["klipy"].str; g_cid = j["cid"].str;
        g_favs.clear(); g_muted.clear();
        for (auto& f : j["favs"].arr) if (Gif g = gif_from(f); !g.url.empty()) g_favs.push_back(g);
        for (auto& p : j["muted"].arr) g_muted.emplace_back(p["pid"].u(), p["name"].str);
        printf("[chat] connected\n");
    } else if (t == "room") {
        const bool other = g_match != j["match"].b();
        g_match = j["match"].b(); g_people = (int)j["n"].i();
        g_log.clear();
        for (auto& m : j["log"].arr) g_log.push_back(msg_from(m));
        g_laid = g_log.empty() ? 0 : g_log.back().id;
        g_picked = 0;
        if (other) { g_up = 0; g_fresh_below = false; }
    } else if (t == "n") g_people = (int)j["n"].i();
    else if (t == "msg") {
        g_log.push_back(msg_from(j));
        g_log.back().came = now_s();
        while (g_log.size() > 150) g_log.pop_front();
    } else if (t == "del") {
        const long long id = j["id"].i();
        std::erase_if(g_log, [&](const Msg& m) { return m.id == id; });
        if (g_picked == id) g_picked = 0;
    } else if (t == "no") {
        const std::string& w = j["why"].str;
        note(osd_text(w == "slow" ? OT_CHAT_SLOW : w == "silenced" ? OT_CHAT_SILENCED : OT_CHAT_BAD));
    }
    changed();
}
std::mt19937& dice() { static std::mt19937 r{std::random_device{}()}; return r; }   // (connection's thread only)
bool send_frame(InksTls* t, int op, const std::string& s) {
    std::string f(1, (char)(0x80 | op));
    if (s.size() < 126) f += (char)(0x80 | s.size());
    else { f += (char)(0x80 | 126); f += (char)(s.size() >> 8); f += (char)s.size(); }   // (never more than a few KB)
    const uint32_t m = dice()();
    const char k[4] = {(char)m, (char)(m >> 8), (char)(m >> 16), (char)(m >> 24)};
    f.append(k, 4);
    for (size_t i = 0; i < s.size(); i++) f += (char)(s[i] ^ k[i & 3]);
    return inks_tls_write(t, f);
}
// One connection, from its start to its end. Returns the HTTP status when it was refused, 0 no server, 101 it worked
int converse() {
    const std::string token = inks_account_token();
    if (token.empty()) return 401;
    std::string name, in;
    InksTls* t = inks_tls_open("", &name);
    if (!t) return 0;
    std::string key;
    for (int i = 0; i < 22; i++) key += "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"[dice()() & 63];
    key[21] = "AQgw"[dice()() & 3];
    char b[16384];
    bool ok = inks_tls_write(t, "GET /api/chat HTTP/1.1\r\nHost: " + name + "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: " +
                                key + "==\r\nAuthorization: Bearer " + token + "\r\nUser-Agent: Inksplash2\r\nX-Inksplash-Chat: 2\r\n\r\n");
    size_t e = std::string::npos;
    for (double until = now_s() + 15; ok && now_s() < until && (e = in.find("\r\n\r\n")) == std::string::npos;) {
        const int n = inks_tls_read(t, b, sizeof b, 500);
        if (n < 0 || in.size() > 65536) ok = false; else in.append(b, (size_t)n);
    }
    const int status = e == std::string::npos || in.compare(0, 5, "HTTP/") ? 0 : atoi(in.c_str() + in.find(' ') + 1);
    if (status != 101) { inks_tls_close(t); return status; }
    in.erase(0, e + 4);
    std::string whole;
    double heard = now_s();
    bool battle = false;
    while (ok && on()) {
        for (;;) {   // what is to be sent
            std::string s;
            {
                std::lock_guard<std::mutex> l(g_mu);
                if (g_out.empty()) break;
                s = g_out.front(); g_out.pop_front();
            }
            if (!(ok = send_frame(t, 1, s))) break;
        }
        if (ok && battle != g_battle) { battle = g_battle; ok = send_frame(t, 1, battle ? "{\"t\":\"state\",\"battle\":true}" : "{\"t\":\"state\",\"battle\":false}"); }
        if (!ok) break;
        const int n = inks_tls_read(t, b, sizeof b, 80);
        if (n < 0 || now_s() - heard > 75) break;                    // (the server says something every 25 s)
        if (!n) continue;
        heard = now_s();
        in.append(b, (size_t)n);
        while (in.size() >= 2) {
            const uint8_t f = (uint8_t)in[0], l = (uint8_t)in[1];
            size_t len = l & 127, at = 2;
            if (len == 126) { if (in.size() < 4) break; len = (size_t)(uint8_t)in[2] << 8 | (uint8_t)in[3]; at = 4; }
            else if (len == 127) {
                if (in.size() < 10) break;
                len = 0;
                for (int i = 2; i < 10; i++) len = len << 8 | (uint8_t)in[i];
                at = 10;
            }
            if ((l & 128) || len > (4u << 20) || whole.size() + len > (4u << 20)) { ok = false; break; }
            if (in.size() < at + len) break;
            const std::string body = in.substr(at, len);
            in.erase(0, at + len);
            const int op = f & 15;
            if (op == 8) { ok = false; break; }
            if (op == 9) { if (!(ok = send_frame(t, 10, body.substr(0, 125)))) break; continue; }
            if (op > 2) continue;
            if (op) whole.clear();
            whole += body;
            if (f & 128) { received(whole); whole.clear(); }
        }
    }
    inks_tls_close(t);
    return 101;
}
void connection() {
    double wait = 2;
    for (;;) {
        while (!on()) std::this_thread::sleep_for(std::chrono::milliseconds(500));
        const double from = now_s();
        const int st = converse();
        {
            std::lock_guard<std::mutex> l(g_mu);
            if (g_here) printf("[chat] disconnected\n");
            else if (st != g_refused) printf("[chat] no conversation: answer %d\n", st);
            g_here = false; g_refused = st == 101 ? 0 : st;
            g_out.clear();
            if (!on()) { g_log.clear(); g_open = false; g_letters = 0; }
            changed();
        }
        if (st == 101 && now_s() - from > 60) wait = 2;
        else if (st >= 400) wait = std::max(wait, 60.0);             // (an older server, a sign-in that is over)
        for (double until = now_s() + wait + (dice()() % 1000) / 1000.0; now_s() < until && on();) std::this_thread::sleep_for(std::chrono::milliseconds(250));
        wait = std::min(wait * 2, 120.0);
    }
}

// ---------------------------------------------------------------- what the player does (g_mu held)
void open_chat(bool pad) {
    if (g_open || !on()) return;
    g_open = true; g_pad = pad; g_pointer = false; g_touch = false;
    g_letters = kPhone ? 0 : letters_next();
    g_moved = now_s(); g_opened_at = now_s();
    g_picked = 0; g_show_muted = false; g_over.what = NONE; g_mx = -1;
    g_up = 0; g_fresh_below = false;
    if (g_seen_hint >= 0) g_seen_hint = -1;                          // (it was found)
    inksplash_input_lost();
    changed();
}
void close_chat() {
    if (!g_open) return;
    g_open = false; g_gifs = false; g_composing.clear(); g_letters = 0;
    g_moved = now_s();
    changed();
}
Field& field() { return g_gifs ? g_find : g_say; }
size_t before(const std::string& s, size_t i) { if (i) do i--; while (i && ((uint8_t)s[i] & 0xc0) == 0x80); return i; }
size_t after(const std::string& s, size_t i) { if (i < s.size()) do i++; while (i < s.size() && ((uint8_t)s[i] & 0xc0) == 0x80); return i; }
int count(const std::string& s) { int n = 0; for (unsigned char c : s) n += (c & 0xc0) != 0x80; return n; }
// The GIFs' links of a text without what is not needed: Discord's, with their signature, are longer than a message
std::string shorter(std::string s) {
    size_t a, e;
    for (size_t p = 0; next_link(s, p, a, e);) {
        Gif g;
        if (link_kind(s.substr(a, e - a), g) && g.url.size() < e - a) { s.replace(a, e - a, g.url); e = a + g.url.size(); }
        p = std::max(e, a + 4);
    }
    return s;
}
void typed(const std::string& given) {
    const std::string s = g_gifs ? given : shorter(given);
    Field& f = field();
    std::string t;
    const int most = g_gifs ? 100 : g_most;
    int n = count(f.s);
    bool space = false;
    for (const char *p = s.c_str(), *e = p + s.size(); p < e;) {
        const char* a = p;
        const uint32_t c = osd_utf8(p, e);
        if (c == '\n' || c == '\r' || c == '\t') { if (!t.empty()) space = true; continue; }
        if (c < 0x20 || c == 0x7f || n >= most) continue;
        if (space) { t += ' '; n++; space = false; }
        t.append(a, p);
        n++;
    }
    f.s.insert(f.at, t);
    f.at += t.size();
    if (g_gifs) { g_typed = now_s(); g_paint_cv.notify_one(); g_sel = g_pad ? 0 : -1; g_gifs_down = 0; if (g_favs.empty()) g_tab = 0; }
    changed();
}
// Links in a pasted text: favourites. False: none
bool paste_links(const std::string& s) {
    int added = 0, links = 0;
    size_t a, e;
    for (size_t p = 0; links < 100 && next_link(s, p, a, e);) {
        Gif g;
        const int k = link_kind(s.substr(a, e - a), g);
        if (k) links++;
        if (k == 1) added += add_fav(g);
        else if (k == 2) { g_jobs.push_back({J_LINK_FAV, g.url, "", 0, ""}); g_work_cv.notify_one(); need_workers(); }
        p = std::max(e, a + 4);
    }
    if (added) note_added(added);
    return links > 0;
}
void paste() {
    char* c = SDL_GetClipboardText();
    const std::string s = c ? c : "";
    SDL_free(c);
    if (s.empty()) return;
    if (g_gifs && g_tab == 1) { if (!paste_links(s)) note(osd_text(OT_CHAT_BAD)); changed(); return; }
    typed(s.substr(0, 4000));
}
void set_gifs(bool v) {
    if (!gifs_on()) v = false;
    if (g_gifs == v) return;
    g_gifs = v;
    g_composing.clear();
    g_sel = g_pad ? 0 : -1; g_gifs_down = 0;
    if (v && (g_key.empty() || g_failed) && !g_favs.empty()) g_tab = 1;
    if (v) need_workers();
    if (v && g_tab == 0 && (g_cells.empty() || g_failed)) ask_list(true);
    changed();
}
void set_tab(int t) {
    if (g_tab == t) return;
    g_tab = t; g_gifs_down = 0; g_sel = g_pad ? 0 : -1;
    if (t == 0 && (g_cells.empty() || g_failed || g_find.s != g_asked)) ask_list(true);
    changed();
}
// The favourites the search keeps: those whose title (or name in the link) holds every word of it
std::string low(std::string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32; return s; }
std::vector<const Gif*> favs_found() {
    std::vector<std::string> words;
    for (size_t a = 0, e; a < g_find.s.size(); a = e + 1) {
        e = std::min(g_find.s.find(' ', a), g_find.s.size());
        if (e > a) words.push_back(low(g_find.s.substr(a, e - a)));
    }
    std::vector<const Gif*> v;
    for (auto& f : g_favs) {
        const std::string in = words.empty() ? "" : low(f.title + " " + f.slug);
        if (std::all_of(words.begin(), words.end(), [&](const std::string& w) { return in.find(w) != std::string::npos; })) v.push_back(&f);
    }
    return v;
}
const Gif* cell(int i, bool send) {
    if (g_tab == 1) { const auto v = favs_found(); return i >= 0 && i < (int)v.size() ? v[(size_t)i] : nullptr; }
    return i >= 0 && i < (int)g_cells.size() ? (send ? &g_cells[(size_t)i].send : &g_cells[(size_t)i].show) : nullptr;
}
void send_cell(int i) {
    const Gif* g = cell(i, true);
    if (!g) return;
    say_gif(*g, g_tab ? "" : g_asked);
    set_gifs(false);
    if (g_match) close_chat();                                       // (back to the match)
}
void star_cell(int i) {
    const Gif* g = cell(i, true);
    if (!g) return;
    const Gif copy = *g;
    if (is_fav(copy.url)) drop_fav(copy.url); else add_fav(copy);
    changed();
}
void send_text() {
    if (g_say.s.empty()) { close_chat(); return; }
    if (!g_here) { note(osd_text(OT_CHAT_WAIT)); return; }
    Gif g;
    std::string s = g_say.s, text;                                    // (text: around the first link to a GIF)
    while (!s.empty() && s.back() == ' ') s.pop_back();
    int k = 0;
    size_t a, e;
    for (size_t p = 0; gifs_on() && !k && next_link(s, p, a, e); p = std::max(e, a + 4))
        if ((k = link_kind(s.substr(a, e - a), g))) {
            text = s.substr(0, a);
            while (!text.empty() && text.back() == ' ') text.pop_back();
            e = std::min(s.find_first_not_of(' ', e), s.size());
            if (!text.empty() && e < s.size()) text += ' ';
            text += s.substr(e);
        }
    if (k == 1) say_gif(g, "", text);
    else if (k == 2) { need_workers(); g_jobs.push_back({J_LINK_SAY, g.url, text, 0, s}); g_work_cv.notify_one(); }
    else if (!s.empty()) say_text(s);
    g_say = {};
    g_up = 0;
    if (g_match) close_chat();
    changed();
}
void pick(int dx, int dy) {                                          // the next GIF in this direction
    if (g_places.empty()) return;
    if (g_sel < 0 || g_sel >= (int)g_places.size()) { g_sel = 0; changed(); return; }
    const Place& a = g_places[(size_t)g_sel];
    int best = -1;
    float least = 1e9f;
    for (int i = 0; i < (int)g_places.size(); i++) {
        const Place& b = g_places[(size_t)i];
        const float x = b.x + b.w / 2 - a.x - a.w / 2, y = b.y + b.h / 2 - a.y - a.h / 2;
        const float ahead = dx ? x * (float)dx : y * (float)dy, side = fabsf(dx ? y : x);
        if (ahead < 2 || (dy && side > a.w / 2)) continue;
        if (ahead + 2 * side < least) least = ahead + 2 * side, best = i;
    }
    if (best >= 0) { g_sel = best; changed(); }
}
void act(const Hit& h) {
    switch (h.what) {
    case SEND: if (g_gifs) { if (g_sel >= 0) send_cell(g_sel); else if (!g_say.s.empty()) { set_gifs(false); send_text(); } } else if (!g_touch || !g_say.s.empty()) send_text(); break;
    case FIELD: if (kPhone) { g_letters = letters_next(); changed(); } break;
    case SAY: set_gifs(false); if (kPhone) g_letters = letters_next(); break;
    case CLEAR: g_find = {}; g_composing.clear(); g_typed = now_s(); g_gifs_down = 0; changed(); break;
    case GIFS: set_gifs(!g_gifs); break;
    case CLOSE: close_chat(); break;
    case TAB: set_tab((int)h.id); break;
    case CELL: send_cell((int)h.id); break;
    case STAR: star_cell((int)h.id); break;
    case MSG: g_picked = g_picked == h.id ? 0 : h.id; changed(); break;
    case DOWN: g_up = 0; g_fresh_below = false; changed(); break;
    case MUTEDS: g_show_muted = !g_show_muted; changed(); break;
    case MUTE: case DEL: case SILENCE: case FAVMSG:
        for (auto& m : g_log)
            if (m.id == h.id) {
                if (h.what == MUTE) {
                    if (std::none_of(g_muted.begin(), g_muted.end(), [&](auto& p) { return p.first == m.pid; })) g_muted.emplace_back(m.pid, m.name);
                    tell("{\"t\":\"mute\",\"on\":true,\"pid\":" + std::to_string(m.pid) + "}");
                } else if (h.what == DEL) tell("{\"t\":\"del\",\"id\":" + std::to_string(m.id) + "}");
                else if (h.what == SILENCE) tell("{\"t\":\"silence\",\"min\":60,\"pid\":" + std::to_string(m.pid) + "}");
                else if (is_fav(m.gif.url)) drop_fav(m.gif.url);
                else add_fav(m.gif);
                break;
            }
        g_picked = 0;
        changed();
        break;
    case UNMUTE:
        std::erase_if(g_muted, [&](auto& p) { return p.first == (uint64_t)h.id; });
        tell("{\"t\":\"mute\",\"on\":false,\"pid\":" + std::to_string((uint64_t)h.id) + "}");
        if (g_muted.empty()) g_show_muted = false;
        changed();
        break;
    default: break;
    }
}
void scroll(float by) {                                              // (by: in panel pixels, + = towards the past)
    if (g_gifs) g_gifs_down = std::max(0.0f, g_gifs_down - by);
    else g_up = std::max(0.0f, g_up + by);
    changed();
}
}   // namespace

// ---------------------------------------------------------------- the window thread and the game's thread
extern "C" int chat_is_open(void) { return g_open; }
extern "C" bool chat_cursor(void) { return g_open && (!g_pad || g_pointer); }
extern "C" void chat_open_key(void) { std::lock_guard<std::mutex> l(g_mu); if (g_open) close_chat(); else open_chat(false); }
extern "C" void chat_open_pad(void) { std::lock_guard<std::mutex> l(g_mu); open_chat(true); }
extern "C" void chat_close(void) { if (!g_open) return; std::lock_guard<std::mutex> l(g_mu); close_chat(); }
extern "C" int chat_typing(int area[4]) {                              // are letters wanted (a new number: asked for again), and where they go
    if (!g_letters) return 0;
    std::lock_guard<std::mutex> l(g_mu);
    area[0] = (int)(g_x + g_field[0]); area[1] = (int)(g_y + g_field[1]);
    area[2] = std::max(1, (int)(g_field[2] - g_field[0])); area[3] = std::max(1, (int)(g_field[3] - g_field[1]));
    return g_letters;
}
static std::atomic<int> g_opener{0};                                 // the key that opened it, until it is released
extern "C" void chat_text(const char* s, bool finished) {
    if (!g_open || !s) return;
    if (const int k = g_opener) {                                    // (held: it repeats, that is not text)
        int n = 0;
        const bool* ks = SDL_GetKeyboardState(&n);
        if (ks && k < n && ks[k]) return;
        g_opener = 0;
    }
    std::lock_guard<std::mutex> l(g_mu);
    g_composing = finished ? "" : s;
    if (finished) typed(s);
    changed();
}
extern "C" bool chat_key(int sc, int key, bool ctrl, bool shift, bool repeat) {
    enum { Enter = 40, Esc = 41, Back = 42, Tab = 43, Home = 74, PageUp = 75, Delete = 76, End = 77, PageDown = 78, Right = 79, Left = 80, Down = 81, Up = 82, KpEnter = 88 };
    (void)shift;
    if (!g_open) {
        if (ctrl || repeat || !on()) return false;
        static const std::vector<int> keys = [] {
            const auto all = kbm_bindings(getenv("INKSPLASH_KEYS"));
            for (int i = 0; i < kKbmActionCount; i++) if (!strcmp(kKbmActions[i].id, "chat")) return all[(size_t)i];
            return std::vector<int>();
        }();
        if (std::find(keys.begin(), keys.end(), sc) == keys.end()) return false;
        g_opener = sc;
        std::lock_guard<std::mutex> l(g_mu);
        open_chat(false);
        return true;
    }
    if (sc >= 58 && sc <= 69) return false;                          // (F1-F12 keep what they do)
    std::lock_guard<std::mutex> l(g_mu);
    if (!g_composing.empty()) return true;                           // (the input method's)
    Field& f = field();
    auto edited = [&] { if (g_gifs) g_typed = now_s(); changed(); };
    if (ctrl && key == SDLK_V) { if (!repeat) paste(); return true; }
    if (ctrl && (key == SDLK_C || key == SDLK_X)) { if (!f.s.empty()) SDL_SetClipboardText(f.s.c_str()); if (key == SDLK_X) { f = {}; edited(); } return true; }
    switch (sc) {
    case Esc: if (repeat) break; if (g_gifs) set_gifs(false); else if (g_picked || g_show_muted) { g_picked = 0; g_show_muted = false; changed(); } else close_chat(); break;
    case Enter: case KpEnter: if (repeat) break; if (!g_gifs) send_text(); else if (g_sel >= 0) send_cell(g_sel); else { if (g_tab == 0 && g_find.s != g_asked) ask_list(true); if (kPhone) g_letters = 0; changed(); } break;   // (a phone: the keyboard leaves the GIFs)
    case Tab: if (!repeat) set_gifs(!g_gifs); break;
    case Back:
        if (!f.at) break;
        { size_t a = before(f.s, f.at); if (ctrl) while (a && f.s[before(f.s, a)] != ' ') a = before(f.s, a); f.s.erase(a, f.at - a); f.at = a; }
        edited();
        break;
    case Delete: if (f.at < f.s.size()) { f.s.erase(f.at, after(f.s, f.at) - f.at); edited(); } break;
    case Left: if (g_gifs && g_sel >= 0) pick(-1, 0); else { f.at = before(f.s, f.at); changed(); } break;
    case Right: if (g_gifs && g_sel >= 0) pick(1, 0); else { f.at = after(f.s, f.at); changed(); } break;
    case Home: f.at = 0; changed(); break;
    case End: f.at = f.s.size(); changed(); break;
    case Up: if (g_gifs) pick(0, -1); else scroll(60); break;
    case Down: if (g_gifs) pick(0, 1); else scroll(-60); break;
    case PageUp: scroll(g_page_tall * 0.8f); break;
    case PageDown: scroll(-g_page_tall * 0.8f); break;
    default: break;
    }
    return true;
}
// what: 0 moved, 1 left button down, 2 up, 3 wheel (x: notches). x, y: pixels of the window. True: not the game's.
extern "C" bool chat_mouse(int what, float x, float y) {
    if (!g_open) return false;
    std::lock_guard<std::mutex> l(g_mu);
    if (what == 3) { scroll(x * 90); return true; }
    x -= g_x; y -= g_y;
    if (what == 0 && g_pad && !g_pointer && fabsf(x - g_mx) + fabsf(y - g_my) < 12 && g_mx != -1) return true;
    if (what == 0 && g_mx == -1) { g_mx = x; g_my = y; if (g_pad) return true; }
    g_pointer = true;
    g_mx = x; g_my = y;
    Hit h{0, 0, 0, 0, NONE, 0};
    for (auto& c : g_hits) if (x >= c.x0 && x < c.x1 && y >= c.y0 && y < c.y1) h = c;   // (the last one painted is on top)
    if (!(h == g_over)) { g_over = h; changed(); }
    if (what != 1) return true;
    if (x < 0) { close_chat(); return true; }                        // (beside the panel: back to the game)
    act(h);
    return true;
}
// A phone (hle_touch.inc). what: 0 is there a chat to open, 1 open it, 2 close it (was it open?)
extern "C" int chat_phone(int what) {
    if (what == 0) return g_here_too && on();
    std::lock_guard<std::mutex> l(g_mu);
    const bool was = g_open;
    if (what == 1) { open_chat(false); g_touch = g_open.load(); }
    else close_chat();
    return was;
}
extern "C" void chat_safe(int right) { if (g_right.exchange(right) != right) { std::lock_guard<std::mutex> l(g_mu); changed(); } }
// a finger: it slides the list, or touches what it leaves. what: 0 moved, 1 down, 2 up
extern "C" bool chat_finger(int what, float x, float y) {
    static float from, last;
    static bool slides;
    if (!g_open) return false;
    if (what < 0) return true;
    if (what == 1) { from = last = y; slides = false; std::lock_guard<std::mutex> l(g_mu); g_touch = true; return true; }
    if (what == 0) {
        if (!slides && fabsf(y - from) < 24) return true;
        slides = true;
        std::lock_guard<std::mutex> l(g_mu);
        scroll(y - last);
        last = y;
        return true;
    }
    if (slides) return true;
    chat_mouse(0, x, y);
    chat_mouse(1, x, y);
    std::lock_guard<std::mutex> l(g_mu);
    g_over.what = NONE; g_mx = -1;                                   // (a finger that left points at nothing)
    changed();
    return true;
}
// hle_hid.cpp host_input. True while the chat has the controller
extern "C" bool chat_pad(uint64_t* buttons, int lx, int ly) {
    const uint64_t A = 1u << 0, B = 1u << 1, X = 1u << 2, Y = 1u << 3, L = 1u << 6, R = 1u << 7, Left = 1u << 12, Up = 1u << 13, Right = 1u << 14, Down = 1u << 15;
    static uint64_t was, dir_was, swallow;
    static double held_at, next;
    const uint64_t raw = *buttons, pr = raw & ~was;
    was = raw;
    if (!g_open || !g_pad) { swallow &= raw; *buttons = raw & ~swallow; return false; }
    swallow = raw;                                                   // (what closes it is not the game's until it is released)
    if (now_s() - g_moved < 0.12) return true;
    const double t = now_s();
    uint64_t dir = raw & (Left | Up | Right | Down), go = 0;
    const int dead = 18000;
    if (abs(lx) > dead || abs(ly) > dead) dir |= abs(lx) > abs(ly) ? (lx > 0 ? Right : Left) : (ly > 0 ? Up : Down);
    if (dir != dir_was) { go = dir & ~dir_was; held_at = t; next = t + 0.38; }
    else if (dir && t >= next) { go = dir; next = t + (t - held_at > 1.5 ? 0.06 : 0.11); }
    dir_was = dir;
    if (!go && !pr) return true;
    std::lock_guard<std::mutex> l(g_mu);
    if (g_gifs) {
        if (go & Up) pick(0, -1);
        if (go & Down) pick(0, 1);
        if (go & Left) pick(-1, 0);
        if (go & Right) pick(1, 0);
        if (pr & A) send_cell(g_sel);
        else if (pr & Y) star_cell(g_sel);
        else if (pr & L) set_tab(0);
        else if (pr & R) set_tab(1);
        else if (pr & (B | X)) set_gifs(false);
    } else {
        if (go & Up) scroll(60);
        if (go & Down) scroll(-60);
        if (pr & X) set_gifs(true);
        else if ((pr & A) && !g_say.s.empty()) send_text();
        else if ((pr & A) && kPhone) g_letters = letters_next();
        else if (pr & B) close_chat();
    }
    return true;
}

// ---------------------------------------------------------------- the game's own fonts: every Japanese character, for the players' messages
// romfs/Font/ScalableFont.szs (Yaz0 > SARC) holds .bfotf files: an OpenType font behind two words, each word XORed with one key, which
// the known first word of such a font gives.
const std::vector<uint8_t>& osd_game_font() {
    static const std::vector<uint8_t> font = [] {
        std::vector<uint8_t> out, a, o;
        const char* dir = getenv("INKSPLASH_ROMFS");
        std::string root = dir && *dir ? dir : "";
        if (root.empty()) { const char* b = SDL_GetBasePath(); root = std::string(b ? b : "") + "data/romfs"; }
        FILE* f = fopen((root + "/Font/ScalableFont.szs").c_str(), "rb");
        if (!f) return out;
        fseek(f, 0, SEEK_END);
        const long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (n > 16 && n < 64 << 20) { a.resize((size_t)n); if (fread(a.data(), 1, a.size(), f) != a.size()) a.clear(); }
        fclose(f);
        if (a.size() < 17 || memcmp(a.data(), "Yaz0", 4)) return out;
        const size_t size = (size_t)a[4] << 24 | (size_t)a[5] << 16 | (size_t)a[6] << 8 | a[7];
        if (size < 64 || size > 64u << 20) return out;
        o.reserve(size);
        for (size_t p = 16; o.size() < size;) {
            if (p >= a.size()) return out;
            int bits = a[p++];
            for (int i = 0; i < 8 && o.size() < size; i++, bits <<= 1) {
                if (bits & 0x80) { if (p >= a.size()) return out; o.push_back(a[p++]); continue; }
                if (p + 1 >= a.size()) return out;
                const size_t back = (size_t)((a[p] & 15) << 8 | a[p + 1]) + 1;
                size_t len = a[p] >> 4;
                p += 2;
                if (len) len += 2; else { if (p >= a.size()) return out; len = (size_t)a[p++] + 18; }
                if (back > o.size()) return out;
                while (len-- && o.size() < size) o.push_back(o[o.size() - back]);
            }
        }
        auto u16 = [&](size_t p) { return p + 2 <= o.size() ? (size_t)(o[p] | o[p + 1] << 8) : 0; };
        auto u32 = [&](size_t p) { return p + 4 <= o.size() ? (size_t)(o[p] | o[p + 1] << 8 | o[p + 2] << 16 | (uint32_t)o[p + 3] << 24) : 0; };
        const size_t head = u16(4), data = u32(12), files = u16(head + 6), names = head + 12 + files * 16 + 8;
        for (size_t i = 0; i < files && i < 100; i++) {
            const size_t e = head + 12 + i * 16, name = names + (u32(e + 4) & 0xffffff) * 4, from = data + u32(e + 8), to = data + u32(e + 12);
            if (name >= o.size() || to > o.size() || from + 64 > to) continue;
            const std::string nm((const char*)&o[name], strnlen((const char*)&o[name], std::min<size_t>(200, o.size() - name)));
            if (nm.find("Kurokane") == std::string::npos || nm.find(".bfotf") == std::string::npos) continue;
            uint8_t key[4];
            for (int k = 0; k < 4; k++) key[k] = (uint8_t)(o[from + 8 + (size_t)k] ^ "OTTO"[k]);
            out.assign(o.begin() + (long)from + 8, o.begin() + (long)to);
            for (size_t k = 0; k < out.size(); k++) out[k] ^= key[k & 3];
            break;
        }
        printf("[chat] the game's font: %zu bytes\n", out.size());
        return out;
    }();
    return font;
}

// ---------------------------------------------------------------- the painter
namespace {
const Col kText{0.965f, 0.949f, 0.988f, 1}, kDim{0.70f, 0.66f, 0.79f, 1}, kWhite{1, 1, 1, 1}, kPink{1, 0.31f, 0.64f, 1}, kPurple{0.56f, 0.42f, 1, 1}, kGold{1, 0.80f, 0.25f, 1};
Col g_ink{0.776f, 0.957f, 0.196f, 1}, g_ink2{0.27f, 0.93f, 0.55f, 1};
Col on_ink(Col c) { return c.r * 0.30f + c.g * 0.59f + c.b * 0.11f > 0.52f ? Col{0.07f, 0.05f, 0.11f, 1} : kWhite; }
Col name_col(uint64_t pid) {
    static const Col c[8] = {{1, 0.55f, 0.75f, 1}, {0.55f, 0.80f, 1, 1}, {1, 0.76f, 0.42f, 1}, {0.76f, 0.68f, 1, 1}, {0.45f, 0.92f, 0.86f, 1}, {1, 0.60f, 0.52f, 1}, {0.93f, 0.62f, 1, 1}, {0.96f, 0.90f, 0.50f, 1}};
    return pid == g_me ? g_ink : c[(pid * 0x9e3779b97f4a7c15ull) >> 61];
}
// What the fonts can show: the pieces that only join or colour emoji are left out, a few emoji become signs
std::string shown(const std::string& s) {
    std::string o;
    for (const char *p = s.c_str(), *e = p + s.size(); p < e;) {
        const char* a = p;
        const uint32_t c = osd_utf8(p, e);
        if (c == 0xfe0f || c == 0xfe0e || c == 0x200d || (c >= 0x1f3fb && c <= 0x1f3ff)) continue;
        const char* t = nullptr;
        switch (c) {
        case 0x1f602: case 0x1f923: t = "XD"; break;
        case 0x1f600: case 0x1f603: case 0x1f604: case 0x1f601: case 0x1f606: t = ":D"; break;
        case 0x1f642: case 0x1f60a: case 0x263a: t = ":)"; break;
        case 0x1f609: t = ";)"; break;
        case 0x1f622: case 0x1f62d: t = ":'("; break;
        case 0x1f641: case 0x2639: case 0x1f61e: t = ":("; break;
        case 0x1f61b: case 0x1f61c: case 0x1f61d: t = ":P"; break;
        case 0x1f62e: case 0x1f632: t = ":O"; break;
        case 0x1f60e: t = "B)"; break;
        case 0x1f44d: t = "+1"; break;
        case 0x1f44e: t = "-1"; break;
        case 0x2764: case 0x1f49c: case 0x1f499: case 0x1f49a: case 0x1f49b: case 0x1f9e1: case 0x1f5a4: case 0x1f495: case 0x1f496: case 0x1f497: t = "♥"; break;
        case 0x2b50: case 0x1f31f: t = "★"; break;
        default: break;
        }
        if (t) o += t; else if (c >= 0x1f000) o += "□"; else o.append(a, p);
    }
    return o;
}
std::vector<std::string> wrap(OsdFont f, float size, const std::string& s, float most, size_t max_lines = 1000) {   // a word too long for a line is cut
    std::vector<std::string> out;
    std::string line;
    float width = 0;
    size_t cut = 0;                                                   // where the line may be cut: after its last space or Japanese character
    for (const char *p = s.c_str(), *e = p + s.size(); p < e;) {
        const char* a = p;
        const uint32_t c = osd_utf8(p, e);
        const std::string ch(a, p);
        const float w = osd_text_width(f, size, ch);
        if (width + w > most && !line.empty() && c != ' ') {
            std::string rest;
            if (cut && cut < line.size()) { rest = line.substr(cut); line.resize(cut); }
            while (!line.empty() && line.back() == ' ') line.pop_back();
            out.push_back(line);
            if (out.size() == max_lines) {                            // no more room: the last line ends with ...
                std::string& l = out.back();
                while (!l.empty() && osd_text_width(f, size, l + "…") > most) l.resize(before(l, l.size()));
                l += "…";
                return out;
            }
            line = rest; width = osd_text_width(f, size, line); cut = 0;
        }
        line += ch; width += w;
        if (c == ' ' || c >= 0x2e80) cut = line.size();
    }
    if (!line.empty()) out.push_back(line);
    return out;
}
void polygon(Canvas& c, const float (*pt)[2], int n, Col col) {       // 4 x 4 samples per pixel
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < n; i++) x0 = std::min(x0, pt[i][0]), x1 = std::max(x1, pt[i][0]), y0 = std::min(y0, pt[i][1]), y1 = std::max(y1, pt[i][1]);
    for (int y = (int)floorf(y0); y <= (int)y1; y++)
        for (int x = (int)floorf(x0); x <= (int)x1; x++) {
            int in = 0;
            for (int s = 0; s < 16; s++) {
                const float px = (float)x + ((float)(s & 3) + 0.5f) / 4, py = (float)y + ((float)(s >> 2) + 0.5f) / 4;
                bool inside = false;
                for (int i = 0, j = n - 1; i < n; j = i++)
                    if ((pt[i][1] > py) != (pt[j][1] > py) && px < (pt[j][0] - pt[i][0]) * (py - pt[i][1]) / (pt[j][1] - pt[i][1]) + pt[i][0]) inside = !inside;
                in += inside;
            }
            if (in) c.put(x, y, col, (float)in / 16);
        }
}
void star(Canvas& c, float cx, float cy, float r, Col col) {
    float p[10][2];
    for (int i = 0; i < 10; i++) { const float a = 3.14159265f * ((float)i / 5 - 0.5f), q = i % 2 ? r * 0.45f : r; p[i][0] = cx + q * cosf(a); p[i][1] = cy + q * sinf(a); }
    polygon(c, p, 10, col);
}
void picture(Canvas& c, const GifPlay& g, float x, float y, float w, float h, float r, float alpha) {   // scaled, with round corners
    if (g.w < 1 || g.h < 1 || w < 1 || h < 1 || g.px.empty()) return;
    const float sx = (float)g.w / w, sy = (float)g.h / h;
    const bool fine = sx > 1.6f || sy > 1.6f;                          // (much smaller than the file: more samples)
    const int x0 = std::max((int)floorf(x), std::max(0, c.left)), x1 = std::min((int)ceilf(x + w), std::min(c.w, c.right));
    const int y0 = std::max((int)floorf(y), std::max(0, c.top)), y1 = std::min((int)ceilf(y + h), std::min(c.h, c.bottom));
    auto at = [&](int i, int j) { return g.px[(size_t)std::clamp(j, 0, g.h - 1) * (size_t)g.w + (size_t)std::clamp(i, 0, g.w - 1)]; };
    for (int j = y0; j < y1; j++)
        for (int i = x0; i < x1; i++) {
            float cov = alpha;
            if ((float)j < y + r + 1 || (float)j > y + h - r - 2 || (float)i < x + 1 || (float)i > x + w - 2) {
                const float d = 0.5f - Canvas::sd_box((float)i + 0.5f, (float)j + 0.5f, x, y, x + w, y + h, r);
                cov *= std::clamp(d, 0.0f, 1.0f);
                if (cov <= 0) continue;
            }
            float s[4] = {0, 0, 0, 0};
            for (int q = 0; q < (fine ? 4 : 1); q++) {
                const float u = ((float)i + (fine ? 0.25f + 0.5f * (float)(q & 1) : 0.5f) - x) * sx - 0.5f, v = ((float)j + (fine ? 0.25f + 0.5f * (float)(q >> 1) : 0.5f) - y) * sy - 0.5f;
                const int a = (int)floorf(u), b = (int)floorf(v);
                const float fu = u - (float)a, fv = v - (float)b;
                const uint32_t t[4] = {at(a, b), at(a + 1, b), at(a, b + 1), at(a + 1, b + 1)};
                const float k[4] = {(1 - fu) * (1 - fv), fu * (1 - fv), (1 - fu) * fv, fu * fv};
                for (int n = 0; n < 4; n++) {
                    const float o = (float)(t[n] >> 24) / 255 * k[n];
                    s[0] += (float)(t[n] & 255) * o; s[1] += (float)(t[n] >> 8 & 255) * o; s[2] += (float)(t[n] >> 16 & 255) * o; s[3] += o;
                }
            }
            if (s[3] <= 0) continue;
            const float n = fine ? 4.0f : 1.0f;
            c.put(i, j, {s[0] / s[3] / 255, s[1] / s[3] / 255, s[2] / s[3] / 255, s[3] / n}, cov);
        }
}
void button_x(Canvas& c, float x, float y, float s, float t, Col col) { c.line(x - s, y - s, x + s, y + s, t, col); c.line(x - s, y + s, x + s, y - s, t, col); }

// what moves, put on the painted panel at each picture
struct Live { enum { PIC, STAR_ON, STAR_OFF, RING, CARET } what; float x, y, w, h, top, bottom, a; std::string url; };
std::vector<Live> g_live_parts;

float fit(const Gif& g, float most_w, float most_h, float& w) {        // height; w: width
    float gw = (float)g.w, gh = (float)g.h;
    if (gw < 1 || gh < 1) if (auto it = g_media.find(g.url); it != g_media.end() && it->second->state == 2) gw = (float)it->second->gif.w, gh = (float)it->second->gif.h;
    if (gw < 1 || gh < 1) gw = 4, gh = 3;
    const float s = std::min(most_w / gw, most_h / gh);
    w = std::max(24.0f, gw * s);
    return std::max(24.0f, gh * s);
}
void lay(Msg& m, const Msg* p, float k, float width) {
    const bool head = !p || p->pid != m.pid || m.at - p->at > 180;
    if (m.k != k) { m.k = k; m.lines = wrap(OF_REG, 15.5f * k, shown(m.text), width); }
    m.head = head;
    m.tall = (head ? 9 + 21 : 3) * k + 20.5f * k * (float)m.lines.size();
    if (!m.gif.url.empty()) { float w; m.tall += gifs_on() ? fit(m.gif, std::min(width, 270 * k), 190 * k, w) + 6 * k : 21 * k; }
    if (m.id == g_picked) m.tall += 36 * k;
}
std::string clock_of(long long at) {
    const time_t t = (time_t)at;
    struct tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char b[16];
    snprintf(b, sizeof b, "%02d:%02d", tm.tm_hour, tm.tm_min);
    return b;
}
void middle(Canvas& c, OsdFont f, float size, float x0, float x1, float y, Col col, const std::string& s) {
    const float w = std::min(osd_text_width(f, size, s), x1 - x0);
    c.text(f, size, (x0 + x1 - w) / 2, y, col, s, x1 - x0);
}
void paragraph(Canvas& c, float k, float x0, float x1, float y, const std::string& s) {   // in the middle of an empty place
    const auto l = wrap(OF_REG, 15.5f * k, s, x1 - x0);
    y -= 11 * k * (float)(l.size() - 1);
    for (auto& t : l) { middle(c, OF_REG, 15.5f * k, x0, x1, y, kDim, t); y += 22 * k; }
}
bool over(What w, long long id) { return g_pointer && g_over.what == w && g_over.id == id; }

void paint_panel(Canvas& c, float k, float H) {
    const float M = 20 * k, W = 440 * k, P = 16 * k, X0 = M, Y0 = M, X1 = M + W, Y1 = M + H, R = 22 * k, L = X0 + P, E = X1 - P;
    g_hits.clear(); g_live_parts.clear();
    static Canvas back;
    static float back_k, back_h;
    if (back_k != k || back_h != H) {
        back_k = k; back_h = H;
        c.reset((int)ceilf(W + 2 * M), (int)ceilf(H + 2 * M));
        c.shadow(X0, Y0 + 3 * k, X1, Y1 + 3 * k, R, 17 * k, 0.45f);
        c.box(X0, Y0, X1, Y1, R, {0.150f, 0.115f, 0.235f, 0.90f}, {0.085f, 0.062f, 0.140f, 0.93f});
        c.glow(X1 - 30 * k, Y0, 240 * k, col_a(g_ink, 0.14f), X0, Y0, X1, Y1, R);
        c.glow(X0, Y0 + 90 * k, 270 * k, col_a(kPurple, 0.18f), X0, Y0, X1, Y1, R);
        c.glow(X0 + 40 * k, Y1, 260 * k, col_a(kPink, 0.11f), X0, Y0, X1, Y1, R);
        c.ring(X0, Y0, X1, Y1, R, {1, 1, 1, 0.13f}, std::max(1.0f, 1.2f * k));
        back = c;
    } else c = back;
    // title, people, close
    const float ty = Y0 + 33 * k;
    c.text(OF_BLACK, 22 * k, L, ty, kText, osd_text(g_match ? OT_CHAT_MATCH : OT_CHAT_ALL), W - 190 * k);
    float x = E - 26 * k;
    c.box(x, ty - 14 * k, x + 28 * k, ty + 14 * k, 9 * k, {1, 1, 1, over(CLOSE, 0) ? 0.22f : 0.09f});
    button_x(c, x + 14 * k, ty, 4.5f * k, 2.2f * k, kText);
    g_hits.push_back({x - 6 * k, ty - 20 * k, x + 34 * k, ty + 20 * k, CLOSE, 0});
    if (g_here) {
        const std::string n = fmt(OT_CHAT_N, g_people);
        const float w = osd_text_width(OF_BOLD, 14 * k, n);
        x -= w + 34 * k;
        c.box(x, ty - 13 * k, x + w + 24 * k, ty + 13 * k, 13 * k, col_a(g_ink, 0.17f));
        c.text(OF_BOLD, 14 * k, x + 12 * k, ty, g_ink, n);
    }
    float top = Y0 + 60 * k, bottom = Y1 - 14 * k;
    if (!g_muted.empty() && !g_gifs) {
        const std::string s = fmt(OT_CHAT_MUTED, (int)g_muted.size());
        const float w = osd_text_width(OF_REG, 13.5f * k, s);
        c.text(OF_REG, 13.5f * k, L, top + 4 * k, over(MUTEDS, 0) || g_show_muted ? kText : kDim, s);
        c.box(L, top + 13 * k, L + w, top + 14 * k, 0, {1, 1, 1, 0.25f});
        g_hits.push_back({L - 4 * k, top - 8 * k, L + w + 4 * k, top + 18 * k, MUTEDS, 0});
        top += 24 * k;
    }
    c.box(L, top - 1 * k, E, top, 0, {1, 1, 1, 0.08f});
    // a controller's keys
    if (g_pad) {
        const float y = bottom - 10 * k;
        float hx = L;
        auto key = [&](const char* b, const char* what) {
            const float kw = std::max(24 * k, osd_text_width(OF_BOLD, 13 * k, b) + 13 * k);
            c.box(hx, y - 11 * k, hx + kw, y + 11 * k, 7 * k, {1, 1, 1, 0.14f});
            c.text(OF_BOLD, 13 * k, hx + (kw - osd_text_width(OF_BOLD, 13 * k, b)) / 2, y, kText, b);
            hx += kw + 6 * k;
            hx += c.text(OF_REG, 13.5f * k, hx, y, kDim, what) + 13 * k;
        };
        if (g_gifs) { key("A", "OK"); key("Y", "★"); key("L R", osd_text(OT_TAB)); key("B", osd_text(OT_CLOSE)); }
        else { if (gifs_on()) key("X", "GIF"); key("B", osd_text(OT_CLOSE)); }
        bottom -= 32 * k;
    }
    // what is being written
    const float fh = 42 * k, fy0 = bottom - fh, fy1 = bottom, cy = (fy0 + fy1) / 2, bw = 42 * k;
    float fx1 = E - bw - 8 * k;
    const Col tint = g_ink;
    c.box(E - bw, fy0, E, fy1, 13 * k, over(SEND, 0) ? col_mix(tint, kWhite, 0.25f) : tint, g_ink2, true);
    const float ax = E - bw / 2, as = 7.5f * k;
    c.line(ax - as, cy, ax + as, cy, 2.6f * k, on_ink(g_ink));
    c.line(ax + as, cy, ax + 1 * k, cy - 6.5f * k, 2.6f * k, on_ink(g_ink));
    c.line(ax + as, cy, ax + 1 * k, cy + 6.5f * k, 2.6f * k, on_ink(g_ink));
    g_hits.push_back({E - bw, fy0, E, fy1, SEND, 0});
    if (gifs_on()) {
        const float gx = fx1 - bw - 4 * k;
        c.box(gx, fy0, gx + bw + 4 * k, fy1, 13 * k, g_gifs ? col_a(g_ink, 0.9f) : Col{1, 1, 1, over(GIFS, 0) ? 0.20f : 0.10f});
        middle(c, OF_BLACK, 14.5f * k, gx, gx + bw + 4 * k, cy, g_gifs ? on_ink(g_ink) : kText, "GIF");
        g_hits.push_back({gx, fy0, gx + bw + 4 * k, fy1, GIFS, 0});
        fx1 = gx - 8 * k;
    }
    // a line of text; busy: the one the letters go to. room: kept free on the left (the magnifier) and on the right (the cross)
    auto line = [&](const Field& f, bool busy, What what, const char* hint, float x0, float y0, float x1, float y1, float left, float right) {
        const float my = (y0 + y1) / 2, a = x0 + 12 * k + left, b = x1 - 12 * k - right, sz = 15.5f * k;
        c.box(x0, y0, x1, y1, 13 * k, {0.04f, 0.025f, 0.075f, 0.72f});
        c.ring(x0, y0, x1, y1, 13 * k, g_pad || !busy ? Col{1, 1, 1, !busy && over(what, 0) ? 0.26f : 0.12f} : col_a(g_ink, 0.55f), std::max(1.0f, 1.3f * k));
        g_hits.push_back({x0, y0, x1, y1, what, 0});
        const std::string mid = busy ? g_composing : "", pre = shown(f.s.substr(0, f.at)), post = shown(f.s.substr(f.at));
        const float pw = osd_text_width(OF_REG, sz, pre), cw = osd_text_width(OF_REG, sz, mid), off = std::max(0.0f, pw + cw - (b - a) + 6 * k);
        if (f.s.empty() && mid.empty()) c.text(OF_REG, sz, a + 5 * k, my, col_a(kDim, 0.85f), hint, b - a - 5 * k);
        c.clip(a - 2 * k, y0, b + 2 * k, y1);
        c.text(OF_REG, sz, a - off, my, kText, pre);
        if (cw > 0) { c.text(OF_REG, sz, a - off + pw, my, g_ink, mid); c.box(a - off + pw, my + 10 * k, a - off + pw + cw, my + 11.5f * k, 0, g_ink); }
        c.text(OF_REG, sz, a - off + pw + cw, my, kText, post);
        c.clip(0, 0, 1 << 30, 1 << 30);
        if (!busy) return;
        g_field[0] = x0; g_field[1] = y0; g_field[2] = x1; g_field[3] = y1;
        if (!kPhone || g_letters) g_live_parts.push_back({Live::CARET, a - off + pw + cw, my - 10 * k, std::max(1.5f, 1.8f * k), 20 * k, y0, y1, 1, ""});
    };
    line(g_say, !g_gifs, g_gifs ? SAY : FIELD, osd_text(g_match ? OT_CHAT_SAY_MATCH : OT_CHAT_SAY), L, fy0, fx1, fy1, 0, 0);
    bottom = fy0 - 10 * k;
    if (now_s() - g_note_at < 5 && !g_note.empty()) {
        const auto l = wrap(OF_BOLD, 14 * k, g_note, E - L - 24 * k, 3);
        const float nh = 19 * k * (float)l.size() + 12 * k;
        c.box(L, bottom - nh, E, bottom, 10 * k, col_a(kPurple, 0.30f));
        float y = bottom - nh + 15.5f * k;
        for (auto& s : l) { c.text(OF_BOLD, 14 * k, L + 12 * k, y, kText, s); y += 19 * k; }
        bottom -= nh + 8 * k;
    }
    // the GIFs
    if (g_gifs) {
        const float ph = kPhone ? bottom - top - 8 * k : std::min(bottom - top - 60 * k, 0.74f * H), gy0 = bottom - ph, ts = 36 * k;
        c.box(L, gy0, E, bottom, 14 * k, {0.04f, 0.025f, 0.075f, 0.55f});
        const float mid = (L + E) / 2;
        for (int i = 0; i < 2; i++) {
            const float a = i ? mid : L + 5 * k, b = i ? E - 5 * k : mid;
            if (i == g_tab) c.box(a, gy0 + 5 * k, b, gy0 + ts, 11 * k, g_ink, g_ink2, true);
            else if (over(TAB, i)) c.box(a, gy0 + 5 * k, b, gy0 + ts, 11 * k, {1, 1, 1, 0.08f});
            middle(c, OF_BOLD, 15 * k, a + 8 * k, b - 8 * k, gy0 + 5 * k + (ts - 5 * k) / 2, i == g_tab ? on_ink(g_ink) : kDim, i ? osd_text(OT_GIF_FAVS) : "KLIPY");
            g_hits.push_back({a, gy0, b, gy0 + ts + 3 * k, TAB, i});
        }
        const float a = L + 8 * k, b = E - 8 * k, sy0 = gy0 + ts + 7 * k, sy1 = sy0 + 40 * k, vy0 = sy1 + 8 * k, vy1 = bottom - 6 * k, gap = 7 * k, w = (b - a - gap) / 2;
        {   // the search
            const bool some = !g_find.s.empty() || !g_composing.empty();
            line(g_find, true, FIELD, g_tab ? osd_text(OT_GIF_PASTE) : "Search KLIPY", a, sy0, b, sy1, 27 * k, some ? 26 * k : 0);   // (KLIPY's own words: its terms)
            const float mx = a + 20 * k, my = (sy0 + sy1) / 2 - 1.5f * k, r = 6.2f * k;
            const Col col = some ? g_ink : kDim;
            c.ring(mx - r, my - r, mx + r, my + r, r, col, 2.1f * k);
            c.line(mx + 0.75f * r, my + 0.75f * r, mx + 1.75f * r, my + 1.75f * r, 2.4f * k, col);
            if (some) {
                const float cx = b - 20 * k, cy2 = (sy0 + sy1) / 2;
                c.box(cx - 11 * k, cy2 - 11 * k, cx + 11 * k, cy2 + 11 * k, 11 * k, {1, 1, 1, over(CLEAR, 0) ? 0.28f : 0.13f});
                button_x(c, cx, cy2, 3.6f * k, 1.9f * k, kText);
                g_hits.push_back({cx - 20 * k, sy0, b, sy1, CLEAR, 0});
            }
        }
        g_page_tall = vy1 - vy0;
        const int n = g_tab ? (int)favs_found().size() : (int)g_cells.size();
        float col[2] = {0, 0};
        std::vector<Place> rel;
        for (int i = 0; i < n; i++) {                                  // in the answer's order, each in the shorter column
            const Gif* g = cell(i, false);
            float gw = (float)g->w, gh = (float)g->h;
            if (gw < 1 || gh < 1) if (auto it = g_media.find(g->url); it != g_media.end() && it->second->state == 2) gw = (float)it->second->gif.w, gh = (float)it->second->gif.h;
            const float h = w * (gw < 1 || gh < 1 ? 0.75f : std::clamp(gh / gw, 0.35f, 1.7f));
            const int q = col[1] < col[0] - 1;
            rel.push_back({a + (float)q * (w + gap), col[q], w, h});
            col[q] += h + gap;
        }
        const float all = std::max(col[0], col[1]), most = std::max(0.0f, all - (vy1 - vy0));
        static int sel_was = -1;
        if (g_sel != sel_was && g_sel >= 0 && g_sel < n && !g_pointer) {   // (chosen with the keys: brought into view)
            const Place& s = rel[(size_t)g_sel];
            if (s.y < g_gifs_down) g_gifs_down = s.y;
            if (s.y + s.h > g_gifs_down + vy1 - vy0) g_gifs_down = s.y + s.h - (vy1 - vy0);
        }
        sel_was = g_sel;
        g_gifs_down = std::clamp(g_gifs_down, 0.0f, most);
        g_places.clear();
        c.clip(L, vy0, E, vy1);
        for (int i = 0; i < n; i++) {
            Place p = rel[(size_t)i];
            p.y += vy0 - g_gifs_down;
            g_places.push_back(p);
            if (p.y + p.h < vy0 - 200 * k || p.y > vy1 + 300 * k) continue;
            const Gif* g = cell(i, false);
            const Media* m = media(g->url);                            // (a little before it is seen)
            if (p.y + p.h < vy0 || p.y > vy1) continue;
            c.box(p.x, p.y, p.x + p.w, p.y + p.h, 9 * k, {1, 1, 1, 0.07f});
            if (m->state == 3) button_x(c, p.x + p.w / 2, p.y + p.h / 2, 7 * k, 2.4f * k, kDim);
            else g_live_parts.push_back({Live::PIC, p.x, p.y, p.w, p.h, vy0, vy1, 1, g->url});
            const bool fav = g_tab == 1 || is_fav(cell(i, true)->url), here = i == g_sel || over(CELL, i) || over(STAR, i);
            if (here && !g_touch) g_live_parts.push_back({Live::RING, p.x, p.y, p.w, p.h, vy0, vy1, 1, ""});
            if (fav || here || g_touch) g_live_parts.push_back({fav ? Live::STAR_ON : Live::STAR_OFF, p.x + p.w - 18 * k, p.y + 18 * k, 9.5f * k, 0, vy0, vy1, 1, ""});
            g_hits.push_back({p.x, std::max(p.y, vy0), p.x + p.w, std::min(p.y + p.h, vy1), CELL, i});
            if (p.y + 34 * k > vy0) g_hits.push_back({p.x + p.w - 36 * k, std::max(p.y, vy0), p.x + p.w, std::min(p.y + 36 * k, vy1), STAR, i});
        }
        c.clip(0, 0, 1 << 30, 1 << 30);
        if (most > 0) {                                                 // where we are in the list
            const float t = (vy1 - vy0) * (vy1 - vy0) / all, y = vy0 + (vy1 - vy0 - t) * g_gifs_down / most;
            c.box(E - 5 * k, y, E - 2 * k, y + t, 1.5f * k, {1, 1, 1, 0.22f});
        }
        if (!n) paragraph(c, k, a + 16 * k, b - 16 * k, (vy0 + vy1) / 2, g_tab ? osd_text(g_favs.empty() ? OT_GIF_NOFAV : OT_GIF_NONE) : g_key.empty() || g_failed ? osd_text(OT_GIF_OFF) : g_asking ? "…" : osd_text(OT_GIF_NONE));
        if (!g_tab && g_more && !g_asking && all - g_gifs_down < 2.2f * (vy1 - vy0)) ask_list(false);
        bottom = gy0 - 8 * k;
        if (kPhone) return;                                            // (no room left for the messages)
    }
    // the messages
    const float ly0 = top + 4 * k, ly1 = bottom, width = E - L - 8 * k;
    if (!g_gifs) g_page_tall = ly1 - ly0;
    if (g_show_muted) {
        float y = ly0 + 14 * k;
        for (auto& p : g_muted) {
            if (y + 40 * k > ly1) break;
            const std::string s = osd_text(OT_CHAT_SHOW);
            const float w = osd_text_width(OF_BOLD, 14 * k, s) + 26 * k;
            c.text(OF_BOLD, 16 * k, L + 4 * k, y + 16 * k, kText, p.second, E - L - w - 20 * k);
            c.box(E - w, y + 2 * k, E, y + 30 * k, 10 * k, {1, 1, 1, over(UNMUTE, (long long)p.first) ? 0.24f : 0.13f});
            middle(c, OF_BOLD, 14 * k, E - w, E, y + 16 * k, kText, s);
            g_hits.push_back({E - w, y, E, y + 32 * k, UNMUTE, (long long)p.first});
            y += 40 * k;
        }
        return;
    }
    if (g_log.empty()) {
        paragraph(c, k, L + 20 * k, E - 20 * k, (ly0 + ly1) / 2, osd_text(g_here ? OT_CHAT_EMPTY : g_refused == 401 ? OT_CHAT_SIGN : OT_CHAT_WAIT));
        return;
    }
    float all = 6 * k, fresh = 0;
    for (size_t i = 0; i < g_log.size(); i++) {
        lay(g_log[i], i ? &g_log[i - 1] : nullptr, k, width);
        all += g_log[i].tall;
        if (g_log[i].id > g_laid) fresh += g_log[i].tall;
    }
    if (g_up > 0 && fresh > 0) { g_up += fresh; g_fresh_below = true; }
    g_laid = g_log.back().id;
    g_up = std::clamp(g_up, 0.0f, std::max(0.0f, all - (ly1 - ly0)));
    if (g_up <= 0) g_fresh_below = false;
    c.clip(X0, ly0, X1, ly1);
    float y1 = ly1 - 4 * k + g_up;
    for (size_t i = g_log.size(); i-- > 0;) {
        Msg& m = g_log[i];
        const float y0 = y1 - m.tall;
        if (y1 < ly0) break;
        if (y0 < ly1) {
            const bool chosen = m.id == g_picked, mine = m.pid == g_me;
            if (chosen || over(MSG, m.id)) c.box(L - 8 * k, y0 + (m.head ? 4 : 0) * k, E + 8 * k, y1 + 2 * k, 10 * k, {1, 1, 1, chosen ? 0.09f : 0.045f});
            g_hits.push_back({X0, std::max(y0, ly0), X1, std::min(y1, ly1), MSG, m.id});
            float y = y0 + (m.head ? 9 : 3) * k;
            if (m.head) {
                const float w = c.text(OF_BOLD, 15.5f * k, L, y + 9 * k, name_col(m.pid), shown(m.name), width - 60 * k);
                c.text(OF_REG, 12.5f * k, L + w + 8 * k, y + 9.5f * k, col_a(kDim, 0.8f), clock_of(m.at));
                y += 21 * k;
            }
            for (auto& t : m.lines) { c.text(OF_REG, 15.5f * k, L, y + 9 * k, kText, t); y += 20.5f * k; }
            if (!m.gif.url.empty()) {
                if (!gifs_on()) { c.text(OF_BOLD, 14 * k, L, y + 9 * k, kDim, "[GIF] " + shown(m.gif.title), width); y += 21 * k; }
                else {
                    float w;
                    const float h = fit(m.gif, std::min(width, 270 * k), 190 * k, w);
                    const Media* q = media(m.gif.url);
                    c.box(L, y + 1 * k, L + w, y + 1 * k + h, 10 * k, {1, 1, 1, 0.07f});
                    if (q->state == 3) button_x(c, L + w / 2, y + h / 2, 7 * k, 2.4f * k, kDim);
                    else g_live_parts.push_back({Live::PIC, L, y + 1 * k, w, h, ly0, ly1, 1, m.gif.url});
                    y += h + 6 * k;
                }
            }
            if (chosen) {                                               // what can be done with it
                float bx = L;
                auto act_button = [&](What w, int text, Col col) {
                    const std::string s = osd_text(text);
                    const float bw2 = osd_text_width(OF_BOLD, 13.5f * k, s) + 22 * k;
                    c.box(bx, y + 4 * k, bx + bw2, y + 30 * k, 9 * k, col_a(col, over(w, m.id) ? 0.42f : 0.24f));
                    c.text(OF_BOLD, 13.5f * k, bx + 11 * k, y + 17 * k, kText, s);
                    g_hits.push_back({bx, std::max(y + 2 * k, ly0), bx + bw2, std::min(y + 32 * k, ly1), w, m.id});
                    bx += bw2 + 6 * k;
                };
                if (!m.gif.url.empty()) act_button(FAVMSG, is_fav(m.gif.url) ? OT_GIF_UNFAV : OT_GIF_FAV, kGold);
                if (!mine && !g_admin) act_button(MUTE, OT_CHAT_MUTE, kWhite);
                if (g_admin) { act_button(DEL, OT_CHAT_DEL, kPink); if (!mine) act_button(SILENCE, OT_CHAT_SILENCE, kPink); }
            }
        }
        y1 = y0;
    }
    c.clip(0, 0, 1 << 30, 1 << 30);
    if (g_fresh_below) {
        const std::string s = osd_text(OT_CHAT_NEW);
        const float w = osd_text_width(OF_BOLD, 14 * k, s) + 30 * k, mx = (L + E) / 2;
        c.box(mx - w / 2, ly1 - 34 * k, mx + w / 2, ly1 - 6 * k, 14 * k, g_ink, g_ink2, true);
        middle(c, OF_BOLD, 14 * k, mx - w / 2, mx + w / 2, ly1 - 20 * k, on_ink(g_ink), s);
        g_hits.push_back({mx - w / 2, ly1 - 36 * k, mx + w / 2, ly1 - 4 * k, DOWN, 0});
    }
}

// The last messages while it is closed. False: there are none
constexpr double kStay = 9, kFade = 0.5;
bool paint_last(Canvas& c, float k) {
    struct T { Msg* m; std::vector<std::string> lines; float w, h, gw, gh, a; };
    std::vector<T> v;
    const double t = now_s();
    const float P = 13 * k, W = 340 * k;
    g_live_parts.clear();
    float w = 0, h = 0;
    for (size_t i = g_log.size(); i-- > 0 && v.size() < (kPhone ? 2 : 4);) {
        Msg& m = g_log[i];
        const double age = t - m.came;
        if (age > kStay + kFade) break;
        T x{&m, {}, 0, 0, 0, 0, (float)std::clamp(std::min(age / 0.15, (kStay + kFade - age) / kFade), 0.0, 1.0)};
        x.lines = wrap(OF_REG, 15 * k, shown(m.text), W - 2 * P, 3);
        x.w = osd_text_width(OF_BOLD, 14.5f * k, shown(m.name));
        for (auto& l : x.lines) x.w = std::max(x.w, osd_text_width(OF_REG, 15 * k, l));
        x.h = 16 * k + 20 * k + 19.5f * k * (float)x.lines.size();
        if (!m.gif.url.empty()) {
            if (gifs_on()) { x.gh = fit(m.gif, 190 * k, (kPhone ? 72 : 120) * k, x.gw); x.h += x.gh + 4 * k; x.w = std::max(x.w, x.gw); }
            else { x.lines.push_back("[GIF]"); x.w = std::max(x.w, osd_text_width(OF_REG, 15 * k, "[GIF]")); x.h += 19.5f * k; }
        }
        x.w = std::min(W, x.w + 2 * P);
        if (kPhone && !v.empty() && h + x.h > 135 * k) break;           // (the drawn buttons are below)
        w = std::max(w, x.w);
        h += x.h + 7 * k;
        v.push_back(std::move(x));
    }
    if (v.empty()) return false;
    std::string hint;
    if (g_seen_hint >= 0 && !kPhone) {                                             // how to answer, until it was opened once
        const std::string key = key_prompts_name("chat");
        if (!key.empty()) { hint = fmt(OT_CHAT_HINT, key); w = std::max(w, osd_text_width(OF_BOLD, 13.5f * k, hint) + 22 * k); h += 30 * k; }
    }
    c.reset((int)ceilf(w + 4 * k), (int)ceilf(h + 4 * k));
    const float right = 2 * k + w;
    float y = 2 * k;
    for (size_t i = v.size(); i-- > 0;) {
        T& x = v[i];
        const float x0 = right - x.w;
        c.box(x0, y, right, y + x.h, 13 * k, {0.120f, 0.090f, 0.190f, 0.80f * x.a}, {0.075f, 0.055f, 0.125f, 0.80f * x.a});
        c.ring(x0, y, right, y + x.h, 13 * k, {1, 1, 1, 0.10f * x.a}, std::max(1.0f, k));
        c.text(OF_BOLD, 14.5f * k, x0 + P, y + 17 * k, col_a(name_col(x.m->pid), x.a), shown(x.m->name), x.w - 2 * P);
        float ly = y + 37 * k;
        for (auto& l : x.lines) { c.text(OF_REG, 15 * k, x0 + P, ly, col_a(kText, x.a), l); ly += 19.5f * k; }
        if (x.gh > 0) {
            const float gy = ly - 9 * k;
            c.box(x0 + P, gy, x0 + P + x.gw, gy + x.gh, 9 * k, {1, 1, 1, 0.07f * x.a});
            if (media(x.m->gif.url)->state != 3) g_live_parts.push_back({Live::PIC, x0 + P, gy, x.gw, x.gh, 0, 1e9f, x.a, x.m->gif.url});
        }
        y += x.h + 7 * k;
    }
    if (!hint.empty()) {
        const float tw = osd_text_width(OF_BOLD, 13.5f * k, hint) + 22 * k;
        c.box(right - tw, y, right, y + 25 * k, 11 * k, {0.05f, 0.035f, 0.09f, 0.72f});
        c.text(OF_BOLD, 13.5f * k, right - tw + 11 * k, y + 12.5f * k, g_ink, hint);
    }
    return true;
}
bool last_ones() {                                                      // are there any, and is one coming or going
    return !g_log.empty() && now_s() - g_log.back().came < kStay + kFade;
}

// The finished picture, handed to the render thread
struct Shot { Canvas c; int kind = 0; float x = 0, y = 0; uint32_t n = 0; };   // kind: 0 nothing, 1 the panel, 2 the last messages
std::mutex g_shot_mu;
Shot g_shot;
std::atomic<uint32_t> g_shots{0};
std::atomic<int> g_kind{0};

float scale(int sw, int sh) {
    float k = std::min((float)sh / 1080, (float)sw / 1920);
    k = std::max(k, 0.75f);
    if (kPhone) k = std::max(k, (float)sh / 1080 * 2.1f);               // (in the hand: 1080 is 7 cm there)
    return k;
}
void painter() {
    Canvas base;
    Shot out;
    uint32_t seen = 0;
    int kind = 0, sw = 0, sh = 0;
    double last = 0, wake = 0;
    std::unique_lock<std::mutex> l(g_mu);
    osd_ink(&g_ink, &g_ink2);
    for (;;) {
        const double t0 = now_s();
        if (g_gen == seen && t0 < wake) { g_paint_cv.wait_for(l, std::chrono::duration<double>(std::min(wake - t0, 1.0))); continue; }
        if (t0 - last < 0.016) { g_paint_cv.wait_for(l, std::chrono::duration<double>(0.017 - (t0 - last))); }   // (at most 60 per second, whatever comes in)
        const double t = now_s();
        last = t;
        wake = t + 1;
        if (!g_open && t - g_moved < 0.15) { wake = g_moved + 0.151; seen = g_gen; continue; }   // (it is leaving)
        const int want = g_open ? 1 : last_ones() ? 2 : 0;
        if (g_open && g_gifs && g_tab == 0 && g_typed > 0) {            // a search starts when the typing pauses
            if (t - g_typed > 0.45) { g_typed = 0; if (g_find.s != g_asked) { ask_list(true); g_gen++; } }
            else wake = std::min(wake, g_typed + 0.46);
        }
        const int w = g_sw, h = g_sh;
        if (!want || w < 64 || h < 64) {
            if (kind) { kind = 0; g_kind = 0; g_live_parts.clear(); }
            seen = g_gen;
            continue;
        }
        const float k = scale(w, h);
        bool fresh = g_gen != seen || want != kind || w != sw || h != sh;
        if (want == 2) {                                                // (messages that appear or leave)
            for (auto& m : g_log) if (const double a = t - m.came; a < 0.2 || (a > kStay && a < kStay + kFade + 0.1)) fresh = true, wake = t + 0.033;
            for (auto& m : g_log) if (const double a = t - m.came; a < kStay) wake = std::min(wake, m.came + kStay);
        }
        if (g_note_at + 5 > t) wake = std::min(wake, g_note_at + 5.01);
        else if (g_note_at > -50) { g_note_at = -100; fresh = true; }
        seen = g_gen; sw = w; sh = h;
        const float top = (kPhone ? 10 : 50) * k, edge = 10 * k;
        if (fresh) {
            if (want == 1) paint_panel(base, k, (float)h - top - (kPhone ? 10 : 24) * k);
            else if (!paint_last(base, k * (kPhone ? 0.78f : 1.12f))) { kind = 0; g_kind = 0; continue; }
        }
        // the GIFs at this moment
        bool moved = fresh;
        const int beat = (int)(t / 0.53) & 1;
        static int beat_was;
        for (auto& p : g_live_parts) {
            if (p.what == Live::CARET) { wake = std::min(wake, (floor(t / 0.53) + 1) * 0.53); if (beat != beat_was) moved = true; continue; }
            if (p.what != Live::PIC) continue;
            auto it = g_media.find(p.url);
            if (it == g_media.end()) continue;
            Media& m = *it->second;
            m.seen = t;
            if (m.state != 2 || m.gif.still()) continue;
            if (t >= m.due) {
                m.gif.next();
                m.due = std::max(m.due + m.gif.delay_ms / 1000.0, t);
                moved = true;
            }
            wake = std::min(wake, std::max(m.due, t + 0.045));          // (at most 22 pictures per second)
        }
        beat_was = beat;
        if (!moved) continue;
        out.c.px = base.px; out.c.w = base.w; out.c.h = base.h;
        for (auto& p : g_live_parts) {
            out.c.clip(0, p.top, 1 << 30, std::min(p.bottom, (float)(1 << 29)));
            switch (p.what) {
            case Live::PIC: if (auto it = g_media.find(p.url); it != g_media.end() && it->second->state == 2) picture(out.c, it->second->gif, p.x, p.y, p.w, p.h, 9 * k, p.a); break;
            case Live::RING: out.c.ring(p.x, p.y, p.x + p.w, p.y + p.h, 9 * k, g_ink, 2.6f * k); break;
            case Live::STAR_ON: case Live::STAR_OFF:
                out.c.box(p.x - 14 * k, p.y - 14 * k, p.x + 14 * k, p.y + 14 * k, 14 * k, {0.05f, 0.03f, 0.09f, 0.72f});
                star(out.c, p.x, p.y + 0.6f * k, p.w, p.what == Live::STAR_ON ? kGold : Col{1, 1, 1, 0.55f});
                break;
            case Live::CARET: if (!beat || t - g_opened_at < 0.4) out.c.box(p.x, p.y, p.x + p.w, p.y + p.h, 0, g_ink); break;
            }
        }
        out.c.clip(0, 0, 1 << 30, 1 << 30);
        out.kind = want;
        if (want == 1) { out.x = (float)(w - out.c.w - g_right) - edge + 20 * k; out.y = top - 20 * k; g_x = out.x; g_y = out.y; }
        else if (kPhone) { out.x = (float)(w - out.c.w - g_right) - 0.22f * (float)h; out.y = 5 * k; }   // (between the buttons drawn on the screen: TouchPad.java)
        else { out.x = (float)(w - out.c.w) - 16 * k; out.y = std::max(60 * k, 0.60f * (float)h - (float)out.c.h); }
        kind = want;
        l.unlock();
        {
            std::lock_guard<std::mutex> m(g_shot_mu);
            out.n = g_shots + 1;
            std::swap(g_shot, out);
            g_shots = g_shot.n;
        }
        g_kind = want;
        l.lock();
    }
}
}   // namespace

// The chat for a window of sw x sh (render thread, device.c vk_frame_end), or null. *gen changes with the picture.
extern "C" const uint32_t* chat_frame(int sw, int sh, int* w, int* h, float* x, float* y, float* alpha, uint32_t* gen) {
    static const bool here = [] {
        const char* o = getenv("INKSPLASH_CHAT_THREAD");                // (test runs without a chat: 0)
        if ((o && *o == '0') || (!getenv("INKSPLASH_SERVER_IP") && !getenv("INKSPLASH_SERVER_HOST"))) return false;
        std::thread(connection).detach();
        std::thread(painter).detach();
        g_here_too = true;
        return true;
    }();
    if (!here) return nullptr;
    static double asked;
    if (const double t = now_s(); t - asked > 0.5) { asked = t; g_battle = inks_match_running() != 0; }
    if (sw != g_sw || sh != g_sh) { g_sw = sw; g_sh = sh; std::lock_guard<std::mutex> l(g_mu); changed(); }
    static Shot mine;
    if (g_shots != mine.n) {
        std::lock_guard<std::mutex> l(g_shot_mu);
        std::swap(mine, g_shot);
        ++*gen;
    }
    const float d = (float)(now_s() - g_moved);
    const bool open = g_open, leaving = !open && d < 0.14f;
    if (!g_kind || !mine.kind || mine.c.px.empty() || mine.kind != (open || leaving ? 1 : 2)) return nullptr;
    float t = open ? std::min(1.0f, d / 0.18f) : leaving ? 1 - d / 0.14f : 1;
    t = 1 - (1 - t) * (1 - t) * (1 - t);
    *w = mine.c.w; *h = mine.c.h;
    *x = roundf(mine.x + (mine.kind == 1 ? 46 * (1 - t) : 0)); *y = roundf(mine.y); *alpha = mine.kind == 1 ? t : 1;
    return mine.c.px.data();
}
