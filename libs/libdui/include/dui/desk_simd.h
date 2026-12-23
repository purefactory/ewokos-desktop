/* desk_simd.h — Modular ARM64 NEON SIMD pixel & memory kernels with exact
 * portable C scalar fallbacks.
 *
 * All ARGB8888 buffers use native little-endian `uint32_t` layout `0xAARRGGBB`
 * (memory bytes: [B, G, R, A]), except `desk_simd_blend_argb_bytes_*` which
 * consumes big-endian `[A, R, G, B]` byte streams directly from NSH `ImageTable`.
 *
 * Blending arithmetic uses the exact 8-bit reciprocal identity:
 *     div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8
 * which is bit-exact for all `x` in `[0, 65025]` and overflows neither 16-bit
 * NEON lanes nor 32-bit integers.
 */
#ifndef DESK_SIMD_H
#define DESK_SIMD_H

#include <stddef.h>
#include <stdint.h>

#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#define DESK_HAS_NEON 1
#else
#define DESK_HAS_NEON 0
#endif

static inline uint32_t desk_div255_u32(uint32_t x) {
    uint32_t t = x + 128u;
    return (t + (t >> 8)) >> 8;
}

/* Exact straight-alpha source-over scalar fallback for arbitrary dst alpha. */
static inline uint32_t desk_simd_blend_px_general(uint32_t dst, uint32_t src) {
    uint32_t sa = src >> 24;
    if (sa == 0u) return dst;
    if (sa == 255u) return src | 0xFF000000u;
    uint32_t da = dst >> 24;
    uint32_t inv = 255u - sa;
    uint32_t sr = (src >> 16) & 0xFFu, sg = (src >> 8) & 0xFFu, sb = src & 0xFFu;
    if (da == 255u) {
        uint32_t r = desk_div255_u32(sr * sa + ((dst >> 16) & 0xFFu) * inv);
        uint32_t g = desk_div255_u32(sg * sa + ((dst >> 8) & 0xFFu) * inv);
        uint32_t b = desk_div255_u32(sb * sa + (dst & 0xFFu) * inv);
        return 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    if (da == 0u) return src;
    uint32_t dw = desk_div255_u32(da * inv);
    uint32_t out_a = sa + dw;
    if (out_a == 0u) return 0u;
    uint32_t r = (sr * sa + ((dst >> 16) & 0xFFu) * dw) / out_a;
    uint32_t g = (sg * sa + ((dst >> 8) & 0xFFu) * dw) / out_a;
    uint32_t b = (sb * sa + (dst & 0xFFu) * dw) / out_a;
    if (r > 255u) r = 255u;
    if (g > 255u) g = 255u;
    if (b > 255u) b = 255u;
    if (out_a > 255u) out_a = 255u;
    return (out_a << 24) | (r << 16) | (g << 8) | b;
}

/* 64-byte/iter streaming memory copy (non-overlapping). Critical on EwokOS
 * where `-fno-builtin-memcpy` routes `memcpy()` to a scalar byte/word loop. */
static inline void desk_simd_memcpy(void* restrict dst, const void* restrict src, size_t bytes) {
    uint8_t* d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
#if DESK_HAS_NEON
    while (bytes >= 64u) {
        uint8x16_t v0 = vld1q_u8(s);
        uint8x16_t v1 = vld1q_u8(s + 16);
        uint8x16_t v2 = vld1q_u8(s + 32);
        uint8x16_t v3 = vld1q_u8(s + 48);
        vst1q_u8(d, v0);
        vst1q_u8(d + 16, v1);
        vst1q_u8(d + 32, v2);
        vst1q_u8(d + 48, v3);
        s += 64;
        d += 64;
        bytes -= 64u;
    }
    while (bytes >= 16u) {
        vst1q_u8(d, vld1q_u8(s));
        s += 16;
        d += 16;
        bytes -= 16u;
    }
#else
    while (bytes >= 8u) {
        uint64_t v;
        __builtin_memcpy(&v, s, 8u);
        __builtin_memcpy(d, &v, 8u);
        s += 8;
        d += 8;
        bytes -= 8u;
    }
#endif
    while (bytes > 0u) {
        *d++ = *s++;
        bytes--;
    }
}

/* 16-pixel/iter 32-bit solid fill. */
static inline void desk_simd_fill32(uint32_t* dst, uint32_t val, size_t count) {
    size_t i = 0;
#if DESK_HAS_NEON
    if (count >= 4u) {
        uint32x4_t v = vdupq_n_u32(val);
        for (; i + 16u <= count; i += 16u) {
            vst1q_u32(dst + i, v);
            vst1q_u32(dst + i + 4u, v);
            vst1q_u32(dst + i + 8u, v);
            vst1q_u32(dst + i + 12u, v);
        }
        for (; i + 4u <= count; i += 4u) {
            vst1q_u32(dst + i, v);
        }
    }
#endif
    for (; i < count; i++) {
        dst[i] = val;
    }
}

/* 16-pixel/iter opaque copy forcing alpha channel to 0xFF. */
static inline void desk_simd_or_alpha_ff(uint32_t* restrict dst,
                                         const uint32_t* restrict src,
                                         size_t count) {
    size_t i = 0;
#if DESK_HAS_NEON
    if (count >= 4u) {
        uint32x4_t mask = vdupq_n_u32(0xFF000000u);
        for (; i + 16u <= count; i += 16u) {
            uint32x4_t v0 = vorrq_u32(vld1q_u32(src + i), mask);
            uint32x4_t v1 = vorrq_u32(vld1q_u32(src + i + 4u), mask);
            uint32x4_t v2 = vorrq_u32(vld1q_u32(src + i + 8u), mask);
            uint32x4_t v3 = vorrq_u32(vld1q_u32(src + i + 12u), mask);
            vst1q_u32(dst + i, v0);
            vst1q_u32(dst + i + 4u, v1);
            vst1q_u32(dst + i + 8u, v2);
            vst1q_u32(dst + i + 12u, v3);
        }
        for (; i + 4u <= count; i += 4u) {
            vst1q_u32(dst + i, vorrq_u32(vld1q_u32(src + i), mask));
        }
    }
#endif
    for (; i < count; i++) {
        dst[i] = src[i] | 0xFF000000u;
    }
}

#if DESK_HAS_NEON
static inline uint8x8_t desk_neon_div255_u16(uint16x8_t x) {
    uint16x8_t t = vaddq_u16(x, vdupq_n_u16(128u));
    return vshrn_n_u16(vaddq_u16(t, vshrq_n_u16(t, 8)), 8);
}
#endif

/* Blends a constant straight-alpha ARGB color over `dst[0..count)` with
 * automatic NEON acceleration on opaque-dest spans (`da == 255`) and exact
 * general Porter-Duff fallback whenever any pixel in a block has `da < 255`. */
static inline void desk_simd_blend_const(uint32_t* dst, uint32_t color, size_t count) {
    uint32_t sa = color >> 24;
    if (sa == 0u || count == 0u) return;
    if (sa == 255u) {
        desk_simd_fill32(dst, color | 0xFF000000u, count);
        return;
    }
    uint32_t inv = 255u - sa;
    uint32_t sr = (color >> 16) & 0xFFu;
    uint32_t sg = (color >> 8) & 0xFFu;
    uint32_t sb = color & 0xFFu;
    size_t i = 0;

#if DESK_HAS_NEON
    if (count >= 8u) {
        uint16x8_t vsr = vdupq_n_u16((uint16_t)(sr * sa));
        uint16x8_t vsg = vdupq_n_u16((uint16_t)(sg * sa));
        uint16x8_t vsb = vdupq_n_u16((uint16_t)(sb * sa));
        uint8x8_t vinv = vdup_n_u8((uint8_t)inv);
        uint8x8_t vff  = vdup_n_u8(255u);
        for (; i + 8u <= count; i += 8u) {
            uint8x8x4_t d = vld4_u8((const uint8_t*)(dst + i));
            if (vminv_u8(d.val[3]) == 255u) {
                uint8x8x4_t out;
                out.val[0] = desk_neon_div255_u16(vmlal_u8(vsb, d.val[0], vinv));
                out.val[1] = desk_neon_div255_u16(vmlal_u8(vsg, d.val[1], vinv));
                out.val[2] = desk_neon_div255_u16(vmlal_u8(vsr, d.val[2], vinv));
                out.val[3] = vff;
                vst4_u8((uint8_t*)(dst + i), out);
            } else {
                for (size_t k = 0; k < 8u; k++)
                    dst[i + k] = desk_simd_blend_px_general(dst[i + k], color);
            }
        }
    }
#endif
    uint32_t sr_a = sr * sa + 128u;
    uint32_t sg_a = sg * sa + 128u;
    uint32_t sb_a = sb * sa + 128u;
    for (; i < count; i++) {
        uint32_t d = dst[i];
        if ((d >> 24) == 255u) {
            uint32_t r = sr_a + ((d >> 16) & 0xFFu) * inv; r = (r + (r >> 8)) >> 8;
            uint32_t g = sg_a + ((d >> 8) & 0xFFu) * inv;  g = (g + (g >> 8)) >> 8;
            uint32_t b = sb_a + (d & 0xFFu) * inv;         b = (b + (b >> 8)) >> 8;
            dst[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
        } else {
            dst[i] = desk_simd_blend_px_general(d, color);
        }
    }
}

/* Blends straight-alpha ARGB `src` over opaque (`da == 255`) `dst` at 8 px/iter.
 * Used by `deskd` compositor scanlines (the framebuffer is always opaque). */
static inline void desk_simd_blend_over_opaque(uint32_t* restrict dst,
                                               const uint32_t* restrict src,
                                               size_t count) {
    size_t i = 0;
#if DESK_HAS_NEON
    if (count >= 8u) {
        uint8x8_t vff = vdup_n_u8(255u);
        for (; i + 8u <= count; i += 8u) {
            uint8x8x4_t s = vld4_u8((const uint8_t*)(src + i));
            uint8_t max_a = vmaxv_u8(s.val[3]);
            if (max_a == 0u) continue;
            if (vminv_u8(s.val[3]) == 255u) {
                vst4_u8((uint8_t*)(dst + i), s);
                continue;
            }
            uint8x8x4_t d = vld4_u8((const uint8_t*)(dst + i));
            uint8x8_t sa  = s.val[3];
            uint8x8_t inv = vsub_u8(vff, sa);
            uint8x8x4_t out;
            out.val[0] = desk_neon_div255_u16(vmlal_u8(vmull_u8(s.val[0], sa), d.val[0], inv));
            out.val[1] = desk_neon_div255_u16(vmlal_u8(vmull_u8(s.val[1], sa), d.val[1], inv));
            out.val[2] = desk_neon_div255_u16(vmlal_u8(vmull_u8(s.val[2], sa), d.val[2], inv));
            out.val[3] = vff;
            vst4_u8((uint8_t*)(dst + i), out);
        }
    }
#endif
    for (; i < count; i++) {
        uint32_t sp = src[i];
        uint32_t sa = sp >> 24;
        if (sa == 0u) continue;
        if (sa == 255u) {
            dst[i] = sp;
            continue;
        }
        uint32_t dp = dst[i];
        uint32_t inv = 255u - sa;
        uint32_t r = desk_div255_u32(((sp >> 16) & 0xFFu) * sa + ((dp >> 16) & 0xFFu) * inv);
        uint32_t g = desk_div255_u32(((sp >> 8) & 0xFFu) * sa + ((dp >> 8) & 0xFFu) * inv);
        uint32_t b = desk_div255_u32((sp & 0xFFu) * sa + (dp & 0xFFu) * inv);
        dst[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
}

/* Blends straight-alpha big-endian `[A, R, G, B]` byte stream `src_argb` over
 * `dst` (`0xAARRGGBB` LE), using NEON when all 8 dest pixels have `da == 255`
 * and exact Porter-Duff fallback for translucent destinations. */
static inline void desk_simd_blend_argb_bytes(uint32_t* restrict dst,
                                              const uint8_t* restrict src_argb,
                                              size_t count) {
    size_t i = 0;
#if DESK_HAS_NEON
    if (count >= 8u) {
        uint8x8_t vff = vdup_n_u8(255u);
        for (; i + 8u <= count; i += 8u) {
            /* Big-endian [A, R, G, B] -> s.val[0]=A, [1]=R, [2]=G, [3]=B */
            uint8x8x4_t s = vld4_u8(src_argb + i * 4u);
            if (vmaxv_u8(s.val[0]) == 0u) continue;
            if (vminv_u8(s.val[0]) == 255u) {
                uint8x8x4_t out;
                out.val[0] = s.val[3]; /* B */
                out.val[1] = s.val[2]; /* G */
                out.val[2] = s.val[1]; /* R */
                out.val[3] = vff;      /* A */
                vst4_u8((uint8_t*)(dst + i), out);
                continue;
            }
            uint8x8x4_t d = vld4_u8((const uint8_t*)(dst + i));
            if (vminv_u8(d.val[3]) == 255u) {
                uint8x8_t sa  = s.val[0];
                uint8x8_t inv = vsub_u8(vff, sa);
                uint8x8x4_t out;
                out.val[0] = desk_neon_div255_u16(vmlal_u8(vmull_u8(s.val[3], sa), d.val[0], inv));
                out.val[1] = desk_neon_div255_u16(vmlal_u8(vmull_u8(s.val[2], sa), d.val[1], inv));
                out.val[2] = desk_neon_div255_u16(vmlal_u8(vmull_u8(s.val[1], sa), d.val[2], inv));
                out.val[3] = vff;
                vst4_u8((uint8_t*)(dst + i), out);
            } else {
                for (size_t k = 0; k < 8u; k++) {
                    const uint8_t* p = src_argb + (i + k) * 4u;
                    uint32_t sp = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                                  ((uint32_t)p[2] << 8) | (uint32_t)p[3];
                    dst[i + k] = desk_simd_blend_px_general(dst[i + k], sp);
                }
            }
        }
    }
#endif
    for (; i < count; i++) {
        const uint8_t* p = src_argb + i * 4u;
        uint32_t sa = p[0];
        if (sa == 0u) continue;
        uint32_t sp = (sa << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
        if (sa == 255u) {
            dst[i] = sp;
            continue;
        }
        dst[i] = desk_simd_blend_px_general(dst[i], sp);
    }
}

/* Blends an 8-bit alpha mask with a constant RGB color (`0x00RRGGBB`) over an
 * opaque (`da == 255`) destination row at 8 pixels/iter. Ideal for cached
 * 9-slice window shadows (black/tinted shadows over the framebuffer). */
static inline void desk_simd_blend_mask_opaque(uint32_t* restrict dst,
                                               const uint8_t* restrict mask,
                                               uint32_t rgb,
                                               size_t count) {
    uint32_t sr = (rgb >> 16) & 0xFFu;
    uint32_t sg = (rgb >> 8) & 0xFFu;
    uint32_t sb = rgb & 0xFFu;
    size_t i = 0;

#if DESK_HAS_NEON
    if (count >= 8u) {
        uint8x8_t vff = vdup_n_u8(255u);
        if ((rgb & 0x00FFFFFFu) == 0u) {
            /* Fast black-shadow specialization: `dst * (255 - a) / 255`. */
            for (; i + 8u <= count; i += 8u) {
                uint8x8_t ma = vld1_u8(mask + i);
                if (vmaxv_u8(ma) == 0u) continue;
                uint8x8_t inv = vsub_u8(vff, ma);
                uint8x8x4_t d = vld4_u8((const uint8_t*)(dst + i));
                uint8x8x4_t out;
                out.val[0] = desk_neon_div255_u16(vmull_u8(d.val[0], inv));
                out.val[1] = desk_neon_div255_u16(vmull_u8(d.val[1], inv));
                out.val[2] = desk_neon_div255_u16(vmull_u8(d.val[2], inv));
                out.val[3] = vff;
                vst4_u8((uint8_t*)(dst + i), out);
            }
        } else {
            uint8x8_t vsr = vdup_n_u8((uint8_t)sr);
            uint8x8_t vsg = vdup_n_u8((uint8_t)sg);
            uint8x8_t vsb = vdup_n_u8((uint8_t)sb);
            for (; i + 8u <= count; i += 8u) {
                uint8x8_t ma = vld1_u8(mask + i);
                if (vmaxv_u8(ma) == 0u) continue;
                uint8x8_t inv = vsub_u8(vff, ma);
                uint8x8x4_t d = vld4_u8((const uint8_t*)(dst + i));
                uint8x8x4_t out;
                out.val[0] = desk_neon_div255_u16(vmlal_u8(vmull_u8(vsb, ma), d.val[0], inv));
                out.val[1] = desk_neon_div255_u16(vmlal_u8(vmull_u8(vsg, ma), d.val[1], inv));
                out.val[2] = desk_neon_div255_u16(vmlal_u8(vmull_u8(vsr, ma), d.val[2], inv));
                out.val[3] = vff;
                vst4_u8((uint8_t*)(dst + i), out);
            }
        }
    }
#endif
    for (; i < count; i++) {
        uint32_t a = mask[i];
        if (a == 0u) continue;
        uint32_t inv = 255u - a;
        uint32_t d = dst[i];
        uint32_t r = desk_div255_u32(sr * a + ((d >> 16) & 0xFFu) * inv);
        uint32_t g = desk_div255_u32(sg * a + ((d >> 8) & 0xFFu) * inv);
        uint32_t b = desk_div255_u32(sb * a + (d & 0xFFu) * inv);
        dst[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
}

/* Blends a single constant alpha value with RGB over an opaque row (used by
 * horizontal/vertical stretched middle bands of a 9-slice shadow). */
static inline void desk_simd_blend_const_opaque(uint32_t* dst,
                                                uint32_t rgb,
                                                uint8_t alpha,
                                                size_t count) {
    if (alpha == 0u || count == 0u) return;
    if (alpha == 255u) {
        desk_simd_fill32(dst, 0xFF000000u | (rgb & 0x00FFFFFFu), count);
        return;
    }
    uint32_t argb = ((uint32_t)alpha << 24) | (rgb & 0x00FFFFFFu);
    desk_simd_blend_const(dst, argb, count);
}

#if DESK_HAS_NEON
/* Scales an 8x16 luminance vector by a constant 8-bit channel tint using exact
 * div255, collapsing 0 -> vzero and 255 -> y with zero multiplies. */
static inline uint8x16_t desk_neon_scale_ch16(uint8x16_t y, uint8_t ch, uint8x16_t vzero) {
    if (ch == 0u) return vzero;
    if (ch == 255u) return y;
    uint8x8_t vc = vdup_n_u8(ch);
    uint8x8_t lo = desk_neon_div255_u16(vmull_u8(vget_low_u8(y), vc));
    uint8x8_t hi = desk_neon_div255_u16(vmull_u8(vget_high_u8(y), vc));
    return vcombine_u8(lo, hi);
}

/* Linearly interpolates shadow `s` -> tint `t` by 8-bit intensity `y` via exact
 * div255 across 16 pixels. */
static inline uint8x16_t desk_neon_lerp_ch16(uint8x16_t y, uint8x16_t inv_y,
                                             uint8_t s, uint8_t t) {
    if (s == t) return vdupq_n_u8(s);
    uint8x8_t vs = vdup_n_u8(s);
    uint8x8_t vt = vdup_n_u8(t);
    uint8x8_t lo = desk_neon_div255_u16(
            vmlal_u8(vmull_u8(vget_low_u8(inv_y), vs), vget_low_u8(y), vt));
    uint8x8_t hi = desk_neon_div255_u16(
            vmlal_u8(vmull_u8(vget_high_u8(inv_y), vs), vget_high_u8(y), vt));
    return vcombine_u8(lo, hi);
}
#endif

/* In-place display output monochrome color filter (16 px/iter ARM64 NEON with
 * bit-exact scalar fallback). Maps any composited RGB pixel (UI, icons, video,
 * 3D, wallpaper, cursor) onto an arbitrary single-wavelength or phosphor tint
 * `(tr, tg, tb)` using hybrid intensity `y = (luma709 + max(R,G,B) + 1) >> 1`.
 * Preserves exact neutral gray ramps while keeping saturated R/G/B icons vivid. */
static inline void desk_simd_color_filter_mono_row(uint32_t* dst,
                                                   size_t count,
                                                   uint8_t tr,
                                                   uint8_t tg,
                                                   uint8_t tb) {
    size_t i = 0;
#if DESK_HAS_NEON
    if (count >= 16u) {
        uint8x8_t w_r = vdup_n_u8(54u);
        uint8x8_t w_g = vdup_n_u8(183u);
        uint8x8_t w_b = vdup_n_u8(19u);
        uint8x16_t vzero = vdupq_n_u8(0u);
        uint8x16_t vff   = vdupq_n_u8(255u);
        for (; i + 16u <= count; i += 16u) {
            uint8x16x4_t px = vld4q_u8((const uint8_t*)(dst + i));
            uint8x16_t vmax = vmaxq_u8(vmaxq_u8(px.val[2], px.val[1]), px.val[0]);
            uint16x8_t lo = vmull_u8(vget_low_u8(px.val[2]), w_r);
            lo = vmlal_u8(lo, vget_low_u8(px.val[1]), w_g);
            lo = vmlal_u8(lo, vget_low_u8(px.val[0]), w_b);
            uint16x8_t hi = vmull_u8(vget_high_u8(px.val[2]), w_r);
            hi = vmlal_u8(hi, vget_high_u8(px.val[1]), w_g);
            hi = vmlal_u8(hi, vget_high_u8(px.val[0]), w_b);
            uint8x16_t luma = vcombine_u8(vrshrn_n_u16(lo, 8), vrshrn_n_u16(hi, 8));
            uint8x16_t y = vrhaddq_u8(luma, vmax);
            uint8x16x4_t out;
            out.val[0] = desk_neon_scale_ch16(y, tb, vzero);
            out.val[1] = desk_neon_scale_ch16(y, tg, vzero);
            out.val[2] = desk_neon_scale_ch16(y, tr, vzero);
            out.val[3] = vff;
            vst4q_u8((uint8_t*)(dst + i), out);
        }
    }
#endif
    for (; i < count; i++) {
        uint32_t p = dst[i];
        uint32_t r = (p >> 16) & 0xFFu;
        uint32_t g = (p >> 8)  & 0xFFu;
        uint32_t b =  p        & 0xFFu;
        uint32_t luma = (54u * r + 183u * g + 19u * b + 128u) >> 8;
        uint32_t vmax = (r > g) ? ((r > b) ? r : b) : ((g > b) ? g : b);
        uint32_t y = (luma + vmax + 1u) >> 1;
        uint32_t or_ = (tr == 0u) ? 0u : ((tr == 255u) ? y : desk_div255_u32(y * tr));
        uint32_t og_ = (tg == 0u) ? 0u : ((tg == 255u) ? y : desk_div255_u32(y * tg));
        uint32_t ob_ = (tb == 0u) ? 0u : ((tb == 255u) ? y : desk_div255_u32(y * tb));
        dst[i] = 0xFF000000u | (or_ << 16) | (og_ << 8) | ob_;
    }
}

/* In-place display output duotone filter: maps intensity `y` from shadow color
 * `(sr, sg, sb)` at black to tint color `(tr, tg, tb)` at white. Automatically
 * delegates to the faster monochrome kernel when shadow is pure black. */
static inline void desk_simd_color_filter_duotone_row(uint32_t* dst,
                                                      size_t count,
                                                      uint8_t sr,
                                                      uint8_t sg,
                                                      uint8_t sb,
                                                      uint8_t tr,
                                                      uint8_t tg,
                                                      uint8_t tb) {
    if (sr == 0u && sg == 0u && sb == 0u) {
        desk_simd_color_filter_mono_row(dst, count, tr, tg, tb);
        return;
    }
    size_t i = 0;
#if DESK_HAS_NEON
    if (count >= 16u) {
        uint8x8_t w_r = vdup_n_u8(54u);
        uint8x8_t w_g = vdup_n_u8(183u);
        uint8x8_t w_b = vdup_n_u8(19u);
        uint8x16_t vff = vdupq_n_u8(255u);
        for (; i + 16u <= count; i += 16u) {
            uint8x16x4_t px = vld4q_u8((const uint8_t*)(dst + i));
            uint8x16_t vmax = vmaxq_u8(vmaxq_u8(px.val[2], px.val[1]), px.val[0]);
            uint16x8_t lo = vmull_u8(vget_low_u8(px.val[2]), w_r);
            lo = vmlal_u8(lo, vget_low_u8(px.val[1]), w_g);
            lo = vmlal_u8(lo, vget_low_u8(px.val[0]), w_b);
            uint16x8_t hi = vmull_u8(vget_high_u8(px.val[2]), w_r);
            hi = vmlal_u8(hi, vget_high_u8(px.val[1]), w_g);
            hi = vmlal_u8(hi, vget_high_u8(px.val[0]), w_b);
            uint8x16_t luma = vcombine_u8(vrshrn_n_u16(lo, 8), vrshrn_n_u16(hi, 8));
            uint8x16_t y = vrhaddq_u8(luma, vmax);
            uint8x16_t inv_y = vsubq_u8(vff, y);
            uint8x16x4_t out;
            out.val[0] = desk_neon_lerp_ch16(y, inv_y, sb, tb);
            out.val[1] = desk_neon_lerp_ch16(y, inv_y, sg, tg);
            out.val[2] = desk_neon_lerp_ch16(y, inv_y, sr, tr);
            out.val[3] = vff;
            vst4q_u8((uint8_t*)(dst + i), out);
        }
    }
#endif
    for (; i < count; i++) {
        uint32_t p = dst[i];
        uint32_t r = (p >> 16) & 0xFFu;
        uint32_t g = (p >> 8)  & 0xFFu;
        uint32_t b =  p        & 0xFFu;
        uint32_t luma = (54u * r + 183u * g + 19u * b + 128u) >> 8;
        uint32_t vmax = (r > g) ? ((r > b) ? r : b) : ((g > b) ? g : b);
        uint32_t y = (luma + vmax + 1u) >> 1;
        uint32_t inv = 255u - y;
        uint32_t or_ = desk_div255_u32(inv * sr + y * tr);
        uint32_t og_ = desk_div255_u32(inv * sg + y * tg);
        uint32_t ob_ = desk_div255_u32(inv * sb + y * tb);
        dst[i] = 0xFF000000u | (or_ << 16) | (og_ << 8) | ob_;
    }
}

/* 8-pixel/iter ARM64 NEON BT.601 limited-range NV12 (Y + interleaved UV) to
 * opaque ARGB8888 (0xFFRRGGBB). `src_x0` must be even when using the NEON fast
 * path (caller aligns odd leading pixel via scalar fallback). */
static inline uint32_t desk_nv12_px_scalar(int32_t y, int32_t u, int32_t v) {
    int32_t c = y - 16;
    int32_t d = u - 128;
    int32_t e = v - 128;
    int32_t r = (298 * c + 409 * e + 128) >> 8;
    int32_t g = (298 * c - 100 * d - 208 * e + 128) >> 8;
    int32_t b = (298 * c + 516 * d + 128) >> 8;
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static inline void desk_simd_nv12_row_to_argb(uint32_t* restrict dst,
                                              const uint8_t* restrict y_row,
                                              const uint8_t* restrict uv_row,
                                              size_t src_x0,
                                              size_t count) {
    size_t i = 0;
    if (count == 0u) return;
    if ((src_x0 & 1u) != 0u) {
        size_t uvi = src_x0 & ~1u;
        dst[0] = desk_nv12_px_scalar(y_row[src_x0], uv_row[uvi], uv_row[uvi + 1u]);
        i = 1u;
    }
#if DESK_HAS_NEON
    if (count - i >= 8u) {
        int16x8_t v16  = vdupq_n_s16(16);
        int16x8_t v128 = vdupq_n_s16(128);
        uint8x8_t vff  = vdup_n_u8(255u);
        for (; i + 8u <= count; i += 8u) {
            size_t sx = src_x0 + i;
            uint8x8_t vy  = vld1_u8(y_row + sx);
            uint8x8_t vuv = vld1_u8(uv_row + sx);
            uint8x8_t vu4 = vuzp1_u8(vuv, vuv);
            uint8x8_t vv4 = vuzp2_u8(vuv, vuv);
            uint8x8_t vu  = vzip1_u8(vu4, vu4);
            uint8x8_t vv  = vzip1_u8(vv4, vv4);

            int16x8_t c = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vy)), v16);
            int16x8_t d = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vu)), v128);
            int16x8_t e = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vv)), v128);

            int16x4_t c_lo = vget_low_s16(c),  c_hi = vget_high_s16(c);
            int16x4_t d_lo = vget_low_s16(d),  d_hi = vget_high_s16(d);
            int16x4_t e_lo = vget_low_s16(e),  e_hi = vget_high_s16(e);

            int32x4_t y_lo = vmull_n_s16(c_lo, 298);
            int32x4_t y_hi = vmull_n_s16(c_hi, 298);

            int32x4_t r_lo = vmlal_n_s16(y_lo, e_lo, 409);
            int32x4_t r_hi = vmlal_n_s16(y_hi, e_hi, 409);
            int32x4_t g_lo = vmlal_n_s16(vmlal_n_s16(y_lo, d_lo, -100), e_lo, -208);
            int32x4_t g_hi = vmlal_n_s16(vmlal_n_s16(y_hi, d_hi, -100), e_hi, -208);
            int32x4_t b_lo = vmlal_n_s16(y_lo, d_lo, 516);
            int32x4_t b_hi = vmlal_n_s16(y_hi, d_hi, 516);

            uint8x8x4_t out;
            out.val[0] = vqmovn_u16(vcombine_u16(vqrshrun_n_s32(b_lo, 8), vqrshrun_n_s32(b_hi, 8)));
            out.val[1] = vqmovn_u16(vcombine_u16(vqrshrun_n_s32(g_lo, 8), vqrshrun_n_s32(g_hi, 8)));
            out.val[2] = vqmovn_u16(vcombine_u16(vqrshrun_n_s32(r_lo, 8), vqrshrun_n_s32(r_hi, 8)));
            out.val[3] = vff;
            vst4_u8((uint8_t*)(dst + i), out);
        }
    }
#endif
    for (; i < count; i++) {
        size_t sx = src_x0 + i;
        size_t uvi = sx & ~1u;
        dst[i] = desk_nv12_px_scalar(y_row[sx], uv_row[uvi], uv_row[uvi + 1u]);
    }
}

/* 8-pixel/iter ARM64 NEON straight-alpha source-over with uniform opacity
 * modulation (`opacity` in 0..255) over opaque destination (`da == 255`). */
static inline void desk_simd_blend_over_opaque_fade(uint32_t* restrict dst,
                                                    const uint32_t* restrict src,
                                                    size_t count,
                                                    bool src_has_alpha,
                                                    uint32_t opacity) {
    if (opacity == 0u || count == 0u) return;
    size_t i = 0;
#if DESK_HAS_NEON
    if (count >= 8u) {
        uint8x8_t vff = vdup_n_u8(255u);
        uint8x8_t vop = vdup_n_u8((uint8_t)opacity);
        uint8x8_t vinv_const = vdup_n_u8((uint8_t)(255u - opacity));
        for (; i + 8u <= count; i += 8u) {
            uint8x8x4_t s = vld4_u8((const uint8_t*)(src + i));
            uint8x8_t sa = src_has_alpha
                ? desk_neon_div255_u16(vmull_u8(s.val[3], vop))
                : vop;
            if (src_has_alpha && vmaxv_u8(sa) == 0u)
                continue;
            uint8x8x4_t d = vld4_u8((const uint8_t*)(dst + i));
            uint8x8_t inv = src_has_alpha ? vsub_u8(vff, sa) : vinv_const;
            uint8x8x4_t out;
            out.val[0] = desk_neon_div255_u16(vmlal_u8(vmull_u8(s.val[0], sa), d.val[0], inv));
            out.val[1] = desk_neon_div255_u16(vmlal_u8(vmull_u8(s.val[1], sa), d.val[1], inv));
            out.val[2] = desk_neon_div255_u16(vmlal_u8(vmull_u8(s.val[2], sa), d.val[2], inv));
            out.val[3] = vff;
            vst4_u8((uint8_t*)(dst + i), out);
        }
    }
#endif
    for (; i < count; i++) {
        uint32_t sp = src[i];
        uint32_t sa = src_has_alpha ? (sp >> 24) : 255u;
        if (sa == 0u) continue;
        sa = desk_div255_u32(sa * opacity);
        if (sa == 0u) continue;
        if (sa == 255u) { dst[i] = sp | 0xFF000000u; continue; }
        uint32_t dp = dst[i];
        uint32_t inv = 255u - sa;
        uint32_t r = desk_div255_u32(((sp >> 16) & 0xFFu) * sa + ((dp >> 16) & 0xFFu) * inv);
        uint32_t g = desk_div255_u32(((sp >> 8) & 0xFFu) * sa + ((dp >> 8) & 0xFFu) * inv);
        uint32_t b = desk_div255_u32((sp & 0xFFu) * sa + (dp & 0xFFu) * inv);
        dst[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
}

#endif /* DESK_SIMD_H */
