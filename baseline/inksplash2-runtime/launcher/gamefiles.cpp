// The game's picture archives: Yaz0 (compression) > SARC (files) > SARC (a layout) > BNTX (textures, block linear, ASTC or BC).
// GearIcon is also encrypted since 5.x ("nisasyst" at its end): AES-128-CBC, whose key and first block come from the
// game's own random generator, started with the CRC of the file's name, picking characters of a 256 digit string of the
// player's img/main.bin. That string is found there each time and is never written anywhere.
#include "gamefiles.h"

#include <algorithm>
#include <chrono>
#include <cstring>

extern "C" {
#include "../runtime/nvn/astc.h"
}

namespace {
using Bytes = vector<uint8_t>;
uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
uint32_t le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
uint64_t le64(const uint8_t* p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }

Bytes load(const string& path) {
    Bytes b;
    std::error_code ec;
    uint64_t n = fs::file_size(u8path(path), ec);
    if (ec || n > (256u << 20)) return b;
#ifdef _WIN32
    FILE* f = _wfopen(u8path(path).c_str(), L"rb");
#else
    FILE* f = fopen(path.c_str(), "rb");
#endif
    if (!f) return b;
    b.resize((size_t)n);
    b.resize(fread(b.data(), 1, b.size(), f));
    fclose(f);
    return b;
}
Bytes yaz0(const Bytes& d) {
    if (d.size() < 16 || memcmp(d.data(), "Yaz0", 4)) return d;
    size_t n = (size_t)d[4] << 24 | d[5] << 16 | d[6] << 8 | d[7], p = 16, o = 0;
    if (n > (256u << 20)) return {};
    Bytes out(n);
    while (o < n && p < d.size()) {
        uint8_t c = d[p++];
        for (int i = 0; i < 8 && o < n; i++, c = (uint8_t)(c << 1)) {
            if (c & 0x80) {
                if (p >= d.size()) return {};
                out[o++] = d[p++];
                continue;
            }
            if (p + 1 >= d.size()) return {};
            size_t b = (size_t)d[p] << 8 | d[p + 1], back = (b & 0xfff) + 1, l = b >> 12;
            p += 2;
            if (!l) {
                if (p >= d.size()) return {};
                l = d[p++] + 0x12u;
            } else {
                l += 2;
            }
            if (back > o) return {};
            for (; l-- && o < n; o++) out[o] = out[o - back];
        }
    }
    return out;
}
struct Part { const uint8_t* p = nullptr; size_t n = 0; };
vector<std::pair<string, Part>> sarc(Part d) {
    vector<std::pair<string, Part>> v;
    if (d.n < 0x28 || memcmp(d.p, "SARC", 4) || le16(d.p + 6) != 0xfeff) return v;
    size_t data = le32(d.p + 12), n = le16(d.p + 0x1a), tab = 0x20 + n * 16 + 8;
    for (size_t i = 0; i < n && 0x30 + 16 * i <= d.n; i++) {
        const uint8_t* e = d.p + 0x20 + 16 * i;
        size_t no = tab + (le32(e + 4) & 0xffff) * 4u, s = data + le32(e + 8), t = data + le32(e + 12);
        if (no >= d.n || t > d.n || s > t) continue;
        const char* nm = (const char*)d.p + no;
        v.push_back({string(nm, strnlen(nm, d.n - no)), {d.p + s, t - s}});
    }
    return v;
}

// ---------------------------------------------------------------- the encrypted ones
uint32_t crc32(const string& s) {
    uint32_t c = ~0u;
    for (unsigned char x : s) {
        c ^= x;
        for (int i = 0; i < 8; i++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}
struct Aes {   // (AES-128, decryption only)
    uint8_t s[256], inv[256], k[176];
    static uint8_t x2(uint8_t a) { return (uint8_t)(a << 1 ^ (a & 0x80 ? 0x1b : 0)); }
    static uint8_t mul(uint8_t a, uint8_t b) {
        uint8_t r = 0;
        for (; b; b >>= 1, a = x2(a))
            if (b & 1) r ^= a;
        return r;
    }
    explicit Aes(const uint8_t key[16]) {
        uint8_t p = 1, q = 1;
        do {
            p = (uint8_t)(p ^ x2(p));
            q ^= (uint8_t)(q << 1); q ^= (uint8_t)(q << 2); q ^= (uint8_t)(q << 4);
            if (q & 0x80) q ^= 9;
            auto rl = [&](int n) { return (uint8_t)(q << n | q >> (8 - n)); };
            s[p] = (uint8_t)(q ^ rl(1) ^ rl(2) ^ rl(3) ^ rl(4) ^ 0x63);
        } while (p != 1);
        s[0] = 0x63;
        for (int i = 0; i < 256; i++) inv[s[i]] = (uint8_t)i;
        memcpy(k, key, 16);
        uint8_t rc = 1;
        for (int i = 16; i < 176; i += 4) {
            uint8_t t[4];
            memcpy(t, k + i - 4, 4);
            if (i % 16 == 0) {
                uint8_t a = t[0];
                t[0] = (uint8_t)(s[t[1]] ^ rc); t[1] = s[t[2]]; t[2] = s[t[3]]; t[3] = s[a];
                rc = x2(rc);
            }
            for (int j = 0; j < 4; j++) k[i + j] = k[i - 16 + j] ^ t[j];
        }
        for (int i = 0; i < 256; i++) m9[i] = mul((uint8_t)i, 9), m11[i] = mul((uint8_t)i, 11), m13[i] = mul((uint8_t)i, 13), m14[i] = mul((uint8_t)i, 14);
    }
    uint8_t m9[256], m11[256], m13[256], m14[256];
    void block(const uint8_t* in, uint8_t* out) const {
        uint8_t a[16], b[16];
        for (int i = 0; i < 16; i++) a[i] = in[i] ^ k[160 + i];
        for (int r = 9;; r--) {
            for (int c = 0; c < 4; c++)
                for (int w = 0; w < 4; w++) b[((c + w) & 3) * 4 + w] = inv[a[c * 4 + w]];
            for (int i = 0; i < 16; i++) b[i] ^= k[16 * r + i];
            if (!r) break;
            for (int c = 0; c < 4; c++) {
                const uint8_t* q = b + 4 * c;
                a[4 * c] = m14[q[0]] ^ m11[q[1]] ^ m13[q[2]] ^ m9[q[3]];
                a[4 * c + 1] = m9[q[0]] ^ m14[q[1]] ^ m11[q[2]] ^ m13[q[3]];
                a[4 * c + 2] = m13[q[0]] ^ m9[q[1]] ^ m14[q[2]] ^ m11[q[3]];
                a[4 * c + 3] = m11[q[0]] ^ m13[q[1]] ^ m9[q[2]] ^ m14[q[3]];
            }
        }
        memcpy(out, b, 16);
    }
};
string g_root;
string key_digits() {   // the only run of exactly 256 lower case hexadecimal digits of the player's program
    Bytes b = load(g_root + "/img/main.bin");
    size_t run = 0;
    for (size_t i = 0; i <= b.size(); i++) {
        bool hex = i < b.size() && ((b[i] >= '0' && b[i] <= '9') || (b[i] >= 'a' && b[i] <= 'f'));
        if (hex) { run++; continue; }
        if (run == 256) return string((const char*)&b[i - 256], 256);
        run = 0;
    }
    return "";
}
Bytes decrypt(const Bytes& d, const string& name) {
    if (d.size() < 24 || memcmp(&d[d.size() - 8], "nisasyst", 8)) return d;
    string digits = key_digits();
    if (digits.size() != 256) return {};
    uint32_t st[4], x = crc32(name);
    for (uint32_t i = 1; i <= 4; i++) st[i - 1] = x = 0x6C078965u * (x ^ x >> 30) + i;
    auto next = [&] {
        uint32_t a = st[0] ^ st[0] << 11;
        st[0] = st[1]; st[1] = st[2]; st[2] = st[3];
        return st[3] = a ^ a >> 8 ^ st[2] ^ st[2] >> 19;
    };
    uint8_t kv[32];
    for (auto& v : kv) {
        char h[3] = {digits[next() >> 24], digits[next() >> 24], 0};
        v = (uint8_t)strtoul(h, nullptr, 16);
    }
    Aes aes(kv);
    size_t n = (d.size() - 8) / 16 * 16;
    Bytes o(n);
    for (size_t i = 0; i < n; i += 16) {
        aes.block(&d[i], &o[i]);
        for (size_t j = 0; j < 16; j++) o[i + j] ^= i ? d[i + j - 16] : kv[16 + j];
    }
    return o;
}

// ---------------------------------------------------------------- textures
struct Tex { uint32_t fmt = 0, w = 0, h = 0, block_h = 0, sel = 0; const uint8_t* p = nullptr; size_t n = 0; };
void bc_alpha(const uint8_t* b, uint8_t* out, int step) {   // (BC4, half of a BC3 / BC5)
    int v[8] = {b[0], b[1]};
    if (v[0] > v[1]) for (int i = 1; i < 7; i++) v[i + 1] = ((7 - i) * v[0] + i * v[1]) / 7;
    else {
        for (int i = 1; i < 5; i++) v[i + 1] = ((5 - i) * v[0] + i * v[1]) / 5;
        v[6] = 0;
        v[7] = 255;
    }
    uint64_t q = le64(b) >> 16;
    for (int i = 0; i < 16; i++, q >>= 3) out[i * step] = (uint8_t)v[q & 7];
}
void bc_colour(const uint8_t* b, uint8_t* out, bool bc1) {
    int c0 = le16(b), c1 = le16(b + 2), v[4][4];
    for (int i = 0; i < 2; i++) {
        int c = i ? c1 : c0, r = c >> 11, g = c >> 5 & 63, l = c & 31;
        v[i][0] = r << 3 | r >> 2; v[i][1] = g << 2 | g >> 4; v[i][2] = l << 3 | l >> 2; v[i][3] = 255;
    }
    bool four = !bc1 || c0 > c1;
    for (int j = 0; j < 4; j++) {
        v[2][j] = j == 3 ? 255 : four ? (2 * v[0][j] + v[1][j]) / 3 : (v[0][j] + v[1][j]) / 2;
        v[3][j] = j == 3 ? (four ? 255 : 0) : four ? (v[0][j] + 2 * v[1][j]) / 3 : 0;
    }
    uint32_t q = le32(b + 4);
    for (int i = 0; i < 16; i++, q >>= 2)
        for (int j = 0; j < (bc1 ? 4 : 3); j++) out[i * 4 + j] = (uint8_t)v[q & 3][j];
}
// BC7 (BPTC): 8 modes, 1 to 3 pairs of colours per block
const uint16_t kPart2[64] = {
    0xCCCC, 0x8888, 0xEEEE, 0xECC8, 0xC880, 0xFEEC, 0xFEC8, 0xEC80, 0xC800, 0xFFEC, 0xFE80, 0xE800, 0xFFE8, 0xFF00, 0xFFF0, 0xF000,
    0xF710, 0x008E, 0x7100, 0x08CE, 0x008C, 0x7310, 0x3100, 0x8CCE, 0x088C, 0x3110, 0x6666, 0x366C, 0x17E8, 0x0FF0, 0x718E, 0x399C,
    0xAAAA, 0xF0F0, 0x5A5A, 0x33CC, 0x3C3C, 0x55AA, 0x9696, 0xA55A, 0x73CE, 0x13C8, 0x324C, 0x3BDC, 0x6996, 0xC33C, 0x9966, 0x0660,
    0x0272, 0x04E4, 0x4E40, 0x2720, 0xC936, 0x936C, 0x39C6, 0x639C, 0x9336, 0x9CC6, 0x817E, 0xE718, 0xCCF0, 0x0FCC, 0x7744, 0xEE22};
const uint32_t kPart3[64] = {
    0xAA685050, 0x6A5A5040, 0x5A5A4200, 0x5450A0A8, 0xA5A50000, 0xA0A05050, 0x5555A0A0, 0x5A5A5050, 0xAA550000, 0xAA555500, 0xAAAA5500, 0x90909090, 0x94949494,
    0xA4A4A4A4, 0xA9A59450, 0x2A0A4250, 0xA5945040, 0x0A425054, 0xA5A5A500, 0x55A0A0A0, 0xA8A85454, 0x6A6A4040, 0xA4A45000, 0x1A1A0500, 0x0050A4A4, 0xAAA59090,
    0x14696914, 0x69691400, 0xA08585A0, 0xAA821414, 0x50A4A450, 0x6A5A0200, 0xA9A58000, 0x5090A0A8, 0xA8A09050, 0x24242424, 0x00AA5500, 0x24924924, 0x24499224,
    0x50A50A50, 0x500AA550, 0xAAAA4444, 0x66660000, 0xA5A0A5A0, 0x50A050A0, 0x69286928, 0x44AAAA44, 0x66666600, 0xAA444444, 0x54A854A8, 0x95809580, 0x96969600,
    0xA85454A8, 0x80959580, 0xAA141414, 0x96960000, 0xAAAA1414, 0xA05050A0, 0xA0A5A5A0, 0x96000000, 0x40804080, 0xA9A8A9A8, 0xAAAAAA44, 0x2A4A5254};
const uint8_t kFix2[64] = {15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
                           15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6, 6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15};
const uint8_t kFix3a[64] = {3, 3, 15, 15, 8, 3, 15, 15, 8, 8, 6, 6, 6, 5, 3, 3, 3, 3, 8, 15, 3, 3, 6, 10, 5, 8, 8, 6, 8, 5, 15, 15,
                            8, 15, 3, 5, 6, 10, 8, 15, 15, 3, 15, 5, 15, 15, 15, 15, 3, 15, 5, 5, 5, 8, 5, 10, 5, 10, 8, 13, 15, 12, 3, 3};
const uint8_t kFix3b[64] = {15, 8, 8, 3, 15, 15, 3, 8, 15, 15, 15, 15, 15, 15, 15, 8, 15, 8, 15, 3, 15, 8, 15, 8, 3, 15, 6, 10, 15, 15, 10, 8,
                            15, 3, 15, 10, 10, 8, 9, 10, 6, 15, 8, 15, 3, 6, 6, 8, 15, 3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3, 15, 15, 8};
void bc7(const uint8_t* b, uint8_t* out) {
    struct M { uint8_t ns, pb, rb, isb, cb, ab, epb, spb, ib, ib2; };
    static const M ms[8] = {{3, 4, 0, 0, 4, 0, 1, 0, 3, 0}, {2, 6, 0, 0, 6, 0, 0, 1, 3, 0}, {3, 6, 0, 0, 5, 0, 0, 0, 2, 0}, {2, 6, 0, 0, 7, 0, 1, 0, 2, 0},
                            {1, 0, 2, 1, 5, 6, 0, 0, 2, 3}, {1, 0, 2, 0, 7, 8, 0, 0, 2, 2}, {1, 0, 0, 0, 7, 7, 1, 0, 4, 0}, {2, 6, 0, 0, 5, 5, 1, 0, 2, 0}};
    static const uint8_t w2[] = {0, 21, 43, 64}, w3[] = {0, 9, 18, 27, 37, 46, 55, 64}, w4[] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    int mode = 0, at;
    while (mode < 8 && !(b[0] >> mode & 1)) mode++;
    if (mode == 8) { memset(out, 0, 64); return; }
    at = mode + 1;
    auto bits = [&](int n) {
        uint32_t v = 0;
        for (int i = 0; i < n; i++, at++) v |= (uint32_t)(b[at >> 3] >> (at & 7) & 1) << i;
        return v;
    };
    const M& m = ms[mode];
    uint32_t part = bits(m.pb), rot = bits(m.rb), isel = bits(m.isb);
    int e[6][4], ne = m.ns * 2;
    for (int c = 0; c < 4; c++)
        for (int i = 0; i < ne; i++) e[i][c] = c < 3 ? (int)bits(m.cb) : m.ab ? (int)bits(m.ab) : 255;
    int cb = m.cb, ab = m.ab;
    if (m.epb || m.spb) {
        for (int i = 0; i < ne; i += m.spb ? 2 : 1) {
            int p = (int)bits(1);
            for (int j = i; j < i + (m.spb ? 2 : 1); j++)
                for (int c = 0; c < (ab ? 4 : 3); c++) e[j][c] = e[j][c] << 1 | p;
        }
        cb++;
        if (ab) ab++;
    }
    for (int i = 0; i < ne; i++)
        for (int c = 0; c < 4; c++) {
            int n = c < 3 ? cb : ab;
            if (n) e[i][c] = e[i][c] << (8 - n) | (e[i][c] << (8 - n)) >> n;
        }
    auto sub = [&](int i) { return m.ns == 1 ? 0 : m.ns == 2 ? kPart2[part] >> i & 1 : (int)(kPart3[part] >> (2 * i) & 3); };
    auto fixed = [&](int i) { return i == 0 || (m.ns == 2 && i == kFix2[part]) || (m.ns == 3 && (i == kFix3a[part] || i == kFix3b[part])); };
    int i1[16], i2[16] = {};
    for (int i = 0; i < 16; i++) i1[i] = (int)bits(m.ib - (fixed(i) ? 1 : 0));
    if (m.ib2) for (int i = 0; i < 16; i++) i2[i] = (int)bits(m.ib2 - (i == 0 ? 1 : 0));
    auto w = [&](int n, int i) { return n == 2 ? w2[i] : n == 3 ? w3[i] : w4[i]; };
    for (int i = 0; i < 16; i++) {
        const int *p = e[2 * sub(i)], *q = e[2 * sub(i) + 1];
        int cw = w(m.ib, i1[i]), aw = cw;
        if (m.ib2) {
            aw = w(m.ib2, i2[i]);
            if (isel) std::swap(cw, aw);
        }
        uint8_t* o = out + 4 * i;
        for (int c = 0; c < 4; c++) { int x = c < 3 ? cw : aw; o[c] = (uint8_t)(((64 - x) * p[c] + x * q[c] + 32) >> 6); }
        if (rot) std::swap(o[3], o[rot - 1]);
    }
}
Bitmap decode(const Tex& t) {
    Bitmap o;
    uint32_t kind = t.fmt >> 8, size = kind == 0x1a || kind == 0x1d ? 8 : 16;
    if ((kind != 0x2d && kind != 0x1a && kind != 0x1c && kind != 0x1d && kind != 0x1e && kind != 0x20) || !t.w || !t.h || t.w > 4096 || t.h > 4096) return o;
    uint32_t bw = (t.w + 3) / 4, bh = (t.h + 3) / 4, gobs = 1u << t.block_h, pitch = (bw * size + 63) / 64;
    o.w = (int)t.w;
    o.h = (int)t.h;
    o.px.resize((size_t)t.w * t.h * 4);
    bool srgb = (t.fmt & 0xff) == 6;
    for (uint32_t by = 0; by < bh; by++)
        for (uint32_t bx = 0; bx < bw; bx++) {
            // (block linear: groups of 64 bytes x 8 rows, "gobs" of them on top of each other, then the next column)
            uint32_t x = bx * size;
            size_t off = (size_t)(by / (8 * gobs)) * 512 * gobs * pitch + (size_t)(x / 64) * 512 * gobs + by % (8 * gobs) / 8 * 512 +
                         ((x % 64 / 32) << 8) + ((by % 8 / 2) << 6) + ((x % 32 / 16) << 5) + ((by % 2) << 4) + x % 16;
            uint8_t px4[64];
            memset(px4, 255, sizeof px4);
            if (off + size > t.n) continue;
            const uint8_t* b = t.p + off;
            switch (kind) {
            case 0x2d: astc_decode_block(b, 4, 4, srgb, px4); break;
            case 0x1a: bc_colour(b, px4, true); break;
            case 0x1c: bc_colour(b + 8, px4, false); bc_alpha(b, px4 + 3, 4); break;
            case 0x1d: bc_alpha(b, px4, 4); break;
            case 0x1e: bc_alpha(b, px4, 4); bc_alpha(b + 8, px4 + 1, 4); break;
            case 0x20: bc7(b, px4); break;
            }
            for (uint32_t j = 0; j < 4 && by * 4 + j < t.h; j++)
                for (uint32_t i = 0; i < 4 && bx * 4 + i < t.w; i++) {
                    const uint8_t* q = px4 + (j * 4 + i) * 4;
                    uint8_t* r = &o.px[((size_t)(by * 4 + j) * t.w + bx * 4 + i) * 4];
                    for (int c = 0; c < 4; c++) {   // (the channels the texture says)
                        uint32_t s = t.sel >> (8 * c) & 255;
                        r[c] = s == 0 ? 0 : s == 1 ? 255 : q[(s - 2) & 3];
                    }
                }
        }
    return o;
}

struct Archive {
    std::mutex mu;
    bool tried = false;
    Bytes data;
    std::map<string, Tex> tex;   // (names without ^x)
    double used = 0;
};
std::mutex g_mu;
std::map<string, Archive> g_arc;
double clock_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void open_archive(Archive& a, const string& name) {
    a.tried = true;
    string file = "Layout/" + name + ".Nin_NX_NVN.szs";
    a.data = yaz0(decrypt(load(g_root + "/romfs/" + file), file));
    vector<Part> todo = {{a.data.data(), a.data.size()}};
    for (size_t i = 0; i < todo.size() && i < 64; i++) {
        Part d = todo[i];
        if (d.n > 4 && !memcmp(d.p, "SARC", 4)) {
            for (auto& [n, p] : sarc(d))
                if (p.n > 8 && (!memcmp(p.p, "SARC", 4) || !memcmp(p.p, "BNTX", 4))) todo.push_back(p);
            continue;
        }
        if (d.n < 0x40 || memcmp(d.p, "BNTX", 4)) continue;
        size_t n = le32(d.p + 0x24), list = (size_t)le64(d.p + 0x28);
        for (size_t j = 0; j < n && list + 8 * j + 8 <= d.n; j++) {
            size_t q = (size_t)le64(d.p + list + 8 * j);
            if (q + 0x78 > d.n) continue;
            Tex t;
            t.fmt = le32(d.p + q + 0x1c);
            t.w = le32(d.p + q + 0x24);
            t.h = le32(d.p + q + 0x28);
            t.block_h = std::min(le32(d.p + q + 0x34) & 7, 5u);
            t.sel = le32(d.p + q + 0x58);
            size_t no = (size_t)le64(d.p + q + 0x60), ptr = (size_t)le64(d.p + q + 0x70);
            if (no + 2 > d.n || ptr + 8 > d.n) continue;
            size_t at = (size_t)le64(d.p + ptr), len = le16(d.p + no);
            if (at >= d.n || no + 2 + len > d.n) continue;
            t.p = d.p + at;
            t.n = d.n - at;
            string nm((const char*)d.p + no + 2, len);
            a.tex[nm.substr(0, nm.find('^'))] = t;
        }
    }
    lg("game pictures: %s: %d", name.c_str(), (int)a.tex.size());
}
Archive& archive(const string& name) {
    std::lock_guard<std::mutex> g(g_mu);
    return g_arc[name];
}
}  // namespace

namespace gamefiles {
void set_root(const string& d) {
    std::lock_guard<std::mutex> g(g_mu);
    if (g_root.empty()) g_root = d;
}
Bitmap picture(const string& arc, const string& name) {
    Archive& a = archive(arc);
    std::lock_guard<std::mutex> g(a.mu);
    if (!a.tried) open_archive(a, arc);
    a.used = clock_s();
    auto it = a.tex.find(name);
    return it == a.tex.end() ? Bitmap() : decode(it->second);
}
vector<string> names(const string& arc) {
    picture(arc, "");
    vector<string> v;
    for (auto& [n, t] : archive(arc).tex) v.push_back(n);
    return v;
}
void idle() {
    std::lock_guard<std::mutex> g(g_mu);
    for (auto& [n, a] : g_arc) {
        std::unique_lock<std::mutex> l(a.mu, std::try_to_lock);
        if (!l || a.data.empty() || clock_s() - a.used < 25) continue;
        a.tex.clear();
        Bytes().swap(a.data);
        a.tried = false;
    }
}
}  // namespace gamefiles
