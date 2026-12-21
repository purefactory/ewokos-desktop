/* Desk Protocol v0.1 — display descriptor.
 *
 * A display is a logical 2D output the compositor renders into. Its geometry
 * is described by width/height (logical pixels, after rotation) plus a
 * desk_shape_t that tells every client and WM policy what part of that
 * rectangle is actually visible. Rectangular, round, rounded-rectangle and
 * (later) cut-out displays share this one descriptor.
 */
#ifndef DESK_DISPLAY_H
#define DESK_DISPLAY_H

#include <stdbool.h>
#include <stdint.h>
#include "geometry.h"
#include "version.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DESK_DISPLAY_NAME_MAX 32

/* How the compositor maps logical coordinates to the physical panel.
 * width/height in desk_display_t are the logical (post-rotation) size, so
 * clients never see the raw panel orientation. */
enum {
    DESK_ROTATE_0   = 0,
    DESK_ROTATE_90  = 1,
    DESK_ROTATE_180 = 2,
    DESK_ROTATE_270 = 3
};
typedef uint32_t desk_rotation_t;

/* Display flags */
#define DESK_DISPLAY_FLAG_PRIMARY   (1u << 0)  /* the main/primary display */
#define DESK_DISPLAY_FLAG_TOUCH     (1u << 1)  /* has touch input */
#define DESK_DISPLAY_FLAG_VIRTUAL   (1u << 2)  /* headless/virtual output */

/* Display power states (v1.2: DESK_REQ_SET_DISPLAY_POWER / DESK_EVT_DISPLAY_POWER) */
enum {
    DESK_POWER_ON  = 0u,
    DESK_POWER_DIM = 1u,
    DESK_POWER_OFF = 2u
};

/* System color scheme (v1.2: DESK_EVT_THEME_CHANGED) */
enum {
    DESK_COLOR_SCHEME_LIGHT = 0u,
    DESK_COLOR_SCHEME_DARK  = 1u
};

/* Display change mask (v1.0: DESK_REQ_SET_DISPLAY_CONFIG / DESK_EVT_DISPLAY_CHANGED) */
#define DESK_DISPLAY_CHG_MODE       (1u << 0)  /* width / height changed */
#define DESK_DISPLAY_CHG_ROTATION   (1u << 1)  /* rotation changed */
#define DESK_DISPLAY_CHG_SCALE      (1u << 2)  /* scale / dpi changed */
#define DESK_DISPLAY_CHG_SHAPE      (1u << 3)  /* shape / safe area changed */
#define DESK_DISPLAY_CHG_ADDED      (1u << 4)  /* display hot-plugged */
#define DESK_DISPLAY_CHG_REMOVED    (1u << 5)  /* display hot-unplugged */

typedef struct {
    uint32_t index;           /* 0-based display index (0 is the primary display) */
    uint32_t width;           /* logical width in pixels */
    uint32_t height;          /* logical height in pixels */
    desk_rotation_t rotation; /* mapping to the physical panel */
    uint32_t format;          /* scanout pixel format (DESK_FORMAT_XRGB8888) */
    uint32_t scale;           /* logical scale x1000; 1000 = 1.0 in v0.1 */
    uint32_t dpi_x;           /* informational, dots per inch */
    uint32_t dpi_y;
    uint32_t refresh_hz;      /* nominal refresh rate; 0 = unknown */
    uint32_t flags;           /* DESK_DISPLAY_FLAG_* */
    desk_shape_t shape;       /* visible shape in logical coordinates */
    char name[DESK_DISPLAY_NAME_MAX]; /* UTF-8, NUL-terminated */
    uint32_t reserved[2];     /* must be 0 */
} desk_display_t;

DESK_STATIC_ASSERT(sizeof(desk_display_t) == 136, desk_display_size);

/* Convenience wrappers over desk_shape_* with the display's own size. */
static inline bool desk_display_contains(const desk_display_t* d, int32_t x, int32_t y) {
    return desk_shape_contains(&d->shape, (int32_t)d->width, (int32_t)d->height, x, y);
}

static inline void desk_display_safe_rect(const desk_display_t* d, desk_rect_t* out) {
    desk_shape_safe_rect(&d->shape, (int32_t)d->width, (int32_t)d->height, out);
}

#ifdef __cplusplus
}
#endif

#endif /* DESK_DISPLAY_H */
