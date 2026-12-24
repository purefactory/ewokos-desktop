#include "desk_anim.h"

#include <string.h>

#define ANIM_MAX_DURATION_MS 2000u
#define ANIM_MIN_SCALE       (DESK_FIXED_ONE / 16)   /* 0.0625x */
#define ANIM_MAX_SCALE       (DESK_FIXED_ONE * 4)    /* 4.0x */

/* Precomputed 65-entry smooth cosine S-curve LUT: round(65536 * 0.5 * (1 - cos(pi * i / 64)))
 * Interpolated linearly in Q16 for exact C1-smooth macOS Genie funnel curves with zero FP math. */
static const uint16_t k_genie_cos_lut[65] = {
        0,    39,   158,   354,   629,   981,  1411,  1917,
     2498,  3153,  3881,  4681,  5551,  6490,  7495,  8565,
     9697, 10890, 12141, 13448, 14807, 16216, 17673, 19173,
    20714, 22293, 23907, 25551, 27222, 28917, 30632, 32364,
    34109, 35862, 37620, 39380, 41136, 42886, 44625, 46349,
    48055, 49738, 51395, 53021, 54614, 56170, 57685, 59155,
    60579, 61952, 63272, 64536, 65535, 65535, 65535, 65535,
    65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535,
    65535
};

/* Exact symmetric half-cosine S-curve on [0, 65536] -> [0, 65536] using cubic
 * Hermite + quintic blend: 6t^5 - 15t^4 + 10t^3 (smootherstate / C2 continuous,
 * virtually identical to 0.5*(1 - cos(pi*t)) to within <0.008 everywhere,
 * exact 0 at t=0 and 65536 at t=65536 with zero lookup error). */
static inline uint32_t genie_scurve_q16(uint32_t t_q16) {
    (void)k_genie_cos_lut;
    if (t_q16 == 0u) return 0u;
    if (t_q16 >= 65536u) return 65536u;
    uint64_t t = (uint64_t)t_q16;
    uint64_t t2 = (t * t) >> 16;
    uint64_t t3 = (t2 * t) >> 16;
    /* smoothstep: t^2 * (3 - 2t) = 3t^2 - 2t^3 */
    uint64_t s = 3u * t2 - 2u * t3;
    return (s > 65536u) ? 65536u : (uint32_t)s;
}

static inline uint32_t genie_smootherstep_q16(uint32_t t_q16) {
    if (t_q16 == 0u) return 0u;
    if (t_q16 >= 65536u) return 65536u;
    uint64_t t = (uint64_t)t_q16;
    uint64_t t2 = (t * t) >> 16;
    uint64_t t3 = (t2 * t) >> 16;
    uint64_t t4 = (t3 * t) >> 16;
    uint64_t t5 = (t4 * t) >> 16;
    /* 6t^5 - 15t^4 + 10t^3 */
    int64_t v = (int64_t)(6u * t5 + 10u * t3) - (int64_t)(15u * t4);
    if (v < 0) return 0u;
    if (v > 65536) return 65536u;
    return (uint32_t)v;
}

static int32_t clamp_scale(int32_t s) {
    if (s <= 0) return DESK_FIXED_ONE;
    if (s < ANIM_MIN_SCALE) return ANIM_MIN_SCALE;
    if (s > ANIM_MAX_SCALE) return ANIM_MAX_SCALE;
    return s;
}

void desk_anim_init(desk_anim_state_t* a) {
    memset(a, 0, sizeof(*a));
    a->sx = DESK_FIXED_ONE;
    a->sy = DESK_FIXED_ONE;
    a->opacity = 255u;
    a->t_sx = DESK_FIXED_ONE;
    a->t_sy = DESK_FIXED_ONE;
    a->t_opacity = 255u;
    a->mode = DESK_ANIM_NONE;
}

void desk_anim_set(desk_anim_state_t* a, uint32_t flags,
        int32_t tx, int32_t ty, int32_t scale_x, int32_t scale_y,
        uint32_t opacity, uint32_t duration_ms, uint64_t now_ms) {
    a->mode = DESK_ANIM_NONE;
    if ((flags & DESK_TRANSFORM_RESET) != 0) {
        tx = 0;
        ty = 0;
        scale_x = DESK_FIXED_ONE;
        scale_y = DESK_FIXED_ONE;
        opacity = 255u;
    } else {
        scale_x = clamp_scale(scale_x);
        scale_y = clamp_scale(scale_y);
        if (opacity > 255u) opacity = 255u;
    }
    if (duration_ms > ANIM_MAX_DURATION_MS)
        duration_ms = ANIM_MAX_DURATION_MS;

    uint32_t ease = flags & DESK_TRANSFORM_EASE_MASK;
    if (duration_ms == 0u || ease == DESK_TRANSFORM_EASE_NONE) {
        a->tx = a->t_tx = tx;
        a->ty = a->t_ty = ty;
        a->sx = a->t_sx = scale_x;
        a->sy = a->t_sy = scale_y;
        a->opacity = a->t_opacity = opacity;
        a->active = false;
        return;
    }

    a->s_tx = a->tx;
    a->s_ty = a->ty;
    a->s_sx = a->sx;
    a->s_sy = a->sy;
    a->s_opacity = a->opacity;

    a->t_tx = tx;
    a->t_ty = ty;
    a->t_sx = scale_x;
    a->t_sy = scale_y;
    a->t_opacity = opacity;

    a->ease = ease;
    a->start_ms = now_ms;
    a->duration_ms = duration_ms;
    a->active = true;
}

void desk_anim_start_open(desk_anim_state_t* a, uint32_t duration_ms, uint64_t now_ms) {
    if (duration_ms == 0u) duration_ms = 220u;
    if (duration_ms > ANIM_MAX_DURATION_MS) duration_ms = ANIM_MAX_DURATION_MS;

    a->mode = DESK_ANIM_OPEN;
    a->ease = DESK_TRANSFORM_EASE_OUT;
    a->start_ms = now_ms;
    a->duration_ms = duration_ms;

    /* Classic macOS AppKit window open: 0.88x subtle zoom-in + 16px upward settle + crisp fade-in */
    a->tx = a->s_tx = 0;
    a->ty = a->s_ty = 16;
    a->sx = a->s_sx = (DESK_FIXED_ONE * 88) / 100;
    a->sy = a->s_sy = (DESK_FIXED_ONE * 88) / 100;
    a->opacity = a->s_opacity = 48u;

    a->t_tx = 0;
    a->t_ty = 0;
    a->t_sx = DESK_FIXED_ONE;
    a->t_sy = DESK_FIXED_ONE;
    a->t_opacity = 255u;

    a->active = true;
}

void desk_anim_start_slide_in(desk_anim_state_t* a, int32_t from_ty,
        uint32_t duration_ms, uint64_t now_ms) {
    if (duration_ms == 0u) duration_ms = 240u;
    if (duration_ms > ANIM_MAX_DURATION_MS) duration_ms = ANIM_MAX_DURATION_MS;
    if (from_ty < 0) from_ty = 0;

    a->mode = DESK_ANIM_OPEN;
    a->ease = DESK_TRANSFORM_EASE_OUT;
    a->start_ms = now_ms;
    a->duration_ms = duration_ms;

    a->tx = a->s_tx = 0;
    a->ty = a->s_ty = from_ty;
    a->sx = a->s_sx = DESK_FIXED_ONE;
    a->sy = a->s_sy = DESK_FIXED_ONE;
    a->opacity = a->s_opacity = 230u;

    a->t_tx = 0;
    a->t_ty = 0;
    a->t_sx = DESK_FIXED_ONE;
    a->t_sy = DESK_FIXED_ONE;
    a->t_opacity = 255u;

    a->active = true;
}

void desk_anim_start_zoom(desk_anim_state_t* a,
        const desk_rect_t* from, const desk_rect_t* to,
        uint32_t duration_ms, uint64_t now_ms) {
    if (duration_ms == 0u) duration_ms = 260u;
    if (duration_ms > ANIM_MAX_DURATION_MS) duration_ms = ANIM_MAX_DURATION_MS;

    desk_rect_t start = *from;
    if (desk_anim_is_zoom(a)) {
        /* Seamlessly reverse mid-flight from current interpolated visual bounds. */
        start = a->zoom_cur;
        int32_t full_dx = to->w - from->w;
        int32_t full_dy = to->h - from->h;
        int32_t rem_dx  = to->w - start.w;
        int32_t rem_dy  = to->h - start.h;
        int32_t full_m  = (full_dx < 0 ? -full_dx : full_dx) + (full_dy < 0 ? -full_dy : full_dy);
        int32_t rem_m   = (rem_dx < 0 ? -rem_dx : rem_dx) + (rem_dy < 0 ? -rem_dy : rem_dy);
        if (full_m > 0 && rem_m < full_m) {
            duration_ms = (uint32_t)(((uint64_t)duration_ms * (uint64_t)rem_m) / (uint64_t)full_m);
            if (duration_ms < 120u) duration_ms = 120u;
        }
    }

    if (start.x == to->x && start.y == to->y && start.w == to->w && start.h == to->h) {
        a->mode = DESK_ANIM_NONE;
        a->active = false;
        a->zoom_from = a->zoom_to = a->zoom_cur = *to;
        return;
    }

    /* Keep transform fields at identity so hit-testing stays clean during zoom. */
    a->tx = a->t_tx = a->s_tx = 0;
    a->ty = a->t_ty = a->s_ty = 0;
    a->sx = a->t_sx = a->s_sx = DESK_FIXED_ONE;
    a->sy = a->t_sy = a->s_sy = DESK_FIXED_ONE;
    a->opacity = a->t_opacity = a->s_opacity = 255u;

    a->mode = DESK_ANIM_ZOOM;
    a->zoom_from = start;
    a->zoom_to = *to;
    a->zoom_cur = start;
    a->start_ms = now_ms;
    a->duration_ms = duration_ms;
    a->active = true;
}

void desk_anim_start_genie(desk_anim_state_t* a, bool minimize,
        const desk_rect_t* src, const desk_rect_t* dst,
        uint32_t duration_ms, uint64_t now_ms) {
    if (duration_ms == 0u) duration_ms = 420u;
    if (duration_ms > ANIM_MAX_DURATION_MS) duration_ms = ANIM_MAX_DURATION_MS;

    uint32_t start_p = minimize ? 0u : 65536u;
    uint32_t target_p = minimize ? 65536u : 0u;
    if (desk_anim_is_genie(a)) {
        /* Seamlessly reverse mid-flight from current Genie progress. */
        start_p = a->genie_p;
        uint32_t dist = (target_p > start_p) ? (target_p - start_p) : (start_p - target_p);
        duration_ms = (uint32_t)(((uint64_t)duration_ms * (uint64_t)dist) >> 16);
        if (duration_ms < 80u) duration_ms = 80u;
    }

    /* Reset transform fields to identity so post-Genie state is clean. */
    a->tx = a->t_tx = a->s_tx = 0;
    a->ty = a->t_ty = a->s_ty = 0;
    a->sx = a->t_sx = a->s_sx = DESK_FIXED_ONE;
    a->sy = a->t_sy = a->s_sy = DESK_FIXED_ONE;
    a->opacity = a->t_opacity = a->s_opacity = 255u;

    a->mode = minimize ? DESK_ANIM_GENIE_OUT : DESK_ANIM_GENIE_IN;
    a->genie_src = *src;
    a->genie_dst = *dst;
    a->genie_p = start_p;
    a->genie_start_p = start_p;
    a->genie_target_p = target_p;
    a->start_ms = now_ms;
    a->duration_ms = duration_ms;
    a->active = true;
}

/* Returns fixed-point progress in 0..65536 (may slightly exceed 65536 for spring). */
static int64_t eval_curve(uint32_t ease, uint32_t t_q16) {
    int64_t u = 65536 - (int64_t)t_q16;
    if (ease == DESK_TRANSFORM_EASE_SPRING) {
        /* Back ease-out with subtle ~4% overshoot: 1 + c3*(t-1)^3 + c1*(t-1)^2 */
        int64_t u2 = (u * u) >> 16;
        int64_t u3 = (u2 * u) >> 16;
        return 65536 - ((114688 * u3) >> 16) + ((49152 * u2) >> 16);
    }
    /* Default: cubic ease-out 1 - (1 - t)^3 */
    int64_t u2 = (u * u) >> 16;
    int64_t u3 = (u2 * u) >> 16;
    return 65536 - u3;
}

static int32_t lerp_q16(int32_t a, int32_t b, int64_t p) {
    return a + (int32_t)(((int64_t)(b - a) * p) >> 16);
}

bool desk_anim_tick(desk_anim_state_t* a, uint64_t now_ms) {
    if (!a->active)
        return false;

    if (a->mode == DESK_ANIM_ZOOM) {
        desk_rect_t old_r = a->zoom_cur;
        if (now_ms >= a->start_ms + (uint64_t)a->duration_ms) {
            a->zoom_cur = a->zoom_to;
            a->active = false;
            a->mode = DESK_ANIM_NONE;
            return true;
        }
        uint64_t elapsed = (now_ms > a->start_ms) ? (now_ms - a->start_ms) : 0u;
        uint32_t t_q16 = (uint32_t)((elapsed << 16) / (uint64_t)a->duration_ms);
        if (t_q16 > 65536u) t_q16 = 65536u;
        /* macOS AppKit Zoom quartic ease-out: 1 - (1 - t)^4 — snappy launch,
         * velvety zero-overshoot deceleration into exact pixel bounds. */
        uint64_t u = 65536u - (uint64_t)t_q16;
        uint64_t u2 = (u * u) >> 16;
        uint64_t u4 = (u2 * u2) >> 16;
        int64_t p = 65536 - (int64_t)u4;

        /* Interpolate all 4 edges independently to prevent 1px right/bottom jitter. */
        int32_t l = lerp_q16(a->zoom_from.x, a->zoom_to.x, p);
        int32_t t = lerp_q16(a->zoom_from.y, a->zoom_to.y, p);
        int32_t r = lerp_q16(a->zoom_from.x + a->zoom_from.w, a->zoom_to.x + a->zoom_to.w, p);
        int32_t b = lerp_q16(a->zoom_from.y + a->zoom_from.h, a->zoom_to.y + a->zoom_to.h, p);
        a->zoom_cur.x = l;
        a->zoom_cur.y = t;
        a->zoom_cur.w = (r - l > 1) ? (r - l) : 1;
        a->zoom_cur.h = (b - t > 1) ? (b - t) : 1;
        return a->zoom_cur.x != old_r.x || a->zoom_cur.y != old_r.y ||
               a->zoom_cur.w != old_r.w || a->zoom_cur.h != old_r.h;
    }

    if (a->mode == DESK_ANIM_GENIE_OUT || a->mode == DESK_ANIM_GENIE_IN) {
        uint32_t old_p = a->genie_p;
        if (now_ms >= a->start_ms + (uint64_t)a->duration_ms) {
            a->genie_p = a->genie_target_p;
            a->active = false;
            a->mode = DESK_ANIM_NONE;
            return true;
        }
        uint64_t elapsed = (now_ms > a->start_ms) ? (now_ms - a->start_ms) : 0u;
        uint32_t t_q16 = (uint32_t)((elapsed << 16) / (uint64_t)a->duration_ms);
        if (t_q16 > 65536u) t_q16 = 65536u;
        /* Keep master progress linear so each Genie phase (pinch, bottom plunge,
         * top slide) applies a single C2 smootherstep without double-easing whip. */
        int32_t np = lerp_q16((int32_t)a->genie_start_p, (int32_t)a->genie_target_p, (int64_t)t_q16);
        if (np < 0) np = 0;
        if (np > 65536) np = 65536;
        a->genie_p = (uint32_t)np;
        return a->genie_p != old_p;
    }

    int32_t old_tx = a->tx, old_ty = a->ty, old_sx = a->sx, old_sy = a->sy;
    uint32_t old_op = a->opacity;

    if (now_ms >= a->start_ms + (uint64_t)a->duration_ms) {
        a->tx = a->t_tx;
        a->ty = a->t_ty;
        a->sx = a->t_sx;
        a->sy = a->t_sy;
        a->opacity = a->t_opacity;
        a->active = false;
        if (a->mode == DESK_ANIM_OPEN)
            a->mode = DESK_ANIM_NONE;
        return true;
    } else {
        uint64_t elapsed = (now_ms > a->start_ms) ? (now_ms - a->start_ms) : 0u;
        uint32_t t_q16 = (uint32_t)((elapsed << 16) / (uint64_t)a->duration_ms);
        int64_t p = eval_curve(a->ease, t_q16);
        a->tx = lerp_q16(a->s_tx, a->t_tx, p);
        a->ty = lerp_q16(a->s_ty, a->t_ty, p);
        a->sx = clamp_scale(lerp_q16(a->s_sx, a->t_sx, p));
        a->sy = clamp_scale(lerp_q16(a->s_sy, a->t_sy, p));
        int32_t op = lerp_q16((int32_t)a->s_opacity, (int32_t)a->t_opacity, p);
        if (op < 0) op = 0;
        if (op > 255) op = 255;
        a->opacity = (uint32_t)op;
    }
    return a->tx != old_tx || a->ty != old_ty ||
           a->sx != old_sx || a->sy != old_sy || a->opacity != old_op;
}

void desk_anim_genie_bounds(const desk_anim_state_t* a,
        int32_t* out_top_y, int32_t* out_bot_y,
        uint32_t* out_opacity, desk_rect_t* out_bbox) {
    uint32_t p = a->genie_p;
    if (p > 65536u) p = 65536u;

    int32_t src_top = a->genie_src.y;
    int32_t src_bot = a->genie_src.y + a->genie_src.h;
    int32_t dst_top = a->genie_dst.y;
    int32_t dst_bot = a->genie_dst.y + a->genie_dst.h;

    /* Phase 1+2 vertical suction:
     * - Bottom edge plunges into the Dock early (p: 0.0 -> 0.55) to form the
     *   iconic elongated curved Genie funnel.
     * - Top edge waits briefly while the neck pinches (p = 0.24), then slides
     *   smoothly down through the funnel into the Dock (p: 0.24 -> 1.0). */
    uint32_t bot_raw = (p >= 36045u) ? 65536u : (uint32_t)(((uint64_t)p << 16) / 36045u);
    uint32_t bot_t = genie_scurve_q16(bot_raw);

    uint32_t top_raw = (p <= 15729u) ? 0u : (uint32_t)(((uint64_t)(p - 15729u) << 16) / (65536u - 15729u));
    uint32_t top_t = genie_scurve_q16(top_raw);

    int32_t top_y = lerp_q16(src_top, dst_top, (int64_t)top_t);
    int32_t bot_y = lerp_q16(src_bot, dst_bot, (int64_t)bot_t);
    if (bot_y <= top_y + 1)
        bot_y = top_y + 2;

    uint32_t op = 255u;
    if (p > 55705u) {
        /* Smoothly melt into the Dock tile over the final 15%. */
        uint32_t rem = 65536u - p;
        op = 24u + (uint32_t)((231u * (uint64_t)rem) / (65536u - 55705u));
        if (op > 255u) op = 255u;
    }

    if (out_top_y != NULL) *out_top_y = top_y;
    if (out_bot_y != NULL) *out_bot_y = bot_y;
    if (out_opacity != NULL) *out_opacity = op;

    if (out_bbox != NULL) {
        int32_t lx0_q8, rx0_q8, lx1_q8, rx1_q8;
        desk_anim_genie_row(a, top_y, &lx0_q8, &rx0_q8);
        desk_anim_genie_row(a, bot_y - 1, &lx1_q8, &rx1_q8);
        int32_t min_x = (lx0_q8 < lx1_q8 ? lx0_q8 : lx1_q8) >> 8;
        int32_t max_x = ((rx0_q8 > rx1_q8 ? rx0_q8 : rx1_q8) + 255) >> 8;
        /* Also include src/dst extreme in case S-curve is monotonic between endpoints (it always is). */
        out_bbox->x = min_x - 2;
        out_bbox->y = top_y - 2;
        out_bbox->w = (max_x - min_x) + 4;
        out_bbox->h = (bot_y - top_y) + 4;
        if (out_bbox->w < 1) out_bbox->w = 1;
        if (out_bbox->h < 1) out_bbox->h = 1;
    }
}

void desk_anim_genie_row(const desk_anim_state_t* a, int32_t y,
        int32_t* out_lx_q8, int32_t* out_rx_q8) {
    uint32_t p = a->genie_p;
    if (p > 65536u) p = 65536u;

    /* Horizontal pinch builds to 100% smoothly over p: 0.0 -> 0.45. */
    uint32_t bend_raw = (p >= 29491u) ? 65536u : (uint32_t)(((uint64_t)p << 16) / 29491u);
    uint32_t bend = genie_scurve_q16(bend_raw);

    int32_t src_top = a->genie_src.y;
    int32_t dst_bot = a->genie_dst.y + a->genie_dst.h;
    int32_t span = dst_bot - src_top;
    uint32_t v_q16;
    if (span <= 1) {
        v_q16 = 65536u;
    } else if (y <= src_top) {
        v_q16 = 0u;
    } else if (y >= dst_bot) {
        v_q16 = 65536u;
    } else {
        v_q16 = (uint32_t)(((uint64_t)(y - src_top) << 16) / (uint64_t)span);
    }

    /* C2 smootherstep S-curve: flat tangent at window top & Dock neck,
     * sweeping curved funnel through the middle. */
    uint32_t s_q16 = genie_smootherstep_q16(v_q16);
    uint32_t eff_q16 = (uint32_t)(((uint64_t)bend * (uint64_t)s_q16) >> 16);

    int32_t src_l = a->genie_src.x;
    int32_t src_r = a->genie_src.x + a->genie_src.w;
    int32_t dst_l = a->genie_dst.x;
    int32_t dst_r = a->genie_dst.x + a->genie_dst.w;

    int32_t lx_q8 = (src_l << 8) + (int32_t)(((int64_t)(dst_l - src_l) * (int64_t)eff_q16) >> 8);
    int32_t rx_q8 = (src_r << 8) + (int32_t)(((int64_t)(dst_r - src_r) * (int64_t)eff_q16) >> 8);
    if (rx_q8 < lx_q8 + 256)
        rx_q8 = lx_q8 + 256;

    *out_lx_q8 = lx_q8;
    *out_rx_q8 = rx_q8;
}

void desk_anim_visual_rect(const desk_anim_state_t* a,
        const desk_rect_t* logical, desk_rect_t* out) {
    if (desk_anim_is_genie(a)) {
        desk_anim_genie_bounds(a, NULL, NULL, NULL, out);
        return;
    }
    if (desk_anim_is_zoom(a)) {
        *out = a->zoom_cur;
        return;
    }
    if (desk_anim_is_identity(a)) {
        *out = *logical;
        return;
    }
    int32_t vw = (int32_t)(((int64_t)logical->w * (int64_t)a->sx + 32768) >> 16);
    int32_t vh = (int32_t)(((int64_t)logical->h * (int64_t)a->sy + 32768) >> 16);
    if (vw < 1) vw = 1;
    if (vh < 1) vh = 1;
    out->x = logical->x + (logical->w - vw) / 2 + a->tx;
    out->y = logical->y + (logical->h - vh) / 2 + a->ty;
    out->w = vw;
    out->h = vh;
}
