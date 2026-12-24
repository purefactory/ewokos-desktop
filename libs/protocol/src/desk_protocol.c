/* Desk Protocol v0.1 — message validation, size tables and version/caps
 * helpers. Freestanding C11: builds on host (tests) and on EwokOS.
 */
#include "desk/protocol.h"
#include <string.h>

/* ---- header init ---------------------------------------------------------- */

void desk_msg_hdr_init(desk_msg_hdr_t* hdr, uint16_t type, uint32_t seq, uint32_t size) {
    if (hdr == NULL)
        return;
    hdr->magic = DESK_MSG_MAGIC;
    hdr->type = type;
    hdr->flags = 0;
    hdr->size = size;
    hdr->seq = seq;
    hdr->status = DESK_OK;
    hdr->reserved = 0;
}

/* ---- size tables ----------------------------------------------------------
 * fixed >= 0 : exact payload size in bytes
 * fixed == -1: variable-length payload, min_payload is the fixed prefix size
 */
typedef struct {
    uint16_t type;
    int16_t  fixed;
    int16_t  min;
    int16_t  reply_fixed; /* >=0 fixed reply payload, -1 variable, 0 for empty */
    int16_t  reply_min;
} desk_req_info_t;

static const desk_req_info_t k_reqs[] = {
    { DESK_REQ_HELLO,                 (int16_t)sizeof(desk_req_hello_t),              0, (int16_t)sizeof(desk_rep_hello_t), 0 },
    { DESK_REQ_GET_DISPLAY,           (int16_t)sizeof(desk_req_get_display_t),        0, (int16_t)sizeof(desk_display_t), 0 },
    { DESK_REQ_DISCONNECT,            (int16_t)sizeof(desk_req_disconnect_t),         0, 0, 0 },
    { DESK_REQ_SET_DISPLAY_CONFIG,    (int16_t)sizeof(desk_req_set_display_config_t), 0, 0, 0 },
    { DESK_REQ_SET_DISPLAY_MODE,      (int16_t)sizeof(desk_req_set_display_mode_t),   0, 0, 0 },
    { DESK_REQ_SET_DISPLAY_POWER,     (int16_t)sizeof(desk_req_set_display_power_t),  0, 0, 0 },
    { DESK_REQ_SET_THEME,             (int16_t)sizeof(desk_req_set_theme_t),          0, 0, 0 },
    { DESK_REQ_GET_THEME,             (int16_t)sizeof(desk_req_get_theme_t),          0, (int16_t)sizeof(desk_rep_get_theme_t), 0 },
    { DESK_REQ_SET_INSETS,            (int16_t)sizeof(desk_req_set_insets_t),         0, 0, 0 },

    { DESK_REQ_SURFACE_CREATE,        (int16_t)sizeof(desk_req_surface_create_t),     0, (int16_t)sizeof(desk_rep_surface_create_t), 0 },
    { DESK_REQ_SURFACE_DESTROY,       (int16_t)sizeof(desk_req_surface_destroy_t),    0, 0, 0 },
    { DESK_REQ_SURFACE_COMMIT,        (int16_t)sizeof(desk_req_surface_commit_t),     0, 0, 0 },
    { DESK_REQ_SUBSURFACE_CREATE,     (int16_t)sizeof(desk_req_subsurface_create_t),  0, (int16_t)sizeof(desk_rep_subsurface_create_t), 0 },
    { DESK_REQ_SUBSURFACE_DESTROY,    (int16_t)sizeof(desk_req_subsurface_destroy_t), 0, 0, 0 },
    { DESK_REQ_SUBSURFACE_SET_RECT,   (int16_t)sizeof(desk_req_subsurface_set_rect_t),0, 0, 0 },
    { DESK_REQ_SUBSURFACE_SET_SURFACE,(int16_t)sizeof(desk_req_subsurface_set_surface_t), 0, 0, 0 },
    { DESK_REQ_QUERY_GPU,             (int16_t)sizeof(desk_req_query_gpu_t),          0, (int16_t)sizeof(desk_rep_query_gpu_t), 0 },

    { DESK_REQ_WIN_CREATE,            (int16_t)sizeof(desk_req_win_create_t),         0, (int16_t)sizeof(desk_win_configure_t), 0 },
    { DESK_REQ_WIN_DESTROY,           (int16_t)sizeof(desk_req_win_destroy_t),        0, 0, 0 },
    { DESK_REQ_WIN_SHOW,              (int16_t)sizeof(desk_req_win_show_t),           0, 0, 0 },
    { DESK_REQ_WIN_SET_TITLE,         (int16_t)sizeof(desk_req_win_set_title_t),      0, 0, 0 },
    { DESK_REQ_WIN_SET_APP_ID,        (int16_t)sizeof(desk_req_win_set_app_id_t),     0, 0, 0 },
    { DESK_REQ_WIN_SET_FLAGS,         (int16_t)sizeof(desk_req_win_set_flags_t),      0, 0, 0 },
    { DESK_REQ_WIN_SET_STATE,         (int16_t)sizeof(desk_req_win_set_state_t),      0, 0, 0 },
    { DESK_REQ_WIN_SET_SURFACE,       (int16_t)sizeof(desk_req_win_set_surface_t),    0, 0, 0 },
    { DESK_REQ_WIN_RAISE,             (int16_t)sizeof(desk_req_win_raise_t),          0, 0, 0 },
    { DESK_REQ_WIN_REQUEST_FOCUS,     (int16_t)sizeof(desk_req_win_request_focus_t),  0, 0, 0 },
    { DESK_REQ_WIN_SET_CURSOR,        (int16_t)sizeof(desk_req_win_set_cursor_t),     0, 0, 0 },
    { DESK_REQ_WIN_LIST,              (int16_t)sizeof(desk_req_win_list_t),           0, -1, (int16_t)sizeof(desk_rep_win_list_t) },
    { DESK_REQ_WIN_SUBSCRIBE,         (int16_t)sizeof(desk_req_win_subscribe_t),      0, 0, 0 },
    { DESK_REQ_WIN_GET_TEXT,          (int16_t)sizeof(desk_req_win_get_text_t),       0, -1, (int16_t)sizeof(desk_rep_win_text_t) },
    { DESK_REQ_WIN_ACTIVATE,          (int16_t)sizeof(desk_req_win_activate_t),       0, 0, 0 },
    { DESK_REQ_WIN_REQUEST_CLOSE,     (int16_t)sizeof(desk_req_win_request_close_t),  0, 0, 0 },
    { DESK_REQ_WIN_SET_GEOMETRY,      (int16_t)sizeof(desk_req_win_set_geometry_t),   0, 0, 0 },
    { DESK_REQ_WIN_SET_STRUT,         (int16_t)sizeof(desk_req_win_set_strut_t),      0, 0, 0 },
    { DESK_REQ_WIN_SET_PARENT,        (int16_t)sizeof(desk_req_win_set_parent_t),     0, 0, 0 },
    { DESK_REQ_WIN_INTERACTIVE_MOVE,  (int16_t)sizeof(desk_req_win_interactive_move_t), 0, 0, 0 },
    { DESK_REQ_WIN_INTERACTIVE_RESIZE,(int16_t)sizeof(desk_req_win_interactive_resize_t), 0, 0, 0 },
    { DESK_REQ_WIN_ACK_CONFIGURE,     (int16_t)sizeof(desk_req_win_ack_configure_t),  0, 0, 0 },
    { DESK_REQ_WIN_SET_SIZE_HINTS,    (int16_t)sizeof(desk_req_win_set_size_hints_t), 0, 0, 0 },
    { DESK_REQ_WIN_SET_BACKDROP,      (int16_t)sizeof(desk_req_win_set_backdrop_t),   0, 0, 0 },
    { DESK_REQ_WIN_SET_REGIONS,       (int16_t)sizeof(desk_req_win_set_regions_t),    0, 0, 0 },
    { DESK_REQ_WIN_SET_TRANSFORM,     (int16_t)sizeof(desk_req_win_set_transform_t),  0, 0, 0 },
    { DESK_REQ_SET_WM_POLICY,         (int16_t)sizeof(desk_req_set_wm_policy_t),      0, 0, 0 },

    { DESK_REQ_POINTER_GRAB,          (int16_t)sizeof(desk_req_pointer_grab_t),       0, 0, 0 },
    { DESK_REQ_POINTER_LOCK,          (int16_t)sizeof(desk_req_pointer_lock_t),       0, 0, 0 },
    { DESK_REQ_POINTER_WARP,          (int16_t)sizeof(desk_req_pointer_warp_t),       0, 0, 0 },
    { DESK_REQ_KEY_GRAB,              (int16_t)sizeof(desk_req_key_grab_t),           0, 0, 0 },
    { DESK_REQ_GESTURE_GRAB,          (int16_t)sizeof(desk_req_gesture_grab_t),       0, 0, 0 },
    { DESK_REQ_INJECT_INPUT,          (int16_t)sizeof(desk_req_inject_input_t),       0, 0, 0 },

    { DESK_REQ_CLIPBOARD_SET,         -1, (int16_t)sizeof(desk_req_clipboard_set_t),  0, 0 },
    { DESK_REQ_CLIPBOARD_GET,         -1, (int16_t)sizeof(desk_req_clipboard_get_t),  -1, (int16_t)sizeof(desk_rep_clipboard_get_t) },
    { DESK_REQ_DND_START,             -1, (int16_t)sizeof(desk_req_dnd_start_t),      0, 0 },

    { DESK_REQ_MENU_SET,              -1, (int16_t)sizeof(desk_req_menu_set_t),       0, 0 },

    { DESK_REQ_NOTIFY,                -1, (int16_t)sizeof(desk_req_notify_t),         (int16_t)sizeof(desk_rep_notify_t), 0 },

    { DESK_REQ_TEXT_INPUT_STATE,      (int16_t)sizeof(desk_req_text_input_state_t),   0, 0, 0 },
    { DESK_REQ_IME_COMMIT,            (int16_t)sizeof(desk_req_ime_commit_t),         0, 0, 0 },
    { DESK_REQ_IME_PREEDIT,           (int16_t)sizeof(desk_req_ime_preedit_t),        0, 0, 0 },
    { DESK_REQ_IME_SET_ACTIVE,        (int16_t)sizeof(desk_req_ime_set_active_t),     0, 0, 0 },

    { DESK_REQ_CAPTURE_FRAME,         (int16_t)sizeof(desk_req_capture_frame_t),      0, (int16_t)sizeof(desk_rep_capture_frame_t), 0 },
};

typedef struct {
    uint16_t type;
    int16_t  fixed;
} desk_evt_info_t;

static const desk_evt_info_t k_evts[] = {
    { DESK_EVT_WIN_CONFIGURE,      (int16_t)sizeof(desk_evt_win_configure_t) },
    { DESK_EVT_WIN_CLOSE,          (int16_t)sizeof(desk_evt_win_simple_t) },
    { DESK_EVT_WIN_FOCUS_IN,       (int16_t)sizeof(desk_evt_win_simple_t) },
    { DESK_EVT_WIN_FOCUS_OUT,      (int16_t)sizeof(desk_evt_win_simple_t) },
    { DESK_EVT_WIN_STATE,          (int16_t)sizeof(desk_evt_win_state_t) },
    { DESK_EVT_FRAME_DONE,         (int16_t)sizeof(desk_evt_frame_done_t) },
    { DESK_EVT_WIN_INFO,           (int16_t)sizeof(desk_evt_win_info_t) },
    { DESK_EVT_DISPLAY_CHANGED,    (int16_t)sizeof(desk_evt_display_changed_t) },
    { DESK_EVT_DISPLAY_POWER,      (int16_t)sizeof(desk_evt_display_power_t) },
    { DESK_EVT_THEME_CHANGED,      (int16_t)sizeof(desk_evt_theme_changed_t) },
    { DESK_EVT_INSETS_CHANGED,     (int16_t)sizeof(desk_evt_insets_changed_t) },
    { DESK_EVT_WIN_LIFECYCLE,      (int16_t)sizeof(desk_evt_win_lifecycle_t) },

    { DESK_EVT_POINTER_ENTER,      (int16_t)sizeof(desk_evt_pointer_enter_t) },
    { DESK_EVT_POINTER_LEAVE,      (int16_t)sizeof(desk_evt_win_simple_t) },
    { DESK_EVT_POINTER_MOTION,     (int16_t)sizeof(desk_evt_pointer_motion_t) },
    { DESK_EVT_POINTER_BUTTON,     (int16_t)sizeof(desk_evt_pointer_button_t) },
    { DESK_EVT_POINTER_AXIS,       (int16_t)sizeof(desk_evt_pointer_axis_t) },

    { DESK_EVT_KEY_PRESS,          (int16_t)sizeof(desk_evt_key_t) },
    { DESK_EVT_KEY_RELEASE,        (int16_t)sizeof(desk_evt_key_t) },
    { DESK_EVT_TEXT_INPUT,         (int16_t)sizeof(desk_evt_text_input_t) },
    { DESK_EVT_IME_PREEDIT,        (int16_t)sizeof(desk_evt_ime_preedit_t) },

    { DESK_EVT_TOUCH_DOWN,         (int16_t)sizeof(desk_evt_touch_t) },
    { DESK_EVT_TOUCH_MOTION,       (int16_t)sizeof(desk_evt_touch_t) },
    { DESK_EVT_TOUCH_UP,           (int16_t)sizeof(desk_evt_touch_t) },
    { DESK_EVT_TOUCH_CANCEL,       (int16_t)sizeof(desk_evt_touch_t) },
    { DESK_EVT_GESTURE,            (int16_t)sizeof(desk_evt_gesture_t) },
    { DESK_EVT_GLOBAL_KEY,         (int16_t)sizeof(desk_evt_global_key_t) },
    { DESK_EVT_TEXT_INPUT_STATE,   (int16_t)sizeof(desk_evt_text_input_state_t) },
    { DESK_EVT_IME_KEY,            (int16_t)sizeof(desk_evt_ime_key_t) },

    { DESK_EVT_MENU_COMMAND,       (int16_t)sizeof(desk_evt_menu_command_t) },
    { DESK_EVT_CLIPBOARD_CHANGE,   (int16_t)sizeof(desk_evt_clipboard_change_t) },
    { DESK_EVT_DND_ENTER,          (int16_t)sizeof(desk_evt_dnd_t) },
    { DESK_EVT_DND_MOTION,         (int16_t)sizeof(desk_evt_dnd_t) },
    { DESK_EVT_DND_LEAVE,          (int16_t)sizeof(desk_evt_dnd_t) },
    { DESK_EVT_DND_DROP,           (int16_t)sizeof(desk_evt_dnd_t) },
    { DESK_EVT_NOTIFICATION_CLICK, (int16_t)sizeof(desk_evt_notification_click_t) },
    { DESK_EVT_ERROR,              (int16_t)sizeof(desk_evt_error_t) },
};

static const desk_req_info_t* find_req(uint16_t type) {
    size_t i;
    for (i = 0; i < sizeof(k_reqs) / sizeof(k_reqs[0]); i++) {
        if (k_reqs[i].type == type)
            return &k_reqs[i];
    }
    return NULL;
}

/* ---- size queries ---------------------------------------------------------- */

int32_t desk_req_payload_size(uint16_t type) {
    const desk_req_info_t* r;
    if (type == 0 || type >= 0x8000u)
        return -1;
    r = find_req(type);
    if (r == NULL)
        return -1;
    if (r->fixed < 0)
        return 0;
    return r->fixed;
}

int32_t desk_rep_payload_size(uint16_t req_type) {
    const desk_req_info_t* r;
    if (req_type == 0 || req_type >= 0x8000u)
        return -1;
    r = find_req(req_type);
    if (r == NULL)
        return -1;
    if (r->reply_fixed < 0)
        return 0; /* variable-length reply */
    return r->reply_fixed;
}

int32_t desk_evt_payload_size(uint16_t type) {
    size_t i;
    if (type < 0x8000u)
        return -1;
    for (i = 0; i < sizeof(k_evts) / sizeof(k_evts[0]); i++) {
        if (k_evts[i].type == type)
            return k_evts[i].fixed;
    }
    return 0; /* unknown (future) event: structural checks only */
}

/* ---- validation ------------------------------------------------------------ */

static int32_t validate_payload(uint32_t len, uint16_t flags,
        int32_t fixed, int32_t min) {
    if (fixed >= 0) {
        if ((flags & DESK_MSG_FLAG_VARIABLE) != 0)
            return DESK_ERR_INVAL;
        if (len != DESK_MSG_HEADER_SIZE + (uint32_t)fixed)
            return DESK_ERR_INVAL;
        return DESK_OK;
    }
    /* variable-length */
    if ((flags & DESK_MSG_FLAG_VARIABLE) == 0)
        return DESK_ERR_INVAL;
    if (len < DESK_MSG_HEADER_SIZE + (uint32_t)min)
        return DESK_ERR_INVAL;
    return DESK_OK;
}

int32_t desk_msg_validate(const void* buf, uint32_t len) {
    const desk_msg_hdr_t* h = (const desk_msg_hdr_t*)buf;

    if (buf == NULL || len < DESK_MSG_HEADER_SIZE)
        return DESK_ERR_INVAL;
    if (h->magic != DESK_MSG_MAGIC)
        return DESK_ERR_INVAL;
    if (h->size != len)
        return DESK_ERR_INVAL;
    if ((len & 7u) != 0)
        return DESK_ERR_INVAL;
    if (len > DESK_MAX_MSG_SIZE)
        return DESK_ERR_TOOBIG;
    if (h->reserved != 0)
        return DESK_ERR_INVAL;

    if (h->type >= 0x8000u) {
        int32_t ps;
        if ((h->flags & DESK_MSG_FLAG_REPLY) != 0)
            return DESK_ERR_INVAL;
        if (h->status != 0)
            return DESK_ERR_INVAL;
        ps = desk_evt_payload_size(h->type);
        if (ps < 0)
            return DESK_ERR_INVAL;
        if (ps == 0)
            return DESK_OK; /* unknown event: structural checks only */
        if (len != DESK_MSG_HEADER_SIZE + (uint32_t)ps)
            return DESK_ERR_INVAL;
        return DESK_OK;
    }

    if (h->type == 0)
        return DESK_ERR_INVAL;
    {
        const desk_req_info_t* r = find_req(h->type);
        if (r == NULL) {
            /* unknown request: structural checks only; the server answers
             * DESK_ERR_NOTSUP. */
            return DESK_OK;
        }
        if ((h->flags & DESK_MSG_FLAG_REPLY) != 0) {
            int32_t rf = r->reply_fixed;
            int32_t vr;
            if (rf == 0 && (h->flags & DESK_MSG_FLAG_VARIABLE) != 0)
                return DESK_ERR_INVAL;
            vr = validate_payload(len, h->flags, rf, r->reply_min);
            if (vr != DESK_OK)
                return vr;
            /* variable-length replies of v0.2: the declared element count /
             * byte length must fit in the received message. */
            if (h->type == DESK_REQ_WIN_LIST) {
                desk_rep_win_list_t rl;
                uint32_t need;
                memcpy(&rl, (const unsigned char*)buf + DESK_MSG_HEADER_SIZE, sizeof(rl));
                if (rl.count > DESK_WIN_LIST_MAX_COUNT)
                    return DESK_ERR_INVAL;
                need = (uint32_t)DESK_MSG_HEADER_SIZE + (uint32_t)sizeof(desk_rep_win_list_t) +
                        rl.count * (uint32_t)sizeof(desk_win_info_t);
                if (need > len)
                    return DESK_ERR_INVAL;
            } else if (h->type == DESK_REQ_WIN_GET_TEXT) {
                desk_rep_win_text_t rt;
                memcpy(&rt, (const unsigned char*)buf + DESK_MSG_HEADER_SIZE, sizeof(rt));
                if ((uint64_t)DESK_MSG_HEADER_SIZE + (uint64_t)sizeof(desk_rep_win_text_t) +
                        (uint64_t)rt.len > (uint64_t)len)
                    return DESK_ERR_INVAL;
            }
            return DESK_OK;
        }
        return validate_payload(len, h->flags, r->fixed, r->min);
    }
}

/* ---- version and capabilities ---------------------------------------------- */

bool desk_version_compatible(uint32_t a, uint32_t b) {
    if (DESK_VERSION_MAJOR_OF(a) != DESK_VERSION_MAJOR_OF(b))
        return false;
    if (DESK_VERSION_MAJOR_OF(a) == 0 && a == 0)
        return false;
    if (DESK_VERSION_MAJOR_OF(b) == 0 && b == 0)
        return false;
    return true;
}

uint32_t desk_version_negotiate(uint32_t ours, uint32_t theirs) {
    uint32_t ma, mb, minor;
    if (!desk_version_compatible(ours, theirs))
        return 0;
    ma = DESK_VERSION_MINOR_OF(ours);
    mb = DESK_VERSION_MINOR_OF(theirs);
    minor = (ma < mb) ? ma : mb;
    return (DESK_VERSION_MAJOR_OF(ours) << 16) | minor;
}

bool desk_caps_have(uint32_t caps, uint32_t need) {
    return (caps & need) == need;
}

uint32_t desk_utf8_truncate_len(const char* s, uint32_t max_len) {
    if (s == NULL || max_len == 0)
        return 0;
    uint32_t full = (uint32_t)strlen(s);
    if (full <= max_len)
        return full;
    uint32_t n = max_len;
    /* If the byte at the cut point is a UTF-8 continuation byte (10xxxxxx),
     * we are inside a multi-byte sequence; back off to the lead byte. */
    while (n > 0 && ((unsigned char)s[n] & 0xC0u) == 0x80u)
        n--;
    return n;
}
