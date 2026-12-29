// What the game keeps on disk about its shaders, made for slow disks and little memory (2026-12-29: a player's hard disk, 16 GB PC:
// 200 s of freezes in 25 minutes, all of them reading; 21000 small files, and every program of every old session built again at
// each start = 10 GB of RAM).
#pragma once
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The drawing thread is building a shader: background work leaves it the disk.
extern _Atomic int vk_draw_waits;
void vk_bg_yield(void);   // (background threads, before each read or build)

// Reads from a file by position, each thread through a handle of its own (on Windows two reads through one handle wait for each other).
enum { DISK_PREP, DISK_CODE, DISK_FILES };
bool disk_read_at(int which, uint64_t off, void *d, size_t n);
void disk_forget(int which);   // (tests, one thread left) the file was replaced

// Shader code by content hash: cache/code.pack, one record after another (CodeRec, then the data); cache/code.idx says where they are
// and is made again when missing or short. kind 0: the code, 1: its compiler constants, 2: SPIR-V that spvgen does not make.
// (Older versions: cache/code/<hash>.bin|.c1, cache/spirv/<hash>.spv.)
bool code_pack_has(uint64_t hash, int kind, uint64_t size);
bool code_pack_read(uint64_t hash, int kind, void *d, uint64_t size);
void *code_pack_get(uint64_t hash, int kind, size_t *size);   // malloc'd; NULL: not there
void code_pack_add(uint64_t hash, int kind, const void *d, uint64_t size);

// Shaders this PC has built before (cache/spirv.keys), so that the driver's own cache should know, and where their SPIR-V comes from.
// Older versions kept all of it, a file each. spvgen makes most of it again byte for byte in ~1 ms, which costs less than reading; not
// what glslang made before spvgen could (2026-12-26): another SPIR-V there and the driver would compile those shaders again.
enum { SPV_NEW, SPV_OLD_FILE, SPV_AGAIN, SPV_KEPT };   // never built / a file, not compared yet / spvgen makes the same again / kept in code.pack
int spirv_known(uint64_t key);
void spirv_note(uint64_t key, int how);

// Which programs the game used and when (cache/used.bin): the last session, counted from 1; 0: never on this PC.
uint32_t used_last(uint64_t ckey, uint32_t *order);   // order: its place in that session
void used_note(uint64_t ckey);   // (once per program and session)
uint32_t used_session(void);     // this session's number

// Reads the shader files once, in order, when there is memory for them: the system then has them ready. (A hard disk reads the 1 GB of
// prepared shaders in 12 s that way, and takes 13 ms for each of thousands of entries otherwise.)
void disk_readahead(void);
void disk_readahead_wait(void);   // background builds: until that is done (20 s at most)
