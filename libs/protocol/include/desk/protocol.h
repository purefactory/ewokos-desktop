/* Desk Protocol v1.0 — message format, type table and payload structures.
 *
 * Wire format (see docs/desk-protocol.md):
 *   - Every message is a 24-byte desk_msg_hdr_t followed by a payload.
 *   - Little-endian, fixed-width integers, no pointers, no compiler bitfields.
 *   - hdr.size is the total message size in bytes (header + payload) and is
 *     always a multiple of 8. Fixed-size messages must match the exact
 *     payload size from desk_msg_payload_size(); variable-length messages
 *     carry their own length fields and zero padding in the trailing bytes.
 *   - Requests use type 0x0001..0x7FFF. The reply to a request carries the
 *     same type with DESK_MSG_FLAG_REPLY set in hdr.flags and the request's
 *     seq echoed in hdr.seq; hdr.status is a desk_status_t. Events use type
 *     0x8000..0xFFFF and hdr.status == 0.
 *   - Requests without a reply payload still produce a reply header (so the
 *     client sees a synchronous status); the transport binding may fold this
 *     into the fcntl return value.
 *
 * Adding a message: allocate the next free number in the same 0x100 block,
 * add its payload struct + size assertion here, add it to the size table in
 * src/desk_protocol.c, and bump DESK_VERSION_MINOR. Never renumber.
 */
#ifndef DESK_PROTOCOL_H
#define DESK_PROTOCOL_H

#include <stdbool.h>
#include <stdint.h>
#include "version.h"
#include "geometry.h"
#include "display.h"
#include "surface.h"
#include "window.h"
#include "input.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- message header ------------------------------------------------------- */

#define DESK_MSG_MAGIC 0x4B534544u  /* bytes 'D','E','S','K' in little-endian order */

#define DESK_MSG_FLAG_REPLY     (1u << 0)  /* this message is a reply to a request */
#define DESK_MSG_FLAG_VARIABLE  (1u << 1)  /* payload length is variable (trailing data) */
#define DESK_MSG_FLAG_MORE      (1u << 2)  /* reserved for v0.2 chunking */

#define DESK_MSG_HEADER_SIZE 24u

typedef struct {
    uint32_t magic;     /* DESK_MSG_MAGIC */
    uint16_t type;      /* request / event type */
    uint16_t flags;     /* DESK_MSG_FLAG_* */
    uint32_t size;      /* total bytes including this header; multiple of 8 */
    uint32_t seq;       /* client-chosen request sequence, echoed in replies */
    desk_status_t status; /* reply: DESK_OK or DESK_ERR_*; request/event: 0 */
    uint32_t reserved;  /* must be 0 */
} desk_msg_hdr_t;

DESK_STATIC_ASSERT(sizeof(desk_msg_hdr_t) == DESK_MSG_HEADER_SIZE, desk_msg_hdr_size);

/* ---- connection flags ------------------------------------------------------ */

#define DESK_CONN_FLAG_WANT_TOUCH   (1u << 0) /* client handles raw touch itself; deskd does not
                                                 synthesise pointer events for its windows */
#define DESK_CONN_FLAG_SHELL        (1u << 1) /* v1.0: request privileged Shell/WM role */
#define DESK_CONN_FLAG_IME          (1u << 2) /* v1.0: request IME / virtual keyboard role */
#define DESK_CONN_FLAG_CAPTURE      (1u << 3) /* v1.2: request privileged screen/window capture role */
#define DESK_CONN_FLAG_INPUT_INJECT (1u << 4) /* v1.2: request privileged virtual input injection role */

/* ---- request types (0x0001..0x7FFF) --------------------------------------- */

/* connection / display (0x00xx) */
#define DESK_REQ_HELLO              0x0001
#define DESK_REQ_GET_DISPLAY        0x0002
#define DESK_REQ_DISCONNECT         0x0003
#define DESK_REQ_SET_DISPLAY_CONFIG 0x0004 /* v1.0 (Shell): runtime rotation/scale */
#define DESK_REQ_SET_DISPLAY_MODE   0x0005 /* v1.1: runtime resolution switch */
#define DESK_REQ_SET_DISPLAY_POWER  0x0006 /* v1.2 (Shell/powerd): ON / DIM / OFF */
#define DESK_REQ_SET_THEME          0x0007 /* v1.3 (Shell/privileged): set theme / appearance RPC */
#define DESK_REQ_GET_THEME          0x0008 /* v1.3: query active theme / appearance */
#define DESK_REQ_SET_INSETS         0x0009 /* v1.3 (Shell/IME): update safe-area & keyboard insets */

/* surfaces (0x01xx) */
#define DESK_REQ_SURFACE_CREATE     0x0100
#define DESK_REQ_SURFACE_DESTROY    0x0101
#define DESK_REQ_SURFACE_COMMIT     0x0102
/* v1.1 subsurfaces & GPU/G2D capability query (0x011x) */
#define DESK_REQ_SUBSURFACE_CREATE      0x0110
#define DESK_REQ_SUBSURFACE_DESTROY     0x0111
#define DESK_REQ_SUBSURFACE_SET_RECT    0x0112
#define DESK_REQ_SUBSURFACE_SET_SURFACE 0x0113
#define DESK_REQ_QUERY_GPU              0x0114

/* windows (0x02xx) */
#define DESK_REQ_WIN_CREATE             0x0200
#define DESK_REQ_WIN_DESTROY            0x0201
#define DESK_REQ_WIN_SHOW               0x0202
#define DESK_REQ_WIN_SET_TITLE          0x0203
#define DESK_REQ_WIN_SET_APP_ID         0x0204
#define DESK_REQ_WIN_SET_FLAGS          0x0205
#define DESK_REQ_WIN_SET_STATE          0x0206
#define DESK_REQ_WIN_SET_SURFACE        0x0207
#define DESK_REQ_WIN_RAISE              0x0208
#define DESK_REQ_WIN_REQUEST_FOCUS      0x0209
#define DESK_REQ_WIN_SET_CURSOR         0x020A
/* v0.2 window listing / subscription */
#define DESK_REQ_WIN_LIST               0x020B
#define DESK_REQ_WIN_SUBSCRIBE          0x020C
#define DESK_REQ_WIN_GET_TEXT           0x020D
#define DESK_REQ_WIN_ACTIVATE           0x020E
/* v0.3 */
#define DESK_REQ_WIN_REQUEST_CLOSE      0x020F
/* v1.0 Shell/WM, CSD & parent hierarchy */
#define DESK_REQ_WIN_SET_GEOMETRY       0x0210
#define DESK_REQ_WIN_SET_STRUT          0x0211
#define DESK_REQ_WIN_SET_PARENT         0x0212
#define DESK_REQ_WIN_INTERACTIVE_MOVE   0x0213
#define DESK_REQ_WIN_INTERACTIVE_RESIZE 0x0214
/* v1.2 atomic configure, size constraints, backdrop blur, regions & visual transform */
#define DESK_REQ_WIN_ACK_CONFIGURE      0x0215
#define DESK_REQ_WIN_SET_SIZE_HINTS     0x0216
#define DESK_REQ_WIN_SET_BACKDROP       0x0217
#define DESK_REQ_WIN_SET_REGIONS        0x0218
#define DESK_REQ_WIN_SET_TRANSFORM      0x0219
/* v1.3 Shell WM policy & minimize animation target */
#define DESK_REQ_SET_WM_POLICY          0x021A
#define DESK_REQ_WIN_SET_MIN_TARGET     0x021B

/* seat / pointer / global grabs (0x03xx) */
#define DESK_REQ_POINTER_GRAB       0x0300
#define DESK_REQ_POINTER_LOCK       0x0301
#define DESK_REQ_POINTER_WARP       0x0302
#define DESK_REQ_KEY_GRAB           0x0303 /* v1.0 (Shell): global hotkey grab */
#define DESK_REQ_GESTURE_GRAB       0x0304 /* v1.0 (Shell): global gesture grab */
#define DESK_REQ_INJECT_INPUT       0x0305 /* v1.2 (INPUT_INJECT/Shell): synthetic input */

/* clipboard / drag-and-drop (0x04xx) */
#define DESK_REQ_CLIPBOARD_SET      0x0400
#define DESK_REQ_CLIPBOARD_GET      0x0401
#define DESK_REQ_DND_START          0x0402

/* app menu (0x05xx) */
#define DESK_REQ_MENU_SET           0x0500

/* notifications (0x06xx) */
#define DESK_REQ_NOTIFY             0x0600

/* IME / virtual keyboard channel (0x07xx, v1.0 / v1.3) */
#define DESK_REQ_TEXT_INPUT_STATE   0x0700 /* App -> deskd -> IME/Shell */
#define DESK_REQ_IME_COMMIT         0x0701 /* IME/Shell -> deskd -> focused App */
#define DESK_REQ_IME_PREEDIT        0x0702 /* IME/Shell -> deskd -> focused App */
#define DESK_REQ_IME_SET_ACTIVE     0x0703 /* v1.3 IME/Shell -> deskd: enable/disable physical key IME capture */

/* screen / window capture (0x08xx, v1.2) */
#define DESK_REQ_CAPTURE_FRAME      0x0800 /* CAPTURE/Shell: display or window SHM snapshot */

/* ---- event types (0x8000..0xFFFF) ----------------------------------------- */

#define DESK_EVT_WIN_CONFIGURE       0x8001
#define DESK_EVT_WIN_CLOSE           0x8002
#define DESK_EVT_WIN_FOCUS_IN        0x8003
#define DESK_EVT_WIN_FOCUS_OUT       0x8004
#define DESK_EVT_WIN_STATE           0x8005
#define DESK_EVT_FRAME_DONE          0x8006
#define DESK_EVT_WIN_INFO            0x8007 /* v0.2: window list change (subscribers only) */
#define DESK_EVT_DISPLAY_CHANGED     0x8008 /* v1.0: display mode/rotation/scale/shape changed */
#define DESK_EVT_DISPLAY_POWER       0x8009 /* v1.2: display power ON/DIM/OFF changed */
#define DESK_EVT_THEME_CHANGED       0x800A /* v1.2: system theme / color scheme changed */
#define DESK_EVT_INSETS_CHANGED      0x800B /* v1.3: safe-area / software keyboard insets changed */
#define DESK_EVT_WIN_LIFECYCLE       0x800C /* v1.3: window active/inactive/background/suspended */

#define DESK_EVT_POINTER_ENTER       0x8010
#define DESK_EVT_POINTER_LEAVE       0x8011
#define DESK_EVT_POINTER_MOTION      0x8012
#define DESK_EVT_POINTER_BUTTON      0x8013
#define DESK_EVT_POINTER_AXIS        0x8014

#define DESK_EVT_KEY_PRESS           0x8020
#define DESK_EVT_KEY_RELEASE         0x8021
#define DESK_EVT_TEXT_INPUT          0x8022
#define DESK_EVT_IME_PREEDIT         0x8023 /* v1.0: IME composition preedit */

#define DESK_EVT_TOUCH_DOWN          0x8024
#define DESK_EVT_TOUCH_MOTION        0x8025
#define DESK_EVT_TOUCH_UP            0x8026
#define DESK_EVT_TOUCH_CANCEL        0x8027
#define DESK_EVT_GESTURE             0x8028
#define DESK_EVT_GLOBAL_KEY          0x8029 /* v1.0: grabbed global hotkey */
#define DESK_EVT_TEXT_INPUT_STATE    0x802A /* v1.0: app text-field state -> IME/Shell */
#define DESK_EVT_IME_KEY             0x802B /* v1.3: physical key intercepted for active IME */

#define DESK_EVT_MENU_COMMAND        0x8030
#define DESK_EVT_CLIPBOARD_CHANGE    0x8031
#define DESK_EVT_DND_ENTER           0x8032
#define DESK_EVT_DND_MOTION          0x8033
#define DESK_EVT_DND_LEAVE           0x8034
#define DESK_EVT_DND_DROP            0x8035
#define DESK_EVT_NOTIFICATION_CLICK  0x8036

#define DESK_EVT_ERROR               0x80FF

/* ---- request payloads ----------------------------------------------------- */

/* 0x0001 HELLO: first request on a connection. client_version must be
 * DESK_VERSION (or a compatible one); client_caps is informational (features
 * the client would like to use); conn_flags is DESK_CONN_FLAG_*. */
typedef struct {
    uint32_t client_version;
    uint32_t client_caps;
    uint32_t conn_flags;
    uint32_t client_caps_hi;  /* v1.2: DESK_CAP2_* (0 from v1.0/v1.1 clients) */
} desk_req_hello_t;
DESK_STATIC_ASSERT(sizeof(desk_req_hello_t) == 16, desk_req_hello_size);

/* HELLO reply payload: server_version, negotiated capabilities/limits and
 * the primary display descriptor (so the common single-display client needs
 * no second round trip). */
typedef struct {
    uint32_t server_version;
    uint32_t server_caps;
    uint32_t conn_flags;      /* effective flags for this connection */
    uint32_t display_count;
    uint32_t max_windows;
    uint32_t max_surfaces;
    uint32_t evt_slot_size;   /* == DESK_EVENT_MAX_SIZE */
    uint32_t server_caps_hi;  /* v1.2: DESK_CAP2_* (0 from v1.0/v1.1 servers) */
    desk_display_t primary;   /* display index 0 */
} desk_rep_hello_t;
DESK_STATIC_ASSERT(sizeof(desk_rep_hello_t) == 168, desk_rep_hello_size);

/* 0x0002 GET_DISPLAY: request payload. Reply payload: desk_display_t. */
typedef struct {
    uint32_t index;
    uint32_t reserved;
} desk_req_get_display_t;
DESK_STATIC_ASSERT(sizeof(desk_req_get_display_t) == 8, desk_req_get_display_size);

/* 0x0003 DISCONNECT: no reply payload. */
typedef struct {
    uint32_t reason;
    uint32_t reserved;
} desk_req_disconnect_t;
DESK_STATIC_ASSERT(sizeof(desk_req_disconnect_t) == 8, desk_req_disconnect_size);

/* 0x0004 SET_DISPLAY_CONFIG (v1.0, Shell only): update display rotation and/or
 * scale at runtime. Broadcasts DESK_EVT_DISPLAY_CHANGED to all connections. */
typedef struct {
    uint32_t display_index;
    uint32_t change_mask;     /* DESK_DISPLAY_CHG_ROTATION | DESK_DISPLAY_CHG_SCALE */
    desk_rotation_t rotation; /* DESK_ROTATE_* */
    uint32_t scale;           /* x1000 (1000 = 1.0, 2000 = 2.0) */
} desk_req_set_display_config_t;
DESK_STATIC_ASSERT(sizeof(desk_req_set_display_config_t) == 16, desk_req_set_display_config_size);

/* 0x0005 SET_DISPLAY_MODE (v1.1): switch display framebuffer resolution at
 * runtime. Broadcasts DESK_EVT_DISPLAY_CHANGED (DESK_DISPLAY_CHG_MODE). */
typedef struct {
    uint32_t display_index;
    uint32_t width;
    uint32_t height;
    uint32_t refresh_hz;      /* 0 = keep current / default */
} desk_req_set_display_mode_t;
DESK_STATIC_ASSERT(sizeof(desk_req_set_display_mode_t) == 16, desk_req_set_display_mode_size);

/* 0x0006 SET_DISPLAY_POWER (v1.2, Shell/powerd): set display power state
 * (DESK_POWER_ON / DIM / OFF). Broadcasts DESK_EVT_DISPLAY_POWER. */
typedef struct {
    uint32_t display_index;
    uint32_t power_state;     /* DESK_POWER_* */
    uint32_t flags;           /* 0; reserved */
    uint32_t reserved;
} desk_req_set_display_power_t;
DESK_STATIC_ASSERT(sizeof(desk_req_set_display_power_t) == 16, desk_req_set_display_power_size);

/* 0x0007 SET_THEME (v1.3, Shell/privileged): update system theme, accent or
 * color scheme over Desk Protocol (replaces /tmp file polling). Broadcasts
 * DESK_EVT_THEME_CHANGED to all connections. */
typedef struct {
    uint32_t flags;           /* DESK_THEME_FLAG_* */
    uint32_t color_scheme;    /* DESK_COLOR_SCHEME_LIGHT / DARK */
    uint32_t accent_argb;     /* 0xAARRGGBB */
    uint32_t reserved;
    char     theme_name[DESK_MAX_THEME_NAME]; /* NUL-terminated UTF-8 */
} desk_req_set_theme_t;
DESK_STATIC_ASSERT(sizeof(desk_req_set_theme_t) == 80, desk_req_set_theme_size);

/* 0x0008 GET_THEME (v1.3): query current active theme metadata. */
typedef struct {
    uint32_t reserved[2];
} desk_req_get_theme_t;
DESK_STATIC_ASSERT(sizeof(desk_req_get_theme_t) == 8, desk_req_get_theme_size);

typedef struct {
    uint32_t generation;      /* monotonically increasing theme generation */
    uint32_t color_scheme;    /* DESK_COLOR_SCHEME_LIGHT / DARK */
    uint32_t accent_argb;     /* 0xAARRGGBB */
    uint32_t reserved;
    char     theme_name[DESK_MAX_THEME_NAME]; /* NUL-terminated UTF-8 */
} desk_rep_get_theme_t;
DESK_STATIC_ASSERT(sizeof(desk_rep_get_theme_t) == 80, desk_rep_get_theme_size);

/* 0x0009 SET_INSETS (v1.3, Shell/IME): publish dynamic safe-area insets
 * (status bar / gesture bar / notch) and software keyboard height. Broadcasts
 * DESK_EVT_INSETS_CHANGED to all clients. */
typedef struct {
    uint32_t display_index;
    uint32_t flags;           /* DESK_INSETS_FLAG_* */
    int32_t  safe_top;        /* physical px */
    int32_t  safe_bottom;     /* physical px */
    int32_t  safe_left;       /* physical px */
    int32_t  safe_right;      /* physical px */
    int32_t  keyboard_height; /* physical px covered at bottom (0 = hidden) */
    uint32_t keyboard_anim_ms;
} desk_req_set_insets_t;
DESK_STATIC_ASSERT(sizeof(desk_req_set_insets_t) == 32, desk_req_set_insets_size);

/* 0x0100 SURFACE_CREATE: request payload. Reply payload:
 * desk_rep_surface_create_t. shm_id is a transport-managed shared memory
 * segment of stride * height bytes (EwokOS: shmat(desc.shm_id, 0, 0)). */
typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t format;          /* DESK_FORMAT_ARGB8888 */
    uint32_t flags;           /* DESK_SURFACE_FLAG_* */
} desk_req_surface_create_t;
DESK_STATIC_ASSERT(sizeof(desk_req_surface_create_t) == 16, desk_req_surface_create_size);

typedef struct {
    desk_surface_desc_t desc;
    int32_t surface_id;
    uint32_t reserved;
} desk_rep_surface_create_t;
DESK_STATIC_ASSERT(sizeof(desk_rep_surface_create_t) == 40, desk_rep_surface_create_size);

/* 0x0101 SURFACE_DESTROY: no reply payload. */
typedef struct {
    int32_t surface_id;
    uint32_t reserved;
} desk_req_surface_destroy_t;
DESK_STATIC_ASSERT(sizeof(desk_req_surface_destroy_t) == 8, desk_req_surface_destroy_size);

/* 0x0102 SURFACE_COMMIT: client finished drawing `damage_count` rects (in
 * surface-local coordinates) into the surface and wants them composited.
 * damage_count == 0 means "whole surface". frame_id is client-chosen and
 * monotonically increasing per surface; it is echoed in DESK_EVT_FRAME_DONE.
 * Reply payload is empty; completion is signalled by DESK_EVT_FRAME_DONE
 * when DESK_CAP_FRAME_DONE is set (v0.1 compositors always set it). */
typedef struct {
    int32_t surface_id;
    uint32_t frame_id;
    uint32_t damage_count;    /* 0..DESK_DAMAGE_MAX */
    uint32_t reserved;        /* v1.1 DOUBLE_BUFFER: buffer index committed (0 or 1) */
    desk_rect_t damage[DESK_DAMAGE_MAX];
} desk_req_surface_commit_t;
DESK_STATIC_ASSERT(sizeof(desk_req_surface_commit_t) == 144, desk_req_surface_commit_size);

/* 0x0110 SUBSURFACE_CREATE (v1.1): attach `surface_id` (owned by the caller)
 * as a child subsurface of `parent_win_id` (which may belong to another
 * connection, e.g. a native media/3D engine rendering inside an NSH window).
 * x/y are parent-content-relative; width/height is the target display rect
 * (deskd scales when width/height differ from surface dimensions). */
typedef struct {
    int32_t  parent_win_id;
    int32_t  surface_id;
    int32_t  x;
    int32_t  y;
    uint32_t width;
    uint32_t height;
    int32_t  z_order;         /* >= 0 above parent content, < 0 behind transparent parent */
    uint32_t flags;           /* DESK_SUBSURF_FLAG_* */
} desk_req_subsurface_create_t;
DESK_STATIC_ASSERT(sizeof(desk_req_subsurface_create_t) == 32, desk_req_subsurface_create_size);

typedef struct {
    int32_t  subsurf_id;
    uint32_t reserved;
} desk_rep_subsurface_create_t;
DESK_STATIC_ASSERT(sizeof(desk_rep_subsurface_create_t) == 8, desk_rep_subsurface_create_size);

/* 0x0111 SUBSURFACE_DESTROY (v1.1): detach and free a subsurface. */
typedef struct {
    int32_t  subsurf_id;
    uint32_t reserved;
} desk_req_subsurface_destroy_t;
DESK_STATIC_ASSERT(sizeof(desk_req_subsurface_destroy_t) == 8, desk_req_subsurface_destroy_size);

/* 0x0112 SUBSURFACE_SET_RECT (v1.1): move, resize, or toggle visibility. */
typedef struct {
    int32_t  subsurf_id;
    int32_t  x;
    int32_t  y;
    uint32_t width;
    uint32_t height;
    uint32_t flags;           /* DESK_SUBSURF_FLAG_* */
} desk_req_subsurface_set_rect_t;
DESK_STATIC_ASSERT(sizeof(desk_req_subsurface_set_rect_t) == 24, desk_req_subsurface_set_rect_size);

/* 0x0113 SUBSURFACE_SET_SURFACE (v1.1): rebind subsurface to a new surface. */
typedef struct {
    int32_t subsurf_id;
    int32_t surface_id;
} desk_req_subsurface_set_surface_t;
DESK_STATIC_ASSERT(sizeof(desk_req_subsurface_set_surface_t) == 8, desk_req_subsurface_set_surface_size);

/* 0x0114 QUERY_GPU (v1.1): query compositor hardware G2D/GPU capabilities. */
typedef struct {
    uint32_t reserved[2];
} desk_req_query_gpu_t;
DESK_STATIC_ASSERT(sizeof(desk_req_query_gpu_t) == 8, desk_req_query_gpu_size);

typedef struct {
    uint32_t g2d_available;    /* 1 if /dev/g2d responded */
    uint32_t gpu_version;      /* g2d_get_version() (e.g. V3D 71, Adreno 690, or 0) */
    uint32_t clock_hz;         /* g2d_get_clock() in Hz (or 0) */
    uint32_t pgl_3d_available; /* 1 if hardware 3D PGL pipeline supported */
    uint32_t caps_mask;        /* active v1.1 GPU/Subsurface caps */
    uint32_t max_subsurfaces;  /* server subsurface table capacity */
    uint32_t active_subsurfaces;
    uint32_t compositor_fps;   /* live compositor frame rate (real frames in last 1s) */
} desk_rep_query_gpu_t;
DESK_STATIC_ASSERT(sizeof(desk_rep_query_gpu_t) == 32, desk_rep_query_gpu_size);

/* 0x0200 WIN_CREATE: request payload. x/y are initial content position hints
 * in display coordinates; ignored unless type is POPUP/TOOLTIP and
 * DESK_WIN_FLAG_POSITION_FIXED is granted. surface_id must belong to the
 * connection and must not be attached to another window. Reply payload:
 * desk_win_configure_t (with win_id, granted flags, authoritative geometry). */
typedef struct {
    int32_t  surface_id;
    uint32_t type;            /* desk_win_type_t */
    uint32_t flags;           /* requested DESK_WIN_FLAG_* */
    int32_t  x;
    int32_t  y;
    char     title[DESK_MAX_TITLE];
    char     app_id[DESK_MAX_APP_ID];
    uint32_t reserved;
} desk_req_win_create_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_create_t) == 216, desk_req_win_create_size);

/* 0x0201 WIN_DESTROY: no reply payload. */
typedef struct {
    int32_t win_id;
    uint32_t reserved;
} desk_req_win_destroy_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_destroy_t) == 8, desk_req_win_destroy_size);

/* 0x0202 WIN_SHOW: map (show != 0) or unmap (show == 0). No reply payload. */
#define DESK_WIN_SHOW_HIDE          0u
#define DESK_WIN_SHOW_NORMAL        1u
#define DESK_WIN_SHOW_GENIE_RESTORE 2u  /* map from Dock via Genie Effect (hibernate resume) */

typedef struct {
    int32_t win_id;
    uint32_t show;
} desk_req_win_show_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_show_t) == 8, desk_req_win_show_size);

/* 0x0203 WIN_SET_TITLE: NUL-terminated UTF-8, truncated to DESK_MAX_TITLE-1. */
typedef struct {
    int32_t win_id;
    uint32_t reserved;
    char title[DESK_MAX_TITLE];
} desk_req_win_set_title_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_set_title_t) == 136, desk_req_win_set_title_size);

/* 0x0204 WIN_SET_APP_ID: NUL-terminated UTF-8. */
typedef struct {
    int32_t win_id;
    uint32_t reserved;
    char app_id[DESK_MAX_APP_ID];
} desk_req_win_set_app_id_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_set_app_id_t) == 72, desk_req_win_set_app_id_size);

/* 0x0205 WIN_SET_FLAGS: change requested flags (WM re-evaluates and answers
 * with DESK_EVT_WIN_CONFIGURE when effective flags change). No reply payload. */
typedef struct {
    int32_t win_id;
    uint32_t flags;
} desk_req_win_set_flags_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_set_flags_t) == 8, desk_req_win_set_flags_size);

/* 0x0206 WIN_SET_STATE: request a state transition (normal/maximized/
 * minimized/fullscreen). The WM decides the resulting geometry/state and
 * answers with DESK_EVT_WIN_CONFIGURE and/or DESK_EVT_WIN_STATE. No reply
 * payload. */
typedef struct {
    int32_t win_id;
    uint32_t state;           /* desk_win_state_t */
} desk_req_win_set_state_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_set_state_t) == 8, desk_req_win_set_state_size);

/* 0x0207 WIN_SET_SURFACE: bind a new surface to the window. The old surface
 * is detached and may be destroyed by the client. Per v0.1 §3.4 the new
 * surface's size is NOT adopted while the window has an expected size
 * (w/h != 0): only the binding changes and the expected geometry is
 * re-stated in the next DESK_EVT_WIN_CONFIGURE. Only when the expected size
 * is still 0 (unconfigured, e.g. after SURFACE_DESTROY) is the surface size
 * adopted. No reply payload. */
typedef struct {
    int32_t win_id;
    int32_t surface_id;
} desk_req_win_set_surface_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_set_surface_t) == 8, desk_req_win_set_surface_size);

/* 0x0208 WIN_RAISE: ask the WM to raise. No reply payload. */
typedef struct {
    int32_t win_id;
    uint32_t reserved;
} desk_req_win_raise_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_raise_t) == 8, desk_req_win_raise_size);

/* 0x0209 WIN_REQUEST_FOCUS: ask the WM for keyboard focus. No reply payload. */
typedef struct {
    int32_t win_id;
    uint32_t reserved;
} desk_req_win_request_focus_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_request_focus_t) == 8, desk_req_win_request_focus_size);

/* 0x020A WIN_SET_CURSOR: cursor shown while the pointer is over the window.
 * No reply payload. */
typedef struct {
    int32_t win_id;
    uint32_t cursor_id;       /* DESK_CURSOR_* */
} desk_req_win_set_cursor_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_set_cursor_t) == 8, desk_req_win_set_cursor_size);

/* ---- v0.2 window listing / subscription ---------------------------------- */

/* Window list record, used by WIN_LIST replies and WIN_INFO events. */
typedef struct {
    int32_t  win_id;
    uint32_t type;       /* desk_win_type_t */
    uint32_t state;      /* desk_win_state_t */
    uint32_t flags;      /* effective DESK_WIN_FLAG_* */
    uint32_t epoch;      /* same source as desk_win_configure_t.epoch */
    int32_t  x, y, w, h; /* current content geometry (kept while minimized) */
    uint32_t focused;    /* 1 for the keyboard focus window */
    uint32_t z;          /* z order within the window's layer; the compositing
                          * order is (layer, z) with layer derived from type
                          * (desktop 0 < normal/dialog 1 < panel 2 <
                          * popup/tooltip 3 < notification 4) */
    uint32_t title_len;  /* UTF-8 bytes (no NUL) */
    uint32_t app_id_len; /* UTF-8 bytes (no NUL) */
    uint32_t mapped;     /* 1 when mapped/visible; 0 when MINIMIZED or hidden
                          * by WIN_SHOW(0) */
} desk_win_info_t;
DESK_STATIC_ASSERT(sizeof(desk_win_info_t) == 56, desk_win_info_size);

#define DESK_WIN_LIST_INCLUDE_ALL (1u << 0) /* 0: only mapped (or MINIMIZED) NORMAL/DIALOG
                                               without SKIP_TASKBAR; 1: all mapped (or
                                               MINIMIZED) windows */
#define DESK_WIN_LIST_MAX_COUNT   64u       /* server-side cap for max_count / count */

/* Effective page size for a WIN_LIST max_count request: 0 and values above
 * the cap both mean DESK_WIN_LIST_MAX_COUNT (never an empty page). */
static inline uint32_t desk_win_list_max_count(uint32_t requested) {
    return (requested == 0u || requested > DESK_WIN_LIST_MAX_COUNT)
            ? DESK_WIN_LIST_MAX_COUNT : requested;
}

/* 0x020B WIN_LIST: paginated window list, sorted by (layer, z) ascending
 * (bottom to top; layer is derived from type). Reply: desk_rep_win_list_t
 * followed by count x desk_win_info_t (variable length,
 * DESK_MSG_FLAG_VARIABLE). max_count == 0 means DESK_WIN_LIST_MAX_COUNT;
 * larger values are clamped to DESK_WIN_LIST_MAX_COUNT. */
typedef struct {
    int32_t  start_index;
    uint32_t max_count;   /* 0 or > DESK_WIN_LIST_MAX_COUNT -> DESK_WIN_LIST_MAX_COUNT */
    uint32_t filter;      /* DESK_WIN_LIST_* */
    uint32_t reserved;
} desk_req_win_list_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_list_t) == 16, desk_req_win_list_size);

typedef struct {
    uint32_t total;       /* total windows matching the filter */
    uint32_t count;       /* records in this reply */
    uint32_t reserved[2];
} desk_rep_win_list_t;
DESK_STATIC_ASSERT(sizeof(desk_rep_win_list_t) == 16, desk_rep_win_list_size);

/* 0x020C WIN_SUBSCRIBE: subscribe / unsubscribe to window changes. No reply
 * payload. enable=1 first pushes one DESK_EVT_WIN_INFO with kind=SNAPSHOT
 * (info zeroed), then one WIN_INFO per change. */
typedef struct {
    uint32_t enable;
    uint32_t filter;      /* DESK_WIN_LIST_* */
    uint32_t reserved[2];
} desk_req_win_subscribe_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_subscribe_t) == 16, desk_req_win_subscribe_size);

/* 0x020D WIN_GET_TEXT: fetch a window string (strings are not inlined in the
 * list to avoid truncation). field: 0 = title, 1 = app_id. Reply:
 * desk_rep_win_text_t + len bytes, zero-padded to 8. The server may truncate
 * at runtime to fit the reply buffer; truncation always backs off to a UTF-8
 * character boundary (never splits a multi-byte sequence). */
typedef struct {
    int32_t  win_id;
    uint32_t field;
    uint32_t reserved[2];
} desk_req_win_get_text_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_get_text_t) == 16, desk_req_win_get_text_size);

typedef struct {
    uint32_t len;
    uint32_t reserved;
} desk_rep_win_text_t;
DESK_STATIC_ASSERT(sizeof(desk_rep_win_text_t) == 8, desk_rep_win_text_size);

/* 0x020E WIN_ACTIVATE: restore (if minimized) + map (if hidden by
 * WIN_SHOW(0)) + raise + request focus. Only NORMAL/DIALOG windows may be
 * activated (other types answer DESK_ERR_INVAL; shells use WIN_RAISE for
 * PANEL windows). NO_FOCUS windows may be raised but never take focus. No
 * reply payload. */
typedef struct {
    int32_t  win_id;
    uint32_t flags;       /* 0; reserved */
} desk_req_win_activate_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_activate_t) == 8, desk_req_win_activate_size);

/* 0x020F WIN_REQUEST_CLOSE (v0.3): ask the window's owner to close it, as
 * its close button does (the owner gets DESK_EVT_WIN_CLOSE with `reason` and
 * decides). The sender must own the window or be a shell asking about a
 * NORMAL/DIALOG window. No reply payload. */
typedef struct {
    int32_t  win_id;
    uint32_t reason;      /* DESK_WIN_CLOSE_*; 0 = DESK_WIN_CLOSE_WM */
} desk_req_win_request_close_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_request_close_t) == 8, desk_req_win_request_close_size);

/* 0x0210 WIN_SET_GEOMETRY (v1.0): reposition and/or resize a window.
 * Allowed for a privileged Shell on any NORMAL/DIALOG window, or for a window's
 * own connection on POSITION_FIXED PANEL/POPUP/TOOLTIP surfaces. width/height
 * <= 0 keeps the current dimension. No reply payload. */
typedef struct {
    int32_t  win_id;
    int32_t  x;
    int32_t  y;
    int32_t  width;
    int32_t  height;
    uint32_t flags;       /* 0; reserved */
} desk_req_win_set_geometry_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_set_geometry_t) == 24, desk_req_win_set_geometry_size);

/* 0x0211 WIN_SET_STRUT (v1.0): declare an exclusive edge margin reserved by a
 * PANEL window so deskd computes workarea deterministically. size == 0 or
 * edge == DESK_EDGE_NONE clears the strut. No reply payload. */
typedef struct {
    int32_t  win_id;
    uint32_t edge;        /* DESK_EDGE_NONE/TOP/BOTTOM/LEFT/RIGHT */
    int32_t  size;        /* reserved pixels from that edge */
    uint32_t reserved;
} desk_req_win_set_strut_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_set_strut_t) == 16, desk_req_win_set_strut_size);

/* 0x0212 WIN_SET_PARENT (v1.0): bind transient/modal parent window.
 * parent_win_id <= 0 clears the parent. Cycles are rejected with DESK_ERR_INVAL.
 * No reply payload. */
typedef struct {
    int32_t  win_id;
    int32_t  parent_win_id;
    uint32_t flags;       /* DESK_PARENT_* */
    uint32_t reserved;
} desk_req_win_set_parent_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_set_parent_t) == 16, desk_req_win_set_parent_size);

/* 0x0213 WIN_INTERACTIVE_MOVE (v1.0): start compositor-driven interactive drag
 * for a client-side decorated (CSD) window while primary button/touch is held.
 * No reply payload. */
typedef struct {
    int32_t  win_id;
    uint32_t reserved;
} desk_req_win_interactive_move_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_interactive_move_t) == 8, desk_req_win_interactive_move_size);

/* 0x0214 WIN_INTERACTIVE_RESIZE (v1.0): start compositor-driven interactive
 * resize for a CSD window along `edges` (DESK_EDGE_* bitmask). No reply payload. */
typedef struct {
    int32_t  win_id;
    uint32_t edges;       /* bitmask of DESK_EDGE_TOP/BOTTOM/LEFT/RIGHT */
} desk_req_win_interactive_resize_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_interactive_resize_t) == 8, desk_req_win_interactive_resize_size);

/* 0x0215 WIN_ACK_CONFIGURE (v1.2): acknowledge a DESK_EVT_WIN_CONFIGURE epoch
 * so deskd atomically aligns frame origin & surface replacement without jitter. */
typedef struct {
    int32_t  win_id;
    uint32_t epoch;
} desk_req_win_ack_configure_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_ack_configure_t) == 8, desk_req_win_ack_configure_size);

/* 0x0216 WIN_SET_SIZE_HINTS (v1.2): declare compositor-enforced sizing bounds.
 * Zero values mean "unconstrained" for that dimension/step. */
typedef struct {
    int32_t  win_id;
    int32_t  min_w;
    int32_t  min_h;
    int32_t  max_w;
    int32_t  max_h;
    int32_t  step_w;
    int32_t  step_h;
    uint32_t flags;       /* 0; reserved */
} desk_req_win_set_size_hints_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_set_size_hints_t) == 32, desk_req_win_set_size_hints_size);

/* 0x0217 WIN_SET_BACKDROP (v1.2): declarative compositor-side backdrop blur /
 * acrylic material behind translucent windows (fallback to tint if no blur). */
typedef struct {
    int32_t  win_id;
    uint32_t style;         /* DESK_BACKDROP_* */
    uint32_t radius;        /* blur radius in px (0 = theme default) */
    uint32_t tint_argb;     /* optional translucent tint overlay (0xAARRGGBB) */
    uint32_t corner_radius; /* rounded clip radius in px (0 = window default) */
    uint32_t reserved;
} desk_req_win_set_backdrop_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_set_backdrop_t) == 24, desk_req_win_set_backdrop_size);

/* 0x0218 WIN_SET_REGIONS (v1.2): declare window-local opaque region (for
 * occlusion culling) and/or input-accepting region (click-through outside). */
typedef struct {
    int32_t     win_id;
    uint32_t    flags;        /* DESK_REGION_SET_OPAQUE | DESK_REGION_SET_INPUT */
    uint32_t    opaque_count; /* 0..DESK_REGION_MAX */
    uint32_t    input_count;  /* 0..DESK_REGION_MAX */
    desk_rect_t opaque[DESK_REGION_MAX];
    desk_rect_t input[DESK_REGION_MAX];
} desk_req_win_set_regions_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_set_regions_t) == 144, desk_req_win_set_regions_size);

/* 0x0219 WIN_SET_TRANSFORM (v1.2): orthogonal compositor-side visual transform
 * (translate, scale, opacity) with optional easing. Decouples visual animations
 * (Expose, Dock fly-in, custom fade/pop) from logical window geometry. */
typedef struct {
    int32_t  win_id;
    uint32_t flags;       /* DESK_TRANSFORM_EASE_* | DESK_TRANSFORM_RESET */
    int32_t  tx;          /* visual X offset in px */
    int32_t  ty;          /* visual Y offset in px */
    int32_t  scale_x;     /* 16.16 fixed-point (DESK_FIXED_ONE = 1.0; 0 -> 1.0) */
    int32_t  scale_y;     /* 16.16 fixed-point (DESK_FIXED_ONE = 1.0; 0 -> 1.0) */
    uint32_t opacity;     /* 0..255 (255 = fully opaque) */
    uint32_t duration_ms; /* 0 = immediate; capped by server (e.g. 2000ms) */
} desk_req_win_set_transform_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_set_transform_t) == 32, desk_req_win_set_transform_size);

/* 0x021A SET_WM_POLICY (v1.3, Shell only): configure shell-driven WM policy
 * (Desktop vs Mobile vs Kiosk), chrome stripping, implicit menubar suppression,
 * and optional minimize animation target rect. No reply payload. */
typedef struct {
    uint32_t    mode;         /* DESK_WM_POLICY_* */
    uint32_t    flags;        /* DESK_WM_POLICY_FLAG_* */
    desk_rect_t min_target;   /* valid when DESK_WM_POLICY_FLAG_HAS_MIN_TARGET */
    uint32_t    reserved[2];
} desk_req_set_wm_policy_t;
DESK_STATIC_ASSERT(sizeof(desk_req_set_wm_policy_t) == 32, desk_req_set_wm_policy_size);

/* 0x021B WIN_SET_MIN_TARGET (v1.3, Shell only): bind a per-window screen-space
 * Genie minimize/restore target rect (e.g. the app's exact Dock/Taskbar icon).
 * Passing w <= 0 or h <= 0 clears the per-window override. No reply payload. */
typedef struct {
    int32_t     win_id;
    desk_rect_t rect;
    uint32_t    reserved;
} desk_req_win_set_min_target_t;
DESK_STATIC_ASSERT(sizeof(desk_req_win_set_min_target_t) == 24, desk_req_win_set_min_target_size);

/* 0x0300 POINTER_GRAB: persistent grab (popup menus etc.). While held, all
 * pointer events route to win_id regardless of pointer position. No reply
 * payload. */
typedef struct {
    int32_t win_id;
    uint32_t enable;
} desk_req_pointer_grab_t;
DESK_STATIC_ASSERT(sizeof(desk_req_pointer_grab_t) == 8, desk_req_pointer_grab_size);

/* 0x0301 POINTER_LOCK: relative pointer mode for 3D/immersive apps. While
 * enabled, the pointer is hidden and confined to win_id and POINTER_MOTION
 * events carry relative dx/dy (flags include DESK_EVT_FLAG_LOCKED). No reply
 * payload. */
typedef struct {
    int32_t win_id;
    uint32_t enable;
} desk_req_pointer_lock_t;
DESK_STATIC_ASSERT(sizeof(desk_req_pointer_lock_t) == 8, desk_req_pointer_lock_size);

/* 0x0302 POINTER_WARP: ask the server to move the pointer (display coords).
 * Servers/WMs may deny (DESK_ERR_ACCESS) e.g. while locked. No reply payload. */
typedef struct {
    int32_t x;
    int32_t y;
} desk_req_pointer_warp_t;
DESK_STATIC_ASSERT(sizeof(desk_req_pointer_warp_t) == 8, desk_req_pointer_warp_size);

/* 0x0303 KEY_GRAB (v1.0, Shell only): intercept a global key combination and
 * receive DESK_EVT_GLOBAL_KEY instead of routing it to the focused window. */
typedef struct {
    uint32_t keycode;     /* DESK_KEY_* */
    uint32_t modifiers;   /* DESK_MOD_* bitmask */
    uint32_t enable;      /* 1 = grab, 0 = ungrab */
    uint32_t grab_id;     /* client cookie echoed in DESK_EVT_GLOBAL_KEY */
} desk_req_key_grab_t;
DESK_STATIC_ASSERT(sizeof(desk_req_key_grab_t) == 16, desk_req_key_grab_size);

/* 0x0304 GESTURE_GRAB (v1.0, Shell only): intercept a global system gesture
 * (e.g. edge swipes, multi-finger swipes) and receive DESK_EVT_GESTURE. */
typedef struct {
    uint32_t kind;        /* DESK_GESTURE_* */
    uint32_t fingers;     /* 0 = any finger count */
    uint32_t enable;      /* 1 = grab, 0 = ungrab */
    uint32_t grab_id;     /* client cookie (echoed in gesture reserved/win_id=0) */
} desk_req_gesture_grab_t;
DESK_STATIC_ASSERT(sizeof(desk_req_gesture_grab_t) == 16, desk_req_gesture_grab_size);

/* 0x0305 INJECT_INPUT (v1.2, INPUT_INJECT/Shell): inject synthetic pointer,
 * keyboard or touch input routed through the normal compositor pipeline. */
typedef struct {
    uint32_t kind;        /* DESK_INJECT_* */
    uint32_t flags;       /* 0; reserved */
    int32_t  a;
    int32_t  b;
    int32_t  c;
    int32_t  d;
} desk_req_inject_input_t;
DESK_STATIC_ASSERT(sizeof(desk_req_inject_input_t) == 24, desk_req_inject_input_size);

/* 0x0400 CLIPBOARD_SET: variable-length message (DESK_MSG_FLAG_VARIABLE).
 * Payload: desk_req_clipboard_set_t followed by mime bytes (mime_len, no NUL)
 * and data bytes (data_len). Total message padded to 8 bytes with zeros. */
typedef struct {
    uint32_t mime_len;
    uint32_t data_len;
    uint32_t reserved[2];
} desk_req_clipboard_set_t;
DESK_STATIC_ASSERT(sizeof(desk_req_clipboard_set_t) == 16, desk_req_clipboard_set_size);

/* 0x0401 CLIPBOARD_GET: variable-length request (mime_len + mime bytes).
 * Reply: variable-length desk_rep_clipboard_get_t + mime bytes + data bytes.
 * DESK_ERR_NOSUCH when the mime is not offered. */
typedef struct {
    uint32_t mime_len;
    uint32_t reserved;
} desk_req_clipboard_get_t;
DESK_STATIC_ASSERT(sizeof(desk_req_clipboard_get_t) == 8, desk_req_clipboard_get_size);

typedef struct {
    uint32_t mime_len;
    uint32_t data_len;
    uint32_t reserved[2];
} desk_rep_clipboard_get_t;
DESK_STATIC_ASSERT(sizeof(desk_rep_clipboard_get_t) == 16, desk_rep_clipboard_get_size);

/* 0x0402 DND_START: start an interactive drag from win_id with an inline
 * payload (v0.1: data_len <= DESK_MAX_DND_INLINE, UTF-8 text or uri-list).
 * Variable-length: payload + data bytes, padded to 8. The source receives
 * DESK_EVT_DND_DROP (or LEAVEs) as the drag progresses; no reply payload
 * besides the status. */
typedef struct {
    int32_t win_id;
    uint32_t actions;         /* DESK_DND_ACTION_* offered */
    uint32_t flags;           /* DESK_DND_FLAG_URI_LIST etc. */
    uint32_t data_len;
} desk_req_dnd_start_t;
DESK_STATIC_ASSERT(sizeof(desk_req_dnd_start_t) == 16, desk_req_dnd_start_size);

/* 0x0500 MENU_SET: variable-length app menu model for the connection.
 * Payload: desk_req_menu_set_t followed by item_count items. Each item is
 * desk_menu_item_t (16 bytes) followed by label_len UTF-8 bytes (no NUL),
 * padded with zeros to an 8-byte boundary. id 0 is reserved; children refer
 * to their parent by id (DESK_MENU_ROOT_PARENT for top level). No reply
 * payload. */
typedef struct {
    uint32_t item_count;      /* <= DESK_MAX_MENU_ITEMS */
    uint32_t reserved;
} desk_req_menu_set_t;
DESK_STATIC_ASSERT(sizeof(desk_req_menu_set_t) == 8, desk_req_menu_set_size);

typedef struct {
    uint32_t id;
    uint32_t parent_id;
    uint32_t flags;           /* DESK_MENU_ITEM_* */
    uint32_t label_len;
} desk_menu_item_t;
DESK_STATIC_ASSERT(sizeof(desk_menu_item_t) == 16, desk_menu_item_size);

/* 0x0600 NOTIFY: variable-length notification request:
 * desk_req_notify_t + title UTF-8 + body UTF-8 (lengths without NUL), padded
 * to 8. Reply payload: desk_rep_notify_t. */
typedef struct {
    uint32_t flags;           /* DESK_NOTIFY_FLAG_* */
    uint32_t title_len;
    uint32_t body_len;
    uint32_t reserved;
} desk_req_notify_t;
DESK_STATIC_ASSERT(sizeof(desk_req_notify_t) == 16, desk_req_notify_size);

typedef struct {
    uint32_t notify_id;
    uint32_t reserved;
} desk_rep_notify_t;
DESK_STATIC_ASSERT(sizeof(desk_rep_notify_t) == 8, desk_rep_notify_size);

/* 0x0700 TEXT_INPUT_STATE (v1.0): App reports editable text-field state and
 * window-local cursor rect; deskd translates to display coordinates and
 * forwards DESK_EVT_TEXT_INPUT_STATE to the active IME / Shell provider. */
typedef struct {
    int32_t  win_id;
    uint32_t active;       /* 1 = text input active, 0 = inactive */
    uint32_t purpose;      /* DESK_INPUT_PURPOSE_* */
    uint32_t flags;        /* reserved */
    int32_t  cursor_x;     /* window-local cursor rect */
    int32_t  cursor_y;
    int32_t  cursor_w;
    int32_t  cursor_h;
} desk_req_text_input_state_t;
DESK_STATIC_ASSERT(sizeof(desk_req_text_input_state_t) == 32, desk_req_text_input_state_size);

/* 0x0701 IME_COMMIT (v1.0, IME/Shell only): inject committed UTF-8 text into
 * `win_id` (or current focused window when win_id <= 0) as DESK_EVT_TEXT_INPUT. */
typedef struct {
    int32_t  win_id;
    uint32_t len;          /* <= DESK_MAX_TEXT_INPUT */
    char     text[DESK_MAX_TEXT_INPUT];
} desk_req_ime_commit_t;
DESK_STATIC_ASSERT(sizeof(desk_req_ime_commit_t) == 72, desk_req_ime_commit_size);

/* 0x0702 IME_PREEDIT (v1.0, IME/Shell only): update uncommitted composition
 * text in `win_id` (or current focused window when win_id <= 0). */
typedef struct {
    int32_t  win_id;
    uint32_t len;          /* <= DESK_MAX_IME_PREEDIT */
    int32_t  cursor_begin; /* byte offset in text */
    int32_t  cursor_end;   /* byte offset in text */
    char     text[DESK_MAX_IME_PREEDIT];
} desk_req_ime_preedit_t;
DESK_STATIC_ASSERT(sizeof(desk_req_ime_preedit_t) == 80, desk_req_ime_preedit_size);

/* 0x0703 IME_SET_ACTIVE (v1.3, IME/Shell only): enable/disable routing of
 * physical non-shortcut keyboard events to the active IME connection as
 * DESK_EVT_IME_KEY before they reach the focused window. */
typedef struct {
    uint32_t active;       /* 1 = intercept physical keys for IME, 0 = direct passthrough */
    uint32_t flags;        /* reserved */
} desk_req_ime_set_active_t;
DESK_STATIC_ASSERT(sizeof(desk_req_ime_set_active_t) == 8, desk_req_ime_set_active_size);

/* 0x0800 CAPTURE_FRAME (v1.2, CAPTURE/Shell): capture full display
 * (target_win_id <= 0) or a specific window surface into a freshly allocated
 * SHM segment owned by the caller (caller shmat -> read -> shmdt). Optional
 * max_w/max_h downscales the output (0 = native resolution). */
typedef struct {
    int32_t  target_win_id; /* <= 0 for full display, > 0 for specific window */
    uint32_t display_index;
    uint32_t flags;         /* DESK_CAPTURE_* */
    uint32_t max_w;         /* 0 = native */
    uint32_t max_h;         /* 0 = native */
    uint32_t reserved;
} desk_req_capture_frame_t;
DESK_STATIC_ASSERT(sizeof(desk_req_capture_frame_t) == 24, desk_req_capture_frame_size);

typedef struct {
    int32_t  shm_id;        /* caller attaches via shmat(), detaches via shmdt() */
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t format;        /* DESK_FORMAT_XRGB8888 / DESK_FORMAT_ARGB8888 */
    uint32_t flags;
} desk_rep_capture_frame_t;
DESK_STATIC_ASSERT(sizeof(desk_rep_capture_frame_t) == 24, desk_rep_capture_frame_size);

/* ---- event payloads ------------------------------------------------------- */

/* DELIVERED as the payload of DESK_EVT_WIN_CONFIGURE. */
typedef struct {
    desk_win_configure_t conf;
} desk_evt_win_configure_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_win_configure_t) == 48, desk_evt_win_configure_size);

/* Shared simple event payload: WIN_CLOSE (value = DESK_WIN_CLOSE_*),
 * WIN_FOCUS_IN / WIN_FOCUS_OUT (value = 0), POINTER_LEAVE (value = 0). */
typedef struct {
    int32_t win_id;
    uint32_t value;
} desk_evt_win_simple_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_win_simple_t) == 8, desk_evt_win_simple_size);

/* DESK_EVT_WIN_STATE: emitted when the effective state changes. */
typedef struct {
    int32_t win_id;
    uint32_t state;           /* desk_win_state_t */
    uint32_t epoch;           /* matches the configure epoch it belongs to */
    uint32_t reserved;
} desk_evt_win_state_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_win_state_t) == 16, desk_evt_win_state_size);

/* DESK_EVT_FRAME_DONE: the frame committed with frame_id has been composited
 * (and is visible on the next scanout). presentation_us is a server-side
 * monotonic timestamp in microseconds (0 if unavailable). */
typedef struct {
    int32_t win_id;
    uint32_t frame_id;
    uint32_t presentation_us;
    uint32_t reserved;
} desk_evt_frame_done_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_frame_done_t) == 16, desk_evt_frame_done_size);

/* DESK_EVT_POINTER_ENTER: display coordinates. */
typedef struct {
    int32_t win_id;
    int32_t x;
    int32_t y;
    uint32_t reserved;
} desk_evt_pointer_enter_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_pointer_enter_t) == 16, desk_evt_pointer_enter_size);

/* DESK_EVT_POINTER_MOTION: x/y are display coordinates; dx/dy are relative
 * motion (valid when hdr.flags has DESK_EVT_FLAG_LOCKED; otherwise dx/dy are
 * also filled with the delta for convenience). */
typedef struct {
    int32_t win_id;
    int32_t x;
    int32_t y;
    int32_t dx;
    int32_t dy;
    uint32_t modifiers;
    uint32_t reserved[2];
} desk_evt_pointer_motion_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_pointer_motion_t) == 32, desk_evt_pointer_motion_size);

/* DESK_EVT_POINTER_BUTTON: button = DESK_BTN_* pressed/released, buttons =
 * bitmask of all buttons currently held. */
typedef struct {
    int32_t win_id;
    int32_t x;
    int32_t y;
    uint32_t button;
    uint32_t buttons;
    uint32_t modifiers;
    uint32_t reserved[2];
} desk_evt_pointer_button_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_pointer_button_t) == 32, desk_evt_pointer_button_size);

/* DESK_EVT_POINTER_AXIS: axis = DESK_AXIS_*, value in 1/120 units. */
typedef struct {
    int32_t win_id;
    int32_t x;
    int32_t y;
    uint32_t axis;
    int32_t value;
    uint32_t modifiers;
    uint32_t reserved[2];
} desk_evt_pointer_axis_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_pointer_axis_t) == 32, desk_evt_pointer_axis_size);

/* DESK_EVT_KEY_PRESS / DESK_EVT_KEY_RELEASE: keycode is a USB HID usage
 * (DESK_KEY_*), repeat is 0 for the initial press and 1.. for auto-repeat
 * (press events only). */
typedef struct {
    int32_t win_id;
    uint32_t keycode;
    uint32_t modifiers;
    uint32_t repeat;
    uint32_t reserved[2];
} desk_evt_key_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_key_t) == 24, desk_evt_key_size);

/* DESK_EVT_TEXT_INPUT: len UTF-8 bytes (not NUL-terminated), len <= 64. */
typedef struct {
    int32_t win_id;
    uint32_t len;
    char text[DESK_MAX_TEXT_INPUT];
} desk_evt_text_input_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_text_input_t) == 72, desk_evt_text_input_size);

/* DESK_EVT_TOUCH_DOWN / MOTION / UP / CANCEL: slot is the contact slot
 * (0..DESK_TOUCH_MAX-1), id is a stable per-contact id, pressure 0..1024. */
typedef struct {
    int32_t win_id;
    int32_t slot;
    int32_t id;
    int32_t x;
    int32_t y;
    uint32_t pressure;
    uint32_t reserved[2];
} desk_evt_touch_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_touch_t) == 32, desk_evt_touch_size);

/* DESK_EVT_GESTURE: see input.h for kind/scale/rotation units. */
typedef struct {
    int32_t win_id;
    uint32_t kind;            /* DESK_GESTURE_* */
    int32_t x;
    int32_t y;
    int32_t dx;
    int32_t dy;
    int32_t scale;            /* x1000 */
    int32_t rotation;         /* 1/1000 degree */
    uint32_t fingers;
    uint32_t reserved;
} desk_evt_gesture_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_gesture_t) == 40, desk_evt_gesture_size);

/* DESK_EVT_MENU_COMMAND: user activated app menu item menu_id. */
typedef struct {
    int32_t win_id;
    uint32_t menu_id;
} desk_evt_menu_command_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_menu_command_t) == 8, desk_evt_menu_command_size);

/* DESK_EVT_CLIPBOARD_CHANGE: a new clipboard offer is available. */
typedef struct {
    uint32_t mime_len;        /* <= 64 */
    char mime[64];
    uint32_t reserved;
} desk_evt_clipboard_change_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_clipboard_change_t) == 72, desk_evt_clipboard_change_size);

/* DESK_EVT_DND_ENTER / MOTION / LEAVE / DROP: x/y in display coordinates.
 * ENTER/MOTION carry offered actions and the currently chosen action; LEAVE
 * has action = DESK_DND_ACTION_NONE; DROP has action set and (v0.1) an inline
 * payload up to DESK_MAX_DND_INLINE bytes in data[]. hdr.flags may contain
 * DESK_DND_FLAG_TRUNCATED / DESK_DND_FLAG_URI_LIST. */
typedef struct {
    int32_t win_id;
    int32_t x;
    int32_t y;
    uint32_t actions;
    uint32_t action;
    uint32_t flags;
    uint32_t data_len;
    char data[DESK_MAX_DND_INLINE];
    uint32_t reserved;
} desk_evt_dnd_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_dnd_t) == 96, desk_evt_dnd_size);

/* DESK_EVT_NOTIFICATION_CLICK */
typedef struct {
    uint32_t notify_id;
    uint32_t reserved;
} desk_evt_notification_click_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_notification_click_t) == 8, desk_evt_notification_click_size);

/* DESK_EVT_WIN_INFO (v0.2): window list change, delivered only to subscribed
 * connections. 24 + 64 = 88 <= DESK_EVENT_MAX_SIZE (128). */
#define DESK_WIN_INFO_ADDED    1u
#define DESK_WIN_INFO_REMOVED  2u
#define DESK_WIN_INFO_CHANGED  3u
#define DESK_WIN_INFO_SNAPSHOT 4u /* subscription active; info all zero */
#define DESK_WIN_INFO_RESYNC   5u /* event ring overflowed and was cleared; the
                                  * client must discard its local list and
                                  * re-pull WIN_LIST (info all zero) */
typedef struct {
    uint32_t kind;
    uint32_t reserved;
    desk_win_info_t info;  /* for REMOVED only win_id is valid */
} desk_evt_win_info_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_win_info_t) == 64, desk_evt_win_info_size);

/* DESK_EVT_ERROR: asynchronous error report (e.g. a dropped request). */
typedef struct {
    int32_t code;             /* desk_status_t */
    uint32_t msg_len;         /* <= 64 */
    char msg[64];
} desk_evt_error_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_error_t) == 72, desk_evt_error_size);

/* DESK_EVT_DISPLAY_CHANGED (v1.0): broadcast whenever display mode, rotation,
 * scale or shape changes. 24 + 48 = 72 <= DESK_EVENT_MAX_SIZE (128). */
typedef struct {
    uint32_t display_index;
    uint32_t changed_mask;    /* DESK_DISPLAY_CHG_* */
    uint32_t width;
    uint32_t height;
    desk_rotation_t rotation;
    uint32_t scale;           /* x1000 */
    desk_rect_t safe;         /* updated safe area in logical display coords */
    uint32_t shape_type;      /* desk_shape_type_t */
    uint32_t reserved;
} desk_evt_display_changed_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_display_changed_t) == 48, desk_evt_display_changed_size);

/* DESK_EVT_IME_PREEDIT (v1.0): composition text delivered to focused window.
 * 24 + 80 = 104 <= DESK_EVENT_MAX_SIZE (128). */
typedef struct {
    int32_t  win_id;
    uint32_t len;             /* <= DESK_MAX_IME_PREEDIT */
    int32_t  cursor_begin;
    int32_t  cursor_end;
    char     text[DESK_MAX_IME_PREEDIT];
} desk_evt_ime_preedit_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_ime_preedit_t) == 80, desk_evt_ime_preedit_size);

/* DESK_EVT_GLOBAL_KEY (v1.0): delivered to Shell holding matching KEY_GRAB.
 * 24 + 16 = 40 <= DESK_EVENT_MAX_SIZE (128). */
typedef struct {
    uint32_t grab_id;
    uint32_t keycode;
    uint32_t modifiers;
    uint32_t pressed;         /* 1 = press, 0 = release */
} desk_evt_global_key_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_global_key_t) == 16, desk_evt_global_key_size);

/* DESK_EVT_TEXT_INPUT_STATE (v1.0): delivered to IME / Shell provider.
 * Cursor rectangle is in display coordinates. 24 + 32 = 56 <= 128. */
typedef struct {
    int32_t  win_id;
    uint32_t active;
    uint32_t purpose;
    uint32_t flags;
    int32_t  cursor_x;
    int32_t  cursor_y;
    int32_t  cursor_w;
    int32_t  cursor_h;
} desk_evt_text_input_state_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_text_input_state_t) == 32, desk_evt_text_input_state_size);

/* DESK_EVT_IME_KEY (v1.3): physical key intercepted for the active IME engine.
 * 24 + 24 = 48 <= DESK_EVENT_MAX_SIZE (128). */
typedef struct {
    int32_t  win_id;          /* currently focused target window */
    uint32_t keycode;         /* USB HID Usage Page 0x07 */
    uint32_t modifiers;       /* DESK_MOD_* */
    uint32_t pressed;         /* 1 = press, 0 = release */
    uint32_t ascii;           /* printable US ASCII byte (0x20..0x7E) or 0 */
    uint32_t reserved;
} desk_evt_ime_key_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_ime_key_t) == 24, desk_evt_ime_key_size);

/* DESK_EVT_DISPLAY_POWER (v1.2): broadcast when display power changes.
 * 24 + 16 = 40 <= 128. */
typedef struct {
    uint32_t display_index;
    uint32_t power_state;     /* DESK_POWER_* */
    uint32_t reason;          /* 0 = client/shell, 1 = dev_cmd/powerd */
    uint32_t reserved;
} desk_evt_display_power_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_display_power_t) == 16, desk_evt_display_power_size);

/* DESK_EVT_THEME_CHANGED (v1.2): broadcast when system theme / color scheme changes.
 * 24 + 16 = 40 <= 128. */
typedef struct {
    uint32_t generation;      /* monotonically increasing theme generation */
    uint32_t color_scheme;    /* DESK_COLOR_SCHEME_LIGHT / DARK */
    uint32_t accent_argb;     /* active accent color (0xAARRGGBB) */
    uint32_t reserved;
} desk_evt_theme_changed_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_theme_changed_t) == 16, desk_evt_theme_changed_size);

/* DESK_EVT_INSETS_CHANGED (v1.3): broadcast when safe-area or software keyboard
 * insets change. 24 + 32 = 56 <= 128. */
typedef struct {
    uint32_t display_index;
    uint32_t flags;           /* DESK_INSETS_FLAG_* */
    int32_t  safe_top;
    int32_t  safe_bottom;
    int32_t  safe_left;
    int32_t  safe_right;
    int32_t  keyboard_height;
    uint32_t keyboard_anim_ms;
} desk_evt_insets_changed_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_insets_changed_t) == 32, desk_evt_insets_changed_size);

/* DESK_EVT_WIN_LIFECYCLE (v1.3): delivered to a window owner when its lifecycle
 * state transitions (active / inactive / background / suspended). 24 + 16 = 40 <= 128. */
typedef struct {
    int32_t  win_id;
    uint32_t state;           /* DESK_LIFECYCLE_* */
    uint32_t reason;          /* DESK_LIFECYCLE_REASON_* */
    uint32_t reserved;
} desk_evt_win_lifecycle_t;
DESK_STATIC_ASSERT(sizeof(desk_evt_win_lifecycle_t) == 16, desk_evt_win_lifecycle_size);

/* ---- event record ---------------------------------------------------------
 * One fixed-stride record in the client event ring (transport.h). The union
 * holds the payload of the event type in hdr.type; unused bytes are zero.
 */
typedef union {
    desk_evt_win_configure_t     win_configure;
    desk_evt_win_simple_t        win_simple;
    desk_evt_win_state_t         win_state;
    desk_evt_win_info_t          win_info;
    desk_evt_display_changed_t   display_changed;
    desk_evt_display_power_t     display_power;
    desk_evt_theme_changed_t     theme_changed;
    desk_evt_insets_changed_t    insets_changed;
    desk_evt_win_lifecycle_t     win_lifecycle;
    desk_evt_frame_done_t        frame_done;
    desk_evt_pointer_enter_t     pointer_enter;
    desk_evt_pointer_motion_t    pointer_motion;
    desk_evt_pointer_button_t    pointer_button;
    desk_evt_pointer_axis_t      pointer_axis;
    desk_evt_key_t               key;
    desk_evt_text_input_t        text_input;
    desk_evt_ime_preedit_t       ime_preedit;
    desk_evt_touch_t             touch;
    desk_evt_gesture_t           gesture;
    desk_evt_global_key_t        global_key;
    desk_evt_text_input_state_t  text_input_state;
    desk_evt_ime_key_t           ime_key;
    desk_evt_menu_command_t      menu_command;
    desk_evt_clipboard_change_t  clipboard_change;
    desk_evt_dnd_t               dnd;
    desk_evt_notification_click_t notification_click;
    desk_evt_error_t             error;
} desk_evt_payload_t;

typedef struct {
    desk_msg_hdr_t hdr;
    desk_evt_payload_t u;
} desk_event_t;

DESK_STATIC_ASSERT(sizeof(desk_event_t) <= DESK_EVENT_MAX_SIZE, desk_event_size);

/* ---- protocol helper functions (src/desk_protocol.c) --------------------- */

/* Fill a header. Sets magic, type, flags=0, size, seq, status=0, reserved=0. */
void desk_msg_hdr_init(desk_msg_hdr_t* hdr, uint16_t type, uint32_t seq, uint32_t size);

/* Validate a received message buffer:
 *   - len >= 24, magic correct, hdr.size == len, len % 8 == 0,
 *     len <= DESK_MAX_MSG_SIZE;
 *   - for known fixed-size request/reply/event types, size must equal
 *     24 + exact payload size;
 *   - variable-length and unknown types only get the structural checks.
 * Returns DESK_OK or DESK_ERR_INVAL / DESK_ERR_TOOBIG. */
int32_t desk_msg_validate(const void* buf, uint32_t len);

/* Expected payload size (excluding header) for a fixed-size request type
 * (0x0001..0x7FFF): >0 fixed, 0 variable-length, -1 unknown type. */
int32_t desk_req_payload_size(uint16_t type);

/* Expected payload size for a fixed-size event type (0x8000..0xFFFF):
 * >0 fixed, 0 variable/unknown, -1 not an event type. */
int32_t desk_evt_payload_size(uint16_t type);

/* Expected reply payload size for a request type:
 * >0 fixed reply payload, 0 empty/variable reply, -1 unknown. */
int32_t desk_rep_payload_size(uint16_t req_type);

/* Version negotiation: compatible iff same major. Returns the negotiated
 * version ((major<<16)|min(minor_a, minor_b)), or 0 when incompatible. */
bool desk_version_compatible(uint32_t a, uint32_t b);
uint32_t desk_version_negotiate(uint32_t ours, uint32_t theirs);

/* True when capabilities `caps` include every bit in `need`. */
bool desk_caps_have(uint32_t caps, uint32_t need);

/* UTF-8-safe truncation length: returns the largest n <= min(strlen(s),
 * max_len) such that s[0..n) ends on a UTF-8 character boundary (never cuts
 * a multi-byte sequence in half). Returns 0 when max_len cuts the first
 * character. */
uint32_t desk_utf8_truncate_len(const char* s, uint32_t max_len);

/* Type class helpers. */
static inline bool desk_msg_is_reply(const desk_msg_hdr_t* h) {
    return (h->flags & DESK_MSG_FLAG_REPLY) != 0;
}
static inline bool desk_msg_is_event(const desk_msg_hdr_t* h) {
    return h->type >= 0x8000u;
}

#ifdef __cplusplus
}
#endif

#endif /* DESK_PROTOCOL_H */
