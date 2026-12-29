// Windows build: platform helpers named like the Linux port's (runtime/linux/plat_posix.cpp), for the shared code.
#include "plat_win.h"
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <algorithm>
#include <string>
#include <atomic>
#include <vector>

extern "C" int rt_posix_readable(unsigned long long a, unsigned long long n) {
    unsigned long long end = a + (n ? n : 1);
    while (a < end) {
        MEMORY_BASIC_INFORMATION mi;
        if (!VirtualQuery((LPCVOID)a, &mi, sizeof mi)) return 0;
        if (mi.State != MEM_COMMIT) return 0;
        DWORD p = mi.Protect & 0xff;
        if (p == PAGE_NOACCESS || (mi.Protect & PAGE_GUARD)) return 0;
        a = (unsigned long long)mi.BaseAddress + mi.RegionSize;
    }
    return 1;
}

extern "C" unsigned long long rt_ram_available(void) {   // bytes a program can still take without the PC swapping (exec.c pc_select, diskcache.c)
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof ms;
    if (!GlobalMemoryStatusEx(&ms)) return 8ull << 30;
    return ms.ullAvailPhys < ms.ullAvailPageFile ? ms.ullAvailPhys : ms.ullAvailPageFile;   // (the second: what Windows still promises)
}
extern "C" void rt_sys_line(char* out, size_t n) {
    PROCESS_MEMORY_COUNTERS pmc{};
    pmc.cb = sizeof pmc;
    GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc);
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof ms;
    GlobalMemoryStatusEx(&ms);
    // Pages the whole PC read back from disk since the last line (SystemPerformanceInformation, PageReadCount): high in a game that
    // runs = the RAM is full. An integrated GPU then waits for its own memory too.
    static std::atomic<uint32_t> last{0};
    uint32_t sp[128] = {}, reads = 0;
    using Query = LONG(NTAPI*)(ULONG, void*, ULONG, ULONG*);
    static const Query query = (Query)(void*)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQuerySystemInformation");
    ULONG got = 0;
    if (query && query(2, sp, sizeof sp, &got) >= 0 && got >= 84) {
        uint32_t was = last.exchange(sp[20]);
        reads = was ? sp[20] - was : 0;
    }
    snprintf(out, n, "game RSS %llu MB | RAM available %llu of %llu MB | read back from disk by the whole PC since the last line: %llu MB",
             (unsigned long long)pmc.WorkingSetSize >> 20, (unsigned long long)ms.ullAvailPhys >> 20, (unsigned long long)ms.ullTotalPhys >> 20,
             (unsigned long long)reads * 4 >> 10);
}

extern "C" void rt_cpu_line(char* out, size_t n) {
    static ULONGLONG last_k, last_u, last_t;
    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    ULONGLONG kk = ((ULONGLONG)k.dwHighDateTime << 32) | k.dwLowDateTime, uu = ((ULONGLONG)u.dwHighDateTime << 32) | u.dwLowDateTime;
    ULONGLONG t = GetTickCount64();
    double pct = last_t && t > last_t ? (double)((kk - last_k) + (uu - last_u)) / 1e4 / (double)(t - last_t) * 100.0 : 0;
    last_k = kk; last_u = uu; last_t = t;
    snprintf(out, n, "process %.0f %% of a core", pct);
}

// Hang report (device.c hang_watch, Windows since 2026-12-06: an AMD tester's tutorial froze at the same frame every
// time with nothing in the log): the stack of every thread of the process. Each thread is suspended only while its
// return addresses are read (no allocation, no printing meanwhile: a thread holding the heap or stdout lock would block
// us); the addresses are named afterwards, from inksplash2.exe.map next to the exe (setup.py copies it) for our code and
// as module+offset for the driver / system DLLs.
namespace {
struct MapSym { uint32_t rva; uint32_t name; };
std::vector<MapSym> g_map;
std::string g_map_names;
void map_load() {
    static bool tried;
    if (tried) return;
    tried = true;
    wchar_t p[MAX_PATH + 8];
    DWORD n = GetModuleFileNameW(nullptr, p, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    wcscpy(p + n, L".map");
    FILE* f = _wfopen(p, L"rb");
    if (!f) { printf("[hang] (no inksplash2.exe.map next to the exe: frames of the game's code are offsets only)\n"); return; }
    // lld COFF map: "<rva> <size> <align> <out> <in> <symbol>"; symbol lines have size 0 and align 0
    char line[2048];
    while (fgets(line, sizeof line, f)) {
        unsigned rva, size, al;
        int off = 0;
        if (sscanf(line, "%x %x %u %n", &rva, &size, &al, &off) != 3 || size || al || !off) continue;
        char* s = line + off;
        size_t l = strcspn(s, "\r\n");
        s[l] = 0;
        if (!*s || strchr(s, '/') || strchr(s, '\\') || strchr(s, ' ')) continue;
        g_map.push_back({ rva, (uint32_t)g_map_names.size() });
        g_map_names.append(s, l + 1);
    }
    fclose(f);
    std::stable_sort(g_map.begin(), g_map.end(), [](const MapSym& a, const MapSym& b) { return a.rva < b.rva; });
}
std::string name_of(uint64_t pc, uint64_t exe_lo, uint64_t exe_hi) {
    char b[320];
    if (pc >= exe_lo && pc < exe_hi) {
        uint32_t rva = (uint32_t)(pc - exe_lo);
        auto it = std::upper_bound(g_map.begin(), g_map.end(), rva, [](uint32_t r, const MapSym& m) { return r < m.rva; });
        if (it != g_map.begin()) {
            --it;
            snprintf(b, sizeof b, "%s+%x", g_map_names.c_str() + it->name, rva - it->rva);
        } else snprintf(b, sizeof b, "exe+%x", rva);
        return b;
    }
    HMODULE m = nullptr;
    char path[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)pc, &m) && m)
        GetModuleFileNameA(m, path, sizeof path);
    const char* base = strrchr(path, '\\');
    snprintf(b, sizeof b, "%s+%llx", base ? base + 1 : path, (unsigned long long)(pc - (uint64_t)m));
    return b;
}
}  // namespace

extern "C" void rt_threads_dump(int) {
    enum { DEPTH = 28 };
    struct St { DWORD tid; int n; uint64_t pc[DEPTH]; };
    uint64_t exe_lo = (uint64_t)GetModuleHandleW(nullptr);
    auto* nt = (IMAGE_NT_HEADERS*)(exe_lo + ((IMAGE_DOS_HEADER*)exe_lo)->e_lfanew);
    uint64_t exe_hi = exe_lo + nt->OptionalHeader.SizeOfImage;
    std::vector<St> st;
    DWORD self = GetCurrentThreadId(), pid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 te{};
    te.dwSize = sizeof te;
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
        if (te.th32OwnerProcessID == pid && te.th32ThreadID != self) st.push_back({ te.th32ThreadID, 0, {} });
    CloseHandle(snap);
    for (auto& t : st) {   // (allocation-free from here to the resume)
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, t.tid);
        if (!h) continue;
        if (SuspendThread(h) == (DWORD)-1) { CloseHandle(h); continue; }
        CONTEXT cx{};
        cx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
        if (GetThreadContext(h, &cx)) {
            for (int d = 0; d < DEPTH && cx.Rip; d++) {
                t.pc[t.n++] = cx.Rip;
                DWORD64 ib = 0;
                PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(cx.Rip, &ib, nullptr);
                if (!f) {   // leaf: the return address is at [rsp]
                    MEMORY_BASIC_INFORMATION mi;
                    if (!VirtualQuery((void*)cx.Rsp, &mi, sizeof mi) || mi.State != MEM_COMMIT) break;
                    cx.Rip = *(uint64_t*)cx.Rsp;
                    cx.Rsp += 8;
                } else {
                    void* hd = nullptr;
                    DWORD64 ef = 0;
                    RtlVirtualUnwind(UNW_FLAG_NHANDLER, ib, cx.Rip, f, &cx, &hd, &ef, nullptr);
                }
            }
        }
        ResumeThread(h);
        CloseHandle(h);
    }
    map_load();
    // threads with the same stack (idle guest threads, driver workers) on one line
    std::vector<bool> done(st.size());
    for (size_t i = 0; i < st.size(); i++) {
        if (done[i] || !st[i].n) continue;
        int same = 0;
        for (size_t j = i + 1; j < st.size(); j++)
            if (!done[j] && st[j].n == st[i].n && !memcmp(st[j].pc, st[i].pc, st[i].n * sizeof(uint64_t))) { done[j] = true; same++; }
        char nm[64] = "";
        if (HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, st[i].tid)) {
            PWSTR wd = nullptr;
            if (SUCCEEDED(GetThreadDescription(h, &wd)) && wd) {
                int k = 0;
                for (; wd[k] && k < 63; k++) nm[k] = (char)wd[k];
                nm[k] = 0;
                LocalFree(wd);
            }
            CloseHandle(h);
        }
        std::string line;
        for (int d = 0; d < st[i].n; d++) { if (d) line += " < "; line += name_of(st[i].pc[d], exe_lo, exe_hi); }
        if (same) printf("[hang] thread %lu %s (+%d with the same stack): %s\n", st[i].tid, nm, same, line.c_str());
        else printf("[hang] thread %lu %s: %s\n", st[i].tid, nm, line.c_str());
    }
    fflush(stdout);
}
extern "C" int rt_gpu_bo_map(void*, size_t, int) { return -1; }
extern "C" int rt_gpu_bo_available(void) { return 0; }
extern "C" int rt_gpu_bo_find(unsigned long long, unsigned long long, unsigned long long*) { return -1; }
extern "C" unsigned long long rt_ww_faults(void) { return 0; }
