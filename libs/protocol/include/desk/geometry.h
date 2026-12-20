/* Desk Protocol v0.1 — geometry primitives and display shape model.
 *
 * Coordinates: display-local pixels, origin top-left, y down. Pixel (x, y)
 * occupies the half-open box [x, x+1) x [y, y+1) and its centre is
 * (x + 0.5, y + 0.5). Hit-testing ("contains") is evaluated at pixel centres.
 *
 * All shape predicates come in two flavours:
 *   - exactness matters (hit testing, safe rect): exact integer arithmetic;
 *   - damage clipping: conservative (may report "intersects" for a rect that
 *     only touches the shape's bounding box; never the opposite).
 */
#ifndef DESK_GEOMETRY_H
#define DESK_GEOMETRY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "version.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int32_t x;
    int32_t y;
} desk_point_t;

typedef struct {
    int32_t w;
    int32_t h;
} desk_size_t;

typedef struct {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
} desk_rect_t;

enum {
    DESK_SHAPE_RECT          = 0,  /* plain rectangle 0..w, 0..h */
    DESK_SHAPE_ROUND         = 1,  /* disc of radius `radius` centred at center */
    DESK_SHAPE_ROUNDED_RECT  = 2   /* rectangle with rounded corners (radius / corner[]) */
};
typedef uint32_t desk_shape_type_t;

/* Negative corner/inset/center values mean "auto":
 *   center_x/center_y < 0 -> width/2, height/2
 *   radius <= 0           -> min(width, height) / 2 (ROUND) or 0 (ROUNDED_RECT)
 *   corner[i] < 0         -> radius
 *   safe_inset[i] < 0     -> computed from the shape (see desk_shape_safe_rect)
 * corner[] order: 0 = top-left, 1 = top-right, 2 = bottom-right, 3 = bottom-left.
 * safe_inset[] order: 0 = left, 1 = top, 2 = right, 3 = bottom (pixels trimmed
 * from each edge of the display box to obtain the guaranteed-visible area).
 */
typedef struct {
    desk_shape_type_t type;         /* desk_shape_type_t */
    int32_t center_x;
    int32_t center_y;
    int32_t radius;
    int32_t corner[4];
    int32_t safe_inset[4];
    uint32_t reserved[2];           /* must be 0 */
} desk_shape_t;

DESK_STATIC_ASSERT(sizeof(desk_point_t) == 8, desk_point_size);
DESK_STATIC_ASSERT(sizeof(desk_size_t) == 8, desk_size_size);
DESK_STATIC_ASSERT(sizeof(desk_rect_t) == 16, desk_rect_size);
DESK_STATIC_ASSERT(sizeof(desk_shape_t) == 56, desk_shape_size);

/* ---- rectangle helpers --------------------------------------------------- */

bool desk_rect_is_empty(const desk_rect_t* r);
bool desk_rect_contains(const desk_rect_t* r, int32_t x, int32_t y);
/* Intersection; *out is zeroed when the result is empty. Returns true when
 * the intersection is non-empty. */
bool desk_rect_intersect(const desk_rect_t* a, const desk_rect_t* b, desk_rect_t* out);
/* Bounding union of two rects (empty operands are ignored). */
void desk_rect_union(const desk_rect_t* a, const desk_rect_t* b, desk_rect_t* out);

/* ---- shape predicates ----------------------------------------------------
 * `w` and `h` are the display's logical width/height in pixels; the shape is
 * expressed in those coordinates.
 */

/* Exact hit test at the centre of pixel (x, y). Out-of-bounds pixels never hit. */
bool desk_shape_contains(const desk_shape_t* s, int32_t w, int32_t h, int32_t x, int32_t y);

/* True when every pixel of `r` is inside the shape (fast path for skipping the
 * per-pixel mask). Empty rects count as fully inside. */
bool desk_shape_rect_fully_inside(const desk_shape_t* s, int32_t w, int32_t h, const desk_rect_t* r);

/* Conservative intersection test (continuous box vs. shape). Used to drop
 * damage rects that cannot touch the visible shape. */
bool desk_shape_rect_intersects(const desk_shape_t* s, int32_t w, int32_t h, const desk_rect_t* r);

/* The guaranteed-visible area of the display, in display coordinates.
 * For DESK_SHAPE_ROUND without explicit safe_inset this is the largest
 * centred square inscribed in the disc: side = floor(r * sqrt(2)).
 * Always clamped to the display box; may be empty for degenerate shapes. */
void desk_shape_safe_rect(const desk_shape_t* s, int32_t w, int32_t h, desk_rect_t* out);

/* Clip damage rects (in display coordinates) to the visible display shape and
 * clamp to the display box. Writes at most `max_out` rects to `out`; rects in
 * excess of max_out are unioned into the last output slot so no damage is
 * lost. Empty/dropped rects are skipped. Returns the number of rects written
 * (0..max_out). */
int32_t desk_shape_damage_clip(const desk_shape_t* s, int32_t w, int32_t h,
        const desk_rect_t* in, int32_t in_count, desk_rect_t* out, int32_t max_out);

#ifdef __cplusplus
}
#endif

#endif /* DESK_GEOMETRY_H */
