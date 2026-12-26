// The launcher's side of the server connection (net.h), and its JSON.
#include "net.h"
#include "widgets.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

// ---------------------------------------------------------------- JSON
static const J kNone;
const J& J::operator[](const char* key) const {
    if (k == OBJ)
        for (auto& p : o)
            if (p.first == key) return p.second;
    return kNone;
}
const J& J::at(size_t i) const { return k == ARR && i < a.size() ? a[i] : kNone; }

namespace {
struct Parser {
    const char *p, *e;
    bool bad = false;
    void ws() { while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++; }
    static void utf8(string& s, uint32_t c) {
        if (c < 0x80) s += (char)c;
        else if (c < 0x800) { s += (char)(0xC0 | c >> 6); s += (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { s += (char)(0xE0 | c >> 12); s += (char)(0x80 | (c >> 6 & 63)); s += (char)(0x80 | (c & 63)); }
        else { s += (char)(0xF0 | c >> 18); s += (char)(0x80 | (c >> 12 & 63)); s += (char)(0x80 | (c >> 6 & 63)); s += (char)(0x80 | (c & 63)); }
    }
    uint32_t hex4() {
        uint32_t v = 0;
        for (int i = 0; i < 4 && p < e; i++, p++) {
            char c = *p;
            v = v << 4 | (uint32_t)(c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0);
        }
        return v;
    }
    string text() {
        string s;
        p++;
        while (p < e && *p != '"') {
            if (*p != '\\') { s += *p++; continue; }
            if (++p >= e) break;
            char c = *p++;
            if (c == 'u') {
                uint32_t v = hex4();
                if (v >= 0xD800 && v < 0xDC00 && e - p > 6 && p[0] == '\\' && p[1] == 'u') {
                    p += 2;
                    v = 0x10000 + ((v & 0x3FF) << 10) + (hex4() & 0x3FF);
                }
                utf8(s, v);
            } else {
                s += c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' || c == 'f' ? ' ' : c;
            }
        }
        if (p >= e) bad = true;
        else p++;
        return s;
    }
    J value(int depth) {
        J j;
        ws();
        if (p >= e || depth > 60) { bad = true; return j; }
        if (*p == '"') { j.k = J::STR; j.s = text(); }
        else if (*p == '{' || *p == '[') {
            bool obj = *p++ == '{';
            j.k = obj ? J::OBJ : J::ARR;
            char end = obj ? '}' : ']';
            for (ws(); p < e && *p != end && !bad; ws()) {
                if (obj) {
                    if (*p != '"') { bad = true; break; }
                    string key = text();
                    ws();
                    if (p >= e || *p != ':') { bad = true; break; }
                    p++;
                    j.o.emplace_back(std::move(key), value(depth + 1));
                } else {
                    j.a.push_back(value(depth + 1));
                }
                ws();
                if (p < e && *p == ',') p++;
                else if (p >= e || *p != end) bad = true;
            }
            if (p < e) p++;
            else bad = true;
        } else if (e - p >= 4 && !memcmp(p, "true", 4)) { j.k = J::BOOL; j.s = "1"; p += 4; }
        else if (e - p >= 5 && !memcmp(p, "false", 5)) { j.k = J::BOOL; p += 5; }
        else if (e - p >= 4 && !memcmp(p, "null", 4)) p += 4;
        else {
            const char* b = p;
            while (p < e && (strchr("+-.eE", *p) || (*p >= '0' && *p <= '9'))) p++;
            if (p == b) { bad = true; return j; }
            j.k = J::NUM;
            j.s.assign(b, p);
        }
        return j;
    }
};
}  // namespace
J json_parse(const string& t, bool* ok) {
    Parser p{t.data(), t.data() + t.size()};
    J j = p.value(0);
    if (ok) *ok = !p.bad;
    return p.bad ? J() : j;
}
string json_quote(const string& s) {
    string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c == '\n') o += "\\n";
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o + "\"";
}
int64_t iso_time(const string& s) {
    int Y, M, D, h, m, sec, n = 0;
    if (sscanf(s.c_str(), "%d-%d-%dT%d:%d:%d%n", &Y, &M, &D, &h, &m, &sec, &n) < 6 || Y < 1971) return 0;
    int64_t y = M <= 2 ? Y - 1 : Y, era = y / 400, yoe = y - era * 400, doy = (153 * (M + (M > 2 ? -3 : 9)) + 2) / 5 + D - 1;
    int64_t days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468, t = days * 86400 + h * 3600 + m * 60 + sec;
    const char* p = s.c_str() + n;
    if (*p == '.') for (p++; *p >= '0' && *p <= '9'; p++) {}
    int oh, om;
    if ((*p == '+' || *p == '-') && sscanf(p + 1, "%d:%d", &oh, &om) == 2) t -= (*p == '+' ? 1 : -1) * (oh * 3600 + om * 60);
    return t;
}

// ---------------------------------------------------------------- the agent
namespace net {
namespace {
struct Answer { uint64_t id = 0; int status = 0; char flag = '-'; J j; bool empty = true; };
struct Wait { std::function<void(const Answer&)> f; };
std::unique_ptr<plat::Child> g_child;
std::mutex g_mu;
std::deque<Answer> g_in;
std::unordered_map<uint64_t, Wait> g_wait;
uint64_t g_next = 1;
bool g_online = false, g_tried = false;
double g_retry = 0;
std::unordered_map<string, Res> g_res;

void on_line(const string& l) {   // "ID STATUS FLAG JSON" (reader thread)
    Answer a;
    unsigned long long id = 0;
    int n = 0;
    char flag = '-';
    if (sscanf(l.c_str(), "%llu %d %c%n", &id, &a.status, &flag, &n) < 3) return;
    a.id = id;
    a.flag = flag;
    if ((size_t)n + 1 < l.size()) {
        a.j = json_parse(l.substr((size_t)n + 1));
        a.empty = !a.j;
    }
    {
        std::lock_guard<std::mutex> g(g_mu);
        g_in.push_back(std::move(a));
    }
    SDL_Event e{};
    e.type = SDL_EVENT_USER;
    SDL_PushEvent(&e);
}
void fail_all() {
    auto w = std::move(g_wait);
    g_wait.clear();
    Answer a;
    for (auto& [id, x] : w) x.f(a);
}
bool send(const string& fields, std::function<void(const Answer&)> f) {
    if (!g_child || !g_child->alive()) return false;
    uint64_t id = g_next++;
    g_wait[id] = {std::move(f)};
    if (g_child->write("{\"id\":" + std::to_string(id) + "," + fields + "}\n")) return true;
    g_wait.erase(id);
    return false;
}
void take(Res& r, const Answer& a) {
    r.status = a.status;
    r.error = a.status >= 400 || a.status == 0 ? a.j["error"].str() : "";
    if (!a.empty && a.status >= 200 && a.status < 300) {
        r.j = a.j;
        r.rev++;
    }
}
}  // namespace

bool available() { return g_child && g_child->alive(); }
bool online() { return g_online; }

void start() {
    stop();
    g_tried = true;
    std::error_code ec;
    string exe = ipath(I.login);
    if (I.server.empty() || exe.empty() || !fs::exists(u8path(exe), ec)) return;
    if (g_shot_page >= 0 && !getenv("INKSPLASH_SHOT_NET")) return;   // (pictures for the tests: no server unless asked)
    fs::create_directories(u8path(state("cache/web")), ec);
    vector<string> argv = {exe, "-agent", "-server", I.server, "-state", online_dir(), "-cache", state("cache/web")};
    if (getenv("INKSPLASH_INSECURE")) argv.push_back("-insecure");   // (a local test server)
    g_child = std::make_unique<plat::Child>();
    if (!g_child->start(argv, on_line)) g_child.reset();
    lg("agent: %s", g_child ? "started" : "not started");
}
void stop() {
    if (g_child) g_child->stop();
    g_child.reset();
    {
        std::lock_guard<std::mutex> g(g_mu);
        g_in.clear();
    }
    g_wait.clear();
    g_res.clear();
    g_online = false;
}
void pump() {
    if (g_child && !g_child->alive()) {   // (it stopped: again in a moment, not in a loop)
        g_child->stop();
        g_child.reset();
        g_online = false;
        fail_all();
        g_retry = anim::now() + 20;
        lg("agent: stopped");
    }
    if (!g_child && g_tried && g_retry > 0 && anim::now() > g_retry) {
        g_retry = 0;
        auto keep = std::move(g_res);
        start();
        g_res = std::move(keep);
        for (auto& [k, r] : g_res) r.loading = false;
    }
    for (;;) {
        Answer a;
        {
            std::lock_guard<std::mutex> g(g_mu);
            if (g_in.empty()) break;
            a = std::move(g_in.front());
            g_in.pop_front();
        }
        auto it = g_wait.find(a.id);
        if (it == g_wait.end()) continue;
        if (a.flag != 's') g_online = a.status > 0;
        auto f = it->second.f;
        if (a.flag != 's') g_wait.erase(it);   // (s: the copy kept on disk; the server's answer follows)
        f(a);
        anim::wake(0.4f);
    }
}

const Res& get(const string& path, double max_age) {
    Res& r = g_res[path];
    double age = anim::now() - r.at;
    if (r.loading || age < max_age || (r.status == 0 && age < 15) || !available()) return r;
    bool first = !r.have();
    r.at = anim::now();
    r.loading = send("\"m\":\"GET\",\"p\":" + json_quote(path) + (first ? ",\"c\":2" : ",\"c\":1"), [path](const Answer& a) {
        Res& x = g_res[path];
        if (a.flag == 's') {
            if (!a.empty) x.j = a.j, x.rev++;
            return;
        }
        x.loading = false;
        if (a.flag == '=') x.status = 200;   // (nothing new)
        else take(x, a);
    });
    return r;
}
void refresh(const string& p) {
    for (auto& [k, r] : g_res)
        if (starts_with(k, p)) r.at = -1e9;
}
void call(const string& m, const string& path, const string& body, std::function<void(const Res&)> done) {
    bool ok = send("\"m\":\"" + m + "\",\"p\":" + json_quote(path) + (body.empty() ? "" : ",\"b\":" + json_quote(body)), [done](const Answer& a) {
        Res r;
        take(r, a);
        if (a.status >= 200) r.j = a.j;
        if (done) done(r);
    });
    if (!ok && done) {
        Res r;
        r.status = 0;
        done(r);
    }
}
void file(const string& path, const string& to, std::function<void(int)> done) {
    if (!send("\"m\":\"GET\",\"p\":" + json_quote(path) + ",\"f\":" + json_quote(to), [done](const Answer& a) { if (done) done(a.status); }) && done) done(0);
}
void upload(const string& path, const string& from, const string& headers, std::function<void(const Res&)> done) {
    bool ok = send("\"m\":\"PUT\",\"p\":" + json_quote(path) + ",\"u\":" + json_quote(from) + (headers.empty() ? "" : ",\"h\":" + headers), [done](const Answer& a) {
        Res r;
        take(r, a);
        r.j = a.j;
        done(r);
    });
    if (!ok) {
        Res r;
        r.status = 0;
        done(r);
    }
}

SDL_Texture* image(const string& path, const string& name, int side) {
    static std::unordered_map<string, double> asked;   // (name -> when; failed ones are tried again after a while)
    string f = state("cache/web/" + name);
    std::error_code ec;
    auto it = asked.find(name);
    if (it == asked.end() || it->second > 0) {
        if (fs::exists(u8path(f), ec)) {
            asked[name] = 0;
        } else {
            if (available() && (it == asked.end() || anim::now() - it->second > 60)) {
                asked[name] = anim::now() + 0.001;
                file(path, f, [name](int st) { if (st == 200) asked[name] = 0; });
            }
            return nullptr;
        }
    }
    return tex_get("web:" + name, [f, side] { return bitmap_shrink(bitmap_from_file(f), side); });
}
SDL_Texture* avatar(uint64_t pid, const string& v) {
    if (!pid) return nullptr;
    string name = "avatar-" + std::to_string(pid) + "-" + (v.empty() ? "0" : v) + ".jpg";
    return image("/api/app/avatar/" + std::to_string(pid), name);
}
}  // namespace net
