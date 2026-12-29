// Real pictures between two game steps (INKSPLASH_REDRAW=<fps> | auto; 0 / unset = off). Included by exec.c.
//
// Splatoon 2 has no delta time: its logic advances one fixed step per frame. The logic keeps its own clock (hle_vi.cpp
// vi_steady_pace); here the pictures get theirs: after a step's frame is drawn, its command lists are run again for moments
// between the previous step and this one, with the uniform blocks (camera, models, bones, shadow matrices) put in between.
// Only what the game redraws every frame runs again (screen passes, the shadow map, the bloom chain). Ink maps, compute, queries,
// fences and copies to guest memory never do: the game cannot tell that more pictures were made.
//
// Per frame: rd_note_* keep the frame's lists and, per draw, a copy of the uniform blocks it binds. rd_pair finds each draw's
// counterpart in the previous step: same program, buffers and range, then the nearest model matrix (culling changes the order).
// What moved too far (teleport, respawn) or has no counterpart is drawn where it is now. All on the thread that runs the lists.
enum { RD_UB = 18, RD_NEAR = 60 };
typedef struct { uint64_t addr, gen, hash; uint32_t size, off; int32_t prev, next, same; bool light; } RdBlock;
// off: into the frame's data; prev / next: its counterpart in the step before / after, -1; same: the first block with these contents, or itself; light: a shadow map's camera
typedef struct { uint64_t key; int32_t blk[2][RD_UB], next, prev; float speed; int view; bool used, lod, late; uint16_t streams; uint32_t pass; int32_t to, keep, more, knext; uint64_t mesh, kin, lo, hi; } RdDraw;
// lod: its counterpart is the same model in another level of detail; late: not there before this step; streams: vertex buffers it reads; next: same key (hash chain); prev: counterpart; speed: how far it moved since, -1: not known; to: the draw of the next
// step it became, -1; keep: its state; more: first of the previous step's draws to run after it (then: the next of them); mesh: its
// vertices; kin (knext: hash chain): key without the triangles, lo / hi: where these are (a large model is drawn in parts, those in view)
typedef struct { uint8_t head[offsetof(typeof(st), vbuf)], tail[sizeof st - offsetof(typeof(st), blend_color)]; Range vbuf[16], ubuf[2][18], sbuf[2][16]; uint64_t tex[2][32]; NvnDescPool *tpool, *spool; float viewport[4], range[2]; int32_t scissor[4]; bool indexed; CmdRec r; } RdKeep;
typedef struct {
    RdDraw *d; int nd, capd;
    RdBlock *b; int nb, capb;
    RdKeep *k; int nk, capk;
    uint8_t *data; size_t used, cap;
    int32_t bix[4096], cix[4096], dix[4096];   // address / contents / key -> entry (open addressing; draws: chains)
    uint64_t lists[256]; int nl;
    int64_t t;
    int cam;                        // the camera's block, -1: no 3D scene (a menu, a loading screen: the HUD alone moves)
    int32_t cams[2][8]; int ncam[2]; // the camera blocks in order of use: scene and screen passes, shadow maps
} RdFrame;
static struct {
    RdFrame f[2], *cur, *old;
    bool run, open, on;             // run: lists run again; open: this frame has notes; on: rd_on
    float a;                        // the moment, 0 previous step .. 1 this one
    int di, at;                     // the draw being run again (1-based note, 0: none), next note
    bool lights;                    // the shadow maps are drawn for the moment too
    int gone;                       // or a draw of the previous step (1-based) whose object is not in this one any more
    struct { int32_t c, o; uint64_t seq; VkSpan s; } memo[4096];
    const NvnTexture *shown;
    uint32_t reads[2], streams;     // uniform blocks and vertex buffers the last draw reads (the others still hold an earlier object's)
    uint64_t n_gone, n_dark;        // dark: steps whose shadow maps were not drawn again
    uint64_t lost;                  // draws of a re-run that did not follow the notes
} rd;
static bool rd_on(void) {
    extern bool vi_redraw_on(void);
    if (!rd.cur) { rd.cur = &rd.f[0]; rd.old = &rd.f[1]; }
    if (!rd.open && !rd.run) rd.on = vi_redraw_on() && !backend_async_on();   // (changes in the game's menu, not within a frame)
    return rd.on;
}
static bool rd_tex(const NvnTexture *t) {   // screen-shaped, down to the bloom chain's last level, redrawn every frame (an effect that just began too)
    uint32_t h = t->width * 9u / 16;
    return t->width >= 24 && t->height && h + 8 >= (uint32_t)t->height && h <= (uint32_t)t->height + 8 && target_state(t->addr) >= 1;
}
static bool rd_pass(void) {
    int n = 0;
    for (int i = 0; i < st.rt.ncolor; i++) if (st.rt.color[i]) { if (!rd_tex(st.rt.color[i])) return false; n++; }
    if (st.rt.depth) return n ? rd_tex(st.rt.depth) : target_state(st.rt.depth->addr) >= 1;   // (depth only: a shadow map)
    return n > 0;
}
static void rd_note_list(uint64_t handle) {
    if (!rd_on() || rd.run) return;
    RdFrame *f = rd.cur;
    if (!rd.open) { rd.open = true; f->nd = f->nb = f->nl = f->nk = 0; f->used = 0; f->cam = -1; f->ncam[0] = f->ncam[1] = 0; memset(f->bix, 0xff, sizeof f->bix); memset(f->cix, 0xff, sizeof f->cix); memset(f->dix, 0xff, sizeof f->dix); }
    if (f->nl < 256) f->lists[f->nl] = handle;
    f->nl++;
}
static uint64_t rd_mix(uint64_t h, uint64_t v) { h = (h ^ v) * 0x9E3779B97F4A7C15ull; return h ^ h >> 29; }
static bool rd_depth_pass(void) { return st.rt.ncolor && !(st.channel_mask & 15); }   // the scene goes twice through the same targets: its depth, then its light
static uint64_t rd_key(const CmdRec *r, bool indexed, uint32_t streams, bool part) {   // part: with the triangles it draws
    const NvnTexture *c = st.rt.ncolor ? st.rt.color[0] : NULL, *d = st.rt.depth;
    uint64_t h = rd_mix((uint64_t)(uintptr_t)st.program, indexed | rd_depth_pass() << 1);
    h = rd_mix(h, c ? (uint64_t)c->width << 32 | c->height << 8 | (uint32_t)c->format : 1);
    h = rd_mix(h, d ? (uint64_t)d->width << 32 | d->height : 1);
    for (int i = 0; i < 2; i++) h = rd_mix(h, streams >> i & 1 ? st.vbuf[i].addr : 0);
    for (int i = 0; i < 6; i++) if (part || i < 2 || i > 3) h = rd_mix(h, r->x[i]);
    return h;
}
static bool rd_is_cam(const float *u, uint32_t size) {   // the scene's camera block (see framegen_watch)
    return size == 0x920 && u[10 * 4 + 2] == -1.0f && fabsf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2] - 1) < 0.01f && u[7 * 4] > 0 && u[8 * 4 + 1] > 0;
}
static int32_t rd_block(RdFrame *f, uint64_t addr, uint32_t size) {
    uint32_t i = (uint32_t)(rd_mix(addr, size) >> 40) & 4095;
    for (int n = 0; f->bix[i] >= 0 && n < 4096; n++, i = (i + 1) & 4095) {
        const RdBlock *b = &f->b[f->bix[i]];
        if (b->addr == addr && b->size == size && b->gen == gcopy_gen) return b->same;
    }
    if (f->nb >= 3500) return -1;
    if (f->nb == f->capb) f->b = realloc(f->b, sizeof *f->b * (size_t)(f->capb = f->capb ? f->capb * 2 : 1024));
    if (f->used + size > f->cap) f->data = realloc(f->data, f->cap = (f->used + size) * 2);
    memcpy(f->data + f->used, (const void *)(uintptr_t)addr, size);
    f->b[f->nb] = (RdBlock){addr, gcopy_gen, 0, size, (uint32_t)f->used, -1, -1, f->nb, false};
    {
        const uint64_t *q = (const uint64_t *)(f->data + f->used);
        uint64_t h = size;
        for (uint32_t k = 0; k < size / 8; k++) h = (h ^ q[k]) * 0x9E3779B97F4A7C15ull, h ^= h >> 32;
        f->b[f->nb].hash = h;
        uint32_t j = (uint32_t)(h >> 40) & 4095;
        while (f->cix[j] >= 0 && (f->b[f->cix[j]].hash != h || f->b[f->cix[j]].size != size)) j = (j + 1) & 4095;
        if (f->cix[j] >= 0) { f->b[f->nb].same = f->cix[j]; f->bix[i] = f->nb++; return f->cix[j]; }   // (its copy is not kept)
        f->cix[j] = f->nb;
    }
    f->used += (size + 15) & ~15u;
    return f->bix[i] = f->nb++;
}
static const float *rd_matrix(const RdFrame *f, const RdDraw *d) {   // its place in the world, 3 rows of 4: the first bone, or a rigid model's own
    int32_t b = d->blk[0][4], m = d->blk[0][1];
    if (b >= 0) return f->b[b].size >= 48 ? (const float *)(f->data + f->b[b].off) : NULL;
    return m >= 0 && f->b[m].size == 256 ? (const float *)(f->data + f->b[m].off) : NULL;
}
static void rd_note_draw(const CmdRec *r, bool indexed) {
    if (!rd.open || !rd_pass()) return;
    RdFrame *f = rd.cur;
    if (f->nd == f->capd) f->d = realloc(f->d, sizeof *f->d * (size_t)(f->capd = f->capd ? f->capd * 2 : 1024));
    RdDraw *d = &f->d[f->nd];
    d->key = rd_key(r, indexed, d->streams = (uint16_t)rd.streams, true);
    d->kin = 0; d->lo = d->hi = 0;
    if (indexed) d->kin = rd_key(r, true, d->streams, false), d->lo = r->x[3], d->hi = d->lo + r->x[2] * (r->x[1] == 1 ? 2 : r->x[1] == 0 ? 1 : 4);
    d->used = d->lod = d->late = false; d->prev = d->to = d->keep = d->more = -1; d->speed = -1;
    d->mesh = st.vbuf[0].addr;
    const NvnTexture *t0 = st.rt.ncolor ? st.rt.color[0] : NULL;
    d->pass = (t0 ? (uint32_t)t0->width << 8 ^ (uint32_t)t0->format << 24 ^ (uint32_t)st.rt.ncolor : 1) ^ (st.rt.depth ? (uint32_t)st.rt.depth->width << 1 : 0) ^ (uint32_t)rd_depth_pass() << 31;
    int view = 0;
    for (int s = 0; s < 2; s++) for (int k = 0; k < RD_UB; k++) {
        const Range *u = &st.ubuf[s][k];
        int32_t b = d->blk[s][k] = rd.reads[s] >> k & 1 && u->addr && u->size >= 16 && u->size <= 16384 ? rd_block(f, u->addr, (uint32_t)u->size) : -1;   // (bigger: material tables)
        if (b < 0 || f->b[b].size != 0x920) continue;
        int kind = !st.rt.ncolor && !rd_tex(st.rt.depth), n = 0;
        for (; n < f->ncam[kind] && f->cams[kind][n] != b; n++);
        if (n == f->ncam[kind] && n < 8) {
            f->cams[kind][f->ncam[kind]++] = b;
            f->b[b].light = kind;
            if (!kind && f->cam < 0 && rd_is_cam((const float *)(f->data + f->b[b].off), 0x920)) f->cam = b;
        }
        if (!s && !k) view = 1 + kind * 16 + n;
    }
    if (view && st.ds[0] && rd_matrix(f, d)) {   // (in the scene: may have to be drawn once more after it is gone, rd_gone)
        if (f->nk == f->capk) f->k = realloc(f->k, sizeof *f->k * (size_t)(f->capk = f->capk ? f->capk * 2 : 512));
        RdKeep *k = &f->k[f->nk];
        memcpy(k->head, &st, sizeof k->head); memcpy(k->tail, st.blend_color, sizeof k->tail);
        memcpy(k->vbuf, st.vbuf, sizeof k->vbuf); memcpy(k->ubuf, st.ubuf, sizeof k->ubuf); memcpy(k->sbuf, st.sbuf, sizeof k->sbuf); memcpy(k->tex, st.tex, sizeof k->tex);
        k->tpool = st.tpool; k->spool = st.spool;
        memcpy(k->viewport, st.viewport, 16); memcpy(k->range, st.depth_range, 8); memcpy(k->scissor, st.scissor, 16);
        k->indexed = indexed; k->r = *r;
        d->keep = f->nk++;
    }
    d->view = view;   // (the same model goes through each shadow map and the scene: never mixed up)
    uint32_t i = (uint32_t)(d->key >> 48) & 4095;
    d->next = f->dix[i];
    f->dix[i] = f->nd++;
}
static int rd_left(const RdFrame *f, const RdDraw *d, bool old) {   // draws like this one still without a counterpart
    int n = 0;
    for (int32_t j = f->dix[(d->key >> 48) & 4095]; j >= 0; j = f->d[j].next)
        n += f->d[j].key == d->key && f->d[j].view == d->view && (old ? !f->d[j].used : f->d[j].prev < 0);
    return n;
}
// Where the draw is: 1 a model (its first matrix, 3 rows of 4), 2 a piece of the HUD (pictures: projection, then the matrix; texts:
// the two multiplied; 1280 x 720 units), 0 not known.
static int rd_pos(const RdFrame *f, const RdDraw *d, float p[3]) {
    int32_t h = d->blk[0][0];
    const float *m = d->view ? rd_matrix(f, d) : NULL;
    int kind = m ? 1 : 0;
    if (m);
    else if (h >= 0 && !d->view && (f->b[h].size == 560 || f->b[h].size == 128)) {
        m = (const float *)(f->data + f->b[h].off);
        if (!(fabsf(m[14] + 1) < 1e-3f)) return 0;   // (a perspective: not a screen pass)
        if (f->b[h].size == 560) m += 16;
        kind = 2;
    }
    if (m) p[0] = m[3], p[1] = m[7], p[2] = kind == 1 ? m[11] : 0;
    if (kind == 2 && f->b[h].size == 128) p[0] /= 1.5446f, p[1] /= 2.7466f;   // (the HUD's projection)
    return kind;
}
static float rd_turned(const RdFrame *c, const RdDraw *d, const RdFrame *o, const RdDraw *e) {   // how differently two models are turned, squared; -1: one is the mirror image of the other (a left and a right boot)
    const float *a = rd_matrix(c, d), *b = rd_matrix(o, e);
    float q = 0, u = a[0] * (a[5] * a[10] - a[6] * a[9]) - a[1] * (a[4] * a[10] - a[6] * a[8]) + a[2] * (a[4] * a[9] - a[5] * a[8]);
    float v = b[0] * (b[5] * b[10] - b[6] * b[9]) - b[1] * (b[4] * b[10] - b[6] * b[8]) + b[2] * (b[4] * b[9] - b[5] * b[8]);
    if (u * v < 0) return -1;
    for (int i = 0; i < 12; i++) if (i % 4 != 3) q += (a[i] - b[i]) * (a[i] - b[i]);
    return q;
}
static void rd_pair_blocks(RdFrame *c, const RdFrame *o, const RdDraw *d, const RdDraw *e) {
    // Blocks are paired once for all the draws that share them: every draw then sees the same camera, even one without a
    // counterpart, and an object lands on the same depth in each of its passes. Contents that did not change win.
    for (int s = 0; s < 2; s++) for (int k = 0; k < RD_UB; k++) {
        int32_t x = d->blk[s][k], y = e->blk[s][k];
        if (x < 0 || y < 0 || c->b[x].size != o->b[y].size || c->b[x].size == 0x920) continue;
        if (c->b[x].prev < 0 || c->b[x].hash == o->b[y].hash) c->b[x].prev = y;
    }
}
// What was in the previous step and is not in this one: mostly what the turning camera leaves behind. The game's culling is
// right for its own two pictures, but in between those things are still in view: they are drawn too, after the draw they followed.
static int32_t rd_kix[4096];   // kin -> this step's draws
static bool rd_covered(const RdFrame *c, const RdFrame *o, RdDraw *e) {   // this step draws all its triangles, maybe cut in other parts; else lo, hi: what is missing (twice the same see-through triangles would show)
    int32_t m = e->blk[0][e->blk[0][4] >= 0 ? 4 : 1];
    uint64_t lo = e->lo, hi = e->hi;
    if (!e->kin) return false;
    for (bool more = true; more && lo < hi;) {
        more = false;
        hi = e->hi;
        for (int32_t i = rd_kix[(e->kin >> 48) & 4095]; i >= 0; i = c->d[i].knext) {
            const RdDraw *d = &c->d[i];
            if (d->kin != e->kin || d->view != e->view || d->pass != e->pass || d->hi <= lo || d->lo >= hi) continue;
            int32_t n = d->blk[0][d->blk[0][4] >= 0 ? 4 : 1];
            if ((m < 0) != (n < 0) || m >= 0 && c->b[n].prev != m && c->b[n].hash != o->b[m].hash) continue;   // (another object)
            if (d->lo > lo) { hi = d->lo; continue; }
            lo = d->hi; more = true;
        }
    }
    if (lo >= e->hi) return true;
    e->lo = lo; e->hi = hi;
    return false;
}
static bool rd_same_detail(const RdFrame *c, const RdFrame *o, const RdDraw *e) {   // other parts of its object are drawn as before: it is in the same level of detail
    int slot = e->blk[0][4] >= 0 ? 4 : 1;
    for (int j = 0; j < o->nd; j++) {
        const RdDraw *q = &o->d[j];
        if (q->view == e->view && q->used && q->blk[0][slot] == e->blk[0][slot] && c->d[q->to].key == q->key) return true;
    }
    return false;
}
static void rd_gone(RdFrame *c, RdFrame *o) {
    for (int i = 0; i < o->nb; i++) o->b[i].next = -1;
    for (int i = 0; i < c->nb; i++) if (c->b[i].prev >= 0) o->b[c->b[i].prev].next = i;
    static struct { float p[3]; uint64_t mesh; int32_t was; int view; } *p; static int cap;   // what is new or in another level of detail (same vertices, other triangles): the old one is not gone
    int n = 0;
    if (cap < c->nd) p = realloc(p, sizeof *p * (size_t)(cap = c->nd + 512));
    for (int i = 0; i < c->nd; i++) {
        const RdDraw *d = &c->d[i];
        if (d->prev >= 0 && !d->lod || rd_pos(c, d, p[n].p) != 1) continue;
        p[n].mesh = d->mesh; p[n].view = d->view;
        p[n++].was = d->lod ? o->d[d->prev].blk[0][d->blk[0][4] >= 0 ? 4 : 1] : -1;
    }
    int32_t last = -1;
    for (int j = 0; j < o->nd; j++) {
        RdDraw *e = &o->d[j];
        float q[3];
        e->more = -1;
        if (e->used) {
            last = e->to;
            if (c->d[last].key == e->key || c->d[last].lod && !rd_same_detail(c, o, e)) continue;
        }
        if (rd_covered(c, o, e)) continue;
        if (e->keep < 0 || rd_pos(o, e, q) != 1) continue;
        int32_t at = last;
        for (int k = j + 1; k < o->nd && (at < 0 || c->d[at].pass != e->pass || c->d[at].view != e->view); k++)   // (the first of its pass: after the next one still there)
            if (o->d[k].used && o->d[k].pass == e->pass && o->d[k].view == e->view) at = o->d[k].to;
        if (at < 0 || c->d[at].pass != e->pass || c->d[at].view != e->view) continue;
        bool there = false;
        int32_t place = e->blk[0][e->blk[0][4] >= 0 ? 4 : 1];
        for (int i = 0; !e->used && i < n && !there; i++)
            there = p[i].mesh == e->mesh && p[i].view == e->view && (p[i].was == place || e->blk[0][4] >= 0 && fabsf(p[i].p[0] - q[0]) + fabsf(p[i].p[1] - q[1]) + fabsf(p[i].p[2] - q[2]) < 2);
        if (there && !rd_same_detail(c, o, e)) continue;
        e->more = c->d[at].more;
        c->d[at].more = j;
    }
}
static void rd_match(RdFrame *c, RdFrame *o, int turn) {   // 0: what stayed where it was; 1: what moved
    for (int i = 0; i < c->nd; i++) {
        RdDraw *d = &c->d[i];
        if (d->prev >= 0) continue;
        float m[3], n[3];
        int kind = rd_pos(c, d, m);
        if (kind == 2 || turn && !kind && rd_left(c, d, false) != rd_left(o, d, true)) continue;   // (the HUD: rd_hud; no place known: in order, when none came or went)
        float best = 1e30f, step = 0;
        for (int32_t j = o->dix[(d->key >> 48) & 4095]; j >= 0; j = o->d[j].next) {   // (newest first: on a tie the oldest wins)
            const RdDraw *e = &o->d[j];
            if (e->key != d->key || e->view != d->view || e->used) continue;
            float q = 0, reach = 0.05f, turned = 0;
            if (kind && rd_pos(o, e, n) == kind) {
                float x = m[0] - n[0], y = m[1] - n[1], z = m[2] - n[2];
                q = x * x + y * y + z * z;
                turned = rd_turned(c, d, o, e);
                if (turned < 0) continue;
                if (turn) reach = e->speed < 0 ? 24 : 2 * e->speed + 8;   // (what stood still does not jump)
                if (reach > RD_NEAR) reach = RD_NEAR;
            } else if (!turn) {   // (no model matrix: the same contents)
                for (int s = 0; s < 2 && !q; s++) for (int k = 0; k < RD_UB; k++) {
                    int32_t x = d->blk[s][k], y = e->blk[s][k];
                    if (x >= 0 && y >= 0 && c->b[x].size != 0x920 && c->b[x].hash != o->b[y].hash) { q = 1; break; }
                }
            }
            if (q <= reach * reach && q + turned * 10 <= best) { best = q + turned * 10; step = q; d->prev = j; }   // (a half turn weighs as much as 9 units)
        }
        if (d->prev < 0) continue;
        o->d[d->prev].used = true; o->d[d->prev].to = i;
        d->speed = sqrtf(step);
        rd_pair_blocks(c, o, d, &o->d[d->prev]);
    }
}
static void rd_match_kin(RdFrame *c, RdFrame *o) {   // the same model: first with other parts of it in view, then in another level of detail
    static int32_t *left; static int cap;
    int n = 0;
    if (cap < o->nd) left = realloc(left, sizeof *left * (size_t)(cap = o->nd + 512));
    for (int j = 0; j < o->nd; j++) if (!o->d[j].used && o->d[j].kin) left[n++] = j;
    memset(rd_kix, 0xff, sizeof rd_kix);
    for (int i = c->nd - 1; i >= 0; i--) { RdDraw *d = &c->d[i]; if (d->kin) { int32_t *x = &rd_kix[(d->kin >> 48) & 4095]; d->knext = *x; *x = i; } }
    for (int lod = 0; lod < 2; lod++) for (int i = 0; i < c->nd && n; i++) {
        RdDraw *d = &c->d[i];
        float m[3], p[3], best = 1e30f, step = 0;
        if (d->prev >= 0 || !d->kin || rd_pos(c, d, m) != 1) continue;
        int slot = d->blk[0][4] >= 0 ? 4 : 1;
        for (int k = 0; k < n; k++) {
            const RdDraw *e = &o->d[left[k]];
            if (e->used || (lod ? e->mesh != d->mesh || e->pass != d->pass : e->kin != d->kin) || e->view != d->view || rd_pos(o, e, p) != 1) continue;
            if (lod && (e->blk[0][slot] < 0 || slot == 1 && e->blk[0][4] >= 0 || c->b[d->blk[0][slot]].size != o->b[e->blk[0][slot]].size)) continue;
            float x = m[0] - p[0], y = m[1] - p[1], z = m[2] - p[2], q = x * x + y * y + z * z, turned = rd_turned(c, d, o, e), reach = e->speed < 0 ? 24 : 2 * e->speed + 8;
            if (reach > RD_NEAR) reach = RD_NEAR;
            if (turned >= 0 && q <= reach * reach && q + turned * 10 < best) { best = q + turned * 10; step = q; d->prev = left[k]; }
        }
        if (d->prev < 0) continue;
        RdDraw *e = &o->d[d->prev];
        e->used = true; e->to = i;
        d->speed = sqrtf(step);
        d->lod = lod;
        if (!lod) rd_pair_blocks(c, o, d, e);
        else if (c->b[d->blk[0][slot]].prev < 0) c->b[d->blk[0][slot]].prev = e->blk[0][slot];   // (other shaders: only its place is comparable)
    }
}
// The HUD's pieces look alike (every marker over the scene is made of the same ones) but are always drawn in the same order: the
// two steps' lists are laid side by side like two versions of a text, what came or went left out, for the least movement.
enum { RD_HUD = 400 };
typedef struct { int d; uint64_t key; float x, y, c[8]; } RdPiece;
static int rd_pieces(const RdFrame *f, RdPiece *p) {
    int n = 0;
    float m[3];
    for (int i = 0; i < f->nd && n < RD_HUD; i++) {
        const RdDraw *d = &f->d[i];
        if (d->view || d->prev >= 0 && f == rd.cur || d->used && f == rd.old || rd_pos(f, d, m) != 2) continue;
        int32_t b = d->blk[1][0];
        p[n] = (RdPiece){.d = i, .key = d->key, .x = m[0], .y = m[1]};
        if (b >= 0 && f->b[b].size >= 128) memcpy(p[n].c, f->data + f->b[b].off + (f->b[b].size == 144 ? 0 : 64), 32);   // (its colours)
        n++;
    }
    return n;
}
static void rd_hud(RdFrame *c, RdFrame *o) {
    static RdPiece a[RD_HUD], b[RD_HUD];
    static float s[RD_HUD + 1][RD_HUD + 1];   // the best score for the first i and j pieces
    static uint8_t go[RD_HUD + 1][RD_HUD + 1];
    int n = rd_pieces(c, a), m = rd_pieces(o, b);
    // (two markers that swapped places in the list: the second is found among what is left)
    for (int turn = 0; turn < 4 && n && m; turn++, n = rd_pieces(c, a), m = rd_pieces(o, b)) {
        for (int i = 1; i <= n; i++) for (int j = 1; j <= m; j++) {
            const RdPiece *x = &a[i - 1], *y = &b[j - 1];
            float v = s[i - 1][j] >= s[i][j - 1] ? s[i - 1][j] : s[i][j - 1];
            go[i][j] = s[i - 1][j] >= s[i][j - 1] ? 1 : 2;
            if (x->key == y->key) {
                float l = hypotf(x->x - y->x, x->y - y->y), q = 0;
                for (int k = 0; k < 8; k++) q += fabsf(x->c[k] - y->c[k]);
                if (l < (turn ? 130 : 260)) {
                    float w = s[i - 1][j - 1] + 10 - l * 0.03f - (q < 1 ? q : 1) * 5;
                    if (w >= v) v = w, go[i][j] = 3;
                }
            }
            s[i][j] = v;
        }
        for (int i = n, j = m; i > 0 && j > 0;) {
            if (go[i][j] == 1) { i--; continue; }
            if (go[i][j] == 2) { j--; continue; }
            i--; j--;
            RdDraw *d = &c->d[a[i].d], *e = &o->d[b[j].d];
            d->prev = b[j].d; e->used = true; e->to = a[i].d;
            d->speed = hypotf(a[i].x - b[j].x, a[i].y - b[j].y);
            rd_pair_blocks(c, o, d, e);
        }
    }
    for (int i = 0; i < n; i++) {   // new: a piece that changed, at the same place or where its neighbours came from; or a new marker, which appears with its step (over a turning view it has no place before)
        RdDraw *d = &c->d[a[i].d];
        if (d->prev >= 0) continue;
        int32_t h = d->blk[0][0];
        float best = 40, mx = 0, my = 0;
        for (int k = 1; k < 9 && !mx && !my; k++) {
            int w = a[i].d + (k & 1 ? k / 2 + 1 : -k / 2);
            float p[3], q[3];
            if (w < 0 || w >= c->nd || c->d[w].prev < 0 || rd_pos(c, &c->d[w], p) != 2 || hypotf(p[0] - a[i].x, p[1] - a[i].y) > 100) continue;
            if (rd_pos(o, &o->d[c->d[w].prev], q) == 2) mx = p[0] - q[0], my = p[1] - q[1];
        }
        for (int j = 0; j < m; j++) {
            const RdDraw *e = &o->d[b[j].d];
            float l = hypotf(a[i].x - b[j].x, a[i].y - b[j].y), l2 = hypotf(a[i].x - mx - b[j].x, a[i].y - my - b[j].y);
            if (l2 < l) l = l2;
            if (e->used || l >= best || c->b[h].size != o->b[e->blk[0][0]].size) continue;
            best = l; d->prev = b[j].d;
        }
        if (d->prev < 0) { d->late = true; continue; }
        o->d[d->prev].used = true; o->d[d->prev].to = a[i].d;
        if (c->b[h].prev < 0) c->b[h].prev = o->d[d->prev].blk[0][0];
    }
}
static void rd_pair(void) {
    RdFrame *c = rd.cur, *o = rd.old;
    // First what did not move: a tree coming into view must not take the place of its neighbour.
    rd_match(c, o, 0);
    rd_match(c, o, 1);
    rd_match_kin(c, o);
    rd_hud(c, o);
    rd.lights = c->ncam[1] && c->ncam[1] == o->ncam[1];
    for (int k = 0; k < 2; k++) if (c->ncam[k] == o->ncam[k])
        for (int i = 0; i < c->ncam[k]; i++) c->b[c->cams[k][i]].prev = o->cams[k][i];
    if (c->cam >= 0) c->b[c->cam].prev = o->cam;
    rd.n_dark += c->cam >= 0 && !rd.lights;
    rd_gone(c, o);
}
static void rd_mul34(const float *p, const float (*v)[4], float *o) {   // o = p * v (v: 3 rows, the 4th is 0 0 0 1)
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++)
        o[i * 4 + j] = p[i * 4] * v[0][j] + p[i * 4 + 1] * v[1][j] + p[i * 4 + 2] * v[2][j] + (j == 3 ? p[i * 4 + 3] : 0);
}
// A shadow map's camera (a perspective fitted to the view) goes straight, like the matrix the scene looks the map up with. The
// map's own shaders apply the view then the projection: made again so that both give that same matrix, or things shade themselves.
static void rd_light(float *o) {   // rows 0-2 view, 3-6 view projection, 7-10 projection, 11-13 inverse view
    double v[9], c[9], w[12];
    for (int i = 0; i < 9; i++) v[i] = o[i / 3 * 4 + i % 3];
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) {
        int a = (i + 1) % 3, b = (i + 2) % 3, x = (j + 1) % 3, y = (j + 2) % 3;
        c[j * 3 + i] = v[a * 3 + x] * v[b * 3 + y] - v[a * 3 + y] * v[b * 3 + x];
    }
    double det = v[0] * c[0] + v[1] * c[3] + v[2] * c[6];
    if (!(fabs(det) > 1e-9)) return;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) w[i * 4 + j] = c[i * 3 + j] / det;
        w[i * 4 + 3] = -(w[i * 4] * o[3] + w[i * 4 + 1] * o[7] + w[i * 4 + 2] * o[11]);
    }
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) {
        const float *m = o + 12 + i * 4;
        o[28 + i * 4 + j] = (float)(m[0] * w[j] + m[1] * w[4 + j] + m[2] * w[8 + j] + (j == 3 ? m[3] : 0));
    }
    for (int i = 0; i < 12; i++) o[44 + i] = (float)w[i];
}
static void rd_blend(const float *a, const float *b, float *o, uint32_t size, bool light) {
    int n = (int)(size / 4);
    float t = rd.a;
    if (!light && rd_is_cam(b, size) && rd_is_cam(a, size)) {
        for (int i = 0; i < n; i++) { float d = b[i] - a[i]; o[i] = isfinite(d) && fabsf(b[i]) > 1e-20f ? a[i] + d * t : b[i]; }
        extern bool fg_cam_mid(const float *a, const float *b, float t, float o[4][4]);
        float v[4][4];
        if (!fg_cam_mid(a, b, t, v)) { memcpy(o, b, size); return; }
        memcpy(o, v, 48);
        rd_mul34(o + 28, (const float (*)[4])v, o + 12);
        if (!rd.lights) memcpy(o + 168, b + 168, 128);   // (a map drawn for this step is looked up with this step's matrices)
        for (int i = 0; i < 3; i++) {   // inverse view: transpose, camera position
            for (int j = 0; j < 3; j++) o[44 + i * 4 + j] = v[j][i];
            o[44 + i * 4 + 3] = -(v[0][i] * v[0][3] + v[1][i] * v[1][3] + v[2][i] * v[2][3]);
        }
        return;
    }
    for (int i = 0; i < n; i++) {   // (integers read as floats are denormal or not finite: kept)
        uint32_t x, y;
        memcpy(&x, a + i, 4); memcpy(&y, b + i, 4);
        uint32_t ex = x >> 23 & 255, ey = y >> 23 & 255;
        bool num = x != y && (ex ? ex > 60 && ex < 160 : !(x << 1)) && (ey ? ey > 60 && ey < 160 : !(y << 1));
        if (num) o[i] = a[i] + (b[i] - a[i]) * t; else memcpy(o + i, &y, 4);
    }
    if (light && size == 0x920) rd_light(o);
}
// Half way in a straight line between two positions far apart in rotation a model is squashed: what turns goes around the axis of
// its movement instead (a swung roller, a somersault). More than 150 degrees in one step (a wheel, a new pose) could be either way
// round: it keeps this step's rotation, a model of its own still moves between the two places, a bone follows the bone before it.
static float rd_cos(const float *a, const float *b) {   // of the angle between two matrices (3 rows of 4)
    float d = 0, x = 0, y = 0;
    for (int i = 0; i < 12; i++) if (i % 4 != 3) d += a[i] * b[i], x += a[i] * a[i], y += b[i] * b[i];
    return x > 0 && y > 0 ? (3 * d / sqrtf(x * y) - 1) / 2 : 1;
}
static void rd_axis(const double *n, double g, double *q) {   // the rotation by g around n
    double s = sin(g), k = cos(g);
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) q[i * 3 + j] = (i == j ? k : 0) + (1 - k) * n[i] * n[j] + (i == j ? 0 : s * ((j - i + 3) % 3 == 1 ? -n[3 - i - j] : n[3 - i - j]));
}
static bool rd_around(const float *a, const float *b, float t, float *o) {   // b = D a: that far along D, a turn around an axis and a little stretching; false: more than that
    double c[9], r[9], d[3], n[3], e[3], q[9], z[9], det;
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) {   // c: inverse of a's 3 x 3
        int u = (j + 1) % 3, v = (j + 2) % 3, x = (i + 1) % 3, y = (i + 2) % 3;
        c[i * 3 + j] = (double)a[u * 4 + x] * a[v * 4 + y] - (double)a[u * 4 + y] * a[v * 4 + x];
    }
    det = a[0] * c[0] + a[1] * c[3] + a[2] * c[6];
    if (!(fabs(det) > 1e-12)) return false;
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) r[i * 3 + j] = (b[i * 4] * c[j] + b[i * 4 + 1] * c[3 + j] + b[i * 4 + 2] * c[6 + j]) / det;
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++)
        if (!(fabs(r[i * 3] * r[j * 3] + r[i * 3 + 1] * r[j * 3 + 1] + r[i * 3 + 2] * r[j * 3 + 2] - (i == j)) < 0.3)) return false;
    n[0] = r[7] - r[5]; n[1] = r[2] - r[6]; n[2] = r[3] - r[1];
    double l = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]), g = atan2(l / 2, (r[0] + r[4] + r[8] - 1) / 2), dn = 0;
    if (!(l > 1e-3) || g > 2.62) return false;
    for (int i = 0; i < 3; i++) n[i] /= l;
    rd_axis(n, g, q);
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) z[i * 3 + j] = (i == j) + t * (q[i] * r[j] + q[3 + i] * r[3 + j] + q[6 + i] * r[6 + j] - (i == j));   // the stretching: what the turn leaves
    for (int i = 0; i < 3; i++) d[i] = b[i * 4 + 3] - (q[i * 3] * a[3] + q[i * 3 + 1] * a[7] + q[i * 3 + 2] * a[11]), dn += d[i] * n[i];
    for (int i = 0; i < 3; i++) d[i] -= dn * n[i];
    for (int i = 0; i < 3; i++) e[i] = (d[i] + (n[(i + 1) % 3] * d[(i + 2) % 3] - n[(i + 2) % 3] * d[(i + 1) % 3]) / tan(g / 2)) / 2;   // a point of the axis
    rd_axis(n, g * t, q);
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) c[i * 3 + j] = z[i * 3] * a[j] + z[i * 3 + 1] * a[4 + j] + z[i * 3 + 2] * a[8 + j];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) o[i * 4 + j] = (float)(q[i * 3] * c[j] + q[i * 3 + 1] * c[3 + j] + q[i * 3 + 2] * c[6 + j]);
        o[i * 4 + 3] = (float)(q[i * 3] * (a[3] - e[0]) + q[i * 3 + 1] * (a[7] - e[1]) + q[i * 3 + 2] * (a[11] - e[2]) + e[i] + t * dn * n[i]);
    }
    return true;
}
static bool rd_turn(const float *a, const float *b, float *o) {   // (o: half way in a straight line already) false: turned too far
    float c = rd_cos(a, b);
    return c > 0.998f || c > -0.87f && rd_around(a, b, rd.a, o) || c >= 0.5f;
}
static void rd_turns(const float *a, const float *b, float *o, uint32_t size, bool bones) {
    if (!bones) {
        if (rd_turn(a, b, o)) return;
        float t[3] = {o[3], o[7], o[11]};
        memcpy(o, b, size);
        o[3] = t[0]; o[7] = t[1]; o[11] = t[2];
        return;
    }
    int n = (int)(size / 48), base = -1;
    bool good[4096 / 12];
    for (int i = 0; i < n; i++) if ((good[i] = rd_turn(a + i * 12, b + i * 12, o + i * 12)) && base < 0) base = i;
    if (base < 0) { memcpy(o, b, size); return; }   // (all of it)
    for (int i = 0; i < n; i++) {
        const float *x = b + i * 12, *q = b + base * 12;
        if (good[i]) { base = i; continue; }
        // o[i] = o[base] * inverse(b[base]) * b[i]
        float c[9] = {q[5] * q[10] - q[6] * q[9], q[2] * q[9] - q[1] * q[10], q[1] * q[6] - q[2] * q[5],
                      q[6] * q[8] - q[4] * q[10], q[0] * q[10] - q[2] * q[8], q[2] * q[4] - q[0] * q[6],
                      q[4] * q[9] - q[5] * q[8], q[1] * q[8] - q[0] * q[9], q[0] * q[5] - q[1] * q[4]};
        float det = q[0] * c[0] + q[1] * c[3] + q[2] * c[6], m[12], *z = o + i * 12;
        if (!(fabsf(det) > 1e-12f)) { memcpy(z, x, 48); continue; }
        for (int u = 0; u < 3; u++) for (int v = 0; v < 4; v++) {
            m[u * 4 + v] = 0;
            for (int k = 0; k < 3; k++) m[u * 4 + v] += c[u * 3 + k] / det * (x[k * 4 + v] - (v == 3 ? q[k * 4 + 3] : 0));
        }
        const float *w = o + base * 12;
        for (int u = 0; u < 3; u++) for (int v = 0; v < 4; v++)
            z[u * 4 + v] = w[u * 4] * m[v] + w[u * 4 + 1] * m[4 + v] + w[u * 4 + 2] * m[8 + v] + (v == 3 ? w[u * 4 + 3] : 0);
    }
}
// Two blocks of the screen passes hold copies of the camera, some multiplied by the shadow maps' matrices: made again from the
// camera of the moment, or the shadows would slide on the ground while the view turns.
static float rd_mid[0x920 / 4];   // the camera's block at this moment
static int rd_copy(const float *b, uint32_t size) {   // 1: effects (view, view projection, inverse); 2: shadows and lighting on the screen (inverse, shadow matrices x inverse)
    if (rd.cur->cam < 0 || size != 320 && size != 608) return 0;
    const float *c = (const float *)(rd.cur->data + rd.cur->b[rd.cur->cam].off), *x = size == 320 ? c : c + 44, *y = size == 320 ? b : b + 8;
    for (int i = 0; i < 12; i++) if (!(fabsf(x[i] - y[i]) <= 1e-3f * (1 + fabsf(x[i])))) return 0;
    return size == 320 ? 1 : 2;
}
static void rd_copy_at(int kind, float *o) {
    const float *m = rd_mid, *v = m + 44;   // (v: the inverse view, 3 rows; the 4th is 0 0 0 1)
    if (kind == 1) {
        memcpy(o, m, 48);
        memcpy(o + 32, m + 12, 64);
        for (int i = 0; i < 3; i++) { memcpy(o + 48 + i * 4, v + i * 4, 12); o[68 + i] = v[i * 4 + 3]; }
        memcpy(o + 64, m + 8, 12);
        return;
    }
    memcpy(o + 8, v, 48);
    rd_mul34(m + 168, (const float (*)[4])v, o + 40);
    rd_mul34(m + 184, (const float (*)[4])v, o + 56);
}
// The uniform block for the draw being run again; false: the game's own.
static bool rd_span(int stage, int idx, uint64_t size, VkSpan *out) {
    if (!rd.run || stage > 1 || idx < 0 || idx >= RD_UB || rd.di < 1 || rd.di > rd.cur->nd) return false;
    const RdDraw *d = rd.gone ? &rd.old->d[rd.gone - 1] : &rd.cur->d[rd.di - 1];
    int32_t c = d->blk[stage][idx];
    if (c < 0) return false;
    if (rd.gone) {   // (what it shares with the others is there at this moment too: the camera, the lights)
        const RdBlock *b = &rd.old->b[c];
        if (b->next < 0) {
            if (size > b->size) return false;
            *out = vk_transient_copy(rd.old->data + b->off, (b->size + 15) & ~15u, 256);
            return true;
        }
        c = b->next;
    }
    const RdBlock *cb = &rd.cur->b[c];
    int32_t o = cb->prev;
    if (size > cb->size) return false;
    const float *b = (const float *)(rd.cur->data + cb->off), *a = o >= 0 ? (const float *)(rd.old->data + rd.old->b[o].off) : NULL;
    if (a && !memcmp(a, b, cb->size)) a = NULL;
    if (!a) o = -1;
    uint64_t seq = vk_pending_seq();
    uint32_t i = (uint32_t)(rd_mix((uint64_t)(uint32_t)c << 32 | (uint32_t)o, 7) >> 40) & 4095;
    if (rd.memo[i].c == c + 1 && rd.memo[i].o == o && rd.memo[i].seq == seq) { *out = rd.memo[i].s; return true; }   // (one moment: rd_draw_at clears)
    VkSpan s = vk_transient((cb->size + 15) & ~15u, 256);
    int copy = rd_copy(b, cb->size);
    if (a || copy) {
        static float tmp[4096];   // (the mapped memory is slow to read back)
        if (a) rd_blend(a, b, tmp, cb->size, cb->light); else memcpy(tmp, b, cb->size);
        if (a && !stage && (idx == 4 || idx == 1 && cb->size == 256)) rd_turns(a, b, tmp, cb->size, idx == 4);
        if (copy) rd_copy_at(copy, tmp);
        memcpy(s.ptr, tmp, cb->size);
    } else memcpy(s.ptr, b, cb->size);
    rd.memo[i].c = c + 1; rd.memo[i].o = o; rd.memo[i].seq = seq; rd.memo[i].s = s;
    *out = s;
    return true;
}
// Commands of a re-run (exec_list): what must not happen twice is left out.
// (Inline uniform updates do run: they write the same bytes to the same place, and the blur passes read each in turn.)
static bool rd_cmd(const CmdRec *r) {
    switch (r->op) {
    case CMD_DISPATCH: case CMD_FENCE_SYNC: case CMD_RESET_COUNTER: case CMD_REPORT_COUNTER:
    case CMD_COPY_BUFFER_TO_TEXTURE: case CMD_COPY_TEXTURE_TO_BUFFER: case CMD_COPY_BUFFER_TO_BUFFER: return false;
    case CMD_CLEAR_COLOR: case CMD_CLEAR_DEPTH_STENCIL: return rd_pass();
    case CMD_CLEAR_TEXTURE: { const NvnTexture *t = (const NvnTexture *)(uintptr_t)*(const uint64_t *)r->extra; return t && rd_tex(t); }
    case CMD_COPY_TEXTURE_TO_TEXTURE: case CMD_DOWNSAMPLE: {
        const NvnTexture *t = (const NvnTexture *)(uintptr_t)((const TexRefRec *)r->extra)[1].tex;
        return t && rd_tex(t);
    }
    }
    return true;
}
static bool rd_rerun_draw(const CmdRec *r, bool indexed) {   // false: not drawn again
    if (st.rt.ncolor == 1 && st.rt.color[0] == rd.shown) { rd.di = 0; return true; }   // (the last copy to the window's texture)
    if (!rd_pass()) return false;
    if (rd.at < rd.cur->nd && rd.cur->d[rd.at].key == rd_key(r, indexed, rd.cur->d[rd.at].streams, true)) rd.di = ++rd.at;
    else {
        rd.lost++; rd.di = 0; rd.at++;
    }
    if (rd.di && rd.a < 1 && rd.cur->d[rd.di - 1].late) return false;
    return true;
}
static void rd_run_gone(void) {   // after the draw rd.di: what is gone from this step (rd_gone)
    if (!rd.di || rd.a >= 1 || rd.cur->d[rd.di - 1].more < 0) return;
    typeof(st) keep = st;
    for (int32_t j = rd.cur->d[rd.di - 1].more; j >= 0; j = rd.old->d[j].more) {
        RdKeep *k = &rd.old->k[rd.old->d[j].keep];
        memcpy(&st, k->head, sizeof k->head); memcpy((char *)&st + offsetof(typeof(st), blend_color), k->tail, sizeof k->tail);
        st.rt = keep.rt; st.rt_dirty = keep.rt_dirty;
        memcpy(st.vbuf, k->vbuf, sizeof k->vbuf); memcpy(st.ubuf, k->ubuf, sizeof k->ubuf); memcpy(st.sbuf, k->sbuf, sizeof k->sbuf); memcpy(st.tex, k->tex, sizeof k->tex);
        st.tpool = k->tpool; st.spool = k->spool;
        memcpy(st.viewport, k->viewport, 16); memcpy(st.depth_range, k->range, 8); memcpy(st.scissor, k->scissor, 16);
        rd.gone = j + 1;
        g_set_gen++;
        CmdRec part = k->r;
        if (k->indexed && rd.old->d[j].hi > rd.old->d[j].lo) {
            int size = part.x[1] == 1 ? 2 : part.x[1] == 0 ? 1 : 4;
            part.x[3] = rd.old->d[j].lo; part.x[2] = (rd.old->d[j].hi - rd.old->d[j].lo) / size;
        }
        draw_(&part, k->indexed);
        keep.rt_dirty = st.rt_dirty;
        rd.n_gone++;
    }
    rd.gone = 0;
    st = keep;
    g_set_gen++;
}
// ---- device.c backend_present
int rd_ready(void) {   // this frame and the one before can be put in between; 0: no, -1: a cut
    if (!rd_on() || !rd.open || !rd.old->nd || rd.cur->nl > 256 || rd.cur->t - rd.old->t > 150000000 || rd.cur->t <= rd.old->t) return 0;
    extern bool fg_cut(const float *a, const float *b);
    if (rd.cur->cam < 0 || rd.old->cam < 0) return rd.cur->cam < 0 && rd.old->cam < 0 ? 1 : -1;
    return fg_cut((const float *)(rd.old->data + rd.old->b[rd.old->cam].off), (const float *)(rd.cur->data + rd.cur->b[rd.cur->cam].off)) ? -1 : 1;
}
void rd_time(int64_t t) { if (rd_on() && rd.open) rd.cur->t = t; }
int64_t rd_old_time(void) { return rd.old->t; }
void rd_begin(void) { rd_pair(); }
void rd_draw_at(NvnTexture *shown, float a) {   // (exec lock held) the frame at that moment, into the game's own targets
    rd.a = a;
    memset(rd.memo, 0, sizeof rd.memo);
    if (rd.cur->cam >= 0) {
        const RdBlock *b = &rd.cur->b[rd.cur->cam];
        const float *now = (const float *)(rd.cur->data + b->off);
        if (b->prev >= 0) rd_blend((const float *)(rd.old->data + rd.old->b[b->prev].off), now, rd_mid, 0x920, false); else memcpy(rd_mid, now, 0x920);
    }
    typeof(st) keep = st;
    bool off = g_render_off;
    rd.run = true; rd.shown = shown; rd.di = rd.at = 0;
    alias_epoch++;
    exec_start_seq = vk_pending_seq();
    in_execute = true;
    vk_end_pass();
    st.rt_dirty = true;
    for (int i = 0; i < rd.cur->nl; i++) exec_list(rd.cur->lists[i], 0);
    in_execute = false;
    vk_end_pass();
    rd.run = false;
    g_render_off = off;
    st = keep;
    st.rt_dirty = true;
    g_set_gen++;
}
void rd_end(void) {   // the frame is over: it becomes the previous one (a left-out frame: the older one stays)
    if (!rd_on() || !rd.open) return;
    rd.open = false;
    if (!rd.cur->nd) return;
    RdFrame *t = rd.old; rd.old = rd.cur; rd.cur = t;
    for (int i = 0; i < rd.old->nd; i++) rd.old->d[i].used = false;
}
void rd_drop(void) { rd.open = false; }   // (tests: this frame is not kept)
uint64_t rd_lost(void) { uint64_t n = rd.lost; rd.lost = 0; return n; }
int rd_draws(void) { return rd.cur->nd; }
uint64_t rd_n_dark(void) { uint64_t n = rd.n_dark; rd.n_dark = 0; return n; }
uint64_t rd_n_gone(void) { uint64_t n = rd.n_gone; rd.n_gone = 0; return n; }
