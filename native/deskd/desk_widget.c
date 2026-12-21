/* desk_widget — Slim top-centered floating control bar for desktop widgets. */
#include "desk_widget.h"

#include <dui/dui_draw.h>

static inline int32_t w_min(int32_t a, int32_t b) { return a < b ? a : b; }
static inline int32_t w_max(int32_t a, int32_t b) { return a > b ? a : b; }
static inline int32_t w_clamp(int32_t v, int32_t lo, int32_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
static inline float wf_abs(float v) { return v < 0.0f ? -v : v; }
static inline float wf_min(float a, float b) { return a < b ? a : b; }
static inline float wf_clamp(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline uint32_t w_blend_px(uint32_t dst, uint32_t src) {
    uint32_t sa = src >> 24;
    if (sa == 0u) return dst;
    if (sa == 255u) return src | 0xFF000000u;
    uint32_t inv = 255u - sa;
    uint32_t sr = (src >> 16) & 0xFFu, sg = (src >> 8) & 0xFFu, sb = src & 0xFFu;
    uint32_t dr = (dst >> 16) & 0xFFu, dg = (dst >> 8) & 0xFFu, db = dst & 0xFFu;
    uint32_t r = sr * sa + dr * inv + 128u; r = (r + (r >> 8)) >> 8;
    uint32_t g = sg * sa + dg * inv + 128u; g = (g + (g >> 8)) >> 8;
    uint32_t b = sb * sa + db * inv + 128u; b = (b + (b >> 8)) >> 8;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

/* Signed distance to segment (ax,ay)-(bx,by). */
static float w_sd_seg(float px, float py, float ax, float ay, float bx, float by) {
    float pax = px - ax, pay = py - ay;
    float bax = bx - ax, bay = by - ay;
    float denom = bax * bax + bay * bay;
    float h = denom > 1e-6f ? wf_clamp((pax * bax + pay * bay) / denom, 0.0f, 1.0f) : 0.0f;
    float dx = pax - bax * h;
    float dy = pay - bay * h;
    return __builtin_sqrtf(dx * dx + dy * dy);
}

void desk_widget_compute_layout(const desk_rect_t* win_rect,
        const desk_rect_t* work_area, desk_widget_layout_t* out) {
    if (win_rect == NULL || work_area == NULL || out == NULL)
        return;

    int32_t bar_h = DESK_WIDGET_BAR_H;
    int32_t bar_w = (win_rect->w * 46) / 100;
    if (win_rect->w < DESK_WIDGET_BAR_MIN_W) {
        bar_w = w_max(win_rect->w, 72);
    } else {
        bar_w = w_clamp(bar_w, DESK_WIDGET_BAR_MIN_W, DESK_WIDGET_BAR_MAX_W);
    }
    if (work_area->w > 12 && bar_w > work_area->w - 12)
        bar_w = work_area->w - 12;

    int32_t bar_x = win_rect->x + (win_rect->w - bar_w) / 2;
    int32_t min_x = work_area->x + 6;
    int32_t max_x = work_area->x + work_area->w - bar_w - 6;
    if (max_x >= min_x)
        bar_x = w_clamp(bar_x, min_x, max_x);

    int32_t bar_y = win_rect->y - bar_h - DESK_WIDGET_BAR_GAP;
    bool flipped = false;
    if (bar_y < work_area->y + 4) {
        flipped = true;
        int32_t below_y = win_rect->y + win_rect->h + DESK_WIDGET_BAR_GAP;
        if (win_rect->h < 96 && below_y + bar_h <= work_area->y + work_area->h - 4) {
            bar_y = below_y;
        } else {
            bar_y = w_max(win_rect->y + 6, work_area->y + 4);
        }
    }

    out->bar.x = bar_x;
    out->bar.y = bar_y;
    out->bar.w = bar_w;
    out->bar.h = bar_h;
    out->flipped = flipped;

    /* Concentric right-side circular close button nested in the right cap. */
    out->close_cx = bar_x + bar_w - (bar_h / 2);
    out->close_cy = bar_y + (bar_h / 2);
    out->close_r = DESK_WIDGET_CLOSE_R;
    out->close_hit_r = DESK_WIDGET_CLOSE_HIT_R;

    /* Hover-continuity bridge between the mini-bar and the widget top/bottom edge. */
    int32_t bx0 = bar_x - 4;
    int32_t bx1 = bar_x + bar_w + 4;
    int32_t by0 = bar_y;
    int32_t by1 = bar_y + bar_h;
    if (bar_y + bar_h <= win_rect->y) {
        by1 = win_rect->y + 4;
    } else if (bar_y >= win_rect->y + win_rect->h) {
        by0 = win_rect->y + win_rect->h - 4;
    }
    out->bridge.x = bx0;
    out->bridge.y = by0;
    out->bridge.w = bx1 - bx0;
    out->bridge.h = by1 - by0;

    /* Full paint + ambient shadow bounds so show/hide/drag leaves 0 ghosting. */
    out->damage.x = bar_x - DESK_WIDGET_SHADOW_PAD;
    out->damage.y = bar_y - DESK_WIDGET_SHADOW_PAD;
    out->damage.w = bar_w + 2 * DESK_WIDGET_SHADOW_PAD;
    out->damage.h = bar_h + 2 * DESK_WIDGET_SHADOW_PAD + DESK_WIDGET_SHADOW_DY;
}

int desk_widget_hit_bar(const desk_widget_layout_t* layout, int32_t x, int32_t y) {
    if (layout == NULL)
        return DESK_WIDGET_HIT_NONE;

    /* Priority 1: right-side circular close button (generous circular target). */
    int32_t cdx = x - layout->close_cx;
    int32_t cdy = y - layout->close_cy;
    int32_t hr = layout->close_hit_r;
    if (cdx * cdx + cdy * cdy <= hr * hr)
        return DESK_WIDGET_HIT_CLOSE;

    /* Priority 2: slim pill bar body (exact capsule hit test). */
    const desk_rect_t* b = &layout->bar;
    if (x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h) {
        int32_t r = b->h / 2;
        int32_t cy = b->y + r;
        if (x < b->x + r) {
            int32_t lx = x - (b->x + r);
            int32_t ly = y - cy;
            if (lx * lx + ly * ly > r * r)
                goto check_bridge;
        } else if (x >= b->x + b->w - r) {
            int32_t rx = x - (b->x + b->w - r);
            int32_t ry = y - cy;
            if (rx * rx + ry * ry > r * r)
                goto check_bridge;
        }
        return DESK_WIDGET_HIT_DRAG;
    }

check_bridge:
    /* Priority 3: invisible hover-continuity strip between bar and widget. */
    if (x >= layout->bridge.x && x < layout->bridge.x + layout->bridge.w &&
            y >= layout->bridge.y && y < layout->bridge.y + layout->bridge.h)
        return DESK_WIDGET_HIT_BRIDGE;

    return DESK_WIDGET_HIT_NONE;
}

void desk_widget_style_from_theme(uint32_t close_color, uint32_t shadow_color,
        bool dark_scheme, bool is_glass, desk_widget_style_t* out) {
    if (out == NULL)
        return;

    uint32_t close_base = ((close_color & 0x00FFFFFFu) != 0u)
            ? (close_color | 0xFF000000u) : 0xFFFF5F57u;
    uint32_t sh_rgb = shadow_color & 0x00FFFFFFu;
    uint32_t cr = ((close_base >> 16) & 0xFFu) * 80u / 100u;
    uint32_t cg = ((close_base >> 8) & 0xFFu) * 80u / 100u;
    uint32_t cb = (close_base & 0xFFu) * 80u / 100u;

    if (dark_scheme) {
        out->bg_fill       = is_glass ? 0xBA0E1626u : 0xDC1E222Bu;
        out->border_outer  = 0x70000000u;
        out->border_inner  = is_glass ? 0x42FFFFFFu : 0x2CFFFFFFu;
        out->grip_col      = is_glass ? 0x9EFFFFFFu : 0x82FFFFFFu;
        out->shadow_col    = 0x52000000u | sh_rgb;
    } else {
        out->bg_fill       = 0xE6F4F6FAu;
        out->border_outer  = 0x38000000u;
        out->border_inner  = 0xB8FFFFFFu;
        out->grip_col      = 0x6E1E293Bu;
        out->shadow_col    = 0x36000000u;
    }
    out->close_fill    = close_base;
    out->close_pressed = 0xFF000000u | (cr << 16) | (cg << 8) | cb;
    out->close_ring    = dark_scheme ? 0x40000000u : 0x34000000u;
    out->close_glyph   = 0xE64D0000u;
}

void desk_widget_draw_bar(gfx_t* fb,
        int32_t clip_x0, int32_t clip_y0, int32_t clip_x1, int32_t clip_y1,
        const desk_widget_layout_t* layout,
        const desk_widget_style_t* style,
        bool close_hover, bool close_pressed, bool show_glyph) {
    if (fb == NULL || fb->px == NULL || layout == NULL || style == NULL)
        return;

    int32_t cx0 = w_max(0, clip_x0);
    int32_t cy0 = w_max(0, clip_y0);
    int32_t cx1 = w_min(fb->w, clip_x1);
    int32_t cy1 = w_min(fb->h, clip_y1);
    if (cx0 >= cx1 || cy0 >= cy1)
        return;

    const desk_rect_t* b = &layout->bar;
    int32_t pill_r = b->h / 2;

    /* 1. Soft ambient shadow outside the slim pill bar. */
    dui_draw_shadow_outside_rrect(fb, b->x, b->y, b->w, b->h, pill_r,
            DESK_WIDGET_SHADOW_BLUR, DESK_WIDGET_SHADOW_DY, style->shadow_col);

    /* 2. Frosted translucent pill fill + crisp outer/inner hairline rims. */
    dui_draw_rrect_fill(fb, b->x, b->y, b->w, b->h, pill_r, style->bg_fill);
    dui_draw_rrect_outline(fb, b->x, b->y, b->w, b->h, pill_r, 1, style->border_outer);
    if (b->w > 4 && b->h > 4 && pill_r > 1) {
        dui_draw_rrect_outline(fb, b->x + 1, b->y + 1, b->w - 2, b->h - 2,
                pill_r - 1, 1, style->border_inner);
    }

    /* 3. Slim horizontal grab-handle pill centered in the drag region left of close. */
    int32_t drag_x0 = b->x + 12;
    int32_t drag_x1 = layout->close_cx - layout->close_r - 9;
    int32_t drag_avail = drag_x1 - drag_x0;
    if (drag_avail >= 16) {
        int32_t grip_w = w_clamp((drag_avail * 68) / 100, 16, 48);
        int32_t grip_h = 3;
        int32_t grip_x = drag_x0 + (drag_avail - grip_w) / 2;
        int32_t grip_y = b->y + (b->h - grip_h) / 2;
        dui_draw_rrect_fill(fb, grip_x, grip_y, grip_w, grip_h, 1, style->grip_col);
    }

    /* 4. Right-side circular close button with crisp AA circle + concentric ring + 'x'. */
    float cx = (float)layout->close_cx;
    float cy = (float)layout->close_cy;
    float rad = (float)layout->close_r;
    uint32_t fill = close_pressed ? style->close_pressed : style->close_fill;
    uint32_t fill_a = (close_hover || close_pressed) ? 255u : 228u;
    fill = (fill & 0x00FFFFFFu) | (fill_a << 24);

    int32_t x0 = w_max(cx0, layout->close_cx - layout->close_r - 2);
    int32_t y0 = w_max(cy0, layout->close_cy - layout->close_r - 2);
    int32_t x1 = w_min(cx1, layout->close_cx + layout->close_r + 3);
    int32_t y1 = w_min(cy1, layout->close_cy + layout->close_r + 3);

    float arm = rad * 0.40f;
    float stroke = rad * 0.145f;
    uint32_t ring_a_base = style->close_ring >> 24;
    uint32_t glyph_rgb = style->close_glyph & 0x00FFFFFFu;
    uint32_t glyph_a_base = close_pressed ? 255u : (style->close_glyph >> 24);

    for (int32_t py = y0; py < y1; py++) {
        float ly = ((float)py + 0.5f) - cy;
        uint32_t* row = fb->px + (uint32_t)py * (uint32_t)fb->stride_px;
        for (int32_t px = x0; px < x1; px++) {
            float lx = ((float)px + 0.5f) - cx;
            float dist = __builtin_sqrtf(lx * lx + ly * ly);
            float cov = wf_clamp(rad + 0.5f - dist, 0.0f, 1.0f);
            if (cov <= 0.0f)
                continue;

            uint32_t fa = (uint32_t)((float)fill_a * cov + 0.5f);
            uint32_t out_px = w_blend_px(row[px], (fill & 0x00FFFFFFu) | (fa << 24));

            /* Subtle 1px outer ring for crisp edge separation on light/dark pills. */
            float ring_d = wf_abs(dist - (rad - 0.5f));
            float ring_cov = wf_clamp(0.65f - ring_d, 0.0f, 1.0f) * cov;
            if (ring_cov > 0.0f && ring_a_base > 0u) {
                uint32_t ra = (uint32_t)((float)ring_a_base * ring_cov + 0.5f);
                out_px = w_blend_px(out_px, (style->close_ring & 0x00FFFFFFu) | (ra << 24));
            }

            /* Crisp SDF 'x' glyph inside the circular close button. */
            if (show_glyph || close_hover || close_pressed) {
                float d1 = w_sd_seg(lx, ly, -arm, -arm, arm, arm) - stroke;
                float d2 = w_sd_seg(lx, ly,  arm, -arm, -arm, arm) - stroke;
                float gd = wf_min(d1, d2);
                float gcov = wf_clamp(0.5f - gd, 0.0f, 1.0f) * cov;
                if (gcov > 0.0f) {
                    uint32_t ga = (uint32_t)((float)glyph_a_base * gcov + 0.5f);
                    out_px = w_blend_px(out_px, glyph_rgb | (ga << 24));
                }
            }

            row[px] = out_px;
        }
    }
}
