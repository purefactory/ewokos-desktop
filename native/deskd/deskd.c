/* deskd — Desk Protocol v0.1 compositor / input / display-shape daemon.
 *
 * Standard EwokOS vdevice daemon (device_run, mounted at /dev/desk,
 * FS_TYPE_CHAR | FS_TYPE_ANNOUNIMOUS, 0666, multi_task=true) exactly like
 * xserverd was mounted at /dev/x. It owns the display through libdisplayman /
 * libdisplay (/dev/disp0 -> fbdisplayd), reads the raw mouse / keyboard
 * drivers (/dev/mouse0, /dev/keyb0) and implements the Desk Protocol v0.1
 * surface / window / input / event-ring contract from include/desk headers.
 *
 * Scope of this build: minimal built-in WM policy (placement, decoration
 * drawing, focus, raise, titlebar drag + close button) so the desktop is
 * usable before the separate WM policy process exists (v0.1 phase A).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <pthread.h>
#include <sys/shm.h>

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
#include "dui/font.h"
#include "dui/dui_draw.h"
#include "dui/theme.h"
#include "desk/theme.h"

#define MAX_CONNS        16
#define MAX_SURFACES     128
#define MAX_WINDOWS      128
#define MAX_SUBSURFACES  DESK_MAX_SUBSURFACES
#define RING_SLOTS       64
#define FRAME_MS_ACTIVE  4       /* up to 250 Hz / crisp 120 fps subsurface pacing */
#define FRAME_MS_IDLE    10      /* 100 Hz idle pacing */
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
    int32_t  title_font_px, menubar_h;
    char     title_font[24];
} desk_theme_t;

static desk_theme_t g_th;

static void theme_apply_tokens(void) {
    const char* name = dui_theme_name();
    if (name != NULL && name[0] != 0)
        klog("theme: loaded %s\n", name);
    else
        klog("theme: defaults\n");

    g_th.title_h  = dui_theme_px(T_TOK_TITLE_H);
    g_th.win_border = dui_theme_px(T_TOK_WIN_BORDER);
    g_th.win_radius = dui_theme_px(T_TOK_WIN_RADIUS);
    if (g_th.title_h < 20) g_th.title_h = T_TITLE_H;
    if (g_th.win_border < 0) g_th.win_border = T_WIN_BORDER;
    if (g_th.win_radius < 0) g_th.win_radius = T_WIN_RADIUS;
    g_th.title_active_top = dui_theme_color(T_TOK_TITLEBAR_ACTIVE_TOP);
    g_th.title_active_bottom = dui_theme_color(T_TOK_TITLEBAR_ACTIVE_BOTTOM);
    g_th.title_inactive_top = dui_theme_color(T_TOK_TITLEBAR_INACTIVE_TOP);
    g_th.title_inactive_bottom = dui_theme_color(T_TOK_TITLEBAR_INACTIVE_BOTTOM);
    g_th.title_highlight = dui_theme_color(T_TOK_TITLEBAR_HIGHLIGHT);
    g_th.title_hairline = dui_theme_color(T_TOK_TITLEBAR_HAIRLINE);
    g_th.title_fg_active = dui_theme_color(T_TOK_TITLE_FG_ACTIVE);
    g_th.title_fg_inactive = dui_theme_color(T_TOK_TITLE_FG_INACTIVE);
    g_th.win_border_outer = dui_theme_color(T_TOK_WIN_BORDER_OUTER);
    g_th.win_border_inner = dui_theme_color(T_TOK_WIN_BORDER_INNER);
    g_th.shadow_color = dui_theme_color(T_TOK_WIN_SHADOW_COLOR);
    g_th.shadow_blur = dui_theme_px(T_TOK_WIN_SHADOW_BLUR);
    g_th.shadow_dy = dui_theme_px(T_TOK_WIN_SHADOW_DY);
    g_th.shadow_alpha_active = dui_theme_px(T_TOK_WIN_SHADOW_ACTIVE_ALPHA);
    g_th.shadow_alpha_inactive = dui_theme_px(T_TOK_WIN_SHADOW_INACTIVE_ALPHA);
    g_th.tl_close = dui_theme_color(T_TOK_TRAFFIC_CLOSE);
    g_th.tl_close_ring = dui_theme_color(T_TOK_TRAFFIC_CLOSE_RING);
    g_th.tl_min = dui_theme_color(T_TOK_TRAFFIC_MIN);
    g_th.tl_min_ring = dui_theme_color(T_TOK_TRAFFIC_MIN_RING);
    g_th.tl_max = dui_theme_color(T_TOK_TRAFFIC_MAX);
    g_th.tl_max_ring = dui_theme_color(T_TOK_TRAFFIC_MAX_RING);
    g_th.tl_inactive_fill = dui_theme_color(T_TOK_TRAFFIC_INACTIVE);
    g_th.tl_inactive_ring = dui_theme_color(T_TOK_TRAFFIC_INACTIVE_RING);
    g_th.tl_disabled_fill = dui_theme_color(T_TOK_TRAFFIC_DISABLED);
    g_th.tl_disabled_ring = dui_theme_color(T_TOK_TRAFFIC_DISABLED_RING);
    g_th.tl_glyph = dui_theme_color(T_TOK_TRAFFIC_GLYPH);
    g_th.tl_highlight = dui_theme_color(T_TOK_TRAFFIC_HIGHLIGHT);
    g_th.tl_d = dui_theme_px(T_TOK_TRAFFIC_D);
    g_th.tl_pitch = dui_theme_px(T_TOK_TRAFFIC_PITCH);
    g_th.tl_pad = dui_theme_px(T_TOK_TRAFFIC_PAD);
    g_th.tl_hit = dui_theme_px(T_TOK_TRAFFIC_HIT);
    g_th.tl_hover_pct = dui_theme_px(T_TOK_TRAFFIC_HOVER_PCT);
    g_th.tl_glyph_alpha_disabled = dui_theme_px(T_TOK_TRAFFIC_GLYPH_DISABLED_ALPHA);
    g_th.title_font_px = dui_theme_px(T_TOK_TEXT_TITLE_PX);
    if (g_th.title_font_px < DUI_FONT_MIN_PX) g_th.title_font_px = DUI_FONT_MIN_PX;
    const char* tf = dui_theme_str(T_TOK_FONT_UI, "title");
    snprintf(g_th.title_font, sizeof(g_th.title_font), "%s", tf != NULL ? tf : "title");
    g_th.menubar_h = dui_theme_px("--shell-menubar-height");
    if (g_th.menubar_h <= 0) g_th.menubar_h = T_MENUBAR_H;
}

static void theme_load(void) {
    dui_theme_load_default();
    theme_apply_tokens();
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
    uint32_t uuid;
    bool hello_ok;
    uint32_t version;
    uint32_t conn_flags;
    desk_evt_ring_hdr_t* ring;
    int32_t ring_shm_id;
    uint32_t ring_size;
    uint32_t evt_node;
    uint32_t caps;          /* effective server caps advertised at HELLO */
    bool subscribed;        /* WIN_SUBSCRIBE active (v0.2) */
    uint32_t sub_filter;    /* DESK_WIN_LIST_* filter for WIN_INFO */
    bool resync;            /* pushing a RESYNC marker (guards recursion) */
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

static server_t g_srv;

/* v1.1 hardware /dev/g2d capability probe cached at startup. */
static bool     g_g2d_available = false;
static uint32_t g_gpu_version = 0;
static uint32_t g_gpu_clock_hz = 0;
static bool     g_pgl_3d_available = false;

static pthread_mutex_t g_lock;

/* display / framebuffer */
static display_t g_display;
static graph_t* g_disp_graph;
static gfx_t g_fb;
static int32_t g_w, g_h;
static desk_rotation_t g_rotation = DESK_ROTATE_0;
static uint32_t g_scale = 1000;
static bool g_has_touch = false;
static desk_shape_t g_shape;
static bool g_shape_nonrect;
static desk_rect_t g_safe;
static bool g_flush_pending = false;

/* ---- damage ------------------------------------------------------------------
 * What changed since the last compose, in display pixels: a few rects,
 * merged when they touch, collapsing into their bounding box past
 * DAMAGE_MAX. Only they are recomposed and flushed. Rare changes (focus,
 * stacking, state, a window coming or going) damage everything. */
#define DAMAGE_MAX 8
static desk_rect_t g_damage[DAMAGE_MAX];
static int g_damage_n;
static bool g_damage_all = true;
/* Composed, not yet flushed: a busy display retries them. */
static grect_t g_flush_rects[DAMAGE_MAX];
static uint32_t g_flush_n;
static bool g_flush_all;
/* A commit waits for its FRAME_DONE even when it damaged nothing visible. */
static bool g_frames_pending;

static inline int32_t i_min2(int32_t a, int32_t b) { return a < b ? a : b; }
static inline int32_t i_max2(int32_t a, int32_t b) { return a > b ? a : b; }

static void damage_all(void) {
    g_damage_all = true;
}

static bool rects_touch(const desk_rect_t* a, const desk_rect_t* b) {
    return a->x <= b->x + b->w && b->x <= a->x + a->w &&
           a->y <= b->y + b->h && b->y <= a->y + a->h;
}

static void rect_union(desk_rect_t* a, const desk_rect_t* b) {
    int32_t x0 = i_min2(a->x, b->x), y0 = i_min2(a->y, b->y);
    int32_t x1 = i_max2(a->x + a->w, b->x + b->w), y1 = i_max2(a->y + a->h, b->y + b->h);
    a->x = x0; a->y = y0; a->w = x1 - x0; a->h = y1 - y0;
}

static void damage_rect(int32_t x, int32_t y, int32_t w, int32_t h) {
    if (g_damage_all) return;
    int32_t x0 = i_max2(x, 0), y0 = i_max2(y, 0);
    int32_t x1 = i_min2(x + w, g_w), y1 = i_min2(y + h, g_h);
    if (x0 >= x1 || y0 >= y1) return;
    desk_rect_t r = { x0, y0, x1 - x0, y1 - y0 };
    /* merge into a rect it touches, then fold any rect the union now touches */
    for (int i = 0; i < g_damage_n; i++) {
        if (!rects_touch(&g_damage[i], &r)) continue;
        rect_union(&g_damage[i], &r);
        for (int j = 0; j < g_damage_n; j++) {
            if (j == i || !rects_touch(&g_damage[i], &g_damage[j])) continue;
            rect_union(&g_damage[i], &g_damage[j]);
            g_damage[j] = g_damage[--g_damage_n];
            if (i == g_damage_n) i = j;
            j = -1;
        }
        return;
    }
    if (g_damage_n < DAMAGE_MAX) {
        g_damage[g_damage_n++] = r;
        return;
    }
    for (int i = 1; i < g_damage_n; i++) rect_union(&g_damage[0], &g_damage[i]);
    rect_union(&g_damage[0], &r);
    g_damage_n = 1;
}

/* pointer / keyboard state */
static int32_t g_ptr_x, g_ptr_y;
static uint32_t g_buttons;
static uint32_t g_mods;
static win_t* g_ptr_win;
static win_t* g_grab_win;
static win_t* g_lock_win;
static win_t* g_focus_win;
static bool g_dragging;
static win_t* g_drag_win;
static int32_t g_drag_dx, g_drag_dy;
static uint64_t g_last_title_click_ms;
static int32_t g_last_title_click_x, g_last_title_click_y;
static win_t* g_last_title_win;
/* drag started from a maximized titlebar: restore on the first motion */
static bool g_drag_from_max;
static int32_t g_drag_max_offx, g_drag_max_offy, g_drag_max_outer_w;

/* v1.0 CSD & decorated-border interactive resize state */
static bool g_resizing;
static win_t* g_resize_win;
static uint32_t g_resize_edges;
static int32_t g_resize_start_x, g_resize_start_y;
static int32_t g_resize_orig_x, g_resize_orig_y, g_resize_orig_w, g_resize_orig_h;
static uint64_t g_last_resize_cfg_ms;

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

static key_grab_t g_key_grabs[DESK_MAX_KEY_GRABS];
static gesture_grab_t g_gesture_grabs[DESK_MAX_GESTURE_GRABS];

/* v1.0 IME / virtual keyboard routing */
static conn_t* g_ime_conn;
static int32_t g_ime_win_id;

/* v1.0 drag-and-drop (DND) state */
static bool g_dnd_active;
static conn_t* g_dnd_src_conn;
static int32_t g_dnd_src_win_id;
static win_t* g_dnd_target;
static uint32_t g_dnd_actions;
static uint32_t g_dnd_flags;
static uint32_t g_dnd_len;
static char g_dnd_data[DESK_MAX_DND_INLINE];

/* v1.0 multi-touch tracking state */
typedef struct {
    bool active;
    int32_t id;
    int32_t x, y;
    int32_t start_x, start_y;
    win_t* target;
    uint64_t down_ms;
} touch_slot_t;
static touch_slot_t g_touch_slots[DESK_TOUCH_MAX];
static int32_t g_touch_primary_slot = -1;

/* multi-MIME clipboard */
#define MAX_CLIP_SLOTS 4
typedef struct {
    bool valid;
    char mime[64];
    uint8_t data[DESK_MAX_CLIPBOARD + 1];
    uint32_t len;
    uint32_t seq;
} clip_slot_t;
static clip_slot_t g_clip_slots[MAX_CLIP_SLOTS];
static uint32_t g_clip_seq;

/* ---- small helpers --------------------------------------------------------- */

static void copy_field(char* dst, size_t cap, const char* src) {
    size_t n = 0;
    while (src != NULL && n + 1 < cap && src[n] != 0) {
        dst[n] = src[n];
        n++;
    }
    dst[n] = 0;
}

static inline int32_t i_min(int32_t a, int32_t b) { return a < b ? a : b; }
static inline int32_t i_max(int32_t a, int32_t b) { return a > b ? a : b; }
static inline int32_t i_clamp(int32_t v, int32_t lo, int32_t hi) {
    if (lo > hi) return lo;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static desk_rect_t work_area(void);

static bool is_decorated(const win_t* w) {
    return (w->flags & DESK_WIN_FLAG_DECORATED) != 0 &&
           (w->type == DESK_WIN_TYPE_NORMAL || w->type == DESK_WIN_TYPE_DIALOG);
}

static uint32_t win_layer(const win_t* w) {
    return desk_win_layer_of(w->type);
}

static void win_outer_rect(const win_t* w, desk_rect_t* r) {
    if (is_decorated(w)) {
        r->x = w->x - WIN_BORDER;
        r->y = w->y - TITLE_H;
        r->w = w->w + 2 * WIN_BORDER;
        r->h = w->h + TITLE_H + WIN_BORDER;
    } else {
        r->x = w->x;
        r->y = w->y;
        r->w = w->w;
        r->h = w->h;
    }
}

static bool rect_contains(const desk_rect_t* r, int32_t x, int32_t y) {
    return x >= r->x && y >= r->y && x < r->x + r->w && y < r->y + r->h;
}

static win_t* find_win(int32_t id) {
    if (id <= 0) return NULL;
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (g_srv.wins[i].used && g_srv.wins[i].id == id)
            return &g_srv.wins[i];
    return NULL;
}

static surface_t* find_surface(int32_t id) {
    if (id <= 0) return NULL;
    for (int i = 0; i < MAX_SURFACES; i++)
        if (g_srv.surfaces[i].used && g_srv.surfaces[i].id == id)
            return &g_srv.surfaces[i];
    return NULL;
}

static win_t* win_for_surface(int32_t surface_id) {
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (g_srv.wins[i].used && g_srv.wins[i].surface_id == surface_id)
            return &g_srv.wins[i];
    return NULL;
}

static subsurface_t* find_subsurface(int32_t id) {
    if (id <= 0) return NULL;
    for (int i = 0; i < MAX_SUBSURFACES; i++)
        if (g_srv.subsurfaces[i].used && g_srv.subsurfaces[i].id == id)
            return &g_srv.subsurfaces[i];
    return NULL;
}

static subsurface_t* subsurface_for_surface(int32_t surface_id) {
    if (surface_id <= 0) return NULL;
    for (int i = 0; i < MAX_SUBSURFACES; i++)
        if (g_srv.subsurfaces[i].used && g_srv.subsurfaces[i].surface_id == surface_id)
            return &g_srv.subsurfaces[i];
    return NULL;
}

static uint32_t count_active_subsurfaces(void) {
    uint32_t n = 0;
    for (int i = 0; i < MAX_SUBSURFACES; i++)
        if (g_srv.subsurfaces[i].used) n++;
    return n;
}

static int count_wins(conn_t* c) {
    int n = 0;
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (g_srv.wins[i].used && g_srv.wins[i].conn == c) n++;
    return n;
}

static int count_surfaces(conn_t* c) {
    int n = 0;
    for (int i = 0; i < MAX_SURFACES; i++)
        if (g_srv.surfaces[i].used && g_srv.surfaces[i].conn == c) n++;
    return n;
}

/* ---- shm ------------------------------------------------------------------- */

static int32_t shm_alloc(uint32_t size) {
    static uint32_t seq = 1;
    for (int i = 0; i < 16; i++) {
        uint32_t s = seq++;
        key_t key = (key_t)(0x4445534Bu + (((uint32_t)getpid() & 0xffffu) << 16) +
                (s & 0xffffu));
        if (key == 0 || key == IPC_PRIVATE)
            key = (key_t)(s | 1u);
        int32_t id = shmget(key, (int)size, 0666 | IPC_CREAT | IPC_EXCL);
        if (id > 0)
            return id;
    }
    return -1;
}

static void shm_free(int32_t id, void* ptr) {
    if (ptr != NULL && ptr != (void*)-1)
        shmdt(ptr);
    if (id > 0)
        shmctl(id, IPC_RMID, NULL);
}

/* ---- events ---------------------------------------------------------------- */

static void conn_push_event(conn_t* c, uint16_t type, const void* payload,
        uint32_t plen, uint16_t flags) {
    if (c == NULL || !c->used || c->ring == NULL)
        return;
    desk_evt_ring_hdr_t* hdr = c->ring;
    uint32_t head = hdr->head;
    uint32_t tail = hdr->tail;
    if (head - tail >= hdr->slot_count - 1u) {
        /* Event ring overflow: silently dropping individual events (e.g. a
         * WIN_INFO REMOVED) would leave a shell's window list permanently
         * stale. Clear everything still queued and push a RESYNC marker
         * first so the client discards its list and re-pulls WIN_LIST; then
         * push the event that did not fit. */
        hdr->tail = head;
        if (!c->resync) {
            bool is_resync = (type == DESK_EVT_WIN_INFO && payload != NULL &&
                    plen >= sizeof(desk_evt_win_info_t) &&
                    ((const desk_evt_win_info_t*)payload)->kind == DESK_WIN_INFO_RESYNC);
            if (!is_resync) {
                desk_evt_win_info_t rev;
                memset(&rev, 0, sizeof(rev));
                rev.kind = DESK_WIN_INFO_RESYNC;
                c->resync = true;
                conn_push_event(c, DESK_EVT_WIN_INFO, &rev, sizeof(rev), 0);
                c->resync = false;
            }
        }
        head = hdr->head;
        tail = hdr->tail;
        if (head - tail >= hdr->slot_count - 1u)
            return; /* cannot happen with a sane ring, but never overflow */
    }
    void* slot = desk_evt_ring_slot(hdr, head);
    memset(slot, 0, DESK_EVENT_MAX_SIZE);
    desk_event_t* ev = (desk_event_t*)slot;
    desk_msg_hdr_init(&ev->hdr, type, 0, DESK_MSG_HEADER_SIZE + plen);
    ev->hdr.flags = flags;
    if (payload != NULL && plen > 0)
        memcpy(&ev->u, payload, plen);
    DESK_MB();
    hdr->head = head + 1u;
    if (c->evt_node != 0)
        vfs_wakeup(c->evt_node, VFS_EVT_RD);
}

static bool conn_ensure_ring(conn_t* c) {
    if (c->ring != NULL)
        return true;
    uint32_t bytes = (uint32_t)DESK_EVT_RING_BYTES(RING_SLOTS);
    int32_t id = shm_alloc(bytes);
    if (id <= 0)
        return false;
    void* p = shmat(id, 0, 0);
    if (p == NULL || p == (void*)-1) {
        shmctl(id, IPC_RMID, NULL);
        return false;
    }
    memset(p, 0, bytes);
    fsinfo_t info;
    memset(&info, 0, sizeof(info));
    info.type = FS_TYPE_CHAR | FS_TYPE_ANNOUNIMOUS;
    info.stat.uid = getuid();
    info.stat.gid = getgid();
    info.stat.mode = 0600;
    if (vfs_new_node(&info, 0, true, false) != 0) {
        shmdt(p);
        shmctl(id, IPC_RMID, NULL);
        return false;
    }
    desk_evt_ring_hdr_t* hdr = (desk_evt_ring_hdr_t*)p;
    hdr->magic = DESK_EVT_RING_MAGIC;
    hdr->version = DESK_VERSION;
    hdr->slot_count = RING_SLOTS;
    hdr->slot_size = DESK_EVENT_MAX_SIZE;
    hdr->head = 0;
    hdr->tail = 0;
    c->ring = hdr;
    c->ring_shm_id = id;
    c->ring_size = bytes;
    c->evt_node = info.node;
    return true;
}

static void conn_free_ring(conn_t* c) {
    if (c->ring != NULL) {
        shmdt(c->ring);
        c->ring = NULL;
    }
    if (c->ring_shm_id > 0) {
        shmctl(c->ring_shm_id, IPC_RMID, NULL);
        c->ring_shm_id = -1;
    }
    c->ring_size = 0;
    c->evt_node = 0;
}

/* ---- display descriptor / configure snapshot ------------------------------- */

static void fill_display_desc(desk_display_t* d) {
    memset(d, 0, sizeof(*d));
    d->index = 0;
    d->width = (uint32_t)g_w;
    d->height = (uint32_t)g_h;
    d->rotation = g_rotation;
    d->format = DESK_FORMAT_XRGB8888;
    d->scale = g_scale;
    d->dpi_x = (96u * g_scale) / 1000u;
    d->dpi_y = (96u * g_scale) / 1000u;
    d->refresh_hz = 60;
    d->flags = DESK_DISPLAY_FLAG_PRIMARY | (g_has_touch ? DESK_DISPLAY_FLAG_TOUCH : 0u);
    d->shape = g_shape;
    strncpy(d->name, "ewokos-desk", DESK_DISPLAY_NAME_MAX - 1);
}

static void broadcast_display_changed(uint32_t changed_mask) {
    desk_evt_display_changed_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.display_index = 0;
    ev.changed_mask = changed_mask;
    ev.width = (uint32_t)g_w;
    ev.height = (uint32_t)g_h;
    ev.rotation = g_rotation;
    ev.scale = g_scale;
    ev.safe = g_safe;
    ev.shape_type = g_shape.type;
    for (int i = 0; i < MAX_CONNS; i++) {
        conn_t* oc = &g_srv.conns[i];
        if (oc->used && oc->hello_ok && (oc->caps & DESK_CAP_DISPLAY_HOTPLUG) != 0)
            conn_push_event(oc, DESK_EVT_DISPLAY_CHANGED, &ev, sizeof(ev), 0);
    }
}

static void fill_configure(const win_t* w, desk_win_configure_t* c) {
    memset(c, 0, sizeof(*c));
    c->win_id = w->id;
    c->surface_id = w->surface_id;
    c->x = w->x;
    c->y = w->y;
    c->width = w->w;
    c->height = w->h;
    c->state = w->state;
    c->flags = w->flags;
    c->display_index = 0;
    c->epoch = w->epoch;
}

static void win_send_configure(win_t* w) {
    desk_evt_win_configure_t ev;
    fill_configure(w, &ev.conf);
    conn_push_event(w->conn, DESK_EVT_WIN_CONFIGURE, &ev, sizeof(ev), 0);
}

static void win_send_simple(win_t* w, uint16_t type, uint32_t value) {
    desk_evt_win_simple_t ev;
    ev.win_id = w->id;
    ev.value = value;
    conn_push_event(w->conn, type, &ev, sizeof(ev), 0);
}

static void win_touch(win_t* w) {
    w->epoch++;
    win_send_configure(w);
}

/* ---- v0.2 / v1.0 capabilities & window info -------------------------------- */

static bool conn_can(const conn_t* c, uint32_t cap) {
    if (c == NULL || !c->hello_ok)
        return false;
    return (c->caps & cap) != 0;
}

static void fill_win_info(const win_t* w, desk_win_info_t* info) {
    memset(info, 0, sizeof(*info));
    info->win_id = w->id;
    info->type = w->type;
    info->state = w->state;
    info->flags = w->flags;
    info->epoch = w->epoch;
    info->x = w->x;
    info->y = w->y;
    info->w = w->w;
    info->h = w->h;
    info->focused = (g_focus_win == w) ? 1u : 0u;
    info->z = w->z;
    info->title_len = (uint32_t)strlen(w->title);
    info->app_id_len = (uint32_t)strlen(w->app_id);
    info->mapped = w->mapped ? 1u : 0u;
}

/* List/event membership for one filter mode (include_all = false: default
 * filter; true: INCLUDE_ALL). Hidden (unmapped, not minimized) windows are
 * not listed; minimized windows stay listed so task switchers keep an entry
 * to restore them. */
static bool win_in_list_rule(const win_t* w, bool include_all) {
    if (w == NULL)
        return false;
    if (!w->mapped && w->state != DESK_WIN_STATE_MINIMIZED)
        return false;
    if (include_all)
        return true;
    if (w->type != DESK_WIN_TYPE_NORMAL && w->type != DESK_WIN_TYPE_DIALOG)
        return false;
    if ((w->flags & DESK_WIN_FLAG_SKIP_TASKBAR) != 0)
        return false;
    return true;
}

/* Membership diff per filter mode: prev (info_vis) -> now. Emits ADDED when a
 * window enters a mode's set, REMOVED when it leaves, CHANGED when it stays;
 * nothing when absent both before and after. Each subscribed connection gets
 * the kind for its own sub_filter; REMOVED is delivered even though the
 * window no longer matches the filter. */
static void win_info_diff(win_t* w, bool include_all_now0, bool include_all_now1) {
    if (w == NULL)
        return;
    bool now[2] = { include_all_now0, include_all_now1 };
    uint32_t kind[2] = { 0, 0 };
    for (int m = 0; m < 2; m++) {
        bool prev = w->info_vis[m] != 0;
        if (!prev && now[m])
            kind[m] = DESK_WIN_INFO_ADDED;
        else if (prev && !now[m])
            kind[m] = DESK_WIN_INFO_REMOVED;
        else if (prev && now[m])
            kind[m] = DESK_WIN_INFO_CHANGED;
        else
            kind[m] = 0;
        w->info_vis[m] = now[m] ? 1u : 0u;
    }
    if (kind[0] == 0 && kind[1] == 0)
        return;
    for (int i = 0; i < MAX_CONNS; i++) {
        conn_t* c = &g_srv.conns[i];
        if (!c->used || !c->hello_ok || !c->subscribed)
            continue;
        int m = (c->sub_filter & DESK_WIN_LIST_INCLUDE_ALL) != 0 ? 1 : 0;
        if (kind[m] == 0)
            continue;
        desk_evt_win_info_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.kind = kind[m];
        if (kind[m] == DESK_WIN_INFO_REMOVED)
            ev.info.win_id = w->id;
        else
            fill_win_info(w, &ev.info);
        conn_push_event(c, DESK_EVT_WIN_INFO, &ev, sizeof(ev), 0);
    }
}

static void win_info_changed(win_t* w) {
    if (w == NULL)
        return;
    win_info_diff(w, win_in_list_rule(w, false), win_in_list_rule(w, true));
}

/* Recompute membership from scratch (used when a subscription filter
 * changes): sync info_vis without emitting events; the subscriber receives a
 * SNAPSHOT and re-pulls WIN_LIST. */
static void win_info_sync_vis(void) {
    for (int i = 0; i < MAX_WINDOWS; i++) {
        win_t* w = &g_srv.wins[i];
        if (!w->used)
            continue;
        w->info_vis[0] = win_in_list_rule(w, false) ? 1u : 0u;
        w->info_vis[1] = win_in_list_rule(w, true) ? 1u : 0u;
    }
}

/* Remove a window from every filter set, emitting REMOVED to subscribers that
 * previously saw it. */
static void win_info_removed(win_t* w) {
    if (w == NULL)
        return;
    win_info_diff(w, false, false);
}

/* A connection is a privileged Shell/WM if it negotiated DESK_CONN_FLAG_SHELL
 * explicitly (v1.0) or owns a PANEL window (legacy compatibility). */
static bool conn_has_panel(const conn_t* c) {
    if (c == NULL)
        return false;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        const win_t* w = &g_srv.wins[i];
        if (w->used && w->conn == c && w->type == DESK_WIN_TYPE_PANEL)
            return true;
    }
    return false;
}

static bool conn_is_shell(const conn_t* c) {
    if (c == NULL || !c->hello_ok)
        return false;
    if ((c->conn_flags & DESK_CONN_FLAG_SHELL) != 0)
        return true;
    return conn_has_panel(c);
}

static conn_t* find_ime_conn(void) {
    if (g_ime_conn != NULL && g_ime_conn->used && g_ime_conn->hello_ok)
        return g_ime_conn;
    for (int i = 0; i < MAX_CONNS; i++) {
        conn_t* c = &g_srv.conns[i];
        if (c->used && c->hello_ok && (c->conn_flags & DESK_CONN_FLAG_SHELL) != 0)
            return c;
    }
    return NULL;
}

static void ime_notify_inactive(int32_t win_id) {
    if (g_ime_win_id != win_id || win_id <= 0)
        return;
    g_ime_win_id = 0;
    conn_t* ime = find_ime_conn();
    if (ime == NULL)
        return;
    desk_evt_text_input_state_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.win_id = win_id;
    ev.active = 0;
    conn_push_event(ime, DESK_EVT_TEXT_INPUT_STATE, &ev, sizeof(ev), 0);
}

static bool conn_can_set_win_state(const conn_t* c, const win_t* w) {
    if (w == NULL)
        return false;
    if (w->conn == c)
        return true;
    if (w->type != DESK_WIN_TYPE_NORMAL && w->type != DESK_WIN_TYPE_DIALOG)
        return false;
    return conn_is_shell(c);
}

static win_t* find_modal_child(const win_t* parent) {
    if (parent == NULL)
        return NULL;
    win_t* best = NULL;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        win_t* w = &g_srv.wins[i];
        if (!w->used || !w->mapped)
            continue;
        if (w->parent_id == parent->id && (w->parent_flags & DESK_PARENT_MODAL) != 0) {
            if (best == NULL || w->z > best->z)
                best = w;
        }
    }
    return best;
}

static bool win_is_ancestor(int32_t maybe_ancestor_id, int32_t win_id) {
    int32_t cur = win_id;
    for (int depth = 0; depth < MAX_WINDOWS && cur > 0; depth++) {
        if (cur == maybe_ancestor_id)
            return true;
        win_t* w = find_win(cur);
        if (w == NULL)
            break;
        cur = w->parent_id;
    }
    return false;
}

/* ---- focus / stacking ------------------------------------------------------ */

static uint32_t eff_flags(uint32_t type, uint32_t req) {
    uint32_t f = req & DESK_WIN_FLAG_CLIENT_MASK;
    if (type == DESK_WIN_TYPE_DESKTOP || type == DESK_WIN_TYPE_PANEL ||
            type == DESK_WIN_TYPE_TOOLTIP || type == DESK_WIN_TYPE_NOTIFICATION) {
        f &= ~(DESK_WIN_FLAG_DECORATED | DESK_WIN_FLAG_RESIZABLE |
               DESK_WIN_FLAG_MAXIMIZABLE | DESK_WIN_FLAG_MINIMIZABLE);
    }
    if (type == DESK_WIN_TYPE_DESKTOP || type == DESK_WIN_TYPE_PANEL ||
            type == DESK_WIN_TYPE_TOOLTIP || type == DESK_WIN_TYPE_NOTIFICATION)
        f |= DESK_WIN_FLAG_NO_FOCUS;
    if (type == DESK_WIN_TYPE_POPUP || type == DESK_WIN_TYPE_TOOLTIP ||
            type == DESK_WIN_TYPE_PANEL) {
        if ((req & DESK_WIN_FLAG_POSITION_FIXED) == 0)
            f &= ~DESK_WIN_FLAG_POSITION_FIXED;
    } else {
        f &= ~DESK_WIN_FLAG_POSITION_FIXED;
    }
    return f;
}

static void damage_win(const win_t* w);

static void release_lock_grab(win_t* w) {
    if (w == NULL) return;
    if (g_lock_win == w) g_lock_win = NULL;
    if (g_grab_win == w) g_grab_win = NULL;
}

static void set_focus(win_t* w) {
    /* Redirect focus to any mapped modal child of w. */
    for (int depth = 0; depth < MAX_WINDOWS && w != NULL; depth++) {
        win_t* modal = find_modal_child(w);
        if (modal == NULL)
            break;
        w = modal;
    }
    if (w != NULL && (w->flags & DESK_WIN_FLAG_NO_FOCUS) != 0)
        return;
    if (w != NULL && !w->mapped)
        return;
    if (g_focus_win == w && (w == NULL || w->focused))
        return;
    win_t* old = g_focus_win;
    /* Update the authoritative focus pointer before broadcasting WIN_INFO so
     * fill_win_info() reports the final single-focus state: old focused=0 and
     * new focused=1, never both 1 in the same frame. */
    g_focus_win = w;
    if (old != NULL) {
        old->focused = false;
        release_lock_grab(old);
        ime_notify_inactive(old->id);
        /* pointer routing re-evaluates on the next motion event */
        win_send_simple(old, DESK_EVT_WIN_FOCUS_OUT, 0);
    }
    if (w != NULL) {
        w->focused = true;
        win_send_simple(w, DESK_EVT_WIN_FOCUS_IN, 0);
    }
    if (old != NULL) {
        win_info_changed(old);
        damage_win(old);
    }
    if (w != NULL) {
        win_info_changed(w);
        damage_win(w);
    }
}

static void focus_next(void) {
    win_t* best = NULL;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        win_t* w = &g_srv.wins[i];
        if (!w->used || !w->mapped) continue;
        if (w->flags & DESK_WIN_FLAG_NO_FOCUS) continue;
        if (w->type != DESK_WIN_TYPE_NORMAL && w->type != DESK_WIN_TYPE_DIALOG) continue;
        if (best == NULL ||
                (win_layer(w) > win_layer(best)) ||
                (win_layer(w) == win_layer(best) && w->z > best->z))
            best = w;
    }
    set_focus(best);
}

static void win_raise_single(win_t* w) {
    if (w == NULL) return;
    uint32_t wl = win_layer(w);
    bool already_top = true;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        win_t* o = &g_srv.wins[i];
        if (o == w || !o->used || !o->mapped) continue;
        if (win_layer(o) == wl && o->z >= w->z) {
            already_top = false;
            break;
        }
    }
    if (already_top) return;
    w->z = ++g_srv.next_z;
    win_info_changed(w);
    damage_win(w);
}

static void win_raise(win_t* w) {
    if (w == NULL) return;
    win_raise_single(w);
    /* Keep mapped transient/modal children stacked above their parent. */
    for (int i = 0; i < MAX_WINDOWS; i++) {
        win_t* ch = &g_srv.wins[i];
        if (ch->used && ch->mapped && ch->parent_id == w->id)
            win_raise(ch);
    }
}

/* ---- v0.2 window state machine --------------------------------------------- */

/* Maximized content geometry fills the display safe area, keeping the frame
 * (titlebar + border) inside it. */
static void apply_maximized_geom(win_t* w) {
    desk_rect_t wa = work_area();
    int32_t padx = is_decorated(w) ? WIN_BORDER : 0;
    int32_t padtop = is_decorated(w) ? TITLE_H : 0;
    int32_t padbot = is_decorated(w) ? WIN_BORDER : 0;
    w->x = wa.x + padx;
    w->y = wa.y + padtop;
    w->w = i_max(1, wa.w - 2 * padx);
    w->h = i_max(1, wa.h - padtop - padbot);
}

static void apply_fullscreen_geom(win_t* w) {
    w->x = 0;
    w->y = 0;
    w->w = g_w;
    w->h = g_h;
}

static void win_emit_state(win_t* w) {
    desk_evt_win_state_t sev;
    sev.win_id = w->id;
    sev.state = w->state;
    sev.epoch = w->epoch;
    sev.reserved = 0;
    conn_push_event(w->conn, DESK_EVT_WIN_STATE, &sev, sizeof(sev), 0);
}

/* Core state transition. Idempotent (returns without any event when the
 * requested state is already in effect). Returns DESK_OK / DESK_ERR_INVAL. */
static int32_t win_change_state(win_t* w, uint32_t req) {
    if (w == NULL)
        return DESK_ERR_NOSUCH;
    if (req > DESK_WIN_STATE_FULLSCREEN)
        return DESK_ERR_INVAL;
    if (w->state == req)
        return DESK_OK; /* idempotent: no event, no epoch bump */

    uint32_t old = w->state;
    uint32_t ns = req;
    bool was_minimized = false;

    if (old == DESK_WIN_STATE_MINIMIZED) {
        /* Un-minimize: restore the state captured before minimizing. If the
         * request is MAXIMIZED/FULLSCREEN, restore that state's geometry
         * first and then transition into req below. */
        uint32_t restored = w->prev_state;
        was_minimized = true;
        w->mapped = true;
        if (req == DESK_WIN_STATE_NORMAL) {
            ns = restored;
        } else {
            /* restore prev_state geometry before applying req */
            if (restored == DESK_WIN_STATE_MAXIMIZED)
                apply_maximized_geom(w);
            else if (restored == DESK_WIN_STATE_FULLSCREEN)
                apply_fullscreen_geom(w);
            else if (w->has_restore) {
                w->x = w->rx; w->y = w->ry; w->w = w->rw; w->h = w->rh;
                w->has_restore = false;
            }
            ns = req;
        }
    }

    if (ns == DESK_WIN_STATE_MINIMIZED) {
        bool had_focus = (g_focus_win == w);
        w->prev_state = old;
        w->state = DESK_WIN_STATE_MINIMIZED;
        w->mapped = false;          /* unmapped: no composition, no hit test */
        w->epoch++;
        if (had_focus) {
            w->focused = false;
            release_lock_grab(w);
            win_send_simple(w, DESK_EVT_WIN_FOCUS_OUT, 0);
            g_focus_win = NULL;
        }
        win_emit_state(w);
        win_send_configure(w);
        win_info_changed(w);
        if (had_focus)
            focus_next();
        damage_all();
        return DESK_OK;
    }

    if (ns == DESK_WIN_STATE_MAXIMIZED || ns == DESK_WIN_STATE_FULLSCREEN) {
        if (!w->has_restore) {
            w->rx = w->x; w->ry = w->y; w->rw = w->w; w->rh = w->h;
            w->has_restore = true;
        }
        w->state = ns;
        if (ns == DESK_WIN_STATE_MAXIMIZED)
            apply_maximized_geom(w);
        else
            apply_fullscreen_geom(w);
    } else {
        w->state = DESK_WIN_STATE_NORMAL;
        if (w->has_restore) {
            w->x = w->rx; w->y = w->ry; w->w = w->rw; w->h = w->rh;
            w->has_restore = false;
        }
    }
    w->epoch++;
    if (was_minimized)
        win_raise(w);
    win_emit_state(w);
    win_send_configure(w);
    win_info_changed(w);
    if (was_minimized && (w->flags & DESK_WIN_FLAG_NO_FOCUS) == 0 &&
            (w->type == DESK_WIN_TYPE_NORMAL || w->type == DESK_WIN_TYPE_DIALOG))
        set_focus(w);
    damage_all();
    return DESK_OK;
}

/* ---- hit testing ----------------------------------------------------------- */

typedef struct {
    win_t* win;
    int part;       /* 0 content, 1 titlebar, 2 close, 3 maximize, 4 minimize, 5 resize */
    uint32_t edges; /* DESK_EDGE_* mask when part == HIT_RESIZE */
} hit_t;

#define HIT_CONTENT  0
#define HIT_TITLE    1
#define HIT_CLOSE    2
#define HIT_MAXIMIZE 3
#define HIT_MINIMIZE 4
#define HIT_RESIZE   5

#define RESIZE_OUTER_PAD 5
#define RESIZE_INNER_PAD 4
#define RESIZE_CORNER_SZ 14

/* Only decorated windows in NORMAL state with DESK_WIN_FLAG_RESIZABLE can be
 * edge/corner resized (maximized, fullscreen, and fixed-size windows cannot). */
static bool can_border_resize(const win_t* w) {
    return w != NULL && is_decorated(w) &&
           w->state == DESK_WIN_STATE_NORMAL &&
           (w->flags & DESK_WIN_FLAG_RESIZABLE) != 0;
}

static uint32_t resize_edges_at(const win_t* w, int32_t x, int32_t y) {
    if (!can_border_resize(w)) return 0;
    desk_rect_t outer;
    win_outer_rect(w, &outer);
    int32_t x0 = outer.x - RESIZE_OUTER_PAD;
    int32_t y0 = outer.y - RESIZE_OUTER_PAD;
    int32_t x1 = outer.x + outer.w + RESIZE_OUTER_PAD;
    int32_t y1 = outer.y + outer.h + RESIZE_OUTER_PAD;
    if (x < x0 || y < y0 || x >= x1 || y >= y1) return 0;

    bool on_left   = x < outer.x + RESIZE_INNER_PAD;
    bool on_right  = x >= outer.x + outer.w - RESIZE_INNER_PAD;
    bool on_top    = y < outer.y + RESIZE_INNER_PAD;
    bool on_bottom = y >= outer.y + outer.h - RESIZE_INNER_PAD;

    if (!on_left && !on_right && !on_top && !on_bottom) return 0;

    /* Generous corner hit zones when already on an edge. */
    uint32_t edges = 0;
    if (on_left)   edges |= DESK_EDGE_LEFT;
    if (on_right)  edges |= DESK_EDGE_RIGHT;
    if (on_top)    edges |= DESK_EDGE_TOP;
    if (on_bottom) edges |= DESK_EDGE_BOTTOM;

    if (on_left || on_right) {
        if (y < outer.y + RESIZE_CORNER_SZ) edges |= DESK_EDGE_TOP;
        else if (y >= outer.y + outer.h - RESIZE_CORNER_SZ) edges |= DESK_EDGE_BOTTOM;
    }
    if (on_top || on_bottom) {
        if (x < outer.x + RESIZE_CORNER_SZ) edges |= DESK_EDGE_LEFT;
        else if (x >= outer.x + outer.w - RESIZE_CORNER_SZ) edges |= DESK_EDGE_RIGHT;
    }
    return edges;
}

/* Traffic lights (spec §1): left to right CLOSE, MINIMIZE, MAXIMIZE/GREEN.
 * d=12, pitch 20, left pad 14 from the outer (window) left edge, vertically
 * centred in the 38px titlebar. Hit boxes are 20x20 centred on each circle,
 * computed from the exact same centre as the drawing. */
static const int k_tl_parts[3] = { HIT_CLOSE, HIT_MINIMIZE, HIT_MAXIMIZE };

static void button_center(const win_t* w, int part, int32_t* cx, int32_t* cy) {
    int idx = 0;
    for (int i = 0; i < 3; i++)
        if (k_tl_parts[i] == part) idx = i;
    int32_t ox = w->x - WIN_BORDER;
    int32_t oy = w->y - WIN_BORDER - TITLE_H; /* outer top */
    (void)oy;
    int32_t title_y = w->y - TITLE_H;
    *cx = ox + g_th.tl_pad + idx * g_th.tl_pitch;
    *cy = title_y + g_th.title_h / 2;
}

static void button_rect(const win_t* w, int part, desk_rect_t* r) {
    int32_t cx, cy;
    button_center(w, part, &cx, &cy);
    r->x = cx - g_th.tl_hit / 2;
    r->y = cy - g_th.tl_hit / 2;
    r->w = g_th.tl_hit;
    r->h = g_th.tl_hit;
}

/* Point-in-rounded-rect for hit testing (integer pixels). Pixels outside the
 * rounded outline are pass-through, matching what is drawn. */
static bool rr_contains(const desk_rect_t* r, int32_t radius, int32_t x, int32_t y) {
    if (x < r->x || y < r->y || x >= r->x + r->w || y >= r->y + r->h)
        return false;
    if (radius <= 0)
        return true;
    int32_t rad = radius;
    if (rad * 2 > r->w) rad = r->w / 2;
    if (rad * 2 > r->h) rad = r->h / 2;
    /* pixel centre coordinates relative to the nearest corner arc centre */
    int32_t dx = 0, dy = 0;
    int32_t px2 = 2 * x + 1, py2 = 2 * y + 1;
    int32_t l2 = 2 * r->x + 2 * rad, r2 = 2 * (r->x + r->w - rad);
    int32_t t2 = 2 * r->y + 2 * rad, b2 = 2 * (r->y + r->h - rad);
    if (px2 < l2) dx = l2 - px2;
    else if (px2 > r2) dx = px2 - r2;
    if (py2 < t2) dy = t2 - py2;
    else if (py2 > b2) dy = py2 - b2;
    if (dx == 0 || dy == 0)
        return true;
    return dx * dx + dy * dy <= (2 * rad) * (2 * rad);
}

static hit_t hit_at(int32_t x, int32_t y) {
    hit_t res = { NULL, HIT_CONTENT, 0 };
    win_t* cand[MAX_WINDOWS];
    int n = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        win_t* w = &g_srv.wins[i];
        if (!w->used || !w->mapped) continue;
        if (find_surface(w->surface_id) == NULL) continue;
        desk_rect_t outer;
        win_outer_rect(w, &outer);
        bool in_outer = is_decorated(w) ? rr_contains(&outer, WIN_RADIUS, x, y)
                                        : rect_contains(&outer, x, y);
        if (in_outer || resize_edges_at(w, x, y) != 0)
            cand[n++] = w;
    }
    /* sort topmost first: higher layer first, then higher z */
    for (int i = 1; i < n; i++) {
        win_t* key = cand[i];
        uint32_t kl = win_layer(key);
        int j = i - 1;
        while (j >= 0) {
            uint32_t jl = win_layer(cand[j]);
            if (jl > kl || (jl == kl && cand[j]->z >= key->z))
                break;
            cand[j + 1] = cand[j];
            j--;
        }
        cand[j + 1] = key;
    }
    for (int i = 0; i < n; i++) {
        win_t* w = cand[i];
        if (is_decorated(w)) {
            /* hit priority: CLOSE > MINIMIZE > MAXIMIZE > resize edges > titlebar > content.
             * Disabled buttons still swallow the hit so drag/resize never
             * starts underneath them. */
            for (int k = 0; k < 3; k++) {
                desk_rect_t br;
                button_rect(w, k_tl_parts[k], &br);
                if (rect_contains(&br, x, y)) {
                    res.win = w; res.part = k_tl_parts[k]; res.edges = 0; return res;
                }
            }
            uint32_t edges = resize_edges_at(w, x, y);
            if (edges != 0) {
                res.win = w; res.part = HIT_RESIZE; res.edges = edges; return res;
            }
            desk_rect_t outer;
            win_outer_rect(w, &outer);
            if (!rr_contains(&outer, WIN_RADIUS, x, y))
                continue;
            if (y < w->y) {
                res.win = w; res.part = HIT_TITLE; res.edges = 0; return res;
            }
        }
        desk_rect_t content = { w->x, w->y, w->w, w->h };
        if (rect_contains(&content, x, y)) {
            res.win = w; res.part = HIT_CONTENT; res.edges = 0; return res;
        }
        res.win = w; res.part = HIT_TITLE; res.edges = 0; return res;
    }
    return res;
}

static win_t* pointer_target_at(int32_t x, int32_t y) {
    hit_t h = hit_at(x, y);
    if (h.win == NULL)
        return NULL;
    if (h.part != 0)
        return NULL;
    if (h.win->flags & DESK_WIN_FLAG_NO_INPUT)
        return NULL;
    return h.win;
}

/* ---- compositor ------------------------------------------------------------ */

/* Everything a window paints: its frame and shadow when decorated. */
static void win_extent(const win_t* w, desk_rect_t* r) {
    if (!is_decorated(w)) {
        r->x = w->x; r->y = w->y; r->w = w->w; r->h = w->h;
        return;
    }
    int32_t blur = g_th.shadow_blur > 0 ? g_th.shadow_blur : 0;
    int32_t dy = g_th.shadow_dy;
    r->x = w->x - WIN_BORDER - blur;
    r->y = w->y - TITLE_H - blur + (dy < 0 ? dy : 0);
    r->w = w->w + 2 * WIN_BORDER + 2 * blur;
    r->h = w->h + TITLE_H + WIN_BORDER + 2 * blur + (dy < 0 ? -dy : dy);
}

static void damage_win(const win_t* w) {
    if (w == NULL || !w->mapped) return;
    desk_rect_t r;
    win_extent(w, &r);
    damage_rect(r.x, r.y, r.w, r.h);
}

/* The pointer glyph's box (offset by up to -8 px for centered resize cursors). */
#define CURSOR_W 19
#define CURSOR_H 19

static void damage_cursor(int32_t x, int32_t y) {
    damage_rect(x - 9, y - 9, CURSOR_W + 9, CURSOR_H + 9);
}

/* A focused window's traffic lights follow the pointer (hover, glyphs). */
static void damage_title_hover(int32_t x, int32_t y) {
    win_t* w = g_focus_win;
    if (w == NULL || !w->mapped || !is_decorated(w)) return;
    if (y < w->y - TITLE_H || y >= w->y || x < w->x - WIN_BORDER || x >= w->x + w->w + WIN_BORDER)
        return;
    damage_rect(w->x - WIN_BORDER, w->y - TITLE_H, w->w + 2 * WIN_BORDER, TITLE_H);
}

/* ---- L1 decoration drawing (Desktop Visual Spec v1 §1) -------------------- */

static inline float d_abs(float v) { return v < 0.0f ? -v : v; }
static inline float d_min(float a, float b) { return a < b ? a : b; }
static inline float d_max(float a, float b) { return a > b ? a : b; }
static inline float d_clamp(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Signed distance to a rounded rect (negative inside); pixel centres at +0.5 */
static float d_sdf(float px, float py, float x, float y, float w, float h, float r) {
    float hw = w * 0.5f, hh = h * 0.5f;
    float cx = x + hw, cy = y + hh;
    float rr = d_min(r, d_min(hw, hh));
    float qx = d_abs(px - cx) - (hw - rr);
    float qy = d_abs(py - cy) - (hh - rr);
    float ox = d_max(qx, 0.0f), oy = d_max(qy, 0.0f);
    float outside = __builtin_sqrtf(ox * ox + oy * oy);
    float inside = d_min(d_max(qx, qy), 0.0f);
    return outside + inside - rr;
}

static inline uint32_t d_blend(uint32_t dst, uint32_t src) {
    uint32_t sa = src >> 24;
    if (sa == 0u) return dst;
    uint32_t da = dst >> 24;
    if (sa == 255u) return src | 0xFF000000u;
    uint32_t inv = 255u - sa;
    uint32_t out_a = sa + da * inv / 255u;
    if (out_a == 0u) return 0u;
    uint32_t sr = (src >> 16) & 0xFFu, sg = (src >> 8) & 0xFFu, sb = src & 0xFFu;
    uint32_t dr = (dst >> 16) & 0xFFu, dg = (dst >> 8) & 0xFFu, db = dst & 0xFFu;
    uint32_t dw = da * inv / 255u;
    uint32_t r = (sr * sa + dr * dw) / out_a;
    uint32_t g = (sg * sa + dg * dw) / out_a;
    uint32_t b = (sb * sa + db * dw) / out_a;
    if (r > 255u) r = 255u;
    if (g > 255u) g = 255u;
    if (b > 255u) b = 255u;
    if (out_a > 255u) out_a = 255u;
    return (out_a << 24) | (r << 16) | (g << 8) | b;
}

/* The region being composed; every draw below stays inside it. */
static int32_t g_clip_x0, g_clip_y0, g_clip_x1, g_clip_y1;

static void set_clip(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    g_clip_x0 = x0; g_clip_y0 = y0; g_clip_x1 = x1; g_clip_y1 = y1;
    dui_draw_set_clip(x0, y0, x1 - x0, y1 - y0);
}

static bool clip_touches(int32_t x, int32_t y, int32_t w, int32_t h) {
    return x < g_clip_x1 && x + w > g_clip_x0 && y < g_clip_y1 && y + h > g_clip_y0;
}

static void fill_clipped(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
    int32_t x0 = i_max2(x, g_clip_x0), y0 = i_max2(y, g_clip_y0);
    int32_t x1 = i_min2(x + w, g_clip_x1), y1 = i_min2(y + h, g_clip_y1);
    if (x0 < x1 && y0 < y1) gfx_fill(&g_fb, x0, y0, x1 - x0, y1 - y0, color);
}

static void blend_px(int32_t x, int32_t y, uint32_t color, uint32_t cov256) {
    if (cov256 == 0u || x < g_clip_x0 || y < g_clip_y0 || x >= g_clip_x1 || y >= g_clip_y1)
        return;
    uint32_t a = color >> 24;
    a = (a * cov256) >> 8;
    if (a > 255u) a = 255u;
    uint32_t* p = &g_fb.px[(uint32_t)y * (uint32_t)g_fb.stride_px + (uint32_t)x];
    *p = d_blend(*p, (color & 0x00FFFFFFu) | (a << 24));
}

static void blend_hline(int32_t x0, int32_t x1, int32_t y, uint32_t color) {
    for (int32_t x = x0; x <= x1; x++)
        blend_px(x, y, color, 256u);
}

static bool pointer_in_rect(const desk_rect_t* r) {
    if (g_lock_win != NULL)
        return false;
    return g_ptr_x >= r->x && g_ptr_x < r->x + r->w &&
           g_ptr_y >= r->y && g_ptr_y < r->y + r->h;
}

static bool pointer_in_tl_group(const win_t* w) {
    if (g_lock_win != NULL || g_ptr_y < w->y - TITLE_H || g_ptr_y >= w->y)
        return false;
    int32_t cx0, cy0, cx1, cy1;
    button_center(w, HIT_CLOSE, &cx0, &cy0);
    button_center(w, HIT_MAXIMIZE, &cx1, &cy1);
    (void)cy0; (void)cy1;
    return g_ptr_x >= cx0 - g_th.tl_hit / 2 && g_ptr_x < cx1 + g_th.tl_hit / 2;
}

static uint32_t brighten(uint32_t c, int pct) {
    uint32_t r = (c >> 16) & 0xFFu, g = (c >> 8) & 0xFFu, b = c & 0xFFu;
    r = r + (255u - r) * (uint32_t)pct / 100u;
    g = g + (255u - g) * (uint32_t)pct / 100u;
    b = b + (255u - b) * (uint32_t)pct / 100u;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static bool button_enabled(const win_t* w, int part) {
    if (part == HIT_MAXIMIZE)
        return (w->flags & DESK_WIN_FLAG_MAXIMIZABLE) != 0;
    if (part == HIT_MINIMIZE)
        return (w->flags & DESK_WIN_FLAG_MINIMIZABLE) != 0;
    return true;
}

static void glyph_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
    for (int32_t i = 0; i < w; i++) {
        blend_px(x + i, y, color, 256u);
        blend_px(x + i, y + h - 1, color, 256u);
    }
    for (int32_t j = 0; j < h; j++) {
        blend_px(x, y + j, color, 256u);
        blend_px(x + w - 1, y + j, color, 256u);
    }
}

static void draw_tl_glyph(int part, int32_t cx, int32_t cy, bool maximized,
        uint32_t color) {
    if (part == HIT_CLOSE) {
        for (int i = -2; i <= 2; i++) {
            blend_px(cx + i, cy + i, color, 256u);
            blend_px(cx + i, cy - i, color, 256u);
        }
        blend_px(cx, cy, color, 256u);
    } else if (part == HIT_MINIMIZE) {
        for (int i = -3; i <= 3; i++)
            blend_px(cx + i, cy, color, 256u);
    } else if (!maximized) {
        /* maximize: single frame */
        glyph_rect(cx - 3, cy - 3, 7, 7, color);
    } else {
        /* restore: two overlapping frames (back top-left, front lower-right) */
        glyph_rect(cx - 3, cy - 3, 5, 5, color);
        glyph_rect(cx - 1, cy - 1, 5, 5, color);
    }
}

static void draw_traffic_lights(const win_t* w) {
    bool focused = w->focused;
    bool group_hover = focused && pointer_in_tl_group(w);
    int32_t title_y = w->y - TITLE_H;
    for (int k = 0; k < 3; k++) {
        int part = k_tl_parts[k];
        int32_t cx, cy;
        button_center(w, part, &cx, &cy);
        desk_rect_t hit;
        button_rect(w, part, &hit);
        bool hover = focused && pointer_in_rect(&hit);
        bool enabled = button_enabled(w, part);

        uint32_t fill, ring;
        if (!enabled) {
            fill = g_th.tl_disabled_fill;
            ring = g_th.tl_disabled_ring;
        } else if (!focused) {
            fill = g_th.tl_inactive_fill;
            ring = g_th.tl_inactive_ring;
        } else {
            if (part == HIT_CLOSE) { fill = g_th.tl_close; ring = g_th.tl_close_ring; }
            else if (part == HIT_MINIMIZE) { fill = g_th.tl_min; ring = g_th.tl_min_ring; }
            else { fill = g_th.tl_max; ring = g_th.tl_max_ring; }
            if (hover) fill = brighten(fill, g_th.tl_hover_pct);
        }
        /* 1px darker ring + fill + subtle top highlight */
        dui_draw_circle_fill(&g_fb, cx, cy, g_th.tl_d / 2, 0xFF000000u | (ring & 0xFFFFFFu));
        dui_draw_circle_fill(&g_fb, cx, cy, g_th.tl_d / 2 - 1, 0xFF000000u | (fill & 0xFFFFFFu));
        dui_draw_circle_fill(&g_fb, cx, cy - 2, 3, g_th.tl_highlight);

        if (group_hover) {
            uint32_t glyph = enabled ? g_th.tl_glyph :
                    (g_th.tl_glyph & 0x00FFFFFFu) |
                    ((uint32_t)g_th.tl_glyph_alpha_disabled << 24);
            draw_tl_glyph(part, cx, cy, w->state == DESK_WIN_STATE_MAXIMIZED, glyph);
        }
        (void)title_y;
    }
}

/* `text` centred in the title box from x0, clipped to the compose region. */
static void title_text_box(dui_font_t* f, int32_t px, int32_t x0, int32_t oy, int32_t avail,
        const char* text, bool focused) {
    int32_t cx0 = i_max2(x0, g_clip_x0), cy0 = i_max2(oy + 1, g_clip_y0);
    int32_t cx1 = i_min2(x0 + avail, g_clip_x1), cy1 = i_min2(oy + TITLE_H - 1, g_clip_y1);
    if (cx0 >= cx1 || cy0 >= cy1) return;
    if (px < DUI_FONT_MIN_PX) px = DUI_FONT_MIN_PX;
    dui_text_draw_box_clipped(&g_fb, f, px, x0, oy + 1, avail, TITLE_H - 2, text,
            0xFF000000u | (focused ? g_th.title_fg_active : g_th.title_fg_inactive),
            DUI_ALIGN_CENTER, true, true, cx0, cy0, cx1 - cx0, cy1 - cy0);
}

/* Centred, single-line title with ellipsis, clipped between the traffic-light
 * group and the right edge of the titlebar. */
static void draw_title_text(const win_t* w, int32_t ox, int32_t oy, int32_t ow) {
    int32_t cx_max, cy;
    button_center(w, HIT_MAXIMIZE, &cx_max, &cy);
    (void)cy;
    int32_t x0 = cx_max + g_th.tl_hit / 2 + 4;
    int32_t x1 = ox + ow - 8;
    int32_t avail = x1 - x0;
    if (avail <= 0) return;
    dui_font_t* f = dui_font_family(g_th.title_font);
    if (f == NULL) f = dui_font_role(DUI_FONT_ROLE_TITLE);
    int32_t px = g_th.title_font_px;
    char buf[DESK_MAX_TITLE + 8];
    const char* text = w->title;
    int32_t tw = dui_text_width(f, px, text);
    if (tw > avail) {
        /* truncate at a UTF-8 boundary and append an ellipsis */
        int ell_w = dui_text_width(f, px, "\xE2\x80\xA6");
        int32_t budget = avail - ell_w;
        size_t n = 0, len = strlen(text);
        const char* t = text;
        while (*t != 0 && n + 4 < sizeof(buf)) {
            const char* next = t + 1;
            while ((*next & 0xC0) == 0x80) next++;
            size_t clen = (size_t)(next - t);
            if (n + clen >= sizeof(buf) - 1) break;
            memcpy(buf + n, t, clen);
            n += clen;
            buf[n] = 0;
            if (dui_text_width(f, px, buf) > budget) {
                n -= clen;
                buf[n] = 0;
                break;
            }
            t = next;
        }
        (void)len;
        if (n == 0) {
            /* very narrow: just the ellipsis clipped */
            title_text_box(f, px, x0, oy, avail, "\xE2\x80\xA6", w->focused);
            return;
        }
        memcpy(buf + n, "\xE2\x80\xA6", 4);
        text = buf;
    } else {
        /* Optically centre across the full window width when the text fits
         * cleanly clear of the traffic lights and right margin. */
        int32_t full_left = ox + (ow - tw) / 2;
        if (full_left >= x0 && full_left + tw <= x1) {
            title_text_box(f, px, ox, oy, ow, text, w->focused);
            return;
        }
    }
    title_text_box(f, px, x0, oy, avail, text, w->focused);
}

static void draw_window_frame(const win_t* w) {
    if (!is_decorated(w))
        return;
    int32_t ox = w->x - WIN_BORDER;
    int32_t oy = w->y - TITLE_H;
    int32_t ow = w->w + 2 * WIN_BORDER;
    int32_t oh = w->h + TITLE_H + WIN_BORDER;
    desk_rect_t ext;
    win_extent(w, &ext);
    if (!clip_touches(ext.x, ext.y, ext.w, ext.h))
        return;

    /* soft translucent Gaussian drop shadow under the window (skipping the
     * opaque window interior saves ~70% of shadow pixel work during drags) */
    uint32_t sh_a = (uint32_t)(w->focused ? g_th.shadow_alpha_active : g_th.shadow_alpha_inactive);
    sh_a = sh_a * 2u;
    if (sh_a > 96u) sh_a = 96u;
    int32_t r = WIN_RADIUS;
    dui_draw_shadow_outer(&g_fb, ox, oy, ow, oh, r, g_th.shadow_blur, g_th.shadow_dy,
            ((sh_a & 0xFFu) << 24) | (g_th.shadow_color & 0xFFFFFFu),
            ox + r, oy + r, ow - 2 * r, oh - 2 * r);

    /* opaque body backing: fill full rounded rect for non-opaque surfaces;
     * for full-bleed opaque client surfaces, back only the thin border strips
     * and bottom corner band so corners are 100% airtight with zero hollow gap. */
    surface_t* s = find_surface(w->surface_id);
    bool opaque_content = (s != NULL && (s->flags & DESK_SURFACE_FLAG_OPAQUE) != 0 &&
            (int32_t)s->w >= w->w && (int32_t)s->h >= w->h);
    uint32_t body_col = g_th.title_active_bottom | 0xFF000000u;
    if (!opaque_content) {
        dui_draw_rrect_fill(&g_fb, ox, oy, ow, oh, WIN_RADIUS, body_col);
    } else {
        if (WIN_BORDER > 0) {
            int32_t side_h = w->h > r ? w->h - r : 0;
            if (side_h > 0) {
                fill_clipped(ox, w->y, WIN_BORDER, side_h, body_col);
                fill_clipped(w->x + w->w, w->y, WIN_BORDER, side_h, body_col);
            }
        }
        /* Solid rounded backing behind the bottom corner band (height = r + WIN_BORDER) */
        int32_t by0 = i_max2(oy + oh - r - WIN_BORDER, g_clip_y0);
        int32_t by1 = i_min2(oy + oh, g_clip_y1);
        int32_t bx0 = i_max2(ox, g_clip_x0);
        int32_t bx1 = i_min2(ox + ow, g_clip_x1);
        float bfx = (float)ox, bfy = (float)oy, bfw = (float)ow, bfh = (float)oh, bfr = (float)r;
        for (int32_t y = by0; y < by1; y++) {
            int32_t s0, s1;
            dui_rrect_inner_span(y, ox, oy, ow, oh, r, 1, &s0, &s1);
            for (int32_t x = bx0; x < bx1; x++) {
                if (x >= s0 && x < s1) {
                    g_fb.px[(uint32_t)y * (uint32_t)g_fb.stride_px + (uint32_t)x] = body_col;
                    continue;
                }
                float d = d_sdf((float)x + 0.5f, (float)y + 0.5f, bfx, bfy, bfw, bfh, bfr);
                float cov = d_clamp(0.5f - d, 0.0f, 1.0f);
                if (cov > 0.0f)
                    blend_px(x, y, body_col, (uint32_t)(cov * 256.0f + 0.5f));
            }
        }
    }

    /* opaque titlebar vertical gradient clipped cleanly to the top rounded corners */
    uint32_t ttop = (w->focused ? g_th.title_active_top : g_th.title_inactive_top) | 0xFF000000u;
    uint32_t tbot = (w->focused ? g_th.title_active_bottom : g_th.title_inactive_bottom) | 0xFF000000u;
    int32_t tr = (int32_t)((ttop >> 16) & 0xFFu), tg = (int32_t)((ttop >> 8) & 0xFFu),
            tb = (int32_t)(ttop & 0xFFu);
    int32_t br = (int32_t)((tbot >> 16) & 0xFFu), bg = (int32_t)((tbot >> 8) & 0xFFu),
            bb = (int32_t)(tbot & 0xFFu);
    float fx = (float)ox, fy = (float)oy, fw = (float)ow, fh = (float)oh, fr = (float)WIN_RADIUS;
    int32_t gy0 = i_max2(oy, g_clip_y0), gy1 = i_min2(oy + TITLE_H, g_clip_y1);
    int32_t gx0 = i_max2(ox, g_clip_x0), gx1 = i_min2(ox + ow, g_clip_x1);
    for (int32_t y = gy0; y < gy1; y++) {
        float t = (TITLE_H > 1) ? (float)(y - oy) / (float)(TITLE_H - 1) : 0.0f;
        int32_t rr = tr + (int32_t)((float)(br - tr) * t);
        int32_t gg = tg + (int32_t)((float)(bg - tg) * t);
        int32_t bl = tb + (int32_t)((float)(bb - tb) * t);
        uint32_t col = 0xFF000000u | ((uint32_t)rr << 16) |
                ((uint32_t)gg << 8) | (uint32_t)bl;
        int32_t s0, s1;
        dui_rrect_inner_span(y, ox, oy, ow, oh, WIN_RADIUS, 1, &s0, &s1);
        for (int32_t x = gx0; x < gx1; x++) {
            if (x >= s0 && x < s1) {
                g_fb.px[(uint32_t)y * (uint32_t)g_fb.stride_px + (uint32_t)x] = col;
                continue;
            }
            float d = d_sdf((float)x + 0.5f, (float)y + 0.5f, fx, fy, fw, fh, fr);
            float cov = d_clamp(0.5f - d, 0.0f, 1.0f);
            if (cov > 0.0f)
                blend_px(x, y, col, (uint32_t)(cov * 256.0f + 0.5f));
        }
    }

    /* 1px bottom titlebar separator hairline */
    int32_t line_l = ox + WIN_BORDER;
    int32_t line_r = ox + ow - WIN_BORDER - 1;
    if (line_l <= line_r)
        blend_hline(line_l, line_r, oy + TITLE_H - 1, g_th.title_hairline);

    /* traffic lights + centred title */
    draw_traffic_lights(w);
    draw_title_text(w, ox, oy, ow);
}

/* Crisp macOS-style 1px outer dark stroke + 1px inner glass highlight drawn
 * AFTER blit_surface so all four rounded corners stay continuous and clean. */
static void draw_window_border(const win_t* w) {
    if (!is_decorated(w))
        return;
    int32_t ox = w->x - WIN_BORDER;
    int32_t oy = w->y - TITLE_H;
    int32_t ow = w->w + 2 * WIN_BORDER;
    int32_t oh = w->h + TITLE_H + WIN_BORDER;
    if (!clip_touches(ox, oy, ow, oh))
        return;
    dui_draw_rrect_outline(&g_fb, ox, oy, ow, oh, WIN_RADIUS, 1, g_th.win_border_outer);
    if (ow > 2 && oh > 2 && WIN_RADIUS > 1)
        dui_draw_rrect_outline(&g_fb, ox + 1, oy + 1, ow - 2, oh - 2, WIN_RADIUS - 1, 1,
                g_th.win_border_inner);
}

static inline const uint32_t* surface_front_pixels(const surface_t* s) {
    if (s->double_buffered && s->back_px != NULL)
        return (s->front_idx == 1u) ? s->back_px : s->px;
    return (s->snap_valid && s->snap != NULL) ? s->snap : s->px;
}

static inline uint32_t nv12_yuv_to_argb(int32_t y, int32_t u, int32_t v) {
    int32_t c = y - 16;
    int32_t d = u - 128;
    int32_t e = v - 128;
    int32_t r = (298 * c + 409 * e + 128) >> 8;
    int32_t g = (298 * c - 100 * d - 208 * e + 128) >> 8;
    int32_t b = (298 * c + 516 * d + 128) >> 8;
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/* Blit a client surface with optional scaling, NV12 YUV->RGB conversion, and
 * rounded-outline clipping (used by both top-level windows and v1.1 subsurfaces). */
static void blit_surface_scaled(const surface_t* s, int32_t dx, int32_t dy,
        int32_t dw, int32_t dh, bool alpha,
        const desk_rect_t* clip_rr, int32_t rr_radius,
        const desk_rect_t* clip_box) {
    if (dw <= 0 || dh <= 0 || s->w == 0 || s->h == 0)
        return;
    int32_t x0 = i_max(dx, g_clip_x0);
    int32_t y0 = i_max(dy, g_clip_y0);
    int32_t x1 = i_min(dx + dw, g_clip_x1);
    int32_t y1 = i_min(dy + dh, g_clip_y1);
    if (clip_box != NULL) {
        x0 = i_max(x0, clip_box->x);
        y0 = i_max(y0, clip_box->y);
        x1 = i_min(x1, clip_box->x + clip_box->w);
        y1 = i_min(y1, clip_box->y + clip_box->h);
    }
    if (clip_rr != NULL) {
        x0 = i_max(x0, clip_rr->x);
        y0 = i_max(y0, clip_rr->y);
        x1 = i_min(x1, clip_rr->x + clip_rr->w);
        y1 = i_min(y1, clip_rr->y + clip_rr->h);
    }
    if (x0 >= x1 || y0 >= y1)
        return;

    const void* raw = (const void*)surface_front_pixels(s);
    if (raw == NULL)
        return;

    if (s->format == DESK_FORMAT_NV12) {
        const uint8_t* y_plane = (const uint8_t*)raw;
        const uint8_t* uv_plane = y_plane + (size_t)s->stride * (size_t)s->h;
        uint32_t step_x = ((uint32_t)s->w << 16) / (uint32_t)dw;
        uint32_t step_y = ((uint32_t)s->h << 16) / (uint32_t)dh;
        for (int32_t yy = y0; yy < y1; yy++) {
            uint32_t sy = (((uint32_t)(yy - dy) * step_y) >> 16);
            if (sy >= s->h) sy = s->h - 1u;
            const uint8_t* yrow = y_plane + (size_t)sy * (size_t)s->stride;
            const uint8_t* uvrow = uv_plane + (size_t)(sy >> 1) * (size_t)s->stride;
            uint32_t* dst = g_fb.px + (uint32_t)yy * (uint32_t)g_fb.stride_px + (uint32_t)x0;
            int32_t n = x1 - x0;
            int32_t in0 = 0, in1 = n;
            if (clip_rr != NULL) {
                int32_t s0, s1;
                dui_rrect_inner_span(yy, clip_rr->x, clip_rr->y, clip_rr->w, clip_rr->h,
                        rr_radius, 1, &s0, &s1);
                in0 = i_max(0, s0 - x0);
                in1 = i_min(n, s1 - x0);
                if (in1 < in0) in1 = in0;
            }
            uint32_t fx = (uint32_t)(x0 - dx) * step_x;
            for (int32_t i = 0; i < n; i++, fx += step_x) {
                uint32_t sx = fx >> 16;
                if (sx >= s->w) sx = s->w - 1u;
                uint32_t uvi = sx & ~1u;
                uint32_t sp = nv12_yuv_to_argb(yrow[sx], uvrow[uvi], uvrow[uvi + 1u]);
                if (clip_rr != NULL && (i < in0 || i >= in1)) {
                    float d = d_sdf((float)(x0 + i) + 0.5f, (float)yy + 0.5f,
                            (float)clip_rr->x, (float)clip_rr->y,
                            (float)clip_rr->w, (float)clip_rr->h, (float)rr_radius);
                    uint32_t cov = (uint32_t)(d_clamp(0.5f - d, 0.0f, 1.0f) * 256.0f + 0.5f);
                    if (cov == 0u) continue;
                    if (cov < 256u) {
                        uint32_t sa = (255u * cov) >> 8;
                        dst[i] = d_blend(dst[i], (sp & 0x00FFFFFFu) | (sa << 24));
                        continue;
                    }
                }
                dst[i] = sp;
            }
        }
        return;
    }

    int32_t spx = (int32_t)(s->stride / 4u);
    const uint32_t* px = (const uint32_t*)raw;
    bool scaled = ((uint32_t)dw != s->w || (uint32_t)dh != s->h);
    if (!scaled) {
        for (int32_t yy = y0; yy < y1; yy++) {
            const uint32_t* src = px + (uint32_t)(yy - dy) * (uint32_t)spx + (uint32_t)(x0 - dx);
            uint32_t* dst = g_fb.px + (uint32_t)yy * (uint32_t)g_fb.stride_px + (uint32_t)x0;
            int32_t n = x1 - x0;
            int32_t in0 = 0, in1 = n;
            if (clip_rr != NULL) {
                int32_t s0, s1;
                dui_rrect_inner_span(yy, clip_rr->x, clip_rr->y, clip_rr->w, clip_rr->h,
                        rr_radius, 1, &s0, &s1);
                in0 = i_max(0, s0 - x0);
                in1 = i_min(n, s1 - x0);
                if (in1 < in0) in1 = in0;
            }
            if (!alpha && in0 == 0 && in1 == n) {
                if (s->format == DESK_FORMAT_XRGB8888) {
                    memcpy(dst, src, (size_t)n * 4u);
                } else {
                    for (int32_t i = 0; i < n; i++) dst[i] = src[i] | 0xFF000000u;
                }
                continue;
            }
            for (int32_t i = 0; i < n; i++) {
                uint32_t sp = src[i];
                uint32_t cov = 256u;
                if (clip_rr != NULL && (i < in0 || i >= in1)) {
                    float d = d_sdf((float)(x0 + i) + 0.5f, (float)yy + 0.5f,
                            (float)clip_rr->x, (float)clip_rr->y,
                            (float)clip_rr->w, (float)clip_rr->h, (float)rr_radius);
                    cov = (uint32_t)(d_clamp(0.5f - d, 0.0f, 1.0f) * 256.0f + 0.5f);
                    if (cov == 0u) continue;
                }
                if (!alpha && cov == 256u) {
                    dst[i] = sp | 0xFF000000u;
                    continue;
                }
                uint32_t sa = sp >> 24;
                if (sa == 0u) continue;
                if (cov != 256u) sa = (sa * cov) >> 8;
                if (sa == 255u) { dst[i] = sp | 0xFF000000u; continue; }
                dst[i] = d_blend(dst[i], (sp & 0x00FFFFFFu) | (sa << 24));
            }
        }
        return;
    }

    uint32_t step_x = ((uint32_t)s->w << 16) / (uint32_t)dw;
    uint32_t step_y = ((uint32_t)s->h << 16) / (uint32_t)dh;
    for (int32_t yy = y0; yy < y1; yy++) {
        uint32_t sy = (((uint32_t)(yy - dy) * step_y) >> 16);
        if (sy >= s->h) sy = s->h - 1u;
        const uint32_t* srow = px + sy * (uint32_t)spx;
        uint32_t* dst = g_fb.px + (uint32_t)yy * (uint32_t)g_fb.stride_px + (uint32_t)x0;
        int32_t n = x1 - x0;
        int32_t in0 = 0, in1 = n;
        if (clip_rr != NULL) {
            int32_t s0, s1;
            dui_rrect_inner_span(yy, clip_rr->x, clip_rr->y, clip_rr->w, clip_rr->h,
                    rr_radius, 1, &s0, &s1);
            in0 = i_max(0, s0 - x0);
            in1 = i_min(n, s1 - x0);
            if (in1 < in0) in1 = in0;
        }
        uint32_t fx = (uint32_t)(x0 - dx) * step_x;
        if (!alpha && in0 == 0 && in1 == n) {
            for (int32_t i = 0; i < n; i++, fx += step_x) {
                uint32_t sx = fx >> 16;
                if (sx >= s->w) sx = s->w - 1u;
                dst[i] = srow[sx] | 0xFF000000u;
            }
            continue;
        }
        for (int32_t i = 0; i < n; i++, fx += step_x) {
            uint32_t sx = fx >> 16;
            if (sx >= s->w) sx = s->w - 1u;
            uint32_t sp = srow[sx];
            uint32_t cov = 256u;
            if (clip_rr != NULL && (i < in0 || i >= in1)) {
                float d = d_sdf((float)(x0 + i) + 0.5f, (float)yy + 0.5f,
                        (float)clip_rr->x, (float)clip_rr->y,
                        (float)clip_rr->w, (float)clip_rr->h, (float)rr_radius);
                cov = (uint32_t)(d_clamp(0.5f - d, 0.0f, 1.0f) * 256.0f + 0.5f);
                if (cov == 0u) continue;
            }
            if (!alpha && cov == 256u) {
                dst[i] = sp | 0xFF000000u;
                continue;
            }
            uint32_t sa = sp >> 24;
            if (sa == 0u) continue;
            if (cov != 256u) sa = (sa * cov) >> 8;
            if (sa == 255u) { dst[i] = sp | 0xFF000000u; continue; }
            dst[i] = d_blend(dst[i], (sp & 0x00FFFFFFu) | (sa << 24));
        }
    }
}

/* Blit a client surface 1:1 with optional rounded-outline clipping. */
static void blit_surface(const surface_t* s, int32_t dx, int32_t dy, bool alpha,
        const desk_rect_t* clip_rr, int32_t rr_radius) {
    blit_surface_scaled(s, dx, dy, (int32_t)s->w, (int32_t)s->h, alpha,
            clip_rr, rr_radius, NULL);
}

static void compose_window_subsurfaces(const win_t* w, bool above_parent,
        const desk_rect_t* clip_rr, int32_t rr_radius) {
    subsurface_t* list[MAX_SUBSURFACES];
    int n = 0;
    for (int i = 0; i < MAX_SUBSURFACES; i++) {
        subsurface_t* ss = &g_srv.subsurfaces[i];
        if (!ss->used || ss->parent_win_id != w->id) continue;
        if ((ss->flags & DESK_SUBSURF_FLAG_VISIBLE) == 0) continue;
        if (above_parent ? (ss->z_order < 0) : (ss->z_order >= 0)) continue;
        if (find_surface(ss->surface_id) == NULL) continue;
        list[n++] = ss;
    }
    for (int i = 1; i < n; i++) {
        subsurface_t* key = list[i];
        int j = i - 1;
        while (j >= 0 && list[j]->z_order > key->z_order) {
            list[j + 1] = list[j];
            j--;
        }
        list[j + 1] = key;
    }
    desk_rect_t parent_box = { w->x, w->y, w->w, w->h };
    for (int i = 0; i < n; i++) {
        subsurface_t* ss = list[i];
        surface_t* s = find_surface(ss->surface_id);
        if (s == NULL) continue;
        bool alpha = (s->flags & DESK_SURFACE_FLAG_OPAQUE) == 0 &&
                (s->format != DESK_FORMAT_NV12);
        const desk_rect_t* box = ((ss->flags & DESK_SUBSURF_FLAG_CLIP_PARENT) != 0)
                ? &parent_box : NULL;
        blit_surface_scaled(s, w->x + ss->x, w->y + ss->y,
                (int32_t)ss->w, (int32_t)ss->h, alpha, clip_rr, rr_radius, box);
    }
}

static const char* k_cursor_rows[] = {
    "X          ",
    "XX         ",
    "X.X        ",
    "X..X       ",
    "X...X      ",
    "X....X     ",
    "X.....X    ",
    "X......X   ",
    "X.......X  ",
    "X........X ",
    "X.....XXXXX",
    "X..X.X     ",
    "X.X X.X    ",
    "XX  X.X    ",
    "X    X.X   ",
    "     X.X   ",
    "      X.X  ",
    "      X.X  ",
    "       XX  "
};

static const char* k_cursor_h[] = {
    "   X         X   ",
    "  XX         XX  ",
    " X.X         X.X ",
    "X..XXXXXXXXXXX..X",
    "X...............X",
    "X..XXXXXXXXXXX..X",
    " X.X         X.X ",
    "  XX         XX  ",
    "   X         X   "
};

static const char* k_cursor_v[] = {
    "    X    ",
    "   X.X   ",
    "  X...X  ",
    " X.....X ",
    "XXX...XXX",
    "  X...X  ",
    "  X...X  ",
    "  X...X  ",
    "  X...X  ",
    "  X...X  ",
    "  X...X  ",
    "  X...X  ",
    "XXX...XXX",
    " X.....X ",
    "  X...X  ",
    "   X.X   ",
    "    X    "
};

static const char* k_cursor_d1[] = {
    "XXXXXX       ",
    "X....X       ",
    "X...X        ",
    "X..X.X       ",
    "X.X X.X      ",
    "XX   X.X     ",
    "      X.X    ",
    "     X.X   XX",
    "      X.X X.X",
    "       X.X..X",
    "        X...X",
    "       X....X",
    "       XXXXXX"
};

static const char* k_cursor_d2[] = {
    "       XXXXXX",
    "       X....X",
    "        X...X",
    "       X.X..X",
    "      X.X X.X",
    "     X.X   XX",
    "    X.X      ",
    "XX   X.X     ",
    "X.X X.X      ",
    "X..X.X       ",
    "X...X        ",
    "X....X       ",
    "XXXXXX       "
};

static void draw_glyph_rows(const char* const* rows, int n_rows, int32_t ox, int32_t oy) {
    if (!clip_touches(ox, oy, 20, n_rows))
        return;
    for (int r = 0; r < n_rows; r++) {
        const char* row = rows[r];
        for (int c = 0; row[c] != 0; c++) {
            int32_t x = ox + c;
            int32_t y = oy + r;
            if (x < g_clip_x0 || y < g_clip_y0 || x >= g_clip_x1 || y >= g_clip_y1) continue;
            if (row[c] == '.')
                g_fb.px[(uint32_t)y * (uint32_t)g_fb.stride_px + (uint32_t)x] =
                        GFX_ARGB(255, 255, 255, 255);
            else if (row[c] == 'X')
                g_fb.px[(uint32_t)y * (uint32_t)g_fb.stride_px + (uint32_t)x] =
                        GFX_ARGB(255, 0, 0, 0);
        }
    }
}

static void draw_cursor(void) {
    if (g_lock_win != NULL)
        return;
    if (g_ptr_win != NULL && (g_ptr_win->flags & DESK_WIN_FLAG_HIDE_CURSOR) != 0)
        return;

    uint32_t redges = 0;
    if (g_resizing && g_resize_edges != 0) {
        redges = g_resize_edges;
    } else if (!g_dragging && g_grab_win == NULL) {
        hit_t h = hit_at(g_ptr_x, g_ptr_y);
        if (h.part == HIT_RESIZE) redges = h.edges;
    }
    if (redges != 0) {
        bool horiz = (redges & (DESK_EDGE_LEFT | DESK_EDGE_RIGHT)) != 0;
        bool vert  = (redges & (DESK_EDGE_TOP  | DESK_EDGE_BOTTOM)) != 0;
        if (horiz && vert) {
            bool nw_se = ((redges & DESK_EDGE_LEFT) && (redges & DESK_EDGE_TOP)) ||
                         ((redges & DESK_EDGE_RIGHT) && (redges & DESK_EDGE_BOTTOM));
            if (nw_se) draw_glyph_rows(k_cursor_d1, 13, g_ptr_x - 6, g_ptr_y - 6);
            else       draw_glyph_rows(k_cursor_d2, 13, g_ptr_x - 6, g_ptr_y - 6);
        } else if (horiz) {
            draw_glyph_rows(k_cursor_h, 9, g_ptr_x - 8, g_ptr_y - 4);
        } else {
            draw_glyph_rows(k_cursor_v, 17, g_ptr_x - 4, g_ptr_y - 8);
        }
        return;
    }
    draw_glyph_rows(k_cursor_rows, 19, g_ptr_x, g_ptr_y);
}

/* Per display row, the columns inside a non-rectangular panel: [x0, x1). */
static int32_t* g_shape_span;

static void shape_spans_init(void) {
    free(g_shape_span);
    g_shape_span = NULL;
    if (!g_shape_nonrect || g_h <= 0) return;
    g_shape_span = (int32_t*)malloc((size_t)g_h * 2u * sizeof(int32_t));
    if (g_shape_span == NULL) return;
    for (int32_t y = 0; y < g_h; y++) {
        int32_t x0 = 0, x1 = g_w;
        while (x0 < g_w && !desk_shape_contains(&g_shape, g_w, g_h, x0, y)) x0++;
        while (x1 > x0 && !desk_shape_contains(&g_shape, g_w, g_h, x1 - 1, y)) x1--;
        g_shape_span[2 * y] = x0;
        g_shape_span[2 * y + 1] = x1;
    }
}

/* Blackens what the panel does not show, inside the compose region. */
static void mask_shape(void) {
    if (!g_shape_nonrect || g_shape_span == NULL) return;
    for (int32_t y = g_clip_y0; y < g_clip_y1; y++) {
        uint32_t* row = g_fb.px + (uint32_t)y * (uint32_t)g_fb.stride_px;
        int32_t in0 = g_shape_span[2 * y], in1 = g_shape_span[2 * y + 1];
        for (int32_t x = g_clip_x0; x < i_min2(in0, g_clip_x1); x++) row[x] = GFX_ARGB(255, 0, 0, 0);
        for (int32_t x = i_max2(in1, g_clip_x0); x < g_clip_x1; x++) row[x] = GFX_ARGB(255, 0, 0, 0);
    }
}

/* Recomposes the region [x0, x1) x [y0, y1): the background, every mapped
 * window that paints into it bottom to top, the pointer, the panel shape. */
static void compose_region(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    set_clip(x0, y0, x1, y1);
    fill_clipped(x0, y0, x1 - x0, y1 - y0, GFX_ARGB(255, 18, 21, 26));

    /* collect and sort mapped windows by (layer, z) ascending */
    win_t* order[MAX_WINDOWS];
    int n = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        win_t* w = &g_srv.wins[i];
        if (!w->used || !w->mapped) continue;
        if (find_surface(w->surface_id) == NULL) continue;
        desk_rect_t ext;
        win_extent(w, &ext);
        if (!clip_touches(ext.x, ext.y, ext.w, ext.h)) continue;
        order[n++] = w;
    }
    for (int i = 1; i < n; i++) {
        win_t* key = order[i];
        uint32_t kl = win_layer(key);
        int j = i - 1;
        while (j >= 0) {
            uint32_t jl = win_layer(order[j]);
            if (jl < kl || (jl == kl && order[j]->z <= key->z))
                break;
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = key;
    }

    for (int i = 0; i < n; i++) {
        win_t* w = order[i];
        surface_t* s = find_surface(w->surface_id);
        if (s == NULL) continue;
        draw_window_frame(w);
        if (w->w > (int32_t)s->w || w->h > (int32_t)s->h)
            fill_clipped(w->x, w->y, w->w, w->h, GFX_ARGB(255, 16, 20, 28));
        bool alpha = (s->flags & DESK_SURFACE_FLAG_OPAQUE) == 0;
        if (is_decorated(w)) {
            desk_rect_t outer;
            win_outer_rect(w, &outer);
            compose_window_subsurfaces(w, false, &outer, WIN_RADIUS);
            blit_surface(s, w->x, w->y, alpha, &outer, WIN_RADIUS);
            compose_window_subsurfaces(w, true, &outer, WIN_RADIUS);
            draw_window_border(w);
        } else {
            compose_window_subsurfaces(w, false, NULL, 0);
            blit_surface(s, w->x, w->y, alpha, NULL, 0);
            compose_window_subsurfaces(w, true, NULL, 0);
        }
    }

    draw_cursor();
    mask_shape();
    set_clip(0, 0, g_w, g_h);
}

/* Composes the damage and queues it for the display; true when there is
 * something to flush. */
static bool compose_damage(void) {
    if (g_damage_all) {
        compose_region(0, 0, g_w, g_h);
        g_damage_all = false;
        g_damage_n = 0;
        g_flush_all = true;
        g_flush_n = 0;
        return true;
    }
    if (g_damage_n == 0) return false;
    for (int i = 0; i < g_damage_n; i++) {
        const desk_rect_t* r = &g_damage[i];
        compose_region(r->x, r->y, r->x + r->w, r->y + r->h);
        if (g_flush_all) continue;
        if (g_flush_n < DAMAGE_MAX) {
            grect_t* f = &g_flush_rects[g_flush_n++];
            f->x = r->x; f->y = r->y; f->w = r->w; f->h = r->h;
        } else {
            g_flush_all = true;
        }
    }
    g_damage_n = 0;
    return true;
}

static void emit_frame_done(void) {
    for (int i = 0; i < MAX_SURFACES; i++) {
        surface_t* s = &g_srv.surfaces[i];
        if (!s->used || !s->pending_frame)
            continue;
        win_t* w = win_for_surface(s->id);
        if (w != NULL) {
            desk_evt_frame_done_t ev;
            ev.win_id = w->id;
            ev.frame_id = s->pending_frame_id;
            ev.presentation_us = (uint32_t)(kernel_tic_ms(0) * 1000u);
            ev.reserved = 0;
            conn_push_event(w->conn, DESK_EVT_FRAME_DONE, &ev, sizeof(ev), 0);
        } else {
            subsurface_t* ss = subsurface_for_surface(s->id);
            if (ss != NULL && ss->conn != NULL) {
                desk_evt_frame_done_t ev;
                ev.win_id = ss->parent_win_id;
                ev.frame_id = s->pending_frame_id;
                ev.presentation_us = (uint32_t)(kernel_tic_ms(0) * 1000u);
                ev.reserved = (uint32_t)ss->id;
                conn_push_event(ss->conn, DESK_EVT_FRAME_DONE, &ev, sizeof(ev), 0);
            }
        }
        s->pending_frame = false;
    }
}

/* ---- input: pointer -------------------------------------------------------- */

static void pointer_send_enter(win_t* w) {
    if (w == NULL) return;
    desk_evt_pointer_enter_t ev;
    ev.win_id = w->id;
    ev.x = g_ptr_x;
    ev.y = g_ptr_y;
    ev.reserved = 0;
    conn_push_event(w->conn, DESK_EVT_POINTER_ENTER, &ev, sizeof(ev),
            DESK_EVT_FLAG_PHYSICAL);
}

static void pointer_send_leave(win_t* w) {
    if (w == NULL) return;
    desk_evt_win_simple_t ev;
    ev.win_id = w->id;
    ev.value = 0;
    conn_push_event(w->conn, DESK_EVT_POINTER_LEAVE, &ev, sizeof(ev),
            DESK_EVT_FLAG_PHYSICAL);
}

static win_t* current_route_target(void) {
    if (g_lock_win != NULL) return g_lock_win;
    if (g_grab_win != NULL) return g_grab_win;
    return pointer_target_at(g_ptr_x, g_ptr_y);
}

static void pointer_update_hover(bool send_motion, int32_t oldx, int32_t oldy,
        int32_t relx, int32_t rely) {
    win_t* target = current_route_target();
    uint16_t flags = DESK_EVT_FLAG_PHYSICAL;
    if (g_lock_win != NULL) flags |= DESK_EVT_FLAG_LOCKED;

    if (target != g_ptr_win) {
        if (g_ptr_win != NULL)
            pointer_send_leave(g_ptr_win);
        g_ptr_win = target;
        if (target != NULL)
            pointer_send_enter(target);
    }
    if (send_motion && target != NULL) {
        desk_evt_pointer_motion_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.win_id = target->id;
        ev.x = g_ptr_x;
        ev.y = g_ptr_y;
        ev.dx = g_lock_win != NULL ? relx : (g_ptr_x - oldx);
        ev.dy = g_lock_win != NULL ? rely : (g_ptr_y - oldy);
        ev.modifiers = g_mods;
        conn_push_event(target->conn, DESK_EVT_POINTER_MOTION, &ev, sizeof(ev), flags);
    }
}

static void pointer_send_button(win_t* w, uint32_t button) {
    if (w == NULL) return;
    desk_evt_pointer_button_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.win_id = w->id;
    ev.x = g_ptr_x;
    ev.y = g_ptr_y;
    ev.button = button;
    ev.buttons = g_buttons;
    ev.modifiers = g_mods;
    conn_push_event(w->conn, DESK_EVT_POINTER_BUTTON, &ev, sizeof(ev),
            DESK_EVT_FLAG_PHYSICAL);
}

static void pointer_send_axis(win_t* w, uint32_t axis, int32_t value) {
    if (w == NULL) return;
    desk_evt_pointer_axis_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.win_id = w->id;
    ev.x = g_ptr_x;
    ev.y = g_ptr_y;
    ev.axis = axis;
    ev.value = value;
    ev.modifiers = g_mods;
    conn_push_event(w->conn, DESK_EVT_POINTER_AXIS, &ev, sizeof(ev),
            DESK_EVT_FLAG_PHYSICAL);
}

static uint32_t mouse_button_bit(uint8_t mb) {
    switch (mb) {
    case MOUSE_BUTTON_LEFT: return DESK_BTN_LEFT;
    case MOUSE_BUTTON_MID: return DESK_BTN_MIDDLE;
    case MOUSE_BUTTON_RIGHT: return DESK_BTN_RIGHT;
    default: return 0;
    }
}

static bool g_wm_button_down = false;

/* ---- v1.0 DND helpers ------------------------------------------------------ */

static void dnd_send(win_t* target, uint16_t type, bool with_data) {
    if (target == NULL || !target->used || target->conn == NULL)
        return;
    desk_evt_dnd_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.win_id = target->id;
    ev.x = g_ptr_x;
    ev.y = g_ptr_y;
    ev.actions = g_dnd_actions;
    ev.action = (type == DESK_EVT_DND_LEAVE) ? DESK_DND_ACTION_NONE :
            ((g_dnd_actions & DESK_DND_ACTION_COPY) ? DESK_DND_ACTION_COPY : g_dnd_actions);
    ev.flags = g_dnd_flags;
    if (with_data && g_dnd_len > 0) {
        ev.data_len = g_dnd_len;
        memcpy(ev.data, g_dnd_data, g_dnd_len);
    }
    conn_push_event(target->conn, type, &ev, sizeof(ev), 0);
}

static void dnd_cancel(void) {
    if (!g_dnd_active)
        return;
    if (g_dnd_target != NULL)
        dnd_send(g_dnd_target, DESK_EVT_DND_LEAVE, false);
    g_dnd_active = false;
    g_dnd_src_conn = NULL;
    g_dnd_src_win_id = 0;
    g_dnd_target = NULL;
    g_dnd_len = 0;
}

static void dnd_update_motion(void) {
    if (!g_dnd_active)
        return;
    win_t* target = pointer_target_at(g_ptr_x, g_ptr_y);
    if (target != g_dnd_target) {
        if (g_dnd_target != NULL)
            dnd_send(g_dnd_target, DESK_EVT_DND_LEAVE, false);
        g_dnd_target = target;
        if (target != NULL)
            dnd_send(target, DESK_EVT_DND_ENTER, false);
    } else if (target != NULL) {
        dnd_send(target, DESK_EVT_DND_MOTION, false);
    }
}

static void dnd_finish_drop(void) {
    if (!g_dnd_active)
        return;
    win_t* target = pointer_target_at(g_ptr_x, g_ptr_y);
    if (target != g_dnd_target) {
        if (g_dnd_target != NULL)
            dnd_send(g_dnd_target, DESK_EVT_DND_LEAVE, false);
        g_dnd_target = target;
        if (target != NULL)
            dnd_send(target, DESK_EVT_DND_ENTER, false);
    }
    if (target != NULL)
        dnd_send(target, DESK_EVT_DND_DROP, true);
    win_t* src = find_win(g_dnd_src_win_id);
    if (src != NULL && src != target)
        dnd_send(src, DESK_EVT_DND_DROP, false);
    g_dnd_active = false;
    g_dnd_src_conn = NULL;
    g_dnd_src_win_id = 0;
    g_dnd_target = NULL;
    g_dnd_len = 0;
}

static void handle_mouse_event(const mouse_evt_t* m) {
    /* wheel events arrive as state=MOVE with a scroll button */
    if (m->button == MOUSE_BUTTON_SCROLL_UP || m->button == MOUSE_BUTTON_SCROLL_DOWN ||
            m->button == MOUSE_BUTTON_SCROLL_LEFT || m->button == MOUSE_BUTTON_SCROLL_RIGHT) {
        uint32_t axis = (m->button == MOUSE_BUTTON_SCROLL_UP ||
                m->button == MOUSE_BUTTON_SCROLL_DOWN) ? DESK_AXIS_VERTICAL : DESK_AXIS_HORIZONTAL;
        int32_t value = (m->button == MOUSE_BUTTON_SCROLL_UP ||
                m->button == MOUSE_BUTTON_SCROLL_RIGHT) ? DESK_AXIS_UNIT : -DESK_AXIS_UNIT;
        pointer_send_axis(current_route_target(), axis, value);
        return;
    }

    int32_t oldx = g_ptr_x, oldy = g_ptr_y;
    int32_t relx = 0, rely = 0;
    bool moved = false;

    if (m->type == MOUSE_TYPE_ABS) {
        int32_t nx = ((int32_t)m->x) * g_w / 32768;
        int32_t ny = ((int32_t)m->y) * g_h / 32768;
        nx = i_clamp(nx, 0, g_w - 1);
        ny = i_clamp(ny, 0, g_h - 1);
        if (g_lock_win != NULL) {
            nx = i_clamp(nx, g_lock_win->x, g_lock_win->x + g_lock_win->w - 1);
            ny = i_clamp(ny, g_lock_win->y, g_lock_win->y + g_lock_win->h - 1);
        }
        if (nx != g_ptr_x || ny != g_ptr_y) {
            relx = nx - g_ptr_x;
            rely = ny - g_ptr_y;
            g_ptr_x = nx;
            g_ptr_y = ny;
            moved = true;
        }
    } else if (m->type == MOUSE_TYPE_REL) {
        int32_t dx = m->x, dy = m->y;
        if (dx != 0 || dy != 0) {
            int32_t nx = i_clamp(g_ptr_x + dx, 0, g_w - 1);
            int32_t ny = i_clamp(g_ptr_y + dy, 0, g_h - 1);
            if (g_lock_win != NULL) {
                nx = i_clamp(nx, g_lock_win->x, g_lock_win->x + g_lock_win->w - 1);
                ny = i_clamp(ny, g_lock_win->y, g_lock_win->y + g_lock_win->h - 1);
            }
            relx = nx - g_ptr_x;
            rely = ny - g_ptr_y;
            g_ptr_x = nx;
            g_ptr_y = ny;
            moved = true;
        }
    }

    if (moved) {
        if (g_dnd_active) {
            dnd_update_motion();
        } else if (g_resizing && g_resize_win != NULL && g_resize_win->used) {
            win_t* w = g_resize_win;
            desk_rect_t wa = work_area();
            int32_t dx = g_ptr_x - g_resize_start_x;
            int32_t dy = g_ptr_y - g_resize_start_y;
            int32_t nx = g_resize_orig_x;
            int32_t ny = g_resize_orig_y;
            int32_t nw = g_resize_orig_w;
            int32_t nh = g_resize_orig_h;
            const int32_t min_w = 240;
            const int32_t min_h = 160;
            int32_t pad_x = is_decorated(w) ? WIN_BORDER : 0;
            int32_t pad_t = is_decorated(w) ? TITLE_H : 0;
            int32_t pad_b = is_decorated(w) ? WIN_BORDER : 0;
            int32_t max_w = i_max(min_w, wa.w - 2 * pad_x);
            int32_t max_h = i_max(min_h, wa.h - pad_t - pad_b);
            if ((g_resize_edges & DESK_EDGE_RIGHT) != 0)
                nw = i_clamp(g_resize_orig_w + dx, min_w, i_max(min_w, wa.x + wa.w - pad_x - nx));
            if ((g_resize_edges & DESK_EDGE_BOTTOM) != 0)
                nh = i_clamp(g_resize_orig_h + dy, min_h, i_max(min_h, wa.y + wa.h - pad_b - ny));
            if ((g_resize_edges & DESK_EDGE_LEFT) != 0) {
                int32_t min_nx = wa.x + pad_x;
                int32_t max_nx = g_resize_orig_x + g_resize_orig_w - min_w;
                nx = i_clamp(g_resize_orig_x + dx, min_nx, max_nx);
                nw = g_resize_orig_x + g_resize_orig_w - nx;
            }
            if ((g_resize_edges & DESK_EDGE_TOP) != 0) {
                int32_t min_ny = wa.y + pad_t;
                int32_t max_ny = g_resize_orig_y + g_resize_orig_h - min_h;
                ny = i_clamp(g_resize_orig_y + dy, min_ny, max_ny);
                nh = g_resize_orig_y + g_resize_orig_h - ny;
            }
            if (nw > max_w) nw = max_w;
            if (nh > max_h) nh = max_h;
            if (nx != w->x || ny != w->y || nw != w->w || nh != w->h) {
                damage_win(w);
                w->x = nx;
                w->y = ny;
                w->w = nw;
                w->h = nh;
                win_touch(w);
                damage_win(w);
                uint64_t now = kernel_tic_ms(0);
                if (now - g_last_resize_cfg_ms >= 33u) {
                    g_last_resize_cfg_ms = now;
                    win_send_configure(w);
                }
            }
        } else if (g_dragging && g_drag_win != NULL && g_drag_win->used) {
            win_t* w = g_drag_win;
            if (g_drag_from_max) {
                /* first motion out of a maximized titlebar: restore to the
                 * saved geometry keeping the pointer at the same relative
                 * horizontal position in the titlebar */
                g_drag_from_max = false;
                int32_t old_outer_w = g_drag_max_outer_w;
                int32_t offx = g_drag_max_offx;
                int32_t offy = g_drag_max_offy;
                if (w->state == DESK_WIN_STATE_MAXIMIZED) {
                    win_change_state(w, DESK_WIN_STATE_NORMAL);
                    int32_t new_outer_w = w->w + 2 * WIN_BORDER;
                    int32_t relx = old_outer_w > 0 ?
                            (offx * new_outer_w) / old_outer_w : 0;
                    desk_rect_t wa = work_area();
                    int32_t nx = g_ptr_x - relx + WIN_BORDER;
                    int32_t ny = g_ptr_y + TITLE_H - offy;
                    int32_t minx = wa.x + WIN_BORDER;
                    int32_t maxx = wa.x + wa.w - w->w - WIN_BORDER;
                    int32_t miny = wa.y + TITLE_H;
                    int32_t maxy = wa.y + wa.h - w->h - WIN_BORDER;
                    w->x = (maxx >= minx) ? i_clamp(nx, minx, maxx) : minx;
                    w->y = (maxy >= miny) ? i_clamp(ny, miny, maxy) : miny;
                    win_touch(w);
                    win_info_changed(w);
                }
                g_drag_dx = g_ptr_x - w->x;
                g_drag_dy = g_ptr_y - w->y;
            }
            int32_t nx = g_ptr_x - g_drag_dx;
            int32_t ny = g_ptr_y - g_drag_dy;
            desk_rect_t wa = work_area();
            int32_t padx = is_decorated(w) ? WIN_BORDER : 0;
            int32_t padbot = is_decorated(w) ? WIN_BORDER : 0;
            int32_t minx = wa.x + padx, maxx = wa.x + wa.w - w->w - padx;
            int32_t miny = wa.y + (is_decorated(w) ? TITLE_H : 0);
            int32_t maxy = wa.y + wa.h - w->h - padbot;
            nx = (maxx >= minx) ? i_clamp(nx, minx, maxx) : minx;
            ny = (maxy >= miny) ? i_clamp(ny, miny, maxy) : miny;
            if (nx != w->x || ny != w->y) {
                damage_win(w);
                w->x = nx;
                w->y = ny;
                win_touch(w);
                damage_win(w);
            }
        }
        pointer_update_hover(true, oldx, oldy, relx, rely);
        damage_cursor(oldx, oldy);
        damage_cursor(g_ptr_x, g_ptr_y);
        damage_title_hover(oldx, oldy);
        damage_title_hover(g_ptr_x, g_ptr_y);
    }

    if (m->state == MOUSE_STATE_DOWN || m->state == MOUSE_STATE_UP) {
        uint32_t bit = mouse_button_bit(m->button);
        if (bit == 0)
            return;
        bool down = (m->state == MOUSE_STATE_DOWN);
        if (down) g_buttons |= bit;
        else g_buttons &= ~bit;

        if (down) {
            if (g_lock_win != NULL || g_grab_win != NULL) {
                pointer_send_button(current_route_target(), bit);
                return;
            }
            hit_t h = hit_at(g_ptr_x, g_ptr_y);
            if (h.win != NULL) {
                win_t* w = h.win;
                if (h.part != HIT_CONTENT) {
                    /* L1 decoration: close / maximize-restore / minimize / titlebar */
                    if ((w->flags & DESK_WIN_FLAG_NO_FOCUS) == 0)
                        set_focus(w);
                    win_raise(w);
                    g_wm_button_down = true;
                    if (h.part == HIT_CLOSE) {
                        win_send_simple(w, DESK_EVT_WIN_CLOSE, DESK_WIN_CLOSE_USER);
                        g_last_title_win = NULL;
                    } else if (h.part == HIT_MAXIMIZE) {
                        if ((w->flags & DESK_WIN_FLAG_MAXIMIZABLE) != 0) {
                            uint32_t target = (w->state == DESK_WIN_STATE_MAXIMIZED) ?
                                    DESK_WIN_STATE_NORMAL : DESK_WIN_STATE_MAXIMIZED;
                            win_change_state(w, target);
                            g_last_title_win = NULL;
                        }
                    } else if (h.part == HIT_MINIMIZE) {
                        if ((w->flags & DESK_WIN_FLAG_MINIMIZABLE) != 0) {
                            win_change_state(w, DESK_WIN_STATE_MINIMIZED);
                            g_last_title_win = NULL;
                        }
                    } else if (h.part == HIT_RESIZE) {
                        g_last_title_win = NULL;
                        if (bit == DESK_BTN_LEFT && can_border_resize(w) && h.edges != 0) {
                            g_dragging = false;
                            g_drag_win = NULL;
                            g_resizing = true;
                            g_resize_win = w;
                            g_resize_edges = h.edges;
                            g_resize_start_x = g_ptr_x;
                            g_resize_start_y = g_ptr_y;
                            g_resize_orig_x = w->x;
                            g_resize_orig_y = w->y;
                            g_resize_orig_w = w->w;
                            g_resize_orig_h = w->h;
                            g_last_resize_cfg_ms = kernel_tic_ms(0);
                        }
                    } else if (h.part == HIT_TITLE) {
                        uint64_t now = kernel_tic_ms(0);
                        bool dbl = (bit == DESK_BTN_LEFT && g_last_title_win == w &&
                                now - g_last_title_click_ms <= 400u &&
                                abs(g_ptr_x - g_last_title_click_x) <= 8 &&
                                abs(g_ptr_y - g_last_title_click_y) <= 8);
                        if (dbl) {
                            /* double click on the titlebar toggles NORMAL <-> MAXIMIZED */
                            if ((w->flags & DESK_WIN_FLAG_MAXIMIZABLE) != 0) {
                                uint32_t target = (w->state == DESK_WIN_STATE_MAXIMIZED) ?
                                        DESK_WIN_STATE_NORMAL : DESK_WIN_STATE_MAXIMIZED;
                                win_change_state(w, target);
                            }
                            g_last_title_win = NULL;
                            g_dragging = false;
                            g_drag_win = NULL;
                        } else {
                            g_last_title_win = w;
                            g_last_title_click_ms = now;
                            g_last_title_click_x = g_ptr_x;
                            g_last_title_click_y = g_ptr_y;
                            if (bit == DESK_BTN_LEFT && w->state != DESK_WIN_STATE_MINIMIZED) {
                                g_dragging = true;
                                g_drag_win = w;
                                g_drag_dx = g_ptr_x - w->x;
                                g_drag_dy = g_ptr_y - w->y;
                                g_drag_from_max = (w->state == DESK_WIN_STATE_MAXIMIZED);
                                if (g_drag_from_max) {
                                    g_drag_max_outer_w = w->w + 2 * WIN_BORDER;
                                    g_drag_max_offx = i_clamp(g_ptr_x - (w->x - WIN_BORDER),
                                            0, i_max(0, g_drag_max_outer_w - 1));
                                    g_drag_max_offy = i_clamp(g_ptr_y - (w->y - TITLE_H),
                                            0, TITLE_H - 1);
                                }
                            }
                        }
                    }
                    damage_win(w);
                } else {
                    if ((w->flags & DESK_WIN_FLAG_NO_FOCUS) == 0)
                        set_focus(w);
                    win_raise(w);
                    if (g_ptr_win != w) {
                        if (g_ptr_win != NULL) pointer_send_leave(g_ptr_win);
                        g_ptr_win = w;
                        pointer_send_enter(w);
                    }
                    pointer_send_button(w, bit);
                }
            }
        } else {
            if (g_dnd_active) {
                dnd_finish_drop();
            } else if (g_wm_button_down) {
                if (g_dragging && g_drag_win != NULL && g_drag_win->used) {
                    win_send_configure(g_drag_win);
                    win_info_changed(g_drag_win);
                }
                if (g_resizing && g_resize_win != NULL && g_resize_win->used) {
                    win_send_configure(g_resize_win);
                    win_info_changed(g_resize_win);
                }
                g_wm_button_down = false;
                g_dragging = false;
                g_drag_win = NULL;
                g_drag_from_max = false;
                g_resizing = false;
                g_resize_win = NULL;
                g_resize_edges = 0;
            } else if (g_lock_win != NULL || g_grab_win != NULL) {
                pointer_send_button(current_route_target(), bit);
            } else {
                win_t* target = pointer_target_at(g_ptr_x, g_ptr_y);
                if (g_ptr_win != target) {
                    if (g_ptr_win != NULL) pointer_send_leave(g_ptr_win);
                    g_ptr_win = target;
                    if (target != NULL) pointer_send_enter(target);
                }
                pointer_send_button(target, bit);
            }
        }
    }
}

/* ---- input: keyboard ------------------------------------------------------- */

static uint32_t ascii_to_hid(uint8_t c) {
    if (c >= 'a' && c <= 'z') return DESK_KEY_A + (uint32_t)(c - 'a');
    if (c >= 'A' && c <= 'Z') return DESK_KEY_A + (uint32_t)(c - 'A');
    if (c >= '1' && c <= '9') return DESK_KEY_1 + (uint32_t)(c - '1');
    if (c == '0') return DESK_KEY_0;
    switch (c) {
    case '-': return DESK_KEY_MINUS;
    case '=': return DESK_KEY_EQUAL;
    case '[': return DESK_KEY_LEFTBRACE;
    case ']': return DESK_KEY_RIGHTBRACE;
    case '\\': return DESK_KEY_BACKSLASH;
    case ';': return DESK_KEY_SEMICOLON;
    case '\'': return DESK_KEY_APOSTROPHE;
    case '`': return DESK_KEY_GRAVE;
    case ',': return DESK_KEY_COMMA;
    case '.': return DESK_KEY_DOT;
    case '/': return DESK_KEY_SLASH;
    case ' ': return DESK_KEY_SPACE;
    case '\r': case '\n': return DESK_KEY_ENTER;
    case 0x1B: return DESK_KEY_ESC;
    case 0x7F: case 0x08: return DESK_KEY_BACKSPACE;
    case '\t': return DESK_KEY_TAB;
    case '!': return DESK_KEY_1;
    case '@': return DESK_KEY_2;
    case '#': return DESK_KEY_3;
    case '$': return DESK_KEY_4;
    case '%': return DESK_KEY_5;
    case '^': return DESK_KEY_6;
    case '&': return DESK_KEY_7;
    case '*': return DESK_KEY_8;
    case '(': return DESK_KEY_9;
    case ')': return DESK_KEY_0;
    case '_': return DESK_KEY_MINUS;
    case '+': return DESK_KEY_EQUAL;
    case '{': return DESK_KEY_LEFTBRACE;
    case '}': return DESK_KEY_RIGHTBRACE;
    case '|': return DESK_KEY_BACKSLASH;
    case ':': return DESK_KEY_SEMICOLON;
    case '"': return DESK_KEY_APOSTROPHE;
    case '~': return DESK_KEY_GRAVE;
    case '<': return DESK_KEY_COMMA;
    case '>': return DESK_KEY_DOT;
    case '?': return DESK_KEY_SLASH;
    default: return 0;
    }
}

static uint32_t special_key_to_hid(uint8_t key) {
    switch (key) {
    case KEY_LEFT: return DESK_KEY_LEFT;
    case KEY_RIGHT: return DESK_KEY_RIGHT;
    case KEY_UP: return DESK_KEY_UP;
    case KEY_DOWN: return DESK_KEY_DOWN;
    case KEY_HOME: return DESK_KEY_HOME;
    case KEY_END: return DESK_KEY_END;
    case KEY_POWER: return DESK_KEY_NONE;
    case 0x80: return DESK_KEY_F11;
    case 0x81: return DESK_KEY_F12;
    /* QEMU virtio-keybd maps letter keys to lowercase 'a'..'z' (never
     * uppercase 'G'/'O'/'S') and places AT navigation scan codes in
     * 0x47..0x53, so these codes are always navigation/editing keys even
     * while Shift is held (enabling Shift+Home / Shift+End selection). */
    case 0x47: return DESK_KEY_HOME;
    case 0x49: return DESK_KEY_PAGEUP;
    case 0x4F: return DESK_KEY_END;
    case 0x51: return DESK_KEY_PAGEDOWN;
    case 0x52: return DESK_KEY_INSERT;
    case 0x53: return DESK_KEY_DELETE;
    default: return 0;
    }
}

static uint8_t shifted_char(uint8_t c, bool shift, bool caps) {
    if (c >= 'a' && c <= 'z')
        return (shift ^ caps) ? (uint8_t)(c - 'a' + 'A') : c;
    if (!shift)
        return c;
    switch (c) {
    case '1': return '!'; case '2': return '@'; case '3': return '#';
    case '4': return '$'; case '5': return '%'; case '6': return '^';
    case '7': return '&'; case '8': return '*'; case '9': return '(';
    case '0': return ')'; case '-': return '_'; case '=': return '+';
    case '[': return '{'; case ']': return '}'; case '\\': return '|';
    case ';': return ':'; case '\'': return '"'; case '`': return '~';
    case ',': return '<'; case '.': return '>'; case '/': return '?';
    default: return c;
    }
}

static void handle_key_event(const keyb_evt_t* ke) {
    uint8_t key = ke->key;
    bool pressed = (ke->state == KEYB_STATE_PRESS);
    uint32_t hid = 0;
    uint32_t modbit = 0;
    bool is_special = false;

    if (key == KEY_LSHIFT) { modbit = DESK_MOD_SHIFT; hid = DESK_KEY_LEFTSHIFT; }
    else if (key == KEY_RSHIFT) { modbit = DESK_MOD_SHIFT; hid = DESK_KEY_RIGHTSHIFT; }
    else if (key == KEY_CTRL) { modbit = DESK_MOD_CTRL; hid = DESK_KEY_LEFTCTRL; }
    else if (key == 0x12) { modbit = DESK_MOD_ALT; hid = DESK_KEY_LEFTALT; }
    else if (key == 0x7D) { modbit = DESK_MOD_META; hid = DESK_KEY_LEFTMETA; }
    else if (key == 0x7E) { modbit = DESK_MOD_META; hid = DESK_KEY_RIGHTMETA; }
    else if (key == 0x14) {
        if (pressed) g_mods ^= DESK_MOD_CAPS;
        hid = DESK_KEY_CAPSLOCK;
        is_special = true;
    }

    if (modbit != 0) {
        if (pressed) g_mods |= modbit;
        else g_mods &= ~modbit;
    } else if (hid == 0) {
        hid = special_key_to_hid(key);
        if (hid != 0) {
            is_special = true;
        } else if (key >= 32 && key < 127) {
            hid = ascii_to_hid(key);
        } else if (key == KEY_ENTER || key == '\n' || key == KEY_ESC ||
                   key == KEY_BACKSPACE || key == 0x08 || key == KEY_TAB) {
            hid = ascii_to_hid(key);
            is_special = true;
        }
    }
    if (hid == 0)
        return;

    /* v1.0 global hotkey grabs (Shell) intercept before focused window. */
    uint32_t match_mods = g_mods & (DESK_MOD_SHIFT | DESK_MOD_CTRL | DESK_MOD_ALT | DESK_MOD_META);
    for (int i = 0; i < DESK_MAX_KEY_GRABS; i++) {
        key_grab_t* g = &g_key_grabs[i];
        if (!g->used || g->conn == NULL || !g->conn->used)
            continue;
        if (g->keycode == hid && g->modifiers == match_mods) {
            desk_evt_global_key_t gev;
            memset(&gev, 0, sizeof(gev));
            gev.grab_id = g->grab_id;
            gev.keycode = hid;
            gev.modifiers = g_mods;
            gev.pressed = pressed ? 1u : 0u;
            conn_push_event(g->conn, DESK_EVT_GLOBAL_KEY, &gev, sizeof(gev),
                    DESK_EVT_FLAG_PHYSICAL);
            return;
        }
    }

    win_t* f = g_focus_win;
    if (f == NULL || !f->used)
        return;

    desk_evt_key_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.win_id = f->id;
    ev.keycode = hid;
    ev.modifiers = g_mods;
    ev.repeat = 0;
    conn_push_event(f->conn, pressed ? DESK_EVT_KEY_PRESS : DESK_EVT_KEY_RELEASE,
            &ev, sizeof(ev), DESK_EVT_FLAG_PHYSICAL);

    if (pressed && modbit == 0 && !is_special &&
            (g_mods & (DESK_MOD_CTRL | DESK_MOD_ALT | DESK_MOD_META)) == 0) {
        uint8_t ch = 0;
        if (key >= 33 && key < 127) {
            ch = shifted_char(key, (g_mods & DESK_MOD_SHIFT) != 0,
                    (g_mods & DESK_MOD_CAPS) != 0);
        } else if (key == KEY_SPACE) {
            ch = ' ';
        }
        if (ch != 0) {
            desk_evt_text_input_t te;
            memset(&te, 0, sizeof(te));
            te.win_id = f->id;
            te.len = 1;
            te.text[0] = (char)ch;
            conn_push_event(f->conn, DESK_EVT_TEXT_INPUT, &te, sizeof(te),
                    DESK_EVT_FLAG_PHYSICAL);
        }
    }
}

/* ---- input: multi-touch & gestures (v1.0) ---------------------------------- */

static void emit_gesture(uint32_t kind, int32_t x, int32_t y,
        int32_t dx, int32_t dy, int32_t scale, int32_t rotation,
        uint32_t fingers, win_t* fallback_win) {
    for (int i = 0; i < DESK_MAX_GESTURE_GRABS; i++) {
        gesture_grab_t* g = &g_gesture_grabs[i];
        if (!g->used || g->conn == NULL || !g->conn->used)
            continue;
        if (g->kind == kind && (g->fingers == 0 || g->fingers == fingers)) {
            desk_evt_gesture_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.win_id = 0;
            ev.kind = kind;
            ev.x = x;
            ev.y = y;
            ev.dx = dx;
            ev.dy = dy;
            ev.scale = scale;
            ev.rotation = rotation;
            ev.fingers = fingers;
            ev.reserved = g->grab_id;
            conn_push_event(g->conn, DESK_EVT_GESTURE, &ev, sizeof(ev),
                    DESK_EVT_FLAG_PHYSICAL);
            return;
        }
    }
    if (fallback_win != NULL && fallback_win->used && fallback_win->conn != NULL) {
        desk_evt_gesture_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.win_id = fallback_win->id;
        ev.kind = kind;
        ev.x = x;
        ev.y = y;
        ev.dx = dx;
        ev.dy = dy;
        ev.scale = scale;
        ev.rotation = rotation;
        ev.fingers = fingers;
        conn_push_event(fallback_win->conn, DESK_EVT_GESTURE, &ev, sizeof(ev),
                DESK_EVT_FLAG_PHYSICAL);
    }
}

static bool win_wants_raw_touch(const win_t* w) {
    if (w == NULL || !w->used || w->conn == NULL)
        return false;
    return ((w->flags & DESK_WIN_FLAG_TOUCH_NATIVE) != 0) ||
           ((w->conn->conn_flags & DESK_CONN_FLAG_WANT_TOUCH) != 0);
}

static void touch_send_raw(win_t* w, uint16_t type, int32_t slot, int32_t id,
        int32_t x, int32_t y, uint32_t pressure) {
    if (w == NULL || !w->used || w->conn == NULL)
        return;
    desk_evt_touch_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.win_id = w->id;
    ev.slot = slot;
    ev.id = id;
    ev.x = x;
    ev.y = y;
    ev.pressure = pressure;
    conn_push_event(w->conn, type, &ev, sizeof(ev), DESK_EVT_FLAG_PHYSICAL);
}

static void touch_synth_pointer(int32_t x, int32_t y, uint8_t state) {
    mouse_evt_t m;
    memset(&m, 0, sizeof(m));
    m.type = MOUSE_TYPE_ABS;
    m.x = (g_w > 0) ? (int32_t)(((int64_t)x * 32768) / g_w) : 0;
    m.y = (g_h > 0) ? (int32_t)(((int64_t)y * 32768) / g_h) : 0;
    m.state = state;
    m.button = (state == MOUSE_STATE_MOVE) ? 0 : MOUSE_BUTTON_LEFT;
    handle_mouse_event(&m);
}

static void handle_touch_frame(const touch_mt_evt_t* frame) {
    if (frame == NULL || g_w <= 0 || g_h <= 0)
        return;
    uint32_t xmax = frame->x_max > 0 ? frame->x_max : 32768u;
    uint32_t ymax = frame->y_max > 0 ? frame->y_max : 32768u;
    int count = frame->contact_count;
    if (count > DESK_TOUCH_MAX)
        count = DESK_TOUCH_MAX;

    bool seen[DESK_TOUCH_MAX];
    memset(seen, 0, sizeof(seen));
    uint64_t now = kernel_tic_ms(0);

    for (int i = 0; i < count; i++) {
        const touch_contact_t* c = &frame->contacts[i];
        int slot = (int)(c->id % DESK_TOUCH_MAX);
        int32_t sx = i_clamp((int32_t)(((uint64_t)c->x * (uint64_t)g_w) / xmax), 0, g_w - 1);
        int32_t sy = i_clamp((int32_t)(((uint64_t)c->y * (uint64_t)g_h) / ymax), 0, g_h - 1);
        touch_slot_t* s = &g_touch_slots[slot];

        if (c->tip != 0) {
            seen[slot] = true;
            if (!s->active) {
                win_t* target = pointer_target_at(sx, sy);
                s->active = true;
                s->id = (int32_t)c->id;
                s->x = sx;
                s->y = sy;
                s->start_x = sx;
                s->start_y = sy;
                s->target = target;
                s->down_ms = now;
                if (g_touch_primary_slot < 0)
                    g_touch_primary_slot = slot;
                if (win_wants_raw_touch(target)) {
                    if ((target->flags & DESK_WIN_FLAG_NO_FOCUS) == 0)
                        set_focus(target);
                    win_raise(target);
                    touch_send_raw(target, DESK_EVT_TOUCH_DOWN, slot, s->id,
                            sx, sy, DESK_PRESSURE_MAX);
                } else if (g_touch_primary_slot == slot) {
                    touch_synth_pointer(sx, sy, MOUSE_STATE_DOWN);
                }
            } else if (sx != s->x || sy != s->y) {
                s->x = sx;
                s->y = sy;
                if (win_wants_raw_touch(s->target)) {
                    touch_send_raw(s->target, DESK_EVT_TOUCH_MOTION, slot, s->id,
                            sx, sy, DESK_PRESSURE_MAX);
                } else if (g_touch_primary_slot == slot) {
                    touch_synth_pointer(sx, sy, MOUSE_STATE_MOVE);
                }
            }
        }
    }

    /* Lift any previously active slots absent (or tip==0) in this frame. */
    for (int slot = 0; slot < DESK_TOUCH_MAX; slot++) {
        touch_slot_t* s = &g_touch_slots[slot];
        if (!s->active || seen[slot])
            continue;
        int32_t dx = s->x - s->start_x;
        int32_t dy = s->y - s->start_y;
        const int32_t edge_margin = 28;
        const int32_t swipe_min = 48;
        if (s->start_x <= edge_margin && dx >= swipe_min && abs(dx) > abs(dy)) {
            emit_gesture(DESK_GESTURE_EDGE_SWIPE_LEFT, s->x, s->y, dx, dy, 1000, 0, 1, s->target);
        } else if (s->start_x >= g_w - edge_margin && dx <= -swipe_min && abs(dx) > abs(dy)) {
            emit_gesture(DESK_GESTURE_EDGE_SWIPE_RIGHT, s->x, s->y, dx, dy, 1000, 0, 1, s->target);
        } else if (s->start_y <= edge_margin && dy >= swipe_min && abs(dy) > abs(dx)) {
            emit_gesture(DESK_GESTURE_EDGE_SWIPE_TOP, s->x, s->y, dx, dy, 1000, 0, 1, s->target);
        } else if (s->start_y >= g_h - edge_margin && dy <= -swipe_min && abs(dy) > abs(dx)) {
            emit_gesture(DESK_GESTURE_EDGE_SWIPE_BOTTOM, s->x, s->y, dx, dy, 1000, 0, 1, s->target);
        } else if (abs(dx) >= swipe_min || abs(dy) >= swipe_min) {
            emit_gesture(DESK_GESTURE_SWIPE, s->x, s->y, dx, dy, 1000, 0, 1, s->target);
        } else if (now - s->down_ms <= 350u) {
            emit_gesture(DESK_GESTURE_TAP, s->x, s->y, 0, 0, 1000, 0, 1, s->target);
        }

        if (win_wants_raw_touch(s->target)) {
            touch_send_raw(s->target, DESK_EVT_TOUCH_UP, slot, s->id, s->x, s->y, 0);
        } else if (g_touch_primary_slot == slot) {
            touch_synth_pointer(s->x, s->y, MOUSE_STATE_UP);
        }
        s->active = false;
        s->target = NULL;
        if (g_touch_primary_slot == slot)
            g_touch_primary_slot = -1;
    }
}

/* ---- protocol request dispatch --------------------------------------------- */

/* v1.0 capability set actually implemented by this server (DTO: never
 * over-claim; notifications & app menus stay unadvertised and live in Shell). */
#define SERVER_CAPS_V01 ( \
    DESK_CAP_DISPLAY_SHAPE | DESK_CAP_ROUND_DISPLAY | DESK_CAP_ROUNDED_RECT | \
    DESK_CAP_FRAME_DONE | DESK_CAP_POINTER_LOCK | DESK_CAP_POINTER_GRAB | \
    DESK_CAP_CLIPBOARD_MIME | DESK_CAP_SHARED_MEM_SURFACE)
#define SERVER_CAPS_V02_NEW ( \
    DESK_CAP_WIN_LIST | DESK_CAP_WIN_SUBSCRIBE | DESK_CAP_WIN_ACTIVATE)
#define SERVER_CAPS_V03_NEW DESK_CAP_WIN_REQUEST_CLOSE
#define SERVER_CAPS_V10 ( \
    SERVER_CAPS_V01 | SERVER_CAPS_V02_NEW | SERVER_CAPS_V03_NEW | \
    DESK_CAP_TOUCH | DESK_CAP_GESTURES | DESK_CAP_DRAG_DROP | \
    DESK_CAP_IME_PREEDIT | DESK_CAP_SHELL_WM | DESK_CAP_CSD_INTERACTIVE | \
    DESK_CAP_GLOBAL_GRAB | DESK_CAP_DISPLAY_HOTPLUG | \
    DESK_CAP_IME | DESK_CAP_WIN_PARENT)
#define SERVER_CAPS_V11 ( \
    SERVER_CAPS_V10 | DESK_CAP_SUBSURFACE | DESK_CAP_SWAPCHAIN | \
    DESK_CAP_G2D_ACCEL | DESK_CAP_GPU_BUFFER_SHARING)

static void destroy_subsurface(subsurface_t* ss) {
    if (ss == NULL || !ss->used) return;
    surface_t* s = find_surface(ss->surface_id);
    if (s != NULL && s->bound_subsurf == ss->id)
        s->bound_subsurf = -1;
    ss->used = false;
    damage_all();
}

static void destroy_window(win_t* w, bool send_focus_next) {
    if (w == NULL || !w->used) return;
    int32_t dead_id = w->id;
    surface_t* s = find_surface(w->surface_id);
    if (s != NULL)
        s->bound_win = -1;
    for (int i = 0; i < MAX_SUBSURFACES; i++) {
        if (g_srv.subsurfaces[i].used && g_srv.subsurfaces[i].parent_win_id == dead_id)
            destroy_subsurface(&g_srv.subsurfaces[i]);
    }
    ime_notify_inactive(dead_id);
    if (g_dnd_active && (g_dnd_src_win_id == dead_id || g_dnd_target == w))
        dnd_cancel();
    bool had_focus = (g_focus_win == w);
    if (had_focus) {
        w->focused = false;
        g_focus_win = NULL;
        release_lock_grab(w);
    }
    w->mapped = false;
    if (g_ptr_win == w) g_ptr_win = NULL;
    if (g_grab_win == w) g_grab_win = NULL;
    if (g_lock_win == w) g_lock_win = NULL;
    if (g_drag_win == w) { g_drag_win = NULL; g_dragging = false; }
    if (g_resize_win == w) { g_resize_win = NULL; g_resizing = false; g_resize_edges = 0; }
    if (g_last_title_win == w) g_last_title_win = NULL;
    for (int i = 0; i < DESK_TOUCH_MAX; i++) {
        if (g_touch_slots[i].target == w)
            g_touch_slots[i].target = NULL;
    }
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (g_srv.wins[i].used && g_srv.wins[i].parent_id == dead_id) {
            g_srv.wins[i].parent_id = 0;
            g_srv.wins[i].parent_flags = 0;
        }
    }
    win_info_removed(w);
    w->used = false;
    if (had_focus && send_focus_next)
        focus_next();
    damage_all();
}

static void release_surface_locked(surface_t* s, bool emit_damage) {
    if (s == NULL || !s->used) return;
    win_t* w = find_win(s->bound_win);
    if (w != NULL) {
        w->surface_id = -1;
        w->w = 0;
        w->h = 0;
        win_touch(w);
        win_info_changed(w);
    }
    subsurface_t* ss = find_subsurface(s->bound_subsurf);
    if (ss != NULL)
        destroy_subsurface(ss);
    if (s->gpu_dma) {
        if (s->px != NULL) g2d_shm_free(s->px);
        if (s->shm_id > 0) shmctl(s->shm_id, IPC_RMID, NULL);
        if (s->back_px != NULL) g2d_shm_free(s->back_px);
        if (s->back_shm_id > 0) shmctl(s->back_shm_id, IPC_RMID, NULL);
    } else {
        shm_free(s->shm_id, s->px);
        shm_free(s->back_shm_id, s->back_px);
    }
    s->px = NULL;
    s->shm_id = -1;
    s->back_px = NULL;
    s->back_shm_id = -1;
    s->front_idx = 0;
    s->double_buffered = false;
    s->gpu_dma = false;
    s->pending_frame = false;
    s->pending_frame_id = 0;
    shm_free(s->snap_shm_id, s->snap);
    s->snap = NULL;
    s->snap_shm_id = -1;
    s->snap_valid = false;
    s->bound_win = -1;
    s->bound_subsurf = -1;
    s->used = false;
    if (emit_damage)
        damage_all();
}

static void destroy_surface(surface_t* s) {
    release_surface_locked(s, true);
}

/* Copy the client's finished frame into deskd's owned snapshot. Called on
 * SURFACE_COMMIT while the client is blocked in the request, so the source
 * surface is quiescent. Returns false if the snapshot cannot be allocated
 * (the compositor then falls back to reading px directly). */
static bool surface_snapshot(surface_t* s) {
    uint64_t bytes64 = (uint64_t)s->w * (uint64_t)s->h * 4u;
    if (bytes64 == 0 || bytes64 > (uint64_t)0x7FFFFFFF)
        return false;
    if (s->snap == NULL) {
        int32_t id = shm_alloc((uint32_t)bytes64);
        if (id <= 0)
            return false;
        void* map = shmat(id, 0, 0);
        if (map == NULL || map == (void*)-1) {
            shmctl(id, IPC_RMID, NULL);
            return false;
        }
        s->snap_shm_id = id;
        s->snap = (uint32_t*)map;
    }
    size_t row = (size_t)s->stride;
    for (uint32_t y = 0; y < s->h; y++)
        memcpy((uint8_t*)s->snap + y * row,
                (const uint8_t*)s->px + y * row, row);
    s->snap_valid = true;
    return true;
}

/* Work area = display safe area minus edges reserved by mapped PANEL windows.
 * Panels that declare an explicit strut via WIN_SET_STRUT reserve exact edge
 * margins; panels without explicit struts keep the legacy edge heuristic. */
static desk_rect_t work_area(void) {
    int32_t l = g_safe.x;
    int32_t t = g_safe.y;
    int32_t r = g_safe.x + g_safe.w, b = g_safe.y + g_safe.h;
    int32_t cx = g_safe.x + g_safe.w / 2;
    int32_t cy = g_safe.y + g_safe.h / 2;
    bool any_explicit_top = false;

    for (int i = 0; i < MAX_WINDOWS; i++) {
        win_t* p = &g_srv.wins[i];
        if (!p->used || !p->mapped || p->type != DESK_WIN_TYPE_PANEL)
            continue;
        if (p->strut_edge != DESK_EDGE_NONE && p->strut_size > 0) {
            if (p->strut_edge == DESK_EDGE_TOP) {
                any_explicit_top = true;
                if (g_safe.y + p->strut_size > t) t = g_safe.y + p->strut_size;
            } else if (p->strut_edge == DESK_EDGE_BOTTOM) {
                if (g_safe.y + g_safe.h - p->strut_size < b)
                    b = g_safe.y + g_safe.h - p->strut_size;
            } else if (p->strut_edge == DESK_EDGE_LEFT) {
                if (g_safe.x + p->strut_size > l) l = g_safe.x + p->strut_size;
            } else if (p->strut_edge == DESK_EDGE_RIGHT) {
                if (g_safe.x + g_safe.w - p->strut_size < r)
                    r = g_safe.x + g_safe.w - p->strut_size;
            }
            continue;
        }
        int32_t px0 = p->x, py0 = p->y;
        int32_t px1 = p->x + p->w, py1 = p->y + p->h;
        if (px1 <= l || px0 >= r || py1 <= t || py0 >= b)
            continue;
        int32_t pcx = (px0 + px1) / 2;
        int32_t pcy = (py0 + py1) / 2;
        bool spans_x = (px0 <= cx && px1 >= cx);
        bool spans_y = (py0 <= cy && py1 >= cy);
        if (spans_x) {
            if (pcy < cy) {
                if (py1 > t) t = py1;
            } else {
                if (py0 < b) b = py0;
            }
        } else if (spans_y) {
            if (pcx < cx) {
                if (px1 > l) l = px1;
            } else {
                if (px0 < r) r = px0;
            }
        }
    }
    if (!any_explicit_top && t == g_safe.y && g_safe.h > 2 * g_th.menubar_h)
        t = g_safe.y + g_th.menubar_h;
    if (r - l < 200) { l = g_safe.x; r = g_safe.x + g_safe.w; }
    if (b - t < 200) { t = g_safe.y; b = g_safe.y + g_safe.h; }
    desk_rect_t out = { l, t, r - l, b - t };
    return out;
}

static void place_new_window(win_t* w, const desk_req_win_create_t* r) {
    int32_t x = 0, y = 0;
    desk_rect_t wa = work_area();

    if (w->type == DESK_WIN_TYPE_DESKTOP) {
        x = 0; y = 0;
    } else if (w->type == DESK_WIN_TYPE_PANEL) {
        if ((w->flags & DESK_WIN_FLAG_POSITION_FIXED) != 0) {
            x = r->x; y = r->y;
        } else {
            x = (g_w - w->w) / 2;
            y = g_safe.y;
        }
    } else if ((w->type == DESK_WIN_TYPE_POPUP || w->type == DESK_WIN_TYPE_TOOLTIP) &&
            (w->flags & DESK_WIN_FLAG_POSITION_FIXED) != 0) {
        x = r->x; y = r->y;
    } else if (w->type == DESK_WIN_TYPE_NOTIFICATION) {
        x = g_safe.x + g_safe.w - w->w - 16;
        y = g_safe.y + 16;
    } else if (r->x >= 0 && r->y >= 0) {
        x = r->x; y = r->y;
    } else if (w->type == DESK_WIN_TYPE_DIALOG) {
        int32_t padtop = is_decorated(w) ? TITLE_H : 0;
        x = wa.x + (wa.w - w->w) / 2;
        y = wa.y + padtop + (wa.h - padtop - w->h) / 2;
    } else {
        int cascade = 0;
        for (int i = 0; i < MAX_WINDOWS; i++) {
            win_t* o = &g_srv.wins[i];
            if (o->used && o->mapped &&
                    (o->type == DESK_WIN_TYPE_NORMAL || o->type == DESK_WIN_TYPE_DIALOG))
                cascade++;
        }
        int idx = cascade % 4;
        int col = idx % 2;
        int row = (idx / 2) % 2;
        x = wa.x + (wa.w / 4) * (col == 0 ? 1 : 3) - w->w / 2;
        y = wa.y + wa.h / 6 + col * 40 + row * 90;
    }
    if (w->type != DESK_WIN_TYPE_DESKTOP) {
        int32_t padx = is_decorated(w) ? WIN_BORDER : 0;
        int32_t padtop = is_decorated(w) ? TITLE_H : 0;
        int32_t padbot = is_decorated(w) ? WIN_BORDER : 0;
        desk_rect_t lim = (w->type == DESK_WIN_TYPE_PANEL) ? g_safe : wa;
        int32_t fx0 = lim.x + padx;
        int32_t fx1 = lim.x + lim.w - w->w - padx;
        int32_t fy0 = lim.y + padtop;
        int32_t fy1 = lim.y + lim.h - w->h - padbot;
        if (fx1 >= fx0) x = i_clamp(x, fx0, fx1);
        else x = fx0;
        if (fy1 >= fy0) y = i_clamp(y, fy0, fy1);
        else y = fy0;
    }
    w->x = x;
    w->y = y;
}

static int32_t handle_request(conn_t* c, uint16_t type,
        const unsigned char* p, uint32_t plen,
        unsigned char* rep, uint32_t rep_cap, uint32_t* rep_len,
        uint16_t* rep_flags) {
    *rep_len = 0;
    *rep_flags = 0;

    if (type != DESK_REQ_HELLO && !c->hello_ok)
        return DESK_ERR_STATE;

    switch (type) {
    case DESK_REQ_HELLO: {
        if (plen < sizeof(desk_req_hello_t) || rep_cap < sizeof(desk_rep_hello_t))
            return DESK_ERR_INVAL;
        const desk_req_hello_t* r = (const desk_req_hello_t*)p;
        if (!desk_version_compatible(DESK_VERSION, r->client_version))
            return DESK_ERR_VERSION;
        c->version = desk_version_negotiate(DESK_VERSION, r->client_version);
        c->conn_flags = 0;
        if ((r->conn_flags & DESK_CONN_FLAG_WANT_TOUCH) != 0)
            c->conn_flags |= DESK_CONN_FLAG_WANT_TOUCH;
        if ((r->conn_flags & DESK_CONN_FLAG_SHELL) != 0)
            c->conn_flags |= DESK_CONN_FLAG_SHELL;
        if ((r->conn_flags & DESK_CONN_FLAG_IME) != 0) {
            c->conn_flags |= DESK_CONN_FLAG_IME;
            g_ime_conn = c;
        }
        c->caps = SERVER_CAPS_V11;
        if (!g_g2d_available)
            c->caps &= ~(DESK_CAP_G2D_ACCEL | DESK_CAP_GPU_BUFFER_SHARING);
        c->subscribed = false;
        c->sub_filter = 0;
        desk_rep_hello_t* out = (desk_rep_hello_t*)rep;
        memset(out, 0, sizeof(*out));
        out->server_version = DESK_VERSION;
        out->server_caps = c->caps;
        out->conn_flags = c->conn_flags;
        out->display_count = 1;
        out->max_windows = DESK_MAX_WINDOWS;
        out->max_surfaces = DESK_MAX_SURFACES;
        out->evt_slot_size = DESK_EVENT_MAX_SIZE;
        fill_display_desc(&out->primary);
        c->hello_ok = true;
        *rep_len = sizeof(*out);
        return DESK_OK;
    }
    case DESK_REQ_GET_DISPLAY: {
        if (plen < sizeof(desk_req_get_display_t) || rep_cap < sizeof(desk_display_t))
            return DESK_ERR_INVAL;
        const desk_req_get_display_t* r = (const desk_req_get_display_t*)p;
        if (r->index != 0)
            return DESK_ERR_NOSUCH;
        fill_display_desc((desk_display_t*)rep);
        *rep_len = sizeof(desk_display_t);
        return DESK_OK;
    }
    case DESK_REQ_DISCONNECT:
        return DESK_OK;
    case DESK_REQ_SET_DISPLAY_CONFIG: {
        if (!conn_can(c, DESK_CAP_DISPLAY_HOTPLUG))
            return DESK_ERR_NOTSUP;
        if (!conn_is_shell(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_set_display_config_t))
            return DESK_ERR_INVAL;
        const desk_req_set_display_config_t* r = (const desk_req_set_display_config_t*)p;
        if (r->display_index != 0)
            return DESK_ERR_NOSUCH;
        uint32_t changed = 0;
        if ((r->change_mask & DESK_DISPLAY_CHG_ROTATION) != 0) {
            if (r->rotation > DESK_ROTATE_270)
                return DESK_ERR_INVAL;
            if (g_rotation != r->rotation) {
                g_rotation = r->rotation;
                changed |= DESK_DISPLAY_CHG_ROTATION;
            }
        }
        if ((r->change_mask & DESK_DISPLAY_CHG_SCALE) != 0) {
            if (r->scale < 250u || r->scale > 8000u)
                return DESK_ERR_INVAL;
            if (g_scale != r->scale) {
                g_scale = r->scale;
                changed |= DESK_DISPLAY_CHG_SCALE;
            }
        }
        if (changed != 0) {
            broadcast_display_changed(changed);
            damage_all();
        }
        return DESK_OK;
    }

    case DESK_REQ_SURFACE_CREATE: {
        if (plen < sizeof(desk_req_surface_create_t) ||
                rep_cap < sizeof(desk_rep_surface_create_t))
            return DESK_ERR_INVAL;
        const desk_req_surface_create_t* r = (const desk_req_surface_create_t*)p;
        if (r->width < DESK_MIN_SURFACE_SIDE || r->height < DESK_MIN_SURFACE_SIDE ||
                r->width > DESK_MAX_SURFACE_SIDE || r->height > DESK_MAX_SURFACE_SIDE)
            return DESK_ERR_INVAL;
        uint32_t fmt = (r->format == 0u) ? DESK_FORMAT_ARGB8888 : r->format;
        if (fmt != DESK_FORMAT_ARGB8888 && fmt != DESK_FORMAT_NV12)
            return DESK_ERR_NOTSUP;
        if (fmt == DESK_FORMAT_NV12 && ((r->width & 1u) != 0u || (r->height & 1u) != 0u))
            return DESK_ERR_INVAL;
        if (count_surfaces(c) >= DESK_MAX_SURFACES)
            return DESK_ERR_LIMIT;
        uint32_t stride = (fmt == DESK_FORMAT_NV12) ? r->width : (r->width * 4u);
        uint64_t bytes64 = (fmt == DESK_FORMAT_NV12)
                ? ((uint64_t)r->width * (uint64_t)r->height * 3u / 2u)
                : ((uint64_t)r->width * (uint64_t)r->height * 4u);
        if (bytes64 == 0 || bytes64 > (uint64_t)0x7FFFFFFF)
            return DESK_ERR_TOOBIG;
        int slot = -1;
        for (int i = 0; i < MAX_SURFACES; i++)
            if (!g_srv.surfaces[i].used) { slot = i; break; }
        if (slot < 0)
            return DESK_ERR_LIMIT;

        bool want_dbl = (r->flags & DESK_SURFACE_FLAG_DOUBLE_BUFFER) != 0;
        bool want_dma = (r->flags & DESK_SURFACE_FLAG_GPU_DMA) != 0 && g_g2d_available;
        int32_t shm_id = -1, back_shm_id = -1;
        void* map = NULL;
        void* back_map = NULL;
        ewokos_addr_t phy0 = 0, phy1 = 0;
        bool gpu_dma = false;

        if (want_dma) {
            int tmp_id = -1;
            uint32_t* tmp_px = NULL;
            if (g2d_shm_alloc_phy((uint32_t)bytes64, &tmp_id, &tmp_px, &phy0) == G2D_OK &&
                    tmp_id > 0 && tmp_px != NULL) {
                shm_id = tmp_id;
                map = tmp_px;
                gpu_dma = true;
            }
        }
        if (map == NULL) {
            shm_id = shm_alloc((uint32_t)bytes64);
            if (shm_id <= 0)
                return DESK_ERR_NOMEM;
            map = shmat(shm_id, 0, 0);
            if (map == NULL || map == (void*)-1) {
                shmctl(shm_id, IPC_RMID, NULL);
                return DESK_ERR_NOMEM;
            }
        }
        memset(map, 0, (size_t)bytes64);

        if (want_dbl) {
            if (gpu_dma) {
                int tmp_id = -1;
                uint32_t* tmp_px = NULL;
                if (g2d_shm_alloc_phy((uint32_t)bytes64, &tmp_id, &tmp_px, &phy1) == G2D_OK &&
                        tmp_id > 0 && tmp_px != NULL) {
                    back_shm_id = tmp_id;
                    back_map = tmp_px;
                }
            }
            if (back_map == NULL) {
                back_shm_id = shm_alloc((uint32_t)bytes64);
                if (back_shm_id > 0) {
                    back_map = shmat(back_shm_id, 0, 0);
                    if (back_map == NULL || back_map == (void*)-1) {
                        shmctl(back_shm_id, IPC_RMID, NULL);
                        back_shm_id = -1;
                        back_map = NULL;
                    }
                }
            }
            if (back_map != NULL) {
                memset(back_map, 0, (size_t)bytes64);
            } else {
                want_dbl = false;
            }
        }

        surface_t* s = &g_srv.surfaces[slot];
        memset(s, 0, sizeof(*s));
        s->used = true;
        s->conn = c;
        s->id = ++g_srv.next_surface_id;
        s->w = r->width;
        s->h = r->height;
        s->stride = stride;
        s->format = fmt;
        s->flags = (r->flags & (DESK_SURFACE_FLAG_OPAQUE | DESK_SURFACE_FLAG_ALPHA));
        if (want_dbl) s->flags |= DESK_SURFACE_FLAG_DOUBLE_BUFFER;
        if (gpu_dma) s->flags |= DESK_SURFACE_FLAG_GPU_DMA;
        s->shm_id = shm_id;
        s->px = (uint32_t*)map;
        s->back_shm_id = back_shm_id;
        s->back_px = (uint32_t*)back_map;
        s->front_idx = 0;
        s->double_buffered = want_dbl;
        s->phy_addr[0] = phy0;
        s->phy_addr[1] = phy1;
        s->gpu_dma = gpu_dma;
        s->snap_shm_id = -1;
        s->snap = NULL;
        s->snap_valid = false;
        s->bound_win = -1;
        s->bound_subsurf = -1;
        desk_rep_surface_create_t* out = (desk_rep_surface_create_t*)rep;
        memset(out, 0, sizeof(*out));
        out->desc.width = s->w;
        out->desc.height = s->h;
        out->desc.format = s->format;
        out->desc.flags = s->flags;
        out->desc.stride = s->stride;
        out->desc.shm_id = s->shm_id;
        out->desc.reserved[0] = (uint32_t)s->back_shm_id;
        out->desc.reserved[1] = gpu_dma ? 1u : 0u;
        out->surface_id = s->id;
        *rep_len = sizeof(*out);
        return DESK_OK;
    }
    case DESK_REQ_SURFACE_DESTROY: {
        if (plen < sizeof(desk_req_surface_destroy_t))
            return DESK_ERR_INVAL;
        const desk_req_surface_destroy_t* r = (const desk_req_surface_destroy_t*)p;
        surface_t* s = find_surface(r->surface_id);
        if (s == NULL || s->conn != c)
            return DESK_ERR_NOSUCH;
        destroy_surface(s);
        return DESK_OK;
    }
    case DESK_REQ_SURFACE_COMMIT: {
        if (plen < sizeof(desk_req_surface_commit_t))
            return DESK_ERR_INVAL;
        const desk_req_surface_commit_t* r = (const desk_req_surface_commit_t*)p;
        if (r->damage_count > DESK_DAMAGE_MAX)
            return DESK_ERR_INVAL;
        surface_t* s = find_surface(r->surface_id);
        if (s == NULL || s->conn != c)
            return DESK_ERR_NOSUCH;
        if (s->double_buffered && s->back_px != NULL) {
            /* Zero-copy swapchain flip: client committed buffer 0 or 1. */
            s->front_idx = (r->reserved & 1u);
        } else {
            /* Snapshot single-buffered surface before composing. */
            surface_snapshot(s);
        }
        s->pending_frame = true;
        s->pending_frame_id = r->frame_id;
        g_frames_pending = true;
        win_t* w = win_for_surface(s->id);
        if (w != NULL && w->mapped) {
            if (r->damage_count == 0) {
                damage_rect(w->x, w->y, w->w, w->h);
            } else {
                for (uint32_t i = 0; i < r->damage_count; i++) {
                    const desk_rect_t* d = &r->damage[i];
                    damage_rect(w->x + d->x, w->y + d->y, d->w, d->h);
                }
            }
        } else {
            subsurface_t* ss = subsurface_for_surface(s->id);
            if (ss != NULL && (ss->flags & DESK_SUBSURF_FLAG_VISIBLE) != 0) {
                win_t* pw = find_win(ss->parent_win_id);
                if (pw != NULL && pw->mapped) {
                    damage_rect(pw->x + ss->x, pw->y + ss->y,
                            (int32_t)ss->w, (int32_t)ss->h);
                }
            }
        }
        return DESK_OK;
    }

    case DESK_REQ_SUBSURFACE_CREATE: {
        if (plen < sizeof(desk_req_subsurface_create_t) ||
                rep_cap < sizeof(desk_rep_subsurface_create_t))
            return DESK_ERR_INVAL;
        const desk_req_subsurface_create_t* r = (const desk_req_subsurface_create_t*)p;
        win_t* pw = find_win(r->parent_win_id);
        if (pw == NULL)
            return DESK_ERR_NOSUCH;
        surface_t* s = find_surface(r->surface_id);
        if (s == NULL || s->conn != c)
            return DESK_ERR_NOSUCH;
        if ((s->bound_win > 0 && find_win(s->bound_win) != NULL) ||
                (s->bound_subsurf > 0 && find_subsurface(s->bound_subsurf) != NULL))
            return DESK_ERR_BUSY;
        int slot = -1;
        for (int i = 0; i < MAX_SUBSURFACES; i++)
            if (!g_srv.subsurfaces[i].used) { slot = i; break; }
        if (slot < 0)
            return DESK_ERR_LIMIT;
        subsurface_t* ss = &g_srv.subsurfaces[slot];
        memset(ss, 0, sizeof(*ss));
        ss->used = true;
        ss->conn = c;
        ss->id = ++g_srv.next_subsurf_id;
        ss->parent_win_id = pw->id;
        ss->surface_id = s->id;
        ss->x = r->x;
        ss->y = r->y;
        ss->w = (r->width > 0) ? r->width : s->w;
        ss->h = (r->height > 0) ? r->height : s->h;
        ss->z_order = r->z_order;
        ss->flags = r->flags;
        s->bound_subsurf = ss->id;
        if (pw->mapped && (ss->flags & DESK_SUBSURF_FLAG_VISIBLE) != 0)
            damage_rect(pw->x + ss->x, pw->y + ss->y, (int32_t)ss->w, (int32_t)ss->h);
        desk_rep_subsurface_create_t* out = (desk_rep_subsurface_create_t*)rep;
        out->subsurf_id = ss->id;
        out->reserved = 0;
        *rep_len = sizeof(*out);
        return DESK_OK;
    }
    case DESK_REQ_SUBSURFACE_DESTROY: {
        if (plen < sizeof(desk_req_subsurface_destroy_t))
            return DESK_ERR_INVAL;
        const desk_req_subsurface_destroy_t* r = (const desk_req_subsurface_destroy_t*)p;
        subsurface_t* ss = find_subsurface(r->subsurf_id);
        if (ss == NULL || ss->conn != c)
            return DESK_ERR_NOSUCH;
        destroy_subsurface(ss);
        return DESK_OK;
    }
    case DESK_REQ_SUBSURFACE_SET_RECT: {
        if (plen < sizeof(desk_req_subsurface_set_rect_t))
            return DESK_ERR_INVAL;
        const desk_req_subsurface_set_rect_t* r = (const desk_req_subsurface_set_rect_t*)p;
        subsurface_t* ss = find_subsurface(r->subsurf_id);
        if (ss == NULL || ss->conn != c)
            return DESK_ERR_NOSUCH;
        win_t* pw = find_win(ss->parent_win_id);
        if (pw != NULL && pw->mapped)
            damage_rect(pw->x + ss->x, pw->y + ss->y, (int32_t)ss->w, (int32_t)ss->h);
        ss->x = r->x;
        ss->y = r->y;
        if (r->width > 0) ss->w = r->width;
        if (r->height > 0) ss->h = r->height;
        ss->flags = r->flags;
        if (pw != NULL && pw->mapped)
            damage_rect(pw->x + ss->x, pw->y + ss->y, (int32_t)ss->w, (int32_t)ss->h);
        return DESK_OK;
    }
    case DESK_REQ_SUBSURFACE_SET_SURFACE: {
        if (plen < sizeof(desk_req_subsurface_set_surface_t))
            return DESK_ERR_INVAL;
        const desk_req_subsurface_set_surface_t* r = (const desk_req_subsurface_set_surface_t*)p;
        subsurface_t* ss = find_subsurface(r->subsurf_id);
        if (ss == NULL || ss->conn != c)
            return DESK_ERR_NOSUCH;
        surface_t* ns = find_surface(r->surface_id);
        if (ns == NULL || ns->conn != c)
            return DESK_ERR_NOSUCH;
        if ((ns->bound_win > 0 && find_win(ns->bound_win) != NULL) ||
                (ns->bound_subsurf > 0 && ns->bound_subsurf != ss->id &&
                 find_subsurface(ns->bound_subsurf) != NULL))
            return DESK_ERR_BUSY;
        surface_t* os = find_surface(ss->surface_id);
        if (os != NULL && os->bound_subsurf == ss->id)
            os->bound_subsurf = -1;
        ss->surface_id = ns->id;
        ns->bound_subsurf = ss->id;
        win_t* pw = find_win(ss->parent_win_id);
        if (pw != NULL && pw->mapped)
            damage_rect(pw->x + ss->x, pw->y + ss->y, (int32_t)ss->w, (int32_t)ss->h);
        return DESK_OK;
    }
    case DESK_REQ_QUERY_GPU: {
        if (rep_cap < sizeof(desk_rep_query_gpu_t))
            return DESK_ERR_INVAL;
        desk_rep_query_gpu_t* out = (desk_rep_query_gpu_t*)rep;
        memset(out, 0, sizeof(*out));
        out->g2d_available = g_g2d_available ? 1u : 0u;
        out->gpu_version = g_gpu_version;
        out->clock_hz = g_gpu_clock_hz;
        out->pgl_3d_available = g_pgl_3d_available ? 1u : 0u;
        out->caps_mask = c->caps;
        out->max_subsurfaces = MAX_SUBSURFACES;
        out->active_subsurfaces = count_active_subsurfaces();
        *rep_len = sizeof(*out);
        return DESK_OK;
    }

    case DESK_REQ_WIN_CREATE: {
        if (plen < sizeof(desk_req_win_create_t) ||
                rep_cap < sizeof(desk_win_configure_t))
            return DESK_ERR_INVAL;
        const desk_req_win_create_t* r = (const desk_req_win_create_t*)p;
        if (r->type > DESK_WIN_TYPE_NOTIFICATION)
            return DESK_ERR_INVAL;
        surface_t* s = find_surface(r->surface_id);
        if (s == NULL || s->conn != c)
            return DESK_ERR_NOSUCH;
        if (s->bound_win > 0 && find_win(s->bound_win) != NULL)
            return DESK_ERR_BUSY;
        if (count_wins(c) >= DESK_MAX_WINDOWS)
            return DESK_ERR_LIMIT;
        int slot = -1;
        for (int i = 0; i < MAX_WINDOWS; i++)
            if (!g_srv.wins[i].used) { slot = i; break; }
        if (slot < 0)
            return DESK_ERR_LIMIT;
        win_t* w = &g_srv.wins[slot];
        memset(w, 0, sizeof(*w));
        w->used = true;
        w->conn = c;
        w->id = ++g_srv.next_win_id;
        w->surface_id = s->id;
        w->type = r->type;
        w->req_flags = r->flags;
        w->flags = eff_flags(r->type, r->flags);
        w->state = DESK_WIN_STATE_NORMAL;
        w->w = (int32_t)s->w;
        w->h = (int32_t)s->h;
        w->epoch = 1;
        w->z = ++g_srv.next_z;
        w->cursor_id = DESK_CURSOR_DEFAULT;
        copy_field(w->title, sizeof(w->title), r->title);
        copy_field(w->app_id, sizeof(w->app_id), r->app_id);
        place_new_window(w, r);
        s->bound_win = w->id;
        fill_configure(w, (desk_win_configure_t*)rep);
        *rep_len = sizeof(desk_win_configure_t);
        win_info_changed(w);
        damage_all();
        return DESK_OK;
    }
    case DESK_REQ_WIN_DESTROY: {
        if (plen < sizeof(desk_req_win_destroy_t))
            return DESK_ERR_INVAL;
        const desk_req_win_destroy_t* r = (const desk_req_win_destroy_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        destroy_window(w, true);
        return DESK_OK;
    }
    case DESK_REQ_WIN_SHOW: {
        if (plen < sizeof(desk_req_win_show_t))
            return DESK_ERR_INVAL;
        const desk_req_win_show_t* r = (const desk_req_win_show_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        bool show = r->show != 0;
        if (show && !w->mapped) {
            w->mapped = true;
            if (w->state == DESK_WIN_STATE_MINIMIZED) {
                w->state = w->prev_state;
                if (w->state == DESK_WIN_STATE_MAXIMIZED)
                    apply_maximized_geom(w);
                else if (w->state == DESK_WIN_STATE_FULLSCREEN)
                    apply_fullscreen_geom(w);
                w->epoch++;
                win_emit_state(w);
                win_send_configure(w);
            }
            if (w->type == DESK_WIN_TYPE_NORMAL || w->type == DESK_WIN_TYPE_DIALOG) {
                win_raise(w);
                if (g_focus_win == NULL || (w->flags & DESK_WIN_FLAG_TAKE_FOCUS) != 0)
                    set_focus(w);
            }
            win_info_changed(w);
            damage_all();
        } else if (!show && w->mapped) {
            w->mapped = false;
            if (g_focus_win == w) {
                w->focused = false;
                release_lock_grab(w);
                win_send_simple(w, DESK_EVT_WIN_FOCUS_OUT, 0);
                g_focus_win = NULL;
                win_info_changed(w);
                focus_next();
            } else {
                win_info_changed(w);
            }
            damage_all();
        }
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_TITLE: {
        if (plen < sizeof(desk_req_win_set_title_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_title_t* r = (const desk_req_win_set_title_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        char nt[DESK_MAX_TITLE];
        memset(nt, 0, sizeof(nt));
        copy_field(nt, sizeof(nt), r->title);
        if (strcmp(w->title, nt) != 0) {
            memcpy(w->title, nt, sizeof(w->title));
            win_touch(w);
            win_info_changed(w);
            damage_all();
        }
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_APP_ID: {
        if (plen < sizeof(desk_req_win_set_app_id_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_app_id_t* r = (const desk_req_win_set_app_id_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        char na[DESK_MAX_APP_ID];
        memset(na, 0, sizeof(na));
        copy_field(na, sizeof(na), r->app_id);
        if (strcmp(w->app_id, na) != 0) {
            memcpy(w->app_id, na, sizeof(w->app_id));
            win_touch(w);
            win_info_changed(w);
        }
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_FLAGS: {
        if (plen < sizeof(desk_req_win_set_flags_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_flags_t* r = (const desk_req_win_set_flags_t*)p;
        win_t* w = find_win(r->win_id);
        if (!conn_can_set_win_state(c, w))
            return DESK_ERR_NOSUCH;
        uint32_t nf = eff_flags(w->type, r->flags);
        w->req_flags = r->flags;
        if (nf != w->flags) {
            w->flags = nf;
            win_touch(w);
            win_info_changed(w);
            damage_all();
        }
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_STATE: {
        if (plen < sizeof(desk_req_win_set_state_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_state_t* r = (const desk_req_win_set_state_t*)p;
        if (r->state > DESK_WIN_STATE_FULLSCREEN)
            return DESK_ERR_INVAL;
        win_t* w = find_win(r->win_id);
        if (!conn_can_set_win_state(c, w))
            return DESK_ERR_NOSUCH;
        return win_change_state(w, r->state);
    }
    /* ---- v0.2 window listing / subscription / activation ---- */
    case DESK_REQ_WIN_LIST: {
        if (!conn_can(c, DESK_CAP_WIN_LIST))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_list_t) ||
                rep_cap < sizeof(desk_rep_win_list_t))
            return DESK_ERR_INVAL;
        const desk_req_win_list_t* r = (const desk_req_win_list_t*)p;
        if (r->start_index < 0)
            return DESK_ERR_INVAL;
        uint32_t maxc = desk_win_list_max_count(r->max_count);
        win_t* cand[MAX_WINDOWS];
        int n = 0;
        bool include_all = (r->filter & DESK_WIN_LIST_INCLUDE_ALL) != 0;
        for (int i = 0; i < MAX_WINDOWS; i++) {
            win_t* w = &g_srv.wins[i];
            if (!w->used)
                continue;
            if (!win_in_list_rule(w, include_all))
                continue;
            cand[n++] = w;
        }
        /* compositing order ascending: (layer, z), bottom-most first */
        for (int i = 1; i < n; i++) {
            win_t* key = cand[i];
            uint32_t klayer = win_layer(key);
            int j = i - 1;
            while (j >= 0 && (win_layer(cand[j]) > klayer ||
                    (win_layer(cand[j]) == klayer && cand[j]->z > key->z))) {
                cand[j + 1] = cand[j];
                j--;
            }
            cand[j + 1] = key;
        }
        uint32_t total = (uint32_t)n;
        uint32_t start = (uint32_t)r->start_index;
        uint32_t fit = (rep_cap - (uint32_t)sizeof(desk_rep_win_list_t)) /
                (uint32_t)sizeof(desk_win_info_t);
        uint32_t cnt = 0;
        if (start < total) {
            uint32_t avail = total - start;
            cnt = avail < maxc ? avail : maxc;
            if (cnt > fit)
                cnt = fit;
        }
        desk_rep_win_list_t* out = (desk_rep_win_list_t*)rep;
        memset(out, 0, sizeof(*out));
        out->total = total;
        out->count = cnt;
        desk_win_info_t* infos = (desk_win_info_t*)(rep + sizeof(*out));
        for (uint32_t i = 0; i < cnt; i++)
            fill_win_info(cand[start + i], &infos[i]);
        *rep_len = (uint32_t)sizeof(*out) +
                cnt * (uint32_t)sizeof(desk_win_info_t);
        *rep_flags = DESK_MSG_FLAG_VARIABLE;
        return DESK_OK;
    }
    case DESK_REQ_WIN_SUBSCRIBE: {
        if (!conn_can(c, DESK_CAP_WIN_SUBSCRIBE))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_subscribe_t))
            return DESK_ERR_INVAL;
        const desk_req_win_subscribe_t* r = (const desk_req_win_subscribe_t*)p;
        if (r->enable) {
            c->subscribed = true;
            c->sub_filter = r->filter;
            win_info_sync_vis();
            /* snapshot marker first; the client then pulls the full list */
            desk_evt_win_info_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.kind = DESK_WIN_INFO_SNAPSHOT;
            conn_push_event(c, DESK_EVT_WIN_INFO, &ev, sizeof(ev), 0);
        } else {
            c->subscribed = false;
            c->sub_filter = 0;
        }
        return DESK_OK;
    }
    case DESK_REQ_WIN_GET_TEXT: {
        if (!conn_can(c, DESK_CAP_WIN_LIST))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_get_text_t) ||
                rep_cap < sizeof(desk_rep_win_text_t))
            return DESK_ERR_INVAL;
        const desk_req_win_get_text_t* r = (const desk_req_win_get_text_t*)p;
        if (r->field > 1u)
            return DESK_ERR_INVAL;
        win_t* w = find_win(r->win_id);
        if (w == NULL)
            return DESK_ERR_NOSUCH;
        const char* src = (r->field == 0u) ? w->title : w->app_id;
        uint32_t len = (uint32_t)strlen(src);
        uint32_t maxlen = rep_cap - (uint32_t)sizeof(desk_rep_win_text_t);
        if (len > maxlen)
            len = desk_utf8_truncate_len(src, maxlen);
        desk_rep_win_text_t* out = (desk_rep_win_text_t*)rep;
        out->len = len;
        out->reserved = 0;
        if (len > 0)
            memcpy(rep + sizeof(*out), src, len);
        *rep_len = (uint32_t)sizeof(*out) + len;
        *rep_flags = DESK_MSG_FLAG_VARIABLE;
        return DESK_OK;
    }
    case DESK_REQ_WIN_ACTIVATE: {
        if (!conn_can(c, DESK_CAP_WIN_ACTIVATE))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_activate_t))
            return DESK_ERR_INVAL;
        const desk_req_win_activate_t* r = (const desk_req_win_activate_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL)
            return DESK_ERR_NOSUCH;
        /* Only ordinary application windows may be activated; PANEL/DESKTOP/
         * POPUP/TOOLTIP/NOTIFICATION are owned/stacked by the shell (use
         * WIN_RAISE for those). */
        if (w->type != DESK_WIN_TYPE_NORMAL && w->type != DESK_WIN_TYPE_DIALOG)
            return DESK_ERR_INVAL;
        if (w->state == DESK_WIN_STATE_MINIMIZED)
            win_change_state(w, DESK_WIN_STATE_NORMAL);
        bool remapped = !w->mapped;
        if (remapped)
            w->mapped = true; /* hidden via WIN_SHOW(0): re-map it */
        win_raise(w);
        if (remapped) {
            win_info_changed(w);
            damage_win(w);
        }
        if (w->mapped && (w->flags & DESK_WIN_FLAG_NO_FOCUS) == 0 &&
                (w->type == DESK_WIN_TYPE_NORMAL || w->type == DESK_WIN_TYPE_DIALOG))
            set_focus(w);
        return DESK_OK;
    }
    case DESK_REQ_WIN_REQUEST_CLOSE: {
        if (!conn_can(c, DESK_CAP_WIN_REQUEST_CLOSE))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_request_close_t))
            return DESK_ERR_INVAL;
        const desk_req_win_request_close_t* r = (const desk_req_win_request_close_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL)
            return DESK_ERR_NOSUCH;
        if (!conn_can_set_win_state(c, w))
            return DESK_ERR_ACCESS;
        win_send_simple(w, DESK_EVT_WIN_CLOSE, r->reason != 0 ? r->reason : DESK_WIN_CLOSE_WM);
        return DESK_OK;
    }
    /* ---- v1.0 Shell/WM, CSD & parent hierarchy ---- */
    case DESK_REQ_WIN_SET_GEOMETRY: {
        if (!conn_can(c, DESK_CAP_SHELL_WM))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_set_geometry_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_geometry_t* r = (const desk_req_win_set_geometry_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL)
            return DESK_ERR_NOSUCH;
        bool allowed = false;
        if (conn_is_shell(c) &&
                (w->type == DESK_WIN_TYPE_NORMAL || w->type == DESK_WIN_TYPE_DIALOG)) {
            allowed = true;
        } else if (w->conn == c &&
                (w->flags & DESK_WIN_FLAG_POSITION_FIXED) != 0 &&
                (w->type == DESK_WIN_TYPE_PANEL || w->type == DESK_WIN_TYPE_POPUP ||
                 w->type == DESK_WIN_TYPE_TOOLTIP)) {
            allowed = true;
        }
        if (!allowed)
            return DESK_ERR_ACCESS;
        int32_t nw = r->width > 0 ? r->width : w->w;
        int32_t nh = r->height > 0 ? r->height : w->h;
        if (nw < (int32_t)DESK_MIN_SURFACE_SIDE || nh < (int32_t)DESK_MIN_SURFACE_SIDE ||
                nw > (int32_t)DESK_MAX_SURFACE_SIDE || nh > (int32_t)DESK_MAX_SURFACE_SIDE)
            return DESK_ERR_INVAL;
        if (w->x != r->x || w->y != r->y || w->w != nw || w->h != nh) {
            damage_win(w);
            w->x = r->x;
            w->y = r->y;
            w->w = nw;
            w->h = nh;
            win_touch(w);
            win_info_changed(w);
            damage_win(w);
        }
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_STRUT: {
        if (!conn_can(c, DESK_CAP_SHELL_WM))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_set_strut_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_strut_t* r = (const desk_req_win_set_strut_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        if (w->type != DESK_WIN_TYPE_PANEL)
            return DESK_ERR_INVAL;
        if (r->edge != DESK_EDGE_NONE && r->edge != DESK_EDGE_TOP &&
                r->edge != DESK_EDGE_BOTTOM && r->edge != DESK_EDGE_LEFT &&
                r->edge != DESK_EDGE_RIGHT)
            return DESK_ERR_INVAL;
        if (r->size < 0)
            return DESK_ERR_INVAL;
        w->strut_edge = (r->size == 0) ? DESK_EDGE_NONE : r->edge;
        w->strut_size = (w->strut_edge == DESK_EDGE_NONE) ? 0 : r->size;
        damage_all();
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_PARENT: {
        if (!conn_can(c, DESK_CAP_WIN_PARENT))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_set_parent_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_parent_t* r = (const desk_req_win_set_parent_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || (!conn_can_set_win_state(c, w)))
            return DESK_ERR_NOSUCH;
        if (r->parent_win_id <= 0) {
            w->parent_id = 0;
            w->parent_flags = 0;
            return DESK_OK;
        }
        win_t* parent = find_win(r->parent_win_id);
        if (parent == NULL)
            return DESK_ERR_NOSUCH;
        if (parent->id == w->id || win_is_ancestor(w->id, parent->id))
            return DESK_ERR_INVAL;
        w->parent_id = parent->id;
        w->parent_flags = r->flags & DESK_PARENT_MODAL;
        if (w->mapped && parent->mapped)
            win_raise(parent);
        if ((w->parent_flags & DESK_PARENT_MODAL) != 0 && g_focus_win == parent)
            set_focus(w);
        return DESK_OK;
    }
    case DESK_REQ_WIN_INTERACTIVE_MOVE: {
        if (!conn_can(c, DESK_CAP_CSD_INTERACTIVE))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_interactive_move_t))
            return DESK_ERR_INVAL;
        const desk_req_win_interactive_move_t* r = (const desk_req_win_interactive_move_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        if (!w->mapped || w->state == DESK_WIN_STATE_MINIMIZED ||
                w->state == DESK_WIN_STATE_FULLSCREEN)
            return DESK_ERR_STATE;
        if ((g_buttons & DESK_BTN_LEFT) == 0 && g_touch_primary_slot < 0)
            return DESK_ERR_STATE;
        g_resizing = false;
        g_resize_win = NULL;
        g_resize_edges = 0;
        g_wm_button_down = true;
        g_dragging = true;
        g_drag_win = w;
        g_drag_dx = g_ptr_x - w->x;
        g_drag_dy = g_ptr_y - w->y;
        g_drag_from_max = (w->state == DESK_WIN_STATE_MAXIMIZED);
        if (g_drag_from_max) {
            g_drag_max_outer_w = w->w + (is_decorated(w) ? 2 * WIN_BORDER : 0);
            g_drag_max_offx = i_clamp(g_ptr_x - w->x, 0, i_max(0, g_drag_max_outer_w - 1));
            g_drag_max_offy = 0;
        }
        win_raise(w);
        return DESK_OK;
    }
    case DESK_REQ_WIN_INTERACTIVE_RESIZE: {
        if (!conn_can(c, DESK_CAP_CSD_INTERACTIVE))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_interactive_resize_t))
            return DESK_ERR_INVAL;
        const desk_req_win_interactive_resize_t* r = (const desk_req_win_interactive_resize_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        uint32_t edges = r->edges & (DESK_EDGE_TOP | DESK_EDGE_BOTTOM |
                DESK_EDGE_LEFT | DESK_EDGE_RIGHT);
        if (edges == 0 || ((edges & (DESK_EDGE_LEFT | DESK_EDGE_RIGHT)) ==
                (DESK_EDGE_LEFT | DESK_EDGE_RIGHT)) ||
                ((edges & (DESK_EDGE_TOP | DESK_EDGE_BOTTOM)) ==
                (DESK_EDGE_TOP | DESK_EDGE_BOTTOM)))
            return DESK_ERR_INVAL;
        if (!w->mapped || w->state != DESK_WIN_STATE_NORMAL ||
                (w->flags & DESK_WIN_FLAG_RESIZABLE) == 0)
            return DESK_ERR_STATE;
        if ((g_buttons & DESK_BTN_LEFT) == 0 && g_touch_primary_slot < 0)
            return DESK_ERR_STATE;
        g_dragging = false;
        g_drag_win = NULL;
        g_wm_button_down = true;
        g_resizing = true;
        g_resize_win = w;
        g_resize_edges = edges;
        g_resize_start_x = g_ptr_x;
        g_resize_start_y = g_ptr_y;
        g_resize_orig_x = w->x;
        g_resize_orig_y = w->y;
        g_resize_orig_w = w->w;
        g_resize_orig_h = w->h;
        win_raise(w);
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_SURFACE: {
        if (plen < sizeof(desk_req_win_set_surface_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_surface_t* r = (const desk_req_win_set_surface_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        surface_t* ns = find_surface(r->surface_id);
        if (ns == NULL || ns->conn != c)
            return DESK_ERR_NOSUCH;
        if (ns->bound_win > 0 && ns->bound_win != w->id)
            return DESK_ERR_BUSY;
        surface_t* old = find_surface(w->surface_id);
        if (old != NULL && old->bound_win == w->id)
            old->bound_win = -1;
        ns->bound_win = w->id;
        w->surface_id = ns->id;
        /* v0.1 §3.4: the client never dictates window geometry. Keep the
         * expected size unless it is still 0 (unconfigured); the next
         * configure re-states the expected geometry. */
        if (w->w == 0 || w->h == 0) {
            w->w = (int32_t)ns->w;
            w->h = (int32_t)ns->h;
        }
        win_touch(w);
        win_info_changed(w);
        damage_all();
        return DESK_OK;
    }
    case DESK_REQ_WIN_RAISE: {
        if (plen < sizeof(desk_req_win_raise_t))
            return DESK_ERR_INVAL;
        const desk_req_win_raise_t* r = (const desk_req_win_raise_t*)p;
        win_t* w = find_win(r->win_id);
        if (!conn_can_set_win_state(c, w))
            return DESK_ERR_NOSUCH;
        win_raise(w);
        return DESK_OK;
    }
    case DESK_REQ_WIN_REQUEST_FOCUS: {
        if (plen < sizeof(desk_req_win_request_focus_t))
            return DESK_ERR_INVAL;
        const desk_req_win_request_focus_t* r = (const desk_req_win_request_focus_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        if ((w->flags & DESK_WIN_FLAG_NO_FOCUS) == 0 && w->mapped)
            set_focus(w);
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_CURSOR: {
        if (plen < sizeof(desk_req_win_set_cursor_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_cursor_t* r = (const desk_req_win_set_cursor_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        w->cursor_id = r->cursor_id;
        return DESK_OK;
    }

    case DESK_REQ_POINTER_GRAB: {
        if (plen < sizeof(desk_req_pointer_grab_t))
            return DESK_ERR_INVAL;
        const desk_req_pointer_grab_t* r = (const desk_req_pointer_grab_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        if (r->enable) {
            if (!w->mapped) return DESK_ERR_STATE;
            g_grab_win = w;
        } else if (g_grab_win == w) {
            g_grab_win = NULL;
        }
        pointer_update_hover(false, g_ptr_x, g_ptr_y, 0, 0);
        damage_all();
        return DESK_OK;
    }
    case DESK_REQ_POINTER_LOCK: {
        if (plen < sizeof(desk_req_pointer_lock_t))
            return DESK_ERR_INVAL;
        const desk_req_pointer_lock_t* r = (const desk_req_pointer_lock_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        if (r->enable) {
            if (!w->mapped) return DESK_ERR_STATE;
            g_lock_win = w;
            g_ptr_x = i_clamp(g_ptr_x, w->x, i_max(w->x, w->x + w->w - 1));
            g_ptr_y = i_clamp(g_ptr_y, w->y, i_max(w->y, w->y + w->h - 1));
        } else if (g_lock_win == w) {
            g_lock_win = NULL;
        }
        pointer_update_hover(false, g_ptr_x, g_ptr_y, 0, 0);
        damage_all();
        return DESK_OK;
    }
    case DESK_REQ_POINTER_WARP: {
        if (plen < sizeof(desk_req_pointer_warp_t))
            return DESK_ERR_INVAL;
        const desk_req_pointer_warp_t* r = (const desk_req_pointer_warp_t*)p;
        if (g_lock_win != NULL)
            return DESK_ERR_ACCESS;
        int32_t nx = i_clamp(r->x, 0, g_w - 1);
        int32_t ny = i_clamp(r->y, 0, g_h - 1);
        bool moved = (nx != g_ptr_x || ny != g_ptr_y);
        g_ptr_x = nx;
        g_ptr_y = ny;
        pointer_update_hover(moved, nx, ny, 0, 0);
        damage_all();
        return DESK_OK;
    }
    case DESK_REQ_KEY_GRAB: {
        if (!conn_can(c, DESK_CAP_GLOBAL_GRAB))
            return DESK_ERR_NOTSUP;
        if (!conn_is_shell(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_key_grab_t))
            return DESK_ERR_INVAL;
        const desk_req_key_grab_t* r = (const desk_req_key_grab_t*)p;
        uint32_t mods = r->modifiers & (DESK_MOD_SHIFT | DESK_MOD_CTRL | DESK_MOD_ALT | DESK_MOD_META);
        if (r->keycode == 0)
            return DESK_ERR_INVAL;
        if (!r->enable) {
            for (int i = 0; i < DESK_MAX_KEY_GRABS; i++) {
                if (g_key_grabs[i].used && g_key_grabs[i].conn == c &&
                        g_key_grabs[i].keycode == r->keycode &&
                        g_key_grabs[i].modifiers == mods) {
                    g_key_grabs[i].used = false;
                }
            }
            return DESK_OK;
        }
        int free_slot = -1;
        for (int i = 0; i < DESK_MAX_KEY_GRABS; i++) {
            if (g_key_grabs[i].used) {
                if (g_key_grabs[i].keycode == r->keycode &&
                        g_key_grabs[i].modifiers == mods) {
                    if (g_key_grabs[i].conn != c)
                        return DESK_ERR_BUSY;
                    g_key_grabs[i].grab_id = r->grab_id;
                    return DESK_OK;
                }
            } else if (free_slot < 0) {
                free_slot = i;
            }
        }
        if (free_slot < 0)
            return DESK_ERR_LIMIT;
        g_key_grabs[free_slot].used = true;
        g_key_grabs[free_slot].conn = c;
        g_key_grabs[free_slot].keycode = r->keycode;
        g_key_grabs[free_slot].modifiers = mods;
        g_key_grabs[free_slot].grab_id = r->grab_id;
        return DESK_OK;
    }
    case DESK_REQ_GESTURE_GRAB: {
        if (!conn_can(c, DESK_CAP_GLOBAL_GRAB))
            return DESK_ERR_NOTSUP;
        if (!conn_is_shell(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_gesture_grab_t))
            return DESK_ERR_INVAL;
        const desk_req_gesture_grab_t* r = (const desk_req_gesture_grab_t*)p;
        if (r->kind == 0)
            return DESK_ERR_INVAL;
        if (!r->enable) {
            for (int i = 0; i < DESK_MAX_GESTURE_GRABS; i++) {
                if (g_gesture_grabs[i].used && g_gesture_grabs[i].conn == c &&
                        g_gesture_grabs[i].kind == r->kind &&
                        g_gesture_grabs[i].fingers == r->fingers) {
                    g_gesture_grabs[i].used = false;
                }
            }
            return DESK_OK;
        }
        int free_slot = -1;
        for (int i = 0; i < DESK_MAX_GESTURE_GRABS; i++) {
            if (g_gesture_grabs[i].used) {
                if (g_gesture_grabs[i].kind == r->kind &&
                        g_gesture_grabs[i].fingers == r->fingers) {
                    if (g_gesture_grabs[i].conn != c)
                        return DESK_ERR_BUSY;
                    g_gesture_grabs[i].grab_id = r->grab_id;
                    return DESK_OK;
                }
            } else if (free_slot < 0) {
                free_slot = i;
            }
        }
        if (free_slot < 0)
            return DESK_ERR_LIMIT;
        g_gesture_grabs[free_slot].used = true;
        g_gesture_grabs[free_slot].conn = c;
        g_gesture_grabs[free_slot].kind = r->kind;
        g_gesture_grabs[free_slot].fingers = r->fingers;
        g_gesture_grabs[free_slot].grab_id = r->grab_id;
        return DESK_OK;
    }

    case DESK_REQ_CLIPBOARD_SET: {
        if (plen < sizeof(desk_req_clipboard_set_t))
            return DESK_ERR_INVAL;
        const desk_req_clipboard_set_t* r = (const desk_req_clipboard_set_t*)p;
        if (r->mime_len == 0 || r->mime_len >= 64u)
            return DESK_ERR_INVAL;
        if (r->data_len > DESK_MAX_CLIPBOARD)
            return DESK_ERR_TOOBIG;
        uint64_t need = (uint64_t)sizeof(*r) + r->mime_len + r->data_len;
        if (need > plen)
            return DESK_ERR_INVAL;
        const unsigned char* mime_ptr = (const unsigned char*)p + sizeof(*r);
        int target = -1;
        uint32_t oldest = 0xFFFFFFFFu;
        int oldest_idx = 0;
        for (int i = 0; i < MAX_CLIP_SLOTS; i++) {
            if (g_clip_slots[i].valid &&
                    strlen(g_clip_slots[i].mime) == r->mime_len &&
                    memcmp(g_clip_slots[i].mime, mime_ptr, r->mime_len) == 0) {
                target = i;
                break;
            }
            if (!g_clip_slots[i].valid && target < 0) {
                target = i;
            } else if (g_clip_slots[i].valid && g_clip_slots[i].seq < oldest) {
                oldest = g_clip_slots[i].seq;
                oldest_idx = i;
            }
        }
        if (target < 0)
            target = oldest_idx;
        clip_slot_t* slot = &g_clip_slots[target];
        memcpy(slot->mime, mime_ptr, r->mime_len);
        slot->mime[r->mime_len] = 0;
        if (r->data_len > 0)
            memcpy(slot->data, mime_ptr + r->mime_len, r->data_len);
        slot->data[r->data_len] = 0;
        slot->len = r->data_len;
        slot->seq = ++g_clip_seq;
        slot->valid = true;

        desk_evt_clipboard_change_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.mime_len = r->mime_len;
        memcpy(ev.mime, slot->mime, r->mime_len);
        for (int i = 0; i < MAX_CONNS; i++) {
            conn_t* oc = &g_srv.conns[i];
            if (oc->used && oc->hello_ok)
                conn_push_event(oc, DESK_EVT_CLIPBOARD_CHANGE, &ev, sizeof(ev), 0);
        }
        return DESK_OK;
    }
    case DESK_REQ_CLIPBOARD_GET: {
        if (plen < sizeof(desk_req_clipboard_get_t))
            return DESK_ERR_INVAL;
        const desk_req_clipboard_get_t* r = (const desk_req_clipboard_get_t*)p;
        if (r->mime_len == 0 || (uint64_t)sizeof(*r) + r->mime_len > plen)
            return DESK_ERR_INVAL;
        const unsigned char* mime = p + sizeof(*r);
        clip_slot_t* slot = NULL;
        for (int i = 0; i < MAX_CLIP_SLOTS; i++) {
            if (g_clip_slots[i].valid &&
                    strlen(g_clip_slots[i].mime) == r->mime_len &&
                    memcmp(g_clip_slots[i].mime, mime, r->mime_len) == 0) {
                slot = &g_clip_slots[i];
                break;
            }
        }
        if (slot == NULL)
            return DESK_ERR_NOSUCH;
        uint32_t ml = (uint32_t)strlen(slot->mime);
        uint32_t need = (uint32_t)sizeof(desk_rep_clipboard_get_t) + ml + slot->len;
        if (need > rep_cap)
            return DESK_ERR_TOOBIG;
        desk_rep_clipboard_get_t* out = (desk_rep_clipboard_get_t*)rep;
        memset(out, 0, sizeof(*out));
        out->mime_len = ml;
        out->data_len = slot->len;
        memcpy(rep + sizeof(*out), slot->mime, ml);
        if (slot->len > 0)
            memcpy(rep + sizeof(*out) + ml, slot->data, slot->len);
        *rep_len = need;
        *rep_flags = DESK_MSG_FLAG_VARIABLE;
        return DESK_OK;
    }
    case DESK_REQ_DND_START: {
        if (!conn_can(c, DESK_CAP_DRAG_DROP))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_dnd_start_t))
            return DESK_ERR_INVAL;
        const desk_req_dnd_start_t* r = (const desk_req_dnd_start_t*)p;
        if (r->data_len > DESK_MAX_DND_INLINE ||
                (uint64_t)sizeof(*r) + r->data_len > plen)
            return DESK_ERR_TOOBIG;
        win_t* src = find_win(r->win_id);
        if (src == NULL || src->conn != c)
            return DESK_ERR_NOSUCH;
        if (g_dnd_active)
            return DESK_ERR_BUSY;
        g_dnd_active = true;
        g_dnd_src_conn = c;
        g_dnd_src_win_id = src->id;
        g_dnd_actions = r->actions != 0 ? r->actions : DESK_DND_ACTION_COPY;
        g_dnd_flags = r->flags;
        g_dnd_len = r->data_len;
        if (r->data_len > 0)
            memcpy(g_dnd_data, p + sizeof(*r), r->data_len);
        g_dnd_target = pointer_target_at(g_ptr_x, g_ptr_y);
        if (g_dnd_target != NULL)
            dnd_send(g_dnd_target, DESK_EVT_DND_ENTER, false);
        return DESK_OK;
    }
    /* ---- v1.0 IME / virtual keyboard channel ---- */
    case DESK_REQ_TEXT_INPUT_STATE: {
        if (!conn_can(c, DESK_CAP_IME))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_text_input_state_t))
            return DESK_ERR_INVAL;
        const desk_req_text_input_state_t* r = (const desk_req_text_input_state_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        if (r->active && g_focus_win != w)
            return DESK_ERR_STATE;
        g_ime_win_id = r->active ? w->id : (g_ime_win_id == w->id ? 0 : g_ime_win_id);
        conn_t* ime = find_ime_conn();
        if (ime != NULL) {
            desk_evt_text_input_state_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.win_id = w->id;
            ev.active = r->active ? 1u : 0u;
            ev.purpose = r->purpose;
            ev.flags = r->flags;
            ev.cursor_x = w->x + r->cursor_x;
            ev.cursor_y = w->y + r->cursor_y;
            ev.cursor_w = r->cursor_w;
            ev.cursor_h = r->cursor_h;
            conn_push_event(ime, DESK_EVT_TEXT_INPUT_STATE, &ev, sizeof(ev), 0);
        }
        return DESK_OK;
    }
    case DESK_REQ_IME_COMMIT: {
        if (!conn_can(c, DESK_CAP_IME))
            return DESK_ERR_NOTSUP;
        if ((c->conn_flags & DESK_CONN_FLAG_IME) == 0 && !conn_is_shell(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_ime_commit_t))
            return DESK_ERR_INVAL;
        const desk_req_ime_commit_t* r = (const desk_req_ime_commit_t*)p;
        if (r->len > DESK_MAX_TEXT_INPUT)
            return DESK_ERR_TOOBIG;
        win_t* target = r->win_id > 0 ? find_win(r->win_id) : g_focus_win;
        if (target == NULL || !target->used)
            return DESK_ERR_NOSUCH;
        desk_evt_text_input_t te;
        memset(&te, 0, sizeof(te));
        te.win_id = target->id;
        te.len = r->len;
        if (r->len > 0)
            memcpy(te.text, r->text, r->len);
        conn_push_event(target->conn, DESK_EVT_TEXT_INPUT, &te, sizeof(te),
                DESK_EVT_FLAG_SYNTHETIC);
        return DESK_OK;
    }
    case DESK_REQ_IME_PREEDIT: {
        if (!conn_can(c, DESK_CAP_IME_PREEDIT))
            return DESK_ERR_NOTSUP;
        if ((c->conn_flags & DESK_CONN_FLAG_IME) == 0 && !conn_is_shell(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_ime_preedit_t))
            return DESK_ERR_INVAL;
        const desk_req_ime_preedit_t* r = (const desk_req_ime_preedit_t*)p;
        if (r->len > DESK_MAX_IME_PREEDIT)
            return DESK_ERR_TOOBIG;
        win_t* target = r->win_id > 0 ? find_win(r->win_id) : g_focus_win;
        if (target == NULL || !target->used)
            return DESK_ERR_NOSUCH;
        desk_evt_ime_preedit_t pe;
        memset(&pe, 0, sizeof(pe));
        pe.win_id = target->id;
        pe.len = r->len;
        pe.cursor_begin = r->cursor_begin;
        pe.cursor_end = r->cursor_end;
        if (r->len > 0)
            memcpy(pe.text, r->text, r->len);
        conn_push_event(target->conn, DESK_EVT_IME_PREEDIT, &pe, sizeof(pe),
                DESK_EVT_FLAG_SYNTHETIC);
        return DESK_OK;
    }
    case DESK_REQ_NOTIFY:
    case DESK_REQ_MENU_SET:
    default:
        return DESK_ERR_NOTSUP;
    }
}

/* ---- vdevice callbacks ----------------------------------------------------- */

static void reply_send(proto_t* out, uint16_t type, uint32_t seq, int32_t status,
        const void* payload, uint32_t plen, uint16_t flags) {
    uint32_t total = (DESK_MSG_HEADER_SIZE + plen + 7u) & ~7u;
    if (total > DESK_MAX_MSG_SIZE) {
        plen = 0;
        total = DESK_MSG_HEADER_SIZE;
        status = DESK_ERR_TOOBIG;
        flags = 0;
    }
    unsigned char* buf = (unsigned char*)calloc(1, total);
    if (buf == NULL)
        return;
    desk_msg_hdr_init((desk_msg_hdr_t*)buf, type, seq, total);
    desk_msg_hdr_t* h = (desk_msg_hdr_t*)buf;
    h->flags = (uint16_t)(DESK_MSG_FLAG_REPLY | flags);
    h->status = status;
    if (plen > 0 && payload != NULL)
        memcpy(buf + DESK_MSG_HEADER_SIZE, payload, plen);
    PF->add(out, buf, total);
    free(buf);
}

static int main_pid_of(int from_pid) {
    int p = proc_getpid(from_pid);
    return p > 0 ? p : from_pid;
}

static conn_t* conn_alloc(int fd, int from_pid) {
    for (int i = 0; i < MAX_CONNS; i++) {
        conn_t* c = &g_srv.conns[i];
        if (c->used) continue;
        memset(c, 0, sizeof(*c));
        c->used = true;
        c->fd = fd;
        c->main_pid = main_pid_of(from_pid);
        c->uuid = proc_get_uuid(c->main_pid);
        c->ring_shm_id = -1;
        return c;
    }
    return NULL;
}

static conn_t* find_conn(int fd, int from_pid) {
    int mpid = main_pid_of(from_pid);
    for (int i = 0; i < MAX_CONNS; i++) {
        conn_t* c = &g_srv.conns[i];
        if (c->used && c->fd == fd && c->main_pid == mpid)
            return c;
    }
    /* the fd number is only meaningful per process; a client that closed and
     * reopened the device may reuse the same fd - match by pid then */
    for (int i = 0; i < MAX_CONNS; i++) {
        conn_t* c = &g_srv.conns[i];
        if (c->used && c->main_pid == mpid)
            return c;
    }
    return NULL;
}

static void teardown_conn(conn_t* c) {
    bool need_focus = false;
    if (g_ime_conn == c)
        g_ime_conn = NULL;
    if (g_dnd_active && g_dnd_src_conn == c)
        dnd_cancel();
    for (int i = 0; i < DESK_MAX_KEY_GRABS; i++) {
        if (g_key_grabs[i].used && g_key_grabs[i].conn == c)
            g_key_grabs[i].used = false;
    }
    for (int i = 0; i < DESK_MAX_GESTURE_GRABS; i++) {
        if (g_gesture_grabs[i].used && g_gesture_grabs[i].conn == c)
            g_gesture_grabs[i].used = false;
    }
    for (int i = 0; i < MAX_SUBSURFACES; i++) {
        if (g_srv.subsurfaces[i].used && g_srv.subsurfaces[i].conn == c)
            destroy_subsurface(&g_srv.subsurfaces[i]);
    }
    for (int i = 0; i < MAX_WINDOWS; i++) {
        win_t* w = &g_srv.wins[i];
        if (!w->used || w->conn != c) continue;
        int32_t dead_id = w->id;
        surface_t* s = find_surface(w->surface_id);
        if (s != NULL && s->bound_win == w->id)
            s->bound_win = -1;
        ime_notify_inactive(dead_id);
        if (g_dnd_active && g_dnd_target == w)
            g_dnd_target = NULL;
        if (g_focus_win == w) { need_focus = true; w->focused = false; g_focus_win = NULL; }
        w->mapped = false;
        if (g_ptr_win == w) g_ptr_win = NULL;
        if (g_grab_win == w) g_grab_win = NULL;
        if (g_lock_win == w) g_lock_win = NULL;
        if (g_drag_win == w) { g_drag_win = NULL; g_dragging = false; }
        if (g_resize_win == w) { g_resize_win = NULL; g_resizing = false; g_resize_edges = 0; }
        if (g_last_title_win == w) g_last_title_win = NULL;
        for (int t = 0; t < DESK_TOUCH_MAX; t++) {
            if (g_touch_slots[t].target == w)
                g_touch_slots[t].target = NULL;
        }
        for (int j = 0; j < MAX_WINDOWS; j++) {
            if (g_srv.wins[j].used && g_srv.wins[j].parent_id == dead_id) {
                g_srv.wins[j].parent_id = 0;
                g_srv.wins[j].parent_flags = 0;
            }
        }
        for (int j = 0; j < MAX_SUBSURFACES; j++) {
            if (g_srv.subsurfaces[j].used && g_srv.subsurfaces[j].parent_win_id == dead_id)
                destroy_subsurface(&g_srv.subsurfaces[j]);
        }
        win_info_removed(w);
        w->used = false;
    }
    for (int i = 0; i < MAX_SURFACES; i++) {
        surface_t* s = &g_srv.surfaces[i];
        if (!s->used || s->conn != c) continue;
        release_surface_locked(s, false);
    }
    conn_free_ring(c);
    c->used = false;
    c->fd = -1;
    c->hello_ok = false;
    if (need_focus)
        focus_next();
    damage_all();
}

static int desk_open(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        int oflag, void* p) {
    (void)dev; (void)info; (void)oflag; (void)p;
    if (fd < 0) return -1;
    pthread_mutex_lock(&g_lock);
    conn_t* c = conn_alloc(fd, from_pid);
    pthread_mutex_unlock(&g_lock);
    return c != NULL ? 0 : -1;
}

static int desk_close(vdevice_t* dev, int fd, int from_pid, ewokos_addr_t node,
        fsinfo_t* fsinfo, void* p) {
    (void)dev; (void)node; (void)fsinfo; (void)p;
    pthread_mutex_lock(&g_lock);
    conn_t* c = find_conn(fd, from_pid);
    if (c != NULL)
        teardown_conn(c);
    pthread_mutex_unlock(&g_lock);
    return 0;
}

static int desk_fcntl(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        int cmd, proto_t* in, proto_t* out, void* p) {
    (void)dev; (void)info; (void)p;
    int ret = 0;
    pthread_mutex_lock(&g_lock);
    conn_t* c = find_conn(fd, from_pid);
    if (c == NULL)
        c = conn_alloc(fd, from_pid);
    if (c == NULL) {
        pthread_mutex_unlock(&g_lock);
        return -1;
    }

    if (cmd == DESK_CNTL_CALL) {
        int32_t sz = 0;
        void* data = in != NULL ? proto_read(in, &sz) : NULL;
        if (data == NULL || sz < (int32_t)DESK_MSG_HEADER_SIZE) {
            reply_send(out, 0, 0, DESK_ERR_INVAL, NULL, 0, 0);
        } else {
            const desk_msg_hdr_t* hdr = (const desk_msg_hdr_t*)data;
            uint16_t rtype = hdr->type;
            uint32_t rseq = hdr->seq;
            int32_t v = desk_msg_validate(data, (uint32_t)sz);
            if (v != DESK_OK) {
                if (hdr->magic == DESK_MSG_MAGIC)
                    reply_send(out, rtype, rseq, v, NULL, 0, 0);
                else
                    reply_send(out, 0, 0, DESK_ERR_INVAL, NULL, 0, 0);
            } else {
                unsigned char* rep = (unsigned char*)calloc(1, DESK_MAX_MSG_SIZE);
                uint32_t rlen = 0;
                uint16_t rflags = 0;
                int32_t st = handle_request(c, rtype,
                        (const unsigned char*)data + DESK_MSG_HEADER_SIZE,
                        hdr->size - DESK_MSG_HEADER_SIZE,
                        rep, DESK_MAX_MSG_SIZE, &rlen, &rflags);
                if (st == DESK_OK && rflags == 0 && rlen != 0)
                    rflags = 0;
                reply_send(out, rtype, rseq, st,
                        (st == DESK_OK || rlen > 0) ? rep : NULL,
                        (st == DESK_OK || rlen > 0) ? rlen : 0,
                        rflags);
                free(rep);
            }
        }
    } else if (cmd == DESK_CNTL_GET_EVT_RING) {
        if (conn_ensure_ring(c)) {
            desk_evt_ring_info_t ri;
            memset(&ri, 0, sizeof(ri));
            ri.shm_id = c->ring_shm_id;
            ri.ring_size = c->ring_size;
            ri.evt_node = c->evt_node;
            PF->add(out, &ri, sizeof(ri));
        } else {
            ret = -1;
        }
    } else if (cmd == DESK_CNTL_GET_EVT_NODE) {
        if (conn_ensure_ring(c))
            PF->addi(out, (int32_t)c->evt_node);
        else
            ret = -1;
    } else {
        ret = -1;
    }
    pthread_mutex_unlock(&g_lock);
    return ret;
}

/* ---- input threads --------------------------------------------------------- */

static void* mouse_thread(void* arg) {
    (void)arg;
    int fd = -1;
    while (fd < 0) {
        fd = open("/dev/mouse0", O_RDONLY);
        if (fd < 0) usleep(100000);
    }
    for (;;) {
        mouse_evt_t ev;
        int r = mouse_read(fd, &ev);
        if (r == 1) {
            pthread_mutex_lock(&g_lock);
            handle_mouse_event(&ev);
            pthread_mutex_unlock(&g_lock);
        } else {
            usleep(2000);
        }
    }
    return NULL;
}

static void* kbd_thread(void* arg) {
    (void)arg;
    int fd = -1;
    while (fd < 0) {
        fd = open("/dev/keyb0", O_RDONLY);
        if (fd < 0) usleep(100000);
    }
    for (;;) {
        keyb_evt_t evs[KEYB_EVT_MAX];
        int n = keyb_read(fd, evs, KEYB_EVT_MAX);
        if (n > 0) {
            pthread_mutex_lock(&g_lock);
            for (int i = 0; i < n; i++)
                handle_key_event(&evs[i]);
            pthread_mutex_unlock(&g_lock);
        } else {
            usleep(2000);
        }
    }
    return NULL;
}

static void* touch_thread(void* arg) {
    (void)arg;
    int fd = -1;
    while (fd < 0) {
        fd = open("/dev/touch0", O_RDONLY);
        if (fd < 0) usleep(500000);
    }
    pthread_mutex_lock(&g_lock);
    g_has_touch = true;
    pthread_mutex_unlock(&g_lock);
    for (;;) {
        touch_mt_evt_t frame;
        int r = read(fd, &frame, sizeof(frame));
        if (r == (int)sizeof(frame)) {
            pthread_mutex_lock(&g_lock);
            handle_touch_frame(&frame);
            pthread_mutex_unlock(&g_lock);
        } else {
            usleep(4000);
        }
    }
    return NULL;
}

/* ---- compositor loop ------------------------------------------------------- */

static void maybe_reload_theme(uint64_t now_ms) {
    static uint64_t s_last_check_ms = 0;
    static char s_last_name[64] = {0};
    if (now_ms - s_last_check_ms < 250u)
        return;
    s_last_check_ms = now_ms;
    int sz = 0;
    uint8_t* data = vfs_readfile("/tmp/desk-theme.txt", &sz);
    if (data == NULL || sz <= 0) {
        if (data != NULL) free(data);
        return;
    }
    char nm[64];
    int n = (sz < (int)sizeof(nm) - 1) ? sz : (int)sizeof(nm) - 1;
    memcpy(nm, data, (size_t)n);
    nm[n] = 0;
    free(data);
    while (n > 0 && (nm[n - 1] == '\n' || nm[n - 1] == '\r' || nm[n - 1] == ' '))
        nm[--n] = 0;
    if (n == 0 || strcmp(nm, s_last_name) == 0)
        return;
    snprintf(s_last_name, sizeof(s_last_name), "%s", nm);
    pthread_mutex_lock(&g_lock);
    if (dui_theme_load(nm)) {
        theme_apply_tokens();
        damage_all();
    }
    pthread_mutex_unlock(&g_lock);
}

static int desk_step(vdevice_t* dev, void* p) {
    (void)dev; (void)p;
    uint64_t t0 = kernel_tic_ms(0);
    bool need_flush;

    maybe_reload_theme(t0);

    pthread_mutex_lock(&g_lock);
    need_flush = compose_damage();
    /* a commit that damaged nothing on screen still gets its FRAME_DONE */
    if (!need_flush && !g_flush_pending && g_frames_pending) {
        g_frames_pending = false;
        emit_frame_done();
    }
    pthread_mutex_unlock(&g_lock);

    if (need_flush || g_flush_pending) {
        if (g_flush_all)
            display_set_dirty(&g_display, NULL, 0);
        else
            display_set_dirty(&g_display, g_flush_rects, g_flush_n);
        int r = display_flush(&g_display, false);
        if (r == 1) {
            g_flush_pending = true;
        } else {
            g_flush_pending = false;
            pthread_mutex_lock(&g_lock);
            g_flush_all = false;
            g_flush_n = 0;
            g_frames_pending = false;
            emit_frame_done();
            pthread_mutex_unlock(&g_lock);
        }
    }

    uint64_t dt = kernel_tic_ms(0) - t0;
    uint64_t target_ms = (need_flush || g_flush_pending) ? FRAME_MS_ACTIVE : FRAME_MS_IDLE;
    if (dt < target_ms)
        usleep((uint32_t)(target_ms - dt) * 1000u);
    return 0;
}

/* ---- shape configuration --------------------------------------------------- */

static int json_int_after(const char* s, const char* key, int def) {
    const char* p = strstr(s, key);
    if (p == NULL) return def;
    p += strlen(key);
    p = strchr(p, ':');
    if (p == NULL) return def;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p == '-' || (*p >= '0' && *p <= '9'))
        return atoi(p);
    return def;
}

static void load_shape_config(void) {
    memset(&g_shape, 0, sizeof(g_shape));
    g_shape.type = DESK_SHAPE_RECT;
    g_shape.center_x = -1;
    g_shape.center_y = -1;
    g_shape.radius = -1;
    for (int i = 0; i < 4; i++) {
        g_shape.corner[i] = -1;
        g_shape.safe_inset[i] = -1;
    }

    int sz = 0;
    uint8_t* data = vfs_readfile("/etc/desk.json", &sz);
    if (data != NULL && sz > 0) {
        char* txt = (char*)malloc((size_t)sz + 1);
        if (txt != NULL) {
            memcpy(txt, data, (size_t)sz);
            txt[sz] = 0;
            const char* sp = strstr(txt, "\"shape\"");
            if (sp != NULL) {
                sp = strchr(sp, ':');
                if (sp != NULL) {
                    sp = strchr(sp, '"');
                    if (sp != NULL) {
                        sp++;
                        if (strncmp(sp, "rounded", 7) == 0)
                            g_shape.type = DESK_SHAPE_ROUNDED_RECT;
                        else if (strncmp(sp, "round", 5) == 0)
                            g_shape.type = DESK_SHAPE_ROUND;
                    }
                }
            }
            int radius = json_int_after(txt, "\"radius\"", -1);
            if (g_shape.type == DESK_SHAPE_ROUND) {
                g_shape.radius = radius;
            } else if (g_shape.type == DESK_SHAPE_ROUNDED_RECT) {
                for (int i = 0; i < 4; i++) g_shape.corner[i] = radius;
            }
            g_shape.center_x = json_int_after(txt, "\"center_x\"", -1);
            g_shape.center_y = json_int_after(txt, "\"center_y\"", -1);
            free(txt);
        }
        free(data);
    }
    g_shape_nonrect = (g_shape.type != DESK_SHAPE_RECT);
    desk_shape_safe_rect(&g_shape, g_w, g_h, &g_safe);
    shape_spans_init();
    set_clip(0, 0, g_w, g_h);
}

/* ---- mounted hook / main --------------------------------------------------- */

static int desk_mounted(vdevice_t* dev, ewokos_addr_t node, void* p) {
    (void)dev; (void)node; (void)p;
    pthread_t t;
    if (pthread_create(&t, NULL, mouse_thread, NULL) == 0)
        pthread_detach(t);
    if (pthread_create(&t, NULL, kbd_thread, NULL) == 0)
        pthread_detach(t);
    if (pthread_create(&t, NULL, touch_thread, NULL) == 0)
        pthread_detach(t);
    klog("deskd: mounted %s\n", DESK_DEV_PATH);
    return 0;
}

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    klog("deskd: starting (Desk Protocol v1.1: Subsurface + Swapchain + G2D/GPU)\n");
    pthread_mutex_init(&g_lock, NULL);

    /* Probe hardware /dev/g2d engine if mounted (Raspi5 V3D / virt g2dd).
     * Note: libg2dclient's has_g2d() returns 0 when /dev/g2d is available, -1 otherwise. */
    g_g2d_available = (has_g2d() == 0);
    if (g_g2d_available) {
        uint32_t ver = 0, clk = 0;
        if (g2d_get_version(&ver) == G2D_OK) {
            g_gpu_version = ver;
            g_pgl_3d_available = (ver > 0);
        }
        if (g2d_get_clock(&clk) == G2D_OK)
            g_gpu_clock_hz = clk;
    }
    klog("deskd: g2d=%d gpu_ver=%u clock_hz=%u pgl3d=%d\n",
            g_g2d_available ? 1 : 0, g_gpu_version, g_gpu_clock_hz,
            g_pgl_3d_available ? 1 : 0);

    bool opened = false;
    display_t disp;
    memset(&disp, 0, sizeof(disp));
    for (int attempt = 0; attempt < 100; attempt++) {
        if (displayman_open("/dev/displayman", 0, &disp) == 0) {
            graph_t* g = display_fetch_graph(&disp);
            if (g != NULL) {
                g_display = disp;
                g_disp_graph = g;
                opened = true;
                break;
            }
            display_close(&disp);
        }
        usleep(100000);
    }
    if (!opened) {
        klog("deskd: failed to open display via /dev/displayman\n");
        return -1;
    }

    g_w = g_disp_graph->w;
    g_h = g_disp_graph->h;
    gfx_init(&g_fb, g_disp_graph->buffer, (uint32_t)g_w, (uint32_t)g_h,
            (uint32_t)g_w * 4u);
    theme_load();
    load_shape_config();
    if (dui_font_init())
        klog("deskd: font title=%s ui=%s\n",
                dui_font_name(dui_font_role(DUI_FONT_ROLE_TITLE)),
                dui_font_name(dui_font_role(DUI_FONT_ROLE_UI)));
    else
        klog("deskd: fontd unavailable, using bitmap fallback\n");

    g_ptr_x = g_w / 2;
    g_ptr_y = g_h / 2;
    g_srv.next_surface_id = 0;
    g_srv.next_win_id = 0;
    g_srv.next_z = 0;
    g_srv.next_notify = 0;

    klog("deskd: display %dx%d shape=%d safe=%d,%d %dx%d\n",
            g_w, g_h, (int)g_shape.type,
            g_safe.x, g_safe.y, g_safe.w, g_safe.h);

    vdevice_t dev;
    memset(&dev, 0, sizeof(dev));
    strcpy(dev.desc, "desk");
    dev.open = desk_open;
    dev.close = desk_close;
    dev.fcntl = desk_fcntl;
    dev.mounted = desk_mounted;
    dev.loop_step = desk_step;

    int r = device_run(&dev, DESK_DEV_PATH,
            FS_TYPE_CHAR | FS_TYPE_ANNOUNIMOUS, 0666, true);
    pthread_mutex_destroy(&g_lock);
    return r;
}
