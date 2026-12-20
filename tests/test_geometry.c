/* Host unit tests for desk_geometry.c (shape predicates, safe rect, damage). */
#include <stdio.h>
#include <string.h>
#include "desk/geometry.h"
#include "desk/display.h"

static int g_fail = 0;
static int g_pass = 0;

#define CHECK(cond) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

static desk_shape_t rect_shape(void) {
    desk_shape_t s;
    memset(&s, 0, sizeof(s));
    s.type = DESK_SHAPE_RECT;
    s.corner[0] = s.corner[1] = s.corner[2] = s.corner[3] = -1;
    s.safe_inset[0] = s.safe_inset[1] = s.safe_inset[2] = s.safe_inset[3] = -1;
    s.center_x = s.center_y = -1;
    return s;
}

static desk_shape_t round_shape(int32_t radius) {
    desk_shape_t s = rect_shape();
    s.type = DESK_SHAPE_ROUND;
    s.radius = radius;
    return s;
}

static desk_shape_t rounded_shape(int32_t radius) {
    desk_shape_t s = rect_shape();
    s.type = DESK_SHAPE_ROUNDED_RECT;
    s.radius = radius;
    return s;
}

static void test_rect_ops(void) {
    desk_rect_t a = { 0, 0, 100, 50 };
    desk_rect_t b = { 50, 25, 100, 50 };
    desk_rect_t out;
    desk_rect_t empty = { 10, 10, 0, 5 };
    desk_rect_t neg = { 10, 10, -3, 5 };

    CHECK(!desk_rect_is_empty(&a));
    CHECK(desk_rect_is_empty(&empty));
    CHECK(desk_rect_is_empty(&neg));
    CHECK(desk_rect_is_empty(NULL));

    CHECK(desk_rect_contains(&a, 0, 0));
    CHECK(desk_rect_contains(&a, 99, 49));
    CHECK(!desk_rect_contains(&a, 100, 49));
    CHECK(!desk_rect_contains(&a, 0, 50));
    CHECK(!desk_rect_contains(&a, -1, 0));

    CHECK(desk_rect_intersect(&a, &b, &out));
    CHECK(out.x == 50 && out.y == 25 && out.w == 50 && out.h == 25);

    {
        desk_rect_t c = { 200, 200, 10, 10 };
        CHECK(!desk_rect_intersect(&a, &c, &out));
        CHECK(out.w == 0 && out.h == 0);
    }
    CHECK(!desk_rect_intersect(&a, &empty, &out));

    desk_rect_union(&a, &b, &out);
    CHECK(out.x == 0 && out.y == 0 && out.w == 150 && out.h == 75);
    desk_rect_union(&a, &empty, &out);
    CHECK(out.x == 0 && out.y == 0 && out.w == 100 && out.h == 50);
}

static void test_rect_display(void) {
    desk_shape_t s = rect_shape();
    desk_rect_t safe, r;
    desk_rect_t din[3];
    desk_rect_t dout[4];
    int32_t n;

    CHECK(desk_shape_contains(&s, 256, 144, 0, 0));
    CHECK(desk_shape_contains(&s, 256, 144, 255, 143));
    CHECK(!desk_shape_contains(&s, 256, 144, 256, 0));
    CHECK(!desk_shape_contains(&s, 256, 144, -1, 0));

    desk_shape_safe_rect(&s, 256, 144, &safe);
    CHECK(safe.x == 0 && safe.y == 0 && safe.w == 256 && safe.h == 144);

    r.x = 10; r.y = 10; r.w = 20; r.h = 20;
    CHECK(desk_shape_rect_fully_inside(&s, 256, 144, &r));
    CHECK(desk_shape_rect_intersects(&s, 256, 144, &r));

    din[0].x = -10; din[0].y = -10; din[0].w = 30; din[0].h = 30;
    din[1].x = 250; din[1].y = 140; din[1].w = 30; din[1].h = 30;
    din[2].x = 300; din[2].y = 300; din[2].w = 10; din[2].h = 10;
    n = desk_shape_damage_clip(&s, 256, 144, din, 3, dout, 4);
    CHECK(n == 2);
    CHECK(dout[0].x == 0 && dout[0].y == 0 && dout[0].w == 20 && dout[0].h == 20);
    CHECK(dout[1].x == 250 && dout[1].y == 140 && dout[1].w == 6 && dout[1].h == 4);
}

static void test_round_240(void) {
    desk_shape_t s = round_shape(120);
    desk_rect_t safe, r, din[2], dout[4];
    int32_t n;

    /* centre */
    CHECK(desk_shape_contains(&s, 240, 240, 120, 120));
    /* corners are cut */
    CHECK(!desk_shape_contains(&s, 240, 240, 0, 0));
    CHECK(!desk_shape_contains(&s, 240, 240, 239, 0));
    CHECK(!desk_shape_contains(&s, 240, 240, 239, 239));
    CHECK(!desk_shape_contains(&s, 240, 240, 0, 239));
    /* cardinal extremes: pixel centre at (0.5, 120.5) is inside (119.5 < 120) */
    CHECK(desk_shape_contains(&s, 240, 240, 0, 120));
    CHECK(desk_shape_contains(&s, 240, 240, 239, 120));
    CHECK(desk_shape_contains(&s, 240, 240, 120, 0));
    CHECK(desk_shape_contains(&s, 240, 240, 120, 239));
    /* diagonal boundary: (35,35) in, (34,34) out */
    CHECK(desk_shape_contains(&s, 240, 240, 35, 35));
    CHECK(!desk_shape_contains(&s, 240, 240, 34, 34));
    /* out of display */
    CHECK(!desk_shape_contains(&s, 240, 240, -1, 120));
    CHECK(!desk_shape_contains(&s, 240, 240, 120, 240));

    /* safe rect: largest inscribed centred square, side = floor(120*sqrt(2)) = 169 */
    desk_shape_safe_rect(&s, 240, 240, &safe);
    CHECK(safe.x == 36 && safe.y == 36 && safe.w == 169 && safe.h == 169);
    /* every corner pixel of the safe rect is inside the circle */
    CHECK(desk_shape_contains(&s, 240, 240, safe.x, safe.y));
    CHECK(desk_shape_contains(&s, 240, 240, safe.x + safe.w - 1, safe.y));
    CHECK(desk_shape_contains(&s, 240, 240, safe.x + safe.w - 1, safe.y + safe.h - 1));
    CHECK(desk_shape_contains(&s, 240, 240, safe.x, safe.y + safe.h - 1));
    CHECK(desk_shape_rect_fully_inside(&s, 240, 240, &safe));

    /* fully inside fast path */
    r.x = 36; r.y = 36; r.w = 169; r.h = 169;
    CHECK(desk_shape_rect_fully_inside(&s, 240, 240, &r));
    r.x = 0; r.y = 0; r.w = 240; r.h = 240;
    CHECK(!desk_shape_rect_fully_inside(&s, 240, 240, &r));
    r.x = 35; r.y = 35; r.w = 1; r.h = 1;
    CHECK(desk_shape_rect_fully_inside(&s, 240, 240, &r));
    r.x = 34; r.y = 34; r.w = 1; r.h = 1;
    CHECK(!desk_shape_rect_fully_inside(&s, 240, 240, &r));

    /* intersects: corner-only rects are dropped, near-centre rects kept */
    r.x = 0; r.y = 0; r.w = 10; r.h = 10;
    CHECK(!desk_shape_rect_intersects(&s, 240, 240, &r));
    r.x = 30; r.y = 30; r.w = 20; r.h = 20;
    CHECK(desk_shape_rect_intersects(&s, 240, 240, &r));
    r.x = -50; r.y = -50; r.w = 40; r.h = 40;
    CHECK(!desk_shape_rect_intersects(&s, 240, 240, &r));

    /* damage clip: full display + a corner cut-out rect */
    din[0].x = 0; din[0].y = 0; din[0].w = 240; din[0].h = 240;
    din[1].x = 0; din[1].y = 0; din[1].w = 10; din[1].h = 10;
    n = desk_shape_damage_clip(&s, 240, 240, din, 2, dout, 4);
    CHECK(n == 1);
    CHECK(dout[0].w == 240 && dout[0].h == 240);

    /* overflow merging: 3 valid rects, max_out = 2 */
    {
        desk_rect_t three[3] = { {0, 100, 20, 20}, {200, 100, 20, 20}, {100, 0, 20, 20} };
        n = desk_shape_damage_clip(&s, 240, 240, three, 3, dout, 2);
        CHECK(n == 2);
        CHECK(dout[0].x == 0 && dout[0].w == 20);
        /* last slot is the union of rects 2 and 3 */
        CHECK(dout[1].x == 100 && dout[1].y == 0 && dout[1].w == 120 && dout[1].h == 120);
    }
}

static void test_round_480_and_display_wrapper(void) {
    desk_shape_t s = round_shape(240);
    desk_rect_t safe;
    desk_display_t d;
    memset(&d, 0, sizeof(d));
    d.width = 480;
    d.height = 480;
    d.shape = s;

    desk_shape_safe_rect(&s, 480, 480, &safe);
    /* floor(240 * sqrt(2)) = 339 */
    CHECK(safe.w == 339 && safe.h == 339);
    CHECK(safe.x == 71 && safe.y == 71);
    CHECK(desk_display_contains(&d, 240, 240));
    CHECK(!desk_display_contains(&d, 0, 0));
    desk_display_safe_rect(&d, &safe);
    CHECK(safe.w == 339);
}

static void test_round_explicit_inset(void) {
    desk_shape_t s = round_shape(120);
    desk_rect_t safe;
    s.safe_inset[0] = s.safe_inset[1] = s.safe_inset[2] = s.safe_inset[3] = 30;
    desk_shape_safe_rect(&s, 240, 240, &safe);
    CHECK(safe.x == 30 && safe.y == 30 && safe.w == 180 && safe.h == 180);
}

static void test_rounded_rect(void) {
    desk_shape_t s = rounded_shape(12);
    desk_rect_t safe, r;

    CHECK(desk_shape_contains(&s, 100, 60, 50, 30));
    CHECK(!desk_shape_contains(&s, 100, 60, 0, 0));
    CHECK(!desk_shape_contains(&s, 100, 60, 99, 0));
    CHECK(!desk_shape_contains(&s, 100, 60, 99, 59));
    CHECK(!desk_shape_contains(&s, 100, 60, 0, 59));
    CHECK(desk_shape_contains(&s, 100, 60, 11, 0));  /* top edge outside corner square */
    CHECK(desk_shape_contains(&s, 100, 60, 0, 12));  /* left edge outside corner square */
    CHECK(desk_shape_contains(&s, 100, 60, 1, 1) == false);
    CHECK(desk_shape_contains(&s, 100, 60, 9, 9)); /* ~(9.5,9.5) vs centre (12,12): 2*6.25=12.5 <=144 */

    desk_shape_safe_rect(&s, 100, 60, &safe);
    CHECK(safe.x == 12 && safe.y == 12 && safe.w == 76 && safe.h == 36);
    CHECK(desk_shape_rect_fully_inside(&s, 100, 60, &safe));
    r.x = 0; r.y = 0; r.w = 100; r.h = 60;
    CHECK(!desk_shape_rect_fully_inside(&s, 100, 60, &r));

    /* per-corner radii: only top-left rounded with 20 */
    {
        desk_shape_t p = rounded_shape(0);
        p.corner[0] = 20;
        CHECK(!desk_shape_contains(&p, 100, 60, 0, 0));
        CHECK(desk_shape_contains(&p, 100, 60, 99, 0));   /* top-right square */
        CHECK(desk_shape_contains(&p, 100, 60, 0, 59));   /* bottom-left square */
        CHECK(desk_shape_contains(&p, 100, 60, 99, 59));  /* bottom-right square */
        desk_shape_safe_rect(&p, 100, 60, &safe);
        CHECK(safe.x == 20 && safe.y == 20 && safe.w == 80 && safe.h == 40);
    }

    /* intersects: rect fully inside a corner square and outside the disc is rejected */
    r.x = 0; r.y = 0; r.w = 2; r.h = 2;
    CHECK(!desk_shape_rect_intersects(&s, 100, 60, &r));
    r.x = 0; r.y = 0; r.w = 20; r.h = 20;
    CHECK(desk_shape_rect_intersects(&s, 100, 60, &r));
}

static void test_degenerate(void) {
    desk_shape_t s = round_shape(0);
    desk_rect_t safe;
    CHECK(!desk_shape_contains(&s, 0, 0, 0, 0));
    CHECK(!desk_shape_contains(NULL, 100, 100, 0, 0));
    desk_shape_safe_rect(&s, 0, 0, &safe);
    CHECK(safe.w == 0 && safe.h == 0);
    desk_shape_safe_rect(&s, 100, 100, &safe);
    /* radius auto = min(w,h)/2 = 50, side = floor(50*sqrt(2)) = 70 */
    CHECK(safe.w == 70 && safe.h == 70 && safe.x == 15 && safe.y == 15);
}

static void test_full_pipeline_shape_clip(void) {
    /* Display 630x1368 (punched from context, not round): rect passthrough */
    desk_shape_t s = rect_shape();
    desk_rect_t in[2] = { {600, 1300, 50, 100}, {-5, 0, 20, 20} };
    desk_rect_t out[2];
    int32_t n = desk_shape_damage_clip(&s, 630, 1368, in, 2, out, 2);
    CHECK(n == 2);
    CHECK(out[0].x == 600 && out[0].y == 1300 && out[0].w == 30 && out[0].h == 68);
    CHECK(out[1].x == 0 && out[1].y == 0 && out[1].w == 15 && out[1].h == 20);
}

int main(void) {
    test_rect_ops();
    test_rect_display();
    test_round_240();
    test_round_480_and_display_wrapper();
    test_round_explicit_inset();
    test_rounded_rect();
    test_degenerate();
    test_full_pipeline_shape_clip();
    printf("test_geometry: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
