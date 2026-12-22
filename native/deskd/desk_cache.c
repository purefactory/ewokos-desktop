/* desk_cache.c — 8-entry LRU 9-slice 2D Gaussian two-layer macOS shadow cache
 * with ARM64 NEON blitting.
 *
 * Authentic macOS (Sonoma/Sequoia) window shadows combine two physically
 * grounded layers baked into a single cached 9-slice alpha mask:
 *   1. Wide soft key-light elevation shadow (downward offset, slight top/side
 *      inset, true 2D Gaussian corner feathering — zero flat shelf or crease).
 *   2. Subtle tight contact / ambient-occlusion shadow hugging the window rim.
 * Both layers are computed via exact Kovesi 3-pass O(1) separable box blur on
 * the small 9-slice template (~1.5 ms once on cache miss, 0 ms on hits) and
 * quantized with 2x2 Bayer dithering so long gradients have zero 8-bit banding. */
#include "desk_cache.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <dui/desk_simd.h>
#include <dui/dui_draw.h>

#define SHADOW_CACHE_SLOTS 8
#define SHADOW_MAX_DIM     768

typedef struct {
    bool     used;
    int32_t  r;
    int32_t  blur;
    int32_t  dy;
    uint8_t  base_a;
    int32_t  corner_w;
    int32_t  top_in;
    int32_t  bot_in;
    int32_t  side_pad;
    int32_t  top_pad;
    int32_t  bot_pad;
    int32_t  slice_l;  /* side_pad + corner_w */
    int32_t  slice_t;  /* top_pad + top_in */
    int32_t  slice_b;  /* bot_pad + bot_in */
    int32_t  tw;       /* template width  = 2 * slice_l + 1 */
    int32_t  th;       /* template height = slice_t + 1 + slice_b */
    uint8_t* mask;     /* tw * th 8-bit final alpha mask (scaled by base_a) */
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

/* Compute exact Kovesi 3-pass box-blur half-widths matching Gaussian sigma.
 * Returns total support radius (sum of the 3 half-widths), clamped to <= max_rad. */
static int32_t compute_box_radii(float sigma, int32_t max_rad, int32_t out_r[3]) {
    if (sigma <= 0.35f || max_rad <= 0) {
        out_r[0] = out_r[1] = out_r[2] = 0;
        return 0;
    }
    float w_ideal = __builtin_sqrtf(4.0f * sigma * sigma + 1.0f);
    int32_t wl = (int32_t)floorf(w_ideal);
    if ((wl & 1) == 0) wl--;
    if (wl < 1) wl = 1;
    int32_t wu = wl + 2;
    float m_ideal = (12.0f * sigma * sigma - 3.0f * (float)(wl * wl) -
                     12.0f * (float)wl - 9.0f) / (float)(-4 * wl - 4);
    int32_t m = (int32_t)floorf(m_ideal + 0.5f);
    if (m < 0) m = 0;
    if (m > 3) m = 3;
    int32_t total = 0;
    for (int i = 0; i < 3; i++) {
        int32_t w = (i < m) ? wl : wu;
        out_r[i] = (w - 1) / 2;
        total += out_r[i];
    }
    while (total > max_rad) {
        bool shrunk = false;
        for (int i = 2; i >= 0 && total > max_rad; i--) {
            if (out_r[i] > 0) {
                out_r[i]--;
                total--;
                shrunk = true;
            }
        }
        if (!shrunk) break;
    }
    return total;
}

static void raster_rrect_mask(float* dst, int32_t tw, int32_t th,
        float rx, float ry, float rw, float rh, float rr) {
    if (rw <= 0.0f || rh <= 0.0f) {
        memset(dst, 0, (size_t)tw * (size_t)th * sizeof(float));
        return;
    }
    for (int32_t y = 0; y < th; y++) {
        float fpy = (float)y + 0.5f;
        float* row = dst + (size_t)y * (size_t)tw;
        for (int32_t x = 0; x < tw; x++) {
            float d = sc_rrect_sdf((float)x + 0.5f, fpy, rx, ry, rw, rh, rr);
            row[x] = sc_clamp(0.5f - d, 0.0f, 1.0f);
        }
    }
}

static void box_blur_h(const float* src, float* dst, int32_t w, int32_t h, int32_t rad) {
    if (rad <= 0) {
        memcpy(dst, src, (size_t)w * (size_t)h * sizeof(float));
        return;
    }
    float inv = 1.0f / (float)(2 * rad + 1);
    for (int32_t y = 0; y < h; y++) {
        const float* srow = src + (size_t)y * (size_t)w;
        float* drow = dst + (size_t)y * (size_t)w;
        float acc = 0.0f;
        int32_t kmax = rad < w ? rad : w - 1;
        for (int32_t k = 0; k <= kmax; k++)
            acc += srow[k];
        for (int32_t x = 0; x < w; x++) {
            drow[x] = acc * inv;
            int32_t add_x = x + rad + 1;
            int32_t rem_x = x - rad;
            if (add_x < w) acc += srow[add_x];
            if (rem_x >= 0) acc -= srow[rem_x];
        }
    }
}

static void box_blur_v(const float* src, float* dst, int32_t w, int32_t h, int32_t rad) {
    if (rad <= 0) {
        memcpy(dst, src, (size_t)w * (size_t)h * sizeof(float));
        return;
    }
    float inv = 1.0f / (float)(2 * rad + 1);
    for (int32_t x = 0; x < w; x++) {
        float acc = 0.0f;
        int32_t kmax = rad < h ? rad : h - 1;
        for (int32_t k = 0; k <= kmax; k++)
            acc += src[(size_t)k * (size_t)w + (size_t)x];
        for (int32_t y = 0; y < h; y++) {
            dst[(size_t)y * (size_t)w + (size_t)x] = acc * inv;
            int32_t add_y = y + rad + 1;
            int32_t rem_y = y - rad;
            if (add_y < h) acc += src[(size_t)add_y * (size_t)w + (size_t)x];
            if (rem_y >= 0) acc -= src[(size_t)rem_y * (size_t)w + (size_t)x];
        }
    }
}

static void gaussian_blur_2d(float* buf, float* tmp, int32_t w, int32_t h, const int32_t rads[3]) {
    for (int p = 0; p < 3; p++) {
        if (rads[p] <= 0) continue;
        box_blur_h(buf, tmp, w, h, rads[p]);
        box_blur_v(tmp, buf, w, h, rads[p]);
    }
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
    /* Layer 1: Wide soft key-light Gaussian (3 * sigma1 <= blur -> fades to 0
     * naturally inside the bounding box with zero hard edge). */
    float sigma1 = sc_max(1.2f, fb * 0.32f);
    int32_t rads1[3];
    int32_t rad1 = compute_box_radii(sigma1, blur, rads1);

    /* Layer 2: Tight ambient contact Gaussian hugging the window perimeter. */
    float sigma2 = sc_clamp(fb * 0.085f, 1.5f, 8.5f);
    int32_t rads2[3];
    int32_t rad2 = compute_box_radii(sigma2, blur, rads2);

    int32_t side_pad = blur;
    int32_t dy_pos = dy > 0 ? dy : 0;
    int32_t dy_neg = dy < 0 ? -dy : 0;
    int32_t bot_pad = blur + dy_pos;
    int32_t top_pad = sc_imax(blur - dy_pos, rad2 + 4);
    if (dy_neg > 0)
        top_pad = blur + dy_neg;
    else if (top_pad > blur)
        top_pad = blur;

    int32_t corner_w = r + rad1 + 1;
    if (corner_w < r + 2) corner_w = r + 2;
    int32_t top_in = dy_pos + r + rad1 + 1;
    int32_t bot_in = dy_neg + r + rad1 + 1;
    if (top_in < r + 2) top_in = r + 2;
    if (bot_in < r + 2) bot_in = r + 2;

    int32_t cw = 2 * corner_w + 1;
    int32_t ch = top_in + bot_in + 1;
    int32_t tw = cw + 2 * side_pad;
    int32_t th = top_pad + ch + bot_pad;
    if (tw <= 0 || th <= 0 || tw > SHADOW_MAX_DIM || th > SHADOW_MAX_DIM)
        return NULL;

    size_t npix = (size_t)tw * (size_t)th;
    uint8_t* mask = (uint8_t*)calloc(npix, 1u);
    float* key_buf = (float*)malloc(npix * sizeof(float));
    float* ao_buf  = (float*)malloc(npix * sizeof(float));
    float* tmp_buf = (float*)malloc(npix * sizeof(float));
    if (mask == NULL || key_buf == NULL || ao_buf == NULL || tmp_buf == NULL) {
        free(mask);
        free(key_buf);
        free(ao_buf);
        free(tmp_buf);
        return NULL;
    }

    float wx = (float)side_pad;
    float wy = (float)top_pad;
    float fcw = (float)cw;
    float fch = (float)ch;
    float wfr = (float)r;

    /* Layer 1: Key-light silhouette shifted down by dy with slight overhead
     * perspective inset (~2-3px) so side/top edges taper gracefully like macOS. */
    float inset_x = fb >= 48.0f ? 3.0f : (fb >= 24.0f ? 1.5f : 0.0f);
    float inset_t = fb >= 48.0f ? 2.0f : (fb >= 24.0f ? 1.0f : 0.0f);
    float key_r = sc_max(0.0f, wfr - inset_x * 0.5f);
    raster_rrect_mask(key_buf, tw, th,
            wx + inset_x, wy + (float)dy + inset_t,
            fcw - 2.0f * inset_x, fch - inset_t, key_r);
    gaussian_blur_2d(key_buf, tmp_buf, tw, th, rads1);

    /* Layer 2: Tight ambient contact shadow hugging the window (small +1..3px
     * vertical drop so bottom edge reads grounded without a harsh top halo). */
    float dy_ao = sc_clamp((float)dy * 0.09f, 0.5f, 3.0f);
    raster_rrect_mask(ao_buf, tw, th, wx, wy + dy_ao, fcw, fch, wfr);
    gaussian_blur_2d(ao_buf, tmp_buf, tw, th, rads2);

    float key_alpha = (float)base_a / 255.0f;
    float ao_alpha  = sc_min(0.28f, key_alpha * 0.34f);

    /* 2x2 Bayer ordered dither thresholds in [0.125, 0.875] eliminate 8-bit
     * contour banding on long smooth shadows over dark & light wallpapers. */
    static const float bayer2x2[4] = { 0.125f, 0.625f, 0.875f, 0.375f };

    for (int32_t ty = 0; ty < th; ty++) {
        float fpy = (float)ty + 0.5f;
        size_t row_off = (size_t)ty * (size_t)tw;
        uint8_t* mrow = mask + row_off;
        const float* krow = key_buf + row_off;
        const float* arow = ao_buf + row_off;
        int by = (ty & 1) << 1;
        for (int32_t tx = 0; tx < tw; tx++) {
            float dw = sc_rrect_sdf((float)tx + 0.5f, fpy, wx, wy, fcw, fch, wfr);
            float out_cov = sc_clamp(dw + 0.5f, 0.0f, 1.0f);
            if (out_cov <= 0.0f)
                continue;
            float a1 = krow[tx] * key_alpha;
            float a2 = arow[tx] * ao_alpha;
            float a = (a1 + a2 * (1.0f - a1)) * out_cov;
            if (a <= 0.0015f)
                continue;
            float scaled = a * 255.0f + bayer2x2[by | (tx & 1)];
            int32_t q = (int32_t)scaled;
            if (q > 255) q = 255;
            if (q > 0) mrow[tx] = (uint8_t)q;
        }
    }

    free(key_buf);
    free(ao_buf);
    free(tmp_buf);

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
    e->side_pad = side_pad;
    e->top_pad  = top_pad;
    e->bot_pad  = bot_pad;
    e->slice_l  = side_pad + corner_w;
    e->slice_t  = top_pad + top_in;
    e->slice_b  = bot_pad + bot_in;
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

    shadow_entry_t* e = get_or_build_shadow(r, blur, dy, base_a);
    if (e == NULL || ow < 2 * e->corner_w + 1 || oh < e->top_in + e->bot_in + 1) {
        dui_draw_shadow_outside_rrect(fb, ox, oy, ow, oh, r, blur, dy, argb);
        return;
    }

    int32_t bx0 = ox - e->side_pad;
    int32_t by0 = oy - e->top_pad;
    int32_t bx1 = ox + ow + e->side_pad;
    int32_t by1 = oy + oh + e->bot_pad;

    int32_t cx0 = sc_imax(bx0, sc_imax(clip_x0, 0));
    int32_t cy0 = sc_imax(by0, sc_imax(clip_y0, 0));
    int32_t cx1 = sc_imin(bx1, sc_imin(clip_x1, fb->w));
    int32_t cy1 = sc_imin(by1, sc_imin(clip_y1, fb->h));
    if (cx0 >= cx1 || cy0 >= cy1)
        return;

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
