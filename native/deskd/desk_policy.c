/* desk_policy.c — Permissions, display scale/rotation, WM policy & gestures. */
#include "desk_policy.h"
#include <string.h>

static int32_t iabs32(int32_t v) { return v < 0 ? -v : v; }

/* ---- Strict Role & Permission Checks -------------------------------------- */

bool desk_perm_is_trusted_client(int32_t uid, const char* cmd) {
    if (uid == 0)
        return true;
    /* EwokOS system/init processes run as `sys` (uid == -1); service uid is 1.
     * Both require explicit executable/role whitelisting so isolated NSH apps
     * and native binaries launched under `sys` cannot escalate to shell privilege. */
    if (uid > 1 || cmd == NULL || cmd[0] == '\0')
        return false;

    /* Extract first whitespace-delimited executable token, stripping optional
     * surrounding quotes (EwokOS libc _execve quotes argv tokens in proc.cmd). */
    const char* tok = cmd;
    while (*tok == ' ' || *tok == '\t')
        tok++;
    size_t tok_len = 0;
    while (tok[tok_len] != '\0' && tok[tok_len] != ' ' && tok[tok_len] != '\t')
        tok_len++;
    const char* args = tok + tok_len;
    if (tok_len >= 2 && ((tok[0] == '"' && tok[tok_len - 1] == '"') ||
                         (tok[0] == '\'' && tok[tok_len - 1] == '\''))) {
        tok++;
        tok_len -= 2;
    }
    if (tok_len == 0)
        return false;

    if ((tok_len >= 9 && strncmp(tok, "/drivers/", 9) == 0) ||
        (tok_len >= 6 && strncmp(tok, "/sbin/", 6) == 0))
        return true;

    if (tok_len == 8 && strncmp(tok, "/bin/nsh", 8) == 0) {
        if (strstr(args, "--zygote") != NULL ||
            strstr(args, "--standalone") != NULL ||
            strstr(args, "--no-zygote") != NULL)
            return false;
        if (strstr(args, "--shell") != NULL)
            return true;
        return false;
    }

    return false;
}

bool desk_perm_is_trusted_zygote_shell(int32_t uid, const char* cmd,
                                       int32_t pid, uint32_t uuid,
                                       int32_t shell_pid, uint32_t shell_uuid) {
    if (uid > 1 || cmd == NULL || pid <= 0 || uuid == 0u ||
        pid != shell_pid || uuid != shell_uuid)
        return false;

    const char* tok = cmd;
    while (*tok == ' ' || *tok == '\t')
        tok++;
    size_t tok_len = 0;
    while (tok[tok_len] != '\0' && tok[tok_len] != ' ' && tok[tok_len] != '\t')
        tok_len++;
    const char* args = tok + tok_len;
    if (tok_len >= 2 && ((tok[0] == '"' && tok[tok_len - 1] == '"') ||
                         (tok[0] == '\'' && tok[tok_len - 1] == '\''))) {
        tok++;
        tok_len -= 2;
    }
    return (tok_len == 8 && strncmp(tok, "/bin/nsh", 8) == 0 &&
            strstr(args, "--zygote") != NULL);
}

uint32_t desk_perm_grant_hello_flags(bool is_privileged, uint32_t req_flags) {
    uint32_t granted = 0u;
    if ((req_flags & DESK_CONN_FLAG_WANT_TOUCH) != 0u)
        granted |= DESK_CONN_FLAG_WANT_TOUCH;
    if (!is_privileged)
        return granted;
    if ((req_flags & DESK_CONN_FLAG_SHELL) != 0u)
        granted |= DESK_CONN_FLAG_SHELL;
    if ((req_flags & DESK_CONN_FLAG_IME) != 0u)
        granted |= DESK_CONN_FLAG_IME;
    if ((req_flags & DESK_CONN_FLAG_CAPTURE) != 0u)
        granted |= DESK_CONN_FLAG_CAPTURE;
    if ((req_flags & DESK_CONN_FLAG_INPUT_INJECT) != 0u)
        granted |= DESK_CONN_FLAG_INPUT_INJECT;
    return granted;
}

bool desk_perm_is_shell(bool hello_ok, uint32_t conn_flags) {
    return hello_ok && ((conn_flags & DESK_CONN_FLAG_SHELL) != 0u);
}

bool desk_perm_can_capture(bool hello_ok, uint32_t conn_flags) {
    return hello_ok && ((conn_flags & DESK_CONN_FLAG_CAPTURE) != 0u);
}

bool desk_perm_can_inject(bool hello_ok, uint32_t conn_flags) {
    return hello_ok && ((conn_flags & DESK_CONN_FLAG_INPUT_INJECT) != 0u);
}

bool desk_perm_can_ime(bool hello_ok, uint32_t conn_flags) {
    return hello_ok && (((conn_flags & DESK_CONN_FLAG_IME) != 0u) ||
                        ((conn_flags & DESK_CONN_FLAG_SHELL) != 0u));
}

bool desk_perm_can_create_win(bool hello_ok, uint32_t conn_flags, uint32_t win_type) {
    if (!hello_ok)
        return false;
    if (win_type == DESK_WIN_TYPE_PANEL ||
            win_type == DESK_WIN_TYPE_DESKTOP ||
            win_type == DESK_WIN_TYPE_NOTIFICATION) {
        return desk_perm_is_shell(hello_ok, conn_flags);
    }
    return true;
}

/* ---- Display Scale & Rotation --------------------------------------------- */

uint32_t desk_default_scale_for_mode(int32_t w, int32_t h) {
    int32_t long_side  = (w > h) ? w : h;
    int32_t short_side = (w < h) ? w : h;
    /* High-DPI phone-class displays (e.g. 1260x2736, 1170x2532, 1080x2400):
     * aspect >= 1.85 and short_side <= 1440 with long_side >= 2200 -> 3.0x
     * so logical width lands in ~360..440 pt instead of 630 pt. */
    if (short_side > 0 && short_side <= 1440 && long_side >= 2200 &&
            (int64_t)long_side * 100 >= (int64_t)short_side * 185) {
        return 3000u;
    }
    if (long_side >= 2200)
        return 2000u;
    if (long_side >= 1600)
        return 1500u;
    return 1000u;
}

int32_t desk_pt_to_px(int32_t pt, uint32_t scale_milli) {
    if (pt <= 0)
        return 0;
    if (scale_milli < 250u)
        scale_milli = 1000u;
    int32_t px = (int32_t)(((int64_t)pt * (int64_t)scale_milli + 500) / 1000);
    return px > 0 ? px : 1;
}

void desk_rotate_point_phys_to_logical(desk_rotation_t rot,
        int32_t phys_w, int32_t phys_h, int32_t px, int32_t py,
        int32_t* out_lx, int32_t* out_ly) {
    int32_t lx = px, ly = py;
    if (rot == DESK_ROTATE_90) {
        lx = py;
        ly = phys_w - 1 - px;
    } else if (rot == DESK_ROTATE_180) {
        lx = phys_w - 1 - px;
        ly = phys_h - 1 - py;
    } else if (rot == DESK_ROTATE_270) {
        lx = phys_h - 1 - py;
        ly = px;
    }
    if (out_lx != NULL) *out_lx = lx;
    if (out_ly != NULL) *out_ly = ly;
}

bool desk_rotate_rect_logical_to_phys(desk_rotation_t rot,
        int32_t phys_w, int32_t phys_h, const desk_rect_t* log_rect,
        desk_rect_t* out_phys) {
    if (log_rect == NULL || out_phys == NULL || phys_w <= 0 || phys_h <= 0 ||
            log_rect->w <= 0 || log_rect->h <= 0) {
        if (out_phys != NULL) {
            out_phys->x = 0; out_phys->y = 0; out_phys->w = 0; out_phys->h = 0;
        }
        return false;
    }
    int32_t x0 = log_rect->x;
    int32_t y0 = log_rect->y;
    int32_t x1 = log_rect->x + log_rect->w;
    int32_t y1 = log_rect->y + log_rect->h;

    int32_t px0, py0, px1, py1;
    if (rot == DESK_ROTATE_90) {
        /* sync_cpu_fb_to_disp: dst_x = phys_w - 1 - y, dst_y = x */
        px0 = phys_w - y1;
        px1 = phys_w - y0;
        py0 = x0;
        py1 = x1;
    } else if (rot == DESK_ROTATE_180) {
        /* sync_cpu_fb_to_disp: dst_x = phys_w - 1 - x, dst_y = phys_h - 1 - y */
        px0 = phys_w - x1;
        px1 = phys_w - x0;
        py0 = phys_h - y1;
        py1 = phys_h - y0;
    } else if (rot == DESK_ROTATE_270) {
        /* sync_cpu_fb_to_disp: dst_x = y, dst_y = phys_h - 1 - x */
        px0 = y0;
        px1 = y1;
        py0 = phys_h - x1;
        py1 = phys_h - x0;
    } else {
        px0 = x0;
        py0 = y0;
        px1 = x1;
        py1 = y1;
    }

    if (px0 < 0) px0 = 0;
    if (py0 < 0) py0 = 0;
    if (px1 > phys_w) px1 = phys_w;
    if (py1 > phys_h) py1 = phys_h;

    if (px1 <= px0 || py1 <= py0) {
        out_phys->x = 0; out_phys->y = 0; out_phys->w = 0; out_phys->h = 0;
        return false;
    }
    out_phys->x = px0;
    out_phys->y = py0;
    out_phys->w = px1 - px0;
    out_phys->h = py1 - py0;
    return true;
}

/* ---- Shell WM Policy & Work Area ------------------------------------------ */

void desk_wm_policy_default(desk_wm_policy_t* p) {
    if (p == NULL)
        return;
    memset(p, 0, sizeof(*p));
    p->mode = DESK_WM_POLICY_DESKTOP;
}

uint32_t desk_policy_effective_flags(const desk_wm_policy_t* policy,
        uint32_t win_type, uint32_t req_flags) {
    uint32_t f = req_flags & DESK_WIN_FLAG_CLIENT_MASK;
    if (win_type == DESK_WIN_TYPE_DESKTOP || win_type == DESK_WIN_TYPE_WIDGET ||
            win_type == DESK_WIN_TYPE_PANEL || win_type == DESK_WIN_TYPE_TOOLTIP ||
            win_type == DESK_WIN_TYPE_NOTIFICATION) {
        f &= ~(DESK_WIN_FLAG_DECORATED | DESK_WIN_FLAG_RESIZABLE |
               DESK_WIN_FLAG_MAXIMIZABLE | DESK_WIN_FLAG_MINIMIZABLE);
    }
    if (win_type == DESK_WIN_TYPE_DESKTOP || win_type == DESK_WIN_TYPE_PANEL ||
            win_type == DESK_WIN_TYPE_TOOLTIP || win_type == DESK_WIN_TYPE_NOTIFICATION) {
        f |= DESK_WIN_FLAG_NO_FOCUS;
    }
    if (win_type == DESK_WIN_TYPE_POPUP || win_type == DESK_WIN_TYPE_TOOLTIP ||
            win_type == DESK_WIN_TYPE_PANEL || win_type == DESK_WIN_TYPE_WIDGET ||
            win_type == DESK_WIN_TYPE_NOTIFICATION) {
        if ((req_flags & DESK_WIN_FLAG_POSITION_FIXED) == 0u)
            f &= ~DESK_WIN_FLAG_POSITION_FIXED;
    } else {
        f &= ~DESK_WIN_FLAG_POSITION_FIXED;
    }
    if (policy != NULL && win_type == DESK_WIN_TYPE_NORMAL) {
        bool strip_chrome = (policy->mode == DESK_WM_POLICY_MOBILE) ||
                (policy->mode == DESK_WM_POLICY_KIOSK) ||
                ((policy->flags & DESK_WM_POLICY_FLAG_HIDE_DECORATIONS) != 0u);
        if (strip_chrome) {
            f &= ~(DESK_WIN_FLAG_DECORATED | DESK_WIN_FLAG_RESIZABLE |
                   DESK_WIN_FLAG_MAXIMIZABLE | DESK_WIN_FLAG_MINIMIZABLE);
        }
    }
    return f;
}

desk_rect_t desk_policy_work_area(const desk_rect_t* safe,
        const desk_panel_strut_t* panels, uint32_t panel_count,
        int32_t default_menubar_h, const desk_wm_policy_t* policy) {
    desk_rect_t out = { 0, 0, 0, 0 };
    if (safe == NULL)
        return out;
    int32_t l = safe->x;
    int32_t t = safe->y;
    int32_t r = safe->x + safe->w;
    int32_t b = safe->y + safe->h;
    int32_t cx = safe->x + safe->w / 2;
    int32_t cy = safe->y + safe->h / 2;
    bool any_explicit_top = false;

    for (uint32_t i = 0u; i < panel_count && panels != NULL; i++) {
        const desk_panel_strut_t* p = &panels[i];
        if (p->edge != DESK_EDGE_NONE && p->size > 0) {
            if (p->edge == DESK_EDGE_TOP) {
                any_explicit_top = true;
                if (safe->y + p->size > t) t = safe->y + p->size;
            } else if (p->edge == DESK_EDGE_BOTTOM) {
                if (safe->y + safe->h - p->size < b) b = safe->y + safe->h - p->size;
            } else if (p->edge == DESK_EDGE_LEFT) {
                if (safe->x + p->size > l) l = safe->x + p->size;
            } else if (p->edge == DESK_EDGE_RIGHT) {
                if (safe->x + safe->w - p->size < r) r = safe->x + safe->w - p->size;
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
        bool horiz_bar = (p->w >= p->h * 2 || p->w >= safe->w / 4);
        bool vert_bar = (p->h >= p->w * 2 || p->h >= safe->h / 4);
        if (spans_x && horiz_bar) {
            if (pcy < cy) {
                if (py1 > t) t = py1;
            } else {
                if (py0 < b) b = py0;
            }
        } else if (spans_y && vert_bar) {
            if (pcx < cx) {
                if (px1 > l) l = px1;
            } else {
                if (px0 < r) r = px0;
            }
        }
    }

    bool allow_implicit_mb = true;
    if (policy != NULL &&
            (policy->mode != DESK_WM_POLICY_DESKTOP ||
             (policy->flags & DESK_WM_POLICY_FLAG_NO_IMPLICIT_MENUBAR) != 0u)) {
        allow_implicit_mb = false;
    }
    if (allow_implicit_mb && !any_explicit_top && t == safe->y &&
            default_menubar_h > 0 && safe->h > 2 * default_menubar_h) {
        t = safe->y + default_menubar_h;
    }
    if (r - l < 200) { l = safe->x; r = safe->x + safe->w; }
    if (b - t < 200) { t = safe->y; b = safe->y + safe->h; }
    out.x = l;
    out.y = t;
    out.w = r - l;
    out.h = b - t;
    return out;
}

/* ---- Phased Multi-Touch Gesture Recognizer -------------------------------- */

static uint32_t isqrt_u64(uint64_t v) {
    uint64_t r = 0u;
    uint64_t bit = 1ull << 62;
    while (bit > v) bit >>= 2;
    while (bit != 0u) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)r;
}

static uint32_t active_touch_count(const desk_gesture_rec_t* r, int32_t* s0, int32_t* s1) {
    uint32_t n = 0u;
    int32_t a = -1, b = -1;
    for (int32_t i = 0; i < DESK_TOUCH_MAX; i++) {
        if (r->pts[i].active) {
            if (a < 0) a = i;
            else if (b < 0) b = i;
            n++;
        }
    }
    if (s0 != NULL) *s0 = a;
    if (s1 != NULL) *s1 = b;
    return n;
}

static void push_gesture(desk_gesture_out_t* out, uint32_t* n, uint32_t cap,
        uint32_t kind, uint32_t phase, int32_t x, int32_t y,
        int32_t dx, int32_t dy, int32_t scale, int32_t rot,
        uint32_t fingers, bool is_edge) {
    if (out == NULL || *n >= cap)
        return;
    desk_gesture_out_t* g = &out[(*n)++];
    g->kind = kind;
    g->phase = phase;
    g->x = x;
    g->y = y;
    g->dx = dx;
    g->dy = dy;
    g->scale = scale;
    g->rotation = rot;
    g->fingers = fingers;
    g->edge_gesture = is_edge;
}

void desk_gesture_rec_init(desk_gesture_rec_t* r) {
    if (r == NULL)
        return;
    memset(r, 0, sizeof(*r));
    r->cont_slot = -1;
}

uint32_t desk_gesture_rec_feed(desk_gesture_rec_t* r,
        int32_t slot, int32_t id, uint32_t state,
        int32_t x, int32_t y, uint64_t now_ms,
        int32_t disp_w, int32_t disp_h, uint32_t scale_milli,
        desk_gesture_out_t* out, uint32_t out_cap) {
    if (r == NULL || slot < 0 || slot >= DESK_TOUCH_MAX)
        return 0u;
    uint32_t n = 0u;
    desk_touch_pt_t* pt = &r->pts[slot];

    /* Density-independent thresholds (in pt, scaled by display scale):
     *   edge_margin = 20 pt, drag/swipe trigger = 20 pt, tap slop = 12 pt. */
    int32_t edge_px  = desk_pt_to_px(20, scale_milli);
    int32_t trig_px  = desk_pt_to_px(20, scale_milli);
    int32_t slop_px  = desk_pt_to_px(12, scale_milli);
    int32_t dbl_px   = desk_pt_to_px(28, scale_milli);

    if (state == 1u) {
        /* TOUCH DOWN */
        pt->active = true;
        pt->id = id;
        pt->x = x;
        pt->y = y;
        pt->start_x = x;
        pt->start_y = y;
        pt->down_ms = now_ms;
        r->long_press_emitted = false;

        int32_t a = -1, b = -1;
        uint32_t cnt = active_touch_count(r, &a, &b);
        if (cnt == 2u && a >= 0 && b >= 0) {
            /* Second finger arrived: cancel any single-finger drag and arm pinch. */
            if (r->cont_active && r->cont_fingers == 1u) {
                push_gesture(out, &n, out_cap, r->cont_kind, DESK_GESTURE_PHASE_CANCEL,
                        x, y, 0, 0, 1000, 0, 1u,
                        r->cont_kind >= DESK_GESTURE_EDGE_SWIPE_LEFT);
                r->cont_active = false;
            }
            int64_t ddx = (int64_t)(r->pts[b].x - r->pts[a].x);
            int64_t ddy = (int64_t)(r->pts[b].y - r->pts[a].y);
            uint32_t dist = isqrt_u64((uint64_t)(ddx * ddx + ddy * ddy) << 8);
            r->start_dist_q4 = (dist > 16u) ? (int32_t)dist : 16;
            r->cont_active = true;
            r->cont_kind = DESK_GESTURE_PINCH;
            r->cont_fingers = 2u;
            r->cont_slot = a;
            int32_t mx = (r->pts[a].x + r->pts[b].x) / 2;
            int32_t my = (r->pts[a].y + r->pts[b].y) / 2;
            push_gesture(out, &n, out_cap, DESK_GESTURE_PINCH, DESK_GESTURE_PHASE_BEGIN,
                    mx, my, 0, 0, 1000, 0, 2u, false);
        }
        return n;
    }

    if (state == 2u) {
        /* TOUCH MOTION */
        if (!pt->active)
            return 0u;
        pt->x = x;
        pt->y = y;

        int32_t a = -1, b = -1;
        uint32_t cnt = active_touch_count(r, &a, &b);
        if (cnt >= 2u && r->cont_active && r->cont_kind == DESK_GESTURE_PINCH &&
                a >= 0 && b >= 0) {
            int64_t ddx = (int64_t)(r->pts[b].x - r->pts[a].x);
            int64_t ddy = (int64_t)(r->pts[b].y - r->pts[a].y);
            uint32_t dist = isqrt_u64((uint64_t)(ddx * ddx + ddy * ddy) << 8);
            int32_t scale = (r->start_dist_q4 > 0)
                    ? (int32_t)(((int64_t)dist * 1000) / (int64_t)r->start_dist_q4)
                    : 1000;
            if (scale < 100) scale = 100;
            if (scale > 10000) scale = 10000;
            int32_t mx = (r->pts[a].x + r->pts[b].x) / 2;
            int32_t my = (r->pts[a].y + r->pts[b].y) / 2;
            push_gesture(out, &n, out_cap, DESK_GESTURE_PINCH, DESK_GESTURE_PHASE_UPDATE,
                    mx, my, 0, 0, scale, 0, cnt, false);
            return n;
        }

        if (cnt == 1u) {
            int32_t dx = pt->x - pt->start_x;
            int32_t dy = pt->y - pt->start_y;
            if (!r->cont_active) {
                uint32_t kind = 0u;
                bool is_edge = false;
                if (pt->start_x <= edge_px && dx >= trig_px && iabs32(dx) > iabs32(dy)) {
                    kind = DESK_GESTURE_EDGE_SWIPE_LEFT;
                    is_edge = true;
                } else if (pt->start_x >= disp_w - edge_px && dx <= -trig_px && iabs32(dx) > iabs32(dy)) {
                    kind = DESK_GESTURE_EDGE_SWIPE_RIGHT;
                    is_edge = true;
                } else if (pt->start_y <= edge_px && dy >= trig_px && iabs32(dy) > iabs32(dx)) {
                    kind = DESK_GESTURE_EDGE_SWIPE_TOP;
                    is_edge = true;
                } else if (pt->start_y >= disp_h - edge_px && dy <= -trig_px && iabs32(dy) > iabs32(dx)) {
                    kind = DESK_GESTURE_EDGE_SWIPE_BOTTOM;
                    is_edge = true;
                } else if (iabs32(dx) >= trig_px || iabs32(dy) >= trig_px) {
                    kind = DESK_GESTURE_DRAG;
                }
                if (kind != 0u) {
                    r->cont_active = true;
                    r->cont_kind = kind;
                    r->cont_fingers = 1u;
                    r->cont_slot = slot;
                    push_gesture(out, &n, out_cap, kind, DESK_GESTURE_PHASE_BEGIN,
                            pt->x, pt->y, dx, dy, 1000, 0, 1u, is_edge);
                }
            } else if (r->cont_slot == slot) {
                bool is_edge = (r->cont_kind >= DESK_GESTURE_EDGE_SWIPE_LEFT);
                push_gesture(out, &n, out_cap, r->cont_kind, DESK_GESTURE_PHASE_UPDATE,
                        pt->x, pt->y, dx, dy, 1000, 0, r->cont_fingers, is_edge);
            }
        }
        return n;
    }

    if (state == 3u) {
        /* TOUCH CANCEL */
        pt->active = false;
        if (r->cont_active && (r->cont_slot == slot || active_touch_count(r, NULL, NULL) == 0u)) {
            bool is_edge = (r->cont_kind >= DESK_GESTURE_EDGE_SWIPE_LEFT);
            push_gesture(out, &n, out_cap, r->cont_kind, DESK_GESTURE_PHASE_CANCEL,
                    x, y, 0, 0, 1000, 0, r->cont_fingers, is_edge);
            r->cont_active = false;
            r->cont_slot = -1;
        }
        return n;
    }

    /* TOUCH UP (state == 0) */
    if (!pt->active)
        return 0u;
    int32_t dx = pt->x - pt->start_x;
    int32_t dy = pt->y - pt->start_y;
    uint64_t dur = (now_ms >= pt->down_ms) ? (now_ms - pt->down_ms) : 0u;
    pt->active = false;

    if (r->cont_active) {
        uint32_t rem = active_touch_count(r, NULL, NULL);
        if (r->cont_kind == DESK_GESTURE_PINCH && rem < 2u) {
            push_gesture(out, &n, out_cap, DESK_GESTURE_PINCH, DESK_GESTURE_PHASE_END,
                    pt->x, pt->y, 0, 0, 1000, 0, 2u, false);
            r->cont_active = false;
            r->cont_slot = -1;
        } else if (r->cont_slot == slot) {
            bool is_edge = (r->cont_kind >= DESK_GESTURE_EDGE_SWIPE_LEFT);
            push_gesture(out, &n, out_cap, r->cont_kind, DESK_GESTURE_PHASE_END,
                    pt->x, pt->y, dx, dy, 1000, 0, r->cont_fingers, is_edge);
            /* Also emit a discrete SWIPE for quick flicks for backward compatibility. */
            if (r->cont_kind == DESK_GESTURE_DRAG && dur <= 350u &&
                    (iabs32(dx) >= trig_px * 2 || iabs32(dy) >= trig_px * 2)) {
                push_gesture(out, &n, out_cap, DESK_GESTURE_SWIPE, DESK_GESTURE_PHASE_DISCRETE,
                        pt->x, pt->y, dx, dy, 1000, 0, 1u, false);
            }
            r->cont_active = false;
            r->cont_slot = -1;
        }
        return n;
    }

    if (!r->long_press_emitted && iabs32(dx) <= slop_px && iabs32(dy) <= slop_px && dur <= 350u) {
        bool is_double = (r->last_tap_ms > 0u && now_ms >= r->last_tap_ms &&
                (now_ms - r->last_tap_ms) <= 300u &&
                iabs32(pt->x - r->last_tap_x) <= dbl_px &&
                iabs32(pt->y - r->last_tap_y) <= dbl_px);
        if (is_double) {
            push_gesture(out, &n, out_cap, DESK_GESTURE_DOUBLE_TAP, DESK_GESTURE_PHASE_DISCRETE,
                    pt->x, pt->y, 0, 0, 1000, 0, 1u, false);
            r->last_tap_ms = 0u;
        } else {
            push_gesture(out, &n, out_cap, DESK_GESTURE_TAP, DESK_GESTURE_PHASE_DISCRETE,
                    pt->x, pt->y, 0, 0, 1000, 0, 1u, false);
            r->last_tap_ms = now_ms;
            r->last_tap_x = pt->x;
            r->last_tap_y = pt->y;
        }
    }
    return n;
}

uint32_t desk_gesture_rec_tick(desk_gesture_rec_t* r,
        uint64_t now_ms, uint32_t scale_milli,
        desk_gesture_out_t* out, uint32_t out_cap) {
    if (r == NULL || r->cont_active || r->long_press_emitted)
        return 0u;
    int32_t a = -1;
    if (active_touch_count(r, &a, NULL) != 1u || a < 0)
        return 0u;
    const desk_touch_pt_t* pt = &r->pts[a];
    int32_t slop_px = desk_pt_to_px(12, scale_milli);
    if (now_ms >= pt->down_ms && (now_ms - pt->down_ms) >= 450u &&
            iabs32(pt->x - pt->start_x) <= slop_px &&
            iabs32(pt->y - pt->start_y) <= slop_px) {
        uint32_t n = 0u;
        r->long_press_emitted = true;
        push_gesture(out, &n, out_cap, DESK_GESTURE_LONG_PRESS, DESK_GESTURE_PHASE_DISCRETE,
                pt->x, pt->y, 0, 0, 1000, 0, 1u, false);
        return n;
    }
    return 0u;
}
