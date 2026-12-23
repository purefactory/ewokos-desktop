/* desk_policy.h — Freestanding C11 permission checks, display scale/rotation,
 * WM policy, work-area calculation, and phased multi-touch gesture recognizer.
 *
 * Zero EwokOS kernel dependencies so the exact same implementation runs in
 * deskd on aarch64 and in host unit tests (`tests/test_deskd_core.c`).
 */
#ifndef DESK_POLICY_H
#define DESK_POLICY_H

#include <stdbool.h>
#include <stdint.h>
#include "desk/protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Strict Role & Permission Checks (v1.3) ------------------------------- */

/* Verify whether a client process (uid + kernel-recorded cmdline) is trusted
 * to claim privileged Desk Protocol roles. Under EwokOS cap.json, boot scripts
 * run as uid 1 / -1 (sys), so sys uid alone NEVER grants shell privilege to
 * user apps under /apps/ or isolated /bin/nsh app processes. */
bool desk_perm_is_trusted_client(int32_t uid, const char* cmd);

/* Verify whether a COW-forked `/bin/nsh --zygote` child matches the exact
 * `(pid, uuid)` registered by Zygote for its single `--shell` instance. */
bool desk_perm_is_trusted_zygote_shell(int32_t uid, const char* cmd,
                                       int32_t pid, uint32_t uuid,
                                       int32_t shell_pid, uint32_t shell_uuid);

/* Mask requested HELLO connection flags based on process privilege. */
uint32_t desk_perm_grant_hello_flags(bool is_privileged, uint32_t req_flags);

/* Strict shell check: ONLY explicit DESK_CONN_FLAG_SHELL granted at HELLO.
 * Owning a PANEL window NEVER implicitly elevates a connection to shell. */
bool desk_perm_is_shell(bool hello_ok, uint32_t conn_flags);

/* Separate explicit roles: CAPTURE and INPUT_INJECT must be requested & granted
 * independently of SHELL. */
bool desk_perm_can_capture(bool hello_ok, uint32_t conn_flags);
bool desk_perm_can_inject(bool hello_ok, uint32_t conn_flags);
bool desk_perm_can_ime(bool hello_ok, uint32_t conn_flags);

/* Window creation permission check: PANEL, DESKTOP, and NOTIFICATION windows
 * require the SHELL role (unprivileged clients receive DESK_ERR_ACCESS). */
bool desk_perm_can_create_win(bool hello_ok, uint32_t conn_flags, uint32_t win_type);

/* ---- Display Scale & Coordinate Rotation ---------------------------------- */

/* Compute default HiDPI scale in milli-units (1000=1.0x, 2000=2.0x, 3000=3.0x).
 * Phone-class high-DPI displays (e.g. 1260x2736 -> 3.0x = 420x912 pt) get 3.0x
 * so touch targets and UI typography land in standard mobile logical points. */
uint32_t desk_default_scale_for_mode(int32_t w, int32_t h);

/* Convert logical points (pt) to physical pixels at `scale_milli` (min 1 px). */
int32_t desk_pt_to_px(int32_t pt, uint32_t scale_milli);

/* Map physical panel coordinates (px, py) in [0..phys_w) x [0..phys_h) into
 * post-rotation logical display coordinates (lx, ly). */
void desk_rotate_point_phys_to_logical(desk_rotation_t rot,
        int32_t phys_w, int32_t phys_h, int32_t px, int32_t py,
        int32_t* out_lx, int32_t* out_ly);

/* Map a logical-space damage rectangle into physical panel coordinates
 * [0..phys_w) x [0..phys_h) matching sync_cpu_fb_to_disp(). Returns false if
 * the clamped physical rectangle is empty. */
bool desk_rotate_rect_logical_to_phys(desk_rotation_t rot,
        int32_t phys_w, int32_t phys_h, const desk_rect_t* log_rect,
        desk_rect_t* out_phys);

/* ---- Shell WM Policy & Work Area ------------------------------------------ */

typedef struct {
    uint32_t    mode;       /* DESK_WM_POLICY_DESKTOP / MOBILE / KIOSK */
    uint32_t    flags;      /* DESK_WM_POLICY_FLAG_* */
    desk_rect_t min_target; /* valid when DESK_WM_POLICY_FLAG_HAS_MIN_TARGET */
} desk_wm_policy_t;

void desk_wm_policy_default(desk_wm_policy_t* p);

/* Effective window flags combining client request, window type, and WM policy. */
uint32_t desk_policy_effective_flags(const desk_wm_policy_t* policy,
        uint32_t win_type, uint32_t req_flags);

typedef struct {
    uint32_t edge;     /* DESK_EDGE_NONE/TOP/BOTTOM/LEFT/RIGHT */
    int32_t  size;     /* explicit strut pixels when edge != NONE */
    int32_t  x, y, w, h; /* panel geometry fallback when edge == NONE */
} desk_panel_strut_t;

/* Deterministic work-area calculation from display safe rect, active panels,
 * and WM policy. Honors explicit struts and only applies implicit fallback
 * menubar reservation in DESKTOP mode without NO_IMPLICIT_MENUBAR. */
desk_rect_t desk_policy_work_area(const desk_rect_t* safe,
        const desk_panel_strut_t* panels, uint32_t panel_count,
        int32_t default_menubar_h, const desk_wm_policy_t* policy);

/* ---- Phased Multi-Touch Gesture Recognizer (v1.3) ------------------------- */

#define DESK_GESTURE_EMIT_MAX 4

typedef struct {
    uint32_t kind;
    uint32_t phase;      /* DESK_GESTURE_PHASE_* */
    int32_t  x, y;
    int32_t  dx, dy;
    int32_t  scale;      /* x1000 */
    int32_t  rotation;   /* 1/1000 deg */
    uint32_t fingers;
    bool     edge_gesture;
} desk_gesture_out_t;

typedef struct {
    bool     active;
    int32_t  id;
    int32_t  x, y;
    int32_t  start_x, start_y;
    uint64_t down_ms;
} desk_touch_pt_t;

typedef struct {
    desk_touch_pt_t pts[DESK_TOUCH_MAX];
    /* Active continuous gesture state */
    bool     cont_active;
    uint32_t cont_kind;
    uint32_t cont_fingers;
    int32_t  cont_slot;
    int32_t  start_dist_q4;
    int32_t  start_angle_mdeg;
    bool     long_press_emitted;
    /* Double-tap tracking */
    uint64_t last_tap_ms;
    int32_t  last_tap_x;
    int32_t  last_tap_y;
} desk_gesture_rec_t;

void desk_gesture_rec_init(desk_gesture_rec_t* r);

/* Feed one touch contact event (state: 1=down, 2=move, 0=up, 3=cancel).
 * Returns the number of gesture events emitted into out[0..out_cap-1]. */
uint32_t desk_gesture_rec_feed(desk_gesture_rec_t* r,
        int32_t slot, int32_t id, uint32_t state,
        int32_t x, int32_t y, uint64_t now_ms,
        int32_t disp_w, int32_t disp_h, uint32_t scale_milli,
        desk_gesture_out_t* out, uint32_t out_cap);

/* Poll for time-based gestures (e.g. LONG_PRESS after 450ms hold). */
uint32_t desk_gesture_rec_tick(desk_gesture_rec_t* r,
        uint64_t now_ms, uint32_t scale_milli,
        desk_gesture_out_t* out, uint32_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* DESK_POLICY_H */
