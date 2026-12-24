/* Thin C FFI bridge exposing EwokOS's `libdesk`, `libdui`, VFS, and process
 * launching to `nsh-ewokos-runtime` (Rust) with a clean, stable C ABI.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/shm.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <ewoksys/klog.h>
#include <ewoksys/proc.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/vfs.h>
#include <graph/graph_image.h>
#include <jpeglib.h>

#include <desk/client.h>
#include <desk/desk.h>
#include <dui/desk_simd.h>
#include <dui/dui_draw.h>
#include <dui/font.h>
#include <gfx.h>

/* ---- Logging & time ------------------------------------------------------ */

void ewok_klog_write(const uint8_t* ptr, size_t len) {
    if (ptr == NULL || len == 0) return;
    char buf[512];
    size_t pos = 0;
    while (pos < len) {
        size_t chunk = len - pos;
        if (chunk > sizeof(buf) - 1) chunk = sizeof(buf) - 1;
        memcpy(buf, ptr + pos, chunk);
        buf[chunk] = '\0';
        klog("%s", buf);
        pos += chunk;
    }
}

uint64_t ewok_time_us(void) {
    return (uint64_t)desk_time_us();
}

void ewok_sleep_ms(uint32_t ms) {
    if (ms > 0) usleep(ms * 1000u);
}

void ewok_zygote_wakeup(int32_t pid) {
    if (pid > 0) {
        proc_wakeup_by(pid, (ewokos_addr_t)0x5A59474Fu);
    }
}

/* ---- Desk Connection & Display ------------------------------------------- */

void* ewok_desk_connect_ex(const char* dev_path, uint32_t flags) {
    return (void*)desk_connect_ex(dev_path != NULL ? dev_path : "/dev/desk", flags);
}

void* ewok_desk_connect(const char* dev_path) {
    uint32_t flags = DESK_CONN_FLAG_SHELL | DESK_CONN_FLAG_IME |
                     DESK_CONN_FLAG_CAPTURE | DESK_CONN_FLAG_INPUT_INJECT |
                     DESK_CONN_FLAG_WANT_TOUCH;
    return ewok_desk_connect_ex(dev_path, flags);
}

void ewok_desk_disconnect(void* conn) {
    if (conn != NULL) desk_disconnect((desk_conn_t*)conn);
}

typedef struct {
    uint32_t index;
    uint32_t width;
    uint32_t height;
    uint32_t scale;
    uint32_t refresh_hz;
    uint32_t rotation;
    uint32_t shape_type;
    int32_t  shape_radius;
    int32_t  safe_x;
    int32_t  safe_y;
    int32_t  safe_w;
    int32_t  safe_h;
} ewok_display_info_t;

int32_t ewok_desk_get_display(void* conn, uint32_t index, ewok_display_info_t* out) {
    if (conn == NULL || out == NULL) return -1;
    desk_display_t d;
    memset(&d, 0, sizeof(d));
    int32_t rc = desk_get_display((desk_conn_t*)conn, index, &d);
    if (rc != DESK_OK) return rc;
    desk_rect_t safe;
    desk_display_safe_rect(&d, &safe);
    out->index        = d.index;
    out->width        = d.width;
    out->height       = d.height;
    out->scale        = d.scale;
    out->refresh_hz   = d.refresh_hz;
    out->rotation     = (uint32_t)d.rotation;
    out->shape_type   = (uint32_t)d.shape.type;
    out->shape_radius = (int32_t)d.shape.radius;
    out->safe_x       = safe.x;
    out->safe_y       = safe.y;
    out->safe_w       = safe.w;
    out->safe_h       = safe.h;
    return DESK_OK;
}

int32_t ewok_desk_set_display_mode(void* conn, uint32_t index, uint32_t width, uint32_t height) {
    if (conn == NULL) return -1;
    return desk_set_display_mode((desk_conn_t*)conn, index, width, height);
}

int32_t ewok_desk_set_display_config(void* conn, uint32_t index, uint32_t change_mask,
                                     uint32_t rotation, uint32_t scale) {
    if (conn == NULL) return -1;
    return desk_set_display_config((desk_conn_t*)conn, index, change_mask,
                                   (desk_rotation_t)rotation, scale);
}

int32_t ewok_desk_set_theme(void* conn, uint32_t flags, uint32_t color_scheme,
                            uint32_t accent_argb, const char* theme_name) {
    if (conn == NULL) return -1;
    return desk_set_theme((desk_conn_t*)conn, flags, theme_name, color_scheme, accent_argb);
}

int32_t ewok_desk_get_theme(void* conn, uint32_t* out_gen, uint32_t* out_scheme,
                            uint32_t* out_accent, uint8_t* out_name, uint32_t name_cap) {
    if (conn == NULL) return -1;
    desk_rep_get_theme_t rep;
    memset(&rep, 0, sizeof(rep));
    int32_t rc = desk_get_theme((desk_conn_t*)conn, &rep);
    if (rc != DESK_OK) return rc;
    if (out_gen)    *out_gen    = rep.generation;
    if (out_scheme) *out_scheme = rep.color_scheme;
    if (out_accent) *out_accent = rep.accent_argb;
    if (out_name != NULL && name_cap > 0) {
        size_t n = strnlen(rep.theme_name, sizeof(rep.theme_name));
        if (n >= name_cap) n = name_cap - 1;
        memcpy(out_name, rep.theme_name, n);
        out_name[n] = 0;
        return (int32_t)n;
    }
    return 0;
}

int32_t ewok_desk_set_insets(void* conn, uint32_t index, uint32_t flags,
                             int32_t top, int32_t bottom, int32_t left, int32_t right,
                             int32_t kb_h, uint32_t kb_anim_ms) {
    if (conn == NULL) return -1;
    return desk_set_insets((desk_conn_t*)conn, index, flags,
                           top, bottom, left, right, kb_h, kb_anim_ms);
}

int32_t ewok_desk_set_wm_policy(void* conn, uint32_t mode, uint32_t flags,
                                int32_t min_x, int32_t min_y, int32_t min_w, int32_t min_h) {
    if (conn == NULL) return -1;
    desk_rect_t r = { min_x, min_y, min_w, min_h };
    return desk_set_wm_policy((desk_conn_t*)conn, mode, flags,
                              (flags & DESK_WM_POLICY_FLAG_HAS_MIN_TARGET) ? &r : NULL);
}

int32_t ewok_desk_win_set_min_target(void* conn, int32_t win_id,
                                     int32_t x, int32_t y, int32_t w, int32_t h) {
    if (conn == NULL) return -1;
    desk_rect_t r = { x, y, w, h };
    return desk_win_set_min_target((desk_conn_t*)conn, win_id, (w > 0 && h > 0) ? &r : NULL);
}

static uint32_t s_next_gesture_grab_id = 1u;

int32_t ewok_desk_gesture_grab(void* conn, uint32_t kind, uint32_t fingers, uint32_t* out_grab_id) {
    if (conn == NULL) return -1;
    uint32_t gid = s_next_gesture_grab_id++;
    int32_t rc = desk_gesture_grab((desk_conn_t*)conn, kind, fingers, true, gid);
    if (rc == DESK_OK && out_grab_id != NULL) *out_grab_id = gid;
    return rc;
}

int32_t ewok_desk_gesture_ungrab(void* conn, uint32_t grab_id) {
    if (conn == NULL) return -1;
    return desk_gesture_grab((desk_conn_t*)conn, 0u, 0u, false, grab_id);
}

int32_t ewok_desk_inject_key(void* conn, uint32_t keycode, uint32_t pressed,
                             uint32_t modifiers, uint32_t ascii) {
    if (conn == NULL) return -1;
    return desk_inject_input((desk_conn_t*)conn, DESK_INJECT_KEY, 0u,
                             (int32_t)keycode, pressed ? 1 : 0,
                             (int32_t)modifiers, (int32_t)ascii);
}

int32_t ewok_desk_ime_commit(void* conn, int32_t win_id, const uint8_t* utf8, uint32_t len) {
    if (conn == NULL || utf8 == NULL || len == 0) return -1;
    return desk_ime_commit((desk_conn_t*)conn, win_id, (const char*)utf8, len);
}

int32_t ewok_desk_ime_preedit(void* conn, int32_t win_id, const uint8_t* utf8,
                              uint32_t len, int32_t cursor_begin, int32_t cursor_end) {
    if (conn == NULL) return -1;
    return desk_ime_preedit((desk_conn_t*)conn, win_id,
                            (const char*)(utf8 != NULL ? utf8 : (const uint8_t*)""),
                            len, cursor_begin, cursor_end);
}

int32_t ewok_desk_ime_set_active(void* conn, uint32_t active, uint32_t flags) {
    if (conn == NULL) return -1;
    return desk_ime_set_active((desk_conn_t*)conn, active != 0u, flags);
}

int32_t ewok_desk_text_input_state(void* conn, int32_t win_id, uint32_t active,
                                   uint32_t purpose, int32_t cx, int32_t cy,
                                   int32_t cw, int32_t ch) {
    if (conn == NULL) return -1;
    return desk_text_input_state((desk_conn_t*)conn, win_id, active != 0u,
                                 purpose, cx, cy, cw, ch);
}

int32_t ewok_desk_key_grab(void* conn, uint32_t keycode, uint32_t modifiers,
                           uint32_t enable, uint32_t grab_id) {
    if (conn == NULL) return -1;
    return desk_key_grab((desk_conn_t*)conn, keycode, modifiers, enable != 0u, grab_id);
}

typedef struct {
    uint32_t g2d_available;
    uint32_t gpu_version;
    uint32_t clock_hz;
    uint32_t pgl_3d_available;
    uint32_t caps_mask;
    uint32_t max_subsurfaces;
    uint32_t active_subsurfaces;
    uint32_t server_version;
    uint32_t caps_hi;
    uint32_t compositor_fps;
} ewok_gpu_info_t;

int32_t ewok_desk_query_gpu(void* conn, ewok_gpu_info_t* out) {
    if (conn == NULL || out == NULL) return -1;
    memset(out, 0, sizeof(*out));
    const desk_rep_hello_t* hello = desk_hello_reply((desk_conn_t*)conn);
    if (hello != NULL) {
        out->server_version = hello->server_version;
        out->caps_mask = hello->server_caps;
        out->caps_hi = hello->server_caps_hi;
    }
    desk_rep_query_gpu_t rep;
    memset(&rep, 0, sizeof(rep));
    int32_t rc = desk_query_gpu((desk_conn_t*)conn, &rep);
    if (rc != DESK_OK) return rc;
    out->g2d_available = rep.g2d_available;
    out->gpu_version = rep.gpu_version;
    out->clock_hz = rep.clock_hz;
    out->pgl_3d_available = rep.pgl_3d_available;
    out->caps_mask = rep.caps_mask;
    out->max_subsurfaces = rep.max_subsurfaces;
    out->active_subsurfaces = rep.active_subsurfaces;
    out->compositor_fps = rep.compositor_fps;
    return DESK_OK;
}

/* ---- Surfaces ------------------------------------------------------------ */

typedef struct {
    desk_surface_t raw;
} ewok_surface_handle_t;

typedef struct {
    void*     handle;
    int32_t   id;
    uint32_t  width;
    uint32_t  height;
    uint32_t  stride;
    uint32_t  double_buffered;
    uint32_t* pixels;
} ewok_surface_info_t;

int32_t ewok_desk_surface_create(void* conn, uint32_t w, uint32_t h, uint32_t flags,
                                 ewok_surface_info_t* out) {
    if (conn == NULL || out == NULL) return -1;
    ewok_surface_handle_t* hnd = (ewok_surface_handle_t*)calloc(1, sizeof(*hnd));
    if (hnd == NULL) return -1;
    int32_t rc = desk_surface_create((desk_conn_t*)conn, w, h, flags, &hnd->raw);
    if (rc != DESK_OK) {
        free(hnd);
        return rc;
    }
    out->handle          = hnd;
    out->id              = hnd->raw.id;
    out->width           = hnd->raw.width;
    out->height          = hnd->raw.height;
    out->stride          = hnd->raw.stride;
    out->double_buffered = (hnd->raw.bufs[1] != NULL) ? 1u : 0u;
    out->pixels          = (uint32_t*)hnd->raw.pixels;
    return DESK_OK;
}

int32_t ewok_desk_surface_commit(void* conn, void* surf_handle,
                                 const int32_t* rects_xywh, uint32_t rect_count,
                                 uint32_t** out_pixels) {
    if (conn == NULL || surf_handle == NULL) return -1;
    ewok_surface_handle_t* hnd = (ewok_surface_handle_t*)surf_handle;
    desk_rect_t stack_rects[32];
    desk_rect_t* rects = NULL;
    if (rect_count > 0 && rects_xywh != NULL) {
        if (rect_count > 32) rect_count = 32;
        for (uint32_t i = 0; i < rect_count; i++) {
            stack_rects[i].x = rects_xywh[i * 4 + 0];
            stack_rects[i].y = rects_xywh[i * 4 + 1];
            stack_rects[i].w = rects_xywh[i * 4 + 2];
            stack_rects[i].h = rects_xywh[i * 4 + 3];
        }
        rects = stack_rects;
    }
    int32_t rc = desk_surface_commit((desk_conn_t*)conn, &hnd->raw, rects, rect_count);
    if (rc == DESK_OK && out_pixels != NULL) {
        *out_pixels = (uint32_t*)hnd->raw.pixels;
    }
    return rc;
}

int32_t ewok_desk_surface_destroy(void* conn, void* surf_handle) {
    if (conn == NULL || surf_handle == NULL) return -1;
    ewok_surface_handle_t* hnd = (ewok_surface_handle_t*)surf_handle;
    int32_t rc = desk_surface_destroy((desk_conn_t*)conn, &hnd->raw);
    free(hnd);
    return rc;
}

/* ---- Windows ------------------------------------------------------------- */

typedef struct {
    int32_t  win_id;
    int32_t  surface_id;
    int32_t  x;
    int32_t  y;
    int32_t  w;
    int32_t  h;
    uint32_t state;
    uint32_t flags;
    uint32_t epoch;
} ewok_win_conf_t;

static void copy_conf(const desk_win_configure_t* src, ewok_win_conf_t* dst) {
    dst->win_id     = src->win_id;
    dst->surface_id = src->surface_id;
    dst->x          = src->x;
    dst->y          = src->y;
    dst->w          = src->width;
    dst->h          = src->height;
    dst->state      = src->state;
    dst->flags      = src->flags;
    dst->epoch      = src->epoch;
}

int32_t ewok_desk_win_create(void* conn, void* surf_handle,
                             uint32_t type, uint32_t flags,
                             int32_t x, int32_t y,
                             const char* title, const char* app_id,
                             ewok_win_conf_t* out_conf) {
    if (conn == NULL || surf_handle == NULL) return -1;
    ewok_surface_handle_t* hnd = (ewok_surface_handle_t*)surf_handle;
    desk_win_configure_t conf;
    memset(&conf, 0, sizeof(conf));
    int32_t rc = desk_win_create((desk_conn_t*)conn, &hnd->raw,
                                 type, flags, x, y,
                                 title != NULL ? title : "",
                                 app_id != NULL ? app_id : "nsh",
                                 &conf);
    if (rc == DESK_OK && out_conf != NULL) copy_conf(&conf, out_conf);
    return rc;
}

int32_t ewok_desk_win_destroy(void* conn, int32_t win_id) {
    return desk_win_destroy((desk_conn_t*)conn, win_id);
}

int32_t ewok_desk_win_show(void* conn, int32_t win_id, uint8_t show) {
    return desk_win_show_ex((desk_conn_t*)conn, win_id, (uint32_t)show);
}

int32_t ewok_desk_win_set_title(void* conn, int32_t win_id, const char* title) {
    return desk_win_set_title((desk_conn_t*)conn, win_id, title != NULL ? title : "");
}

int32_t ewok_desk_win_set_flags(void* conn, int32_t win_id, uint32_t flags) {
    return desk_win_set_flags((desk_conn_t*)conn, win_id, flags);
}

int32_t ewok_desk_win_set_state(void* conn, int32_t win_id, uint32_t state) {
    return desk_win_set_state((desk_conn_t*)conn, win_id, state);
}

int32_t ewok_desk_win_set_surface(void* conn, int32_t win_id, int32_t surface_id) {
    return desk_win_set_surface((desk_conn_t*)conn, win_id, surface_id);
}

int32_t ewok_desk_win_set_geometry(void* conn, int32_t win_id,
                                   int32_t x, int32_t y, int32_t w, int32_t h) {
    return desk_win_set_geometry((desk_conn_t*)conn, win_id, x, y, w, h);
}

int32_t ewok_desk_win_set_strut(void* conn, int32_t win_id, uint32_t edge, int32_t size) {
    return desk_win_set_strut((desk_conn_t*)conn, win_id, edge, size);
}

int32_t ewok_desk_win_raise(void* conn, int32_t win_id) {
    return desk_win_raise((desk_conn_t*)conn, win_id);
}

int32_t ewok_desk_win_activate(void* conn, int32_t win_id) {
    return desk_win_activate((desk_conn_t*)conn, win_id);
}

int32_t ewok_desk_win_request_focus(void* conn, int32_t win_id) {
    return desk_win_request_focus((desk_conn_t*)conn, win_id);
}

int32_t ewok_desk_win_request_close(void* conn, int32_t win_id) {
    return desk_win_request_close((desk_conn_t*)conn, win_id);
}

int32_t ewok_desk_win_set_cursor(void* conn, int32_t win_id, uint32_t cursor_id) {
    return desk_win_set_cursor((desk_conn_t*)conn, win_id, cursor_id);
}

int32_t ewok_desk_win_interactive_move(void* conn, int32_t win_id) {
    return desk_win_interactive_move((desk_conn_t*)conn, win_id);
}

int32_t ewok_desk_win_interactive_resize(void* conn, int32_t win_id, uint32_t edges) {
    return desk_win_interactive_resize((desk_conn_t*)conn, win_id, edges);
}

int32_t ewok_desk_win_ack_configure(void* conn, int32_t win_id, uint32_t epoch) {
    return desk_win_ack_configure((desk_conn_t*)conn, win_id, epoch);
}

int32_t ewok_desk_win_set_size_hints(void* conn, int32_t win_id,
                                     int32_t min_w, int32_t min_h,
                                     int32_t max_w, int32_t max_h,
                                     int32_t step_w, int32_t step_h) {
    return desk_win_set_size_hints((desk_conn_t*)conn, win_id,
                                   min_w, min_h, max_w, max_h, step_w, step_h);
}

int32_t ewok_desk_win_set_backdrop(void* conn, int32_t win_id,
                                   uint32_t style, uint32_t radius,
                                   uint32_t tint_argb, uint32_t corner_radius) {
    return desk_win_set_backdrop((desk_conn_t*)conn, win_id,
                                 style, radius, tint_argb, corner_radius);
}

int32_t ewok_desk_win_set_transform(void* conn, int32_t win_id, uint32_t flags,
                                    int32_t tx, int32_t ty,
                                    int32_t scale_x, int32_t scale_y,
                                    uint32_t opacity, uint32_t duration_ms) {
    return desk_win_set_transform((desk_conn_t*)conn, win_id, flags,
                                  tx, ty, scale_x, scale_y, opacity, duration_ms);
}

int32_t ewok_desk_win_set_regions(void* conn, int32_t win_id, uint32_t flags,
                                  const int32_t* opaque_xywh, uint32_t opaque_count,
                                  const int32_t* input_xywh, uint32_t input_count) {
    desk_rect_t opq[DESK_REGION_MAX];
    desk_rect_t inp[DESK_REGION_MAX];
    if (opaque_count > DESK_REGION_MAX) opaque_count = DESK_REGION_MAX;
    if (input_count > DESK_REGION_MAX) input_count = DESK_REGION_MAX;
    for (uint32_t i = 0; i < opaque_count && opaque_xywh != NULL; i++) {
        opq[i].x = opaque_xywh[i * 4 + 0];
        opq[i].y = opaque_xywh[i * 4 + 1];
        opq[i].w = opaque_xywh[i * 4 + 2];
        opq[i].h = opaque_xywh[i * 4 + 3];
    }
    for (uint32_t i = 0; i < input_count && input_xywh != NULL; i++) {
        inp[i].x = input_xywh[i * 4 + 0];
        inp[i].y = input_xywh[i * 4 + 1];
        inp[i].w = input_xywh[i * 4 + 2];
        inp[i].h = input_xywh[i * 4 + 3];
    }
    return desk_win_set_regions((desk_conn_t*)conn, win_id, flags,
                                opaque_xywh ? opq : NULL, opaque_count,
                                input_xywh ? inp : NULL, input_count);
}

int32_t ewok_desk_set_display_power(void* conn, uint32_t display_index, uint32_t state) {
    return desk_set_display_power((desk_conn_t*)conn, display_index, state);
}

/* Zero-copy live capture directly into a destination NSH surface rect (with
 * rounded corner clipping & reusable SHM cache — zero JS pixel copies). */
static int32_t s_cap_shm_id = -1;
static const uint32_t* s_cap_ptr = NULL;

void ewok_desk_capture_release(void) {
    if (s_cap_ptr != NULL) {
        shmdt((void*)s_cap_ptr);
        s_cap_ptr = NULL;
    }
    s_cap_shm_id = -1;
}

int32_t ewok_desk_capture_blit(void* conn, void* surf_handle,
                               int32_t target_win_id,
                               int32_t dx, int32_t dy, int32_t dw, int32_t dh,
                               int32_t radius, uint8_t include_cursor) {
    if (conn == NULL || surf_handle == NULL || dw <= 0 || dh <= 0)
        return -1;
    ewok_surface_handle_t* hnd = (ewok_surface_handle_t*)surf_handle;
    uint32_t* dst_px = (uint32_t*)hnd->raw.pixels;
    if (dst_px == NULL) return -1;
    int32_t sw = (int32_t)hnd->raw.width;
    int32_t sh = (int32_t)hnd->raw.height;
    int32_t dstride = (int32_t)(hnd->raw.stride / 4u);

    desk_rep_capture_frame_t rep;
    memset(&rep, 0, sizeof(rep));
    uint32_t cflags = include_cursor ? DESK_CAPTURE_INCLUDE_CURSOR : 0u;
    int32_t rc = desk_capture_frame((desk_conn_t*)conn, target_win_id, 0,
                                    cflags, (uint32_t)dw, (uint32_t)dh, &rep);
    if (rc != DESK_OK || rep.shm_id <= 0 || rep.width == 0 || rep.height == 0)
        return rc != DESK_OK ? rc : -1;

    if (rep.shm_id != s_cap_shm_id || s_cap_ptr == NULL) {
        if (s_cap_ptr != NULL) {
            shmdt((void*)s_cap_ptr);
            s_cap_ptr = NULL;
            s_cap_shm_id = -1;
        }
        const uint32_t* p = (const uint32_t*)shmat(rep.shm_id, 0, 0);
        if (p == NULL || p == (const void*)-1)
            return -1;
        s_cap_shm_id = rep.shm_id;
        s_cap_ptr = p;
    }

    int32_t cw = (int32_t)rep.width;
    int32_t ch = (int32_t)rep.height;
    int32_t cstride = (int32_t)(rep.stride / 4u);
    int32_t ox = dx + (dw - cw) / 2;
    int32_t oy = dy + (dh - ch) / 2;
    int32_t r = radius > 0 ? radius : 0;
    if (r > dw / 2) r = dw / 2;
    if (r > dh / 2) r = dh / 2;
    int32_t r2 = r * r;

    int32_t y0 = dy < 0 ? 0 : dy;
    int32_t y1 = dy + dh > sh ? sh : dy + dh;
    int32_t x0 = dx < 0 ? 0 : dx;
    int32_t x1 = dx + dw > sw ? sw : dx + dw;

    for (int32_t y = y0; y < y1; y++) {
        uint32_t* drow = dst_px + (size_t)y * (size_t)dstride;
        int32_t ly = y - dy;
        int32_t cy = y - oy;
        const uint32_t* srow = (cy >= 0 && cy < ch)
                ? (s_cap_ptr + (size_t)cy * (size_t)cstride) : NULL;
        for (int32_t x = x0; x < x1; x++) {
            int32_t lx = x - dx;
            if (r > 0) {
                int32_t cx = (lx < r) ? (r - 1 - lx) : (lx >= dw - r ? (lx - (dw - r)) : 0);
                int32_t ry = (ly < r) ? (r - 1 - ly) : (ly >= dh - r ? (ly - (dh - r)) : 0);
                if (cx > 0 && ry > 0 && cx * cx + ry * ry > r2)
                    continue;
            }
            int32_t sx = x - ox;
            if (srow != NULL && sx >= 0 && sx < cw) {
                drow[x] = srow[sx] | 0xFF000000u;
            } else {
                drow[x] = 0xFF080B12u;
            }
        }
    }
    return DESK_OK;
}

int32_t ewok_desk_pointer_grab(void* conn, int32_t win_id, uint8_t enable) {
    return desk_pointer_grab((desk_conn_t*)conn, win_id, enable != 0);
}

int32_t ewok_desk_win_subscribe(void* conn, uint8_t enable, uint32_t filter) {
    return desk_win_subscribe((desk_conn_t*)conn, enable != 0, filter);
}

typedef struct {
    int32_t  win_id;
    uint32_t type;
    uint32_t state;
    uint32_t flags;
    int32_t  x;
    int32_t  y;
    int32_t  w;
    int32_t  h;
    uint32_t z;
    uint8_t  focused;
    uint8_t  mapped;
    uint8_t  _pad[2];
} ewok_win_info_t;

int32_t ewok_desk_win_list(void* conn, uint32_t filter,
                           ewok_win_info_t* out, uint32_t cap, uint32_t* out_total) {
    if (conn == NULL || out == NULL || cap == 0) return -1;
    desk_win_info_t tmp[64];
    uint32_t n = cap > 64 ? 64 : cap;
    uint32_t total = 0;
    int32_t rc = desk_win_list((desk_conn_t*)conn, 0, n, filter, tmp, n, &total);
    if (rc != DESK_OK) return rc;
    uint32_t got = total < n ? total : n;
    for (uint32_t i = 0; i < got; i++) {
        out[i].win_id  = tmp[i].win_id;
        out[i].type    = tmp[i].type;
        out[i].state   = tmp[i].state;
        out[i].flags   = tmp[i].flags;
        out[i].x       = tmp[i].x;
        out[i].y       = tmp[i].y;
        out[i].w       = tmp[i].w;
        out[i].h       = tmp[i].h;
        out[i].z       = tmp[i].z;
        out[i].focused = tmp[i].focused ? 1 : 0;
        out[i].mapped  = tmp[i].mapped ? 1 : 0;
        out[i]._pad[0] = out[i]._pad[1] = 0;
    }
    if (out_total != NULL) *out_total = total;
    return (int32_t)got;
}

int32_t ewok_desk_win_get_text(void* conn, int32_t win_id, uint32_t field,
                               uint8_t* out, uint32_t cap) {
    if (conn == NULL || out == NULL || cap == 0) return -1;
    uint32_t len = 0;
    int32_t rc = desk_win_get_text((desk_conn_t*)conn, win_id, field, (char*)out, cap, &len);
    if (rc != DESK_OK) return -1;
    return (int32_t)(len < cap ? len : cap - 1);
}

/* ---- Events -------------------------------------------------------------- */

typedef struct {
    uint16_t type;
    uint16_t flags;
    int32_t  win_id;
    int32_t  i0;
    int32_t  i1;
    int32_t  i2;
    int32_t  i3;
    uint32_t u0;
    uint32_t u1;
    uint32_t u2;
    uint32_t u3;
    uint32_t text_len;
    uint8_t  text[64];
} ewok_desk_event_t;

static void flatten_event(const desk_event_t* src, ewok_desk_event_t* dst) {
    memset(dst, 0, sizeof(*dst));
    dst->type  = src->hdr.type;
    dst->flags = src->hdr.flags;
    switch (src->hdr.type) {
    case DESK_EVT_POINTER_ENTER:
        dst->win_id = src->u.pointer_enter.win_id;
        dst->i0     = src->u.pointer_enter.x;
        dst->i1     = src->u.pointer_enter.y;
        break;
    case DESK_EVT_POINTER_LEAVE:
        dst->win_id = src->u.win_simple.win_id;
        break;
    case DESK_EVT_POINTER_MOTION:
        dst->win_id = src->u.pointer_motion.win_id;
        dst->i0     = src->u.pointer_motion.x;
        dst->i1     = src->u.pointer_motion.y;
        dst->i2     = src->u.pointer_motion.dx;
        dst->i3     = src->u.pointer_motion.dy;
        dst->u2     = src->u.pointer_motion.modifiers;
        break;
    case DESK_EVT_POINTER_BUTTON:
        dst->win_id = src->u.pointer_button.win_id;
        dst->i0     = src->u.pointer_button.x;
        dst->i1     = src->u.pointer_button.y;
        dst->u0     = src->u.pointer_button.button;
        dst->u1     = src->u.pointer_button.buttons;
        dst->u2     = src->u.pointer_button.modifiers;
        break;
    case DESK_EVT_POINTER_AXIS:
        dst->win_id = src->u.pointer_axis.win_id;
        dst->i0     = src->u.pointer_axis.x;
        dst->i1     = src->u.pointer_axis.y;
        dst->i2     = src->u.pointer_axis.value;
        dst->u0     = src->u.pointer_axis.axis;
        dst->u2     = src->u.pointer_axis.modifiers;
        break;
    case DESK_EVT_KEY_PRESS:
    case DESK_EVT_KEY_RELEASE:
        dst->win_id = src->u.key.win_id;
        dst->u0     = src->u.key.keycode;
        dst->u2     = src->u.key.modifiers;
        dst->u3     = src->u.key.repeat;
        break;
    case DESK_EVT_TEXT_INPUT:
        dst->win_id   = src->u.text_input.win_id;
        dst->text_len = src->u.text_input.len <= 64 ? src->u.text_input.len : 64;
        memcpy(dst->text, src->u.text_input.text, dst->text_len);
        break;
    case DESK_EVT_IME_PREEDIT:
        dst->win_id   = src->u.ime_preedit.win_id;
        dst->i0       = src->u.ime_preedit.cursor_begin;
        dst->i1       = src->u.ime_preedit.cursor_end;
        dst->text_len = src->u.ime_preedit.len <= 64 ? src->u.ime_preedit.len : 64;
        if (dst->text_len > 0)
            memcpy(dst->text, src->u.ime_preedit.text, dst->text_len);
        break;
    case DESK_EVT_GLOBAL_KEY:
        dst->u0       = src->u.global_key.keycode;
        dst->u1       = src->u.global_key.pressed;
        dst->u2       = src->u.global_key.modifiers;
        dst->u3       = src->u.global_key.grab_id;
        break;
    case DESK_EVT_TEXT_INPUT_STATE:
        dst->win_id   = src->u.text_input_state.win_id;
        dst->u0       = src->u.text_input_state.active;
        dst->u1       = src->u.text_input_state.purpose;
        dst->u2       = src->u.text_input_state.flags;
        dst->i0       = src->u.text_input_state.cursor_x;
        dst->i1       = src->u.text_input_state.cursor_y;
        dst->i2       = src->u.text_input_state.cursor_w;
        dst->i3       = src->u.text_input_state.cursor_h;
        break;
    case DESK_EVT_IME_KEY:
        dst->win_id   = src->u.ime_key.win_id;
        dst->u0       = src->u.ime_key.keycode;
        dst->u1       = src->u.ime_key.pressed;
        dst->u2       = src->u.ime_key.modifiers;
        dst->u3       = src->u.ime_key.ascii;
        break;
    case DESK_EVT_WIN_CONFIGURE:
        dst->win_id = src->u.win_configure.conf.win_id;
        dst->i0     = src->u.win_configure.conf.x;
        dst->i1     = src->u.win_configure.conf.y;
        dst->i2     = src->u.win_configure.conf.width;
        dst->i3     = src->u.win_configure.conf.height;
        dst->u0     = src->u.win_configure.conf.state;
        dst->u1     = src->u.win_configure.conf.flags;
        dst->u2     = src->u.win_configure.conf.epoch;
        break;
    case DESK_EVT_WIN_CLOSE:
    case DESK_EVT_WIN_FOCUS_IN:
    case DESK_EVT_WIN_FOCUS_OUT:
        dst->win_id = src->u.win_simple.win_id;
        dst->u0     = src->u.win_simple.value;
        break;
    case DESK_EVT_WIN_STATE:
        dst->win_id = src->u.win_state.win_id;
        dst->u0     = src->u.win_state.state;
        dst->u1     = src->u.win_state.epoch;
        break;
    case DESK_EVT_FRAME_DONE:
        dst->win_id = src->u.frame_done.win_id;
        dst->u0     = src->u.frame_done.frame_id;
        dst->u1     = src->u.frame_done.presentation_us;
        break;
    case DESK_EVT_WIN_INFO:
        dst->win_id = src->u.win_info.info.win_id;
        dst->u0     = src->u.win_info.kind;
        break;
    case DESK_EVT_DISPLAY_CHANGED:
        dst->u0     = src->u.display_changed.changed_mask;
        dst->i0     = (int32_t)src->u.display_changed.width;
        dst->i1     = (int32_t)src->u.display_changed.height;
        dst->u1     = src->u.display_changed.scale;
        dst->u2     = (uint32_t)src->u.display_changed.rotation;
        break;
    case DESK_EVT_THEME_CHANGED:
        dst->u0     = src->u.theme_changed.generation;
        dst->u1     = src->u.theme_changed.color_scheme;
        dst->u2     = src->u.theme_changed.accent_argb;
        break;
    case DESK_EVT_DISPLAY_POWER:
        dst->u0     = src->u.display_power.display_index;
        dst->u1     = src->u.display_power.power_state;
        dst->u2     = src->u.display_power.reason;
        break;
    case DESK_EVT_INSETS_CHANGED:
        dst->i0     = src->u.insets_changed.safe_top;
        dst->i1     = src->u.insets_changed.safe_bottom;
        dst->i2     = src->u.insets_changed.safe_left;
        dst->i3     = src->u.insets_changed.safe_right;
        dst->u0     = (uint32_t)(src->u.insets_changed.keyboard_height > 0
                            ? src->u.insets_changed.keyboard_height : 0);
        dst->u1     = src->u.insets_changed.keyboard_anim_ms;
        dst->u2     = src->u.insets_changed.flags;
        break;
    case DESK_EVT_WIN_LIFECYCLE:
        dst->win_id = src->u.win_lifecycle.win_id;
        dst->u0     = src->u.win_lifecycle.state;
        dst->u1     = src->u.win_lifecycle.reason;
        break;
    case DESK_EVT_TOUCH_DOWN:
    case DESK_EVT_TOUCH_MOTION:
    case DESK_EVT_TOUCH_UP:
    case DESK_EVT_TOUCH_CANCEL:
        dst->win_id = src->u.touch.win_id;
        dst->i0     = src->u.touch.x;
        dst->i1     = src->u.touch.y;
        dst->i2     = src->u.touch.slot;
        dst->i3     = src->u.touch.id;
        dst->u0     = src->u.touch.pressure;
        break;
    case DESK_EVT_GESTURE:
        dst->win_id = src->u.gesture.win_id;
        dst->i0     = src->u.gesture.x;
        dst->i1     = src->u.gesture.y;
        dst->i2     = src->u.gesture.dx;
        dst->i3     = src->u.gesture.dy;
        dst->u0     = src->u.gesture.kind;
        dst->u1     = src->u.gesture.fingers;
        dst->u2     = desk_gesture_meta_phase(src->u.gesture.reserved);
        dst->u3     = desk_gesture_meta_grab_id(src->u.gesture.reserved);
        break;
    default:
        break;
    }
}

int32_t ewok_desk_wait_event(void* conn, ewok_desk_event_t* out, int32_t timeout_ms) {
    if (conn == NULL || out == NULL) return -1;
    desk_event_t ev;
    int rc = desk_wait_event((desk_conn_t*)conn, &ev, (int)timeout_ms);
    if (rc == 1) flatten_event(&ev, out);
    return (int32_t)rc;
}

int32_t ewok_desk_peek_event(void* conn, ewok_desk_event_t* out) {
    if (conn == NULL || out == NULL) return 0;
    desk_event_t ev;
    if (!desk_peek_event((desk_conn_t*)conn, &ev)) return 0;
    flatten_event(&ev, out);
    return 1;
}

/* ---- Native VFS Directory Listing ---------------------------------------- */

typedef struct {
    char     name[128];
    uint32_t kind;   /* 0=unknown, 1=dir, 2=file, 3=link, 4=pipe, 5=char, 6=block */
    uint32_t mode;
    int64_t  size;
} ewok_vfs_entry_t;

static uint32_t map_vfs_kind(uint32_t type) {
    switch (FS_BASE_TYPE(type)) {
    case FS_TYPE_DIR:   return 1;
    case FS_TYPE_FILE:  return 2;
    case FS_TYPE_LINK:  return 3;
    case FS_TYPE_PIPE:  return 4;
    case FS_TYPE_CHAR:  return 5;
    case FS_TYPE_BLOCK: return 6;
    default:            return 0;
    }
}

/* Returns >= 0 entry count, -1 not found, -2 not a directory. */
int32_t ewok_vfs_list(const char* path, ewok_vfs_entry_t* out, uint32_t cap) {
    if (path == NULL || out == NULL || cap == 0) return -1;
    fsinfo_t info;
    memset(&info, 0, sizeof(info));
    if (vfs_get_by_name(path, &info) != 0) return -1;
    if (FS_BASE_TYPE(info.type) != FS_TYPE_DIR) return -2;
    uint32_t num = 0;
    fsinfo_t* kids = vfs_kids(&info, &num);
    uint32_t added = 0;
    for (uint32_t i = 0; kids != NULL && i < num && added < cap; i++) {
        const char* name = kids[i].name;
        if (name[0] == 0 || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        memset(&out[added], 0, sizeof(out[added]));
        strncpy(out[added].name, name, sizeof(out[added].name) - 1);
        out[added].kind = map_vfs_kind(kids[i].type);
        out[added].mode = kids[i].stat.mode;
        out[added].size = (int64_t)kids[i].stat.size;
        added++;
    }
    free(kids);
    return (int32_t)added;
}

/* ---- Background Image Decoding + Bilinear Scaling via libgraph ----------- */

/* The wallpaper is held in two forms, both in their own mappings so dropping one
 * hands its pages straight back instead of leaving a hole in the heap:
 *   src    - decoded pixels, cropped to what the screen shows (a few MB),
 *            reclaimed on idle by ewok_bg_trim() or immediately on clear.
 *   scaled - full-screen copy (22 MB at 2752x2064), allocated ONLY during
 *            consecutive multi-frame large repaints (e.g. home-screen paging),
 *            never on a single boot/static/wallpaper-switch paint; dropped
 *            after 2 s idle.
 * A source with more pixels than the screen is kept only in scaled form. */
typedef struct {
    char      path[256];
    int32_t   dw, dh, fit_mode;
    int32_t   sw, sh;              /* decoded image size */
    int32_t   cx, cy, cw, ch;      /* crop held in src */
    float     kx, ky, ox, oy;      /* dst -> image mapping */
    int32_t   rx0, ry0, rx1, ry1;  /* dst area the image covers */
    uint32_t* src;
    uint32_t* scaled;
    uint64_t  scaled_used_us;
    uint64_t  last_large_us;
    uint64_t  last_used_us;
} bg_cache_t;

static bg_cache_t g_bg;

static uint32_t* bg_map(size_t npx) {
    void* p = mmap(NULL, npx * 4u, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? NULL : (uint32_t*)p;
}

static void bg_unmap(uint32_t** p, size_t npx) {
    if (*p != NULL) munmap(*p, npx * 4u);
    *p = NULL;
}

static size_t bg_src_px(void)    { return (size_t)g_bg.cw * (size_t)g_bg.ch; }
static size_t bg_scaled_px(void) { return (size_t)g_bg.dw * (size_t)g_bg.dh; }

static void bg_reset(void) {
    bg_unmap(&g_bg.src, bg_src_px());
    bg_unmap(&g_bg.scaled, bg_scaled_px());
    memset(&g_bg, 0, sizeof(g_bg));
}

static inline int32_t bg_clampi(int32_t v, int32_t lo, int32_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Image coordinate sampled by destination pixel `d`, clamped to the image. */
static inline float bg_coord(int32_t d, float k, float o, int32_t limit) {
    float f = o + ((float)d + 0.5f) * k - 0.5f;
    if (f < 0.0f) return 0.0f;
    return f > (float)(limit - 1) ? (float)(limit - 1) : f;
}

/* Horizontal pass: one source row resampled to `n` destination pixels. */
static void bg_hrow(uint32_t* out, const uint32_t* row, const int32_t* xi,
                    const uint16_t* xw, int32_t n, int32_t last) {
    for (int32_t i = 0; i < n; i++) {
        int32_t x = xi[i];
        uint32_t p = row[x], q = row[x < last ? x + 1 : x];
        uint32_t w = xw[i], v = 256u - w;
        uint32_t rb = (((p & 0xFF00FFu) * v + (q & 0xFF00FFu) * w) >> 8) & 0xFF00FFu;
        uint32_t g  = (((p & 0x00FF00u) * v + (q & 0x00FF00u) * w) >> 8) & 0x00FF00u;
        out[i] = 0xFF000000u | rb | g;
    }
}

/* Vertical pass: out = a*(128-w)/128 + b*w/128, w in 0..128. */
static void bg_vlerp(uint32_t* out, const uint32_t* a, const uint32_t* b, uint32_t w, int32_t n) {
    int32_t i = 0;
#if defined(__aarch64__) || defined(__ARM_NEON)
    uint8x8_t vb = vdup_n_u8((uint8_t)w), va = vdup_n_u8((uint8_t)(128u - w));
    for (; i + 4 <= n; i += 4) {
        uint8x16_t pa = vreinterpretq_u8_u32(vld1q_u32(a + i));
        uint8x16_t pb = vreinterpretq_u8_u32(vld1q_u32(b + i));
        uint16x8_t lo = vmlal_u8(vmull_u8(vget_low_u8(pa), va), vget_low_u8(pb), vb);
        uint16x8_t hi = vmlal_u8(vmull_u8(vget_high_u8(pa), va), vget_high_u8(pb), vb);
        vst1q_u32(out + i, vreinterpretq_u32_u8(
            vcombine_u8(vrshrn_n_u16(lo, 7), vrshrn_n_u16(hi, 7))));
    }
#endif
    for (; i < n; i++) {
        uint32_t r = 0;
        for (int sh = 0; sh < 32; sh += 8)
            r |= ((((a[i] >> sh) & 0xFFu) * (128u - w) + ((b[i] >> sh) & 0xFFu) * w + 64u) >> 7) << sh;
        out[i] = r;
    }
}

/* Resamples g_bg.src into dst for [x0,x1) x [y0,y1). A pixel's value does not
 * depend on the rect asked for, so partial repaints join without seams. */
static bool bg_scale_rect(uint32_t* dst, uint32_t stride_px,
                          int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    int32_t ix0 = bg_clampi(g_bg.rx0, x0, x1), ix1 = bg_clampi(g_bg.rx1, ix0, x1);
    int32_t n = ix1 - ix0;
    size_t cap = (size_t)(n > 0 ? n : 1);
    uint8_t* tmp = (uint8_t*)malloc(cap * (4u + 4u + 4u + 2u));
    if (tmp == NULL) return false;
    uint32_t* rows[2] = { (uint32_t*)tmp, (uint32_t*)tmp + cap };
    int32_t*  xi = (int32_t*)(rows[1] + cap);
    uint16_t* xw = (uint16_t*)(xi + cap);
    int32_t   held[2] = { -1, -1 };

    for (int32_t i = 0; i < n; i++) {
        float f = bg_coord(ix0 + i, g_bg.kx, g_bg.ox, g_bg.sw);
        int32_t xf = (int32_t)f;
        xw[i] = (uint16_t)((f - (float)xf) * 256.0f);
        xi[i] = bg_clampi(xf - g_bg.cx, 0, g_bg.cw - 1);
    }
    for (int32_t y = y0; y < y1; y++) {
        uint32_t* out = dst + (size_t)y * stride_px;
        if (n <= 0 || y < g_bg.ry0 || y >= g_bg.ry1) {
            desk_simd_fill32(out + x0, 0xFF000000u, (size_t)(x1 - x0));
            continue;
        }
        if (ix0 > x0) desk_simd_fill32(out + x0, 0xFF000000u, (size_t)(ix0 - x0));
        if (x1 > ix1) desk_simd_fill32(out + ix1, 0xFF000000u, (size_t)(x1 - ix1));
        float f = bg_coord(y, g_bg.ky, g_bg.oy, g_bg.sh);
        int32_t yf = (int32_t)f;
        uint32_t w = (uint32_t)((f - (float)yf) * 128.0f);
        int32_t want[2] = { bg_clampi(yf - g_bg.cy, 0, g_bg.ch - 1),
                            bg_clampi(yf + 1 - g_bg.cy, 0, g_bg.ch - 1) };
        const uint32_t* use[2];
        for (int k = 0; k < 2; k++) {
            int slot = want[k] & 1;   /* neighbouring rows never share a slot */
            if (held[slot] != want[k]) {
                bg_hrow(rows[slot], g_bg.src + (size_t)want[k] * (size_t)g_bg.cw,
                        xi, xw, n, g_bg.cw - 1);
                held[slot] = want[k];
            }
            use[k] = rows[slot];
        }
        bg_vlerp(out + ix0, use[0], use[1], w, n);
    }
    free(tmp);
    return true;
}

static bool bg_build_scaled(void) {
    if (g_bg.scaled != NULL) return true;
    uint32_t* buf = bg_map(bg_scaled_px());
    if (buf == NULL) return false;
    if (!bg_scale_rect(buf, (uint32_t)g_bg.dw, 0, 0, g_bg.dw, g_bg.dh)) {
        bg_unmap(&buf, bg_scaled_px());
        return false;
    }
    g_bg.scaled = buf;
    return true;
}

static void bg_setup_geometry(int32_t sw, int32_t sh, int32_t dw, int32_t dh, int32_t fit_mode) {
    g_bg.sw = sw; g_bg.sh = sh;
    g_bg.dw = dw; g_bg.dh = dh;
    g_bg.fit_mode = fit_mode;
    g_bg.rx0 = 0; g_bg.ry0 = 0;
    g_bg.rx1 = dw; g_bg.ry1 = dh;
    g_bg.ox = 0.0f; g_bg.oy = 0.0f;
    g_bg.kx = (float)sw / (float)dw;
    g_bg.ky = (float)sh / (float)dh;
    if (fit_mode != 2) {
        bool contain = (fit_mode == 1);
        float k = contain ? (g_bg.kx > g_bg.ky ? g_bg.kx : g_bg.ky)
                          : (g_bg.kx < g_bg.ky ? g_bg.kx : g_bg.ky);
        g_bg.kx = g_bg.ky = k;
        g_bg.ox = ((float)sw - (float)dw * k) * 0.5f;
        g_bg.oy = ((float)sh - (float)dh * k) * 0.5f;
        if (contain) {
            int32_t rw = (int32_t)((float)sw / k), rh = (int32_t)((float)sh / k);
            g_bg.rx0 = (dw - rw) / 2; g_bg.ry0 = (dh - rh) / 2;
            g_bg.rx1 = g_bg.rx0 + rw; g_bg.ry1 = g_bg.ry0 + rh;
        }
    }
    /* "cover" hides part of the image: keep only the rows and columns sampled. */
    g_bg.cx = (int32_t)bg_coord(g_bg.rx0, g_bg.kx, g_bg.ox, sw);
    g_bg.cy = (int32_t)bg_coord(g_bg.ry0, g_bg.ky, g_bg.oy, sh);
    int32_t ex = (int32_t)bg_coord(g_bg.rx1 - 1, g_bg.kx, g_bg.ox, sw) + 2;
    int32_t ey = (int32_t)bg_coord(g_bg.ry1 - 1, g_bg.ky, g_bg.oy, sh) + 2;
    g_bg.cw = (ex > sw ? sw : ex) - g_bg.cx;
    g_bg.ch = (ey > sh ? sh : ey) - g_bg.cy;
}

typedef struct {
    struct jpeg_error_mgr pub;
    jmp_buf env;
} bg_jpeg_err_t;

static void bg_jpeg_error_exit(j_common_ptr cinfo) {
    bg_jpeg_err_t* err = (bg_jpeg_err_t*)cinfo->err;
    longjmp(err->env, 1);
}

/* Stream a JPEG wallpaper directly into the mmap-backed crop buffer one
 * scanline at a time (~8 KB row buffer), avoiding a full-image malloc on sbrk
 * (which otherwise leaves a permanent multi-MB heap hole after free()). */
static bool bg_load_jpeg_mmap(const char* path, int32_t dw, int32_t dh, int32_t fit_mode) {
    FILE* fp = fopen(path, "rb");
    if (fp == NULL) return false;
    uint8_t magic[2] = {0, 0};
    if (fread(magic, 1, 2, fp) != 2 || magic[0] != 0xFFu || magic[1] != 0xD8u) {
        fclose(fp);
        return false;
    }
    rewind(fp);

    struct jpeg_decompress_struct cinfo;
    bg_jpeg_err_t jerr;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = bg_jpeg_error_exit;
    if (setjmp(jerr.env) != 0) {
        jpeg_destroy_decompress(&cinfo);
        fclose(fp);
        bg_reset();
        return false;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_stdio_src(&cinfo, fp);
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        fclose(fp);
        return false;
    }
    cinfo.out_color_space = JCS_RGB;
    (void)jpeg_start_decompress(&cinfo);

    int32_t sw = (int32_t)cinfo.output_width;
    int32_t sh = (int32_t)cinfo.output_height;
    int32_t comps = (int32_t)cinfo.output_components;
    if (sw <= 0 || sh <= 0 || sw > 8192 || sh > 8192 || comps < 3) {
        jpeg_abort_decompress(&cinfo);
        jpeg_destroy_decompress(&cinfo);
        fclose(fp);
        return false;
    }

    bg_setup_geometry(sw, sh, dw, dh, fit_mode);
    g_bg.src = bg_map(bg_src_px());
    if (g_bg.src == NULL) {
        jpeg_abort_decompress(&cinfo);
        jpeg_destroy_decompress(&cinfo);
        fclose(fp);
        bg_reset();
        return false;
    }

    JSAMPARRAY row_buf = (*cinfo.mem->alloc_sarray)(
        (j_common_ptr)&cinfo, JPOOL_IMAGE, (JDIMENSION)((size_t)sw * (size_t)comps), 1);

    int32_t cy = g_bg.cy;
    int32_t end_y = cy + g_bg.ch;
    int32_t cx = g_bg.cx;
    int32_t cw = g_bg.cw;
    while ((int32_t)cinfo.output_scanline < sh) {
        int32_t y = (int32_t)cinfo.output_scanline;
        if (y >= end_y) break;
        (void)jpeg_read_scanlines(&cinfo, row_buf, 1);
        if (y < cy) continue;
        uint32_t* dst = g_bg.src + (size_t)(y - cy) * (size_t)cw;
        const uint8_t* s = row_buf[0] + (size_t)cx * (size_t)comps;
        for (int32_t x = 0; x < cw; x++, s += comps) {
            dst[x] = 0xFF000000u | ((uint32_t)s[0] << 16) | ((uint32_t)s[1] << 8) | (uint32_t)s[2];
        }
    }

    if ((int32_t)cinfo.output_scanline < sh) {
        jpeg_abort_decompress(&cinfo);
    } else {
        (void)jpeg_finish_decompress(&cinfo);
    }
    jpeg_destroy_decompress(&cinfo);
    fclose(fp);
    return true;
}

static bool bg_load(const char* path, int32_t dw, int32_t dh, int32_t fit_mode) {
    if ((g_bg.src != NULL || g_bg.scaled != NULL) && g_bg.dw == dw && g_bg.dh == dh &&
        g_bg.fit_mode == fit_mode && strncmp(g_bg.path, path, sizeof(g_bg.path)) == 0) {
        return true;
    }
    bg_reset();   /* before decoding, so old and new never coexist */

    if (!bg_load_jpeg_mmap(path, dw, dh, fit_mode)) {
        graph_t* img = graph_image_new(path);
        if (img == NULL || img->buffer == NULL || img->w <= 0 || img->h <= 0) {
            if (img != NULL) graph_free(img);
            return false;
        }
        int32_t sw = img->w, sh = img->h;
        bg_setup_geometry(sw, sh, dw, dh, fit_mode);
        g_bg.src = bg_map(bg_src_px());
        if (g_bg.src == NULL) {
            graph_free(img);
            bg_reset();
            return false;
        }
        for (int32_t y = 0; y < g_bg.ch; y++) {
            memcpy(g_bg.src + (size_t)y * (size_t)g_bg.cw,
                   img->buffer + (size_t)(g_bg.cy + y) * (size_t)sw + (size_t)g_bg.cx,
                   (size_t)g_bg.cw * 4u);
        }
        graph_free(img);
    }
    snprintf(g_bg.path, sizeof(g_bg.path), "%s", path);

    if (bg_src_px() >= bg_scaled_px() && bg_build_scaled())
        bg_unmap(&g_bg.src, bg_src_px());
    return true;
}

static uint64_t ewok_bg_cache_bytes(void) {
    return (g_bg.src != NULL ? (uint64_t)bg_src_px() * 4u : 0u) +
           (g_bg.scaled != NULL ? (uint64_t)bg_scaled_px() * 4u : 0u);
}

/* Immediately drops all cached wallpaper mappings (e.g. switching to a solid backdrop). */
void ewok_bg_clear(void) {
    bg_reset();
}

/* Drops the full-screen scaled copy once unused for >=2 s, and releases the
 * entire decoded wallpaper cache once no wallpaper repaint occurred for idle_us. */
void ewok_bg_trim(uint64_t idle_us) {
    uint64_t now = ewok_time_us();
    uint64_t scaled_idle = idle_us < 2000000u ? idle_us : 2000000u;
    if (g_bg.scaled != NULL && g_bg.src != NULL &&
        now - g_bg.scaled_used_us >= scaled_idle) {
        bg_unmap(&g_bg.scaled, bg_scaled_px());
    }
    if ((g_bg.src != NULL || g_bg.scaled != NULL) &&
        now - g_bg.last_used_us >= idle_us) {
        bg_reset();
    }
}

/* Draws the wallpaper inside [cx, cx+cw) x [cy, cy+ch) of the destination.
 * fit_mode: 0=cover, 1=contain, 2=fill. Returns 1 on success, 0 on failure. */
int32_t ewok_blit_bg_scaled_rect(const char* path,
                                 uint32_t* dst,
                                 int32_t dw,
                                 int32_t dh,
                                 uint32_t dst_stride_bytes,
                                 int32_t fit_mode,
                                 int32_t cx,
                                 int32_t cy,
                                 int32_t cw,
                                 int32_t ch) {
    if (path == NULL || path[0] == 0 || dst == NULL || dw <= 0 || dh <= 0) return 0;
    int32_t x0 = cx < 0 ? 0 : cx;
    int32_t y0 = cy < 0 ? 0 : cy;
    int32_t x1 = (cx + cw) > dw ? dw : (cx + cw);
    int32_t y1 = (cy + ch) > dh ? dh : (cy + ch);
    if (x0 >= x1 || y0 >= y1) return 1;
    if (!bg_load(path, dw, dh, fit_mode)) return 0;

    uint64_t now = ewok_time_us();
    g_bg.last_used_us = now;

    uint32_t stride_px = dst_stride_bytes / 4u;
    size_t area = (size_t)(x1 - x0) * (size_t)(y1 - y0);
    bool large = area >= bg_scaled_px() / 8u;
    /* Only allocate the 22 MiB full-screen scaled cache when consecutive large
     * repaints arrive within 600 ms (active home-screen paging / drag), never
     * on a one-shot boot, wallpaper switch, or static desktop paint. */
    bool animating = large && g_bg.last_large_us != 0u && (now - g_bg.last_large_us) <= 600000u;
    if (large) g_bg.last_large_us = now;
    if (g_bg.scaled == NULL && (!animating || !bg_build_scaled()))
        return bg_scale_rect(dst, stride_px, x0, y0, x1, y1) ? 1 : 0;
    if (large) g_bg.scaled_used_us = now;

    size_t span_bytes = (size_t)(x1 - x0) * sizeof(uint32_t);
    for (int32_t y = y0; y < y1; y++) {
        desk_simd_memcpy(dst + (size_t)y * (size_t)stride_px + (size_t)x0,
                         g_bg.scaled + (size_t)y * (size_t)dw + (size_t)x0,
                         span_bytes);
    }
    return 1;
}

/* ---- Memory Diagnostics --------------------------------------------------- */

extern void ewok_heap_stat(uint32_t* blocks, uint32_t* free_blocks,
                           uint32_t* used_bytes, uint32_t* free_bytes,
                           uint32_t* free_list_len, uint32_t* free_list_max);

/* out: [live blocks, free blocks, live bytes, free (hole) bytes, wallpaper bytes].
 * Walks the whole heap block chain: call on demand only. */
void ewok_mem_stat(uint64_t out[5]) {
    uint32_t blocks = 0, free_blocks = 0, used = 0, hole = 0, fl = 0, flmax = 0;
    ewok_heap_stat(&blocks, &free_blocks, &used, &hole, &fl, &flmax);
    out[0] = blocks - free_blocks;
    out[1] = free_blocks;
    out[2] = used;
    out[3] = hole;
    out[4] = ewok_bg_cache_bytes();
}

/* ---- Detached Process Launch -------------------------------------------- */

int32_t ewok_spawn_detached(const char* const* argv, int32_t argc) {
    if (argv == NULL || argc <= 0 || argv[0] == NULL) return -1;
    int pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        proc_detach();
        /* Propagate executable path as X_APP_NAME so legacy EwokOS X apps populate
         * xinfo->name consistently for Dock/Recents/running-dot identification. */
        setenv("X_APP_NAME", argv[0], 1);
        char* cargv[32];
        int n = argc < 31 ? argc : 31;
        for (int i = 0; i < n; i++) cargv[i] = (char*)argv[i];
        cargv[n] = NULL;
        execv(cargv[0], cargv);
        _exit(127);
    }
    return (int32_t)pid;
}

/* ---- Direct-to-shm DUI Rendering Primitives ------------------------------ */

static dui_font_t* ensure_dui_font(int32_t role) {
    static bool s_fonts_ready = false;
    if (!s_fonts_ready) {
        s_fonts_ready = true;
        dui_font_init();
    }
    dui_font_role_t r = (role == 1) ? DUI_FONT_ROLE_MONO
                      : (role == 2) ? DUI_FONT_ROLE_TITLE
                                    : DUI_FONT_ROLE_UI;
    dui_font_t* f = dui_font_role(r);
    return f != NULL ? f : dui_font_role(DUI_FONT_ROLE_DEFAULT);
}

void ewok_dui_clear(uint32_t* pixels, int32_t w, int32_t h, uint32_t stride_bytes, uint32_t argb) {
    if (pixels == NULL || w <= 0 || h <= 0) return;
    uint32_t stride_px = stride_bytes / 4u;
    if (stride_px == (uint32_t)w) {
        desk_simd_fill32(pixels, argb, (size_t)w * (size_t)h);
        return;
    }
    for (int32_t y = 0; y < h; y++) {
        desk_simd_fill32(pixels + (size_t)y * stride_px, argb, (size_t)w);
    }
}

void ewok_dui_clear_rect(uint32_t* pixels, int32_t w, int32_t h, uint32_t stride_bytes,
                         int32_t x, int32_t y, int32_t rw, int32_t rh, uint32_t argb) {
    if (pixels == NULL || w <= 0 || h <= 0 || rw <= 0 || rh <= 0) return;
    int32_t x0 = x < 0 ? 0 : x;
    int32_t y0 = y < 0 ? 0 : y;
    int32_t x1 = (x + rw > w) ? w : (x + rw);
    int32_t y1 = (y + rh > h) ? h : (y + rh);
    if (x0 >= x1 || y0 >= y1) return;
    uint32_t stride_px = stride_bytes / 4u;
    size_t span = (size_t)(x1 - x0);
    for (int32_t py = y0; py < y1; py++) {
        desk_simd_fill32(pixels + (size_t)py * stride_px + (size_t)x0, argb, span);
    }
}

static bool s_rclip_active = false;
static int32_t s_rclip_x = 0, s_rclip_y = 0, s_rclip_w = 0, s_rclip_h = 0, s_rclip_r = 0;

void ewok_dui_set_clip(int32_t x, int32_t y, int32_t w, int32_t h) {
    dui_draw_set_clip(x, y, w, h);
}

void ewok_dui_clear_clip(void) {
    s_rclip_active = false;
    dui_draw_clear_clip();
}

void ewok_dui_set_clip_rrect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r) {
    if (w > 0 && h > 0 && r > 0) {
        s_rclip_active = true;
        s_rclip_x = x;
        s_rclip_y = y;
        s_rclip_w = w;
        s_rclip_h = h;
        s_rclip_r = r;
    } else {
        s_rclip_active = false;
    }
    dui_draw_set_clip_rrect(x, y, w, h, r);
}

void ewok_dui_clear_clip_rrect(void) {
    s_rclip_active = false;
    dui_draw_clear_clip_rrect();
}

void ewok_dui_fill_rrect(uint32_t* pixels, int32_t w, int32_t h, uint32_t stride_bytes,
                         int32_t x, int32_t y, int32_t rw, int32_t rh,
                         int32_t radius, uint32_t argb) {
    if (pixels == NULL || w <= 0 || h <= 0 || rw <= 0 || rh <= 0) return;
    gfx_t g;
    gfx_init(&g, pixels, (uint32_t)w, (uint32_t)h, stride_bytes);
    dui_draw_rrect_fill(&g, x, y, rw, rh, radius > 0 ? radius : 0, argb);
}

void ewok_dui_gradient(uint32_t* pixels, int32_t w, int32_t h, uint32_t stride_bytes,
                       int32_t x, int32_t y, int32_t rw, int32_t rh,
                       int32_t radius, uint32_t c0, uint32_t c1, uint8_t horizontal) {
    if (pixels == NULL || w <= 0 || h <= 0 || rw <= 0 || rh <= 0) return;
    gfx_t g;
    gfx_init(&g, pixels, (uint32_t)w, (uint32_t)h, stride_bytes);
    dui_draw_gradient(&g, x, y, rw, rh, radius > 0 ? radius : 0, c0, c1, horizontal ? 1 : 0);
}

void ewok_dui_stroke_rrect(uint32_t* pixels, int32_t w, int32_t h, uint32_t stride_bytes,
                           int32_t x, int32_t y, int32_t rw, int32_t rh,
                           int32_t radius, int32_t thickness, uint32_t argb) {
    if (pixels == NULL || w <= 0 || h <= 0 || rw <= 0 || rh <= 0 || thickness <= 0) return;
    gfx_t g;
    gfx_init(&g, pixels, (uint32_t)w, (uint32_t)h, stride_bytes);
    dui_draw_rrect_outline(&g, x, y, rw, rh, radius > 0 ? radius : 0, thickness, argb);
}

void ewok_dui_shadow(uint32_t* pixels, int32_t w, int32_t h, uint32_t stride_bytes,
                     int32_t x, int32_t y, int32_t rw, int32_t rh,
                     int32_t radius, int32_t blur, int32_t dx, int32_t dy, uint32_t argb) {
    if (pixels == NULL || w <= 0 || h <= 0 || rw <= 0 || rh <= 0 || blur <= 0) return;
    gfx_t g;
    gfx_init(&g, pixels, (uint32_t)w, (uint32_t)h, stride_bytes);
    dui_draw_shadow(&g, x + dx, y, rw, rh, radius > 0 ? radius : 0, blur, dy, argb);
}

void ewok_dui_draw_text(uint32_t* pixels, int32_t w, int32_t h, uint32_t stride_bytes,
                        int32_t x, int32_t y, int32_t box_w, int32_t box_h,
                        uint8_t has_box_w, uint8_t has_box_h,
                        uint32_t argb, int32_t size,
                        uint8_t bold, uint8_t align, uint8_t vcenter, int32_t role,
                        uint8_t has_clip, int32_t cx, int32_t cy, int32_t cw, int32_t ch,
                        const char* text) {
    if (pixels == NULL || text == NULL || text[0] == 0 || w <= 0 || h <= 0) return;
    gfx_t g;
    gfx_init(&g, pixels, (uint32_t)w, (uint32_t)h, stride_bytes);
    dui_font_t* f = ensure_dui_font(role);
    int32_t px = size < 8 ? 8 : size;
    dui_align_t al = align == 1 ? DUI_ALIGN_CENTER
                   : align == 2 ? DUI_ALIGN_RIGHT
                                : DUI_ALIGN_LEFT;
    if (has_box_w) {
        int32_t bh = has_box_h ? box_h : dui_font_height(f, px);
        dui_text_draw_box_styled(&g, f, px, x, y, box_w, bh, text, argb,
                                 bold != 0, al, vcenter != 0,
                                 has_clip != 0, cx, cy, cw, ch);
    } else {
        dui_text_draw_styled(&g, f, px, x, y, text, argb,
                             bold != 0, has_clip != 0, cx, cy, cw, ch);
    }
}

static inline float bridge_rrect_sdf(float px, float py,
        float x, float y, float w, float h, float r) {
    float hw = w * 0.5f, hh = h * 0.5f;
    float cx = x + hw, cy = y + hh;
    float rr = r < (hw < hh ? hw : hh) ? r : (hw < hh ? hw : hh);
    float qx = (px >= cx ? px - cx : cx - px) - (hw - rr);
    float qy = (py >= cy ? py - cy : cy - py) - (hh - rr);
    float ox = qx > 0.0f ? qx : 0.0f;
    float oy = qy > 0.0f ? qy : 0.0f;
    float outside = __builtin_sqrtf(ox * ox + oy * oy);
    float inside = (qx > qy ? qx : qy);
    if (inside > 0.0f) inside = 0.0f;
    return outside + inside - rr;
}

static inline uint32_t bridge_blend_argb_cov(uint32_t dst, const uint8_t* sp, uint32_t cov256) {
    uint32_t sa = ((uint32_t)sp[0] * cov256) >> 8;
    if (sa == 0u) return dst;
    uint32_t sr = sp[1], sg = sp[2], sb = sp[3];
    if (sa >= 255u) return 0xFF000000u | (sr << 16) | (sg << 8) | sb;
    uint32_t da = dst >> 24;
    uint32_t inv = 255u - sa;
    uint32_t dr = (dst >> 16) & 0xFFu, dg = (dst >> 8) & 0xFFu, db = dst & 0xFFu;
    if (da == 255u) {
        uint32_t r = sr * sa + dr * inv + 128u; r = (r + (r >> 8)) >> 8;
        uint32_t g = sg * sa + dg * inv + 128u; g = (g + (g >> 8)) >> 8;
        uint32_t b = sb * sa + db * inv + 128u; b = (b + (b >> 8)) >> 8;
        return 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    uint32_t oa = sa + ((da * inv + 128u) >> 8);
    if (oa == 0u) return 0u;
    uint32_t r = (sr * sa * 255u + dr * da * inv + (oa * 255u) / 2u) / (oa * 255u);
    uint32_t g = (sg * sa * 255u + dg * da * inv + (oa * 255u) / 2u) / (oa * 255u);
    uint32_t b = (sb * sa * 255u + db * da * inv + (oa * 255u) / 2u) / (oa * 255u);
    if (r > 255u) r = 255u;
    if (g > 255u) g = 255u;
    if (b > 255u) b = 255u;
    return (oa << 24) | (r << 16) | (g << 8) | b;
}

void ewok_dui_blit_argb(uint32_t* pixels, int32_t w, int32_t h, uint32_t stride_bytes,
                        const uint8_t* src_argb, int32_t sw, int32_t sh,
                        int32_t dx, int32_t dy,
                        uint8_t has_clip, int32_t cx, int32_t cy, int32_t cw, int32_t ch) {
    if (pixels == NULL || src_argb == NULL || w <= 0 || h <= 0 || sw <= 0 || sh <= 0) return;
    int32_t stride_px = (int32_t)(stride_bytes / 4u);
    int32_t cx0 = has_clip ? (cx < 0 ? 0 : cx) : 0;
    int32_t cy0 = has_clip ? (cy < 0 ? 0 : cy) : 0;
    int32_t cx1 = has_clip ? (cx + cw > w ? w : cx + cw) : w;
    int32_t cy1 = has_clip ? (cy + ch > h ? h : cy + ch) : h;

    int32_t x0 = dx < cx0 ? (cx0 - dx) : 0;
    int32_t y0 = dy < cy0 ? (cy0 - dy) : 0;
    int32_t x1 = (dx + sw > cx1) ? (cx1 - dx) : sw;
    int32_t y1 = (dy + sh > cy1) ? (cy1 - dy) : sh;
    if (x0 >= x1 || y0 >= y1) return;

    if (!s_rclip_active) {
        size_t span = (size_t)(x1 - x0);
        for (int32_t j = y0; j < y1; j++) {
            uint32_t* drow = pixels + (size_t)(dy + j) * (size_t)stride_px + (size_t)(dx + x0);
            const uint8_t* srow = src_argb + ((size_t)j * (size_t)sw + (size_t)x0) * 4u;
            desk_simd_blend_argb_bytes(drow, srow, span);
        }
        return;
    }

    float rfx = (float)s_rclip_x, rfy = (float)s_rclip_y;
    float rfw = (float)s_rclip_w, rfh = (float)s_rclip_h, rfr = (float)s_rclip_r;
    int32_t dst_x0 = dx + x0, dst_x1 = dx + x1;
    for (int32_t j = y0; j < y1; j++) {
        int32_t py = dy + j;
        uint32_t* drow = pixels + (size_t)py * (size_t)stride_px;
        const uint8_t* srow = src_argb + ((size_t)j * (size_t)sw) * 4u;
        int32_t is0 = dst_x0, is1 = dst_x1;
        dui_rrect_inner_span(py, s_rclip_x, s_rclip_y, s_rclip_w, s_rclip_h, s_rclip_r, 1, &is0, &is1);
        if (is0 < dst_x0) is0 = dst_x0;
        if (is1 > dst_x1) is1 = dst_x1;
        if (is1 < is0) is1 = is0;

        for (int32_t px = dst_x0; px < is0; px++) {
            float d = bridge_rrect_sdf((float)px + 0.5f, (float)py + 0.5f, rfx, rfy, rfw, rfh, rfr);
            float cov = 0.5f - d;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            uint32_t cov256 = (uint32_t)(cov * 256.0f + 0.5f);
            drow[px] = bridge_blend_argb_cov(drow[px], srow + (size_t)(px - dx) * 4u, cov256);
        }
        if (is1 > is0) {
            desk_simd_blend_argb_bytes(drow + is0, srow + (size_t)(is0 - dx) * 4u, (size_t)(is1 - is0));
        }
        for (int32_t px = is1; px < dst_x1; px++) {
            float d = bridge_rrect_sdf((float)px + 0.5f, (float)py + 0.5f, rfx, rfy, rfw, rfh, rfr);
            float cov = 0.5f - d;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            uint32_t cov256 = (uint32_t)(cov * 256.0f + 0.5f);
            drow[px] = bridge_blend_argb_cov(drow[px], srow + (size_t)(px - dx) * 4u, cov256);
        }
    }
}

/* ---- Subsurface SHM control & status channel ----------------------------- */

#define EWOK_SUB_CTL_MAGIC 0x44535542u /* "DSUB" */
#define EWOK_SUB_CTL_SIZE  4096u

typedef struct {
    uint32_t magic;
    volatile uint32_t cmd_seq;
    volatile uint32_t cmd_ack;
    volatile uint32_t status_seq;
    char cmd_buf[512];
    char status_buf[3072];
} ewok_sub_ctl_shm_t;

void* ewok_sub_ctl_create(int32_t* out_shm_id) {
    static uint32_t seq = 1;
    if (out_shm_id == NULL) return NULL;
    *out_shm_id = -1;
    for (int i = 0; i < 16; i++) {
        uint32_t s = seq++;
        key_t key = (key_t)(0x44535542u + (((uint32_t)getpid() & 0xffffu) << 16) + (s & 0xffffu));
        if (key == 0 || key == IPC_PRIVATE) key = (key_t)(s | 1u);
        int32_t id = shmget(key, (int)EWOK_SUB_CTL_SIZE, 0666 | IPC_CREAT | IPC_EXCL);
        if (id > 0) {
            void* p = shmat(id, NULL, 0);
            if (p != NULL && p != (void*)-1) {
                memset(p, 0, EWOK_SUB_CTL_SIZE);
                ewok_sub_ctl_shm_t* ctl = (ewok_sub_ctl_shm_t*)p;
                ctl->magic = EWOK_SUB_CTL_MAGIC;
                __sync_synchronize();
                *out_shm_id = id;
                return p;
            }
            shmctl(id, IPC_RMID, NULL);
        }
    }
    return NULL;
}

int32_t ewok_sub_ctl_send_cmd(void* ptr, const char* cmd) {
    if (ptr == NULL || cmd == NULL) return -1;
    ewok_sub_ctl_shm_t* ctl = (ewok_sub_ctl_shm_t*)ptr;
    if (ctl->magic != EWOK_SUB_CTL_MAGIC) return -1;
    size_t n = strlen(cmd);
    if (n >= sizeof(ctl->cmd_buf)) n = sizeof(ctl->cmd_buf) - 1;
    memcpy(ctl->cmd_buf, cmd, n);
    ctl->cmd_buf[n] = '\0';
    __sync_synchronize();
    ctl->cmd_seq++;
    return 0;
}

int32_t ewok_sub_ctl_read_status(void* ptr, char* out, uint32_t cap) {
    if (ptr == NULL || out == NULL || cap < 2) return -1;
    ewok_sub_ctl_shm_t* ctl = (ewok_sub_ctl_shm_t*)ptr;
    if (ctl->magic != EWOK_SUB_CTL_MAGIC) return -1;
    for (int tries = 0; tries < 8; tries++) {
        uint32_t s1 = ctl->status_seq;
        if (s1 == 0 || (s1 & 1u) != 0u) continue;
        __sync_synchronize();
        size_t n = strnlen(ctl->status_buf, sizeof(ctl->status_buf) - 1);
        if (n >= cap) n = cap - 1;
        memcpy(out, ctl->status_buf, n);
        out[n] = '\0';
        __sync_synchronize();
        uint32_t s2 = ctl->status_seq;
        if (s1 == s2) return (int32_t)n;
    }
    return -1;
}

void ewok_sub_ctl_destroy(int32_t shm_id, void* ptr) {
    if (ptr != NULL && ptr != (void*)-1)
        shmdt(ptr);
    if (shm_id > 0)
        shmctl(shm_id, IPC_RMID, NULL);
}

/* ---- Real Device Control (/dev/net0, /dev/wl0, /dev/bt0) & Sockets ------- */

int32_t ewok_dev_exists(const char* dev_path) {
    if (dev_path == NULL || dev_path[0] == '\0')
        return 0;
    return (dev_get_pid(dev_path) > 0) ? 1 : 0;
}

int32_t ewok_dev_cmd(const char* dev_path, const char* cmd, char* out, uint32_t cap) {
    if (dev_path == NULL || cmd == NULL || out == NULL || cap < 2)
        return -1;
    out[0] = '\0';
    if (!ewok_dev_exists(dev_path))
        return -2;
    char* ret = dev_cmd(dev_path, cmd);
    if (ret == NULL)
        return -3;
    size_t n = strlen(ret);
    if (n >= cap)
        n = cap - 1;
    if (n > 0)
        memcpy(out, ret, n);
    out[n] = '\0';
    free(ret);
    return (int32_t)n;
}

static int resolve_ipv4(const char* host, struct in_addr* out_addr) {
    if (host == NULL || host[0] == '\0' || out_addr == NULL)
        return -1;
    if (inet_pton(AF_INET, host, out_addr) == 1)
        return 0;
    struct hostent* he = gethostbyname(host);
    if (he == NULL || he->h_addr_list == NULL || he->h_addr_list[0] == NULL)
        return -2;
    memcpy(out_addr, he->h_addr_list[0], sizeof(struct in_addr));
    return 0;
}

static void apply_sock_timeouts(int fd, int32_t timeout_ms) {
    if (timeout_ms < 200) timeout_ms = 200;
    if (timeout_ms > 15000) timeout_ms = 15000;
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

int32_t ewok_net_tcp_probe(const char* host, uint16_t port, int32_t timeout_ms, int32_t* out_rtt_ms) {
    if (out_rtt_ms != NULL)
        *out_rtt_ms = -1;
    if (host == NULL || port == 0)
        return -1;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (resolve_ipv4(host, &addr.sin_addr) != 0)
        return -2;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -3;
    apply_sock_timeouts(fd, timeout_ms);
    uint64_t t0 = ewok_time_us();
    int rc = connect(fd, (struct sockaddr*)&addr, sizeof(addr));
    uint64_t t1 = ewok_time_us();
    close(fd);
    if (rc < 0)
        return -4;
    if (out_rtt_ms != NULL) {
        uint64_t dt_us = (t1 >= t0) ? (t1 - t0) : 0;
        *out_rtt_ms = (int32_t)(dt_us / 1000u);
    }
    return 0;
}

int32_t ewok_net_http_request(
    const char* host,
    uint16_t port,
    const char* method,
    const char* path,
    const char* req_body,
    uint32_t req_body_len,
    int32_t timeout_ms,
    char* out,
    uint32_t out_cap
) {
    if (host == NULL || port == 0 || out == NULL || out_cap < 2)
        return -1;
    out[0] = '\0';
    if (method == NULL || method[0] == '\0')
        method = "GET";
    if (path == NULL || path[0] == '\0')
        path = "/";

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (resolve_ipv4(host, &addr.sin_addr) != 0)
        return -2;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -3;
    apply_sock_timeouts(fd, timeout_ms);

    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -4;
    }

    char hdr[1024];
    int hlen;
    bool needs_empty_cl = (strcmp(method, "POST") == 0 || strcmp(method, "PUT") == 0);
    if (req_body != NULL && req_body_len > 0) {
        hlen = snprintf(hdr, sizeof(hdr),
            "%s %s HTTP/1.0\r\n"
            "Host: %s:%u\r\n"
            "User-Agent: EwokOS-NSH/1.3\r\n"
            "Content-Type: application/json\r\n"
            "Content-Length: %u\r\n"
            "Connection: close\r\n\r\n",
            method, path, host, (unsigned)port, (unsigned)req_body_len);
    } else if (needs_empty_cl) {
        hlen = snprintf(hdr, sizeof(hdr),
            "%s %s HTTP/1.0\r\n"
            "Host: %s:%u\r\n"
            "User-Agent: EwokOS-NSH/1.3\r\n"
            "Content-Length: 0\r\n"
            "Connection: close\r\n\r\n",
            method, path, host, (unsigned)port);
    } else {
        hlen = snprintf(hdr, sizeof(hdr),
            "%s %s HTTP/1.0\r\n"
            "Host: %s:%u\r\n"
            "User-Agent: EwokOS-NSH/1.3\r\n"
            "Connection: close\r\n\r\n",
            method, path, host, (unsigned)port);
    }
    if (hlen <= 0 || (size_t)hlen >= sizeof(hdr)) {
        close(fd);
        return -5;
    }

    int sent = 0;
    while (sent < hlen) {
        int n = send(fd, hdr + sent, (size_t)(hlen - sent), 0);
        if (n <= 0) {
            close(fd);
            return -6;
        }
        sent += n;
    }
    if (req_body != NULL && req_body_len > 0) {
        uint32_t bsent = 0;
        while (bsent < req_body_len) {
            int n = send(fd, req_body + bsent, (size_t)(req_body_len - bsent), 0);
            if (n <= 0) {
                close(fd);
                return -6;
            }
            bsent += (uint32_t)n;
        }
    }

    uint32_t total = 0;
    uint32_t max_read = out_cap - 1;
    while (total < max_read) {
        int n = recv(fd, out + total, (size_t)(max_read - total), 0);
        if (n <= 0)
            break;
        total += (uint32_t)n;
    }
    out[total] = '\0';
    close(fd);
    return (int32_t)total;
}

/* ---- Raw TCP Socket Primitives (for WebSocket / streaming clients) ------- */

int32_t ewok_tcp_connect(const char* host, uint16_t port, int32_t timeout_ms) {
    if (host == NULL || port == 0)
        return -1;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (resolve_ipv4(host, &addr.sin_addr) != 0)
        return -2;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -3;
    apply_sock_timeouts(fd, timeout_ms);
    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -4;
    }
    return fd;
}

int32_t ewok_tcp_set_nonblock(int32_t fd, int32_t enable) {
    if (fd < 0)
        return -1;
    if (enable) {
        /* Clear SO_RCVTIMEO/SO_SNDTIMEO so netd's blocking-recv deadline sweeper
         * never trips ETIMEDOUT on an idle non-blocking WebSocket connection. */
        struct timeval zero_tv;
        zero_tv.tv_sec = 0;
        zero_tv.tv_usec = 0;
        (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &zero_tv, sizeof(zero_tv));
        (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &zero_tv, sizeof(zero_tv));
    }
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0)
        flags = 0;
    if (enable)
        flags |= O_NONBLOCK;
    else
        flags &= ~O_NONBLOCK;
    return fcntl(fd, F_SETFL, flags);
}

int32_t ewok_tcp_send(int32_t fd, const uint8_t* data, uint32_t len) {
    if (fd < 0 || (data == NULL && len > 0))
        return -1;
    if (len == 0)
        return 0;
    uint32_t sent = 0;
    int spins = 0;
    while (sent < len) {
        errno = 0;
        int n = send(fd, data + sent, (size_t)(len - sent), 0);
        if (n > 0) {
            sent += (uint32_t)n;
            spins = 0;
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && spins < 200) {
            spins++;
            usleep(2000);
            continue;
        }
        return -1;
    }
    return (int32_t)sent;
}

/* Returns >0 bytes read, 0 on EOF, -2 on EAGAIN/EWOULDBLOCK, -1 on error. */
int32_t ewok_tcp_recv(int32_t fd, uint8_t* out, uint32_t cap) {
    if (fd < 0 || out == NULL || cap == 0)
        return -1;
    errno = 0;
    int n = recv(fd, out, (size_t)cap, 0);
    if (n > 0)
        return (int32_t)n;
    if (n == 0)
        return 0;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
        return -2;
    return -1;
}

void ewok_tcp_close(int32_t fd) {
    if (fd >= 0)
        close(fd);
}
