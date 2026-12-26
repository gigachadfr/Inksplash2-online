// "--prepare-shaders" (nvn/vulkan/prep_run.h): the program's side that needs no graphics card. Finds the code of the listed shaders in the
// player's own game files (data/romfs, data/aoc, data/img): every archive is opened (Yaz0, archives inside archives), a shader is
// recognised by a fingerprint of its first bytes, then its whole content is checked against the list's hash.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#ifndef _WIN32
#include "linux/compat_posix.h"
#include <sched.h>
#include <signal.h>
#include <sys/resource.h>
#else
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;
extern "C" {
typedef struct { uint64_t hash, fp; uint32_t cmax, csize, compute, pad; } PrepShader;   // (prep_run.h)
int prep_scan(const PrepShader* sh, int n, uint8_t** code, int threads, void (*progress)(int, int));
const char* prep_list_path(void);
void ui_window_init(void);
int vk_prepare_shaders(void);
extern bool vk_preparing;
#ifndef _WIN32
const char* rt_posix_exe_dir(void);
#endif
}

static uint64_t hash_words(uint64_t h, const uint8_t* b, size_t n) {   // (exec.c)
    for (; n >= 8; n -= 8, b += 8) { uint64_t w; memcpy(&w, b, 8); h = (h ^ w) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
    for (; n; n--, b++) h = (h ^ *b) * 0x100000001B3ull;
    return h ^ (h >> 32);
}
static bool yaz0(const uint8_t* s, size_t n, Bytes& o) {
    if (n < 16 || memcmp(s, "Yaz0", 4)) return false;
    size_t sz = (size_t)s[4] << 24 | (size_t)s[5] << 16 | (size_t)s[6] << 8 | s[7], i = 16, d = 0;
    if (!sz || sz > 1u << 30) return false;
    o.resize(sz);
    uint8_t* out = o.data();
    while (d < sz) {
        if (i >= n) return false;
        uint8_t c = s[i++];
        for (int k = 0; k < 8 && d < sz; k++, c <<= 1) {
            if (c & 0x80) {
                if (i >= n) return false;
                out[d++] = s[i++];
                continue;
            }
            if (i + 1 >= n) return false;
            int a = s[i], b = s[i + 1];
            i += 2;
            size_t l = (size_t)a >> 4, back = (size_t)((a & 15) << 8 | b) + 1;
            if (l) l += 2;
            else { if (i >= n) return false; l = (size_t)s[i++] + 0x12; }
            if (back > d) return false;
            for (; l && d < sz; l--, d++) out[d] = out[d - back];
        }
    }
    return true;
}
struct Scan {
    const PrepShader* sh;
    uint8_t** code;
    std::unordered_multimap<uint64_t, int> gfx, comp;   // fingerprint -> shader
    std::mutex mu;
    std::atomic<int> found{0};
    void take(int k, const uint8_t* p, size_t left) {
        const PrepShader& s = sh[k];
        if (code[k] || (size_t)s.cmax + s.csize > left) return;
        if (hash_words(0x6a09e667f3bcc908ull ^ s.cmax, p, s.cmax) != s.hash) return;
        uint8_t* c = (uint8_t*)malloc((size_t)s.cmax + s.csize);   // (the code, then the compiler's constants, as in the game's memory)
        if (!c) return;
        memcpy(c, p, (size_t)s.cmax + s.csize);
        std::lock_guard<std::mutex> l(mu);
        if (code[k]) free(c);
        else { code[k] = c; found++; }
    }
    void run(const uint8_t* d, size_t n, int depth) {
        static const uint8_t zero[0x2c] = {0};
        for (size_t i = 0; i + 16 <= n; i += 4) {
            uint32_t m;
            memcpy(&m, d + i, 4);
            if (m == 0x12345678u) {   // a graphics shader's header: this number, zeros, then the part that says what it is
                if (i + 0xb0 > n || memcmp(d + i + 4, zero, sizeof zero)) continue;
                auto r = gfx.equal_range(hash_words(0, d + i + 0x30, 0x80));
                for (auto it = r.first; it != r.second; ++it) take(it->second, d + i, n - i);
            } else if (m == 0x307a6159u && depth < 3) {   // "Yaz0"
                Bytes o;
                if (yaz0(d + i, n - i, o)) run(o.data(), o.size(), depth + 1);
            }
        }
        if (comp.empty()) return;
        for (size_t i = 0; i + 0x100 <= n; i += 16) {   // compute shaders have no header
            uint64_t v;
            memcpy(&v, d + i + 0x80, 8);
            if (!v) continue;
            auto r = comp.equal_range(v);
            for (auto it = r.first; it != r.second; ++it) take(it->second, d + i, n - i);
        }
    }
};
static bool read_file(const fs::path& p, Bytes& b) {
#ifdef _WIN32
    FILE* f = _wfopen(p.c_str(), L"rb");
#else
    FILE* f = fopen(p.c_str(), "rb");
#endif
    if (!f) return false;
    std::error_code ec;
    uintmax_t n = fs::file_size(p, ec);
    bool ok = !ec && n >= 16 && n < 1ull << 31;
    if (ok) { b.resize((size_t)n); ok = fread(b.data(), 1, b.size(), f) == b.size(); }
    fclose(f);
    return ok;
}
static fs::path data_dir(const char* env, const char* sub) {
    if (const char* e = getenv(env); e && *e) return fs::path(e);
#ifdef _WIN32
    wchar_t b[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, b, MAX_PATH * 4);
    return fs::path(std::wstring(b, n)).parent_path() / "data" / sub;
#else
    return fs::path(rt_posix_exe_dir()) / "data" / sub;
#endif
}
int prep_scan(const PrepShader* sh, int n, uint8_t** code, int threads, void (*progress)(int, int)) {
    Scan s;
    s.sh = sh;
    s.code = code;
    for (int i = 0; i < n; i++) (sh[i].compute ? s.comp : s.gfx).emplace(sh[i].fp, i);
    std::vector<std::pair<uintmax_t, fs::path>> files;
    for (const fs::path& root : {data_dir("INKSPLASH_ROMFS", "romfs"), data_dir("INKSPLASH_AOC_DIR", "aoc"), data_dir("INKSPLASH_IMG", "img")}) {   // (img: the game's program holds a few itself)
        std::error_code ec;
        for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            if (it->is_directory(e2)) {
                auto nm = it->path().filename();
                if (nm == "Sound" || nm == "Movie") it.disable_recursion_pending();
                continue;
            }
            if (it->is_regular_file(e2)) files.emplace_back(it->file_size(e2), it->path());
        }
    }
    std::sort(files.begin(), files.end(), [](auto& a, auto& b) { return a.first > b.first; });   // (the big ones first: no thread ends alone on one)
    std::atomic<size_t> at{0}, done{0};
    auto work = [&] {
        for (size_t i; s.found < n && (i = at++) < files.size(); done++) {
            Bytes b;
            if (read_file(files[i].second, b)) s.run(b.data(), b.size(), 0);
        }
    };
    std::vector<std::thread> t;
    std::atomic<int> alive{threads};
    for (int k = 0; k < threads; k++) t.emplace_back([&] { work(); alive--; });
    while (alive > 0) { std::this_thread::sleep_for(std::chrono::milliseconds(200)); progress((int)done.load(), (int)files.size()); }
    for (auto& x : t) x.join();
    return s.found;
}
const char* prep_list_path(void) {   // INKSPLASH_SHADER_LIST, else shaders.list next to the program
    static std::string p;
    if (p.empty()) {
        if (const char* e = getenv("INKSPLASH_SHADER_LIST"); e && *e) p = e;
#ifdef _WIN32
        else { char b[MAX_PATH]; DWORD n = GetModuleFileNameA(nullptr, b, MAX_PATH); p.assign(b, n); size_t i = p.find_last_of("\\/"); p = (i == std::string::npos ? std::string(".") : p.substr(0, i)) + "/shaders.list"; }
#else
        else p = std::string(rt_posix_exe_dir()) + "/shaders.list";
#endif
    }
    return p.c_str();
}

// main(): "inksplash2 --prepare-shaders". The graphics card is opened as the game does (same device, same options), no game is started.
int prep_main() {
    auto env = [](const char* k, const char* v) {
#ifdef _WIN32
        _putenv_s(k, v);
#else
        setenv(k, v, 1);
#endif
    };
    // everything else on the PC goes first
    if (getenv("INKSPLASH_PREP_CHECK")) {}   // (that test measures times)
    else {
#ifdef _WIN32
    // (not the idle class: Windows 11 would put the program in "efficiency mode", many times slower; that mode is refused explicitly)
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    struct { ULONG Version, ControlMask, StateMask; } st = {1, 0x1 | 0x4, 0};
    typedef BOOL(WINAPI * SetProcInfo)(HANDLE, int, LPVOID, DWORD);
    if (auto f = (SetProcInfo)(void*)GetProcAddress(GetModuleHandleA("kernel32.dll"), "SetProcessInformation"))
        f(GetCurrentProcess(), 4 /* ProcessPowerThrottling */, &st, sizeof st);
#else
    (void)!setpriority(PRIO_PROCESS, 0, 19);
    sched_param sp{};
    (void)!sched_setscheduler(0, SCHED_IDLE, &sp);
#endif
    }
    env("LARECOMP_HIDDEN", "1");
    env("__GL_SHADER_DISK_CACHE", "0");       // (ours is the only copy needed: the driver's own cache is shared by every game and limited in size)
    env("MESA_SHADER_CACHE_DISABLE", "true");
    vk_preparing = true;
    ui_window_init();
#ifndef _WIN32
    for (int k : {SIGTERM, SIGINT, SIGHUP}) signal(k, SIG_DFL);   // (SDL turns them into an event nobody reads here; stopping at any moment is fine)
#endif
    int r = vk_prepare_shaders();
    fflush(stdout);
    fflush(stderr);
    _exit(r);   // (nothing to save: every entry is on disk)
}
