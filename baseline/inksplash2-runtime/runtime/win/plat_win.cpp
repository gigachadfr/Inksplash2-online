// Windows build: platform helpers named like the Linux port's (runtime/linux/plat_posix.cpp), for the shared code.
#include "plat_win.h"
#include <windows.h>
#include <psapi.h>
#include <stdio.h>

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

extern "C" void rt_sys_line(char* out, size_t n) {
    PROCESS_MEMORY_COUNTERS pmc{};
    pmc.cb = sizeof pmc;
    GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc);
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof ms;
    GlobalMemoryStatusEx(&ms);
    snprintf(out, n, "game RSS %llu MB | RAM available %llu MB", (unsigned long long)pmc.WorkingSetSize >> 20,
             (unsigned long long)ms.ullAvailPhys >> 20);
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

extern "C" void rt_threads_dump(int) {}
extern "C" int rt_gpu_bo_map(void*, size_t, int) { return -1; }
extern "C" int rt_gpu_bo_available(void) { return 0; }
extern "C" int rt_gpu_bo_find(unsigned long long, unsigned long long, unsigned long long*) { return -1; }
extern "C" unsigned long long rt_ww_faults(void) { return 0; }
