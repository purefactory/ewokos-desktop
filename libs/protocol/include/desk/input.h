/* Desk Protocol v0.1 — input constants and value encodings.
 *
 * Events carry display coordinates for absolute pointers and window-local
 * coordinates where noted in protocol.h. Keyboard events carry USB HID
 * Usage Page 0x07 (Keyboard/Keypad) usages; text is delivered separately via
 * DESK_EVT_TEXT_INPUT (UTF-8) so keyboard layout, dead keys and IMEs never
 * leak into the key event stream.
 */
#ifndef DESK_INPUT_H
#define DESK_INPUT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- modifiers (bitmask) -------------------------------------------------- */
#define DESK_MOD_SHIFT    (1u << 0)
#define DESK_MOD_CTRL     (1u << 1)
#define DESK_MOD_ALT      (1u << 2)  /* Alt / Option */
#define DESK_MOD_META     (1u << 3)  /* Windows key / Command / Super */
#define DESK_MOD_CAPS     (1u << 4)  /* Caps Lock locked */
#define DESK_MOD_NUM      (1u << 5)  /* Num Lock locked */
#define DESK_MOD_SCROLL   (1u << 6)  /* Scroll Lock locked */

/* ---- pointer buttons (bitmask in BUTTON/MOTION events) -------------------- */
#define DESK_BTN_LEFT     (1u << 0)
#define DESK_BTN_MIDDLE   (1u << 1)
#define DESK_BTN_RIGHT    (1u << 2)
#define DESK_BTN_SIDE     (1u << 3)  /* X1 */
#define DESK_BTN_EXTRA    (1u << 4)  /* X2 */
#define DESK_BTN_BACK     (1u << 5)
#define DESK_BTN_FORWARD  (1u << 6)

/* ---- pointer axes --------------------------------------------------------- */
#define DESK_AXIS_VERTICAL    0
#define DESK_AXIS_HORIZONTAL  1
/* Axis values are high-resolution wheel deltas in 1/120 units: 120 = one
 * notch forward/up, -120 = one notch backward/down. */
#define DESK_AXIS_UNIT        120

/* ---- pointer lock / grab value flags (used in event flags) ---------------- */
#define DESK_EVT_FLAG_LOCKED    (1u << 0)  /* motion is relative (pointer lock active) */
#define DESK_EVT_FLAG_SYNTHETIC (1u << 1)  /* event synthesised from touch */
#define DESK_EVT_FLAG_PHYSICAL  (1u << 2)  /* real hardware pointer */

/* ---- keyboard: USB HID Usage Page 0x07 (selected usages) -----------------
 * Full table: USB HID Usage Tables, section 10 "Keyboard/Keypad Page".
 * Keycodes below 0xE0 are ordinary keys; 0xE0..0xE7 are modifiers (left
 * ctrl/shift/alt/meta, right ctrl/shift/alt/meta); 0xE8..0xEF are reserved
 * for future media usages mapped by deskd. Clients must ignore unknown codes.
 */
#define DESK_KEY_NONE         0x00
#define DESK_KEY_A            0x04
#define DESK_KEY_B            0x05
#define DESK_KEY_C            0x06
#define DESK_KEY_D            0x07
#define DESK_KEY_E            0x08
#define DESK_KEY_F            0x09
#define DESK_KEY_G            0x0A
#define DESK_KEY_H            0x0B
#define DESK_KEY_I            0x0C
#define DESK_KEY_J            0x0D
#define DESK_KEY_K            0x0E
#define DESK_KEY_L            0x0F
#define DESK_KEY_M            0x10
#define DESK_KEY_N            0x11
#define DESK_KEY_O            0x12
#define DESK_KEY_P            0x13
#define DESK_KEY_Q            0x14
#define DESK_KEY_R            0x15
#define DESK_KEY_S            0x16
#define DESK_KEY_T            0x17
#define DESK_KEY_U            0x18
#define DESK_KEY_V            0x19
#define DESK_KEY_W            0x1A
#define DESK_KEY_X            0x1B
#define DESK_KEY_Y            0x1C
#define DESK_KEY_Z            0x1D
#define DESK_KEY_1            0x1E
#define DESK_KEY_2            0x1F
#define DESK_KEY_3            0x20
#define DESK_KEY_4            0x21
#define DESK_KEY_5            0x22
#define DESK_KEY_6            0x23
#define DESK_KEY_7            0x24
#define DESK_KEY_8            0x25
#define DESK_KEY_9            0x26
#define DESK_KEY_0            0x27
#define DESK_KEY_ENTER        0x28
#define DESK_KEY_ESC          0x29
#define DESK_KEY_BACKSPACE    0x2A
#define DESK_KEY_TAB          0x2B
#define DESK_KEY_SPACE        0x2C
#define DESK_KEY_MINUS        0x2D
#define DESK_KEY_EQUAL        0x2E
#define DESK_KEY_LEFTBRACE    0x2F
#define DESK_KEY_RIGHTBRACE   0x30
#define DESK_KEY_BACKSLASH    0x31
#define DESK_KEY_SEMICOLON    0x33
#define DESK_KEY_APOSTROPHE   0x34
#define DESK_KEY_GRAVE        0x35
#define DESK_KEY_COMMA        0x36
#define DESK_KEY_DOT          0x37
#define DESK_KEY_SLASH        0x38
#define DESK_KEY_CAPSLOCK     0x39
#define DESK_KEY_F1           0x3A
#define DESK_KEY_F2           0x3B
#define DESK_KEY_F3           0x3C
#define DESK_KEY_F4           0x3D
#define DESK_KEY_F5           0x3E
#define DESK_KEY_F6           0x3F
#define DESK_KEY_F7           0x40
#define DESK_KEY_F8           0x41
#define DESK_KEY_F9           0x42
#define DESK_KEY_F10          0x43
#define DESK_KEY_F11          0x44
#define DESK_KEY_F12          0x45
#define DESK_KEY_SYSRQ        0x46
#define DESK_KEY_SCROLLLOCK   0x47
#define DESK_KEY_PAUSE        0x48
#define DESK_KEY_INSERT       0x49
#define DESK_KEY_HOME         0x4A
#define DESK_KEY_PAGEUP       0x4B
#define DESK_KEY_DELETE       0x4C
#define DESK_KEY_END          0x4D
#define DESK_KEY_PAGEDOWN     0x4E
#define DESK_KEY_RIGHT        0x4F
#define DESK_KEY_LEFT         0x50
#define DESK_KEY_DOWN         0x51
#define DESK_KEY_UP           0x52
#define DESK_KEY_NUMLOCK      0x53
#define DESK_KEY_KP_SLASH     0x54
#define DESK_KEY_KP_STAR      0x55
#define DESK_KEY_KP_MINUS     0x56
#define DESK_KEY_KP_PLUS      0x57
#define DESK_KEY_KP_ENTER     0x58
#define DESK_KEY_KP_1         0x59
#define DESK_KEY_KP_2         0x5A
#define DESK_KEY_KP_3         0x5B
#define DESK_KEY_KP_4         0x5C
#define DESK_KEY_KP_5         0x5D
#define DESK_KEY_KP_6         0x5E
#define DESK_KEY_KP_7         0x5F
#define DESK_KEY_KP_8         0x60
#define DESK_KEY_KP_9         0x61
#define DESK_KEY_KP_0         0x62
#define DESK_KEY_KP_DOT       0x63
#define DESK_KEY_LEFTCTRL     0xE0
#define DESK_KEY_LEFTSHIFT    0xE1
#define DESK_KEY_LEFTALT      0xE2
#define DESK_KEY_LEFTMETA     0xE3
#define DESK_KEY_RIGHTCTRL    0xE4
#define DESK_KEY_RIGHTSHIFT   0xE5
#define DESK_KEY_RIGHTALT     0xE6
#define DESK_KEY_RIGHTMETA    0xE7
/* Pointer buttons also arrive as keycodes in this range when clients want
 * button-like key semantics (reserved for v0.2; v0.1 uses POINTER_BUTTON). */
#define DESK_KEY_BTN_LEFT     0xE8
#define DESK_KEY_BTN_RIGHT    0xE9
#define DESK_KEY_BTN_MIDDLE   0xEA
#define DESK_KEY_BTN_SIDE     0xEB
#define DESK_KEY_BTN_EXTRA    0xEC

/* ---- touch ---------------------------------------------------------------- */
#define DESK_TOUCH_MAX        10      /* max simultaneous contacts (slots 0..9) */
/* pressure is normalised to 0..1024 (0 = no pressure/no support, 1024 = full) */
#define DESK_PRESSURE_MAX     1024u

/* ---- gestures -------------------------------------------------------------
 * Gesture events are advisory: deskd emits them when DESK_CAP_GESTURES is set
 * and a recognizer is configured. dx/dy are in pixels, scale is x1000
 * (1000 = 1.0), rotation is in 1/1000 degree (clockwise positive).
 */
#define DESK_GESTURE_TAP             1u
#define DESK_GESTURE_DOUBLE_TAP      2u
#define DESK_GESTURE_LONG_PRESS      3u
#define DESK_GESTURE_DRAG            4u
#define DESK_GESTURE_SWIPE           5u
#define DESK_GESTURE_PINCH           6u
#define DESK_GESTURE_ROTATE          7u
#define DESK_GESTURE_EDGE_SWIPE_LEFT   8u
#define DESK_GESTURE_EDGE_SWIPE_RIGHT  9u
#define DESK_GESTURE_EDGE_SWIPE_TOP    10u
#define DESK_GESTURE_EDGE_SWIPE_BOTTOM 11u

/* v1.3 gesture lifecycle phases (packed into desk_evt_gesture_t.reserved bits 16..19;
 * bits 0..15 carry grab_id so phase==DISCRETE is wire-identical to v1.0). */
enum {
    DESK_GESTURE_PHASE_DISCRETE = 0u, /* single-shot (v1.0 compat or tap/double-tap) */
    DESK_GESTURE_PHASE_BEGIN    = 1u, /* continuous gesture recognized & started */
    DESK_GESTURE_PHASE_UPDATE   = 2u, /* incremental progress update during drag/swipe/pinch */
    DESK_GESTURE_PHASE_END      = 3u, /* gesture committed on release */
    DESK_GESTURE_PHASE_CANCEL   = 4u  /* gesture aborted / superseded */
};

#define DESK_GESTURE_META(phase, grab_id) \
    ((((uint32_t)(phase) & 0x0Fu) << 16) | ((uint32_t)(grab_id) & 0xFFFFu))

static inline uint32_t desk_gesture_meta_phase(uint32_t meta) {
    return (meta >> 16) & 0x0Fu;
}

static inline uint32_t desk_gesture_meta_grab_id(uint32_t meta) {
    return meta & 0xFFFFu;
}

/* ---- drag and drop actions (bitmask) -------------------------------------- */
#define DESK_DND_ACTION_COPY    (1u << 0)
#define DESK_DND_ACTION_MOVE    (1u << 1)
#define DESK_DND_ACTION_LINK    (1u << 2)
#define DESK_DND_ACTION_NONE    0u

/* ---- drag and drop event flags -------------------------------------------- */
#define DESK_DND_FLAG_TRUNCATED (1u << 0)  /* payload longer than DESK_MAX_DND_INLINE */
#define DESK_DND_FLAG_URI_LIST  (1u << 1)  /* payload is text/uri-list */

/* ---- clipboard mime (v0.1 required types) --------------------------------- */
#define DESK_MIME_TEXT      "text/plain;charset=utf-8"
#define DESK_MIME_URI_LIST  "text/uri-list"

/* ---- app menu item flags --------------------------------------------------- */
#define DESK_MENU_ITEM_SUBMENU   (1u << 0)  /* item has children (parent_id == item id) */
#define DESK_MENU_ITEM_SEPARATOR (1u << 1)  /* separator; id ignored, label empty */
#define DESK_MENU_ITEM_CHECKED   (1u << 2)
#define DESK_MENU_ITEM_DISABLED  (1u << 3)
#define DESK_MENU_ITEM_RADIO     (1u << 4)
#define DESK_MENU_ROOT_PARENT    0xFFFFFFFFu /* parent_id of top-level items */

/* ---- notification flags ---------------------------------------------------- */
#define DESK_NOTIFY_FLAG_URGENT  (1u << 0)

/* ---- IME / text input purpose (v1.0: DESK_REQ_TEXT_INPUT_STATE) ----------- */
#define DESK_INPUT_PURPOSE_TEXT     0u
#define DESK_INPUT_PURPOSE_NUMBER   1u
#define DESK_INPUT_PURPOSE_PASSWORD 2u
#define DESK_INPUT_PURPOSE_EMAIL    3u
#define DESK_INPUT_PURPOSE_URL      4u
#define DESK_INPUT_PURPOSE_SEARCH   5u

/* High bits of DESK_EVT_TEXT_INPUT_STATE.flags populated by deskd (v1.3):
 * allow the Shell to auto-show the built-in soft keyboard when no external
 * hardware keyboard is connected/active, and auto-dismiss it when physical
 * typing begins. */
#define DESK_TEXT_INPUT_FLAG_HW_KBD_PRESENT (1u << 16)
#define DESK_TEXT_INPUT_FLAG_HW_KBD_ACTIVE  (1u << 17)

#ifdef __cplusplus
}
#endif

#endif /* DESK_INPUT_H */
