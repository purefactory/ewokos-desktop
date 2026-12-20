/* Desk Protocol v0.1 — geometry and display-shape reference implementation.
 * Freestanding C11 (stdint/stdbool only): builds on host and on EwokOS.
 */
#include "desk/geometry.h"

/* ---- rectangle helpers --------------------------------------------------- */

bool desk_rect_is_empty(const desk_rect_t* r) {
    return r == NULL || r->w <= 0 || r->h <= 0;
}

bool desk_rect_contains(const desk_rect_t* r, int32_t x, int32_t y) {
    if (desk_rect_is_empty(r))
        return false;
    return x >= r->x && y >= r->y &&
           (int64_t)x < (int64_t)r->x + r->w &&
           (int64_t)y < (int64_t)r->y + r->h;
}

bool desk_rect_intersect(const desk_rect_t* a, const desk_rect_t* b, desk_rect_t* out) {
    int64_t x0, y0, x1, y1;
    if (out != NULL)
        out->x = out->y = out->w = out->h = 0;
    if (desk_rect_is_empty(a) || desk_rect_is_empty(b))
        return false;
    x0 = (a->x > b->x) ? a->x : b->x;
    y0 = (a->y > b->y) ? a->y : b->y;
    x1 = ((int64_t)a->x + a->w < (int64_t)b->x + b->w)
             ? (int64_t)a->x + a->w
             : (int64_t)b->x + b->w;
    y1 = ((int64_t)a->y + a->h < (int64_t)b->y + b->h)
             ? (int64_t)a->y + a->h
             : (int64_t)b->y + b->h;
    if (x1 <= x0 || y1 <= y0)
        return false;
    /* Clamp to int32 range; coordinates are pixel bounds so this is safe. */
    if (out != NULL) {
        out->x = (int32_t)x0;
        out->y = (int32_t)y0;
        out->w = (int32_t)(x1 - x0);
        out->h = (int32_t)(y1 - y0);
    }
    return true;
}

void desk_rect_union(const desk_rect_t* a, const desk_rect_t* b, desk_rect_t* out) {
    desk_rect_t r;
    if (out == NULL)
        return;
    if (desk_rect_is_empty(a)) {
        if (desk_rect_is_empty(b)) {
            out->x = out->y = out->w = out->h = 0;
            return;
        }
        *out = *b;
        return;
    }
    if (desk_rect_is_empty(b)) {
        *out = *a;
        return;
    }
    {
        int64_t x0 = (a->x < b->x) ? a->x : b->x;
        int64_t y0 = (a->y < b->y) ? a->y : b->y;
        int64_t ax1 = (int64_t)a->x + a->w, bx1 = (int64_t)b->x + b->w;
        int64_t ay1 = (int64_t)a->y + a->h, by1 = (int64_t)b->y + b->h;
        int64_t x1 = (ax1 > bx1) ? ax1 : bx1;
        int64_t y1 = (ay1 > by1) ? ay1 : by1;
        r.x = (int32_t)x0;
        r.y = (int32_t)y0;
        r.w = (int32_t)(x1 - x0);
        r.h = (int32_t)(y1 - y0);
    }
    *out = r;
}

/* ---- integer sqrt (floor) ------------------------------------------------- */

static uint64_t isqrt_u64(uint64_t v) {
    uint64_t x = v;
    uint64_t y;
    if (v == 0)
        return 0;
    /* Initial guess: power-of-two upper bound. */
    x = 1;
    while (x < (1uLL << 32) && x * x < v)
        x <<= 1;
    if (x > (1uLL << 32))
        x = (1uLL << 32);
    /* Newton iteration */
    do {
        y = (x + v / x) >> 1;
        if (y >= x)
            break;
        x = y;
    } while (1);
    while (x * x > v)
        x--;
    while ((x + 1) * (x + 1) <= v)
        x++;
    return x;
}

/* ---- shape parameter resolution ------------------------------------------ */

static int32_t clampi32(int32_t v, int32_t lo, int32_t hi) {
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return v;
}

static void shape_round_params(const desk_shape_t* s, int32_t w, int32_t h,
        int32_t* cx, int32_t* cy, int32_t* r) {
    int32_t m = (w < h) ? w : h;
    *cx = (s->center_x < 0) ? (w / 2) : s->center_x;
    *cy = (s->center_y < 0) ? (h / 2) : s->center_y;
    if (s->radius > 0)
        *r = s->radius;
    else
        *r = m / 2;
}

/* Clamped corner radii for ROUNDED_RECT, order tl, tr, br, bl. */
static void shape_corner_radii(const desk_shape_t* s, int32_t w, int32_t h, int32_t rad[4]) {
    int32_t m = ((w < h) ? w : h) / 2;
    int32_t base = s->radius;
    int i;
    if (base < 0)
        base = 0;
    if (base > m)
        base = m;
    for (i = 0; i < 4; i++) {
        int32_t v = s->corner[i];
        if (v < 0)
            v = base;
        rad[i] = clampi32(v, 0, m);
    }
}

/* Doubled-coordinate squared distance from pixel (x, y) to (qx, qy):
 * returns (2*(x-qx)+1)^2 + (2*(y-qy)+1)^2. */
static int64_t pix_center_dist2(int32_t x, int32_t y, int32_t qx, int32_t qy) {
    int64_t dx = (int64_t)2 * (x - qx) + 1;
    int64_t dy = (int64_t)2 * (y - qy) + 1;
    return dx * dx + dy * dy;
}

/* ---- shape hit test ------------------------------------------------------- */

bool desk_shape_contains(const desk_shape_t* s, int32_t w, int32_t h, int32_t x, int32_t y) {
    if (s == NULL || w <= 0 || h <= 0)
        return false;
    if (x < 0 || y < 0 || x >= w || y >= h)
        return false;

    switch (s->type) {
        case DESK_SHAPE_RECT:
            return true;

        case DESK_SHAPE_ROUND: {
            int32_t cx, cy, r;
            int64_t r2;
            shape_round_params(s, w, h, &cx, &cy, &r);
            if (r <= 0)
                return false;
            r2 = (int64_t)2 * r;
            return pix_center_dist2(x, y, cx, cy) <= r2 * r2;
        }

        case DESK_SHAPE_ROUNDED_RECT: {
            int32_t rad[4];
            int64_t r2;
            shape_corner_radii(s, w, h, rad);
            /* top-left corner region */
            if (rad[0] > 0 && x < rad[0] && y < rad[0]) {
                r2 = (int64_t)2 * rad[0];
                return pix_center_dist2(x, y, rad[0], rad[0]) <= r2 * r2;
            }
            /* top-right: mirror x' = w-1-x turns it into a top-left corner */
            if (rad[1] > 0 && x >= w - rad[1] && y < rad[1]) {
                r2 = (int64_t)2 * rad[1];
                return pix_center_dist2(w - 1 - x, y, rad[1], rad[1]) <= r2 * r2;
            }
            /* bottom-right */
            if (rad[2] > 0 && x >= w - rad[2] && y >= h - rad[2]) {
                r2 = (int64_t)2 * rad[2];
                return pix_center_dist2(w - 1 - x, h - 1 - y, rad[2], rad[2]) <= r2 * r2;
            }
            /* bottom-left */
            if (rad[3] > 0 && x < rad[3] && y >= h - rad[3]) {
                r2 = (int64_t)2 * rad[3];
                return pix_center_dist2(x, h - 1 - y, rad[3], rad[3]) <= r2 * r2;
            }
            return true;
        }

        default:
            /* Unknown shape type: treat as its bounding box (forward-compatible). */
            return true;
    }
}

bool desk_shape_rect_fully_inside(const desk_shape_t* s, int32_t w, int32_t h, const desk_rect_t* r) {
    int32_t x0, y0, x1, y1;
    if (desk_rect_is_empty(r))
        return true;
    if (s == NULL || w <= 0 || h <= 0)
        return false;
    x0 = r->x;
    y0 = r->y;
    x1 = r->x + r->w - 1;
    y1 = r->y + r->h - 1;
    if (x0 < 0 || y0 < 0 || x1 >= w || y1 >= h)
        return false;
    if (s->type == DESK_SHAPE_RECT)
        return true;
    /* Shapes are convex: if the four extreme pixel centres are inside, every
     * pixel centre of the rect is inside. */
    return desk_shape_contains(s, w, h, x0, y0) &&
           desk_shape_contains(s, w, h, x1, y0) &&
           desk_shape_contains(s, w, h, x1, y1) &&
           desk_shape_contains(s, w, h, x0, y1);
}

/* Squared distance from point (px, py) to continuous rect [x, x+w] x [y, y+h]. */
static int64_t point_rect_dist2(int32_t px, int32_t py, const desk_rect_t* r) {
    int64_t dx = 0, dy = 0;
    int64_t x0 = r->x, x1 = (int64_t)r->x + r->w;
    int64_t y0 = r->y, y1 = (int64_t)r->y + r->h;
    if (px < x0)
        dx = x0 - px;
    else if (px > x1)
        dx = px - x1;
    if (py < y0)
        dy = y0 - py;
    else if (py > y1)
        dy = py - y1;
    return dx * dx + dy * dy;
}

bool desk_shape_rect_intersects(const desk_shape_t* s, int32_t w, int32_t h, const desk_rect_t* r) {
    desk_rect_t box, isect;
    if (s == NULL || w <= 0 || h <= 0 || desk_rect_is_empty(r))
        return false;
    box.x = 0; box.y = 0; box.w = w; box.h = h;
    if (!desk_rect_intersect(&box, r, &isect))
        return false;
    if (s->type == DESK_SHAPE_RECT)
        return true;

    if (s->type == DESK_SHAPE_ROUND) {
        int32_t cx, cy, rr;
        int64_t rp1;
        shape_round_params(s, w, h, &cx, &cy, &rr);
        if (rr <= 0)
            return false;
        /* conservative: allow 1 px slack so pixel-centre coverage is never lost */
        rp1 = (int64_t)rr + 1;
        return point_rect_dist2(cx, cy, &isect) <= rp1 * rp1;
    }

    if (s->type == DESK_SHAPE_ROUNDED_RECT) {
        int32_t rad[4];
        int i;
        shape_corner_radii(s, w, h, rad);
        /* Conservative: the only region we can safely reject is a rect that
         * lies entirely inside one corner square and does not reach that
         * corner's quarter-disc (1 px slack for pixel-centre semantics). */
        for (i = 0; i < 4; i++) {
            int32_t rr = rad[i];
            desk_rect_t sq;
            int32_t cx, cy;
            int64_t rp1;
            if (rr <= 0)
                continue;
            if (i == 0) { sq.x = 0; sq.y = 0; }
            else if (i == 1) { sq.x = w - rr; sq.y = 0; }
            else if (i == 2) { sq.x = w - rr; sq.y = h - rr; }
            else { sq.x = 0; sq.y = h - rr; }
            sq.w = rr; sq.h = rr;
            /* isect entirely within this corner square? */
            if (isect.x >= sq.x && isect.y >= sq.y &&
                isect.x + isect.w <= sq.x + sq.w &&
                isect.y + isect.h <= sq.y + sq.h) {
                if (i == 0) { cx = rr; cy = rr; }
                else if (i == 1) { cx = w - rr; cy = rr; }
                else if (i == 2) { cx = w - rr; cy = h - rr; }
                else { cx = rr; cy = h - rr; }
                rp1 = (int64_t)rr + 1;
                return point_rect_dist2(cx, cy, &isect) <= rp1 * rp1;
            }
        }
        return true;
    }

    return true; /* unknown shape: conservative */
}

void desk_shape_safe_rect(const desk_shape_t* s, int32_t w, int32_t h, desk_rect_t* out) {
    desk_rect_t res;
    if (out == NULL)
        return;
    res.x = 0; res.y = 0; res.w = (w > 0) ? w : 0; res.h = (h > 0) ? h : 0;
    if (s == NULL || w <= 0 || h <= 0) {
        *out = res;
        return;
    }

    if (s->type == DESK_SHAPE_ROUND) {
        int32_t cx, cy, r;
        shape_round_params(s, w, h, &cx, &cy, &r);
        if (s->safe_inset[0] < 0) {
            int32_t side = (int32_t)isqrt_u64((uint64_t)2 * (uint64_t)r * (uint64_t)r);
            res.x = cx - side / 2;
            res.y = cy - side / 2;
            res.w = side;
            res.h = side;
        }
    } else if (s->type == DESK_SHAPE_ROUNDED_RECT && s->safe_inset[0] < 0) {
        int32_t rad[4];
        int32_t lx, ty, rx, by;
        shape_corner_radii(s, w, h, rad);
        lx = (rad[0] > rad[3]) ? rad[0] : rad[3];
        rx = (rad[1] > rad[2]) ? rad[1] : rad[2];
        ty = (rad[0] > rad[1]) ? rad[0] : rad[1];
        by = (rad[3] > rad[2]) ? rad[3] : rad[2];
        if (w - lx - rx > 0 && h - ty - by > 0) {
            res.x = lx;
            res.y = ty;
            res.w = w - lx - rx;
            res.h = h - ty - by;
        }
    }

    /* Explicit insets override the auto computation when all four are given. */
    if (s->safe_inset[0] >= 0 && s->safe_inset[1] >= 0 &&
        s->safe_inset[2] >= 0 && s->safe_inset[3] >= 0) {
        res.x = s->safe_inset[0];
        res.y = s->safe_inset[1];
        res.w = w - s->safe_inset[0] - s->safe_inset[2];
        res.h = h - s->safe_inset[1] - s->safe_inset[3];
    }

    /* Clamp to the display box. */
    {
        int32_t x0 = (res.x > 0) ? res.x : 0;
        int32_t y0 = (res.y > 0) ? res.y : 0;
        int32_t x1 = res.x + res.w;
        int32_t y1 = res.y + res.h;
        if (x1 > w) x1 = w;
        if (y1 > h) y1 = h;
        out->x = x0;
        out->y = y0;
        out->w = (x1 > x0) ? (x1 - x0) : 0;
        out->h = (y1 > y0) ? (y1 - y0) : 0;
    }
}

int32_t desk_shape_damage_clip(const desk_shape_t* s, int32_t w, int32_t h,
        const desk_rect_t* in, int32_t in_count, desk_rect_t* out, int32_t max_out) {
    desk_rect_t box;
    int32_t i, n = 0;
    if (s == NULL || w <= 0 || h <= 0 || in == NULL || out == NULL || max_out <= 0)
        return 0;
    box.x = 0; box.y = 0; box.w = w; box.h = h;
    for (i = 0; i < in_count; i++) {
        desk_rect_t r;
        if (!desk_rect_intersect(&in[i], &box, &r))
            continue;
        if (s->type != DESK_SHAPE_RECT && !desk_shape_rect_intersects(s, w, h, &r))
            continue;
        if (n < max_out) {
            out[n++] = r;
        } else {
            /* overflow: merge into the last output slot so no damage is lost */
            desk_rect_t merged;
            desk_rect_union(&out[max_out - 1], &r, &merged);
            out[max_out - 1] = merged;
        }
    }
    return n;
}
