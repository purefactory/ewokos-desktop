/* libdesk — Desk Protocol v0.1 client library for EwokOS.
 *
 * Thin, synchronous wrapper over the EwokOS transport binding
 * (include/desk/transport.h): every connection is one open("/dev/desk") fd,
 * requests are synchronous fcntl(DESK_CNTL_CALL) round trips and events are
 * drained from a per-connection shm ring that the server wakes with
 * vfs_wakeup(evt_node, VFS_EVT_RD).
 */
#ifndef DESK_CLIENT_H
#define DESK_CLIENT_H

#include <stdbool.h>
#include <stdint.h>
#include "desk.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct desk_surface {
    int32_t  id;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t format;
    uint32_t flags;
    int32_t  shm_id;
    void*    pixels;       /* current draw buffer (flips automatically when DOUBLE_BUFFER) */
    int32_t  back_shm_id;  /* v1.1 DOUBLE_BUFFER: second shm buffer id (-1 if single-buffered) */
    void*    bufs[2];      /* v1.1: shmat() mappings for swapchain slots 0 and 1 */
    uint32_t draw_idx;     /* v1.1: index in bufs[] currently owned by client for drawing */
    uint32_t gpu_flags;    /* v1.1: desc.reserved[1] (e.g. GPU DMA active) */
    uint32_t frame_id;     /* last frame_id submitted by desk_surface_commit */
    bool     used;
} desk_surface_t;

typedef struct desk_conn desk_conn_t;

/* ---- connection ----------------------------------------------------------- */
desk_conn_t* desk_connect(const char* dev_path); /* NULL on failure */
desk_conn_t* desk_connect_ex(const char* dev_path, uint32_t conn_flags);
void         desk_disconnect(desk_conn_t* c);
int32_t      desk_last_status(desk_conn_t* c);
const desk_rep_hello_t* desk_hello_reply(desk_conn_t* c);
uint32_t     desk_time_us(void);

/* Raw request. Returns DESK_OK / DESK_ERR_* or -100 on transport failure. */
int32_t desk_call(desk_conn_t* c, uint16_t type,
        const void* payload, uint32_t payload_len,
        void* reply, uint32_t reply_cap, uint32_t* reply_len);

/* ---- displays ------------------------------------------------------------- */
int32_t desk_get_display(desk_conn_t* c, uint32_t index, desk_display_t* out);
int32_t desk_set_display_config(desk_conn_t* c, uint32_t index,
        uint32_t change_mask, desk_rotation_t rotation, uint32_t scale);
int32_t desk_set_display_mode(desk_conn_t* c, uint32_t index,
        uint32_t width, uint32_t height);
int32_t desk_set_display_power(desk_conn_t* c, uint32_t index, uint32_t power_state);

/* ---- surfaces & v1.1 subsurfaces / GPU ------------------------------------ */
int32_t desk_surface_create(desk_conn_t* c, uint32_t w, uint32_t h,
        uint32_t flags, desk_surface_t* out);
int32_t desk_surface_create_ex(desk_conn_t* c, uint32_t w, uint32_t h,
        uint32_t format, uint32_t flags, desk_surface_t* out);
int32_t desk_surface_commit(desk_conn_t* c, desk_surface_t* s,
        const desk_rect_t* damage, uint32_t damage_count);
int32_t desk_surface_destroy(desk_conn_t* c, desk_surface_t* s);

int32_t desk_subsurface_create(desk_conn_t* c, int32_t parent_win_id,
        const desk_surface_t* s, int32_t x, int32_t y,
        uint32_t width, uint32_t height, int32_t z_order, uint32_t flags,
        int32_t* out_subsurf_id);
int32_t desk_subsurface_destroy(desk_conn_t* c, int32_t subsurf_id);
int32_t desk_subsurface_set_rect(desk_conn_t* c, int32_t subsurf_id,
        int32_t x, int32_t y, uint32_t width, uint32_t height, uint32_t flags);
int32_t desk_subsurface_set_surface(desk_conn_t* c, int32_t subsurf_id,
        int32_t surface_id);
int32_t desk_query_gpu(desk_conn_t* c, desk_rep_query_gpu_t* out);

/* ---- windows -------------------------------------------------------------- */
int32_t desk_win_create(desk_conn_t* c, const desk_surface_t* s,
        uint32_t type, uint32_t flags, int32_t x, int32_t y,
        const char* title, const char* app_id,
        desk_win_configure_t* out_conf);
int32_t desk_win_destroy(desk_conn_t* c, int32_t win_id);
int32_t desk_win_show(desk_conn_t* c, int32_t win_id, bool show);
int32_t desk_win_show_ex(desk_conn_t* c, int32_t win_id, uint32_t mode);
int32_t desk_win_set_title(desk_conn_t* c, int32_t win_id, const char* title);
int32_t desk_win_set_flags(desk_conn_t* c, int32_t win_id, uint32_t flags);
int32_t desk_win_set_state(desk_conn_t* c, int32_t win_id, uint32_t state);
int32_t desk_win_set_surface(desk_conn_t* c, int32_t win_id, int32_t surface_id);
int32_t desk_win_raise(desk_conn_t* c, int32_t win_id);
int32_t desk_win_request_focus(desk_conn_t* c, int32_t win_id);
int32_t desk_win_set_cursor(desk_conn_t* c, int32_t win_id, uint32_t cursor_id);

/* ---- v0.2 window listing / subscription ----------------------------------- */
/* Paged window list sorted by z ascending. Returns DESK_OK; *total receives
 * the number of windows matching `filter` (independent of out_cap). */
int32_t desk_win_list(desk_conn_t* c, uint32_t start, uint32_t max_count,
        uint32_t filter, desk_win_info_t* out, uint32_t out_cap, uint32_t* total);
/* Subscribe / unsubscribe to DESK_EVT_WIN_INFO (enable=1 sends a SNAPSHOT
 * event first). */
int32_t desk_win_subscribe(desk_conn_t* c, bool enable, uint32_t filter);
/* Fetch window text: field 0 = title, 1 = app_id. Always NUL-terminates
 * out (when out_cap > 0); *out_len gets the full byte length. */
int32_t desk_win_get_text(desk_conn_t* c, int32_t win_id, uint32_t field,
        char* out, uint32_t out_cap, uint32_t* out_len);
/* Restore (if minimized) + raise + request focus. */
int32_t desk_win_activate(desk_conn_t* c, int32_t win_id);
/* v0.3: ask the window's owner to close it (as its close button does). */
int32_t desk_win_request_close(desk_conn_t* c, int32_t win_id);

/* ---- v1.0 Shell/WM, CSD & parent hierarchy -------------------------------- */
int32_t desk_win_set_geometry(desk_conn_t* c, int32_t win_id,
        int32_t x, int32_t y, int32_t w, int32_t h);
int32_t desk_win_set_strut(desk_conn_t* c, int32_t win_id,
        uint32_t edge, int32_t size);
int32_t desk_win_set_parent(desk_conn_t* c, int32_t win_id,
        int32_t parent_win_id, uint32_t flags);
int32_t desk_win_interactive_move(desk_conn_t* c, int32_t win_id);
int32_t desk_win_interactive_resize(desk_conn_t* c, int32_t win_id, uint32_t edges);

/* ---- v1.2 atomic configure, constraints, backdrop, regions, capture ------- */
int32_t desk_win_ack_configure(desk_conn_t* c, int32_t win_id, uint32_t epoch);
int32_t desk_win_set_size_hints(desk_conn_t* c, int32_t win_id,
        int32_t min_w, int32_t min_h, int32_t max_w, int32_t max_h,
        int32_t step_w, int32_t step_h);
int32_t desk_win_set_backdrop(desk_conn_t* c, int32_t win_id,
        uint32_t style, uint32_t radius, uint32_t tint_argb, uint32_t corner_radius);
int32_t desk_win_set_regions(desk_conn_t* c, int32_t win_id, uint32_t flags,
        const desk_rect_t* opaque, uint32_t opaque_count,
        const desk_rect_t* input, uint32_t input_count);
int32_t desk_win_set_transform(desk_conn_t* c, int32_t win_id, uint32_t flags,
        int32_t tx, int32_t ty, int32_t scale_x, int32_t scale_y,
        uint32_t opacity, uint32_t duration_ms);
int32_t desk_inject_input(desk_conn_t* c, uint32_t kind, uint32_t flags,
        int32_t a, int32_t b, int32_t c_arg, int32_t d_arg);
int32_t desk_capture_frame(desk_conn_t* c, int32_t target_win_id,
        uint32_t display_index, uint32_t flags, uint32_t max_w, uint32_t max_h,
        desk_rep_capture_frame_t* out);

/* ---- v1.3 theme RPC, shell WM policy & insets ----------------------------- */
int32_t desk_set_theme(desk_conn_t* c, uint32_t flags, const char* theme_name,
        uint32_t color_scheme, uint32_t accent_argb);
int32_t desk_get_theme(desk_conn_t* c, desk_rep_get_theme_t* out);
int32_t desk_set_insets(desk_conn_t* c, uint32_t display_index, uint32_t flags,
        int32_t safe_top, int32_t safe_bottom, int32_t safe_left, int32_t safe_right,
        int32_t keyboard_height, uint32_t keyboard_anim_ms);
int32_t desk_set_wm_policy(desk_conn_t* c, uint32_t mode, uint32_t flags,
        const desk_rect_t* min_target);
int32_t desk_win_set_min_target(desk_conn_t* c, int32_t win_id,
        const desk_rect_t* rect);

/* ---- seat / global grabs -------------------------------------------------- */
int32_t desk_pointer_grab(desk_conn_t* c, int32_t win_id, bool enable);
int32_t desk_pointer_lock(desk_conn_t* c, int32_t win_id, bool enable);
int32_t desk_pointer_warp(desk_conn_t* c, int32_t x, int32_t y);
int32_t desk_key_grab(desk_conn_t* c, uint32_t keycode, uint32_t modifiers,
        bool enable, uint32_t grab_id);
int32_t desk_gesture_grab(desk_conn_t* c, uint32_t kind, uint32_t fingers,
        bool enable, uint32_t grab_id);

/* ---- clipboard / drag-and-drop / notification ----------------------------- */
int32_t desk_clipboard_set(desk_conn_t* c, const char* mime,
        const void* data, uint32_t data_len);
int32_t desk_clipboard_get(desk_conn_t* c, const char* mime,
        void* out_data, uint32_t cap, uint32_t* out_len);
int32_t desk_dnd_start(desk_conn_t* c, int32_t win_id, uint32_t actions,
        uint32_t flags, const void* data, uint32_t data_len);
int32_t desk_notify(desk_conn_t* c, uint32_t flags,
        const char* title, const char* body, uint32_t* out_id);

/* ---- v1.0 IME / virtual keyboard channel ---------------------------------- */
int32_t desk_text_input_state(desk_conn_t* c, int32_t win_id, bool active,
        uint32_t purpose, int32_t cx, int32_t cy, int32_t cw, int32_t ch);
int32_t desk_ime_commit(desk_conn_t* c, int32_t win_id,
        const char* text, uint32_t len);
int32_t desk_ime_preedit(desk_conn_t* c, int32_t win_id,
        const char* text, uint32_t len, int32_t cursor_begin, int32_t cursor_end);
int32_t desk_ime_set_active(desk_conn_t* c, bool active, uint32_t flags);

/* ---- events --------------------------------------------------------------- */
/* Pop one queued event without blocking. Returns true when an event was read. */
bool desk_peek_event(desk_conn_t* c, desk_event_t* ev);
/* Wait up to timeout_ms (0 = poll only, <0 = infinite) for one event.
 * Returns 1 when an event was copied, 0 on timeout, -1 on error. */
int  desk_wait_event(desk_conn_t* c, desk_event_t* ev, int timeout_ms);

/* ---- convenience event helpers -------------------------------------------- */
static inline bool desk_evt_is(const desk_event_t* ev, uint16_t type) {
    return ev != NULL && ev->hdr.type == type;
}

#ifdef __cplusplus
}
#endif

#endif /* DESK_CLIENT_H */
