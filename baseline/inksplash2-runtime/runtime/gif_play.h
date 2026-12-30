// An animated GIF played from its file, one picture at a time (hle_chat.cpp): only the file and the picture shown are in memory.
// The files come from the Internet: every read is checked, sizes are limited, a broken file stops at its last good picture.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

struct GifPlay {
    static constexpr int kSide = 1024;       // widest and tallest
    int w = 0, h = 0;
    std::vector<uint32_t> px;                // R G B A bytes; alpha 0 or 255
    int delay_ms = 100;                      // how long the picture in px stays
    int pictures = 0;                        // pictures played since the start of the file

    bool open(std::string file) {
        d = std::move(file);
        if (d.size() < 14 || (d.compare(0, 6, "GIF89a") && d.compare(0, 6, "GIF87a"))) return false;
        w = u16(6); h = u16(8);
        if (w < 1 || h < 1 || w > kSide || h > kSide) return false;
        const int f = u8(10);
        at = 13;
        if (f & 0x80 && !palette(global, f)) return false;
        first = at;
        rewind();
        return next();
    }
    // the next picture (after the last one: the first again). False: there is none that can be read
    bool next() {
        for (int turn = 0; turn < 2; turn++) {
            if (step()) return true;
            if (!pictures) return false;     // (not even one)
            if (pictures == 1 && turn == 0) single = true;
            rewind();
        }
        return false;
    }
    bool still() const { return single; }    // one picture only

private:
    std::string d;
    size_t at = 0, first = 0;
    uint32_t global[256] = {}, local[256] = {};
    int dispose = 0, rx = 0, ry = 0, rw = 0, rh = 0;   // of the picture shown: what to do with it before the next one
    std::vector<uint32_t> before;
    bool single = false;

    int u8(size_t p) const { return p < d.size() ? (uint8_t)d[p] : 0; }
    int u16(size_t p) const { return u8(p) | u8(p + 1) << 8; }
    bool palette(uint32_t* to, int f) {
        const int n = 2 << (f & 7);
        if (d.size() - at < (size_t)n * 3) return false;
        for (int i = 0; i < 256; i++) to[i] = 0xff000000u;
        for (int i = 0; i < n; i++, at += 3) to[i] = (uint32_t)u8(at) | (uint32_t)u8(at + 1) << 8 | (uint32_t)u8(at + 2) << 16 | 0xff000000u;
        return true;
    }
    void rewind() {
        at = first; pictures = 0; dispose = 0;
        px.assign((size_t)w * h, 0);
    }
    bool blocks() {                          // passes over a chain of blocks
        while (at < d.size()) { const int n = u8(at++); if (!n) return true; at += (size_t)n; }
        return false;
    }
    bool step() {
        int clear = -1, disp = 0, delay = 100;
        while (at < d.size()) {
            const int c = u8(at++);
            if (c == 0x21) {
                const int kind = u8(at++);
                if (kind == 0xf9 && u8(at) == 4 && at + 5 < d.size()) {
                    const int f = u8(at + 1), cs = u16(at + 2);
                    disp = f >> 2 & 7;
                    delay = cs < 2 ? 100 : cs * 10;      // (as the browsers do)
                    clear = f & 1 ? u8(at + 4) : -1;
                }
                if (!blocks()) return false;
            } else if (c == 0x2c) {
                if (at + 9 > d.size()) return false;
                const int x = u16(at), y = u16(at + 2), iw = u16(at + 4), ih = u16(at + 6), f = u8(at + 8);
                at += 9;
                const uint32_t* pal = global;
                if (f & 0x80) { if (!palette(local, f)) return false; pal = local; }
                if (iw < 1 || ih < 1 || x + iw > w || y + ih > h) return false;
                // the picture before this one leaves
                if (dispose == 2) for (int j = 0; j < rh; j++) memset(&px[(size_t)(ry + j) * w + rx], 0, (size_t)rw * 4);
                else if (dispose == 3 && before.size() == px.size()) px = before;
                if (disp == 3) before = px;
                dispose = disp; rx = x; ry = y; rw = iw; rh = ih;
                delay_ms = delay;
                if (!lzw(x, y, iw, ih, (f & 0x40) != 0, pal, clear)) return false;
                pictures++;
                return true;
            } else if (c == 0x3b) return false;
            else return false;
        }
        return false;
    }
    bool lzw(int x0, int y0, int iw, int ih, bool woven, const uint32_t* pal, int clear) {
        const int min = u8(at++);
        if (min < 2 || min > 11) return false;
        const int reset = 1 << min, stop = reset + 1;
        uint16_t prefix[4096];
        uint8_t suffix[4096], stack[4097];
        int size = min + 1, next = stop + 1, old = -1, head = 0, x = 0, y = 0, pass = 0;
        uint32_t bits = 0;
        int have = 0, left = 0;
        bool full = false, over = false;
        for (int i = 0; i < reset && i < 4096; i++) { prefix[i] = 0; suffix[i] = (uint8_t)i; }
        auto put = [&](int c) {
            if (full) return;
            if (c != clear) px[(size_t)(y0 + y) * w + x0 + x] = pal[c];
            if (++x < iw) return;
            x = 0;
            if (!woven) { if (++y >= ih) full = true; return; }
            static const int inc[4] = {8, 8, 4, 2}, from[4] = {0, 4, 2, 1};
            for (y += inc[pass]; y >= ih; y = from[pass]) if (++pass > 3) { full = true; y = 0; return; }
        };
        while (!over) {
            while (have < size) {
                if (!left) {
                    if (at >= d.size()) return y > 0;             // (cut short: what came is shown)
                    left = u8(at++);
                    if (!left) { over = true; break; }
                }
                if (at >= d.size()) return y > 0;
                bits |= (uint32_t)u8(at++) << have; have += 8; left--;
            }
            if (over) break;
            int c = (int)(bits & ((1u << size) - 1));
            bits >>= size; have -= size;
            if (c == reset) { size = min + 1; next = stop + 1; old = -1; continue; }
            if (c == stop) break;
            if (old < 0) {
                if (c >= reset) break;
                put(c); old = head = c;
                continue;
            }
            if (c > next || (c == next && next >= 4096)) break;
            const int in = c;
            int n = 0;
            if (c == next) { stack[n++] = (uint8_t)head; c = old; }
            while (c > stop && n < 4096) { stack[n++] = suffix[c]; c = prefix[c]; }
            if (c >= reset) break;                                 // (a chain never ends on "reset" or "stop")
            stack[n++] = (uint8_t)(head = c);
            while (n) put(stack[--n]);
            if (next < 4096) {
                prefix[next] = (uint16_t)old; suffix[next] = (uint8_t)head;
                if (++next == 1 << size && size < 12) size++;
            }
            old = in;
        }
        if (!over) { at += (size_t)left; return blocks(); }
        return true;
    }
};
