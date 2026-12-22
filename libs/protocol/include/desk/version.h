/* Desk Protocol v1.0 — version, capabilities, limits and status codes.
 *
 * This header is the single source of truth for the protocol revision and
 * the numeric constants shared by deskd, the WM policy process, the shell
 * and every client. It is freestanding C11 (stdint.h only) so the same file
 * can be consumed by C, C++ and bindgen-based generators.
 */
#ifndef DESK_VERSION_H
#define DESK_VERSION_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- protocol version ---------------------------------------------------
 * Encoded as (major << 16) | minor. Compatibility rule: a client and a server
 * may talk iff their major numbers are equal; the effective minor is
 * min(client, server) and neither side may use a message introduced after the
 * effective minor.
 * v1.0 is major 1, minor 0 -> 0x00010000.
 */
#define DESK_VERSION_MAJOR      1
#define DESK_VERSION_MINOR      3
#define DESK_VERSION            (((uint32_t)(DESK_VERSION_MAJOR) << 16) | (uint32_t)(DESK_VERSION_MINOR))
#define DESK_VERSION_V1_0       0x00010000u
#define DESK_VERSION_V1_1       0x00010001u
#define DESK_VERSION_V1_2       0x00010002u
#define DESK_VERSION_V1_3       0x00010003u
#define DESK_VERSION_MAJOR_OF(v) (((uint32_t)(v) >> 16) & 0xFFFFu)
#define DESK_VERSION_MINOR_OF(v) ((uint32_t)(v) & 0xFFFFu)

/* ---- server capabilities -------------------------------------------------
 * Reported in the HELLO reply. A capability bit means the server implements
 * the corresponding optional behaviour; a client MUST NOT send requests that
 * depend on a capability the server did not report.
 */
#define DESK_CAP_DISPLAY_SHAPE      (1u << 0)  /* display descriptor carries a shape field (rect or non-rect) */
#define DESK_CAP_ROUND_DISPLAY      (1u << 1)  /* compositor clips output/hit-test to round display */
#define DESK_CAP_ROUNDED_RECT       (1u << 2)  /* DESK_SHAPE_ROUNDED_RECT supported */
#define DESK_CAP_FRAME_DONE         (1u << 3)  /* DESK_EVT_FRAME_DONE is emitted per committed frame */
#define DESK_CAP_POINTER_LOCK       (1u << 4)  /* DESK_REQ_POINTER_LOCK supported */
#define DESK_CAP_POINTER_GRAB       (1u << 5)  /* DESK_REQ_POINTER_GRAB supported */
#define DESK_CAP_TOUCH              (1u << 6)  /* raw touch events delivered (per DESK_CONN_FLAG_WANT_TOUCH) */
#define DESK_CAP_GESTURES           (1u << 7)  /* DESK_EVT_GESTURE delivered */
#define DESK_CAP_DRAG_DROP          (1u << 8)  /* DnD request + events supported */
#define DESK_CAP_APP_MENU           (1u << 9)  /* app menu model + DESK_EVT_MENU_COMMAND supported */
#define DESK_CAP_CLIPBOARD_MIME     (1u << 10) /* clipboard with mime types */
#define DESK_CAP_IME_PREEDIT        (1u << 11) /* DESK_REQ_IME_PREEDIT + DESK_EVT_IME_PREEDIT supported */
#define DESK_CAP_MULTI_DISPLAY      (1u << 12) /* multiple displays (>1) supported */
#define DESK_CAP_GPU_BUFFER_SHARING (1u << 13) /* reserved for DMA-BUF / GPU surface sharing */
#define DESK_CAP_NOTIFICATIONS      (1u << 14) /* DESK_REQ_NOTIFY supported */
#define DESK_CAP_SHARED_MEM_SURFACE (1u << 15) /* surfaces are shm-backed */
/* v0.2 capabilities */
#define DESK_CAP_WIN_LIST           (1u << 16) /* WIN_LIST / WIN_GET_TEXT */
#define DESK_CAP_WIN_SUBSCRIBE      (1u << 17) /* WIN_SUBSCRIBE + DESK_EVT_WIN_INFO */
#define DESK_CAP_WIN_ACTIVATE       (1u << 18) /* WIN_ACTIVATE */
/* v0.3 capabilities */
#define DESK_CAP_WIN_REQUEST_CLOSE  (1u << 19) /* WIN_REQUEST_CLOSE */
/* v1.0 capabilities */
#define DESK_CAP_SHELL_WM           (1u << 20) /* explicit SHELL role, WIN_SET_GEOMETRY, managed state/flags, WIN_SET_STRUT */
#define DESK_CAP_CSD_INTERACTIVE    (1u << 21) /* WIN_INTERACTIVE_MOVE / WIN_INTERACTIVE_RESIZE */
#define DESK_CAP_GLOBAL_GRAB        (1u << 22) /* KEY_GRAB / GESTURE_GRAB + DESK_EVT_GLOBAL_KEY */
#define DESK_CAP_DISPLAY_HOTPLUG    (1u << 23) /* SET_DISPLAY_CONFIG + DESK_EVT_DISPLAY_CHANGED */
#define DESK_CAP_IME                (1u << 24) /* TEXT_INPUT_STATE + IME_COMMIT bidirectional IME channel */
#define DESK_CAP_WIN_PARENT         (1u << 25) /* WIN_SET_PARENT transient/modal hierarchy */
/* v1.1 capabilities: Subsurface, zero-copy Swapchain, hardware G2D/GPU offload */
#define DESK_CAP_SUBSURFACE         (1u << 26) /* SUBSURFACE_CREATE / SET_RECT / SET_SURFACE / DESTROY */
#define DESK_CAP_SWAPCHAIN          (1u << 27) /* DESK_SURFACE_FLAG_DOUBLE_BUFFER zero-copy ping-pong */
#define DESK_CAP_G2D_ACCEL          (1u << 28) /* /dev/g2d hardware 2D/3D blit/scale/GPU query */

/* v1.2 extended 64-bit capability word (server_caps_hi / client_caps_hi in HELLO).
 * Expanding into the reserved 32-bit HELLO slot preserves exact wire struct sizes
 * while giving 32 additional orthogonal capability bits without bumping major. */
#define DESK_CAP2_DISPLAY_POWER     (1u << 0)  /* SET_DISPLAY_POWER + DESK_EVT_DISPLAY_POWER */
#define DESK_CAP2_ATOMIC_CONFIGURE  (1u << 1)  /* WIN_ACK_CONFIGURE jitter-free resize sync */
#define DESK_CAP2_SIZE_HINTS        (1u << 2)  /* WIN_SET_SIZE_HINTS min/max/step constraints */
#define DESK_CAP2_BACKDROP_BLUR     (1u << 3)  /* WIN_SET_BACKDROP compositor frosted glass */
#define DESK_CAP2_WIN_REGIONS       (1u << 4)  /* WIN_SET_REGIONS opaque culling & input passthrough */
#define DESK_CAP2_INPUT_INJECT      (1u << 5)  /* INJECT_INPUT privileged virtual input */
#define DESK_CAP2_SCREEN_CAPTURE    (1u << 6)  /* CAPTURE_FRAME display/window SHM capture */
#define DESK_CAP2_THEME_EVENTS      (1u << 7)  /* DESK_EVT_THEME_CHANGED appearance broadcast */
#define DESK_CAP2_WIN_TRANSFORM     (1u << 8)  /* WIN_SET_TRANSFORM visual opacity/translate/scale + easing */
/* v1.3 capabilities: protocol-native theme RPC, shell WM policy, phased
 * gestures, safe-area/IME insets, window lifecycle & strict permission checks */
#define DESK_CAP2_THEME_RPC         (1u << 9)  /* SET_THEME / GET_THEME RPC (no /tmp polling) */
#define DESK_CAP2_WM_POLICY         (1u << 10) /* SET_WM_POLICY shell placement/chrome/minimize policy */
#define DESK_CAP2_GESTURE_PHASES    (1u << 11) /* BEGIN/UPDATE/END/CANCEL gesture phases + touch cancel */
#define DESK_CAP2_INSETS            (1u << 12) /* SET_INSETS + DESK_EVT_INSETS_CHANGED (safe area & IME) */
#define DESK_CAP2_APP_LIFECYCLE     (1u << 13) /* DESK_EVT_WIN_LIFECYCLE active/inactive/background/suspended */
#define DESK_CAP2_STRICT_PERMS      (1u << 14) /* strict SHELL/CAPTURE/INPUT_INJECT & PANEL creation checks */

#define DESK_CAP2_ALL_V12 ( \
    DESK_CAP2_DISPLAY_POWER | DESK_CAP2_ATOMIC_CONFIGURE | \
    DESK_CAP2_SIZE_HINTS | DESK_CAP2_BACKDROP_BLUR | \
    DESK_CAP2_WIN_REGIONS | DESK_CAP2_INPUT_INJECT | \
    DESK_CAP2_SCREEN_CAPTURE | DESK_CAP2_THEME_EVENTS | \
    DESK_CAP2_WIN_TRANSFORM)

#define DESK_CAP2_ALL_V13 ( \
    DESK_CAP2_ALL_V12 | DESK_CAP2_THEME_RPC | DESK_CAP2_WM_POLICY | \
    DESK_CAP2_GESTURE_PHASES | DESK_CAP2_INSETS | \
    DESK_CAP2_APP_LIFECYCLE | DESK_CAP2_STRICT_PERMS)

#define DESK_CAP_ALL_V01 ( \
    DESK_CAP_DISPLAY_SHAPE | DESK_CAP_ROUND_DISPLAY | DESK_CAP_ROUNDED_RECT | \
    DESK_CAP_FRAME_DONE | DESK_CAP_POINTER_LOCK | DESK_CAP_POINTER_GRAB | \
    DESK_CAP_TOUCH | DESK_CAP_GESTURES | DESK_CAP_DRAG_DROP | DESK_CAP_APP_MENU | \
    DESK_CAP_CLIPBOARD_MIME | DESK_CAP_NOTIFICATIONS | DESK_CAP_SHARED_MEM_SURFACE)
#define DESK_CAP_ALL_V02 ( \
    DESK_CAP_ALL_V01 | DESK_CAP_WIN_LIST | DESK_CAP_WIN_SUBSCRIBE | \
    DESK_CAP_WIN_ACTIVATE)
#define DESK_CAP_ALL_V03 (DESK_CAP_ALL_V02 | DESK_CAP_WIN_REQUEST_CLOSE)
#define DESK_CAP_ALL_V10 ( \
    DESK_CAP_ALL_V03 | DESK_CAP_IME_PREEDIT | DESK_CAP_SHELL_WM | \
    DESK_CAP_CSD_INTERACTIVE | DESK_CAP_GLOBAL_GRAB | \
    DESK_CAP_DISPLAY_HOTPLUG | DESK_CAP_IME | DESK_CAP_WIN_PARENT)
#define DESK_CAP_ALL_V11 ( \
    DESK_CAP_ALL_V10 | DESK_CAP_SUBSURFACE | DESK_CAP_SWAPCHAIN | \
    DESK_CAP_G2D_ACCEL | DESK_CAP_GPU_BUFFER_SHARING)

/* ---- limits --------------------------------------------------------------
 * Hard protocol limits. Servers may enforce smaller per-connection limits;
 * they report the effective ones in the HELLO reply (max_windows,
 * max_surfaces) and reject requests beyond them with DESK_ERR_LIMIT.
 */
#define DESK_MAX_DISPLAYS        4
#define DESK_MAX_WINDOWS         32     /* per connection */
#define DESK_MAX_SURFACES        64     /* per connection */
#define DESK_MAX_SUBSURFACES     64     /* per server */
#define DESK_DAMAGE_MAX          8      /* damage rects per SURFACE_COMMIT */
#define DESK_REGION_MAX          4      /* rects per opaque/input region (v1.2) */
#define DESK_MAX_TITLE           128    /* bytes incl. NUL in requests, NUL-terminated UTF-8 */
#define DESK_MAX_APP_ID          64
#define DESK_MAX_THEME_NAME      64     /* v1.3: theme identifier bytes incl. NUL */
#define DESK_MAX_MENU_DEPTH      4
#define DESK_MAX_MENU_ITEMS      64
#define DESK_MAX_CLIPBOARD       4096   /* bytes of clipboard data */
#define DESK_MAX_TEXT_INPUT      64     /* bytes of UTF-8 in one TEXT_INPUT / IME_COMMIT */
#define DESK_MAX_IME_PREEDIT     64     /* bytes of UTF-8 in one IME_PREEDIT */
#define DESK_MAX_DND_INLINE      64     /* bytes of inline DnD payload */
#define DESK_MAX_KEY_GRABS       32     /* global key grabs per server */
#define DESK_MAX_GESTURE_GRABS   16     /* global gesture grabs per server */
#define DESK_MAX_MSG_SIZE        8192   /* hard cap for one request/reply message (bytes) */
#define DESK_EVENT_MAX_SIZE      128    /* one event slot in the client event ring (bytes) */
#define DESK_EVT_RING_MIN_SLOTS  64     /* server allocates at least this many slots */

/* ---- pixel formats -------------------------------------------------------
 * Surfaces are DESK_FORMAT_ARGB8888 in v0.1: one uint32_t per pixel, native
 * little-endian, 0xAARRGGBB, alpha in the high byte, premultiplied alpha as
 * in EwokOS' libgraph (argb(a,r,g,b) = a<<24|r<<16|g<<8|b). The scanout
 * framebuffer is DESK_FORMAT_XRGB8888; a compositor converts.
 */
#define DESK_FORMAT_XRGB8888     1u
#define DESK_FORMAT_ARGB8888     2u
#define DESK_FORMAT_RGB565       3u     /* reserved; not accepted in v0.1 requests */
#define DESK_FORMAT_NV12         4u     /* v1.1: Y plane (w*h) + interleaved UV plane (w*h/2) */

/* ---- status codes --------------------------------------------------------
 * Returned in desk_msg_hdr_t.status of every reply. Non-negative values are
 * message-specific success codes (0 = DESK_OK); negative values are errors.
 */
typedef int32_t desk_status_t;

#define DESK_OK              0
#define DESK_ERR_INVAL      (-1)   /* malformed message / bad argument */
#define DESK_ERR_NOMEM      (-2)   /* server out of memory or shm segments */
#define DESK_ERR_NOSUCH     (-3)   /* no such window/surface/display/mime */
#define DESK_ERR_BUSY       (-4)   /* resource busy */
#define DESK_ERR_AGAIN      (-5)   /* try again later (backpressure) */
#define DESK_ERR_VERSION    (-6)   /* incompatible protocol major */
#define DESK_ERR_NOTSUP     (-7)   /* message or capability not supported */
#define DESK_ERR_ACCESS     (-8)   /* operation not permitted for this connection */
#define DESK_ERR_TOOBIG     (-9)   /* payload exceeds protocol limit */
#define DESK_ERR_STATE      (-10)  /* object not in a state that allows this */
#define DESK_ERR_CLOSED     (-11)  /* connection/object already closed */
#define DESK_ERR_LIMIT      (-12)  /* per-connection/window limit reached */

/* ---- helper macros ------------------------------------------------------- */

/* Compile-time size check usable in C11 and C++11. Every wire struct has one
 * so a header edit can never silently change a payload size.
 */
#if defined(__cplusplus)
#define DESK_STATIC_ASSERT(cond, name) static_assert((cond), #name)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define DESK_STATIC_ASSERT(cond, name) _Static_assert((cond), #name)
#else
#define DESK_STATIC_ASSERT(cond, name) typedef char desk_static_assert_##name[(cond) ? 1 : -1]
#endif

#if defined(__GNUC__) || defined(__clang__)
#define DESK_MB() __sync_synchronize()
#else
#define DESK_MB() ((void)0)
#endif

#ifdef __cplusplus
}
#endif

#endif /* DESK_VERSION_H */
