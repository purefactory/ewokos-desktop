/* desk_proto.c — Desk Protocol v1.3 RPC request dispatch. */
#include "desk_internal.h"

/* ---- protocol request dispatch --------------------------------------------- */

/* v1.0 capability set actually implemented by this server (DTO: never
 * over-claim; notifications & app menus stay unadvertised and live in Shell). */
#define SERVER_CAPS_V01 ( \
    DESK_CAP_DISPLAY_SHAPE | DESK_CAP_ROUND_DISPLAY | DESK_CAP_ROUNDED_RECT | \
    DESK_CAP_FRAME_DONE | DESK_CAP_POINTER_LOCK | DESK_CAP_POINTER_GRAB | \
    DESK_CAP_CLIPBOARD_MIME | DESK_CAP_SHARED_MEM_SURFACE)
#define SERVER_CAPS_V02_NEW ( \
    DESK_CAP_WIN_LIST | DESK_CAP_WIN_SUBSCRIBE | DESK_CAP_WIN_ACTIVATE)
#define SERVER_CAPS_V03_NEW DESK_CAP_WIN_REQUEST_CLOSE
#define SERVER_CAPS_V10 ( \
    SERVER_CAPS_V01 | SERVER_CAPS_V02_NEW | SERVER_CAPS_V03_NEW | \
    DESK_CAP_TOUCH | DESK_CAP_GESTURES | DESK_CAP_DRAG_DROP | \
    DESK_CAP_IME_PREEDIT | DESK_CAP_SHELL_WM | DESK_CAP_CSD_INTERACTIVE | \
    DESK_CAP_GLOBAL_GRAB | DESK_CAP_DISPLAY_HOTPLUG | \
    DESK_CAP_IME | DESK_CAP_WIN_PARENT)
#define SERVER_CAPS_V11 ( \
    SERVER_CAPS_V10 | DESK_CAP_SUBSURFACE | DESK_CAP_SWAPCHAIN | \
    DESK_CAP_G2D_ACCEL | DESK_CAP_GPU_BUFFER_SHARING)

void destroy_subsurface(subsurface_t* ss) {
    if (ss == NULL || !ss->used) return;
    surface_t* s = find_surface(ss->surface_id);
    if (s != NULL && s->bound_subsurf == ss->id)
        s->bound_subsurf = -1;
    ss->used = false;
    damage_all();
}

static void destroy_window(win_t* w, bool send_focus_next) {
    if (w == NULL || !w->used) return;
    int32_t dead_id = w->id;
    bool was_mapped_panel = (w->type == DESK_WIN_TYPE_PANEL && w->mapped);
    surface_t* s = find_surface(w->surface_id);
    if (s != NULL)
        s->bound_win = -1;
    for (int i = 0; i < MAX_SUBSURFACES; i++) {
        if (g_srv.subsurfaces[i].used && g_srv.subsurfaces[i].parent_win_id == dead_id)
            destroy_subsurface(&g_srv.subsurfaces[i]);
    }
    ime_notify_inactive(dead_id);
    if (g_dnd_active && (g_dnd_src_win_id == dead_id || g_dnd_target == w))
        dnd_cancel();
    bool had_focus = (g_focus_win == w);
    if (had_focus) {
        w->focused = false;
        g_focus_win = NULL;
        release_lock_grab(w);
    }
    w->mapped = false;
    if (g_ptr_win == w) g_ptr_win = NULL;
    if (g_grab_win == w) g_grab_win = NULL;
    if (g_lock_win == w) g_lock_win = NULL;
    if (g_drag_win == w) { drag_flush_damage(); g_drag_win = NULL; g_dragging = false; g_drag_drawn_valid = false; g_drag_dirty = false; }
    if (g_resize_win == w) { g_resize_win = NULL; g_resizing = false; g_resize_edges = 0; }
    if (g_last_title_win == w) g_last_title_win = NULL;
    if (g_tl_press_win == w) { g_tl_press_win = NULL; g_tl_press_part = 0; }
    if (g_widget_hover_win == w) { g_widget_hover_win = NULL; g_widget_close_hover = false; }
    if (g_widget_close_win == w) { g_widget_close_win = NULL; }
    for (int i = 0; i < DESK_TOUCH_MAX; i++) {
        if (g_touch_slots[i].target == w)
            g_touch_slots[i].target = NULL;
    }
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (g_srv.wins[i].used && g_srv.wins[i].parent_id == dead_id) {
            g_srv.wins[i].parent_id = 0;
            g_srv.wins[i].parent_flags = 0;
        }
    }
    win_free_title_snap(w);
    win_free_resize_snap(w);
    w->anim.active = false;
    w->anim.mode = DESK_ANIM_NONE;
    win_info_removed(w);
    w->used = false;
    if (was_mapped_panel)
        refit_windows_to_work_area(false);
    if (had_focus && send_focus_next)
        focus_next();
    damage_all();
}

void release_surface_locked(surface_t* s, bool emit_damage) {
    if (s == NULL || !s->used) return;
    win_t* w = find_win(s->bound_win);
    if (w != NULL) {
        w->surface_id = -1;
        w->w = 0;
        w->h = 0;
        win_touch(w);
        win_info_changed(w);
    }
    subsurface_t* ss = find_subsurface(s->bound_subsurf);
    if (ss != NULL)
        destroy_subsurface(ss);
    surface_buf_release(s->shm_id, s->px, s->gpu_dma);
    surface_buf_release(s->back_shm_id, s->back_px, s->gpu_dma);
    s->px = NULL;
    s->shm_id = -1;
    s->back_px = NULL;
    s->back_shm_id = -1;
    s->front_idx = 0;
    s->double_buffered = false;
    s->gpu_dma = false;
    s->pending_frame = false;
    s->pending_frame_id = 0;
    surface_drop_snapshot(s);
    s->bound_win = -1;
    s->bound_subsurf = -1;
    s->used = false;
    if (emit_damage)
        damage_all();
}

/* Drop deskd's private copy of the last committed frame; readers fall back to
 * the client's own buffer until the next visible commit. */
void surface_drop_snapshot(surface_t* s) {
    if (s->snap != NULL)
        surface_buf_release(s->snap_shm_id, s->snap, false);
    s->snap = NULL;
    s->snap_shm_id = -1;
    s->snap_valid = false;
}

static void destroy_surface(surface_t* s) {
    release_surface_locked(s, true);
}

/* Copy the client's finished frame into deskd's owned snapshot. Called on
 * SURFACE_COMMIT while the client is blocked in the request, so the source
 * surface is quiescent. Returns false if the snapshot cannot be allocated
 * (the compositor then falls back to reading px directly). */
static bool surface_snapshot(surface_t* s) {
    uint64_t bytes64 = (uint64_t)s->w * (uint64_t)s->h * 4u;
    if (bytes64 == 0 || bytes64 > (uint64_t)0x7FFFFFFF)
        return false;
    if (s->snap == NULL) {
        int32_t id = shm_alloc((uint32_t)bytes64);
        if (id <= 0)
            return false;
        void* map = shmat(id, 0, 0);
        if (map == NULL || map == (void*)-1) {
            shmctl(id, IPC_RMID, NULL);
            return false;
        }
        s->snap_shm_id = id;
        s->snap = (uint32_t*)map;
    }
    size_t row = (size_t)s->stride;
    for (uint32_t y = 0; y < s->h; y++)
        memcpy((uint8_t*)s->snap + y * row,
                (const uint8_t*)s->px + y * row, row);
    s->snap_valid = true;
    return true;
}

/* Work area = display safe area minus edges reserved by mapped PANEL windows.
 * Panels that declare an explicit strut via WIN_SET_STRUT reserve exact edge
 * margins; panels without explicit struts keep the legacy edge heuristic. */
desk_rect_t work_area(void) {
    desk_panel_strut_t panels[MAX_WINDOWS];
    uint32_t n = 0u;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        win_t* p = &g_srv.wins[i];
        if (!p->used || !p->mapped || p->type != DESK_WIN_TYPE_PANEL)
            continue;
        panels[n].edge = p->strut_edge;
        panels[n].size = p->strut_size;
        panels[n].x = p->x;
        panels[n].y = p->y;
        panels[n].w = p->w;
        panels[n].h = p->h;
        n++;
    }
    return desk_policy_work_area(&g_safe, panels, n, g_th.menubar_h, &g_wm_policy);
}

static bool win_pos_collides(const win_t* self, int32_t x, int32_t y) {
    for (int i = 0; i < MAX_WINDOWS; i++) {
        const win_t* o = &g_srv.wins[i];
        if (!o->used || !o->mapped || o == self)
            continue;
        if (o->type != DESK_WIN_TYPE_NORMAL || o->state != DESK_WIN_STATE_NORMAL)
            continue;
        int32_t dx = o->x - x;
        int32_t dy = o->y - y;
        if (dx < 0) dx = -dx;
        if (dy < 0) dy = -dy;
        if (dx < 16 && dy < 16)
            return true;
    }
    return false;
}

static void place_new_window(win_t* w, const desk_req_win_create_t* r) {
    int32_t x = 0, y = 0;
    desk_rect_t wa = work_area();
    int32_t padx   = is_decorated(w) ? WIN_BORDER : 0;
    int32_t padtop = is_decorated(w) ? TITLE_H : 0;
    int32_t padbot = is_decorated(w) ? WIN_BORDER : 0;

    /* Mobile / Kiosk WM policies auto-fill the work area for normal windows.
     * Remember the app's requested desktop size in (rx, ry, rw, rh) so a later
     * live switch to DESK_WM_POLICY_DESKTOP restores its natural floating frame. */
    if (w->type == DESK_WIN_TYPE_NORMAL &&
            (g_wm_policy.mode == DESK_WM_POLICY_MOBILE ||
             g_wm_policy.mode == DESK_WM_POLICY_KIOSK ||
             (g_wm_policy.flags & DESK_WM_POLICY_FLAG_AUTO_MAXIMIZE) != 0u)) {
        if (w->w >= 160 && w->h >= 120) {
            w->rw = w->w;
            w->rh = w->h;
            w->rx = wa.x + (wa.w - w->rw) / 2;
            w->ry = wa.y + (wa.h - w->rh) / 2;
            w->has_restore = true;
        }
        w->x = wa.x + padx;
        w->y = wa.y + padtop;
        w->w = i_max(160, wa.w - 2 * padx);
        w->h = i_max(120, wa.h - padtop - padbot);
        w->state = DESK_WIN_STATE_MAXIMIZED;
        w->auto_maximized = true;
        return;
    }

    /* Clamp oversized normal/dialog windows so the entire frame (including
     * titlebar and all 4 resize edges) fits cleanly inside compact displays
     * such as iPhone Air portrait (1260x2736) and landscape (2736x1260). */
    if (w->type == DESK_WIN_TYPE_NORMAL || w->type == DESK_WIN_TYPE_DIALOG) {
        int32_t margin = scale_tok_px(20); /* 10 pt breathing room per edge */
        int32_t hard_w = i_max(160, wa.w - 2 * padx);
        int32_t hard_h = i_max(120, wa.h - padtop - padbot);
        int32_t fit_w  = (hard_w > 2 * margin + 240) ? (hard_w - 2 * margin) : hard_w;
        int32_t fit_h  = (hard_h > 2 * margin + 180) ? (hard_h - 2 * margin) : hard_h;
        if (w->w > fit_w) w->w = fit_w;
        if (w->h > fit_h) w->h = fit_h;
    }

    int32_t free_w = wa.w - (w->w + 2 * padx);
    int32_t free_h = wa.h - (w->h + padtop + padbot);
    /* macOS AppKit NSWindow.center() optical golden ratio:
     * horizontally centered, vertically ~40% from top / ~60% above Dock. */
    int32_t center_x = wa.x + padx + (free_w > 0 ? free_w / 2 : 0);
    int32_t center_y = wa.y + padtop + (free_h > 0 ? (free_h * 2) / 5 : 0);

    if (w->type == DESK_WIN_TYPE_DESKTOP) {
        x = 0; y = 0;
    } else if (w->type == DESK_WIN_TYPE_PANEL) {
        if ((w->flags & DESK_WIN_FLAG_POSITION_FIXED) != 0) {
            x = r->x; y = r->y;
        } else {
            x = (g_w - w->w) / 2;
            y = g_safe.y;
        }
    } else if ((w->type == DESK_WIN_TYPE_POPUP || w->type == DESK_WIN_TYPE_TOOLTIP ||
                w->type == DESK_WIN_TYPE_WIDGET) &&
            (w->flags & DESK_WIN_FLAG_POSITION_FIXED) != 0) {
        x = r->x; y = r->y;
    } else if (w->type == DESK_WIN_TYPE_NOTIFICATION) {
        if ((w->flags & DESK_WIN_FLAG_POSITION_FIXED) != 0) {
            x = r->x; y = r->y;
        } else {
            x = g_safe.x + g_safe.w - w->w - 16;
            y = g_safe.y + 16;
        }
    } else if (r->x >= 0 && r->y >= 0) {
        x = r->x; y = r->y;
    } else if (w->type == DESK_WIN_TYPE_DIALOG) {
        x = center_x;
        y = center_y;
    } else {
        /* macOS cascadeTopLeft(from:): first normal window opens optically centered;
         * subsequent windows cascade down-right by one titlebar height from the
         * topmost visible normal window so every titlebar remains accessible. */
        win_t* anchor = NULL;
        for (int i = 0; i < MAX_WINDOWS; i++) {
            win_t* o = &g_srv.wins[i];
            if (!o->used || !o->mapped || o == w)
                continue;
            if (o->type != DESK_WIN_TYPE_NORMAL || o->state != DESK_WIN_STATE_NORMAL)
                continue;
            if (anchor == NULL || o->z > anchor->z)
                anchor = o;
        }
        int32_t step = (padtop >= 24) ? padtop : 36;
        int32_t fx0 = wa.x + padx;
        int32_t fx1 = wa.x + wa.w - w->w - padx;
        int32_t fy0 = wa.y + padtop;
        int32_t fy1 = wa.y + wa.h - w->h - padbot;

        if (anchor == NULL) {
            x = center_x;
            y = center_y;
        } else {
            x = anchor->x + step;
            y = anchor->y + step;
        }

        for (int tries = 0; tries < 8; tries++) {
            if (fx1 >= fx0 && fy1 >= fy0 &&
                    (x > fx1 - 12 || y > fy1 - 12)) {
                int32_t wrap_x = center_x - step * 2 + (tries % 3) * step;
                int32_t wrap_y = wa.y + padtop + (free_h > 0 ? free_h / 6 : 16);
                if (wrap_x < fx0 + 24) wrap_x = fx0 + 24;
                x = wrap_x;
                y = wrap_y;
            }
            if (!win_pos_collides(w, x, y))
                break;
            x += step;
            y += step;
        }
    }
    if (w->type != DESK_WIN_TYPE_DESKTOP) {
        desk_rect_t lim = (w->type == DESK_WIN_TYPE_PANEL ||
                w->type == DESK_WIN_TYPE_NOTIFICATION) ? g_safe : wa;
        int32_t fx0 = lim.x + padx;
        int32_t fx1 = lim.x + lim.w - w->w - padx;
        int32_t fy0 = lim.y + padtop;
        int32_t fy1 = lim.y + lim.h - w->h - padbot;
        if (fx1 >= fx0) x = i_clamp(x, fx0, fx1);
        else x = fx0;
        if (fy1 >= fy0) y = i_clamp(y, fy0, fy1);
        else y = fy0;
    }
    w->x = x;
    w->y = y;
}

/* Re-fit mapped normal/dialog windows inside the current work_area().
 * When force_all is false (e.g. after a PANEL moves or updates its strut),
 * windows already completely inside work_area() are left untouched; only
 * windows that now overflow work_area() (such as an open window overlapped
 * by the Dock after a resolution switch) are clamped cleanly back inside. */
void refit_windows_to_work_area(bool force_all) {
    desk_rect_t wa = work_area();
    for (int i = 0; i < MAX_WINDOWS; i++) {
        win_t* w = &g_srv.wins[i];
        if (!w->used || !w->mapped)
            continue;
        if (w->type != DESK_WIN_TYPE_NORMAL && w->type != DESK_WIN_TYPE_DIALOG)
            continue;
        if (w->state == DESK_WIN_STATE_FULLSCREEN)
            continue;
        int32_t ox = w->x, oy = w->y, ow = w->w, oh = w->h;
        if (w->state == DESK_WIN_STATE_MAXIMIZED) {
            apply_maximized_geom(w);
        } else {
            int32_t padx   = is_decorated(w) ? WIN_BORDER : 0;
            int32_t padtop = is_decorated(w) ? TITLE_H : 0;
            int32_t padbot = is_decorated(w) ? WIN_BORDER : 0;
            int32_t margin = scale_tok_px(20);
            int32_t hard_w = i_max(160, wa.w - 2 * padx);
            int32_t hard_h = i_max(120, wa.h - padtop - padbot);
            bool out_of_bounds = (w->w > hard_w || w->h > hard_h ||
                    w->x < wa.x + padx || w->x + w->w + padx > wa.x + wa.w ||
                    w->y < wa.y + padtop || w->y + w->h + padbot > wa.y + wa.h);
            if (!force_all && !out_of_bounds)
                continue;
            int32_t max_w = (hard_w > 2 * margin + 240) ? (hard_w - 2 * margin) : hard_w;
            int32_t max_h = (hard_h > 2 * margin + 180) ? (hard_h - 2 * margin) : hard_h;
            if (w->w > max_w) w->w = max_w;
            if (w->h > max_h) w->h = max_h;
            int32_t min_x = wa.x + padx;
            int32_t max_x = wa.x + wa.w - w->w - padx;
            int32_t min_y = wa.y + padtop;
            int32_t max_y = wa.y + wa.h - w->h - padbot;
            if (max_x - min_x >= 2 * margin) { min_x += margin; max_x -= margin; }
            if (max_y - min_y >= 2 * margin) { min_y += margin; max_y -= margin; }
            w->x = (max_x >= min_x) ? i_clamp(w->x, min_x, max_x) : min_x;
            w->y = (max_y >= min_y) ? i_clamp(w->y, min_y, max_y) : min_y;
        }
        if (w->x != ox || w->y != oy || w->w != ow || w->h != oh) {
            damage_win(w);
            w->epoch++;
            win_touch(w);
            win_info_changed(w);
            win_send_configure(w);
            damage_win(w);
        }
    }
}

/* Live runtime resolution switch: updates /dev/disp0 (QEMU ramfb + SHM),
 * reattaches the display graph, recomputes safe area & panel shape spans,
 * re-fits open windows inside the new work area, and notifies all clients
 * via DESK_EVT_DISPLAY_CHANGED (DESK_DISPLAY_CHG_MODE). */
static int32_t apply_display_mode(uint32_t req_w, uint32_t req_h) {
    uint32_t new_w = req_w & ~1u;
    uint32_t new_h = req_h & ~1u;
    if (new_w < 640u || new_w > 3840u || new_h < 480u || new_h > 3840u ||
        (uint64_t)new_w * (uint64_t)new_h > (uint64_t)(3840u * 2160u))
        return DESK_ERR_INVAL;
    if ((int32_t)new_w == g_w && (int32_t)new_h == g_h)
        return DESK_OK;

    /* Acquire g_fb_lock OUTSIDE g_lock (matching compositor lock order) BEFORE
     * calling display_set/display_fetch_graph, so the compositor thread is
     * guaranteed not to be reading/writing the old display SHM while fbdisplayd
     * remaps it. */
    pthread_mutex_unlock(&g_lock);
    pthread_mutex_lock(&g_fb_lock);
    pthread_mutex_lock(&g_lock);

    /* Wait briefly for any in-flight scan-out flush to complete. */
    for (int guard = 0; guard < 200 && display_busy(&g_display); guard++)
        usleep(1000);

    if (display_set("/dev/disp0", (int)new_w, (int)new_h, 32) != 0) {
        pthread_mutex_unlock(&g_fb_lock);
        klog("deskd: display_set(%u, %u) failed\n", new_w, new_h);
        return DESK_ERR_STATE;
    }

    graph_t* g = display_fetch_graph(&g_display);
    if (g == NULL || g->buffer == NULL || g->w <= 0 || g->h <= 0) {
        pthread_mutex_unlock(&g_fb_lock);
        klog("deskd: display_fetch_graph failed after mode switch\n");
        return DESK_ERR_NOMEM;
    }

    g_disp_graph = g;
    display_drop_shadow_buffer();
    g_phys_w = g_disp_graph->w;
    g_phys_h = g_disp_graph->h;
    if (g_rotation == DESK_ROTATE_90 || g_rotation == DESK_ROTATE_270) {
        g_w = g_phys_h;
        g_h = g_phys_w;
    } else {
        g_w = g_phys_w;
        g_h = g_phys_h;
    }
    uint32_t chg_mask = DESK_DISPLAY_CHG_MODE;
    uint32_t old_scale = g_scale;
    uint32_t new_scale = default_scale_for_mode(g_w, g_h);
    if (g_scale != new_scale) {
        g_scale = new_scale;
        theme_apply_tokens();
        for (int i = 0; i < MAX_WINDOWS; i++) {
            if (g_srv.wins[i].used)
                win_free_title_snap(&g_srv.wins[i]);
        }
        chg_mask |= DESK_DISPLAY_CHG_SCALE;
    }
    init_fb_buffers();
    desk_shape_safe_rect(&g_shape, g_w, g_h, &g_safe);
    shape_spans_init();
    set_clip(0, 0, g_w, g_h);
    pthread_mutex_unlock(&g_fb_lock);

    g_ptr_x = i_clamp(g_ptr_x, 0, g_w - 1);
    g_ptr_y = i_clamp(g_ptr_y, 0, g_h - 1);
    g_flush_pending = false;
    g_flush_all = true;
    g_flush_n = 0;

    /* Broadcast display/scale change first so clients update ui_scale before
     * processing the resized WIN_CONFIGURE frames below. */
    broadcast_display_changed(chg_mask);

    /* Re-fit mapped application windows so none become stranded off-screen
     * and open windows preserve their logical size across HiDPI scale changes. */
    desk_rect_t wa = work_area();
    for (int i = 0; i < MAX_WINDOWS; i++) {
        win_t* w = &g_srv.wins[i];
        if (!w->used || !w->mapped)
            continue;
        if (w->type == DESK_WIN_TYPE_PANEL || w->type == DESK_WIN_TYPE_NOTIFICATION)
            continue;

        int32_t ox = w->x, oy = w->y, ow = w->w, oh = w->h;
        if (w->type == DESK_WIN_TYPE_DESKTOP) {
            w->x = 0;
            w->y = 0;
            w->w = g_w;
            w->h = g_h;
        } else if (w->state == DESK_WIN_STATE_FULLSCREEN) {
            apply_fullscreen_geom(w);
        } else if (w->state == DESK_WIN_STATE_MAXIMIZED) {
            if (w->has_restore && old_scale != new_scale && old_scale >= 250u && new_scale >= 250u) {
                w->rw = (int32_t)(((int64_t)w->rw * (int64_t)new_scale + old_scale / 2) / old_scale);
                w->rh = (int32_t)(((int64_t)w->rh * (int64_t)new_scale + old_scale / 2) / old_scale);
                w->rx = (int32_t)(((int64_t)w->rx * (int64_t)new_scale + old_scale / 2) / old_scale);
                w->ry = (int32_t)(((int64_t)w->ry * (int64_t)new_scale + old_scale / 2) / old_scale);
            }
            apply_maximized_geom(w);
        } else {
            if (old_scale != new_scale && old_scale >= 250u && new_scale >= 250u) {
                w->w = (int32_t)(((int64_t)w->w * (int64_t)new_scale + old_scale / 2) / old_scale);
                w->h = (int32_t)(((int64_t)w->h * (int64_t)new_scale + old_scale / 2) / old_scale);
                w->x = (int32_t)(((int64_t)w->x * (int64_t)new_scale + old_scale / 2) / old_scale);
                w->y = (int32_t)(((int64_t)w->y * (int64_t)new_scale + old_scale / 2) / old_scale);
                if (w->min_w > 0) w->min_w = (int32_t)(((int64_t)w->min_w * (int64_t)new_scale + old_scale / 2) / old_scale);
                if (w->min_h > 0) w->min_h = (int32_t)(((int64_t)w->min_h * (int64_t)new_scale + old_scale / 2) / old_scale);
                if (w->max_w > 0) w->max_w = (int32_t)(((int64_t)w->max_w * (int64_t)new_scale + old_scale / 2) / old_scale);
                if (w->max_h > 0) w->max_h = (int32_t)(((int64_t)w->max_h * (int64_t)new_scale + old_scale / 2) / old_scale);
            }
            int32_t padx   = is_decorated(w) ? WIN_BORDER : 0;
            int32_t padtop = is_decorated(w) ? TITLE_H : 0;
            int32_t padbot = is_decorated(w) ? WIN_BORDER : 0;
            int32_t margin = scale_tok_px(20);
            int32_t hard_w = i_max(160, wa.w - 2 * padx);
            int32_t hard_h = i_max(120, wa.h - padtop - padbot);
            int32_t max_w  = (hard_w > 2 * margin + 240) ? (hard_w - 2 * margin) : hard_w;
            int32_t max_h  = (hard_h > 2 * margin + 180) ? (hard_h - 2 * margin) : hard_h;
            if (w->w > max_w) w->w = max_w;
            if (w->h > max_h) w->h = max_h;
            int32_t min_x = wa.x + padx;
            int32_t max_x = wa.x + wa.w - w->w - padx;
            int32_t min_y = wa.y + padtop;
            int32_t max_y = wa.y + wa.h - w->h - padbot;
            w->x = (max_x >= min_x) ? i_clamp(w->x, min_x, max_x) : min_x;
            w->y = (max_y >= min_y) ? i_clamp(w->y, min_y, max_y) : min_y;
        }
        if (w->x != ox || w->y != oy || w->w != ow || w->h != oh) {
            w->epoch++;
            win_send_configure(w);
        }
    }

    damage_all();
    klog("deskd: display mode switched to %dx%d scale=%u (safe=%d,%d %dx%d)\n",
            g_w, g_h, g_scale, g_safe.x, g_safe.y, g_safe.w, g_safe.h);
    return DESK_OK;
}

int32_t handle_request(conn_t* c, uint16_t type,
        const unsigned char* p, uint32_t plen,
        unsigned char* rep, uint32_t rep_cap, uint32_t* rep_len,
        uint16_t* rep_flags) {
    *rep_len = 0;
    *rep_flags = 0;

    if (type != DESK_REQ_HELLO && !c->hello_ok)
        return DESK_ERR_STATE;

    switch (type) {
    case DESK_REQ_HELLO: {
        if (plen < sizeof(desk_req_hello_t) || rep_cap < sizeof(desk_rep_hello_t))
            return DESK_ERR_INVAL;
        const desk_req_hello_t* r = (const desk_req_hello_t*)p;
        if (!desk_version_compatible(DESK_VERSION, r->client_version))
            return DESK_ERR_VERSION;
        c->version = desk_version_negotiate(DESK_VERSION, r->client_version);
        bool priv = conn_is_privileged(c);
        c->conn_flags = desk_perm_grant_hello_flags(priv, r->conn_flags);
        if (!priv && (r->conn_flags & DESK_CONN_FLAG_CAPTURE) != 0u && conn_has_capture_grant(c))
            c->conn_flags |= DESK_CONN_FLAG_CAPTURE;
        /* Enforce a single active userland SHELL owner so a second process cannot
         * hijack shell privileges while an existing shell is connected. System
         * bridge drivers under /drivers/ (e.g. xdeskd) may coexist with the shell. */
        if ((c->conn_flags & DESK_CONN_FLAG_SHELL) != 0u) {
            procinfo_t self_info;
            bool self_is_driver = (c->main_pid > 0 &&
                proc_info(c->main_pid, &self_info) == 0 &&
                strncmp(self_info.cmd, "/drivers/", 9) == 0);
            if (!self_is_driver) {
                for (int i = 0; i < MAX_CONNS; i++) {
                    conn_t* other = &g_srv.conns[i];
                    if (!other->used || other == c || !other->hello_ok ||
                            (other->conn_flags & DESK_CONN_FLAG_SHELL) == 0u)
                        continue;
                    procinfo_t oinfo;
                    bool other_is_driver = (other->main_pid > 0 &&
                        proc_info(other->main_pid, &oinfo) == 0 &&
                        strncmp(oinfo.cmd, "/drivers/", 9) == 0);
                    if (!other_is_driver) {
                        c->conn_flags &= ~DESK_CONN_FLAG_SHELL;
                        break;
                    }
                }
            }
        }
        if ((c->conn_flags & DESK_CONN_FLAG_IME) != 0 &&
                (g_ime_conn == NULL || !g_ime_conn->used || conn_is_shell(c)))
            g_ime_conn = c;
        c->caps = SERVER_CAPS_V11;
        if (!g_g2d_available)
            c->caps &= ~(DESK_CAP_G2D_ACCEL | DESK_CAP_GPU_BUFFER_SHARING);
        c->caps_hi = DESK_CAP2_ALL_V13;
        c->subscribed = false;
        c->sub_filter = 0;
        desk_rep_hello_t* out = (desk_rep_hello_t*)rep;
        memset(out, 0, sizeof(*out));
        out->server_version = DESK_VERSION;
        out->server_caps = c->caps;
        out->server_caps_hi = c->caps_hi;
        out->conn_flags = c->conn_flags;
        out->display_count = 1;
        out->max_windows = DESK_MAX_WINDOWS;
        out->max_surfaces = DESK_MAX_SURFACES;
        out->evt_slot_size = DESK_EVENT_MAX_SIZE;
        fill_display_desc(&out->primary);
        c->hello_ok = true;
        *rep_len = sizeof(*out);
        return DESK_OK;
    }
    case DESK_REQ_SET_THEME: {
        if (!conn_is_shell(c) && !conn_is_privileged(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_set_theme_t))
            return DESK_ERR_INVAL;
        const desk_req_set_theme_t* r = (const desk_req_set_theme_t*)p;
        g_theme_rpc_active = true;
        bool loaded = false;
        if (r->theme_name[0] != '\0') {
            char nm[DESK_MAX_THEME_NAME];
            copy_field(nm, sizeof(nm), r->theme_name);
            if (!dui_theme_is_valid_id(nm))
                return DESK_ERR_INVAL;
            loaded = dui_theme_load(nm);
            if (!loaded)
                return DESK_ERR_INVAL;
            snprintf(g_theme_name, sizeof(g_theme_name), "%s", nm);
            theme_apply_tokens();
        }
        dui_app_theme_t app_th;
        dui_theme_resolve_app_current(&app_th);
        apply_display_filter_tokens(&app_th);
        if ((r->flags & DESK_THEME_FLAG_COLOR_SCHEME) != 0u) {
            g_color_scheme = (r->color_scheme == DESK_COLOR_SCHEME_DARK)
                    ? DESK_COLOR_SCHEME_DARK : DESK_COLOR_SCHEME_LIGHT;
        } else if (loaded) {
            g_color_scheme = app_th.is_light ? DESK_COLOR_SCHEME_LIGHT : DESK_COLOR_SCHEME_DARK;
        }
        if ((r->flags & DESK_THEME_FLAG_ACCENT) != 0u && r->accent_argb != 0u) {
            g_accent_argb = r->accent_argb;
        } else if (loaded) {
            g_accent_argb = app_th.color_accent;
        }
        for (int i = 0; i < MAX_WINDOWS; i++) {
            if (g_srv.wins[i].used)
                win_free_title_snap(&g_srv.wins[i]);
        }
        g_theme_generation++;
        damage_all();
        broadcast_theme_changed();
        return DESK_OK;
    }
    case DESK_REQ_GET_THEME: {
        if (rep_cap < sizeof(desk_rep_get_theme_t))
            return DESK_ERR_INVAL;
        desk_rep_get_theme_t* out = (desk_rep_get_theme_t*)rep;
        memset(out, 0, sizeof(*out));
        out->generation = g_theme_generation;
        out->color_scheme = g_color_scheme;
        out->accent_argb = g_accent_argb;
        copy_field(out->theme_name, sizeof(out->theme_name), g_theme_name);
        *rep_len = sizeof(*out);
        return DESK_OK;
    }
    case DESK_REQ_SET_INSETS: {
        if (!conn_is_shell(c) && !conn_is_privileged(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_set_insets_t))
            return DESK_ERR_INVAL;
        const desk_req_set_insets_t* r = (const desk_req_set_insets_t*)p;
        if (r->display_index != 0)
            return DESK_ERR_NOSUCH;
        if ((r->flags & DESK_INSETS_FLAG_SAFE_AREA) != 0u) {
            g_insets.safe_top    = r->safe_top;
            g_insets.safe_bottom = r->safe_bottom;
            g_insets.safe_left   = r->safe_left;
            g_insets.safe_right  = r->safe_right;
        }
        if ((r->flags & DESK_INSETS_FLAG_KEYBOARD) != 0u) {
            g_insets.keyboard_height = r->keyboard_height;
            g_insets.keyboard_anim_ms = r->keyboard_anim_ms;
        }
        g_insets.flags = r->flags;
        broadcast_insets_changed();
        return DESK_OK;
    }
    case DESK_REQ_SET_WM_POLICY: {
        if (!conn_is_shell(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_set_wm_policy_t))
            return DESK_ERR_INVAL;
        const desk_req_set_wm_policy_t* r = (const desk_req_set_wm_policy_t*)p;
        if (r->mode > DESK_WM_POLICY_KIOSK)
            return DESK_ERR_INVAL;
        uint32_t prev_mode = g_wm_policy.mode;
        bool entering_mobile = (r->mode == DESK_WM_POLICY_MOBILE ||
                r->mode == DESK_WM_POLICY_KIOSK ||
                (r->flags & DESK_WM_POLICY_FLAG_AUTO_MAXIMIZE) != 0u);
        bool returning_desktop = (prev_mode != DESK_WM_POLICY_DESKTOP &&
                r->mode == DESK_WM_POLICY_DESKTOP);
        g_wm_policy.mode = r->mode;
        g_wm_policy.flags = r->flags;
        g_wm_policy.min_target = r->min_target;
        if (r->mode == DESK_WM_POLICY_DESKTOP) {
            /* Release mobile edge-swipe gesture grabs owned by the shell connection. */
            for (int i = 0; i < DESK_MAX_GESTURE_GRABS; i++) {
                if (g_gesture_grabs[i].used && g_gesture_grabs[i].conn == c)
                    g_gesture_grabs[i].used = false;
            }
        } else if (entering_mobile && prev_mode == DESK_WM_POLICY_DESKTOP) {
            /* Entering Mobile/Pad touch shell: start touch-first so tapping an
             * input box auto-shows the soft keyboard until physical typing occurs. */
            if (g_hw_keyboard_active) {
                g_hw_keyboard_active = false;
                ime_push_text_input_state();
            }
        }
        desk_rect_t wa = work_area();
        win_t* prev_focus = g_focus_win;
        for (int i = 0; i < MAX_WINDOWS; i++) {
            win_t* w = &g_srv.wins[i];
            if (!w->used) continue;
            uint32_t nf = eff_flags(w->type, w->req_flags);
            if (nf != w->flags) {
                w->flags = nf;
                win_free_title_snap(w);
            }
            if (w->type != DESK_WIN_TYPE_NORMAL)
                continue;
            if (entering_mobile && w->mapped && w->state == DESK_WIN_STATE_NORMAL) {
                /* Preserve floating desktop bounds so switching back restores them. */
                w->rx = w->x;
                w->ry = w->y;
                w->rw = w->w;
                w->rh = w->h;
                w->has_restore = true;
                w->auto_maximized = true;
                w->state = DESK_WIN_STATE_MAXIMIZED;
                win_emit_state(w);
            } else if (entering_mobile && !w->mapped && w->state == DESK_WIN_STATE_MINIMIZED &&
                    w->prev_state == DESK_WIN_STATE_NORMAL) {
                /* Keep minimized window minimized, but fill mobile work area if activated later. */
                w->rx = w->x;
                w->ry = w->y;
                w->rw = w->w;
                w->rh = w->h;
                w->has_restore = true;
                w->auto_maximized = true;
                w->prev_state = DESK_WIN_STATE_MAXIMIZED;
            } else if (returning_desktop && (w->auto_maximized || w->mobile_minimized)) {
                bool was_mobile_min = (!w->mapped && w->state == DESK_WIN_STATE_MINIMIZED &&
                        w->mobile_minimized);
                bool was_auto_max = (w->mapped && w->state == DESK_WIN_STATE_MAXIMIZED &&
                        w->auto_maximized);
                w->auto_maximized = false;
                w->mobile_minimized = false;
                if (!was_mobile_min && !w->mapped && w->state == DESK_WIN_STATE_MINIMIZED &&
                        w->prev_state == DESK_WIN_STATE_MAXIMIZED) {
                    /* Explicitly minimized in Desktop mode before switching to Mobile:
                     * stay minimized, restoring to NORMAL when later clicked. */
                    w->prev_state = DESK_WIN_STATE_NORMAL;
                } else if (was_auto_max || was_mobile_min) {
                    int32_t padx   = is_decorated(w) ? WIN_BORDER : 0;
                    int32_t padtop = is_decorated(w) ? TITLE_H : 0;
                    int32_t padbot = is_decorated(w) ? WIN_BORDER : 0;
                    int32_t margin = scale_tok_px(24);
                    int32_t hard_w = i_max(200, wa.w - 2 * padx);
                    int32_t hard_h = i_max(160, wa.h - padtop - padbot);
                    int32_t max_w  = (hard_w > 2 * margin + 240) ? (hard_w - 2 * margin) : hard_w;
                    int32_t max_h  = (hard_h > 2 * margin + 180) ? (hard_h - 2 * margin) : hard_h;
                    w->mapped = true;
                    w->state = DESK_WIN_STATE_NORMAL;
                    w->prev_state = DESK_WIN_STATE_NORMAL;
                    /* Clear any pending/invisible mobile animation so the window paints
                     * immediately on the first Desktop frame without waiting for a click. */
                    w->pending_open_anim = false;
                    w->pending_genie_in = false;
                    if (w->anim.active) {
                        w->anim.active = false;
                        w->anim.mode = DESK_ANIM_NONE;
                        w->anim.opacity = 255u;
                        win_free_title_snap(w);
                    }
                    if (w->has_restore && w->rw >= 200 && w->rh >= 150) {
                        w->w = i_min(w->rw, max_w);
                        w->h = i_min(w->rh, max_h);
                        w->x = w->rx;
                        w->y = w->ry;
                    } else {
                        w->w = i_min(scale_tok_px(840), (max_w * 82) / 100);
                        w->h = i_min(scale_tok_px(560), (max_h * 82) / 100);
                        w->w = i_max(200, i_min(w->w, max_w));
                        w->h = i_max(160, i_min(w->h, max_h));
                        w->x = wa.x + (wa.w - w->w) / 2;
                        w->y = wa.y + padtop + (wa.h - padtop - padbot - w->h) / 2;
                    }
                    w->has_restore = false;
                    w->epoch++;
                    win_touch(w);
                    win_emit_state(w);
                    win_info_changed(w);
                    win_send_configure(w);
                }
            }
        }
        refit_windows_to_work_area(true);
        if (returning_desktop) {
            /* Keep the active foreground window raised and focused on top of any
             * background windows restored from Mobile/Pad mode. */
            if (prev_focus != NULL && prev_focus->used && prev_focus->mapped &&
                    (prev_focus->type == DESK_WIN_TYPE_NORMAL ||
                     prev_focus->type == DESK_WIN_TYPE_DIALOG)) {
                win_raise(prev_focus);
                set_focus(prev_focus);
            } else if (g_focus_win == NULL) {
                focus_next();
            }
        }
        update_window_lifecycles(DESK_LIFECYCLE_REASON_FOCUS);
        damage_all();
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_MIN_TARGET: {
        if (!conn_is_shell(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_win_set_min_target_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_min_target_t* r = (const desk_req_win_set_min_target_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL)
            return DESK_ERR_NOSUCH;
        if (r->rect.w > 0 && r->rect.h > 0) {
            w->has_min_target = true;
            w->min_target = r->rect;
            if (w->state == DESK_WIN_STATE_MINIMIZED)
                w->anim.genie_dst = r->rect;
        } else {
            w->has_min_target = false;
            memset(&w->min_target, 0, sizeof(w->min_target));
        }
        return DESK_OK;
    }
    case DESK_REQ_SET_DISPLAY_POWER: {
        if (!conn_is_shell(c) && !conn_is_privileged(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_set_display_power_t))
            return DESK_ERR_INVAL;
        const desk_req_set_display_power_t* r = (const desk_req_set_display_power_t*)p;
        if (r->display_index != 0)
            return DESK_ERR_NOSUCH;
        if (r->power_state > DESK_POWER_OFF)
            return DESK_ERR_INVAL;
        set_display_power(r->power_state, 0);
        return DESK_OK;
    }
    case DESK_REQ_GET_DISPLAY: {
        if (plen < sizeof(desk_req_get_display_t) || rep_cap < sizeof(desk_display_t))
            return DESK_ERR_INVAL;
        const desk_req_get_display_t* r = (const desk_req_get_display_t*)p;
        if (r->index != 0)
            return DESK_ERR_NOSUCH;
        fill_display_desc((desk_display_t*)rep);
        *rep_len = sizeof(desk_display_t);
        return DESK_OK;
    }
    case DESK_REQ_DISCONNECT:
        return DESK_OK;
    case DESK_REQ_SET_DISPLAY_CONFIG: {
        if (!conn_can(c, DESK_CAP_DISPLAY_HOTPLUG))
            return DESK_ERR_NOTSUP;
        if (!conn_is_shell(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_set_display_config_t))
            return DESK_ERR_INVAL;
        const desk_req_set_display_config_t* r = (const desk_req_set_display_config_t*)p;
        if (r->display_index != 0)
            return DESK_ERR_NOSUCH;
        uint32_t changed = 0;
        if ((r->change_mask & DESK_DISPLAY_CHG_ROTATION) != 0) {
            if (r->rotation > DESK_ROTATE_270)
                return DESK_ERR_INVAL;
            if (g_rotation != r->rotation) {
                pthread_mutex_unlock(&g_lock);
                pthread_mutex_lock(&g_fb_lock);
                pthread_mutex_lock(&g_lock);
                g_rotation = r->rotation;
                if (g_phys_w > 0 && g_phys_h > 0) {
                    if (g_rotation == DESK_ROTATE_90 || g_rotation == DESK_ROTATE_270) {
                        g_w = g_phys_h;
                        g_h = g_phys_w;
                    } else {
                        g_w = g_phys_w;
                        g_h = g_phys_h;
                    }
                    init_fb_buffers();
                    desk_shape_safe_rect(&g_shape, g_w, g_h, &g_safe);
                    shape_spans_init();
                    set_clip(0, 0, g_w, g_h);
                }
                pthread_mutex_unlock(&g_fb_lock);
                if (g_phys_w > 0 && g_phys_h > 0) {
                    g_ptr_x = i_clamp(g_ptr_x, 0, g_w - 1);
                    g_ptr_y = i_clamp(g_ptr_y, 0, g_h - 1);
                    refit_windows_to_work_area(true);
                }
                changed |= DESK_DISPLAY_CHG_ROTATION | DESK_DISPLAY_CHG_MODE;
            }
        }
        if ((r->change_mask & DESK_DISPLAY_CHG_SCALE) != 0) {
            if (r->scale < 250u || r->scale > 8000u)
                return DESK_ERR_INVAL;
            if (g_scale != r->scale) {
                g_scale = r->scale;
                theme_apply_tokens();
                for (int i = 0; i < MAX_WINDOWS; i++) {
                    if (g_srv.wins[i].used)
                        win_free_title_snap(&g_srv.wins[i]);
                }
                changed |= DESK_DISPLAY_CHG_SCALE;
            }
        }
        if (changed != 0) {
            broadcast_display_changed(changed);
            damage_all();
        }
        return DESK_OK;
    }
    case DESK_REQ_SET_DISPLAY_MODE: {
        if (!conn_is_shell(c) && !conn_is_privileged(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_set_display_mode_t))
            return DESK_ERR_INVAL;
        const desk_req_set_display_mode_t* r = (const desk_req_set_display_mode_t*)p;
        if (r->display_index != 0)
            return DESK_ERR_NOSUCH;
        return apply_display_mode(r->width, r->height);
    }

    case DESK_REQ_SURFACE_CREATE: {
        if (plen < sizeof(desk_req_surface_create_t) ||
                rep_cap < sizeof(desk_rep_surface_create_t))
            return DESK_ERR_INVAL;
        const desk_req_surface_create_t* r = (const desk_req_surface_create_t*)p;
        if (r->width < DESK_MIN_SURFACE_SIDE || r->height < DESK_MIN_SURFACE_SIDE ||
                r->width > DESK_MAX_SURFACE_SIDE || r->height > DESK_MAX_SURFACE_SIDE)
            return DESK_ERR_INVAL;
        uint32_t fmt = (r->format == 0u) ? DESK_FORMAT_ARGB8888 : r->format;
        if (fmt != DESK_FORMAT_ARGB8888 && fmt != DESK_FORMAT_NV12)
            return DESK_ERR_NOTSUP;
        if (fmt == DESK_FORMAT_NV12 && ((r->width & 1u) != 0u || (r->height & 1u) != 0u))
            return DESK_ERR_INVAL;
        if (count_surfaces(c) >= DESK_MAX_SURFACES)
            return DESK_ERR_LIMIT;
        uint32_t stride = (fmt == DESK_FORMAT_NV12) ? r->width : (r->width * 4u);
        uint64_t bytes64 = (fmt == DESK_FORMAT_NV12)
                ? ((uint64_t)r->width * (uint64_t)r->height * 3u / 2u)
                : ((uint64_t)r->width * (uint64_t)r->height * 4u);
        if (bytes64 == 0 || bytes64 > (uint64_t)0x7FFFFFFF)
            return DESK_ERR_TOOBIG;
        int slot = -1;
        for (int i = 0; i < MAX_SURFACES; i++)
            if (!g_srv.surfaces[i].used) { slot = i; break; }
        if (slot < 0)
            return DESK_ERR_LIMIT;

        bool want_dbl = (r->flags & DESK_SURFACE_FLAG_DOUBLE_BUFFER) != 0;
        /* Only allocate uncached GPU DMA SHM when real hardware G2D blits are
         * supported (g_gpu_version > 0); on CPU-composited targets (QEMU virt
         * software g2dd), cached normal SHM is 5-10x faster for CPU reads. */
        bool want_dma = (r->flags & DESK_SURFACE_FLAG_GPU_DMA) != 0 &&
                g_g2d_available && g_g2d_blit_supported;
        int32_t shm_id = -1, back_shm_id = -1;
        void* map = NULL;
        void* back_map = NULL;
        ewokos_addr_t phy0 = 0, phy1 = 0;
        bool gpu_dma = false;

        if (want_dma) {
            int tmp_id = -1;
            uint32_t* tmp_px = NULL;
            if (g2d_shm_alloc_phy((uint32_t)bytes64, &tmp_id, &tmp_px, &phy0) == G2D_OK &&
                    tmp_id > 0 && tmp_px != NULL) {
                shm_id = tmp_id;
                map = tmp_px;
                gpu_dma = true;
            }
        }
        if (map == NULL) {
            shm_id = shm_alloc((uint32_t)bytes64);
            if (shm_id <= 0)
                return DESK_ERR_NOMEM;
            map = shmat(shm_id, 0, 0);
            if (map == NULL || map == (void*)-1) {
                shmctl(shm_id, IPC_RMID, NULL);
                return DESK_ERR_NOMEM;
            }
        }
        memset(map, 0, (size_t)bytes64);

        if (want_dbl) {
            if (gpu_dma) {
                int tmp_id = -1;
                uint32_t* tmp_px = NULL;
                if (g2d_shm_alloc_phy((uint32_t)bytes64, &tmp_id, &tmp_px, &phy1) == G2D_OK &&
                        tmp_id > 0 && tmp_px != NULL) {
                    back_shm_id = tmp_id;
                    back_map = tmp_px;
                }
            }
            if (back_map == NULL) {
                back_shm_id = shm_alloc((uint32_t)bytes64);
                if (back_shm_id > 0) {
                    back_map = shmat(back_shm_id, 0, 0);
                    if (back_map == NULL || back_map == (void*)-1) {
                        shmctl(back_shm_id, IPC_RMID, NULL);
                        back_shm_id = -1;
                        back_map = NULL;
                    }
                }
            }
            if (back_map != NULL) {
                memset(back_map, 0, (size_t)bytes64);
            } else {
                want_dbl = false;
            }
        }

        surface_t* s = &g_srv.surfaces[slot];
        memset(s, 0, sizeof(*s));
        s->used = true;
        s->conn = c;
        s->id = ++g_srv.next_surface_id;
        s->w = r->width;
        s->h = r->height;
        s->stride = stride;
        s->format = fmt;
        s->flags = (r->flags & (DESK_SURFACE_FLAG_OPAQUE | DESK_SURFACE_FLAG_ALPHA | DESK_SURFACE_FLAG_NO_SNAPSHOT));
        if (want_dbl) s->flags |= DESK_SURFACE_FLAG_DOUBLE_BUFFER;
        if (gpu_dma) s->flags |= DESK_SURFACE_FLAG_GPU_DMA;
        s->shm_id = shm_id;
        s->px = (uint32_t*)map;
        s->back_shm_id = back_shm_id;
        s->back_px = (uint32_t*)back_map;
        s->front_idx = 0;
        s->double_buffered = want_dbl;
        s->phy_addr[0] = phy0;
        s->phy_addr[1] = phy1;
        s->gpu_dma = gpu_dma;
        s->snap_shm_id = -1;
        s->snap = NULL;
        s->snap_valid = false;
        s->committed = false;
        s->bound_win = -1;
        s->bound_subsurf = -1;
        desk_rep_surface_create_t* out = (desk_rep_surface_create_t*)rep;
        memset(out, 0, sizeof(*out));
        out->desc.width = s->w;
        out->desc.height = s->h;
        out->desc.format = s->format;
        out->desc.flags = s->flags;
        out->desc.stride = s->stride;
        out->desc.shm_id = s->shm_id;
        out->desc.reserved[0] = (uint32_t)s->back_shm_id;
        out->desc.reserved[1] = gpu_dma ? 1u : 0u;
        out->surface_id = s->id;
        *rep_len = sizeof(*out);
        return DESK_OK;
    }
    case DESK_REQ_SURFACE_DESTROY: {
        if (plen < sizeof(desk_req_surface_destroy_t))
            return DESK_ERR_INVAL;
        const desk_req_surface_destroy_t* r = (const desk_req_surface_destroy_t*)p;
        surface_t* s = find_surface(r->surface_id);
        if (s == NULL || s->conn != c)
            return DESK_ERR_NOSUCH;
        destroy_surface(s);
        return DESK_OK;
    }
    case DESK_REQ_SURFACE_COMMIT: {
        if (plen < sizeof(desk_req_surface_commit_t))
            return DESK_ERR_INVAL;
        const desk_req_surface_commit_t* r = (const desk_req_surface_commit_t*)p;
        if (r->damage_count > DESK_DAMAGE_MAX)
            return DESK_ERR_INVAL;
        surface_t* s = find_surface(r->surface_id);
        if (s == NULL || s->conn != c)
            return DESK_ERR_NOSUCH;
        if (s->double_buffered && s->back_px != NULL) {
            /* Zero-copy swapchain flip: client committed buffer 0 or 1. */
            s->front_idx = (r->reserved & 1u);
        } else if ((s->flags & DESK_SURFACE_FLAG_NO_SNAPSHOT) == 0u) {
            /* Snapshot single-buffered surface before composing. A covered
             * window is not composed, so it keeps no snapshot (up to 22 MiB). */
            if (win_is_covered(win_for_surface(s->id)))
                surface_drop_snapshot(s);
            else
                surface_snapshot(s);
        }
        s->committed = true;
        s->pending_frame = true;
        s->pending_frame_id = r->frame_id;
        g_frames_pending = true;
        wake_compositor_locked();
        win_t* w = win_for_surface(s->id);
        if (w != NULL) {
            win_free_resize_snap(w);
            if (w->type == DESK_WIN_TYPE_DESKTOP) {
                g_wp_gen++;
                desk_fx_wp_invalidate();
            }
            w->has_committed = true;
            if (w->mapped && w->pending_genie_in) {
                w->pending_genie_in = false;
                w->pending_open_anim = false;
                win_start_genie_restore(w);
                damage_win(w);
            } else if (w->mapped && w->pending_open_anim) {
                w->pending_open_anim = false;
                w->title_snap_key = 0;
                if (w->type == DESK_WIN_TYPE_NOTIFICATION &&
                        strcmp(w->title, "virtual-keyboard") == 0) {
                    int32_t from_ty = (g_h > w->y) ? (g_h - w->y) : (w->h + 20);
                    desk_anim_start_slide_in(&w->anim, from_ty, 240u, kernel_tic_ms(0));
                } else {
                    desk_anim_start_open(&w->anim, 220u, kernel_tic_ms(0));
                }
                damage_win(w);
            } else if (w->mapped && w->state != DESK_WIN_STATE_MINIMIZED &&
                    !win_is_fully_occluded(w)) {
                if (!desk_anim_is_identity(&w->anim)) {
                    damage_win(w);
                } else {
                    bool is_hud = (w->type == DESK_WIN_TYPE_PANEL &&
                            (strcmp(w->title, "menubar") == 0 ||
                             strcmp(w->title, "mobile-statusbar") == 0));
                    if (r->damage_count == 0) {
                        if (is_hud)
                            damage_rect_hud(w->x, w->y, w->w, w->h);
                        else
                            damage_rect(w->x, w->y, w->w, w->h);
                    } else {
                        for (uint32_t i = 0; i < r->damage_count; i++) {
                            const desk_rect_t* d = &r->damage[i];
                            if (is_hud)
                                damage_rect_hud(w->x + d->x, w->y + d->y, d->w, d->h);
                            else
                                damage_rect(w->x + d->x, w->y + d->y, d->w, d->h);
                        }
                    }
                }
            }
        } else {
            subsurface_t* ss = subsurface_for_surface(s->id);
            if (ss != NULL && (ss->flags & DESK_SUBSURF_FLAG_VISIBLE) != 0) {
                win_t* pw = find_win(ss->parent_win_id);
                if (pw != NULL && pw->mapped && pw->state != DESK_WIN_STATE_MINIMIZED &&
                        !win_is_fully_occluded(pw)) {
                    damage_rect(pw->x + ss->x, pw->y + ss->y,
                            (int32_t)ss->w, (int32_t)ss->h);
                }
            }
        }
        return DESK_OK;
    }

    case DESK_REQ_SUBSURFACE_CREATE: {
        if (plen < sizeof(desk_req_subsurface_create_t) ||
                rep_cap < sizeof(desk_rep_subsurface_create_t))
            return DESK_ERR_INVAL;
        const desk_req_subsurface_create_t* r = (const desk_req_subsurface_create_t*)p;
        win_t* pw = find_win(r->parent_win_id);
        if (pw == NULL)
            return DESK_ERR_NOSUCH;
        surface_t* s = find_surface(r->surface_id);
        if (s == NULL || s->conn != c)
            return DESK_ERR_NOSUCH;
        if ((s->bound_win > 0 && find_win(s->bound_win) != NULL) ||
                (s->bound_subsurf > 0 && find_subsurface(s->bound_subsurf) != NULL))
            return DESK_ERR_BUSY;
        int slot = -1;
        for (int i = 0; i < MAX_SUBSURFACES; i++)
            if (!g_srv.subsurfaces[i].used) { slot = i; break; }
        if (slot < 0)
            return DESK_ERR_LIMIT;
        subsurface_t* ss = &g_srv.subsurfaces[slot];
        memset(ss, 0, sizeof(*ss));
        ss->used = true;
        ss->conn = c;
        ss->id = ++g_srv.next_subsurf_id;
        ss->parent_win_id = pw->id;
        ss->surface_id = s->id;
        ss->x = r->x;
        ss->y = r->y;
        ss->w = (r->width > 0) ? r->width : s->w;
        ss->h = (r->height > 0) ? r->height : s->h;
        ss->z_order = r->z_order;
        ss->flags = r->flags;
        s->bound_subsurf = ss->id;
        if (pw->mapped && (ss->flags & DESK_SUBSURF_FLAG_VISIBLE) != 0)
            damage_rect(pw->x + ss->x, pw->y + ss->y, (int32_t)ss->w, (int32_t)ss->h);
        desk_rep_subsurface_create_t* out = (desk_rep_subsurface_create_t*)rep;
        out->subsurf_id = ss->id;
        out->reserved = 0;
        *rep_len = sizeof(*out);
        return DESK_OK;
    }
    case DESK_REQ_SUBSURFACE_DESTROY: {
        if (plen < sizeof(desk_req_subsurface_destroy_t))
            return DESK_ERR_INVAL;
        const desk_req_subsurface_destroy_t* r = (const desk_req_subsurface_destroy_t*)p;
        subsurface_t* ss = find_subsurface(r->subsurf_id);
        if (ss == NULL || ss->conn != c)
            return DESK_ERR_NOSUCH;
        destroy_subsurface(ss);
        return DESK_OK;
    }
    case DESK_REQ_SUBSURFACE_SET_RECT: {
        if (plen < sizeof(desk_req_subsurface_set_rect_t))
            return DESK_ERR_INVAL;
        const desk_req_subsurface_set_rect_t* r = (const desk_req_subsurface_set_rect_t*)p;
        subsurface_t* ss = find_subsurface(r->subsurf_id);
        if (ss == NULL || ss->conn != c)
            return DESK_ERR_NOSUCH;
        win_t* pw = find_win(ss->parent_win_id);
        if (pw != NULL && pw->mapped)
            damage_rect(pw->x + ss->x, pw->y + ss->y, (int32_t)ss->w, (int32_t)ss->h);
        ss->x = r->x;
        ss->y = r->y;
        if (r->width > 0) ss->w = r->width;
        if (r->height > 0) ss->h = r->height;
        ss->flags = r->flags;
        if (pw != NULL && pw->mapped)
            damage_rect(pw->x + ss->x, pw->y + ss->y, (int32_t)ss->w, (int32_t)ss->h);
        return DESK_OK;
    }
    case DESK_REQ_SUBSURFACE_SET_SURFACE: {
        if (plen < sizeof(desk_req_subsurface_set_surface_t))
            return DESK_ERR_INVAL;
        const desk_req_subsurface_set_surface_t* r = (const desk_req_subsurface_set_surface_t*)p;
        subsurface_t* ss = find_subsurface(r->subsurf_id);
        if (ss == NULL || ss->conn != c)
            return DESK_ERR_NOSUCH;
        surface_t* ns = find_surface(r->surface_id);
        if (ns == NULL || ns->conn != c)
            return DESK_ERR_NOSUCH;
        if ((ns->bound_win > 0 && find_win(ns->bound_win) != NULL) ||
                (ns->bound_subsurf > 0 && ns->bound_subsurf != ss->id &&
                 find_subsurface(ns->bound_subsurf) != NULL))
            return DESK_ERR_BUSY;
        surface_t* os = find_surface(ss->surface_id);
        if (os != NULL && os->bound_subsurf == ss->id)
            os->bound_subsurf = -1;
        ss->surface_id = ns->id;
        ns->bound_subsurf = ss->id;
        win_t* pw = find_win(ss->parent_win_id);
        if (pw != NULL && pw->mapped)
            damage_rect(pw->x + ss->x, pw->y + ss->y, (int32_t)ss->w, (int32_t)ss->h);
        return DESK_OK;
    }
    case DESK_REQ_QUERY_GPU: {
        if (rep_cap < sizeof(desk_rep_query_gpu_t))
            return DESK_ERR_INVAL;
        desk_rep_query_gpu_t* out = (desk_rep_query_gpu_t*)rep;
        memset(out, 0, sizeof(*out));
        out->g2d_available = g_g2d_available ? 1u : 0u;
        out->gpu_version = g_gpu_version;
        out->clock_hz = g_gpu_clock_hz;
        out->pgl_3d_available = g_pgl_3d_available ? 1u : 0u;
        out->caps_mask = c->caps;
        out->max_subsurfaces = MAX_SUBSURFACES;
        out->active_subsurfaces = count_active_subsurfaces();
        out->compositor_fps = desk_fps_current();
        *rep_len = sizeof(*out);
        return DESK_OK;
    }

    case DESK_REQ_WIN_CREATE: {
        if (plen < sizeof(desk_req_win_create_t) ||
                rep_cap < sizeof(desk_win_configure_t))
            return DESK_ERR_INVAL;
        const desk_req_win_create_t* r = (const desk_req_win_create_t*)p;
        if (r->type > DESK_WIN_TYPE_WIDGET)
            return DESK_ERR_INVAL;
        if (!desk_perm_can_create_win(c->hello_ok, c->conn_flags, r->type))
            return DESK_ERR_ACCESS;
        surface_t* s = find_surface(r->surface_id);
        if (s == NULL || s->conn != c)
            return DESK_ERR_NOSUCH;
        if (s->bound_win > 0 && find_win(s->bound_win) != NULL)
            return DESK_ERR_BUSY;
        if (count_wins(c) >= DESK_MAX_WINDOWS)
            return DESK_ERR_LIMIT;
        int slot = -1;
        for (int i = 0; i < MAX_WINDOWS; i++)
            if (!g_srv.wins[i].used) { slot = i; break; }
        if (slot < 0)
            return DESK_ERR_LIMIT;
        win_t* w = &g_srv.wins[slot];
        memset(w, 0, sizeof(*w));
        w->used = true;
        w->conn = c;
        w->id = ++g_srv.next_win_id;
        w->surface_id = s->id;
        w->type = r->type;
        w->req_flags = r->flags;
        w->flags = eff_flags(r->type, r->flags);
        w->state = DESK_WIN_STATE_NORMAL;
        w->w = (int32_t)s->w;
        w->h = (int32_t)s->h;
        w->epoch = 1;
        w->acked_epoch = 1;
        w->z = ++g_srv.next_z;
        w->cursor_id = DESK_CURSOR_DEFAULT;
        desk_anim_init(&w->anim);
        copy_field(w->title, sizeof(w->title), r->title);
        copy_field(w->app_id, sizeof(w->app_id), r->app_id);
        place_new_window(w, r);
        s->bound_win = w->id;
        fill_configure(w, (desk_win_configure_t*)rep);
        *rep_len = sizeof(desk_win_configure_t);
        win_info_changed(w);
        damage_all();
        return DESK_OK;
    }
    case DESK_REQ_WIN_DESTROY: {
        if (plen < sizeof(desk_req_win_destroy_t))
            return DESK_ERR_INVAL;
        const desk_req_win_destroy_t* r = (const desk_req_win_destroy_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        destroy_window(w, true);
        return DESK_OK;
    }
    case DESK_REQ_WIN_SHOW: {
        if (plen < sizeof(desk_req_win_show_t))
            return DESK_ERR_INVAL;
        const desk_req_win_show_t* r = (const desk_req_win_show_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        bool show = r->show != DESK_WIN_SHOW_HIDE;
        bool genie_restore = (r->show == DESK_WIN_SHOW_GENIE_RESTORE);
        if (show && !w->mapped) {
            bool was_min = (w->state == DESK_WIN_STATE_MINIMIZED);
            w->mapped = true;
            w->mobile_minimized = false;
            if (was_min) {
                w->state = w->prev_state;
                if (w->state == DESK_WIN_STATE_MAXIMIZED)
                    apply_maximized_geom(w);
                else if (w->state == DESK_WIN_STATE_FULLSCREEN)
                    apply_fullscreen_geom(w);
                w->epoch++;
                win_emit_state(w);
                win_send_configure(w);
            }
            if (w->type == DESK_WIN_TYPE_NORMAL || w->type == DESK_WIN_TYPE_DIALOG) {
                win_raise(w);
                if (g_focus_win == NULL || (w->flags & DESK_WIN_FLAG_TAKE_FOCUS) != 0)
                    set_focus(w);
                if (was_min || genie_restore) {
                    const surface_t* rs = find_surface(w->surface_id);
                    if (w->has_committed && rs != NULL && rs->committed &&
                            surface_front_pixels(rs) != NULL) {
                        w->pending_open_anim = false;
                        w->pending_genie_in = false;
                        win_start_genie_restore(w);
                    } else {
                        w->pending_open_anim = false;
                        w->pending_genie_in = true;
                    }
                } else if (w->has_committed) {
                    w->title_snap_key = 0;
                    desk_anim_start_open(&w->anim, 220u, kernel_tic_ms(0));
                } else {
                    w->pending_open_anim = true;
                }
            } else if (w->type == DESK_WIN_TYPE_NOTIFICATION &&
                    strcmp(w->title, "virtual-keyboard") == 0) {
                if (w->has_committed) {
                    int32_t from_ty = (g_h > w->y) ? (g_h - w->y) : (w->h + 20);
                    desk_anim_start_slide_in(&w->anim, from_ty, 240u, kernel_tic_ms(0));
                } else {
                    w->pending_open_anim = true;
                }
            }
            if (was_min)
                update_window_lifecycles(DESK_LIFECYCLE_REASON_FOCUS);
            win_info_changed(w);
            if (w->type == DESK_WIN_TYPE_PANEL)
                refit_windows_to_work_area(false);
            damage_all();
        } else if (!show && w->mapped) {
            bool was_panel = (w->type == DESK_WIN_TYPE_PANEL);
            w->mapped = false;
            w->pending_open_anim = false;
            w->pending_genie_in = false;
            if (!desk_anim_is_genie(&w->anim)) {
                w->anim.active = false;
                w->anim.mode = DESK_ANIM_NONE;
                win_free_title_snap(w);
            }
            if (g_focus_win == w) {
                w->focused = false;
                release_lock_grab(w);
                ime_notify_inactive(w->id);
                win_send_simple(w, DESK_EVT_WIN_FOCUS_OUT, 0);
                g_focus_win = NULL;
                win_info_changed(w);
                focus_next();
            } else {
                win_info_changed(w);
            }
            if (g_widget_hover_win == w) { g_widget_hover_win = NULL; g_widget_close_hover = false; }
            if (g_widget_close_win == w) { g_widget_close_win = NULL; }
            if (was_panel)
                refit_windows_to_work_area(false);
            damage_all();
        }
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_TITLE: {
        if (plen < sizeof(desk_req_win_set_title_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_title_t* r = (const desk_req_win_set_title_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        char nt[DESK_MAX_TITLE];
        memset(nt, 0, sizeof(nt));
        copy_field(nt, sizeof(nt), r->title);
        if (strcmp(w->title, nt) != 0) {
            memcpy(w->title, nt, sizeof(w->title));
            win_touch(w);
            win_info_changed(w);
            damage_all();
        }
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_APP_ID: {
        if (plen < sizeof(desk_req_win_set_app_id_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_app_id_t* r = (const desk_req_win_set_app_id_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        char na[DESK_MAX_APP_ID];
        memset(na, 0, sizeof(na));
        copy_field(na, sizeof(na), r->app_id);
        if (strcmp(w->app_id, na) != 0) {
            memcpy(w->app_id, na, sizeof(w->app_id));
            win_touch(w);
            win_info_changed(w);
        }
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_FLAGS: {
        if (plen < sizeof(desk_req_win_set_flags_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_flags_t* r = (const desk_req_win_set_flags_t*)p;
        win_t* w = find_win(r->win_id);
        if (!conn_can_set_win_state(c, w))
            return DESK_ERR_NOSUCH;
        uint32_t nf = eff_flags(w->type, r->flags);
        w->req_flags = r->flags;
        if (nf != w->flags) {
            w->flags = nf;
            win_touch(w);
            win_info_changed(w);
            damage_all();
        }
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_STATE: {
        if (plen < sizeof(desk_req_win_set_state_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_state_t* r = (const desk_req_win_set_state_t*)p;
        if (r->state > DESK_WIN_STATE_FULLSCREEN)
            return DESK_ERR_INVAL;
        win_t* w = find_win(r->win_id);
        if (!conn_can_set_win_state(c, w))
            return DESK_ERR_NOSUCH;
        return win_change_state(w, r->state);
    }
    /* ---- v0.2 window listing / subscription / activation ---- */
    case DESK_REQ_WIN_LIST: {
        if (!conn_can(c, DESK_CAP_WIN_LIST))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_list_t) ||
                rep_cap < sizeof(desk_rep_win_list_t))
            return DESK_ERR_INVAL;
        const desk_req_win_list_t* r = (const desk_req_win_list_t*)p;
        if (r->start_index < 0)
            return DESK_ERR_INVAL;
        uint32_t maxc = desk_win_list_max_count(r->max_count);
        win_t* cand[MAX_WINDOWS];
        int n = 0;
        bool include_all = (r->filter & DESK_WIN_LIST_INCLUDE_ALL) != 0;
        for (int i = 0; i < MAX_WINDOWS; i++) {
            win_t* w = &g_srv.wins[i];
            if (!w->used)
                continue;
            if (!win_in_list_rule(w, include_all))
                continue;
            cand[n++] = w;
        }
        /* compositing order ascending: (layer, z), bottom-most first */
        for (int i = 1; i < n; i++) {
            win_t* key = cand[i];
            uint32_t klayer = win_layer(key);
            int j = i - 1;
            while (j >= 0 && (win_layer(cand[j]) > klayer ||
                    (win_layer(cand[j]) == klayer && cand[j]->z > key->z))) {
                cand[j + 1] = cand[j];
                j--;
            }
            cand[j + 1] = key;
        }
        uint32_t total = (uint32_t)n;
        uint32_t start = (uint32_t)r->start_index;
        uint32_t fit = (rep_cap - (uint32_t)sizeof(desk_rep_win_list_t)) /
                (uint32_t)sizeof(desk_win_info_t);
        uint32_t cnt = 0;
        if (start < total) {
            uint32_t avail = total - start;
            cnt = avail < maxc ? avail : maxc;
            if (cnt > fit)
                cnt = fit;
        }
        desk_rep_win_list_t* out = (desk_rep_win_list_t*)rep;
        memset(out, 0, sizeof(*out));
        out->total = total;
        out->count = cnt;
        desk_win_info_t* infos = (desk_win_info_t*)(rep + sizeof(*out));
        for (uint32_t i = 0; i < cnt; i++)
            fill_win_info(cand[start + i], &infos[i]);
        *rep_len = (uint32_t)sizeof(*out) +
                cnt * (uint32_t)sizeof(desk_win_info_t);
        *rep_flags = DESK_MSG_FLAG_VARIABLE;
        return DESK_OK;
    }
    case DESK_REQ_WIN_SUBSCRIBE: {
        if (!conn_can(c, DESK_CAP_WIN_SUBSCRIBE))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_subscribe_t))
            return DESK_ERR_INVAL;
        const desk_req_win_subscribe_t* r = (const desk_req_win_subscribe_t*)p;
        if (r->enable) {
            c->subscribed = true;
            c->sub_filter = r->filter;
            win_info_sync_vis();
            /* snapshot marker first; the client then pulls the full list */
            desk_evt_win_info_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.kind = DESK_WIN_INFO_SNAPSHOT;
            conn_push_event(c, DESK_EVT_WIN_INFO, &ev, sizeof(ev), 0);
        } else {
            c->subscribed = false;
            c->sub_filter = 0;
        }
        return DESK_OK;
    }
    case DESK_REQ_WIN_GET_TEXT: {
        if (!conn_can(c, DESK_CAP_WIN_LIST))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_get_text_t) ||
                rep_cap < sizeof(desk_rep_win_text_t))
            return DESK_ERR_INVAL;
        const desk_req_win_get_text_t* r = (const desk_req_win_get_text_t*)p;
        if (r->field > 1u)
            return DESK_ERR_INVAL;
        win_t* w = find_win(r->win_id);
        if (w == NULL)
            return DESK_ERR_NOSUCH;
        const char* src = (r->field == 0u) ? w->title : w->app_id;
        uint32_t len = (uint32_t)strlen(src);
        uint32_t maxlen = rep_cap - (uint32_t)sizeof(desk_rep_win_text_t);
        if (len > maxlen)
            len = desk_utf8_truncate_len(src, maxlen);
        desk_rep_win_text_t* out = (desk_rep_win_text_t*)rep;
        out->len = len;
        out->reserved = 0;
        if (len > 0)
            memcpy(rep + sizeof(*out), src, len);
        *rep_len = (uint32_t)sizeof(*out) + len;
        *rep_flags = DESK_MSG_FLAG_VARIABLE;
        return DESK_OK;
    }
    case DESK_REQ_WIN_ACTIVATE: {
        if (!conn_can(c, DESK_CAP_WIN_ACTIVATE))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_activate_t))
            return DESK_ERR_INVAL;
        const desk_req_win_activate_t* r = (const desk_req_win_activate_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL)
            return DESK_ERR_NOSUCH;
        /* Only ordinary application windows may be activated; PANEL/DESKTOP/
         * POPUP/TOOLTIP/NOTIFICATION are owned/stacked by the shell (use
         * WIN_RAISE for those). */
        if (w->type != DESK_WIN_TYPE_NORMAL && w->type != DESK_WIN_TYPE_DIALOG)
            return DESK_ERR_INVAL;
        if (w->state == DESK_WIN_STATE_MINIMIZED)
            win_change_state(w, DESK_WIN_STATE_NORMAL);
        bool remapped = !w->mapped;
        if (remapped)
            w->mapped = true; /* hidden via WIN_SHOW(0): re-map it */
        win_raise(w);
        if (remapped) {
            win_info_changed(w);
            damage_win(w);
        }
        if (w->mapped && (w->flags & DESK_WIN_FLAG_NO_FOCUS) == 0 &&
                (w->type == DESK_WIN_TYPE_NORMAL || w->type == DESK_WIN_TYPE_DIALOG))
            set_focus(w);
        return DESK_OK;
    }
    case DESK_REQ_WIN_REQUEST_CLOSE: {
        if (!conn_can(c, DESK_CAP_WIN_REQUEST_CLOSE))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_request_close_t))
            return DESK_ERR_INVAL;
        const desk_req_win_request_close_t* r = (const desk_req_win_request_close_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL)
            return DESK_ERR_NOSUCH;
        if (!conn_can_set_win_state(c, w))
            return DESK_ERR_ACCESS;
        win_send_simple(w, DESK_EVT_WIN_CLOSE, r->reason != 0 ? r->reason : DESK_WIN_CLOSE_WM);
        return DESK_OK;
    }
    /* ---- v1.0 Shell/WM, CSD & parent hierarchy ---- */
    case DESK_REQ_WIN_SET_GEOMETRY: {
        if (!conn_can(c, DESK_CAP_SHELL_WM))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_set_geometry_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_geometry_t* r = (const desk_req_win_set_geometry_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL)
            return DESK_ERR_NOSUCH;
        bool allowed = false;
        if (conn_is_shell(c) &&
                (w->type == DESK_WIN_TYPE_NORMAL || w->type == DESK_WIN_TYPE_DIALOG)) {
            allowed = true;
        } else if (w->conn == c &&
                ((w->type == DESK_WIN_TYPE_DESKTOP) ||
                 ((w->flags & DESK_WIN_FLAG_POSITION_FIXED) != 0 &&
                  (w->type == DESK_WIN_TYPE_PANEL || w->type == DESK_WIN_TYPE_POPUP ||
                   w->type == DESK_WIN_TYPE_TOOLTIP || w->type == DESK_WIN_TYPE_WIDGET ||
                   w->type == DESK_WIN_TYPE_NOTIFICATION)))) {
            allowed = true;
        }
        if (!allowed)
            return DESK_ERR_ACCESS;
        int32_t nw = r->width > 0 ? r->width : w->w;
        int32_t nh = r->height > 0 ? r->height : w->h;
        if (nw < (int32_t)DESK_MIN_SURFACE_SIDE || nh < (int32_t)DESK_MIN_SURFACE_SIDE ||
                nw > (int32_t)DESK_MAX_SURFACE_SIDE || nh > (int32_t)DESK_MAX_SURFACE_SIDE)
            return DESK_ERR_INVAL;
        if (w->x != r->x || w->y != r->y || w->w != nw || w->h != nh) {
            if (g_dragging && g_drag_win == w && g_drag_drawn_valid) {
                damage_rect(g_drag_drawn_rect.x, g_drag_drawn_rect.y,
                        g_drag_drawn_rect.w, g_drag_drawn_rect.h);
            }
            damage_win(w);
            w->x = r->x;
            w->y = r->y;
            w->w = nw;
            w->h = nh;
            win_touch(w);
            win_info_changed(w);
            damage_win(w);
            if (g_dragging && g_drag_win == w) {
                win_extent(w, &g_drag_drawn_rect);
                g_drag_drawn_valid = true;
                g_drag_dirty = false;
            }
            if (w->type == DESK_WIN_TYPE_PANEL)
                refit_windows_to_work_area(false);
        }
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_STRUT: {
        if (!conn_can(c, DESK_CAP_SHELL_WM))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_set_strut_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_strut_t* r = (const desk_req_win_set_strut_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        if (w->type != DESK_WIN_TYPE_PANEL)
            return DESK_ERR_INVAL;
        if (r->edge != DESK_EDGE_NONE && r->edge != DESK_EDGE_TOP &&
                r->edge != DESK_EDGE_BOTTOM && r->edge != DESK_EDGE_LEFT &&
                r->edge != DESK_EDGE_RIGHT)
            return DESK_ERR_INVAL;
        if (r->size < 0)
            return DESK_ERR_INVAL;
        w->strut_edge = (r->size == 0) ? DESK_EDGE_NONE : r->edge;
        w->strut_size = (w->strut_edge == DESK_EDGE_NONE) ? 0 : r->size;
        refit_windows_to_work_area(false);
        damage_all();
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_PARENT: {
        if (!conn_can(c, DESK_CAP_WIN_PARENT))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_set_parent_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_parent_t* r = (const desk_req_win_set_parent_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || (!conn_can_set_win_state(c, w)))
            return DESK_ERR_NOSUCH;
        if (r->parent_win_id <= 0) {
            w->parent_id = 0;
            w->parent_flags = 0;
            return DESK_OK;
        }
        win_t* parent = find_win(r->parent_win_id);
        if (parent == NULL)
            return DESK_ERR_NOSUCH;
        if (parent->id == w->id || win_is_ancestor(w->id, parent->id))
            return DESK_ERR_INVAL;
        w->parent_id = parent->id;
        w->parent_flags = r->flags & DESK_PARENT_MODAL;
        if (w->mapped && parent->mapped)
            win_raise(parent);
        if ((w->parent_flags & DESK_PARENT_MODAL) != 0 && g_focus_win == parent)
            set_focus(w);
        return DESK_OK;
    }
    case DESK_REQ_WIN_INTERACTIVE_MOVE: {
        if (!conn_can(c, DESK_CAP_CSD_INTERACTIVE))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_interactive_move_t))
            return DESK_ERR_INVAL;
        const desk_req_win_interactive_move_t* r = (const desk_req_win_interactive_move_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        if (!w->mapped || w->state == DESK_WIN_STATE_MINIMIZED ||
                w->state == DESK_WIN_STATE_FULLSCREEN)
            return DESK_ERR_STATE;
        if ((g_buttons & DESK_BTN_LEFT) == 0 && g_touch_primary_slot < 0)
            return DESK_ERR_STATE;
        g_resizing = false;
        g_resize_win = NULL;
        g_resize_edges = 0;
        g_wm_button_down = true;
        g_dragging = true;
        g_drag_win = w;
        win_extent(w, &g_drag_drawn_rect);
        g_drag_drawn_valid = true;
        g_drag_dirty = false;
        if ((g_buttons & DESK_BTN_LEFT) == 0 && g_touch_primary_slot >= 0) {
            touch_slot_t* ts = &g_touch_slots[g_touch_primary_slot];
            if (ts->active) {
                g_ptr_x = ts->x;
                g_ptr_y = ts->y;
            }
        }
        g_drag_dx = g_ptr_x - w->x;
        g_drag_dy = g_ptr_y - w->y;
        g_drag_from_max = (w->state == DESK_WIN_STATE_MAXIMIZED);
        if (g_drag_from_max) {
            g_drag_max_outer_w = w->w + (is_decorated(w) ? 2 * WIN_BORDER : 0);
            g_drag_max_offx = i_clamp(g_ptr_x - w->x, 0, i_max(0, g_drag_max_outer_w - 1));
            g_drag_max_offy = 0;
        }
        win_raise(w);
        if (win_has_widget_bar(w))
            damage_widget_bar(w);
        return DESK_OK;
    }
    case DESK_REQ_WIN_INTERACTIVE_RESIZE: {
        if (!conn_can(c, DESK_CAP_CSD_INTERACTIVE))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_win_interactive_resize_t))
            return DESK_ERR_INVAL;
        const desk_req_win_interactive_resize_t* r = (const desk_req_win_interactive_resize_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        uint32_t edges = r->edges & (DESK_EDGE_TOP | DESK_EDGE_BOTTOM |
                DESK_EDGE_LEFT | DESK_EDGE_RIGHT);
        if (edges == 0 || ((edges & (DESK_EDGE_LEFT | DESK_EDGE_RIGHT)) ==
                (DESK_EDGE_LEFT | DESK_EDGE_RIGHT)) ||
                ((edges & (DESK_EDGE_TOP | DESK_EDGE_BOTTOM)) ==
                (DESK_EDGE_TOP | DESK_EDGE_BOTTOM)))
            return DESK_ERR_INVAL;
        if (!w->mapped || w->state != DESK_WIN_STATE_NORMAL ||
                (w->flags & DESK_WIN_FLAG_RESIZABLE) == 0)
            return DESK_ERR_STATE;
        if ((g_buttons & DESK_BTN_LEFT) == 0 && g_touch_primary_slot < 0)
            return DESK_ERR_STATE;
        g_dragging = false;
        g_drag_win = NULL;
        g_wm_button_down = true;
        g_resizing = true;
        g_resize_win = w;
        g_resize_edges = edges;
        g_resize_start_x = g_ptr_x;
        g_resize_start_y = g_ptr_y;
        g_resize_orig_x = w->x;
        g_resize_orig_y = w->y;
        g_resize_orig_w = w->w;
        g_resize_orig_h = w->h;
        g_last_resize_cfg_ms = 0;
        win_raise(w);
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_SURFACE: {
        if (plen < sizeof(desk_req_win_set_surface_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_surface_t* r = (const desk_req_win_set_surface_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        /* Explicit detach (`surface_id == 0`): release the pixel backing while
         * preserving window geometry, z-order, state, title, and WM list entry
         * so background/minimized clients can reclaim large SHM framebuffers. */
        if (r->surface_id == 0) {
            surface_t* old = find_surface(w->surface_id);
            win_free_resize_snap(w);
            w->detached_opaque = (old != NULL && (old->flags & DESK_SURFACE_FLAG_OPAQUE) != 0);
            if (old != NULL && old->bound_win == w->id)
                old->bound_win = -1;
            w->surface_id = -1;
            if (w->mapped && w->state != DESK_WIN_STATE_MINIMIZED &&
                    !win_is_fully_occluded(w)) {
                damage_all();
            }
            return DESK_OK;
        }
        surface_t* ns = find_surface(r->surface_id);
        if (ns == NULL || ns->conn != c)
            return DESK_ERR_NOSUCH;
        if (ns->bound_win > 0 && ns->bound_win != w->id)
            return DESK_ERR_BUSY;
        surface_t* old = find_surface(w->surface_id);
        if (old != NULL && old != ns && w->mapped && !ns->committed) {
            if (old->committed)
                win_capture_resize_snap(w, old);
        } else if (ns->committed) {
            win_free_resize_snap(w);
        }
        if (old != NULL && old->bound_win == w->id)
            old->bound_win = -1;
        ns->bound_win = w->id;
        w->surface_id = ns->id;
        w->detached_opaque = false;
        /* v0.1 §3.4: the client never dictates window geometry. Keep the
         * expected size unless it is still 0 (unconfigured); the next
         * configure re-states the expected geometry. */
        if (w->w == 0 || w->h == 0) {
            w->w = (int32_t)ns->w;
            w->h = (int32_t)ns->h;
        }
        if ((int32_t)ns->w != w->w || (int32_t)ns->h != w->h) {
            win_touch(w);
        } else {
            w->epoch++;
        }
        win_info_changed(w);
        /* If a deferred Genie-in restore was waiting for a surface to re-attach
         * and the newly bound surface already has committed pixels, launch the
         * Genie animation immediately; otherwise SURFACE_COMMIT will launch it. */
        if (w->mapped && w->pending_genie_in && ns->committed &&
                surface_front_pixels(ns) != NULL) {
            w->pending_genie_in = false;
            w->pending_open_anim = false;
            win_start_genie_restore(w);
            damage_win(w);
        } else if (ns->committed || old != NULL) {
            /* Avoid flashing an uncommitted buffer when re-attaching after a
             * background SHM reclaim; the immediately following SURFACE_COMMIT
             * will damage the window once painted pixels are ready. */
            damage_all();
        }
        return DESK_OK;
    }
    case DESK_REQ_WIN_RAISE: {
        if (plen < sizeof(desk_req_win_raise_t))
            return DESK_ERR_INVAL;
        const desk_req_win_raise_t* r = (const desk_req_win_raise_t*)p;
        win_t* w = find_win(r->win_id);
        if (!conn_can_set_win_state(c, w))
            return DESK_ERR_NOSUCH;
        win_raise(w);
        return DESK_OK;
    }
    case DESK_REQ_WIN_REQUEST_FOCUS: {
        if (plen < sizeof(desk_req_win_request_focus_t))
            return DESK_ERR_INVAL;
        const desk_req_win_request_focus_t* r = (const desk_req_win_request_focus_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        if ((w->flags & DESK_WIN_FLAG_NO_FOCUS) == 0 && w->mapped)
            set_focus(w);
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_CURSOR: {
        if (plen < sizeof(desk_req_win_set_cursor_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_cursor_t* r = (const desk_req_win_set_cursor_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        w->cursor_id = r->cursor_id;
        return DESK_OK;
    }

    case DESK_REQ_POINTER_GRAB: {
        if (plen < sizeof(desk_req_pointer_grab_t))
            return DESK_ERR_INVAL;
        const desk_req_pointer_grab_t* r = (const desk_req_pointer_grab_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        if (r->enable) {
            if (!w->mapped) return DESK_ERR_STATE;
            g_grab_win = w;
        } else if (g_grab_win == w) {
            g_grab_win = NULL;
        }
        pointer_update_hover(false, g_ptr_x, g_ptr_y, 0, 0);
        damage_all();
        return DESK_OK;
    }
    case DESK_REQ_POINTER_LOCK: {
        if (plen < sizeof(desk_req_pointer_lock_t))
            return DESK_ERR_INVAL;
        const desk_req_pointer_lock_t* r = (const desk_req_pointer_lock_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        if (r->enable) {
            if (!w->mapped) return DESK_ERR_STATE;
            g_lock_win = w;
            g_ptr_x = i_clamp(g_ptr_x, w->x, i_max(w->x, w->x + w->w - 1));
            g_ptr_y = i_clamp(g_ptr_y, w->y, i_max(w->y, w->y + w->h - 1));
        } else if (g_lock_win == w) {
            g_lock_win = NULL;
        }
        pointer_update_hover(false, g_ptr_x, g_ptr_y, 0, 0);
        damage_all();
        return DESK_OK;
    }
    case DESK_REQ_POINTER_WARP: {
        if (plen < sizeof(desk_req_pointer_warp_t))
            return DESK_ERR_INVAL;
        const desk_req_pointer_warp_t* r = (const desk_req_pointer_warp_t*)p;
        if (g_lock_win != NULL)
            return DESK_ERR_ACCESS;
        int32_t nx = i_clamp(r->x, 0, g_w - 1);
        int32_t ny = i_clamp(r->y, 0, g_h - 1);
        bool moved = (nx != g_ptr_x || ny != g_ptr_y);
        g_ptr_x = nx;
        g_ptr_y = ny;
        pointer_update_hover(moved, nx, ny, 0, 0);
        damage_all();
        return DESK_OK;
    }
    case DESK_REQ_KEY_GRAB: {
        if (!conn_can(c, DESK_CAP_GLOBAL_GRAB))
            return DESK_ERR_NOTSUP;
        if (!conn_is_shell(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_key_grab_t))
            return DESK_ERR_INVAL;
        const desk_req_key_grab_t* r = (const desk_req_key_grab_t*)p;
        uint32_t mods = r->modifiers & (DESK_MOD_SHIFT | DESK_MOD_CTRL | DESK_MOD_ALT | DESK_MOD_META);
        if (r->keycode == 0)
            return DESK_ERR_INVAL;
        if (!r->enable) {
            for (int i = 0; i < DESK_MAX_KEY_GRABS; i++) {
                if (g_key_grabs[i].used && g_key_grabs[i].conn == c &&
                        g_key_grabs[i].keycode == r->keycode &&
                        g_key_grabs[i].modifiers == mods) {
                    g_key_grabs[i].used = false;
                }
            }
            return DESK_OK;
        }
        int free_slot = -1;
        for (int i = 0; i < DESK_MAX_KEY_GRABS; i++) {
            if (g_key_grabs[i].used) {
                if (g_key_grabs[i].keycode == r->keycode &&
                        g_key_grabs[i].modifiers == mods) {
                    if (g_key_grabs[i].conn != c)
                        return DESK_ERR_BUSY;
                    g_key_grabs[i].grab_id = r->grab_id;
                    return DESK_OK;
                }
            } else if (free_slot < 0) {
                free_slot = i;
            }
        }
        if (free_slot < 0)
            return DESK_ERR_LIMIT;
        g_key_grabs[free_slot].used = true;
        g_key_grabs[free_slot].conn = c;
        g_key_grabs[free_slot].keycode = r->keycode;
        g_key_grabs[free_slot].modifiers = mods;
        g_key_grabs[free_slot].grab_id = r->grab_id;
        return DESK_OK;
    }
    case DESK_REQ_GESTURE_GRAB: {
        if (!conn_can(c, DESK_CAP_GLOBAL_GRAB))
            return DESK_ERR_NOTSUP;
        if (!conn_is_shell(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_gesture_grab_t))
            return DESK_ERR_INVAL;
        const desk_req_gesture_grab_t* r = (const desk_req_gesture_grab_t*)p;
        if (r->kind == 0)
            return DESK_ERR_INVAL;
        if (!r->enable) {
            for (int i = 0; i < DESK_MAX_GESTURE_GRABS; i++) {
                if (g_gesture_grabs[i].used && g_gesture_grabs[i].conn == c &&
                        g_gesture_grabs[i].kind == r->kind &&
                        g_gesture_grabs[i].fingers == r->fingers) {
                    g_gesture_grabs[i].used = false;
                }
            }
            return DESK_OK;
        }
        int free_slot = -1;
        for (int i = 0; i < DESK_MAX_GESTURE_GRABS; i++) {
            if (g_gesture_grabs[i].used) {
                if (g_gesture_grabs[i].kind == r->kind &&
                        g_gesture_grabs[i].fingers == r->fingers) {
                    if (g_gesture_grabs[i].conn != c)
                        return DESK_ERR_BUSY;
                    g_gesture_grabs[i].grab_id = r->grab_id;
                    return DESK_OK;
                }
            } else if (free_slot < 0) {
                free_slot = i;
            }
        }
        if (free_slot < 0)
            return DESK_ERR_LIMIT;
        g_gesture_grabs[free_slot].used = true;
        g_gesture_grabs[free_slot].conn = c;
        g_gesture_grabs[free_slot].kind = r->kind;
        g_gesture_grabs[free_slot].fingers = r->fingers;
        g_gesture_grabs[free_slot].grab_id = r->grab_id;
        return DESK_OK;
    }

    case DESK_REQ_CLIPBOARD_SET: {
        if (plen < sizeof(desk_req_clipboard_set_t))
            return DESK_ERR_INVAL;
        const desk_req_clipboard_set_t* r = (const desk_req_clipboard_set_t*)p;
        if (r->mime_len == 0 || r->mime_len >= 64u)
            return DESK_ERR_INVAL;
        if (r->data_len > DESK_MAX_CLIPBOARD)
            return DESK_ERR_TOOBIG;
        uint64_t need = (uint64_t)sizeof(*r) + r->mime_len + r->data_len;
        if (need > plen)
            return DESK_ERR_INVAL;
        const unsigned char* mime_ptr = (const unsigned char*)p + sizeof(*r);
        int target = -1;
        uint32_t oldest = 0xFFFFFFFFu;
        int oldest_idx = 0;
        for (int i = 0; i < MAX_CLIP_SLOTS; i++) {
            if (g_clip_slots[i].valid &&
                    strlen(g_clip_slots[i].mime) == r->mime_len &&
                    memcmp(g_clip_slots[i].mime, mime_ptr, r->mime_len) == 0) {
                target = i;
                break;
            }
            if (!g_clip_slots[i].valid && target < 0) {
                target = i;
            } else if (g_clip_slots[i].valid && g_clip_slots[i].seq < oldest) {
                oldest = g_clip_slots[i].seq;
                oldest_idx = i;
            }
        }
        if (target < 0)
            target = oldest_idx;
        clip_slot_t* slot = &g_clip_slots[target];
        memcpy(slot->mime, mime_ptr, r->mime_len);
        slot->mime[r->mime_len] = 0;
        if (r->data_len > 0)
            memcpy(slot->data, mime_ptr + r->mime_len, r->data_len);
        slot->data[r->data_len] = 0;
        slot->len = r->data_len;
        slot->seq = ++g_clip_seq;
        slot->valid = true;

        desk_evt_clipboard_change_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.mime_len = r->mime_len;
        memcpy(ev.mime, slot->mime, r->mime_len);
        for (int i = 0; i < MAX_CONNS; i++) {
            conn_t* oc = &g_srv.conns[i];
            if (oc->used && oc->hello_ok)
                conn_push_event(oc, DESK_EVT_CLIPBOARD_CHANGE, &ev, sizeof(ev), 0);
        }
        return DESK_OK;
    }
    case DESK_REQ_CLIPBOARD_GET: {
        if (plen < sizeof(desk_req_clipboard_get_t))
            return DESK_ERR_INVAL;
        const desk_req_clipboard_get_t* r = (const desk_req_clipboard_get_t*)p;
        if (r->mime_len == 0 || (uint64_t)sizeof(*r) + r->mime_len > plen)
            return DESK_ERR_INVAL;
        const unsigned char* mime = p + sizeof(*r);
        clip_slot_t* slot = NULL;
        for (int i = 0; i < MAX_CLIP_SLOTS; i++) {
            if (g_clip_slots[i].valid &&
                    strlen(g_clip_slots[i].mime) == r->mime_len &&
                    memcmp(g_clip_slots[i].mime, mime, r->mime_len) == 0) {
                slot = &g_clip_slots[i];
                break;
            }
        }
        if (slot == NULL)
            return DESK_ERR_NOSUCH;
        uint32_t ml = (uint32_t)strlen(slot->mime);
        uint32_t need = (uint32_t)sizeof(desk_rep_clipboard_get_t) + ml + slot->len;
        if (need > rep_cap)
            return DESK_ERR_TOOBIG;
        desk_rep_clipboard_get_t* out = (desk_rep_clipboard_get_t*)rep;
        memset(out, 0, sizeof(*out));
        out->mime_len = ml;
        out->data_len = slot->len;
        memcpy(rep + sizeof(*out), slot->mime, ml);
        if (slot->len > 0)
            memcpy(rep + sizeof(*out) + ml, slot->data, slot->len);
        *rep_len = need;
        *rep_flags = DESK_MSG_FLAG_VARIABLE;
        return DESK_OK;
    }
    case DESK_REQ_DND_START: {
        if (!conn_can(c, DESK_CAP_DRAG_DROP))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_dnd_start_t))
            return DESK_ERR_INVAL;
        const desk_req_dnd_start_t* r = (const desk_req_dnd_start_t*)p;
        if (r->data_len > DESK_MAX_DND_INLINE ||
                (uint64_t)sizeof(*r) + r->data_len > plen)
            return DESK_ERR_TOOBIG;
        win_t* src = find_win(r->win_id);
        if (src == NULL || src->conn != c)
            return DESK_ERR_NOSUCH;
        if (g_dnd_active)
            return DESK_ERR_BUSY;
        g_dnd_active = true;
        g_dnd_src_conn = c;
        g_dnd_src_win_id = src->id;
        g_dnd_actions = r->actions != 0 ? r->actions : DESK_DND_ACTION_COPY;
        g_dnd_flags = r->flags;
        g_dnd_len = r->data_len;
        if (r->data_len > 0)
            memcpy(g_dnd_data, p + sizeof(*r), r->data_len);
        g_dnd_target = pointer_target_at(g_ptr_x, g_ptr_y);
        if (g_dnd_target != NULL)
            dnd_send(g_dnd_target, DESK_EVT_DND_ENTER, false);
        return DESK_OK;
    }
    /* ---- v1.0 IME / virtual keyboard channel ---- */
    case DESK_REQ_TEXT_INPUT_STATE: {
        if (!conn_can(c, DESK_CAP_IME))
            return DESK_ERR_NOTSUP;
        if (plen < sizeof(desk_req_text_input_state_t))
            return DESK_ERR_INVAL;
        const desk_req_text_input_state_t* r = (const desk_req_text_input_state_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        if (r->active && g_focus_win != w)
            return DESK_ERR_STATE;
        g_ime_win_id = r->active ? w->id : (g_ime_win_id == w->id ? 0 : g_ime_win_id);
        g_ime_purpose = r->active ? r->purpose : DESK_INPUT_PURPOSE_TEXT;
        desk_evt_text_input_state_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.win_id = w->id;
        ev.active = r->active ? 1u : 0u;
        ev.purpose = r->purpose;
        ev.flags = (r->flags & 0xFFFFu) | ime_hw_kbd_flags();
        ev.cursor_x = w->x + r->cursor_x;
        ev.cursor_y = w->y + r->cursor_y;
        ev.cursor_w = r->cursor_w;
        ev.cursor_h = r->cursor_h;
        if (r->active)
            g_ime_last_ev = ev;
        else if (g_ime_win_id == 0)
            memset(&g_ime_last_ev, 0, sizeof(g_ime_last_ev));
        conn_t* ime = find_ime_conn();
        if (ime != NULL) {
            conn_push_event(ime, DESK_EVT_TEXT_INPUT_STATE, &ev, sizeof(ev), 0);
        }
        return DESK_OK;
    }
    case DESK_REQ_IME_COMMIT: {
        if (!conn_can(c, DESK_CAP_IME))
            return DESK_ERR_NOTSUP;
        if ((c->conn_flags & DESK_CONN_FLAG_IME) == 0 && !conn_is_shell(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_ime_commit_t))
            return DESK_ERR_INVAL;
        const desk_req_ime_commit_t* r = (const desk_req_ime_commit_t*)p;
        if (r->len > DESK_MAX_TEXT_INPUT)
            return DESK_ERR_TOOBIG;
        win_t* target = r->win_id > 0 ? find_win(r->win_id) : g_focus_win;
        if (target == NULL || !target->used)
            return DESK_ERR_NOSUCH;
        desk_evt_text_input_t te;
        memset(&te, 0, sizeof(te));
        te.win_id = target->id;
        te.len = r->len;
        if (r->len > 0)
            memcpy(te.text, r->text, r->len);
        conn_push_event(target->conn, DESK_EVT_TEXT_INPUT, &te, sizeof(te),
                DESK_EVT_FLAG_SYNTHETIC);
        return DESK_OK;
    }
    case DESK_REQ_IME_PREEDIT: {
        if (!conn_can(c, DESK_CAP_IME_PREEDIT))
            return DESK_ERR_NOTSUP;
        if ((c->conn_flags & DESK_CONN_FLAG_IME) == 0 && !conn_is_shell(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_ime_preedit_t))
            return DESK_ERR_INVAL;
        const desk_req_ime_preedit_t* r = (const desk_req_ime_preedit_t*)p;
        if (r->len > DESK_MAX_IME_PREEDIT)
            return DESK_ERR_TOOBIG;
        win_t* target = r->win_id > 0 ? find_win(r->win_id) : g_focus_win;
        if (target == NULL || !target->used)
            return DESK_ERR_NOSUCH;
        desk_evt_ime_preedit_t pe;
        memset(&pe, 0, sizeof(pe));
        pe.win_id = target->id;
        pe.len = r->len;
        pe.cursor_begin = r->cursor_begin;
        pe.cursor_end = r->cursor_end;
        if (r->len > 0)
            memcpy(pe.text, r->text, r->len);
        conn_push_event(target->conn, DESK_EVT_IME_PREEDIT, &pe, sizeof(pe),
                DESK_EVT_FLAG_SYNTHETIC);
        return DESK_OK;
    }
    case DESK_REQ_IME_SET_ACTIVE: {
        if (!conn_can(c, DESK_CAP_IME))
            return DESK_ERR_NOTSUP;
        if ((c->conn_flags & DESK_CONN_FLAG_IME) == 0 && !conn_is_shell(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_ime_set_active_t))
            return DESK_ERR_INVAL;
        const desk_req_ime_set_active_t* r = (const desk_req_ime_set_active_t*)p;
        g_ime_active = (r->active != 0u);
        return DESK_OK;
    }
    case DESK_REQ_WIN_ACK_CONFIGURE: {
        if (plen < sizeof(desk_req_win_ack_configure_t))
            return DESK_ERR_INVAL;
        const desk_req_win_ack_configure_t* r = (const desk_req_win_ack_configure_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || w->conn != c)
            return DESK_ERR_NOSUCH;
        if (r->epoch > w->acked_epoch)
            w->acked_epoch = r->epoch;
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_SIZE_HINTS: {
        if (plen < sizeof(desk_req_win_set_size_hints_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_size_hints_t* r = (const desk_req_win_set_size_hints_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || (w->conn != c && !conn_is_shell(c)))
            return DESK_ERR_NOSUCH;
        w->min_w = r->min_w > 0 ? r->min_w : 0;
        w->min_h = r->min_h > 0 ? r->min_h : 0;
        w->max_w = r->max_w > 0 ? r->max_w : 0;
        w->max_h = r->max_h > 0 ? r->max_h : 0;
        w->step_w = r->step_w > 0 ? r->step_w : 0;
        w->step_h = r->step_h > 0 ? r->step_h : 0;
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_BACKDROP: {
        if (plen < sizeof(desk_req_win_set_backdrop_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_backdrop_t* r = (const desk_req_win_set_backdrop_t*)p;
        if (r->style > DESK_BACKDROP_ACRYLIC)
            return DESK_ERR_INVAL;
        win_t* w = find_win(r->win_id);
        if (w == NULL || (w->conn != c && !conn_is_shell(c)))
            return DESK_ERR_NOSUCH;
        w->backdrop_style = r->style;
        w->backdrop_radius = r->radius;
        w->backdrop_tint = r->tint_argb;
        w->backdrop_corner = r->corner_radius;
        g_theme_reload_requested = true;
        damage_win(w);
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_REGIONS: {
        if (plen < sizeof(desk_req_win_set_regions_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_regions_t* r = (const desk_req_win_set_regions_t*)p;
        if (r->opaque_count > DESK_REGION_MAX || r->input_count > DESK_REGION_MAX)
            return DESK_ERR_INVAL;
        win_t* w = find_win(r->win_id);
        if (w == NULL || (w->conn != c && !conn_is_shell(c)))
            return DESK_ERR_NOSUCH;
        if ((r->flags & DESK_REGION_SET_OPAQUE) != 0) {
            w->opaque_count = r->opaque_count;
            if (r->opaque_count > 0)
                memcpy(w->opaque_rects, r->opaque, r->opaque_count * sizeof(desk_rect_t));
        }
        if ((r->flags & DESK_REGION_SET_INPUT) != 0) {
            if (r->input_count == 0) {
                w->has_input_region = false;
                w->input_count = 0;
            } else {
                w->has_input_region = true;
                w->input_count = r->input_count;
                memcpy(w->input_rects, r->input, r->input_count * sizeof(desk_rect_t));
            }
        }
        damage_win(w);
        return DESK_OK;
    }
    case DESK_REQ_WIN_SET_TRANSFORM: {
        if (plen < sizeof(desk_req_win_set_transform_t))
            return DESK_ERR_INVAL;
        const desk_req_win_set_transform_t* r = (const desk_req_win_set_transform_t*)p;
        win_t* w = find_win(r->win_id);
        if (w == NULL || (w->conn != c && !conn_is_shell(c)))
            return DESK_ERR_NOSUCH;
        damage_win(w);
        desk_anim_set(&w->anim, r->flags, r->tx, r->ty, r->scale_x, r->scale_y,
                r->opacity, r->duration_ms, kernel_tic_ms(0));
        damage_win(w);
        return DESK_OK;
    }
    case DESK_REQ_INJECT_INPUT: {
        if (!conn_can_inject(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_inject_input_t))
            return DESK_ERR_INVAL;
        const desk_req_inject_input_t* r = (const desk_req_inject_input_t*)p;
        if (g_power_state == DESK_POWER_OFF)
            set_display_power(DESK_POWER_ON, 1);
        switch (r->kind) {
        case DESK_INJECT_PTR_MOTION: {
            int32_t oldx = g_ptr_x, oldy = g_ptr_y;
            g_ptr_x = i_clamp(r->a, 0, g_w - 1);
            g_ptr_y = i_clamp(r->b, 0, g_h - 1);
            if (g_ptr_x != oldx || g_ptr_y != oldy) {
                damage_cursor(oldx, oldy);
                damage_cursor(g_ptr_x, g_ptr_y);
                pointer_update_hover(true, oldx, oldy, r->c, r->d);
            }
            return DESK_OK;
        }
        case DESK_INJECT_PTR_BUTTON: {
            mouse_evt_t me;
            memset(&me, 0, sizeof(me));
            me.type = MOUSE_TYPE_ABS;
            int32_t px = i_clamp(r->c, 0, g_w - 1);
            int32_t py = i_clamp(r->d, 0, g_h - 1);
            me.x = (g_w > 0) ? (int32_t)(((int64_t)px * 32768) / g_w) : 0;
            me.y = (g_h > 0) ? (int32_t)(((int64_t)py * 32768) / g_h) : 0;
            me.state = r->b ? MOUSE_STATE_DOWN : MOUSE_STATE_UP;
            if (r->a == DESK_BTN_RIGHT) me.button = MOUSE_BUTTON_RIGHT;
            else if (r->a == DESK_BTN_MIDDLE) me.button = MOUSE_BUTTON_MID;
            else me.button = MOUSE_BUTTON_LEFT;
            handle_mouse_event(&me);
            return DESK_OK;
        }
        case DESK_INJECT_PTR_AXIS: {
            win_t* target = current_route_target();
            if (target != NULL)
                pointer_send_axis(target, (uint32_t)r->a, r->b);
            return DESK_OK;
        }
        case DESK_INJECT_KEY: {
            win_t* target = g_focus_win;
            if (target != NULL && target->used) {
                desk_evt_key_t ev;
                memset(&ev, 0, sizeof(ev));
                ev.win_id = target->id;
                ev.keycode = (uint32_t)r->a;
                ev.modifiers = (uint32_t)r->c;
                conn_push_event(target->conn,
                        r->b ? DESK_EVT_KEY_PRESS : DESK_EVT_KEY_RELEASE,
                        &ev, sizeof(ev), DESK_EVT_FLAG_SYNTHETIC);
                if (r->b && r->d >= 0x20 && r->d < 0x7f) {
                    desk_evt_text_input_t te;
                    memset(&te, 0, sizeof(te));
                    te.win_id = target->id;
                    te.len = 1;
                    te.text[0] = (char)r->d;
                    conn_push_event(target->conn, DESK_EVT_TEXT_INPUT,
                            &te, sizeof(te), DESK_EVT_FLAG_SYNTHETIC);
                }
            }
            return DESK_OK;
        }
        case DESK_INJECT_TOUCH: {
            touch_mt_evt_t frame;
            memset(&frame, 0, sizeof(frame));
            frame.x_max = (uint16_t)(g_w > 0 ? g_w : 1);
            frame.y_max = (uint16_t)(g_h > 0 ? g_h : 1);
            frame.contact_count = 1;
            frame.contacts[0].id = (uint8_t)i_clamp(r->a, 0, DESK_TOUCH_MAX - 1);
            frame.contacts[0].tip = (uint8_t)(r->b != 0 ? 1 : 0);
            frame.contacts[0].x = (uint16_t)i_clamp(r->c, 0, g_w > 0 ? g_w - 1 : 0);
            frame.contacts[0].y = (uint16_t)i_clamp(r->d, 0, g_h > 0 ? g_h - 1 : 0);
            handle_touch_frame(&frame);
            return DESK_OK;
        }
        default:
            return DESK_ERR_INVAL;
        }
    }
    case DESK_REQ_CAPTURE_FRAME: {
        if (!conn_can_capture(c))
            return DESK_ERR_ACCESS;
        if (plen < sizeof(desk_req_capture_frame_t) ||
                rep_cap < sizeof(desk_rep_capture_frame_t))
            return DESK_ERR_INVAL;
        const desk_req_capture_frame_t* r = (const desk_req_capture_frame_t*)p;
        if (r->display_index != 0)
            return DESK_ERR_NOSUCH;

        int32_t target_win_id = r->target_win_id;
        uint32_t max_w = r->max_w;
        uint32_t max_h = r->max_h;

        bool fb_locked = false;
        if (target_win_id <= 0) {
            /* Acquire g_fb_lock OUTSIDE g_lock (matching compositor lock order
             * in deskd.c) so full-screen capture never reads g_fb.px mid-compose
             * while compose_damage() paints back-to-front off-lock. */
            pthread_mutex_unlock(&g_lock);
            pthread_mutex_lock(&g_fb_lock);
            pthread_mutex_lock(&g_lock);
            fb_locked = true;
            if (!c->used) {
                pthread_mutex_unlock(&g_fb_lock);
                return DESK_ERR_STATE;
            }
        }

        int32_t cap_rc = DESK_OK;
        const uint32_t* src_px = NULL;
        uint32_t src_w = 0, src_h = 0, src_stride_px = 0;
        uint32_t src_fmt = DESK_FORMAT_XRGB8888;
        if (target_win_id <= 0) {
            src_px = g_fb.px;
            src_w = (uint32_t)g_w;
            src_h = (uint32_t)g_h;
            src_stride_px = (uint32_t)g_fb.stride_px;
        } else {
            win_t* w = find_win(target_win_id);
            if (w == NULL || !w->used) {
                cap_rc = DESK_ERR_NOSUCH;
                goto capture_done;
            }
            surface_t* s = find_surface(w->surface_id);
            if (s == NULL || s->format == DESK_FORMAT_NV12) {
                cap_rc = DESK_ERR_NOSUCH;
                goto capture_done;
            }
            src_px = surface_front_pixels(s);
            src_w = s->w;
            src_h = s->h;
            src_stride_px = s->stride / 4u;
            src_fmt = s->format;
        }
        if (src_px == NULL || src_w == 0 || src_h == 0) {
            cap_rc = DESK_ERR_STATE;
            goto capture_done;
        }

        uint32_t dst_w = src_w, dst_h = src_h;
        if (max_w > 0 && dst_w > max_w) {
            dst_h = (uint32_t)(((uint64_t)dst_h * max_w) / dst_w);
            dst_w = max_w;
            if (dst_h == 0) dst_h = 1;
        }
        if (max_h > 0 && dst_h > max_h) {
            dst_w = (uint32_t)(((uint64_t)dst_w * max_h) / dst_h);
            dst_h = max_h;
            if (dst_w == 0) dst_w = 1;
        }
        uint32_t bytes = dst_w * dst_h * 4u;
        if (c->cap_shm_px == NULL || bytes > c->cap_shm_bytes ||
                (c->cap_shm_bytes >= (256u * 1024u) && bytes <= c->cap_shm_bytes / 2u)) {
            if (c->cap_shm_px != NULL || c->cap_shm_id > 0) {
                shm_free(c->cap_shm_id, c->cap_shm_px);
                c->cap_shm_px = NULL;
                c->cap_shm_id = -1;
                c->cap_shm_bytes = 0;
            }
            int32_t sid = shm_alloc(bytes);
            if (sid <= 0) {
                cap_rc = DESK_ERR_NOMEM;
                goto capture_done;
            }
            uint32_t* ptr = (uint32_t*)shmat(sid, 0, 0);
            if (ptr == NULL || ptr == (void*)-1) {
                shm_free(sid, NULL);
                cap_rc = DESK_ERR_NOMEM;
                goto capture_done;
            }
            c->cap_shm_id = sid;
            c->cap_shm_px = ptr;
            c->cap_shm_bytes = bytes;
        }
        c->cap_shm_last_us = perf_now_us();
        if (dst_w == src_w && dst_h == src_h) {
            for (uint32_t y = 0; y < dst_h; y++) {
                memcpy(c->cap_shm_px + y * dst_w,
                       src_px + y * src_stride_px,
                       (size_t)dst_w * 4u);
            }
        } else {
            uint32_t step_x = (src_w << 16) / dst_w;
            uint32_t step_y = (src_h << 16) / dst_h;
            for (uint32_t y = 0; y < dst_h; y++) {
                uint32_t sy = (y * step_y) >> 16;
                if (sy >= src_h) sy = src_h - 1u;
                const uint32_t* sr = src_px + sy * src_stride_px;
                uint32_t* dr = c->cap_shm_px + y * dst_w;
                uint32_t fx = 0;
                for (uint32_t x = 0; x < dst_w; x++, fx += step_x) {
                    uint32_t sx = fx >> 16;
                    if (sx >= src_w) sx = src_w - 1u;
                    dr[x] = sr[sx];
                }
            }
        }
        desk_rep_capture_frame_t* out = (desk_rep_capture_frame_t*)rep;
        memset(out, 0, sizeof(*out));
        out->shm_id = c->cap_shm_id;
        out->width = dst_w;
        out->height = dst_h;
        out->stride = dst_w * 4u;
        out->format = src_fmt;
        *rep_len = sizeof(*out);

capture_done:
        if (fb_locked)
            pthread_mutex_unlock(&g_fb_lock);
        return cap_rc;
    }
    case DESK_REQ_NOTIFY:
    case DESK_REQ_MENU_SET:
    default:
        return DESK_ERR_NOTSUP;
    }
}

