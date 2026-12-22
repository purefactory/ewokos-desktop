/* Desk Protocol v0.1 — window model.
 *
 * A window is a rectangle of display coordinates bound to a surface. Its
 * *content geometry* is authored by the WM policy process (and the compositor
 * for placement); the client never sets its own position on screen except
 * for POPUP/TOOLTIP windows, where x/y are honoured when
 * DESK_WIN_FLAG_POSITION_FIXED is granted.
 *
 * `desk_win_configure_t` is the authoritative snapshot of a window's geometry,
 * state and effective flags. It travels in WIN_CREATE replies and in
 * DESK_EVT_WIN_CONFIGURE events; the `epoch` field increases on every change
 * so clients can drop stale snapshots.
 */
#ifndef DESK_WINDOW_H
#define DESK_WINDOW_H

#include <stdint.h>
#include "version.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    DESK_WIN_TYPE_NORMAL       = 0, /* ordinary application window */
    DESK_WIN_TYPE_DIALOG       = 1, /* dialog window (no parent/transient relationship; the protocol has no parent_win_id) */
    DESK_WIN_TYPE_POPUP        = 2, /* override-redirect menu/popup, WM does not manage it */
    DESK_WIN_TYPE_TOOLTIP      = 3, /* non-interactive hint surface */
    DESK_WIN_TYPE_PANEL        = 4, /* dock/panel/status bar: placed by WM, no focus needed */
    DESK_WIN_TYPE_DESKTOP      = 5, /* wallpaper/background layer, bottom-most */
    DESK_WIN_TYPE_NOTIFICATION = 6, /* notification surface, top-most, no focus */
    DESK_WIN_TYPE_WIDGET       = 7  /* desktop widget layer: above wallpaper, strictly below normal app windows */
};
typedef uint32_t desk_win_type_t;

enum {
    DESK_WIN_STATE_NORMAL     = 0,
    DESK_WIN_STATE_MAXIMIZED  = 1,
    DESK_WIN_STATE_MINIMIZED  = 2,
    DESK_WIN_STATE_FULLSCREEN = 3
};
typedef uint32_t desk_win_state_t;

/* Compositing layer derived from the window type: desktop 0 < widget 1
 * < normal/dialog 2 < panel 3 < popup/tooltip 4 < notification 5.
 * The overall compositing order is (layer, z), where z is the within-layer order. */
static inline uint32_t desk_win_layer_of(uint32_t type) {
    switch (type) {
    case DESK_WIN_TYPE_DESKTOP: return 0;
    case DESK_WIN_TYPE_WIDGET: return 1;
    case DESK_WIN_TYPE_NORMAL:
    case DESK_WIN_TYPE_DIALOG: return 2;
    case DESK_WIN_TYPE_PANEL: return 3;
    case DESK_WIN_TYPE_POPUP:
    case DESK_WIN_TYPE_TOOLTIP: return 4;
    case DESK_WIN_TYPE_NOTIFICATION: return 5;
    default: return 2;
    }
}

/* Window flags requested by the client at create time, or granted by the WM.
 * On the wire, desk_win_configure_t.flags carries the *effective* set: the
 * intersection of what the client asked for and what the WM policy allows on
 * this display. E.g. on a round display the WM may clear DECORATED and
 * RESIZABLE and restrict geometry to the safe area.
 */
#define DESK_WIN_FLAG_DECORATED       (1u << 0)  /* WM draws titlebar/border/decorations */
#define DESK_WIN_FLAG_RESIZABLE       (1u << 1)  /* user may resize the window */
#define DESK_WIN_FLAG_MAXIMIZABLE     (1u << 2)
#define DESK_WIN_FLAG_MINIMIZABLE     (1u << 3)
#define DESK_WIN_FLAG_ALWAYS_ON_TOP   (1u << 4)
#define DESK_WIN_FLAG_NO_FOCUS        (1u << 5)  /* never takes keyboard focus (panel/tooltip) */
#define DESK_WIN_FLAG_NO_INPUT        (1u << 6)  /* click-through; input passes to windows below */
#define DESK_WIN_FLAG_HIDE_CURSOR     (1u << 7)  /* pointer hidden while over this window */
#define DESK_WIN_FLAG_TOUCH_NATIVE    (1u << 8)  /* receive raw touch; deskd does not synthesize pointer */
#define DESK_WIN_FLAG_POSITION_FIXED  (1u << 9)  /* honoured x/y (popups/tooltips only) */
#define DESK_WIN_FLAG_SKIP_TASKBAR    (1u << 10) /* WM should not list this window in task switcher */
#define DESK_WIN_FLAG_TAKE_FOCUS      (1u << 11) /* request focus on map if no other window demands it */
#define DESK_WIN_FLAG_NO_ANIM         (1u << 12) /* v1.2: disable implicit compositor transitions (OSD/menu) */
#define DESK_WIN_FLAG_NO_WIDGET_BAR   (1u << 13) /* v1.2: widget draws its own chrome (e.g. X SpriteWin), suppress deskd mini-bar */
#define DESK_WIN_FLAG_BODY_DRAG       (1u << 14) /* v1.2: allow compositor drag directly on non-interactive widget body pixels */

/* Flags the client is allowed to request at all (WM may grant a subset). */
#define DESK_WIN_FLAG_CLIENT_MASK ( \
    DESK_WIN_FLAG_DECORATED | DESK_WIN_FLAG_RESIZABLE | DESK_WIN_FLAG_MAXIMIZABLE | \
    DESK_WIN_FLAG_MINIMIZABLE | DESK_WIN_FLAG_ALWAYS_ON_TOP | DESK_WIN_FLAG_NO_FOCUS | \
    DESK_WIN_FLAG_NO_INPUT | DESK_WIN_FLAG_HIDE_CURSOR | DESK_WIN_FLAG_TOUCH_NATIVE | \
    DESK_WIN_FLAG_POSITION_FIXED | DESK_WIN_FLAG_SKIP_TASKBAR | DESK_WIN_FLAG_TAKE_FOCUS | \
    DESK_WIN_FLAG_NO_ANIM | DESK_WIN_FLAG_NO_WIDGET_BAR | DESK_WIN_FLAG_BODY_DRAG)

/* Close-request reasons carried in DESK_EVT_WIN_CLOSE (payload value field). */
#define DESK_WIN_CLOSE_USER     1u  /* user clicked the close button / shortcut */
#define DESK_WIN_CLOSE_WM       2u  /* WM is shutting the window down */
#define DESK_WIN_CLOSE_SESSION  3u  /* desktop is shutting down */

/* Edge bitmask (v1.0: WIN_INTERACTIVE_RESIZE edges & WIN_SET_STRUT edge). */
#define DESK_EDGE_NONE          0u
#define DESK_EDGE_TOP           (1u << 0)
#define DESK_EDGE_BOTTOM        (1u << 1)
#define DESK_EDGE_LEFT          (1u << 2)
#define DESK_EDGE_RIGHT         (1u << 3)

/* Window parent relationship flags (v1.0: DESK_REQ_WIN_SET_PARENT). */
#define DESK_PARENT_MODAL       (1u << 0)  /* blocks input to parent while mapped */

/* Window backdrop effect styles (v1.2: DESK_REQ_WIN_SET_BACKDROP). */
enum {
    DESK_BACKDROP_NONE    = 0u,
    DESK_BACKDROP_BLUR    = 1u,  /* Gaussian/box blur of composited content behind window */
    DESK_BACKDROP_ACRYLIC = 2u   /* blur + translucent tint overlay */
};

/* Region update flags (v1.2: DESK_REQ_WIN_SET_REGIONS). */
#define DESK_REGION_SET_OPAQUE  (1u << 0)  /* apply opaque[0..opaque_count) (0 clears) */
#define DESK_REGION_SET_INPUT   (1u << 1)  /* apply input[0..input_count) (0 resets to full window) */

/* Virtual input injection kinds (v1.2: DESK_REQ_INJECT_INPUT). */
enum {
    DESK_INJECT_PTR_MOTION = 1u, /* a=x, b=y, c=dx, d=dy */
    DESK_INJECT_PTR_BUTTON = 2u, /* a=DESK_BTN_*, b=pressed(0/1), c=x, d=y */
    DESK_INJECT_PTR_AXIS   = 3u, /* a=DESK_AXIS_*, b=value(1/120 units), c=0, d=0 */
    DESK_INJECT_KEY        = 4u, /* a=DESK_KEY_*, b=pressed(0/1), c=DESK_MOD_*, d=utf8_byte_or_0 */
    DESK_INJECT_TOUCH      = 5u  /* a=slot, b=state(0=up,1=down,2=move), c=x, d=y */
};

/* Capture flags (v1.2: DESK_REQ_CAPTURE_FRAME). */
#define DESK_CAPTURE_INCLUDE_CURSOR (1u << 0)

/* Window visual transform easing & flags (v1.2: DESK_REQ_WIN_SET_TRANSFORM).
 * Visual transforms decouple presentation (animation, Expose, gesture drag,
 * fade) from logical window geometry so apps never re-layout per frame. */
#define DESK_FIXED_ONE              65536     /* 1.0 in signed 16.16 fixed point */
#define DESK_TRANSFORM_EASE_MASK    0x00FFu
enum {
    DESK_TRANSFORM_EASE_NONE   = 0u, /* immediate snap */
    DESK_TRANSFORM_EASE_OUT    = 1u, /* smooth cubic ease-out */
    DESK_TRANSFORM_EASE_SPRING = 2u  /* spring overshoot-and-settle curve */
};
#define DESK_TRANSFORM_RESET        (1u << 8) /* target identity: tx=0,ty=0,scale=1.0,opacity=255 */

/* v1.3 Shell WM policy modes (DESK_REQ_SET_WM_POLICY). */
enum {
    DESK_WM_POLICY_DESKTOP = 0u, /* floating / cascading decorated windows */
    DESK_WM_POLICY_MOBILE  = 1u, /* single-task full-workarea undecorated apps */
    DESK_WM_POLICY_KIOSK   = 2u  /* locked fullscreen single app */
};

#define DESK_WM_POLICY_FLAG_NO_IMPLICIT_MENUBAR (1u << 0) /* never reserve default menubar_h */
#define DESK_WM_POLICY_FLAG_HAS_MIN_TARGET      (1u << 1) /* honor explicit min_target rect */
#define DESK_WM_POLICY_FLAG_HIDE_DECORATIONS    (1u << 2) /* strip DECORATED on NORMAL windows */
#define DESK_WM_POLICY_FLAG_AUTO_MAXIMIZE       (1u << 3) /* fit NORMAL windows to workarea */

/* v1.3 Theme RPC update flags (DESK_REQ_SET_THEME). */
#define DESK_THEME_FLAG_NAME            (1u << 0) /* apply theme_name */
#define DESK_THEME_FLAG_ACCENT          (1u << 1) /* apply accent_argb */
#define DESK_THEME_FLAG_COLOR_SCHEME    (1u << 2) /* apply color_scheme */
#define DESK_THEME_FLAG_RELOAD_SETTINGS (1u << 3) /* re-read persisted display filter / glass settings */

/* v1.3 Insets update flags (DESK_REQ_SET_INSETS / DESK_EVT_INSETS_CHANGED). */
#define DESK_INSETS_FLAG_SAFE_AREA      (1u << 0) /* update safe_top/bottom/left/right */
#define DESK_INSETS_FLAG_KEYBOARD       (1u << 1) /* update keyboard_height & anim_ms */

/* v1.3 Window / App lifecycle states (DESK_EVT_WIN_LIFECYCLE). */
enum {
    DESK_LIFECYCLE_ACTIVE     = 0u, /* visible and focused */
    DESK_LIFECYCLE_INACTIVE   = 1u, /* visible, unfocused */
    DESK_LIFECYCLE_BACKGROUND = 2u, /* hidden, minimized, or fully occluded */
    DESK_LIFECYCLE_SUSPENDED  = 3u  /* backgrounded; throttle rendering & release caches */
};

enum {
    DESK_LIFECYCLE_REASON_FOCUS    = 0u,
    DESK_LIFECYCLE_REASON_MINIMIZE = 1u,
    DESK_LIFECYCLE_REASON_OCCLUDED = 2u,
    DESK_LIFECYCLE_REASON_SHELL    = 3u,
    DESK_LIFECYCLE_REASON_POWER    = 4u
};

typedef struct {
    int32_t  win_id;         /* server-assigned, unique per connection */
    int32_t  surface_id;     /* bound surface, -1 when none (never -1 in v0.1 after create) */
    int32_t  x, y;           /* content origin in display coordinates */
    int32_t  width, height;  /* content size in pixels (== surface size in v0.1) */
    uint32_t state;          /* desk_win_state_t currently in effect */
    uint32_t flags;          /* effective DESK_WIN_FLAG_* */
    uint32_t display_index;  /* display this window is on */
    uint32_t epoch;          /* monotonically increasing per window */
    int32_t  reserved[2];    /* must be 0 */
} desk_win_configure_t;

DESK_STATIC_ASSERT(sizeof(desk_win_configure_t) == 48, desk_win_configure_size);

/* Cursor ids for DESK_REQ_WIN_SET_CURSOR (theme cursors provided by deskd). */
enum {
    DESK_CURSOR_DEFAULT    = 0,
    DESK_CURSOR_POINTER    = 1,
    DESK_CURSOR_TEXT       = 2,
    DESK_CURSOR_CROSSHAIR  = 3,
    DESK_CURSOR_MOVE       = 4,
    DESK_CURSOR_WAIT       = 5,
    DESK_CURSOR_NOT_ALLOWED = 6,
    DESK_CURSOR_RESIZE_H   = 7,
    DESK_CURSOR_RESIZE_V   = 8,
    DESK_CURSOR_RESIZE_D1  = 9,  /* top-left <-> bottom-right */
    DESK_CURSOR_RESIZE_D2  = 10, /* top-right <-> bottom-left */
    DESK_CURSOR_HAND       = 11
};
#define DESK_CURSOR_HIDDEN     0xFFFFFFFFu

#ifdef __cplusplus
}
#endif

#endif /* DESK_WINDOW_H */
