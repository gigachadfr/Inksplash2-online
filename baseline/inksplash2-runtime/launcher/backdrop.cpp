// What is behind the interface: the Play page's illustration (assets/play-background.jpg, by JISUART, credited on the
// page), the same blurred and darkened behind the other pages and the frosted panels, moving lights over it. Without the
// file, lights and ink stains alone.
#include "widgets.h"
#include "embed.h"
#include "stb_image.h"

#include <algorithm>
#include <cmath>
#include <thread>

namespace {
struct Pic { vector<uint8_t> px; int w = 0, h = 0; };
Pic g_sharp, g_soft;
std::atomic<bool> g_ready{false};
std::thread g_thread;
SDL_Texture *t_sharp, *t_soft;
ImVec2 g_uv0, g_uv1, g_size;   // what the window shows of the picture

void load() {
    int w, h, n;
    unsigned char* p = stbi_load_from_memory(k_play_background, (int)k_play_background_len, &w, &h, &n, 4);
    if (!p) return;
    g_sharp.px.assign(p, p + (size_t)w * (size_t)h * 4);
    g_sharp.w = w; g_sharp.h = h;
    stbi_image_free(p);
    // the blurred one: small, then three box blurs each way (close to a gaussian)
    const int W = 192, H = 108, R = 5;
    vector<float> a((size_t)(W * H) * 3), b(a.size());
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int x0 = x * w / W, x1 = (x + 1) * w / W, y0 = y * h / H, y1 = (y + 1) * h / H, k = 0;
            float s[3] = {};
            for (int j = y0; j < y1; j += 2)
                for (int i = x0; i < x1; i += 2, k++)
                    for (int c = 0; c < 3; c++) s[c] += g_sharp.px[((size_t)j * (size_t)w + (size_t)i) * 4 + (size_t)c];
            for (int c = 0; c < 3; c++) a[(size_t)(y * W + x) * 3 + (size_t)c] = s[c] / (float)std::max(1, k);
        }
    for (int pass = 0; pass < 6; pass++) {
        bool hor = pass % 2 == 0;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
                for (int c = 0; c < 3; c++) {
                    float s = 0;
                    for (int d = -R; d <= R; d++) {
                        int i = hor ? std::clamp(x + d, 0, W - 1) : x, j = hor ? y : std::clamp(y + d, 0, H - 1);
                        s += a[(size_t)(j * W + i) * 3 + (size_t)c];
                    }
                    b[(size_t)(y * W + x) * 3 + (size_t)c] = s / (2 * R + 1);
                }
        a.swap(b);
    }
    g_soft.w = W; g_soft.h = H;
    g_soft.px.assign((size_t)(W * H) * 4, 255);
    for (size_t i = 0; i < (size_t)(W * H); i++)
        for (size_t c = 0; c < 3; c++) g_soft.px[i * 4 + c] = (uint8_t)std::clamp(a[i * 3 + c], 0.f, 255.f);
    g_ready = true;
}
ImTextureRef tr(SDL_Texture* t) { return ImTextureRef((ImTextureID)(intptr_t)t); }
}  // namespace

bool backdrop_has_picture() { return k_play_background_len > 0; }
const char* backdrop_credit() { return "JISUART"; }
void backdrop_init() {
    if (backdrop_has_picture()) g_thread = std::thread(load);
    if (g_shot_page >= 0 && g_thread.joinable()) g_thread.join();
}
void backdrop_free() {
    if (g_thread.joinable()) g_thread.join();
    if (t_sharp) SDL_DestroyTexture(t_sharp);
    if (t_soft) SDL_DestroyTexture(t_soft);
    t_sharp = t_soft = nullptr;
}

void backdrop_draw(float play) {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImGuiIO& io = ImGui::GetIO();
    ImVec2 z(0, 0), S = g_size = io.DisplaySize;
    if (g_ready && !t_sharp) {
        t_sharp = texture_from_rgba(g_sharp.px.data(), g_sharp.w, g_sharp.h);
        t_soft = texture_from_rgba(g_soft.px.data(), g_soft.w, g_soft.h);
        g_sharp.px = {};
        g_soft.px = {};
    }
    dl->AddRectFilled(z, S, U(COL_BG));
    float t = anim::t();
    if (t_sharp) {
        // cropped to fill the window, a little larger than it, following the mouse slightly
        ImGuiID id = 0x5A000001u;
        ImVec2 m = io.MousePos;
        bool in = m.x >= 0 && m.y >= 0 && m.x <= S.x && m.y <= S.y;
        float mx = anim::to(id, in && !anim::reduced() ? m.x / S.x - 0.5f : 0.f, 3.5f), my = anim::to(id + 1, in && !anim::reduced() ? m.y / S.y - 0.5f : 0.f, 3.5f);
        const float W = 1920, H = 1080, zoom = 1.035f;
        float k = std::max(S.x / W, S.y / H) * zoom, u = S.x / (W * k) / 2, v = S.y / (H * k) / 2;
        float cx = 0.5f + mx * (1 - 2 * u > 0.034f ? 0.03f : 0.9f * (1 - 2 * u)), cy = 0.5f + my * 0.9f * (1 - 2 * v > 0.034f ? 0.034f : 1 - 2 * v);
        cx = std::clamp(cx, u, 1 - u); cy = std::clamp(cy, v, 1 - v);
        g_uv0 = ImVec2(cx - u, cy - v); g_uv1 = ImVec2(cx + u, cy + v);
        float shown = anim::from(id + 2, 0, 1, 4.f);
        dl->AddImage(tr(t_soft), z, S, g_uv0, g_uv1, U(ImVec4(1, 1, 1, 1), shown));
        dl->AddRectFilled(z, S, U(COL_BG, 0.80f));
        if (play > 0.003f) {
            dl->AddImage(tr(t_sharp), z, S, g_uv0, g_uv1, U(ImVec4(1, 1, 1, 1), play * shown));
            ImVec4 d0 = alpha(COL_BG, 0), d1 = COL_BG;
            grad_rect(dl, ImVec2(0, S.y * 0.42f), S, d0, alpha(d1, 0.92f * play), 0, false);   // (the controls are at the bottom)
            grad_rect(dl, z, ImVec2(S.x, px(130)), alpha(d1, 0.60f * play), d0, 0, false);
            grad_rect(dl, z, ImVec2(px(300), S.y), alpha(d1, 0.55f * play), d0, 0, true);
        }
    } else {
        for (int i = 0; i < 5; i++) {
            ImVec4 c = i % 3 == 0 ? COL_PINK : i % 3 == 1 ? COL_PURPLE : theme().a;
            fx_splat(dl, ImVec2(S.x * (0.12f + 0.21f * (float)i), S.y * (i % 2 ? 0.30f : 0.62f)), px(150 + 34 * (float)(i % 3)), c, i, t * 0.03f + (float)i, 0.10f + 0.12f * play);
        }
    }
    // the lights
    float a = 0.17f - 0.07f * play;
    fx_glow(dl, ImVec2(S.x * (0.16f + 0.05f * std::sin(t * 0.21f)), S.y * (-0.06f + 0.05f * std::cos(t * 0.17f))), S.x * 0.42f, theme().a, a);
    fx_glow(dl, ImVec2(S.x * (0.95f + 0.04f * std::cos(t * 0.19f)), S.y * (0.18f + 0.07f * std::sin(t * 0.23f))), S.x * 0.40f, COL_PINK, a);
    fx_glow(dl, ImVec2(S.x * (0.52f + 0.08f * std::sin(t * 0.13f)), S.y * 1.12f), S.x * 0.46f, COL_PURPLE, a * 1.25f);
    anim::ambient();
}

void backdrop_glass(ImDrawList* dl, ImVec2 a, ImVec2 b, float r, float dark) {
    if (t_soft && g_size.x > 0) {
        auto uv = [&](ImVec2 p) { return ImVec2(g_uv0.x + (g_uv1.x - g_uv0.x) * p.x / g_size.x, g_uv0.y + (g_uv1.y - g_uv0.y) * p.y / g_size.y); };
        dl->AddImageRounded(tr(t_soft), a, b, uv(a), uv(b), U(ImVec4(1, 1, 1, 1), 0.96f), r);
    }
    dl->AddRectFilled(a, b, U(ImVec4(0.075f, 0.050f, 0.130f, 1), t_soft ? dark : 0.86f), r);
    dl->AddRect(a, b, U(ImVec4(1, 1, 1, 0.13f)), r, px(1), 0);
}
