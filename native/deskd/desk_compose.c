/* desk_compose.c — Compositor, decorations, backdrop blur, animations, and damage flush. */
#include "desk_internal.h"

/* Off-lock compositing snapshot: compose_damage() snapshots the window array,
 * cursor state, and damage rects under g_lock, then unlocks g_lock for the
 * entire pixel compositing + blur + rotation + display-sync pass so input
 * threads (mouse/kbd/touch) never block on software compositing. Any titlebar
 * or resize snapshot buffer retired while composing is deferred until compose
 * finishes and g_lock is re-acquired. */
#define COMP_DEFERRED_FREE_MAX 64
typedef struct {
    bool active;
    int32_t ptr_x, ptr_y;
    bool cursor_draw;
    uint32_t cursor_id;
    int32_t widget_hover_id;
    bool widget_close_hover;
    int32_t widget_close_id;
} comp_snap_t;

typedef struct {
    int32_t shm_id;
    void*   ptr;
    bool    gpu_dma;
} comp_deferred_shm_t;

/* Compact dynamic active-only compositor snapshots: saves ~175 KiB static .bss
 * and copies only active windows/surfaces/subsurfaces (~3 KiB vs 175.5 KiB)
 * using ARM64 NEON memcpy on every frame. */
static win_t*              g_comp_wins        = NULL;
static int                 g_comp_wins_cap    = 0;
static int                 g_comp_win_n       = 0;
static surface_t*          g_comp_surfaces    = NULL;
static int                 g_comp_surfaces_cap = 0;
static int                 g_comp_surf_n      = 0;
static subsurface_t*       g_comp_subsurfaces = NULL;
static int                 g_comp_subs_cap    = 0;
static int                 g_comp_sub_n       = 0;
static comp_snap_t         g_comp_snap;
static void*               g_comp_deferred_frees[COMP_DEFERRED_FREE_MAX];
static int                 g_comp_deferred_n = 0;
static comp_deferred_shm_t g_comp_deferred_shms[COMP_DEFERRED_FREE_MAX];
static int                 g_comp_deferred_shm_n = 0;
uint64_t                   g_live_blur_last_us = 0;

static bool comp_ensure_snap_caps(int n_win, int n_surf, int n_sub) {
    if (n_win > g_comp_wins_cap) {
        int cap = g_comp_wins_cap ? g_comp_wins_cap : 16;
        while (cap < n_win) cap *= 2;
        if (cap > MAX_WINDOWS) cap = MAX_WINDOWS;
        win_t* p = (win_t*)realloc(g_comp_wins, (size_t)cap * sizeof(win_t));
        if (p == NULL) return false;
        g_comp_wins = p;
        g_comp_wins_cap = cap;
    }
    if (n_surf > g_comp_surfaces_cap) {
        int cap = g_comp_surfaces_cap ? g_comp_surfaces_cap : 16;
        while (cap < n_surf) cap *= 2;
        if (cap > MAX_SURFACES) cap = MAX_SURFACES;
        surface_t* p = (surface_t*)realloc(g_comp_surfaces, (size_t)cap * sizeof(surface_t));
        if (p == NULL) return false;
        g_comp_surfaces = p;
        g_comp_surfaces_cap = cap;
    }
    if (n_sub > g_comp_subs_cap) {
        int cap = g_comp_subs_cap ? g_comp_subs_cap : 8;
        while (cap < n_sub) cap *= 2;
        if (cap > MAX_SUBSURFACES) cap = MAX_SUBSURFACES;
        subsurface_t* p = (subsurface_t*)realloc(g_comp_subsurfaces, (size_t)cap * sizeof(subsurface_t));
        if (p == NULL) return false;
        g_comp_subsurfaces = p;
        g_comp_subs_cap = cap;
    }
    return true;
}

static void comp_defer_or_free(void* p) {
    if (p == NULL) return;
    if (g_comp_snap.active && g_comp_deferred_n < COMP_DEFERRED_FREE_MAX) {
        g_comp_deferred_frees[g_comp_deferred_n++] = p;
        return;
    }
    free(p);
}

void comp_defer_or_shm_free(int32_t shm_id, void* p, bool gpu_dma) {
    if (p == NULL && shm_id <= 0) return;
    if (g_comp_snap.active && g_comp_deferred_shm_n < COMP_DEFERRED_FREE_MAX) {
        comp_deferred_shm_t* e = &g_comp_deferred_shms[g_comp_deferred_shm_n++];
        e->shm_id = shm_id;
        e->ptr = p;
        e->gpu_dma = gpu_dma;
        return;
    }
    if (gpu_dma) {
        if (p != NULL) g2d_shm_free(p);
        if (shm_id > 0) shmctl(shm_id, IPC_RMID, NULL);
    } else {
        shm_free(shm_id, p);
    }
}

static void comp_drain_deferred_frees_locked(void) {
    for (int i = 0; i < g_comp_deferred_n; i++) {
        free(g_comp_deferred_frees[i]);
        g_comp_deferred_frees[i] = NULL;
    }
    g_comp_deferred_n = 0;
    for (int i = 0; i < g_comp_deferred_shm_n; i++) {
        comp_deferred_shm_t* e = &g_comp_deferred_shms[i];
        if (e->gpu_dma) {
            if (e->ptr != NULL) g2d_shm_free(e->ptr);
            if (e->shm_id > 0) shmctl(e->shm_id, IPC_RMID, NULL);
        } else {
            shm_free(e->shm_id, e->ptr);
        }
    }
    g_comp_deferred_shm_n = 0;
}

static surface_t* comp_find_surface(int32_t id) {
    if (id <= 0) return NULL;
    if (g_comp_snap.active) {
        for (int i = 0; i < g_comp_surf_n; i++) {
            if (g_comp_surfaces[i].id == id)
                return &g_comp_surfaces[i];
        }
        return NULL;
    }
    for (int i = 0; i < MAX_SURFACES; i++) {
        if (g_srv.surfaces[i].used && g_srv.surfaces[i].id == id)
            return &g_srv.surfaces[i];
    }
    return NULL;
}

/* ---- compositor ------------------------------------------------------------ */

/* Effective compositor corner radius for a window.
 * In single-app MOBILE / KIOSK mode, undecorated NORMAL app windows fill the
 * viewport edge-to-edge without desktop window chrome (no rounded-corner clip,
 * no outer/inner border, no drop shadow); physical display corner rounding, if
 * any, is handled uniformly by mask_shape(). Popups/overlays keep their radius. */
static inline int32_t win_effective_corner(const win_t* w) {
    if (w == NULL)
        return 0;
    if (w->type == DESK_WIN_TYPE_NORMAL && !is_decorated(w) &&
            (g_wm_policy.mode == DESK_WM_POLICY_MOBILE ||
             g_wm_policy.mode == DESK_WM_POLICY_KIOSK)) {
        return 0;
    }
    return (int32_t)w->backdrop_corner;
}

/* Everything a window paints: its frame and shadow when decorated. */
void win_extent(const win_t* w, desk_rect_t* r) {
    if (desk_anim_is_genie(&w->anim)) {
        desk_anim_genie_bounds(&w->anim, NULL, NULL, NULL, r);
        return;
    }
    if (desk_anim_is_zoom(&w->anim)) {
        desk_rect_t vr;
        desk_anim_zoom_rect(&w->anim, &vr);
        int32_t blur = (is_decorated(w) ||
                (w->type == DESK_WIN_TYPE_NORMAL && win_effective_corner(w) > 0))
                ? (g_th.shadow_blur > 0 ? g_th.shadow_blur : 0) : 0;
        int32_t dy = (blur > 0) ? g_th.shadow_dy : 0;
        r->x = vr.x - blur;
        r->y = vr.y - blur + (dy < 0 ? dy : 0);
        r->w = vr.w + 2 * blur;
        r->h = vr.h + 2 * blur + (dy < 0 ? -dy : dy);
        return;
    }
    if (!is_decorated(w)) {
        if (w->type == DESK_WIN_TYPE_NORMAL && win_effective_corner(w) > 0) {
            int32_t blur = g_th.shadow_blur > 0 ? g_th.shadow_blur : 0;
            int32_t dy = g_th.shadow_dy;
            r->x = w->x - blur;
            r->y = w->y - blur + (dy < 0 ? dy : 0);
            r->w = w->w + 2 * blur;
            r->h = w->h + 2 * blur + (dy < 0 ? -dy : dy);
        } else {
            r->x = w->x; r->y = w->y; r->w = w->w; r->h = w->h;
        }
    } else {
        int32_t blur = g_th.shadow_blur > 0 ? g_th.shadow_blur : 0;
        int32_t dy = g_th.shadow_dy;
        r->x = w->x - WIN_BORDER - blur;
        r->y = w->y - TITLE_H - blur + (dy < 0 ? dy : 0);
        r->w = w->w + 2 * WIN_BORDER + 2 * blur;
        r->h = w->h + TITLE_H + WIN_BORDER + 2 * blur + (dy < 0 ? -dy : dy);
    }
    if (!desk_anim_is_identity(&w->anim)) {
        desk_rect_t vr;
        desk_anim_visual_rect(&w->anim, r, &vr);
        *r = vr;
    }
    if (win_has_widget_bar(w)) {
        desk_widget_layout_t wlo;
        widget_bar_layout_for(w, &wlo);
        int32_t x0 = i_min(r->x, wlo.damage.x);
        int32_t y0 = i_min(r->y, wlo.damage.y);
        int32_t x1 = i_max(r->x + r->w, wlo.damage.x + wlo.damage.w);
        int32_t y1 = i_max(r->y + r->h, wlo.damage.y + wlo.damage.h);
        r->x = x0; r->y = y0; r->w = x1 - x0; r->h = y1 - y0;
    }
}

void damage_win(const win_t* w) {
    if (w == NULL || (!w->mapped && !desk_anim_is_genie(&w->anim))) return;
    desk_rect_t r;
    win_extent(w, &r);
    damage_rect(r.x, r.y, r.w, r.h);
}

/* The anti-aliased 36x36 cursor sprite + soft drop shadow extent. */
#define CURSOR_W 36
#define CURSOR_H 36

void damage_cursor(int32_t x, int32_t y) {
    damage_rect(x - 20, y - 20, CURSOR_W + 20, CURSOR_H + 20);
}

/* Any visible decorated window's traffic lights follow the pointer (active or
 * inactive hover illumination, glyph reveal, and press-and-release feedback). */
void update_widget_hover(int32_t x, int32_t y) {
    win_t* new_hover = NULL;
    bool new_close = false;

    if (g_widget_close_win != NULL && win_has_widget_bar(g_widget_close_win)) {
        desk_widget_layout_t lo;
        widget_bar_layout_for(g_widget_close_win, &lo);
        new_hover = g_widget_close_win;
        new_close = (desk_widget_hit_bar(&lo, x, y) == DESK_WIDGET_HIT_CLOSE);
    } else if (g_dragging && g_drag_win != NULL && win_has_widget_bar(g_drag_win)) {
        new_hover = g_drag_win;
        new_close = false;
    } else {
        hit_t h = hit_at(x, y);
        if (h.win != NULL && win_has_widget_bar(h.win)) {
            new_hover = h.win;
            new_close = (h.part == HIT_WIDGET_CLOSE);
        } else if (g_widget_hover_win != NULL && win_has_widget_bar(g_widget_hover_win) &&
                (h.win == NULL || h.win->type == DESK_WIN_TYPE_DESKTOP)) {
            desk_widget_layout_t lo;
            widget_bar_layout_for(g_widget_hover_win, &lo);
            int wh = desk_widget_hit_bar(&lo, x, y);
            if (wh != DESK_WIDGET_HIT_NONE) {
                new_hover = g_widget_hover_win;
                new_close = (wh == DESK_WIDGET_HIT_CLOSE);
            }
        }
    }

    if (new_hover != g_widget_hover_win) {
        if (g_widget_hover_win != NULL)
            damage_widget_bar(g_widget_hover_win);
        g_widget_hover_win = new_hover;
        g_widget_close_hover = new_close;
        if (g_widget_hover_win != NULL)
            damage_widget_bar(g_widget_hover_win);
    } else if (new_close != g_widget_close_hover) {
        g_widget_close_hover = new_close;
        if (g_widget_hover_win != NULL)
            damage_widget_bar(g_widget_hover_win);
    }
}

void damage_title_hover(int32_t x, int32_t y) {
    if (g_tl_press_win != NULL && g_tl_press_win->used && g_tl_press_win->mapped &&
            is_decorated(g_tl_press_win)) {
        win_t* pw = g_tl_press_win;
        damage_rect(pw->x - WIN_BORDER, pw->y - TITLE_H, pw->w + 2 * WIN_BORDER, TITLE_H);
    }
    hit_t h = hit_at(x, y);
    win_t* w = h.win;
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
    if (sa == 255u) return src | 0xFF000000u;
    uint32_t da = dst >> 24;
    uint32_t inv = 255u - sa;
    uint32_t sr = (src >> 16) & 0xFFu, sg = (src >> 8) & 0xFFu, sb = src & 0xFFu;
    uint32_t dr = (dst >> 16) & 0xFFu, dg = (dst >> 8) & 0xFFu, db = dst & 0xFFu;
    if (da == 255u) {
        uint32_t r = sr * sa + dr * inv + 128u; r = (r + (r >> 8)) >> 8;
        uint32_t g = sg * sa + dg * inv + 128u; g = (g + (g >> 8)) >> 8;
        uint32_t b = sb * sa + db * inv + 128u; b = (b + (b >> 8)) >> 8;
        return 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    uint32_t dw = da * inv + 128u; dw = (dw + (dw >> 8)) >> 8;
    uint32_t out_a = sa + dw;
    if (out_a == 0u) return 0u;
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

void set_clip(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    g_clip_x0 = x0; g_clip_y0 = y0; g_clip_x1 = x1; g_clip_y1 = y1;
    dui_draw_set_clip(x0, y0, x1 - x0, y1 - y0);
}

static bool clip_touches(int32_t x, int32_t y, int32_t w, int32_t h) {
    return x < g_clip_x1 && x + w > g_clip_x0 && y < g_clip_y1 && y + h > g_clip_y0;
}

void fill_clipped(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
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

bool pointer_in_rect(const desk_rect_t* r) {
    if (g_lock_win != NULL)
        return false;
    return g_ptr_x >= r->x && g_ptr_x < r->x + r->w &&
           g_ptr_y >= r->y && g_ptr_y < r->y + r->h;
}

static bool pointer_in_tl_group(const win_t* w) {
    if (g_lock_win != NULL || g_ptr_y < w->y - TITLE_H || g_ptr_y >= w->y)
        return false;
    int32_t x0 = 0x7FFFFFFF, x1 = -0x7FFFFFFF;
    for (int k = 0; k < 3; k++) {
        desk_rect_t br;
        button_rect(w, k_tl_parts[k], &br);
        if (br.x < x0) x0 = br.x;
        if (br.x + br.w > x1) x1 = br.x + br.w;
    }
    return g_ptr_x >= x0 && g_ptr_x < x1;
}

bool button_enabled(const win_t* w, int part) {
    if (part == HIT_MAXIMIZE)
        return (w->flags & DESK_WIN_FLAG_MAXIMIZABLE) != 0;
    if (part == HIT_MINIMIZE)
        return (w->flags & DESK_WIN_FLAG_MINIMIZABLE) != 0;
    return true;
}

static float tl_sd_segment(float px, float py, float ax, float ay, float bx, float by) {
    float pax = px - ax, pay = py - ay;
    float bax = bx - ax, bay = by - ay;
    float denom = bax * bax + bay * bay;
    float h = denom > 1e-6f ? d_clamp((pax * bax + pay * bay) / denom, 0.0f, 1.0f) : 0.0f;
    float dx = pax - bax * h;
    float dy = pay - bay * h;
    return __builtin_sqrtf(dx * dx + dy * dy);
}

/* Half-plane intersection SDF for a right isosceles triangle inside the
 * macOS green zoom button (opposed diagonal triangles: ↗↙ or ↘↖). */
static float tl_sd_corner_tri(float x, float y, float x0, float y0, float x1, float y1,
        float x2, float y2) {
    float e0x = x1 - x0, e0y = y1 - y0;
    float e1x = x2 - x1, e1y = y2 - y1;
    float e2x = x0 - x2, e2y = y0 - y2;
    float v0x = x - x0, v0y = y - y0;
    float v1x = x - x1, v1y = y - y1;
    float v2x = x - x2, v2y = y - y2;

    /* Winding-independent edge distances */
    float d0 = tl_sd_segment(x, y, x0, y0, x1, y1);
    float d1 = tl_sd_segment(x, y, x1, y1, x2, y2);
    float d2 = tl_sd_segment(x, y, x2, y2, x0, y0);
    float dist = d0 < d1 ? (d0 < d2 ? d0 : d2) : (d1 < d2 ? d1 : d2);

    float c0 = e0x * v0y - e0y * v0x;
    float c1 = e1x * v1y - e1y * v1x;
    float c2 = e2x * v2y - e2y * v2x;
    bool inside = (c0 >= 0.0f && c1 >= 0.0f && c2 >= 0.0f) ||
                  (c0 <= 0.0f && c1 <= 0.0f && c2 <= 0.0f);
    return inside ? -dist : dist;
}

static float tl_glyph_sdf(int part, float lx, float ly, bool maximized) {
    if (part == HIT_CLOSE) {
        float d1 = tl_sd_segment(lx, ly, -2.55f, -2.55f, 2.55f, 2.55f) - 0.68f;
        float d2 = tl_sd_segment(lx, ly, -2.55f,  2.55f, 2.55f, -2.55f) - 0.68f;
        return d1 < d2 ? d1 : d2;
    }
    if (part == HIT_MINIMIZE) {
        return tl_sd_segment(lx, ly, -3.35f, 0.0f, 3.35f, 0.0f) - 0.68f;
    }
    if (!maximized) {
        /* macOS expand: opposed diagonal triangles pointing toward top-left & bottom-right */
        float t1 = tl_sd_corner_tri(lx, ly, -2.75f, -2.75f,  1.25f, -2.75f, -2.75f,  1.25f);
        float t2 = tl_sd_corner_tri(lx, ly,  2.75f,  2.75f, -1.25f,  2.75f,  2.75f, -1.25f);
        return t1 < t2 ? t1 : t2;
    }
    /* macOS restore: inward-pointing diagonal triangles */
    float t1 = tl_sd_corner_tri(lx, ly, -0.35f, -0.35f, -3.45f, -0.35f, -0.35f, -3.45f);
    float t2 = tl_sd_corner_tri(lx, ly,  0.35f,  0.35f,  3.45f,  0.35f,  0.35f,  3.45f);
    return t1 < t2 ? t1 : t2;
}

static float tl_sd_rounded_box(float px, float py, float bx, float by, float r) {
    float qx = __builtin_fabsf(px) - bx + r;
    float qy = __builtin_fabsf(py) - by + r;
    float ox = qx > 0.0f ? qx : 0.0f;
    float oy = qy > 0.0f ? qy : 0.0f;
    float inside = qx > qy ? qx : qy;
    return __builtin_sqrtf(ox * ox + oy * oy) + (inside < 0.0f ? inside : 0.0f) - r;
}

static float caption_glyph_sdf(int part, float lx, float ly, bool maximized) {
    if (part == HIT_CLOSE) {
        float d1 = tl_sd_segment(lx, ly, -4.5f, -4.5f, 4.5f, 4.5f) - 0.48f;
        float d2 = tl_sd_segment(lx, ly, -4.5f,  4.5f, 4.5f, -4.5f) - 0.48f;
        return d1 < d2 ? d1 : d2;
    }
    if (part == HIT_MINIMIZE) {
        return tl_sd_segment(lx, ly, -4.6f, 0.2f, 4.6f, 0.2f) - 0.48f;
    }
    if (!maximized) {
        /* Crisp 1pt hollow square (Windows 11 Fluent maximize) */
        float bx = __builtin_fabsf(lx) - 4.4f;
        float by = __builtin_fabsf(ly) - 4.4f;
        float outer = (bx > by ? bx : by);
        float inner = -((bx > by ? bx : by) + 0.96f);
        return outer > inner ? outer : inner;
    }
    /* Overlapping restore squares */
    float ax = __builtin_fabsf(lx + 0.8f) - 3.6f;
    float ay = __builtin_fabsf(ly - 0.8f) - 3.6f;
    float a_box = ax > ay ? ax : ay;
    float a_ring = a_box > -(a_box + 0.92f) ? a_box : -(a_box + 0.92f);
    float d_top = tl_sd_segment(lx, ly, -1.6f, -4.4f, 4.4f, -4.4f) - 0.46f;
    float d_rgt = tl_sd_segment(lx, ly,  4.4f, -4.4f, 4.4f,  1.6f) - 0.46f;
    float d_back = d_top < d_rgt ? d_top : d_rgt;
    return a_ring < d_back ? a_ring : d_back;
}

static void win_tl_visual_state(const win_t* w, bool* out_hover, int* out_hover_part, int* out_pressed) {
    bool group_hover = false;
    int hovered_part = -1;
    if (g_tl_press_win != NULL) {
        group_hover = (g_tl_press_win == w);
    } else if (pointer_in_tl_group(w)) {
        hit_t hh = hit_at(g_ptr_x, g_ptr_y);
        group_hover = (hh.win == w);
        if (group_hover && (hh.part == HIT_CLOSE || hh.part == HIT_MINIMIZE || hh.part == HIT_MAXIMIZE))
            hovered_part = hh.part;
    }
    int pressed_part = -1;
    if (g_tl_press_win == w) {
        for (int k = 0; k < 3; k++) {
            int part = k_tl_parts[k];
            if (g_tl_press_part == part && button_enabled(w, part)) {
                desk_rect_t hit;
                button_rect(w, part, &hit);
                if (pointer_in_rect(&hit)) {
                    pressed_part = part;
                    hovered_part = part;
                    break;
                }
            }
        }
    }
    *out_hover = group_hover;
    if (out_hover_part != NULL) *out_hover_part = hovered_part;
    *out_pressed = pressed_part;
}

static void draw_caption_or_pill_buttons(const win_t* w, int hovered_part, int pressed_part) {
    bool focused = w->focused;
    bool is_max = (w->state == DESK_WIN_STATE_MAXIMIZED);
    bool is_pill = (g_th.btn_style == 2u);
    int32_t ox = w->x - WIN_BORDER;
    int32_t oy = w->y - TITLE_H;
    int32_t ow = w->w + 2 * WIN_BORDER;
    int32_t oh = w->h + TITLE_H + WIN_BORDER;
    float fw = (float)ow, fh = (float)oh, fr = (float)WIN_RADIUS;
    float gs = (float)scale_tok_px(18) / 10.0f;
    if (gs < 0.7f) gs = 0.7f;

    for (int k = 0; k < 3; k++) {
        int part = g_th.btn_order[k];
        desk_rect_t br;
        button_rect(w, part, &br);
        bool enabled = button_enabled(w, part);
        bool hovered = enabled && (hovered_part == part);
        bool pressed = enabled && (pressed_part == part);

        uint32_t bg = 0u;
        uint32_t fg = focused ? g_th.btn_fg : g_th.btn_fg_inactive;
        if (!enabled) {
            fg = g_th.btn_fg_inactive;
        } else if (part == HIT_CLOSE && (hovered || pressed)) {
            bg = g_th.btn_close_hover_bg;
            if (pressed) {
                uint32_t a = (bg >> 24) & 0xFFu;
                uint32_t r = ((bg >> 16) & 0xFFu) * 4u / 5u;
                uint32_t g = ((bg >> 8) & 0xFFu) * 4u / 5u;
                uint32_t b = (bg & 0xFFu) * 4u / 5u;
                bg = (a << 24) | (r << 16) | (g << 8) | b;
            }
            fg = g_th.btn_close_hover_fg;
        } else if (pressed) {
            bg = g_th.btn_pressed_bg;
        } else if (hovered) {
            bg = g_th.btn_hover_bg;
        }

        uint32_t bg_a = (bg >> 24) & 0xFFu;
        int32_t x0 = i_max2(br.x, g_clip_x0);
        int32_t x1 = i_min2(br.x + br.w, g_clip_x1);
        int32_t y0 = i_max2(br.y, g_clip_y0);
        int32_t y1 = i_min2(br.y + br.h, g_clip_y1);
        float fcx = (float)br.x + (float)br.w * 0.5f;
        float fcy = (float)br.y + (float)br.h * 0.5f;
        float pr = is_pill ? ((float)br.h * 0.42f) : 0.0f;

        for (int32_t py = y0; py < y1; py++) {
            float ly = (float)py + 0.5f - fcy;
            for (int32_t px = x0; px < x1; px++) {
                /* Keep caption/pill hover background strictly inside the window's top rounded corners */
                float wcov = 1.0f;
                if (fr > 0.5f) {
                    float d_win = tl_sd_rounded_box((float)(px - ox) + 0.5f - fw * 0.5f,
                            (float)(py - oy) + 0.5f - fh * 0.5f,
                            fw * 0.5f, fh * 0.5f, fr);
                    wcov = d_clamp(0.5f - d_win, 0.0f, 1.0f);
                    if (wcov <= 0.0f) continue;
                }
                float lx = (float)px + 0.5f - fcx;
                if (bg_a > 0u) {
                    float bcov = wcov;
                    if (is_pill) {
                        float dp = tl_sd_rounded_box(lx, ly, (float)br.w * 0.5f - 0.5f,
                                (float)br.h * 0.5f - 0.5f, pr);
                        bcov *= d_clamp(0.5f - dp, 0.0f, 1.0f);
                    }
                    if (bcov > 0.0f) {
                        uint32_t eff_a = (uint32_t)((float)bg_a * bcov + 0.5f);
                        if (eff_a > 0u)
                            blend_px(px, py, 0xFF000000u | (bg & 0x00FFFFFFu), (eff_a * 256u) / 255u);
                    }
                }
                float gd = caption_glyph_sdf(part, lx / gs, ly / gs, is_max) * gs;
                float gcov = d_clamp(0.5f - gd, 0.0f, 1.0f) * wcov;
                if (!enabled) gcov *= 0.35f;
                if (gcov > 0.0f) {
                    uint32_t ga = (uint32_t)(gcov * 256.0f + 0.5f);
                    blend_px(px, py, 0xFF000000u | (fg & 0x00FFFFFFu), ga);
                }
            }
        }
    }
}

static void draw_traffic_lights_ex(const win_t* w, bool group_hover, int hovered_part, int pressed_part) {
    if (g_th.btn_style == 1u || g_th.btn_style == 2u) {
        draw_caption_or_pill_buttons(w, hovered_part, pressed_part);
        return;
    }
    bool focused = w->focused;
    bool colored_state = focused || group_hover;
    bool mono_tl = g_th.tl_mono;
    float rad = (float)(g_th.tl_d > 0 ? g_th.tl_d : 14) * 0.5f;
    int32_t box = (int32_t)(rad + 2.0f);

    for (int k = 0; k < 3; k++) {
        int part = g_th.btn_order[k];
        int32_t cx, cy;
        button_center(w, part, &cx, &cy);
        bool enabled = button_enabled(w, part);
        bool pressed = enabled && (pressed_part == part);

        uint32_t fill, ring;
        uint32_t glyph_rgb = mono_tl ? (g_th.tl_glyph & 0x00FFFFFFu) : 0x004D0000u;
        float ga = pressed ? 0.94f : 0.84f;
        if (!enabled) {
            fill = g_th.tl_disabled_fill;
            ring = g_th.tl_disabled_ring;
        } else if (!colored_state) {
            fill = g_th.tl_inactive_fill;
            ring = g_th.tl_inactive_ring;
        } else if (pressed) {
            if (mono_tl) {
                uint32_t base = (part == HIT_CLOSE) ? g_th.tl_close
                              : (part == HIT_MINIMIZE) ? g_th.tl_min : g_th.tl_max;
                fill = 0xFF000000u |
                       ((((base >> 16) & 0xFFu) * 3u / 4u) << 16) |
                       ((((base >> 8) & 0xFFu) * 3u / 4u) << 8) |
                       ((base & 0xFFu) * 3u / 4u);
                ring = (part == HIT_CLOSE) ? g_th.tl_close_ring
                     : (part == HIT_MINIMIZE) ? g_th.tl_min_ring : g_th.tl_max_ring;
            } else if (part == HIT_CLOSE) {
                fill = 0xFFBF4942u; ring = 0xFF99342Eu; glyph_rgb = 0x003D0000u;
            } else if (part == HIT_MINIMIZE) {
                fill = 0xFFBF8E22u; ring = 0xFF996F16u; glyph_rgb = 0x00663A00u;
            } else {
                fill = 0xFF1D9730u; ring = 0xFF137522u; glyph_rgb = 0x00004A00u;
            }
        } else {
            if (part == HIT_CLOSE) {
                fill = g_th.tl_close; ring = g_th.tl_close_ring;
                if (!mono_tl) glyph_rgb = 0x004D0000u;
            } else if (part == HIT_MINIMIZE) {
                fill = g_th.tl_min; ring = g_th.tl_min_ring;
                if (!mono_tl) glyph_rgb = 0x00995700u;
                ga = 0.88f;
            } else {
                fill = g_th.tl_max; ring = g_th.tl_max_ring;
                if (!mono_tl) glyph_rgb = 0x00006500u;
                ga = 0.88f;
            }
        }

        float fr = (float)((fill >> 16) & 0xFFu);
        float fg = (float)((fill >> 8) & 0xFFu);
        float fb = (float)(fill & 0xFFu);
        float rr = (float)((ring >> 16) & 0xFFu);
        float rg = (float)((ring >> 8) & 0xFFu);
        float rb = (float)(ring & 0xFFu);

        float gr = (float)((glyph_rgb >> 16) & 0xFFu);
        float gg = (float)((glyph_rgb >> 8) & 0xFFu);
        float gb = (float)(glyph_rgb & 0xFFu);

        int32_t x0 = i_max2(cx - box, g_clip_x0);
        int32_t x1 = i_min2(cx + box + 1, g_clip_x1);
        int32_t y0 = i_max2(cy - box, g_clip_y0);
        int32_t y1 = i_min2(cy + box + 1, g_clip_y1);
        float fcx = (float)cx + 0.5f;
        float fcy = (float)cy + 0.5f;
        bool is_max = (w->state == DESK_WIN_STATE_MAXIMIZED);

        for (int32_t py = y0; py < y1; py++) {
            float ly = (float)py + 0.5f - fcy;
            for (int32_t px = x0; px < x1; px++) {
                float lx = (float)px + 0.5f - fcx;
                float dist = __builtin_sqrtf(lx * lx + ly * ly);
                float d_out = dist - rad;
                float cov = d_clamp(0.5f - d_out, 0.0f, 1.0f);
                if (cov <= 0.0f)
                    continue;

                /* Modern macOS Sonoma/Sequoia subtle matte finish */
                float shade = 1.0f - (ly / rad) * (colored_state && enabled ? 0.028f : 0.015f);
                float cr = d_clamp(fr * shade, 0.0f, 255.0f);
                float cg = d_clamp(fg * shade, 0.0f, 255.0f);
                float cb = d_clamp(fb * shade, 0.0f, 255.0f);

                /* Ultra-delicate top micro-sheen (skip when pressed) */
                if (colored_state && enabled && !pressed && ly < 0.0f) {
                    float rim_t = d_clamp(1.0f - __builtin_fabsf(dist - (rad - 1.25f)) * 0.95f, 0.0f, 1.0f);
                    float up_t = d_clamp(-ly / rad, 0.0f, 1.0f);
                    float spec = rim_t * up_t * 0.045f;
                    cr += (255.0f - cr) * spec;
                    cg += (255.0f - cg) * spec;
                    cb += (255.0f - cb) * spec;
                }

                /* Crisp 0.65px anti-aliased macOS rim ring */
                float ring_t = d_clamp(0.5f + (dist - (rad - 0.72f)), 0.0f, 1.0f);
                if (ring_t > 0.0f) {
                    float ra = ring_t * (colored_state && enabled ? 0.78f : 0.65f);
                    cr = cr + (rr - cr) * ra;
                    cg = cg + (rg - cg) * ra;
                    cb = cb + (rb - cb) * ra;
                }

                /* Smooth SDF-antialiased macOS hover symbol (scaled proportionally to radius) */
                if (group_hover && enabled) {
                    float gs = rad / 7.0f;
                    float gd = tl_glyph_sdf(part, lx / gs, ly / gs, is_max) * gs;
                    float gcov = d_clamp(0.5f - gd, 0.0f, 1.0f) * ga;
                    if (gcov > 0.0f) {
                        cr = cr + (gr - cr) * gcov;
                        cg = cg + (gg - cg) * gcov;
                        cb = cb + (gb - cb) * gcov;
                    }
                }

                uint32_t c_u = 0xFF000000u |
                        ((uint32_t)(cr + 0.5f) << 16) |
                        ((uint32_t)(cg + 0.5f) << 8) |
                        (uint32_t)(cb + 0.5f);
                blend_px(px, py, c_u, (uint32_t)(cov * 256.0f + 0.5f));
            }
        }
    }
}

/* `text` aligned in the title box from x0, clipped to the compose region. */
static void title_text_box(dui_font_t* f, int32_t px, int32_t x0, int32_t oy, int32_t avail,
        const char* text, bool focused, int align) {
    int32_t cx0 = i_max2(x0, g_clip_x0), cy0 = i_max2(oy + 1, g_clip_y0);
    int32_t cx1 = i_min2(x0 + avail, g_clip_x1), cy1 = i_min2(oy + TITLE_H - 1, g_clip_y1);
    if (cx0 >= cx1 || cy0 >= cy1) return;
    if (px < DUI_FONT_MIN_PX) px = DUI_FONT_MIN_PX;
    dui_text_draw_box_clipped(&g_fb, f, px, x0, oy + 1, avail, TITLE_H - 2, text,
            0xFF000000u | (focused ? g_th.title_fg_active : g_th.title_fg_inactive),
            align, true, true, cx0, cy0, cx1 - cx0, cy1 - cy0);
}

/* Single-line title with ellipsis, respecting button side (left or right)
 * and title alignment (center or left). */
static void draw_title_text(const win_t* w, int32_t ox, int32_t oy, int32_t ow) {
    int32_t btn_min_x = ox + ow, btn_max_x = ox;
    for (int k = 0; k < 3; k++) {
        desk_rect_t br;
        button_rect(w, k_tl_parts[k], &br);
        if (br.x < btn_min_x) btn_min_x = br.x;
        if (br.x + br.w > btn_max_x) btn_max_x = br.x + br.w;
    }
    int32_t pad = scale_tok_px(28);
    int32_t x0, x1;
    if (g_th.btn_side == 1u) {
        x0 = ox + pad;
        x1 = btn_min_x - 8;
    } else {
        x0 = btn_max_x + 4;
        x1 = ox + ow - 8;
    }
    int32_t avail = x1 - x0;
    if (avail <= 0) return;
    dui_font_t* f = dui_font_family(g_th.title_font);
    if (f == NULL) f = dui_font_role(DUI_FONT_ROLE_TITLE);
    int32_t px = g_th.title_font_px;
    int align = (g_th.title_align == 1u) ? DUI_ALIGN_LEFT : DUI_ALIGN_CENTER;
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
            title_text_box(f, px, x0, oy, avail, "\xE2\x80\xA6", w->focused, align);
            return;
        }
        memcpy(buf + n, "\xE2\x80\xA6", 4);
        text = buf;
    } else if (align == DUI_ALIGN_CENTER) {
        /* Optically centre across the full window width when the text fits
         * cleanly clear of the button group and opposite margin. */
        int32_t full_left = ox + (ow - tw) / 2;
        if (full_left >= x0 && full_left + tw <= x1) {
            title_text_box(f, px, ox, oy, ow, text, w->focused, DUI_ALIGN_CENTER);
            return;
        }
    }
    title_text_box(f, px, x0, oy, avail, text, w->focused, align);
}

/* Unified macOS-style window shadow parameters for both decorated and CSD
 * normal windows so active/inactive depth, drag animations, and steady state
 * stay 100% consistent across all themes. */
static void win_shadow_params(const win_t* w, int32_t* out_blur,
        int32_t* out_dy, uint32_t* out_col) {
    bool active = (w != NULL && w->focused);
    uint32_t sh_a = (uint32_t)(active ? g_th.shadow_alpha_active
                                      : g_th.shadow_alpha_inactive);
    sh_a = sh_a * 2u;
    if (sh_a > 210u) sh_a = 210u;
    int32_t sh_blur = active ? g_th.shadow_blur : (g_th.shadow_blur * 50 / 100);
    int32_t sh_dy   = active ? g_th.shadow_dy   : (g_th.shadow_dy * 38 / 100);
    if (sh_blur < 8 && g_th.shadow_blur > 0) sh_blur = 8;
    *out_blur = sh_blur;
    *out_dy   = sh_dy;
    *out_col  = ((sh_a & 0xFFu) << 24) | (g_th.shadow_color & 0xFFFFFFu);
}

/* Blend columns [x0, x1) of the titlebar at frame origin (ox, oy) from the cached
 * strip: dst column x reads strip column x + shift, or always column `shift`
 * when `repeat` is set. */
static void blend_title_span(const win_t* w, int32_t ox, int32_t oy,
        int32_t x0, int32_t x1, int32_t shift, bool repeat) {
    int32_t gx0 = i_max2(ox + x0, g_clip_x0), gx1 = i_min2(ox + x1, g_clip_x1);
    int32_t gy0 = i_max2(oy, g_clip_y0), gy1 = i_min2(oy + TITLE_H, g_clip_y1);
    if (gx0 >= gx1)
        return;
    for (int32_t y = gy0; y < gy1; y++) {
        uint32_t* dst = g_fb.px + (size_t)y * (size_t)g_fb.stride_px + (size_t)gx0;
        const uint32_t* src = w->title_snap + (size_t)(y - oy) * (size_t)w->title_snap_w;
        if (!repeat) {
            desk_simd_blend_over_opaque(dst, src + (gx0 - ox + shift), (size_t)(gx1 - gx0));
        } else {
            for (int32_t i = 0; i < gx1 - gx0; i++)
                dst[i] = d_blend(dst[i], src[shift]);
        }
    }
}

/* Draw the cached titlebar strip on a frame `ow` wide. While a window zooms
 * between two sizes the strip has the final width, not this frame's: keep the
 * buttons at the left, the title centered, and fill between with background. */
static void draw_title_strip(const win_t* w, int32_t ox, int32_t oy, int32_t ow) {
    if (w->title_snap == NULL || w->title_snap_h != TITLE_H)
        return;
    int32_t sw = w->title_snap_w;
    if (sw == ow) {
        blend_title_span(w, ox, oy, 0, ow, 0, false);
        return;
    }
    int32_t left = WIN_RADIUS + 1;
    int32_t right = WIN_RADIUS + 1;
    int32_t win_ox = w->x - WIN_BORDER;
    int32_t win_ow = w->w + 2 * WIN_BORDER;
    for (int k = 0; k < 3; k++) {
        desk_rect_t br;
        button_rect(w, k_tl_parts[k], &br);
        if (g_th.btn_side == 1u) {
            int32_t rpad = (win_ox + win_ow) - br.x + 4;
            if (rpad > right) right = rpad;
        } else {
            int32_t lpad = (br.x + br.w) - win_ox + 4;
            if (lpad > left) left = lpad;
        }
    }
    if (left + right >= i_min2(ow, sw))
        return;
    int32_t shift = sw / 2 - ow / 2;
    int32_t mid0 = i_max2(left, left - shift);
    int32_t mid1 = i_max2(mid0, i_min2(ow - right, sw - right - shift));
    blend_title_span(w, ox, oy, 0, left, 0, false);
    blend_title_span(w, ox, oy, left, mid0, left, true);
    blend_title_span(w, ox, oy, mid0, mid1, shift, false);
    blend_title_span(w, ox, oy, mid1, ow - right, sw - right - 1, true);
    blend_title_span(w, ox, oy, ow - right, ow, sw - ow, false);
}

static void draw_window_frame(win_t* w) {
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

    /* Two-layer 2D Gaussian macOS drop shadow (wide key-light + tight contact
     * AO, 8-entry LRU 9-slice cache blitted with ARM64 NEON). */
    bool has_backdrop = (w->backdrop_style != DESK_BACKDROP_NONE);
    int32_t sh_blur = 0, sh_dy = 0;
    uint32_t sh_col = 0;
    win_shadow_params(w, &sh_blur, &sh_dy, &sh_col);
    int32_t r = WIN_RADIUS;
    uint64_t st0 = perf_now_us();
    desk_shadow_draw_cached(&g_fb, g_clip_x0, g_clip_y0, g_clip_x1, g_clip_y1,
            ox, oy, ow, oh, r, sh_blur, sh_dy, sh_col);
    g_perf.shadow_us += perf_now_us() - st0;

    /* opaque body backing: skipped when compositor backdrop blur or a
     * click-through input region cutout (Portal mode) is active so frosted
     * glass and transparent portals shine cleanly through the content area. */
    surface_t* s = comp_find_surface(w->surface_id);
    bool opaque_content = (s != NULL && (s->flags & DESK_SURFACE_FLAG_OPAQUE) != 0 &&
            (int32_t)s->w >= w->w && (int32_t)s->h >= w->h);
    uint32_t body_col = (w->focused ? g_th.title_active_bottom : g_th.title_inactive_bottom) | 0xFF000000u;
    if (!has_backdrop && !w->has_input_region) {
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
                if (s0 < bx0) s0 = bx0;
                if (s1 > bx1) s1 = bx1;
                if (s1 < s0) s1 = s0;
                for (int32_t x = bx0; x < s0; x++) {
                    float d = d_sdf((float)x + 0.5f, (float)y + 0.5f, bfx, bfy, bfw, bfh, bfr);
                    float cov = d_clamp(0.5f - d, 0.0f, 1.0f);
                    if (cov > 0.0f)
                        blend_px(x, y, body_col, (uint32_t)(cov * 256.0f + 0.5f));
                }
                if (s1 > s0) {
                    desk_simd_fill32(
                            &g_fb.px[(uint32_t)y * (uint32_t)g_fb.stride_px + (uint32_t)s0],
                            body_col, (size_t)(s1 - s0));
                }
                for (int32_t x = s1; x < bx1; x++) {
                    float d = d_sdf((float)x + 0.5f, (float)y + 0.5f, bfx, bfy, bfw, bfh, bfr);
                    float cov = d_clamp(0.5f - d, 0.0f, 1.0f);
                    if (cov > 0.0f)
                        blend_px(x, y, body_col, (uint32_t)(cov * 256.0f + 0.5f));
                }
            }
        }
    }

    /* Persistent per-window titlebar pixel cache (gradient + top rounded corners
     * + separator hairline + SDF traffic lights + centered FreeType title),
     * blitted into the clipped rect via ARM64 NEON with zero per-frame redraw. */
    draw_title_strip(w, ox, oy, ow);
}

/* Crisp macOS-style 1px outer dark stroke + 1px continuous inner glass rim
 * drawn AFTER blit_surface so all four rounded corners stay seamless (no
 * straight-segment highlight seam). Inactive windows soften the rim so the
 * focused window reads immediately as the frontmost plane. */
static uint32_t scale_col_alpha(uint32_t c, uint32_t num, uint32_t den) {
    uint32_t a = ((c >> 24) & 0xFFu) * num / den;
    if (a > 255u) a = 255u;
    return (a << 24) | (c & 0x00FFFFFFu);
}

static void draw_window_border(const win_t* w) {
    if (!is_decorated(w))
        return;
    int32_t ox = w->x - WIN_BORDER;
    int32_t oy = w->y - TITLE_H;
    int32_t ow = w->w + 2 * WIN_BORDER;
    int32_t oh = w->h + TITLE_H + WIN_BORDER;
    if (!clip_touches(ox, oy, ow, oh))
        return;
    uint32_t bo = w->focused ? g_th.win_border_outer : scale_col_alpha(g_th.win_border_outer, 80u, 100u);
    uint32_t bi = w->focused ? g_th.win_border_inner : scale_col_alpha(g_th.win_border_inner, 55u, 100u);
    dui_draw_rrect_outline(&g_fb, ox, oy, ow, oh, WIN_RADIUS, 1, bo);
    if (ow > 2 && oh > 2 && WIN_RADIUS > 1)
        dui_draw_rrect_outline(&g_fb, ox + 1, oy + 1, ow - 2, oh - 2, WIN_RADIUS - 1, 1, bi);
}

static inline int32_t surface_front_shm_id(const surface_t* s) {
    if (s->double_buffered && s->back_px != NULL)
        return (s->front_idx == 1u) ? s->back_shm_id : s->shm_id;
    return (s->snap_valid && s->snap != NULL) ? s->snap_shm_id : s->shm_id;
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

typedef struct {
    const uint32_t* px;
    int32_t         spx;
    int32_t         dx, dy;
    int32_t         x0, x1;
    uint32_t        format;
    bool            alpha;
    bool            fade;
    uint32_t        opacity;
    const desk_rect_t* clip_rr;
    int32_t         rr_radius;
} blit_1to1_job_t;

static void blit_1to1_strip(int32_t y0, int32_t y1, void* arg) {
    const blit_1to1_job_t* j = (const blit_1to1_job_t*)arg;
    const int32_t x0 = j->x0, x1 = j->x1, n = x1 - x0;
    const int32_t dx = j->dx, dy = j->dy, spx = j->spx;
    const bool alpha = j->alpha, fade = j->fade;
    const uint32_t opacity = j->opacity;
    const desk_rect_t* clip_rr = j->clip_rr;
    const int32_t rr_radius = j->rr_radius;

    for (int32_t yy = y0; yy < y1; yy++) {
        const uint32_t* src = j->px + (size_t)(yy - dy) * (size_t)spx + (size_t)(x0 - dx);
        uint32_t* dst = g_fb.px + (size_t)yy * (size_t)g_fb.stride_px + (size_t)x0;
        int32_t in0 = 0, in1 = n;
        if (clip_rr != NULL) {
            int32_t s0, s1;
            dui_rrect_inner_span(yy, clip_rr->x, clip_rr->y, clip_rr->w, clip_rr->h,
                    rr_radius, 1, &s0, &s1);
            in0 = i_max(0, s0 - x0);
            in1 = i_min(n, s1 - x0);
            if (in1 < in0) in1 = in0;
        }
        if (!alpha && !fade && in0 == 0 && in1 == n) {
            if (j->format == DESK_FORMAT_XRGB8888) {
                desk_simd_memcpy(dst, src, (size_t)n * 4u);
            } else {
                desk_simd_or_alpha_ff(dst, src, (size_t)n);
            }
            continue;
        }
        /* Left rounded-corner AA fringe [0, in0) */
        for (int32_t i = 0; i < in0; i++) {
            uint32_t sp = src[i];
            float d = d_sdf((float)(x0 + i) + 0.5f, (float)yy + 0.5f,
                    (float)clip_rr->x, (float)clip_rr->y,
                    (float)clip_rr->w, (float)clip_rr->h, (float)rr_radius);
            uint32_t cov = (uint32_t)(d_clamp(0.5f - d, 0.0f, 1.0f) * 256.0f + 0.5f);
            if (cov == 0u) continue;
            uint32_t sa = alpha ? (sp >> 24) : 255u;
            if (sa == 0u) continue;
            if (fade) sa = (sa * (opacity + 1u)) >> 8;
            if (cov != 256u) sa = (sa * cov) >> 8;
            if (sa == 0u) continue;
            if (sa == 255u) { dst[i] = sp | 0xFF000000u; continue; }
            dst[i] = d_blend(dst[i], (sp & 0x00FFFFFFu) | (sa << 24));
        }
        /* Straight interior span [in0, in1): ARM64 NEON fast path. */
        if (in1 > in0) {
            size_t span = (size_t)(in1 - in0);
            if (!alpha && !fade) {
                if (j->format == DESK_FORMAT_XRGB8888) {
                    desk_simd_memcpy(dst + in0, src + in0, span * 4u);
                } else {
                    desk_simd_or_alpha_ff(dst + in0, src + in0, span);
                }
            } else if (!fade) {
                desk_simd_blend_over_opaque(dst + in0, src + in0, span);
            } else {
                desk_simd_blend_over_opaque_fade(dst + in0, src + in0, span, alpha, opacity);
            }
        }
        /* Right rounded-corner AA fringe [in1, n) */
        for (int32_t i = in1; i < n; i++) {
            uint32_t sp = src[i];
            float d = d_sdf((float)(x0 + i) + 0.5f, (float)yy + 0.5f,
                    (float)clip_rr->x, (float)clip_rr->y,
                    (float)clip_rr->w, (float)clip_rr->h, (float)rr_radius);
            uint32_t cov = (uint32_t)(d_clamp(0.5f - d, 0.0f, 1.0f) * 256.0f + 0.5f);
            if (cov == 0u) continue;
            uint32_t sa = alpha ? (sp >> 24) : 255u;
            if (sa == 0u) continue;
            if (fade) sa = (sa * (opacity + 1u)) >> 8;
            if (cov != 256u) sa = (sa * cov) >> 8;
            if (sa == 0u) continue;
            if (sa == 255u) { dst[i] = sp | 0xFF000000u; continue; }
            dst[i] = d_blend(dst[i], (sp & 0x00FFFFFFu) | (sa << 24));
        }
    }
}

typedef struct {
    const uint32_t* px;
    const uint16_t* sx_lut;
    int32_t         spx;
    uint32_t        sh;
    int32_t         dy;
    int32_t         x0;
    int32_t         n;
    uint32_t        step_y;
    bool            alpha;
    bool            fade;
    uint32_t        opacity;
    const desk_rect_t* clip_rr;
    int32_t         rr_radius;
} blit_scaled_job_t;

static void blit_scaled_strip(int32_t y_begin, int32_t y_end, void* ctx) {
    const blit_scaled_job_t* j = (const blit_scaled_job_t*)ctx;
    const uint32_t* px = j->px;
    const uint16_t* sx_lut = j->sx_lut;
    int32_t spx = j->spx;
    uint32_t sh = j->sh;
    int32_t dy = j->dy;
    int32_t x0 = j->x0;
    int32_t n = j->n;
    uint32_t step_y = j->step_y;
    bool alpha = j->alpha;
    bool fade = j->fade;
    uint32_t opacity = j->opacity;
    const desk_rect_t* clip_rr = j->clip_rr;
    int32_t rr_radius = j->rr_radius;

    /* L1-resident row cache: when upscaling vertically (e.g. 640x360 -> 2320x1306),
     * 60-75% of output rows map to the exact same source row `sy`. Stretch each
     * unique row ONCE into L1-hot `row_cache`, then stream to framebuffer `dst`
     * via 64-byte ARM64 NEON memcpy with ZERO framebuffer readback traffic. */
    uint32_t row_cache[3072];
    uint32_t last_sy = UINT32_MAX;
    bool use_cache = (!alpha && !fade && n <= 3072);

    for (int32_t yy = y_begin; yy < y_end; yy++) {
        uint32_t sy = (((uint32_t)(yy - dy) * step_y) >> 16);
        if (sy >= sh) sy = sh - 1u;
        const uint32_t* srow = px + sy * (uint32_t)spx;
        uint32_t* dst = g_fb.px + (uint32_t)yy * (uint32_t)g_fb.stride_px + (uint32_t)x0;
        int32_t in0 = 0, in1 = n;
        if (clip_rr != NULL) {
            int32_t s0, s1;
            dui_rrect_inner_span(yy, clip_rr->x, clip_rr->y, clip_rr->w, clip_rr->h,
                    rr_radius, 1, &s0, &s1);
            in0 = i_max(0, s0 - x0);
            in1 = i_min(n, s1 - x0);
            if (in1 < in0) in1 = in0;
        }
        if (!alpha && !fade && in0 == 0 && in1 == n) {
            if (use_cache) {
                if (sy != last_sy) {
                    int32_t i = 0;
                    uint64_t* c64 = (uint64_t*)row_cache;
                    const uint64_t amask = 0xFF000000FF000000ull;
                    for (; i + 3 < n; i += 4) {
                        uint64_t p0 = (uint64_t)srow[sx_lut[i + 0]] | ((uint64_t)srow[sx_lut[i + 1]] << 32);
                        uint64_t p1 = (uint64_t)srow[sx_lut[i + 2]] | ((uint64_t)srow[sx_lut[i + 3]] << 32);
                        c64[(i >> 1) + 0] = p0 | amask;
                        c64[(i >> 1) + 1] = p1 | amask;
                    }
                    for (; i < n; i++)
                        row_cache[i] = srow[sx_lut[i]] | 0xFF000000u;
                    last_sy = sy;
                }
                desk_simd_memcpy(dst, row_cache, (size_t)n * 4u);
                continue;
            }
            int32_t i = 0;
            uint64_t* dst64 = (uint64_t*)dst;
            const uint64_t amask = 0xFF000000FF000000ull;
            for (; i + 3 < n; i += 4) {
                uint64_t p0 = (uint64_t)srow[sx_lut[i + 0]] | ((uint64_t)srow[sx_lut[i + 1]] << 32);
                uint64_t p1 = (uint64_t)srow[sx_lut[i + 2]] | ((uint64_t)srow[sx_lut[i + 3]] << 32);
                dst64[(i >> 1) + 0] = p0 | amask;
                dst64[(i >> 1) + 1] = p1 | amask;
            }
            for (; i < n; i++)
                dst[i] = srow[sx_lut[i]] | 0xFF000000u;
            continue;
        }
        for (int32_t i = 0; i < n; i++) {
            uint32_t sp = srow[sx_lut[i]];
            uint32_t cov = 256u;
            if (clip_rr != NULL && (i < in0 || i >= in1)) {
                float d = d_sdf((float)(x0 + i) + 0.5f, (float)yy + 0.5f,
                        (float)clip_rr->x, (float)clip_rr->y,
                        (float)clip_rr->w, (float)clip_rr->h, (float)rr_radius);
                cov = (uint32_t)(d_clamp(0.5f - d, 0.0f, 1.0f) * 256.0f + 0.5f);
                if (cov == 0u) continue;
            }
            if (!alpha && !fade && cov == 256u) {
                dst[i] = sp | 0xFF000000u;
                continue;
            }
            uint32_t sa = alpha ? (sp >> 24) : 255u;
            if (sa == 0u) continue;
            if (fade) sa = (sa * (opacity + 1u)) >> 8;
            if (cov != 256u) sa = (sa * cov) >> 8;
            if (sa == 0u) continue;
            if (sa == 255u) { dst[i] = sp | 0xFF000000u; continue; }
            dst[i] = d_blend(dst[i], (sp & 0x00FFFFFFu) | (sa << 24));
        }
    }
}

typedef struct {
    const uint8_t*     y_plane;
    const uint8_t*     uv_plane;
    uint32_t           stride;
    uint32_t           sw, sh;
    int32_t            dx, dy;
    int32_t            x0, n;
    bool               one_to_one;
    uint32_t           step_x, step_y;
    const uint16_t*    sx_lut;
    const desk_rect_t* clip_rr;
    int32_t            rr_radius;
} nv12_blit_job_t;

static void nv12_blit_strip(int32_t y_begin, int32_t y_end, void* arg) {
    const nv12_blit_job_t* j = (const nv12_blit_job_t*)arg;
    const uint8_t* y_plane = j->y_plane;
    const uint8_t* uv_plane = j->uv_plane;
    const uint32_t stride = j->stride;
    const uint32_t sw = j->sw, sh = j->sh;
    const int32_t dx = j->dx, dy = j->dy, x0 = j->x0, n = j->n;
    const desk_rect_t* clip_rr = j->clip_rr;
    const int32_t rr_radius = j->rr_radius;

    /* For scaled NV12: convert each unique source row ONCE via 8-wide ARM64 NEON
     * into L1-hot `src_argb`, stretch into L1-hot `row_cache`, and stream to `dst`
     * via 64-byte ARM64 NEON memcpy with zero framebuffer readback. */
    uint32_t src_argb[2048];
    uint32_t row_cache[3072];
    uint32_t last_src_sy = UINT32_MAX;
    uint32_t last_out_sy = UINT32_MAX;

    for (int32_t yy = y_begin; yy < y_end; yy++) {
        uint32_t sy = j->one_to_one
                ? (uint32_t)(yy - dy)
                : (((uint32_t)(yy - dy) * j->step_y) >> 16);
        if (sy >= sh) sy = sh - 1u;
        const uint8_t* yrow = y_plane + (size_t)sy * (size_t)stride;
        const uint8_t* uvrow = uv_plane + (size_t)(sy >> 1) * (size_t)stride;
        uint32_t* dst = g_fb.px + (size_t)yy * (size_t)g_fb.stride_px + (size_t)x0;

        int32_t in0 = 0, in1 = n;
        if (clip_rr != NULL) {
            int32_t s0, s1;
            dui_rrect_inner_span(yy, clip_rr->x, clip_rr->y, clip_rr->w, clip_rr->h,
                    rr_radius, 1, &s0, &s1);
            in0 = i_max(0, s0 - x0);
            in1 = i_min(n, s1 - x0);
            if (in1 < in0) in1 = in0;
        }

        if (j->one_to_one) {
            /* Left AA corner fringe [0, in0) */
            for (int32_t i = 0; i < in0; i++) {
                uint32_t sx = (uint32_t)(x0 - dx + i);
                if (sx >= sw) sx = sw - 1u;
                uint32_t uvi = sx & ~1u;
                uint32_t sp = nv12_yuv_to_argb(yrow[sx], uvrow[uvi], uvrow[uvi + 1u]);
                float d = d_sdf((float)(x0 + i) + 0.5f, (float)yy + 0.5f,
                        (float)clip_rr->x, (float)clip_rr->y,
                        (float)clip_rr->w, (float)clip_rr->h, (float)rr_radius);
                uint32_t cov = (uint32_t)(d_clamp(0.5f - d, 0.0f, 1.0f) * 256.0f + 0.5f);
                if (cov == 0u) continue;
                if (cov < 256u) {
                    uint32_t sa = (255u * cov) >> 8;
                    dst[i] = d_blend(dst[i], (sp & 0x00FFFFFFu) | (sa << 24));
                } else {
                    dst[i] = sp;
                }
            }
            /* Straight interior span [in0, in1): 8-pixel ARM64 NEON BT.601 YUV->RGB */
            if (in1 > in0) {
                desk_simd_nv12_row_to_argb(dst + in0, yrow, uvrow,
                        (size_t)(x0 - dx + in0), (size_t)(in1 - in0));
            }
            /* Right AA corner fringe [in1, n) */
            for (int32_t i = in1; i < n; i++) {
                uint32_t sx = (uint32_t)(x0 - dx + i);
                if (sx >= sw) sx = sw - 1u;
                uint32_t uvi = sx & ~1u;
                uint32_t sp = nv12_yuv_to_argb(yrow[sx], uvrow[uvi], uvrow[uvi + 1u]);
                float d = d_sdf((float)(x0 + i) + 0.5f, (float)yy + 0.5f,
                        (float)clip_rr->x, (float)clip_rr->y,
                        (float)clip_rr->w, (float)clip_rr->h, (float)rr_radius);
                uint32_t cov = (uint32_t)(d_clamp(0.5f - d, 0.0f, 1.0f) * 256.0f + 0.5f);
                if (cov == 0u) continue;
                if (cov < 256u) {
                    uint32_t sa = (255u * cov) >> 8;
                    dst[i] = d_blend(dst[i], (sp & 0x00FFFFFFu) | (sa << 24));
                } else {
                    dst[i] = sp;
                }
            }
        } else {
            const uint16_t* sx_lut = j->sx_lut;
            if (sw <= 2048u) {
                if (sy != last_src_sy) {
                    desk_simd_nv12_row_to_argb(src_argb, yrow, uvrow, 0u, (size_t)sw);
                    last_src_sy = sy;
                }
                if (in0 == 0 && in1 == n && n <= 3072) {
                    if (sy != last_out_sy) {
                        int32_t i = 0;
                        uint64_t* c64 = (uint64_t*)row_cache;
                        for (; i + 3 < n; i += 4) {
                            c64[(i >> 1) + 0] = (uint64_t)src_argb[sx_lut[i + 0]] |
                                                ((uint64_t)src_argb[sx_lut[i + 1]] << 32);
                            c64[(i >> 1) + 1] = (uint64_t)src_argb[sx_lut[i + 2]] |
                                                ((uint64_t)src_argb[sx_lut[i + 3]] << 32);
                        }
                        for (; i < n; i++)
                            row_cache[i] = src_argb[sx_lut[i]];
                        last_out_sy = sy;
                    }
                    desk_simd_memcpy(dst, row_cache, (size_t)n * 4u);
                    continue;
                }
                for (int32_t i = 0; i < n; i++) {
                    uint32_t sp = src_argb[sx_lut[i]];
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
                continue;
            }
            for (int32_t i = 0; i < n; i++) {
                uint32_t sx = sx_lut[i];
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
    }
}

/* Blit a client surface with optional scaling, opacity modulation, NV12
 * YUV->RGB conversion, and rounded-outline clipping (used by top-level windows,
 * v1.1 subsurfaces, and v1.2 visual transforms). */
static void blit_surface_scaled_op(const surface_t* s, int32_t dx, int32_t dy,
        int32_t dw, int32_t dh, bool alpha, uint32_t opacity,
        const desk_rect_t* clip_rr, int32_t rr_radius,
        const desk_rect_t* clip_box) {
    if (dw <= 0 || dh <= 0 || s->w == 0 || s->h == 0 || opacity == 0u)
        return;
    if (opacity > 255u) opacity = 255u;
    bool fade = (opacity < 255u);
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
        g_cpu_blits++;
        const uint8_t* y_plane = (const uint8_t*)raw;
        const uint8_t* uv_plane = y_plane + (size_t)s->stride * (size_t)s->h;
        int32_t n = x1 - x0;
        bool one_to_one = ((uint32_t)dw == s->w && (uint32_t)dh == s->h &&
                x0 >= dx && (uint32_t)(x1 - dx) <= s->w);
        uint16_t stack_lut[4096];
        uint16_t* sx_lut = NULL;
        uint32_t step_x = 0u, step_y = 0u;
        if (!one_to_one) {
            step_x = ((uint32_t)s->w << 16) / (uint32_t)dw;
            step_y = ((uint32_t)s->h << 16) / (uint32_t)dh;
            sx_lut = (n <= 4096) ? stack_lut : (uint16_t*)malloc((size_t)n * sizeof(uint16_t));
            if (sx_lut == NULL) return;
            uint32_t fx = (uint32_t)(x0 - dx) * step_x;
            for (int32_t i = 0; i < n; i++, fx += step_x) {
                uint32_t sx = fx >> 16;
                if (sx >= s->w) sx = s->w - 1u;
                sx_lut[i] = (uint16_t)sx;
            }
        }
        nv12_blit_job_t njob = {
            .y_plane    = y_plane,
            .uv_plane   = uv_plane,
            .stride     = s->stride,
            .sw         = s->w,
            .sh         = s->h,
            .dx         = dx,
            .dy         = dy,
            .x0         = x0,
            .n          = n,
            .one_to_one = one_to_one,
            .step_x     = step_x,
            .step_y     = step_y,
            .sx_lut     = sx_lut,
            .clip_rr    = clip_rr,
            .rr_radius  = rr_radius,
        };
        if ((int64_t)n * (int64_t)(y1 - y0) >= 131072) {
            desk_mt_parallel_rows(y0, y1, 16, nv12_blit_strip, &njob);
        } else {
            nv12_blit_strip(y0, y1, &njob);
        }
        if (sx_lut != NULL && sx_lut != stack_lut)
            free(sx_lut);
        return;
    }

    int32_t spx = (int32_t)(s->stride / 4u);
    const uint32_t* px = (const uint32_t*)raw;
    bool scaled = ((uint32_t)dw != s->w || (uint32_t)dh != s->h);
    if (!scaled) {
        /* Hardware /dev/g2d blit fast path for unclipped rectangular 1:1 surfaces
         * (only when composing directly into the SHM display graph). */
        int32_t bw = x1 - x0;
        int32_t bh = y1 - y0;
        int32_t src_shm = surface_front_shm_id(s);
        if (g_g2d_available && g_g2d_blit_supported && !fade && clip_rr == NULL &&
                g_disp_graph != NULL && g_fb.px == g_disp_graph->buffer &&
                g_disp_graph->shm_id > 0 && src_shm > 0 &&
                s->stride == s->w * 4u && (int64_t)bw * (int64_t)bh >= 4096) {
            g2d_canvas_t dst_c, src_c;
            memset(&dst_c, 0, sizeof(dst_c));
            memset(&src_c, 0, sizeof(src_c));
            dst_c.shm_id = g_disp_graph->shm_id;
            dst_c.size = (uint32_t)g_w * (uint32_t)g_h * 4u;
            dst_c.w = (uint32_t)g_w;
            dst_c.h = (uint32_t)g_h;
            src_c.shm_id = src_shm;
            src_c.size = s->w * s->h * 4u;
            src_c.w = s->w;
            src_c.h = s->h;
            g2d_rect_t sr = { x0 - dx, y0 - dy, bw, bh };
            g2d_rect_t dr = { x0, y0, bw, bh };
            g2d_blit_req_t req;
            g2d_blit_req_init(&req, dst_c, src_c, sr, dr, 0xFF);
            int gr = alpha ? g2d_blit_alpha(&req) : g2d_blit(&req);
            if (gr == G2D_OK) {
                g_g2d_blits++;
                return;
            }
            if (gr == G2D_ERR_NOT_SUPPORTED)
                g_g2d_blit_supported = false;
        }
        g_cpu_blits++;
        blit_1to1_job_t job = {
            .px        = px,
            .spx       = spx,
            .dx        = dx,
            .dy        = dy,
            .x0        = x0,
            .x1        = x1,
            .format    = s->format,
            .alpha     = alpha,
            .fade      = fade,
            .opacity   = opacity,
            .clip_rr   = clip_rr,
            .rr_radius = rr_radius,
        };
        if ((int64_t)(x1 - x0) * (int64_t)(y1 - y0) >= 262144) {
            desk_mt_parallel_rows(y0, y1, 16, blit_1to1_strip, &job);
        } else {
            blit_1to1_strip(y0, y1, &job);
        }
        return;
    }

    g_cpu_blits++;
    int32_t n = x1 - x0;
    uint32_t step_x = ((uint32_t)s->w << 16) / (uint32_t)dw;
    uint32_t step_y = ((uint32_t)s->h << 16) / (uint32_t)dh;
    uint16_t stack_lut[4096];
    uint16_t* sx_lut = stack_lut;
    if (n > 4096) {
        sx_lut = (uint16_t*)malloc((size_t)n * sizeof(uint16_t));
        if (sx_lut == NULL) return;
    }
    uint32_t fx = (uint32_t)(x0 - dx) * step_x;
    for (int32_t i = 0; i < n; i++, fx += step_x) {
        uint32_t sx = fx >> 16;
        if (sx >= s->w) sx = s->w - 1u;
        sx_lut[i] = (uint16_t)sx;
    }

    blit_scaled_job_t sjob = {
        .px        = px,
        .sx_lut    = sx_lut,
        .spx       = spx,
        .sh        = s->h,
        .dy        = dy,
        .x0        = x0,
        .n         = n,
        .step_y    = step_y,
        .alpha     = alpha,
        .fade      = fade,
        .opacity   = opacity,
        .clip_rr   = clip_rr,
        .rr_radius = rr_radius,
    };
    if ((int64_t)n * (int64_t)(y1 - y0) >= 262144) {
        desk_mt_parallel_rows(y0, y1, 16, blit_scaled_strip, &sjob);
    } else {
        blit_scaled_strip(y0, y1, &sjob);
    }
    if (sx_lut != stack_lut)
        free(sx_lut);
}

static void blit_surface_scaled(const surface_t* s, int32_t dx, int32_t dy,
        int32_t dw, int32_t dh, bool alpha,
        const desk_rect_t* clip_rr, int32_t rr_radius,
        const desk_rect_t* clip_box) {
    blit_surface_scaled_op(s, dx, dy, dw, dh, alpha, 255u,
            clip_rr, rr_radius, clip_box);
}

/* Blit a client surface 1:1 with optional rounded-outline clipping. */
static void blit_surface(const surface_t* s, int32_t dx, int32_t dy, bool alpha,
        const desk_rect_t* clip_rr, int32_t rr_radius) {
    blit_surface_scaled(s, dx, dy, (int32_t)s->w, (int32_t)s->h, alpha,
            clip_rr, rr_radius, NULL);
}

static void compose_window_subsurfaces_scaled(const win_t* w, bool above_parent,
        const desk_rect_t* dst_content, uint32_t opacity,
        const desk_rect_t* clip_rr, int32_t rr_radius) {
    if (w == NULL || dst_content == NULL || dst_content->w <= 0 || dst_content->h <= 0 ||
            w->w <= 0 || w->h <= 0 || opacity == 0u)
        return;
    subsurface_t* list[MAX_SUBSURFACES];
    int n = 0;
    int sub_limit = g_comp_snap.active ? g_comp_sub_n : MAX_SUBSURFACES;
    subsurface_t* sub_pool = g_comp_snap.active ? g_comp_subsurfaces : g_srv.subsurfaces;
    for (int i = 0; i < sub_limit; i++) {
        subsurface_t* ss = &sub_pool[i];
        if (!ss->used || ss->parent_win_id != w->id) continue;
        if ((ss->flags & DESK_SUBSURF_FLAG_VISIBLE) == 0) continue;
        if (above_parent ? (ss->z_order < 0) : (ss->z_order >= 0)) continue;
        if (comp_find_surface(ss->surface_id) == NULL) continue;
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
    for (int i = 0; i < n; i++) {
        subsurface_t* ss = list[i];
        surface_t* s = comp_find_surface(ss->surface_id);
        if (s == NULL) continue;
        bool alpha = (s->flags & DESK_SURFACE_FLAG_OPAQUE) == 0 &&
                (s->format != DESK_FORMAT_NV12);
        int32_t sx = dst_content->x + (int32_t)(((int64_t)ss->x * (int64_t)dst_content->w) / (int64_t)w->w);
        int32_t sy = dst_content->y + (int32_t)(((int64_t)ss->y * (int64_t)dst_content->h) / (int64_t)w->h);
        int32_t sw = (int32_t)(((int64_t)ss->w * (int64_t)dst_content->w + w->w / 2) / (int64_t)w->w);
        int32_t sh = (int32_t)(((int64_t)ss->h * (int64_t)dst_content->h + w->h / 2) / (int64_t)w->h);
        if (sw < 1 || sh < 1) continue;
        const desk_rect_t* box = ((ss->flags & DESK_SUBSURF_FLAG_CLIP_PARENT) != 0)
                ? dst_content : NULL;
        blit_surface_scaled_op(s, sx, sy, sw, sh, alpha, opacity, clip_rr, rr_radius, box);
    }
}

static void compose_window_subsurfaces(const win_t* w, bool above_parent,
        const desk_rect_t* clip_rr, int32_t rr_radius) {
    desk_rect_t content = { w->x, w->y, w->w, w->h };
    compose_window_subsurfaces_scaled(w, above_parent, &content, 255u, clip_rr, rr_radius);
}

static bool resolve_cursor_locked(uint32_t* out_cid) {
    if (!g_cursor_visible || g_lock_win != NULL)
        return false;
    if (g_ptr_win != NULL && (g_ptr_win->flags & DESK_WIN_FLAG_HIDE_CURSOR) != 0)
        return false;

    uint32_t cid = DESK_CURSOR_DEFAULT;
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
            cid = nw_se ? DESK_CURSOR_RESIZE_D1 : DESK_CURSOR_RESIZE_D2;
        } else if (horiz) {
            cid = DESK_CURSOR_RESIZE_H;
        } else {
            cid = DESK_CURSOR_RESIZE_V;
        }
    } else if (g_ptr_win != NULL) {
        cid = g_ptr_win->cursor_id;
    }
    if (cid == DESK_CURSOR_HIDDEN)
        return false;
    *out_cid = cid;
    return true;
}

static void draw_cursor(void) {
    if (g_comp_snap.active) {
        if (!g_comp_snap.cursor_draw)
            return;
        desk_cursor_draw(g_fb.px, (int32_t)g_fb.stride_px,
                g_clip_x0, g_clip_y0, g_clip_x1, g_clip_y1,
                g_comp_snap.cursor_id, g_comp_snap.ptr_x, g_comp_snap.ptr_y);
        return;
    }
    uint32_t cid = DESK_CURSOR_DEFAULT;
    if (!resolve_cursor_locked(&cid))
        return;
    desk_cursor_draw(g_fb.px, (int32_t)g_fb.stride_px,
            g_clip_x0, g_clip_y0, g_clip_x1, g_clip_y1,
            cid, g_ptr_x, g_ptr_y);
}

/* Per display row, the columns inside a non-rectangular panel: [x0, x1). */
static int32_t* g_shape_span;

void shape_spans_init(void) {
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

/* True when opaque rectangle (ox, oy, ow, oh) completely covers [rx0,rx1)x[ry0,ry1). */
static inline bool rect_covers_box(int32_t ox, int32_t oy, int32_t ow, int32_t oh,
        int32_t rx0, int32_t ry0, int32_t rx1, int32_t ry1) {
    return ow > 0 && oh > 0 && ox <= rx0 && oy <= ry0 &&
           ox + ow >= rx1 && oy + oh >= ry1;
}

/* Check if window `w` (clipped to the current compose region) is completely
 * occluded by a higher opaque window in order[idx+1..n-1]. */
static bool win_occluded_by_above(win_t* const* order, int idx, int n) {
    const win_t* w = order[idx];
    desk_rect_t ext;
    win_extent(w, &ext);
    int32_t rx0 = i_max(ext.x, g_clip_x0);
    int32_t ry0 = i_max(ext.y, g_clip_y0);
    int32_t rx1 = i_min(ext.x + ext.w, g_clip_x1);
    int32_t ry1 = i_min(ext.y + ext.h, g_clip_y1);
    if (rx0 >= rx1 || ry0 >= ry1)
        return true;

    for (int j = idx + 1; j < n; j++) {
        const win_t* hi = order[j];
        if (!desk_anim_is_identity(&hi->anim))
            continue;
        if (hi->backdrop_style != DESK_BACKDROP_NONE)
            continue;
        surface_t* hs = comp_find_surface(hi->surface_id);
        if (hs == NULL)
            continue;
        if (hi->opaque_count > 0) {
            for (uint32_t k = 0; k < hi->opaque_count; k++) {
                const desk_rect_t* o = &hi->opaque_rects[k];
                if (rect_covers_box(hi->x + o->x, hi->y + o->y, o->w, o->h,
                        rx0, ry0, rx1, ry1))
                    return true;
            }
        } else if ((hs->flags & DESK_SURFACE_FLAG_OPAQUE) != 0) {
            /* For rounded windows, inset vertically by corner radius so
             * rounded corners never falsely claim occlusion. In MOBILE/KIOSK
             * mode win_effective_corner(hi) is 0, enabling full-rect occlusion. */
            int32_t oy = hi->y;
            int32_t oh = hi->h;
            if (is_decorated(hi)) {
                oh -= WIN_RADIUS;
            } else {
                int32_t cr = win_effective_corner(hi);
                if (cr > 0) {
                    oy += cr;
                    oh -= 2 * cr;
                }
            }
            if (oh > 0 && rect_covers_box(hi->x, oy, hi->w, oh, rx0, ry0, rx1, ry1))
                return true;
        }
    }
    return false;
}

void win_free_title_snap(win_t* w) {
    if (w == NULL) return;
    if (w->title_snap != NULL) {
        comp_defer_or_free(w->title_snap);
        w->title_snap = NULL;
    }
    w->title_snap_w = 0;
    w->title_snap_h = 0;
    w->title_snap_key = 0;
}

void win_free_resize_snap(win_t* w) {
    if (w == NULL) return;
    if (w->resize_snap != NULL && w->resize_snap_owned) {
        comp_defer_or_shm_free(w->resize_snap_shm_id, (void*)w->resize_snap,
                w->resize_snap_gpu_dma);
    }
    w->resize_snap = NULL;
    w->resize_snap_w = 0;
    w->resize_snap_h = 0;
    w->resize_snap_stride = 0;
    w->resize_snap_shm_id = -1;
    w->resize_snap_owned = false;
    w->resize_snap_gpu_dma = false;
    w->resize_snap_alpha = false;
}

/* Keep showing the old surface's last frame while the resized one is still
 * uncommitted. This borrows the old front buffer instead of copying it (up to
 * 22 MiB per window); surface_buf_release() passes ownership to the window when
 * the client destroys the old surface first. */
void win_capture_resize_snap(win_t* w, const surface_t* old) {
    win_free_resize_snap(w);
    if (w == NULL || old == NULL || old->w == 0u || old->h == 0u ||
            old->format == DESK_FORMAT_NV12)
        return;
    const uint32_t* src = surface_front_pixels(old);
    if (src == NULL) return;
    w->resize_snap = src;
    w->resize_snap_w = old->w;
    w->resize_snap_h = old->h;
    w->resize_snap_stride = old->stride;
    w->resize_snap_alpha = (old->flags & DESK_SURFACE_FLAG_OPAQUE) == 0;
}

/* Release one surface pixel buffer, or hand it to the window still showing it
 * as its resize placeholder. */
void surface_buf_release(int32_t shm_id, uint32_t* px, bool gpu_dma) {
    if (px != NULL) {
        for (int i = 0; i < MAX_WINDOWS; i++) {
            win_t* w = &g_srv.wins[i];
            if (!w->used || w->resize_snap != px || w->resize_snap_owned)
                continue;
            w->resize_snap_owned = true;
            w->resize_snap_shm_id = shm_id;
            w->resize_snap_gpu_dma = gpu_dma;
            return;
        }
    }
    comp_defer_or_shm_free(shm_id, px, gpu_dma);
}

/* Pre-renders a window's exact themed native titlebar (gradient, rounded top
 * corners, traffic lights, centered title, hairline) into a compact ARGB8888
 * strip (~180 KB) once at animation start so macOS Genie & Open animations
 * smoothly warp/scale the full window frame at 60-120 fps. */
static uint64_t compute_titlebar_key(const win_t* w, int32_t ow, int32_t th,
        bool group_hover, int hovered_part, int pressed_part) {
    uint64_t h = 0xcbf29ce484222325ull;
    uint32_t words[11] = {
        (uint32_t)ow,
        (uint32_t)th,
        (uint32_t)WIN_RADIUS,
        (uint32_t)(w->focused ? 1u : 0u)
            | ((w->backdrop_style != DESK_BACKDROP_NONE) ? 2u : 0u)
            | (group_hover ? 4u : 0u)
            | ((w->state == DESK_WIN_STATE_MAXIMIZED) ? 8u : 0u),
        (uint32_t)hovered_part,
        (uint32_t)pressed_part,
        w->flags & (DESK_WIN_FLAG_MINIMIZABLE | DESK_WIN_FLAG_MAXIMIZABLE),
        g_theme_generation,
        (uint32_t)g_th.title_font_px,
        (uint32_t)g_th.tl_d,
        ((uint32_t)g_th.btn_side << 8) | ((uint32_t)g_th.btn_style << 4) | (uint32_t)g_th.title_align,
    };
    for (int i = 0; i < 11; i++) {
        h ^= (uint64_t)words[i];
        h *= 0x100000001b3ull;
    }
    for (const unsigned char* p = (const unsigned char*)w->title; *p != 0; p++) {
        h ^= (uint64_t)(*p);
        h *= 0x100000001b3ull;
    }
    return h == 0u ? 1u : h;
}

void win_capture_title_snap(win_t* w) {
    if (w == NULL || !is_decorated(w) || TITLE_H <= 0 || w->w <= 0)
        return;
    int32_t ow = w->w + 2 * WIN_BORDER;
    int32_t oh = w->h + TITLE_H + WIN_BORDER;
    int32_t th = TITLE_H;
    if (ow <= 0 || th <= 0 || ow > 4096 || th > 128)
        return;

    bool group_hover = false;
    int hovered_part = -1;
    int pressed_part = -1;
    win_tl_visual_state(w, &group_hover, &hovered_part, &pressed_part);
    uint64_t key = compute_titlebar_key(w, ow, th, group_hover, hovered_part, pressed_part);
    if (w->title_snap != NULL && w->title_snap_w == ow &&
            w->title_snap_h == th && w->title_snap_key == key) {
        return;
    }

    size_t npix = (size_t)ow * (size_t)th;
    uint32_t* buf = w->title_snap;
    if (g_comp_snap.active || buf == NULL || w->title_snap_w != ow || w->title_snap_h != th) {
        comp_defer_or_free(buf);
        buf = (uint32_t*)malloc(npix * sizeof(uint32_t));
        if (buf == NULL) {
            w->title_snap = NULL;
            w->title_snap_w = 0;
            w->title_snap_h = 0;
            w->title_snap_key = 0;
            return;
        }
    }
    desk_simd_fill32(buf, 0u, npix);

    /* Temporarily target `g_fb` at `buf` and render the exact titlebar strip. */
    gfx_t saved_fb = g_fb;
    int32_t scx0 = g_clip_x0, scy0 = g_clip_y0, scx1 = g_clip_x1, scy1 = g_clip_y1;
    g_fb.px = buf;
    g_fb.w = ow;
    g_fb.h = th;
    g_fb.stride_px = ow;
    set_clip(0, 0, ow, th);

    bool has_backdrop = (w->backdrop_style != DESK_BACKDROP_NONE);
    uint32_t raw_top = w->focused ? g_th.title_active_top : g_th.title_inactive_top;
    uint32_t raw_bot = w->focused ? g_th.title_active_bottom : g_th.title_inactive_bottom;
    uint32_t ta = has_backdrop ? ((raw_top >> 24) & 0xFFu) : 255u;
    uint32_t ba = has_backdrop ? ((raw_bot >> 24) & 0xFFu) : 255u;
    if (has_backdrop && ta > 210u) ta = 172u;
    if (has_backdrop && ba > 210u) ba = 156u;
    int32_t tr = (int32_t)((raw_top >> 16) & 0xFFu), tg = (int32_t)((raw_top >> 8) & 0xFFu),
            tb = (int32_t)(raw_top & 0xFFu);
    int32_t br = (int32_t)((raw_bot >> 16) & 0xFFu), bg = (int32_t)((raw_bot >> 8) & 0xFFu),
            bb = (int32_t)(raw_bot & 0xFFu);
    float fw = (float)ow, fh = (float)oh, fr = (float)WIN_RADIUS;

    for (int32_t y = 0; y < th; y++) {
        float t = (th > 1) ? (float)y / (float)(th - 1) : 0.0f;
        int32_t rr = tr + (int32_t)((float)(br - tr) * t);
        int32_t gg = tg + (int32_t)((float)(bg - tg) * t);
        int32_t bl = tb + (int32_t)((float)(bb - tb) * t);
        uint32_t aa = (uint32_t)((int32_t)ta + (int32_t)((float)((int32_t)ba - (int32_t)ta) * t));
        uint32_t rgb = ((uint32_t)rr << 16) | ((uint32_t)gg << 8) | (uint32_t)bl;
        uint32_t solid_col = (aa << 24) | rgb;
        int32_t s0, s1;
        dui_rrect_inner_span(y, 0, 0, ow, oh, WIN_RADIUS, 1, &s0, &s1);
        if (s0 < 0) s0 = 0;
        if (s1 > ow) s1 = ow;
        if (s1 < s0) s1 = s0;
        uint32_t* dst = buf + (uint32_t)y * (uint32_t)ow;
        for (int32_t x = 0; x < s0; x++) {
            float d = d_sdf((float)x + 0.5f, (float)y + 0.5f, 0.0f, 0.0f, fw, fh, fr);
            float cov = d_clamp(0.5f - d, 0.0f, 1.0f);
            if (cov > 0.0f) {
                uint32_t ea = (uint32_t)(cov * (float)aa + 0.5f);
                if (ea > 255u) ea = 255u;
                dst[x] = (ea << 24) | rgb;
            }
        }
        if (s1 > s0) {
            desk_simd_fill32(dst + s0, solid_col, (size_t)(s1 - s0));
        }
        for (int32_t x = s1; x < ow; x++) {
            float d = d_sdf((float)x + 0.5f, (float)y + 0.5f, 0.0f, 0.0f, fw, fh, fr);
            float cov = d_clamp(0.5f - d, 0.0f, 1.0f);
            if (cov > 0.0f) {
                uint32_t ea = (uint32_t)(cov * (float)aa + 0.5f);
                if (ea > 255u) ea = 255u;
                dst[x] = (ea << 24) | rgb;
            }
        }
    }

    int32_t line_l = WIN_BORDER;
    int32_t line_r = ow - WIN_BORDER - 1;
    if (line_l <= line_r)
        blend_hline(line_l, line_r, th - 1, g_th.title_hairline);

    win_t tmp = *w;
    tmp.x = WIN_BORDER;
    tmp.y = th;
    tmp.title_snap = NULL;
    draw_traffic_lights_ex(&tmp, group_hover, hovered_part, pressed_part);
    draw_title_text(&tmp, 0, 0, ow);

    g_fb = saved_fb;
    set_clip(scx0, scy0, scx1, scy1);
    w->title_snap = buf;
    w->title_snap_w = ow;
    w->title_snap_h = th;
    w->title_snap_key = key;
}

/* Locate the bottom Dock panel's right-side minimized tray slot as the target
 * for macOS Genie Effect minimize & restore animations. */
void find_dock_genie_target(const win_t* w, desk_rect_t* out) {
    if (w != NULL && w->has_min_target &&
            w->min_target.w > 0 && w->min_target.h > 0) {
        *out = w->min_target;
        return;
    }
    if ((g_wm_policy.flags & DESK_WM_POLICY_FLAG_HAS_MIN_TARGET) != 0u &&
            g_wm_policy.min_target.w > 0 && g_wm_policy.min_target.h > 0) {
        *out = g_wm_policy.min_target;
        return;
    }
    const win_t* dock = NULL;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        const win_t* p = &g_srv.wins[i];
        if (!p->used || !p->mapped || p->type != DESK_WIN_TYPE_PANEL)
            continue;
        if (p->y > g_h / 2 && p->w > 120 && p->h >= 40) {
            dock = p;
            break;
        }
    }
    if (dock != NULL) {
        int32_t dw = 76;
        int32_t dh = dock->h - 28;
        if (dh < 44) dh = 44;
        if (dh > 84) dh = 84;
        if (dw > dock->w / 3) dw = dock->w / 3;
        if (dw < 40) dw = 40;
        /* Aim into the right minimized-window tray area of the Dock pill. */
        int32_t dx = dock->x + dock->w - dw - 24;
        if (dx < dock->x + 12) dx = dock->x + (dock->w - dw) / 2;
        int32_t dy = dock->y + (dock->h - dh) / 2;
        out->x = dx;
        out->y = dy;
        out->w = dw;
        out->h = dh;
        return;
    }
    out->w = 80;
    out->h = 64;
    out->x = (g_w - out->w) / 2;
    out->y = g_h - out->h - 48;
}

static void blit_title_snap_scaled(const win_t* w, int32_t dx, int32_t dy,
        int32_t dw, int32_t dh, uint32_t opacity,
        const desk_rect_t* clip_rr, int32_t rr_radius) {
    if (w->title_snap == NULL || w->title_snap_w <= 0 || w->title_snap_h <= 0 ||
            dw <= 0 || dh <= 0 || opacity == 0u)
        return;
    if (opacity > 255u) opacity = 255u;
    int32_t x0 = i_max(dx, g_clip_x0);
    int32_t y0 = i_max(dy, g_clip_y0);
    int32_t x1 = i_min(dx + dw, g_clip_x1);
    int32_t y1 = i_min(dy + dh, g_clip_y1);
    if (clip_rr != NULL) {
        x0 = i_max(x0, clip_rr->x);
        y0 = i_max(y0, clip_rr->y);
        x1 = i_min(x1, clip_rr->x + clip_rr->w);
        y1 = i_min(y1, clip_rr->y + clip_rr->h);
    }
    if (x0 >= x1 || y0 >= y1)
        return;
    uint32_t sw = (uint32_t)w->title_snap_w;
    uint32_t sh = (uint32_t)w->title_snap_h;
    uint32_t step_x = (sw << 16) / (uint32_t)dw;
    uint32_t step_y = (sh << 16) / (uint32_t)dh;
    bool fade = (opacity < 255u);
    for (int32_t yy = y0; yy < y1; yy++) {
        uint32_t sy = ((uint32_t)(yy - dy) * step_y) >> 16;
        if (sy >= sh) sy = sh - 1u;
        const uint32_t* srow = w->title_snap + sy * sw;
        uint32_t* dst = g_fb.px + (uint32_t)yy * (uint32_t)g_fb.stride_px + (uint32_t)x0;
        int32_t n = x1 - x0;
        int32_t in0 = 0, in1 = n;
        if (clip_rr != NULL && rr_radius > 0) {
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
            if (sx >= sw) sx = sw - 1u;
            uint32_t sp = srow[sx];
            uint32_t sa = sp >> 24;
            if (sa == 0u) continue;
            if (fade) sa = (sa * (opacity + 1u)) >> 8;
            if (clip_rr != NULL && rr_radius > 0 && (i < in0 || i >= in1)) {
                float d = d_sdf((float)(x0 + i) + 0.5f, (float)yy + 0.5f,
                        (float)clip_rr->x, (float)clip_rr->y,
                        (float)clip_rr->w, (float)clip_rr->h, (float)rr_radius);
                uint32_t cov = (uint32_t)(d_clamp(0.5f - d, 0.0f, 1.0f) * 256.0f + 0.5f);
                if (cov == 0u) continue;
                sa = (sa * cov) >> 8;
            }
            if (sa == 0u) continue;
            if (sa >= 255u) dst[i] = sp | 0xFF000000u;
            else dst[i] = d_blend(dst[i], (sp & 0x00FFFFFFu) | (sa << 24));
        }
    }
}

static inline void blit_genie_edge_pixel(uint32_t* dst_px, uint32_t sp,
        uint32_t edge_cov, uint32_t op, bool row_is_title, bool alpha,
        bool is_glass, uint32_t glass_base, uint32_t rim_col) {
    uint32_t dp = *dst_px;
    if (is_glass && !row_is_title) {
        uint32_t ga = ((glass_base >> 24) * (op + 1u)) >> 8;
        if (edge_cov < 256u) ga = (ga * edge_cov) >> 8;
        if (ga > 0u)
            dp = d_blend(dp, (glass_base & 0x00FFFFFFu) | (ga << 24));
    }
    uint32_t sa = (row_is_title || alpha) ? (sp >> 24) : 255u;
    if (sa > 0u) {
        if (op < 255u) sa = (sa * (op + 1u)) >> 8;
        if (edge_cov < 256u) sa = (sa * edge_cov) >> 8;
        if (sa >= 255u)
            dp = sp | 0xFF000000u;
        else if (sa > 0u)
            dp = d_blend(dp, (sp & 0x00FFFFFFu) | (sa << 24));
    }
    if ((rim_col >> 24) > 0u && op > 80u) {
        uint32_t ra = (((rim_col >> 24) * (op + 1u)) >> 8);
        if (edge_cov < 256u) ra = (ra * edge_cov) >> 8;
        if (ra > 0u)
            dp = d_blend(dp, (rim_col & 0x00FFFFFFu) | (ra << 24));
    }
    *dst_px = dp;
}

/* High-speed integer scanline warper for the macOS Genie Effect (神奇效果).
 * Samples the cached native titlebar for top rows and the live SHM client
 * surface for body rows along the smooth S-curve funnel with subpixel AA edges. */
static void blit_genie_window(win_t* w, const surface_t* s) {
    const uint32_t* s_px = surface_front_pixels(s);
    if (s_px == NULL || s->w == 0 || s->h == 0)
        return;

    int32_t top_y = 0, bot_y = 0;
    uint32_t op = 255u;
    desk_anim_genie_bounds(&w->anim, &top_y, &bot_y, &op, NULL);
    if (op == 0u || bot_y <= top_y)
        return;

    int32_t y0 = i_max(top_y, g_clip_y0);
    int32_t y1 = i_min(bot_y, g_clip_y1);
    if (y0 >= y1)
        return;

    bool has_title = is_decorated(w) && w->title_snap != NULL && w->title_snap_h > 0;
    int32_t th = has_title ? w->title_snap_h : 0;
    int32_t total_h = th + (int32_t)s->h;
    int32_t spx = (int32_t)(s->stride / 4u);
    int32_t span_y = bot_y - top_y;
    if (span_y < 1) span_y = 1;

    bool is_glass = (w->backdrop_style != DESK_BACKDROP_NONE);
    bool alpha = (s->flags & DESK_SURFACE_FLAG_OPAQUE) == 0;
    uint32_t glass_base = 0u;
    uint32_t glass_px = 0u;
    if (is_glass) {
        uint32_t ga = (w->backdrop_tint >> 24) & 0xFFu;
        if (ga < 110u) ga = 110u;
        if (ga > 185u) ga = 185u;
        glass_base = (ga << 24) | (w->backdrop_tint & 0x00FFFFFFu);
        uint32_t eff_ga = (op < 255u) ? ((ga * (op + 1u)) >> 8) : ga;
        if (eff_ga > 0u)
            glass_px = (eff_ga << 24) | (w->backdrop_tint & 0x00FFFFFFu);
    }
    uint32_t rim_col = g_th.win_border_inner;
    uint32_t op_mul = op + 1u;

    for (int32_t yy = y0; yy < y1; yy++) {
        int32_t lx_q8, rx_q8;
        desk_anim_genie_row(&w->anim, yy, &lx_q8, &rx_q8);
        int32_t raw_x0 = lx_q8 >> 8;
        int32_t raw_x1 = (rx_q8 + 255) >> 8;
        if (raw_x1 <= raw_x0)
            continue;
        int32_t x0 = i_max(raw_x0, g_clip_x0);
        int32_t x1 = i_min(raw_x1, g_clip_x1);
        if (x0 >= x1)
            continue;

        int32_t sy = (int32_t)(((int64_t)(yy - top_y) * (int64_t)total_h) / (int64_t)span_y);
        if (sy < 0) sy = 0;
        if (sy >= total_h) sy = total_h - 1;

        const uint32_t* srow;
        uint32_t src_w;
        bool row_is_title = (has_title && sy < th);
        if (row_is_title) {
            srow = w->title_snap + (uint32_t)sy * (uint32_t)w->title_snap_w;
            src_w = (uint32_t)w->title_snap_w;
        } else {
            int32_t cy = sy - th;
            if (cy < 0) cy = 0;
            if ((uint32_t)cy >= s->h) cy = (int32_t)s->h - 1;
            srow = s_px + (uint32_t)cy * (uint32_t)spx;
            src_w = s->w;
        }

        uint32_t span_w = (uint32_t)(raw_x1 - raw_x0);
        uint32_t step_x = (src_w << 16) / span_w;
        uint32_t fx = (uint32_t)(x0 - raw_x0) * step_x;
        uint32_t* dst = g_fb.px + (uint32_t)yy * (uint32_t)g_fb.stride_px;

        uint32_t cov_l = 256u - (uint32_t)(lx_q8 & 0xFF);
        uint32_t cov_r = (uint32_t)(rx_q8 & 0xFF);
        if (cov_r == 0u) cov_r = 256u;

        bool has_l = (x0 == raw_x0);
        bool has_r = (x1 == raw_x1 && (x1 - 1) > raw_x0);
        int32_t ix0 = has_l ? (x0 + 1) : x0;
        int32_t ix1 = has_r ? (x1 - 1) : x1;

        if (has_l) {
            uint32_t sx = fx >> 16;
            if (sx >= src_w) sx = src_w - 1u;
            blit_genie_edge_pixel(&dst[x0], srow[sx], cov_l, op, row_is_title,
                    alpha, is_glass, glass_base, rim_col);
            fx += step_x;
        }

        /* Branch-minimal interior span loops (no edge-coverage or rim checks). */
        if (ix0 < ix1) {
            if (!row_is_title && !alpha && !is_glass && op >= 255u) {
                for (int32_t x = ix0; x < ix1; x++, fx += step_x) {
                    uint32_t sx = fx >> 16;
                    if (sx >= src_w) sx = src_w - 1u;
                    dst[x] = srow[sx] | 0xFF000000u;
                }
            } else if ((!is_glass || row_is_title) && op >= 255u) {
                for (int32_t x = ix0; x < ix1; x++, fx += step_x) {
                    uint32_t sx = fx >> 16;
                    if (sx >= src_w) sx = src_w - 1u;
                    uint32_t sp = srow[sx];
                    uint32_t sa = sp >> 24;
                    if (sa >= 255u)
                        dst[x] = sp | 0xFF000000u;
                    else if (sa > 0u)
                        dst[x] = d_blend(dst[x], sp);
                }
            } else {
                bool row_glass = (is_glass && !row_is_title && glass_px != 0u);
                bool row_alpha = (row_is_title || alpha);
                for (int32_t x = ix0; x < ix1; x++, fx += step_x) {
                    uint32_t sx = fx >> 16;
                    if (sx >= src_w) sx = src_w - 1u;
                    uint32_t sp = srow[sx];
                    uint32_t dp = dst[x];
                    if (row_glass)
                        dp = d_blend(dp, glass_px);
                    uint32_t sa = row_alpha ? (sp >> 24) : 255u;
                    if (sa > 0u) {
                        if (op < 255u) sa = (sa * op_mul) >> 8;
                        if (sa >= 255u)
                            dp = sp | 0xFF000000u;
                        else if (sa > 0u)
                            dp = d_blend(dp, (sp & 0x00FFFFFFu) | (sa << 24));
                    }
                    dst[x] = dp;
                }
            }
        }

        if (has_r) {
            uint32_t sx = fx >> 16;
            if (sx >= src_w) sx = src_w - 1u;
            blit_genie_edge_pixel(&dst[x1 - 1], srow[sx], cov_r, op, row_is_title,
                    alpha, is_glass, glass_base, rim_col);
        }
    }
}

/* Apply backdrop blur for window order[idx] over rectangle `bd` (corner radius
 * `cr`). When ONLY the desktop wallpaper sits behind `bd` (clipped to the
 * active damage rect), use the pre-blurred world-space wallpaper cache for
 * zero blur cost and zero partial-clip edge seams. */
static void apply_win_backdrop(win_t* const* order, int idx,
        const desk_rect_t* bd, int32_t cr) {
    win_t* w = order[idx];
    if (w->backdrop_style == DESK_BACKDROP_NONE)
        return;
    int32_t rx0 = i_max2(bd->x, g_clip_x0);
    int32_t ry0 = i_max2(bd->y, g_clip_y0);
    int32_t rx1 = i_min2(bd->x + bd->w, g_clip_x1);
    int32_t ry1 = i_min2(bd->y + bd->h, g_clip_y1);
    if (rx0 >= rx1 || ry0 >= ry1)
        return;

    int32_t pad = desk_fx_backdrop_halo(w->backdrop_radius);
    int32_t check_x0 = rx0 - pad;
    int32_t check_y0 = ry0 - pad;
    int32_t check_x1 = rx1 + pad;
    int32_t check_y1 = ry1 + pad;

    const surface_t* wp_surf = NULL;
    bool has_lower_window = false;
    for (int j = 0; j < idx; j++) {
        const win_t* lo = order[j];
        if (lo->type == DESK_WIN_TYPE_DESKTOP) {
            if (lo->x == 0 && lo->y == 0 && lo->w == g_w && lo->h == g_h) {
                const surface_t* ls = comp_find_surface(lo->surface_id);
                if (ls != NULL && (int32_t)ls->w == g_w && (int32_t)ls->h == g_h &&
                        ls->format != DESK_FORMAT_NV12)
                    wp_surf = ls;
            }
            continue;
        }
        desk_rect_t ext;
        win_extent(lo, &ext);
        if (ext.x < check_x1 && ext.x + ext.w > check_x0 &&
                ext.y < check_y1 && ext.y + ext.h > check_y0) {
            has_lower_window = true;
            break;
        }
    }

    uint64_t bt0 = perf_now_us();
    if (!has_lower_window && wp_surf != NULL) {
        const uint32_t* wp_px = surface_front_pixels(wp_surf);
        if (wp_px != NULL && desk_fx_apply_backdrop_from_wp(
                g_fb.px, (int32_t)g_fb.stride_px, g_w, g_h,
                g_clip_x0, g_clip_y0, g_clip_x1, g_clip_y1,
                bd->x, bd->y, bd->w, bd->h,
                w->backdrop_style, w->backdrop_radius, w->backdrop_tint, cr,
                wp_px, (int32_t)(wp_surf->stride / 4u),
                (int32_t)wp_surf->w, (int32_t)wp_surf->h, g_wp_gen)) {
            g_perf.wp_blur_hits++;
            g_perf.backdrop_us += perf_now_us() - bt0;
            return;
        }
    }

    desk_fx_apply_backdrop(g_fb.px, (int32_t)g_fb.stride_px, g_w, g_h,
            g_clip_x0, g_clip_y0, g_clip_x1, g_clip_y1,
            bd->x, bd->y, bd->w, bd->h,
            w->backdrop_style, w->backdrop_radius, w->backdrop_tint, cr);
    g_live_blur_last_us = perf_now_us();
    g_perf.live_blur_hits++;
    g_perf.backdrop_us += perf_now_us() - bt0;
}

/* Returns the highest-z visible opaque/NV12 above-parent subsurface of identity
 * window `w` that completely covers [rx0, rx1) x [ry0, ry1) inside `w`'s
 * non-rounded interior, or NULL if none covers the entire rect. */
static const subsurface_t* find_covering_opaque_subsurface(const win_t* w,
        int32_t rx0, int32_t ry0, int32_t rx1, int32_t ry1) {
    if (w == NULL || !desk_anim_is_identity(&w->anim) || win_has_widget_bar(w))
        return NULL;
    int sub_limit = g_comp_snap.active ? g_comp_sub_n : MAX_SUBSURFACES;
    if (sub_limit == 0)
        return NULL;
    /* Keep strictly inside w's non-rounded content interior so rounded-corner
     * AA and window borders are never skipped when the damage rect touches them. */
    int32_t iy0 = w->y;
    int32_t iy1 = w->y + w->h;
    if (is_decorated(w)) {
        iy1 -= WIN_RADIUS;
    } else {
        int32_t cr = win_effective_corner(w);
        if (cr > 0) {
            iy0 += cr;
            iy1 -= cr;
        }
    }
    if (iy0 >= iy1 || rx0 < w->x || rx1 > w->x + w->w || ry0 < iy0 || ry1 > iy1)
        return NULL;

    subsurface_t* sub_pool = g_comp_snap.active ? g_comp_subsurfaces : g_srv.subsurfaces;
    const subsurface_t* best = NULL;
    for (int i = 0; i < sub_limit; i++) {
        const subsurface_t* ss = &sub_pool[i];
        if (!ss->used || ss->parent_win_id != w->id || ss->z_order < 0)
            continue;
        if ((ss->flags & DESK_SUBSURF_FLAG_VISIBLE) == 0 || ss->w <= 0 || ss->h <= 0)
            continue;
        const surface_t* sub_s = comp_find_surface(ss->surface_id);
        if (sub_s == NULL)
            continue;
        bool sub_opaque = (sub_s->format == DESK_FORMAT_NV12) ||
                (sub_s->format == DESK_FORMAT_XRGB8888) ||
                ((sub_s->flags & DESK_SURFACE_FLAG_OPAQUE) != 0);
        if (!sub_opaque)
            continue;
        int32_t sx0 = w->x + ss->x;
        int32_t sy0 = w->y + ss->y;
        int32_t sx1 = sx0 + ss->w;
        int32_t sy1 = sy0 + ss->h;
        if (sx0 <= rx0 && sy0 <= ry0 && sx1 >= rx1 && sy1 >= ry1) {
            if (best == NULL || ss->z_order >= best->z_order)
                best = ss;
        }
    }
    return best;
}

/* Computes the guaranteed-opaque screen rect [ox0, ox1) x [oy0, oy1) for an
 * identity window `hi` (inset from rounded corners), or returns false if `hi`
 * has no large opaque region. Used for both top-down occlusion culling and
 * 5-rect opaque region subtraction during window drag / partial repaints. */
static bool win_opaque_inner_rect(const win_t* hi,
        int32_t* out_x0, int32_t* out_y0, int32_t* out_x1, int32_t* out_y1) {
    if (!desk_anim_is_identity(&hi->anim) || hi->backdrop_style != DESK_BACKDROP_NONE)
        return false;
    const surface_t* hs = comp_find_surface(hi->surface_id);
    if (hs == NULL)
        return false;
    if (hi->opaque_count > 0) {
        int64_t best_area = 0;
        int32_t bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
        int32_t safe_y0 = hi->y;
        int32_t safe_y1 = hi->y + hi->h;
        if (is_decorated(hi)) {
            safe_y1 -= WIN_RADIUS;
        } else {
            int32_t cr = win_effective_corner(hi);
            if (cr > 0) { safe_y0 += cr; safe_y1 -= cr; }
        }
        if (safe_y0 >= safe_y1) return false;
        for (uint32_t k = 0; k < hi->opaque_count; k++) {
            const desk_rect_t* o = &hi->opaque_rects[k];
            int32_t rx0 = i_max2(hi->x + o->x, hi->x);
            int32_t ry0 = i_max2(hi->y + o->y, safe_y0);
            int32_t rx1 = i_min2(hi->x + o->x + o->w, hi->x + hi->w);
            int32_t ry1 = i_min2(hi->y + o->y + o->h, safe_y1);
            if (rx1 > rx0 && ry1 > ry0) {
                int64_t area = (int64_t)(rx1 - rx0) * (int64_t)(ry1 - ry0);
                if (area > best_area) {
                    best_area = area;
                    bx0 = rx0; by0 = ry0; bx1 = rx1; by1 = ry1;
                }
            }
        }
        if (best_area > 0) {
            *out_x0 = bx0; *out_y0 = by0; *out_x1 = bx1; *out_y1 = by1;
            return true;
        }
        return false;
    }
    if (((hs->flags & DESK_SURFACE_FLAG_OPAQUE) != 0 ||
            hs->format == DESK_FORMAT_XRGB8888) &&
            (int32_t)hs->w >= hi->w && (int32_t)hs->h >= hi->h) {
        int32_t oy = hi->y;
        int32_t oh = hi->h;
        if (is_decorated(hi)) {
            oh -= WIN_RADIUS;
        } else {
            int32_t cr = win_effective_corner(hi);
            if (cr > 0) {
                oy += cr;
                oh -= 2 * cr;
            }
        }
        if (oh > 0 && hi->w > 0) {
            *out_x0 = hi->x;
            *out_y0 = oy;
            *out_x1 = hi->x + hi->w;
            *out_y1 = oy + oh;
            return true;
        }
    }
    return false;
}

/* True when identity window `hi` completely covers [rx0, rx1) x [ry0, ry1)
 * with opaque pixels (via opaque_rects, OPAQUE surface, or covering opaque/NV12
 * above-parent subsurface). */
static bool win_opaque_covers_rect(const win_t* hi,
        int32_t rx0, int32_t ry0, int32_t rx1, int32_t ry1) {
    if (!desk_anim_is_identity(&hi->anim))
        return false;
    if (find_covering_opaque_subsurface(hi, rx0, ry0, rx1, ry1) != NULL)
        return true;
    int32_t ox0, oy0, ox1, oy1;
    if (win_opaque_inner_rect(hi, &ox0, &oy0, &ox1, &oy1)) {
        if (ox0 <= rx0 && oy0 <= ry0 && ox1 >= rx1 && oy1 >= ry1)
            return true;
    }
    /* Fallback: check all opaque_rects if there are multiple disjoint ones. */
    if (hi->backdrop_style == DESK_BACKDROP_NONE && hi->opaque_count > 1 &&
            comp_find_surface(hi->surface_id) != NULL) {
        for (uint32_t k = 0; k < hi->opaque_count; k++) {
            const desk_rect_t* o = &hi->opaque_rects[k];
            if (rect_covers_box(hi->x + o->x, hi->y + o->y, o->w, o->h,
                    rx0, ry0, rx1, ry1))
                return true;
        }
    }
    return false;
}

/* Recomposes the region [x0, x1) x [y0, y1): the background, every mapped
 * window that paints into it bottom to top, the pointer, the panel shape. */
static void compose_region_inner(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    set_clip(x0, y0, x1, y1);

    /* collect and sort mapped windows by (layer, z) ascending */
    win_t* win_pool = g_comp_snap.active ? g_comp_wins : g_srv.wins;
    int win_limit = g_comp_snap.active ? g_comp_win_n : MAX_WINDOWS;
    win_t* order[MAX_WINDOWS];
    int n = 0;
    for (int i = 0; i < win_limit; i++) {
        win_t* w = &win_pool[i];
        if (!w->used) continue;
        if (win_is_pending_anim(w)) continue;
        bool genie = desk_anim_is_genie(&w->anim);
        if (!w->mapped && !genie) continue;
        if (!genie && w->anim.opacity == 0u) continue;
        if (comp_find_surface(w->surface_id) == NULL) continue;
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

    /* Top-down opaque occlusion culling: find highest window whose opaque area
     * covers the entire compose rect [x0, x1) x [y0, y1). When found, skip the
     * clear fill AND skip every lower window in O(1). */
    int start_idx = 0;
    bool covered_by_opaque = false;
    for (int j = n - 1; j >= 0; j--) {
        if (win_opaque_covers_rect(order[j], x0, y0, x1, y1)) {
            start_idx = j;
            covered_by_opaque = true;
            break;
        }
    }
    if (!covered_by_opaque)
        fill_clipped(x0, y0, x1 - x0, y1 - y0, GFX_ARGB(255, 18, 21, 26));

    for (int i = start_idx; i < n; i++) {
        win_t* w = order[i];
        if (i > start_idx && win_occluded_by_above(order, i, n))
            continue;
        surface_t* s = comp_find_surface(w->surface_id);
        if (s == NULL) continue;
        surface_t snap_s;
        if (!s->committed && w->resize_snap != NULL) {
            snap_s = *s;
            snap_s.w = w->resize_snap_w;
            snap_s.h = w->resize_snap_h;
            snap_s.stride = w->resize_snap_stride;
            snap_s.format = DESK_FORMAT_ARGB8888;
            snap_s.flags = w->resize_snap_alpha ? DESK_SURFACE_FLAG_ALPHA : DESK_SURFACE_FLAG_OPAQUE;
            snap_s.px = (uint32_t*)w->resize_snap;
            snap_s.back_px = NULL;
            snap_s.double_buffered = false;
            snap_s.snap = NULL;
            snap_s.snap_valid = false;
            snap_s.shm_id = -1;
            s = &snap_s;
        }
        bool alpha = (s->flags & DESK_SURFACE_FLAG_OPAQUE) == 0;
        if (desk_anim_is_genie(&w->anim)) {
            blit_genie_window(w, s);
            continue;
        }
        if (desk_anim_is_zoom(&w->anim)) {
            desk_rect_t vr;
            desk_anim_zoom_rect(&w->anim, &vr);
            if (is_decorated(w)) {
                if (w->backdrop_style != DESK_BACKDROP_NONE) {
                    apply_win_backdrop(order, i, &vr, WIN_RADIUS);
                }
                if (!g_comp_snap.active)
                    win_capture_title_snap(w);
                win_t zw = *w;
                zw.x = vr.x + WIN_BORDER;
                zw.y = vr.y + TITLE_H;
                zw.w = i_max(1, vr.w - 2 * WIN_BORDER);
                zw.h = i_max(1, vr.h - TITLE_H - WIN_BORDER);
                desk_anim_init(&zw.anim);
                draw_window_frame(&zw);
                desk_rect_t zcontent = { zw.x, zw.y, zw.w, zw.h };
                compose_window_subsurfaces_scaled(w, false, &zcontent, 255u, &vr, WIN_RADIUS);
                blit_surface_scaled_op(s, zw.x, zw.y, zw.w, zw.h, alpha,
                        255u, &vr, WIN_RADIUS, NULL);
                compose_window_subsurfaces_scaled(w, true, &zcontent, 255u, &vr, WIN_RADIUS);
                draw_window_border(&zw);
            } else {
                int32_t cr = win_effective_corner(w);
                if (w->backdrop_style != DESK_BACKDROP_NONE) {
                    apply_win_backdrop(order, i, &vr, cr);
                    if (cr > 0 && w->type == DESK_WIN_TYPE_NORMAL) {
                        int32_t sh_blur = 0, sh_dy = 0;
                        uint32_t sh_col = 0;
                        win_shadow_params(w, &sh_blur, &sh_dy, &sh_col);
                        desk_shadow_draw_cached(&g_fb, g_clip_x0, g_clip_y0, g_clip_x1, g_clip_y1,
                                vr.x, vr.y, vr.w, vr.h, cr, sh_blur, sh_dy, sh_col);
                    }
                } else if (cr > 0 && w->type == DESK_WIN_TYPE_NORMAL) {
                    int32_t sh_blur = 0, sh_dy = 0;
                    uint32_t sh_col = 0;
                    win_shadow_params(w, &sh_blur, &sh_dy, &sh_col);
                    desk_shadow_draw_cached(&g_fb, g_clip_x0, g_clip_y0, g_clip_x1, g_clip_y1,
                            vr.x, vr.y, vr.w, vr.h, cr, sh_blur, sh_dy, sh_col);
                }
                compose_window_subsurfaces_scaled(w, false, &vr, 255u, cr > 0 ? &vr : NULL, cr);
                blit_surface_scaled_op(s, vr.x, vr.y, vr.w, vr.h, alpha,
                        255u, cr > 0 ? &vr : NULL, cr, NULL);
                compose_window_subsurfaces_scaled(w, true, &vr, 255u, cr > 0 ? &vr : NULL, cr);
                if (cr > 0 && w->type == DESK_WIN_TYPE_NORMAL) {
                    dui_draw_rrect_outline(&g_fb, vr.x, vr.y, vr.w, vr.h, cr, 1,
                            g_th.win_border_outer);
                    if (vr.w > 2 && vr.h > 2 && cr > 1)
                        dui_draw_rrect_outline(&g_fb, vr.x + 1, vr.y + 1,
                                vr.w - 2, vr.h - 2, cr - 1, 1, g_th.win_border_inner);
                }
            }
            continue;
        }
        bool identity = desk_anim_is_identity(&w->anim);

        if (!identity) {
            if (is_decorated(w)) {
                desk_rect_t outer;
                win_outer_rect(w, &outer);
                desk_rect_t vr;
                desk_anim_visual_rect(&w->anim, &outer, &vr);
                int32_t scaled_cr = (WIN_RADIUS > 0 && outer.w > 0)
                        ? (int32_t)(((int64_t)WIN_RADIUS * (int64_t)vr.w) / (int64_t)outer.w)
                        : 0;
                if (scaled_cr < 0) scaled_cr = 0;
                if (w->backdrop_style != DESK_BACKDROP_NONE && w->anim.opacity >= 140u) {
                    apply_win_backdrop(order, i, &vr, scaled_cr);
                }
                if (!g_comp_snap.active && w->title_snap == NULL)
                    win_capture_title_snap(w);
                int32_t vr_th = (outer.h > 0)
                        ? (int32_t)(((int64_t)TITLE_H * (int64_t)vr.h + outer.h / 2) / (int64_t)outer.h)
                        : 0;
                if (vr_th < 1 && TITLE_H > 0) vr_th = 1;
                if (vr_th > vr.h) vr_th = vr.h;
                blit_title_snap_scaled(w, vr.x, vr.y, vr.w, vr_th,
                        w->anim.opacity, scaled_cr > 0 ? &vr : NULL, scaled_cr);
                int32_t body_h = vr.h - vr_th;
                if (body_h > 0) {
                    desk_rect_t bcontent = { vr.x, vr.y + vr_th, vr.w, body_h };
                    compose_window_subsurfaces_scaled(w, false, &bcontent, w->anim.opacity,
                            scaled_cr > 0 ? &vr : NULL, scaled_cr);
                    blit_surface_scaled_op(s, vr.x, vr.y + vr_th, vr.w, body_h, alpha,
                            w->anim.opacity, scaled_cr > 0 ? &vr : NULL, scaled_cr, NULL);
                    compose_window_subsurfaces_scaled(w, true, &bcontent, w->anim.opacity,
                            scaled_cr > 0 ? &vr : NULL, scaled_cr);
                }
                if (scaled_cr > 0 && w->anim.opacity >= 120u) {
                    uint32_t bo = w->anim.opacity < 255u
                            ? (((((g_th.win_border_outer >> 24) * (w->anim.opacity + 1u)) >> 8) << 24) |
                               (g_th.win_border_outer & 0x00FFFFFFu))
                            : g_th.win_border_outer;
                    uint32_t bi = w->anim.opacity < 255u
                            ? (((((g_th.win_border_inner >> 24) * (w->anim.opacity + 1u)) >> 8) << 24) |
                               (g_th.win_border_inner & 0x00FFFFFFu))
                            : g_th.win_border_inner;
                    dui_draw_rrect_outline(&g_fb, vr.x, vr.y, vr.w, vr.h, scaled_cr, 1, bo);
                    if (vr.w > 2 && vr.h > 2 && scaled_cr > 1)
                        dui_draw_rrect_outline(&g_fb, vr.x + 1, vr.y + 1, vr.w - 2, vr.h - 2,
                                scaled_cr - 1, 1, bi);
                }
            } else {
                desk_rect_t logical = { w->x, w->y, w->w, w->h };
                desk_rect_t vr;
                desk_anim_visual_rect(&w->anim, &logical, &vr);
                int32_t base_cr = win_effective_corner(w);
                int32_t scaled_cr = (base_cr > 0 && w->w > 0)
                        ? (int32_t)(((int64_t)base_cr * (int64_t)vr.w) / (int64_t)w->w)
                        : 0;
                if (scaled_cr < 0) scaled_cr = 0;
                if (w->backdrop_style != DESK_BACKDROP_NONE && w->anim.opacity >= 200u) {
                    apply_win_backdrop(order, i, &vr, scaled_cr);
                }
                compose_window_subsurfaces_scaled(w, false, &vr, w->anim.opacity,
                        scaled_cr > 0 ? &vr : NULL, scaled_cr);
                blit_surface_scaled_op(s, vr.x, vr.y, vr.w, vr.h, alpha,
                        w->anim.opacity, scaled_cr > 0 ? &vr : NULL, scaled_cr, NULL);
                compose_window_subsurfaces_scaled(w, true, &vr, w->anim.opacity,
                        scaled_cr > 0 ? &vr : NULL, scaled_cr);
                if (scaled_cr > 0 && w->type == DESK_WIN_TYPE_NORMAL && w->anim.opacity >= 200u) {
                    dui_draw_rrect_outline(&g_fb, vr.x, vr.y, vr.w, vr.h, scaled_cr, 1,
                            g_th.win_border_outer);
                    if (vr.w > 2 && vr.h > 2 && scaled_cr > 1)
                        dui_draw_rrect_outline(&g_fb, vr.x + 1, vr.y + 1, vr.w - 2, vr.h - 2,
                                scaled_cr - 1, 1, g_th.win_border_inner);
                }
            }
            continue;
        }

        /* Direct opaque/NV12 subsurface fast-path: if an above-parent opaque
         * or NV12 subsurface completely covers the compose rect inside w's
         * non-rounded interior, skip backdrop, shadow, frame, border, and parent
         * surface blit — blit ONLY the covering subsurface and anything above it. */
        const subsurface_t* cover_ss = find_covering_opaque_subsurface(w, x0, y0, x1, y1);
        if (cover_ss != NULL) {
            subsurface_t* slist[MAX_SUBSURFACES];
            int sn = 0;
            int sub_limit = g_comp_snap.active ? g_comp_sub_n : MAX_SUBSURFACES;
            subsurface_t* sub_pool = g_comp_snap.active ? g_comp_subsurfaces : g_srv.subsurfaces;
            for (int k = 0; k < sub_limit; k++) {
                subsurface_t* ss = &sub_pool[k];
                if (!ss->used || ss->parent_win_id != w->id) continue;
                if ((ss->flags & DESK_SUBSURF_FLAG_VISIBLE) == 0) continue;
                if (ss->z_order < cover_ss->z_order) continue;
                if (ss->z_order == cover_ss->z_order && ss != cover_ss) continue;
                slist[sn++] = ss;
            }
            for (int a = 1; a < sn; a++) {
                subsurface_t* key = slist[a];
                int b = a - 1;
                while (b >= 0 && slist[b]->z_order > key->z_order) {
                    slist[b + 1] = slist[b];
                    b--;
                }
                slist[b + 1] = key;
            }
            desk_rect_t cbox = { w->x, w->y, w->w, w->h };
            for (int a = 0; a < sn; a++) {
                subsurface_t* ss = slist[a];
                surface_t* sub_s = comp_find_surface(ss->surface_id);
                if (sub_s == NULL || ss->w < 1 || ss->h < 1) continue;
                bool sub_alpha = (sub_s->flags & DESK_SURFACE_FLAG_OPAQUE) == 0 &&
                        (sub_s->format != DESK_FORMAT_NV12);
                const desk_rect_t* box = ((ss->flags & DESK_SUBSURF_FLAG_CLIP_PARENT) != 0)
                        ? &cbox : NULL;
                blit_surface_scaled_op(sub_s, w->x + ss->x, w->y + ss->y,
                        ss->w, ss->h, sub_alpha, 255u, NULL, 0, box);
            }
            continue;
        }

        if (w->backdrop_style != DESK_BACKDROP_NONE) {
            desk_rect_t bd;
            int32_t cr = win_effective_corner(w);
            if (is_decorated(w)) {
                win_outer_rect(w, &bd);
                /* Decorated windows use a single unified frame radius (WIN_RADIUS)
                 * across shadow, backdrop, titlebar, surface clip, and borders so
                 * client corner hints can never diverge from the window chrome. */
                cr = WIN_RADIUS;
            } else {
                bd.x = w->x; bd.y = w->y; bd.w = w->w; bd.h = w->h;
            }
            apply_win_backdrop(order, i, &bd, cr);
            if (!is_decorated(w) && cr > 0 && w->type == DESK_WIN_TYPE_NORMAL) {
                int32_t sh_blur = 0, sh_dy = 0;
                uint32_t sh_col = 0;
                win_shadow_params(w, &sh_blur, &sh_dy, &sh_col);
                uint64_t st0 = perf_now_us();
                desk_shadow_draw_cached(&g_fb, g_clip_x0, g_clip_y0, g_clip_x1, g_clip_y1,
                        bd.x, bd.y, bd.w, bd.h, cr, sh_blur, sh_dy, sh_col);
                g_perf.shadow_us += perf_now_us() - st0;
            }
        }

        /* If client declared an opaque rect covering the entire clipped compose
         * region (e.g. a <Window transparent> app whose backdrop is currently Off),
         * downgrade straight-alpha blend to a write-only opaque copy (2.5x faster). */
        bool win_alpha = alpha;
        if (win_alpha && w->backdrop_style == DESK_BACKDROP_NONE && w->opaque_count > 0) {
            int32_t bx0 = i_max2(w->x, g_clip_x0);
            int32_t by0 = i_max2(w->y, g_clip_y0);
            int32_t bx1 = i_min2(w->x + w->w, g_clip_x1);
            int32_t by1 = i_min2(w->y + w->h, g_clip_y1);
            if (bx0 < bx1 && by0 < by1) {
                for (uint32_t k = 0; k < w->opaque_count; k++) {
                    const desk_rect_t* o = &w->opaque_rects[k];
                    if (rect_covers_box(w->x + o->x, w->y + o->y, o->w, o->h,
                            bx0, by0, bx1, by1)) {
                        win_alpha = false;
                        break;
                    }
                }
            }
        }

        if (!g_comp_snap.active)
            win_capture_title_snap(w);
        draw_window_frame(w);
        if (w->w > (int32_t)s->w || w->h > (int32_t)s->h)
            fill_clipped(w->x, w->y, w->w, w->h, GFX_ARGB(255, 16, 20, 28));
        if (is_decorated(w)) {
            desk_rect_t outer;
            win_outer_rect(w, &outer);
            compose_window_subsurfaces(w, false, &outer, WIN_RADIUS);
            blit_surface(s, w->x, w->y, win_alpha, &outer, WIN_RADIUS);
            compose_window_subsurfaces(w, true, &outer, WIN_RADIUS);
            draw_window_border(w);
        } else {
            int32_t cr = win_effective_corner(w);
            desk_rect_t cbox = { w->x, w->y, w->w, w->h };
            if (cr > 0 && w->type == DESK_WIN_TYPE_NORMAL &&
                    w->backdrop_style == DESK_BACKDROP_NONE) {
                int32_t sh_blur = 0, sh_dy = 0;
                uint32_t sh_col = 0;
                win_shadow_params(w, &sh_blur, &sh_dy, &sh_col);
                desk_shadow_draw_cached(&g_fb, g_clip_x0, g_clip_y0, g_clip_x1, g_clip_y1,
                        cbox.x, cbox.y, cbox.w, cbox.h, cr, sh_blur, sh_dy, sh_col);
            }
            const desk_rect_t* clip_rr = (cr > 0) ? &cbox : NULL;
            compose_window_subsurfaces(w, false, clip_rr, cr);
            blit_surface(s, w->x, w->y, win_alpha, clip_rr, cr);
            compose_window_subsurfaces(w, true, clip_rr, cr);
            if (cr > 0 && w->type == DESK_WIN_TYPE_NORMAL) {
                dui_draw_rrect_outline(&g_fb, cbox.x, cbox.y, cbox.w, cbox.h, cr, 1,
                        g_th.win_border_outer);
                if (cbox.w > 2 && cbox.h > 2 && cr > 1)
                    dui_draw_rrect_outline(&g_fb, cbox.x + 1, cbox.y + 1,
                            cbox.w - 2, cbox.h - 2, cr - 1, 1, g_th.win_border_inner);
            }
            bool show_wbar = g_comp_snap.active
                    ? (win_has_widget_bar(w) &&
                       (w->id == g_comp_snap.widget_hover_id || w->id == g_comp_snap.widget_close_id))
                    : widget_bar_visible(w);
            if (show_wbar) {
                desk_widget_layout_t wlo;
                widget_bar_layout_for(w, &wlo);
                if (clip_touches(wlo.damage.x, wlo.damage.y, wlo.damage.w, wlo.damage.h)) {
                    desk_widget_style_t wst;
                    bool is_glass = (w->backdrop_style != DESK_BACKDROP_NONE) ||
                            ((g_th.title_active_top >> 24) < 230u);
                    desk_widget_style_from_theme(g_th.tl_close, g_th.shadow_color,
                            g_color_scheme == DESK_COLOR_SCHEME_DARK,
                            is_glass, &wst);
                    bool ch = g_comp_snap.active
                            ? (w->id == g_comp_snap.widget_hover_id && g_comp_snap.widget_close_hover)
                            : (g_widget_hover_win == w && g_widget_close_hover);
                    bool cp = g_comp_snap.active
                            ? (w->id == g_comp_snap.widget_close_id && ch)
                            : (g_widget_close_win == w && ch);
                    desk_widget_draw_bar(&g_fb,
                            g_clip_x0, g_clip_y0, g_clip_x1, g_clip_y1,
                            &wlo, &wst, ch, cp, true);
                }
            }
        }
    }

    draw_cursor();
    mask_shape();
    set_clip(0, 0, g_w, g_h);
}

/* Scratch buffer saving the E \ D border strips when a partial damage rect D
 * touches a Glass window that uses live backdrop blur (another window sits
 * behind it). Expanding the internal compose to 4px-aligned E = D + halo and
 * restoring E \ D afterwards guarantees that every pixel inside D gets the
 * exact same full-support 2-pass blur as a full-screen compose (zero cursor
 * trail mosaics, zero drag seams) while leaving all pixels outside D untouched. */
uint32_t* g_halo_save = NULL;
static size_t    g_halo_save_cap = 0;
uint64_t  g_halo_save_last_us = 0;

void free_halo_save(void) {
    if (g_halo_save != NULL) {
        desk_big_free(g_halo_save, g_halo_save_cap * sizeof(uint32_t));
        g_halo_save = NULL;
        g_halo_save_cap = 0;
    }
}

static bool ensure_halo_save(size_t pixels) {
    g_halo_save_last_us = perf_now_us();
    if (pixels <= g_halo_save_cap)
        return true;
    /* Contents never outlive one compose_region(), so no copy on growth. */
    free_halo_save();
    g_halo_save = (uint32_t*)desk_big_alloc(pixels * sizeof(uint32_t));
    if (g_halo_save == NULL)
        return false;
    g_halo_save_cap = pixels;
    return true;
}

static void fb_save_strip(uint32_t** dst_p, int32_t rx0, int32_t ry0, int32_t rx1, int32_t ry1) {
    if (rx0 >= rx1 || ry0 >= ry1) return;
    size_t row_w = (size_t)(rx1 - rx0);
    uint32_t* dst = *dst_p;
    for (int32_t y = ry0; y < ry1; y++) {
        const uint32_t* src = g_fb.px + (size_t)y * (size_t)g_fb.stride_px + (size_t)rx0;
        desk_simd_memcpy(dst, src, row_w * sizeof(uint32_t));
        dst += row_w;
    }
    *dst_p = dst;
}

static void fb_restore_strip(const uint32_t** src_p, int32_t rx0, int32_t ry0, int32_t rx1, int32_t ry1) {
    if (rx0 >= rx1 || ry0 >= ry1) return;
    size_t row_w = (size_t)(rx1 - rx0);
    const uint32_t* src = *src_p;
    for (int32_t y = ry0; y < ry1; y++) {
        uint32_t* dst = g_fb.px + (size_t)y * (size_t)g_fb.stride_px + (size_t)rx0;
        desk_simd_memcpy(dst, src, row_w * sizeof(uint32_t));
        src += row_w;
    }
    *src_p = src;
}

/* Computes the expanded 4px-world-aligned compose rect [ex0, ex1) x [ey0, ey1)
 * needed when D = [x0, x1) x [y0, y1) touches any Glass window that falls back
 * to live backdrop blur. Returns true if expansion is needed. */
static bool compute_live_backdrop_expand(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
        int32_t* out_x0, int32_t* out_y0, int32_t* out_x1, int32_t* out_y1) {
    if (x0 == 0 && y0 == 0 && x1 == g_w && y1 == g_h)
        return false;

    win_t* win_pool = g_comp_snap.active ? g_comp_wins : g_srv.wins;
    int win_limit = g_comp_snap.active ? g_comp_win_n : MAX_WINDOWS;
    win_t* order[MAX_WINDOWS];
    int n = 0;
    bool has_backdrop_any = false;
    bool has_wp = false;
    for (int i = 0; i < win_limit; i++) {
        win_t* w = &win_pool[i];
        if (!w->used || win_is_pending_anim(w) || !w->mapped) continue;
        if (desk_anim_is_genie(&w->anim) || w->anim.opacity == 0u) continue;
        const surface_t* s = comp_find_surface(w->surface_id);
        if (s == NULL) continue;
        if (w->backdrop_style != DESK_BACKDROP_NONE)
            has_backdrop_any = true;
        if (w->type == DESK_WIN_TYPE_DESKTOP &&
                w->x == 0 && w->y == 0 && w->w == g_w && w->h == g_h &&
                (int32_t)s->w == g_w && (int32_t)s->h == g_h &&
                s->format != DESK_FORMAT_NV12)
            has_wp = true;
        order[n++] = w;
    }
    if (!has_backdrop_any)
        return false;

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

    int32_t ex0 = x0, ey0 = y0, ex1 = x1, ey1 = y1;
    int32_t total_halo = 0;
    for (int i = n - 1; i >= 0; i--) {
        const win_t* w = order[i];
        if (w->backdrop_style == DESK_BACKDROP_NONE)
            continue;
        desk_rect_t bd;
        if (!desk_anim_is_identity(&w->anim)) {
            win_extent(w, &bd);
        } else if (is_decorated(w)) {
            win_outer_rect(w, &bd);
        } else {
            bd.x = w->x; bd.y = w->y; bd.w = w->w; bd.h = w->h;
        }
        int32_t rx0 = i_max2(bd.x, ex0);
        int32_t ry0 = i_max2(bd.y, ey0);
        int32_t rx1 = i_min2(bd.x + bd.w, ex1);
        int32_t ry1 = i_min2(bd.y + bd.h, ey1);
        if (rx0 >= rx1 || ry0 >= ry1)
            continue;

        int32_t wh = desk_fx_backdrop_halo(w->backdrop_radius);
        bool needs_live = !has_wp;
        if (!needs_live) {
            int32_t cx0 = rx0 - wh, cy0 = ry0 - wh;
            int32_t cx1 = rx1 + wh, cy1 = ry1 + wh;
            for (int j = 0; j < i; j++) {
                const win_t* lo = order[j];
                if (lo->type == DESK_WIN_TYPE_DESKTOP)
                    continue;
                desk_rect_t ext;
                win_extent(lo, &ext);
                if (ext.x < cx1 && ext.x + ext.w > cx0 &&
                        ext.y < cy1 && ext.y + ext.h > cy0) {
                    needs_live = true;
                    break;
                }
            }
        }
        if (!needs_live)
            continue;

        total_halo += wh;
        if (total_halo > 192) total_halo = 192;
        ex0 = i_clamp((x0 - total_halo) & ~3, 0, g_w);
        ey0 = i_clamp((y0 - total_halo) & ~3, 0, g_h);
        ex1 = i_clamp((x1 + total_halo + 3) & ~3, 0, g_w);
        ey1 = i_clamp((y1 + total_halo + 3) & ~3, 0, g_h);
    }

    if (total_halo == 0 || (ex0 == x0 && ey0 == y0 && ex1 == x1 && ey1 == y1))
        return false;
    *out_x0 = ex0; *out_y0 = ey0; *out_x1 = ex1; *out_y1 = ey1;
    return true;
}

typedef struct {
    uint32_t* px;
    size_t    stride_px;
    int32_t   x0;
    size_t    row_w;
    uint8_t   mode;
    uint8_t   tr, tg, tb;
    uint8_t   sr, sg, sb;
} disp_filter_ctx_t;

static void disp_filter_strip_cb(int32_t y0, int32_t y1, void* arg) {
    const disp_filter_ctx_t* c = (const disp_filter_ctx_t*)arg;
    if (c->mode == 1u) {
        for (int32_t y = y0; y < y1; y++) {
            uint32_t* row = c->px + (size_t)y * c->stride_px + (size_t)c->x0;
            desk_simd_color_filter_mono_row(row, c->row_w, c->tr, c->tg, c->tb);
        }
    } else if (c->mode == 2u) {
        for (int32_t y = y0; y < y1; y++) {
            uint32_t* row = c->px + (size_t)y * c->stride_px + (size_t)c->x0;
            desk_simd_color_filter_duotone_row(row, c->row_w,
                    c->sr, c->sg, c->sb, c->tr, c->tg, c->tb);
        }
    }
}

/* Final display-output color post-pass over the composited damage rect
 * [x0, x1) x [y0, y1). Runs in-place on `g_fb` using 16-pixel ARM64 NEON
 * (and 4-core strip parallelism for large rects), uniformly transforming
 * icons, video, 3D, wallpaper, windows, and cursor with zero app changes. */
static void apply_display_color_filter(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    if (g_th.display_color_mode == 0u || g_fb.px == NULL)
        return;
    int32_t rw = x1 - x0;
    int32_t rh = y1 - y0;
    if (rw <= 0 || rh <= 0)
        return;
    disp_filter_ctx_t ctx;
    ctx.px        = g_fb.px;
    ctx.stride_px = (size_t)g_fb.stride_px;
    ctx.x0        = x0;
    ctx.row_w     = (size_t)rw;
    ctx.mode      = g_th.display_color_mode;
    ctx.tr        = g_th.display_tint_r;
    ctx.tg        = g_th.display_tint_g;
    ctx.tb        = g_th.display_tint_b;
    ctx.sr        = g_th.display_shadow_r;
    ctx.sg        = g_th.display_shadow_g;
    ctx.sb        = g_th.display_shadow_b;
    if (rh >= 64 && (int64_t)rw * (int64_t)rh >= 262144) {
        desk_mt_parallel_rows(y0, y1, 32, disp_filter_strip_cb, &ctx);
    } else {
        disp_filter_strip_cb(y0, y1, &ctx);
    }
    if (ctx.mode == 2u && g_shape_nonrect &&
            (ctx.sr != 0u || ctx.sg != 0u || ctx.sb != 0u)) {
        set_clip(x0, y0, x1, y1);
        mask_shape();
        set_clip(0, 0, g_w, g_h);
    }
}

/* Opaque region subtraction: when a large opaque window partially covers the
 * compose rect [x0, x1) x [y0, y1) (e.g. during window drag where the merged
 * damage box includes shadow + exposed trail), split the rect into up to 5
 * disjoint sub-rects around the topmost opaque window's interior so the 75-85%
 * occluded center skips fill_clipped, wallpaper, and every lower window! */
static void compose_region_sub_opaque(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    int64_t total_area = (int64_t)(x1 - x0) * (int64_t)(y1 - y0);
    if (total_area >= 131072) {
        win_t* win_pool = g_comp_snap.active ? g_comp_wins : g_srv.wins;
        int win_limit = g_comp_snap.active ? g_comp_win_n : MAX_WINDOWS;
        win_t* order[MAX_WINDOWS];
        int n = 0;
        for (int i = 0; i < win_limit; i++) {
            win_t* w = &win_pool[i];
            if (!w->used || win_is_pending_anim(w) || !w->mapped) continue;
            if (w->type == DESK_WIN_TYPE_DESKTOP) continue;
            if (!desk_anim_is_identity(&w->anim)) continue;
            desk_rect_t ext;
            win_extent(w, &ext);
            if (ext.x >= x1 || ext.x + ext.w <= x0 || ext.y >= y1 || ext.y + ext.h <= y0)
                continue;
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
        for (int i = n - 1; i >= 0; i--) {
            const win_t* w = order[i];
            if (w->backdrop_style != DESK_BACKDROP_NONE)
                break;
            int32_t ox0, oy0, ox1, oy1;
            if (!win_opaque_inner_rect(w, &ox0, &oy0, &ox1, &oy1))
                continue;
            int32_t cx0 = i_max2(ox0, x0), cy0 = i_max2(oy0, y0);
            int32_t cx1 = i_min2(ox1, x1), cy1 = i_min2(oy1, y1);
            if (cx0 >= cx1 || cy0 >= cy1)
                continue;
            /* Already 100% covered -> single compose_region_inner hits O(1) fast path. */
            if (cx0 == x0 && cy0 == y0 && cx1 == x1 && cy1 == y1)
                break;
            int64_t cov_area = (int64_t)(cx1 - cx0) * (int64_t)(cy1 - cy0);
            if (cov_area >= 65536 && cov_area * 4 >= total_area) {
                if (cy0 > y0) compose_region_inner(x0, y0, x1, cy0);
                if (y1 > cy1) compose_region_inner(x0, cy1, x1, y1);
                if (cx0 > x0) compose_region_inner(x0, cy0, cx0, cy1);
                if (x1 > cx1) compose_region_inner(cx1, cy0, x1, cy1);
                compose_region_inner(cx0, cy0, cx1, cy1);
                return;
            }
        }
    }
    compose_region_inner(x0, y0, x1, y1);
}

void compose_region(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    x0 = i_clamp(x0, 0, g_w);
    y0 = i_clamp(y0, 0, g_h);
    x1 = i_clamp(x1, 0, g_w);
    y1 = i_clamp(y1, 0, g_h);
    if (x0 >= x1 || y0 >= y1)
        return;

    int32_t ex0, ey0, ex1, ey1;
    if (!compute_live_backdrop_expand(x0, y0, x1, y1, &ex0, &ey0, &ex1, &ey1)) {
        compose_region_sub_opaque(x0, y0, x1, y1);
        apply_display_color_filter(x0, y0, x1, y1);
        return;
    }

    size_t top_px = (size_t)(ex1 - ex0) * (size_t)(y0 - ey0);
    size_t bot_px = (size_t)(ex1 - ex0) * (size_t)(ey1 - y1);
    size_t lft_px = (size_t)(x0 - ex0)  * (size_t)(y1 - y0);
    size_t rgt_px = (size_t)(ex1 - x1)  * (size_t)(y1 - y0);
    size_t total_px = top_px + bot_px + lft_px + rgt_px;
    if (total_px == 0u || !ensure_halo_save(total_px)) {
        compose_region_inner(x0, y0, x1, y1);
        apply_display_color_filter(x0, y0, x1, y1);
        return;
    }

    uint32_t* wptr = g_halo_save;
    fb_save_strip(&wptr, ex0, ey0, ex1, y0);
    fb_save_strip(&wptr, ex0, y1,  ex1, ey1);
    fb_save_strip(&wptr, ex0, y0,  x0,  y1);
    fb_save_strip(&wptr, x1,  y0,  ex1, y1);

    compose_region_inner(ex0, ey0, ex1, ey1);

    const uint32_t* rptr = g_halo_save;
    fb_restore_strip(&rptr, ex0, ey0, ex1, y0);
    fb_restore_strip(&rptr, ex0, y1,  ex1, ey1);
    fb_restore_strip(&rptr, ex0, y0,  x0,  y1);
    fb_restore_strip(&rptr, x1,  y0,  ex1, y1);
    apply_display_color_filter(x0, y0, x1, y1);
}

/* Emit coalesced damage for an active interactive drag: only the last actually
 * composited rect and the current window rect are damaged, avoiding bloated
 * bounding boxes from intermediate undrawn mouse motion samples. */
void drag_flush_damage(void) {
    if (!g_drag_dirty)
        return;
    if (g_drag_drawn_valid)
        damage_rect(g_drag_drawn_rect.x, g_drag_drawn_rect.y,
                g_drag_drawn_rect.w, g_drag_drawn_rect.h);
    if (g_drag_win != NULL && g_drag_win->used && g_drag_win->mapped) {
        damage_win(g_drag_win);
        win_extent(g_drag_win, &g_drag_drawn_rect);
        g_drag_drawn_valid = true;
    } else {
        g_drag_drawn_valid = false;
    }
    g_drag_dirty = false;
}

/* Composes the damage and queues it for the display; true when there is
 * something to flush. Called with g_lock HELD; temporarily releases g_lock
 * around the heavy pixel composition + display copy so mouse/kbd/touch input
 * threads run completely unblocked, then re-acquires g_lock before returning. */
bool compose_damage(void) {
    drag_flush_damage();
    bool do_all = g_damage_all;
    bool count_fps = do_all || g_damage_non_hud;
    int n_dmg = g_damage_n;
    desk_rect_t dmg[DAMAGE_MAX];
    if (!do_all) {
        if (n_dmg == 0)
            return false;
        memcpy(dmg, g_damage, (size_t)n_dmg * sizeof(desk_rect_t));
    }
    /* Clear live damage before unlocking so input events arriving mid-compose
     * cleanly accumulate into the next frame without losing any damage rect. */
    g_damage_all = false;
    g_damage_n = 0;
    g_damage_non_hud = false;

    /* Pre-refresh titlebar caches (O(1) key hash on cache hit) and pack ONLY
     * active visible windows, used surfaces, and visible subsurfaces into
     * compact NEON-copied snapshot arrays (~3 KiB vs 175.5 KiB per frame!). */
    int n_win = 0, n_surf = 0, n_sub = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        win_t* w = &g_srv.wins[i];
        if (!w->used || win_is_pending_anim(w)) continue;
        bool genie = desk_anim_is_genie(&w->anim);
        if (!w->mapped && !genie) continue;
        if (!genie && w->anim.opacity == 0u) continue;
        if (is_decorated(w))
            win_capture_title_snap(w);
        n_win++;
    }
    for (int i = 0; i < MAX_SURFACES; i++) {
        if (g_srv.surfaces[i].used) n_surf++;
    }
    for (int i = 0; i < MAX_SUBSURFACES; i++) {
        if (g_srv.subsurfaces[i].used &&
                (g_srv.subsurfaces[i].flags & DESK_SUBSURF_FLAG_VISIBLE) != 0)
            n_sub++;
    }
    if (!comp_ensure_snap_caps(n_win, n_surf, n_sub)) {
        /* Extreme OOM fallback: restore damage and retry next frame. */
        if (do_all) g_damage_all = true;
        else {
            for (int i = 0; i < n_dmg; i++)
                damage_rect(dmg[i].x, dmg[i].y, dmg[i].w, dmg[i].h);
        }
        return false;
    }
    g_comp_win_n = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        const win_t* w = &g_srv.wins[i];
        if (!w->used || win_is_pending_anim(w)) continue;
        bool genie = desk_anim_is_genie(&w->anim);
        if (!w->mapped && !genie) continue;
        if (!genie && w->anim.opacity == 0u) continue;
        desk_simd_memcpy(&g_comp_wins[g_comp_win_n++], w, sizeof(win_t));
    }
    g_comp_surf_n = 0;
    for (int i = 0; i < MAX_SURFACES; i++) {
        if (!g_srv.surfaces[i].used) continue;
        desk_simd_memcpy(&g_comp_surfaces[g_comp_surf_n++], &g_srv.surfaces[i], sizeof(surface_t));
    }
    g_comp_sub_n = 0;
    for (int i = 0; i < MAX_SUBSURFACES; i++) {
        const subsurface_t* ss = &g_srv.subsurfaces[i];
        if (!ss->used || (ss->flags & DESK_SUBSURF_FLAG_VISIBLE) == 0) continue;
        desk_simd_memcpy(&g_comp_subsurfaces[g_comp_sub_n++], ss, sizeof(subsurface_t));
    }
    g_comp_snap.ptr_x = g_ptr_x;
    g_comp_snap.ptr_y = g_ptr_y;
    g_comp_snap.cursor_draw = resolve_cursor_locked(&g_comp_snap.cursor_id);
    g_comp_snap.widget_hover_id = (g_widget_hover_win != NULL && g_widget_hover_win->used)
            ? g_widget_hover_win->id : 0;
    g_comp_snap.widget_close_hover = g_widget_close_hover;
    g_comp_snap.widget_close_id = (g_widget_close_win != NULL && g_widget_close_win->used)
            ? g_widget_close_win->id : 0;
    g_comp_snap.active = true;

    pthread_mutex_unlock(&g_lock);

    uint64_t ct0 = perf_now_us();
    if (do_all) {
        compose_region(0, 0, g_w, g_h);
        sync_cpu_fb_to_disp(0, 0, g_w, g_h);
    } else {
        for (int i = 0; i < n_dmg; i++) {
            const desk_rect_t* r = &dmg[i];
            compose_region(r->x, r->y, r->x + r->w, r->y + r->h);
            sync_cpu_fb_to_disp(r->x, r->y, r->x + r->w, r->y + r->h);
        }
    }
    uint64_t dt = perf_now_us() - ct0;

    pthread_mutex_lock(&g_lock);
    g_comp_snap.active = false;
    comp_drain_deferred_frees_locked();

    g_perf.compose_us += dt;
    g_perf.frames++;
    if (dt > g_perf.max_frame_us) g_perf.max_frame_us = dt;
    if (count_fps)
        desk_fps_record_frame(perf_now_us());

    if (do_all) {
        g_flush_all = true;
        g_flush_n = 0;
    } else {
        int32_t phys_w = (g_phys_w > 0) ? g_phys_w : g_w;
        int32_t phys_h = (g_phys_h > 0) ? g_phys_h : g_h;
        for (int i = 0; i < n_dmg; i++) {
            if (g_flush_all) break;
            desk_rect_t pr;
            if (!desk_rotate_rect_logical_to_phys(g_rotation, phys_w, phys_h, &dmg[i], &pr))
                continue;
            if (g_flush_n < DAMAGE_MAX) {
                grect_t* f = &g_flush_rects[g_flush_n++];
                f->x = pr.x; f->y = pr.y;
                f->w = pr.w; f->h = pr.h;
            } else {
                g_flush_all = true;
            }
        }
    }
    return true;
}

void emit_frame_done(void) {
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

