// "inksplash2 --prepare-shaders" (included by exec.c): builds, before playing, the shaders the game is known to use.
//   shaders.list (next to the program; tools/shaders/make_list.py) names them: hashes, translator inputs, pipeline states, no code;
//   runtime/prep_scan.cpp finds their code in the player's own game files;
//   each program is then translated and compiled exactly as the game would, and what the driver made of it goes to cache/prepared.bin
//   (prep.h). Nothing is kept in memory. It can be stopped at any moment and goes on from there next time.
// Lines for the launcher (stdout): "@@PREP scan <files done> <files>", "@@PREP build <ready> <total> <built now> <failed> <seconds>",
// "@@PREP done <ready> <total> <built now> <failed>", "@@PREP error <why>". cache/prepared.txt: "<ready> <total> <failed>" after each
// run (and every few seconds of one), "stale" when the game found the file made for another driver or card.
// Ends with 0: done; 8: to be started again at once, it goes on in a new process (prep.c has_dictionary; cache/prepared.code keeps what
// was found in the game's files meanwhile); 7: the driver hangs; 2 to 4: see "error"; anything else: the driver crashed.

typedef struct { uint64_t hash, fp; uint32_t cmax, csize, compute, pad; } PrepShader;   // (as in the list)
int prep_scan(const PrepShader *sh, int n, uint8_t **code, int threads, void (*progress)(int done, int total));   // runtime/prep_scan.cpp
const char *prep_list_path(void);
uint64_t rt_heap_probe(void);   // runtime/hle_os_mem.cpp: where the game's memory will be
extern const char maxwell_build_stamp[];

static bool prep_open(bool write) {
    extern int vk_spirv_float_preserve(void);
    uint32_t f[8] = {1, (uint32_t)NDYN, vk_dyn_clamp, (uint32_t)dyn_ubo_on(), g_vk.props.limits.maxDescriptorSetUniformBuffersDynamic,
                     (uint32_t)g_vk.gpl << 1 | gpl_shared(), (uint32_t)vk_spirv_float_preserve(), (uint32_t)g_vk.feedback_loop << 1 | cs_plain()};
    const char *e = getenv("INKSPLASH_PREPARED");   // =0: the game does not use the prepared shaders
    if (!write && e && *e == '0') return false;
    bool ok = vk_prep_open(hash_words(hash_words(0xbb67ae8584caa73bull, f, sizeof f), DYN, sizeof DYN), write);
    struct stat sb;
    if (!ok && !write && stat("cache/prepared.bin", &sb) == 0) {   // (the launcher proposes to prepare again)
        FILE *t = fopen("cache/prepared.txt", "w");
        if (t) { fputs("stale\n", t); fclose(t); }
    }
    return ok;
}
void vk_prep_stats(void) {   // (vk_prof_frame, every 10 s: a line when something new was built)
    static int last;
    int h = atomic_load(&stat_prep_hit), m = atomic_load(&stat_prep_miss), o = atomic_load(&stat_prep_none);
    if (h + m + o == last) return;
    last = h + m + o;
    LOG("[prep] since the start: %d shaders taken from the prepared file (%.2f ms each), %d refused by the driver, %d not in it\n", h,
        h + m ? atomic_load(&stat_prep_ns) / 1e6 / (h + m) : 0.0, m, o);
}

static struct {
    uint32_t nsh, nprog, npipe, ncomp;
    PrepShader *sh;
    const uint8_t *prog, *pipe, *comp;   // records of the list
    uint8_t **code;
    uint32_t *first, *next;   // a program's pipelines: 1 + index, chained
    uint64_t *skey;           // sorted hashes -> index
    uint8_t *state;           // per program: 0 to do, 1 ready before this run, 2 left aside (kept crashing), 3 code not found, 4 suspect: tried alone first
    uint32_t nsus;
    uint64_t stamp;
    int todo;
} sl;
static _Atomic int sl_at, sl_ready, sl_built, sl_failed, sl_running, sl_alone;   // (alone: the suspects are being tried, one at a time)
static _Atomic uint64_t sl_beat;
static FILE *sl_try;
static uint64_t sl_t0;

static void sl_say(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vprintf(fmt, a);
    va_end(a);
    fflush(stdout);
}
static int sl_find(uint64_t hash) {
    uint32_t lo = 0, hi = sl.nsh;
    while (lo < hi) { uint32_t m = (lo + hi) / 2; if (sl.skey[m * 2] < hash) lo = m + 1; else hi = m; }
    return lo < sl.nsh && sl.skey[lo * 2] == hash ? (int)sl.skey[lo * 2 + 1] : -1;
}
static int sl_cmp(const void *a, const void *b) { return pa_cmp_u64(a, b); }
static bool sl_load(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = n > 40 ? malloc((size_t)n) : NULL;
    bool ok = d && fread(d, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    uint32_t h[10] = {0};
    if (ok) memcpy(h, d, sizeof h);
    ok = ok && h[0] == 0x4c485349u && h[1] == 1 && h[6] == sizeof(PcProg2) && h[7] == sizeof(PcPipe) && h[8] == sizeof(PcComp) &&
         h[2] < 1u << 20 && h[3] < 1u << 20 && h[4] < 1u << 22 && h[5] < 1u << 16 &&
         (uint64_t)n == 40 + (uint64_t)h[2] * sizeof(PrepShader) + (uint64_t)h[3] * sizeof(PcProg2) + (uint64_t)h[4] * sizeof(PcPipe) + (uint64_t)h[5] * sizeof(PcComp);
    if (!ok) { free(d); return false; }
    sl.nsh = h[2]; sl.nprog = h[3]; sl.npipe = h[4]; sl.ncomp = h[5];
    sl.sh = malloc((size_t)(sl.nsh + 1) * sizeof *sl.sh);
    memcpy(sl.sh, d + 40, (size_t)sl.nsh * sizeof *sl.sh);
    sl.prog = d + 40 + (size_t)sl.nsh * sizeof(PrepShader);
    sl.pipe = sl.prog + (size_t)sl.nprog * sizeof(PcProg2);
    sl.comp = sl.pipe + (size_t)sl.npipe * sizeof(PcPipe);
    sl.code = calloc(sl.nsh + 1, sizeof *sl.code);
    sl.state = calloc(sl.nprog + 1, 1);
    sl.skey = malloc((size_t)(sl.nsh + 1) * 16);
    for (uint32_t i = 0; i < sl.nsh; i++) { sl.skey[i * 2] = sl.sh[i].hash; sl.skey[i * 2 + 1] = i; }
    qsort(sl.skey, sl.nsh, 16, sl_cmp);
    // pipelines by program
    uint64_t *pk = malloc((size_t)(sl.nprog + 1) * 16);
    for (uint32_t i = 0; i < sl.nprog; i++) { memcpy(&pk[i * 2], sl.prog + (size_t)i * sizeof(PcProg2), 8); pk[i * 2 + 1] = i; }
    qsort(pk, sl.nprog, 16, sl_cmp);
    sl.first = calloc(sl.nprog + 1, 4);
    sl.next = calloc(sl.npipe + 1, 4);
    for (uint32_t i = sl.npipe; i-- > 0;) {
        uint64_t ck;
        memcpy(&ck, sl.pipe + (size_t)i * sizeof(PcPipe), 8);
        uint32_t lo = 0, hi = sl.nprog;
        while (lo < hi) { uint32_t m = (lo + hi) / 2; if (pk[m * 2] < ck) lo = m + 1; else hi = m; }
        if (lo >= sl.nprog || pk[lo * 2] != ck) continue;
        uint32_t p = (uint32_t)pk[lo * 2 + 1];
        sl.next[i] = sl.first[p];
        sl.first[p] = i + 1;
    }
    free(pk);
    return true;
}
// cache/prepared.code: from a process of the preparation to the next: hash, sizes, code; sizes 0: not in the game's files
static void sl_code_save(const uint8_t *want) {
    FILE *f = fopen("cache/prepared.code", "wb");
    if (!f) return;
    for (uint32_t i = 0; i < sl.nsh; i++) {
        if (!want[i]) continue;
        struct { uint64_t hash; uint32_t cmax, csize; } h = {sl.sh[i].hash, sl.code[i] ? sl.sh[i].cmax : 0, sl.code[i] ? sl.sh[i].csize : 0};
        fwrite(&h, sizeof h, 1, f);
        if (sl.code[i]) fwrite(sl.code[i], 1, (size_t)h.cmax + h.csize, f);
    }
    fclose(f);
}
static void sl_code_load(uint8_t *want) {   // (what it has is no longer wanted)
    FILE *f = fopen("cache/prepared.code", "rb");
    if (!f) return;
    struct { uint64_t hash; uint32_t cmax, csize; } h;
    while (fread(&h, sizeof h, 1, f) == 1) {
        int k = sl_find(h.hash);
        if (k < 0 || (h.cmax && (h.cmax != sl.sh[k].cmax || h.csize != sl.sh[k].csize))) break;
        uint8_t *c = NULL;
        if (h.cmax) {
            size_t n = (size_t)h.cmax + h.csize;
            c = malloc(n);
            if (!c || fread(c, 1, n, f) != n || hash_words(0x6a09e667f3bcc908ull ^ h.cmax, c, h.cmax) != h.hash) { free(c); break; }   // (a damaged file: the rest is looked for again)
        }
        if (!want[k] || sl.code[k]) { free(c); continue; }
        sl.code[k] = c;
        want[k] = 0;
    }
    fclose(f);
}
// "this program is done" for this build of the translator: nothing to look at again (another build translates it to see)
static uint64_t sl_done_key(uint64_t ckey) {
    uint64_t v[5] = {ckey, HEAP_BASE, gdev_window_size(), sl.stamp, (uint64_t)maxwell_plain};
    return hash_words(0x6a09e667f3bcc908ull, v, sizeof v) | 1;
}
static bool sl_whole(const PipeKey *k) {   // (gpl_linkable without the program)
    return !(g_vk.gpl && k->poly_fill && (!k->depth_clamp || vk_dyn_clamp) && k->samples == VK_SAMPLE_COUNT_1_BIT && !k->a2c);
}
// cache/prepared.try: the programs begun. When a driver's compiler crashes, every program it was on is there without being done: the
// next run tries those alone, one after the other, and the one that crashes twice more is left aside (8 per try alone, 1 otherwise).
static void sl_note_try(uint64_t ck) {
    static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    uint64_t v[8];
    int n = atomic_load(&sl_alone) ? 8 : 1;
    for (int i = 0; i < n; i++) v[i] = ck;
    pthread_mutex_lock(&m);
    if (sl_try) { fwrite(v, 8, (size_t)n, sl_try); fflush(sl_try); }
    pthread_mutex_unlock(&m);
}
// (its list of the entries it needs: what the cleaning of the file keeps)
static void sl_done(uint64_t ckey) {
    uint64_t k[32];
    int n = vk_prep_nseen;
    memcpy(k, vk_prep_seen, sizeof k);
    vk_prep_list(sl_done_key(ckey), k, n);
    if (vk_prep_made > 1) atomic_fetch_add(&sl_built, 1);   // (1: the list itself)
}
static bool sl_program(uint32_t i) {   // false: failed
    PcProg2 r;
    memcpy(&r, sl.prog + (size_t)i * sizeof r, sizeof r);
    vk_prep_nseen = vk_prep_made = 0;
    int s0 = sl_find(r.p.code_hash[0]), s1 = sl_find(r.p.code_hash[1]);
    Prog *p = calloc(1, sizeof *p);
    p->vkey = r.p.vkey;
    p->fkey = r.p.fkey;
    p->ckey = r.p.ckey;
    p->inline_compile = p->translate_only = true;
    int si[2] = {s0, s1};
    for (int s = 0; s < 2; s++) { p->code[s] = (uint64_t)(uintptr_t)sl.code[si[s]]; p->cmax[s] = r.p.cmax[s]; p->csize[s] = r.csize[s]; }
    translate_unlocked = true;
    translate_program(p);
    translate_unlocked = false;
    if (atomic_load(&p->state) == 2) { prog_free(p); return false; }
    uint64_t kv = vk_spirv_key(p->vi->msl, STAGE_VERTEX), kf = vk_spirv_key(p->fi->msl, STAGE_FRAGMENT);
    sl_note_try(r.p.ckey);
    static int die = -2;   // (tests) INKSPLASH_PREP_CRASH=<n>: the driver's compiler "crashes" on the list's nth program
    if (die == -2) { const char *e = getenv("INKSPLASH_PREP_CRASH"); die = e ? atoi(e) : -1; }
    if (die == (int)i) abort();
    compile_program(p);   // (the driver is only asked for the libraries the file does not have)
    bool ok = atomic_load(&p->state) == 1 && (!g_vk.gpl || atomic_load(&p->lib_state) == 2);
    for (uint32_t j = sl.first[i]; ok && j; j = sl.next[j - 1]) {   // its whole pipelines
        PcPipe pr;
        memcpy(&pr, sl.pipe + (size_t)(j - 1) * sizeof pr, sizeof pr);
        if (!sl_whole(&pr.k)) continue;
        Pipe pp;
        memset(&pp, 0, sizeof pp);
        pp.k = pr.k;
        pp.k.prog = p;
        if (vk_prep_has(prep_pipe_key(&pp.k))) continue;
        build_pipeline_body(&pp);
        if (pp.pipe) vkDestroyPipeline(g_vk.dev, pp.pipe, NULL);
    }
    if (ok && !vk_prep_full()) { vk_prep_mark(prep_mark_key(kv, kf)); sl_done(r.p.ckey); }   // (full: an entry may not have been kept)
    prog_free(p);
    return ok;
}
static void sl_compute(uint32_t i) {
    PcComp r;
    memcpy(&r, sl.comp + (size_t)i * sizeof r, sizeof r);
    int s = sl_find(r.code_hash);
    if (s < 0 || !sl.code[s] || vk_prep_has(sl_done_key(r.ckey))) return;
    vk_prep_nseen = vk_prep_made = 0;
    CsProg *cp = calloc(1, sizeof *cp);
    memcpy(cp->local, r.local, sizeof cp->local);
    ShaderKey k = {0};
    k.glsl = 1;
    maxwell_gmem_base = HEAP_BASE;
    maxwell_gmem_size = HEAP_MAX;
    maxwell_gdev_size = gdev_window_size();
    cp->si = translate_stage((uint64_t)(uintptr_t)sl.code[s], r.cmax, r.csize, STAGE_COMPUTE, &k);
    cp->p.vi = cp->si;
    if (cp->si->msl) {
        build_compute(cp);
        if (atomic_load(&cp->p.state) == 1 && !vk_prep_full()) {
            vk_prep_mark(prep_mark_key(vk_spirv_key(cp->si->msl, STAGE_COMPUTE), 0));
            sl_done(r.ckey);
            vkDestroyPipeline(g_vk.dev, cp->pipe, NULL);
        }
    }
    maxwell_free(cp->si);
    free(cp);
}
static void sl_one(uint32_t i) {
    bool ok = sl_program(i);
    if (!vk_prep_full()) atomic_fetch_add(ok ? &sl_ready : &sl_failed, 1);
    atomic_store(&sl_beat, SDL_GetTicksNS());
}
static void *sl_worker(void *arg) {
    { extern _Thread_local int vk_compile_bg; vk_compile_bg = 1; }
#ifndef _WIN32
    { extern int pthread_setname_np(pthread_t, const char *); pthread_setname_np(pthread_self(), "vk-prepare"); }
#endif
    SetThreadPriority(GetCurrentThread(), -2);
    if (arg) {   // (the first of them)
        for (uint32_t i = 0; i < sl.nprog && !vk_prep_full(); i++) if (sl.state[i] == 4) sl_one(i);
        atomic_store(&sl_alone, 0);
    }
    while (atomic_load(&sl_alone)) SDL_Delay(20);
    while (!vk_prep_full()) {
        int i = atomic_fetch_add(&sl_at, 1);
        if (i < (int)sl.ncomp) { sl_compute((uint32_t)i); continue; }
        i -= (int)sl.ncomp;
        if (i >= (int)sl.nprog) break;
        if (sl.state[i]) continue;
        sl_one((uint32_t)i);
    }
    atomic_fetch_sub(&sl_running, 1);
    return NULL;
}
static void sl_status(int total) {
    FILE *t = fopen("cache/prepared.tmp", "w");
    if (!t) return;
    fprintf(t, "%d %d %d\n", atomic_load(&sl_ready), total, atomic_load(&sl_failed));
    fclose(t);
    remove("cache/prepared.txt");
    rename("cache/prepared.tmp", "cache/prepared.txt");
}
// What the programs and compute programs of the list use, for this version of the game; the rest of the file is of older ones.
static void sl_clean(void) {
    size_t cap = ((size_t)sl.nprog + sl.ncomp + 1) * 33, n = 0;
    uint64_t *keep = malloc(cap * 8);
    for (uint32_t i = 0; keep && i < sl.nprog + sl.ncomp; i++) {
        uint64_t ck;
        if (i < sl.nprog) memcpy(&ck, sl.prog + (size_t)i * sizeof(PcProg2) + offsetof(PcProg2, p.ckey), 8);
        else memcpy(&ck, sl.comp + (size_t)(i - sl.nprog) * sizeof(PcComp) + offsetof(PcComp, ckey), 8);
        int k = vk_prep_listed(sl_done_key(ck), keep + n + 1, 32);
        if (!k) continue;
        keep[n] = sl_done_key(ck);
        n += (size_t)k + 1;
    }
    if (keep && n) vk_prep_clean(keep, n);
    free(keep);
}
static void sl_scan_progress(int done, int total) { sl_say("@@PREP scan %d %d\n", done, total); }

// INKSPLASH_PREP_CHECK=<n> (tests): nothing is prepared; the first n programs of the list are built from the file as the game would do, and the
// line says how many entries the driver took and how long that lasts.
static int sl_check(int n) {
    if (!prep_open(false)) return 5;
    prep_scan(sl.sh, (int)sl.nsh, sl.code, 12, sl_scan_progress);
    const char *e = getenv("INKSPLASH_PREP_CHECK_FROM");
    uint64_t tr = 0, co = 0, mx = 0;
    int done = 0, over = 0, un = 0;
    for (uint32_t i = e ? (uint32_t)atoi(e) : 0; i < sl.nprog && done < n; i++) {
        PcProg2 r;
        memcpy(&r, sl.prog + (size_t)i * sizeof r, sizeof r);
        int si[2] = {sl_find(r.p.code_hash[0]), sl_find(r.p.code_hash[1])};
        if (si[0] < 0 || si[1] < 0 || !sl.code[si[0]] || !sl.code[si[1]]) continue;
        Prog *p = calloc(1, sizeof *p);
        p->vkey = r.p.vkey;
        p->fkey = r.p.fkey;
        p->inline_compile = p->translate_only = true;
        for (int s = 0; s < 2; s++) { p->code[s] = (uint64_t)(uintptr_t)sl.code[si[s]]; p->cmax[s] = r.p.cmax[s]; p->csize[s] = r.csize[s]; }
        uint64_t t0 = SDL_GetTicksNS();
        translate_program(p);
        uint64_t t1 = SDL_GetTicksNS();
        const char *gd = getenv("INKSPLASH_PREP_GLSL");   // (tests) =<dir>: only write each program's translated text there
        if (gd) {
            for (int s = 0; s < 2 && atomic_load(&p->state) != 2; s++) {
                const char *src = s ? p->fi->msl : p->vi->msl;
                char path[600];
                snprintf(path, sizeof path, "%s/%s_%016llx.glsl", gd, s ? "fs" : "vs", (unsigned long long)vk_spirv_key(src, s ? STAGE_FRAGMENT : STAGE_VERTEX));
                FILE *f = fopen(path, "wbx");
                if (f) { fputs(src, f); fclose(f); }
            }
            tr += t1 - t0;
            done++;
            prog_free(p);
            continue;
        }
        un += atomic_load(&p->state) != 2 && !prep_ready(vk_spirv_key(p->vi->msl, STAGE_VERTEX), vk_spirv_key(p->fi->msl, STAGE_FRAGMENT));
        static int fresh = -1;
        if (fresh < 0) fresh = getenv("INKSPLASH_PREP_FRESH") ? atoi(getenv("INKSPLASH_PREP_FRESH")) : 0;   // the first n without the file
        prep_bypass = done < fresh;
        pa_tm_on = true;
        if (atomic_load(&p->state) != 2) compile_program(p);
        pa_tm_on = false;
        uint64_t t2 = SDL_GetTicksNS();
        tr += t1 - t0;
        co += t2 - t1;
        if (t2 - t0 > mx) mx = t2 - t0;
        if (t2 - t0 > 8000000) over++;
        done++;
        prog_free(p);
    }
    if (!done) return 6;
    extern _Atomic int stat_spvgen, stat_glslang;
    LOG("[prep] check, ms per program: SPIR-V %.2f, modules %.2f, libraries %.2f; %d stages by spvgen, %d by glslang\n", pa_tm[2] / 1e6 / done, pa_tm[3] / 1e6 / done,
        pa_tm[4] / 1e6 / done, atomic_load(&stat_spvgen), atomic_load(&stat_glslang));
    LOG("[prep] check: %d programs: translation %.2f ms, building %.2f ms each, longest %.1f ms, %d over 8 ms; %d programs not in the file; entries taken by the driver %d, compiled again %d (%.2f ms per entry)\n",
        done, tr / 1e6 / done, co / 1e6 / done, mx / 1e6, over, un, atomic_load(&stat_prep_hit), atomic_load(&stat_prep_miss),
        atomic_load(&stat_prep_ns) / 1e6 / (atomic_load(&stat_prep_hit) + atomic_load(&stat_prep_miss) + 1e-9));
    return 0;
}

int vk_prepare_shaders(void) {   // (rt_main.cpp, after ui_window_init; the program ends with this value)
    sl_t0 = SDL_GetTicksNS();
    const char *list = prep_list_path();
    if (!sl_load(list)) { LOG("[prep] %s missing or of another version\n", list); sl_say("@@PREP error list\n"); return 2; }
    sl.stamp = hash_words(0, maxwell_build_stamp, strlen(maxwell_build_stamp));
    // the translated shaders contain the address of the game's memory: the one this PC's sessions had, else where it should land
    FILE *f = fopen("cache/precompile.bin", "rb");
    if (f) {
        struct { PcHdr h; PcInfo in; } a;
        if (fread(&a, sizeof a, 1, f) == 1 && a.h.magic == PC_MAGIC && a.h.kind == PC_HEADER) g_rt_heap_base = a.in.heap_base;
        fclose(f);
    }
    if (!g_rt_heap_base) g_rt_heap_base = rt_heap_probe();
    if (getenv("INKSPLASH_PREP_CHECK")) return sl_check(atoi(getenv("INKSPLASH_PREP_CHECK")));
    if (!prep_open(true)) { sl_say("@@PREP error write\n"); return 3; }
    sl_try = fopen("cache/prepared.try", "rb");
    uint64_t *tried = NULL;
    size_t ntried = 0;
    if (sl_try) {
        fseek(sl_try, 0, SEEK_END);
        long n = ftell(sl_try);
        fseek(sl_try, 0, SEEK_SET);
        tried = malloc((size_t)n + 8);
        ntried = fread(tried, 8, (size_t)n / 8, sl_try);
        fclose(sl_try);
        qsort(tried, ntried, 8, pa_cmp_u64);
    }
    uint8_t *want = calloc(sl.nsh + 1, 1);
    for (uint32_t i = 0; i < sl.nprog; i++) {
        PcProg2 r;
        memcpy(&r, sl.prog + (size_t)i * sizeof r, sizeof r);
        if (vk_prep_has(sl_done_key(r.p.ckey))) { sl.state[i] = 1; atomic_fetch_add(&sl_ready, 1); continue; }
        size_t lo = 0, hi = ntried, c = 0;
        while (lo < hi) { size_t m = (lo + hi) / 2; if (tried[m] < r.p.ckey) lo = m + 1; else hi = m; }
        while (lo < ntried && tried[lo] == r.p.ckey) { lo++; c++; }
        if (c >= 16) { sl.state[i] = 2; atomic_fetch_add(&sl_failed, 1); continue; }
        if (c) { sl.state[i] = 4; sl.nsus++; }
        for (int s = 0; s < 2; s++) { int k = sl_find(r.p.code_hash[s]); if (k >= 0) want[k] = 1; else sl.state[i] = 3; }
        sl.todo++;
    }
    for (uint32_t i = 0; i < sl.ncomp; i++) {
        PcComp r;
        memcpy(&r, sl.comp + (size_t)i * sizeof r, sizeof r);
        int k = sl_find(r.code_hash);
        if (k >= 0 && !vk_prep_has(sl_done_key(r.ckey))) want[k] = 1;
    }
    free(tried);
    uint8_t *need = malloc(sl.nsh + 1);
    memcpy(need, want, sl.nsh + 1);
    sl_code_load(want);
    int total = (int)sl.nprog, ncpu = SDL_GetNumLogicalCPUCores(), nt = ncpu > 2 ? ncpu - 1 : 1, ram = SDL_GetSystemRAM();
    int by_ram = (ram - 3000) / 450;   // (a driver's compiler takes a few hundred MB per thread)
    if (nt > by_ram) nt = by_ram < 1 ? 1 : by_ram;
    { const char *e = getenv("INKSPLASH_PREP_THREADS"); if (e && atoi(e) > 0) nt = atoi(e); }
    if (nt > 64) nt = 64;
    LOG("[prep] %u programs, %u pipelines, %u compute programs in the list; %d ready, %d to look at, %d left aside, %u to try alone; heap at %llx; %d threads\n", sl.nprog, sl.npipe,
        sl.ncomp, atomic_load(&sl_ready), sl.todo, atomic_load(&sl_failed), sl.nsus, (unsigned long long)HEAP_BASE, nt);
    if (sl.todo) {
        uint64_t t = SDL_GetTicksNS();
        PrepShader *w = malloc((size_t)(sl.nsh + 1) * sizeof *w);
        uint8_t **c = calloc(sl.nsh + 1, sizeof *c);
        uint32_t *back = malloc((size_t)(sl.nsh + 1) * 4), nw = 0;
        for (uint32_t i = 0; i < sl.nsh; i++) if (want[i]) { back[nw] = i; w[nw++] = sl.sh[i]; }
        int found = nw ? prep_scan(w, (int)nw, c, nt, sl_scan_progress) : 0;
        for (uint32_t i = 0; i < nw; i++) sl.code[back[i]] = c[i];
        free(w); free(c); free(back);
        LOG("[prep] %d of %u shaders found in the game's files in %.1f s\n", found, nw, (SDL_GetTicksNS() - t) / 1e9);
        for (uint32_t i = 0, k = 0; i < sl.nsh && getenv("INKSPLASH_PREP_MISSING"); i++)
            if (want[i] && !sl.code[i] && k++ < 64) LOG("[prep] not found: %016llx, %u + %u bytes%s\n", (unsigned long long)sl.sh[i].hash, sl.sh[i].cmax, sl.sh[i].csize, sl.sh[i].compute ? ", compute" : "");
        if (!found && nw) { sl_say("@@PREP error files\n"); return 4; }
        for (uint32_t i = 0; i < sl.nprog; i++) {
            if (sl.state[i] == 1 || sl.state[i] == 2) continue;
            PcProg2 r;
            memcpy(&r, sl.prog + (size_t)i * sizeof r, sizeof r);
            for (int s = 0; s < 2; s++) { int k = sl_find(r.p.code_hash[s]); if (k < 0 || !sl.code[k]) sl.state[i] = 3; }
            if (sl.state[i] == 3) total--;   // (made by the game itself while it runs: not counted)
        }
        sl_try = fopen("cache/prepared.try", "ab");
        atomic_store(&sl_running, nt);
        atomic_store(&sl_beat, SDL_GetTicksNS());
        atomic_store(&sl_alone, sl.nsus > 0);
        for (int i = 0; i < nt; i++) { pthread_t th; pthread_create(&th, NULL, sl_worker, i ? NULL : &sl); pthread_detach(th); }
        for (int n = 0; atomic_load(&sl_running) > 0; n++) {
            SDL_Delay(250);
            sl_say("@@PREP build %d %d %d %d %.1f\n", atomic_load(&sl_ready), total, atomic_load(&sl_built), atomic_load(&sl_failed), (SDL_GetTicksNS() - sl_t0) / 1e9);
            if (n % 20 == 0) sl_status(total);
            if (SDL_GetTicksNS() - atomic_load(&sl_beat) > 300000000000ull) { LOG("[prep] the driver has not finished a shader for 5 minutes: stopping\n"); sl_status(total); return 7; }   // (the launcher starts it again: those shaders are tried alone)
        }
        if (sl_try) fclose(sl_try);
        remove("cache/prepared.try");
        if (vk_prep_full()) {
            sl_status(total);
            struct stat sb;
            if (stat("cache/prepared.code", &sb)) sl_code_save(need);
            LOG("[prep] %d of %d ready after %.1f s: a new process goes on\n", atomic_load(&sl_ready), total, (SDL_GetTicksNS() - sl_t0) / 1e9);
            return 8;
        }
    }
    remove("cache/prepared.code");
    sl_status(total);
    if (sl.todo || vk_prep_unpacked()) sl_clean();
    uint64_t bytes;
    uint32_t n = vk_prep_count(&bytes);
    LOG("[prep] %d of %d programs ready (%d built now, %d failed) in %.1f s; the file: %u entries, %.0f MB\n", atomic_load(&sl_ready), total,
        atomic_load(&sl_built), atomic_load(&sl_failed), (SDL_GetTicksNS() - sl_t0) / 1e9, n, bytes / 1048576.0);
    sl_say("@@PREP done %d %d %d %d\n", atomic_load(&sl_ready), total, atomic_load(&sl_built), atomic_load(&sl_failed));
    return 0;
}
