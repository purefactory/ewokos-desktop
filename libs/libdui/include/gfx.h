/* Minimal software drawing helpers for desktop surfaces (ARGB8888 0xAARRGGBB).
 * Header-only; shared by deskd, /bin/nsh, and native Desk clients. */
#ifndef APPS_GFX_H
#define APPS_GFX_H

#include <stdint.h>
#include <string.h>
#include "gfx_font8x16.h"

#define GFX_ARGB(a, r, g, b) \
    (((uint32_t)(a) << 24) | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))

typedef struct {
    uint32_t* px;
    int32_t w;
    int32_t h;
    int32_t stride_px;
} gfx_t;

static inline void gfx_init(gfx_t* g, void* pixels, uint32_t w, uint32_t h, uint32_t stride) {
    g->px = (uint32_t*)pixels;
    g->w = (int32_t)w;
    g->h = (int32_t)h;
    g->stride_px = (int32_t)(stride / 4u);
}

static inline void gfx_clear(gfx_t* g, uint32_t color) {
    for (int32_t y = 0; y < g->h; y++) {
        uint32_t* row = g->px + (uint32_t)y * g->stride_px;
        for (int32_t x = 0; x < g->w; x++)
            row[x] = color;
    }
}

static inline void gfx_fill(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > g->w) w = g->w - x;
    if (y + h > g->h) h = g->h - y;
    if (w <= 0 || h <= 0)
        return;
    for (int32_t yy = y; yy < y + h; yy++) {
        uint32_t* row = g->px + (uint32_t)yy * g->stride_px + x;
        for (int32_t xx = 0; xx < w; xx++)
            row[xx] = color;
    }
}

static inline void gfx_pixel(gfx_t* g, int32_t x, int32_t y, uint32_t color) {
    if (x < 0 || y < 0 || x >= g->w || y >= g->h)
        return;
    g->px[(uint32_t)y * g->stride_px + x] = color;
}

static inline void gfx_hgradient(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        uint32_t c0, uint32_t c1) {
    if (w <= 0 || h <= 0)
        return;
    int32_t r0 = (c0 >> 16) & 0xFF, g0 = (c0 >> 8) & 0xFF, b0 = c0 & 0xFF;
    int32_t r1 = (c1 >> 16) & 0xFF, g1 = (c1 >> 8) & 0xFF, b1 = c1 & 0xFF;
    for (int32_t yy = y; yy < y + h; yy++) {
        if (yy < 0 || yy >= g->h) continue;
        for (int32_t xx = x; xx < x + w; xx++) {
            if (xx < 0 || xx >= g->w) continue;
            int32_t t = xx - x;
            int32_t r = r0 + (r1 - r0) * t / (w > 1 ? w - 1 : 1);
            int32_t gg = g0 + (g1 - g0) * t / (w > 1 ? w - 1 : 1);
            int32_t b = b0 + (b1 - b0) * t / (w > 1 ? w - 1 : 1);
            g->px[(uint32_t)yy * g->stride_px + xx] = GFX_ARGB(0xFF, r, gg, b);
        }
    }
}

static inline void gfx_vgradient(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        uint32_t c0, uint32_t c1) {
    if (w <= 0 || h <= 0)
        return;
    int32_t r0 = (c0 >> 16) & 0xFF, g0 = (c0 >> 8) & 0xFF, b0 = c0 & 0xFF;
    int32_t r1 = (c1 >> 16) & 0xFF, g1 = (c1 >> 8) & 0xFF, b1 = c1 & 0xFF;
    for (int32_t yy = y; yy < y + h; yy++) {
        if (yy < 0 || yy >= g->h) continue;
        int32_t t = yy - y;
        int32_t r = r0 + (r1 - r0) * t / (h > 1 ? h - 1 : 1);
        int32_t gg = g0 + (g1 - g0) * t / (h > 1 ? h - 1 : 1);
        int32_t b = b0 + (b1 - b0) * t / (h > 1 ? h - 1 : 1);
        uint32_t color = GFX_ARGB(0xFF, r, gg, b);
        uint32_t* row = g->px + (uint32_t)yy * g->stride_px;
        int32_t x0 = x < 0 ? 0 : x;
        int32_t x1 = x + w > g->w ? g->w : x + w;
        for (int32_t xx = x0; xx < x1; xx++)
            row[xx] = color;
    }
}

static inline void gfx_outline(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t t, uint32_t color) {
    gfx_fill(g, x, y, w, t, color);
    gfx_fill(g, x, y + h - t, w, t, color);
    gfx_fill(g, x, y, t, h, color);
    gfx_fill(g, x + w - t, y, t, h, color);
}

static inline void gfx_round_rect_fill(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, uint32_t color) {
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    gfx_fill(g, x + r, y, w - 2 * r, h, color);
    gfx_fill(g, x, y + r, r, h - 2 * r, color);
    gfx_fill(g, x + w - r, y + r, r, h - 2 * r, color);
    for (int32_t dy = 0; dy < r; dy++) {
        for (int32_t dx = 0; dx < r; dx++) {
            int32_t ax = r - dx;
            int32_t ay = r - dy;
            if (ax * ax + ay * ay <= r * r) {
                gfx_pixel(g, x + dx, y + dy, color);
                gfx_pixel(g, x + w - 1 - dx, y + dy, color);
                gfx_pixel(g, x + dx, y + h - 1 - dy, color);
                gfx_pixel(g, x + w - 1 - dx, y + h - 1 - dy, color);
            }
        }
    }
}

static inline void gfx_round_rect_outline(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, int32_t t, uint32_t color) {
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    gfx_fill(g, x + r, y, w - 2 * r, t, color);
    gfx_fill(g, x + r, y + h - t, w - 2 * r, t, color);
    gfx_fill(g, x, y + r, t, h - 2 * r, color);
    gfx_fill(g, x + w - t, y + r, t, h - 2 * r, color);
    for (int32_t k = 0; k < t; k++) {
        int32_t rr = r - k;
        for (int32_t dy = 0; dy < r; dy++) {
            for (int32_t dx = 0; dx < r; dx++) {
                int32_t ax = r - dx;
                int32_t ay = r - dy;
                int32_t d = ax * ax + ay * ay;
                if (d <= r * r && d > (rr - 1) * (rr - 1) + 1) {
                    gfx_pixel(g, x + dx, y + dy, color);
                    gfx_pixel(g, x + w - 1 - dx, y + dy, color);
                    gfx_pixel(g, x + dx, y + h - 1 - dy, color);
                    gfx_pixel(g, x + w - 1 - dx, y + h - 1 - dy, color);
                }
            }
        }
    }
}

static inline void gfx_circle_fill(gfx_t* g, int32_t cx, int32_t cy, int32_t r, uint32_t color) {
    for (int32_t dy = -r; dy <= r; dy++) {
        for (int32_t dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy <= r * r)
                gfx_pixel(g, cx + dx, cy + dy, color);
        }
    }
}

static inline void gfx_blit(gfx_t* dst, const gfx_t* src,
        int32_t dx, int32_t dy, int32_t w, int32_t h) {
    if (dx < 0) { w += dx; dx = 0; }
    if (dy < 0) { h += dy; dy = 0; }
    if (dx + w > dst->w) w = dst->w - dx;
    if (dy + h > dst->h) h = dst->h - dy;
    if (w <= 0 || h <= 0)
        return;
    for (int32_t y = 0; y < h; y++) {
        uint32_t* drow = dst->px + (uint32_t)(dy + y) * dst->stride_px + dx;
        const uint32_t* srow = src->px + (uint32_t)y * src->stride_px;
        memcpy(drow, srow, (size_t)w * 4u);
    }
}

static inline int32_t gfx_text_width(const char* s, int32_t scale) {
    if (s == NULL) return 0;
    int32_t n = (int32_t)strlen(s);
    return n * 8 * scale;
}

static inline void gfx_text(gfx_t* g, int32_t x, int32_t y, const char* s,
        uint32_t color, int32_t scale) {
    if (s == NULL || scale < 1) return;
    for (; *s != 0; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch >= 32 && ch < 127) {
            const unsigned char* glyph = gfx_font8x16[ch - 32];
            for (int32_t gy = 0; gy < 16; gy++) {
                unsigned char bits = glyph[gy];
                for (int32_t gx = 0; gx < 8; gx++) {
                    if ((bits & (0x80u >> gx)) != 0) {
                        if (scale == 1)
                            gfx_pixel(g, x + gx, y + gy, color);
                        else
                            gfx_fill(g, x + gx * scale, y + gy * scale, scale, scale, color);
                    }
                }
            }
        }
        x += 8 * scale;
    }
}

#endif /* APPS_GFX_H */
