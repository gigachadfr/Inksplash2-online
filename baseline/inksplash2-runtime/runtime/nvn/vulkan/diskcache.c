// See diskcache.h.
#include "diskcache.h"

#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "../shim/las.h"

_Atomic int vk_draw_waits;
void vk_bg_yield(void) { while (atomic_load(&vk_draw_waits) > 0) SDL_Delay(2); }

static bool f_goto(FILE *f, uint64_t o) {
#ifdef _WIN32
    return _fseeki64(f, (long long)o, SEEK_SET) == 0;
#else
    return fseeko(f, (off_t)o, SEEK_SET) == 0;
#endif
}
static uint64_t f_size(FILE *f) {
#ifdef _WIN32
    _fseeki64(f, 0, SEEK_END);
    return (uint64_t)_ftelli64(f);
#else
    fseeko(f, 0, SEEK_END);
    return (uint64_t)ftello(f);
#endif
}

static const char *const disk_name[DISK_FILES] = {"cache/prepared.bin", "cache/code.pack"};
static _Atomic uint32_t disk_gen[DISK_FILES];
bool disk_read_at(int which, uint64_t off, void *d, size_t n) {
    static _Thread_local FILE *f[DISK_FILES];
    static _Thread_local uint32_t gen[DISK_FILES];
    uint32_t g = atomic_load(&disk_gen[which]);
    if (f[which] && gen[which] != g) { fclose(f[which]); f[which] = NULL; }
    if (!f[which]) { f[which] = fopen(disk_name[which], "rb"); gen[which] = g; }
    return f[which] && f_goto(f[which], off) && fread(d, 1, n, f[which]) == n;
}
void disk_forget(int which) { atomic_fetch_add(&disk_gen[which], 1); }

// ---- a table of 64-bit keys (open addressing; 0 is free)
typedef struct { uint64_t key, off; uint32_t size, extra; } Slot;
typedef struct { Slot *t; uint32_t cap, n; } Tab;
static Slot *tab_slot(Tab *b, uint64_t key) {
    if (!b->cap) return NULL;
    uint32_t i = (uint32_t)(key ^ (key >> 29)) & (b->cap - 1);
    while (b->t[i].key && b->t[i].key != key) i = (i + 1) & (b->cap - 1);
    return &b->t[i];
}
static Slot *tab_find(Tab *b, uint64_t key) { Slot *s = tab_slot(b, key); return s && s->key ? s : NULL; }
static Slot *tab_put(Tab *b, uint64_t key) {   // the slot of key, made when it is new
    if (b->n * 2 >= b->cap) {
        Tab o = *b;
        b->cap = o.cap ? o.cap * 2 : 4096;
        b->t = calloc(b->cap, sizeof *b->t);
        for (uint32_t i = 0; i < o.cap; i++) if (o.t[i].key) *tab_slot(b, o.t[i].key) = o.t[i];
        free(o.t);
    }
    Slot *s = tab_slot(b, key);
    if (!s->key) { s->key = key; b->n++; }
    return s;
}

// ---- code.pack
typedef struct { uint32_t magic, kind; uint64_t hash; uint32_t size, pad; } CodeRec;       // in the pack, before the data
typedef struct { uint64_t hash, off; uint32_t size, kind; } CodeIdx;                        // off: of the data
enum { CODE_MAGIC = 0x44435349u };   // "ISCD"
static pthread_mutex_t code_mu = PTHREAD_MUTEX_INITIALIZER;
static Tab code_tab;
static FILE *code_out, *code_idx;
static uint64_t code_end;
static bool code_ok;
static uint64_t code_key(uint64_t hash, int kind) { uint64_t k = hash ^ (uint64_t)kind * 0xc1c1c1c1c1c1c1c1ull; return k ? k : 1; }
static void code_open(void) {   // (code_mu held)
    static bool done;
    if (done) return;
    done = true;
    mkdir("cache", 0755);
    code_out = fopen("cache/code.pack", "ab");
    if (!code_out) return;
    uint64_t total = f_size(code_out), at = 0;
    FILE *in = fopen("cache/code.idx", "rb");
    uint32_t n = 0;
    if (in) {
        CodeIdx r;
        while (fread(&r, sizeof r, 1, in) == 1) {
            if (r.off != at + sizeof(CodeRec) || r.off + r.size > total) break;   // (another file's index, or one cut short)
            Slot *s = tab_put(&code_tab, code_key(r.hash, (int)r.kind));
            s->off = r.off; s->size = r.size;
            at = r.off + r.size;
            n++;
        }
        fclose(in);
    }
    // records after the last one known: an import, or a session that ended between the two files
    uint32_t more = 0;
    code_idx = fopen("cache/code.idx", n ? "r+b" : "wb");
    if (code_idx) f_goto(code_idx, (uint64_t)n * sizeof(CodeIdx));
    if (at < total && (in = fopen("cache/code.pack", "rb"))) {
        setvbuf(in, NULL, _IOFBF, 1 << 20);
        CodeRec r;
        while (at + sizeof r <= total && f_goto(in, at) && fread(&r, sizeof r, 1, in) == 1 && r.magic == CODE_MAGIC && at + sizeof r + r.size <= total) {
            CodeIdx x = {r.hash, at + sizeof r, r.size, r.kind};
            Slot *s = tab_put(&code_tab, code_key(r.hash, (int)r.kind));
            s->off = x.off; s->size = x.size;
            if (code_idx) fwrite(&x, sizeof x, 1, code_idx);
            at = x.off + x.size;
            more++;
        }
        fclose(in);
    }
    if (code_idx) fflush(code_idx);
    code_end = at;
    code_ok = at == total;
    if (!code_ok) {   // (a record cut short by a power cut: what follows it could not be found again)
        fclose(code_out);
        code_out = fopen("cache/code.pack", "r+b");
        code_ok = code_out && f_goto(code_out, at);
    }
    if (n + more) LOG("[precompile] cache/code.pack: %u shader codes, %.0f MB%s\n", code_tab.n, (double)code_end / 1048576.0, more ? " (index completed)" : "");
}
static bool code_find(uint64_t hash, int kind, uint64_t *size, uint64_t *off) {
    pthread_mutex_lock(&code_mu);
    code_open();
    Slot *s = tab_find(&code_tab, code_key(hash, kind));
    if (s) { *size = s->size; *off = s->off; }
    pthread_mutex_unlock(&code_mu);
    return s != NULL;
}
bool code_pack_has(uint64_t hash, int kind, uint64_t size) { uint64_t n, off; return code_find(hash, kind, &n, &off) && n == size; }
bool code_pack_read(uint64_t hash, int kind, void *d, uint64_t size) {
    uint64_t n, off;
    return code_find(hash, kind, &n, &off) && n == size && disk_read_at(DISK_CODE, off, d, (size_t)size);
}
void *code_pack_get(uint64_t hash, int kind, size_t *size) {
    uint64_t n, off;
    void *d = code_find(hash, kind, &n, &off) && n ? malloc((size_t)n) : NULL;
    if (d && !disk_read_at(DISK_CODE, off, d, (size_t)n)) { free(d); d = NULL; }
    if (d) *size = (size_t)n;
    return d;
}
void code_pack_add(uint64_t hash, int kind, const void *d, uint64_t size) {
    pthread_mutex_lock(&code_mu);
    code_open();
    Slot *s = tab_find(&code_tab, code_key(hash, kind));
    if (code_ok && code_idx && !(s && s->size == size) && size < 1u << 30) {
        CodeRec r = {CODE_MAGIC, (uint32_t)kind, hash, (uint32_t)size, 0};
        CodeIdx x = {hash, code_end + sizeof r, (uint32_t)size, (uint32_t)kind};
        if (fwrite(&r, sizeof r, 1, code_out) == 1 && fwrite(d, 1, (size_t)size, code_out) == size && fflush(code_out) == 0) {
            fwrite(&x, sizeof x, 1, code_idx);
            fflush(code_idx);
            s = tab_put(&code_tab, code_key(hash, kind));
            s->off = x.off; s->size = x.size;
            code_end = x.off + x.size;
        } else code_ok = false;   // (disk full: nothing more this session; the next one goes on after the last whole record)
    }
    pthread_mutex_unlock(&code_mu);
}

// ---- spirv.keys: {key, SPV_...}, the last record of a key counts
static pthread_mutex_t spv_mu = PTHREAD_MUTEX_INITIALIZER;
static Tab spv_tab;   // extra: SPV_...
static FILE *spv_out;
static void spv_open(void) {   // (spv_mu held)
    static bool done;
    if (done) return;
    done = true;
    mkdir("cache", 0755);
    FILE *f = fopen("cache/spirv.keys", "rb");
    bool first = !f;
    uint64_t k[512][2];
    size_t n;
    if (f) {
        while ((n = fread(k, 16, 512, f)) > 0) for (size_t i = 0; i < n; i++) if (k[i][0] && k[i][1] <= SPV_KEPT) tab_put(&spv_tab, k[i][0])->extra = (uint32_t)k[i][1];
        fclose(f);
    }
    spv_out = fopen("cache/spirv.keys", "ab");
    DIR *d = first ? opendir("cache/spirv") : NULL;   // (an older version's files)
    if (d) {
        for (struct dirent *e; (e = readdir(d));) {
            unsigned long long v = 0;
            int used = 0;
            if (sscanf(e->d_name, "%16llx%n", &v, &used) != 1 || used != 16 || strcmp(e->d_name + 16, ".spv") || !v) continue;
            tab_put(&spv_tab, v)->extra = SPV_OLD_FILE;
            if (spv_out) fwrite((uint64_t[2]){v, SPV_OLD_FILE}, 16, 1, spv_out);
        }
        closedir(d);
        if (spv_out) fflush(spv_out);
        LOG("[shader] %u shaders of an older version's cache/spirv\n", spv_tab.n);
    }
}
int spirv_known(uint64_t key) {
    pthread_mutex_lock(&spv_mu);
    spv_open();
    Slot *s = tab_find(&spv_tab, key ? key : 1);
    int r = s ? (int)s->extra : SPV_NEW;
    pthread_mutex_unlock(&spv_mu);
    return r;
}
void spirv_note(uint64_t key, int how) {
    if (!key) key = 1;
    pthread_mutex_lock(&spv_mu);
    spv_open();
    Slot *s = tab_put(&spv_tab, key);
    if (s->extra != (uint32_t)how) {
        s->extra = (uint32_t)how;
        if (spv_out) { fwrite((uint64_t[2]){key, (uint64_t)how}, 16, 1, spv_out); fflush(spv_out); }
    }
    pthread_mutex_unlock(&spv_mu);
}

// ---- used.bin: {program, session} each time a session uses a program for the first time
typedef struct { uint64_t ckey, session; } UsedRec;
static pthread_mutex_t used_mu = PTHREAD_MUTEX_INITIALIZER;
static Tab used_tab;   // size: the last session, off: its place there, extra: noted in this one
static FILE *used_out;
static uint32_t used_now;
static void used_open(void) {   // (used_mu held)
    static bool done;
    if (done) return;
    done = true;
    mkdir("cache", 0755);
    uint32_t n = 0, last = 0;
    FILE *f = fopen("cache/used.bin", "rb");
    if (f) {
        UsedRec r[256];
        size_t k;
        while ((k = fread(r, sizeof r[0], 256, f)) > 0)
            for (size_t i = 0; i < k; i++) {
                if (!r[i].ckey || r[i].session > 1u << 30) continue;
                Slot *s = tab_put(&used_tab, r[i].ckey);
                if (r[i].session >= s->size) { s->size = (uint32_t)r[i].session; s->off = n; }
                if (s->size > last) last = s->size;
                n++;
            }
        fclose(f);
    }
    used_now = last + 1;
    if (n > 100000 && n > used_tab.n * 4) {   // (mostly older sessions: only the last use of each program counts)
        f = fopen("cache/used.tmp", "wb");
        bool ok = f != NULL;
        for (uint32_t i = 0; ok && i < used_tab.cap; i++)
            if (used_tab.t[i].key) { UsedRec r = {used_tab.t[i].key, used_tab.t[i].size}; ok = fwrite(&r, sizeof r, 1, f) == 1; }
        if (f) ok = fclose(f) == 0 && ok;
        if (ok) { remove("cache/used.bin"); rename("cache/used.tmp", "cache/used.bin"); }
        else remove("cache/used.tmp");
    }
    used_out = fopen("cache/used.bin", "ab");
}
uint32_t used_last(uint64_t ckey, uint32_t *order) {
    pthread_mutex_lock(&used_mu);
    used_open();
    Slot *s = tab_find(&used_tab, ckey);
    uint32_t r = s ? s->size : 0;
    *order = s ? (uint32_t)s->off : 0;
    pthread_mutex_unlock(&used_mu);
    return r;
}
uint32_t used_session(void) {
    pthread_mutex_lock(&used_mu);
    used_open();
    uint32_t n = used_now;
    pthread_mutex_unlock(&used_mu);
    return n;
}
void used_note(uint64_t ckey) {
    if (!ckey) return;
    pthread_mutex_lock(&used_mu);
    used_open();
    Slot *s = tab_put(&used_tab, ckey);
    if (!s->extra) {
        s->extra = 1;
        s->size = used_now;
        UsedRec r = {ckey, used_now};
        if (used_out) { fwrite(&r, sizeof r, 1, used_out); fflush(used_out); }
    }
    pthread_mutex_unlock(&used_mu);
}

// ---- read ahead
#ifdef _WIN32
__declspec(dllimport) void *__stdcall GetCurrentThread(void);
__declspec(dllimport) int __stdcall SetThreadPriority(void *thread, int priority);
#endif
// Files of older versions that ten sessions had no use for: code/ (what the game used since is in code.pack) and the SPIR-V nobody asked for.
static void tidy(void) {
    if (used_session() <= 10) return;
    int n = 0;
    static const char *const dir[2] = {"cache/code", "cache/spirv"};
    for (int i = 0; i < 2; i++) {
        DIR *d = opendir(dir[i]);
        if (!d) continue;
        for (struct dirent *e; (e = readdir(d));) {
            unsigned long long v = 0;
            int used = 0;
            if (sscanf(e->d_name, "%16llx%n", &v, &used) != 1 || used != 16 || (strcmp(e->d_name + 16, ".spv") && strcmp(e->d_name + 16, ".bin") && strcmp(e->d_name + 16, ".c1"))) continue;
            if (i && spirv_known(v) != SPV_OLD_FILE) continue;
            char path[300];
            snprintf(path, sizeof path, "%s/%s", dir[i], e->d_name);
            vk_bg_yield();
            if (remove(path)) continue;
            if (i) spirv_note(v, SPV_NEW);
            n++;
            SDL_Delay(5);
        }
        closedir(d);
    }
    if (n) LOG("[precompile] %d unused files of older versions removed from the cache\n", n);
}
static _Atomic int ahead_done = 1;
static void *readahead(void *arg) {
    (void)arg;
#ifndef _WIN32
    { extern int pthread_setname_np(pthread_t, const char *); pthread_setname_np(pthread_self(), "vk-readahead"); }
#endif
    SetThreadPriority(GetCurrentThread(), -2);
    extern unsigned long long rt_ram_available(void);
    enum { PIECE = 4 << 20 };
    uint8_t *b = malloc(PIECE);
    for (int i = DISK_FILES; b && i-- > 0;) {   // (the code first: every program needs it)
        FILE *f = fopen(disk_name[i], "rb");
        if (!f) continue;
        uint64_t n = f_size(f), t0 = SDL_GetTicksNS();
        if (n && n + (4ull << 30) < rt_ram_available()) {
            f_goto(f, 0);
            while (fread(b, 1, PIECE, f) == PIECE) vk_bg_yield();
            LOG("[precompile] %s read ahead: %.0f MB in %.1f s\n", disk_name[i], (double)n / 1048576.0, (double)(SDL_GetTicksNS() - t0) / 1e9);
        }
        fclose(f);
    }
    atomic_store(&ahead_done, 1);
    free(b);
    tidy();
    return NULL;
}
void disk_readahead(void) {
    pthread_t t;
    if (getenv("INKSPLASH_NO_READAHEAD")) return;
    atomic_store(&ahead_done, 0);
    if (pthread_create(&t, NULL, readahead, NULL) == 0) pthread_detach(t);
    else atomic_store(&ahead_done, 1);
}
void disk_readahead_wait(void) {
    uint64_t t0 = SDL_GetTicksNS();
    while (!atomic_load(&ahead_done) && SDL_GetTicksNS() - t0 < 20000000000ull) SDL_Delay(5);
}
