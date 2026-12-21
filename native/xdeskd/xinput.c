/* xinput — Translates Desk Protocol v1.0 events into EwokOS xevent_t.
 *
 * Caller holds xbridge_t::lock.
 * Handles:
 *   - Pointer motion (MOVE / DRAG) & global pointer cache for X_DCNTL_GET_POINTER
 *   - Pointer buttons (DOWN / UP + CLICK & DOUBLE_CLICK gesture promotion)
 *   - Scroll wheel (MOUSE_BUTTON_SCROLL_UP / DOWN / LEFT / RIGHT)
 *   - Keyboard (special keys + Ctrl+key via KEY_PRESS, text via TEXT_INPUT)
 *   - Window configure (tracks wsr.x/y and emits XEVT_WIN_RESIZE on size delta)
 *   - Window focus / close / frame-done painter wakeup
 */
#include "xinput.h"

#include <stdlib.h>
#include <string.h>

#include <ewoksys/kernel_tic.h>
#include <ewoksys/keydef.h>
#include <mouse/mouse.h>

static int32_t abs_i32(int32_t v) {
    return v < 0 ? -v : v;
}

static int32_t desk_btn_to_x(uint32_t btn) {
    if (btn & DESK_BTN_RIGHT)  return MOUSE_BUTTON_RIGHT;
    if (btn & DESK_BTN_MIDDLE) return MOUSE_BUTTON_MID;
    if (btn & DESK_BTN_LEFT)   return MOUSE_BUTTON_LEFT;
    return MOUSE_BUTTON_NONE;
}

static void push_mouse(xbridge_t* b, xbridge_win_t* w, int32_t state,
        int32_t btn, int32_t x, int32_t y, int32_t from_x, int32_t from_y) {
    xevent_t xev;
    memset(&xev, 0, sizeof(xev));
    xev.type = XEVT_MOUSE;
    xev.state = state;
    xev.value.mouse.relative = 0;
    xev.value.mouse.x = x;
    xev.value.mouse.y = y;
    xev.value.mouse.from_x = from_x;
    xev.value.mouse.from_y = from_y;
    xev.value.mouse.button = btn;
    xbridge_push_event(b, w, &xev);
}

static void push_im(xbridge_t* b, xbridge_win_t* w, int32_t state,
        int32_t val, uint32_t keycode, uint32_t mods) {
    xevent_t xev;
    memset(&xev, 0, sizeof(xev));
    xev.type = XEVT_IM;
    xev.state = state;
    xev.value.im.value = val;
    xev.value.im.key_code = (int32_t)keycode;
    xev.value.im.shift = (mods & DESK_MOD_SHIFT) ? 1 : 0;
    xev.value.im.ctrl  = (mods & DESK_MOD_CTRL)  ? 1 : 0;
    xbridge_push_event(b, w, &xev);
}

/* Map USB HID Usage Page 0x07 special keys (and Ctrl+A..Z) to EwokOS keydef. */
static int32_t hid_to_ewok_special(uint32_t hid, uint32_t mods) {
    if ((mods & DESK_MOD_CTRL) != 0 && hid >= DESK_KEY_A && hid <= DESK_KEY_Z)
        return (int32_t)(hid - DESK_KEY_A + 1);

    switch (hid) {
    case DESK_KEY_ENTER:     return KEY_ENTER;
    case DESK_KEY_ESC:       return KEY_ESC;
    case DESK_KEY_BACKSPACE: return KEY_BACKSPACE;
    case DESK_KEY_TAB:       return KEY_TAB;
    case DESK_KEY_RIGHT:     return KEY_RIGHT;
    case DESK_KEY_LEFT:      return KEY_LEFT;
    case DESK_KEY_DOWN:      return KEY_DOWN;
    case DESK_KEY_UP:        return KEY_UP;
    case DESK_KEY_HOME:      return KEY_HOME;
    case DESK_KEY_END:       return KEY_END;
    case DESK_KEY_DELETE:    return KEY_BACKSPACE;
    default:                 return 0;
    }
}

void xbridge_handle_desk_event(xbridge_t* b, const desk_event_t* ev) {
    if (b == NULL || ev == NULL)
        return;

    switch (ev->hdr.type) {
    case DESK_EVT_FRAME_DONE: {
        xbridge_win_t* w = xbridge_find_by_desk_win(b, ev->u.frame_done.win_id);
        if (w != NULL) {
            w->in_flight = false;
            xbridge_release_painter(w);
        }
        break;
    }

    case DESK_EVT_WIN_CONFIGURE: {
        const desk_win_configure_t* c = &ev->u.win_configure.conf;
        xbridge_win_t* w = xbridge_find_by_desk_win(b, c->win_id);
        if (w == NULL || w->xinfo == NULL)
            break;

        w->conf = *c;
        /* Keep workspace origin synchronized with deskd so mouse coords align. */
        w->xinfo->wsr.x = c->x;
        w->xinfo->wsr.y = c->y;
        w->xinfo->winr.x = c->x;
        w->xinfo->winr.y = c->y;

        if (c->width > 0 && c->height > 0) {
            int32_t cw = (int32_t)c->width;
            int32_t ch = (int32_t)c->height;
            if (cw != w->target_w || ch != w->target_h) {
                w->target_w = cw;
                w->target_h = ch;
                w->resize_dirty = true;
            }
        }
        break;
    }

    case DESK_EVT_WIN_FOCUS_IN:
    case DESK_EVT_WIN_FOCUS_OUT: {
        xbridge_win_t* w = xbridge_find_by_desk_win(b, ev->u.win_simple.win_id);
        if (w == NULL || w->xinfo == NULL)
            break;

        bool focused = (ev->hdr.type == DESK_EVT_WIN_FOCUS_IN);
        w->xinfo->focused = focused;
        if (focused)
            b->focus_win = w;
        else if (b->focus_win == w)
            b->focus_win = NULL;

        xevent_t xev;
        memset(&xev, 0, sizeof(xev));
        xev.type = XEVT_WIN;
        xev.value.window.event = focused ? XEVT_WIN_FOCUS : XEVT_WIN_UNFOCUS;
        xbridge_push_event(b, w, &xev);
        break;
    }

    case DESK_EVT_WIN_CLOSE: {
        xbridge_win_t* w = xbridge_find_by_desk_win(b, ev->u.win_simple.win_id);
        if (w == NULL || w->xinfo == NULL)
            break;
        xevent_t xev;
        memset(&xev, 0, sizeof(xev));
        xev.type = XEVT_WIN;
        xev.value.window.event = XEVT_WIN_CLOSE;
        xbridge_push_event(b, w, &xev);
        break;
    }

    case DESK_EVT_POINTER_MOTION: {
        b->ptr_x = ev->u.pointer_motion.x;
        b->ptr_y = ev->u.pointer_motion.y;
        xbridge_win_t* w = (b->popup_grab != NULL)
                ? b->popup_grab
                : xbridge_find_by_desk_win(b, ev->u.pointer_motion.win_id);
        if (w == NULL || w->xinfo == NULL)
            break;

        if (w->btn_down) {
            if (!w->dragged &&
                    (abs_i32(b->ptr_x - w->down_x) > XDESKD_CLICK_SLOP_PX ||
                     abs_i32(b->ptr_y - w->down_y) > XDESKD_CLICK_SLOP_PX)) {
                w->dragged = true;
            }
            push_mouse(b, w, MOUSE_STATE_DRAG, desk_btn_to_x(w->down_btn),
                    b->ptr_x, b->ptr_y, w->down_x, w->down_y);
        } else {
            push_mouse(b, w, MOUSE_STATE_MOVE, MOUSE_BUTTON_NONE,
                    b->ptr_x, b->ptr_y, b->ptr_x, b->ptr_y);
        }
        break;
    }

    case DESK_EVT_POINTER_BUTTON: {
        b->ptr_x = ev->u.pointer_button.x;
        b->ptr_y = ev->u.pointer_button.y;
        xbridge_win_t* w = (b->popup_grab != NULL)
                ? b->popup_grab
                : xbridge_find_by_desk_win(b, ev->u.pointer_button.win_id);
        if (w == NULL || w->xinfo == NULL)
            break;

        uint32_t btn = ev->u.pointer_button.button;
        bool pressed = (ev->u.pointer_button.buttons & btn) != 0;
        int32_t xbtn = desk_btn_to_x(btn);

        if (pressed) {
            w->btn_down = true;
            w->down_btn = btn;
            w->down_x = b->ptr_x;
            w->down_y = b->ptr_y;
            w->dragged = false;
            push_mouse(b, w, MOUSE_STATE_DOWN, xbtn,
                    b->ptr_x, b->ptr_y, b->ptr_x, b->ptr_y);
        } else {
            bool was_click = w->btn_down && !w->dragged &&
                    abs_i32(b->ptr_x - w->down_x) <= XDESKD_CLICK_SLOP_PX &&
                    abs_i32(b->ptr_y - w->down_y) <= XDESKD_CLICK_SLOP_PX;
            int32_t fx = w->down_x;
            int32_t fy = w->down_y;
            w->btn_down = false;
            w->dragged = false;

            /* Always emit UP; promote tap to CLICK / DOUBLE_CLICK for EwokOS Widgets. */
            push_mouse(b, w, MOUSE_STATE_UP, xbtn, b->ptr_x, b->ptr_y, fx, fy);
            if (was_click) {
                uint64_t now = kernel_tic_ms(0);
                bool is_dbl = (btn == DESK_BTN_LEFT &&
                        w->last_click_ms > 0 &&
                        (now - w->last_click_ms) <= XDESKD_DBLCLICK_MS &&
                        abs_i32(b->ptr_x - w->last_click_x) <= XDESKD_CLICK_SLOP_PX &&
                        abs_i32(b->ptr_y - w->last_click_y) <= XDESKD_CLICK_SLOP_PX);
                push_mouse(b, w, MOUSE_STATE_CLICK, xbtn, b->ptr_x, b->ptr_y, fx, fy);
                if (is_dbl) {
                    push_mouse(b, w, MOUSE_STATE_DOUBLE_CLICK, xbtn,
                            b->ptr_x, b->ptr_y, fx, fy);
                    w->last_click_ms = 0;
                } else {
                    w->last_click_ms = now;
                    w->last_click_x = b->ptr_x;
                    w->last_click_y = b->ptr_y;
                }
            }
        }
        break;
    }

    case DESK_EVT_POINTER_AXIS: {
        b->ptr_x = ev->u.pointer_axis.x;
        b->ptr_y = ev->u.pointer_axis.y;
        xbridge_win_t* w = xbridge_find_by_desk_win(b, ev->u.pointer_axis.win_id);
        if (w == NULL || w->xinfo == NULL)
            break;

        int32_t xbtn = MOUSE_BUTTON_NONE;
        if (ev->u.pointer_axis.axis == DESK_AXIS_VERTICAL)
            xbtn = (ev->u.pointer_axis.value > 0)
                    ? MOUSE_BUTTON_SCROLL_UP : MOUSE_BUTTON_SCROLL_DOWN;
        else
            xbtn = (ev->u.pointer_axis.value > 0)
                    ? MOUSE_BUTTON_SCROLL_RIGHT : MOUSE_BUTTON_SCROLL_LEFT;

        push_mouse(b, w, MOUSE_STATE_DOWN, xbtn, b->ptr_x, b->ptr_y, b->ptr_x, b->ptr_y);
        break;
    }

    case DESK_EVT_KEY_PRESS:
    case DESK_EVT_KEY_RELEASE: {
        xbridge_win_t* w = xbridge_find_by_desk_win(b, ev->u.key.win_id);
        if (w == NULL) w = b->focus_win;
        if (w == NULL || w->xinfo == NULL)
            break;

        int32_t kv = hid_to_ewok_special(ev->u.key.keycode, ev->u.key.modifiers);
        if (kv != 0) {
            int32_t st = (ev->hdr.type == DESK_EVT_KEY_PRESS)
                    ? XIM_STATE_PRESS : XIM_STATE_RELEASE;
            push_im(b, w, st, kv, ev->u.key.keycode, ev->u.key.modifiers);
        }
        break;
    }

    case DESK_EVT_TEXT_INPUT: {
        xbridge_win_t* w = xbridge_find_by_desk_win(b, ev->u.text_input.win_id);
        if (w == NULL) w = b->focus_win;
        if (w == NULL || w->xinfo == NULL)
            break;

        uint32_t n = ev->u.text_input.len;
        if (n > DESK_MAX_TEXT_INPUT) n = DESK_MAX_TEXT_INPUT;
        for (uint32_t i = 0; i < n; i++) {
            uint8_t ch = (uint8_t)ev->u.text_input.text[i];
            if (ch != 0) {
                push_im(b, w, XIM_STATE_PRESS, (int32_t)ch, 0, 0);
                push_im(b, w, XIM_STATE_RELEASE, (int32_t)ch, 0, 0);
            }
        }
        break;
    }

    case DESK_EVT_TOUCH_DOWN:
    case DESK_EVT_TOUCH_MOTION:
    case DESK_EVT_TOUCH_UP:
    case DESK_EVT_TOUCH_CANCEL: {
        const desk_evt_touch_t* te = &ev->u.touch;
        xbridge_win_t* w = xbridge_find_by_desk_win(b, te->win_id);
        if (w == NULL || w->xinfo == NULL)
            break;

        int32_t tst = TOUCH_STATE_RELEASE;
        if (ev->hdr.type == DESK_EVT_TOUCH_DOWN) tst = TOUCH_STATE_PRESS;
        else if (ev->hdr.type == DESK_EVT_TOUCH_MOTION) tst = TOUCH_STATE_MOVE;
        else if (ev->hdr.type == DESK_EVT_TOUCH_CANCEL) tst = TOUCH_STATE_CANCEL;

        xevent_t xev;
        memset(&xev, 0, sizeof(xev));
        xev.type = XEVT_TOUCH_MT;
        xev.state = 1;
        xev.value.touch.touchs[0].id = (uint32_t)te->id;
        xev.value.touch.touchs[0].x = te->x;
        xev.value.touch.touchs[0].y = te->y;
        xev.value.touch.touchs[0].state = tst;
        xbridge_push_event(b, w, &xev);

        /* Primary finger also drives XEVT_MOUSE so legacy widgets work seamlessly. */
        if (te->slot == 0) {
            b->ptr_x = te->x;
            b->ptr_y = te->y;
            if (tst == TOUCH_STATE_PRESS) {
                w->btn_down = true;
                w->down_btn = DESK_BTN_LEFT;
                w->down_x = te->x;
                w->down_y = te->y;
                w->dragged = false;
                push_mouse(b, w, MOUSE_STATE_DOWN, MOUSE_BUTTON_LEFT,
                        te->x, te->y, te->x, te->y);
            } else if (tst == TOUCH_STATE_MOVE) {
                if (!w->dragged &&
                        (abs_i32(te->x - w->down_x) > XDESKD_CLICK_SLOP_PX ||
                         abs_i32(te->y - w->down_y) > XDESKD_CLICK_SLOP_PX))
                    w->dragged = true;
                push_mouse(b, w, MOUSE_STATE_DRAG, MOUSE_BUTTON_LEFT,
                        te->x, te->y, w->down_x, w->down_y);
            } else {
                bool was_click = (tst == TOUCH_STATE_RELEASE) && w->btn_down && !w->dragged;
                int32_t fx = w->down_x, fy = w->down_y;
                w->btn_down = false;
                w->dragged = false;
                push_mouse(b, w, MOUSE_STATE_UP, MOUSE_BUTTON_LEFT,
                        te->x, te->y, fx, fy);
                if (was_click)
                    push_mouse(b, w, MOUSE_STATE_CLICK, MOUSE_BUTTON_LEFT,
                            te->x, te->y, fx, fy);
            }
        }
        break;
    }

    case DESK_EVT_THEME_CHANGED: {
        xbridge_broadcast_theme_repaint(b);
        break;
    }

    case DESK_EVT_DISPLAY_CHANGED: {
        desk_display_t d;
        if (desk_get_display(b->conn, 0, &d) == DESK_OK) {
            desk_rect_t sr;
            desk_display_safe_rect(&d, &sr);
            b->disp = d;
            b->desktop_rect.x = sr.x;
            b->desktop_rect.y = sr.y;
            b->desktop_rect.w = sr.w;
            b->desktop_rect.h = sr.h;
        }
        break;
    }

    default:
        break;
    }
}
