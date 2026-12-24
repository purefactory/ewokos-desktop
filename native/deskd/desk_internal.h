/* desk_internal.h — Internal shared state and module interfaces for deskd. */
#ifndef DESKD_INTERNAL_H
#define DESKD_INTERNAL_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <sys/shm.h>
#include <sys/time.h>

#include <ewoksys/vdevice.h>
#include <ewoksys/vfs.h>
#include <ewoksys/vfsc.h>
#include <ewoksys/proto.h>
#include <ewoksys/proc.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/klog.h>
#include <ewoksys/keydef.h>

#include <displayman/displayman.h>
#include <display/display.h>
#include <graph/graph.h>
#include <mouse/mouse.h>
#include <keyb/keyb.h>
#include <hid/hid_touch.h>
#include <g2dclient/g2dclient.h>

#include "desk.h"
#include "gfx.h"
#include "desk_bigbuf.h"
#include "desk_cache.h"
#include "desk_cursor.h"
#include "desk_fx.h"
#include "desk_mt.h"
#include "desk_widget.h"
#include "desk_anim.h"
#include "desk_ring.h"
#include "desk_policy.h"
#include "dui/desk_simd.h"
#include "dui/font.h"
#include "dui/dui_draw.h"
#include "dui/theme.h"
#include "desk/theme.h"

#define MAX_CONNS        64
#define MAX_SURFACES     256
#define MAX_WINDOWS      192
#define MAX_SUBSURFACES  DESK_MAX_SUBSURFACES
#define RING_SLOTS       256
#define FRAME_US_ACTIVE  2000u   /* low-latency input/animation wakeup */
#define FRAME_US_IDLE    250000u /* 4 Hz idle safety wakeup (events signal g_wake_cond immediately) */
#define FRAME_PACE_US    8000u   /* 125 Hz presentation ceiling: coalesces concurrent app commits */
/* Theme tokens (spec §5): cached once at startup from <dui/theme.h>
 * (compiled-in macos-light fallbacks live in include/desk/theme.h). Drawing
 * code reads g_th only — no colour literals below except alpha helpers. */
typedef struct {
    int32_t  title_h, win_border, win_radius;
    uint32_t title_active_top, title_active_bottom;
    uint32_t title_inactive_top, title_inactive_bottom;
    uint32_t title_highlight, title_hairline;
    uint32_t title_fg_active, title_fg_inactive;
    uint32_t win_border_outer, win_border_inner;
    uint32_t shadow_color;
    int32_t  shadow_blur, shadow_dy;
    int32_t  shadow_alpha_active, shadow_alpha_inactive;
    uint32_t tl_close, tl_close_ring, tl_min, tl_min_ring;
    uint32_t tl_max, tl_max_ring;
    uint32_t tl_inactive_fill, tl_inactive_ring;
    uint32_t tl_disabled_fill, tl_disabled_ring;
    uint32_t tl_glyph, tl_highlight;
    int32_t  tl_d, tl_pitch, tl_pad, tl_hit, tl_hover_pct, tl_glyph_alpha_disabled;
    bool     tl_mono;
    /* v2 parameterized window chrome layout & button style */
    uint8_t  btn_side;       /* 0 = left (macOS), 1 = right (Windows/Linux) */
    uint8_t  btn_style;      /* 0 = traffic-light, 1 = caption, 2 = pill */
    uint8_t  title_align;    /* 0 = center, 1 = left */
    int      btn_order[3];   /* HIT_CLOSE / HIT_MINIMIZE / HIT_MAXIMIZE left->right */
    int32_t  btn_w, btn_h;
    uint32_t btn_fg, btn_fg_inactive;
    uint32_t btn_hover_bg, btn_pressed_bg;
    uint32_t btn_close_hover_bg, btn_close_hover_fg;
    int32_t  title_font_px, menubar_h;
    char     title_font[24];
    /* Display output color filter (0=none, 1=mono, 2=duotone) */
    uint8_t  display_color_mode;
    uint8_t  display_tint_r, display_tint_g, display_tint_b;
    uint8_t  display_shadow_r, display_shadow_g, display_shadow_b;
} desk_theme_t;


extern uint32_t g_scale;

/* Theme JSON pixel tokens are authored at the 2.0x Retina baseline (2000);
 * scale them proportionally for the active g_scale. */
static inline int32_t scale_tok_px(int32_t px2x) {
    if (px2x <= 0) return px2x;
    int32_t v = (int32_t)(((int64_t)px2x * (int64_t)g_scale + 1000) / 2000);
    return v > 0 ? v : 1;
}


/* Decoration geometry macros read the cached theme tokens. */
#define TITLE_H          (g_th.title_h)
#define WIN_BORDER       (g_th.win_border)
#define WIN_RADIUS       (g_th.win_radius)
#define MAX_NOTIFY       64

/* ---- types ----------------------------------------------------------------- */

typedef struct {
    bool used;
    int fd;
    int main_pid;
    int32_t uid;            /* v1.2: owner uid for privileged role gating */
    uint32_t uuid;
    bool hello_ok;
    uint32_t version;
    uint32_t conn_flags;
    desk_evt_ring_hdr_t* ring;
    desk_ring_writer_t ring_writer;
    int32_t ring_shm_id;
    uint32_t ring_size;
    uint32_t evt_node;
    uint32_t caps;          /* effective server caps advertised at HELLO */
    uint32_t caps_hi;       /* v1.2: extended server caps (DESK_CAP2_*) */
    bool subscribed;        /* WIN_SUBSCRIBE active (v0.2) */
    uint32_t sub_filter;    /* DESK_WIN_LIST_* filter for WIN_INFO */
    bool resync;            /* pushing a RESYNC marker (guards recursion) */
    /* v1.2: per-connection reusable screen-capture SHM (zero-alloc hot path,
     * automatically reclaimed after idle timeout or disconnect) */
    int32_t cap_shm_id;
    uint32_t* cap_shm_px;
    uint32_t cap_shm_bytes;
    uint64_t cap_shm_last_us;
} conn_t;

typedef struct {
    bool used;
    conn_t* conn;
    int32_t id;
    uint32_t w, h, stride, format, flags;
    int32_t shm_id;
    uint32_t* px;
    /* v1.1 zero-copy double-buffered swapchain (DESK_SURFACE_FLAG_DOUBLE_BUFFER).
     * When active, bufs[0] = px, bufs[1] = back_px, and SURFACE_COMMIT flips
     * front_idx without copying a single pixel. */
    int32_t back_shm_id;
    uint32_t* back_px;
    uint32_t front_idx;
    bool double_buffered;
    ewokos_addr_t phy_addr[2];
    bool gpu_dma;
    /* Deskd-owned snapshot of the last committed frame for single-buffered
     * surfaces so compose_region never reads a half-drawn frame. */
    int32_t snap_shm_id;
    uint32_t* snap;
    bool snap_valid;
    bool committed;
    int32_t bound_win;
    int32_t bound_subsurf;
    bool pending_frame;
    uint32_t pending_frame_id;
} surface_t;

typedef struct {
    bool used;
    conn_t* conn;
    int32_t id;
    int32_t parent_win_id;
    int32_t surface_id;
    int32_t x, y;
    uint32_t w, h;
    int32_t z_order;
    uint32_t flags;
} subsurface_t;

typedef struct {
    bool used;
    conn_t* conn;
    int32_t id;
    int32_t surface_id;
    uint32_t type;
    uint32_t req_flags;
    uint32_t flags;
    uint32_t state;
    uint32_t prev_state;         /* state before MINIMIZED (restore target) */
    int32_t x, y, w, h;          /* content geometry in display coords */
    uint32_t epoch;
    bool mapped;
    bool focused;
    char title[DESK_MAX_TITLE];
    char app_id[DESK_MAX_APP_ID];
    uint32_t cursor_id;
    uint32_t z;
    bool has_restore;
    int32_t rx, ry, rw, rh;      /* pre-maximize / pre-fullscreen geometry */
    int32_t parent_id;           /* v1.0: transient/modal parent (0 = none) */
    uint32_t parent_flags;       /* DESK_PARENT_* */
    uint32_t strut_edge;         /* v1.0: PANEL exclusive edge (DESK_EDGE_*) */
    int32_t strut_size;          /* pixels reserved from strut_edge */
    uint8_t info_vis[2];         /* last WIN_INFO set membership per filter
                                  * mode: [0] default, [1] INCLUDE_ALL */
    /* v1.2: atomic configure, size hints, backdrop blur, opaque/input regions */
    uint32_t acked_epoch;
    int32_t min_w, min_h;
    int32_t max_w, max_h;
    int32_t step_w, step_h;
    uint32_t backdrop_style;     /* DESK_BACKDROP_* */
    uint32_t backdrop_radius;
    uint32_t backdrop_tint;
    uint32_t backdrop_corner;
    uint32_t opaque_count;
    desk_rect_t opaque_rects[DESK_REGION_MAX];
    bool has_input_region;
    uint32_t input_count;
    desk_rect_t input_rects[DESK_REGION_MAX];
    desk_anim_state_t anim;      /* v1.2: logical-vs-visual transform/animation */
    bool has_committed;          /* true after first SURFACE_COMMIT */
    bool pending_open_anim;      /* trigger macOS open animation on first commit */
    bool pending_genie_in;       /* defer Genie-in restore until pixels are committed */
    uint32_t* title_snap;        /* persistent cached native titlebar pixels */
    int32_t title_snap_w;
    int32_t title_snap_h;
    uint64_t title_snap_key;     /* hash of width/focus/hover/press/theme/title */
    /* Last committed frame, shown until the resized surface commits. Borrowed
     * from the old surface; owned only once that surface has been released. */
    const uint32_t* resize_snap;
    uint32_t resize_snap_w;
    uint32_t resize_snap_h;
    uint32_t resize_snap_stride;
    int32_t resize_snap_shm_id;  /* valid when resize_snap_owned */
    bool resize_snap_owned;
    bool resize_snap_gpu_dma;
    bool resize_snap_alpha;
    uint32_t lifecycle;          /* v1.3: DESK_LIFECYCLE_* */
    bool auto_maximized;         /* true iff maximized automatically by mobile/kiosk WM policy */
    bool mobile_minimized;       /* true iff minimized by mobile/kiosk Home switch (not user desktop minimize) */
    bool detached_opaque;        /* remembers OPAQUE flag while surface is detached in background */
    bool has_min_target;         /* true iff Shell bound an explicit Genie icon rect for this window */
    desk_rect_t min_target;      /* screen-space physical px rect of the app's Dock/Taskbar icon */
} win_t;

typedef struct {
    conn_t conns[MAX_CONNS];
    surface_t surfaces[MAX_SURFACES];
    win_t wins[MAX_WINDOWS];
    subsurface_t subsurfaces[MAX_SUBSURFACES];
    int32_t next_surface_id;
    int32_t next_win_id;
    int32_t next_subsurf_id;
    uint32_t next_z;
    uint32_t next_notify;
} server_t;


typedef struct {
    uint64_t frames;
    uint64_t compose_us;
    uint64_t backdrop_us;
    uint64_t shadow_us;
    uint64_t blit_us;
    uint64_t flush_us;
    uint64_t max_frame_us;
    uint64_t wp_blur_hits;
    uint64_t live_blur_hits;
} desk_perf_t;


static inline uint64_t perf_now_us(void) {
    uint64_t ns = 0;
    if (kernel_tic_nsec(&ns) == 0)
        return ns / 1000ull;
    return kernel_tic_ms(0) * 1000ull;
}

#define DAMAGE_MAX 8

/* v1.0 global key & gesture grabs (Shell) */
typedef struct {
    bool used;
    conn_t* conn;
    uint32_t keycode;
    uint32_t modifiers;
    uint32_t grab_id;
} key_grab_t;

typedef struct {
    bool used;
    conn_t* conn;
    uint32_t kind;
    uint32_t fingers;
    uint32_t grab_id;
} gesture_grab_t;


/* v1.0 multi-touch tracking state */
typedef struct {
    bool active;
    bool claimed_by_grab;
    int32_t id;
    int32_t x, y;
    int32_t start_x, start_y;
    win_t* target;
    uint64_t down_ms;
} touch_slot_t;

/* multi-MIME clipboard */
#define MAX_CLIP_SLOTS 4
typedef struct {
    bool valid;
    char mime[64];
    uint8_t data[DESK_MAX_CLIPBOARD + 1];
    uint32_t len;
    uint32_t seq;
} clip_slot_t;

typedef struct {
    win_t* win;
    int part;       /* 0 content, 1 titlebar, 2 close, 3 maximize, 4 minimize, 5 resize */
    uint32_t edges; /* DESK_EDGE_* mask when part == HIT_RESIZE */
} hit_t;

#define HIT_CONTENT      0
#define HIT_TITLE        1
#define HIT_CLOSE        2
#define HIT_MAXIMIZE     3
#define HIT_MINIMIZE     4
#define HIT_RESIZE       5
#define HIT_WIDGET_BAR   6
#define HIT_WIDGET_CLOSE 7

/* HiDPI-scaled resize grab zones so edges and corners remain effortless to hit
 * on @2x displays (e.g. iPhone Air / iPad Pro) even when near screen edges. */
static inline int32_t resize_outer_pad(void) {
    int32_t v = scale_tok_px(14);
    return v < 6 ? 6 : v;
}
static inline int32_t resize_inner_pad(void) {
    int32_t v = scale_tok_px(12);
    return v < 6 ? 6 : v;
}
static inline int32_t resize_corner_sz(void) {
    int32_t v = scale_tok_px(36);
    return v < 16 ? 16 : v;
}

/* ---- shared globals ------------------------------------------------------- */
extern desk_theme_t g_th;
extern uint32_t g_scale;
extern server_t g_srv;
extern bool     g_g2d_available;
extern bool     g_g2d_blit_supported;
extern uint32_t g_gpu_version;
extern uint32_t g_gpu_clock_hz;
extern bool     g_pgl_3d_available;
extern uint32_t g_g2d_blits;
extern uint32_t g_cpu_blits;
extern uint32_t g_power_state;
extern bool     g_power_blank_pending;
extern bool     g_cursor_visible;
extern uint32_t g_theme_generation;
extern volatile bool g_theme_reload_requested;
extern uint32_t g_color_scheme;
extern uint32_t g_accent_argb;
extern char     g_theme_name[DESK_MAX_THEME_NAME];
extern bool     g_theme_rpc_active;
extern desk_wm_policy_t g_wm_policy;
extern desk_evt_insets_changed_t g_insets;
extern desk_gesture_rec_t g_gesture_rec;
extern int32_t g_phys_w, g_phys_h;
extern pthread_mutex_t g_lock;
extern pthread_mutex_t g_fb_lock;
extern pthread_cond_t  g_wake_cond;
extern uint64_t        g_last_activity_us;
extern display_t g_display;
extern graph_t* g_disp_graph;
extern gfx_t g_fb;
extern int32_t g_w, g_h;
extern uint32_t g_wp_gen;
extern desk_perf_t g_perf;
extern desk_rotation_t g_rotation;
extern bool g_has_touch;
extern bool g_has_hw_keyboard;
extern bool g_hw_keyboard_active;
extern desk_shape_t g_shape;
extern bool g_shape_nonrect;
extern desk_rect_t g_safe;
extern bool g_flush_pending;
extern desk_rect_t g_damage[DAMAGE_MAX];
extern int g_damage_n;
extern bool g_damage_all;
extern bool g_damage_non_hud;
extern grect_t g_flush_rects[DAMAGE_MAX];
extern uint32_t g_flush_n;
extern bool g_flush_all;
extern bool g_frames_pending;
extern int32_t g_ptr_x, g_ptr_y;
extern uint32_t g_buttons;
extern uint32_t g_mods;
extern win_t* g_ptr_win;
extern win_t* g_grab_win;
extern win_t* g_lock_win;
extern win_t* g_focus_win;
extern bool g_dragging;
extern win_t* g_drag_win;
extern int32_t g_drag_dx, g_drag_dy;
extern bool g_drag_dirty;
extern bool g_drag_drawn_valid;
extern desk_rect_t g_drag_drawn_rect;
extern uint64_t g_last_title_click_ms;
extern int32_t g_last_title_click_x, g_last_title_click_y;
extern win_t* g_last_title_win;
extern win_t* g_tl_press_win;
extern int g_tl_press_part;
extern win_t* g_widget_hover_win;
extern bool   g_widget_close_hover;
extern win_t* g_widget_close_win;
extern bool g_drag_from_max;
extern int32_t g_drag_max_offx, g_drag_max_offy, g_drag_max_outer_w;
extern bool g_resizing;
extern win_t* g_resize_win;
extern uint32_t g_resize_edges;
extern int32_t g_resize_start_x, g_resize_start_y;
extern int32_t g_resize_orig_x, g_resize_orig_y, g_resize_orig_w, g_resize_orig_h;
extern uint64_t g_last_resize_cfg_ms;
extern key_grab_t g_key_grabs[DESK_MAX_KEY_GRABS];
extern gesture_grab_t g_gesture_grabs[DESK_MAX_GESTURE_GRABS];
extern conn_t* g_ime_conn;
extern int32_t g_ime_win_id;
extern bool g_ime_active;
extern uint32_t g_ime_purpose;
extern desk_evt_text_input_state_t g_ime_last_ev;
extern bool g_dnd_active;
extern conn_t* g_dnd_src_conn;
extern int32_t g_dnd_src_win_id;
extern win_t* g_dnd_target;
extern uint32_t g_dnd_actions;
extern uint32_t g_dnd_flags;
extern uint32_t g_dnd_len;
extern char g_dnd_data[DESK_MAX_DND_INLINE];
extern touch_slot_t g_touch_slots[DESK_TOUCH_MAX];
extern int32_t g_touch_primary_slot;
extern clip_slot_t g_clip_slots[MAX_CLIP_SLOTS];
extern uint32_t g_clip_seq;
extern const int k_tl_parts[3];
extern uint32_t* g_halo_save;
extern uint64_t  g_halo_save_last_us;
extern uint64_t  g_live_blur_last_us;
extern bool g_wm_button_down;

/* ---- cross-module internal functions -------------------------------------- */
uint32_t default_scale_for_mode(int32_t w, int32_t h);
void apply_display_filter_tokens(const dui_app_theme_t* app_th);
void theme_apply_tokens(void);
void init_fb_buffers(void);
void sync_cpu_fb_to_disp(int32_t x0, int32_t y0, int32_t x1, int32_t y1);
void damage_all(void);
void damage_rect(int32_t x, int32_t y, int32_t w, int32_t h);
void damage_rect_hud(int32_t x, int32_t y, int32_t w, int32_t h);
void desk_fps_record_frame(uint64_t now_us);
uint32_t desk_fps_current(void);
void copy_field(char* dst, size_t cap, const char* src);
bool is_decorated(const win_t* w);
uint32_t win_layer(const win_t* w);
void win_outer_rect(const win_t* w, desk_rect_t* r);
win_t* find_win(int32_t id);
surface_t* find_surface(int32_t id);
win_t* win_for_surface(int32_t surface_id);
subsurface_t* find_subsurface(int32_t id);
subsurface_t* subsurface_for_surface(int32_t surface_id);
uint32_t count_active_subsurfaces(void);
int count_wins(conn_t* c);
int count_surfaces(conn_t* c);
int32_t shm_alloc(uint32_t size);
void shm_free(int32_t id, void* ptr);
void conn_push_event(conn_t* c, uint16_t type, const void* payload, uint32_t plen, uint16_t flags);
void flush_all_event_rings_locked(void);
bool conn_ensure_ring(conn_t* c);
void conn_free_ring(conn_t* c);
void fill_display_desc(desk_display_t* d);
void broadcast_display_changed(uint32_t changed_mask);
void fill_configure(const win_t* w, desk_win_configure_t* c);
void win_send_configure(win_t* w);
void win_send_simple(win_t* w, uint16_t type, uint32_t value);
void win_touch(win_t* w);
bool conn_can(const conn_t* c, uint32_t cap);
bool conn_can2(const conn_t* c, uint32_t cap2);
bool conn_is_privileged(const conn_t* c);
void fill_win_info(const win_t* w, desk_win_info_t* info);
bool win_in_list_rule(const win_t* w, bool include_all);
void win_info_changed(win_t* w);
void win_info_sync_vis(void);
void win_info_removed(win_t* w);
bool conn_is_shell(const conn_t* c);
bool conn_can_capture(const conn_t* c);
bool conn_has_capture_grant(const conn_t* c);
bool conn_can_inject(const conn_t* c);
void broadcast_insets_changed(void);
bool win_is_fully_occluded(const win_t* w);
void update_window_lifecycles(uint32_t reason);
void set_display_power(uint32_t state, uint32_t reason);
void broadcast_theme_changed(void);
conn_t* find_ime_conn(void);
uint32_t ime_hw_kbd_flags(void);
void ime_push_text_input_state(void);
void ime_notify_inactive(int32_t win_id);
bool conn_can_set_win_state(const conn_t* c, const win_t* w);
bool win_is_ancestor(int32_t maybe_ancestor_id, int32_t win_id);
uint32_t eff_flags(uint32_t type, uint32_t req);
void release_lock_grab(win_t* w);
void set_focus(win_t* w);
void focus_next(void);
void win_raise(win_t* w);
void apply_maximized_geom(win_t* w);
void apply_fullscreen_geom(win_t* w);
void refit_windows_to_work_area(bool force_all);
void win_emit_state(win_t* w);
void win_start_genie_restore(win_t* w);
int32_t win_change_state(win_t* w, uint32_t req);
bool can_border_resize(const win_t* w);
void button_center(const win_t* w, int part, int32_t* cx, int32_t* cy);
void button_rect(const win_t* w, int part, desk_rect_t* r);
bool win_has_widget_bar(const win_t* w);
bool widget_bar_visible(const win_t* w);
void widget_bar_layout_for(const win_t* w, desk_widget_layout_t* out);
void damage_widget_bar(const win_t* w);
void win_unmap_point(const win_t* w, int32_t gx, int32_t gy, int32_t* out_x, int32_t* out_y);
hit_t hit_at(int32_t x, int32_t y);
win_t* pointer_target_at(int32_t x, int32_t y);
void win_extent(const win_t* w, desk_rect_t* r);
void damage_win(const win_t* w);
void damage_cursor(int32_t x, int32_t y);
void update_widget_hover(int32_t x, int32_t y);
void damage_title_hover(int32_t x, int32_t y);
void set_clip(int32_t x0, int32_t y0, int32_t x1, int32_t y1);
void fill_clipped(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color);
bool pointer_in_rect(const desk_rect_t* r);
bool button_enabled(const win_t* w, int part);
void shape_spans_init(void);
void win_free_title_snap(win_t* w);
void win_free_resize_snap(win_t* w);
void win_capture_resize_snap(win_t* w, const surface_t* old);
void surface_buf_release(int32_t shm_id, uint32_t* px, bool gpu_dma);
void surface_drop_snapshot(surface_t* s);
bool win_is_covered(const win_t* w);
void display_drop_shadow_buffer(void);
void win_capture_title_snap(win_t* w);
void comp_defer_or_shm_free(int32_t shm_id, void* p, bool gpu_dma);
void find_dock_genie_target(const win_t* w, desk_rect_t* out);
void free_halo_save(void);
void compose_region(int32_t x0, int32_t y0, int32_t x1, int32_t y1);
void drag_flush_damage(void);
bool compose_damage(void);
void emit_frame_done(void);
win_t* current_route_target(void);
void pointer_update_hover(bool send_motion, int32_t oldx, int32_t oldy, int32_t relx, int32_t rely);
void pointer_send_axis(win_t* w, uint32_t axis, int32_t value);
void dnd_send(win_t* target, uint16_t type, bool with_data);
void dnd_cancel(void);
void handle_mouse_event(const mouse_evt_t* m);
bool emit_gesture_phased(uint32_t kind, uint32_t phase, int32_t x, int32_t y, int32_t dx, int32_t dy, int32_t scale, int32_t rotation, uint32_t fingers, win_t* fallback_win);
void handle_touch_frame(const touch_mt_evt_t* frame);
void destroy_subsurface(subsurface_t* ss);
void release_surface_locked(surface_t* s, bool emit_damage);
desk_rect_t work_area(void);
int32_t handle_request(conn_t* c, uint16_t type, const unsigned char* p, uint32_t plen, unsigned char* rep, uint32_t rep_cap, uint32_t* rep_len, uint16_t* rep_flags);
void* mouse_thread(void* arg);
void* kbd_thread(void* arg);
void* touch_thread(void* arg);

/* ---- cross-module inline helpers ------------------------------------------- */
static inline int32_t i_min2(int32_t a, int32_t b) { return a < b ? a : b; }
static inline int32_t i_max2(int32_t a, int32_t b) { return a > b ? a : b; }
static inline int32_t i_min(int32_t a, int32_t b) { return a < b ? a : b; }
static inline int32_t i_max(int32_t a, int32_t b) { return a > b ? a : b; }
static inline int32_t i_clamp(int32_t v, int32_t lo, int32_t hi) {
    if (lo > hi) return lo;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}
static inline void wake_compositor_locked(void) {
    g_last_activity_us = perf_now_us();
    pthread_cond_signal(&g_wake_cond);
}
static inline bool win_is_pending_anim(const win_t* w) {
    return w != NULL && (w->pending_open_anim || w->pending_genie_in);
}

static inline const uint32_t* surface_front_pixels(const surface_t* s) {
    if (s->double_buffered && s->back_px != NULL)
        return (s->front_idx == 1u) ? s->back_px : s->px;
    return (s->snap_valid && s->snap != NULL) ? s->snap : s->px;
}

#endif /* DESKD_INTERNAL_H */
