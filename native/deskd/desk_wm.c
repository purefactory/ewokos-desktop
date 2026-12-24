/* desk_wm.c — Window manager state, stacking, occlusion, hit-testing, and event rings. */
#include "desk_internal.h"

/* ---- damage ------------------------------------------------------------------
 * What changed since the last compose, in display pixels: a few rects,
 * merged when they touch, collapsing into their bounding box past
 * DAMAGE_MAX. Only they are recomposed and flushed. Rare changes (focus,
 * stacking, state, a window coming or going) damage everything. */
desk_rect_t g_damage[DAMAGE_MAX];
int g_damage_n;
bool g_damage_all = true;
bool g_damage_non_hud = true;
/* Composed, not yet flushed: a busy display retries them. */
grect_t g_flush_rects[DAMAGE_MAX];
uint32_t g_flush_n;
bool g_flush_all;
/* A commit waits for its FRAME_DONE even when it damaged nothing visible. */
bool g_frames_pending;

/* Rolling 1-second frame timestamp ring for live desktop FPS reporting.
 * Sized to 512 (> 4s at 125 Hz) so queries count exact frames presented
 * in the last 1,000,000 us without disturbing g_perf counters. */
#define DESK_FPS_RING_SIZE 512u
static uint64_t g_fps_ts[DESK_FPS_RING_SIZE];
static uint32_t g_fps_head = 0u;
static uint32_t g_fps_count = 0u;

void desk_fps_record_frame(uint64_t now_us) {
    g_fps_ts[g_fps_head & (DESK_FPS_RING_SIZE - 1u)] = now_us;
    g_fps_head++;
    if (g_fps_count < DESK_FPS_RING_SIZE)
        g_fps_count++;
}

uint32_t desk_fps_current(void) {
    uint64_t now = perf_now_us();
    uint32_t n = g_fps_count;
    uint32_t fps = 0u;
    for (uint32_t i = 0u; i < n; i++) {
        uint32_t idx = (g_fps_head - 1u - i) & (DESK_FPS_RING_SIZE - 1u);
        uint64_t ts = g_fps_ts[idx];
        if (now >= ts && (now - ts) <= 1000000ull)
            fps++;
        else if (now > ts)
            break;
    }
    return fps;
}

void damage_all(void) {
    g_damage_all = true;
    g_damage_non_hud = true;
    wake_compositor_locked();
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

static void damage_rect_impl(int32_t x, int32_t y, int32_t w, int32_t h, bool non_hud) {
    if (non_hud)
        g_damage_non_hud = true;
    if (g_damage_all) {
        wake_compositor_locked();
        return;
    }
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
        wake_compositor_locked();
        return;
    }
    if (g_damage_n < DAMAGE_MAX) {
        g_damage[g_damage_n++] = r;
        wake_compositor_locked();
        return;
    }
    for (int i = 1; i < g_damage_n; i++) rect_union(&g_damage[0], &g_damage[i]);
    rect_union(&g_damage[0], &r);
    g_damage_n = 1;
    wake_compositor_locked();
}

void damage_rect(int32_t x, int32_t y, int32_t w, int32_t h) {
    damage_rect_impl(x, y, w, h, true);
}

void damage_rect_hud(int32_t x, int32_t y, int32_t w, int32_t h) {
    damage_rect_impl(x, y, w, h, false);
}

/* pointer / keyboard state */
int32_t g_ptr_x, g_ptr_y;
uint32_t g_buttons;
uint32_t g_mods;
win_t* g_ptr_win;
win_t* g_grab_win;
win_t* g_lock_win;
win_t* g_focus_win;
bool g_dragging;
win_t* g_drag_win;
int32_t g_drag_dx, g_drag_dy;
bool g_drag_dirty;
bool g_drag_drawn_valid;
desk_rect_t g_drag_drawn_rect;
uint64_t g_last_title_click_ms;
int32_t g_last_title_click_x, g_last_title_click_y;
win_t* g_last_title_win;
/* macOS traffic-light press-and-release tracking (darken on press, act on release) */
win_t* g_tl_press_win;
int g_tl_press_part;
/* Desktop widget floating mini-bar hover & circular close press tracking */
win_t* g_widget_hover_win;
bool   g_widget_close_hover;
win_t* g_widget_close_win;
/* drag started from a maximized titlebar: restore on the first motion */
bool g_drag_from_max;
int32_t g_drag_max_offx, g_drag_max_offy, g_drag_max_outer_w;

/* v1.0 CSD & decorated-border interactive resize state */
bool g_resizing;
win_t* g_resize_win;
uint32_t g_resize_edges;
int32_t g_resize_start_x, g_resize_start_y;
int32_t g_resize_orig_x, g_resize_orig_y, g_resize_orig_w, g_resize_orig_h;
uint64_t g_last_resize_cfg_ms;

key_grab_t g_key_grabs[DESK_MAX_KEY_GRABS];
gesture_grab_t g_gesture_grabs[DESK_MAX_GESTURE_GRABS];

/* v1.0 / v1.3 IME / virtual keyboard routing */
conn_t* g_ime_conn;
int32_t g_ime_win_id;
bool g_ime_active;
uint32_t g_ime_purpose;
desk_evt_text_input_state_t g_ime_last_ev;

/* v1.0 drag-and-drop (DND) state */
bool g_dnd_active;
conn_t* g_dnd_src_conn;
int32_t g_dnd_src_win_id;
win_t* g_dnd_target;
uint32_t g_dnd_actions;
uint32_t g_dnd_flags;
uint32_t g_dnd_len;
char g_dnd_data[DESK_MAX_DND_INLINE];

touch_slot_t g_touch_slots[DESK_TOUCH_MAX];
int32_t g_touch_primary_slot = -1;

clip_slot_t g_clip_slots[MAX_CLIP_SLOTS];
uint32_t g_clip_seq;

/* ---- small helpers --------------------------------------------------------- */

void copy_field(char* dst, size_t cap, const char* src) {
    size_t n = 0;
    while (src != NULL && n + 1 < cap && src[n] != 0) {
        dst[n] = src[n];
        n++;
    }
    dst[n] = 0;
}

bool is_decorated(const win_t* w) {
    return (w->flags & DESK_WIN_FLAG_DECORATED) != 0 &&
           w->state != DESK_WIN_STATE_FULLSCREEN &&
           (w->type == DESK_WIN_TYPE_NORMAL || w->type == DESK_WIN_TYPE_DIALOG);
}

uint32_t win_layer(const win_t* w) {
    return desk_win_layer_of(w->type);
}

void win_outer_rect(const win_t* w, desk_rect_t* r) {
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

win_t* find_win(int32_t id) {
    if (id <= 0) return NULL;
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (g_srv.wins[i].used && g_srv.wins[i].id == id)
            return &g_srv.wins[i];
    return NULL;
}

surface_t* find_surface(int32_t id) {
    if (id <= 0) return NULL;
    for (int i = 0; i < MAX_SURFACES; i++)
        if (g_srv.surfaces[i].used && g_srv.surfaces[i].id == id)
            return &g_srv.surfaces[i];
    return NULL;
}

win_t* win_for_surface(int32_t surface_id) {
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (g_srv.wins[i].used && g_srv.wins[i].surface_id == surface_id)
            return &g_srv.wins[i];
    return NULL;
}

subsurface_t* find_subsurface(int32_t id) {
    if (id <= 0) return NULL;
    for (int i = 0; i < MAX_SUBSURFACES; i++)
        if (g_srv.subsurfaces[i].used && g_srv.subsurfaces[i].id == id)
            return &g_srv.subsurfaces[i];
    return NULL;
}

subsurface_t* subsurface_for_surface(int32_t surface_id) {
    if (surface_id <= 0) return NULL;
    for (int i = 0; i < MAX_SUBSURFACES; i++)
        if (g_srv.subsurfaces[i].used && g_srv.subsurfaces[i].surface_id == surface_id)
            return &g_srv.subsurfaces[i];
    return NULL;
}

uint32_t count_active_subsurfaces(void) {
    uint32_t n = 0;
    for (int i = 0; i < MAX_SUBSURFACES; i++)
        if (g_srv.subsurfaces[i].used) n++;
    return n;
}

int count_wins(conn_t* c) {
    int n = 0;
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (g_srv.wins[i].used && g_srv.wins[i].conn == c) n++;
    return n;
}

int count_surfaces(conn_t* c) {
    int n = 0;
    for (int i = 0; i < MAX_SURFACES; i++)
        if (g_srv.surfaces[i].used && g_srv.surfaces[i].conn == c) n++;
    return n;
}

/* ---- shm ------------------------------------------------------------------- */

int32_t shm_alloc(uint32_t size) {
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

void shm_free(int32_t id, void* ptr) {
    if (ptr != NULL && ptr != (void*)-1)
        shmdt(ptr);
    if (id > 0)
        shmctl(id, IPC_RMID, NULL);
}

/* ---- events ---------------------------------------------------------------- */

void conn_push_event(conn_t* c, uint16_t type, const void* payload,
        uint32_t plen, uint16_t flags) {
    if (c == NULL || !c->used || c->ring == NULL)
        return;
    if (desk_ring_writer_push(&c->ring_writer, type, payload, plen, flags)) {
        if (c->evt_node != 0)
            vfs_wakeup(c->evt_node, VFS_EVT_RD);
    }
}

void flush_all_event_rings_locked(void) {
    for (int i = 0; i < MAX_CONNS; i++) {
        conn_t* c = &g_srv.conns[i];
        if (!c->used || c->ring == NULL)
            continue;
        if (desk_ring_writer_overflow_count(&c->ring_writer) > 0u ||
                c->ring_writer.need_resync) {
            if (desk_ring_writer_flush(&c->ring_writer) > 0u && c->evt_node != 0)
                vfs_wakeup(c->evt_node, VFS_EVT_RD);
        }
    }
}

bool conn_ensure_ring(conn_t* c) {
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
    desk_ring_writer_init(&c->ring_writer, hdr);
    c->ring_shm_id = id;
    c->ring_size = bytes;
    c->evt_node = info.node;
    return true;
}

void conn_free_ring(conn_t* c) {
    desk_ring_writer_destroy(&c->ring_writer);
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

void fill_display_desc(desk_display_t* d) {
    memset(d, 0, sizeof(*d));
    d->index = 0;
    d->width = (uint32_t)g_w;
    d->height = (uint32_t)g_h;
    d->rotation = g_rotation;
    d->format = DESK_FORMAT_XRGB8888;
    d->scale = g_scale;
    d->dpi_x = (96u * g_scale) / 1000u;
    d->dpi_y = (96u * g_scale) / 1000u;
    d->refresh_hz = 120;
    d->flags = DESK_DISPLAY_FLAG_PRIMARY | (g_has_touch ? DESK_DISPLAY_FLAG_TOUCH : 0u);
    d->shape = g_shape;
    strncpy(d->name, "ewokos-desk", DESK_DISPLAY_NAME_MAX - 1);
}

void broadcast_display_changed(uint32_t changed_mask) {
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

void fill_configure(const win_t* w, desk_win_configure_t* c) {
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

void win_send_configure(win_t* w) {
    desk_evt_win_configure_t ev;
    fill_configure(w, &ev.conf);
    conn_push_event(w->conn, DESK_EVT_WIN_CONFIGURE, &ev, sizeof(ev), 0);
}

void win_send_simple(win_t* w, uint16_t type, uint32_t value) {
    desk_evt_win_simple_t ev;
    ev.win_id = w->id;
    ev.value = value;
    conn_push_event(w->conn, type, &ev, sizeof(ev), 0);
}

void win_touch(win_t* w) {
    w->epoch++;
    win_send_configure(w);
}

/* ---- v0.2 / v1.0 capabilities & window info -------------------------------- */

bool conn_can(const conn_t* c, uint32_t cap) {
    if (c == NULL || !c->hello_ok)
        return false;
    return (c->caps & cap) != 0;
}

bool conn_can2(const conn_t* c, uint32_t cap2) {
    if (c == NULL || !c->hello_ok)
        return false;
    return (c->caps_hi & cap2) != 0;
}

/* True when `c` is the exact `/bin/nsh --zygote` child whose `(pid, uuid)` Zygote
 * wrote to `path` before it let that child run. */
static bool conn_matches_zygote_id(const conn_t* c, const procinfo_t* info, const char* path) {
    if (strstr(info->cmd, "--zygote") == NULL)
        return false;
    FILE* fp = fopen(path, "r");
    if (fp == NULL)
        return false;
    int32_t pid = 0;
    unsigned uuid = 0u;
    int n = fscanf(fp, "%d %u", &pid, &uuid);
    fclose(fp);
    return n == 2 && desk_perm_is_trusted_zygote_shell(
            c->uid, info->cmd, c->main_pid, info->uuid, pid, (uint32_t)uuid);
}

/* An isolated app gets CAPTURE, and nothing else, when Zygote registered it: a
 * system app under /apps/ whose nsh.json declares the capture capability. */
bool conn_has_capture_grant(const conn_t* c) {
    if (c == NULL || c->uid > 1 || c->main_pid <= 0)
        return false;
    procinfo_t info;
    if (proc_info(c->main_pid, &info) != 0)
        return false;
    char path[64];
    snprintf(path, sizeof(path), "/tmp/nsh.capture.d/%d", (int)c->main_pid);
    return conn_matches_zygote_id(c, &info, path);
}

bool conn_is_privileged(const conn_t* c) {
    if (c == NULL)
        return false;
    if (c->uid == 0)
        return true;
    if (c->uid > 1 || c->main_pid <= 0)
        return false;
    procinfo_t info;
    if (proc_info(c->main_pid, &info) != 0)
        return false;
    if (desk_perm_is_trusted_client(c->uid, info.cmd))
        return true;

    /* COW-forked `/bin/nsh --zygote` shell authentication: only the exact
     * `(pid, uuid)` registered in `/tmp/nsh.shell.pid` by `--zygote` is
     * granted shell privilege; isolated per-app child processes share the same
     * cmdline but never match and remain strictly unprivileged. */
    return conn_matches_zygote_id(c, &info, "/tmp/nsh.shell.pid");
}

void fill_win_info(const win_t* w, desk_win_info_t* info) {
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
bool win_in_list_rule(const win_t* w, bool include_all) {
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

void win_info_changed(win_t* w) {
    if (w == NULL)
        return;
    win_info_diff(w, win_in_list_rule(w, false), win_in_list_rule(w, true));
}

/* Recompute membership from scratch (used when a subscription filter
 * changes): sync info_vis without emitting events; the subscriber receives a
 * SNAPSHOT and re-pulls WIN_LIST. */
void win_info_sync_vis(void) {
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
void win_info_removed(win_t* w) {
    if (w == NULL)
        return;
    win_info_diff(w, false, false);
}

/* A connection is a privileged Shell/WM ONLY if it explicitly negotiated
 * DESK_CONN_FLAG_SHELL at HELLO (uid <= 1). Owning a PANEL never elevates. */
bool conn_is_shell(const conn_t* c) {
    if (c == NULL)
        return false;
    return desk_perm_is_shell(c->hello_ok, c->conn_flags);
}

bool conn_can_capture(const conn_t* c) {
    if (c == NULL)
        return false;
    return desk_perm_can_capture(c->hello_ok, c->conn_flags);
}

bool conn_can_inject(const conn_t* c) {
    if (c == NULL)
        return false;
    return desk_perm_can_inject(c->hello_ok, c->conn_flags);
}

void broadcast_insets_changed(void) {
    for (int i = 0; i < MAX_CONNS; i++) {
        conn_t* c = &g_srv.conns[i];
        if (c->used && c->hello_ok && conn_can2(c, DESK_CAP2_INSETS))
            conn_push_event(c, DESK_EVT_INSETS_CHANGED, &g_insets, sizeof(g_insets), 0);
    }
}

bool win_is_fully_occluded(const win_t* w) {
    if (w == NULL || !w->used || !w->mapped || w->state == DESK_WIN_STATE_MINIMIZED)
        return true;
    if (w->type == DESK_WIN_TYPE_PANEL || w->type == DESK_WIN_TYPE_POPUP ||
            w->type == DESK_WIN_TYPE_NOTIFICATION || w->type == DESK_WIN_TYPE_DESKTOP)
        return false;
    uint32_t wl = win_layer(w);
    int32_t wx0 = w->x, wy0 = w->y, wx1 = w->x + w->w, wy1 = w->y + w->h;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        const win_t* o = &g_srv.wins[i];
        if (o == w || !o->used || !o->mapped || o->state == DESK_WIN_STATE_MINIMIZED)
            continue;
        if (win_is_pending_anim(o))
            continue;
        if (o->backdrop_style != DESK_BACKDROP_NONE)
            continue;
        if (!desk_anim_is_identity(&o->anim))
            continue;
        uint32_t ol = win_layer(o);
        if (ol < wl || (ol == wl && o->z <= w->z))
            continue;
        surface_t* os = find_surface(o->surface_id);
        bool is_opaque = (os != NULL)
            ? ((os->flags & DESK_SURFACE_FLAG_OPAQUE) != 0)
            : o->detached_opaque;
        if (!is_opaque && o->opaque_count == 0u)
            continue;
        if (is_opaque) {
            if (o->x <= wx0 && o->y <= wy0 && o->x + o->w >= wx1 && o->y + o->h >= wy1)
                return true;
        } else {
            for (uint32_t k = 0u; k < o->opaque_count; k++) {
                int32_t ox0 = o->x + o->opaque_rects[k].x;
                int32_t oy0 = o->y + o->opaque_rects[k].y;
                int32_t ox1 = ox0 + o->opaque_rects[k].w;
                int32_t oy1 = oy0 + o->opaque_rects[k].h;
                if (ox0 <= wx0 && oy0 <= wy0 && ox1 >= wx1 && oy1 >= wy1)
                    return true;
            }
        }
    }
    return false;
}

/* True while no pixel of an already shown window can reach the screen: it is
 * minimized, or an opaque window hides it completely. Unlike
 * win_is_fully_occluded(), a window that is not mapped yet does not count. */
bool win_is_covered(const win_t* w) {
    if (w == NULL || !w->used || w->anim.active || win_is_pending_anim(w))
        return false;
    if (w->state == DESK_WIN_STATE_MINIMIZED)
        return true;
    return w->mapped && win_is_fully_occluded(w);
}

void update_window_lifecycles(uint32_t reason) {
    for (int i = 0; i < MAX_WINDOWS; i++) {
        win_t* w = &g_srv.wins[i];
        if (!w->used || w->conn == NULL)
            continue;
        if (w->type != DESK_WIN_TYPE_NORMAL && w->type != DESK_WIN_TYPE_DIALOG &&
                w->type != DESK_WIN_TYPE_WIDGET)
            continue;
        uint32_t next;
        uint32_t r = reason;
        if (g_power_state == DESK_POWER_OFF) {
            next = DESK_LIFECYCLE_BACKGROUND;
            r = DESK_LIFECYCLE_REASON_POWER;
        } else if (!w->mapped || w->state == DESK_WIN_STATE_MINIMIZED) {
            next = DESK_LIFECYCLE_BACKGROUND;
            r = DESK_LIFECYCLE_REASON_MINIMIZE;
        } else if (win_is_fully_occluded(w)) {
            next = DESK_LIFECYCLE_BACKGROUND;
            r = DESK_LIFECYCLE_REASON_OCCLUDED;
        } else if (w->focused) {
            next = DESK_LIFECYCLE_ACTIVE;
        } else {
            next = DESK_LIFECYCLE_INACTIVE;
        }
        if (w->lifecycle != next) {
            w->lifecycle = next;
            if (conn_can2(w->conn, DESK_CAP2_APP_LIFECYCLE)) {
                desk_evt_win_lifecycle_t ev;
                memset(&ev, 0, sizeof(ev));
                ev.win_id = w->id;
                ev.state = next;
                ev.reason = r;
                conn_push_event(w->conn, DESK_EVT_WIN_LIFECYCLE, &ev, sizeof(ev), 0);
            }
        }
    }
}

static void broadcast_display_power(uint32_t state, uint32_t reason) {
    desk_evt_display_power_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.display_index = 0;
    ev.power_state = state;
    ev.reason = reason;
    for (int i = 0; i < MAX_CONNS; i++) {
        conn_t* c = &g_srv.conns[i];
        if (c->used && c->hello_ok && conn_can2(c, DESK_CAP2_DISPLAY_POWER))
            conn_push_event(c, DESK_EVT_DISPLAY_POWER, &ev, sizeof(ev), 0);
    }
}

void set_display_power(uint32_t state, uint32_t reason) {
    if (state > DESK_POWER_OFF)
        return;
    if (g_power_state == state)
        return;
    g_power_state = state;
    if (state == DESK_POWER_OFF) {
        g_power_blank_pending = true;
    } else {
        g_power_blank_pending = false;
        damage_all();
    }
    broadcast_display_power(state, reason);
}

void broadcast_theme_changed(void) {
    desk_evt_theme_changed_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.generation = g_theme_generation;
    ev.color_scheme = g_color_scheme;
    ev.accent_argb = g_accent_argb;
    for (int i = 0; i < MAX_CONNS; i++) {
        conn_t* c = &g_srv.conns[i];
        if (c->used && c->hello_ok && conn_can2(c, DESK_CAP2_THEME_EVENTS))
            conn_push_event(c, DESK_EVT_THEME_CHANGED, &ev, sizeof(ev), 0);
    }
}

conn_t* find_ime_conn(void) {
    if (g_ime_conn != NULL && g_ime_conn->used && g_ime_conn->hello_ok)
        return g_ime_conn;
    for (int i = 0; i < MAX_CONNS; i++) {
        conn_t* c = &g_srv.conns[i];
        if (c->used && c->hello_ok && (c->conn_flags & DESK_CONN_FLAG_SHELL) != 0)
            return c;
    }
    return NULL;
}

uint32_t ime_hw_kbd_flags(void) {
    uint32_t f = 0u;
    if (g_has_hw_keyboard) f |= DESK_TEXT_INPUT_FLAG_HW_KBD_PRESENT;
    if (g_hw_keyboard_active) f |= DESK_TEXT_INPUT_FLAG_HW_KBD_ACTIVE;
    return f;
}

void ime_push_text_input_state(void) {
    conn_t* ime = find_ime_conn();
    if (ime == NULL)
        return;
    desk_evt_text_input_state_t ev = g_ime_last_ev;
    ev.flags = (ev.flags & 0xFFFFu) | ime_hw_kbd_flags();
    if (g_ime_win_id <= 0) {
        ev.win_id = 0;
        ev.active = 0;
    }
    conn_push_event(ime, DESK_EVT_TEXT_INPUT_STATE, &ev, sizeof(ev), 0);
}

void ime_notify_inactive(int32_t win_id) {
    if (g_ime_win_id != win_id || win_id <= 0)
        return;
    g_ime_win_id = 0;
    g_ime_purpose = DESK_INPUT_PURPOSE_TEXT;
    memset(&g_ime_last_ev, 0, sizeof(g_ime_last_ev));
    conn_t* ime = find_ime_conn();
    if (ime == NULL)
        return;
    desk_evt_text_input_state_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.win_id = win_id;
    ev.active = 0;
    ev.flags = ime_hw_kbd_flags();
    conn_push_event(ime, DESK_EVT_TEXT_INPUT_STATE, &ev, sizeof(ev), 0);
}

bool conn_can_set_win_state(const conn_t* c, const win_t* w) {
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

bool win_is_ancestor(int32_t maybe_ancestor_id, int32_t win_id) {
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

uint32_t eff_flags(uint32_t type, uint32_t req) {
    return desk_policy_effective_flags(&g_wm_policy, type, req);
}


void release_lock_grab(win_t* w) {
    if (w == NULL) return;
    if (g_lock_win == w) g_lock_win = NULL;
    if (g_grab_win == w) g_grab_win = NULL;
}

void set_focus(win_t* w) {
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

void focus_next(void) {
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

void win_raise(win_t* w) {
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
void apply_maximized_geom(win_t* w) {
    desk_rect_t wa = work_area();
    int32_t padx = is_decorated(w) ? WIN_BORDER : 0;
    int32_t padtop = is_decorated(w) ? TITLE_H : 0;
    int32_t padbot = is_decorated(w) ? WIN_BORDER : 0;
    w->x = wa.x + padx;
    w->y = wa.y + padtop;
    w->w = i_max(1, wa.w - 2 * padx);
    w->h = i_max(1, wa.h - padtop - padbot);
}

void apply_fullscreen_geom(win_t* w) {
    w->x = 0;
    w->y = 0;
    w->w = g_w;
    w->h = g_h;
}

void win_emit_state(win_t* w) {
    desk_evt_win_state_t sev;
    sev.win_id = w->id;
    sev.state = w->state;
    sev.epoch = w->epoch;
    sev.reserved = 0;
    conn_push_event(w->conn, DESK_EVT_WIN_STATE, &sev, sizeof(sev), 0);
}

/* Core state transition. Idempotent (returns without any event when the
 * requested state is already in effect). Returns DESK_OK / DESK_ERR_INVAL. */

void win_start_genie_restore(win_t* w) {
    if (w == NULL)
        return;
    desk_rect_t g_src, g_dst;
    if (is_decorated(w))
        win_outer_rect(w, &g_src);
    else {
        g_src.x = w->x; g_src.y = w->y; g_src.w = w->w; g_src.h = w->h;
    }
    if (w->has_min_target && w->min_target.w > 0 && w->min_target.h > 0)
        g_dst = w->min_target;
    else if (w->anim.genie_dst.w > 0 && w->anim.genie_dst.h > 0)
        g_dst = w->anim.genie_dst;
    else
        find_dock_genie_target(w, &g_dst);
    w->title_snap_key = 0;
    desk_anim_start_genie(&w->anim, false, &g_src, &g_dst, 420u, kernel_tic_ms(0));
}

int32_t win_change_state(win_t* w, uint32_t req) {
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
        w->mobile_minimized = false;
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
        bool animate = w->mapped &&
                (w->type == DESK_WIN_TYPE_NORMAL || w->type == DESK_WIN_TYPE_DIALOG);
        desk_rect_t g_src, g_dst;
        if (animate) {
            if (desk_anim_is_zoom(&w->anim))
                desk_anim_zoom_rect(&w->anim, &g_src);
            else if (is_decorated(w))
                win_outer_rect(w, &g_src);
            else {
                g_src.x = w->x; g_src.y = w->y; g_src.w = w->w; g_src.h = w->h;
            }
            find_dock_genie_target(w, &g_dst);
            w->title_snap_key = 0;
        }
        w->prev_state = old;
        w->state = DESK_WIN_STATE_MINIMIZED;
        w->mobile_minimized = (g_wm_policy.mode != DESK_WM_POLICY_DESKTOP);
        w->mapped = false;          /* unmapped: no hit test / focus */
        w->pending_open_anim = false;
        w->pending_genie_in = false;
        w->epoch++;
        if (had_focus) {
            w->focused = false;
            release_lock_grab(w);
            ime_notify_inactive(w->id);
            win_send_simple(w, DESK_EVT_WIN_FOCUS_OUT, 0);
            g_focus_win = NULL;
        }
        if (animate) {
            desk_anim_start_genie(&w->anim, true, &g_src, &g_dst, 420u, kernel_tic_ms(0));
        }
        win_emit_state(w);
        win_send_configure(w);
        win_info_changed(w);
        if (had_focus)
            focus_next();
        damage_all();
        return DESK_OK;
    }

    bool animate_zoom = !was_minimized && w->mapped && !win_is_pending_anim(w) &&
            (w->type == DESK_WIN_TYPE_NORMAL || w->type == DESK_WIN_TYPE_DIALOG);
    desk_rect_t zoom_from = { 0, 0, 0, 0 };
    if (animate_zoom) {
        if (desk_anim_is_zoom(&w->anim)) {
            desk_anim_zoom_rect(&w->anim, &zoom_from);
        } else if (is_decorated(w)) {
            win_outer_rect(w, &zoom_from);
        } else {
            zoom_from.x = w->x; zoom_from.y = w->y;
            zoom_from.w = w->w; zoom_from.h = w->h;
        }
    }

    if (ns == DESK_WIN_STATE_MAXIMIZED || ns == DESK_WIN_STATE_FULLSCREEN) {
        if (!w->has_restore) {
            w->rx = w->x; w->ry = w->y; w->rw = w->w; w->rh = w->h;
            w->has_restore = true;
        }
        w->state = ns;
        if (g_wm_policy.mode == DESK_WM_POLICY_DESKTOP)
            w->auto_maximized = false;
        if (ns == DESK_WIN_STATE_MAXIMIZED)
            apply_maximized_geom(w);
        else
            apply_fullscreen_geom(w);
    } else {
        w->state = DESK_WIN_STATE_NORMAL;
        w->auto_maximized = false;
        if (w->has_restore) {
            w->x = w->rx; w->y = w->ry; w->w = w->rw; w->h = w->rh;
            w->has_restore = false;
        }
    }
    if (animate_zoom) {
        desk_rect_t zoom_to;
        if (is_decorated(w)) {
            win_outer_rect(w, &zoom_to);
        } else {
            zoom_to.x = w->x; zoom_to.y = w->y;
            zoom_to.w = w->w; zoom_to.h = w->h;
        }
        if (zoom_from.x != zoom_to.x || zoom_from.y != zoom_to.y ||
                zoom_from.w != zoom_to.w || zoom_from.h != zoom_to.h) {
            desk_anim_start_zoom(&w->anim, &zoom_from, &zoom_to, 260u, kernel_tic_ms(0));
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
    if (was_minimized && (w->type == DESK_WIN_TYPE_NORMAL || w->type == DESK_WIN_TYPE_DIALOG)) {
        const surface_t* rs = find_surface(w->surface_id);
        if (rs != NULL && rs->committed && surface_front_pixels(rs) != NULL) {
            w->pending_open_anim = false;
            w->pending_genie_in = false;
            win_start_genie_restore(w);
        } else {
            /* Surface was reclaimed in background (w->surface_id == -1) or not
             * yet committed: defer the 420 ms Genie timer until the restored
             * pixels commit so the curve never plays invisibly. */
            w->pending_open_anim = false;
            w->pending_genie_in = true;
        }
    }
    if (was_minimized)
        update_window_lifecycles(DESK_LIFECYCLE_REASON_FOCUS);
    damage_all();
    return DESK_OK;
}

/* ---- hit testing ----------------------------------------------------------- */


/* Only decorated windows in NORMAL state with DESK_WIN_FLAG_RESIZABLE can be
 * edge/corner resized (maximized, fullscreen, and fixed-size windows cannot). */
bool can_border_resize(const win_t* w) {
    return w != NULL && is_decorated(w) &&
           w->state == DESK_WIN_STATE_NORMAL &&
           (w->flags & DESK_WIN_FLAG_RESIZABLE) != 0;
}

static uint32_t resize_edges_at(const win_t* w, int32_t x, int32_t y) {
    if (!can_border_resize(w)) return 0;
    desk_rect_t outer;
    win_outer_rect(w, &outer);
    int32_t outer_pad = resize_outer_pad();
    int32_t inner_pad = resize_inner_pad();
    int32_t corner_sz = resize_corner_sz();
    int32_t x0 = outer.x - outer_pad;
    int32_t y0 = outer.y - outer_pad;
    int32_t x1 = outer.x + outer.w + outer_pad;
    int32_t y1 = outer.y + outer.h + outer_pad;
    if (x < x0 || y < y0 || x >= x1 || y >= y1) return 0;

    bool on_left   = x < outer.x + inner_pad;
    bool on_right  = x >= outer.x + outer.w - inner_pad;
    bool on_top    = y < outer.y + inner_pad;
    bool on_bottom = y >= outer.y + outer.h - inner_pad;

    if (!on_left && !on_right && !on_top && !on_bottom) return 0;

    /* Generous corner hit zones when already on an edge. */
    uint32_t edges = 0;
    if (on_left)   edges |= DESK_EDGE_LEFT;
    if (on_right)  edges |= DESK_EDGE_RIGHT;
    if (on_top)    edges |= DESK_EDGE_TOP;
    if (on_bottom) edges |= DESK_EDGE_BOTTOM;

    if (on_left || on_right) {
        if (y < outer.y + corner_sz) edges |= DESK_EDGE_TOP;
        else if (y >= outer.y + outer.h - corner_sz) edges |= DESK_EDGE_BOTTOM;
    }
    if (on_top || on_bottom) {
        if (x < outer.x + corner_sz) edges |= DESK_EDGE_LEFT;
        else if (x >= outer.x + outer.w - corner_sz) edges |= DESK_EDGE_RIGHT;
    }
    return edges;
}

/* Window control buttons (v1 macOS traffic lights + v2 parameterized layout):
 * respects g_th.btn_side (left/right), g_th.btn_order[3], and g_th.btn_style
 * (0=traffic-light, 1=caption, 2=pill). Hit boxes and drawing share this exact
 * geometry so clicks, hover, and pressed states always match pixel-for-pixel. */
const int k_tl_parts[3] = { HIT_CLOSE, HIT_MINIMIZE, HIT_MAXIMIZE };

void button_center(const win_t* w, int part, int32_t* cx, int32_t* cy) {
    int idx = 0;
    for (int i = 0; i < 3; i++) {
        if (g_th.btn_order[i] == part) {
            idx = i;
            break;
        }
    }
    int32_t ox = w->x - WIN_BORDER;
    int32_t ow = w->w + 2 * WIN_BORDER;
    int32_t title_y = w->y - TITLE_H;
    *cy = title_y + g_th.title_h / 2;

    if (g_th.btn_style == 1u) {
        /* Flush rectangular caption buttons (Windows 11 / Fluent style) */
        int32_t bw = g_th.btn_w > 0 ? g_th.btn_w : scale_tok_px(76);
        if (g_th.btn_side == 1u) {
            *cx = ox + ow - (3 - idx) * bw + bw / 2;
        } else {
            *cx = ox + idx * bw + bw / 2;
        }
        return;
    }

    if (g_th.btn_style == 2u) {
        /* Rounded pill buttons with modest inset & spacing */
        int32_t bw = g_th.btn_w > 0 ? g_th.btn_w : scale_tok_px(44);
        int32_t gap = scale_tok_px(8);
        int32_t pad = scale_tok_px(12);
        int32_t pitch = bw + gap;
        if (g_th.btn_side == 1u) {
            *cx = ox + ow - pad - (2 - idx) * pitch - bw / 2;
        } else {
            *cx = ox + pad + idx * pitch + bw / 2;
        }
        return;
    }

    /* Default: macOS circular traffic lights (left or right) */
    if (g_th.btn_side == 1u) {
        *cx = ox + ow - g_th.tl_pad - (2 - idx) * g_th.tl_pitch;
    } else {
        *cx = ox + g_th.tl_pad + idx * g_th.tl_pitch;
    }
}

void button_rect(const win_t* w, int part, desk_rect_t* r) {
    int32_t cx, cy;
    button_center(w, part, &cx, &cy);
    if (g_th.btn_style == 1u) {
        int32_t bw = g_th.btn_w > 0 ? g_th.btn_w : scale_tok_px(76);
        int32_t bh = g_th.btn_h > 0 && g_th.btn_h <= g_th.title_h ? g_th.btn_h : g_th.title_h;
        r->x = cx - bw / 2;
        r->y = (w->y - TITLE_H) + (g_th.title_h - bh) / 2;
        r->w = bw;
        r->h = bh;
    } else if (g_th.btn_style == 2u) {
        int32_t bw = g_th.btn_w > 0 ? g_th.btn_w : scale_tok_px(44);
        int32_t bh = g_th.btn_h > 0 ? g_th.btn_h : scale_tok_px(32);
        r->x = cx - bw / 2;
        r->y = cy - bh / 2;
        r->w = bw;
        r->h = bh;
    } else {
        r->x = cx - g_th.tl_hit / 2;
        r->y = cy - g_th.tl_hit / 2;
        r->w = g_th.tl_hit;
        r->h = g_th.tl_hit;
    }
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

bool win_has_widget_bar(const win_t* w) {
    return w != NULL && w->used && w->mapped &&
           w->type == DESK_WIN_TYPE_WIDGET &&
           (w->flags & (DESK_WIN_FLAG_NO_WIDGET_BAR | DESK_WIN_FLAG_NO_INPUT)) == 0 &&
           w->state != DESK_WIN_STATE_FULLSCREEN;
}

bool widget_bar_visible(const win_t* w) {
    if (!win_has_widget_bar(w))
        return false;
    return w->focused ||
           g_widget_hover_win == w ||
           (g_dragging && g_drag_win == w) ||
           g_widget_close_win == w;
}

void widget_bar_layout_for(const win_t* w, desk_widget_layout_t* out) {
    desk_rect_t wr = { w->x, w->y, w->w, w->h };
    desk_rect_t wa = work_area();
    desk_widget_compute_layout(&wr, &wa, out);
}

void damage_widget_bar(const win_t* w) {
    if (w == NULL || !w->used || w->type != DESK_WIN_TYPE_WIDGET)
        return;
    desk_widget_layout_t lo;
    widget_bar_layout_for(w, &lo);
    damage_rect(lo.damage.x, lo.damage.y, lo.damage.w, lo.damage.h);
}

/* Pixel-accurate hit test for windows: explicit input_region takes precedence;
 * for alpha DESK_WIN_TYPE_WIDGET windows without an explicit input_region,
 * automatically pass through near-transparent pixels (alpha < 16) so irregular
 * shapes work with zero boilerplate. */
static bool win_input_contains(const win_t* w, int32_t x, int32_t y) {
    int32_t lx = x - w->x;
    int32_t ly = y - w->y;
    if (w->has_input_region) {
        for (uint32_t i = 0; i < w->input_count; i++) {
            if (rect_contains(&w->input_rects[i], lx, ly))
                return true;
        }
        return false;
    }
    if (w->type == DESK_WIN_TYPE_WIDGET && w->w > 0 && w->h > 0) {
        if (lx < 0 || ly < 0 || lx >= w->w || ly >= w->h)
            return false;
        const surface_t* s = find_surface(w->surface_id);
        if (s != NULL && (s->flags & DESK_SURFACE_FLAG_OPAQUE) == 0 &&
                s->format != DESK_FORMAT_NV12 && s->w > 0u && s->h > 0u) {
            const uint32_t* px = surface_front_pixels(s);
            if (px != NULL) {
                uint32_t sx = ((uint32_t)lx * s->w) / (uint32_t)w->w;
                uint32_t sy = ((uint32_t)ly * s->h) / (uint32_t)w->h;
                if (sx >= s->w) sx = s->w - 1u;
                if (sy >= s->h) sy = s->h - 1u;
                uint32_t sp = px[sy * (s->stride / 4u) + sx];
                return (sp >> 24) >= 16u;
            }
        }
    }
    return true;
}

static bool win_is_visually_transformed(const win_t* w) {
    return w != NULL && (w->anim.tx != 0 || w->anim.ty != 0 ||
            w->anim.sx != DESK_FIXED_ONE || w->anim.sy != DESK_FIXED_ONE);
}

/* Map a physical screen point (gx, gy) back into window `w`'s logical screen
 * coordinate space when a v1.2 visual transform (e.g. Mission Control tile) is
 * active so clicks & hover hit scaled/translated widgets accurately. */
void win_unmap_point(const win_t* w, int32_t gx, int32_t gy,
        int32_t* out_x, int32_t* out_y) {
    if (!win_is_visually_transformed(w)) {
        *out_x = gx;
        *out_y = gy;
        return;
    }
    desk_rect_t logical = { w->x, w->y, w->w, w->h };
    desk_rect_t vr;
    desk_anim_visual_rect(&w->anim, &logical, &vr);
    int64_t rx = (int64_t)(gx - vr.x) * (int64_t)logical.w;
    int64_t ry = (int64_t)(gy - vr.y) * (int64_t)logical.h;
    *out_x = logical.x + (int32_t)(rx / (vr.w > 0 ? vr.w : 1));
    *out_y = logical.y + (int32_t)(ry / (vr.h > 0 ? vr.h : 1));
}

hit_t hit_at(int32_t x, int32_t y) {
    hit_t res = { NULL, HIT_CONTENT, 0 };
    win_t* cand[MAX_WINDOWS];
    int n = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        win_t* w = &g_srv.wins[i];
        if (!w->used || !w->mapped) continue;
        if (w->anim.opacity == 0u) continue;
        if (find_surface(w->surface_id) == NULL) continue;
        if (win_is_visually_transformed(w)) {
            desk_rect_t logical = { w->x, w->y, w->w, w->h };
            desk_rect_t vr;
            desk_anim_visual_rect(&w->anim, &logical, &vr);
            if (rect_contains(&vr, x, y))
                cand[n++] = w;
            continue;
        }
        desk_rect_t outer;
        win_outer_rect(w, &outer);
        bool in_outer = is_decorated(w) ? rr_contains(&outer, WIN_RADIUS, x, y)
                                        : rect_contains(&outer, x, y);
        bool in_wbar = false;
        if (!in_outer && widget_bar_visible(w)) {
            desk_widget_layout_t wlo;
            widget_bar_layout_for(w, &wlo);
            int wh = desk_widget_hit_bar(&wlo, x, y);
            in_wbar = (wh == DESK_WIDGET_HIT_CLOSE || wh == DESK_WIDGET_HIT_DRAG);
        }
        if (in_outer || in_wbar || resize_edges_at(w, x, y) != 0)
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
        if (win_is_visually_transformed(w)) {
            int32_t lx, ly;
            win_unmap_point(w, x, y, &lx, &ly);
            if (w->has_input_region && !win_input_contains(w, lx, ly))
                continue;
            res.win = w; res.part = HIT_CONTENT; res.edges = 0; return res;
        }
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
        if (widget_bar_visible(w)) {
            desk_widget_layout_t wlo;
            widget_bar_layout_for(w, &wlo);
            int wh = desk_widget_hit_bar(&wlo, x, y);
            if (wh == DESK_WIDGET_HIT_CLOSE) {
                res.win = w; res.part = HIT_WIDGET_CLOSE; res.edges = 0; return res;
            }
            if (wh == DESK_WIDGET_HIT_DRAG) {
                res.win = w; res.part = HIT_WIDGET_BAR; res.edges = 0; return res;
            }
        }
        desk_rect_t content = { w->x, w->y, w->w, w->h };
        if (rect_contains(&content, x, y)) {
            if (!win_input_contains(w, x, y))
                continue;
            res.win = w; res.part = HIT_CONTENT; res.edges = 0; return res;
        }
        if (w->has_input_region && !win_input_contains(w, x, y))
            continue;
        res.win = w; res.part = HIT_TITLE; res.edges = 0; return res;
    }
    return res;
}

win_t* pointer_target_at(int32_t x, int32_t y) {
    hit_t h = hit_at(x, y);
    if (h.win == NULL)
        return NULL;
    if (h.part != 0)
        return NULL;
    if (h.win->flags & DESK_WIN_FLAG_NO_INPUT)
        return NULL;
    return h.win;
}

