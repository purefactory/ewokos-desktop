/* libdui/draw — shared anti-aliased drawing primitives (Desktop Visual Spec
 * v1 §0/§4). Every function composites alpha-over onto the target surface
 * (ARGB8888, 0xAARRGGBB) with per-pixel coverage anti-aliasing and clips to
 * the gfx_t bounds. */
#ifndef DUI_DRAW_H
#define DUI_DRAW_H

#include <stdint.h>
#include "gfx.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Filled rounded rectangle, corner radius r (clamped to min(w,h)/2). */
void dui_draw_rrect_fill(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, uint32_t color);

/* Rounded-rectangle outline of thickness t, drawn inside the rect. */
void dui_draw_rrect_outline(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, int32_t t, uint32_t color);

/* Filled circle of the given radius centred at (cx, cy). */
void dui_draw_circle_fill(gfx_t* g, int32_t cx, int32_t cy, int32_t radius,
        uint32_t color);

/* Soft drop shadow of a rounded rect: gaussian-like falloff of `blur` pixels
 * outside the shape, shifted down by dy. The shape itself is not painted
 * (only the shadow), so a window can draw it under its frame. */
void dui_draw_shadow(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, int32_t blur, int32_t dy, uint32_t color);

/* Same shadow as dui_draw_shadow(), but skips pixels covered by an opaque
 * interior rectangle [skip_x, skip_x+skip_w) x [skip_y, skip_y+skip_h),
 * avoiding wasted alpha blending under opaque windows during compositing. */
void dui_draw_shadow_outer(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, int32_t blur, int32_t dy, uint32_t color,
        int32_t skip_x, int32_t skip_y, int32_t skip_w, int32_t skip_h);

/* Gaussian drop shadow clipped strictly OUTSIDE the rounded rectangle
 * (x, y, w, h, r) with anti-aliased corner transition — safe for translucent
 * / frosted-glass windows so zero shadow pixels bleed inside the glass edge. */
void dui_draw_shadow_outside_rrect(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, int32_t blur, int32_t dy, uint32_t color);

/* Frosted vertical gradient (top -> bottom) clipped to a rounded rect. */
void dui_draw_frost(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, uint32_t top, uint32_t bottom);

/* Two-stop linear gradient (vertical when horizontal==0, horizontal otherwise)
 * clipped to a rounded rect. */
void dui_draw_gradient(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, uint32_t c0, uint32_t c1, int32_t horizontal);

/* Optional clip rectangle & rounded-rect clip applied to all dui_draw_* calls until cleared. */
void dui_draw_set_clip(int32_t x, int32_t y, int32_t w, int32_t h);
void dui_draw_clear_clip(void);
void dui_draw_set_clip_rrect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r);
void dui_draw_clear_clip_rrect(void);

/* The pixels of row py that lie at least m (>= 0) pixels inside the rounded
 * rect (x, y, w, h, r), as [*x0, *x1); empty when *x0 >= *x1. A shape's
 * coverage is constant there, so per-pixel distance work is only needed
 * outside it (the edges and the corners). */
void dui_rrect_inner_span(int32_t py, int32_t x, int32_t y, int32_t w, int32_t h,
        int32_t r, int32_t m, int32_t* x0, int32_t* x1);

#ifdef __cplusplus
}
#endif
#endif /* DUI_DRAW_H */
