// Windows build: the few platform helpers the shared code calls by their Linux-port names (runtime/linux/plat_posix.h).
#pragma once
#ifdef _WIN32
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
int rt_posix_readable(unsigned long long addr, unsigned long long n);   // 1 = [addr, addr + n) is committed and readable
void rt_sys_line(char* out, size_t n);
void rt_cpu_line(char* out, size_t n);
void rt_threads_dump(int bt_tid);
int rt_gpu_bo_map(void* addr, size_t size, int prot);
int rt_gpu_bo_available(void);
int rt_gpu_bo_find(unsigned long long addr, unsigned long long size, unsigned long long* block_size);
unsigned long long rt_ww_faults(void);
#ifdef __cplusplus
}
#endif
#endif
