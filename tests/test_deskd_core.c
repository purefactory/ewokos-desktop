/* Host unit tests for deskd core logic:
 *   - Strict permission & role isolation (desk_policy.c)
 *   - Safe SPSC event ring with overflow queue & motion coalescing (desk_ring.c)
 *   - Display scale, coordinate rotation, WM policy & work area (desk_policy.c)
 *   - Phased multi-touch gesture recognizer (desk_policy.c)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "desk_ring.h"
#include "desk_policy.h"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond) do { \
    if (cond) { g_pass++; } \
    else { \
        g_fail++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static void test_permissions(void) {
    /* Unprivileged connections only get WANT_TOUCH, never SHELL/CAPTURE/INJECT/IME */
    uint32_t req = DESK_CONN_FLAG_WANT_TOUCH | DESK_CONN_FLAG_SHELL |
                   DESK_CONN_FLAG_CAPTURE | DESK_CONN_FLAG_INPUT_INJECT |
                   DESK_CONN_FLAG_IME;
    uint32_t unpriv = desk_perm_grant_hello_flags(false, req);
    CHECK(unpriv == DESK_CONN_FLAG_WANT_TOUCH);
    CHECK(!desk_perm_is_shell(true, unpriv));
    CHECK(!desk_perm_can_capture(true, unpriv));
    CHECK(!desk_perm_can_inject(true, unpriv));
    CHECK(!desk_perm_can_ime(true, unpriv));

    /* Privileged connections only get the specific roles they request */
    uint32_t shell_only = desk_perm_grant_hello_flags(true, DESK_CONN_FLAG_SHELL);
    CHECK(desk_perm_is_shell(true, shell_only));
    CHECK(!desk_perm_can_capture(true, shell_only));
    CHECK(!desk_perm_can_inject(true, shell_only));
    CHECK(!desk_perm_is_shell(false, shell_only)); /* before HELLO */

    uint32_t cap_only = desk_perm_grant_hello_flags(true, DESK_CONN_FLAG_CAPTURE);
    CHECK(!desk_perm_is_shell(true, cap_only));
    CHECK(desk_perm_can_capture(true, cap_only));
    CHECK(!desk_perm_can_inject(true, cap_only));

    /* Window creation: PANEL/DESKTOP/NOTIFICATION require SHELL */
    CHECK(!desk_perm_can_create_win(true, unpriv, DESK_WIN_TYPE_PANEL));
    CHECK(!desk_perm_can_create_win(true, unpriv, DESK_WIN_TYPE_DESKTOP));
    CHECK(!desk_perm_can_create_win(true, unpriv, DESK_WIN_TYPE_NOTIFICATION));
    CHECK(desk_perm_can_create_win(true, unpriv, DESK_WIN_TYPE_NORMAL));
    CHECK(desk_perm_can_create_win(true, unpriv, DESK_WIN_TYPE_DIALOG));
    CHECK(desk_perm_can_create_win(true, unpriv, DESK_WIN_TYPE_POPUP));
    CHECK(desk_perm_can_create_win(true, unpriv, DESK_WIN_TYPE_WIDGET));

    CHECK(desk_perm_can_create_win(true, shell_only, DESK_WIN_TYPE_PANEL));
    CHECK(desk_perm_can_create_win(true, shell_only, DESK_WIN_TYPE_DESKTOP));
    CHECK(desk_perm_can_create_win(true, shell_only, DESK_WIN_TYPE_NOTIFICATION));

    /* Client identity trust check: root (0) is trusted; sys (-1 / 1) only trusts
     * verified system daemons (/drivers/, /sbin/, /bin/nsh --shell),
     * NEVER legacy --daemon/--app-daemon, --zygote, or isolated user apps. */
    CHECK(desk_perm_is_trusted_client(0, "/apps/anything"));
    CHECK(desk_perm_is_trusted_client(-1, "/bin/nsh --shell"));
    CHECK(desk_perm_is_trusted_client(-1, "\"/bin/nsh\" \"--shell\""));
    CHECK(desk_perm_is_trusted_client(-1, "/drivers/xdeskd /dev/x"));
    CHECK(!desk_perm_is_trusted_client(-1, "/bin/nsh --daemon /apps/desktop"));
    CHECK(!desk_perm_is_trusted_client(-1, "/bin/nsh --zygote"));
    CHECK(!desk_perm_is_trusted_client(-1, "/bin/nsh --no-zygote /apps/hello"));
    CHECK(desk_perm_is_trusted_client(0, "/bin/nsh --zygote"));
    CHECK(!desk_perm_is_trusted_client(-1, "/apps/xterm/xterm"));
    CHECK(desk_perm_is_trusted_client(1, "/bin/nsh --shell"));
    CHECK(desk_perm_is_trusted_client(1, "\"/bin/nsh\" \"--shell\""));
    CHECK(!desk_perm_is_trusted_client(1, "/bin/nsh --daemon /apps/desktop"));
    CHECK(desk_perm_is_trusted_client(1, "/drivers/xdeskd /dev/x"));
    CHECK(desk_perm_is_trusted_client(1, "/sbin/init"));
    CHECK(!desk_perm_is_trusted_client(1, "/bin/nsh --app-daemon"));
    CHECK(!desk_perm_is_trusted_client(1, "\"/bin/nsh\" \"--app-daemon\""));
    CHECK(!desk_perm_is_trusted_client(1, "/bin/nsh --zygote"));
    CHECK(!desk_perm_is_trusted_client(1, "\"/bin/nsh\" \"--zygote\""));
    CHECK(!desk_perm_is_trusted_client(1, "/bin/nsh --standalone /apps/hello"));
    CHECK(!desk_perm_is_trusted_client(1, "/bin/nsh --no-zygote --shell"));
    CHECK(!desk_perm_is_trusted_client(1, "/bin/nsh /apps/hello"));
    CHECK(!desk_perm_is_trusted_client(1, "/apps/xterm/xterm"));
    CHECK(!desk_perm_is_trusted_client(1, "\"/apps/xterm/xterm\""));
    CHECK(!desk_perm_is_trusted_client(1, NULL));
    CHECK(!desk_perm_is_trusted_client(1000, "/bin/nsh --shell"));
    CHECK(!desk_perm_is_trusted_client(1000, "/bin/nsh --zygote"));

    /* Zygote COW shell verification: only the exact registered (pid, uuid)
     * under /bin/nsh --zygote is trusted; isolated per-app siblings fail. */
    CHECK(desk_perm_is_trusted_zygote_shell(-1, "/bin/nsh --zygote", 97, 42u, 97, 42u));
    CHECK(desk_perm_is_trusted_zygote_shell(-1, "\"/bin/nsh\" \"--zygote\"", 97, 42u, 97, 42u));
    CHECK(!desk_perm_is_trusted_zygote_shell(-1, "/bin/nsh --zygote", 96, 41u, 97, 42u));
    CHECK(!desk_perm_is_trusted_zygote_shell(-1, "/bin/nsh --zygote", 97, 99u, 97, 42u));
    CHECK(!desk_perm_is_trusted_zygote_shell(1000, "/bin/nsh --zygote", 97, 42u, 97, 42u));
    CHECK(!desk_perm_is_trusted_zygote_shell(-1, "/apps/fake --zygote", 97, 42u, 97, 42u));
}

static void init_test_ring(unsigned char* mem, uint32_t slots) {
    memset(mem, 0, DESK_EVT_RING_BYTES(slots));
    desk_evt_ring_hdr_t* h = (desk_evt_ring_hdr_t*)mem;
    h->magic = DESK_EVT_RING_MAGIC;
    h->version = DESK_VERSION;
    h->slot_count = slots;
    h->slot_size = DESK_EVENT_MAX_SIZE;
}

static void test_ring_coalesce_and_no_tail_clobber(void) {
    enum { SLOTS = 64 };
    unsigned char mem[DESK_EVT_RING_BYTES(SLOTS)];
    init_test_ring(mem, SLOTS);
    desk_evt_ring_hdr_t* hdr = (desk_evt_ring_hdr_t*)mem;

    desk_ring_writer_t w;
    desk_ring_writer_init(&w, hdr);

    /* Fill the entire SHM ring (SLOTS - 1 = 63 events) with key presses */
    for (int i = 0; i < 63; i++) {
        desk_evt_key_t k;
        memset(&k, 0, sizeof(k));
        k.win_id = 1;
        k.keycode = (uint32_t)(DESK_KEY_A + (i % 20));
        CHECK(desk_ring_writer_push(&w, DESK_EVT_KEY_PRESS, &k, sizeof(k), 0));
    }
    CHECK(hdr->tail == 0u);
    CHECK(desk_evt_ring_pending(hdr) == 63u);

    /* Flood 500 pointer motion events while client hasn't drained yet */
    for (int i = 0; i < 500; i++) {
        desk_evt_pointer_motion_t m;
        memset(&m, 0, sizeof(m));
        m.win_id = 1;
        m.x = 100 + i;
        m.y = 200 + i;
        m.dx = 1;
        m.dy = 2;
        desk_ring_writer_push(&w, DESK_EVT_POINTER_MOTION, &m, sizeof(m), DESK_EVT_FLAG_PHYSICAL);
    }
    /* Producer must NEVER clobber consumer-owned tail */
    CHECK(hdr->tail == 0u);
    /* All 500 motion events coalesced into ONE overflow slot! */
    CHECK(desk_ring_writer_overflow_count(&w) == 1u);
    CHECK(w.coalesced == 499u);

    /* Now push a critical pointer button-up event right after the flood */
    desk_evt_pointer_button_t b;
    memset(&b, 0, sizeof(b));
    b.win_id = 1;
    b.button = DESK_BTN_LEFT;
    b.buttons = 0;
    desk_ring_writer_push(&w, DESK_EVT_POINTER_BUTTON, &b, sizeof(b), DESK_EVT_FLAG_PHYSICAL);
    CHECK(desk_ring_writer_overflow_count(&w) == 2u);
    CHECK(hdr->tail == 0u);

    /* Consumer drains all 63 key presses, then flushes overflow */
    desk_event_t ev;
    for (int i = 0; i < 63; i++) {
        CHECK(desk_evt_ring_pop(hdr, &ev));
        CHECK(ev.hdr.type == DESK_EVT_KEY_PRESS);
    }
    CHECK(desk_ring_writer_flush(&w) == 2u);
    CHECK(desk_evt_ring_pop(hdr, &ev));
    CHECK(ev.hdr.type == DESK_EVT_POINTER_MOTION);
    CHECK(ev.u.pointer_motion.x == 599);
    CHECK(ev.u.pointer_motion.dx == 500);
    CHECK(ev.u.pointer_motion.dy == 1000);

    CHECK(desk_evt_ring_pop(hdr, &ev));
    CHECK(ev.hdr.type == DESK_EVT_POINTER_BUTTON);
    CHECK(ev.u.pointer_button.button == DESK_BTN_LEFT);
    CHECK(ev.u.pointer_button.buttons == 0u);
    CHECK(!desk_evt_ring_pop(hdr, &ev));

    /* Adjacent POINTER_AXIS events on the same (win_id, axis, modifiers) coalesce by summing value */
    for (int i = 0; i < 63; i++) {
        desk_evt_key_t k;
        memset(&k, 0, sizeof(k));
        k.win_id = 1;
        k.keycode = DESK_KEY_A;
        CHECK(desk_ring_writer_push(&w, DESK_EVT_KEY_PRESS, &k, sizeof(k), 0));
    }
    for (int i = 0; i < 5; i++) {
        desk_evt_pointer_axis_t ax;
        memset(&ax, 0, sizeof(ax));
        ax.win_id = 1;
        ax.axis = DESK_AXIS_VERTICAL;
        ax.value = DESK_AXIS_UNIT;
        ax.x = 50 + i;
        ax.y = 80 + i;
        desk_ring_writer_push(&w, DESK_EVT_POINTER_AXIS, &ax, sizeof(ax), DESK_EVT_FLAG_PHYSICAL);
    }
    CHECK(desk_ring_writer_overflow_count(&w) == 1u);
    for (int i = 0; i < 63; i++) {
        CHECK(desk_evt_ring_pop(hdr, &ev));
    }
    CHECK(desk_ring_writer_flush(&w) == 1u);
    CHECK(desk_evt_ring_pop(hdr, &ev));
    CHECK(ev.hdr.type == DESK_EVT_POINTER_AXIS);
    CHECK(ev.u.pointer_axis.value == 5 * DESK_AXIS_UNIT);
    CHECK(ev.u.pointer_axis.x == 54);
    CHECK(ev.u.pointer_axis.y == 84);
    CHECK(!desk_evt_ring_pop(hdr, &ev));
}

static void test_ring_evicts_motion_before_critical(void) {
    enum { SLOTS = 64 };
    unsigned char mem[DESK_EVT_RING_BYTES(SLOTS)];
    init_test_ring(mem, SLOTS);
    desk_evt_ring_hdr_t* hdr = (desk_evt_ring_hdr_t*)mem;
    desk_ring_writer_t w;
    desk_ring_writer_init(&w, hdr);

    /* Saturate ring */
    desk_evt_win_simple_t ws = { 1, 0 };
    for (int i = 0; i < 63; i++)
        desk_ring_writer_push(&w, DESK_EVT_WIN_FOCUS_IN, &ws, sizeof(ws), 0);

    /* Fill overflow with alternating non-coalescing motion (different win_ids) & key events */
    for (uint32_t i = 0; i < DESK_RING_OVERFLOW_CAP; i++) {
        desk_evt_pointer_motion_t m;
        memset(&m, 0, sizeof(m));
        m.win_id = (int32_t)(10 + i);
        desk_ring_writer_push(&w, DESK_EVT_POINTER_MOTION, &m, sizeof(m), 0);
    }
    CHECK(desk_ring_writer_overflow_count(&w) == DESK_RING_OVERFLOW_CAP);

    /* Critical key-release must evict a motion event and survive! */
    desk_evt_key_t kr;
    memset(&kr, 0, sizeof(kr));
    kr.win_id = 7;
    kr.keycode = DESK_KEY_SPACE;
    desk_ring_writer_push(&w, DESK_EVT_KEY_RELEASE, &kr, sizeof(kr), 0);
    CHECK(w.dropped_motion == 1u);
    CHECK(w.dropped_other == 0u);
    CHECK(!w.need_resync);
    CHECK(hdr->tail == 0u);
}

static void test_scale_rotation_and_wm_policy(void) {
    /* Phone high-DPI 1260x2736 -> 3.0x = 420x912 pt */
    CHECK(desk_default_scale_for_mode(1260, 2736) == 3000u);
    CHECK(desk_default_scale_for_mode(2736, 1260) == 3000u);
    /* Desktop 2752x2064 -> 2.0x = 1376x1032 pt */
    CHECK(desk_default_scale_for_mode(2752, 2064) == 2000u);
    CHECK(desk_default_scale_for_mode(1920, 1080) == 1500u);
    CHECK(desk_default_scale_for_mode(1280, 720) == 1000u);

    /* Rotation mapping */
    int32_t lx = 0, ly = 0;
    desk_rotate_point_phys_to_logical(DESK_ROTATE_0, 100, 200, 10, 20, &lx, &ly);
    CHECK(lx == 10 && ly == 20);
    desk_rotate_point_phys_to_logical(DESK_ROTATE_90, 100, 200, 10, 20, &lx, &ly);
    CHECK(lx == 20 && ly == 89);
    desk_rotate_point_phys_to_logical(DESK_ROTATE_180, 100, 200, 10, 20, &lx, &ly);
    CHECK(lx == 89 && ly == 179);
    desk_rotate_point_phys_to_logical(DESK_ROTATE_270, 100, 200, 10, 20, &lx, &ly);
    CHECK(lx == 179 && ly == 10);

    /* Logical -> physical dirty-rect rotation (matching sync_cpu_fb_to_disp) */
    desk_rect_t pr = { 0, 0, 0, 0 };
    desk_rect_t lr0 = { 10, 20, 30, 40 };
    CHECK(desk_rotate_rect_logical_to_phys(DESK_ROTATE_0, 2752, 2064, &lr0, &pr));
    CHECK(pr.x == 10 && pr.y == 20 && pr.w == 30 && pr.h == 40);

    /* 90 deg: physical 2752x2064 -> logical 2064x2752; logical (0, 68, 2064, 2640)
     * maps to physical x=[2752-2708, 2752-68)=[44, 2684) w=2640, y=[0, 2064) h=2064. */
    desk_rect_t lr90 = { 0, 68, 2064, 2640 };
    CHECK(desk_rotate_rect_logical_to_phys(DESK_ROTATE_90, 2752, 2064, &lr90, &pr));
    CHECK(pr.x == 44 && pr.y == 0 && pr.w == 2640 && pr.h == 2064);

    /* 180 deg: physical 100x200; logical (10, 20, 30, 40) -> [60, 90) x [140, 180) */
    CHECK(desk_rotate_rect_logical_to_phys(DESK_ROTATE_180, 100, 200, &lr0, &pr));
    CHECK(pr.x == 60 && pr.y == 140 && pr.w == 30 && pr.h == 40);

    /* 270 deg: physical 2752x2064 -> logical 2064x2752; logical (0, 68, 2064, 2640)
     * maps to physical x=[68, 2708) w=2640, y=[0, 2064) h=2064. */
    CHECK(desk_rotate_rect_logical_to_phys(DESK_ROTATE_270, 2752, 2064, &lr90, &pr));
    CHECK(pr.x == 68 && pr.y == 0 && pr.w == 2640 && pr.h == 2064);

    /* Empty / out-of-bounds rect returns false */
    desk_rect_t lr_oob = { 3000, 3000, 50, 50 };
    CHECK(!desk_rotate_rect_logical_to_phys(DESK_ROTATE_90, 2752, 2064, &lr_oob, &pr));

    /* WM Policy: MOBILE strips chrome & suppresses implicit desktop menubar */
    desk_wm_policy_t pol;
    desk_wm_policy_default(&pol);
    uint32_t req = DESK_WIN_FLAG_DECORATED | DESK_WIN_FLAG_RESIZABLE | DESK_WIN_FLAG_TAKE_FOCUS;
    uint32_t df = desk_policy_effective_flags(&pol, DESK_WIN_TYPE_NORMAL, req);
    CHECK((df & DESK_WIN_FLAG_DECORATED) != 0u);

    pol.mode = DESK_WM_POLICY_MOBILE;
    uint32_t mf = desk_policy_effective_flags(&pol, DESK_WIN_TYPE_NORMAL, req);
    CHECK((mf & DESK_WIN_FLAG_DECORATED) == 0u);
    CHECK((mf & DESK_WIN_FLAG_RESIZABLE) == 0u);
    CHECK((mf & DESK_WIN_FLAG_TAKE_FOCUS) != 0u);

    /* Work area with explicit top/bottom struts on phone 1260x2736 */
    desk_rect_t safe = { 0, 0, 1260, 2736 };
    desk_panel_strut_t struts[2] = {
        { DESK_EDGE_TOP, 132, 0, 0, 1260, 132 },
        { DESK_EDGE_BOTTOM, 96, 0, 2640, 1260, 96 }
    };
    desk_rect_t wa = desk_policy_work_area(&safe, struts, 2, 56, &pol);
    CHECK(wa.x == 0 && wa.y == 132 && wa.w == 1260 && wa.h == 2508);

    /* Mobile policy with no panels does NOT reserve desktop menubar_h */
    desk_rect_t wa_no_panel = desk_policy_work_area(&safe, NULL, 0, 56, &pol);
    CHECK(wa_no_panel.y == 0 && wa_no_panel.h == 2736);

    /* Desktop -> Mobile transition: removing the desktop bottom dock panel
     * reclaims the full bottom edge below the mobile status bar, and a small
     * floating AssistiveTouch panel dragged across the vertical midpoint does
     * not reserve a side strut. */
    /* 4. Interactive top-most overlay (e.g. virtual keyboard) on Layer 5:
     *    NOTIFICATION preserves POSITION_FIXED when requested, ALWAYS keeps
     *    NO_FOCUS so tapping keys never steals focus, and strictly outranks POPUP. */
    uint32_t kb_flags = desk_policy_effective_flags(
            &pol, DESK_WIN_TYPE_NOTIFICATION,
            DESK_WIN_FLAG_POSITION_FIXED | DESK_WIN_FLAG_SKIP_TASKBAR);
    CHECK((kb_flags & DESK_WIN_FLAG_POSITION_FIXED) != 0u);
    CHECK((kb_flags & DESK_WIN_FLAG_NO_FOCUS) != 0u);
    CHECK((kb_flags & DESK_WIN_FLAG_NO_INPUT) == 0u);
    CHECK((kb_flags & DESK_WIN_FLAG_DECORATED) == 0u);
    CHECK(desk_win_layer_of(DESK_WIN_TYPE_NOTIFICATION) >
          desk_win_layer_of(DESK_WIN_TYPE_POPUP));

    desk_rect_t pad = { 0, 0, 2752, 2064 };
    desk_panel_strut_t mobile_with_dock[3] = {
        { DESK_EDGE_NONE, 0, 0, 0, 2752, 68 },          /* mobile status bar */
        { DESK_EDGE_NONE, 0, 776, 1884, 1200, 152 },    /* outgoing desktop dock */
        { DESK_EDGE_NONE, 0, 2616, 978, 108, 108 }      /* floating assistive ball at cy */
    };
    desk_rect_t wa_before_teardown = desk_policy_work_area(&pad, mobile_with_dock, 3, 56, &pol);
    CHECK(wa_before_teardown.x == 0 && wa_before_teardown.y == 68 &&
          wa_before_teardown.w == 2752 && wa_before_teardown.h == 1816);

    desk_panel_strut_t mobile_only[2] = {
        { DESK_EDGE_NONE, 0, 0, 0, 2752, 68 },          /* mobile status bar */
        { DESK_EDGE_NONE, 0, 2616, 978, 108, 108 }      /* floating assistive ball at cy */
    };
    desk_rect_t wa_after_teardown = desk_policy_work_area(&pad, mobile_only, 2, 56, &pol);
    CHECK(wa_after_teardown.x == 0 && wa_after_teardown.y == 68 &&
          wa_after_teardown.w == 2752 && wa_after_teardown.h == 1996);
}

static void test_phased_gestures(void) {
    desk_gesture_rec_t rec;
    desk_gesture_rec_init(&rec);
    desk_gesture_out_t out[DESK_GESTURE_EMIT_MAX];

    /* 1. Bottom edge swipe-up on 1260x2736 @ 3.0x (edge_px = 60, trig_px = 60) */
    uint32_t n = desk_gesture_rec_feed(&rec, 0, 1, 1, 630, 2710, 100, 1260, 2736, 3000, out, 4);
    CHECK(n == 0u);
    /* Move up 30 px (< 60 px threshold): not yet triggered */
    n = desk_gesture_rec_feed(&rec, 0, 1, 2, 630, 2680, 116, 1260, 2736, 3000, out, 4);
    CHECK(n == 0u);
    /* Move up 80 px (>= 60 px): emits BEGIN immediately (before finger lift!) */
    n = desk_gesture_rec_feed(&rec, 0, 1, 2, 630, 2630, 132, 1260, 2736, 3000, out, 4);
    CHECK(n == 1u);
    CHECK(out[0].kind == DESK_GESTURE_EDGE_SWIPE_BOTTOM);
    CHECK(out[0].phase == DESK_GESTURE_PHASE_BEGIN);
    CHECK(out[0].edge_gesture);
    /* Continue dragging: emits UPDATE */
    n = desk_gesture_rec_feed(&rec, 0, 1, 2, 630, 2400, 148, 1260, 2736, 3000, out, 4);
    CHECK(n == 1u);
    CHECK(out[0].phase == DESK_GESTURE_PHASE_UPDATE);
    CHECK(out[0].dy == -310);
    /* Release: emits END */
    n = desk_gesture_rec_feed(&rec, 0, 1, 0, 630, 2400, 180, 1260, 2736, 3000, out, 4);
    CHECK(n == 1u);
    CHECK(out[0].phase == DESK_GESTURE_PHASE_END);

    /* 2. Tap + Double-Tap */
    n = desk_gesture_rec_feed(&rec, 0, 2, 1, 400, 500, 500, 1260, 2736, 3000, out, 4);
    CHECK(n == 0u);
    n = desk_gesture_rec_feed(&rec, 0, 2, 0, 402, 502, 580, 1260, 2736, 3000, out, 4);
    CHECK(n == 1u && out[0].kind == DESK_GESTURE_TAP);

    n = desk_gesture_rec_feed(&rec, 0, 3, 1, 405, 503, 700, 1260, 2736, 3000, out, 4);
    CHECK(n == 0u);
    n = desk_gesture_rec_feed(&rec, 0, 3, 0, 405, 503, 760, 1260, 2736, 3000, out, 4);
    CHECK(n == 1u && out[0].kind == DESK_GESTURE_DOUBLE_TAP);

    /* 3. Long press via tick */
    desk_gesture_rec_feed(&rec, 0, 4, 1, 200, 300, 2000, 1260, 2736, 3000, out, 4);
    n = desk_gesture_rec_tick(&rec, 2300, 3000, out, 4);
    CHECK(n == 0u);
    n = desk_gesture_rec_tick(&rec, 2500, 3000, out, 4);
    CHECK(n == 1u && out[0].kind == DESK_GESTURE_LONG_PRESS);
    /* Release after long-press must NOT emit a spurious TAP */
    n = desk_gesture_rec_feed(&rec, 0, 4, 0, 200, 300, 2600, 1260, 2736, 3000, out, 4);
    CHECK(n == 0u);

    /* 4. Two-finger pinch */
    desk_gesture_rec_feed(&rec, 0, 5, 1, 300, 500, 3000, 1260, 2736, 3000, out, 4);
    n = desk_gesture_rec_feed(&rec, 1, 6, 1, 500, 500, 3010, 1260, 2736, 3000, out, 4);
    CHECK(n == 1u && out[0].kind == DESK_GESTURE_PINCH && out[0].phase == DESK_GESTURE_PHASE_BEGIN);
    CHECK(out[0].fingers == 2u);
    n = desk_gesture_rec_feed(&rec, 1, 6, 2, 700, 500, 3030, 1260, 2736, 3000, out, 4);
    CHECK(n == 1u && out[0].kind == DESK_GESTURE_PINCH && out[0].phase == DESK_GESTURE_PHASE_UPDATE);
    CHECK(out[0].scale >= 1950 && out[0].scale <= 2050); /* 2x distance */
    n = desk_gesture_rec_feed(&rec, 1, 6, 0, 700, 500, 3060, 1260, 2736, 3000, out, 4);
    CHECK(n == 1u && out[0].kind == DESK_GESTURE_PINCH && out[0].phase == DESK_GESTURE_PHASE_END);
    desk_gesture_rec_feed(&rec, 0, 5, 0, 300, 500, 3080, 1260, 2736, 3000, out, 4);
}

int main(void) {
    test_permissions();
    test_ring_coalesce_and_no_tail_clobber();
    test_ring_evicts_motion_before_critical();
    test_scale_rotation_and_wm_policy();
    test_phased_gestures();
    printf("test_deskd_core: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
