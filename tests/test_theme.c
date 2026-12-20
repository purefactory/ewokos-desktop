/* Host unit tests for shared desktop tokens (include/desk/theme.h) and the
 * anti-aliased drawing primitives (libdui/src/dui_draw.c). */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include "desk/theme.h"
#include "dui/dui_draw.h"
#include "dui/font.h"

static int g_passed, g_failed;

#define CHECK(cond) do { \
    if (cond) { g_passed++; } else { \
        g_failed++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

static uint32_t px_at(gfx_t* g, int32_t x, int32_t y) {
    return g->px[(uint32_t)y * (uint32_t)g->stride_px + (uint32_t)x];
}
static int alpha_of(uint32_t c) { return (int)(c >> 24); }

static void test_tokens(void) {
    /* typography: minimum >= 15px, ordered scale */
    CHECK(T_TEXT_MIN_PX >= 15);
    CHECK(DUI_FONT_MIN_PX >= 15);
    CHECK(DUI_TEXT_CAPTION_PX >= 15);
    CHECK(DUI_TEXT_TITLE_PX >= DUI_TEXT_BODY_PX);
    /* window geometry (spec §1) */
    CHECK(T_WIN_RADIUS == 10);
    CHECK(T_TITLE_H == 38);
    CHECK(T_WIN_BORDER == 1);
    CHECK(T_TL_D == 12);
    CHECK(T_TL_PITCH == 20);
    CHECK(T_TL_PAD == 14);
    CHECK(T_TL_HIT == 20);
    CHECK(T_TL_PITCH > T_TL_D);           /* circles do not overlap */
    CHECK(T_TL_HIT >= T_TL_D);            /* hit box covers circle */
    CHECK(T_SHADOW_BLUR == 32);
    CHECK(T_SHADOW_DY == 8);
    /* traffic light colours */
    CHECK((T_TL_RED & 0xFFFFFFu) == 0xFF5F57u);
    CHECK((T_TL_YELLOW & 0xFFFFFFu) == 0xFEBC2Eu);
    CHECK((T_TL_GREEN & 0xFFFFFFu) == 0x28C840u);
    /* shadow alpha: active 30/255, inactive 16/255 (soft, semi-transparent) */
    CHECK((T_SHADOW_ACTIVE >> 24) > (T_SHADOW_INACTIVE >> 24));
    CHECK((T_SHADOW_ACTIVE >> 24) >= 24 && (T_SHADOW_ACTIVE >> 24) <= 36);
    CHECK((T_SHADOW_INACTIVE >> 24) >= 10 && (T_SHADOW_INACTIVE >> 24) <= 20);
    /* shell tokens sane */
    CHECK(T_MENUBAR_H == 32);
    CHECK(T_DOCK_H == 72);
    CHECK(T_DOCK_ICON == 48);
    CHECK(T_DOCK_PITCH > T_DOCK_ICON);
    CHECK(T_DOCK_RADIUS > 0 && T_DOCK_RADIUS < T_DOCK_H / 2);
    CHECK(T_DOCK_HOVER_SCALE == 118);
    /* all traffic-light positions stay inside the titlebar */
    int32_t cy = T_TITLE_H / 2;
    CHECK(cy - T_TL_RADIUS >= 0 && cy + T_TL_RADIUS <= T_TITLE_H);
    int32_t last_cx = T_TL_PAD + 2 * T_TL_PITCH;
    CHECK(last_cx + T_TL_HIT / 2 <= 200);
}

static void test_rrect(void) {
    enum { W = 40, H = 40 };
    static uint32_t buf[(W + 2) * (H + 2)];
    gfx_t g;
    gfx_init(&g, buf, W + 2, H + 2, (W + 2) * 4);
    for (int i = 0; i < (W + 2) * (H + 2); i++) buf[i] = 0;
    /* draw rrect at 1,1 size 40x40 radius 10, opaque white */
    dui_draw_rrect_fill(&g, 1, 1, W, H, 10, 0xFFFFFFFFu);
    /* centre opaque, exact colour */
    CHECK(px_at(&g, 1 + W / 2, 1 + H / 2) == 0xFFFFFFFFu);
    CHECK(alpha_of(px_at(&g, 1 + 4, 1 + 4)) == 255);
    /* corner outside the rounded outline stays untouched (alpha 0) */
    CHECK(px_at(&g, 1, 1) == 0);
    CHECK(px_at(&g, 1 + W - 1, 1) == 0);
    CHECK(px_at(&g, 1, 1 + H - 1) == 0);
    CHECK(px_at(&g, 1 + W - 1, 1 + H - 1) == 0);
    /* corner AA: the pixel diagonal at (1+2,1+2) has partial coverage */
    {
        int a = alpha_of(px_at(&g, 1 + 3, 1 + 2));
        CHECK(a > 0 && a < 255);
    }
    /* no out-of-bounds writes: guard border pixels untouched */
    for (int x = 0; x < W + 2; x++) { CHECK(buf[x] == 0); CHECK(buf[(H + 1) * (W + 2) + x] == 0); }
    for (int y = 0; y < H + 2; y++) { CHECK(buf[y * (W + 2)] == 0); CHECK(buf[y * (W + 2) + W + 1] == 0); }
    /* off-screen draws must not crash or write */
    dui_draw_rrect_fill(&g, -100, -100, 50, 50, 10, 0xFFFFFFFFu);
    CHECK(px_at(&g, 1 + W / 2, 1 + H / 2) == 0xFFFFFFFFu);
    /* alpha-over blending: 50% red over opaque blue -> purple-ish, opaque */
    uint32_t bg = 0xFF0000FFu;
    gfx_fill(&g, 0, 0, W + 2, H + 2, bg);
    dui_draw_rrect_fill(&g, 1, 1, 20, 20, 4, 0x80FF0000u);
    uint32_t c = px_at(&g, 10, 10);
    CHECK(alpha_of(c) == 255);
    CHECK(((c >> 16) & 0xFF) > 100 && ((c >> 16) & 0xFF) < 180);
    CHECK((c & 0xFF) > 60 && (c & 0xFF) < 160);
}

static void test_outline_circle(void) {
    enum { W = 32, H = 32 };
    static uint32_t buf[W * H];
    gfx_t g;
    gfx_init(&g, buf, W, H, W * 4);
    memset(buf, 0, sizeof(buf));
    dui_draw_rrect_outline(&g, 2, 2, 28, 28, 6, 1, 0xFFFFFFFFu);
    /* outline pixels present, interior empty */
    CHECK(alpha_of(px_at(&g, 2 + 14, 2)) > 200);
    CHECK(alpha_of(px_at(&g, 2, 2 + 14)) > 200);
    CHECK(alpha_of(px_at(&g, 16, 16)) == 0);
    /* 1px thickness: inner pixel just inside the top edge stays clear */
    CHECK(alpha_of(px_at(&g, 16, 2 + 1)) == 0);
    /* corner outside rounded outline clear */
    CHECK(px_at(&g, 2, 2) == 0);

    memset(buf, 0, sizeof(buf));
    dui_draw_circle_fill(&g, 16, 16, 6, 0xFFFFFFFFu);
    CHECK(px_at(&g, 16, 16) == 0xFFFFFFFFu);
    CHECK(px_at(&g, 16 + 4, 16) == 0xFFFFFFFFu);
    CHECK(alpha_of(px_at(&g, 16 + 5, 16)) > 200); /* AA inside edge */
    { int a = alpha_of(px_at(&g, 16 + 4, 16 + 4)); CHECK(a > 0 && a < 255); }
    CHECK(px_at(&g, 16 + 9, 16) == 0);           /* outside */
    CHECK(px_at(&g, 16, 16 + 9) == 0);
    /* circle touched no border guard */
    CHECK(px_at(&g, 0, 0) == 0);
}

static void test_shadow_frost(void) {
    enum { W = 64, H = 64 };
    static uint32_t buf[W * H];
    gfx_t g;
    gfx_init(&g, buf, W, H, W * 4);
    gfx_fill(&g, 0, 0, W, H, 0xFF202020u);

    /* shadow: outside below the rect gets darker, far away untouched,
     * inside the rect is not painted brighter than the shadow alpha. */
    dui_draw_shadow(&g, 16, 10, 32, 24, 6, 12, 6, T_SHADOW_ACTIVE);
    uint32_t inside = px_at(&g, 32, 22);
    uint32_t below = px_at(&g, 32, 10 + 24 + 6 + 3);
    uint32_t away = px_at(&g, 4, 4);
    CHECK(inside < 0xFF202020u);        /* shadow darkened the inside */
    CHECK(below < 0xFF202020u);         /* visible outside the rect */
    CHECK(away == 0xFF202020u);         /* clipped by blur */
    /* shadow never makes a pixel fully transparent on opaque background */
    CHECK(alpha_of(inside) == 255 && alpha_of(below) == 255);

    /* frost: vertical gradient top->bottom inside rounded clip */
    gfx_fill(&g, 0, 0, W, H, 0xFF000000u);
    dui_draw_frost(&g, 8, 8, 48, 40, 8, 0xFFFFFFFFu, 0xFF000000u);
    uint32_t top = px_at(&g, 32, 8);
    uint32_t bot = px_at(&g, 32, 8 + 38);
    CHECK(((top >> 16) & 0xFF) > 235);
    CHECK(((bot >> 16) & 0xFF) < 20);
    /* outside the rounded corner remains background */
    CHECK(px_at(&g, 8, 8) == 0xFF000000u);
    /* centre of bottom edge is inside */
    CHECK(px_at(&g, 32, 8 + 38) != 0xFF000000u);
}

/* The distance dui_draw uses, evaluated independently. */
static float ref_sdf(float px, float py, float x, float y, float w, float h, float r) {
    float hw = w * 0.5f, hh = h * 0.5f;
    float rr = fminf(r, fminf(hw, hh));
    float qx = fabsf(px - (x + hw)) - (hw - rr);
    float qy = fabsf(py - (y + hh)) - (hh - rr);
    float ox = fmaxf(qx, 0.0f), oy = fmaxf(qy, 0.0f);
    return sqrtf(ox * ox + oy * oy) + fminf(fmaxf(qx, qy), 0.0f) - rr;
}

static int ref_cov(float d) {
    float c = 0.5f - d;
    c = c < 0.0f ? 0.0f : (c > 1.0f ? 1.0f : c);
    return (int)(c * 256.0f + 0.5f);
}

/* The inner span is exact: every pixel in it is m inside, and the span is
 * what the primitives skip, so fill and outline match a per-pixel render. */
static void test_inner_span(void) {
    static const int32_t sizes[][2] = { {40, 40}, {33, 21}, {7, 30}, {50, 9}, {3, 3} };
    static const int32_t radii[] = { 0, 1, 4, 10, 30 };
    int bad = 0;
    for (unsigned si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        for (unsigned ri = 0; ri < sizeof(radii) / sizeof(radii[0]); ri++) {
            int32_t x = -3, y = 5, w = sizes[si][0], h = sizes[si][1], r = radii[ri];
            for (int32_t m = 0; m <= 12; m += 3) {
                for (int32_t py = y - 2; py < y + h + 2; py++) {
                    int32_t s0, s1;
                    dui_rrect_inner_span(py, x, y, w, h, r, m, &s0, &s1);
                    for (int32_t px = s0; px < s1; px++) {
                        float d = ref_sdf((float)px + 0.5f, (float)py + 0.5f,
                                (float)x, (float)y, (float)w, (float)h, (float)r);
                        if (d > -(float)m + 1e-4f) bad++;
                    }
                }
            }
        }
    }
    CHECK(bad == 0);

    enum { W = 72, H = 60 };
    static uint32_t buf[W * H];
    gfx_t g;
    gfx_init(&g, buf, W, H, W * 4);
    int fill_bad = 0, outline_bad = 0;
    for (unsigned si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        for (unsigned ri = 0; ri < sizeof(radii) / sizeof(radii[0]); ri++) {
            int32_t x = 4 + (int32_t)si, y = 3 + (int32_t)ri, w = sizes[si][0], h = sizes[si][1];
            int32_t r = radii[ri];
            memset(buf, 0, sizeof(buf));
            dui_draw_rrect_fill(&g, x, y, w, h, r, 0xFFFFFFFFu);
            for (int32_t py = 0; py < H; py++)
                for (int32_t px = 0; px < W; px++) {
                    int want = ref_cov(ref_sdf((float)px + 0.5f, (float)py + 0.5f,
                            (float)x, (float)y, (float)w, (float)h, (float)r));
                    if (px < x || py < y || px >= x + w || py >= y + h) want = 0;
                    int got = alpha_of(px_at(&g, px, py));
                    if (abs(got - (want > 255 ? 255 : want)) > 1) fill_bad++;
                }
            memset(buf, 0, sizeof(buf));
            dui_draw_rrect_outline(&g, x, y, w, h, r, 2, 0xFFFFFFFFu);
            for (int32_t py = 0; py < H; py++)
                for (int32_t px = 0; px < W; px++) {
                    float d = ref_sdf((float)px + 0.5f, (float)py + 0.5f,
                            (float)x, (float)y, (float)w, (float)h, (float)r);
                    int outer = ref_cov(d);
                    float ci = 0.5f + d + 2.0f;
                    ci = ci < 0.0f ? 0.0f : (ci > 1.0f ? 1.0f : ci);
                    int inner = (int)(ci * 256.0f + 0.5f);
                    int want = outer < inner ? outer : inner;
                    if (px < x || py < y || px >= x + w || py >= y + h) want = 0;
                    int got = alpha_of(px_at(&g, px, py));
                    if (abs(got - (want > 255 ? 255 : want)) > 1) outline_bad++;
                }
        }
    }
    CHECK(fill_bad == 0);
    CHECK(outline_bad == 0);
}

int main(void) {
    test_tokens();
    test_rrect();
    test_outline_circle();
    test_shadow_frost();
    test_inner_span();
    printf("test_theme: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed ? 1 : 0;
}
