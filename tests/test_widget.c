/* Host unit tests for desk_widget (unified desktop widget floating mini-bar). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "desk_widget.h"

static int g_fail = 0;
static int g_pass = 0;

#define CHECK(cond) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

static void test_layout_above_centered(void) {
    desk_rect_t win = { 400, 300, 220, 220 };
    desk_rect_t wa  = { 0, 28, 1920, 1052 };
    desk_widget_layout_t lo;
    desk_widget_compute_layout(&win, &wa, &lo);

    CHECK(!lo.flipped);
    CHECK(lo.bar.h == DESK_WIDGET_BAR_H);
    CHECK(lo.bar.w >= DESK_WIDGET_BAR_MIN_W && lo.bar.w <= DESK_WIDGET_BAR_MAX_W);
    /* Top-centered horizontally relative to widget */
    int32_t win_cx = win.x + win.w / 2;
    int32_t bar_cx = lo.bar.x + lo.bar.w / 2;
    CHECK(abs(win_cx - bar_cx) <= 1);
    /* Sits cleanly above the widget with configured gap */
    CHECK(lo.bar.y + lo.bar.h + DESK_WIDGET_BAR_GAP == win.y);
    /* Right-side circular close button sits inside the bar, right of grab handle */
    CHECK(lo.close_r == DESK_WIDGET_CLOSE_R);
    CHECK(lo.close_hit_r >= lo.close_r);
    CHECK(lo.close_cx > lo.bar.x + lo.bar.w / 2);
    CHECK(lo.close_cx + lo.close_r < lo.bar.x + lo.bar.w);
    CHECK(lo.close_cy == lo.bar.y + lo.bar.h / 2);
    /* Hover bridge connects bar to widget top */
    CHECK(lo.bridge.y == lo.bar.y);
    CHECK(lo.bridge.y + lo.bridge.h >= win.y);
    /* Damage encloses bar + shadow */
    CHECK(lo.damage.x < lo.bar.x);
    CHECK(lo.damage.y < lo.bar.y);
    CHECK(lo.damage.x + lo.damage.w > lo.bar.x + lo.bar.w);
    CHECK(lo.damage.y + lo.damage.h > lo.bar.y + lo.bar.h);
}

static void test_layout_top_edge_flip(void) {
    desk_rect_t wa  = { 0, 28, 1920, 1052 };
    desk_widget_layout_t lo_short, lo_tall;

    /* Short widget flush with top menu bar: bar flips below so content stays clear */
    desk_rect_t short_win = { 500, 30, 180, 64 };
    desk_widget_compute_layout(&short_win, &wa, &lo_short);
    CHECK(lo_short.flipped);
    CHECK(lo_short.bar.y == short_win.y + short_win.h + DESK_WIDGET_BAR_GAP);
    CHECK(lo_short.bridge.y <= short_win.y + short_win.h);
    CHECK(lo_short.bridge.y + lo_short.bridge.h >= lo_short.bar.y + lo_short.bar.h);

    /* Tall widget flush with top menu bar: bar tucks cleanly inside top edge */
    desk_rect_t tall_win = { 500, 30, 180, 180 };
    desk_widget_compute_layout(&tall_win, &wa, &lo_tall);
    CHECK(lo_tall.flipped);
    CHECK(lo_tall.bar.y >= wa.y + 4);
    CHECK(lo_tall.bar.y >= tall_win.y);
}

static void test_layout_small_and_large_widgets(void) {
    desk_rect_t wa = { 0, 28, 1920, 1052 };
    desk_widget_layout_t lo_tiny, lo_med, lo_large, lo_left, lo_right;

    desk_rect_t tiny_w = { 300, 200, 60, 60 };
    desk_widget_compute_layout(&tiny_w, &wa, &lo_tiny);
    CHECK(lo_tiny.bar.w == 72);

    desk_rect_t med_w = { 300, 200, 120, 120 };
    desk_widget_compute_layout(&med_w, &wa, &lo_med);
    CHECK(lo_med.bar.w == DESK_WIDGET_BAR_MIN_W);

    desk_rect_t large_w = { 300, 200, 600, 400 };
    desk_widget_compute_layout(&large_w, &wa, &lo_large);
    CHECK(lo_large.bar.w == DESK_WIDGET_BAR_MAX_W);

    /* Horizontal clamping at left/right edges */
    desk_rect_t left_w = { -20, 200, 80, 80 };
    desk_widget_compute_layout(&left_w, &wa, &lo_left);
    CHECK(lo_left.bar.x >= wa.x + 4);

    desk_rect_t right_w = { 1880, 200, 80, 80 };
    desk_widget_compute_layout(&right_w, &wa, &lo_right);
    CHECK(lo_right.bar.x + lo_right.bar.w <= wa.x + wa.w - 4);
}

static void test_hit_bar(void) {
    desk_rect_t win = { 400, 300, 240, 200 };
    desk_rect_t wa  = { 0, 28, 1920, 1052 };
    desk_widget_layout_t lo;
    desk_widget_compute_layout(&win, &wa, &lo);

    /* Exact close button center -> CLOSE */
    CHECK(desk_widget_hit_bar(&lo, lo.close_cx, lo.close_cy) == DESK_WIDGET_HIT_CLOSE);
    /* Inside close hit radius -> CLOSE */
    CHECK(desk_widget_hit_bar(&lo, lo.close_cx + lo.close_r - 1, lo.close_cy) == DESK_WIDGET_HIT_CLOSE);
    /* Center of slim pill (drag handle area) -> DRAG */
    CHECK(desk_widget_hit_bar(&lo, lo.bar.x + lo.bar.w / 2, lo.bar.y + lo.bar.h / 2) == DESK_WIDGET_HIT_DRAG);
    /* Left rounded endcap -> DRAG */
    CHECK(desk_widget_hit_bar(&lo, lo.bar.x + lo.bar.h / 2, lo.bar.y + lo.bar.h / 2) == DESK_WIDGET_HIT_DRAG);
    /* Far corner outside rounded pill -> NOT drag */
    CHECK(desk_widget_hit_bar(&lo, lo.bar.x, lo.bar.y) != DESK_WIDGET_HIT_DRAG);
    /* Gap between bar and widget -> BRIDGE */
    CHECK(desk_widget_hit_bar(&lo, lo.bar.x + lo.bar.w / 2, win.y - 2) == DESK_WIDGET_HIT_BRIDGE);
    /* Far away -> NONE */
    CHECK(desk_widget_hit_bar(&lo, 10, 10) == DESK_WIDGET_HIT_NONE);
}

static void test_draw_bar_and_clipping(void) {
    const int32_t W = 320;
    const int32_t H = 160;
    uint32_t* buf = (uint32_t*)calloc((size_t)(W * H), sizeof(uint32_t));
    CHECK(buf != NULL);
    if (!buf) return;

    const uint32_t BG = 0xFF1A2233u;
    for (int32_t i = 0; i < W * H; i++) buf[i] = BG;

    gfx_t fb = { buf, (uint32_t)W, (uint32_t)H, (uint32_t)W };
    desk_rect_t win = { 60, 70, 200, 80 };
    desk_rect_t wa  = { 0, 0, W, H };
    desk_widget_layout_t lo;
    desk_widget_compute_layout(&win, &wa, &lo);

    desk_widget_style_t st;
    desk_widget_style_from_theme(0xFFFF5F57u, 0x000000u, true, true, &st);

    /* Draw with clip strictly equal to lo.damage */
    desk_widget_draw_bar(&fb,
            lo.damage.x, lo.damage.y,
            lo.damage.x + lo.damage.w, lo.damage.y + lo.damage.h,
            &lo, &st, true, false, true);

    /* Verify pixels changed at pill center and close button center */
    uint32_t pill_px = buf[(lo.bar.y + lo.bar.h / 2) * W + (lo.bar.x + lo.bar.w / 2)];
    uint32_t close_px = buf[lo.close_cy * W + lo.close_cx];
    CHECK(pill_px != BG);
    CHECK(close_px != BG);
    /* Close button center (with hover red + light X) must differ from pill background */
    CHECK(close_px != pill_px);

    /* Verify ZERO pixel leaks outside lo.damage (guarantees zero ghosting!) */
    int leaks = 0;
    for (int32_t y = 0; y < H; y++) {
        for (int32_t x = 0; x < W; x++) {
            bool inside = (x >= lo.damage.x && x < lo.damage.x + lo.damage.w &&
                           y >= lo.damage.y && y < lo.damage.y + lo.damage.h);
            if (!inside && buf[y * W + x] != BG)
                leaks++;
        }
    }
    CHECK(leaks == 0);

    free(buf);
}

int main(void) {
    test_layout_above_centered();
    test_layout_top_edge_flip();
    test_layout_small_and_large_widgets();
    test_hit_bar();
    test_draw_bar_and_clipping();
    printf("test_widget: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
