/* xdeskd — Modular X-to-Desk Compatibility Bridge (/dev/x -> /dev/desk).
 *
 * Allows unmodified EwokOS libx / x++ / Widget applications (xtheme, xwm_theme,
 * xterm, calculator, clock, calendar, xeyes, xfinder, ...) to run natively as
 * first-class windows composited by deskd inside the modern EwokOS shell.
 *
 * Architecture:
 *   - Mounts /dev/x as a multi-task vdevice (same ABI as legacy xserverd).
 *   - Connects to /dev/desk as a regular libdesk client (zero raw hardware access).
 *   - TRUE ZERO-COPY frame handoff: publishes desk_surface_t.shm_id directly as
 *     xinfo->ws_g_shm_id so legacy X apps paint straight into Desk surfaces with
 *     zero per-frame memcpy and half the SHM footprint.
 *   - VSync-paced release: commits on update_requested==1, wakes parked painter
 *     on DESK_EVT_FRAME_DONE (with bounded timeout fallback if hidden/occluded).
 */
#ifndef XDESKD_H
#define XDESKD_H

#include <stdbool.h>
#include <stdint.h>
#include <pthread.h>

#include <ewoksys/ewokdef.h>
#include <graph/graph.h>
#include <x/xcntl.h>
#include <x/xevent.h>
#include <x/xtheme.h>

#include <desk/client.h>

#ifdef __cplusplus
extern "C" {
#endif

#define XDESKD_MAX_WINS          64
#define XDESKD_COMMIT_TIMEOUT_MS 200u
#define XDESKD_CLICK_SLOP_PX     6
#define XDESKD_DBLCLICK_MS       380u

typedef struct xbridge_win {
    int32_t fd;                 /* vdevice fd from open("/dev/x") */
    int32_t from_pid;           /* thread/task pid that opened this fd */
    int32_t main_pid;           /* root process pid (for event pool & reap) */
    uint32_t main_pid_uuid;     /* liveness token for dead-client cleanup */

    int32_t xinfo_shm_id;       /* shm id of client-created xinfo_t */
    xinfo_t* xinfo;             /* shmat() mapping of xinfo_t */

    /* Desk compositor resources (zero-copy: xinfo->ws_g_shm_id == surf.shm_id) */
    desk_surface_t surf;
    int32_t desk_win_id;
    desk_win_configure_t conf;
    bool mapped;                /* last desk_win_show state */
    bool in_flight;             /* waiting for DESK_EVT_FRAME_DONE */
    uint64_t commit_ms;         /* timestamp of in-flight commit */

    /* Cached metadata to avoid redundant Desk IPC calls */
    char last_title[XWIN_TITLE_MAX];
    uint32_t last_style;
    bool last_alpha;

    /* Per-window pointer gesture tracking (DOWN -> DRAG / CLICK / DBLCLICK) */
    bool btn_down;
    uint32_t down_btn;
    int32_t down_x;
    int32_t down_y;
    bool dragged;
    uint64_t last_click_ms;
    int32_t last_click_x;
    int32_t last_click_y;

    struct xbridge_win* prev;
    struct xbridge_win* next;
} xbridge_win_t;

typedef struct xbridge {
    pthread_mutex_t lock;
    desk_conn_t* conn;
    desk_display_t disp;
    grect_t desktop_rect;       /* safe work area reported to X clients */

    xbridge_win_t* win_head;
    xbridge_win_t* win_tail;
    xbridge_win_t* focus_win;
    xbridge_win_t* popup_grab;

    /* Global pointer position cached for X_DCNTL_GET_POINTER (e.g. xeyes) */
    int32_t ptr_x;
    int32_t ptr_y;

    /* Active X & XWM themes served via X_DCNTL_*_THEME */
    x_theme_t theme;
    xwm_theme_t xwm_theme;
    bool hidpi;
    float hidpi_scale;
} xbridge_t;

/* Window lookup & lifecycle helpers implemented in xdeskd.c */
xbridge_win_t* xbridge_find_by_fd(xbridge_t* b, int32_t fd, int32_t from_pid);
xbridge_win_t* xbridge_find_by_desk_win(xbridge_t* b, int32_t desk_win_id);
xbridge_win_t* xbridge_find_by_name(xbridge_t* b, const char* name);
void xbridge_push_event(xbridge_t* b, xbridge_win_t* win, xevent_t* ev);
void xbridge_release_painter(xbridge_win_t* win);
void xbridge_broadcast_theme_repaint(xbridge_t* b);

#ifdef __cplusplus
}
#endif

#endif
