// A small painter for what the runtime draws over the game (hle_menu.cpp): rounded boxes, gradients, lines and text in the
// launcher's look, into RGBA pixels with premultiplied alpha. The fonts are in the program (osd_font.inc).
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

struct Col { float r, g, b, a; };
static inline Col col_mix(Col a, Col b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t}; }
static inline Col col_a(Col c, float a) { c.a *= a; return c; }

enum OsdFont { OF_REG, OF_BOLD, OF_BLACK, OF_COUNT };
float osd_text_width(OsdFont f, float size, const std::string& s);
uint32_t osd_utf8(const char*& p, const char* e);   // the next character
void osd_ink(Col* a, Col* b);                       // the launcher's ink colour (INKSPLASH_MENU_INK)
int osd_lang();                                     // column of osd_text.h

struct Canvas {
    int w = 0, h = 0;
    int left = 0, top = 0, right = 1 << 30, bottom = 1 << 30;   // nothing is painted outside (clip)
    std::vector<uint32_t> px;   // R G B A bytes, premultiplied
    void reset(int w_, int h_) { w = w_; h = h_; px.assign((size_t)w * h, 0); clip(0, 0, 1 << 30, 1 << 30); }
    void clip(float x0, float y0, float x1, float y1) { left = x0 > 0 ? (int)x0 : 0; top = y0 > 0 ? (int)y0 : 0; right = (int)x1; bottom = (int)y1; }
    void put(int x, int y, const Col& c, float cov) {
        const float a = c.a * cov;
        if (a <= 0.002f || x < left || y < top || x >= w || y >= h || x >= right || y >= bottom) return;
        uint8_t* d = (uint8_t*)&px[(size_t)y * w + x];
        const float k = 1 - a;
        d[0] = (uint8_t)(c.r * a * 255 + d[0] * k + 0.5f);
        d[1] = (uint8_t)(c.g * a * 255 + d[1] * k + 0.5f);
        d[2] = (uint8_t)(c.b * a * 255 + d[2] * k + 0.5f);
        d[3] = (uint8_t)(a * 255 + d[3] * k + 0.5f);
    }
    // signed distance to a rounded box, in pixels (< 0 inside)
    static float sd_box(float x, float y, float x0, float y0, float x1, float y1, float r) {
        const float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, qx = fabsf(x - cx) - (x1 - x0) / 2 + r, qy = fabsf(y - cy) - (y1 - y0) / 2 + r;
        const float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0, in = qx > qy ? qx : qy;
        return sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0) - r;
    }
    void box(float x0, float y0, float x1, float y1, float r, Col a, Col b, bool across = false) {   // a -> b downwards (or across)
        if (x1 <= x0 || y1 <= y0) return;
        const float m = ((x1 - x0) < (y1 - y0) ? (x1 - x0) : (y1 - y0)) / 2;
        if (r > m) r = m;
        for (int y = (int)floorf(y0); y < (int)ceilf(y1); y++) {
            const bool edge_y = y < y0 + r + 1 || y > y1 - r - 2;
            for (int x = (int)floorf(x0); x < (int)ceilf(x1); x++) {
                float cov = 1;
                if (edge_y ? (x < x0 + r + 1 || x > x1 - r - 2 || y < y0 + 1 || y > y1 - 2) : (x < x0 + 1 || x > x1 - 2)) {
                    cov = 0.5f - sd_box(x + 0.5f, y + 0.5f, x0, y0, x1, y1, r);
                    cov = cov < 0 ? 0 : cov > 1 ? 1 : cov;
                }
                const float t = across ? (x + 0.5f - x0) / (x1 - x0) : (y + 0.5f - y0) / (y1 - y0);
                put(x, y, col_mix(a, b, t < 0 ? 0 : t > 1 ? 1 : t), cov);
            }
        }
    }
    void box(float x0, float y0, float x1, float y1, float r, Col c) { box(x0, y0, x1, y1, r, c, c); }
    void ring(float x0, float y0, float x1, float y1, float r, Col c, float t) {   // an outline t wide, inside the box
        for (int y = (int)floorf(y0); y < (int)ceilf(y1); y++)
            for (int x = (int)floorf(x0); x < (int)ceilf(x1); x++) {
                if (y > y0 + r + t + 1 && y < y1 - r - t - 2 && x > x0 + t + 1 && x < x1 - t - 2) { x = (int)(x1 - t - 2); continue; }
                const float d = sd_box(x + 0.5f, y + 0.5f, x0, y0, x1, y1, r), v = 0.5f - fabsf(d + t / 2) + t / 2 - 0.0f;
                put(x, y, c, v < 0 ? 0 : v > 1 ? 1 : v);
            }
    }
    void shadow(float x0, float y0, float x1, float y1, float r, float size, float a) {   // around the box only
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const float d = sd_box(x + 0.5f, y + 0.5f, x0, y0, x1, y1, r);
                if (d < -1 || d > size) continue;
                const float t = 1 - (d < 0 ? 0 : d) / size;
                put(x, y, {0, 0, 0, a}, t * t);
            }
    }
    void glow(float cx, float cy, float rad, Col c, float x0, float y0, float x1, float y1, float r) {   // a soft light inside the box
        for (int y = (int)y0; y < (int)y1; y++)
            for (int x = (int)x0; x < (int)x1; x++) {
                const float dx = (x - cx) / rad, dy = (y - cy) / rad, d = dx * dx + dy * dy;
                if (d >= 1) continue;
                const float e = 0.5f - sd_box(x + 0.5f, y + 0.5f, x0, y0, x1, y1, r);
                put(x, y, c, (1 - d) * (1 - d) * (e < 0 ? 0 : e > 1 ? 1 : e));
            }
    }
    void line(float ax, float ay, float bx, float by, float t, Col c) {   // round ends
        const float m = t / 2 + 1;
        const int x0 = (int)floorf(fminf(ax, bx) - m), x1 = (int)ceilf(fmaxf(ax, bx) + m), y0 = (int)floorf(fminf(ay, by) - m), y1 = (int)ceilf(fmaxf(ay, by) + m);
        const float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) {
                const float px_ = x + 0.5f - ax, py = y + 0.5f - ay;
                float k = l2 > 0 ? (px_ * dx + py * dy) / l2 : 0;
                k = k < 0 ? 0 : k > 1 ? 1 : k;
                const float ex = px_ - k * dx, ey = py - k * dy, v = t / 2 + 0.5f - sqrtf(ex * ex + ey * ey);
                put(x, y, c, v < 0 ? 0 : v > 1 ? 1 : v);
            }
    }
    // y: the middle of the capitals. Returns the width. A text wider than `most` is made smaller, then cut.
    float text(OsdFont f, float size, float x, float y, Col c, const std::string& s, float most = 0);
};
