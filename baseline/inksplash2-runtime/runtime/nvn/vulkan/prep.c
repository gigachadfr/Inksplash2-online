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
#include "prep.h"

#define BIN "cache/prepared.bin"
#define IDX "cache/prepared.idx"
typedef struct {
    char magic[8];       // "ISPREP4"
    uint8_t uuid[16];    // VkPhysicalDeviceProperties.pipelineCacheUUID: changes with the driver version and the card
    uint32_t vendor, device, driver, pad;
    uint64_t form;
    uint64_t id;         // the same in both files: they were started together
} PrepHead;
// NVIDIA's driver makes itself a 2 MB compression dictionary after a few hundred shaders and puts it at the start of every cache it
// hands out from then on, before or after the shader itself: an entry that holds a long piece of an earlier one keeps only the rest
// (base: where that piece is in the file, head: how many of the entry's own bytes come before it).
// data = head bytes at off, blen at base, the other size - head; sum: of both parts
typedef struct { uint64_t key, off, base; uint32_t size, blen, sum, head; } PrepRec;
#define SHARE_MIN (128u << 10)

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static FILE *fbin, *fidx;
static bool writing;
static uint64_t bin_end;
static PrepRec *tab;            // open addressing by key
static uint32_t tab_cap, tab_n;
static uint64_t tab_bytes;
typedef struct { uint64_t off; uint32_t len, sumlen, sum; uint8_t *d; } Piece;
static Piece bases[16];   // (mu held) preparation: whole large entries; game: pieces read back
static int nbases;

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
// (mu held) checksum of the first len bytes at off, inside piece b
static uint32_t piece_sum(Piece *b, uint64_t off, uint32_t len) {
    if (off != b->off) return sum32(b->d + (off - b->off), len);
    if (b->sumlen != len) { b->sum = sum32(b->d, len); b->sumlen = len; }
    return b->sum;
}
static uint32_t sum_both(uint32_t own, uint32_t base) { return own ^ (base << 7 | base >> 25); }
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
    memcpy(h->magic, "ISPREP4", 8);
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
    for (uint64_t i = 0; i < n; i++) if (r[i].off + r[i].size <= bin_end && r[i].base + r[i].blen <= bin_end) put(r[i]);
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
static Piece *base_get(uint64_t off, uint32_t len) {   // (mu held) the piece at that place in the file
    int k = 0;
    while (k < nbases && !(bases[k].off == off && bases[k].len >= len)) k++;
    if (k < nbases) return &bases[k];
    uint8_t *d = malloc(len);
    if (!d || !fgoto(fbin, off) || fread(d, 1, len, fbin) != len) { free(d); return NULL; }
    if (nbases == 16) { free(bases[0].d); memmove(bases, bases + 1, sizeof bases - sizeof bases[0]); nbases--; }
    bases[nbases] = (Piece){.off = off, .len = len, .d = d};
    return &bases[nbases++];
}
// (mu held) a whole entry (malloc), its base found among the pieces read back; NULL: not there, or damaged
static uint8_t *entry_read(FILE *f, const PrepRec *r, size_t *size) {
    if (!r->size || r->head > r->size) return NULL;
    size_t all = (size_t)r->blen + r->size;
    Piece *b = r->blen ? base_get(r->base, r->blen) : NULL;
    uint8_t *d = r->blen && !b ? NULL : malloc(all);
    if (d && fgoto(f, r->off) && fread(d, 1, r->size, f) == r->size && r->sum == sum_both(sum32(d, r->size), b ? piece_sum(b, r->base, r->blen) : 0)) {
        if (b) {
            memmove(d + r->head + r->blen, d + r->head, r->size - r->head);
            memcpy(d + r->head, b->d, r->blen);
        }
        *size = all;
        return d;
    }
    free(d);
    return NULL;
}
VkPipelineCache vk_prep_cache(uint64_t key) {
    if (!fbin) return VK_NULL_HANDLE;
    VkPipelineCacheCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    void *d = NULL;
    if (!writing) {
        pthread_mutex_lock(&mu);
        PrepRec r = *slot(key);
        if (r.key == key) d = entry_read(fbin, &r, &ci.initialDataSize);
        pthread_mutex_unlock(&mu);
        if (!d) {
            static _Atomic int told;
            if (r.key == key && atomic_fetch_add(&told, 1) < 3) LOG("[prep] a damaged entry (%016llx) is left aside\n", (unsigned long long)key);
            return VK_NULL_HANDLE;
        }
        ci.pInitialData = d;
    } else seen(key);
    VkPipelineCache c = VK_NULL_HANDLE;
    if (vkCreatePipelineCache(g_vk.dev, &ci, NULL, &c) != VK_SUCCESS) c = VK_NULL_HANDLE;
    free(d);
    return c;
}
// (mu held) the longest piece of d (n bytes, most of it that piece) that base k has too: found from d's middle, then extended both ways
static uint32_t shared_piece(int k, const uint8_t *d, size_t n, uint32_t *at_d, uint32_t *at_b) {
    const uint8_t *b = bases[k].d, *probe = d + n / 2;
    size_t bn = bases[k].len;
    if (n < 256 || bn < 256) return 0;
    uint64_t w;
    memcpy(&w, probe, 8);
    for (size_t i = 0; i + 64 <= bn; i++) {
        uint64_t v;
        memcpy(&v, b + i, 8);
        if (v != w || memcmp(b + i, probe, 64)) continue;
        size_t x = n / 2, y = i, l = 64;
        while (x && y && d[x - 1] == b[y - 1]) { x--; y--; l++; }
        while (x + l < n && y + l < bn && d[x + l] == b[y + l]) l++;
        *at_d = (uint32_t)x;
        *at_b = (uint32_t)y;
        return (uint32_t)l;
    }
    return 0;
}
static bool append(uint64_t key, const void *d, size_t n) {   // false: could not be written
    PrepRec r = {.key = key};
    pthread_mutex_lock(&mu);
    r.off = bin_end;
    uint8_t *cut = NULL;
    uint32_t bsum = 0;
    if (n > 1u << 20) {
        for (int k = nbases; k-- > 0 && !r.blen;) {
            uint32_t x, y, l = shared_piece(k, d, n, &x, &y);
            if (l >= SHARE_MIN && l < n) { r.blen = l; r.head = x; r.base = bases[k].off + y; bsum = piece_sum(&bases[k], r.base, l); }
        }
        if (!r.blen) {   // (a piece others may share: this entry is written whole)
            if (nbases == 16) { free(bases[0].d); memmove(bases, bases + 1, sizeof bases - sizeof bases[0]); nbases--; }
            uint8_t *c = malloc(n);
            if (c) { memcpy(c, d, n); bases[nbases++] = (Piece){.off = bin_end, .len = (uint32_t)n, .d = c}; }
        }
        else if ((cut = malloc(n - r.blen))) {
            memcpy(cut, d, r.head);
            memcpy(cut + r.head, (const uint8_t *)d + r.head + r.blen, n - r.head - r.blen);
            d = cut;
            n -= r.blen;
        } else r.blen = r.head = bsum = 0;
    }
    r.size = (uint32_t)n;
    r.sum = n ? sum_both(sum32(d, n), bsum) : 0;
    bool ok = !n || (fgoto(fbin, bin_end) && fwrite(d, 1, n, fbin) == n && fflush(fbin) == 0);
    if (ok) {
        bin_end += n;
        ok = fwrite(&r, sizeof r, 1, fidx) == 1 && fflush(fidx) == 0;
    }
    if (ok) put(r);
    pthread_mutex_unlock(&mu);
    free(cut);
    return ok;
}
static void add(uint64_t key, const void *d, size_t n) {
    seen(key);
    if (n) vk_prep_made++;
    if (!append(key, d, n)) {   // (disk full: nothing more can be prepared; what is there stays valid)
        LOG("[prep] writing %s failed\n", BIN);
        printf("@@PREP error write\n");
        fflush(stdout);
        _exit(3);
    }
}
void vk_prep_store(uint64_t key, VkPipelineCache c) {
    if (!writing || !c) return;
    size_t n = 0;
    if (vkGetPipelineCacheData(g_vk.dev, c, &n, NULL) != VK_SUCCESS || n <= 32 || n > 0x7fffffff) return;   // (32: the header alone)
    void *d = malloc(n);
    if (d && vkGetPipelineCacheData(g_vk.dev, c, &n, d) == VK_SUCCESS) add(key, d, n);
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
    size_t n = 0;
    pthread_mutex_lock(&mu);
    PrepRec r = *slot(key);
    uint8_t *d = r.key == key ? entry_read(fbin, &r, &n) : NULL;
    pthread_mutex_unlock(&mu);
    int k = d ? (int)(n / 8) : 0;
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
    uint64_t used = 0;
    for (uint32_t i = 0; r && i < tab_cap; i++)
        if (tab[i].key && bsearch(&tab[i].key, keep, n, 8, cmp_u64)) { r[nr++] = tab[i]; used += tab[i].size; }
    uint64_t old = bin_end;
    if (!nr || old < used + used / 4 + (64u << 20)) { free(r); return; }
    PrepHead h;
    FILE *ob = fbin, *oi = fidx, *nb = fopen(BIN ".new", "w+b"), *ni = fopen(IDX ".new", "w+b");
    bool ok = nb && ni && fgoto(ob, 0) && fread(&h, sizeof h, 1, ob) == 1;
    h.id ^= SDL_GetTicksNS() * 2 + 2;
    ok = ok && fwrite(&h, sizeof h, 1, nb) == 1 && fwrite(&h, sizeof h, 1, ni) == 1;
    qsort(r, nr, sizeof *r, cmp_off);
    // (two sets of pieces: those of the old file, read back, and those of the new one)
    static Piece from[16];
    int nfrom = 0;
    for (int i = 0; i < nbases; i++) free(bases[i].d);
    nbases = 0;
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
#define SWAP_PIECES() do { Piece t_[16]; int n_ = nbases; memcpy(t_, bases, sizeof t_); memcpy(bases, from, sizeof t_); memcpy(from, t_, sizeof t_); nbases = nfrom; nfrom = n_; } while (0)
    for (uint32_t i = 0; ok && i < nr; i++) {
        uint8_t *d = NULL;
        size_t len = 0;
        if (r[i].size) {
            SWAP_PIECES();
            fbin = ob;
            d = entry_read(ob, &r[i], &len);
            SWAP_PIECES();
            if (!d) continue;   // (damaged: made again by the next preparation)
        }
        fbin = nb;
        fidx = ni;
        ok = append(r[i].key, d, len);
        free(d);
    }
    free(r);
    for (int i = 0; i < nfrom; i++) free(from[i].d);
    if (!ok) {   // (no room for both: the old file stays)
        LOG("[prep] no room to clean the file\n");
        if (nb) fclose(nb);
        if (ni) fclose(ni);
        remove(BIN ".new");
        remove(IDX ".new");
        free(tab);
        tab = otab; tab_cap = ocap; tab_n = on; tab_bytes = obytes; bin_end = old; fbin = ob; fidx = oi;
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
uint32_t vk_prep_count(uint64_t *bytes) {
    pthread_mutex_lock(&mu);
    uint32_t n = tab_n;
    if (bytes) *bytes = tab_bytes;
    pthread_mutex_unlock(&mu);
    return n;
}
