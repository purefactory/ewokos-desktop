/* desk_cache.h — Bounded LRU 9-slice alpha shadow cache for deskd.
 *
 * Pre-renders canonical miniature Gaussian SDF window shadows (~10 KB per
 * distinct (radius, blur, dy, alpha) tuple) into 8-bit alpha masks and blits
 * arbitrary-sized window shadows via 9-slice ARM64 NEON masking with zero
 * per-frame `sqrtf`/`erfc` calls and zero interior overdraw.
 */
#ifndef DESK_CACHE_H
#define DESK_CACHE_H

#include <stdint.h>
#include <gfx.h>

/* Draws a Gaussian drop shadow outside the rounded rect `(ox, oy, ow, oh, r)`
 * clipped to `[clip_x0..clip_x1) x [clip_y0..clip_y1)`, using the 8-entry LRU
 * 9-slice alpha mask cache whenever `(ow, oh)` fits the 9-slice geometry and
 * falling back to `dui_draw_shadow_outside_rrect` for tiny shapes. */
void desk_shadow_draw_cached(gfx_t* fb,
        int32_t clip_x0, int32_t clip_y0, int32_t clip_x1, int32_t clip_y1,
        int32_t ox, int32_t oy, int32_t ow, int32_t oh,
        int32_t r, int32_t blur, int32_t dy, uint32_t argb);

#endif /* DESK_CACHE_H */
