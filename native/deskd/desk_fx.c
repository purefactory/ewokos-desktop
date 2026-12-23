/* desk_fx — Fast compositor backdrop blur / acrylic material for deskd.
 *
 * Two compositing paths share the same zero-division bilinear upsample +
 * rounded-corner span + hoisted fixed-point acrylic tint rasterizer:
 *   1. Wallpaper-only fast path (desk_fx_apply_backdrop_from_wp): caches a
 *      world-space 4x downsampled 2-pass blurred copy of the desktop wallpaper
 *      keyed by (wp_gen, wp_w, wp_h, radius). Used whenever no intermediate
 *      window sits behind a glass surface — zero per-frame blur cost and zero
 *      partial-dirty-rect edge seams or phase jitter.
 *   2. Live backdrop path (desk_fx_apply_backdrop): downsamples and blurs the
 *      already-composited framebuffer layers beneath a glass window when
 *      another window overlaps behind it, with 4px world-grid snapping and
 *      fixed-point reciprocal box blur (zero per-pixel divisions).
 */
#include "desk_fx.h"
#include "desk_bigbuf.h"
#include "desk_mt.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <desk/window.h>
#include <dui/desk_simd.h>

static uint32_t* g_blur_buf0 = NULL;
static uint32_t* g_blur_buf1 = NULL;
static size_t    g_blur_cap  = 0;

/* World-space 4x downsampled blurred wallpaper cache (~1.4 MiB @ 2752x2064). */
static uint32_t* g_wp_blur     = NULL;
static size_t    g_wp_blur_cap = 0;
static int32_t   g_wp_dw       = 0;
static int32_t   g_wp_dh       = 0;
static int32_t   g_wp_src_w    = 0;
static int32_t   g_wp_src_h    = 0;
static uint32_t  g_wp_radius   = 0;
static uint32_t  g_wp_gen      = 0;
static bool      g_wp_valid    = false;

/* None of these buffers keep their contents across a resize, so growth frees
 * first and never holds the old and new copies at once. */
static bool ensure_scratch(size_t pixels) {
    if (pixels <= g_blur_cap)
        return true;
    size_t next = pixels < 16384u ? 16384u : pixels;
    desk_fx_release_scratch();
    g_blur_cap = next;
    g_blur_buf0 = (uint32_t*)desk_big_alloc(next * sizeof(uint32_t));
    g_blur_buf1 = (uint32_t*)desk_big_alloc(next * sizeof(uint32_t));
    if (g_blur_buf0 == NULL || g_blur_buf1 == NULL) {
        desk_fx_release_scratch();
        return false;
    }
    return true;
}

static void release_wp_cache(void) {
    desk_big_free(g_wp_blur, g_wp_blur_cap * sizeof(uint32_t));
    g_wp_blur = NULL;
    g_wp_blur_cap = 0;
    g_wp_valid = false;
}

static bool ensure_wp_cache(size_t pixels) {
    if (pixels <= g_wp_blur_cap)
        return true;
    release_wp_cache();
    g_wp_blur = (uint32_t*)desk_big_alloc(pixels * sizeof(uint32_t));
    if (g_wp_blur == NULL) return false;
    g_wp_blur_cap = pixels;
    return true;
}

void desk_fx_release_scratch(void) {
    desk_big_free(g_blur_buf0, g_blur_cap * sizeof(uint32_t));
    desk_big_free(g_blur_buf1, g_blur_cap * sizeof(uint32_t));
    g_blur_buf0 = NULL;
    g_blur_buf1 = NULL;
    g_blur_cap = 0;
}

void desk_fx_release_caches(void) {
    desk_fx_release_scratch();
    release_wp_cache();
}

static inline int32_t fx_clamp(int32_t v, int32_t lo, int32_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline int32_t fx_isqrt(int32_t n) {
    if (n <= 0) return 0;
    uint32_t x = (uint32_t)n;
    uint32_t r = 0u;
    uint32_t bit = 1u << 30;
    while (bit > x) bit >>= 2;
    while (bit != 0u) {
        if (x >= r + bit) {
            x -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return (int32_t)r;
}

/* Compute horizontal inside span [span_x0, span_x1) for row y of a rounded
 * rect (rx, ry, rw, rh, cr), clamped to [x0, x1). Uses exact doubled-integer
 * pixel-center math (x + 0.5, y + 0.5) so the backdrop arc matches libdui's
 * rrect_sdf(..., cr) <= 0.0f border & surface clip to the exact pixel. */
static inline void rrect_row_span(int32_t y,
        int32_t rx, int32_t ry, int32_t rw, int32_t rh, int32_t cr,
        int32_t x0, int32_t x1, int32_t* span_x0, int32_t* span_x1) {
    if (rw <= 0 || rh <= 0 || y < ry || y >= ry + rh) {
        *span_x0 = x0;
        *span_x1 = x0;
        return;
    }
    int32_t max_r = (rw < rh ? rw : rh) / 2;
    if (cr > max_r) cr = max_r;
    if (cr <= 0) {
        int32_t sx0 = rx > x0 ? rx : x0;
        int32_t sx1 = (rx + rw) < x1 ? (rx + rw) : x1;
        if (sx1 < sx0) sx1 = sx0;
        *span_x0 = sx0;
        *span_x1 = sx1;
        return;
    }
    int32_t dy2 = 0;
    if (y < ry + cr) {
        dy2 = 2 * ((ry + cr) - y) - 1;
    } else if (y >= ry + rh - cr) {
        dy2 = 2 * (y - (ry + rh - cr)) + 1;
    } else {
        int32_t sx0 = rx > x0 ? rx : x0;
        int32_t sx1 = (rx + rw) < x1 ? (rx + rw) : x1;
        if (sx1 < sx0) sx1 = sx0;
        *span_x0 = sx0;
        *span_x1 = sx1;
        return;
    }
    int32_t cr2 = 2 * cr;
    int32_t rem4 = cr2 * cr2 - dy2 * dy2;
    int32_t dx2 = rem4 >= 0 ? fx_isqrt(rem4) : -1;
    int32_t half_dx = dx2 >= 0 ? ((dx2 + 1) >> 1) : 0;
    int32_t sx0 = (rx + cr) - half_dx;
    int32_t sx1 = (rx + rw - cr) + half_dx;
    if (sx0 < rx) sx0 = rx;
    if (sx1 > rx + rw) sx1 = rx + rw;
    if (sx0 < x0) sx0 = x0;
    if (sx1 > x1) sx1 = x1;
    if (sx1 < sx0) sx1 = sx0;
    *span_x0 = sx0;
    *span_x1 = sx1;
}

typedef struct {
    const uint32_t* src_px;
    int32_t         src_stride;
    int32_t         src_w;
    int32_t         src_h;
    int32_t         sx0;
    int32_t         sy0;
    int32_t         dw;
    int32_t         dh;
    int32_t         br;
    uint32_t        inv_win;
    uint32_t*       buf0;
    uint32_t*       buf1;
} blur_job_t;

static void downsample_strip(int32_t y0, int32_t y1, void* arg) {
    const blur_job_t* j = (const blur_job_t*)arg;
    const int32_t ds = 4;
#if DESK_HAS_NEON
    const uint32x4_t vff_a = vdupq_n_u32(0xFF000000u);
#endif
    for (int32_t dy = y0; dy < y1; dy++) {
        int32_t fy0 = fx_clamp(j->sy0 + dy * ds, 0, j->src_h - 1);
        int32_t fy1 = fy0 + 2 < j->src_h ? fy0 + 2 : j->src_h - 1;
        const uint32_t* r0 = j->src_px + (uint32_t)fy0 * (uint32_t)j->src_stride;
        const uint32_t* r1 = j->src_px + (uint32_t)fy1 * (uint32_t)j->src_stride;
        uint32_t* out = j->buf0 + (size_t)dy * (size_t)j->dw;
        int32_t dx = 0;
        int32_t fx = j->sx0;
#if DESK_HAS_NEON
        /* Leading edge clamp if sx0 < 0 */
        while (dx < j->dw && fx < 0) {
            int32_t fx0 = 0;
            int32_t fx1 = 2 < j->src_w ? 2 : j->src_w - 1;
            uint32_t p0 = r0[fx0], p1 = r0[fx1], p2 = r1[fx0], p3 = r1[fx1];
            uint32_t rb = (((p0 & 0x00FF00FFu) + (p1 & 0x00FF00FFu) +
                            (p2 & 0x00FF00FFu) + (p3 & 0x00FF00FFu)) >> 2) & 0x00FF00FFu;
            uint32_t g  = (((p0 & 0x0000FF00u) + (p1 & 0x0000FF00u) +
                            (p2 & 0x0000FF00u) + (p3 & 0x0000FF00u)) >> 2) & 0x0000FF00u;
            out[dx++] = 0xFF000000u | rb | g;
            fx += ds;
        }
        /* Interior 4-cell (16 source px) NEON stride-4 decimation + 2x2 average */
        while (dx + 4 <= j->dw && fx + 16 <= j->src_w) {
            uint32x4x4_t a = vld4q_u32(r0 + fx);
            uint32x4x4_t b = vld4q_u32(r1 + fx);
            uint8x16_t avg0 = vrhaddq_u8(vreinterpretq_u8_u32(a.val[0]),
                                         vreinterpretq_u8_u32(a.val[2]));
            uint8x16_t avg1 = vrhaddq_u8(vreinterpretq_u8_u32(b.val[0]),
                                         vreinterpretq_u8_u32(b.val[2]));
            uint32x4_t res = vorrq_u32(vreinterpretq_u32_u8(vrhaddq_u8(avg0, avg1)), vff_a);
            vst1q_u32(out + dx, res);
            dx += 4;
            fx += 16;
        }
#endif
        for (; dx < j->dw; dx++, fx += ds) {
            int32_t fx0 = fx < 0 ? 0 : (fx >= j->src_w ? j->src_w - 1 : fx);
            int32_t fx1 = fx0 + 2 < j->src_w ? fx0 + 2 : j->src_w - 1;
            uint32_t p0 = r0[fx0], p1 = r0[fx1], p2 = r1[fx0], p3 = r1[fx1];
            uint32_t rb = (((p0 & 0x00FF00FFu) + (p1 & 0x00FF00FFu) +
                            (p2 & 0x00FF00FFu) + (p3 & 0x00FF00FFu)) >> 2) & 0x00FF00FFu;
            uint32_t g  = (((p0 & 0x0000FF00u) + (p1 & 0x0000FF00u) +
                            (p2 & 0x0000FF00u) + (p3 & 0x0000FF00u)) >> 2) & 0x0000FF00u;
            out[dx] = 0xFF000000u | rb | g;
        }
    }
}

static void hblur_strip(int32_t y0, int32_t y1, void* arg) {
    const blur_job_t* j = (const blur_job_t*)arg;
    const int32_t dw = j->dw, br = j->br;
    const uint32_t inv_win = j->inv_win;
    for (int32_t y = y0; y < y1; y++) {
        const uint32_t* src = j->buf0 + (size_t)y * (size_t)dw;
        uint32_t* dst = j->buf1 + (size_t)y * (size_t)dw;
        uint32_t sr = 0, sg = 0, sb = 0;
        for (int32_t k = -br; k <= br; k++) {
            uint32_t p = src[fx_clamp(k, 0, dw - 1)];
            sr += (p >> 16) & 0xFFu;
            sg += (p >> 8) & 0xFFu;
            sb += p & 0xFFu;
        }
        for (int32_t x = 0; x < dw; x++) {
            uint32_t rr = (sr * inv_win) >> 16;
            uint32_t gg = (sg * inv_win) >> 16;
            uint32_t bb = (sb * inv_win) >> 16;
            dst[x] = 0xFF000000u | (rr << 16) | (gg << 8) | bb;
            int32_t out_x = x - br;
            int32_t in_x  = x + br + 1;
            uint32_t pout = src[out_x < 0 ? 0 : (out_x >= dw ? dw - 1 : out_x)];
            uint32_t pin  = src[in_x < 0 ? 0 : (in_x >= dw ? dw - 1 : in_x)];
            sr = sr + ((pin >> 16) & 0xFFu) - ((pout >> 16) & 0xFFu);
            sg = sg + ((pin >> 8) & 0xFFu) - ((pout >> 8) & 0xFFu);
            sb = sb + (pin & 0xFFu) - (pout & 0xFFu);
        }
    }
}

static void vblur_strip(int32_t x0, int32_t x1, void* arg) {
    const blur_job_t* j = (const blur_job_t*)arg;
    const int32_t dw = j->dw, dh = j->dh, br = j->br;
    const uint32_t inv_win = j->inv_win;
    int32_t x = x0;
#if DESK_HAS_NEON
    /* Process 8 contiguous columns per iteration: sequential 32-byte row loads
     * instead of column-major cache thrashing, plus 8-wide ARM64 NEON math. */
    uint8x8_t vff = vdup_n_u8(255u);
    uint16_t inv16 = (uint16_t)inv_win;
    for (; x + 8 <= x1; x += 8) {
        uint16x8_t sb = vdupq_n_u16(0u);
        uint16x8_t sg = vdupq_n_u16(0u);
        uint16x8_t sr = vdupq_n_u16(0u);
        for (int32_t k = -br; k <= br; k++) {
            int32_t cy = fx_clamp(k, 0, dh - 1);
            uint8x8x4_t p = vld4_u8((const uint8_t*)(j->buf1 + (size_t)cy * (size_t)dw + (size_t)x));
            sb = vaddw_u8(sb, p.val[0]);
            sg = vaddw_u8(sg, p.val[1]);
            sr = vaddw_u8(sr, p.val[2]);
        }
        for (int32_t y = 0; y < dh; y++) {
            uint16x4_t b_lo = vshrn_n_u32(vmull_n_u16(vget_low_u16(sb), inv16), 16);
            uint16x4_t b_hi = vshrn_n_u32(vmull_n_u16(vget_high_u16(sb), inv16), 16);
            uint16x4_t g_lo = vshrn_n_u32(vmull_n_u16(vget_low_u16(sg), inv16), 16);
            uint16x4_t g_hi = vshrn_n_u32(vmull_n_u16(vget_high_u16(sg), inv16), 16);
            uint16x4_t r_lo = vshrn_n_u32(vmull_n_u16(vget_low_u16(sr), inv16), 16);
            uint16x4_t r_hi = vshrn_n_u32(vmull_n_u16(vget_high_u16(sr), inv16), 16);
            uint8x8x4_t out;
            out.val[0] = vqmovn_u16(vcombine_u16(b_lo, b_hi));
            out.val[1] = vqmovn_u16(vcombine_u16(g_lo, g_hi));
            out.val[2] = vqmovn_u16(vcombine_u16(r_lo, r_hi));
            out.val[3] = vff;
            vst4_u8((uint8_t*)(j->buf0 + (size_t)y * (size_t)dw + (size_t)x), out);

            int32_t out_y = y - br;
            int32_t in_y  = y + br + 1;
            int32_t cy_out = out_y < 0 ? 0 : (out_y >= dh ? dh - 1 : out_y);
            int32_t cy_in  = in_y  < 0 ? 0 : (in_y  >= dh ? dh - 1 : in_y);
            uint8x8x4_t pout = vld4_u8((const uint8_t*)(j->buf1 + (size_t)cy_out * (size_t)dw + (size_t)x));
            uint8x8x4_t pin  = vld4_u8((const uint8_t*)(j->buf1 + (size_t)cy_in  * (size_t)dw + (size_t)x));
            sb = vsubw_u8(vaddw_u8(sb, pin.val[0]), pout.val[0]);
            sg = vsubw_u8(vaddw_u8(sg, pin.val[1]), pout.val[1]);
            sr = vsubw_u8(vaddw_u8(sr, pin.val[2]), pout.val[2]);
        }
    }
#endif
    for (; x < x1; x++) {
        uint32_t sr = 0, sg = 0, sb = 0;
        for (int32_t k = -br; k <= br; k++) {
            uint32_t p = j->buf1[(size_t)fx_clamp(k, 0, dh - 1) * (size_t)dw + (size_t)x];
            sr += (p >> 16) & 0xFFu;
            sg += (p >> 8) & 0xFFu;
            sb += p & 0xFFu;
        }
        for (int32_t y = 0; y < dh; y++) {
            uint32_t rr = (sr * inv_win) >> 16;
            uint32_t gg = (sg * inv_win) >> 16;
            uint32_t bb = (sb * inv_win) >> 16;
            j->buf0[(size_t)y * (size_t)dw + (size_t)x] =
                    0xFF000000u | (rr << 16) | (gg << 8) | bb;
            int32_t out_y = y - br;
            int32_t in_y  = y + br + 1;
            uint32_t pout = j->buf1[(size_t)(out_y < 0 ? 0 : (out_y >= dh ? dh - 1 : out_y)) * (size_t)dw + (size_t)x];
            uint32_t pin  = j->buf1[(size_t)(in_y < 0 ? 0 : (in_y >= dh ? dh - 1 : in_y)) * (size_t)dw + (size_t)x];
            sr = sr + ((pin >> 16) & 0xFFu) - ((pout >> 16) & 0xFFu);
            sg = sg + ((pin >> 8) & 0xFFu) - ((pout >> 8) & 0xFFu);
            sb = sb + (pin & 0xFFu) - (pout & 0xFFu);
        }
    }
}

/* Downsample [sx0..sx0+dw*4) x [sy0..sy0+dh*4) from src_px into dst_buf0
 * with a 2x2 anti-aliased tap average, then run 2-pass separable box blur
 * in-place using tmp_buf1 and fixed-point reciprocal division (4-core MT). */
static void downsample_and_blur(const uint32_t* src_px, int32_t src_stride,
        int32_t src_w, int32_t src_h,
        int32_t sx0, int32_t sy0, int32_t dw, int32_t dh,
        uint32_t radius, uint32_t* dst_buf0, uint32_t* tmp_buf1) {
    int32_t br = (int32_t)(radius >> 2);
    if (br < 1) br = 1;
    uint32_t win = (uint32_t)(2 * br + 1);
    uint32_t inv_win = (65536u + (win >> 1)) / win;

    blur_job_t job = {
        .src_px     = src_px,
        .src_stride = src_stride,
        .src_w      = src_w,
        .src_h      = src_h,
        .sx0        = sx0,
        .sy0        = sy0,
        .dw         = dw,
        .dh         = dh,
        .br         = br,
        .inv_win    = inv_win,
        .buf0       = dst_buf0,
        .buf1       = tmp_buf1,
    };

    /* NEON 2-pass blur of a 4x-downsampled region completes in <0.2 ms on 1 core
     * up to ~262K downsampled pixels (~4.2M full-res pixels), beating 5 kernel
     * semaphore wakeup round-trips (~2 ms) by an order of magnitude. */
    bool use_mt = ((int64_t)dw * (int64_t)dh >= 262144);
    if (use_mt) {
        desk_mt_parallel_rows(0, dh, 16, downsample_strip, &job);
    } else {
        downsample_strip(0, dh, &job);
    }

    /* 2-pass separable box blur (approximates Gaussian) with 0 divisions. */
    for (int pass = 0; pass < 2; pass++) {
        if (use_mt) {
            desk_mt_parallel_rows(0, dh, 16, hblur_strip, &job);
            desk_mt_parallel_rows(0, dw, 16, vblur_strip, &job);
        } else {
            hblur_strip(0, dh, &job);
            vblur_strip(0, dw, &job);
        }
    }
}

typedef struct {
    uint32_t*       fb_px;
    int32_t         stride_px;
    const uint32_t* blur_buf;
    int32_t         sx0, sy0, dw, dh;
    int32_t         x0, x1;
    int32_t         rx, ry, rw, rh, corner_radius;
    uint32_t        eff_tint;
    uint32_t        ta, ia, tr_a, tg_a, tb_a;
} upsample_job_t;

#if DESK_HAS_NEON
/* Store 4x-horizontally-upsampled ARGB pixels for 8 source blur cells (32 output
 * pixels = 128 bytes) from 8 vertical-lerped cell pairs (p0, p1) per channel. */
static inline void upsample_neon_emit32(uint32_t* dst,
        uint8x8_t b0, uint8x8_t b1,
        uint8x8_t g0, uint8x8_t g1,
        uint8x8_t r0, uint8x8_t r1,
        bool has_tint, uint8x8_t via,
        uint16x8_t vtb, uint16x8_t vtg, uint16x8_t vtr) {
    /* 4 horizontal phases: q0=p0, q1=(3*p0+p1)/4, q2=(p0+p1)/2, q3=(p0+3*p1)/4 */
    uint8x8_t b2 = vhadd_u8(b0, b1), b_1 = vhadd_u8(b0, b2), b3 = vhadd_u8(b2, b1);
    uint8x8_t g2 = vhadd_u8(g0, g1), g_1 = vhadd_u8(g0, g2), g3 = vhadd_u8(g2, g1);
    uint8x8_t r2 = vhadd_u8(r0, r1), r_1 = vhadd_u8(r0, r2), r3 = vhadd_u8(r2, r1);

    if (has_tint) {
        b0  = desk_neon_div255_u16(vmlal_u8(vtb, b0,  via));
        b_1 = desk_neon_div255_u16(vmlal_u8(vtb, b_1, via));
        b2  = desk_neon_div255_u16(vmlal_u8(vtb, b2,  via));
        b3  = desk_neon_div255_u16(vmlal_u8(vtb, b3,  via));
        g0  = desk_neon_div255_u16(vmlal_u8(vtg, g0,  via));
        g_1 = desk_neon_div255_u16(vmlal_u8(vtg, g_1, via));
        g2  = desk_neon_div255_u16(vmlal_u8(vtg, g2,  via));
        g3  = desk_neon_div255_u16(vmlal_u8(vtg, g3,  via));
        r0  = desk_neon_div255_u16(vmlal_u8(vtr, r0,  via));
        r_1 = desk_neon_div255_u16(vmlal_u8(vtr, r_1, via));
        r2  = desk_neon_div255_u16(vmlal_u8(vtr, r2,  via));
        r3  = desk_neon_div255_u16(vmlal_u8(vtr, r3,  via));
    }

    /* Pack 4 phases into sequential pixel order via 2-stage transpose (zip8 -> zip16). */
    uint8x8_t b01_lo = vzip1_u8(b0, b_1), b01_hi = vzip2_u8(b0, b_1);
    uint8x8_t b23_lo = vzip1_u8(b2, b3),  b23_hi = vzip2_u8(b2, b3);
    uint8x8_t g01_lo = vzip1_u8(g0, g_1), g01_hi = vzip2_u8(g0, g_1);
    uint8x8_t g23_lo = vzip1_u8(g2, g3),  g23_hi = vzip2_u8(g2, g3);
    uint8x8_t r01_lo = vzip1_u8(r0, r_1), r01_hi = vzip2_u8(r0, r_1);
    uint8x8_t r23_lo = vzip1_u8(r2, r3),  r23_hi = vzip2_u8(r2, r3);

    uint8x8_t vff = vdup_n_u8(255u);
    uint8x8x4_t o0, o1, o2, o3;
    o0.val[0] = vreinterpret_u8_u16(vzip1_u16(vreinterpret_u16_u8(b01_lo), vreinterpret_u16_u8(b23_lo)));
    o0.val[1] = vreinterpret_u8_u16(vzip1_u16(vreinterpret_u16_u8(g01_lo), vreinterpret_u16_u8(g23_lo)));
    o0.val[2] = vreinterpret_u8_u16(vzip1_u16(vreinterpret_u16_u8(r01_lo), vreinterpret_u16_u8(r23_lo)));
    o0.val[3] = vff;
    vst4_u8((uint8_t*)(dst + 0), o0);

    o1.val[0] = vreinterpret_u8_u16(vzip2_u16(vreinterpret_u16_u8(b01_lo), vreinterpret_u16_u8(b23_lo)));
    o1.val[1] = vreinterpret_u8_u16(vzip2_u16(vreinterpret_u16_u8(g01_lo), vreinterpret_u16_u8(g23_lo)));
    o1.val[2] = vreinterpret_u8_u16(vzip2_u16(vreinterpret_u16_u8(r01_lo), vreinterpret_u16_u8(r23_lo)));
    o1.val[3] = vff;
    vst4_u8((uint8_t*)(dst + 8), o1);

    o2.val[0] = vreinterpret_u8_u16(vzip1_u16(vreinterpret_u16_u8(b01_hi), vreinterpret_u16_u8(b23_hi)));
    o2.val[1] = vreinterpret_u8_u16(vzip1_u16(vreinterpret_u16_u8(g01_hi), vreinterpret_u16_u8(g23_hi)));
    o2.val[2] = vreinterpret_u8_u16(vzip1_u16(vreinterpret_u16_u8(r01_hi), vreinterpret_u16_u8(r23_hi)));
    o2.val[3] = vff;
    vst4_u8((uint8_t*)(dst + 16), o2);

    o3.val[0] = vreinterpret_u8_u16(vzip2_u16(vreinterpret_u16_u8(b01_hi), vreinterpret_u16_u8(b23_hi)));
    o3.val[1] = vreinterpret_u8_u16(vzip2_u16(vreinterpret_u16_u8(g01_hi), vreinterpret_u16_u8(g23_hi)));
    o3.val[2] = vreinterpret_u8_u16(vzip2_u16(vreinterpret_u16_u8(r01_hi), vreinterpret_u16_u8(r23_hi)));
    o3.val[3] = vff;
    vst4_u8((uint8_t*)(dst + 24), o3);
}
#endif

static void upsample_strip(int32_t y0, int32_t y1, void* arg) {
    const upsample_job_t* j = (const upsample_job_t*)arg;
    const int32_t max_ix = j->dw - 1;
    const int32_t max_iy = j->dh - 1;
    const uint32_t ta = j->ta, ia = j->ia;
    const uint32_t tr_a = j->tr_a, tg_a = j->tg_a, tb_a = j->tb_a;
#if DESK_HAS_NEON
    const uint8x8_t via = vdup_n_u8((uint8_t)ia);
    /* desk_neon_div255_u16 adds its own rounding bias (+128), so strip scalar +128. */
    const uint16x8_t vtr = vdupq_n_u16((uint16_t)(tr_a - 128u));
    const uint16x8_t vtg = vdupq_n_u16((uint16_t)(tg_a - 128u));
    const uint16x8_t vtb = vdupq_n_u16((uint16_t)(tb_a - 128u));
#endif

    for (int32_t y = y0; y < y1; y++) {
        int32_t sx_start, sx_end;
        rrect_row_span(y, j->rx, j->ry, j->rw, j->rh, j->corner_radius,
                j->x0, j->x1, &sx_start, &sx_end);
        if (sx_start >= sx_end)
            continue;

        uint32_t* dst = j->fb_px + (uint32_t)y * (uint32_t)j->stride_px;
        if (ta == 255u) {
            desk_simd_fill32(dst + sx_start, j->eff_tint | 0xFF000000u,
                    (size_t)(sx_end - sx_start));
            continue;
        }

        int32_t ly = y - j->sy0;
        if (ly < 0) ly = 0;
        int32_t iy0 = ly >> 2;
        if (iy0 > max_iy) iy0 = max_iy;
        int32_t iy1 = iy0 < max_iy ? iy0 + 1 : max_iy;
        uint32_t wy = (uint32_t)(ly & 3);
        uint32_t iwy = 4u - wy;

        const uint32_t* br0 = j->blur_buf + (size_t)iy0 * (size_t)j->dw;
        const uint32_t* br1 = j->blur_buf + (size_t)iy1 * (size_t)j->dw;
        int32_t x = sx_start;

#if DESK_HAS_NEON
        /* Align leading pixels to a 4px source-cell boundary >= j->sx0. */
        int32_t neon_start = x;
        if (neon_start < j->sx0) neon_start = j->sx0;
        int32_t rem = (neon_start - j->sx0) & 3;
        if (rem != 0) neon_start += (4 - rem);
        if (neon_start > sx_end) neon_start = sx_end;

        for (; x < neon_start; x++) {
            int32_t lx = x - j->sx0;
            if (lx < 0) lx = 0;
            int32_t ix0 = lx >> 2;
            if (ix0 > max_ix) ix0 = max_ix;
            int32_t ix1 = ix0 < max_ix ? ix0 + 1 : max_ix;
            uint32_t wx = (uint32_t)(lx & 3);
            uint32_t iwx = 4u - wx;
            uint32_t w00 = iwx * iwy, w10 = wx * iwy, w01 = iwx * wy, w11 = wx * wy;
            uint32_t c00 = br0[ix0], c10 = br0[ix1], c01 = br1[ix0], c11 = br1[ix1];
            uint32_t rb = (((c00 & 0x00FF00FFu) * w00 + (c10 & 0x00FF00FFu) * w10 +
                            (c01 & 0x00FF00FFu) * w01 + (c11 & 0x00FF00FFu) * w11) >> 4) & 0x00FF00FFu;
            uint32_t g  = (((c00 & 0x0000FF00u) * w00 + (c10 & 0x0000FF00u) * w10 +
                            (c01 & 0x0000FF00u) * w01 + (c11 & 0x0000FF00u) * w11) >> 12) & 0xFFu;
            if (ta == 0u) {
                dst[x] = 0xFF000000u | rb | (g << 8);
            } else {
                uint32_t r = (rb >> 16) * ia + tr_a; r = (r + (r >> 8)) >> 8;
                uint32_t gg = g * ia + tg_a;         gg = (gg + (gg >> 8)) >> 8;
                uint32_t b = (rb & 0xFFu) * ia + tb_a; b = (b + (b >> 8)) >> 8;
                dst[x] = 0xFF000000u | (r << 16) | (gg << 8) | b;
            }
        }

        /* Interior NEON loop: 32 output pixels per iteration from 9 blur cells. */
        uint8x8_t vwy = vdup_n_u8((uint8_t)wy);
        uint8x8_t viwy = vdup_n_u8((uint8_t)iwy);
        bool has_tint = (ta != 0u);
        while (x + 32 <= sx_end) {
            int32_t ix0 = (x - j->sx0) >> 2;
            if (ix0 + 8 > max_ix)
                break;
            uint8x8x4_t a0 = vld4_u8((const uint8_t*)(br0 + ix0));
            uint8x8x4_t a1 = vld4_u8((const uint8_t*)(br0 + ix0 + 1));
            uint8x8_t b0, b1, g0, g1, r0, r1;
            if (wy == 0u) {
                b0 = a0.val[0]; b1 = a1.val[0];
                g0 = a0.val[1]; g1 = a1.val[1];
                r0 = a0.val[2]; r1 = a1.val[2];
            } else {
                uint8x8x4_t c0 = vld4_u8((const uint8_t*)(br1 + ix0));
                uint8x8x4_t c1 = vld4_u8((const uint8_t*)(br1 + ix0 + 1));
                b0 = vshrn_n_u16(vmlal_u8(vmull_u8(a0.val[0], viwy), c0.val[0], vwy), 2);
                b1 = vshrn_n_u16(vmlal_u8(vmull_u8(a1.val[0], viwy), c1.val[0], vwy), 2);
                g0 = vshrn_n_u16(vmlal_u8(vmull_u8(a0.val[1], viwy), c0.val[1], vwy), 2);
                g1 = vshrn_n_u16(vmlal_u8(vmull_u8(a1.val[1], viwy), c1.val[1], vwy), 2);
                r0 = vshrn_n_u16(vmlal_u8(vmull_u8(a0.val[2], viwy), c0.val[2], vwy), 2);
                r1 = vshrn_n_u16(vmlal_u8(vmull_u8(a1.val[2], viwy), c1.val[2], vwy), 2);
            }
            upsample_neon_emit32(dst + x, b0, b1, g0, g1, r0, r1,
                    has_tint, via, vtb, vtg, vtr);
            x += 32;
        }
#endif

        if (ta == 0u) {
            for (; x < sx_end; x++) {
                int32_t lx = x - j->sx0;
                if (lx < 0) lx = 0;
                int32_t ix0 = lx >> 2;
                if (ix0 > max_ix) ix0 = max_ix;
                int32_t ix1 = ix0 < max_ix ? ix0 + 1 : max_ix;
                uint32_t wx = (uint32_t)(lx & 3);
                uint32_t iwx = 4u - wx;
                uint32_t w00 = iwx * iwy, w10 = wx * iwy, w01 = iwx * wy, w11 = wx * wy;
                uint32_t c00 = br0[ix0], c10 = br0[ix1];
                uint32_t c01 = br1[ix0], c11 = br1[ix1];
                uint32_t rb = (((c00 & 0x00FF00FFu) * w00 + (c10 & 0x00FF00FFu) * w10 +
                                (c01 & 0x00FF00FFu) * w01 + (c11 & 0x00FF00FFu) * w11) >> 4) & 0x00FF00FFu;
                uint32_t g  = (((c00 & 0x0000FF00u) * w00 + (c10 & 0x0000FF00u) * w10 +
                                (c01 & 0x0000FF00u) * w01 + (c11 & 0x0000FF00u) * w11) >> 4) & 0x0000FF00u;
                dst[x] = 0xFF000000u | rb | g;
            }
        } else {
            for (; x < sx_end; x++) {
                int32_t lx = x - j->sx0;
                if (lx < 0) lx = 0;
                int32_t ix0 = lx >> 2;
                if (ix0 > max_ix) ix0 = max_ix;
                int32_t ix1 = ix0 < max_ix ? ix0 + 1 : max_ix;
                uint32_t wx = (uint32_t)(lx & 3);
                uint32_t iwx = 4u - wx;
                uint32_t w00 = iwx * iwy, w10 = wx * iwy, w01 = iwx * wy, w11 = wx * wy;
                uint32_t c00 = br0[ix0], c10 = br0[ix1];
                uint32_t c01 = br1[ix0], c11 = br1[ix1];
                uint32_t rb = (((c00 & 0x00FF00FFu) * w00 + (c10 & 0x00FF00FFu) * w10 +
                                (c01 & 0x00FF00FFu) * w01 + (c11 & 0x00FF00FFu) * w11) >> 4) & 0x00FF00FFu;
                uint32_t g  = (((c00 & 0x0000FF00u) * w00 + (c10 & 0x0000FF00u) * w10 +
                                (c01 & 0x0000FF00u) * w01 + (c11 & 0x0000FF00u) * w11) >> 12) & 0xFFu;
                uint32_t r = (rb >> 16) * ia + tr_a; r = (r + (r >> 8)) >> 8;
                uint32_t gg = g * ia + tg_a;         gg = (gg + (gg >> 8)) >> 8;
                uint32_t b = (rb & 0xFFu) * ia + tb_a; b = (b + (b >> 8)) >> 8;
                dst[x] = 0xFF000000u | (r << 16) | (gg << 8) | b;
            }
        }
    }
}

/* Fast bilinear upsample from 4x blurred buffer `blur_buf` (anchored at world
 * origin (sx0, sy0), dimensions dw x dh) into clipped [x0..x1) x [y0..y1),
 * masked to rounded rect (rx, ry, rw, rh, corner_radius), with hoisted
 * zero-division acrylic tint blend and 4-core horizontal strip parallelism. */
static void upsample_blur_rect(uint32_t* fb_px, int32_t stride_px,
        const uint32_t* blur_buf, int32_t sx0, int32_t sy0,
        int32_t dw, int32_t dh,
        int32_t x0, int32_t y0, int32_t x1, int32_t y1,
        int32_t rx, int32_t ry, int32_t rw, int32_t rh,
        int32_t corner_radius, uint32_t eff_tint) {
    uint32_t ta = eff_tint >> 24;
    upsample_job_t job = {
        .fb_px         = fb_px,
        .stride_px     = stride_px,
        .blur_buf      = blur_buf,
        .sx0           = sx0,
        .sy0           = sy0,
        .dw            = dw,
        .dh            = dh,
        .x0            = x0,
        .x1            = x1,
        .rx            = rx,
        .ry            = ry,
        .rw            = rw,
        .rh            = rh,
        .corner_radius = corner_radius,
        .eff_tint      = eff_tint,
        .ta            = ta,
        .ia            = 255u - ta,
        .tr_a          = ((eff_tint >> 16) & 0xFFu) * ta + 128u,
        .tg_a          = ((eff_tint >> 8) & 0xFFu) * ta + 128u,
        .tb_a          = (eff_tint & 0xFFu) * ta + 128u,
    };

    if ((int64_t)(x1 - x0) * (int64_t)(y1 - y0) >= 262144) {
        desk_mt_parallel_rows(y0, y1, 16, upsample_strip, &job);
    } else {
        upsample_strip(y0, y1, &job);
    }
}

void desk_fx_wp_invalidate(void) {
    g_wp_valid = false;
}

bool desk_fx_apply_backdrop_from_wp(uint32_t* fb_px, int32_t stride_px,
        int32_t fb_w, int32_t fb_h,
        int32_t clip_x0, int32_t clip_y0, int32_t clip_x1, int32_t clip_y1,
        int32_t rx, int32_t ry, int32_t rw, int32_t rh,
        uint32_t style, uint32_t radius, uint32_t tint_argb,
        int32_t corner_radius,
        const uint32_t* wp_px, int32_t wp_stride_px,
        int32_t wp_w, int32_t wp_h, uint32_t wp_gen) {
    if (fb_px == NULL || wp_px == NULL || style == DESK_BACKDROP_NONE ||
            rw <= 0 || rh <= 0 || wp_w <= 0 || wp_h <= 0)
        return false;

    int32_t c_x0 = fx_clamp(clip_x0, 0, fb_w);
    int32_t c_y0 = fx_clamp(clip_y0, 0, fb_h);
    int32_t c_x1 = fx_clamp(clip_x1, 0, fb_w);
    int32_t c_y1 = fx_clamp(clip_y1, 0, fb_h);
    int32_t x0 = fx_clamp(rx, c_x0, c_x1);
    int32_t y0 = fx_clamp(ry, c_y0, c_y1);
    int32_t x1 = fx_clamp(rx + rw, c_x0, c_x1);
    int32_t y1 = fx_clamp(ry + rh, c_y0, c_y1);
    if (x1 <= x0 || y1 <= y0)
        return true;

    if (radius == 0u) radius = 12u;
    if (radius > 48u) radius = 48u;

    if (!g_wp_valid || g_wp_gen != wp_gen || g_wp_src_w != wp_w ||
            g_wp_src_h != wp_h || g_wp_radius != radius) {
        int32_t dw = (wp_w + 3) >> 2;
        int32_t dh = (wp_h + 3) >> 2;
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        size_t npix = (size_t)dw * (size_t)dh;
        if (!ensure_wp_cache(npix))
            return false;
        /* Use a transient single scratch buffer when building g_wp_blur so
         * wallpaper-only glass keeps 0 bytes of live-blur scratch resident
         * (saves ~2.8 MiB heap at 2752x2064). */
        uint32_t* tmp_buf = (npix <= g_blur_cap && g_blur_buf1 != NULL)
                ? g_blur_buf1
                : (uint32_t*)desk_big_alloc(npix * sizeof(uint32_t));
        if (tmp_buf == NULL)
            return false;
        downsample_and_blur(wp_px, wp_stride_px, wp_w, wp_h,
                0, 0, dw, dh, radius, g_wp_blur, tmp_buf);
        if (tmp_buf != g_blur_buf1)
            desk_big_free(tmp_buf, npix * sizeof(uint32_t));
        g_wp_dw     = dw;
        g_wp_dh     = dh;
        g_wp_src_w  = wp_w;
        g_wp_src_h  = wp_h;
        g_wp_radius = radius;
        g_wp_gen    = wp_gen;
        g_wp_valid  = true;
    }

    uint32_t eff_tint = (style == DESK_BACKDROP_ACRYLIC || (tint_argb >> 24) != 0u)
            ? tint_argb : 0u;
    upsample_blur_rect(fb_px, stride_px, g_wp_blur, 0, 0, g_wp_dw, g_wp_dh,
            x0, y0, x1, y1, rx, ry, rw, rh, corner_radius, eff_tint);
    return true;
}

int32_t desk_fx_backdrop_halo(uint32_t radius) {
    if (radius == 0u) radius = 12u;
    if (radius > 48u) radius = 48u;
    int32_t br = (int32_t)(radius >> 2);
    if (br < 1) br = 1;
    /* Exact 2-pass 4x box-blur support (2 * br * 4) + bilinear tap (+4) + 4px snap (+4). */
    return br * 8 + 8;
}

void desk_fx_apply_backdrop(uint32_t* fb_px, int32_t stride_px,
        int32_t fb_w, int32_t fb_h,
        int32_t clip_x0, int32_t clip_y0, int32_t clip_x1, int32_t clip_y1,
        int32_t rx, int32_t ry, int32_t rw, int32_t rh,
        uint32_t style, uint32_t radius, uint32_t tint_argb,
        int32_t corner_radius) {
    if (fb_px == NULL || style == DESK_BACKDROP_NONE || rw <= 0 || rh <= 0)
        return;

    int32_t c_x0 = fx_clamp(clip_x0, 0, fb_w);
    int32_t c_y0 = fx_clamp(clip_y0, 0, fb_h);
    int32_t c_x1 = fx_clamp(clip_x1, 0, fb_w);
    int32_t c_y1 = fx_clamp(clip_y1, 0, fb_h);
    int32_t x0 = fx_clamp(rx, c_x0, c_x1);
    int32_t y0 = fx_clamp(ry, c_y0, c_y1);
    int32_t x1 = fx_clamp(rx + rw, c_x0, c_x1);
    int32_t y1 = fx_clamp(ry + rh, c_y0, c_y1);
    if (x1 <= x0 || y1 <= y0)
        return;

    if (radius == 0u) radius = 12u;
    if (radius > 48u) radius = 48u;

    /* Expand sample region by the full 2-pass blur support halo, clamped to
     * the active compose clip so we never re-blur already-tinted glass outside
     * the freshly recomposed region, and snapped to the 4px world grid. */
    int32_t pad = desk_fx_backdrop_halo(radius);
    int32_t sx0 = fx_clamp((x0 - pad) & ~3, c_x0, c_x1);
    int32_t sy0 = fx_clamp((y0 - pad) & ~3, c_y0, c_y1);
    int32_t sx1 = fx_clamp((x1 + pad + 3) & ~3, c_x0, c_x1);
    int32_t sy1 = fx_clamp((y1 + pad + 3) & ~3, c_y0, c_y1);
    int32_t sw = sx1 - sx0;
    int32_t sh = sy1 - sy0;
    if (sw <= 0 || sh <= 0)
        return;

    int32_t dw = (sw + 3) >> 2;
    int32_t dh = (sh + 3) >> 2;
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    if (!ensure_scratch((size_t)dw * (size_t)dh))
        return;

    downsample_and_blur(fb_px, stride_px, fb_w, fb_h,
            sx0, sy0, dw, dh, radius, g_blur_buf0, g_blur_buf1);

    uint32_t eff_tint = (style == DESK_BACKDROP_ACRYLIC || (tint_argb >> 24) != 0u)
            ? tint_argb : 0u;
    upsample_blur_rect(fb_px, stride_px, g_blur_buf0, sx0, sy0, dw, dh,
            x0, y0, x1, y1, rx, ry, rw, rh, corner_radius, eff_tint);
}
