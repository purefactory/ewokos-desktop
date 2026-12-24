/* Host unit tests for desk_protocol.c and transport ring helpers. */
#include <stdio.h>
#include <string.h>
#include "desk/desk.h"

static int g_fail = 0;
static int g_pass = 0;

#define CHECK(cond) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

/* Buffer large enough for any fixed message. */
typedef union {
    unsigned char bytes[512];
    unsigned long long align;
} msg_buf_t;

static void test_header(void) {
    msg_buf_t b;
    desk_msg_hdr_t* h = (desk_msg_hdr_t*)b.bytes;
    memset(&b, 0xAA, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_HELLO, 7, 40);
    CHECK(h->magic == DESK_MSG_MAGIC);
    CHECK(h->type == DESK_REQ_HELLO);
    CHECK(h->flags == 0);
    CHECK(h->size == 40);
    CHECK(h->seq == 7);
    CHECK(h->status == DESK_OK);
    CHECK(h->reserved == 0);
    CHECK(!desk_msg_is_reply(h));
    CHECK(!desk_msg_is_event(h));
}

static void test_sizes(void) {
    CHECK(desk_req_payload_size(DESK_REQ_HELLO) == 16);
    CHECK(desk_req_payload_size(DESK_REQ_GET_DISPLAY) == 8);
    CHECK(desk_req_payload_size(DESK_REQ_SURFACE_CREATE) == 16);
    CHECK(desk_req_payload_size(DESK_REQ_SURFACE_COMMIT) == 144);
    CHECK(desk_req_payload_size(DESK_REQ_WIN_CREATE) == 216);
    CHECK(desk_req_payload_size(DESK_REQ_WIN_SET_TITLE) == 136);
    CHECK(desk_req_payload_size(DESK_REQ_WIN_SET_APP_ID) == 72);
    CHECK(desk_req_payload_size(DESK_REQ_MENU_SET) == 0);       /* variable */
    CHECK(desk_req_payload_size(DESK_REQ_CLIPBOARD_SET) == 0);  /* variable */
    CHECK(desk_req_payload_size(DESK_REQ_NOTIFY) == 0);         /* variable */
    CHECK(sizeof(desk_win_info_t) == 56);
    CHECK(sizeof(desk_evt_win_info_t) == 64);
    CHECK(sizeof(desk_req_win_list_t) == 16);
    CHECK(sizeof(desk_rep_win_list_t) == 16);
    CHECK(sizeof(desk_req_win_subscribe_t) == 16);
    CHECK(sizeof(desk_req_win_get_text_t) == 16);
    CHECK(sizeof(desk_rep_win_text_t) == 8);
    CHECK(sizeof(desk_req_win_activate_t) == 8);
    CHECK(DESK_MSG_HEADER_SIZE + sizeof(desk_evt_win_info_t) <= DESK_EVENT_MAX_SIZE);

    /* v0.2 request / reply / event sizes */
    CHECK(desk_req_payload_size(DESK_REQ_WIN_LIST) == 16);
    CHECK(desk_req_payload_size(DESK_REQ_WIN_SUBSCRIBE) == 16);
    CHECK(desk_req_payload_size(DESK_REQ_WIN_GET_TEXT) == 16);
    CHECK(desk_req_payload_size(DESK_REQ_WIN_ACTIVATE) == 8);
    CHECK(desk_rep_payload_size(DESK_REQ_WIN_LIST) == 0);      /* variable */
    CHECK(desk_rep_payload_size(DESK_REQ_WIN_SUBSCRIBE) == 0); /* empty */
    CHECK(desk_rep_payload_size(DESK_REQ_WIN_GET_TEXT) == 0);  /* variable */
    CHECK(desk_rep_payload_size(DESK_REQ_WIN_ACTIVATE) == 0);  /* empty */
    CHECK(desk_evt_payload_size(DESK_EVT_WIN_INFO) == 64);

    /* v0.3 */
    CHECK(desk_req_payload_size(DESK_REQ_WIN_REQUEST_CLOSE) == 8);
    CHECK(desk_rep_payload_size(DESK_REQ_WIN_REQUEST_CLOSE) == 0);  /* empty */
    /* v1.1 Subsurface & GPU query + v1.2/v1.3 long-term extensions */
    CHECK(DESK_VERSION == DESK_VERSION_V1_3);
    CHECK(desk_version_compatible(DESK_VERSION_V1_3, DESK_VERSION_V1_2));
    CHECK(desk_version_compatible(DESK_VERSION_V1_2, DESK_VERSION_V1_1));
    CHECK(desk_version_compatible(DESK_VERSION_V1_2, DESK_VERSION_V1_0));
    CHECK(desk_version_negotiate(DESK_VERSION_V1_3, DESK_VERSION_V1_2) == DESK_VERSION_V1_2);
    CHECK(desk_version_negotiate(DESK_VERSION_V1_2, DESK_VERSION_V1_0) == DESK_VERSION_V1_0);
    CHECK(desk_req_payload_size(DESK_REQ_SUBSURFACE_CREATE) == 32);
    CHECK(desk_rep_payload_size(DESK_REQ_SUBSURFACE_CREATE) == 8);
    CHECK(desk_req_payload_size(DESK_REQ_SUBSURFACE_DESTROY) == 8);
    CHECK(desk_rep_payload_size(DESK_REQ_SUBSURFACE_DESTROY) == 0);
    CHECK(desk_req_payload_size(DESK_REQ_SUBSURFACE_SET_RECT) == 24);
    CHECK(desk_rep_payload_size(DESK_REQ_SUBSURFACE_SET_RECT) == 0);
    CHECK(desk_req_payload_size(DESK_REQ_SUBSURFACE_SET_SURFACE) == 8);
    CHECK(desk_rep_payload_size(DESK_REQ_SUBSURFACE_SET_SURFACE) == 0);
    CHECK(desk_req_payload_size(DESK_REQ_QUERY_GPU) == 8);
    CHECK(desk_rep_payload_size(DESK_REQ_QUERY_GPU) == 32);
    CHECK((DESK_CAP_ALL_V11 & DESK_CAP_SUBSURFACE) != 0);
    CHECK((DESK_CAP_ALL_V11 & DESK_CAP_SWAPCHAIN) != 0);
    CHECK((DESK_CAP_ALL_V11 & DESK_CAP_G2D_ACCEL) != 0);
    CHECK(DESK_FORMAT_NV12 == 4u);

    /* v1.2 64-bit caps_hi + orthogonal desktop/media/X-parity primitives */
    CHECK((DESK_CAP2_ALL_V12 & DESK_CAP2_DISPLAY_POWER) != 0);
    CHECK((DESK_CAP2_ALL_V12 & DESK_CAP2_ATOMIC_CONFIGURE) != 0);
    CHECK((DESK_CAP2_ALL_V12 & DESK_CAP2_SIZE_HINTS) != 0);
    CHECK((DESK_CAP2_ALL_V12 & DESK_CAP2_BACKDROP_BLUR) != 0);
    CHECK((DESK_CAP2_ALL_V12 & DESK_CAP2_WIN_REGIONS) != 0);
    CHECK((DESK_CAP2_ALL_V12 & DESK_CAP2_INPUT_INJECT) != 0);
    CHECK((DESK_CAP2_ALL_V12 & DESK_CAP2_SCREEN_CAPTURE) != 0);
    CHECK((DESK_CAP2_ALL_V12 & DESK_CAP2_THEME_EVENTS) != 0);
    CHECK(desk_req_payload_size(DESK_REQ_SET_DISPLAY_POWER) == 16);
    CHECK(desk_rep_payload_size(DESK_REQ_SET_DISPLAY_POWER) == 0);
    CHECK(desk_req_payload_size(DESK_REQ_WIN_ACK_CONFIGURE) == 8);
    CHECK(desk_rep_payload_size(DESK_REQ_WIN_ACK_CONFIGURE) == 0);
    CHECK(desk_req_payload_size(DESK_REQ_WIN_SET_SIZE_HINTS) == 32);
    CHECK(desk_rep_payload_size(DESK_REQ_WIN_SET_SIZE_HINTS) == 0);
    CHECK(desk_req_payload_size(DESK_REQ_WIN_SET_BACKDROP) == 24);
    CHECK(desk_rep_payload_size(DESK_REQ_WIN_SET_BACKDROP) == 0);
    CHECK(desk_req_payload_size(DESK_REQ_WIN_SET_REGIONS) == 144);
    CHECK(desk_rep_payload_size(DESK_REQ_WIN_SET_REGIONS) == 0);
    CHECK(desk_req_payload_size(DESK_REQ_INJECT_INPUT) == 24);
    CHECK(desk_rep_payload_size(DESK_REQ_INJECT_INPUT) == 0);
    CHECK(desk_req_payload_size(DESK_REQ_CAPTURE_FRAME) == 24);
    CHECK(desk_rep_payload_size(DESK_REQ_CAPTURE_FRAME) == 24);
    CHECK(desk_evt_payload_size(DESK_EVT_DISPLAY_POWER) == 16);
    CHECK(desk_evt_payload_size(DESK_EVT_THEME_CHANGED) == 16);
    /* v1.3 theme RPC, WM policy, phased gestures, insets & lifecycle */
    CHECK((DESK_CAP2_ALL_V13 & DESK_CAP2_THEME_RPC) != 0);
    CHECK((DESK_CAP2_ALL_V13 & DESK_CAP2_WM_POLICY) != 0);
    CHECK((DESK_CAP2_ALL_V13 & DESK_CAP2_GESTURE_PHASES) != 0);
    CHECK((DESK_CAP2_ALL_V13 & DESK_CAP2_INSETS) != 0);
    CHECK((DESK_CAP2_ALL_V13 & DESK_CAP2_APP_LIFECYCLE) != 0);
    CHECK((DESK_CAP2_ALL_V13 & DESK_CAP2_STRICT_PERMS) != 0);
    CHECK(desk_req_payload_size(DESK_REQ_SET_THEME) == 80);
    CHECK(desk_rep_payload_size(DESK_REQ_SET_THEME) == 0);
    CHECK(desk_req_payload_size(DESK_REQ_GET_THEME) == 8);
    CHECK(desk_rep_payload_size(DESK_REQ_GET_THEME) == 80);
    CHECK(desk_req_payload_size(DESK_REQ_SET_INSETS) == 32);
    CHECK(desk_rep_payload_size(DESK_REQ_SET_INSETS) == 0);
    CHECK(desk_req_payload_size(DESK_REQ_SET_WM_POLICY) == 32);
    CHECK(desk_rep_payload_size(DESK_REQ_SET_WM_POLICY) == 0);
    CHECK(desk_evt_payload_size(DESK_EVT_INSETS_CHANGED) == 32);
    CHECK(desk_evt_payload_size(DESK_EVT_WIN_LIFECYCLE) == 16);
    CHECK(desk_gesture_meta_phase(DESK_GESTURE_META(DESK_GESTURE_PHASE_UPDATE, 42)) == DESK_GESTURE_PHASE_UPDATE);
    CHECK(desk_gesture_meta_grab_id(DESK_GESTURE_META(DESK_GESTURE_PHASE_UPDATE, 42)) == 42u);
    CHECK(DESK_GESTURE_META(DESK_GESTURE_PHASE_DISCRETE, 7) == 7u);
    CHECK(desk_req_payload_size(0x7FFE) == -1);                 /* unknown */
    CHECK(desk_req_payload_size(DESK_EVT_FRAME_DONE) == -1);    /* not a request */

    CHECK(desk_rep_payload_size(DESK_REQ_HELLO) == 168);
    CHECK(desk_rep_payload_size(DESK_REQ_GET_DISPLAY) == 136);
    CHECK(desk_rep_payload_size(DESK_REQ_SURFACE_CREATE) == 40);
    CHECK(desk_rep_payload_size(DESK_REQ_WIN_CREATE) == 48);
    CHECK(desk_rep_payload_size(DESK_REQ_WIN_SHOW) == 0);
    CHECK(desk_rep_payload_size(DESK_REQ_CLIPBOARD_GET) == 0); /* variable */
    CHECK(desk_rep_payload_size(DESK_REQ_NOTIFY) == 8);
    CHECK(desk_rep_payload_size(0x7FFE) == -1);

    CHECK(desk_evt_payload_size(DESK_EVT_WIN_CONFIGURE) == 48);
    CHECK(desk_evt_payload_size(DESK_EVT_FRAME_DONE) == 16);
    CHECK(desk_evt_payload_size(DESK_EVT_POINTER_MOTION) == 32);
    CHECK(desk_evt_payload_size(DESK_EVT_KEY_PRESS) == 24);
    CHECK(desk_evt_payload_size(DESK_EVT_TEXT_INPUT) == 72);
    CHECK(desk_evt_payload_size(DESK_EVT_DND_DROP) == 96);
    CHECK(desk_evt_payload_size(0x8F00) == 0);   /* unknown event: allowed */
    CHECK(desk_evt_payload_size(DESK_REQ_HELLO) == -1);

    /* every fixed message is 8-byte aligned with its header */
    CHECK(sizeof(desk_event_t) <= DESK_EVENT_MAX_SIZE);
}

static int32_t validate11(const void* buf, uint32_t len) {
    return desk_msg_validate(buf, len);
}

static void test_validate_requests(void) {
    msg_buf_t b;
    desk_msg_hdr_t* h = (desk_msg_hdr_t*)b.bytes;

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_HELLO, 1, 40);
    CHECK(validate11(b.bytes, 40) == DESK_OK);
    CHECK(validate11(NULL, 40) == DESK_ERR_INVAL);
    CHECK(validate11(b.bytes, 24) == DESK_ERR_INVAL);   /* size mismatch */
    CHECK(validate11(b.bytes, 48) == DESK_ERR_INVAL);   /* size mismatch */
    CHECK(validate11(b.bytes, 44) == DESK_ERR_INVAL);   /* not 8-aligned */
    h->magic = 0;
    CHECK(validate11(b.bytes, 40) == DESK_ERR_INVAL);
    h->magic = DESK_MSG_MAGIC;
    h->size = 0xFFFFFFF8u;
    CHECK(validate11(b.bytes, 40) == DESK_ERR_INVAL);
    h->size = 40;
    h->reserved = 1;
    CHECK(validate11(b.bytes, 40) == DESK_ERR_INVAL);
    h->reserved = 0;

    /* wrong payload size for a known fixed request: WIN_SHOW is 24 + 8 */
    memset(b.bytes, 0, sizeof(b.bytes));
    desk_msg_hdr_init(h, DESK_REQ_WIN_SHOW, 2, 24);
    CHECK(validate11(b.bytes, 24) == DESK_ERR_INVAL);
    desk_msg_hdr_init(h, DESK_REQ_WIN_SHOW, 2, 40);
    CHECK(validate11(b.bytes, 40) == DESK_ERR_INVAL);
    /* correct WIN_SHOW: 24 + 8, payload zeroed */
    desk_msg_hdr_init(h, DESK_REQ_WIN_SHOW, 2, 32);
    CHECK(validate11(b.bytes, 32) == DESK_OK);

    /* fixed request with VARIABLE flag set is invalid */
    h->flags = DESK_MSG_FLAG_VARIABLE;
    CHECK(validate11(b.bytes, 32) == DESK_ERR_INVAL);
    h->flags = 0;

    /* unknown request: structural checks only */
    desk_msg_hdr_init(h, 0x7E00, 3, 32);
    memset(b.bytes + 24, 0, 8);
    CHECK(validate11(b.bytes, 32) == DESK_OK);

    /* variable request: needs VARIABLE flag and minimum prefix */
    desk_msg_hdr_init(h, DESK_REQ_CLIPBOARD_SET, 4, 40);
    h->flags = 0;
    CHECK(validate11(b.bytes, 40) == DESK_ERR_INVAL);
    h->flags = DESK_MSG_FLAG_VARIABLE;
    CHECK(validate11(b.bytes, 40) == DESK_OK);
    CHECK(validate11(b.bytes, 32) == DESK_ERR_INVAL); /* < min 16 */
    h->size = 24 + 16;
    CHECK(validate11(b.bytes, 40) == DESK_OK);        /* exact min */
    /* NOTIFY has min 16 */
    desk_msg_hdr_init(h, DESK_REQ_NOTIFY, 5, 40);
    h->flags = DESK_MSG_FLAG_VARIABLE;
    CHECK(validate11(b.bytes, 40) == DESK_OK);
    h->size = 24;
    CHECK(validate11(b.bytes, 24) == DESK_ERR_INVAL);
}

static void test_validate_replies_and_events(void) {
    msg_buf_t b;
    desk_msg_hdr_t* h = (desk_msg_hdr_t*)b.bytes;

    memset(&b, 0, sizeof(b));
    /* HELLO reply: 24 + 168 = 192 */
    desk_msg_hdr_init(h, DESK_REQ_HELLO, 1, 192);
    h->flags = DESK_MSG_FLAG_REPLY;
    CHECK(desk_msg_validate(b.bytes, 192) == DESK_OK);
    h->size = 184;
    CHECK(desk_msg_validate(b.bytes, 184) == DESK_ERR_INVAL);
    h->size = 192;

    /* empty reply for WIN_SHOW: 24 */
    desk_msg_hdr_init(h, DESK_REQ_WIN_SHOW, 2, 24);
    h->flags = DESK_MSG_FLAG_REPLY;
    CHECK(desk_msg_validate(b.bytes, 24) == DESK_OK);
    h->flags = DESK_MSG_FLAG_REPLY | DESK_MSG_FLAG_VARIABLE;
    CHECK(desk_msg_validate(b.bytes, 24) == DESK_ERR_INVAL);

    /* NOTIFY reply: 24 + 8 */
    desk_msg_hdr_init(h, DESK_REQ_NOTIFY, 3, 32);
    h->flags = DESK_MSG_FLAG_REPLY;
    CHECK(desk_msg_validate(b.bytes, 32) == DESK_OK);

    /* CLIPBOARD_GET reply is variable with min 16 prefix */
    desk_msg_hdr_init(h, DESK_REQ_CLIPBOARD_GET, 4, 48);
    h->flags = DESK_MSG_FLAG_REPLY | DESK_MSG_FLAG_VARIABLE;
    CHECK(desk_msg_validate(b.bytes, 48) == DESK_OK);
    h->size = 32;
    CHECK(desk_msg_validate(b.bytes, 32) == DESK_ERR_INVAL);
    h->flags = DESK_MSG_FLAG_REPLY;
    h->size = 48;
    CHECK(desk_msg_validate(b.bytes, 48) == DESK_ERR_INVAL);

    /* event: FRAME_DONE is 24 + 16 = 40 */
    desk_msg_hdr_init(h, DESK_EVT_FRAME_DONE, 0, 40);
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_OK);
    CHECK(desk_msg_is_event(h));
    CHECK(!desk_msg_is_reply(h));
    desk_msg_hdr_init(h, DESK_EVT_FRAME_DONE, 0, 48);
    CHECK(desk_msg_validate(b.bytes, 48) == DESK_ERR_INVAL);
    /* event must not carry the REPLY flag or a non-zero status */
    desk_msg_hdr_init(h, DESK_EVT_FRAME_DONE, 0, 40);
    h->flags = DESK_MSG_FLAG_REPLY;
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_ERR_INVAL);
    h->flags = 0;
    h->status = DESK_ERR_INVAL;
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_ERR_INVAL);
    /* unknown future event: structural checks only */
    desk_msg_hdr_init(h, 0x8E00, 0, 48);
    memset(b.bytes + 24, 0, 24);
    CHECK(desk_msg_validate(b.bytes, 48) == DESK_OK);
    /* type 0 is invalid */
    desk_msg_hdr_init(h, 0, 0, 24);
    CHECK(desk_msg_validate(b.bytes, 24) == DESK_ERR_INVAL);
    /* over max size */
    desk_msg_hdr_init(h, 0x8E00, 0, 16384);
    CHECK(desk_msg_validate(b.bytes, 16384) == DESK_ERR_TOOBIG);
}

static void test_version_and_caps(void) {
    CHECK(DESK_VERSION == 0x00010003u);
    CHECK(DESK_VERSION_MAJOR_OF(DESK_VERSION) == 1);
    CHECK(DESK_VERSION_MINOR_OF(DESK_VERSION) == 3);
    /* future v1.x clients negotiate min minor with v1.3 */
    CHECK(desk_version_negotiate(DESK_VERSION, 0x00010004u) == 0x00010003u);
    CHECK(desk_version_negotiate(DESK_VERSION, DESK_VERSION_V1_2) == DESK_VERSION_V1_2);
    CHECK(desk_version_negotiate(DESK_VERSION, DESK_VERSION_V1_1) == DESK_VERSION_V1_1);
    CHECK(desk_version_negotiate(DESK_VERSION, DESK_VERSION_V1_0) == DESK_VERSION_V1_0);
    CHECK(desk_version_negotiate(0x00010003u, 0x00010001u) == 0x00010001u);
    /* v0.x major does not match v1.1 */
    CHECK(!desk_version_compatible(0x00000003u, DESK_VERSION));
    CHECK(desk_version_negotiate(0x00000003u, DESK_VERSION) == 0u);
    CHECK(desk_caps_have(DESK_CAP_ALL_V03, DESK_CAP_WIN_REQUEST_CLOSE));
    CHECK(!desk_caps_have(DESK_CAP_ALL_V02, DESK_CAP_WIN_REQUEST_CLOSE));
    CHECK(desk_caps_have(DESK_CAP_ALL_V10,
            DESK_CAP_SHELL_WM | DESK_CAP_CSD_INTERACTIVE | DESK_CAP_GLOBAL_GRAB |
            DESK_CAP_DISPLAY_HOTPLUG | DESK_CAP_IME | DESK_CAP_IME_PREEDIT |
            DESK_CAP_WIN_PARENT));
    CHECK(desk_caps_have(DESK_CAP_ALL_V11,
            DESK_CAP_SUBSURFACE | DESK_CAP_SWAPCHAIN |
            DESK_CAP_G2D_ACCEL | DESK_CAP_GPU_BUFFER_SHARING));
    CHECK((DESK_CAP_ALL_V03 & DESK_CAP_SHELL_WM) == 0);

    CHECK(desk_version_compatible(DESK_VERSION, DESK_VERSION));
    CHECK(desk_version_compatible(0x00000001u, 0x00000003u));
    CHECK(!desk_version_compatible(0x00020000u, DESK_VERSION));
    CHECK(!desk_version_compatible(0u, DESK_VERSION));
    CHECK(!desk_version_compatible(DESK_VERSION, 0u));

    CHECK(desk_version_negotiate(0x00000001u, 0x00000003u) == 0x00000001u);
    CHECK(desk_version_negotiate(0x00000005u, 0x00000002u) == 0x00000002u);
    CHECK(desk_version_negotiate(0x00020000u, DESK_VERSION) == 0u);

    CHECK(desk_caps_have(DESK_CAP_ALL_V01, DESK_CAP_FRAME_DONE));
    CHECK(desk_caps_have(DESK_CAP_ALL_V01, 0));
    CHECK(!desk_caps_have(DESK_CAP_ALL_V01, DESK_CAP_GPU_BUFFER_SHARING));
    CHECK((DESK_CAP_ALL_V01 & DESK_CAP_MULTI_DISPLAY) == 0);
    CHECK((DESK_CAP_ALL_V01 & DESK_CAP_SHARED_MEM_SURFACE) != 0);
    /* v0.2 capability bits */
    CHECK(DESK_CAP_WIN_LIST == (1u << 16));
    CHECK(DESK_CAP_WIN_SUBSCRIBE == (1u << 17));
    CHECK(DESK_CAP_WIN_ACTIVATE == (1u << 18));
    CHECK(desk_caps_have(DESK_CAP_ALL_V02, DESK_CAP_WIN_LIST | DESK_CAP_WIN_SUBSCRIBE |
            DESK_CAP_WIN_ACTIVATE));
    CHECK((DESK_CAP_ALL_V01 & DESK_CAP_WIN_LIST) == 0);
    /* v1.0 capability bits */
    CHECK(DESK_CAP_SHELL_WM == (1u << 20));
    CHECK(DESK_CAP_CSD_INTERACTIVE == (1u << 21));
    CHECK(DESK_CAP_GLOBAL_GRAB == (1u << 22));
    CHECK(DESK_CAP_DISPLAY_HOTPLUG == (1u << 23));
    CHECK(DESK_CAP_IME == (1u << 24));
    CHECK(DESK_CAP_WIN_PARENT == (1u << 25));
}

static void test_validate_v02(void) {
    msg_buf_t b;
    desk_msg_hdr_t* h = (desk_msg_hdr_t*)b.bytes;

    /* WIN_LIST request: 24 + 16 */
    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_WIN_LIST, 10, 40);
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_OK);
    h->size = 32;
    CHECK(desk_msg_validate(b.bytes, 32) == DESK_ERR_INVAL);

    /* WIN_LIST reply: variable, >= 24 + 16; count must fit */
    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_WIN_LIST, 10, 40);
    h->flags = DESK_MSG_FLAG_REPLY;
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_ERR_INVAL); /* needs VARIABLE */
    h->flags = DESK_MSG_FLAG_REPLY | DESK_MSG_FLAG_VARIABLE;
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_OK);        /* count = 0 */
    h->size = 32;
    CHECK(desk_msg_validate(b.bytes, 32) == DESK_ERR_INVAL); /* < min prefix */
    {
        /* count = 2 needs 24 + 16 + 2*56 = 152 */
        static union { unsigned char bytes[256]; unsigned long long align; } lb;
        desk_msg_hdr_t* lh = (desk_msg_hdr_t*)lb.bytes;
        desk_rep_win_list_t* rl = (desk_rep_win_list_t*)(lb.bytes + 24);
        memset(&lb, 0, sizeof(lb));
        desk_msg_hdr_init(lh, DESK_REQ_WIN_LIST, 11, 152);
        lh->flags = DESK_MSG_FLAG_REPLY | DESK_MSG_FLAG_VARIABLE;
        rl->total = 2;
        rl->count = 2;
        CHECK(desk_msg_validate(lb.bytes, 152) == DESK_OK);
        CHECK(desk_msg_validate(lb.bytes, 96) == DESK_ERR_INVAL); /* short */
        rl->count = 65; /* over DESK_WIN_LIST_MAX_COUNT */
        CHECK(desk_msg_validate(lb.bytes, 152) == DESK_ERR_INVAL);
    }

    /* WIN_SUBSCRIBE / WIN_ACTIVATE: fixed request, empty reply */
    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_WIN_SUBSCRIBE, 12, 40);
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_OK);
    desk_msg_hdr_init(h, DESK_REQ_WIN_SUBSCRIBE, 12, 32);
    CHECK(desk_msg_validate(b.bytes, 32) == DESK_ERR_INVAL);
    h->size = 24;
    h->flags = DESK_MSG_FLAG_REPLY;
    CHECK(desk_msg_validate(b.bytes, 24) == DESK_OK);
    desk_msg_hdr_init(h, DESK_REQ_WIN_ACTIVATE, 13, 32);
    CHECK(desk_msg_validate(b.bytes, 32) == DESK_OK);
    desk_msg_hdr_init(h, DESK_REQ_WIN_ACTIVATE, 13, 40);
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_ERR_INVAL);
    desk_msg_hdr_init(h, DESK_REQ_WIN_ACTIVATE, 13, 24);
    h->flags = DESK_MSG_FLAG_REPLY;
    CHECK(desk_msg_validate(b.bytes, 24) == DESK_OK);

    /* WIN_GET_TEXT reply: variable 8-byte prefix + len bytes */
    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_WIN_GET_TEXT, 14, 48);
    h->flags = DESK_MSG_FLAG_REPLY | DESK_MSG_FLAG_VARIABLE;
    ((desk_rep_win_text_t*)(b.bytes + 24))->len = 16; /* 24+8+16 = 48 */
    CHECK(desk_msg_validate(b.bytes, 48) == DESK_OK);
    ((desk_rep_win_text_t*)(b.bytes + 24))->len = 17; /* does not fit */
    CHECK(desk_msg_validate(b.bytes, 48) == DESK_ERR_INVAL);
    h->size = 32; /* exact min prefix: 24 + 8 */
    ((desk_rep_win_text_t*)(b.bytes + 24))->len = 0;
    CHECK(desk_msg_validate(b.bytes, 32) == DESK_OK);
    h->size = 24; /* below min prefix */
    CHECK(desk_msg_validate(b.bytes, 24) == DESK_ERR_INVAL);

    /* WIN_INFO event: 24 + 64 = 88 */
    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_EVT_WIN_INFO, 0, 88);
    ((desk_evt_win_info_t*)(b.bytes + 24))->kind = DESK_WIN_INFO_ADDED;
    CHECK(desk_msg_validate(b.bytes, 88) == DESK_OK);
    h->size = 96;
    CHECK(desk_msg_validate(b.bytes, 96) == DESK_ERR_INVAL);
    h->size = 88;
    h->flags = DESK_MSG_FLAG_REPLY;
    CHECK(desk_msg_validate(b.bytes, 88) == DESK_ERR_INVAL);

    /* unknown v0.2+ request type: structural checks only (server -> NOTSUP) */
    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, 0x7E01, 15, 40);
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_OK);
}

static void test_v02_fixes(void) {
    /* P1-1: desk_win_info_t exposes mapped (replaces reserved), still 56B */
    desk_win_info_t info;
    memset(&info, 0, sizeof(info));
    info.mapped = 1;
    CHECK(info.mapped == 1u);
    CHECK(sizeof(desk_win_info_t) == 56);
    CHECK(DESK_MSG_HEADER_SIZE + sizeof(desk_evt_win_info_t) <= DESK_EVENT_MAX_SIZE);

    /* P1-2: resync marker constant and zeroed info payload */
    CHECK(DESK_WIN_INFO_ADDED == 1u);
    CHECK(DESK_WIN_INFO_REMOVED == 2u);
    CHECK(DESK_WIN_INFO_CHANGED == 3u);
    CHECK(DESK_WIN_INFO_SNAPSHOT == 4u);
    CHECK(DESK_WIN_INFO_RESYNC == 5u);
    {
        msg_buf_t b;
        desk_msg_hdr_t* h = (desk_msg_hdr_t*)b.bytes;
        memset(&b, 0, sizeof(b));
        desk_msg_hdr_init(h, DESK_EVT_WIN_INFO, 0,
                DESK_MSG_HEADER_SIZE + sizeof(desk_evt_win_info_t));
        desk_evt_win_info_t* wi = (desk_evt_win_info_t*)(b.bytes + DESK_MSG_HEADER_SIZE);
        wi->kind = DESK_WIN_INFO_RESYNC;
        CHECK(desk_msg_validate(b.bytes, h->size) == DESK_OK);
        CHECK(wi->info.win_id == 0 && wi->info.mapped == 0);
    }

    /* P3-9: WIN_LIST max_count == 0 -> DESK_WIN_LIST_MAX_COUNT */
    CHECK(desk_win_list_max_count(0) == DESK_WIN_LIST_MAX_COUNT);
    CHECK(desk_win_list_max_count(1) == 1);
    CHECK(desk_win_list_max_count(DESK_WIN_LIST_MAX_COUNT) == DESK_WIN_LIST_MAX_COUNT);
    CHECK(desk_win_list_max_count(DESK_WIN_LIST_MAX_COUNT + 1) == DESK_WIN_LIST_MAX_COUNT);

    /* P3-10: UTF-8 boundary truncation */
    CHECK(desk_utf8_truncate_len("abc", 0) == 0);
    CHECK(desk_utf8_truncate_len("abc", 2) == 2);
    CHECK(desk_utf8_truncate_len("abc", 8) == 3);
    CHECK(desk_utf8_truncate_len("\xE4\xB8\xADz", 2) == 0); /* cuts before any char */
    CHECK(desk_utf8_truncate_len("\xE4\xB8\xADz", 3) == 3);
    CHECK(desk_utf8_truncate_len("a\xE4\xB8\xAD", 2) == 1);
    CHECK(desk_utf8_truncate_len("a\xE4\xB8\xAD", 3) == 1);
    CHECK(desk_utf8_truncate_len("a\xE4\xB8\xAD", 4) == 4);
    /* 4-byte emoji: F0 9F 98 80 */
    CHECK(desk_utf8_truncate_len("hi\xF0\x9F\x98\x80", 4) == 2);
    CHECK(desk_utf8_truncate_len("hi\xF0\x9F\x98\x80", 6) == 6);

    /* P2-7: layers derived from type; (layer, z) compositing order */
    CHECK(desk_win_layer_of(DESK_WIN_TYPE_DESKTOP) == 0);
    CHECK(desk_win_layer_of(DESK_WIN_TYPE_WIDGET) == 1);
    CHECK(desk_win_layer_of(DESK_WIN_TYPE_NORMAL) == 2);
    CHECK(desk_win_layer_of(DESK_WIN_TYPE_DIALOG) == 2);
    CHECK(desk_win_layer_of(DESK_WIN_TYPE_PANEL) == 3);
    CHECK(desk_win_layer_of(DESK_WIN_TYPE_POPUP) == 4);
    CHECK(desk_win_layer_of(DESK_WIN_TYPE_TOOLTIP) == 4);
    CHECK(desk_win_layer_of(DESK_WIN_TYPE_NOTIFICATION) == 5);
    {
        /* unsorted (type, z): widget(z=999) stays above desktop(z=5) and strictly
         * below normal(z=2); panel(z=1) sorts above normal(z=99) */
        const struct { uint32_t type; uint32_t z; } in[6] = {
            { DESK_WIN_TYPE_PANEL, 1 }, { DESK_WIN_TYPE_NORMAL, 99 },
            { DESK_WIN_TYPE_DESKTOP, 5 }, { DESK_WIN_TYPE_NOTIFICATION, 0 },
            { DESK_WIN_TYPE_NORMAL, 2 }, { DESK_WIN_TYPE_WIDGET, 999 }
        };
        uint32_t order[6] = { 0, 1, 2, 3, 4, 5 };
        for (int i = 1; i < 6; i++) {
            uint32_t key = order[i];
            int j = i - 1;
            while (j >= 0 &&
                    (desk_win_layer_of(in[order[j]].type) > desk_win_layer_of(in[key].type) ||
                     (desk_win_layer_of(in[order[j]].type) == desk_win_layer_of(in[key].type) &&
                      in[order[j]].z > in[key].z))) {
                order[j + 1] = order[j];
                j--;
            }
            order[j + 1] = key;
        }
        CHECK(order[0] == 2); /* desktop 5 */
        CHECK(order[1] == 5); /* widget 999 */
        CHECK(order[2] == 4); /* normal 2 */
        CHECK(order[3] == 1); /* normal 99 */
        CHECK(order[4] == 0); /* panel 1 */
        CHECK(order[5] == 3); /* notification 0 */
    }
}

static void test_event_ring(void) {
    /* 64 slots: 32 + 64*128 = 8224 bytes */
    static union {
        unsigned char bytes[8224 + 64];
        unsigned long long align;
    } storage;
    desk_evt_ring_hdr_t* ring = (desk_evt_ring_hdr_t*)storage.bytes;
    desk_event_t ev, out;
    uint32_t i;

    memset(&storage, 0, sizeof(storage));
    ring->magic = DESK_EVT_RING_MAGIC;
    ring->version = DESK_VERSION;
    ring->slot_count = 64;
    ring->slot_size = DESK_EVENT_MAX_SIZE;
    ring->head = 0;
    ring->tail = 0;

    CHECK(desk_evt_ring_check(ring, 8224) == 0);
    CHECK(desk_evt_ring_check(ring, 8223) != 0);
    CHECK(DESK_EVT_RING_BYTES(64) == 8224);

    /* check failures */
    ring->magic = 0;
    CHECK(desk_evt_ring_check(ring, 8224) != 0);
    ring->magic = DESK_EVT_RING_MAGIC;
    ring->slot_count = 48;
    CHECK(desk_evt_ring_check(ring, 8224) != 0);
    ring->slot_count = 64;
    ring->slot_size = 64;
    CHECK(desk_evt_ring_check(ring, 8224) != 0);
    ring->slot_size = DESK_EVENT_MAX_SIZE;
    ring->version = 0x00020000u;
    CHECK(desk_evt_ring_check(ring, 8224) != 0);
    ring->version = DESK_VERSION;

    CHECK(desk_evt_ring_pending(ring) == 0);
    CHECK(!desk_evt_ring_pop(ring, &out));

    /* produce 100 events (wraps past 64 slots) */
    for (i = 0; i < 100; i++) {
        desk_msg_hdr_t* h = &ev.hdr;
        memset(&ev, 0, sizeof(ev));
        desk_msg_hdr_init(h, (i % 2) ? DESK_EVT_KEY_PRESS : DESK_EVT_FRAME_DONE, 0,
                          DESK_MSG_HEADER_SIZE + ((i % 2) ? sizeof(desk_evt_key_t) : sizeof(desk_evt_frame_done_t)));
        h->seq = i + 1000;
        if (i % 2) {
            ev.u.key.win_id = (int32_t)i;
            ev.u.key.keycode = DESK_KEY_A;
            ev.u.key.modifiers = DESK_MOD_CTRL;
        } else {
            ev.u.frame_done.win_id = (int32_t)i;
            ev.u.frame_done.frame_id = i * 3;
        }
        /* producer side: copy, barrier, advance head */
        {
            unsigned char* dst = (unsigned char*)desk_evt_ring_slot(ring, ring->head);
            const unsigned char* src = (const unsigned char*)&ev;
            size_t n;
            for (n = 0; n < sizeof(desk_event_t); n++)
                dst[n] = src[n];
        }
        DESK_MB();
        ring->head = ring->head + 1u;

        /* consume two behind, keeping the ring from filling */
        if (ring->head - ring->tail > 4) {
            uint32_t expected = ring->tail;
            CHECK(desk_evt_ring_pop(ring, &out));
            CHECK(out.hdr.seq == expected + 1000);
            CHECK(desk_msg_validate(&out, DESK_MSG_HEADER_SIZE +
                    (uint32_t)desk_evt_payload_size(out.hdr.type)) == DESK_OK);
        }
    }
    /* drain remaining */
    {
        uint32_t last = 0;
        while (desk_evt_ring_pop(ring, &out)) {
            last = out.hdr.seq;
        }
        CHECK(ring->tail == ring->head);
        CHECK(last == 1099);
    }
    CHECK(desk_evt_ring_pending(ring) == 0);
    CHECK(!desk_evt_ring_pop(ring, &out));
}

static void test_hello_roundtrip_layout(void) {
    /* Build a HELLO reply in a buffer and read it back with the accessors a
     * client library would use. Catches padding/offset mistakes. */
    static union {
        unsigned char bytes[256];
        unsigned long long align;
    } b;
    desk_msg_hdr_t* h = (desk_msg_hdr_t*)b.bytes;
    desk_rep_hello_t* rep = (desk_rep_hello_t*)(b.bytes + sizeof(desk_msg_hdr_t));

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_HELLO, 42, sizeof(desk_msg_hdr_t) + sizeof(desk_rep_hello_t));
    h->flags = DESK_MSG_FLAG_REPLY;
    rep->server_version = DESK_VERSION;
    rep->server_caps = DESK_CAP_ALL_V01;
    rep->conn_flags = 0;
    rep->display_count = 1;
    rep->max_windows = DESK_MAX_WINDOWS;
    rep->max_surfaces = DESK_MAX_SURFACES;
    rep->evt_slot_size = DESK_EVENT_MAX_SIZE;
    rep->primary.index = 0;
    rep->primary.width = 240;
    rep->primary.height = 240;
    rep->primary.rotation = DESK_ROTATE_0;
    rep->primary.format = DESK_FORMAT_XRGB8888;
    rep->primary.scale = 1000;
    rep->primary.shape.type = DESK_SHAPE_ROUND;
    rep->primary.shape.radius = 120;
    rep->primary.shape.center_x = -1;
    rep->primary.shape.center_y = -1;
    memcpy(rep->primary.name, "round240", 9);

    CHECK(desk_msg_validate(b.bytes, DESK_MSG_HEADER_SIZE + sizeof(desk_rep_hello_t)) == DESK_OK);
    CHECK(h->size == DESK_MSG_HEADER_SIZE + sizeof(desk_rep_hello_t));
    CHECK(rep->primary.shape.type == DESK_SHAPE_ROUND);
    CHECK(desk_display_contains(&rep->primary, 120, 120));
    CHECK(!desk_display_contains(&rep->primary, 0, 0));
    CHECK(desk_version_negotiate(DESK_VERSION, rep->server_version) == DESK_VERSION);
}

static void test_validate_v10(void) {
    msg_buf_t b;
    desk_msg_hdr_t* h = (desk_msg_hdr_t*)b.bytes;

    /* v1.0 request payload sizes */
    CHECK(desk_req_payload_size(DESK_REQ_SET_DISPLAY_CONFIG) == 16);
    CHECK(desk_req_payload_size(DESK_REQ_SET_DISPLAY_MODE) == 16);
    CHECK(desk_req_payload_size(DESK_REQ_WIN_SET_GEOMETRY) == 24);
    CHECK(desk_req_payload_size(DESK_REQ_WIN_SET_STRUT) == 16);
    CHECK(desk_req_payload_size(DESK_REQ_WIN_SET_PARENT) == 16);
    CHECK(desk_req_payload_size(DESK_REQ_WIN_INTERACTIVE_MOVE) == 8);
    CHECK(desk_req_payload_size(DESK_REQ_WIN_INTERACTIVE_RESIZE) == 8);
    CHECK(desk_req_payload_size(DESK_REQ_KEY_GRAB) == 16);
    CHECK(desk_req_payload_size(DESK_REQ_GESTURE_GRAB) == 16);
    CHECK(desk_req_payload_size(DESK_REQ_TEXT_INPUT_STATE) == 32);
    CHECK(desk_req_payload_size(DESK_REQ_IME_COMMIT) == 72);
    CHECK(desk_req_payload_size(DESK_REQ_IME_PREEDIT) == 80);
    CHECK(desk_req_payload_size(DESK_REQ_IME_SET_ACTIVE) == 8);

    /* v1.0 empty replies */
    CHECK(desk_rep_payload_size(DESK_REQ_SET_DISPLAY_CONFIG) == 0);
    CHECK(desk_rep_payload_size(DESK_REQ_SET_DISPLAY_MODE) == 0);
    CHECK(desk_rep_payload_size(DESK_REQ_WIN_SET_GEOMETRY) == 0);
    CHECK(desk_rep_payload_size(DESK_REQ_WIN_SET_STRUT) == 0);
    CHECK(desk_rep_payload_size(DESK_REQ_WIN_SET_PARENT) == 0);
    CHECK(desk_rep_payload_size(DESK_REQ_WIN_INTERACTIVE_MOVE) == 0);
    CHECK(desk_rep_payload_size(DESK_REQ_WIN_INTERACTIVE_RESIZE) == 0);
    CHECK(desk_rep_payload_size(DESK_REQ_KEY_GRAB) == 0);
    CHECK(desk_rep_payload_size(DESK_REQ_GESTURE_GRAB) == 0);
    CHECK(desk_rep_payload_size(DESK_REQ_TEXT_INPUT_STATE) == 0);
    CHECK(desk_rep_payload_size(DESK_REQ_IME_COMMIT) == 0);
    CHECK(desk_rep_payload_size(DESK_REQ_IME_PREEDIT) == 0);
    CHECK(desk_rep_payload_size(DESK_REQ_IME_SET_ACTIVE) == 0);

    /* v1.0 / v1.3 event payload sizes & ring slot fit */
    CHECK(desk_evt_payload_size(DESK_EVT_DISPLAY_CHANGED) == 48);
    CHECK(desk_evt_payload_size(DESK_EVT_IME_PREEDIT) == 80);
    CHECK(desk_evt_payload_size(DESK_EVT_GLOBAL_KEY) == 16);
    CHECK(desk_evt_payload_size(DESK_EVT_TEXT_INPUT_STATE) == 32);
    CHECK(desk_evt_payload_size(DESK_EVT_IME_KEY) == 24);
    CHECK(DESK_MSG_HEADER_SIZE + sizeof(desk_evt_display_changed_t) <= DESK_EVENT_MAX_SIZE);
    CHECK(DESK_MSG_HEADER_SIZE + sizeof(desk_evt_ime_preedit_t) <= DESK_EVENT_MAX_SIZE);
    CHECK(DESK_MSG_HEADER_SIZE + sizeof(desk_evt_global_key_t) <= DESK_EVENT_MAX_SIZE);
    CHECK(DESK_MSG_HEADER_SIZE + sizeof(desk_evt_text_input_state_t) <= DESK_EVENT_MAX_SIZE);
    CHECK(DESK_MSG_HEADER_SIZE + sizeof(desk_evt_ime_key_t) <= DESK_EVENT_MAX_SIZE);

    /* validate sample v1.0 requests and events */
    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_WIN_SET_GEOMETRY, 20, 48);
    CHECK(desk_msg_validate(b.bytes, 48) == DESK_OK);
    h->size = 40;
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_ERR_INVAL);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_WIN_SET_STRUT, 21, 40);
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_WIN_SET_PARENT, 22, 40);
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_WIN_INTERACTIVE_MOVE, 23, 32);
    CHECK(desk_msg_validate(b.bytes, 32) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_WIN_INTERACTIVE_RESIZE, 24, 32);
    CHECK(desk_msg_validate(b.bytes, 32) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_KEY_GRAB, 25, 40);
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_GESTURE_GRAB, 26, 40);
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_TEXT_INPUT_STATE, 27, 56);
    CHECK(desk_msg_validate(b.bytes, 56) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_IME_COMMIT, 28, 96);
    CHECK(desk_msg_validate(b.bytes, 96) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_IME_PREEDIT, 29, 104);
    CHECK(desk_msg_validate(b.bytes, 104) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_EVT_DISPLAY_CHANGED, 0, 72);
    CHECK(desk_msg_validate(b.bytes, 72) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_EVT_IME_PREEDIT, 0, 104);
    CHECK(desk_msg_validate(b.bytes, 104) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_EVT_GLOBAL_KEY, 0, 40);
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_EVT_TEXT_INPUT_STATE, 0, 56);
    CHECK(desk_msg_validate(b.bytes, 56) == DESK_OK);
}

static void test_validate_v12(void) {
    msg_buf_t b;
    desk_msg_hdr_t* h = (desk_msg_hdr_t*)b.bytes;

    /* HELLO 64-bit capability word preserves exact wire sizes */
    CHECK(sizeof(desk_req_hello_t) == 16);
    CHECK(sizeof(desk_rep_hello_t) == 168);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_SET_DISPLAY_POWER, 30, 40);
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_OK);
    h->size = 32;
    CHECK(desk_msg_validate(b.bytes, 32) == DESK_ERR_INVAL);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_WIN_ACK_CONFIGURE, 31, 32);
    CHECK(desk_msg_validate(b.bytes, 32) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_WIN_SET_SIZE_HINTS, 32, 56);
    CHECK(desk_msg_validate(b.bytes, 56) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_WIN_SET_BACKDROP, 33, 48);
    CHECK(desk_msg_validate(b.bytes, 48) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_WIN_SET_REGIONS, 34, 168);
    CHECK(desk_msg_validate(b.bytes, 168) == DESK_OK);
    h->size = 160;
    CHECK(desk_msg_validate(b.bytes, 160) == DESK_ERR_INVAL);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_WIN_SET_TRANSFORM, 37, 56);
    CHECK(desk_msg_validate(b.bytes, 56) == DESK_OK);
    h->size = 48;
    CHECK(desk_msg_validate(b.bytes, 48) == DESK_ERR_INVAL);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_INJECT_INPUT, 35, 48);
    CHECK(desk_msg_validate(b.bytes, 48) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_REQ_CAPTURE_FRAME, 36, 48);
    CHECK(desk_msg_validate(b.bytes, 48) == DESK_OK);
    h->flags = DESK_MSG_FLAG_REPLY;
    CHECK(desk_msg_validate(b.bytes, 48) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_EVT_DISPLAY_POWER, 0, 40);
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_OK);

    memset(&b, 0, sizeof(b));
    desk_msg_hdr_init(h, DESK_EVT_THEME_CHANGED, 0, 40);
    CHECK(desk_msg_validate(b.bytes, 40) == DESK_OK);

    CHECK(DESK_MSG_HEADER_SIZE + sizeof(desk_evt_display_power_t) <= DESK_EVENT_MAX_SIZE);
    CHECK(DESK_MSG_HEADER_SIZE + sizeof(desk_evt_theme_changed_t) <= DESK_EVENT_MAX_SIZE);

    /* Unified desktop widget flags (v1.2) */
    CHECK((DESK_WIN_FLAG_NO_WIDGET_BAR & DESK_WIN_FLAG_CLIENT_MASK) == DESK_WIN_FLAG_NO_WIDGET_BAR);
    CHECK((DESK_WIN_FLAG_BODY_DRAG & DESK_WIN_FLAG_CLIENT_MASK) == DESK_WIN_FLAG_BODY_DRAG);
    CHECK((DESK_WIN_FLAG_NO_WIDGET_BAR & DESK_WIN_FLAG_BODY_DRAG) == 0u);
}

int main(void) {
    test_header();
    test_sizes();
    test_validate_requests();
    test_validate_replies_and_events();
    test_version_and_caps();
    test_validate_v02();
    test_v02_fixes();
    test_validate_v10();
    test_validate_v12();
    test_event_ring();
    test_hello_roundtrip_layout();
    printf("test_protocol: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
