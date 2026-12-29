// The file of prepared shaders (see prep.h): cache/prepared.bin = the entries' data one after another, cache/prepared.idx = where they are.
// Both only grow, data first, so a preparation stopped at any moment (power cut, closed by the launcher) loses at most
// the entry being written; each entry's data has a checksum, looked at when it is read.
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "../shim/las.h"
#include "diskcache.h"
#include "prep.h"

#define BIN "cache/prepared.bin"
#define IDX "cache/prepared.idx"
typedef struct {
    char magic[8];       // "ISPREP5"
    uint8_t uuid[16];    // VkPhysicalDeviceProperties.pipelineCacheUUID: changes with the driver version and the card
    uint32_t vendor, device, driver, pad;
    uint64_t form;
    uint64_t id;         // the same in both files: they were started together
} PrepHead;
typedef struct { uint64_t key, off; uint32_t size, sum; } PrepRec;

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static FILE *fbin, *fidx;
static bool writing;
static uint64_t bin_end;
static PrepRec *tab;            // open addressing by key
static uint32_t tab_cap, tab_n;
static uint64_t tab_bytes;
static uint32_t stored;         // entries with data written by this process
static _Atomic bool full;

static int64_t fsize(FILE *f) {
#ifdef _WIN32
    _fseeki64(f, 0, SEEK_END);
    return _ftelli64(f);
#else
    fseeko(f, 0, SEEK_END);
    return (int64_t)ftello(f);
#endif
}
static bool fgoto(FILE *f, uint64_t o) {
#ifdef _WIN32
    return _fseeki64(f, (long long)o, SEEK_SET) == 0;
#else
    return fseeko(f, (off_t)o, SEEK_SET) == 0;
#endif
}
static uint32_t sum32(const uint8_t *p, size_t n) {
    uint64_t h = 0x9E3779B97F4A7C15ull ^ n;
    for (; n >= 8; n -= 8, p += 8) { uint64_t w; memcpy(&w, p, 8); h = (h ^ w) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
    for (; n; n--, p++) h = (h ^ *p) * 0x100000001B3ull;
    return (uint32_t)(h ^ (h >> 32));
}
static PrepRec *slot(uint64_t key) {   // (mu held) the record of key, or the free place for it
    uint32_t i = (uint32_t)(key ^ (key >> 29)) & (tab_cap - 1);
    while (tab[i].key && tab[i].key != key) i = (i + 1) & (tab_cap - 1);
    return &tab[i];
}
static void put(PrepRec r) {   // (mu held)
    if (!r.key) return;
    if (tab_n * 2 >= tab_cap) {
        PrepRec *old = tab;
        uint32_t n = tab_cap;
        tab_cap = n ? n * 2 : 65536;
        tab = calloc(tab_cap, sizeof *tab);
        for (uint32_t i = 0; i < n; i++) if (old[i].key) *slot(old[i].key) = old[i];
        free(old);
    }
    PrepRec *s = slot(r.key);
    if (!s->key) tab_n++;
    else tab_bytes -= s->size;
    tab_bytes += r.size;
    *s = r;
}
static void head_now(PrepHead *h, uint64_t form) {
    memset(h, 0, sizeof *h);
    memcpy(h->magic, "ISPREP5", 8);
    memcpy(h->uuid, g_vk.props.pipelineCacheUUID, 16);
    h->vendor = g_vk.props.vendorID;
    h->device = g_vk.props.deviceID;
    h->driver = g_vk.props.driverVersion;
    h->form = form;
}

bool vk_prep_open(uint64_t form, bool write) {
    if (fbin) return true;
    PrepHead want, a, b;
    head_now(&want, form);
    if (write) { remove(BIN ".new"); remove(IDX ".new"); }   // (a cleaning cut short)
    const char *why = NULL;
    fbin = fopen(BIN, write ? "r+b" : "rb");
    fidx = fopen(IDX, write ? "r+b" : "rb");
    if (!fbin || !fidx) why = "none yet";
    else if (fread(&a, sizeof a, 1, fbin) != 1 || fread(&b, sizeof b, 1, fidx) != 1 || memcmp(&a, &b, sizeof a)) why = "the two files do not belong together";
    else {
        uint64_t id = a.id;
        a.id = 0;
        if (memcmp(&a, &want, sizeof a)) why = a.form != want.form && !memcmp(a.uuid, want.uuid, 16) ? "made by another version of the game" : "made for another driver or graphics card";
        a.id = id;
    }
    if (why) {
        if (fbin) fclose(fbin);
        if (fidx) fclose(fidx);
        fbin = fidx = NULL;
        LOG("[prep] prepared shaders: %s%s\n", why, write ? ", starting a new file" : "");
        if (!write) return false;
        mkdir("cache", 0755);
        want.id = SDL_GetTicksNS() ^ (uint64_t)(uintptr_t)&want ^ ((uint64_t)want.driver << 32) ^ 1;
        remove(IDX);   // (the index first: without it the data file is nothing)
        fbin = fopen(BIN, "w+b");
        fidx = fopen(IDX, "w+b");
        if (!fbin || !fidx || fwrite(&want, sizeof want, 1, fbin) != 1 || fwrite(&want, sizeof want, 1, fidx) != 1 || fflush(fbin) || fflush(fidx)) {
            LOG("[prep] cannot write %s\n", BIN);
            if (fbin) fclose(fbin);
            if (fidx) fclose(fidx);
            fbin = fidx = NULL;
            return false;
        }
    }
    writing = write;
    pthread_mutex_lock(&mu);
    bin_end = (uint64_t)fsize(fbin);
    uint64_t n = ((uint64_t)fsize(fidx) - sizeof(PrepHead)) / sizeof(PrepRec);
    fgoto(fidx, sizeof(PrepHead));
    PrepRec *r = malloc((size_t)(n + 1) * sizeof *r);
    n = r ? fread(r, sizeof *r, (size_t)n, fidx) : 0;
    put((PrepRec){.key = 1});   // (the table exists even when the file is empty)
    tab_n = 0;
    memset(tab, 0, tab_cap * sizeof *tab);
    for (uint64_t i = 0; i < n; i++) if (r[i].off + r[i].size <= bin_end) put(r[i]);
    free(r);
    if (write) fgoto(fidx, sizeof(PrepHead) + n * sizeof(PrepRec));   // (over a record cut short)
    pthread_mutex_unlock(&mu);
    LOG("[prep] prepared shaders: %u entries, %.0f MB\n", tab_n, tab_bytes / 1048576.0);
    return true;
}
bool vk_prep_on(void) { return fbin != NULL; }
bool vk_prep_writing(void) { return writing; }
_Thread_local uint64_t vk_prep_seen[32];
_Thread_local int vk_prep_nseen, vk_prep_made;
static void seen(uint64_t key) {
    if (!writing) return;
    for (int i = 0; i < vk_prep_nseen; i++) if (vk_prep_seen[i] == key) return;
    if (vk_prep_nseen < 32) vk_prep_seen[vk_prep_nseen++] = key;
}
bool vk_prep_has(uint64_t key) {
    if (!fbin) return false;
    seen(key);
    pthread_mutex_lock(&mu);
    bool r = slot(key)->key == key;
    pthread_mutex_unlock(&mu);
    return r;
}
// NVIDIA's driver can put a compression dictionary (2 MB, "_NVDICT_") into every cache it hands out. 2026-12-28, driver 616.56 on Windows:
// in all of them, always the same one, 24 GB for the whole file on a player's hard disk. So a dictionary is kept once, as an entry of
// its own (REF_KEY + i: the first whole cache that had it), and a cache that shares >= 64 KB with it is stored as "that part, and the rest".
typedef struct { uint32_t magic, total; uint32_t ref, at, roff, len; } Packed;   // the entry's bytes [at, at + len) = ref's [roff, roff + len)
enum { PACK_MAGIC = 0x44505349u, NREF = 64 };   // "ISPD" (a cache starts with the length of its header, 32)
#define REF_KEY 0x4943545f5f444e56ull
#define PACKED_KEY 0x49435450414b4544ull        // mark: vk_prep_clean has packed this file
typedef struct { uint8_t *d; uint32_t n, mark; } Ref;
static Ref refs[NREF];
static pthread_mutex_t ref_mu = PTHREAD_MUTEX_INITIALIZER;
static bool dictionary_at(const uint8_t *d, size_t n, uint32_t *at) {
    if (n < 1u << 20) return false;
    for (const uint8_t *p = d, *end = d + n - 8; (p = memchr(p, '_', (size_t)(end - p))); p++) if (!memcmp(p, "_NVDICT_", 8)) { *at = (uint32_t)(p - d); return true; }
    return false;
}
static uint8_t *entry_read(FILE *f, const PrepRec *r) {   // an entry's data as stored (malloc); NULL: none, or damaged. f NULL: by position, any thread
    uint8_t *d = r->size ? malloc(r->size) : NULL;
    if (d && (f ? fgoto(f, r->off) && fread(d, 1, r->size, f) == r->size : disk_read_at(DISK_PREP, r->off, d, r->size)) && sum32(d, r->size) == r->sum) return d;
    free(d);
    return NULL;
}
static bool rec_of(uint64_t key, PrepRec *r) {
    pthread_mutex_lock(&mu);
    *r = *slot(key);
    pthread_mutex_unlock(&mu);
    return r->key == key;
}
static const Ref *ref_get(FILE *f, uint32_t i) {   // (ref_mu held) NULL: no such dictionary, or it cannot be read. Never changes once it is there
    if (i >= NREF) return NULL;
    PrepRec r;
    if (!refs[i].d && rec_of(REF_KEY + i, &r)) {
        if (f) pthread_mutex_lock(&mu);   // (the preparation's own handle, also written to)
        refs[i].d = entry_read(f, &r);
        if (f) pthread_mutex_unlock(&mu);
        refs[i].n = r.size;
        if (refs[i].d && !dictionary_at(refs[i].d, r.size, &refs[i].mark)) refs[i].mark = 0;
    }
    return refs[i].d ? &refs[i] : NULL;
}
static uint8_t *unpack(FILE *f, uint8_t *d, size_t *n) {   // the entry as the driver made it (d is freed when that is another block); NULL: its dictionary is missing
    Packed h;
    if (!d || *n < sizeof h || memcmp(d, &(uint32_t){PACK_MAGIC}, 4)) return d;
    memcpy(&h, d, sizeof h);
    pthread_mutex_lock(&ref_mu);
    const Ref *r = ref_get(f, h.ref);
    pthread_mutex_unlock(&ref_mu);
    uint8_t *o = NULL;
    if (r && (uint64_t)h.roff + h.len <= r->n && (uint64_t)h.at + h.len <= h.total && h.total - h.len == *n - sizeof h && (o = malloc(h.total))) {
        memcpy(o, d + sizeof h, h.at);
        memcpy(o + h.at, r->d + h.roff, h.len);
        memcpy(o + h.at + h.len, d + sizeof h + h.at, h.total - h.at - h.len);
        *n = h.total;
    }
    free(d);
    return o;
}
VkPipelineCache vk_prep_cache(uint64_t key) {
    if (!fbin) return VK_NULL_HANDLE;
    VkPipelineCacheCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    void *d = NULL;
    if (!writing) {
        PrepRec r;
        if (!rec_of(key, &r) || !r.size) return VK_NULL_HANDLE;
        extern _Thread_local int vk_compile_bg;
        if (vk_compile_bg) vk_bg_yield();
        size_t n = r.size;
        d = unpack(NULL, entry_read(NULL, &r), &n);
        if (!d) {
            static _Atomic int told;
            if (atomic_fetch_add(&told, 1) < 3) LOG("[prep] a damaged entry (%016llx) is left aside\n", (unsigned long long)key);
            return VK_NULL_HANDLE;
        }
        ci.pInitialData = d;
        ci.initialDataSize = n;
    } else seen(key);
    VkPipelineCache c = VK_NULL_HANDLE;
    if (vkCreatePipelineCache(g_vk.dev, &ci, NULL, &c) != VK_SUCCESS) c = VK_NULL_HANDLE;
    free(d);
    return c;
}
static bool append(uint64_t key, const void *d, size_t n) {   // false: could not be written
    pthread_mutex_lock(&mu);
    PrepRec r = {.key = key, .off = bin_end, .size = (uint32_t)n, .sum = n ? sum32(d, n) : 0};
    bool ok = !n || (fgoto(fbin, bin_end) && fwrite(d, 1, n, fbin) == n && fflush(fbin) == 0);
    if (ok) {
        bin_end += n;
        ok = fwrite(&r, sizeof r, 1, fidx) == 1 && fflush(fidx) == 0;
    }
    if (ok) { put(r); stored += n != 0; }
    pthread_mutex_unlock(&mu);
    return ok;
}
static uint32_t same_fwd(const uint8_t *a, const uint8_t *b, uint32_t n) {
    uint32_t i = 0;
    while (i + 8 <= n && !memcmp(a + i, b + i, 8)) i += 8;
    while (i < n && a[i] == b[i]) i++;
    return i;
}
static uint32_t same_back(const uint8_t *a, const uint8_t *b, uint32_t n) {   // (the bytes before a and b)
    uint32_t i = 0;
    while (i + 8 <= n && !memcmp(a - i - 8, b - i - 8, 8)) i += 8;
    while (i < n && a[-(ptrdiff_t)i - 1] == b[-(ptrdiff_t)i - 1]) i++;
    return i;
}
static int prep_raw(void) {   // (tests) INKSPLASH_PREP_RAW=1: whole entries, as before 2026-12-29; 1 or 2: no new process when a dictionary shows
    static int raw = -1;
    if (raw < 0) raw = getenv("INKSPLASH_PREP_RAW") ? atoi(getenv("INKSPLASH_PREP_RAW")) : 0;
    return raw;
}
static bool append_packed(uint64_t key, const uint8_t *d, size_t n) {   // a whole cache, its dictionary taken out
    uint32_t m;
    if (prep_raw() == 1 || !dictionary_at(d, n, &m)) return append(key, d, n);
    pthread_mutex_lock(&ref_mu);
    Packed h = {PACK_MAGIC, (uint32_t)n, 0, 0, 0, 0};
    bool ok = true;
    uint32_t i = 0;
    PrepRec have;
    for (; i < NREF && rec_of(REF_KEY + i, &have); i++) {
        const Ref *r = ref_get(fbin, i);
        if (!r) continue;   // (damaged: its place stays taken, entries name it)
        uint32_t back = same_back(d + m, r->d + r->mark, m < r->mark ? m : r->mark);
        uint32_t fwd = same_fwd(d + m, r->d + r->mark, (uint32_t)n - m < r->n - r->mark ? (uint32_t)n - m : r->n - r->mark);
        if (back + fwd > h.len) { h.ref = i; h.at = m - back; h.roff = r->mark - back; h.len = back + fwd; }
    }
    if (h.len < 1u << 20 && i < NREF) {   // another dictionary (or most of it): kept too
        ok = append(REF_KEY + i, d, n);
        if (ok && ref_get(fbin, i)) { h.ref = i; h.at = h.roff = 0; h.len = (uint32_t)n; }
    }
    if (ok && h.len >= 1u << 16) {
        size_t k = sizeof h + n - h.len;
        uint8_t *o = malloc(k);
        if (o) {
            memcpy(o, &h, sizeof h);
            memcpy(o + sizeof h, d, h.at);
            memcpy(o + sizeof h + h.at, d + h.at + h.len, n - h.at - h.len);
        }
        ok = o && append(key, o, k);
        free(o);
    } else if (ok) ok = append(key, d, n);
    pthread_mutex_unlock(&ref_mu);
    return ok;
}
static void add(uint64_t key, const void *d, size_t n) {
    seen(key);
    if (n) vk_prep_made++;
    if (!append_packed(key, d, n)) {   // (disk full: nothing more can be prepared; what is there stays valid)
        LOG("[prep] writing %s failed\n", BIN);
        printf("@@PREP error write\n");
        fflush(stdout);
        _exit(3);
    }
}
// The dictionary above, when the driver makes it itself: once a process has compiled some 35 MB of shaders, it is in every cache from then
// on. A driver that has another one already (the game's own, after its first compiled shader) refuses those entries: 2026-12-26, a third
// of the file was compiled again in the game. So the preparation goes on in a new process (vk_prep_full) as soon as one shows, and no
// entry holds any; unless the driver has one from the start, the same in every process (2026-12-28: all its entries were taken).
bool vk_prep_full(void) { return atomic_load(&full); }
void vk_prep_store(uint64_t key, VkPipelineCache c) {
    if (!writing || !c) return;
    size_t n = 0;
    if (vkGetPipelineCacheData(g_vk.dev, c, &n, NULL) != VK_SUCCESS || n <= 32 || n > 0x7fffffff) return;   // (32: the header alone)
    uint8_t *d = malloc(n);
    if (d && vkGetPipelineCacheData(g_vk.dev, c, &n, d) == VK_SUCCESS) {
        static _Atomic uint64_t first;   // the dictionary this process started with
        uint32_t m;
        uint64_t id = dictionary_at(d, n, &m) ? sum32(d + m, n - m < 4096 ? n - m : 4096) | 1ull << 32 : 0;
        if (id && stored <= 200) atomic_store(&first, id);   // (200: a driver whose dictionaries always change must not start over for ever)
        if (id && id != atomic_load(&first) && !prep_raw()) atomic_store(&full, true);
        else add(key, d, n);
    }
    free(d);
}
// Preparation, several threads: true = this thread builds that entry; false = it exists, or another thread is on it (vk_prep_wait).
static uint64_t claims[64];
bool vk_prep_claim(uint64_t key) {
    if (!key || vk_prep_has(key)) return false;
    bool mine = true;
    int spare = -1;
    pthread_mutex_lock(&mu);
    for (int i = 0; i < 64; i++) { if (claims[i] == key) mine = false; else if (!claims[i]) spare = i; }
    if (mine && spare >= 0) claims[spare] = key;
    pthread_mutex_unlock(&mu);
    return mine;
}
void vk_prep_release(uint64_t key) {
    pthread_mutex_lock(&mu);
    for (int i = 0; i < 64; i++) if (claims[i] == key) claims[i] = 0;
    pthread_mutex_unlock(&mu);
}
bool vk_prep_wait(uint64_t key) {   // the entry another thread is building: true once it is there
    for (;;) {
        if (vk_prep_has(key)) return true;
        bool on = false;
        pthread_mutex_lock(&mu);
        for (int i = 0; i < 64; i++) on |= claims[i] == key;
        pthread_mutex_unlock(&mu);
        if (!on) return vk_prep_has(key);
        SDL_Delay(5);
    }
}
void vk_prep_mark(uint64_t key) { if (writing && !vk_prep_has(key)) add(key, NULL, 0); }
void vk_prep_list(uint64_t key, const uint64_t *keys, int n) { if (writing && n > 0) add(key, keys, (size_t)n * 8); }
int vk_prep_listed(uint64_t key, uint64_t *keys, int max) {
    if (!fbin) return 0;
    pthread_mutex_lock(&mu);
    PrepRec r = *slot(key);
    uint8_t *d = r.key == key ? entry_read(fbin, &r) : NULL;   // (one handle, also written to: with mu)
    pthread_mutex_unlock(&mu);
    int k = d ? (int)(r.size / 8) : 0;
    if (k > max) k = max;
    if (k) memcpy(keys, d, (size_t)k * 8);
    free(d);
    return k;
}
static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}
static int cmp_off(const void *a, const void *b) { return cmp_u64(&((const PrepRec *)a)->off, &((const PrepRec *)b)->off); }
void vk_prep_clean(uint64_t *keep, size_t n) {   // (one thread left)
    if (!writing) return;
    qsort(keep, n, 8, cmp_u64);
    PrepRec *r = malloc((size_t)(tab_n + 1) * sizeof *r);
    uint32_t nr = 0;
    bool whole = vk_prep_unpacked();
    uint64_t used = 0;
    for (uint32_t i = 0; r && i < tab_cap; i++) {
        uint64_t k = tab[i].key;
        if (!k) continue;
        if (k - REF_KEY < NREF) { used += tab[i].size; continue; }   // (made again below, when an entry needs it)
        if (!bsearch(&k, keep, n, 8, cmp_u64)) continue;
        r[nr++] = tab[i];
        used += tab[i].size;
    }
    uint64_t old = bin_end;
    if (!nr || (!whole && old < used + used / 4 + (64u << 20))) { free(r); return; }
    PrepHead h;
    FILE *ob = fbin, *oi = fidx, *nb = fopen(BIN ".new", "w+b"), *ni = fopen(IDX ".new", "w+b");
    bool ok = nb && ni && fgoto(ob, 0) && fread(&h, sizeof h, 1, ob) == 1;
    h.id ^= SDL_GetTicksNS() * 2 + 2;
    ok = ok && fwrite(&h, sizeof h, 1, nb) == 1 && fwrite(&h, sizeof h, 1, ni) == 1;
    qsort(r, nr, sizeof *r, cmp_off);
    Ref was[NREF];   // the old file's dictionaries
    pthread_mutex_lock(&ref_mu);
    for (uint32_t i = 0; i < NREF; i++) ref_get(ob, i);
    memcpy(was, refs, sizeof was);
    pthread_mutex_unlock(&ref_mu);
    PrepRec *otab = tab;
    uint32_t ocap = tab_cap, on = tab_n;
    uint64_t obytes = tab_bytes;
    tab = NULL;
    tab_cap = tab_n = 0;
    tab_bytes = 0;
    put((PrepRec){.key = 1});
    tab_n = 0;
    memset(tab, 0, tab_cap * sizeof *tab);
    bin_end = sizeof h;
    fbin = nb;
    fidx = ni;
    Ref now[NREF] = {0};
    uint64_t said = SDL_GetTicksNS();
    for (uint32_t i = 0; ok && i < nr; i++) {
        uint8_t *d = entry_read(ob, &r[i]);
        size_t k = r[i].size;
        if (d) {
            memcpy(refs, was, sizeof refs);
            d = unpack(ob, d, &k);
            memcpy(refs, now, sizeof refs);
        }
        if (r[i].size && !d) continue;   // (damaged: made again by the next preparation)
        ok = append_packed(r[i].key, d, k);
        memcpy(now, refs, sizeof now);
        free(d);
        if (SDL_GetTicksNS() - said > 500000000ull) { said = SDL_GetTicksNS(); printf("@@PREP scan %u %u\n", i, nr); fflush(stdout); }
    }
    ok = ok && append(PACKED_KEY, NULL, 0);
    free(r);
    for (uint32_t i = 0; i < NREF; i++) free(was[i].d);
    if (!ok) {   // (no room for both: the old file stays)
        LOG("[prep] no room to clean the file\n");
        if (nb) fclose(nb);
        if (ni) fclose(ni);
        remove(BIN ".new");
        remove(IDX ".new");
        free(tab);
        tab = otab; tab_cap = ocap; tab_n = on; tab_bytes = obytes; bin_end = old; fbin = ob; fidx = oi;
        for (uint32_t i = 0; i < NREF; i++) free(now[i].d);
        memset(refs, 0, sizeof refs);
        return;
    }
    free(otab);
    uint32_t left = tab_n;
    fclose(ob); fclose(oi); fclose(nb); fclose(ni);
    fbin = fidx = NULL;
    writing = false;
    remove(IDX);   // (from here to the last line there is no file: the index names it)
    remove(BIN);
    if (rename(BIN ".new", BIN) || rename(IDX ".new", IDX)) LOG("[prep] the cleaned file could not be put in place\n");
    LOG("[prep] file cleaned: %.0f MB -> %.0f MB, %u entries\n", old / 1048576.0, bin_end / 1048576.0, left);
}
bool vk_prep_unpacked(void) {   // the file is of the time when each entry kept its dictionary
    uint32_t whole = 0;
    for (uint32_t i = 0; i < tab_cap; i++) whole += tab[i].key - REF_KEY >= NREF && tab[i].size >= 1u << 20;
    return whole >= 16 && !slot(PACKED_KEY)->key;
}
uint32_t vk_prep_count(uint64_t *bytes) {
    pthread_mutex_lock(&mu);
    uint32_t n = tab_n;
    if (bytes) *bytes = tab_bytes;
    pthread_mutex_unlock(&mu);
    return n;
}
