// BC4, BC5, BC6H and BC7 blocks to plain texels (bcdec.h). From the format's specification (Khronos Data Format, "RGTC" and "BPTC").
#include "bcdec.h"
#include <string.h>

uint32_t bcdec_block_bytes(BcDecKind k) { return k == BCDEC_BC4U || k == BCDEC_BC4S ? 8 : 16; }
uint32_t bcdec_texel_bytes(BcDecKind k) { return k <= BCDEC_BC4S ? 1 : k <= BCDEC_BC5S ? 2 : k <= BCDEC_BC6U ? 8 : 4; }

// ------------------------------------------------------------------ BC4 / BC5
static void bc4(const uint8_t *b, uint8_t *o, int step, bool sgn) {
    int v[8];
    if (sgn) {
        int a = (int8_t)b[0], c = (int8_t)b[1], a1 = a < -127 ? -127 : a, c1 = c < -127 ? -127 : c;
        v[0] = a1; v[1] = c1;
        // (rounded to the nearest: the hardware keeps more bits than this 8-bit result)
#define RD(n, d) ((n) >= 0 ? ((n) + (d) / 2) / (d) : -((-(n) + (d) / 2) / (d)))
        if (a > c) for (int i = 1; i < 7; i++) v[i + 1] = RD((7 - i) * a1 + i * c1, 7);
        else { for (int i = 1; i < 5; i++) v[i + 1] = RD((5 - i) * a1 + i * c1, 5); v[6] = -127; v[7] = 127; }
    } else {
        int a = b[0], c = b[1]; v[0] = a; v[1] = c;
        if (a > c) for (int i = 1; i < 7; i++) v[i + 1] = RD((7 - i) * a + i * c, 7);
        else { for (int i = 1; i < 5; i++) v[i + 1] = RD((5 - i) * a + i * c, 5); v[6] = 0; v[7] = 255; }
    }
    uint64_t x = 0;
    for (int i = 0; i < 6; i++) x |= (uint64_t)b[2 + i] << (8 * i);
    for (int i = 0; i < 16; i++, x >>= 3) o[i * step] = (uint8_t)v[x & 7];
}

// ------------------------------------------------------------------ BC6H / BC7: the shared tables
// which subset each texel belongs to: 2 subsets (one bit a texel), 3 subsets (two bits a texel); texel 0 in the lowest bits
static const uint16_t P2[64] = {
    0xCCCC, 0x8888, 0xEEEE, 0xECC8, 0xC880, 0xFEEC, 0xFEC8, 0xEC80, 0xC800, 0xFFEC, 0xFE80, 0xE800, 0xFFE8, 0xFF00, 0xFFF0, 0xF000,
    0xF710, 0x008E, 0x7100, 0x08CE, 0x008C, 0x7310, 0x3100, 0x8CCE, 0x088C, 0x3110, 0x6666, 0x366C, 0x17E8, 0x0FF0, 0x718E, 0x399C,
    0xAAAA, 0xF0F0, 0x5A5A, 0x33CC, 0x3C3C, 0x55AA, 0x9696, 0xA55A, 0x73CE, 0x13C8, 0x324C, 0x3BDC, 0x6996, 0xC33C, 0x9966, 0x0660,
    0x0272, 0x04E4, 0x4E40, 0x2720, 0xC936, 0x936C, 0x39C6, 0x639C, 0x9336, 0x9CC6, 0x817E, 0xE718, 0xCCF0, 0x0FCC, 0x7744, 0xEE22};
static const uint32_t P3[64] = {
    0xAA685050, 0x6A5A5040, 0x5A5A4200, 0x5450A0A8, 0xA5A50000, 0xA0A05050, 0x5555A0A0, 0x5A5A5050, 0xAA550000, 0xAA555500, 0xAAAA5500, 0x90909090, 0x94949494,
    0xA4A4A4A4, 0xA9A59450, 0x2A0A4250, 0xA5945040, 0x0A425054, 0xA5A5A500, 0x55A0A0A0, 0xA8A85454, 0x6A6A4040, 0xA4A45000, 0x1A1A0500, 0x0050A4A4, 0xAAA59090,
    0x14696914, 0x69691400, 0xA08585A0, 0xAA821414, 0x50A4A450, 0x6A5A0200, 0xA9A58000, 0x5090A0A8, 0xA8A09050, 0x24242424, 0x00AA5500, 0x24924924, 0x24499224,
    0x50A50A50, 0x500AA550, 0xAAAA4444, 0x66660000, 0xA5A0A5A0, 0x50A050A0, 0x69286928, 0x44AAAA44, 0x66666600, 0xAA444444, 0x54A854A8, 0x95809580, 0x96969600,
    0xA85454A8, 0x80959580, 0xAA141414, 0x96960000, 0xAAAA1414, 0xA05050A0, 0xA0A5A5A0, 0x96000000, 0x40804080, 0xA9A8A9A8, 0xAAAAAA44, 0x2A4A5254};
static const uint8_t A2[64] = {15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
    15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6, 6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15};
static const uint8_t A3a[64] = {3, 3, 15, 15, 8, 3, 15, 15, 8, 8, 6, 6, 6, 5, 3, 3, 3, 3, 8, 15, 3, 3, 6, 10, 5, 8, 8, 6, 8, 5, 15, 15,
    8, 15, 3, 5, 6, 10, 8, 15, 15, 3, 15, 5, 15, 15, 15, 15, 3, 15, 5, 5, 5, 8, 5, 10, 5, 10, 8, 13, 15, 12, 3, 3};
static const uint8_t A3b[64] = {15, 8, 8, 3, 15, 15, 3, 8, 15, 15, 15, 15, 15, 15, 15, 8, 15, 8, 15, 3, 15, 8, 15, 8, 3, 15, 6, 10, 15, 15, 10, 8,
    15, 3, 15, 10, 10, 8, 9, 10, 6, 15, 8, 15, 3, 6, 6, 8, 15, 3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3, 15, 15, 8};
static const uint8_t W2[4] = {0, 21, 43, 64}, W3[8] = {0, 9, 18, 27, 37, 46, 55, 64}, W4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
static const uint8_t *const WT[5] = {0, 0, W2, W3, W4};

typedef struct { uint64_t lo, hi; } Bits;
static uint32_t take(Bits *b, int n) {
    if (!n) return 0;
    uint32_t r = (uint32_t)(b->lo & ((1ull << n) - 1));
    b->lo = b->lo >> n | b->hi << (64 - n); b->hi >>= n;
    return r;
}
static int subset(int ns, int part, int i) { return ns == 1 ? 0 : ns == 2 ? P2[part] >> i & 1 : P3[part] >> (2 * i) & 3; }
static bool anchor(int ns, int part, int i) { return i == 0 || (ns == 2 && i == A2[part]) || (ns == 3 && (i == A3a[part] || i == A3b[part])); }

static void bc7(const uint8_t *src, uint8_t *o) {
    static const struct { uint8_t ns, pb, rb, isb, cb, ab, epb, spb, ib, ib2; } M[8] = {
        {3, 4, 0, 0, 4, 0, 1, 0, 3, 0}, {2, 6, 0, 0, 6, 0, 0, 1, 3, 0}, {3, 6, 0, 0, 5, 0, 0, 0, 2, 0}, {2, 6, 0, 0, 7, 0, 1, 0, 2, 0},
        {1, 0, 2, 1, 5, 6, 0, 0, 2, 3}, {1, 0, 2, 0, 7, 8, 0, 0, 2, 2}, {1, 0, 0, 0, 7, 7, 1, 0, 4, 0}, {2, 6, 0, 0, 5, 5, 1, 0, 2, 0}};
    Bits b; memcpy(&b, src, 16);
    int m = 0;
    while (m < 8 && !take(&b, 1)) m++;
    if (m == 8) { memset(o, 0, 64); return; }
    const int ns = M[m].ns, part = (int)take(&b, M[m].pb), rot = (int)take(&b, M[m].rb), isel = (int)take(&b, M[m].isb);
    int e[6][4];
    for (int c = 0; c < 3; c++) for (int i = 0; i < 2 * ns; i++) e[i][c] = (int)take(&b, M[m].cb);
    for (int i = 0; i < 2 * ns; i++) e[i][3] = M[m].ab ? (int)take(&b, M[m].ab) : 255;
    int cb = M[m].cb, ab = M[m].ab;
    if (M[m].epb || M[m].spb) {
        int p[6];
        if (M[m].epb) for (int i = 0; i < 2 * ns; i++) p[i] = (int)take(&b, 1);
        else for (int i = 0; i < ns; i++) p[2 * i] = p[2 * i + 1] = (int)take(&b, 1);
        for (int i = 0; i < 2 * ns; i++) { for (int c = 0; c < 3; c++) e[i][c] = e[i][c] << 1 | p[i]; if (ab) e[i][3] = e[i][3] << 1 | p[i]; }
        cb++; if (ab) ab++;
    }
    for (int i = 0; i < 2 * ns; i++) {
        for (int c = 0; c < 3; c++) { e[i][c] <<= 8 - cb; e[i][c] |= e[i][c] >> cb; }
        if (ab) { e[i][3] <<= 8 - ab; e[i][3] |= e[i][3] >> ab; }
    }
    uint8_t i1[16], i2[16];
    for (int i = 0; i < 16; i++) i1[i] = (uint8_t)take(&b, M[m].ib - anchor(ns, part, i));
    if (M[m].ib2) for (int i = 0; i < 16; i++) i2[i] = (uint8_t)take(&b, M[m].ib2 - (i == 0));
    for (int i = 0; i < 16; i++, o += 4) {
        int s = subset(ns, part, i), wc = WT[M[m].ib][i1[i]], wa = wc;
        if (M[m].ib2) { int w2 = WT[M[m].ib2][i2[i]]; if (isel) wc = w2; else wa = w2; }
        for (int c = 0; c < 4; c++) { int w = c == 3 ? wa : wc; o[c] = (uint8_t)(((64 - w) * e[2 * s][c] + w * e[2 * s + 1][c] + 32) >> 6); }
        if (rot) { uint8_t t = o[3]; o[3] = o[rot - 1]; o[rot - 1] = t; }
    }
}

// BC6H's 14 layouts: which bit of which endpoint comes next. A field: endpoint value (0-3) * 3 + channel, first bit, last bit.
typedef struct { uint8_t f, hi, lo; } Fld;   // (hi < lo: the bits come in the reverse order, high bits first)
#define R0 0
#define G0 1
#define B0 2
#define R1 3
#define G1 4
#define B1 5
#define R2 6
#define G2 7
#define B2 8
#define R3 9
#define G3 10
#define B3 11
#define END {255, 0, 0}
static const struct { uint8_t code, two, tr, eb, dr, dg, db; Fld f[24]; } H[14] = {
    {0x00, 1, 1, 10, 5, 5, 5, {{G2, 4, 4}, {B2, 4, 4}, {B3, 4, 4}, {R0, 9, 0}, {G0, 9, 0}, {B0, 9, 0}, {R1, 4, 0}, {G3, 4, 4}, {G2, 3, 0}, {G1, 4, 0}, {B3, 0, 0}, {G3, 3, 0}, {B1, 4, 0}, {B3, 1, 1}, {B2, 3, 0}, {R2, 4, 0}, {B3, 2, 2}, {R3, 4, 0}, {B3, 3, 3}, END}},
    {0x01, 1, 1, 7, 6, 6, 6, {{G2, 5, 5}, {G3, 4, 4}, {G3, 5, 5}, {R0, 6, 0}, {B3, 0, 0}, {B3, 1, 1}, {B2, 4, 4}, {G0, 6, 0}, {B2, 5, 5}, {B3, 2, 2}, {G2, 4, 4}, {B0, 6, 0}, {B3, 3, 3}, {B3, 5, 5}, {B3, 4, 4}, {R1, 5, 0}, {G2, 3, 0}, {G1, 5, 0}, {G3, 3, 0}, {B1, 5, 0}, {B2, 3, 0}, {R2, 5, 0}, {R3, 5, 0}, END}},
    {0x02, 1, 1, 11, 5, 4, 4, {{R0, 9, 0}, {G0, 9, 0}, {B0, 9, 0}, {R1, 4, 0}, {R0, 10, 10}, {G2, 3, 0}, {G1, 3, 0}, {G0, 10, 10}, {B3, 0, 0}, {G3, 3, 0}, {B1, 3, 0}, {B0, 10, 10}, {B3, 1, 1}, {B2, 3, 0}, {R2, 4, 0}, {B3, 2, 2}, {R3, 4, 0}, {B3, 3, 3}, END}},
    {0x06, 1, 1, 11, 4, 5, 4, {{R0, 9, 0}, {G0, 9, 0}, {B0, 9, 0}, {R1, 3, 0}, {R0, 10, 10}, {G3, 4, 4}, {G2, 3, 0}, {G1, 4, 0}, {G0, 10, 10}, {G3, 3, 0}, {B1, 3, 0}, {B0, 10, 10}, {B3, 1, 1}, {B2, 3, 0}, {R2, 3, 0}, {B3, 0, 0}, {B3, 2, 2}, {R3, 3, 0}, {G2, 4, 4}, {B3, 3, 3}, END}},
    {0x0A, 1, 1, 11, 4, 4, 5, {{R0, 9, 0}, {G0, 9, 0}, {B0, 9, 0}, {R1, 3, 0}, {R0, 10, 10}, {B2, 4, 4}, {G2, 3, 0}, {G1, 3, 0}, {G0, 10, 10}, {B3, 0, 0}, {G3, 3, 0}, {B1, 4, 0}, {B0, 10, 10}, {B2, 3, 0}, {R2, 3, 0}, {B3, 1, 1}, {B3, 2, 2}, {R3, 3, 0}, {B3, 4, 4}, {B3, 3, 3}, END}},
    {0x0E, 1, 1, 9, 5, 5, 5, {{R0, 8, 0}, {B2, 4, 4}, {G0, 8, 0}, {G2, 4, 4}, {B0, 8, 0}, {B3, 4, 4}, {R1, 4, 0}, {G3, 4, 4}, {G2, 3, 0}, {G1, 4, 0}, {B3, 0, 0}, {G3, 3, 0}, {B1, 4, 0}, {B3, 1, 1}, {B2, 3, 0}, {R2, 4, 0}, {B3, 2, 2}, {R3, 4, 0}, {B3, 3, 3}, END}},
    {0x12, 1, 1, 8, 6, 5, 5, {{R0, 7, 0}, {G3, 4, 4}, {B2, 4, 4}, {G0, 7, 0}, {B3, 2, 2}, {G2, 4, 4}, {B0, 7, 0}, {B3, 3, 3}, {B3, 4, 4}, {R1, 5, 0}, {G2, 3, 0}, {G1, 4, 0}, {B3, 0, 0}, {G3, 3, 0}, {B1, 4, 0}, {B3, 1, 1}, {B2, 3, 0}, {R2, 5, 0}, {R3, 5, 0}, END}},
    {0x16, 1, 1, 8, 5, 6, 5, {{R0, 7, 0}, {B3, 0, 0}, {B2, 4, 4}, {G0, 7, 0}, {G2, 5, 5}, {G2, 4, 4}, {B0, 7, 0}, {G3, 5, 5}, {B3, 4, 4}, {R1, 4, 0}, {G3, 4, 4}, {G2, 3, 0}, {G1, 5, 0}, {G3, 3, 0}, {B1, 4, 0}, {B3, 1, 1}, {B2, 3, 0}, {R2, 4, 0}, {B3, 2, 2}, {R3, 4, 0}, {B3, 3, 3}, END}},
    {0x1A, 1, 1, 8, 5, 5, 6, {{R0, 7, 0}, {B3, 1, 1}, {B2, 4, 4}, {G0, 7, 0}, {B2, 5, 5}, {G2, 4, 4}, {B0, 7, 0}, {B3, 5, 5}, {B3, 4, 4}, {R1, 4, 0}, {G3, 4, 4}, {G2, 3, 0}, {G1, 4, 0}, {B3, 0, 0}, {G3, 3, 0}, {B1, 5, 0}, {B2, 3, 0}, {R2, 4, 0}, {B3, 2, 2}, {R3, 4, 0}, {B3, 3, 3}, END}},
    {0x1E, 1, 0, 6, 6, 6, 6, {{R0, 5, 0}, {G3, 4, 4}, {B3, 0, 0}, {B3, 1, 1}, {B2, 4, 4}, {G0, 5, 0}, {G2, 5, 5}, {B2, 5, 5}, {B3, 2, 2}, {G2, 4, 4}, {B0, 5, 0}, {G3, 5, 5}, {B3, 3, 3}, {B3, 5, 5}, {B3, 4, 4}, {R1, 5, 0}, {G2, 3, 0}, {G1, 5, 0}, {G3, 3, 0}, {B1, 5, 0}, {B2, 3, 0}, {R2, 5, 0}, {R3, 5, 0}, END}},
    {0x03, 0, 0, 10, 10, 10, 10, {{R0, 9, 0}, {G0, 9, 0}, {B0, 9, 0}, {R1, 9, 0}, {G1, 9, 0}, {B1, 9, 0}, END}},
    {0x07, 0, 1, 11, 9, 9, 9, {{R0, 9, 0}, {G0, 9, 0}, {B0, 9, 0}, {R1, 8, 0}, {R0, 10, 10}, {G1, 8, 0}, {G0, 10, 10}, {B1, 8, 0}, {B0, 10, 10}, END}},
    {0x0B, 0, 1, 12, 8, 8, 8, {{R0, 9, 0}, {G0, 9, 0}, {B0, 9, 0}, {R1, 7, 0}, {R0, 10, 11}, {G1, 7, 0}, {G0, 10, 11}, {B1, 7, 0}, {B0, 10, 11}, END}},
    {0x0F, 0, 1, 16, 4, 4, 4, {{R0, 9, 0}, {G0, 9, 0}, {B0, 9, 0}, {R1, 3, 0}, {R0, 10, 15}, {G1, 3, 0}, {G0, 10, 15}, {B1, 3, 0}, {B0, 10, 15}, END}}};

static int sx(int v, int n) { return v & 1 << (n - 1) ? v - (1 << n) : v; }
static int unq(int v, int n, bool sgn) {   // endpoint -> 16-bit scale
    if (!sgn) return n >= 15 ? v : v == 0 ? 0 : v == (1 << n) - 1 ? 0xFFFF : ((v << 16) + 0x8000) >> n;
    if (n >= 16) return v;
    int s = v < 0, a = s ? -v : v;
    a = a == 0 ? 0 : a >= (1 << (n - 1)) - 1 ? 0x7FFF : ((a << 15) + 0x4000) >> (n - 1);
    return s ? -a : a;
}
static uint16_t fin(int v, bool sgn) { return !sgn ? (uint16_t)(v * 31 >> 6) : v < 0 ? (uint16_t)(0x8000 | (-v * 31 >> 5)) : (uint16_t)(v * 31 >> 5); }

static void bc6(const uint8_t *src, uint16_t *o, bool sgn) {
    Bits b; memcpy(&b, src, 16);
    uint32_t code = take(&b, 2);
    if (code > 1) code |= take(&b, 3) << 2;
    int m = 0;
    while (m < 14 && H[m].code != code) m++;
    if (m == 14) { for (int i = 0; i < 16; i++) { o[i * 4] = o[i * 4 + 1] = o[i * 4 + 2] = 0; o[i * 4 + 3] = 0x3C00; } return; }   // (reserved)
    int e[12] = {0};
    for (const Fld *f = H[m].f; f->f != 255; f++) {
        if (f->hi >= f->lo && !(f->hi > 9 && f->lo > 9 && f->hi != f->lo)) e[f->f] |= (int)take(&b, f->hi - f->lo + 1) << f->lo;
        else for (int i = f->lo; i >= f->hi; i--) e[f->f] |= (int)take(&b, 1) << i;
    }
    const int ns = H[m].two ? 2 : 1, n = H[m].eb, part = H[m].two ? (int)take(&b, 5) : 0, d[3] = {H[m].dr, H[m].dg, H[m].db};
    for (int c = 0; c < 3; c++) {
        if (sgn) e[c] = sx(e[c], n);
        for (int k = 1; k < 2 * ns; k++) {
            int v = e[k * 3 + c];
            if (H[m].tr) { v = (e[c] + sx(v, d[c])) & ((1 << n) - 1); if (sgn) v = sx(v, n); }
            else if (sgn) v = sx(v, n);
            e[k * 3 + c] = v;
        }
    }
    for (int i = 0; i < 6 * ns; i++) e[i] = unq(e[i], n, sgn);
    const int ib = ns == 2 ? 3 : 4;
    for (int i = 0; i < 16; i++, o += 4) {
        int w = WT[ib][take(&b, ib - anchor(ns, part, i))], s = subset(ns, part, i);
        for (int c = 0; c < 3; c++) o[c] = fin(((64 - w) * e[6 * s + c] + w * e[6 * s + 3 + c] + 32) >> 6, sgn);
        o[3] = 0x3C00;
    }
}

void bcdec_decode(BcDecKind k, const uint8_t *blocks, uint32_t w, uint32_t h, uint8_t *out) {
    const uint32_t bb = bcdec_block_bytes(k), tb = bcdec_texel_bytes(k);
    for (uint32_t y = 0; y < h; y += 4) for (uint32_t x = 0; x < w; x += 4, blocks += bb) {
        union { uint8_t b[128]; uint16_t h[64]; } t;
        switch (k) {
        case BCDEC_BC4U: case BCDEC_BC4S: bc4(blocks, t.b, 1, k == BCDEC_BC4S); break;
        case BCDEC_BC5U: case BCDEC_BC5S: bc4(blocks, t.b, 2, k == BCDEC_BC5S); bc4(blocks + 8, t.b + 1, 2, k == BCDEC_BC5S); break;
        case BCDEC_BC6S: case BCDEC_BC6U: bc6(blocks, t.h, k == BCDEC_BC6S); break;
        default: bc7(blocks, t.b); break;
        }
        const uint32_t cw = w - x < 4 ? w - x : 4, ch = h - y < 4 ? h - y : 4;
        for (uint32_t r = 0; r < ch; r++) memcpy(out + ((uint64_t)(y + r) * w + x) * tb, t.b + r * 4 * tb, cw * tb);
    }
}
