/* xdeskd — EwokOS X-to-Desk Compatibility Bridge (/dev/x -> /dev/desk).
 *
 * Mounts /dev/x as a multi-task vdevice and bridges every legacy libx / x++ /
 * Widget window onto a zero-copy libdesk surface & window in deskd.
 */
#include "xdeskd.h"
#include "xevt.h"
#include "xinput.h"
#include "xtheme.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/shm.h>
#include <unistd.h>

#include <ewoksys/ipc.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/klog.h>
#include <ewoksys/proc.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/vfs.h>

static xbridge_t g_bridge;

/* ---- window table helpers (caller holds b->lock) -------------------------- */

xbridge_win_t* xbridge_find_by_fd(xbridge_t* b, int32_t fd, int32_t from_pid) {
    int32_t mpid = proc_getpid(from_pid);
    for (xbridge_win_t* w = b->win_head; w != NULL; w = w->next) {
        if (w->fd == fd && w->main_pid == mpid)
            return w;
    }
    return NULL;
}

xbridge_win_t* xbridge_find_by_desk_win(xbridge_t* b, int32_t desk_win_id) {
    if (desk_win_id <= 0)
        return NULL;
    for (xbridge_win_t* w = b->win_head; w != NULL; w = w->next) {
        if (w->desk_win_id == desk_win_id)
            return w;
    }
    return NULL;
}

xbridge_win_t* xbridge_find_by_name(xbridge_t* b, const char* name) {
    if (name == NULL || name[0] == 0)
        return NULL;
    for (xbridge_win_t* w = b->win_tail; w != NULL; w = w->prev) {
        if (w->xinfo != NULL && w->xinfo->name[0] != 0 &&
                strcmp(w->xinfo->name, name) == 0)
            return w;
    }
    return NULL;
}

static bool has_win_for_main_pid(const xbridge_t* b, int32_t main_pid) {
    for (const xbridge_win_t* w = b->win_head; w != NULL; w = w->next) {
        if (w->main_pid == main_pid)
            return true;
    }
    return false;
}

void xbridge_push_event(xbridge_t* b, xbridge_win_t* win, xevent_t* ev) {
    (void)b;
    if (win == NULL || win->xinfo == NULL || win->main_pid <= 0)
        return;
    ev->win = win->xinfo->win;
    xevt_push(win->main_pid, ev);
}

void xbridge_dispatch_resize(xbridge_t* b, xbridge_win_t* win, uint64_t now) {
    if (b == NULL || win == NULL || win->xinfo == NULL)
        return;
    if (win->resize_in_flight || !win->resize_dirty)
        return;
    if (win->target_w <= 0 || win->target_h <= 0) {
        win->resize_dirty = false;
        return;
    }

    int32_t tw = win->target_w;
    int32_t th = win->target_h;
    if (tw < 16) tw = 16;
    if (th < 16) th = 16;
    if (b->disp.width > 0 && tw > (int32_t)b->disp.width)
        tw = (int32_t)b->disp.width;
    if (b->disp.height > 0 && th > (int32_t)b->disp.height)
        th = (int32_t)b->disp.height;

    int32_t dw = tw - win->xinfo->wsr.w;
    int32_t dh = th - win->xinfo->wsr.h;
    win->resize_dirty = false;
    if (dw == 0 && dh == 0)
        return;

    xevent_t xev;
    memset(&xev, 0, sizeof(xev));
    xev.type = XEVT_WIN;
    xev.value.window.event = XEVT_WIN_RESIZE;
    xev.value.window.v0 = dw;
    xev.value.window.v1 = dh;
    xbridge_push_event(b, win, &xev);
    win->resize_in_flight = true;
    win->resize_sent_ms = now;
}

void xbridge_release_painter(xbridge_win_t* win) {
    if (win == NULL || win->xinfo == NULL)
        return;
    if (!win->xinfo->update_requested)
        return;

    if (win->xinfo->fps_async) {
        __sync_synchronize();
        win->xinfo->update_requested = 0;
        return;
    }

    int32_t pid = win->xinfo->update_pid;
    ewokos_addr_t tok = win->xinfo->win;
    win->xinfo->update_requested = 0;
    win->xinfo->update_pid = -1;
    __sync_synchronize();
    if (pid >= 0)
        proc_wakeup_by(pid, tok);
}

void xbridge_broadcast_theme_repaint(xbridge_t* b) {
    xevent_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = XEVT_WIN;
    ev.value.window.event = XEVT_WIN_REPAINT;
    for (xbridge_win_t* w = b->win_tail; w != NULL; w = w->prev) {
        if (w->xinfo != NULL) {
            w->xinfo->update_theme = true;
            xbridge_push_event(b, w, &ev);
        }
    }
}

/* ---- Desk window style & surface management ------------------------------- */

static void map_x_style_to_desk(const xinfo_t* xi, uint32_t* out_type, uint32_t* out_flags) {
    uint32_t st = xi->style;
    bool no_title = (st & XWIN_STYLE_NO_TITLE) != 0;
    bool no_frame = (st & XWIN_STYLE_NO_FRAME) != 0;
    bool no_resize = (st & XWIN_STYLE_NO_RESIZE) != 0;
    bool no_focus = (st & XWIN_STYLE_NO_FOCUS) != 0;
    bool prompt = (st & XWIN_STYLE_PROMPT) != 0;
    bool sys_top = (st & (XWIN_STYLE_SYSTOP | XWIN_STYLE_XIM)) != 0;
    bool sys_bottom = (st & XWIN_STYLE_SYSBOTTOM) != 0;
    bool is_sprite = (st & XWIN_STYLE_SPRITE) == XWIN_STYLE_SPRITE;

    uint32_t type = DESK_WIN_TYPE_NORMAL;
    if (sys_top)
        type = DESK_WIN_TYPE_POPUP;
    else if (prompt)
        type = DESK_WIN_TYPE_DIALOG;
    else if (sys_bottom || is_sprite)
        /* Desktop widgets (calendar, clock, xeyes, anim, SYSBOTTOM):
         * sit strictly above the wallpaper and strictly below normal app windows. */
        type = DESK_WIN_TYPE_WIDGET;
    else if (no_title && no_frame)
        /* Pure override-redirect dropdown / context menus (Menu, Menubar). */
        type = DESK_WIN_TYPE_POPUP;

    uint32_t flags = 0;
    if (!no_title && type != DESK_WIN_TYPE_WIDGET)
        flags |= DESK_WIN_FLAG_DECORATED;
    if (!no_title && !prompt && type != DESK_WIN_TYPE_WIDGET)
        flags |= DESK_WIN_FLAG_MINIMIZABLE;
    if (!no_title && !no_resize && !prompt && type != DESK_WIN_TYPE_WIDGET)
        flags |= DESK_WIN_FLAG_RESIZABLE | DESK_WIN_FLAG_MAXIMIZABLE;
    if (no_focus || (st & XWIN_STYLE_LAZY) != 0)
        flags |= DESK_WIN_FLAG_NO_FOCUS;
    else
        flags |= DESK_WIN_FLAG_TAKE_FOCUS;
    if ((st & XWIN_STYLE_LAZY) != 0)
        flags |= DESK_WIN_FLAG_NO_INPUT;
    if (type == DESK_WIN_TYPE_POPUP)
        flags |= DESK_WIN_FLAG_SKIP_TASKBAR;
    if (type == DESK_WIN_TYPE_WIDGET) {
        flags |= DESK_WIN_FLAG_SKIP_TASKBAR | DESK_WIN_FLAG_POSITION_FIXED;
        /* X SpriteWin (clock/xeyes/calendar/anim) renders its own focus close
         * dot and handles drag internally; suppress deskd's managed widget bar
         * so there is never a duplicate control bar (Way A). */
        if (is_sprite)
            flags |= DESK_WIN_FLAG_NO_WIDGET_BAR;
    }

    *out_type = type;
    *out_flags = flags;
}

static void extract_app_id(const xinfo_t* xi, int32_t main_pid, char* out, size_t cap) {
    char cmd_buf[PROC_INFO_MAX_CMD_LEN];
    const char* src = (xi->name[0] != 0) ? xi->name : NULL;
    if (src == NULL && main_pid > 0) {
        procinfo_t info;
        if (proc_info(main_pid, &info) == 0 && info.cmd[0] != 0) {
            const char* p = info.cmd;
            while (*p == ' ' || *p == '\t') p++;
            size_t i = 0;
            while (i + 1 < sizeof(cmd_buf) && p[i] != 0 && p[i] != ' ' && p[i] != '\t') {
                cmd_buf[i] = p[i];
                i++;
            }
            cmd_buf[i] = 0;
            /* Strip optional quotes added by EwokOS libc _execve. */
            if (i >= 2 && ((cmd_buf[0] == '"' && cmd_buf[i - 1] == '"') ||
                           (cmd_buf[0] == '\'' && cmd_buf[i - 1] == '\''))) {
                cmd_buf[i - 1] = 0;
                memmove(cmd_buf, cmd_buf + 1, i - 1);
            }
            if (cmd_buf[0] != 0)
                src = cmd_buf;
        }
    }
    if (src == NULL || src[0] == 0)
        src = xi->title;
    if (src == NULL || src[0] == 0) {
        snprintf(out, cap, "xapp");
        return;
    }
    const char* slash = strrchr(src, '/');
    const char* base = (slash != NULL && slash[1] != 0) ? (slash + 1) : src;
    if (cap > 0) {
        size_t n = strlen(base);
        if (n >= cap) n = cap - 1;
        memcpy(out, base, n);
        out[n] = 0;
    }
}

static bool client_needs_fps_async(int32_t pid) {
    int32_t my_uid = (int32_t)getuid();
    if (my_uid == 0)
        return false;
    procinfo_t info;
    if (proc_info(pid, &info) != 0)
        return true;
    return info.uid != my_uid;
}

static void destroy_win_locked(xbridge_t* b, xbridge_win_t* w) {
    if (w == NULL)
        return;

    /* Release any parked painter before unmapping shm. */
    xbridge_release_painter(w);

    if (b->focus_win == w) b->focus_win = NULL;
    if (b->popup_grab == w) {
        if (w->desk_win_id > 0)
            desk_pointer_grab(b->conn, w->desk_win_id, false);
        b->popup_grab = NULL;
    }

    if (w->prev != NULL) w->prev->next = w->next;
    else b->win_head = w->next;
    if (w->next != NULL) w->next->prev = w->prev;
    else b->win_tail = w->prev;

    if (w->desk_win_id > 0) {
        desk_win_destroy(b->conn, w->desk_win_id);
        w->desk_win_id = 0;
    }
    if (w->surf.used) {
        desk_surface_destroy(b->conn, &w->surf);
        memset(&w->surf, 0, sizeof(w->surf));
    }
    if (w->client_ws_g != NULL) {
        graph_free(w->client_ws_g);
        w->client_ws_g = NULL;
    }
    if (w->xinfo != NULL) {
        w->xinfo->ws_g_shm_id = -1;
        w->xinfo->ws_g2_shm_id = -1;
        w->xinfo->ws_g_buffer_shm_id = -1;
        shmdt(w->xinfo);
        w->xinfo = NULL;
    }
    free(w);
}

static int rebuild_win_surface(xbridge_t* b, xbridge_win_t* w) {
    xinfo_t* xi = w->xinfo;
    int32_t rw = xi->wsr.w;
    int32_t rh = xi->wsr.h;
    if (rw < 16) rw = 16;
    if (rh < 16) rh = 16;
    if (rw > (int32_t)b->disp.width) rw = (int32_t)b->disp.width;
    if (rh > (int32_t)b->disp.height) rh = (int32_t)b->disp.height;
    xi->wsr.w = rw;
    xi->wsr.h = rh;

    /* Release any painter parked on the old surface before replacing it. */
    xbridge_release_painter(w);
    w->in_flight = false;

    uint32_t sflags = xi->alpha ? DESK_SURFACE_FLAG_ALPHA : DESK_SURFACE_FLAG_OPAQUE;
    desk_surface_t next_surf;
    memset(&next_surf, 0, sizeof(next_surf));
    if (desk_surface_create(b->conn, (uint32_t)rw, (uint32_t)rh, sflags, &next_surf) != DESK_OK) {
        klog("xdeskd: surface %dx%d failed for '%s'\n", rw, rh, xi->title);
        return -1;
    }
    if (w->surf.used && w->surf.width == next_surf.width && w->surf.height == next_surf.height &&
            w->surf.stride == next_surf.stride) {
        memcpy(next_surf.pixels, w->surf.pixels, (size_t)next_surf.stride * next_surf.height);
    } else {
        memset(next_surf.pixels, 0, (size_t)next_surf.stride * next_surf.height);
    }

    bool use_async = w->cross_uid && !xi->fps_async_force_sync;
    graph_t* next_client_g = NULL;
    if (use_async) {
        next_client_g = graph_new_shm(rw, rh);
        if (next_client_g == NULL && w->client_ws_g != NULL) {
            graph_free(w->client_ws_g);
            w->client_ws_g = NULL;
            next_client_g = graph_new_shm(rw, rh);
        }
        if (next_client_g != NULL)
            graph_clear(next_client_g, 0x0);
        else
            use_async = false;
    }

    if (w->desk_win_id <= 0) {
        uint32_t wtype = 0, wflags = 0;
        map_x_style_to_desk(xi, &wtype, &wflags);

        int32_t wx = xi->wsr.x;
        int32_t wy = xi->wsr.y;
        /* Center/cascade windows that ask for x/y <= 0; honor explicit popup positions. */
        if (wx <= 0 && wy <= 0) {
            wx = b->desktop_rect.x + ((b->desktop_rect.w - rw) / 2);
            wy = b->desktop_rect.y + ((b->desktop_rect.h - rh) / 3);
            if (wx < b->desktop_rect.x + 16) wx = b->desktop_rect.x + 16;
            if (wy < b->desktop_rect.y + 44) wy = b->desktop_rect.y + 44;
        } else if (wtype == DESK_WIN_TYPE_POPUP || wtype == DESK_WIN_TYPE_DIALOG) {
            wflags |= DESK_WIN_FLAG_POSITION_FIXED;
        }

        char app_id[64];
        extract_app_id(xi, w->main_pid, app_id, sizeof(app_id));
        const char* title = (xi->title[0] != 0) ? xi->title : app_id;

        desk_win_configure_t conf;
        memset(&conf, 0, sizeof(conf));
        int32_t st = desk_win_create(b->conn, &next_surf, wtype, wflags,
                wx, wy, title, app_id, &conf);
        if (st != DESK_OK || conf.win_id <= 0) {
            if (next_client_g != NULL)
                graph_free(next_client_g);
            desk_surface_destroy(b->conn, &next_surf);
            klog("xdeskd: desk_win_create failed (%d) for '%s'\n", st, title);
            return -1;
        }
        w->surf = next_surf;
        if (w->client_ws_g != NULL)
            graph_free(w->client_ws_g);
        w->client_ws_g = next_client_g;
        w->desk_win_id = conf.win_id;
        w->conf = conf;
        w->target_w = (conf.width > 0) ? (int32_t)conf.width : rw;
        w->target_h = (conf.height > 0) ? (int32_t)conf.height : rh;
        w->resize_in_flight = false;
        w->resize_dirty = (w->target_w != rw || w->target_h != rh);
        w->resize_sent_ms = 0;
        w->mapped = false;
        w->last_style = xi->style;
        w->last_alpha = xi->alpha;
        snprintf(w->last_title, sizeof(w->last_title), "%s", xi->title);
    } else {
        if (desk_win_set_surface(b->conn, w->desk_win_id, next_surf.id) != DESK_OK) {
            if (next_client_g != NULL)
                graph_free(next_client_g);
            desk_surface_destroy(b->conn, &next_surf);
            return -1;
        }
        if (w->surf.used)
            desk_surface_destroy(b->conn, &w->surf);
        w->surf = next_surf;
        if (w->client_ws_g != NULL)
            graph_free(w->client_ws_g);
        w->client_ws_g = next_client_g;
        w->last_alpha = xi->alpha;
    }

    xi->wsr.x = w->conf.x;
    xi->wsr.y = w->conf.y;
    xi->winr = xi->wsr;
    if (use_async && w->client_ws_g != NULL) {
        /* Cross-UID client: double-buffered flip (ws_g -> ws_g2 == surf). */
        xi->ws_g_shm_id = w->client_ws_g->shm_id;
        xi->ws_g2_shm_id = w->surf.shm_id;
        xi->ws_g_buffer_shm_id = w->surf.shm_id;
        xi->fps_async = true;
    } else {
        /* Same-UID client: TRUE ZERO-COPY (ws_g_shm_id == surf.shm_id). */
        xi->ws_g_shm_id = w->surf.shm_id;
        xi->ws_g2_shm_id = -1;
        xi->ws_g_buffer_shm_id = w->surf.shm_id;
        xi->fps_async = false;
    }
    xi->frame_g_shm_id = -1;
    xi->back_index = 0;
    xi->front_index = 0;
    xi->ws_damage_valid = 0;
    xi->update_requested = 0;
    return 0;
}

static int handle_update_info(xbridge_t* b, int32_t fd, int32_t from_pid, proto_t* in) {
    xbridge_win_t* w = xbridge_find_by_fd(b, fd, from_pid);
    if (w == NULL)
        return -1;

    int32_t xinfo_shm_id = proto_read_int(in);
    uint8_t type = (uint8_t)proto_read_int(in);

    if (w->xinfo == NULL) {
        if (xinfo_shm_id < 0)
            return -1;
        xinfo_t* p = (xinfo_t*)shmat(xinfo_shm_id, 0, 0);
        if (p == (void*)-1 || p == NULL)
            return -1;
        w->xinfo_shm_id = xinfo_shm_id;
        w->xinfo = p;
    }

    xinfo_t* xi = w->xinfo;
    /* Consume client-staged pending geometry atomically under b->lock. */
    if (xi->geom_pending) {
        __sync_synchronize();
        xi->wsr = xi->wsr_pending;
        xi->state = xi->state_pending;
        xi->geom_pending = 0;
        __sync_synchronize();
    }

    if (xi->state == XWIN_STATE_MAX) {
        xi->wsr.x = b->desktop_rect.x;
        xi->wsr.y = b->desktop_rect.y + 32;
        xi->wsr.w = b->desktop_rect.w;
        xi->wsr.h = b->desktop_rect.h - 32;
    }

    bool size_changed = !w->surf.used ||
            (int32_t)w->surf.width != xi->wsr.w ||
            (int32_t)w->surf.height != xi->wsr.h;
    bool alpha_changed = (w->desk_win_id > 0 && w->last_alpha != xi->alpha);
    if ((type & X_UPDATE_REBUILD) != 0 || size_changed || alpha_changed || w->desk_win_id <= 0) {
        if (rebuild_win_surface(b, w) != 0)
            return -1;
        if ((type & X_UPDATE_REBUILD) != 0 || size_changed) {
            if (w->desk_win_id > 0 && w->conf.epoch > 0)
                desk_win_ack_configure(b->conn, w->desk_win_id, w->conf.epoch);
            w->resize_in_flight = false;
            if (w->resize_dirty)
                xbridge_dispatch_resize(b, w, kernel_tic_ms(0));
        }
    } else {
        /* Sync title / style / client-driven position updates (e.g. SpriteWin). */
        if (strncmp(w->last_title, xi->title, sizeof(w->last_title)) != 0) {
            desk_win_set_title(b->conn, w->desk_win_id, xi->title);
            snprintf(w->last_title, sizeof(w->last_title), "%s", xi->title);
        }
        if (w->last_style != xi->style) {
            uint32_t wt = 0, wf = 0;
            map_x_style_to_desk(xi, &wt, &wf);
            desk_win_set_flags(b->conn, w->desk_win_id, wf);
            w->last_style = xi->style;
        }
        if (xi->wsr.x != w->conf.x || xi->wsr.y != w->conf.y) {
            if (desk_win_set_geometry(b->conn, w->desk_win_id,
                    xi->wsr.x, xi->wsr.y, xi->wsr.w, xi->wsr.h) == DESK_OK) {
                w->conf.x = xi->wsr.x;
                w->conf.y = xi->wsr.y;
            }
        }
        xi->winr = xi->wsr;
    }

    /* Map / unmap window according to xinfo->visible. */
    if (xi->visible != w->mapped) {
        desk_win_show(b->conn, w->desk_win_id, xi->visible);
        w->mapped = xi->visible;
        if (!xi->visible && b->popup_grab == w) {
            desk_pointer_grab(b->conn, w->desk_win_id, false);
            b->popup_grab = NULL;
        }
    }
    return 0;
}

/* ---- vdevice callbacks (/dev/x) ------------------------------------------- */

static int xdeskd_open(vdevice_t* dev, int fd, int from_pid,
        fsinfo_t* info, int oflag, void* p) {
    (void)dev; (void)info; (void)oflag;
    if (fd < 0)
        return -1;
    xbridge_t* b = (xbridge_t*)p;
    xbridge_win_t* w = (xbridge_win_t*)calloc(1, sizeof(xbridge_win_t));
    if (w == NULL)
        return -1;

    w->fd = fd;
    w->from_pid = from_pid;
    w->main_pid = proc_getpid(from_pid);
    w->main_pid_uuid = proc_get_uuid(w->main_pid);
    w->cross_uid = client_needs_fps_async(w->main_pid);
    w->xinfo_shm_id = -1;

    pthread_mutex_lock(&b->lock);
    if (b->win_tail != NULL) {
        b->win_tail->next = w;
        w->prev = b->win_tail;
        b->win_tail = w;
    } else {
        b->win_head = b->win_tail = w;
    }
    pthread_mutex_unlock(&b->lock);
    return 0;
}

static int xdeskd_close(vdevice_t* dev, int fd, int from_pid,
        ewokos_addr_t node, fsinfo_t* fsinfo, void* p) {
    (void)dev; (void)node; (void)fsinfo;
    xbridge_t* b = (xbridge_t*)p;

    pthread_mutex_lock(&b->lock);
    xbridge_win_t* w = xbridge_find_by_fd(b, fd, from_pid);
    if (w == NULL) {
        pthread_mutex_unlock(&b->lock);
        return -1;
    }
    int32_t mpid = w->main_pid;
    destroy_win_locked(b, w);
    if (!has_win_for_main_pid(b, mpid))
        xevt_remove_pid(mpid);
    pthread_mutex_unlock(&b->lock);
    return 0;
}

static int xdeskd_fcntl(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        int cmd, proto_t* in, proto_t* out, void* p) {
    (void)dev; (void)info;
    xbridge_t* b = (xbridge_t*)p;
    int res = 0;

    pthread_mutex_lock(&b->lock);
    switch (cmd) {
    case XWIN_CNTL_UPDATE_INFO:
        res = handle_update_info(b, fd, from_pid, in);
        break;

    case XWIN_CNTL_WORK_SPACE: {
        /* deskd draws native decorations outside the client workspace, so winr == wsr. */
        (void)proto_read_int(in); /* style */
        (void)proto_read_int(in); /* state */
        grect_t r;
        memset(&r, 0, sizeof(r));
        proto_read_to(in, &r, sizeof(r));
        PF->add(out, &r, sizeof(r));
        res = 0;
        break;
    }

    case XWIN_CNTL_TRY_FOCUS:
    case XWIN_CNTL_TOP: {
        xbridge_win_t* w = xbridge_find_by_fd(b, fd, from_pid);
        if (w != NULL && w->desk_win_id > 0)
            desk_win_raise(b->conn, w->desk_win_id);
        break;
    }

    case XWIN_CNTL_GRAB_MOUSE: {
        xbridge_win_t* w = xbridge_find_by_fd(b, fd, from_pid);
        bool grab = (in != NULL && proto_read_int(in) != 0);
        if (w != NULL && w->desk_win_id > 0) {
            desk_pointer_grab(b->conn, w->desk_win_id, grab);
            if (grab)
                b->popup_grab = w;
            else if (b->popup_grab == w)
                b->popup_grab = NULL;
        }
        break;
    }

    case XWIN_CNTL_CALL_XIM: {
        xbridge_win_t* w = xbridge_find_by_fd(b, fd, from_pid);
        bool show = (in != NULL && proto_read_int(in) != 0);
        if (w != NULL && w->desk_win_id > 0)
            desk_text_input_state(b->conn, w->desk_win_id, show, 0, 0, 0, 0, 0);
        PF->clear(out)->addi(out, 0);
        break;
    }

    case XWIN_CNTL_SET_BUSY: {
        xbridge_win_t* w = xbridge_find_by_fd(b, fd, from_pid);
        bool busy = (in != NULL && proto_read_int(in) != 0);
        if (w != NULL && w->desk_win_id > 0)
            desk_win_set_cursor(b->conn, w->desk_win_id,
                    busy ? DESK_CURSOR_WAIT : DESK_CURSOR_DEFAULT);
        res = 0;
        break;
    }

    default:
        res = -1;
        break;
    }
    pthread_mutex_unlock(&b->lock);
    return res;
}

static int xdeskd_dev_cntl(vdevice_t* dev, int from_pid, int cmd,
        proto_t* in, proto_t* ret, void* p) {
    (void)dev;
    xbridge_t* b = (xbridge_t*)p;

    pthread_mutex_lock(&b->lock);
    switch (cmd) {
    case X_DCNTL_GET_INFO: {
        xscreen_info_t scr;
        memset(&scr, 0, sizeof(scr));
        scr.id = 0;
        scr.fps = (b->disp.refresh_hz > 0) ? b->disp.refresh_hz : 60u;
        scr.size.w = (int32_t)b->disp.width;
        scr.size.h = (int32_t)b->disp.height;
        scr.g_shm_id = -1;
        PF->add(ret, &scr, sizeof(scr));
        break;
    }

    case X_DCNTL_GET_DISP_NUM:
        PF->addi(ret, 1);
        break;

    case X_DCNTL_GET_EVT: {
        xevent_t ev;
        if (xevt_pop(from_pid, &ev))
            PF->addi(ret, 0)->add(ret, &ev, sizeof(ev));
        else
            PF->addi(ret, -1);
        break;
    }

    case X_DCNTL_GET_EVT_NODE:
        PF->addi(ret, (int32_t)xevt_get_node(from_pid));
        break;

    case X_DCNTL_GET_POINTER:
        PF->addi(ret, 1);
        PF->addi(ret, b->ptr_x);
        PF->addi(ret, b->ptr_y);
        break;

    case X_DCNTL_GET_DESKTOP_SPACE:
        PF->clear(ret);
        PF->addi(ret, 0);
        PF->add(ret, &b->desktop_rect, sizeof(b->desktop_rect));
        break;

    case X_DCNTL_SET_DESKTOP_SPACE: {
        (void)proto_read_int(in);
        grect_t r;
        proto_read_to(in, &r, sizeof(r));
        if (r.w > 0 && r.h > 0)
            b->desktop_rect = r;
        PF->clear(ret)->addi(ret, 0);
        break;
    }

    case X_DCNTL_GET_THEME:
        PF->clear(ret);
        PF->add(ret, &b->theme, sizeof(b->theme));
        break;

    case X_DCNTL_SET_THEME: {
        int32_t sz = 0;
        x_theme_t* nt = (x_theme_t*)proto_read(in, &sz);
        if (nt != NULL && sz == (int32_t)sizeof(x_theme_t)) {
            b->theme = *nt;
            xbridge_broadcast_theme_repaint(b);
        }
        break;
    }

    case X_DCNTL_LOAD_THEME: {
        const char* name = proto_read_str(in);
        if (name != NULL && xbridge_load_theme(b, name) == 0)
            xbridge_broadcast_theme_repaint(b);
        break;
    }

    case X_DCNTL_GET_XWM_THEME:
        PF->clear(ret);
        PF->add(ret, &b->xwm_theme, sizeof(b->xwm_theme));
        break;

    case X_DCNTL_SET_XWM_THEME: {
        int32_t sz = 0;
        xwm_theme_t* nt = (xwm_theme_t*)proto_read(in, &sz);
        if (nt != NULL && sz == (int32_t)sizeof(xwm_theme_t))
            b->xwm_theme = *nt;
        break;
    }

    case X_DCNTL_LOAD_XWM_THEME: {
        const char* name = proto_read_str(in);
        if (name != NULL)
            xbridge_load_xwm_theme(b, name);
        break;
    }

    case X_DCNTL_SET_TOP: {
        const char* name = proto_read_str(in);
        xbridge_win_t* w = xbridge_find_by_name(b, name);
        if (w != NULL && w->desk_win_id > 0) {
            desk_win_raise(b->conn, w->desk_win_id);
            PF->clear(ret)->addi(ret, 0);
        } else {
            PF->clear(ret)->addi(ret, -1);
        }
        break;
    }

    case X_DCNTL_SHOW_CURSOR: {
        bool show = (in != NULL && proto_read_int(in) != 0);
        uint32_t cid = show ? DESK_CURSOR_DEFAULT : DESK_CURSOR_HIDDEN;
        for (xbridge_win_t* w = b->win_head; w != NULL; w = w->next) {
            if (w->desk_win_id > 0)
                desk_win_set_cursor(b->conn, w->desk_win_id, cid);
        }
        break;
    }

    case X_DCNTL_NEXT_FOCUS: {
        desk_win_info_t list[32];
        uint32_t total = 0;
        if (desk_win_list(b->conn, 0, 32, 0, list, 32, &total) == DESK_OK && total > 0) {
            uint32_t cnt = total < 32u ? total : 32u;
            int32_t cur = -1;
            for (uint32_t i = 0; i < cnt; i++) {
                if (list[i].focused) { cur = (int32_t)i; break; }
            }
            uint32_t next = (cur >= 0) ? ((uint32_t)(cur + 1) % cnt) : 0u;
            desk_win_activate(b->conn, list[next].win_id);
        }
        break;
    }

    case X_DCNTL_CLOSE_FOCUS: {
        if (b->focus_win != NULL && b->focus_win->desk_win_id > 0) {
            desk_win_request_close(b->conn, b->focus_win->desk_win_id);
        } else {
            desk_win_info_t list[32];
            uint32_t total = 0;
            if (desk_win_list(b->conn, 0, 32, 0, list, 32, &total) == DESK_OK) {
                uint32_t cnt = total < 32u ? total : 32u;
                for (uint32_t i = 0; i < cnt; i++) {
                    if (list[i].focused) {
                        desk_win_request_close(b->conn, list[i].win_id);
                        break;
                    }
                }
            }
        }
        break;
    }

    case X_DCNTL_INPUT: {
        xevent_t xev;
        memset(&xev, 0, sizeof(xev));
        if (in != NULL && proto_read_to(in, &xev, sizeof(xev)) == sizeof(xev)) {
            if (xev.type == XEVT_MOUSE || xev.type == XEVT_MOUSE_TPAD) {
                int32_t mx = xev.value.mouse.x;
                int32_t my = xev.value.mouse.y;
                if (xev.value.mouse.relative) {
                    mx = b->ptr_x + xev.value.mouse.rx;
                    my = b->ptr_y + xev.value.mouse.ry;
                }
                if (xev.state == MOUSE_STATE_DOWN || xev.state == MOUSE_STATE_UP) {
                    uint32_t dbtn = DESK_BTN_LEFT;
                    if (xev.value.mouse.button == MOUSE_BUTTON_RIGHT) dbtn = DESK_BTN_RIGHT;
                    else if (xev.value.mouse.button == MOUSE_BUTTON_MID) dbtn = DESK_BTN_MIDDLE;
                    desk_inject_input(b->conn, DESK_INJECT_PTR_BUTTON, 0,
                            (int32_t)dbtn, xev.state == MOUSE_STATE_DOWN ? 1 : 0, mx, my);
                } else {
                    desk_inject_input(b->conn, DESK_INJECT_PTR_MOTION, 0,
                            mx, my, xev.value.mouse.rx, xev.value.mouse.ry);
                }
            } else if (xev.type == XEVT_IM || xev.type == XEVT_IM_VKEYB) {
                uint32_t mods = 0;
                if (xev.value.im.shift) mods |= DESK_MOD_SHIFT;
                if (xev.value.im.ctrl)  mods |= DESK_MOD_CTRL;
                int32_t ch = xev.value.im.value;
                desk_inject_input(b->conn, DESK_INJECT_KEY, 0,
                        xev.value.im.key_code, xev.state == XIM_STATE_PRESS ? 1 : 0,
                        (int32_t)mods, (ch >= 0x20 && ch < 0x7f) ? ch : 0);
            } else if (xev.type == XEVT_TOUCH || xev.type == XEVT_TOUCH_MT) {
                int cnt = (xev.type == XEVT_TOUCH_MT && xev.state > 0 && xev.state <= X_TOUCH_MAX)
                        ? xev.state : 1;
                for (int i = 0; i < cnt; i++) {
                    const touch_evt_t* t = &xev.value.touch.touchs[i];
                    int32_t st = (t->state == TOUCH_STATE_PRESS) ? 1
                               : (t->state == TOUCH_STATE_MOVE)  ? 2 : 0;
                    desk_inject_input(b->conn, DESK_INJECT_TOUCH, 0,
                            (int32_t)(t->id % DESK_TOUCH_MAX), st, t->x, t->y);
                }
            }
        }
        break;
    }

    case X_DCNTL_QUIT:
        xevt_remove_pid(from_pid);
        break;

    default:
        break;
    }
    pthread_mutex_unlock(&b->lock);
    return 0;
}

/* ---- main cooperative bridge step (events + zero-copy commits + reap) ----- */

static int xdeskd_step(vdevice_t* dev, void* p) {
    (void)dev;
    xbridge_t* b = (xbridge_t*)p;
    bool active = false;
    uint64_t now = kernel_tic_ms(0);

    pthread_mutex_lock(&b->lock);

    /* 1. Drain all queued Desk events without blocking under the lock. */
    desk_event_t ev;
    while (desk_peek_event(b->conn, &ev)) {
        xbridge_handle_desk_event(b, &ev);
        active = true;
    }

    /* 2. Poll X windows for zero-copy frame handoffs and reap dead clients. */
    xbridge_win_t* w = b->win_head;
    while (w != NULL) {
        xbridge_win_t* next = w->next;

        if (w->main_pid <= 0 ||
                proc_check_uuid(w->main_pid, w->main_pid_uuid) != w->main_pid_uuid) {
            int32_t mpid = w->main_pid;
            destroy_win_locked(b, w);
            if (mpid > 0 && !has_win_for_main_pid(b, mpid))
                xevt_remove_pid(mpid);
            w = next;
            continue;
        }

        if (w->xinfo != NULL && w->desk_win_id > 0) {
            if (w->resize_in_flight && (now - w->resize_sent_ms) >= XDESKD_RESIZE_TIMEOUT_MS)
                w->resize_in_flight = false;
            if (!w->resize_in_flight && w->resize_dirty) {
                xbridge_dispatch_resize(b, w, now);
                active = true;
            }
        }

        if (w->xinfo != NULL && w->desk_win_id > 0 && w->surf.used) {
            if (w->xinfo->update_requested && !w->in_flight) {
                __sync_synchronize();
                if (w->xinfo->visible) {
                    desk_rect_t dmg;
                    const desk_rect_t* dmg_p = NULL;
                    uint32_t dmg_n = 0;
                    if (w->xinfo->ws_damage_valid) {
                        grect_t r = w->xinfo->ws_damage;
                        w->xinfo->ws_damage_valid = 0;
                        if (r.w > 0 && r.h > 0) {
                            dmg.x = r.x;
                            dmg.y = r.y;
                            dmg.w = r.w;
                            dmg.h = r.h;
                            dmg_p = &dmg;
                            dmg_n = 1;
                        }
                    }
                    if (desk_surface_commit(b->conn, &w->surf, dmg_p, dmg_n) == DESK_OK) {
                        w->in_flight = true;
                        w->commit_ms = now;
                    } else {
                        xbridge_release_painter(w);
                    }
                } else {
                    xbridge_release_painter(w);
                }
                active = true;
            } else if (w->in_flight && (now - w->commit_ms) >= XDESKD_COMMIT_TIMEOUT_MS) {
                /* Safety bound: never leave a hidden/occluded painter parked forever. */
                w->in_flight = false;
                xbridge_release_painter(w);
            }
        }
        w = next;
    }

    bool has_wins = (b->win_head != NULL);
    pthread_mutex_unlock(&b->lock);

    /* Pace gently: 4ms when active X windows exist, 40ms when idle (~0% CPU). */
    if (!active)
        usleep(has_wins ? 4000 : 40000);
    return 0;
}

static char* xdeskd_cmd(vdevice_t* dev, int from_pid, int argc, char** argv, void* p) {
    (void)dev; (void)from_pid;
    xbridge_t* b = (xbridge_t*)p;
    char* out = (char*)calloc(1, 2048);
    if (out == NULL) return NULL;
    const char* sub = (argc >= 1 && argv != NULL && argv[0] != NULL) ? argv[0] : "help";

    pthread_mutex_lock(&b->lock);
    if (strcmp(sub, "sleep") == 0) {
        desk_set_display_power(b->conn, 0, DESK_POWER_OFF);
        snprintf(out, 2048, "xdeskd: forwarded sleep -> deskd\n");
    } else if (strcmp(sub, "wake") == 0) {
        desk_set_display_power(b->conn, 0, DESK_POWER_ON);
        snprintf(out, 2048, "xdeskd: forwarded wake -> deskd\n");
    } else if (strcmp(sub, "stat") == 0 || strcmp(sub, "list") == 0) {
        int n = 0;
        size_t len = 0;
        for (xbridge_win_t* w = b->win_head; w != NULL; w = w->next) n++;
        len += (size_t)snprintf(out + len, 2048 - len,
                "xdeskd v1.2  display=%ux%u  x_wins=%d  hidpi=%d\n",
                b->disp.width, b->disp.height, n, b->hidpi ? 1 : 0);
        for (xbridge_win_t* w = b->win_head; w != NULL && len + 96 < 2048; w = w->next) {
            len += (size_t)snprintf(out + len, 2048 - len,
                    "  desk_win=%-4d pid=%-5d %dx%d mapped=%d async=%d title=%s\n",
                    w->desk_win_id, w->main_pid,
                    (int)w->surf.width, (int)w->surf.height,
                    w->mapped ? 1 : 0, w->cross_uid ? 1 : 0, w->last_title);
        }
    } else {
        snprintf(out, 2048, "xdeskd commands: help | stat | list | sleep | wake\n");
    }
    pthread_mutex_unlock(&b->lock);
    return out;
}

int main(int argc, char** argv) {
    const char* mnt_point = (argc > 1 && argv[1][0] != 0) ? argv[1] : "/dev/x";
    memset(&g_bridge, 0, sizeof(g_bridge));
    pthread_mutex_init(&g_bridge.lock, NULL);

    /* Wait briefly for /dev/desk if started concurrently during boot. */
    uint32_t cflags = DESK_CONN_FLAG_SHELL | DESK_CONN_FLAG_CAPTURE |
                      DESK_CONN_FLAG_INPUT_INJECT | DESK_CONN_FLAG_WANT_TOUCH;
    for (int tries = 0; tries < 50 && g_bridge.conn == NULL; tries++) {
        g_bridge.conn = desk_connect_ex("/dev/desk", cflags);
        if (g_bridge.conn == NULL)
            usleep(50000);
    }
    if (g_bridge.conn == NULL) {
        klog("xdeskd: failed to connect to /dev/desk\n");
        return -1;
    }

    if (desk_get_display(g_bridge.conn, 0, &g_bridge.disp) != DESK_OK) {
        g_bridge.disp.width = 2752;
        g_bridge.disp.height = 2064;
        g_bridge.disp.refresh_hz = 120;
    }
    desk_rect_t sr;
    desk_display_safe_rect(&g_bridge.disp, &sr);
    g_bridge.desktop_rect.x = sr.x;
    g_bridge.desktop_rect.y = sr.y;
    g_bridge.desktop_rect.w = sr.w;
    g_bridge.desktop_rect.h = sr.h;

    xbridge_theme_init(&g_bridge);

    vdevice_t dev;
    memset(&dev, 0, sizeof(dev));
    dev.open      = xdeskd_open;
    dev.close     = xdeskd_close;
    dev.fcntl     = xdeskd_fcntl;
    dev.dev_cntl  = xdeskd_dev_cntl;
    dev.cmd       = xdeskd_cmd;
    dev.loop_step = xdeskd_step;
    dev.extra_data = &g_bridge;

    klog("xdeskd: bridging %s -> /dev/desk (%ux%u, hidpi=%d)\n",
            mnt_point, g_bridge.disp.width, g_bridge.disp.height,
            g_bridge.hidpi ? 1 : 0);
    device_run(&dev, mnt_point, FS_TYPE_CHAR | FS_TYPE_ANNOUNIMOUS, 0666, true);
    desk_disconnect(g_bridge.conn);
    return 0;
}
