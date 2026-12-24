#ifndef DESKD_ANIM_H
#define DESKD_ANIM_H

#include <stdint.h>
#include <stdbool.h>
#include "desk.h"

typedef enum {
    DESK_ANIM_NONE = 0,       /* standard transform / idle */
    DESK_ANIM_OPEN,           /* macOS zoom-in + fade on window open */
    DESK_ANIM_GENIE_OUT,      /* macOS Genie Effect: window -> Dock (minimize) */
    DESK_ANIM_GENIE_IN,       /* macOS Genie Effect: Dock -> window (restore) */
    DESK_ANIM_ZOOM,           /* macOS Maximize <-> Restore smooth bounds zoom */
} desk_anim_mode_t;

/* Logical-vs-visual window transform & animation state.
 *
 * Logical window geometry (win_t.x/y/w/h) stays authoritative for hit-testing,
 * WIN_INFO, and WIN_CONFIGURE so apps never re-layout during animations.
 * This struct holds presentation-time translate/scale/opacity as well as
 * compositor-driven macOS Open and Genie Effect transitions. */
typedef struct {
    int32_t  tx, ty;             /* current visual offset (px) */
    int32_t  sx, sy;             /* current 16.16 fixed scale (DESK_FIXED_ONE = 1.0) */
    uint32_t opacity;            /* current opacity 0..255 */

    bool     active;
    desk_anim_mode_t mode;
    uint32_t ease;               /* DESK_TRANSFORM_EASE_* */
    uint64_t start_ms;
    uint32_t duration_ms;

    int32_t  s_tx, s_ty, s_sx, s_sy;
    uint32_t s_opacity;
    int32_t  t_tx, t_ty, t_sx, t_sy;
    uint32_t t_opacity;

    /* Genie Effect state (genie_p in 0..65536: 0 = full window, 65536 = in Dock). */
    uint32_t    genie_p;
    uint32_t    genie_start_p;
    uint32_t    genie_target_p;
    desk_rect_t genie_src;       /* outer window rect [ox, oy, ow, oh] */
    desk_rect_t genie_dst;       /* Dock target slot rect [dx, dy, dw, dh] */

    /* Maximize <-> Restore Zoom bounds state (outer window rect). */
    desk_rect_t zoom_from;
    desk_rect_t zoom_to;
    desk_rect_t zoom_cur;
} desk_anim_state_t;

void desk_anim_init(desk_anim_state_t* a);

static inline bool desk_anim_is_genie(const desk_anim_state_t* a) {
    return a->active && (a->mode == DESK_ANIM_GENIE_OUT || a->mode == DESK_ANIM_GENIE_IN);
}

static inline bool desk_anim_is_genie_out(const desk_anim_state_t* a) {
    return a->active && a->mode == DESK_ANIM_GENIE_OUT;
}

static inline bool desk_anim_is_zoom(const desk_anim_state_t* a) {
    return a->active && a->mode == DESK_ANIM_ZOOM;
}

static inline bool desk_anim_is_identity(const desk_anim_state_t* a) {
    if (desk_anim_is_genie(a) || desk_anim_is_zoom(a))
        return false;
    return a->tx == 0 && a->ty == 0 &&
           a->sx == DESK_FIXED_ONE && a->sy == DESK_FIXED_ONE &&
           a->opacity >= 255u;
}

/* Schedule a transform target (snaps immediately if duration_ms == 0 or EASE_NONE). */
void desk_anim_set(desk_anim_state_t* a, uint32_t flags,
        int32_t tx, int32_t ty, int32_t scale_x, int32_t scale_y,
        uint32_t opacity, uint32_t duration_ms, uint64_t now_ms);

/* Start macOS-style smooth open animation (0.88x + slight lift -> 1.0x). */
void desk_anim_start_open(desk_anim_state_t* a, uint32_t duration_ms, uint64_t now_ms);

/* Start iOS/iPadOS bottom-edge slide-in animation (from_ty -> 0) atomically on first commit. */
void desk_anim_start_slide_in(desk_anim_state_t* a, int32_t from_ty,
        uint32_t duration_ms, uint64_t now_ms);

/* Start (or seamlessly reverse mid-flight) macOS Maximize <-> Restore bounds zoom. */
void desk_anim_start_zoom(desk_anim_state_t* a,
        const desk_rect_t* from, const desk_rect_t* to,
        uint32_t duration_ms, uint64_t now_ms);

/* Current animated outer rect for DESK_ANIM_ZOOM. */
static inline void desk_anim_zoom_rect(const desk_anim_state_t* a, desk_rect_t* out) {
    *out = a->zoom_cur;
}

/* Start (or seamlessly reverse mid-flight) macOS Genie Effect minimize/restore. */
void desk_anim_start_genie(desk_anim_state_t* a, bool minimize,
        const desk_rect_t* src, const desk_rect_t* dst,
        uint32_t duration_ms, uint64_t now_ms);

/* Advance active tween. Returns true if visual parameters changed (or finished). */
bool desk_anim_tick(desk_anim_state_t* a, uint64_t now_ms);

/* Compute presentation bounding box around the center of `logical`. */
void desk_anim_visual_rect(const desk_anim_state_t* a,
        const desk_rect_t* logical, desk_rect_t* out);

/* Evaluate current Genie Effect vertical span, opacity, and tight bounding box. */
void desk_anim_genie_bounds(const desk_anim_state_t* a,
        int32_t* out_top_y, int32_t* out_bot_y,
        uint32_t* out_opacity, desk_rect_t* out_bbox);

/* Evaluate Genie Effect curved left/right edges (24.8 fixed-point px) for scanline `y`. */
void desk_anim_genie_row(const desk_anim_state_t* a, int32_t y,
        int32_t* out_lx_q8, int32_t* out_rx_q8);

#endif /* DESKD_ANIM_H */
