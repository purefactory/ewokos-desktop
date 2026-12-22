/* taskmgr — Pure-C macOS-styled EwokOS Task Manager & Performance Monitor.
 *
 * Native Desk Protocol v1.0 client using libdesk + libdui (Sarasa Mono SC).
 * Reads live kernel telemetry via SYS_GET_SYS_INFO, SYS_GET_SYS_STATE,
 * SYS_GET_PROCS_NUM, and SYS_GET_PROCS so users can inspect per-process CPU,
 * Heap, SHM, Path, PID/PPID, Core, and directly compare C native vs NSH
 * runtime memory/CPU consumption alongside OS-wide performance metrics.
 */
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <ewoksys/proc.h>
#include <ewoksys/sys.h>
#include <ewoksys/syscall.h>
#include <procinfo.h>
#include <sysinfo.h>

#include <desk/client.h>
#include "dui/dui_draw.h"
#include "dui/font.h"
#include "dui/theme.h"
#include "gfx.h"

#define INIT_W 1720
#define INIT_H 1080
#define MIN_W  820
#define MIN_H  600

#define HIST_LEN 48
#define MAX_ROWS 512

/* Unified runtime theme palette (resolved from libdui /etc/desk/themes/<name>.json
 * + /tmp/desk-settings.json, live-reloaded on DESK_EVT_THEME_CHANGED). */
static dui_app_theme_t g_th;
static uint32_t g_col_accent_hi = GFX_ARGB(255, 72, 168, 255);
static uint32_t g_col_purple    = GFX_ARGB(255, 191, 90, 242);
static uint32_t g_col_cyan      = GFX_ARGB(255, 100, 210, 255);
static uint32_t g_col_slate     = GFX_ARGB(255, 142, 148, 164);

static uint32_t tint_brighter(uint32_t c, int pct) {
    uint32_t a = (c >> 24) & 0xFFu;
    uint32_t r = (c >> 16) & 0xFFu, g = (c >> 8) & 0xFFu, b = c & 0xFFu;
    r = r + (255u - r) * (uint32_t)pct / 100u;
    g = g + (255u - g) * (uint32_t)pct / 100u;
    b = b + (255u - b) * (uint32_t)pct / 100u;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static uint32_t alpha_of(uint32_t c, uint32_t a) {
    return ((a & 0xFFu) << 24) | (c & 0x00FFFFFFu);
}

#define COL_BG          (g_th.bg_window)
#define COL_TOOLBAR     (g_th.bg_titlebar)
#define COL_CARD        (g_th.bg_card)
#define COL_CARD_ALT    (g_th.bg_field)
#define COL_TABLE_HDR   (g_th.bg_surface)
#define COL_ROW_ZEBRA   (g_th.bg_zebra)
#define COL_ROW_HOVER   (g_th.bg_hover)
#define COL_ROW_SEL     (g_th.bg_active)
#define COL_BORDER      (g_th.border_control)
#define COL_HAIRLINE    (g_th.border_hairline)
#define COL_TRACK       (g_th.bg_control)

#define COL_TEXT        (g_th.text_primary)
#define COL_TEXT_SEC    (g_th.text_secondary)
#define COL_TEXT_MUTED  (g_th.text_muted)

#define COL_BLUE        (g_th.color_accent)
#define COL_BLUE_LIGHT  (g_col_accent_hi)
#define COL_GREEN       (g_th.color_success)
#define COL_ORANGE      (g_th.color_warning)
#define COL_RED         (g_th.color_danger)
#define COL_PURPLE      (g_col_purple)
#define COL_CYAN        (g_col_cyan)
#define COL_SLATE       (g_col_slate)

typedef enum {
    KIND_NSH = 0,
    KIND_CAPP,
    KIND_DRIVER,
    KIND_SYSTEM,
    KIND_COUNT
} proc_kind_t;

typedef enum {
    FILTER_ALL = 0,
    FILTER_NSH,
    FILTER_CAPP,
    FILTER_DRIVER,
    FILTER_SYSTEM,
    FILTER_COUNT
} filter_tab_t;

typedef enum {
    SORT_PID = 0,
    SORT_NAME,
    SORT_KIND,
    SORT_STATE,
    SORT_CPU,
    SORT_HEAP,
    SORT_SHM,
    SORT_TOTAL,
    SORT_CORE,
    SORT_PATH,
    SORT_COUNT
} sort_col_t;

typedef struct {
    int32_t  pid;
    int32_t  ppid;
    int32_t  uid;
    int32_t  state;
    int32_t  wait_for;
    uint32_t core;
    uint32_t priority;
    uint32_t start_sec;
    uint32_t uptime_sec;
    uint32_t run_usec;     /* per-second CPU usec (aggregated with threads) */
    uint32_t cpu_x10;      /* tenths of a percent, e.g. 125 = 12.5% */
    uint32_t threads;      /* child thread count */
    uint64_t heap_bytes;
    uint64_t shm_bytes;
    uint64_t total_bytes;
    proc_kind_t kind;
    bool is_nsh_app;
    uint32_t nsh_inst_id;
    int32_t desk_win_id;
    uint32_t surfaces;
    char name[48];
    char cmd[PROC_INFO_MAX_CMD_LEN];
} row_t;

static inline uint64_t row_key(const row_t* r) {
    return ((uint64_t)(uint32_t)r->pid << 32) | (uint64_t)r->nsh_inst_id;
}

#define MAX_NSH_TRACK 32
typedef struct {
    uint32_t inst_id;
    uint64_t cpu_us;
} nsh_cpu_prev_t;

typedef struct {
    uint32_t count;
    uint64_t heap_bytes;
    uint64_t shm_bytes;
    uint32_t cpu_x10;
} kind_summary_t;

typedef struct {
    int32_t x, y, w, h;
} rect_t;

typedef struct {
    desk_conn_t* conn;
    desk_surface_t surf;
    desk_win_configure_t conf;
    gfx_t g;
    int32_t win_id;
    int32_t w, h;
    int32_t self_pid;

    dui_font_t* font_ui;
    dui_font_t* font_mono;

    /* live OS telemetry */
    sys_info_t sys_info;
    sys_state_t sys_state;
    bool has_prev_svc;
    uint32_t prev_svc_total;
    uint32_t svc_rate;
    uint32_t uptime_sec;

    uint64_t mem_managed;
    uint64_t mem_core;
    uint64_t mem_heap_ram;
    uint64_t mem_free_total;
    uint64_t mem_used_total;
    uint64_t mem_shm;
    uint64_t mem_dma;
    uint64_t mem_kmalloc_used;
    uint64_t mem_user_est;

    uint32_t core_busy_x10[MAX_CORE_NUM];
    uint32_t cpu_total_x10;
    uint32_t cpu_hist[HIST_LEN];
    uint32_t mem_hist[HIST_LEN];
    int hist_count;

    /* process table */
    row_t all_rows[MAX_ROWS];
    int all_count;
    int total_tasks_raw;
    int running_count;
    int sleeping_count;
    kind_summary_t kinds[KIND_COUNT];

    int view_idx[MAX_ROWS];
    int view_count;

    /* UI state */
    filter_tab_t filter;
    sort_col_t sort_col;
    bool sort_desc;
    bool paused;
    uint64_t selected_key;
    int hover_row;
    int scroll_y;
    int max_scroll_y;
    bool dragging_sb;
    bool sb_hover;
    int sb_drag_off;
    uint32_t sb_until_ms;

    nsh_cpu_prev_t prev_nsh_cpu[MAX_NSH_TRACK];
    int prev_nsh_count;
    uint32_t prev_nsh_ms;

    int32_t ptr_x, ptr_y;
    bool dirty;
    bool in_flight;
    bool close_req;
    bool quit;
    uint32_t last_sample_ms;
    uint32_t last_commit_ms;

    char status_msg[96];
    uint32_t status_until_ms;
    uint32_t status_color;

    /* hit-test layout rects updated during draw */
    rect_t rc_tabs[FILTER_COUNT];
    rect_t rc_pause_btn;
    rect_t rc_kill_btn;
    rect_t rc_col_hdr[SORT_COUNT];
    rect_t rc_table_body;
    rect_t rc_scrollbar;
    rect_t rc_sb_thumb;
    int32_t row_h;
    uint32_t disp_scale;
} app_t;

static inline int32_t tm_scale_px(const app_t* a, int32_t px2x) {
    uint32_t s = (a != NULL && a->disp_scale >= 250u) ? a->disp_scale : 2000u;
    int32_t v = (int32_t)(((int64_t)px2x * (int64_t)s + 1000) / 2000);
    return v > 1 ? v : 1;
}

static uint32_t now_ms(void) {
    return desk_time_us() / 1000u;
}

static bool pt_in(const rect_t* r, int32_t x, int32_t y) {
    return x >= r->x && y >= r->y && x < r->x + r->w && y < r->y + r->h;
}

static uint32_t blend_argb(uint32_t dst, uint32_t src) {
    uint32_t sa = (src >> 24) & 0xFFu;
    if (sa == 0u) return dst;
    if (sa == 255u) return src;
    uint32_t da = (dst >> 24) & 0xFFu;
    if (da == 0u) return src;
    uint32_t ia = 255u - sa;
    if (da == 255u) {
        uint32_t r = (((src >> 16) & 0xFFu) * sa + ((dst >> 16) & 0xFFu) * ia + 127u) / 255u;
        uint32_t g = (((src >> 8) & 0xFFu) * sa + ((dst >> 8) & 0xFFu) * ia + 127u) / 255u;
        uint32_t b = ((src & 0xFFu) * sa + (dst & 0xFFu) * ia + 127u) / 255u;
        return GFX_ARGB(255u, r, g, b);
    }
    /* Straight-alpha Porter-Duff over translucent Prism Glass surface */
    uint32_t dw = (da * ia + 127u) / 255u;
    uint32_t out_a = sa + dw;
    if (out_a == 0u) return 0u;
    if (out_a > 255u) out_a = 255u;
    uint32_t r = (((src >> 16) & 0xFFu) * sa + ((dst >> 16) & 0xFFu) * dw + (out_a >> 1)) / out_a;
    uint32_t g = (((src >> 8) & 0xFFu) * sa + ((dst >> 8) & 0xFFu) * dw + (out_a >> 1)) / out_a;
    uint32_t b = ((src & 0xFFu) * sa + (dst & 0xFFu) * dw + (out_a >> 1)) / out_a;
    return GFX_ARGB(out_a, r, g, b);
}

static void blend_pixel(gfx_t* g, int32_t x, int32_t y, uint32_t color) {
    if (x < 0 || y < 0 || x >= g->w || y >= g->h) return;
    uint32_t* p = &g->px[(uint32_t)y * (uint32_t)g->stride_px + (uint32_t)x];
    *p = blend_argb(*p, color);
}

static void blend_fill(gfx_t* g, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > g->w) w = g->w - x;
    if (y + h > g->h) h = g->h - y;
    if (w <= 0 || h <= 0) return;
    uint32_t sa = (color >> 24) & 0xFFu;
    if (sa == 255u) {
        gfx_fill(g, x, y, w, h, color);
        return;
    }
    for (int32_t yy = y; yy < y + h; yy++) {
        uint32_t* row = g->px + (uint32_t)yy * (uint32_t)g->stride_px + x;
        for (int32_t xx = 0; xx < w; xx++)
            row[xx] = blend_argb(row[xx], color);
    }
}

/* Smooth anti-aliased line (Xiaolin Wu style) for sparkline graphs. */
static void draw_line_aa(gfx_t* g, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
        uint32_t color, int32_t clip_x, int32_t clip_y, int32_t clip_w, int32_t clip_h) {
    int32_t dx = x1 - x0;
    int32_t dy = y1 - y0;
    int32_t steps = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
    if (steps <= 0) {
        if (x0 >= clip_x && y0 >= clip_y && x0 < clip_x + clip_w && y0 < clip_y + clip_h)
            blend_pixel(g, x0, y0, color);
        return;
    }
    uint32_t rgb = color & 0x00FFFFFFu;
    for (int32_t i = 0; i <= steps; i++) {
        float t = (float)i / (float)steps;
        float fx = (float)x0 + (float)dx * t;
        float fy = (float)y0 + (float)dy * t;
        int32_t ix = (int32_t)floorf(fx);
        int32_t iy = (int32_t)floorf(fy);
        float frac = fy - (float)iy;
        uint32_t a0 = (uint32_t)((1.0f - frac) * 255.0f);
        uint32_t a1 = (uint32_t)(frac * 255.0f);
        if (ix >= clip_x && ix < clip_x + clip_w) {
            if (iy >= clip_y && iy < clip_y + clip_h)
                blend_pixel(g, ix, iy, (a0 << 24) | rgb);
            if (iy + 1 >= clip_y && iy + 1 < clip_y + clip_h)
                blend_pixel(g, ix, iy + 1, (a1 << 24) | rgb);
        }
    }
}

static void fmt_bytes(uint64_t bytes, char* out, size_t cap) {
    if (bytes >= (uint64_t)1024 * 1024 * 1024) {
        uint64_t x10 = (bytes * 10u) / ((uint64_t)1024 * 1024 * 1024);
        snprintf(out, cap, "%llu.%llu GB",
                (unsigned long long)(x10 / 10u), (unsigned long long)(x10 % 10u));
    } else if (bytes >= 1024u * 1024u) {
        uint64_t x10 = (bytes * 10u) / (1024u * 1024u);
        snprintf(out, cap, "%llu.%llu MB",
                (unsigned long long)(x10 / 10u), (unsigned long long)(x10 % 10u));
    } else if (bytes >= 1024u) {
        uint64_t kb = (bytes + 512u) / 1024u;
        snprintf(out, cap, "%llu KB", (unsigned long long)kb);
    } else if (bytes > 0) {
        snprintf(out, cap, "%llu B", (unsigned long long)bytes);
    } else {
        snprintf(out, cap, "0 B");
    }
}

static void fmt_duration(uint32_t sec, char* out, size_t cap) {
    uint32_t h = sec / 3600u;
    uint32_t m = (sec % 3600u) / 60u;
    uint32_t s = sec % 60u;
    snprintf(out, cap, "%02u:%02u:%02u", h, m, s);
}

static const char* state_label(int32_t st) {
    switch (st) {
    case RUNNING:  return "RUN";
    case READY:    return "RDY";
    case SLEEPING: return "SLP";
    case WAIT:     return "WAT";
    case BLOCK:    return "BLK";
    case CREATED:  return "NEW";
    case ZOMBIE:   return "ZMB";
    default:       return "---";
    }
}

static uint32_t state_color(int32_t st) {
    switch (st) {
    case RUNNING:  return COL_GREEN;
    case READY:    return COL_CYAN;
    case WAIT:     return COL_PURPLE;
    case BLOCK:    return COL_ORANGE;
    case ZOMBIE:   return COL_RED;
    default:       return COL_TEXT_MUTED;
    }
}

static const char* kind_label(proc_kind_t k) {
    switch (k) {
    case KIND_NSH:    return "NSH";
    case KIND_CAPP:   return "C App";
    case KIND_DRIVER: return "Driver";
    default:          return "System";
    }
}

static uint32_t kind_color(proc_kind_t k) {
    switch (k) {
    case KIND_NSH:    return COL_ORANGE;
    case KIND_CAPP:   return COL_GREEN;
    case KIND_DRIVER: return COL_CYAN;
    default:          return COL_SLATE;
    }
}

static uint32_t kind_bg_color(proc_kind_t k) {
    return alpha_of(kind_color(k), g_th.is_light ? 30u : 46u);
}

static void apply_theme(app_t* a) {
    dui_theme_resolve_app(&g_th);
    if (g_th.is_light) {
        g_col_accent_hi = g_th.color_accent;
        g_col_purple    = GFX_ARGB(255, 137, 68, 171);
        g_col_cyan      = GFX_ARGB(255, 0, 113, 164);
        g_col_slate     = GFX_ARGB(255, 108, 114, 128);
    } else if (g_th.display_color_mode != 0u) {
        /* Monochrome luminance hierarchy for AR HUD themes (green/red/blue/etc.). */
        g_col_accent_hi = GFX_ARGB(255, 120, 255, 152);
        g_col_purple    = GFX_ARGB(255, 36, 214, 82);
        g_col_cyan      = GFX_ARGB(255, 16, 172, 60);
        g_col_slate     = GFX_ARGB(255, 16, 118, 44);
    } else {
        g_col_accent_hi = tint_brighter(g_th.color_accent, 22);
        g_col_purple    = GFX_ARGB(255, 191, 90, 242);
        g_col_cyan      = GFX_ARGB(255, 100, 210, 255);
        g_col_slate     = GFX_ARGB(255, 142, 148, 164);
    }
    if (a != NULL && a->conn != NULL && a->win_id > 0) {
        desk_win_set_backdrop(a->conn, a->win_id,
                g_th.backdrop_style,
                g_th.backdrop_radius,
                g_th.backdrop_tint,
                0u);
        a->dirty = true;
    }
}

static void extract_basename(const char* cmd, char* out, size_t cap) {
    if (cmd == NULL || cmd[0] == 0) {
        snprintf(out, cap, "kernel");
        return;
    }
    const char* start = cmd;
    while (*start == ' ' || *start == '"') start++;
    /* First token (executable path) */
    const char* end = start;
    while (*end != 0 && *end != ' ' && *end != '"') end++;
    const char* slash = end;
    while (slash > start && slash[-1] != '/') slash--;
    size_t n = (size_t)(end - slash);
    if (n == 0) {
        snprintf(out, cap, "proc");
        return;
    }
    if (n >= cap) n = cap - 1;
    memcpy(out, slash, n);
    out[n] = 0;
}

static proc_kind_t classify_proc(const procinfo_t* p, const char* base) {
    if (p->uid < 0 || p->pid <= 1 || p->cmd[0] == 0)
        return KIND_SYSTEM;
    if (strcmp(base, "nsh") == 0 || strstr(p->cmd, "/bin/nsh") != NULL)
        return KIND_NSH;
    if (strncmp(p->cmd, "/drivers/", 9) == 0 || strstr(p->cmd, "/drivers/") != NULL ||
            strcmp(base, "deskd") == 0 || strcmp(base, "vfsd") == 0 ||
            strcmp(base, "cored") == 0 || strcmp(base, "fontd") == 0 ||
            strcmp(base, "displayd") == 0 || strcmp(base, "netd") == 0)
        return KIND_DRIVER;
    if (strcmp(base, "init") == 0 || strcmp(base, "ipcserv") == 0 ||
            strcmp(base, "bgrun") == 0 || strcmp(base, "deskhold") == 0 ||
            strcmp(base, "sessiond") == 0 || strcmp(base, "session") == 0 ||
            strcmp(base, "sudod") == 0 || strcmp(base, "login") == 0 ||
            strcmp(base, "desktop") == 0 || strcmp(base, "desktop-mobile") == 0 ||
            strcmp(base, "shell") == 0 || strcmp(base, "idle") == 0 ||
            strncmp(p->cmd, "/sbin/", 6) == 0)
        return KIND_SYSTEM;
    return KIND_CAPP;
}

static bool is_protected_proc(const row_t* r, int32_t self_pid) {
    if (r == NULL) return true;
    if (r->is_nsh_app) {
        if (strcmp(r->name, "desktop") == 0 || strcmp(r->name, "desktop-mobile") == 0 ||
                strstr(r->name, ".shell.") != NULL || strcmp(r->name, "shell") == 0 ||
                r->desk_win_id <= 0)
            return true;
        return false;
    }
    if (r->pid <= 1 || r->pid == self_pid || r->uid < 0) return true;
    if (strcmp(r->name, "init") == 0 || strcmp(r->name, "deskd") == 0 ||
            strcmp(r->name, "vfsd") == 0 || strcmp(r->name, "cored") == 0 ||
            strcmp(r->name, "deskhold") == 0 || strcmp(r->name, "displayd") == 0 ||
            strcmp(r->name, "nsh (Runtime)") == 0)
        return true;
    return false;
}

/* ---- sorting --------------------------------------------------------------- */

static const app_t* g_sort_app;

static int cmp_rows(const void* pa, const void* pb) {
    int ia = *(const int*)pa;
    int ib = *(const int*)pb;
    const row_t* a = &g_sort_app->all_rows[ia];
    const row_t* b = &g_sort_app->all_rows[ib];
    int d = 0;
    switch (g_sort_app->sort_col) {
    case SORT_PID:
        d = (a->pid < b->pid) ? -1 : (a->pid > b->pid ? 1 : 0);
        if (d == 0) d = (a->nsh_inst_id < b->nsh_inst_id) ? -1 : (a->nsh_inst_id > b->nsh_inst_id ? 1 : 0);
        break;
    case SORT_NAME:  d = strcmp(a->name, b->name); break;
    case SORT_KIND:  d = (int)a->kind - (int)b->kind; break;
    case SORT_STATE: d = a->state - b->state; break;
    case SORT_CPU:   d = (a->cpu_x10 < b->cpu_x10) ? -1 : (a->cpu_x10 > b->cpu_x10 ? 1 : 0); break;
    case SORT_HEAP:  d = (a->heap_bytes < b->heap_bytes) ? -1 : (a->heap_bytes > b->heap_bytes ? 1 : 0); break;
    case SORT_SHM:   d = (a->shm_bytes < b->shm_bytes) ? -1 : (a->shm_bytes > b->shm_bytes ? 1 : 0); break;
    case SORT_TOTAL: d = (a->total_bytes < b->total_bytes) ? -1 : (a->total_bytes > b->total_bytes ? 1 : 0); break;
    case SORT_CORE:  d = (a->core < b->core) ? -1 : (a->core > b->core ? 1 : 0); break;
    case SORT_PATH:  d = strcmp(a->cmd, b->cmd); break;
    default: break;
    }
    if (d == 0)
        d = (a->pid < b->pid) ? -1 : (a->pid > b->pid ? 1 : 0);
    return g_sort_app->sort_desc ? -d : d;
}

static void rebuild_view(app_t* a) {
    int n = 0;
    for (int i = 0; i < a->all_count; i++) {
        const row_t* r = &a->all_rows[i];
        bool ok = true;
        if (a->filter == FILTER_NSH)    ok = (r->kind == KIND_NSH);
        if (a->filter == FILTER_CAPP)   ok = (r->kind == KIND_CAPP);
        if (a->filter == FILTER_DRIVER) ok = (r->kind == KIND_DRIVER);
        if (a->filter == FILTER_SYSTEM) ok = (r->kind == KIND_SYSTEM);
        if (ok) a->view_idx[n++] = i;
    }
    a->view_count = n;
    g_sort_app = a;
    if (n > 1)
        qsort(a->view_idx, (size_t)n, sizeof(int), cmp_rows);

    /* Ensure selected_key stays valid if present; otherwise select top row. */
    bool found = false;
    for (int i = 0; i < a->view_count; i++) {
        if (row_key(&a->all_rows[a->view_idx[i]]) == a->selected_key) {
            found = true;
            break;
        }
    }
    if (!found && a->view_count > 0)
        a->selected_key = row_key(&a->all_rows[a->view_idx[0]]);
}

/* ---- kernel telemetry sampling -------------------------------------------- */

static void sample_system(app_t* a) {
    sys_info_t info;
    sys_state_t st;
    memset(&info, 0, sizeof(info));
    memset(&st, 0, sizeof(st));
    sys_get_sys_info(&info);
    syscall1(SYS_GET_SYS_STATE, (ewokos_addr_t)&st);

    if (a->has_prev_svc && st.svc_total >= a->prev_svc_total)
        a->svc_rate = st.svc_total - a->prev_svc_total;
    else
        a->svc_rate = 0;
    a->prev_svc_total = st.svc_total;
    a->has_prev_svc = true;

    a->sys_info = info;
    a->sys_state = st;
    a->uptime_sec = (uint32_t)(st.kernel_usec / 1000000ull);

    /* Exact managed-RAM accounting matching EwokOS sysinfo.c / top.c */
    uint64_t heap_span = (uint64_t)(info.allocable_phy_mem_top - info.allocable_phy_mem_base);
    uint64_t heap_ram = (uint64_t)st.allocable_ram;
    if (heap_ram == 0 || heap_ram > heap_span)
        heap_ram = heap_span;
    uint64_t kernel_span = (uint64_t)(info.allocable_phy_mem_base - info.phy_offset);
    uint64_t core = st.kernel_ram ? (uint64_t)st.kernel_ram : kernel_span;
    uint64_t managed = core + heap_ram;
    uint64_t free_bytes = (uint64_t)st.mem.free + (uint64_t)st.free_1k + (uint64_t)st.mem.kfree;
    if (free_bytes > managed) free_bytes = managed;
    uint64_t used_bytes = managed - free_bytes;

    a->mem_core = core;
    a->mem_heap_ram = heap_ram;
    a->mem_managed = managed;
    a->mem_free_total = free_bytes;
    a->mem_used_total = used_bytes;
    a->mem_shm = (uint64_t)st.mem.shared;
    a->mem_dma = (uint64_t)st.dma_used;
    a->mem_kmalloc_used = (info.kmalloc_size > st.mem.kfree)
            ? (uint64_t)(info.kmalloc_size - st.mem.kfree) : 0;
    uint64_t accounted = core + a->mem_shm + a->mem_dma;
    a->mem_user_est = (used_bytes > accounted) ? (used_bytes - accounted) : 0;

    /* Per-core CPU usage from kernel core_idles[] (0..1,000,000 us/sec) */
    uint32_t cores = info.cores > 0 ? info.cores : 1u;
    if (cores > MAX_CORE_NUM) cores = MAX_CORE_NUM;
    uint32_t busy_sum = 0;
    for (uint32_t i = 0; i < cores; i++) {
        uint32_t idle_x10 = info.core_idles[i] / 1000u; /* 0..1000 = 0.0..100.0% */
        if (idle_x10 > 1000u) idle_x10 = 1000u;
        a->core_busy_x10[i] = 1000u - idle_x10;
        busy_sum += a->core_busy_x10[i];
    }
    a->cpu_total_x10 = busy_sum / cores;

    uint32_t mem_pct_x10 = (managed > 0) ? (uint32_t)((used_bytes * 1000ull) / managed) : 0u;
    if (mem_pct_x10 > 1000u) mem_pct_x10 = 1000u;

    if (a->hist_count < HIST_LEN) {
        a->cpu_hist[a->hist_count] = a->cpu_total_x10;
        a->mem_hist[a->hist_count] = mem_pct_x10;
        a->hist_count++;
    } else {
        memmove(&a->cpu_hist[0], &a->cpu_hist[1], (HIST_LEN - 1) * sizeof(uint32_t));
        memmove(&a->mem_hist[0], &a->mem_hist[1], (HIST_LEN - 1) * sizeof(uint32_t));
        a->cpu_hist[HIST_LEN - 1] = a->cpu_total_x10;
        a->mem_hist[HIST_LEN - 1] = mem_pct_x10;
    }

    /* Fetch process snapshot */
    int num = (int)syscall0(SYS_GET_PROCS_NUM);
    if (num <= 0) return;
    if (num > MAX_ROWS) num = MAX_ROWS;
    static procinfo_t raw[MAX_ROWS];
    int got = (int)syscall2(SYS_GET_PROCS, (ewokos_addr_t)num, (ewokos_addr_t)raw);
    if (got < 0) return;
    if (got > MAX_ROWS) got = MAX_ROWS;

    a->total_tasks_raw = got;
    a->running_count = 0;
    a->sleeping_count = 0;
    memset(a->kinds, 0, sizeof(a->kinds));

    int out_n = 0;
    for (int i = 0; i < got; i++) {
        const procinfo_t* p = &raw[i];
        if (p->state == RUNNING || p->state == READY) a->running_count++;
        else a->sleeping_count++;
        if (p->type != TASK_TYPE_PROC)
            continue;
        if (out_n >= MAX_ROWS) break;

        row_t* r = &a->all_rows[out_n++];
        memset(r, 0, sizeof(*r));
        r->pid = p->pid;
        r->ppid = p->father_pid;
        r->uid = p->uid;
        r->state = p->state;
        r->wait_for = p->wait_for;
        r->core = p->core;
        r->priority = p->priority;
        r->start_sec = p->start_sec;
        r->uptime_sec = (a->uptime_sec >= p->start_sec) ? (a->uptime_sec - p->start_sec) : 0u;
        r->heap_bytes = (uint64_t)p->heap_size;
        r->shm_bytes = p->shm_size;
        r->total_bytes = r->heap_bytes + r->shm_bytes;

        /* Aggregate child threads' CPU run_usec into parent process */
        uint32_t run_us = p->run_usec;
        uint32_t th = 0;
        for (int j = 0; j < got; j++) {
            if (raw[j].type == TASK_TYPE_THREAD && raw[j].father_pid == p->pid) {
                run_us += raw[j].run_usec;
                th++;
            }
        }
        r->run_usec = run_us;
        r->threads = th;
        r->cpu_x10 = run_us / 1000u; /* 1000 us = 0.1% of one core */

        if (p->cmd[0] != 0) {
            /* Strip optional outer double quotes added by launchers */
            const char* cs = p->cmd;
            size_t clen = strlen(cs);
            if (clen >= 2 && cs[0] == '"' && cs[clen - 1] == '"') {
                cs++;
                clen -= 2;
            }
            if (clen >= sizeof(r->cmd)) clen = sizeof(r->cmd) - 1;
            memcpy(r->cmd, cs, clen);
            r->cmd[clen] = 0;
        } else if (p->pid == 0) {
            snprintf(r->cmd, sizeof(r->cmd), "[kernel/idle]");
        } else {
            snprintf(r->cmd, sizeof(r->cmd), "[pid:%d]", (int)p->pid);
        }
        extract_basename(r->cmd, r->name, sizeof(r->name));
        r->kind = classify_proc(p, r->name);

        a->kinds[r->kind].count++;
        a->kinds[r->kind].heap_bytes += r->heap_bytes;
        a->kinds[r->kind].shm_bytes += r->shm_bytes;
        a->kinds[r->kind].cpu_x10 += r->cpu_x10;
    }

    /* Append individual in-process NSH apps exported by /bin/nsh --daemon.
     * Subtract their attributed Heap/SHM from the host `nsh` row so the table
     * and C-vs-NSH totals stay 100% accurate with zero double counting. */
    {
        int fd = open("/tmp/nsh-apps.tsv", O_RDONLY);
        if (fd >= 0) {
            static char tsv[8192];
            ssize_t nr = read(fd, tsv, sizeof(tsv) - 1);
            close(fd);
            if (nr > 0) {
                tsv[nr] = 0;
                uint32_t now = now_ms();
                uint32_t dt_ms = (a->prev_nsh_ms > 0 && now > a->prev_nsh_ms)
                        ? (now - a->prev_nsh_ms) : 1000u;
                if (dt_ms < 100u) dt_ms = 100u;

                nsh_cpu_prev_t next_prev[MAX_NSH_TRACK];
                int next_prev_n = 0;
                int first_app_idx = out_n;
                int host_idx = -1;
                uint64_t sum_app_heap = 0;
                uint64_t sum_app_shm = 0;

                char* p = tsv;
                while (*p != 0 && out_n < MAX_ROWS) {
                    char* nl = strchr(p, '\n');
                    if (nl != NULL) *nl = 0;
                    if (*p != 0) {
                        /* Format: inst\thost_pid\tapp_id\ttitle\tpath\twin_id\tshm\theap\tsurfaces\tuptime\tcpu_us */
                        char* cols[11];
                        int nc = 0;
                        char* q = p;
                        while (nc < 11) {
                            cols[nc++] = q;
                            char* tab = strchr(q, '\t');
                            if (tab == NULL) break;
                            *tab = 0;
                            q = tab + 1;
                        }
                        if (nc >= 11) {
                            uint32_t inst_id = (uint32_t)strtoul(cols[0], NULL, 10);
                            int32_t host_pid = (int32_t)strtol(cols[1], NULL, 10);
                            int32_t win_id   = (int32_t)strtol(cols[5], NULL, 10);
                            uint64_t shm_b   = (uint64_t)strtoull(cols[6], NULL, 10);
                            uint64_t heap_b  = (uint64_t)strtoull(cols[7], NULL, 10);
                            uint32_t surfs   = (uint32_t)strtoul(cols[8], NULL, 10);
                            uint32_t up_s    = (uint32_t)strtoul(cols[9], NULL, 10);
                            uint64_t cpu_us  = (uint64_t)strtoull(cols[10], NULL, 10);

                            /* Locate the live OS host process row (skip stale TSV if daemon died). */
                            int hidx = -1;
                            for (int k = 0; k < first_app_idx; k++) {
                                if (a->all_rows[k].pid == host_pid && !a->all_rows[k].is_nsh_app) {
                                    hidx = k;
                                    break;
                                }
                            }
                            if (hidx >= 0) {
                                host_idx = hidx;
                                const row_t* hr = &a->all_rows[hidx];
                                row_t* r = &a->all_rows[out_n++];
                                memset(r, 0, sizeof(*r));
                                r->pid = host_pid;
                                r->ppid = host_pid;
                                r->uid = hr->uid;
                                r->state = RUNNING;
                                r->core = hr->core;
                                r->priority = hr->priority;
                                r->uptime_sec = up_s;
                                r->heap_bytes = heap_b;
                                r->shm_bytes = shm_b;
                                r->total_bytes = heap_b + shm_b;
                                r->kind = KIND_NSH;
                                r->is_nsh_app = true;
                                r->nsh_inst_id = inst_id;
                                r->desk_win_id = win_id;
                                r->surfaces = surfs;
                                snprintf(r->name, sizeof(r->name), "%s", cols[2]);
                                snprintf(r->cmd, sizeof(r->cmd), "%s", cols[4]);

                                /* Compute live per-app CPU% from cumulative active microseconds. */
                                uint32_t app_cpu_x10 = 0;
                                for (int k = 0; k < a->prev_nsh_count; k++) {
                                    if (a->prev_nsh_cpu[k].inst_id == inst_id &&
                                            cpu_us >= a->prev_nsh_cpu[k].cpu_us) {
                                        uint64_t dus = cpu_us - a->prev_nsh_cpu[k].cpu_us;
                                        app_cpu_x10 = (uint32_t)(dus / (uint64_t)dt_ms);
                                        if (app_cpu_x10 > 1000u) app_cpu_x10 = 1000u;
                                        break;
                                    }
                                }
                                r->cpu_x10 = app_cpu_x10;
                                if (next_prev_n < MAX_NSH_TRACK) {
                                    next_prev[next_prev_n].inst_id = inst_id;
                                    next_prev[next_prev_n].cpu_us = cpu_us;
                                    next_prev_n++;
                                }

                                sum_app_heap += r->heap_bytes;
                                sum_app_shm += r->shm_bytes;
                                /* Count visible NSH rows (memory already accounted on host OS proc). */
                                a->kinds[KIND_NSH].count++;
                            }
                        }
                    }
                    if (nl == NULL) break;
                    p = nl + 1;
                }

                memcpy(a->prev_nsh_cpu, next_prev, sizeof(nsh_cpu_prev_t) * (size_t)next_prev_n);
                a->prev_nsh_count = next_prev_n;
                a->prev_nsh_ms = now;

                if (host_idx >= 0 && out_n > first_app_idx) {
                    row_t* hr = &a->all_rows[host_idx];
                    snprintf(hr->name, sizeof(hr->name), "nsh (Runtime)");
                    /* Keep host + individual apps summing to the exact OS /bin/nsh memory. */
                    if (sum_app_heap > hr->heap_bytes && sum_app_heap > 0) {
                        uint64_t avail = hr->heap_bytes;
                        for (int k = first_app_idx; k < out_n; k++) {
                            a->all_rows[k].heap_bytes =
                                    (a->all_rows[k].heap_bytes * avail) / sum_app_heap;
                            a->all_rows[k].total_bytes =
                                    a->all_rows[k].heap_bytes + a->all_rows[k].shm_bytes;
                        }
                        hr->heap_bytes = 0;
                    } else {
                        hr->heap_bytes -= sum_app_heap;
                    }
                    hr->shm_bytes = (hr->shm_bytes > sum_app_shm)
                            ? (hr->shm_bytes - sum_app_shm) : 0;
                    hr->total_bytes = hr->heap_bytes + hr->shm_bytes;
                }
            }
        }
    }

    a->all_count = out_n;
    rebuild_view(a);
    a->dirty = true;
}

/* ---- drawing helpers ------------------------------------------------------ */

static void draw_text_l(app_t* a, int32_t px, int32_t x, int32_t y, int32_t w, int32_t h,
        const char* s, uint32_t col, bool bold) {
    int32_t spx = tm_scale_px(a, px);
    if (spx < 10) spx = 10;
    dui_text_draw_box_styled(&a->g, a->font_ui, spx, x, y, w, h, s, col, bold,
            DUI_ALIGN_LEFT, true, true, x, y, w, h);
}

static void draw_text_r(app_t* a, int32_t px, int32_t x, int32_t y, int32_t w, int32_t h,
        const char* s, uint32_t col, bool bold) {
    int32_t spx = tm_scale_px(a, px);
    if (spx < 10) spx = 10;
    dui_text_draw_box_styled(&a->g, a->font_ui, spx, x, y, w, h, s, col, bold,
            DUI_ALIGN_RIGHT, true, true, x, y, w, h);
}

static void draw_text_c(app_t* a, int32_t px, int32_t x, int32_t y, int32_t w, int32_t h,
        const char* s, uint32_t col, bool bold) {
    int32_t spx = tm_scale_px(a, px);
    if (spx < 10) spx = 10;
    dui_text_draw_box_styled(&a->g, a->font_ui, spx, x, y, w, h, s, col, bold,
            DUI_ALIGN_CENTER, true, true, x, y, w, h);
}

#define S(px2x) tm_scale_px(a, (px2x))

static void draw_card_frame(app_t* a, int32_t x, int32_t y, int32_t w, int32_t h) {
    int32_t r = S(14);
    dui_draw_rrect_fill(&a->g, x, y, w, h, r, COL_CARD);
    dui_draw_rrect_outline(&a->g, x, y, w, h, r, 1, COL_BORDER);
}

/* Card 1: CPU Usage + Live Sparkline + Per-Core Bars */
static void draw_cpu_card(app_t* a, int32_t x, int32_t y, int32_t w, int32_t h) {
    draw_card_frame(a, x, y, w, h);
    int32_t pad = S(20);
    char buf[64];

    draw_text_l(a, 20, x + pad, y + S(14), S(160), S(26), "CPU LOAD", COL_TEXT_MUTED, true);
    snprintf(buf, sizeof(buf), "%u Cores · %s",
            a->sys_info.cores > 0 ? a->sys_info.cores : 1u,
            a->sys_info.arch[0] ? a->sys_info.arch : "aarch64");
    draw_text_r(a, 19, x + S(156), y + S(14), w - S(156) - pad, S(26), buf, COL_TEXT_MUTED, false);

    uint32_t cpu_col = a->cpu_total_x10 >= 800u ? COL_RED :
                       (a->cpu_total_x10 >= 500u ? COL_ORANGE : COL_BLUE_LIGHT);
    snprintf(buf, sizeof(buf), "%u.%u%%", a->cpu_total_x10 / 10u, a->cpu_total_x10 % 10u);
    draw_text_l(a, 42, x + pad, y + S(44), S(200), S(48), buf, cpu_col, true);

    snprintf(buf, sizeof(buf), "Run %d / %d", a->running_count, a->total_tasks_raw);
    draw_text_r(a, 20, x + S(180), y + S(56), w - S(180) - pad, S(28), buf, COL_TEXT_SEC, false);

    /* Sparkline box */
    int32_t gx = x + pad;
    int32_t gy = y + S(98);
    int32_t gw = w - 2 * pad;
    int32_t gh = h - S(156);
    if (gh < S(40)) gh = S(40);
    int32_t gr = S(10);
    dui_draw_rrect_fill(&a->g, gx, gy, gw, gh, gr, COL_CARD_ALT);
    dui_draw_rrect_outline(&a->g, gx, gy, gw, gh, gr, 1, COL_HAIRLINE);

    /* subtle horizontal gridlines (25%, 50%, 75%) */
    for (int k = 1; k <= 3; k++) {
        int32_t ly = gy + (gh * k) / 4;
        blend_fill(&a->g, gx + 2, ly, gw - 4, 1,
                g_th.is_light ? GFX_ARGB(24, 0, 0, 0) : GFX_ARGB(32, 255, 255, 255));
    }

    if (a->hist_count >= 2 && gw > 8) {
        int n = a->hist_count;
        int32_t prev_x = 0, prev_y = 0;
        for (int i = 0; i < n; i++) {
            int32_t px = gx + 3 + (i * (gw - 6)) / (HIST_LEN - 1);
            if (n < HIST_LEN)
                px = gx + 3 + ((HIST_LEN - n + i) * (gw - 6)) / (HIST_LEN - 1);
            uint32_t v = a->cpu_hist[i];
            if (v > 1000u) v = 1000u;
            int32_t py = gy + gh - 3 - (int32_t)((v * (uint32_t)(gh - 6)) / 1000u);

            if (i > 0) {
                int32_t sx0 = prev_x, sx1 = px;
                for (int32_t xx = sx0; xx <= sx1; xx++) {
                    float t = (sx1 > sx0) ? (float)(xx - sx0) / (float)(sx1 - sx0) : 0.0f;
                    int32_t yy = (int32_t)((float)prev_y + (float)(py - prev_y) * t);
                    if (yy < gy + gh - 2) {
                        blend_fill(&a->g, xx, yy, 1, (gy + gh - 2) - yy,
                                alpha_of(g_th.color_accent, 54u));
                    }
                }
                draw_line_aa(&a->g, prev_x, prev_y, px, py, COL_BLUE_LIGHT,
                        gx + 2, gy + 2, gw - 4, gh - 4);
            }
            prev_x = px;
            prev_y = py;
        }
        dui_draw_circle_fill(&a->g, prev_x, prev_y, S(4), COL_BLUE_LIGHT);
    }

    /* Per-core bars along bottom */
    uint32_t cores = a->sys_info.cores > 0 ? a->sys_info.cores : 1u;
    if (cores > 4u) cores = 4u;
    int32_t cy = y + h - S(46);
    int32_t cgap = S(12);
    int32_t cw = (gw - (int32_t)(cores - 1u) * cgap) / (int32_t)cores;
    int32_t bar_h = S(8);
    if (bar_h < 4) bar_h = 4;
    for (uint32_t i = 0; i < cores; i++) {
        int32_t cx = gx + (int32_t)i * (cw + cgap);
        uint32_t b = a->core_busy_x10[i];
        snprintf(buf, sizeof(buf), "C%u %u%%", i, (b + 5u) / 10u);
        draw_text_l(a, 19, cx, cy - S(2), cw, S(24), buf, COL_TEXT_SEC, false);
        dui_draw_rrect_fill(&a->g, cx, cy + S(25), cw, bar_h, bar_h / 2, COL_TRACK);
        int32_t fw = (int32_t)((b * (uint32_t)cw) / 1000u);
        if (fw > 0) {
            if (fw < S(6)) fw = S(6);
            uint32_t col = b >= 800u ? COL_RED : (b >= 500u ? COL_ORANGE : COL_BLUE);
            dui_draw_rrect_fill(&a->g, cx, cy + S(25), fw, bar_h, bar_h / 2, col);
        }
    }
}

/* Card 2: System Memory Breakdown */
static void draw_mem_card(app_t* a, int32_t x, int32_t y, int32_t w, int32_t h) {
    draw_card_frame(a, x, y, w, h);
    int32_t pad = S(20);
    char b1[32], b2[32], line[128];

    uint32_t pct = (a->mem_managed > 0)
            ? (uint32_t)((a->mem_used_total * 1000ull) / a->mem_managed) : 0u;
    draw_text_l(a, 20, x + pad, y + S(14), S(220), S(26), "SYSTEM MEMORY", COL_TEXT_MUTED, true);
    snprintf(line, sizeof(line), "%u.%u%% used", pct / 10u, pct % 10u);
    draw_text_r(a, 19, x + w - S(180), y + S(14), S(160), S(26), line,
            pct >= 800u ? COL_RED : COL_TEXT_SEC, false);

    fmt_bytes(a->mem_used_total, b1, sizeof(b1));
    fmt_bytes(a->mem_managed, b2, sizeof(b2));
    draw_text_l(a, 42, x + pad, y + S(44), S(250), S(48), b1, COL_TEXT, true);
    snprintf(line, sizeof(line), "/ %s", b2);
    draw_text_r(a, 20, x + S(220), y + S(56), w - S(220) - pad, S(28), line, COL_TEXT_SEC, false);

    /* Stacked bar: Kernel | User/Heap | SHM | DMA | Free */
    int32_t bx = x + pad;
    int32_t by = y + S(102);
    int32_t bw = w - 2 * pad;
    int32_t bh = S(16);
    if (bh < 8) bh = 8;
    dui_draw_rrect_fill(&a->g, bx, by, bw, bh, bh / 2, COL_TRACK);
    if (a->mem_managed > 0) {
        int32_t w_kern = (int32_t)((a->mem_core * (uint64_t)bw) / a->mem_managed);
        int32_t w_user = (int32_t)((a->mem_user_est * (uint64_t)bw) / a->mem_managed);
        int32_t w_shm  = (int32_t)((a->mem_shm * (uint64_t)bw) / a->mem_managed);
        int32_t w_dma  = (int32_t)((a->mem_dma * (uint64_t)bw) / a->mem_managed);
        int32_t min_seg = S(6);
        if (a->mem_core > 0 && w_kern < min_seg) w_kern = min_seg;
        if (a->mem_user_est > 0 && w_user < min_seg) w_user = min_seg;
        if (a->mem_shm > 0 && w_shm < min_seg) w_shm = min_seg;
        int32_t cur_x = bx;
        if (w_kern > 0) {
            dui_draw_rrect_fill(&a->g, cur_x, by, w_kern, bh, bh / 3, COL_PURPLE);
            cur_x += w_kern;
        }
        if (w_user > 0 && cur_x < bx + bw) {
            int32_t seg = (cur_x + w_user > bx + bw) ? (bx + bw - cur_x) : w_user;
            gfx_fill(&a->g, cur_x, by, seg, bh, COL_BLUE);
            cur_x += seg;
        }
        if (w_shm > 0 && cur_x < bx + bw) {
            int32_t seg = (cur_x + w_shm > bx + bw) ? (bx + bw - cur_x) : w_shm;
            gfx_fill(&a->g, cur_x, by, seg, bh, COL_GREEN);
            cur_x += seg;
        }
        if (w_dma > 0 && cur_x < bx + bw) {
            int32_t seg = (cur_x + w_dma > bx + bw) ? (bx + bw - cur_x) : w_dma;
            gfx_fill(&a->g, cur_x, by, seg, bh, COL_ORANGE);
        }
    }

    /* 2x2 legend breakdown */
    int32_t half_gap = S(16);
    int32_t half = (bw - half_gap) / 2;
    int32_t ly0 = y + S(132);
    int32_t ly1 = y + S(168);
    int32_t ly2 = y + h - S(36);
    int32_t dot_r = S(6);
    if (dot_r < 3) dot_r = 3;

    struct { const char* name; uint64_t val; uint32_t col; int32_t ox; int32_t oy; } items[4] = {
        { "Kernel", a->mem_core,       COL_PURPLE, bx,                   ly0 },
        { "User",   a->mem_user_est,   COL_BLUE,   bx + half + half_gap, ly0 },
        { "SHM",    a->mem_shm,        COL_GREEN,  bx,                   ly1 },
        { "Free",   a->mem_free_total, COL_SLATE,  bx + half + half_gap, ly1 },
    };
    for (int i = 0; i < 4; i++) {
        dui_draw_circle_fill(&a->g, items[i].ox + dot_r, items[i].oy + S(14), dot_r, items[i].col);
        draw_text_l(a, 20, items[i].ox + S(18), items[i].oy, S(92), S(28), items[i].name, COL_TEXT_SEC, false);
        fmt_bytes(items[i].val, b1, sizeof(b1));
        draw_text_r(a, 20, items[i].ox + S(96), items[i].oy, half - S(96), S(28), b1, COL_TEXT, true);
    }

    fmt_bytes(a->mem_dma, b1, sizeof(b1));
    fmt_bytes(a->mem_kmalloc_used, b2, sizeof(b2));
    snprintf(line, sizeof(line), "DMA %s · Kmalloc %s · Page %uK",
            b1, b2, a->sys_info.page_size / 1024u);
    draw_text_l(a, 18, bx, ly2, bw, S(26), line, COL_TEXT_MUTED, false);
}

/* Card 3: C Native vs NSH Runtime Comparison + OS Telemetry */
static void draw_compare_card(app_t* a, int32_t x, int32_t y, int32_t w, int32_t h) {
    draw_card_frame(a, x, y, w, h);
    int32_t pad = S(20);
    char up[32], line[96], mb[32];

    draw_text_l(a, 20, x + pad, y + S(14), S(250), S(26), "C vs NSH FOOTPRINT", COL_TEXT_MUTED, true);
    fmt_duration(a->uptime_sec, up, sizeof(up));
    snprintf(line, sizeof(line), "up %s", up);
    draw_text_r(a, 19, x + w - S(170), y + S(14), S(150), S(26), line, COL_TEXT_SEC, false);

    uint64_t nsh_tot = a->kinds[KIND_NSH].heap_bytes + a->kinds[KIND_NSH].shm_bytes;
    uint64_t cap_tot = a->kinds[KIND_CAPP].heap_bytes + a->kinds[KIND_CAPP].shm_bytes;
    uint64_t drv_tot = a->kinds[KIND_DRIVER].heap_bytes + a->kinds[KIND_DRIVER].shm_bytes;
    uint64_t sys_tot = a->kinds[KIND_SYSTEM].heap_bytes + a->kinds[KIND_SYSTEM].shm_bytes;
    uint64_t max_tot = nsh_tot;
    if (cap_tot > max_tot) max_tot = cap_tot;
    if (drv_tot > max_tot) max_tot = drv_tot;
    if (sys_tot > max_tot) max_tot = sys_tot;
    if (max_tot == 0) max_tot = 1;

    struct {
        const char* label;
        uint32_t cnt;
        uint64_t bytes;
        uint32_t col;
    } groups[4] = {
        { "NSH",     a->kinds[KIND_NSH].count,    nsh_tot, COL_ORANGE },
        { "C App",   a->kinds[KIND_CAPP].count,   cap_tot, COL_GREEN },
        { "Driver",  a->kinds[KIND_DRIVER].count, drv_tot, COL_CYAN },
        { "System",  a->kinds[KIND_SYSTEM].count, sys_tot, COL_SLATE },
    };

    int32_t bx = x + pad;
    int32_t bw = w - 2 * pad;
    int32_t gy = y + S(52);
    int32_t row_step = S(38);
    int32_t bar_h = S(9);
    if (bar_h < 4) bar_h = 4;
    for (int i = 0; i < 4; i++) {
        int32_t ry = gy + i * row_step;
        snprintf(line, sizeof(line), "%s (%u)", groups[i].label, groups[i].cnt);
        draw_text_l(a, 20, bx, ry, S(160), S(28), line, COL_TEXT, i < 2);
        fmt_bytes(groups[i].bytes, mb, sizeof(mb));
        draw_text_r(a, 20, bx + bw - S(124), ry, S(124), S(28), mb, groups[i].col, true);

        int32_t bar_x = bx + S(164);
        int32_t bar_w = bw - S(296);
        if (bar_w > S(20)) {
            dui_draw_rrect_fill(&a->g, bar_x, ry + S(10), bar_w, bar_h, bar_h / 2, COL_TRACK);
            int32_t fw = (int32_t)((groups[i].bytes * (uint64_t)bar_w) / max_tot);
            if (groups[i].bytes > 0 && fw < S(6)) fw = S(6);
            if (fw > 0)
                dui_draw_rrect_fill(&a->g, bar_x, ry + S(10), fw, bar_h, bar_h / 2, groups[i].col);
        }
    }

    /* Bottom OS telemetry summary */
    if (a->svc_rate >= 1000u)
        snprintf(line, sizeof(line), "SVC %u.%uk/s · Procs %d · %s",
                a->svc_rate / 1000u, (a->svc_rate % 1000u) / 100u,
                a->all_count, a->sys_info.machine[0] ? a->sys_info.machine : "virt");
    else
        snprintf(line, sizeof(line), "SVC %u/s · Procs %d · %s",
                a->svc_rate, a->all_count,
                a->sys_info.machine[0] ? a->sys_info.machine : "virt");
    draw_text_l(a, 18, bx, y + h - S(36), bw, S(26), line, COL_TEXT_MUTED, false);
}

/* ---- full window renderer ------------------------------------------------- */

static const row_t* find_selected_row(const app_t* a) {
    for (int i = 0; i < a->all_count; i++) {
        if (row_key(&a->all_rows[i]) == a->selected_key)
            return &a->all_rows[i];
    }
    return NULL;
}

static void draw_app(app_t* a) {
    gfx_t* g = &a->g;
    int32_t W = a->w;
    int32_t H = a->h;
    int32_t pad = S(20);

    gfx_clear(g, COL_BG);

    /* ---- 1. Top Toolbar (macOS Activity Monitor style, responsive for phone/tablet/desktop) ---- */
    bool compact_w = (W < S(1120));
    bool medium_w  = (!compact_w && W < S(1620));
    int32_t tb_h = compact_w ? S(118) : S(68);
    blend_fill(g, 0, 0, W, tb_h, COL_TOOLBAR);
    blend_fill(g, 0, tb_h - 1, W, 1, COL_HAIRLINE);

    /* Segmented filter control */
    static const char* k_tab_names[FILTER_COUNT] = { "All", "NSH", "C App", "Driver", "System" };
    static const char* k_tab_short[FILTER_COUNT] = { "All", "NSH", "C", "Drv", "Sys" };
    int counts[FILTER_COUNT] = {
        a->all_count,
        (int)a->kinds[KIND_NSH].count,
        (int)a->kinds[KIND_CAPP].count,
        (int)a->kinds[KIND_DRIVER].count,
        (int)a->kinds[KIND_SYSTEM].count,
    };
    int32_t seg_x = pad;
    int32_t seg_y = S(12);
    int32_t seg_h = S(44);
    int32_t seg_pad = S(3);
    int32_t seg_total_w;
    int32_t seg_item_w;
    if (compact_w) {
        seg_total_w = W - 2 * pad;
        seg_item_w = (seg_total_w - seg_pad * 2) / FILTER_COUNT;
    } else {
        seg_item_w = (W >= S(1400)) ? S(144) : S(116);
        seg_total_w = seg_item_w * FILTER_COUNT + seg_pad * 2;
    }
    int32_t seg_r = S(11);
    dui_draw_rrect_fill(g, seg_x, seg_y, seg_total_w, seg_h, seg_r, g_th.bg_field);
    dui_draw_rrect_outline(g, seg_x, seg_y, seg_total_w, seg_h, seg_r, 1, COL_HAIRLINE);

    for (int i = 0; i < FILTER_COUNT; i++) {
        rect_t r = { seg_x + seg_pad + i * seg_item_w, seg_y + seg_pad, seg_item_w, seg_h - seg_pad * 2 };
        a->rc_tabs[i] = r;
        bool active = (a->filter == (filter_tab_t)i);
        bool hov = pt_in(&r, a->ptr_x, a->ptr_y);
        int32_t pill_r = S(8);
        if (active) {
            uint32_t pill_bg = g_th.is_light ? g_th.bg_card : g_th.bg_control_active;
            dui_draw_rrect_fill(g, r.x, r.y, r.w, r.h, pill_r, pill_bg);
            if (g_th.is_light)
                dui_draw_rrect_outline(g, r.x, r.y, r.w, r.h, pill_r, 1, COL_HAIRLINE);
        } else if (hov) {
            dui_draw_rrect_fill(g, r.x, r.y, r.w, r.h, pill_r, g_th.bg_hover);
        }
        char lbl[32];
        snprintf(lbl, sizeof(lbl), "%s(%d)", compact_w ? k_tab_short[i] : k_tab_names[i], counts[i]);
        draw_text_c(a, compact_w ? 18 : 20, r.x, r.y, r.w, r.h, lbl,
                active ? COL_TEXT : COL_TEXT_SEC, active);
    }

    /* Action buttons: Live/Pause + End Process */
    const row_t* sel = find_selected_row(a);
    bool can_kill = (sel != NULL && !is_protected_proc(sel, a->self_pid));

    int32_t kill_w = compact_w ? (W - 2 * pad - S(12)) / 2 : S(168);
    int32_t pause_w = compact_w ? (W - 2 * pad - S(12)) - kill_w : S(142);
    int32_t btn_h = S(42);
    int32_t btn_y = compact_w ? (seg_y + seg_h + S(10)) : ((tb_h - btn_h) / 2);
    int32_t btn_r = S(10);
    rect_t rc_kill = { W - pad - kill_w, btn_y, kill_w, btn_h };
    rect_t rc_pause = compact_w
            ? (rect_t){ pad, btn_y, pause_w, btn_h }
            : (rect_t){ rc_kill.x - S(12) - pause_w, btn_y, pause_w, btn_h };
    a->rc_kill_btn = rc_kill;
    a->rc_pause_btn = rc_pause;

    /* Pause / Live button */
    bool hov_p = pt_in(&rc_pause, a->ptr_x, a->ptr_y);
    dui_draw_rrect_fill(g, rc_pause.x, rc_pause.y, rc_pause.w, rc_pause.h, btn_r,
            hov_p ? g_th.bg_control_hover : g_th.bg_control);
    dui_draw_rrect_outline(g, rc_pause.x, rc_pause.y, rc_pause.w, rc_pause.h, btn_r, 1, COL_BORDER);
    int32_t dot_r = S(6);
    if (dot_r < 3) dot_r = 3;
    dui_draw_circle_fill(g, rc_pause.x + S(20), rc_pause.y + rc_pause.h / 2, dot_r,
            a->paused ? COL_ORANGE : COL_GREEN);
    draw_text_l(a, 20, rc_pause.x + S(34), rc_pause.y, rc_pause.w - S(40), rc_pause.h,
            a->paused ? "Paused" : "Live 1s", COL_TEXT, true);

    /* End Process button */
    bool hov_k = can_kill && pt_in(&rc_kill, a->ptr_x, a->ptr_y);
    uint32_t kill_bg = !can_kill ? g_th.bg_control :
                       (hov_k ? g_th.color_danger : alpha_of(g_th.color_danger, g_th.is_light ? 220u : 175u));
    uint32_t kill_bd = !can_kill ? COL_HAIRLINE : g_th.color_danger;
    dui_draw_rrect_fill(g, rc_kill.x, rc_kill.y, rc_kill.w, rc_kill.h, btn_r, kill_bg);
    dui_draw_rrect_outline(g, rc_kill.x, rc_kill.y, rc_kill.w, rc_kill.h, btn_r, 1, kill_bd);
    draw_text_c(a, 20, rc_kill.x, rc_kill.y, rc_kill.w, rc_kill.h, "End Process",
            can_kill ? g_th.text_on_accent : g_th.text_disabled, true);

    /* Optional transient status pill between tabs and buttons */
    uint32_t now = now_ms();
    if (!compact_w && a->status_msg[0] != 0 && now < a->status_until_ms) {
        int32_t sx = seg_x + seg_total_w + S(12);
        int32_t sw = rc_pause.x - sx - S(12);
        if (sw > S(120))
            draw_text_c(a, 19, sx, btn_y, sw, btn_h, a->status_msg, a->status_color, true);
    }

    /* ---- 2. OS Performance Overview Row (3 cards on wide, 2 cards on compact phone) ---- */
    int32_t ov_y = tb_h + S(14);
    int32_t ov_h = compact_w ? S(228) : S(246);
    int32_t cgap = S(14);
    if (compact_w) {
        int32_t cw = (W - 2 * pad - cgap) / 2;
        int32_t cw2 = W - 2 * pad - cgap - cw;
        draw_cpu_card(a, pad, ov_y, cw, ov_h);
        draw_mem_card(a, pad + cw + cgap, ov_y, cw2, ov_h);
    } else {
        int32_t cw = (W - 2 * pad - 2 * cgap) / 3;
        int32_t cw3 = W - 2 * pad - 2 * cgap - 2 * cw;
        draw_cpu_card(a, pad, ov_y, cw, ov_h);
        draw_mem_card(a, pad + cw + cgap, ov_y, cw, ov_h);
        draw_compare_card(a, pad + 2 * (cw + cgap), ov_y, cw3, ov_h);
    }

    /* ---- 3. Process Table Card ---- */
    int32_t foot_h = S(92);
    int32_t tbl_x = pad;
    int32_t tbl_y = ov_y + ov_h + S(14);
    int32_t tbl_w = W - 2 * pad;
    int32_t tbl_h = H - tbl_y - foot_h - S(26);
    if (tbl_h < S(160)) tbl_h = S(160);
    int32_t tbl_r = S(14);

    dui_draw_rrect_fill(g, tbl_x, tbl_y, tbl_w, tbl_h, tbl_r, COL_CARD_ALT);
    dui_draw_rrect_outline(g, tbl_x, tbl_y, tbl_w, tbl_h, tbl_r, 1, COL_BORDER);

    /* Column layout: hide secondary columns on narrow screens so nothing clips off the right edge. */
    int32_t row_w = tbl_w - 2;
    int32_t col_w[SORT_COUNT] = { 0 };
    if (compact_w) {
        /* Phone portrait (e.g. 420 pt): PID | Process | CPU % | Total */
        col_w[SORT_PID]   = S(84);
        col_w[SORT_CPU]   = S(104);
        col_w[SORT_TOTAL] = S(124);
        int32_t rem = (row_w - 2) - col_w[SORT_PID] - col_w[SORT_CPU] - col_w[SORT_TOTAL];
        col_w[SORT_NAME]  = rem > S(120) ? rem : S(120);
    } else if (medium_w) {
        /* Tablet portrait / compact desktop: PID | Process | Kind | State | CPU % | Total */
        col_w[SORT_PID]   = S(88);
        col_w[SORT_KIND]  = S(104);
        col_w[SORT_STATE] = S(84);
        col_w[SORT_CPU]   = S(108);
        col_w[SORT_TOTAL] = S(124);
        int32_t used = col_w[SORT_PID] + col_w[SORT_KIND] + col_w[SORT_STATE] +
                col_w[SORT_CPU] + col_w[SORT_TOTAL];
        int32_t rem = (row_w - 2) - used;
        if (rem >= S(380)) {
            col_w[SORT_NAME] = S(220);
            col_w[SORT_PATH] = rem - col_w[SORT_NAME];
        } else {
            col_w[SORT_NAME] = rem > S(160) ? rem : S(160);
        }
    } else {
        col_w[SORT_PID]   = S(88);
        col_w[SORT_NAME]  = S(220);
        col_w[SORT_KIND]  = S(104);
        col_w[SORT_STATE] = S(84);
        col_w[SORT_CPU]   = S(108);
        col_w[SORT_HEAP]  = S(118);
        col_w[SORT_SHM]   = S(110);
        col_w[SORT_TOTAL] = S(124);
        col_w[SORT_CORE]  = S(68);
        int32_t fixed_sum = 0;
        for (int c = 0; c < SORT_PATH; c++) fixed_sum += col_w[c];
        int32_t path_w = (row_w - 1) - fixed_sum;
        if (path_w < S(160)) {
            col_w[SORT_NAME]  = S(168);
            col_w[SORT_HEAP]  = S(98);
            col_w[SORT_SHM]   = S(92);
            col_w[SORT_TOTAL] = S(106);
            fixed_sum = 0;
            for (int c = 0; c < SORT_PATH; c++) fixed_sum += col_w[c];
            path_w = (row_w - 1) - fixed_sum;
            if (path_w < S(90)) path_w = S(90);
        }
        col_w[SORT_PATH] = path_w;
    }

    static const char* k_col_titles[SORT_COUNT] = {
        "PID", "Process", "Kind", "State", "CPU %", "Heap", "SHM", "Total", "Core", "Path / Command"
    };
    static const bool k_col_right[SORT_COUNT] = {
        true, false, false, false, true, true, true, true, false, false
    };

    /* Sticky table header */
    int32_t hdr_h = S(46);
    dui_draw_set_clip(tbl_x + 1, tbl_y + 1, tbl_w - 2, hdr_h - 1);
    dui_draw_rrect_fill(g, tbl_x + 1, tbl_y + 1, tbl_w - 2, hdr_h + tbl_r, tbl_r - 1, COL_TABLE_HDR);
    dui_draw_clear_clip();
    blend_fill(g, tbl_x + 1, tbl_y + hdr_h, tbl_w - 2, 1, COL_BORDER);

    int32_t cx = tbl_x + 2;
    for (int c = 0; c < SORT_COUNT; c++) {
        if (col_w[c] <= 0) {
            a->rc_col_hdr[c] = (rect_t){ 0, 0, 0, 0 };
            continue;
        }
        rect_t hr = { cx, tbl_y + 1, col_w[c], hdr_h - 1 };
        a->rc_col_hdr[c] = hr;
        bool active = (a->sort_col == (sort_col_t)c);
        bool hov = pt_in(&hr, a->ptr_x, a->ptr_y);
        if (hov)
            blend_fill(g, hr.x, hr.y, hr.w, hr.h, g_th.bg_hover);
        char hbuf[36];
        if (active)
            snprintf(hbuf, sizeof(hbuf), "%s %s", k_col_titles[c], a->sort_desc ? "v" : "^");
        else
            snprintf(hbuf, sizeof(hbuf), "%s", k_col_titles[c]);
        uint32_t hcol = active ? COL_BLUE_LIGHT : COL_TEXT_SEC;
        if (c == SORT_CORE)
            draw_text_c(a, 19, hr.x + S(2), hr.y, hr.w - S(4), hr.h, hbuf, hcol, true);
        else if (k_col_right[c])
            draw_text_r(a, 19, hr.x + S(4), hr.y, hr.w - S(12), hr.h, hbuf, hcol, true);
        else
            draw_text_l(a, 19, hr.x + S(10), hr.y, hr.w - S(12), hr.h, hbuf, hcol, true);
        cx += col_w[c];
    }

    /* Table body & scrolling */
    int32_t body_y = tbl_y + hdr_h + 1;
    int32_t body_h = tbl_h - hdr_h - 2;
    a->rc_table_body = (rect_t){ tbl_x + 1, body_y, row_w, body_h };
    a->row_h = S(46);
    if (a->row_h < 22) a->row_h = 22;

    int32_t content_h = a->view_count * a->row_h;
    a->max_scroll_y = (content_h > body_h) ? (content_h - body_h) : 0;
    if (a->scroll_y < 0) a->scroll_y = 0;
    if (a->scroll_y > a->max_scroll_y) a->scroll_y = a->max_scroll_y;

    /* Max total_bytes across rows for inline memory bar scaling */
    uint64_t peak_mem = 1;
    for (int i = 0; i < a->all_count; i++) {
        if (a->all_rows[i].total_bytes > peak_mem)
            peak_mem = a->all_rows[i].total_bytes;
    }

    int first_row = a->scroll_y / a->row_h;
    int vis_rows = (body_h / a->row_h) + 2;
    for (int vr = 0; vr < vis_rows; vr++) {
        int idx = first_row + vr;
        if (idx < 0 || idx >= a->view_count) continue;
        const row_t* r = &a->all_rows[a->view_idx[idx]];
        int32_t ry = body_y + idx * a->row_h - a->scroll_y;
        if (ry + a->row_h <= body_y || ry >= body_y + body_h) continue;

        int32_t draw_y0 = ry < body_y ? body_y : ry;
        int32_t draw_y1 = (ry + a->row_h > body_y + body_h) ? (body_y + body_h) : (ry + a->row_h);
        int32_t draw_h = draw_y1 - draw_y0;
        if (draw_h <= 0) continue;

        bool is_sel = (row_key(r) == a->selected_key);
        bool is_hov = (idx == a->hover_row);
        if (is_sel) {
            blend_fill(g, tbl_x + 1, draw_y0, row_w, draw_h, COL_ROW_SEL);
        } else if (is_hov) {
            blend_fill(g, tbl_x + 1, draw_y0, row_w, draw_h, COL_ROW_HOVER);
        } else if ((idx & 1) == 1) {
            blend_fill(g, tbl_x + 1, draw_y0, row_w, draw_h, COL_ROW_ZEBRA);
        }

        /* Skip drawing text on severely clipped sliver rows */
        if (ry < body_y - S(10) || ry + a->row_h > body_y + body_h + S(10)) continue;

        char cell[64];
        int32_t x0 = tbl_x + 2;

        /* PID (NSH in-process apps show host_pid:inst_id) */
        if (col_w[SORT_PID] > 0) {
            if (r->is_nsh_app)
                snprintf(cell, sizeof(cell), "%d:%u", (int)r->pid, r->nsh_inst_id);
            else
                snprintf(cell, sizeof(cell), "%d", (int)r->pid);
            draw_text_r(a, 20, x0 + S(4), ry, col_w[SORT_PID] - S(12), a->row_h, cell,
                    is_sel ? COL_TEXT : COL_TEXT_SEC, false);
            x0 += col_w[SORT_PID];
        }

        /* Process name + thread/window badge */
        if (col_w[SORT_NAME] > 0) {
            dui_draw_circle_fill(g, x0 + S(14), ry + a->row_h / 2, dot_r, kind_color(r->kind));
            if (r->is_nsh_app && r->surfaces > 1)
                snprintf(cell, sizeof(cell), "%s [%uw]", r->name, r->surfaces);
            else if (r->threads > 0)
                snprintf(cell, sizeof(cell), "%s [%ut]", r->name, r->threads);
            else
                snprintf(cell, sizeof(cell), "%s", r->name);
            draw_text_l(a, 21, x0 + S(28), ry, col_w[SORT_NAME] - S(32), a->row_h, cell,
                    COL_TEXT, r->kind == KIND_NSH || r->kind == KIND_CAPP || is_sel);
            x0 += col_w[SORT_NAME];
        }

        /* Kind pill */
        if (col_w[SORT_KIND] > 0) {
            int32_t pill_pad_y = S(9);
            int32_t pill_x = x0 + S(8);
            int32_t pill_y = ry + pill_pad_y;
            int32_t pill_w = col_w[SORT_KIND] - S(16);
            int32_t pill_h = a->row_h - pill_pad_y * 2;
            if (pill_h >= 12 && pill_y >= body_y && pill_y + pill_h <= body_y + body_h) {
                dui_draw_rrect_fill(g, pill_x, pill_y, pill_w, pill_h, S(7), kind_bg_color(r->kind));
                draw_text_c(a, 18, pill_x, pill_y, pill_w, pill_h, kind_label(r->kind),
                        kind_color(r->kind), true);
            }
            x0 += col_w[SORT_KIND];
        }

        /* State */
        if (col_w[SORT_STATE] > 0) {
            draw_text_l(a, 20, x0 + S(10), ry, col_w[SORT_STATE] - S(12), a->row_h,
                    state_label(r->state), state_color(r->state), r->state == RUNNING);
            x0 += col_w[SORT_STATE];
        }

        /* CPU % with subtle inline bar */
        int32_t bar_h = S(3);
        if (bar_h < 2) bar_h = 2;
        if (col_w[SORT_CPU] > 0) {
            if (r->cpu_x10 > 0) {
                int32_t bar_w = col_w[SORT_CPU] - S(14);
                uint32_t clamped = r->cpu_x10 > 1000u ? 1000u : r->cpu_x10;
                int32_t fw = (int32_t)((clamped * (uint32_t)bar_w) / 1000u);
                if (fw < S(4)) fw = S(4);
                blend_fill(g, x0 + S(7) + (bar_w - fw), ry + a->row_h - S(5), fw, bar_h,
                        r->cpu_x10 >= 500u ? COL_ORANGE : COL_BLUE);
            }
            snprintf(cell, sizeof(cell), "%u.%u%%", r->cpu_x10 / 10u, r->cpu_x10 % 10u);
            draw_text_r(a, 20, x0 + S(4), ry, col_w[SORT_CPU] - S(12), a->row_h, cell,
                    r->cpu_x10 >= 200u ? COL_ORANGE : (r->cpu_x10 > 0 ? COL_TEXT : COL_TEXT_MUTED),
                    r->cpu_x10 >= 50u);
            x0 += col_w[SORT_CPU];
        }

        /* Heap */
        if (col_w[SORT_HEAP] > 0) {
            fmt_bytes(r->heap_bytes, cell, sizeof(cell));
            draw_text_r(a, 20, x0 + S(4), ry, col_w[SORT_HEAP] - S(12), a->row_h, cell,
                    r->heap_bytes >= 1024u * 1024u ? COL_TEXT : COL_TEXT_SEC, false);
            x0 += col_w[SORT_HEAP];
        }

        /* SHM */
        if (col_w[SORT_SHM] > 0) {
            fmt_bytes(r->shm_bytes, cell, sizeof(cell));
            draw_text_r(a, 20, x0 + S(4), ry, col_w[SORT_SHM] - S(12), a->row_h, cell,
                    r->shm_bytes > 0 ? COL_GREEN : COL_TEXT_MUTED, false);
            x0 += col_w[SORT_SHM];
        }

        /* Total Mem + inline comparison bar */
        if (col_w[SORT_TOTAL] > 0) {
            if (r->total_bytes > 0) {
                int32_t bar_w = col_w[SORT_TOTAL] - S(14);
                int32_t fw = (int32_t)((r->total_bytes * (uint64_t)bar_w) / peak_mem);
                if (fw < S(4)) fw = S(4);
                blend_fill(g, x0 + S(7) + (bar_w - fw), ry + a->row_h - S(5), fw, bar_h, kind_color(r->kind));
            }
            fmt_bytes(r->total_bytes, cell, sizeof(cell));
            draw_text_r(a, 20, x0 + S(4), ry, col_w[SORT_TOTAL] - S(12), a->row_h, cell, COL_TEXT,
                    r->total_bytes >= 1024u * 1024u);
            x0 += col_w[SORT_TOTAL];
        }

        /* Core */
        if (col_w[SORT_CORE] > 0) {
            snprintf(cell, sizeof(cell), "C%u", r->core);
            draw_text_c(a, 18, x0 + S(2), ry, col_w[SORT_CORE] - S(4), a->row_h, cell, COL_TEXT_MUTED, false);
            x0 += col_w[SORT_CORE];
        }

        /* Full Path / Command */
        if (col_w[SORT_PATH] > 0) {
            draw_text_l(a, 20, x0 + S(10), ry, col_w[SORT_PATH] - S(16), a->row_h, r->cmd,
                    is_sel ? COL_TEXT : COL_TEXT_SEC, false);
        }
    }

    /* Process list scrollbar intentionally hidden to match NSH apps (wheel & keys still scroll). */
    a->rc_scrollbar = (rect_t){ 0, 0, 0, 0 };
    a->rc_sb_thumb  = (rect_t){ 0, 0, 0, 0 };

    /* ---- 4. Bottom Selected-Process Inspector ---- */
    int32_t fy = tbl_y + tbl_h + S(12);
    int32_t foot_r = S(12);
    dui_draw_rrect_fill(g, pad, fy, W - 2 * pad, foot_h, foot_r, COL_CARD);
    dui_draw_rrect_outline(g, pad, fy, W - 2 * pad, foot_h, foot_r, 1, COL_BORDER);

    if (sel != NULL) {
        char hb[32], sb[32], tb[32], rt[32], line1[200], line2[320];
        fmt_bytes(sel->heap_bytes, hb, sizeof(hb));
        fmt_bytes(sel->shm_bytes, sb, sizeof(sb));
        fmt_bytes(sel->total_bytes, tb, sizeof(tb));
        fmt_duration(sel->uptime_sec, rt, sizeof(rt));
        uint32_t ram_x100 = (a->mem_managed > 0)
                ? (uint32_t)((sel->total_bytes * 10000ull) / a->mem_managed) : 0u;

        int32_t badge_w = S(88);
        int32_t badge_h = S(30);
        dui_draw_rrect_fill(g, pad + S(16), fy + S(12), badge_w, badge_h, S(8), kind_bg_color(sel->kind));
        draw_text_c(a, 18, pad + S(16), fy + S(12), badge_w, badge_h, kind_label(sel->kind),
                kind_color(sel->kind), true);

        if (sel->is_nsh_app) {
            snprintf(line1, sizeof(line1),
                    "%s  NSH #%u (Host PID %d) · %u win · C%u · %s · Up %s",
                    sel->name, sel->nsh_inst_id, (int)sel->pid, sel->surfaces,
                    sel->core, state_label(sel->state), rt);
        } else {
            snprintf(line1, sizeof(line1),
                    "%s  PID %d · PPID %d · UID %d · C%u · %s · Up %s",
                    sel->name, (int)sel->pid, (int)sel->ppid, (int)sel->uid,
                    sel->core, state_label(sel->state), rt);
        }
        draw_text_l(a, 21, pad + S(116), fy + S(12), W - 2 * pad - S(440), badge_h, line1, COL_TEXT, true);

        snprintf(line1, sizeof(line1), "Total %s (%u.%02u%%)",
                tb, ram_x100 / 100u, ram_x100 % 100u);
        draw_text_r(a, 20, W - pad - S(316), fy + S(12), S(300), badge_h, line1, kind_color(sel->kind), true);

        snprintf(line2, sizeof(line2), "Path: %s", sel->cmd);
        draw_text_l(a, 19, pad + S(16), fy + S(52), W - 2 * pad - S(390), S(28), line2, COL_TEXT_SEC, false);

        snprintf(line1, sizeof(line1), "Heap %s · SHM %s", hb, sb);
        draw_text_r(a, 19, W - pad - S(368), fy + S(52), S(352), S(28), line1, COL_TEXT_SEC, false);
    } else {
        draw_text_l(a, 20, pad + S(16), fy, W - 2 * pad - S(32), foot_h,
                "Select a process to inspect its path, Heap/SHM breakdown, and controls.",
                COL_TEXT_MUTED, false);
    }
}
#undef S

/* ---- surface resize & interaction ----------------------------------------- */

static void resize_surface(app_t* a, uint32_t nw, uint32_t nh) {
    if (nw < 240u) nw = 240u;
    if (nh < 160u) nh = 160u;
    if (nw == a->surf.width && nh == a->surf.height) return;

    desk_surface_t next;
    memset(&next, 0, sizeof(next));
    if (desk_surface_create(a->conn, nw, nh, 0u, &next) != DESK_OK)
        return;
    if (desk_win_set_surface(a->conn, a->win_id, next.id) == DESK_OK) {
        desk_surface_destroy(a->conn, &a->surf);
        a->surf = next;
        a->w = (int32_t)nw;
        a->h = (int32_t)nh;
        gfx_init(&a->g, a->surf.pixels, a->surf.width, a->surf.height, a->surf.stride);
        a->in_flight = false;
        a->dirty = true;
    } else {
        desk_surface_destroy(a->conn, &next);
    }
}

static void set_status(app_t* a, const char* msg, uint32_t color) {
    snprintf(a->status_msg, sizeof(a->status_msg), "%s", msg);
    a->status_color = color;
    a->status_until_ms = now_ms() + 3000u;
    a->dirty = true;
}

static void ensure_selected_visible(app_t* a) {
    int prev_scroll = a->scroll_y;
    for (int i = 0; i < a->view_count; i++) {
        if (row_key(&a->all_rows[a->view_idx[i]]) == a->selected_key) {
            int32_t y0 = i * a->row_h;
            int32_t y1 = y0 + a->row_h;
            if (y0 < a->scroll_y) a->scroll_y = y0;
            else if (y1 > a->scroll_y + a->rc_table_body.h)
                a->scroll_y = y1 - a->rc_table_body.h;
            if (a->scroll_y < 0) a->scroll_y = 0;
            if (a->scroll_y > a->max_scroll_y) a->scroll_y = a->max_scroll_y;
            (void)prev_scroll;
            return;
        }
    }
}

static void move_selection(app_t* a, int delta) {
    if (a->view_count <= 0) return;
    int cur = 0;
    for (int i = 0; i < a->view_count; i++) {
        if (row_key(&a->all_rows[a->view_idx[i]]) == a->selected_key) {
            cur = i;
            break;
        }
    }
    int next = cur + delta;
    if (next < 0) next = 0;
    if (next >= a->view_count) next = a->view_count - 1;
    a->selected_key = row_key(&a->all_rows[a->view_idx[next]]);
    ensure_selected_visible(a);
    a->dirty = true;
}

static void handle_click(app_t* a, int32_t lx, int32_t ly) {
    /* Filter tabs */
    for (int i = 0; i < FILTER_COUNT; i++) {
        if (pt_in(&a->rc_tabs[i], lx, ly)) {
            if (a->filter != (filter_tab_t)i) {
                a->filter = (filter_tab_t)i;
                a->scroll_y = 0;
                rebuild_view(a);
                a->dirty = true;
            }
            return;
        }
    }

    /* Pause / Live button */
    if (pt_in(&a->rc_pause_btn, lx, ly)) {
        a->paused = !a->paused;
        if (!a->paused) {
            sample_system(a);
            a->last_sample_ms = now_ms();
        }
        a->dirty = true;
        return;
    }

    /* End Process button */
    if (pt_in(&a->rc_kill_btn, lx, ly)) {
        const row_t* sel = find_selected_row(a);
        if (sel == NULL) return;
        if (is_protected_proc(sel, a->self_pid)) {
            set_status(a, "Protected system process", COL_ORANGE);
            return;
        }
        char pname[48];
        snprintf(pname, sizeof(pname), "%s", sel->name);
        if (sel->is_nsh_app) {
            uint32_t inst_id = sel->nsh_inst_id;
            int qfd = open("/tmp/nsh.queue", O_WRONLY | O_CREAT | O_APPEND, 0644);
            if (qfd >= 0) {
                char qcmd[48];
                int qlen = snprintf(qcmd, sizeof(qcmd), "close\t%u\n", inst_id);
                ssize_t nw = write(qfd, qcmd, (size_t)qlen);
                close(qfd);
                if (nw == qlen) {
                    char msg[96];
                    snprintf(msg, sizeof(msg), "Ended NSH app %s (#%u)", pname, inst_id);
                    set_status(a, msg, COL_GREEN);
                    return;
                }
            }
            set_status(a, "Failed to close NSH app", COL_RED);
            return;
        }
        int32_t pid = sel->pid;
        if (kill(pid, SYS_SIG_KILL) == 0) {
            char msg[96];
            snprintf(msg, sizeof(msg), "Ended %s (PID %d)", pname, (int)pid);
            set_status(a, msg, COL_GREEN);
            sample_system(a);
            a->last_sample_ms = now_ms();
        } else {
            set_status(a, "Failed to end process", COL_RED);
        }
        return;
    }

    /* Sortable column headers */
    for (int c = 0; c < SORT_COUNT; c++) {
        if (pt_in(&a->rc_col_hdr[c], lx, ly)) {
            if (a->sort_col == (sort_col_t)c) {
                a->sort_desc = !a->sort_desc;
            } else {
                a->sort_col = (sort_col_t)c;
                a->sort_desc = (c == SORT_CPU || c == SORT_HEAP || c == SORT_SHM || c == SORT_TOTAL);
            }
            rebuild_view(a);
            a->dirty = true;
            return;
        }
    }

    /* Scrollbar thumb/track (only active while the overlay scrollbar is visible) */
    if (a->max_scroll_y > 0 && a->rc_sb_thumb.h > 0 && pt_in(&a->rc_scrollbar, lx, ly)) {
        if (pt_in(&a->rc_sb_thumb, lx, ly)) {
            a->dragging_sb = true;
            a->sb_drag_off = ly - a->rc_sb_thumb.y;
        } else {
            int32_t rel = ly - a->rc_scrollbar.y - a->rc_sb_thumb.h / 2;
            int32_t span = a->rc_scrollbar.h - a->rc_sb_thumb.h;
            if (span > 0) {
                a->scroll_y = (int32_t)(((int64_t)rel * a->max_scroll_y) / span);
                if (a->scroll_y < 0) a->scroll_y = 0;
                if (a->scroll_y > a->max_scroll_y) a->scroll_y = a->max_scroll_y;
            }
            a->dragging_sb = true;
            a->sb_drag_off = a->rc_sb_thumb.h / 2;
        }
        a->dirty = true;
        return;
    }

    /* Table rows */
    if (pt_in(&a->rc_table_body, lx, ly) && a->row_h > 0) {
        int idx = (ly - a->rc_table_body.y + a->scroll_y) / a->row_h;
        if (idx >= 0 && idx < a->view_count) {
            a->selected_key = row_key(&a->all_rows[a->view_idx[idx]]);
            a->dirty = true;
        }
    }
}

static void handle_event(app_t* a, desk_event_t* ev) {
    switch (ev->hdr.type) {
    case DESK_EVT_WIN_CONFIGURE:
        a->conf = ev->u.win_configure.conf;
        if (a->conf.width > 0 && a->conf.height > 0)
            resize_surface(a, a->conf.width, a->conf.height);
        break;
    case DESK_EVT_WIN_CLOSE:
        a->close_req = true;
        break;
    case DESK_EVT_FRAME_DONE:
        if (ev->u.frame_done.win_id == a->win_id)
            a->in_flight = false;
        break;
    case DESK_EVT_THEME_CHANGED:
        apply_theme(a);
        break;
    case DESK_EVT_POINTER_MOTION:
        if (ev->u.pointer_motion.win_id == a->win_id) {
            int32_t lx = ev->u.pointer_motion.x - a->conf.x;
            int32_t ly = ev->u.pointer_motion.y - a->conf.y;
            a->ptr_x = lx;
            a->ptr_y = ly;
            if (a->dragging_sb && a->max_scroll_y > 0) {
                int32_t span = a->rc_scrollbar.h - a->rc_sb_thumb.h;
                if (span > 0) {
                    int32_t rel = ly - a->rc_scrollbar.y - a->sb_drag_off;
                    a->scroll_y = (int32_t)(((int64_t)rel * a->max_scroll_y) / span);
                    if (a->scroll_y < 0) a->scroll_y = 0;
                    if (a->scroll_y > a->max_scroll_y) a->scroll_y = a->max_scroll_y;
                }
                a->dirty = true;
            } else {
                int nhov = -1;
                if (pt_in(&a->rc_table_body, lx, ly) && a->row_h > 0) {
                    int idx = (ly - a->rc_table_body.y + a->scroll_y) / a->row_h;
                    if (idx >= 0 && idx < a->view_count) nhov = idx;
                }
                bool nsb = (a->max_scroll_y > 0) && pt_in(&a->rc_scrollbar, lx, ly);
                if (nhov != a->hover_row || nsb != a->sb_hover) {
                    a->hover_row = nhov;
                    a->sb_hover = nsb;
                    a->dirty = true;
                }
            }
        }
        break;
    case DESK_EVT_POINTER_LEAVE:
        if (a->hover_row != -1 || a->sb_hover) {
            a->hover_row = -1;
            a->sb_hover = false;
            a->dirty = true;
        }
        break;
    case DESK_EVT_POINTER_BUTTON:
        if (ev->u.pointer_button.win_id == a->win_id &&
                (ev->u.pointer_button.button & DESK_BTN_LEFT)) {
            int32_t lx = ev->u.pointer_button.x - a->conf.x;
            int32_t ly = ev->u.pointer_button.y - a->conf.y;
            a->ptr_x = lx;
            a->ptr_y = ly;
            if (ev->u.pointer_button.buttons & DESK_BTN_LEFT) {
                handle_click(a, lx, ly);
            } else if (a->dragging_sb) {
                a->dragging_sb = false;
                a->sb_until_ms = now_ms() + 1200u;
                a->dirty = true;
            }
        }
        break;
    case DESK_EVT_POINTER_AXIS:
        if (ev->u.pointer_axis.win_id == a->win_id &&
                ev->u.pointer_axis.axis == DESK_AXIS_VERTICAL &&
                a->max_scroll_y > 0) {
            /* Match NSH wheel direction: value > 0 scrolls down (+offset), value < 0 scrolls up (-offset) */
            int32_t step = (ev->u.pointer_axis.value * a->row_h * 2) / DESK_AXIS_UNIT;
            if (step == 0) step = ev->u.pointer_axis.value > 0 ? a->row_h : -a->row_h;
            a->scroll_y += step;
            if (a->scroll_y < 0) a->scroll_y = 0;
            if (a->scroll_y > a->max_scroll_y) a->scroll_y = a->max_scroll_y;
            a->dirty = true;
        }
        break;
    case DESK_EVT_KEY_PRESS:
        if (ev->u.key.win_id == a->win_id) {
            switch (ev->u.key.keycode) {
            case DESK_KEY_UP:       move_selection(a, -1); break;
            case DESK_KEY_DOWN:     move_selection(a, 1); break;
            case DESK_KEY_PAGEUP:   move_selection(a, -8); break;
            case DESK_KEY_PAGEDOWN: move_selection(a, 8); break;
            case DESK_KEY_SPACE:
                a->paused = !a->paused;
                a->dirty = true;
                break;
            case DESK_KEY_R:
                sample_system(a);
                a->last_sample_ms = now_ms();
                break;
            default:
                break;
            }
        }
        break;
    case DESK_EVT_DISPLAY_CHANGED:
        if (ev->u.display_changed.scale >= 250u && a->disp_scale != ev->u.display_changed.scale) {
            a->disp_scale = ev->u.display_changed.scale;
            a->dirty = true;
        }
        break;
    default:
        break;
    }
}

int main(void) {
    static app_t a;
    memset(&a, 0, sizeof(a));
    a.self_pid = getpid();
    a.filter = FILTER_ALL;
    a.sort_col = SORT_TOTAL;
    a.sort_desc = true;
    a.hover_row = -1;
    a.row_h = 34;

    apply_theme(&a);
    dui_font_init();
    a.font_ui = dui_font_role(DUI_FONT_ROLE_UI);
    a.font_mono = dui_font_role(DUI_FONT_ROLE_MONO);

    for (int attempt = 0; attempt < 50 && a.conn == NULL; attempt++) {
        a.conn = desk_connect(DESK_DEV_PATH);
        if (a.conn == NULL) usleep(100000);
    }
    if (a.conn == NULL) {
        fprintf(stderr, "taskmgr: failed to connect %s\n", DESK_DEV_PATH);
        return -1;
    }

    a.disp_scale = 2000u;
    desk_display_t disp;
    memset(&disp, 0, sizeof(disp));
    uint32_t init_w = INIT_W;
    uint32_t init_h = INIT_H;
    if (desk_get_display(a.conn, 0u, &disp) == DESK_OK) {
        if (disp.scale >= 250u) a.disp_scale = disp.scale;
        int32_t sw = tm_scale_px(&a, INIT_W);
        int32_t sh = tm_scale_px(&a, INIT_H);
        int32_t pad_w = tm_scale_px(&a, 48);
        int32_t pad_h = tm_scale_px(&a, 300); /* menubar + titlebar + dock + margin */
        int32_t min_w = tm_scale_px(&a, 720); /* 360 pt */
        int32_t min_h = tm_scale_px(&a, 520); /* 260 pt */
        if (disp.width > (uint32_t)pad_w + 160u && sw > (int32_t)disp.width - pad_w)
            sw = (int32_t)disp.width - pad_w;
        if (disp.height > (uint32_t)pad_h + 160u && sh > (int32_t)disp.height - pad_h)
            sh = (int32_t)disp.height - pad_h;
        if (sw < min_w && (int32_t)disp.width > min_w) sw = min_w;
        if (sh < min_h && (int32_t)disp.height > min_h) sh = min_h;
        if (sw < 240) sw = 240;
        if (sh < 180) sh = 180;
        init_w = (uint32_t)sw;
        init_h = (uint32_t)sh;
    }

    int32_t st = desk_surface_create(a.conn, init_w, init_h, 0u, &a.surf);
    if (st != DESK_OK) {
        fprintf(stderr, "taskmgr: surface_create failed (%d)\n", (int)st);
        desk_disconnect(a.conn);
        return -1;
    }
    a.w = (int32_t)a.surf.width;
    a.h = (int32_t)a.surf.height;
    gfx_init(&a.g, a.surf.pixels, a.surf.width, a.surf.height, a.surf.stride);

    st = desk_win_create(a.conn, &a.surf, DESK_WIN_TYPE_NORMAL,
            DESK_WIN_FLAG_DECORATED | DESK_WIN_FLAG_RESIZABLE |
            DESK_WIN_FLAG_MAXIMIZABLE | DESK_WIN_FLAG_MINIMIZABLE |
            DESK_WIN_FLAG_TAKE_FOCUS,
            -1, -1, "Task Manager", "taskmgr", &a.conf);
    if (st != DESK_OK) {
        fprintf(stderr, "taskmgr: win_create failed (%d)\n", (int)st);
        desk_surface_destroy(a.conn, &a.surf);
        desk_disconnect(a.conn);
        return -1;
    }
    a.win_id = a.conf.win_id;
    apply_theme(&a);
    desk_win_set_size_hints(a.conn, a.win_id,
            tm_scale_px(&a, 720), tm_scale_px(&a, 520), 0, 0, 0, 0);
    if (a.conf.width > 0 && a.conf.height > 0 &&
            ((uint32_t)a.conf.width != a.surf.width || (uint32_t)a.conf.height != a.surf.height))
        resize_surface(&a, (uint32_t)a.conf.width, (uint32_t)a.conf.height);

    if (desk_win_show(a.conn, a.win_id, true) != DESK_OK) {
        desk_win_destroy(a.conn, a.win_id);
        desk_surface_destroy(a.conn, &a.surf);
        desk_disconnect(a.conn);
        return -1;
    }

    sample_system(&a);
    a.last_sample_ms = now_ms();
    a.dirty = true;

    while (!a.quit) {
        uint32_t now = now_ms();
        if (!a.paused && (now - a.last_sample_ms >= 1000u)) {
            sample_system(&a);
            a.last_sample_ms = now;
        }
        if (a.status_msg[0] != 0 && now >= a.status_until_ms) {
            a.status_msg[0] = 0;
            a.dirty = true;
        }
        if (a.sb_until_ms != 0 && now >= a.sb_until_ms) {
            a.sb_until_ms = 0;
            a.dirty = true;
        }

        if (a.dirty && !a.in_flight && (now - a.last_commit_ms >= 16u)) {
            draw_app(&a);
            st = desk_surface_commit(a.conn, &a.surf, NULL, 0);
            if (st == DESK_OK) {
                a.in_flight = true;
                a.dirty = false;
                a.last_commit_ms = now;
            }
        }

        if (a.close_req) {
            desk_win_destroy(a.conn, a.win_id);
            desk_surface_destroy(a.conn, &a.surf);
            break;
        }

        desk_event_t ev;
        int r = desk_wait_event(a.conn, &ev, 30);
        if (r == 1) {
            handle_event(&a, &ev);
            while (desk_peek_event(a.conn, &ev))
                handle_event(&a, &ev);
        } else if (r < 0) {
            usleep(10000);
        }
    }

    desk_disconnect(a.conn);
    return 0;
}
