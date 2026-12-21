/* desk_cursor — Anti-aliased macOS-style SDF vector cursor renderer for deskd.
 *
 * Each DESK_CURSOR_* shape is baked once on first use into a 36x36 premultiplied
 * ARGB sprite using analytic signed-distance geometry (dark core + crisp white
 * outer rim + soft diffused drop shadow). Per-frame drawing is then a tiny
 * clipped alpha-blend blit with zero runtime SDF overhead. */
#include "desk_cursor.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <desk/window.h>

#define CUR_SIZE 36

typedef enum {
    SPR_ARROW = 0,
    SPR_TEXT,
    SPR_HAND,
    SPR_CROSS,
    SPR_MOVE,
    SPR_WAIT,
    SPR_NOT_ALLOWED,
    SPR_RESIZE_H,
    SPR_RESIZE_V,
    SPR_RESIZE_D1,
    SPR_RESIZE_D2,
    SPR_COUNT
} cur_slot_t;

typedef struct {
    bool ready;
    int32_t hx;
    int32_t hy;
    /* Premultiplied ARGB8888: (a<<24)|(pr<<16)|(pg<<8)|pb */
    uint32_t px[CUR_SIZE * CUR_SIZE];
} cur_sprite_t;

static cur_sprite_t g_sprites[SPR_COUNT];

/* ---- SDF primitives ------------------------------------------------------ */

static inline float f_min(float a, float b) { return a < b ? a : b; }
static inline float f_max(float a, float b) { return a > b ? a : b; }
static inline float f_clamp(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
static inline float f_abs(float v) { return v < 0.0f ? -v : v; }

static float sd_segment(float px, float py, float ax, float ay, float bx, float by) {
    float pax = px - ax, pay = py - ay;
    float bax = bx - ax, bay = by - ay;
    float denom = bax * bax + bay * bay;
    float h = denom > 1e-6f ? f_clamp((pax * bax + pay * bay) / denom, 0.0f, 1.0f) : 0.0f;
    float dx = pax - bax * h;
    float dy = pay - bay * h;
    return sqrtf(dx * dx + dy * dy);
}

static float sd_circle(float px, float py, float cx, float cy, float r) {
    float dx = px - cx, dy = py - cy;
    return sqrtf(dx * dx + dy * dy) - r;
}

/* Exact signed distance to a simple closed polygon (negative inside). */
static float sd_polygon(float px, float py, const float (*v)[2], int n) {
    float d2 = 1e9f;
    bool inside = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        float vx = v[i][0], vy = v[i][1];
        float ux = v[j][0], uy = v[j][1];
        float ex = ux - vx, ey = uy - vy;
        float wx = px - vx, wy = py - vy;
        float denom = ex * ex + ey * ey;
        float t = denom > 1e-6f ? f_clamp((wx * ex + wy * ey) / denom, 0.0f, 1.0f) : 0.0f;
        float bx = wx - ex * t, by = wy - ey * t;
        float seg2 = bx * bx + by * by;
        if (seg2 < d2) d2 = seg2;

        bool cond = ((vy > py) != (uy > py)) &&
                (px < (ux - vx) * (py - vy) / (uy - vy + 1e-9f) + vx);
        if (cond) inside = !inside;
    }
    float d = sqrtf(d2);
    return inside ? -d : d;
}

/* ---- macOS cursor SDF definitions ---------------------------------------- */

/* Classic macOS pointer arrow with tip at (0, 0), ~22px tall. */
static float sdf_arrow(float x, float y) {
    static const float pts[][2] = {
        {  0.0f,  0.0f },
        {  0.0f, 19.6f },
        {  4.7f, 15.2f },
        {  8.0f, 22.0f },
        { 10.9f, 20.6f },
        {  7.6f, 13.8f },
        { 14.0f, 13.6f },
    };
    return sd_polygon(x, y, pts, 7);
}

/* macOS I-Beam text cursor centered at (0, 0). */
static float sdf_text(float x, float y) {
    float stem = sd_segment(x, y, 0.0f, -8.2f, 0.0f, 8.2f) - 0.72f;
    float top_l = sd_segment(x, y, -3.5f, -9.0f, -0.3f, -8.0f) - 0.68f;
    float top_r = sd_segment(x, y,  3.5f, -9.0f,  0.3f, -8.0f) - 0.68f;
    float bot_l = sd_segment(x, y, -3.5f,  9.0f, -0.3f,  8.0f) - 0.68f;
    float bot_r = sd_segment(x, y,  3.5f,  9.0f,  0.3f,  8.0f) - 0.68f;
    float d = f_min(stem, f_min(f_min(top_l, top_r), f_min(bot_l, bot_r)));
    return d;
}

/* macOS pointing hand cursor with index fingertip at (0, 0). */
static float sdf_hand(float x, float y) {
    /* Index finger */
    float f1 = sd_segment(x, y, 0.0f, 0.6f, 0.0f, 10.5f) - 1.9f;
    /* Middle, ring, pinky fingers */
    float f2 = sd_segment(x, y, 3.2f, 5.4f, 3.2f, 10.6f) - 1.65f;
    float f3 = sd_segment(x, y, 6.2f, 6.2f, 6.2f, 11.2f) - 1.55f;
    float f4 = sd_segment(x, y, 9.0f, 7.6f, 8.8f, 12.2f) - 1.45f;
    /* Thumb */
    float th = sd_segment(x, y, -4.6f, 8.8f, -1.6f, 13.8f) - 1.65f;
    /* Palm & wrist */
    float palm = sd_circle(x, y, 3.4f, 12.4f, 5.9f);
    float wrist = sd_segment(x, y, 0.6f, 16.5f, 6.0f, 16.5f) - 2.6f;
    float d = f_min(f1, f_min(f2, f_min(f3, f4)));
    d = f_min(d, f_min(th, f_min(palm, wrist)));
    return d;
}

/* Crosshair centered at (0, 0). */
static float sdf_cross(float x, float y) {
    float h = sd_segment(x, y, -9.0f, 0.0f, 9.0f, 0.0f) - 0.78f;
    float v = sd_segment(x, y, 0.0f, -9.0f, 0.0f, 9.0f) - 0.78f;
    return f_min(h, v);
}

/* Double-headed arrow along X axis centered at (0, 0). */
static float sdf_double_arrow_x(float x, float y, float half_len) {
    float shaft = sd_segment(x, y, -half_len + 3.2f, 0.0f, half_len - 3.2f, 0.0f) - 0.95f;
    static const float head_l[3][2] = {
        { -9.8f,  0.0f }, { -5.0f, -4.2f }, { -5.0f,  4.2f }
    };
    static const float head_r[3][2] = {
        {  9.8f,  0.0f }, {  5.0f, -4.2f }, {  5.0f,  4.2f }
    };
    float dl = sd_polygon(x, y, head_l, 3);
    float dr = sd_polygon(x, y, head_r, 3);
    return f_min(shaft, f_min(dl, dr));
}

static float sdf_resize_h(float x, float y) { return sdf_double_arrow_x(x, y, 9.8f); }
static float sdf_resize_v(float x, float y) { return sdf_double_arrow_x(y, x, 9.8f); }

static float sdf_resize_d1(float x, float y) {
    const float s = 0.70710678f;
    return sdf_double_arrow_x((x + y) * s, (-x + y) * s, 9.8f);
}

static float sdf_resize_d2(float x, float y) {
    const float s = 0.70710678f;
    return sdf_double_arrow_x((x - y) * s, (x + y) * s, 9.8f);
}

static float sdf_move(float x, float y) {
    return f_min(sdf_resize_h(x, y), sdf_resize_v(x, y));
}

static float sdf_not_allowed(float x, float y) {
    float ring = f_abs(sd_circle(x, y, 0.0f, 0.0f, 7.6f)) - 1.25f;
    float slash = sd_segment(x, y, -5.2f, -5.2f, 5.2f, 5.2f) - 1.15f;
    return f_min(ring, slash);
}

static float sdf_wait(float x, float y) {
    float ring = f_abs(sd_circle(x, y, 0.0f, 0.0f, 7.4f)) - 1.35f;
    float dot = sd_circle(x, y, 0.0f, 0.0f, 2.2f);
    return f_min(ring, dot);
}

/* ---- sprite baking ------------------------------------------------------- */

typedef float (*sdf_fn_t)(float x, float y);

/* Composites macOS cursor appearance from SDF:
 * - dark_fill == true:  obsidian black core + pure white 1.45px border (arrow, resize, I-beam)
 * - dark_fill == false: pure white core + obsidian black 1.25px border (pointing hand)
 * Both carry a smooth diffused macOS drop shadow offset (+0.6, +1.8). */
static void bake_sprite(cur_sprite_t* s, int32_t hx, int32_t hy,
        sdf_fn_t fn, bool dark_fill, float border_w) {
    s->hx = hx;
    s->hy = hy;

    for (int py = 0; py < CUR_SIZE; py++) {
        for (int px = 0; px < CUR_SIZE; px++) {
            float x = (float)(px - hx) + 0.5f;
            float y = (float)(py - hy) + 0.5f;

            float d = fn(x, y);
            float d_sh = fn(x - 0.6f, y - 1.9f);

            /* Outer drop shadow (soft smoothstep falloff outside the rim) */
            float sh_d = d_sh - border_w;
            float sh_a = 0.0f;
            if (sh_d < 3.6f) {
                float t = f_clamp((3.6f - sh_d) / 4.2f, 0.0f, 1.0f);
                sh_a = t * t * (3.0f - 2.0f * t) * 0.34f;
            }

            /* Outer border coverage (d <= border_w) and inner fill coverage (d <= 0) */
            float rim_a = f_clamp(0.5f - (d - border_w), 0.0f, 1.0f);
            float core_a = f_clamp(0.5f - d, 0.0f, 1.0f);

            float fill_v = dark_fill ? 0.055f : 0.995f; /* #0E1014 vs #FEFEFE */
            float rim_v  = dark_fill ? 1.000f : 0.080f;

            /* Composite shadow -> rim -> core in premultiplied float space */
            float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = sh_a;

            if (rim_a > 0.0f) {
                float inv = 1.0f - rim_a;
                pr = rim_v * rim_a + pr * inv;
                pg = rim_v * rim_a + pg * inv;
                pb = rim_v * rim_a + pb * inv;
                pa = rim_a + pa * inv;
            }
            if (core_a > 0.0f) {
                float inv = 1.0f - core_a;
                pr = fill_v * core_a + pr * inv;
                pg = fill_v * core_a + pg * inv;
                pb = fill_v * core_a + pb * inv;
                pa = core_a + pa * inv;
            }

            uint32_t a8 = (uint32_t)(f_clamp(pa, 0.0f, 1.0f) * 255.0f + 0.5f);
            if (a8 == 0u) {
                s->px[py * CUR_SIZE + px] = 0u;
                continue;
            }
            uint32_t r8 = (uint32_t)(f_clamp(pr, 0.0f, 1.0f) * 255.0f + 0.5f);
            uint32_t g8 = (uint32_t)(f_clamp(pg, 0.0f, 1.0f) * 255.0f + 0.5f);
            uint32_t b8 = (uint32_t)(f_clamp(pb, 0.0f, 1.0f) * 255.0f + 0.5f);
            if (r8 > a8) r8 = a8;
            if (g8 > a8) g8 = a8;
            if (b8 > a8) b8 = a8;
            s->px[py * CUR_SIZE + px] = (a8 << 24) | (r8 << 16) | (g8 << 8) | b8;
        }
    }
    s->ready = true;
}

static const cur_sprite_t* get_sprite(uint32_t cursor_id) {
    cur_slot_t slot = SPR_ARROW;
    switch (cursor_id) {
    case DESK_CURSOR_TEXT:        slot = SPR_TEXT; break;
    case DESK_CURSOR_POINTER:
    case DESK_CURSOR_HAND:        slot = SPR_HAND; break;
    case DESK_CURSOR_CROSSHAIR:   slot = SPR_CROSS; break;
    case DESK_CURSOR_MOVE:        slot = SPR_MOVE; break;
    case DESK_CURSOR_WAIT:        slot = SPR_WAIT; break;
    case DESK_CURSOR_NOT_ALLOWED: slot = SPR_NOT_ALLOWED; break;
    case DESK_CURSOR_RESIZE_H:    slot = SPR_RESIZE_H; break;
    case DESK_CURSOR_RESIZE_V:    slot = SPR_RESIZE_V; break;
    case DESK_CURSOR_RESIZE_D1:   slot = SPR_RESIZE_D1; break;
    case DESK_CURSOR_RESIZE_D2:   slot = SPR_RESIZE_D2; break;
    case DESK_CURSOR_DEFAULT:
    default:                      slot = SPR_ARROW; break;
    }

    cur_sprite_t* s = &g_sprites[slot];
    if (!s->ready) {
        switch (slot) {
        case SPR_ARROW:       bake_sprite(s,  6,  5, sdf_arrow,       true,  1.45f); break;
        case SPR_TEXT:        bake_sprite(s, 18, 18, sdf_text,        true,  1.25f); break;
        case SPR_HAND:        bake_sprite(s, 14,  6, sdf_hand,        false, 1.25f); break;
        case SPR_CROSS:       bake_sprite(s, 18, 18, sdf_cross,       true,  1.15f); break;
        case SPR_MOVE:        bake_sprite(s, 18, 18, sdf_move,        true,  1.15f); break;
        case SPR_WAIT:        bake_sprite(s, 18, 18, sdf_wait,        true,  1.25f); break;
        case SPR_NOT_ALLOWED: bake_sprite(s, 18, 18, sdf_not_allowed, true,  1.25f); break;
        case SPR_RESIZE_H:    bake_sprite(s, 18, 18, sdf_resize_h,    true,  1.20f); break;
        case SPR_RESIZE_V:    bake_sprite(s, 18, 18, sdf_resize_v,    true,  1.20f); break;
        case SPR_RESIZE_D1:   bake_sprite(s, 18, 18, sdf_resize_d1,   true,  1.20f); break;
        case SPR_RESIZE_D2:   bake_sprite(s, 18, 18, sdf_resize_d2,   true,  1.20f); break;
        default:              bake_sprite(s,  6,  5, sdf_arrow,       true,  1.45f); break;
        }
    }
    return s;
}

/* ---- clipped premultiplied blit ------------------------------------------ */

void desk_cursor_draw(uint32_t* fb_px, int32_t stride_px,
        int32_t clip_x0, int32_t clip_y0, int32_t clip_x1, int32_t clip_y1,
        uint32_t cursor_id, int32_t ptr_x, int32_t ptr_y) {
    if (fb_px == NULL || cursor_id == DESK_CURSOR_HIDDEN)
        return;

    const cur_sprite_t* s = get_sprite(cursor_id);
    int32_t ox = ptr_x - s->hx;
    int32_t oy = ptr_y - s->hy;

    int32_t x0 = ox < clip_x0 ? clip_x0 : ox;
    int32_t y0 = oy < clip_y0 ? clip_y0 : oy;
    int32_t x1 = ox + CUR_SIZE > clip_x1 ? clip_x1 : ox + CUR_SIZE;
    int32_t y1 = oy + CUR_SIZE > clip_y1 ? clip_y1 : oy + CUR_SIZE;
    if (x0 >= x1 || y0 >= y1)
        return;

    for (int32_t y = y0; y < y1; y++) {
        const uint32_t* srow = s->px + (uint32_t)(y - oy) * CUR_SIZE;
        uint32_t* drow = fb_px + (uint32_t)y * (uint32_t)stride_px;
        for (int32_t x = x0; x < x1; x++) {
            uint32_t src = srow[x - ox];
            uint32_t sa = src >> 24;
            if (sa == 0u)
                continue;
            if (sa == 255u) {
                drow[x] = src;
                continue;
            }
            uint32_t inv = 255u - sa;
            uint32_t dst = drow[x];
            uint32_t dr = (dst >> 16) & 0xFFu;
            uint32_t dg = (dst >> 8) & 0xFFu;
            uint32_t db = dst & 0xFFu;
            uint32_t sr = (src >> 16) & 0xFFu;
            uint32_t sg = (src >> 8) & 0xFFu;
            uint32_t sb = src & 0xFFu;
            uint32_t rr = sr + ((dr * inv + 127u) / 255u);
            uint32_t gg = sg + ((dg * inv + 127u) / 255u);
            uint32_t bb = sb + ((db * inv + 127u) / 255u);
            if (rr > 255u) rr = 255u;
            if (gg > 255u) gg = 255u;
            if (bb > 255u) bb = 255u;
            drow[x] = 0xFF000000u | (rr << 16) | (gg << 8) | bb;
        }
    }
}
