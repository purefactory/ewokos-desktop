/* desk_cache.c — 8-entry LRU 9-slice Gaussian SDF shadow cache with ARM64 NEON. */
#include "desk_cache.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <dui/desk_simd.h>
#include <dui/dui_draw.h>

#define SHADOW_CACHE_SLOTS 8

typedef struct {
    bool     used;
    int32_t  r;
    int32_t  blur;
    int32_t  dy;
    uint8_t  base_a;
    int32_t  corner_w;
    int32_t  top_in;
    int32_t  bot_in;
    int32_t  slice_l;  /* blur + corner_w */
    int32_t  slice_t;  /* blur - dy + top_in */
    int32_t  slice_b;  /* blur + dy + bot_in */
    int32_t  tw;       /* template width */
    int32_t  th;       /* template height */
    uint8_t* mask;     /* tw * th 8-bit final alpha mask (already scaled by base_a) */
    uint64_t last_use;
} shadow_entry_t;

static shadow_entry_t g_shadow_cache[SHADOW_CACHE_SLOTS];
static uint64_t       g_shadow_tick = 1;

static inline float sc_abs(float v) { return v < 0.0f ? -v : v; }
static inline float sc_min(float a, float b) { return a < b ? a : b; }
static inline float sc_max(float a, float b) { return a > b ? a : b; }
static inline float sc_clamp(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
static inline int32_t sc_imin(int32_t a, int32_t b) { return a < b ? a : b; }
static inline int32_t sc_imax(int32_t a, int32_t b) { return a > b ? a : b; }

static float sc_rrect_sdf(float px, float py, float x, float y, float w, float h, float r) {
    float hw = w * 0.5f, hh = h * 0.5f;
    float cx = x + hw, cy = y + hh;
    float rr = sc_min(r, sc_min(hw, hh));
    float qx = sc_abs(px - cx) - (hw - rr);
    float qy = sc_abs(py - cy) - (hh - rr);
    float ox = sc_max(qx, 0.0f), oy = sc_max(qy, 0.0f);
    float outside = __builtin_sqrtf(ox * ox + oy * oy);
    float inside = sc_min(sc_max(qx, qy), 0.0f);
    return outside + inside - rr;
}

/* Matches libdui/dui_draw.c's exact Gaussian CDF tail approximation. */
static float sc_gaussian_cdf_tail(float z) {
    if (z <= 0.0f) return 1.0f;
    float x = z * 0.70710678f;
    float t = 1.0f / (1.0f + 0.3275911f * x);
    float poly = t * (0.254829592f + t * (-0.284496736f + t * (1.421413741f +
                 t * (-1.453152027f + t * 1.061405429f))));
    return poly * expf(-x * x);
}

static shadow_entry_t* get_or_build_shadow(int32_t r, int32_t blur, int32_t dy, uint8_t base_a) {
    for (int i = 0; i < SHADOW_CACHE_SLOTS; i++) {
        shadow_entry_t* e = &g_shadow_cache[i];
        if (e->used && e->r == r && e->blur == blur && e->dy == dy && e->base_a == base_a) {
            e->last_use = g_shadow_tick++;
            return e;
        }
    }

    int victim = 0;
    for (int i = 0; i < SHADOW_CACHE_SLOTS; i++) {
        if (!g_shadow_cache[i].used) {
            victim = i;
            break;
        }
        if (g_shadow_cache[i].last_use < g_shadow_cache[victim].last_use)
            victim = i;
    }

    float fb = (float)blur;
    float fr = (float)r + fb * 0.15f;
    int32_t corner_w = (int32_t)ceilf(fr) + 1;
    if (corner_w < r + 1) corner_w = r + 1;
    int32_t top_in = sc_imax(r + 1, dy + corner_w);
    int32_t bot_in = sc_imax(r + 1, corner_w - dy);
    if (top_in < 1) top_in = 1;
    if (bot_in < 1) bot_in = 1;

    int32_t cw = 2 * corner_w + 1;
    int32_t ch = top_in + bot_in + 1;
    int32_t tw = cw + 2 * blur;
    int32_t th = ch + 2 * blur;
    if (tw <= 0 || th <= 0 || tw > 512 || th > 512)
        return NULL;

    uint8_t* mask = (uint8_t*)calloc((size_t)tw * (size_t)th, 1u);
    if (mask == NULL)
        return NULL;

    /* Template shadow box sits at [0..tw) x [0..th); template window sits at
     * (wx = blur, wy = blur - dy, cw, ch); template shadow rect sits at
     * (sx = blur, sy = blur, cw, ch). */
    float wx = (float)blur;
    float wy = (float)(blur - dy);
    float sx = (float)blur;
    float sy = (float)blur;
    float fcw = (float)cw;
    float fch = (float)ch;
    float wfr = (float)r;

    float sigma = fb * 0.36f;
    if (sigma < 1.0f) sigma = 1.0f;
    float inv_sigma = 1.0f / sigma;
    float tail = sc_gaussian_cdf_tail(fb * inv_sigma);
    float inv_span = 1.0f / (1.0f - tail);

    for (int32_t ty = 0; ty < th; ty++) {
        float fpy = (float)ty + 0.5f;
        uint8_t* row = mask + (size_t)ty * (size_t)tw;
        for (int32_t tx = 0; tx < tw; tx++) {
            float fpx = (float)tx + 0.5f;
            float dw = sc_rrect_sdf(fpx, fpy, wx, wy, fcw, fch, wfr);
            float out_cov = sc_clamp(dw + 0.5f, 0.0f, 1.0f);
            if (out_cov <= 0.0f)
                continue;
            float d = sc_rrect_sdf(fpx, fpy, sx, sy, fcw, fch, fr);
            if (d >= fb)
                continue;
            float a = (sc_gaussian_cdf_tail(d * inv_sigma) - tail) * inv_span * out_cov;
            if (a <= 0.002f)
                continue;
            if (a > 1.0f) a = 1.0f;
            uint32_t cov256 = (uint32_t)(a * 256.0f + 0.5f);
            uint32_t eff = ((uint32_t)base_a * cov256) >> 8;
            if (eff > 255u) eff = 255u;
            row[tx] = (uint8_t)eff;
        }
    }

    shadow_entry_t* e = &g_shadow_cache[victim];
    if (e->mask != NULL)
        free(e->mask);
    e->used     = true;
    e->r        = r;
    e->blur     = blur;
    e->dy       = dy;
    e->base_a   = base_a;
    e->corner_w = corner_w;
    e->top_in   = top_in;
    e->bot_in   = bot_in;
    e->slice_l  = blur + corner_w;
    e->slice_t  = blur - dy + top_in;
    e->slice_b  = blur + dy + bot_in;
    e->tw       = tw;
    e->th       = th;
    e->mask     = mask;
    e->last_use = g_shadow_tick++;
    return e;
}

static inline void blit_shadow_row(uint32_t* dst_row, const uint8_t* mrow,
        int32_t bx0, int32_t bx1, int32_t slice_l, int32_t mid_x0, int32_t mid_x1,
        int32_t cx0, int32_t cx1, uint32_t rgb, bool skip_middle) {
    /* Left slice: [bx0 .. mid_x0) -> template [0 .. slice_l) */
    int32_t lx0 = sc_imax(bx0, cx0);
    int32_t lx1 = sc_imin(mid_x0, cx1);
    if (lx1 > lx0) {
        desk_simd_blend_mask_opaque(dst_row + lx0, mrow + (lx0 - bx0), rgb, (size_t)(lx1 - lx0));
    }

    /* Middle stretched slice: [mid_x0 .. mid_x1) -> constant template[slice_l] */
    if (!skip_middle) {
        uint8_t ma = mrow[slice_l];
        if (ma != 0u) {
            int32_t mx0 = sc_imax(mid_x0, cx0);
            int32_t mx1 = sc_imin(mid_x1, cx1);
            if (mx1 > mx0) {
                desk_simd_blend_const_opaque(dst_row + mx0, rgb, ma, (size_t)(mx1 - mx0));
            }
        }
    }

    /* Right slice: [mid_x1 .. bx1) -> template [slice_l + 1 .. tw) */
    int32_t rx0 = sc_imax(mid_x1, cx0);
    int32_t rx1 = sc_imin(bx1, cx1);
    if (rx1 > rx0) {
        desk_simd_blend_mask_opaque(dst_row + rx0,
                mrow + (slice_l + 1) + (rx0 - mid_x1),
                rgb, (size_t)(rx1 - rx0));
    }
}

void desk_shadow_draw_cached(gfx_t* fb,
        int32_t clip_x0, int32_t clip_y0, int32_t clip_x1, int32_t clip_y1,
        int32_t ox, int32_t oy, int32_t ow, int32_t oh,
        int32_t r, int32_t blur, int32_t dy, uint32_t argb) {
    if (fb == NULL || fb->px == NULL || blur <= 0 || ow <= 0 || oh <= 0)
        return;
    uint8_t base_a = (uint8_t)(argb >> 24);
    if (base_a == 0u)
        return;
    if (r < 0) r = 0;

    int32_t bx0 = ox - blur;
    int32_t by0 = oy - blur + dy;
    int32_t bx1 = ox + ow + blur;
    int32_t by1 = oy + oh + blur + dy;

    int32_t cx0 = sc_imax(bx0, sc_imax(clip_x0, 0));
    int32_t cy0 = sc_imax(by0, sc_imax(clip_y0, 0));
    int32_t cx1 = sc_imin(bx1, sc_imin(clip_x1, fb->w));
    int32_t cy1 = sc_imin(by1, sc_imin(clip_y1, fb->h));
    if (cx0 >= cx1 || cy0 >= cy1)
        return;

    shadow_entry_t* e = get_or_build_shadow(r, blur, dy, base_a);
    if (e == NULL || ow < 2 * e->corner_w + 1 || oh < e->top_in + e->bot_in + 1) {
        dui_draw_shadow_outside_rrect(fb, ox, oy, ow, oh, r, blur, dy, argb);
        return;
    }

    uint32_t rgb = argb & 0x00FFFFFFu;
    int32_t mid_x0 = bx0 + e->slice_l;
    int32_t mid_x1 = bx1 - e->slice_l;
    int32_t mid_y0 = by0 + e->slice_t;
    int32_t mid_y1 = by1 - e->slice_b;

    /* 1. Top slice: [by0 .. mid_y0) -> template rows [0 .. slice_t) */
    int32_t ty0 = sc_imax(by0, cy0);
    int32_t ty1 = sc_imin(mid_y0, cy1);
    for (int32_t py = ty0; py < ty1; py++) {
        uint32_t* drow = fb->px + (size_t)py * (size_t)fb->stride_px;
        const uint8_t* mrow = e->mask + (size_t)(py - by0) * (size_t)e->tw;
        blit_shadow_row(drow, mrow, bx0, bx1, e->slice_l, mid_x0, mid_x1, cx0, cx1, rgb, false);
    }

    /* 2. Middle vertical band: [mid_y0 .. mid_y1) -> repeats template row [slice_t],
     *    skipping the entire interior window area! */
    int32_t my0 = sc_imax(mid_y0, cy0);
    int32_t my1 = sc_imin(mid_y1, cy1);
    if (my1 > my0) {
        const uint8_t* mrow = e->mask + (size_t)e->slice_t * (size_t)e->tw;
        for (int32_t py = my0; py < my1; py++) {
            uint32_t* drow = fb->px + (size_t)py * (size_t)fb->stride_px;
            blit_shadow_row(drow, mrow, bx0, bx1, e->slice_l, mid_x0, mid_x1, cx0, cx1, rgb, true);
        }
    }

    /* 3. Bottom slice: [mid_y1 .. by1) -> template rows [slice_t + 1 .. th) */
    int32_t by_s0 = sc_imax(mid_y1, cy0);
    int32_t by_s1 = sc_imin(by1, cy1);
    for (int32_t py = by_s0; py < by_s1; py++) {
        uint32_t* drow = fb->px + (size_t)py * (size_t)fb->stride_px;
        const uint8_t* mrow = e->mask + (size_t)(e->slice_t + 1 + (py - mid_y1)) * (size_t)e->tw;
        blit_shadow_row(drow, mrow, bx0, bx1, e->slice_l, mid_x0, mid_x1, cx0, cx1, rgb, false);
    }
}
