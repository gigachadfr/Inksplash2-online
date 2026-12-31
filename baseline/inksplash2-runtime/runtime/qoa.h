// QOA, the "Quite OK Audio" format (qoaformat.org), read and written: the sounds of a mod (modpack.h). Chosen because these files come
// from anybody: frames of a fixed size, 3.2 bits a sample, no table nor length to trust, any sample reached at once (loops).
// A frame: 8 bytes, 16 bytes of predictor per channel, then up to 256 slices of 20 samples per channel, 8 bytes each.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace qoa {
enum { kSlice = 20, kFrame = 256 * kSlice, kMaxCh = 2 };
struct Lms {
    int32_t h[4] = {0, 0, 0, 0}, w[4] = {0, 0, -(1 << 13), 1 << 14};
    int predict() const { return (int)(((int64_t)h[0] * w[0] + (int64_t)h[1] * w[1] + (int64_t)h[2] * w[2] + (int64_t)h[3] * w[3]) >> 13); }
    void update(int sample, int residual) {
        const int d = residual >> 4;
        for (int i = 0; i < 4; i++) w[i] += h[i] < 0 ? -d : d;
        h[0] = h[1]; h[1] = h[2]; h[2] = h[3]; h[3] = sample;
    }
};
struct Tables {
    int dq[16][8], recip[16];
    Tables() {
        static const double k[8] = {0.75, -0.75, 2.5, -2.5, 4.5, -4.5, 7, -7};
        for (int s = 0; s < 16; s++) {
            const int sf = (int)std::lround(std::pow(s + 1.0, 2.75));
            recip[s] = ((1 << 16) + sf - 1) / sf;
            for (int q = 0; q < 8; q++) { const double v = sf * k[q]; dq[s][q] = (int)(v < 0 ? std::ceil(v - 0.5) : std::floor(v + 0.5)); }
        }
    }
};
inline const Tables& tables() { static const Tables t; return t; }
inline int clamp16(int v) { return v < -32768 ? -32768 : v > 32767 ? 32767 : v; }
inline uint64_t be64(const uint8_t* p) { uint64_t v = 0; for (int i = 0; i < 8; i++) v = v << 8 | p[i]; return v; }
inline uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
inline size_t frame_bytes(int ch, uint32_t samples) { return 8 + 16 * (size_t)ch + (size_t)((samples + kSlice - 1) / kSlice) * 8 * (size_t)ch; }
inline size_t file_bytes(int ch, uint32_t samples) {
    return 8 + (size_t)(samples / kFrame) * frame_bytes(ch, kFrame) + (samples % kFrame ? frame_bytes(ch, samples % kFrame) : 0);
}

// The whole file in memory (not owned). Checked once by open(): every frame has its own size and says the same thing.
struct Reader {
    const uint8_t* p = nullptr;
    int ch = 0, rate = 0;
    uint32_t samples = 0;
    int64_t have = -1;               // the frame in pcm
    std::vector<int16_t> pcm;        // interleaved

    bool open(const uint8_t* d, size_t n) {
        p = nullptr; have = -1;
        if (n < 16 || memcmp(d, "qoaf", 4)) return false;
        samples = be32(d + 4); ch = d[8]; rate = d[9] << 16 | d[10] << 8 | d[11];
        if (!samples || ch < 1 || ch > kMaxCh || rate < 4000 || rate > 96000 || n != file_bytes(ch, samples)) return false;
        for (uint32_t at = 0; at < samples; at += kFrame) {
            const uint8_t* f = d + 8 + (size_t)(at / kFrame) * frame_bytes(ch, kFrame);
            const uint32_t m = std::min<uint32_t>(kFrame, samples - at);
            if (f[0] != ch || (f[1] << 16 | f[2] << 8 | f[3]) != rate || (uint32_t)(f[4] << 8 | f[5]) != m || (uint32_t)(f[6] << 8 | f[7]) != (uint32_t)frame_bytes(ch, m)) return false;
        }
        p = d;
        return true;
    }
    void decode(uint32_t frame) {
        const Tables& t = tables();
        const uint32_t m = std::min<uint32_t>(kFrame, samples - frame * kFrame);
        const uint8_t* f = p + 8 + (size_t)frame * frame_bytes(ch, kFrame) + 8;
        Lms l[kMaxCh];
        for (int c = 0; c < ch; c++, f += 16)
            for (int i = 0; i < 4; i++) { l[c].h[i] = (int16_t)(f[i * 2] << 8 | f[i * 2 + 1]); l[c].w[i] = (int16_t)(f[8 + i * 2] << 8 | f[9 + i * 2]); }
        pcm.resize((size_t)kFrame * ch);
        for (uint32_t at = 0; at < m; at += kSlice)
            for (int c = 0; c < ch; c++, f += 8) {
                uint64_t s = be64(f);
                const int* dq = t.dq[s >> 60];
                s <<= 4;
                for (uint32_t i = at; i < std::min(at + kSlice, m); i++, s <<= 3) {
                    const int r = dq[s >> 61], v = clamp16(l[c].predict() + r);
                    pcm[(size_t)i * ch + c] = (int16_t)v;
                    l[c].update(v, r);
                }
            }
        have = frame;
    }
    float at(uint32_t i, int c) {
        if (i >= samples) return 0;
        if (have != (int64_t)(i / kFrame)) decode(i / kFrame);
        return pcm[(size_t)(i % kFrame) * ch + (c < ch ? c : ch - 1)] * (1.0f / 32768.0f);
    }
};

inline std::vector<uint8_t> encode(const int16_t* in, uint32_t samples, int ch, int rate) {   // in: interleaved
    static const int q_tab[17] = {7, 7, 7, 5, 5, 3, 3, 1, 0, 0, 2, 2, 4, 4, 6, 6, 6};
    const Tables& t = tables();
    std::vector<uint8_t> o;
    o.reserve(file_bytes(ch, samples));
    const auto put = [&](uint64_t v, int n) { while (n--) o.push_back((uint8_t)(v >> (8 * n))); };
    for (char c : {'q', 'o', 'a', 'f'}) o.push_back((uint8_t)c);
    put(samples, 4);
    Lms l[kMaxCh];
    int last[kMaxCh] = {0, 0};
    for (uint32_t at = 0; at < samples; at += kFrame) {
        const uint32_t m = std::min<uint32_t>(kFrame, samples - at);
        put((uint64_t)ch, 1); put((uint64_t)rate, 3); put(m, 2); put(frame_bytes(ch, m), 2);
        for (int c = 0; c < ch; c++) {
            for (int i = 0; i < 4; i++) put((uint16_t)l[c].h[i], 2);
            for (int i = 0; i < 4; i++) put((uint16_t)l[c].w[i], 2);
        }
        for (uint32_t s = 0; s < m; s += kSlice)
            for (int c = 0; c < ch; c++) {
                const uint32_t n = std::min<uint32_t>(kSlice, m - s);
                uint64_t best = ~0ull, best_slice = 0;
                Lms best_l;
                for (int k = 0; k < 16; k++) {
                    const int sf = (k + last[c]) % 16;   // (the last one first: the others stop sooner)
                    Lms x = l[c];
                    uint64_t slice = (uint64_t)sf, rank = 0;
                    for (uint32_t i = 0; i < n; i++) {
                        const int v = in[(size_t)(at + s + i) * ch + c], pred = x.predict(), res = v - pred;
                        int q = (int)(((int64_t)res * t.recip[sf] + (1 << 15)) >> 16);
                        q += (res > 0) - (res < 0) - ((q > 0) - (q < 0));   // (away from zero)
                        q = q_tab[(q < -8 ? -8 : q > 8 ? 8 : q) + 8];
                        const int d = t.dq[sf][q], back = clamp16(pred + d);
                        const int64_t pen = std::max<int64_t>(0, (((int64_t)x.w[0] * x.w[0] + (int64_t)x.w[1] * x.w[1] + (int64_t)x.w[2] * x.w[2] + (int64_t)x.w[3] * x.w[3]) >> 18) - 0x8ff);
                        rank += (uint64_t)((int64_t)(v - back) * (v - back) + pen * pen);
                        if (rank >= best) break;
                        x.update(back, d);
                        slice = slice << 3 | (uint64_t)q;
                    }
                    if (rank < best) { best = rank; best_slice = slice << (3 * (kSlice - n)); best_l = x; last[c] = sf; }
                }
                l[c] = best_l;
                put(best_slice, 8);
            }
    }
    return o;
}
}
