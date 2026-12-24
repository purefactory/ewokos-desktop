/* deskd.c — Global state, vdevice glue, main compositor loop, dev.cmd, and startup. */
#include "desk_internal.h"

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
desk_theme_t g_th;
uint32_t g_scale = 2000;

/* Compute default logical HiDPI scale (milli-units: 2000 = 2.0x, 1500 = 1.5x,
 * 1000 = 1.0x) from physical display geometry so every display lands in a
 * consistent logical desktop workspace (~1067..1440 pt wide). */
uint32_t default_scale_for_mode(int32_t w, int32_t h) {
    return desk_default_scale_for_mode(w, h);
}

void apply_display_filter_tokens(const dui_app_theme_t* app_th) {
    if (app_th == NULL)
        return;
    g_th.display_color_mode = app_th->display_color_mode;
    uint32_t dtint = app_th->display_color_tint;
    uint32_t dshad = app_th->display_color_shadow;
    g_th.display_tint_r   = (uint8_t)((dtint >> 16) & 0xFFu);
    g_th.display_tint_g   = (uint8_t)((dtint >> 8)  & 0xFFu);
    g_th.display_tint_b   = (uint8_t)( dtint        & 0xFFu);
    g_th.display_shadow_r = (uint8_t)((dshad >> 16) & 0xFFu);
    g_th.display_shadow_g = (uint8_t)((dshad >> 8)  & 0xFFu);
    g_th.display_shadow_b = (uint8_t)( dshad        & 0xFFu);
}

void theme_apply_tokens(void) {
    const char* name = dui_theme_name();
    if (name != NULL && name[0] != 0)
        klog("theme: loaded %s (scale=%u.%02ux)\n", name, g_scale / 1000u, (g_scale % 1000u) / 10u);
    else
        klog("theme: defaults (scale=%u.%02ux)\n", g_scale / 1000u, (g_scale % 1000u) / 10u);

    g_th.title_h  = scale_tok_px(dui_theme_px(T_TOK_TITLE_H));
    g_th.win_border = dui_theme_px(T_TOK_WIN_BORDER);
    g_th.win_radius = scale_tok_px(dui_theme_px(T_TOK_WIN_RADIUS));
    if (g_th.title_h < 22) g_th.title_h = 22;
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
    g_th.shadow_blur = scale_tok_px(dui_theme_px(T_TOK_WIN_SHADOW_BLUR));
    g_th.shadow_dy = scale_tok_px(dui_theme_px(T_TOK_WIN_SHADOW_DY));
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
    g_th.tl_d = scale_tok_px(dui_theme_px(T_TOK_TRAFFIC_D));
    if (g_th.tl_d < 10) g_th.tl_d = 10;
    g_th.tl_pitch = scale_tok_px(dui_theme_px(T_TOK_TRAFFIC_PITCH));
    if (g_th.tl_pitch < g_th.tl_d + 4) g_th.tl_pitch = g_th.tl_d + 4;
    g_th.tl_pad = scale_tok_px(dui_theme_px(T_TOK_TRAFFIC_PAD));
    g_th.tl_hit = scale_tok_px(dui_theme_px(T_TOK_TRAFFIC_HIT));
    if (g_th.tl_hit < g_th.tl_d + 4) g_th.tl_hit = g_th.tl_d + 4;
    g_th.tl_hover_pct = dui_theme_px(T_TOK_TRAFFIC_HOVER_PCT);
    g_th.tl_glyph_alpha_disabled = dui_theme_px(T_TOK_TRAFFIC_GLYPH_DISABLED_ALPHA);
    const char* mono_s = dui_theme_str(T_TOK_TRAFFIC_MONO, "false");
    g_th.tl_mono = (mono_s != NULL && (strcmp(mono_s, "true") == 0 || strcmp(mono_s, "1") == 0)) ||
                   (((g_th.tl_close >> 8) & 0xFFu) > ((g_th.tl_close >> 16) & 0xFFu) + 40u);

    /* v2 parameterized window chrome layout & button style */
    const char* side_s = dui_theme_str(T_TOK_WIN_BTN_SIDE, "left");
    g_th.btn_side = (side_s != NULL && strcmp(side_s, "right") == 0) ? 1u : 0u;
    const char* style_s = dui_theme_str(T_TOK_WIN_BTN_STYLE, "traffic-light");
    if (style_s != NULL && strcmp(style_s, "caption") == 0)
        g_th.btn_style = 1u;
    else if (style_s != NULL && strcmp(style_s, "pill") == 0)
        g_th.btn_style = 2u;
    else
        g_th.btn_style = 0u;
    const char* align_s = dui_theme_str(T_TOK_WIN_TITLE_ALIGN, "center");
    g_th.title_align = (align_s != NULL && strcmp(align_s, "left") == 0) ? 1u : 0u;

    /* Parse comma-separated button order; always guarantee HIT_CLOSE is present. */
    g_th.btn_order[0] = (g_th.btn_side == 1u) ? HIT_MINIMIZE : HIT_CLOSE;
    g_th.btn_order[1] = (g_th.btn_side == 1u) ? HIT_MAXIMIZE : HIT_MINIMIZE;
    g_th.btn_order[2] = (g_th.btn_side == 1u) ? HIT_CLOSE    : HIT_MAXIMIZE;
    const char* ord_s = dui_theme_str(T_TOK_WIN_BTN_ORDER, "");
    if (ord_s != NULL && ord_s[0] != 0) {
        int parsed[3] = { 0, 0, 0 };
        int np = 0;
        bool has_close = false, has_min = false, has_max = false;
        const char* q = ord_s;
        while (*q != 0 && np < 3) {
            while (*q == ' ' || *q == ',') q++;
            if (strncmp(q, "close", 5) == 0 && !has_close) {
                parsed[np++] = HIT_CLOSE; has_close = true; q += 5;
            } else if (strncmp(q, "minimize", 8) == 0 && !has_min) {
                parsed[np++] = HIT_MINIMIZE; has_min = true; q += 8;
            } else if (strncmp(q, "maximize", 8) == 0 && !has_max) {
                parsed[np++] = HIT_MAXIMIZE; has_max = true; q += 8;
            } else {
                while (*q != 0 && *q != ',') q++;
            }
        }
        if (np == 3 && has_close && has_min && has_max) {
            g_th.btn_order[0] = parsed[0];
            g_th.btn_order[1] = parsed[1];
            g_th.btn_order[2] = parsed[2];
        }
    }
    int32_t bw_raw = dui_theme_px(T_TOK_WIN_BTN_W);
    int32_t bh_raw = dui_theme_px(T_TOK_WIN_BTN_H);
    g_th.btn_w = (bw_raw > 0) ? scale_tok_px(bw_raw) : g_th.tl_hit;
    g_th.btn_h = (bh_raw > 0) ? scale_tok_px(bh_raw) : g_th.title_h;
    if (g_th.btn_style == 1u) {
        if (g_th.btn_w < scale_tok_px(48)) g_th.btn_w = scale_tok_px(48);
        if (g_th.btn_h > g_th.title_h) g_th.btn_h = g_th.title_h;
        if (g_th.btn_h < scale_tok_px(32)) g_th.btn_h = g_th.title_h;
    } else if (g_th.btn_style == 2u) {
        if (g_th.btn_w < scale_tok_px(32)) g_th.btn_w = scale_tok_px(32);
        if (g_th.btn_h < scale_tok_px(28)) g_th.btn_h = scale_tok_px(28);
        if (g_th.btn_h > g_th.title_h - 4) g_th.btn_h = g_th.title_h - 4;
    }
    g_th.btn_fg = dui_theme_color(T_TOK_WIN_BTN_FG);
    g_th.btn_fg_inactive = dui_theme_color(T_TOK_WIN_BTN_FG_INACTIVE);
    g_th.btn_hover_bg = dui_theme_color(T_TOK_WIN_BTN_HOVER_BG);
    g_th.btn_pressed_bg = dui_theme_color(T_TOK_WIN_BTN_PRESSED_BG);
    g_th.btn_close_hover_bg = dui_theme_color(T_TOK_WIN_BTN_CLOSE_HOVER_BG);
    g_th.btn_close_hover_fg = dui_theme_color(T_TOK_WIN_BTN_CLOSE_HOVER_FG);

    g_th.title_font_px = scale_tok_px(dui_theme_px(T_TOK_TEXT_TITLE_PX));
    if (g_th.title_font_px < DUI_FONT_MIN_PX) g_th.title_font_px = DUI_FONT_MIN_PX;
    const char* tf = dui_theme_str(T_TOK_FONT_UI, "title");
    snprintf(g_th.title_font, sizeof(g_th.title_font), "%s", tf != NULL ? tf : "title");
    int32_t mb_raw = dui_theme_px("--shell-menubar-height");
    g_th.menubar_h = (mb_raw > 0) ? scale_tok_px(mb_raw * 2) : scale_tok_px(T_MENUBAR_H * 2);
    if (g_th.menubar_h < 20) g_th.menubar_h = 20;

    dui_app_theme_t app_th;
    dui_theme_resolve_app_current(&app_th);
    apply_display_filter_tokens(&app_th);
}

static void theme_load(void) {
    dui_theme_load_default();
    theme_apply_tokens();
}

server_t g_srv;

/* v1.1 hardware /dev/g2d capability probe cached at startup. */
bool     g_g2d_available = false;
bool     g_g2d_blit_supported = true;
uint32_t g_gpu_version = 0;
uint32_t g_gpu_clock_hz = 0;
bool     g_pgl_3d_available = false;
uint32_t g_g2d_blits = 0;
uint32_t g_cpu_blits = 0;

/* v1.2 display power, global cursor visibility, theme generation, uptime. */
uint32_t g_power_state = DESK_POWER_ON;
bool     g_power_blank_pending = false;
bool     g_cursor_visible = true;
uint32_t g_theme_generation = 1;
volatile bool g_theme_reload_requested = false;
uint32_t g_color_scheme = DESK_COLOR_SCHEME_DARK;
uint32_t g_accent_argb = 0xFF0A84FFu;
char     g_theme_name[DESK_MAX_THEME_NAME] = "macos-dark";
bool     g_theme_rpc_active = false;
static uint64_t g_start_ms = 0;
static uint64_t g_last_present_us = 0;

/* v1.3 shell-configured WM policy & dynamic safe-area / keyboard insets. */
desk_wm_policy_t g_wm_policy = { DESK_WM_POLICY_DESKTOP, 0u, {0, 0, 0, 0} };
desk_evt_insets_changed_t g_insets = { 0, 0, 0, 0, 0, 0, 0, 0 };
desk_gesture_rec_t g_gesture_rec;
int32_t g_phys_w = 0, g_phys_h = 0;

pthread_mutex_t g_lock;
pthread_mutex_t g_fb_lock;
pthread_cond_t  g_wake_cond;
uint64_t        g_last_activity_us = 0;

/* display / framebuffer */
display_t g_display;
graph_t* g_disp_graph;
static uint32_t* g_cpu_fb = NULL;
static size_t    g_cpu_fb_cap = 0;
gfx_t g_fb;
int32_t g_w, g_h;
uint32_t g_wp_gen = 1;

desk_perf_t g_perf;
size_t g_bigbuf_bytes = 0;

/* libdisplay pairs the scan-out canvas `g` with a second full-screen SHM
 * `cache_g` (22 MiB at 2752x2064) and copies between them on every flush
 * through /dev/g2d, whose attach cache then maps both as well. That indirection
 * hides half-drawn frames from a panel that reads `g` on its own. fbdisplayd
 * never does: it copies `g` to its own DMA buffer inside the flush call, and
 * deskd always waits for that call before composing again. Compose straight into
 * `g` there. Real GPUs (g_gpu_version > 0) keep the libdisplay default. */
void display_drop_shadow_buffer(void) {
    if (g_gpu_version != 0 || g_display.g == NULL || g_display.cache_g == NULL)
        return;
    graph_free(g_display.cache_g);
    g_display.cache_g = NULL;
    g_disp_graph = g_display.g;
}


void init_fb_buffers(void) {
    /* On QEMU virt software ramfb (g_gpu_version == 0) with 0° rotation,
     * g_disp_graph is fbdisplayd's own write-back cached canvas (see
     * display_drop_shadow_buffer). Composing directly into it needs no shadow
     * framebuffer and no sync_cpu_fb_to_disp(). Keep
     * g_cpu_fb for real hardware GPUs (SHM_NOCACHE) or software rotation. */
    bool need_rot_buf = (g_rotation != DESK_ROTATE_0);
    if (!need_rot_buf && g_gpu_version == 0 && g_disp_graph != NULL && g_disp_graph->buffer != NULL) {
        if (g_cpu_fb != NULL) {
            desk_big_free(g_cpu_fb, g_cpu_fb_cap * sizeof(uint32_t));
            g_cpu_fb = NULL;
            g_cpu_fb_cap = 0;
        }
        gfx_init(&g_fb, g_disp_graph->buffer, (uint32_t)g_w, (uint32_t)g_h, (uint32_t)g_w * 4u);
        desk_fx_wp_invalidate();
        return;
    }

    size_t npix = (size_t)g_w * (size_t)g_h;
    if (npix > g_cpu_fb_cap) {
        desk_big_free(g_cpu_fb, g_cpu_fb_cap * sizeof(uint32_t));
        g_cpu_fb = (uint32_t*)desk_big_alloc(npix * sizeof(uint32_t));
        g_cpu_fb_cap = (g_cpu_fb != NULL) ? npix : 0;
    }
    uint32_t* target = (g_cpu_fb != NULL) ? g_cpu_fb : g_disp_graph->buffer;
    gfx_init(&g_fb, target, (uint32_t)g_w, (uint32_t)g_h, (uint32_t)g_w * 4u);
    desk_fx_wp_invalidate();
}

void sync_cpu_fb_to_disp(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    if (g_cpu_fb == NULL || g_disp_graph == NULL || g_disp_graph->buffer == NULL)
        return;
    if (g_cpu_fb == g_disp_graph->buffer)
        return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > g_w) x1 = g_w;
    if (y1 > g_h) y1 = g_h;
    if (x0 >= x1 || y0 >= y1)
        return;
    uint32_t* dst_base = g_disp_graph->buffer;
    int32_t pw = g_disp_graph->w;
    int32_t ph = g_disp_graph->h;
    if (g_rotation == DESK_ROTATE_0) {
        if (x0 == 0 && x1 == g_w) {
            size_t off = (size_t)y0 * (size_t)g_w;
            size_t bytes = (size_t)(y1 - y0) * (size_t)g_w * 4u;
            desk_simd_memcpy(dst_base + off, g_cpu_fb + off, bytes);
        } else {
            size_t row_bytes = (size_t)(x1 - x0) * 4u;
            for (int32_t y = y0; y < y1; y++) {
                size_t off = (size_t)y * (size_t)g_w + (size_t)x0;
                desk_simd_memcpy(dst_base + off, g_cpu_fb + off, row_bytes);
            }
        }
    } else if (g_rotation == DESK_ROTATE_180) {
        for (int32_t y = y0; y < y1; y++) {
            const uint32_t* srow = g_cpu_fb + (size_t)y * (size_t)g_w;
            uint32_t* drow = dst_base + (size_t)(ph - 1 - y) * (size_t)pw;
            for (int32_t x = x0; x < x1; x++)
                drow[pw - 1 - x] = srow[x];
        }
    } else if (g_rotation == DESK_ROTATE_90) {
        for (int32_t y = y0; y < y1; y++) {
            const uint32_t* srow = g_cpu_fb + (size_t)y * (size_t)g_w;
            int32_t dx = pw - 1 - y;
            if (dx < 0 || dx >= pw) continue;
            for (int32_t x = x0; x < x1; x++) {
                if (x >= 0 && x < ph)
                    dst_base[(size_t)x * (size_t)pw + (size_t)dx] = srow[x];
            }
        }
    } else if (g_rotation == DESK_ROTATE_270) {
        for (int32_t y = y0; y < y1; y++) {
            const uint32_t* srow = g_cpu_fb + (size_t)y * (size_t)g_w;
            int32_t dx = y;
            if (dx < 0 || dx >= pw) continue;
            for (int32_t x = x0; x < x1; x++) {
                int32_t dy = ph - 1 - x;
                if (dy >= 0 && dy < ph)
                    dst_base[(size_t)dy * (size_t)pw + (size_t)dx] = srow[x];
            }
        }
    }
}
desk_rotation_t g_rotation = DESK_ROTATE_0;
/* g_scale is declared above theme_apply_tokens() */
bool g_has_touch = false;
bool g_has_hw_keyboard = false;
bool g_hw_keyboard_active = false;
desk_shape_t g_shape;
bool g_shape_nonrect;
desk_rect_t g_safe;
bool g_flush_pending = false;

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
        procinfo_t pinfo;
        if (proc_info(c->main_pid, &pinfo) == 0)
            c->uid = pinfo.uid;
        else
            c->uid = 65534;
        c->uuid = proc_get_uuid(c->main_pid);
        c->ring_shm_id = -1;
        c->cap_shm_id = -1;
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
    if (g_ime_conn == c) {
        g_ime_conn = NULL;
        g_ime_active = false;
        g_ime_purpose = DESK_INPUT_PURPOSE_TEXT;
    }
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
    bool removed_panel = false;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        win_t* w = &g_srv.wins[i];
        if (!w->used || w->conn != c) continue;
        if (w->type == DESK_WIN_TYPE_PANEL && w->mapped)
            removed_panel = true;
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
        if (g_drag_win == w) { drag_flush_damage(); g_drag_win = NULL; g_dragging = false; g_drag_drawn_valid = false; g_drag_dirty = false; }
        if (g_resize_win == w) { g_resize_win = NULL; g_resizing = false; g_resize_edges = 0; }
        if (g_last_title_win == w) g_last_title_win = NULL;
        if (g_tl_press_win == w) { g_tl_press_win = NULL; g_tl_press_part = 0; }
        if (g_widget_hover_win == w) { g_widget_hover_win = NULL; g_widget_close_hover = false; }
        if (g_widget_close_win == w) { g_widget_close_win = NULL; }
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
    if (c->cap_shm_px != NULL || c->cap_shm_id > 0) {
        shm_free(c->cap_shm_id, c->cap_shm_px);
        c->cap_shm_px = NULL;
        c->cap_shm_id = -1;
        c->cap_shm_bytes = 0;
    }
    conn_free_ring(c);
    c->used = false;
    c->fd = -1;
    c->hello_ok = false;
    if (removed_panel)
        refit_windows_to_work_area(false);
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

/* ---- compositor loop ------------------------------------------------------- */

static uint32_t fnv1a_32(const uint8_t* data, int sz) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < sz; i++) {
        h ^= (uint32_t)data[i];
        h *= 16777619u;
    }
    return h;
}

static void maybe_reload_theme(uint64_t now_ms) {
    static uint64_t s_last_check_ms = 0;
    static char s_last_name[64] = {0};
    static uint32_t s_last_settings_hash = 0;
    static bool s_boot_polled = false;
    bool forced = g_theme_reload_requested;
    /* Once DESK_REQ_SET_THEME RPC is active, Settings & Shell broadcast all
     * theme/wallpaper/glass updates directly via Desk Protocol RPC, so avoid
     * periodic VFS file polling completely unless explicitly forced. Before
     * the first RPC, fall back to a low-frequency 2 s check on ramfs only. */
    if (!forced && g_theme_rpc_active)
        return;
    if (!forced && s_boot_polled && now_ms - s_last_check_ms < 2000u)
        return;
    g_theme_reload_requested = false;
    s_last_check_ms = now_ms;

    char nm[64] = {0};
    bool theme_changed = false;
    if (forced || !g_theme_rpc_active) {
        int sz = 0;
        uint8_t* data = vfs_readfile("/tmp/desk-theme.txt", &sz);
        if (data != NULL && sz > 0) {
            int n = (sz < (int)sizeof(nm) - 1) ? sz : (int)sizeof(nm) - 1;
            memcpy(nm, data, (size_t)n);
            nm[n] = 0;
            while (n > 0 && (nm[n - 1] == '\n' || nm[n - 1] == '\r' || nm[n - 1] == ' '))
                nm[--n] = 0;
            if (n > 0 && strcmp(nm, s_last_name) != 0)
                theme_changed = true;
        }
        if (data != NULL) free(data);
    }

    bool settings_changed = false;
    int ssz = 0;
    uint8_t* sdata = vfs_readfile("/tmp/desk-settings.json", &ssz);
    if (!s_boot_polled && (sdata == NULL || ssz <= 0)) {
        if (sdata != NULL) free(sdata);
        ssz = 0;
        sdata = vfs_readfile("/etc/desk/settings.json", &ssz);
    }
    if (sdata != NULL && ssz > 0) {
        uint32_t h = fnv1a_32(sdata, ssz);
        if (s_boot_polled && h != s_last_settings_hash)
            settings_changed = true;
        s_last_settings_hash = h;
    }
    s_boot_polled = true;
    if (sdata != NULL) free(sdata);

    if (!theme_changed && !settings_changed)
        return;

    pthread_mutex_lock(&g_lock);
    bool applied = false;
    if (theme_changed && nm[0] != 0) {
        snprintf(s_last_name, sizeof(s_last_name), "%s", nm);
        applied = dui_theme_load(nm);
        if (applied)
            theme_apply_tokens();
    } else if (settings_changed) {
        applied = true;
    }
    if (applied) {
        dui_app_theme_t app_th;
        dui_theme_resolve_app_current(&app_th);
        apply_display_filter_tokens(&app_th);
        g_theme_generation++;
        g_color_scheme = app_th.is_light ? DESK_COLOR_SCHEME_LIGHT : DESK_COLOR_SCHEME_DARK;
        g_accent_argb = app_th.color_accent;
        damage_all();
        broadcast_theme_changed();
    }
    pthread_mutex_unlock(&g_lock);
}

/* Reclaim idle compositor caches (off the hot 120 FPS path, runs once/sec):
 * - per-connection CAPTURE_FRAME SHM idle > 2s (up to 22.7 MiB each)
 * - g_halo_save scratch idle > 2s
 * - private frame snapshots of covered single-buffered windows
 * - desk_fx blur caches when no mapped window uses backdrop blur */
static void reclaim_idle_caches_locked(uint64_t now_us) {
    static uint64_t s_last_reclaim_us = 0;
    if (now_us - s_last_reclaim_us < 1000000ull)
        return;
    s_last_reclaim_us = now_us;

    for (int i = 0; i < MAX_CONNS; i++) {
        conn_t* c = &g_srv.conns[i];
        if (!c->used || c->cap_shm_px == NULL) continue;
        if (now_us >= c->cap_shm_last_us &&
                (now_us - c->cap_shm_last_us) >= 2000000ull) {
            shm_free(c->cap_shm_id, c->cap_shm_px);
            c->cap_shm_px = NULL;
            c->cap_shm_id = -1;
            c->cap_shm_bytes = 0;
            c->cap_shm_last_us = 0;
        }
    }

    for (int i = 0; i < MAX_WINDOWS; i++) {
        const win_t* w = &g_srv.wins[i];
        if (!win_is_covered(w))
            continue;
        surface_t* s = find_surface(w->surface_id);
        if (s != NULL && s->snap != NULL)
            surface_drop_snapshot(s);
    }

    if (g_halo_save != NULL && now_us >= g_halo_save_last_us &&
            (now_us - g_halo_save_last_us) >= 2000000ull) {
        free_halo_save();
    }

    /* Release ~2.8 MiB live-blur scratch buffers after 2 s without a live blur
     * even while wallpaper-only glass windows (Dock / AssistiveButton) stay mapped. */
    if (now_us >= g_live_blur_last_us &&
            (now_us - g_live_blur_last_us) >= 2000000ull) {
        desk_fx_release_scratch();
    }

    bool any_backdrop = false;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        const win_t* w = &g_srv.wins[i];
        if (w->used && w->mapped && w->backdrop_style != DESK_BACKDROP_NONE) {
            any_backdrop = true;
            break;
        }
    }
    if (!any_backdrop) {
        desk_fx_release_caches();
        free_halo_save();
    }
}

static int desk_step(vdevice_t* dev, void* p) {
    (void)dev; (void)p;
    uint64_t t0_us = perf_now_us();
    uint64_t t0 = t0_us / 1000ull;
    bool need_flush = false;
    bool anim_running = false;

    maybe_reload_theme(t0);

    pthread_mutex_lock(&g_lock);
    reclaim_idle_caches_locked(t0_us);
    if (g_power_state == DESK_POWER_OFF) {
        if (g_power_blank_pending) {
            g_power_blank_pending = false;
            set_clip(0, 0, g_w, g_h);
            fill_clipped(0, 0, g_w, g_h, GFX_ARGB(255, 0, 0, 0));
            g_flush_all = true;
            g_flush_n = 0;
            need_flush = true;
        }
        pthread_mutex_unlock(&g_lock);
        if (need_flush) {
            sync_cpu_fb_to_disp(0, 0, g_w, g_h);
            display_set_dirty(&g_display, NULL, 0);
            display_flush(&g_display, true);
            g_flush_all = false;
        }
        usleep(100000);
        return 0;
    }

    if (display_busy(&g_display)) {
        pthread_mutex_unlock(&g_lock);
        usleep(2000);
        return 0;
    }

    /* Tick long-press recognition on active touch points and flush queued
     * overflow events back into client rings as space opens up. */
    {
        desk_gesture_out_t gouts[2];
        uint32_t ng = desk_gesture_rec_tick(&g_gesture_rec, t0, g_scale, gouts, 2);
        for (uint32_t g = 0; g < ng; g++) {
            win_t* fb = (g_touch_primary_slot >= 0 && g_touch_primary_slot < DESK_TOUCH_MAX)
                    ? g_touch_slots[g_touch_primary_slot].target : NULL;
            emit_gesture_phased(gouts[g].kind, gouts[g].phase,
                    gouts[g].x, gouts[g].y, gouts[g].dx, gouts[g].dy,
                    gouts[g].scale, gouts[g].rotation, gouts[g].fingers, fb);
        }
        flush_all_event_rings_locked();
        static uint64_t s_last_lifecycle_ms = 0;
        if (t0 - s_last_lifecycle_ms >= 50u) {
            s_last_lifecycle_ms = t0;
            update_window_lifecycles(DESK_LIFECYCLE_REASON_FOCUS);
        }
    }

    for (int i = 0; i < MAX_WINDOWS; i++) {
        win_t* w = &g_srv.wins[i];
        bool was_genie = desk_anim_is_genie(&w->anim);
        if (!w->used || (!w->mapped && !was_genie) || !w->anim.active) continue;
        desk_rect_t pre;
        win_extent(w, &pre);
        if (desk_anim_tick(&w->anim, t0)) {
            damage_rect(pre.x, pre.y, pre.w, pre.h);
            if (w->mapped || desk_anim_is_genie(&w->anim))
                damage_win(w);
        }
        if (w->anim.active) {
            anim_running = true;
        } else {
            win_free_title_snap(w);
        }
    }

    /* Frame pacing: coalesce multiple rapid client commits within FRAME_PACE_US
     * (~125 Hz cap) so dual media/animation windows don't compose at 250+ FPS. */
    bool has_damage = g_damage_all || g_damage_n > 0 || g_drag_dirty;
    uint64_t since_present = (t0_us >= g_last_present_us) ? (t0_us - g_last_present_us) : FRAME_PACE_US;
    if (has_damage && !g_dragging && !g_resizing && since_present < FRAME_PACE_US) {
        uint64_t wait_us = FRAME_PACE_US - since_present;
        struct timeval tv;
        gettimeofday(&tv, NULL);
        uint64_t abs_us = (uint64_t)tv.tv_sec * 1000000ull + (uint64_t)tv.tv_usec + wait_us;
        struct timespec ts;
        ts.tv_sec  = (time_t)(abs_us / 1000000ull);
        ts.tv_nsec = (long)((abs_us % 1000000ull) * 1000ull);
        pthread_cond_timedwait(&g_wake_cond, &g_lock, &ts);
        t0_us = perf_now_us();
    }

    /* Fast idle exit: skip g_fb_lock & compose_damage() completely when there
     * is no pending screen damage or display flush. */
    has_damage = g_damage_all || g_damage_n > 0 || g_drag_dirty;
    if (!has_damage && !g_flush_pending) {
        if (g_frames_pending) {
            g_frames_pending = false;
            emit_frame_done();
        }
        uint64_t now_us = perf_now_us();
        uint64_t dt_us = now_us - t0_us;
        bool interactive = anim_running || g_dragging || g_resizing ||
                (now_us >= g_last_activity_us && (now_us - g_last_activity_us) < 150000ull);
        uint64_t target_us = interactive ? FRAME_US_ACTIVE : FRAME_US_IDLE;
        if (dt_us < target_us) {
            uint64_t wait_us = target_us - dt_us;
            struct timeval tv;
            gettimeofday(&tv, NULL);
            uint64_t abs_us = (uint64_t)tv.tv_sec * 1000000ull + (uint64_t)tv.tv_usec + wait_us;
            struct timespec ts;
            ts.tv_sec  = (time_t)(abs_us / 1000000ull);
            ts.tv_nsec = (long)((abs_us % 1000000ull) * 1000ull);
            pthread_cond_timedwait(&g_wake_cond, &g_lock, &ts);
        }
        pthread_mutex_unlock(&g_lock);
        return 0;
    }

    /* Acquire g_fb_lock outside g_lock around compose_damage() + display_flush()
     * so display mode switches / captures never race the framebuffer while
     * compose_damage() releases g_lock for concurrent input & RPC handling. */
    pthread_mutex_unlock(&g_lock);
    pthread_mutex_lock(&g_fb_lock);
    pthread_mutex_lock(&g_lock);
    need_flush = compose_damage();
    if (need_flush)
        g_last_present_us = perf_now_us();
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
        /* Synchronous off-lock flush: g_lock is released so input threads keep
         * coalescing drag motion, while waiting for fbdisplayd guarantees we
         * never overwrite display->g or race ctrl->dirty_num mid-copy. */
        uint64_t ft0 = perf_now_us();
        int r = display_flush(&g_display, true);
        uint64_t fdt = perf_now_us() - ft0;
        if (r == 1) {
            g_flush_pending = true;
        } else {
            g_flush_pending = false;
            pthread_mutex_lock(&g_lock);
            g_perf.flush_us += fdt;
            g_flush_all = false;
            g_flush_n = 0;
            g_frames_pending = false;
            emit_frame_done();
            pthread_mutex_unlock(&g_lock);
        }
    }
    pthread_mutex_unlock(&g_fb_lock);

    uint64_t now_us = perf_now_us();
    uint64_t dt_us = now_us - t0_us;
    pthread_mutex_lock(&g_lock);
    bool pending = g_damage_all || g_damage_n > 0 || g_drag_dirty || g_frames_pending;
    bool interactive = need_flush || g_flush_pending || anim_running ||
            g_dragging || g_resizing ||
            (now_us >= g_last_activity_us && (now_us - g_last_activity_us) < 150000ull);
    uint64_t target_us = interactive ? FRAME_US_ACTIVE : FRAME_US_IDLE;
    if (!pending && dt_us < target_us) {
        uint64_t wait_us = target_us - dt_us;
        struct timeval tv;
        gettimeofday(&tv, NULL);
        uint64_t abs_us = (uint64_t)tv.tv_sec * 1000000ull + (uint64_t)tv.tv_usec + wait_us;
        struct timespec ts;
        ts.tv_sec  = (time_t)(abs_us / 1000000ull);
        ts.tv_nsec = (long)((abs_us % 1000000ull) * 1000ull);
        pthread_cond_timedwait(&g_wake_cond, &g_lock, &ts);
    }
    pthread_mutex_unlock(&g_lock);
    return 0;
}

/* ---- dev.cmd runtime control & diagnostics --------------------------------- */

/* EwokOS libgloss heap census (no public header). */
extern void ewok_heap_stat(uint32_t* blocks, uint32_t* free_blocks,
        uint32_t* used_bytes, uint32_t* free_bytes,
        uint32_t* free_list_len, uint32_t* free_list_max);

static char* desk_dev_cmd(vdevice_t* dev, int from_pid, int argc, char** argv, void* p) {
    (void)dev; (void)from_pid; (void)p;
    char* out = (char*)calloc(1, 4096);
    if (out == NULL) return NULL;
    size_t cap = 4096, len = 0;

    const char* sub = (argc >= 1 && argv != NULL && argv[0] != NULL) ? argv[0] : "help";
    pthread_mutex_lock(&g_lock);
    if (strcmp(sub, "sleep") == 0) {
        set_display_power(DESK_POWER_OFF, 0);
        snprintf(out, cap, "deskd: display power -> OFF\n");
    } else if (strcmp(sub, "wake") == 0) {
        set_display_power(DESK_POWER_ON, 0);
        snprintf(out, cap, "deskd: display power -> ON\n");
    } else if (strcmp(sub, "cursor") == 0 && argc >= 2) {
        bool vis = (strcmp(argv[1], "off") != 0 && strcmp(argv[1], "0") != 0);
        g_cursor_visible = vis;
        damage_cursor(g_ptr_x, g_ptr_y);
        snprintf(out, cap, "deskd: cursor -> %s\n", vis ? "on" : "off");
    } else if (strcmp(sub, "stat") == 0) {
        int n_conns = 0, n_wins = 0, n_mapped = 0, n_surfs = 0, n_sub = 0;
        for (int i = 0; i < MAX_CONNS; i++) if (g_srv.conns[i].used) n_conns++;
        for (int i = 0; i < MAX_WINDOWS; i++) {
            if (g_srv.wins[i].used) { n_wins++; if (g_srv.wins[i].mapped) n_mapped++; }
        }
        for (int i = 0; i < MAX_SURFACES; i++) if (g_srv.surfaces[i].used) n_surfs++;
        for (int i = 0; i < MAX_SUBSURFACES; i++) if (g_srv.subsurfaces[i].used) n_sub++;
        uint64_t up_s = (kernel_tic_ms(0) - g_start_ms) / 1000u;
        const char* pstr = (g_power_state == DESK_POWER_OFF) ? "OFF"
                         : (g_power_state == DESK_POWER_DIM) ? "DIM" : "ON";
        uint64_t ring_coal = 0, ring_drop = 0, ring_resync = 0;
        for (int i = 0; i < MAX_CONNS; i++) {
            if (!g_srv.conns[i].used) continue;
            ring_coal   += g_srv.conns[i].ring_writer.coalesced;
            ring_drop   += g_srv.conns[i].ring_writer.dropped_motion +
                           g_srv.conns[i].ring_writer.dropped_other;
            ring_resync += g_srv.conns[i].ring_writer.resyncs;
        }
        snprintf(out, cap,
                "deskd v1.3  display=%dx%d (phys=%dx%d rot=%u scale=%u)  power=%s  uptime=%lus\n"
                "conns=%d/%d  wins=%d (mapped=%d)/%d  surfs=%d/%d  subsurfs=%d/%d  policy=%u\n"
                "g2d=%s (gpu_ver=%u blits=%u cpu_blits=%u)  theme_gen=%u  scheme=%s\n"
                "ring: coalesced=%lu dropped=%lu resyncs=%lu\n",
                g_w, g_h, g_phys_w, g_phys_h, g_rotation, g_scale, pstr, (unsigned long)up_s,
                n_conns, MAX_CONNS, n_wins, n_mapped, MAX_WINDOWS,
                n_surfs, MAX_SURFACES, n_sub, MAX_SUBSURFACES, g_wm_policy.mode,
                (g_g2d_available && g_g2d_blit_supported) ? "on" : "off",
                g_gpu_version, g_g2d_blits, g_cpu_blits,
                g_theme_generation,
                g_color_scheme == DESK_COLOR_SCHEME_DARK ? "dark" : "light",
                (unsigned long)ring_coal, (unsigned long)ring_drop, (unsigned long)ring_resync);
    } else if (strcmp(sub, "list") == 0) {
        len += (size_t)snprintf(out + len, cap - len,
                "ID   PID   TYPE STATE MAP FOC  GEOM               TITLE\n");
        for (int i = 0; i < MAX_WINDOWS && len + 128 < cap; i++) {
            win_t* w = &g_srv.wins[i];
            if (!w->used) continue;
            len += (size_t)snprintf(out + len, cap - len,
                    "%-4d %-5d %-4u %-5u %-3d %-4d %d,%d %dx%d  %s\n",
                    w->id, w->conn ? w->conn->main_pid : -1,
                    w->type, w->state, w->mapped ? 1 : 0, w->focused ? 1 : 0,
                    w->x, w->y, w->w, w->h, w->title);
        }
    } else if (strcmp(sub, "bufs") == 0) {
        len += (size_t)snprintf(out + len, cap - len,
                "display_fb: %dx%d shm_id=%d g2d_blits=%u cpu_blits=%u\n",
                g_w, g_h, g_disp_graph ? g_disp_graph->shm_id : -1,
                g_g2d_blits, g_cpu_blits);
        for (int i = 0; i < MAX_SURFACES && len + 128 < cap; i++) {
            surface_t* s = &g_srv.surfaces[i];
            if (!s->used) continue;
            len += (size_t)snprintf(out + len, cap - len,
                    "  surf %-4d pid=%-5d %ux%u fmt=%u shm=%d back=%d snap=%d win=%d\n",
                    s->id, s->conn ? s->conn->main_pid : -1,
                    s->w, s->h, s->format, s->shm_id, s->back_shm_id,
                    s->snap_shm_id, s->bound_win);
        }
    } else if (strcmp(sub, "mem") == 0) {
        /* Break vs. live bytes: a large gap means freed buffers are pinned
         * below the sbrk break by a small live block. */
        uint32_t blocks = 0, free_blocks = 0, used_b = 0, free_b = 0;
        uint32_t list_len = 0, list_max = 0;
        ewok_heap_stat(&blocks, &free_blocks, &used_b, &free_b, &list_len, &list_max);
        snprintf(out, cap,
                "heap: used_kb=%u free_kb=%u blocks=%u free_blocks=%u\n"
                "scratch: mapped_kb=%u\n",
                used_b / 1024u, free_b / 1024u, blocks, free_blocks,
                (uint32_t)(g_bigbuf_bytes / 1024u));
    } else if (strcmp(sub, "perf") == 0) {
        if (argc >= 2 && strcmp(argv[1], "reset") == 0) {
            memset(&g_perf, 0, sizeof(g_perf));
            snprintf(out, cap, "deskd: perf counters reset\n");
        } else {
            uint64_t f = g_perf.frames > 0u ? g_perf.frames : 1u;
            snprintf(out, cap,
                    "frames=%lu  cpu_fb=%s\n"
                    "avg_compose_ms=%.2f  max_compose_ms=%.2f  avg_flush_ms=%.2f\n"
                    "avg_backdrop_ms=%.2f  avg_shadow_ms=%.2f\n"
                    "wp_blur_hits=%lu  live_blur_hits=%lu\n",
                    (unsigned long)g_perf.frames,
                    (g_cpu_fb != NULL && g_fb.px == g_cpu_fb) ? "cpu_shadow"
                    : (g_gpu_version == 0 ? "direct_cached" : "shm_nocache"),
                    (double)g_perf.compose_us / (1000.0 * (double)f),
                    (double)g_perf.max_frame_us / 1000.0,
                    (double)g_perf.flush_us / (1000.0 * (double)f),
                    (double)g_perf.backdrop_us / (1000.0 * (double)f),
                    (double)g_perf.shadow_us / (1000.0 * (double)f),
                    (unsigned long)g_perf.wp_blur_hits,
                    (unsigned long)g_perf.live_blur_hits);
        }
    } else {
        snprintf(out, cap,
                "deskd commands: help | stat | list | bufs | mem | perf [reset] | sleep | wake | cursor <on|off>\n");
    }
    pthread_mutex_unlock(&g_lock);
    return out;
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
    g_start_ms = kernel_tic_ms(0);
    klog("deskd: starting (Desk Protocol v1.2: Power/Backdrop/Regions/Transform/Capture/G2D)\n");
    pthread_mutex_init(&g_lock, NULL);
    pthread_mutex_init(&g_fb_lock, NULL);
    pthread_cond_init(&g_wake_cond, NULL);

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
        /* Only offload blits to /dev/g2d over IPC when backed by a real
         * hardware 2D accelerator (gpu_version > 0); QEMU virt software g2dd
         * is slower than local 4-core ARM64 NEON compositing. */
        if (g_gpu_version == 0)
            g_g2d_blit_supported = false;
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

    display_drop_shadow_buffer();
    g_phys_w = g_disp_graph->w;
    g_phys_h = g_disp_graph->h;
    g_w = g_phys_w;
    g_h = g_phys_h;
    g_scale = default_scale_for_mode(g_w, g_h);
    desk_gesture_rec_init(&g_gesture_rec);
    desk_wm_policy_default(&g_wm_policy);
    memset(&g_insets, 0, sizeof(g_insets));
    desk_mt_init();
    init_fb_buffers();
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
    dev.cmd = desk_dev_cmd;
    dev.mounted = desk_mounted;
    dev.loop_step = desk_step;

    int r = device_run(&dev, DESK_DEV_PATH,
            FS_TYPE_CHAR | FS_TYPE_ANNOUNIMOUS, 0666, true);
    pthread_cond_destroy(&g_wake_cond);
    pthread_mutex_destroy(&g_fb_lock);
    pthread_mutex_destroy(&g_lock);
    return r;
}
