/* desk_fx — Fast compositor-side backdrop blur / acrylic tint effect. */
#ifndef DESKD_FX_H
#define DESKD_FX_H

#include <stdbool.h>
#include <stdint.h>

/* Exact pixel halo required around a partial damage rect so that the 2-pass
 * 4x-downsampled box blur + bilinear upsample in desk_fx_apply_backdrop()
 * produces bit-identical output to a full-screen compose with zero edge seams. */
int32_t desk_fx_backdrop_halo(uint32_t radius);

/* Apply DESK_BACKDROP_BLUR / DESK_BACKDROP_ACRYLIC directly onto the
 * already-composited framebuffer pixels inside [rx, rx+rw) x [ry, ry+rh),
 * clipped to [clip_x0, clip_x1) x [clip_y0, clip_y1). Uses a fast 4x
 * downsampled 2-pass separable box blur + optional tint overlay. */
void desk_fx_apply_backdrop(uint32_t* fb_px, int32_t stride_px,
        int32_t fb_w, int32_t fb_h,
        int32_t clip_x0, int32_t clip_y0, int32_t clip_x1, int32_t clip_y1,
        int32_t rx, int32_t ry, int32_t rw, int32_t rh,
        uint32_t style, uint32_t radius, uint32_t tint_argb,
        int32_t corner_radius);

/* Fast seam-free backdrop path when only the desktop wallpaper sits behind
 * the glass surface: caches a world-space 4x downsampled blurred wallpaper
 * keyed by (wp_gen, wp_w, wp_h, radius), eliminating both per-frame blur work
 * and partial-dirty-rect clip clamping seams. Returns false if allocation
 * failed (caller should fall back to desk_fx_apply_backdrop). */
bool desk_fx_apply_backdrop_from_wp(uint32_t* fb_px, int32_t stride_px,
        int32_t fb_w, int32_t fb_h,
        int32_t clip_x0, int32_t clip_y0, int32_t clip_x1, int32_t clip_y1,
        int32_t rx, int32_t ry, int32_t rw, int32_t rh,
        uint32_t style, uint32_t radius, uint32_t tint_argb,
        int32_t corner_radius,
        const uint32_t* wp_px, int32_t wp_stride_px,
        int32_t wp_w, int32_t wp_h, uint32_t wp_gen);

/* Invalidate the cached blurred wallpaper (e.g. mode switch / desktop change). */
void desk_fx_wp_invalidate(void);

/* Release all cached blur scratch and blurred wallpaper heap buffers (called
 * when no mapped glass windows are present or theme switches away from glass). */
void desk_fx_release_caches(void);

/* Release temporary live-blur scratch buffers (up to ~2.8 MiB) while keeping
 * the pre-blurred world-space wallpaper cache intact for 120 FPS glass. */
void desk_fx_release_scratch(void);

#endif
