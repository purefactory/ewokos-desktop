/* libdui/draw — anti-aliased rounded rect / circle / outline / shadow / frost.
 *
 * Coverage is derived from a signed distance to the rounded-rect outline
 * (negative inside) and the usual 1px pixel filter width: cov = clamp(0.5 - d).
 * All output is alpha-over composited onto the gfx_t ARGB8888 surface. */
#include <stdbool.h>
#include "dui/dui_draw.h"
#include "dui/desk_simd.h"

static inline float f_abs(float v) { return v < 0.0f ? -v : v; }
static inline float f_min(float a, float b) { return a < b ? a : b; }
static inline float f_max(float a, float b) { return a > b ? a : b; }
static inline float f_clamp(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Signed distance to a rounded rect (x..x+w, y..y+h) with radius r.
 * Negative inside. Pixel centres are at integer + 0.5. */
static float rrect_sdf(float px, float py, float x, float y, float w, float h, float r) {
    float hw = w * 0.5f, hh = h * 0.5f;
    float cx = x + hw, cy = y + hh;
    float rr = f_min(r, f_min(hw, hh));
    float qx = f_abs(px - cx) - (hw - rr);
    float qy = f_abs(py - cy) - (hh - rr);
    float ox = f_max(qx, 0.0f), oy = f_max(qy, 0.0f);
    float outside = (ox * ox + oy * oy);
    outside = __builtin_sqrtf(outside);
    float inside = f_min(f_max(qx, qy), 0.0f);
    return outside + inside - rr;
}

/* Scale an ARGB colour's alpha by extra coverage in [0,1]. */
static inline uint32_t scale_alpha(uint32_t color, uint32_t cov256) {
    uint32_t a = (color >> 24) & 0xFFu;
    a = (a * cov256) >> 8;
    if (a > 255u) a = 255u;
    return (color & 0x00FFFFFFu) | (a << 24);
}

/* Source-over compositing of src (ARGB, non-premultiplied) onto dst.
 * Fast zero-division path when dst is opaque (da == 255, the 99% framebuffer
 * case), with exact general Porter-Duff fallback for transparent targets. */
static inline uint32_t blend_px(uint32_t dst, uint32_t src) {
    uint32_t sa = src >> 24;
    if (sa == 0u) return dst;
    if (sa == 255u) return src | 0xFF000000u;
    uint32_t da = dst >> 24;
    uint32_t inv = 255u - sa;
    uint32_t sr = (src >> 16) & 0xFFu, sg = (src >> 8) & 0xFFu, sb = src & 0xFFu;
    uint32_t dr = (dst >> 16) & 0xFFu, dg = (dst >> 8) & 0xFFu, db = dst & 0xFFu;
    if (da == 255u) {
        uint32_t r = sr * sa + dr * inv + 128u; r = (r + (r >> 8)) >> 8;
        uint32_t g = sg * sa + dg * inv + 128u; g = (g + (g >> 8)) >> 8;
        uint32_t b = sb * sa + db * inv + 128u; b = (b + (b >> 8)) >> 8;
        return 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    uint32_t dw = (da * inv + 128u); dw = (dw + (dw >> 8)) >> 8;
    uint32_t out_a = sa + dw;
    if (out_a == 0u) return 0u;
    uint32_t r = (sr * sa + dr * dw) / out_a;
    uint32_t g = (sg * sa + dg * dw) / out_a;
    uint32_t b = (sb * sa + db * dw) / out_a;
    if (r > 255u) r = 255u;
    if (g > 255u) g = 255u;
    if (b > 255u) b = 255u;
    if (out_a > 255u) out_a = 255u;
    return (out_a << 24) | (r << 16) | (g << 8) | b;
}

/* Optional active clip rect and rounded-rect clip for dui_draw_* primitives. */
static bool g_clip_active;
static int32_t g_clip_x0, g_clip_y0, g_clip_x1, g_clip_y1;
static bool g_rclip_active;
static int32_t g_rclip_x, g_rclip_y, g_rclip_w, g_rclip_h, g_rclip_r;

static inline int32_t sdf_cov256(float d) {
    float c = f_clamp(0.5f - d, 0.0f, 1.0f);
    return (int32_t)(c * 256.0f + 0.5f);
}

static inline uint32_t rclip_cov256(int32_t x, int32_t y) {
    return (uint32_t)sdf_cov256(rrect_sdf(
            (float)x + 0.5f, (float)y + 0.5f,
            (float)g_rclip_x, (float)g_rclip_y,
            (float)g_rclip_w, (float)g_rclip_h,
            (float)g_rclip_r));
}

static inline void put_px(gfx_t* g, int32_t x, int32_t y, uint32_t color, uint32_t cov256) {
    if (cov256 == 0u || x < 0 || y < 0 || x >= g->w || y >= g->h) return;
    if (g_rclip_active) {
        uint32_t rc = rclip_cov256(x, y);
        if (rc == 0u) return;
        cov256 = (cov256 * rc + 128u) >> 8;
        if (cov256 == 0u) return;
    }
    uint32_t* p = &g->px[(uint32_t)y * (uint32_t)g->stride_px + (uint32_t)x];
    *p = blend_px(*p, scale_alpha(color, cov256));
}

void dui_draw_set_clip(int32_t x, int32_t y, int32_t w, int32_t h) {
    g_clip_active = true;
    g_clip_x0 = x;
    g_clip_y0 = y;
    g_clip_x1 = x + (w > 0 ? w : 0);
    g_clip_y1 = y + (h > 0 ? h : 0);
}

void dui_draw_clear_clip(void) {
    g_clip_active = false;
    g_rclip_active = false;
}

void dui_draw_set_clip_rrect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r) {
    if (w > 0 && h > 0 && r > 0) {
        g_rclip_active = true;
        g_rclip_x = x;
        g_rclip_y = y;
        g_rclip_w = w;
        g_rclip_h = h;
        g_rclip_r = r;
    } else {
        g_rclip_active = false;
    }
}

void dui_draw_clear_clip_rrect(void) {
    g_rclip_active = false;
}

/* Clip rect helper: intersection with surface bounds and active clip rect. */
static bool clip_rect(const gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t* x0, int32_t* y0, int32_t* x1, int32_t* y1) {
    if (w <= 0 || h <= 0 || g == NULL || g->px == NULL) return false;
    *x0 = x < 0 ? 0 : x;
    *y0 = y < 0 ? 0 : y;
    int32_t ex = x + w, ey = y + h;
    *x1 = ex > g->w ? g->w : ex;
    *y1 = ey > g->h ? g->h : ey;
    if (g_clip_active) {
        if (*x0 < g_clip_x0) *x0 = g_clip_x0;
        if (*y0 < g_clip_y0) *y0 = g_clip_y0;
        if (*x1 > g_clip_x1) *x1 = g_clip_x1;
        if (*y1 > g_clip_y1) *y1 = g_clip_y1;
    }
    return *x0 < *x1 && *y0 < *y1;
}

static inline int32_t i_ceilf(float v) {
    int32_t t = (int32_t)v;
    return v > (float)t ? t + 1 : t;
}

static inline int32_t i_floorf(float v) {
    int32_t t = (int32_t)v;
    return v < (float)t ? t - 1 : t;
}

/* Inside the straight-edged cross of a rounded rect (the rect minus its
 * corner squares), the distance to the outline is the distance to the
 * nearest edge; a pixel m inside both ways is at d <= -m. */
void dui_rrect_inner_span(int32_t py, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, int32_t m, int32_t* x0, int32_t* x1) {
    float fr = f_min((float)(r < 0 ? 0 : r), f_min((float)w * 0.5f, (float)h * 0.5f));
    float fm = (float)(m < 0 ? 0 : m);
    float big = f_max(fm, fr);
    float cy = (float)py + 0.5f;
    float lo, hi;
    if (cy >= (float)y + big && cy <= (float)(y + h) - big) {
        lo = (float)x + fm;
        hi = (float)(x + w) - fm;
    } else if (cy >= (float)y + fm && cy <= (float)(y + h) - fm) {
        lo = (float)x + big;
        hi = (float)(x + w) - big;
    } else {
        *x0 = *x1 = x;
        return;
    }
    *x0 = i_ceilf(lo - 0.5f);
    *x1 = i_floorf(hi - 0.5f) + 1;
    if (*x1 < *x0) *x1 = *x0;
}

/* Row py's inner span clamped to the drawn columns [x0, x1). */
static void inner_span_in(int32_t py, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, int32_t m, int32_t x0, int32_t x1, int32_t* s0, int32_t* s1) {
    dui_rrect_inner_span(py, x, y, w, h, r, m, s0, s1);
    if (*s0 < x0) *s0 = x0;
    if (*s1 > x1) *s1 = x1;
    if (*s1 < *s0) *s1 = *s0;
}

/* Fills [x0, x1) of row py with color at full coverage (ARM64 NEON accelerated),
 * respecting any active rounded-rect clip with anti-aliased corner coverage. */
static void span_fill(gfx_t* g, int32_t py, int32_t x0, int32_t x1, uint32_t color) {
    if (x0 >= x1) return;
    if (!g_rclip_active) {
        uint32_t* p = &g->px[(uint32_t)py * (uint32_t)g->stride_px + (uint32_t)x0];
        desk_simd_blend_const(p, color, (size_t)(x1 - x0));
        return;
    }
    int32_t s0, s1;
    inner_span_in(py, g_rclip_x, g_rclip_y, g_rclip_w, g_rclip_h, g_rclip_r, 1, x0, x1, &s0, &s1);
    for (int32_t px = x0; px < s0; px++) {
        put_px(g, px, py, color, 256u);
    }
    if (s1 > s0) {
        uint32_t* p = &g->px[(uint32_t)py * (uint32_t)g->stride_px + (uint32_t)s0];
        desk_simd_blend_const(p, color, (size_t)(s1 - s0));
    }
    for (int32_t px = s1; px < x1; px++) {
        put_px(g, px, py, color, 256u);
    }
}

void dui_draw_rrect_fill(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, uint32_t color) {
    int32_t x0, y0, x1, y1;
    if (!clip_rect(g, x, y, w, h, &x0, &y0, &x1, &y1)) return;
    if ((color >> 24) == 0u) return;
    if (r <= 0) {
        for (int32_t py = y0; py < y1; py++) {
            span_fill(g, py, x0, x1, color);
        }
        return;
    }
    float fx = (float)x, fy = (float)y, fw = (float)w, fh = (float)h, fr = (float)r;
    for (int32_t py = y0; py < y1; py++) {
        int32_t s0, s1;
        inner_span_in(py, x, y, w, h, r, 1, x0, x1, &s0, &s1);
        for (int32_t px = x0; px < s0; px++) {
            int32_t cov = sdf_cov256(rrect_sdf((float)px + 0.5f, (float)py + 0.5f,
                    fx, fy, fw, fh, fr));
            put_px(g, px, py, color, (uint32_t)cov);
        }
        if (s1 > s0) {
            span_fill(g, py, s0, s1, color);
        }
        for (int32_t px = s1; px < x1; px++) {
            int32_t cov = sdf_cov256(rrect_sdf((float)px + 0.5f, (float)py + 0.5f,
                    fx, fy, fw, fh, fr));
            put_px(g, px, py, color, (uint32_t)cov);
        }
    }
}

void dui_draw_rrect_outline(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, int32_t t, uint32_t color) {
    if (t <= 0) return;
    int32_t x0, y0, x1, y1;
    if (!clip_rect(g, x, y, w, h, &x0, &y0, &x1, &y1)) return;
    if (r < 0) r = 0;
    float fx = (float)x, fy = (float)y, fw = (float)w, fh = (float)h, fr = (float)r;
    float ft = (float)t;
    for (int32_t py = y0; py < y1; py++) {
        /* t + 1 inside the outline is past its inner edge: nothing to draw */
        int32_t s0, s1;
        inner_span_in(py, x, y, w, h, r, t + 1, x0, x1, &s0, &s1);
        for (int32_t px = x0; px < x1; px++) {
            if (px == s0 && s1 > s0) {
                px = s1 - 1;
                continue;
            }
            float d = rrect_sdf((float)px + 0.5f, (float)py + 0.5f, fx, fy, fw, fh, fr);
            /* outer edge coverage */
            int32_t outer = sdf_cov256(d);
            /* inner edge coverage: inside at d <= -t */
            float ci = f_clamp(0.5f + d + ft, 0.0f, 1.0f);
            int32_t inner = (int32_t)(ci * 256.0f + 0.5f);
            int32_t cov = outer < inner ? outer : inner;
            put_px(g, px, py, color, (uint32_t)cov);
        }
    }
}

void dui_draw_circle_fill(gfx_t* g, int32_t cx, int32_t cy, int32_t radius, uint32_t color) {
    if (radius <= 0) return;
    int32_t x0, y0, x1, y1;
    if (!clip_rect(g, cx - radius - 1, cy - radius - 1, 2 * radius + 2, 2 * radius + 2,
            &x0, &y0, &x1, &y1)) return;
    float fcx = (float)cx, fcy = (float)cy, fr = (float)radius;
    for (int32_t py = y0; py < y1; py++) {
        float dy = (float)py + 0.5f - fcy;
        for (int32_t px = x0; px < x1; px++) {
            float dx = (float)px + 0.5f - fcx;
            float d = __builtin_sqrtf(dx * dx + dy * dy) - fr;
            put_px(g, px, py, color, (uint32_t)sdf_cov256(d));
        }
    }
}

/* Pure-float complementary error function approximation (Abramowitz & Stegun
 * 7.1.25) used to render a true Gaussian-blurred box shadow with zero flat
 * plateau at the shadow offset edge and zero hard clipping at d == blur. */
static inline float gaussian_cdf_tail(float z) {
    float az = z < 0.0f ? -z : z;
    float x = az * 0.70710678f;
    float p = 1.0f + x * (0.278393f + x * (0.230389f +
            x * (0.000972f + x * 0.078108f)));
    float p2 = p * p;
    float erfc_az = 1.0f / (p2 * p2);
    return z >= 0.0f ? (0.5f * erfc_az) : (1.0f - 0.5f * erfc_az);
}

static void draw_shadow_impl(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, int32_t blur, int32_t dy, uint32_t color,
        bool has_skip, int32_t sk_x0, int32_t sk_y0, int32_t sk_x1, int32_t sk_y1) {
    if (blur <= 0 || w <= 0 || h <= 0) return;
    int32_t x0, y0, x1, y1;
    if (!clip_rect(g, x - blur, y - blur + dy, w + 2 * blur, h + 2 * blur,
            &x0, &y0, &x1, &y1)) return;
    if (r < 0) r = 0;
    float fx = (float)x, fy = (float)(y + dy), fw = (float)w, fh = (float)h;
    float fb = (float)blur;
    float fr = (float)r + fb * 0.15f;
    float sigma = fb * 0.36f;
    if (sigma < 1.0f) sigma = 1.0f;
    float tail = gaussian_cdf_tail(fb / sigma);
    float inv_span = 1.0f / (1.0f - tail);
    float a_in = f_clamp((gaussian_cdf_tail(-fb / sigma) - tail) * inv_span, 0.0f, 1.0f);
    uint32_t in_color = scale_alpha(color, (uint32_t)(a_in * 256.0f + 0.5f));
    int32_t sr = (int32_t)fr + 1;

    /* Along straight horizontal bands (|px - cx| <= hx -> px in [mid_x0, mid_x1)),
     * rrect_sdf is constant across the entire scanline, so we evaluate the
     * gaussian once per row and span-fill instead of calling sqrtf per pixel. */
    int32_t mid_x0 = i_ceilf(fx + fr);
    int32_t mid_x1 = i_floorf(fx + fw - fr);
    if (mid_x0 < x0) mid_x0 = x0;
    if (mid_x1 > x1) mid_x1 = x1;

    for (int32_t py = y0; py < y1; py++) {
        bool row_skips = has_skip && py >= sk_y0 && py < sk_y1;
        int32_t s0, s1;
        inner_span_in(py, x, y + dy, w, h, sr, blur, x0, x1, &s0, &s1);

        /* Precompute constant straight-band colour for this scanline when mid span exists. */
        bool has_mid = (mid_x1 > mid_x0);
        uint32_t mid_col = 0;
        bool mid_visible = false;
        if (has_mid) {
            float dm = rrect_sdf((float)mid_x0 + 0.5f, (float)py + 0.5f, fx, fy, fw, fh, fr);
            if (dm < fb) {
                float a = (gaussian_cdf_tail(dm / sigma) - tail) * inv_span;
                if (a > 0.002f) {
                    if (a > 1.0f) a = 1.0f;
                    mid_col = scale_alpha(color, (uint32_t)(a * 256.0f + 0.5f));
                    mid_visible = true;
                }
            }
        }

        for (int32_t px = x0; px < x1; px++) {
            if (row_skips && px >= sk_x0 && px < sk_x1) {
                px = sk_x1 - 1;
                continue;
            }
            if (px == s0 && s1 > s0) {
                int32_t end = s1;
                if (row_skips && sk_x0 > px && sk_x0 < end) end = sk_x0;
                span_fill(g, py, px, end, in_color);
                px = end - 1;
                continue;
            }
            if (has_mid && px >= mid_x0 && px < mid_x1) {
                int32_t end = mid_x1;
                if (row_skips && sk_x0 > px && sk_x0 < end) end = sk_x0;
                if (s1 > s0 && s0 > px && s0 < end) end = s0;
                if (mid_visible)
                    span_fill(g, py, px, end, mid_col);
                px = end - 1;
                continue;
            }
            float d = rrect_sdf((float)px + 0.5f, (float)py + 0.5f, fx, fy, fw, fh, fr);
            if (d >= fb)
                continue;
            float a = (gaussian_cdf_tail(d / sigma) - tail) * inv_span;
            if (a <= 0.002f)
                continue;
            if (a > 1.0f)
                a = 1.0f;
            put_px(g, px, py, color, (uint32_t)(a * 256.0f + 0.5f));
        }
    }
}

void dui_draw_shadow(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, int32_t blur, int32_t dy, uint32_t color) {
    draw_shadow_impl(g, x, y, w, h, r, blur, dy, color, false, 0, 0, 0, 0);
}

void dui_draw_shadow_outer(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, int32_t blur, int32_t dy, uint32_t color,
        int32_t skip_x, int32_t skip_y, int32_t skip_w, int32_t skip_h) {
    bool has_skip = (skip_w > 0 && skip_h > 0);
    draw_shadow_impl(g, x, y, w, h, r, blur, dy, color,
            has_skip, skip_x, skip_y, skip_x + skip_w, skip_y + skip_h);
}

void dui_draw_shadow_outside_rrect(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, int32_t blur, int32_t dy, uint32_t color) {
    if (blur <= 0 || w <= 0 || h <= 0) return;
    int32_t x0, y0, x1, y1;
    if (!clip_rect(g, x - blur, y - blur + dy, w + 2 * blur, h + 2 * blur,
            &x0, &y0, &x1, &y1)) return;
    if (r < 0) r = 0;
    float fx = (float)x, fy = (float)(y + dy), fw = (float)w, fh = (float)h;
    float wfx = (float)x, wfy = (float)y, wfr = (float)r;
    float fb = (float)blur;
    float fr = (float)r + fb * 0.15f;
    float sigma = fb * 0.36f;
    if (sigma < 1.0f) sigma = 1.0f;
    float inv_sigma = 1.0f / sigma;
    float tail = gaussian_cdf_tail(fb * inv_sigma);
    float inv_span = 1.0f / (1.0f - tail);

    /* Horizontal straight-band range [mid_x0, mid_x1) where both window and
     * shadow rounded rects have purely horizontal edges (constant SDF per row). */
    int32_t mid_x0 = i_ceilf(fx + fr);
    int32_t mid_x1 = i_floorf(fx + fw - fr);
    if (mid_x0 < x0) mid_x0 = x0;
    if (mid_x1 > x1) mid_x1 = x1;

    /* Vertical straight-band range [v_y0, v_y1) where both window and shadow
     * have purely vertical left/right edges (1D LUT by pixel distance). */
    int32_t v_y0 = y + r + 1;
    int32_t sy_v0 = i_ceilf(fy + fr);
    if (sy_v0 > v_y0) v_y0 = sy_v0;
    int32_t v_y1 = y + h - r - 1;
    int32_t sy_v1 = i_floorf(fy + fh - fr);
    if (sy_v1 < v_y1) v_y1 = sy_v1;

    uint32_t side_lut[128];
    int32_t side_n = blur < 128 ? blur : 128;
    bool has_side_lut = (v_y1 > v_y0 && side_n == blur);
    if (has_side_lut) {
        for (int32_t k = 0; k < side_n; k++) {
            float d = (float)k + 0.5f;
            float a = (gaussian_cdf_tail(d * inv_sigma) - tail) * inv_span;
            if (a <= 0.002f) {
                side_lut[k] = 0u;
            } else {
                if (a > 1.0f) a = 1.0f;
                side_lut[k] = scale_alpha(color, (uint32_t)(a * 256.0f + 0.5f));
            }
        }
    }

    for (int32_t py = y0; py < y1; py++) {
        uint32_t* row_px = &g->px[(uint32_t)py * (uint32_t)g->stride_px];

        /* Fast path for purely vertical side shadow bands: zero floats/sqrtf. */
        if (has_side_lut && py >= v_y0 && py < v_y1) {
            int32_t lx1 = x < x1 ? x : x1;
            for (int32_t px = x0; px < lx1; px++) {
                int32_t dist = x - 1 - px;
                if (dist >= 0 && dist < side_n) {
                    uint32_t sc = side_lut[dist];
                    if (sc != 0u) row_px[px] = blend_px(row_px[px], sc);
                }
            }
            int32_t rx0 = (x + w) > x0 ? (x + w) : x0;
            for (int32_t px = rx0; px < x1; px++) {
                int32_t dist = px - (x + w);
                if (dist >= 0 && dist < side_n) {
                    uint32_t sc = side_lut[dist];
                    if (sc != 0u) row_px[px] = blend_px(row_px[px], sc);
                }
            }
            continue;
        }

        int32_t wx0 = 0, wx1 = 0;
        inner_span_in(py, x, y, w, h, r, 1, x0, x1, &wx0, &wx1);

        /* Fast path for straight top/bottom horizontal spans outside window rows. */
        bool has_mid = (mid_x1 > mid_x0 && (py < y || py >= y + h));
        uint32_t mid_col = 0u;
        bool mid_visible = false;
        if (has_mid) {
            float mx = (float)mid_x0 + 0.5f;
            float my = (float)py + 0.5f;
            float dw = rrect_sdf(mx, my, wfx, wfy, fw, fh, wfr);
            float out_cov = f_clamp(dw + 0.5f, 0.0f, 1.0f);
            if (out_cov > 0.0f) {
                float d = rrect_sdf(mx, my, fx, fy, fw, fh, fr);
                if (d < fb) {
                    float a = (gaussian_cdf_tail(d * inv_sigma) - tail) * inv_span * out_cov;
                    if (a > 0.002f) {
                        if (a > 1.0f) a = 1.0f;
                        mid_col = scale_alpha(color, (uint32_t)(a * 256.0f + 0.5f));
                        mid_visible = true;
                    }
                }
            }
        }

        float fpy = (float)py + 0.5f;
        for (int32_t px = x0; px < x1; px++) {
            if (wx1 > wx0 && px >= wx0 && px < wx1) {
                px = wx1 - 1;
                continue;
            }
            if (has_mid && px >= mid_x0 && px < mid_x1) {
                if (mid_visible)
                    span_fill(g, py, px, mid_x1, mid_col);
                px = mid_x1 - 1;
                continue;
            }
            float fpx = (float)px + 0.5f;
            float dw = rrect_sdf(fpx, fpy, wfx, wfy, fw, fh, wfr);
            float out_cov = f_clamp(dw + 0.5f, 0.0f, 1.0f);
            if (out_cov <= 0.0f)
                continue;
            float d = rrect_sdf(fpx, fpy, fx, fy, fw, fh, fr);
            if (d >= fb)
                continue;
            float a = (gaussian_cdf_tail(d * inv_sigma) - tail) * inv_span * out_cov;
            if (a <= 0.002f)
                continue;
            if (a > 1.0f)
                a = 1.0f;
            row_px[px] = blend_px(row_px[px],
                    scale_alpha(color, (uint32_t)(a * 256.0f + 0.5f)));
        }
    }
}

void dui_draw_frost(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, uint32_t top, uint32_t bottom) {
    dui_draw_gradient(g, x, y, w, h, r, top, bottom, 0);
}

static inline uint32_t lerp_argb_fp16(int32_t r0, int32_t g0, int32_t b0, int32_t a0,
        int32_t dr, int32_t dg, int32_t db, int32_t da, int32_t t16) {
    int32_t rr = r0 + ((dr * t16) >> 16);
    int32_t gg = g0 + ((dg * t16) >> 16);
    int32_t bb = b0 + ((db * t16) >> 16);
    int32_t aa = a0 + ((da * t16) >> 16);
    if (rr < 0) rr = 0; else if (rr > 255) rr = 255;
    if (gg < 0) gg = 0; else if (gg > 255) gg = 255;
    if (bb < 0) bb = 0; else if (bb > 255) bb = 255;
    if (aa < 0) aa = 0; else if (aa > 255) aa = 255;
    return ((uint32_t)aa << 24) | ((uint32_t)rr << 16) | ((uint32_t)gg << 8) | (uint32_t)bb;
}

void dui_draw_gradient(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, uint32_t c0, uint32_t c1, int32_t horizontal) {
    int32_t x0, y0, x1, y1;
    if (!clip_rect(g, x, y, w, h, &x0, &y0, &x1, &y1)) return;
    if (r < 0) r = 0;
    if (c0 == c1) {
        dui_draw_rrect_fill(g, x, y, w, h, r, c0);
        return;
    }
    int32_t r0 = (int32_t)((c0 >> 16) & 0xFFu), g0 = (int32_t)((c0 >> 8) & 0xFFu),
            b0 = (int32_t)(c0 & 0xFFu), a0 = (int32_t)(c0 >> 24);
    int32_t dr = (int32_t)((c1 >> 16) & 0xFFu) - r0;
    int32_t dg = (int32_t)((c1 >> 8) & 0xFFu) - g0;
    int32_t db = (int32_t)(c1 & 0xFFu) - b0;
    int32_t da = (int32_t)(c1 >> 24) - a0;
    float fx = (float)x, fy = (float)y, fw = (float)w, fh = (float)h, fr = (float)r;

    if (horizontal == 0) {
        /* Vertical gradient: color is constant across each row -> hoist color
         * interpolation outside the inner loop and blast interior spans via NEON. */
        int32_t denom = (h > 1) ? (h - 1) : 1;
        for (int32_t py = y0; py < y1; py++) {
            int32_t dy = py - y;
            int32_t t16 = (h > 1) ? (int32_t)(((int64_t)dy << 16) / denom) : 0;
            if (t16 < 0) t16 = 0; else if (t16 > 65536) t16 = 65536;
            uint32_t col = lerp_argb_fp16(r0, g0, b0, a0, dr, dg, db, da, t16);
            if ((col >> 24) == 0u) continue;
            if (r == 0) {
                span_fill(g, py, x0, x1, col);
                continue;
            }
            int32_t s0, s1;
            inner_span_in(py, x, y, w, h, r, 1, x0, x1, &s0, &s1);
            for (int32_t px = x0; px < s0; px++) {
                int32_t c = sdf_cov256(rrect_sdf((float)px + 0.5f, (float)py + 0.5f,
                        fx, fy, fw, fh, fr));
                put_px(g, px, py, col, (uint32_t)c);
            }
            if (s1 > s0) {
                span_fill(g, py, s0, s1, col);
            }
            for (int32_t px = s1; px < x1; px++) {
                int32_t c = sdf_cov256(rrect_sdf((float)px + 0.5f, (float)py + 0.5f,
                        fx, fy, fw, fh, fr));
                put_px(g, px, py, col, (uint32_t)c);
            }
        }
        return;
    }

    /* Horizontal gradient: precompute row colors once via integer step (zero
     * per-pixel float division) and blend interior spans without SDF calls. */
    int32_t span_w = x1 - x0;
    uint32_t stack_cols[1024];
    uint32_t* cols = (span_w <= 1024) ? stack_cols : NULL;
    int32_t denom = (w > 1) ? (w - 1) : 1;
    if (cols != NULL) {
        for (int32_t i = 0; i < span_w; i++) {
            int32_t dx = (x0 + i) - x;
            int32_t t16 = (w > 1) ? (int32_t)(((int64_t)dx << 16) / denom) : 0;
            if (t16 < 0) t16 = 0; else if (t16 > 65536) t16 = 65536;
            cols[i] = lerp_argb_fp16(r0, g0, b0, a0, dr, dg, db, da, t16);
        }
    }
    for (int32_t py = y0; py < y1; py++) {
        uint32_t* drow = &g->px[(uint32_t)py * (uint32_t)g->stride_px];
        int32_t s0, s1;
        if (r == 0) {
            s0 = x0;
            s1 = x1;
        } else {
            inner_span_in(py, x, y, w, h, r, 1, x0, x1, &s0, &s1);
        }
        for (int32_t px = x0; px < s0; px++) {
            int32_t c = sdf_cov256(rrect_sdf((float)px + 0.5f, (float)py + 0.5f,
                    fx, fy, fw, fh, fr));
            if (c == 0) continue;
            uint32_t col = cols != NULL ? cols[px - x0]
                    : lerp_argb_fp16(r0, g0, b0, a0, dr, dg, db, da,
                            (int32_t)(((int64_t)(px - x) << 16) / denom));
            put_px(g, px, py, col, (uint32_t)c);
        }
        for (int32_t px = s0; px < s1; px++) {
            uint32_t col = cols != NULL ? cols[px - x0]
                    : lerp_argb_fp16(r0, g0, b0, a0, dr, dg, db, da,
                            (int32_t)(((int64_t)(px - x) << 16) / denom));
            if (g_rclip_active)
                put_px(g, px, py, col, 256u);
            else
                drow[px] = blend_px(drow[px], col);
        }
        for (int32_t px = s1; px < x1; px++) {
            int32_t c = sdf_cov256(rrect_sdf((float)px + 0.5f, (float)py + 0.5f,
                    fx, fy, fw, fh, fr));
            if (c == 0) continue;
            uint32_t col = cols != NULL ? cols[px - x0]
                    : lerp_argb_fp16(r0, g0, b0, a0, dr, dg, db, da,
                            (int32_t)(((int64_t)(px - x) << 16) / denom));
            put_px(g, px, py, col, (uint32_t)c);
        }
    }
}
