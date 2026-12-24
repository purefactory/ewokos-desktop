//! Safe Rust bindings over `runtime/ewok_abi/desk_bridge.c` (`libdesk`, `libdui`, VFS).

use std::ffi::{CString, c_char, c_void};

/// Desk Protocol v1.0 event type codes (`libs/protocol/include/desk/protocol.h`).
pub mod evt {
    /// Window geometry/state/flags changed.
    pub const WIN_CONFIGURE: u16 = 0x8001;
    /// Window close requested by user/WM/session.
    pub const WIN_CLOSE: u16 = 0x8002;
    /// Window gained keyboard focus.
    pub const WIN_FOCUS_IN: u16 = 0x8003;
    /// Window lost keyboard focus.
    pub const WIN_FOCUS_OUT: u16 = 0x8004;
    /// Window state changed.
    pub const WIN_STATE: u16 = 0x8005;
    /// Committed frame presented by compositor.
    pub const FRAME_DONE: u16 = 0x8006;
    /// Window list change notification (subscribers only).
    pub const WIN_INFO: u16 = 0x8007;
    /// Display mode/scale/rotation changed.
    pub const DISPLAY_CHANGED: u16 = 0x8008;
    /// Display power state changed (v1.2).
    pub const DISPLAY_POWER: u16 = 0x8009;
    /// System theme / color-scheme / accent changed (v1.2/v1.3).
    pub const THEME_CHANGED: u16 = 0x800A;
    /// Dynamic safe-area / software keyboard insets changed (v1.3).
    pub const INSETS_CHANGED: u16 = 0x800B;
    /// Window lifecycle state changed (v1.3).
    pub const WIN_LIFECYCLE: u16 = 0x800C;

    /// Pointer entered a window.
    pub const POINTER_ENTER: u16 = 0x8010;
    /// Pointer left a window.
    pub const POINTER_LEAVE: u16 = 0x8011;
    /// Pointer moved (display coordinates).
    pub const POINTER_MOTION: u16 = 0x8012;
    /// Pointer button pressed or released.
    pub const POINTER_BUTTON: u16 = 0x8013;
    /// Pointer wheel / scroll axis event.
    pub const POINTER_AXIS: u16 = 0x8014;

    /// Physical key pressed (USB HID Usage Page 0x07).
    pub const KEY_PRESS: u16 = 0x8020;
    /// Physical key released.
    pub const KEY_RELEASE: u16 = 0x8021;
    /// UTF-8 text input from layout/IME.
    pub const TEXT_INPUT: u16 = 0x8022;
    /// IME uncommitted composition preedit text.
    pub const IME_PREEDIT: u16 = 0x8023;

    /// Multi-touch contact pressed.
    pub const TOUCH_DOWN: u16 = 0x8024;
    /// Multi-touch contact moved.
    pub const TOUCH_MOTION: u16 = 0x8025;
    /// Multi-touch contact lifted.
    pub const TOUCH_UP: u16 = 0x8026;
    /// Multi-touch contact cancelled by system gesture grab.
    pub const TOUCH_CANCEL: u16 = 0x8027;
    /// Recognised touch gesture (phased in v1.3).
    pub const GESTURE: u16 = 0x8028;
    /// Grabbed global hotkey event (`DESK_EVT_GLOBAL_KEY`).
    pub const GLOBAL_KEY: u16 = 0x8029;
    /// App text-input cursor/purpose state (`DESK_EVT_TEXT_INPUT_STATE`).
    pub const TEXT_INPUT_STATE: u16 = 0x802A;
    /// Physical key intercepted for active IME (`DESK_EVT_IME_KEY`).
    pub const IME_KEY: u16 = 0x802B;
}

/// Desk connection HELLO role flags (`libs/protocol/include/desk/protocol.h`).
pub mod conn_flag {
    /// Opt in to raw multi-touch events (`DESK_CONN_FLAG_WANT_TOUCH`).
    pub const WANT_TOUCH: u32 = 1 << 0;
    /// Privileged Shell/WM role (`DESK_CONN_FLAG_SHELL`).
    pub const SHELL: u32 = 1 << 1;
    /// Privileged IME role (`DESK_CONN_FLAG_IME`).
    pub const IME: u32 = 1 << 2;
    /// Privileged screen/window capture role (`DESK_CONN_FLAG_CAPTURE`).
    pub const CAPTURE: u32 = 1 << 3;
    /// Privileged input injection role (`DESK_CONN_FLAG_INPUT_INJECT`).
    pub const INPUT_INJECT: u32 = 1 << 4;
}

/// Desk Protocol v1.3 lifecycle states (`libs/protocol/include/desk/window.h`).
pub mod lifecycle {
    /// Foreground & focused.
    pub const ACTIVE: u32 = 0;
    /// Visible but unfocused.
    pub const INACTIVE: u32 = 1;
    /// Minimized, hidden, or fully occluded.
    pub const BACKGROUND: u32 = 2;
    /// Frozen / deeply suspended.
    pub const SUSPENDED: u32 = 3;
}

/// Desk Protocol v1.3 WM policies (`libs/protocol/include/desk/window.h`).
pub mod wm_policy {
    /// Floating decorated desktop windows.
    pub const DESKTOP: u32 = 0;
    /// Full-work-area single-app mobile mode.
    pub const MOBILE: u32 = 1;
    /// Fullscreen kiosk mode.
    pub const KIOSK: u32 = 2;

    /// Suppress implicit desktop menubar reservation (`DESK_WM_POLICY_FLAG_NO_IMPLICIT_MENUBAR`).
    pub const FLAG_NO_IMPLICIT_MENUBAR: u32 = 1 << 0;
    /// Honor explicit minimize animation target rect (`DESK_WM_POLICY_FLAG_HAS_MIN_TARGET`).
    pub const FLAG_HAS_MIN_TARGET: u32 = 1 << 1;
    /// Strip server-side titlebar decorations (`DESK_WM_POLICY_FLAG_HIDE_DECORATIONS`).
    pub const FLAG_STRIP_DECORATIONS: u32 = 1 << 2;
    /// Auto-maximize normal windows to fill work area (`DESK_WM_POLICY_FLAG_AUTO_MAXIMIZE`).
    pub const FLAG_AUTO_MAXIMIZE: u32 = 1 << 3;
}

/// Desk Protocol v1.3 gesture kinds & phases (`libs/protocol/include/desk/input.h`).
pub mod gesture {
    /// Single tap.
    pub const TAP: u32 = 1;
    /// Double tap.
    pub const DOUBLE_TAP: u32 = 2;
    /// Press-and-hold long press.
    pub const LONG_PRESS: u32 = 3;
    /// Free swipe.
    pub const SWIPE: u32 = 4;
    /// Two-finger pinch zoom.
    pub const PINCH: u32 = 5;
    /// Two-finger rotation.
    pub const ROTATE: u32 = 6;
    /// Swipe from left display edge.
    pub const EDGE_SWIPE_LEFT: u32 = 7;
    /// Swipe from right display edge.
    pub const EDGE_SWIPE_RIGHT: u32 = 8;
    /// Swipe from top display edge.
    pub const EDGE_SWIPE_TOP: u32 = 9;
    /// Swipe from bottom display edge.
    pub const EDGE_SWIPE_BOTTOM: u32 = 10;

    /// One-shot discrete gesture (tap, double-tap, long-press).
    pub const PHASE_DISCRETE: u32 = 0;
    /// Continuous gesture started.
    pub const PHASE_BEGIN: u32 = 1;
    /// Continuous gesture updated.
    pub const PHASE_UPDATE: u32 = 2;
    /// Continuous gesture finished cleanly.
    pub const PHASE_END: u32 = 3;
    /// Continuous gesture cancelled.
    pub const PHASE_CANCEL: u32 = 4;
}

/// Desk window type codes (`libs/protocol/include/desk/window.h`).
pub mod win_type {
    /// Ordinary application window.
    pub const NORMAL: u32 = 0;
    /// Dialog window.
    pub const DIALOG: u32 = 1;
    /// Override-redirect menu / popup.
    pub const POPUP: u32 = 2;
    /// Non-interactive tooltip surface.
    pub const TOOLTIP: u32 = 3;
    /// Dock / panel / menu bar.
    pub const PANEL: u32 = 4;
    /// Wallpaper / desktop layer.
    pub const DESKTOP: u32 = 5;
    /// Top-most notification surface.
    pub const NOTIFICATION: u32 = 6;
    /// Desktop widget layer (above wallpaper, strictly below normal app windows).
    pub const WIDGET: u32 = 7;
}

/// Desk window state codes (`libs/protocol/include/desk/window.h`).
pub mod win_state {
    /// Normal floating window.
    pub const NORMAL: u32 = 0;
    /// Maximized window.
    pub const MAXIMIZED: u32 = 1;
    /// Minimized / hidden window.
    pub const MINIMIZED: u32 = 2;
    /// Fullscreen window.
    pub const FULLSCREEN: u32 = 3;
}

/// Desk window flags (`libs/protocol/include/desk/window.h`).
pub mod win_flag {
    /// WM draws titlebar and borders.
    pub const DECORATED: u32 = 1 << 0;
    /// User may resize window.
    pub const RESIZABLE: u32 = 1 << 1;
    /// Window can be maximized.
    pub const MAXIMIZABLE: u32 = 1 << 2;
    /// Window can be minimized.
    pub const MINIMIZABLE: u32 = 1 << 3;
    /// Always on top of normal windows.
    pub const ALWAYS_ON_TOP: u32 = 1 << 4;
    /// Never takes keyboard focus.
    pub const NO_FOCUS: u32 = 1 << 5;
    /// Click-through; passes input to windows below.
    pub const NO_INPUT: u32 = 1 << 6;
    /// Honour client-requested x/y coordinates.
    pub const POSITION_FIXED: u32 = 1 << 9;
    /// Omit window from taskbar/dock listings.
    pub const SKIP_TASKBAR: u32 = 1 << 10;
    /// Request focus when mapped.
    pub const TAKE_FOCUS: u32 = 1 << 11;
    /// Suppress compositor-managed floating mini-bar on desktop widgets.
    pub const NO_WIDGET_BAR: u32 = 1 << 13;
    /// Allow compositor interactive drag directly on widget body pixels.
    pub const BODY_DRAG: u32 = 1 << 14;
}

/// Desk surface flags (`libs/protocol/include/desk/surface.h`).
pub mod surf_flag {
    /// Client guarantees alpha == 0xFF everywhere.
    pub const OPAQUE: u32 = 1 << 0;
    /// Compositor blends by per-pixel alpha.
    pub const ALPHA: u32 = 1 << 1;
    /// Zero-copy 2-slot shared-memory ping-pong swapchain (eliminates `surface_snapshot`).
    pub const DOUBLE_BUFFER: u32 = 1 << 2;
    /// Static single-buffered surface (e.g. wallpaper); `deskd` reads `px` directly without snapshot SHM.
    pub const NO_SNAPSHOT: u32 = 1 << 4;
}

/// Window region update flags (`DESK_REGION_SET_*`, Desk Protocol v1.2).
pub mod region_flag {
    /// Update window-local opaque culling rectangles (`0` clears).
    pub const SET_OPAQUE: u32 = 1 << 0;
    /// Update window-local input hit-test rectangles (`0` clears).
    pub const SET_INPUT: u32 = 1 << 1;
}

/// Desk input constants (`libs/protocol/include/desk/input.h`).
pub mod input {
    /// Left pointer button bit.
    pub const BTN_LEFT: u32 = 1 << 0;
    /// Middle pointer button bit.
    pub const BTN_MIDDLE: u32 = 1 << 1;
    /// Right pointer button bit.
    pub const BTN_RIGHT: u32 = 1 << 2;

    /// Shift modifier bit.
    pub const MOD_SHIFT: u32 = 1 << 0;
    /// Control modifier bit.
    pub const MOD_CTRL: u32 = 1 << 1;
    /// Alt / Option modifier bit.
    pub const MOD_ALT: u32 = 1 << 2;
    /// Meta / Super / Command modifier bit.
    pub const MOD_META: u32 = 1 << 3;
    /// Caps lock bit.
    pub const MOD_CAPS: u32 = 1 << 4;

    /// Vertical wheel axis.
    pub const AXIS_VERTICAL: u32 = 0;
    /// Horizontal wheel axis.
    pub const AXIS_HORIZONTAL: u32 = 1;
}

/// Display descriptor returned by `DeskConn::display`.
#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct EwokDisplayInfo {
    /// Display index (0 = primary).
    pub index: u32,
    /// Width in physical pixels.
    pub width: u32,
    /// Height in physical pixels.
    pub height: u32,
    /// Integer scale factor.
    pub scale: u32,
    /// Refresh rate in Hz.
    pub refresh_hz: u32,
    /// Display rotation enum.
    pub rotation: u32,
    /// Display shape enum.
    pub shape_type: u32,
    /// Rounded display corner radius.
    pub shape_radius: i32,
    /// Safe-area origin X.
    pub safe_x: i32,
    /// Safe-area origin Y.
    pub safe_y: i32,
    /// Safe-area width.
    pub safe_w: i32,
    /// Safe-area height.
    pub safe_h: i32,
}

/// Allocated `deskd` shared-memory surface descriptor.
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct EwokSurfaceInfo {
    /// Opaque C handle owned by `DeskSurface`.
    pub handle: *mut c_void,
    /// Server-assigned surface id.
    pub id: i32,
    /// Surface width in pixels.
    pub width: u32,
    /// Surface height in pixels.
    pub height: u32,
    /// Row stride in **bytes** (`width * 4`).
    pub stride: u32,
    /// Non-zero when backed by a 2-slot zero-copy double-buffered swapchain.
    pub double_buffered: u32,
    /// Mapped ARGB8888 pixel buffer pointer (flips automatically on commit when double-buffered).
    pub pixels: *mut u32,
}

/// Window configure snapshot from `deskd`.
#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct EwokWinConf {
    /// Server-assigned window id.
    pub win_id: i32,
    /// Bound surface id.
    pub surface_id: i32,
    /// Content origin X in display coordinates.
    pub x: i32,
    /// Content origin Y in display coordinates.
    pub y: i32,
    /// Content width in pixels.
    pub w: i32,
    /// Content height in pixels.
    pub h: i32,
    /// Current `win_state::*`.
    pub state: u32,
    /// Effective `win_flag::*`.
    pub flags: u32,
    /// Monotonic configure epoch.
    pub epoch: u32,
}

/// Window list entry returned by `DeskConn::win_list`.
#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct EwokWinInfo {
    /// Window id.
    pub win_id: i32,
    /// Window type (`win_type::*`).
    pub kind: u32,
    /// Window state (`win_state::*`).
    pub state: u32,
    /// Window flags (`win_flag::*`).
    pub flags: u32,
    /// X origin.
    pub x: i32,
    /// Y origin.
    pub y: i32,
    /// Width.
    pub w: i32,
    /// Height.
    pub h: i32,
    /// Z order.
    pub z: u32,
    /// Non-zero when focused.
    pub focused: u8,
    /// Non-zero when mapped/visible.
    pub mapped: u8,
    /// Struct alignment padding.
    pub _pad: [u8; 2],
}

/// Flattened `desk_event_t`.
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct EwokDeskEvent {
    /// Event type (`evt::*`).
    pub kind: u16,
    /// Event header flags.
    pub flags: u16,
    /// Target window id.
    pub win_id: i32,
    /// Signed integer payloads (`x`, `y`, `dx`/`w`, `dy`/`h`).
    pub i0: i32,
    /// Signed integer payload 1.
    pub i1: i32,
    /// Signed integer payload 2.
    pub i2: i32,
    /// Signed integer payload 3.
    pub i3: i32,
    /// Unsigned integer payload 0 (`button`/`keycode`/`state`/`axis`).
    pub u0: u32,
    /// Unsigned integer payload 1 (`buttons`/`flags`).
    pub u1: u32,
    /// Unsigned integer payload 2 (`modifiers`/`epoch`).
    pub u2: u32,
    /// Unsigned integer payload 3 (`repeat`).
    pub u3: u32,
    /// Valid byte count in `text`.
    pub text_len: u32,
    /// UTF-8 payload for `evt::TEXT_INPUT`.
    pub text: [u8; 64],
}

impl Default for EwokDeskEvent {
    fn default() -> Self {
        Self {
            kind: 0,
            flags: 0,
            win_id: 0,
            i0: 0,
            i1: 0,
            i2: 0,
            i3: 0,
            u0: 0,
            u1: 0,
            u2: 0,
            u3: 0,
            text_len: 0,
            text: [0; 64],
        }
    }
}

/// Native EwokOS VFS directory entry.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct EwokVfsEntry {
    /// NUL-terminated entry name.
    pub name: [u8; 128],
    /// Kind enum: 1=dir, 2=file, 3=link, 4=pipe, 5=char, 6=block.
    pub kind: u32,
    /// POSIX mode bits.
    pub mode: u32,
    /// Size in bytes.
    pub size: i64,
}

impl Default for EwokVfsEntry {
    fn default() -> Self {
        Self {
            name: [0; 128],
            kind: 0,
            mode: 0,
            size: 0,
        }
    }
}

/// Hardware GPU / Desk v1.1 Subsurface capability report from `DESK_REQ_QUERY_GPU`.
#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct EwokGpuInfo {
    /// 1 if `/dev/g2d` responded to `has_g2d()`.
    pub g2d_available: u32,
    /// Backend compiler/GPU target version (e.g. V3D 71, Adreno 690, or 0).
    pub gpu_version: u32,
    /// Engine clock in Hz (0 if unreported).
    pub clock_hz: u32,
    /// 1 if hardware 3D PGL pipeline is available.
    pub pgl_3d_available: u32,
    /// Active Desk Protocol server capability mask.
    pub caps_mask: u32,
    /// Server subsurface capacity.
    pub max_subsurfaces: u32,
    /// Currently active subsurfaces on `deskd`.
    pub active_subsurfaces: u32,
    /// Negotiated server Desk Protocol version `(major << 16) | minor`.
    pub server_version: u32,
    /// Active Desk Protocol v1.2 extended 64-bit capability word (`DESK_CAP2_*`).
    pub caps_hi: u32,
    /// Live compositor frame rate (real frames presented in the last 1 second).
    pub compositor_fps: u32,
}

unsafe extern "C" {
    fn ewok_klog_write(ptr: *const u8, len: usize);
    fn ewok_time_us() -> u64;
    fn ewok_sleep_ms(ms: u32);
    fn ewok_zygote_wakeup(pid: i32);

    fn ewok_desk_connect(dev_path: *const c_char) -> *mut c_void;
    fn ewok_desk_connect_ex(dev_path: *const c_char, flags: u32) -> *mut c_void;
    fn ewok_desk_disconnect(conn: *mut c_void);
    fn ewok_desk_get_display(
        conn: *mut c_void,
        index: u32,
        out: *mut EwokDisplayInfo,
    ) -> i32;
    fn ewok_desk_set_display_mode(
        conn: *mut c_void,
        index: u32,
        width: u32,
        height: u32,
    ) -> i32;
    fn ewok_desk_set_display_config(
        conn: *mut c_void,
        index: u32,
        change_mask: u32,
        rotation: u32,
        scale: u32,
    ) -> i32;
    fn ewok_desk_set_theme(
        conn: *mut c_void,
        flags: u32,
        color_scheme: u32,
        accent_argb: u32,
        theme_name: *const c_char,
    ) -> i32;
    fn ewok_desk_get_theme(
        conn: *mut c_void,
        out_gen: *mut u32,
        out_scheme: *mut u32,
        out_accent: *mut u32,
        out_name: *mut u8,
        name_cap: u32,
    ) -> i32;
    fn ewok_desk_set_insets(
        conn: *mut c_void,
        index: u32,
        flags: u32,
        top: i32,
        bottom: i32,
        left: i32,
        right: i32,
        kb_h: i32,
        kb_anim_ms: u32,
    ) -> i32;
    fn ewok_desk_set_wm_policy(
        conn: *mut c_void,
        mode: u32,
        flags: u32,
        min_x: i32,
        min_y: i32,
        min_w: i32,
        min_h: i32,
    ) -> i32;
    fn ewok_desk_win_set_min_target(
        conn: *mut c_void,
        win_id: i32,
        x: i32,
        y: i32,
        w: i32,
        h: i32,
    ) -> i32;
    fn ewok_desk_gesture_grab(
        conn: *mut c_void,
        kind: u32,
        fingers: u32,
        out_grab_id: *mut u32,
    ) -> i32;
    fn ewok_desk_gesture_ungrab(conn: *mut c_void, grab_id: u32) -> i32;
    fn ewok_desk_inject_key(
        conn: *mut c_void,
        keycode: u32,
        pressed: u32,
        modifiers: u32,
        ascii: u32,
    ) -> i32;
    fn ewok_desk_ime_commit(
        conn: *mut c_void,
        win_id: i32,
        utf8: *const u8,
        len: u32,
    ) -> i32;
    fn ewok_desk_ime_preedit(
        conn: *mut c_void,
        win_id: i32,
        utf8: *const u8,
        len: u32,
        cursor_begin: i32,
        cursor_end: i32,
    ) -> i32;
    fn ewok_desk_ime_set_active(conn: *mut c_void, active: u32, flags: u32) -> i32;
    fn ewok_desk_text_input_state(
        conn: *mut c_void,
        win_id: i32,
        active: u32,
        purpose: u32,
        cx: i32,
        cy: i32,
        cw: i32,
        ch: i32,
    ) -> i32;
    fn ewok_desk_key_grab(
        conn: *mut c_void,
        keycode: u32,
        modifiers: u32,
        enable: u32,
        grab_id: u32,
    ) -> i32;
    fn ewok_desk_query_gpu(conn: *mut c_void, out: *mut EwokGpuInfo) -> i32;

    fn ewok_sub_ctl_create(out_shm_id: *mut i32) -> *mut c_void;
    fn ewok_sub_ctl_send_cmd(ptr: *mut c_void, cmd: *const c_char) -> i32;
    fn ewok_sub_ctl_read_status(ptr: *mut c_void, out: *mut u8, cap: u32) -> i32;
    fn ewok_sub_ctl_destroy(shm_id: i32, ptr: *mut c_void);

    // Pure-EwokOS Terminal vdevice PTY bridge (`term_bridge.c`).
    fn ewok_term_spawn(
        cols: u16,
        rows: u16,
        shell_path: *const c_char,
        cwd: *const c_char,
    ) -> i32;
    fn ewok_term_write(sid: i32, data: *const u8, len: usize) -> i32;
    fn ewok_term_resize(sid: i32, cols: u16, rows: u16) -> i32;
    fn ewok_term_poll_output(sid: i32, out_buf: *mut u8, cap: usize) -> i32;
    fn ewok_term_poll_exit(sid: i32, out_code: *mut i32) -> i32;
    fn ewok_term_close(sid: i32) -> i32;
    fn ewok_term_shutdown_all();
    fn ewok_term_active_count() -> i32;
    fn ewok_term_has_events() -> i32;
    fn ewok_term_shell_pid(sid: i32) -> i32;
    fn ewok_term_dev_path(out_buf: *mut c_char, cap: usize) -> i32;

    fn ewok_desk_surface_create(
        conn: *mut c_void,
        w: u32,
        h: u32,
        flags: u32,
        out: *mut EwokSurfaceInfo,
    ) -> i32;
    fn ewok_desk_surface_commit(
        conn: *mut c_void,
        surf: *mut c_void,
        rects_xywh: *const i32,
        rect_count: u32,
        out_pixels: *mut *mut u32,
    ) -> i32;
    fn ewok_desk_surface_destroy(conn: *mut c_void, surf: *mut c_void) -> i32;

    fn ewok_desk_win_create(
        conn: *mut c_void,
        surf: *mut c_void,
        kind: u32,
        flags: u32,
        x: i32,
        y: i32,
        title: *const c_char,
        app_id: *const c_char,
        out_conf: *mut EwokWinConf,
    ) -> i32;
    fn ewok_desk_win_destroy(conn: *mut c_void, win_id: i32) -> i32;
    fn ewok_desk_win_show(conn: *mut c_void, win_id: i32, show: u8) -> i32;
    fn ewok_desk_win_set_title(conn: *mut c_void, win_id: i32, title: *const c_char) -> i32;
    fn ewok_desk_win_set_flags(conn: *mut c_void, win_id: i32, flags: u32) -> i32;
    fn ewok_desk_win_set_state(conn: *mut c_void, win_id: i32, state: u32) -> i32;
    fn ewok_desk_win_set_surface(conn: *mut c_void, win_id: i32, surface_id: i32) -> i32;
    fn ewok_desk_win_set_geometry(
        conn: *mut c_void,
        win_id: i32,
        x: i32,
        y: i32,
        w: i32,
        h: i32,
    ) -> i32;
    fn ewok_desk_win_set_strut(conn: *mut c_void, win_id: i32, edge: u32, size: i32) -> i32;
    fn ewok_desk_win_raise(conn: *mut c_void, win_id: i32) -> i32;
    fn ewok_desk_win_activate(conn: *mut c_void, win_id: i32) -> i32;
    fn ewok_desk_win_request_focus(conn: *mut c_void, win_id: i32) -> i32;
    fn ewok_desk_win_request_close(conn: *mut c_void, win_id: i32) -> i32;
    fn ewok_desk_win_set_cursor(conn: *mut c_void, win_id: i32, cursor_id: u32) -> i32;
    fn ewok_desk_win_interactive_move(conn: *mut c_void, win_id: i32) -> i32;
    fn ewok_desk_win_interactive_resize(conn: *mut c_void, win_id: i32, edges: u32) -> i32;
    fn ewok_desk_win_ack_configure(conn: *mut c_void, win_id: i32, epoch: u32) -> i32;
    fn ewok_desk_win_set_size_hints(
        conn: *mut c_void,
        win_id: i32,
        min_w: i32,
        min_h: i32,
        max_w: i32,
        max_h: i32,
        step_w: i32,
        step_h: i32,
    ) -> i32;
    fn ewok_desk_win_set_backdrop(
        conn: *mut c_void,
        win_id: i32,
        style: u32,
        radius: u32,
        tint_argb: u32,
        corner_radius: u32,
    ) -> i32;
    fn ewok_desk_win_set_transform(
        conn: *mut c_void,
        win_id: i32,
        flags: u32,
        tx: i32,
        ty: i32,
        scale_x: i32,
        scale_y: i32,
        opacity: u32,
        duration_ms: u32,
    ) -> i32;
    fn ewok_desk_win_set_regions(
        conn: *mut c_void,
        win_id: i32,
        flags: u32,
        opaque_xywh: *const i32,
        opaque_count: u32,
        input_xywh: *const i32,
        input_count: u32,
    ) -> i32;
    fn ewok_desk_set_display_power(conn: *mut c_void, display_index: u32, state: u32) -> i32;
    fn ewok_desk_capture_blit(
        conn: *mut c_void,
        surf: *mut c_void,
        target_win_id: i32,
        dx: i32,
        dy: i32,
        dw: i32,
        dh: i32,
        radius: i32,
        include_cursor: u8,
    ) -> i32;
    fn ewok_desk_pointer_grab(conn: *mut c_void, win_id: i32, enable: u8) -> i32;
    fn ewok_desk_win_subscribe(conn: *mut c_void, enable: u8, filter: u32) -> i32;
    fn ewok_desk_win_list(
        conn: *mut c_void,
        filter: u32,
        out: *mut EwokWinInfo,
        cap: u32,
        out_total: *mut u32,
    ) -> i32;
    fn ewok_desk_win_get_text(
        conn: *mut c_void,
        win_id: i32,
        field: u32,
        out: *mut u8,
        cap: u32,
    ) -> i32;
    fn ewok_desk_wait_event(
        conn: *mut c_void,
        out: *mut EwokDeskEvent,
        timeout_ms: i32,
    ) -> i32;
    fn ewok_desk_peek_event(conn: *mut c_void, out: *mut EwokDeskEvent) -> i32;

    fn ewok_vfs_list(path: *const c_char, out: *mut EwokVfsEntry, cap: u32) -> i32;
    fn ewok_blit_bg_scaled_rect(
        path: *const c_char,
        dst: *mut u32,
        dw: i32,
        dh: i32,
        dst_stride_bytes: u32,
        fit_mode: i32,
        cx: i32,
        cy: i32,
        cw: i32,
        ch: i32,
    ) -> i32;
    fn ewok_mem_stat(out: *mut u64);
    fn ewok_bg_trim(idle_us: u64);
    fn ewok_bg_clear();
    fn ewok_desk_capture_release();
    fn ewok_spawn_detached(argv: *const *const c_char, argc: i32) -> i32;

    fn ewok_dui_clear(
        pixels: *mut u32,
        w: i32,
        h: i32,
        stride_bytes: u32,
        argb: u32,
    );
    fn ewok_dui_clear_rect(
        pixels: *mut u32,
        w: i32,
        h: i32,
        stride_bytes: u32,
        x: i32,
        y: i32,
        rw: i32,
        rh: i32,
        argb: u32,
    );
    fn ewok_dui_set_clip(x: i32, y: i32, w: i32, h: i32);
    fn ewok_dui_clear_clip();
    fn ewok_dui_set_clip_rrect(x: i32, y: i32, w: i32, h: i32, r: i32);
    fn ewok_dui_clear_clip_rrect();
    fn ewok_dui_fill_rrect(
        pixels: *mut u32,
        w: i32,
        h: i32,
        stride_bytes: u32,
        x: i32,
        y: i32,
        rw: i32,
        rh: i32,
        radius: i32,
        argb: u32,
    );
    fn ewok_dui_gradient(
        pixels: *mut u32,
        w: i32,
        h: i32,
        stride_bytes: u32,
        x: i32,
        y: i32,
        rw: i32,
        rh: i32,
        radius: i32,
        c0: u32,
        c1: u32,
        horizontal: u8,
    );
    fn ewok_dui_stroke_rrect(
        pixels: *mut u32,
        w: i32,
        h: i32,
        stride_bytes: u32,
        x: i32,
        y: i32,
        rw: i32,
        rh: i32,
        radius: i32,
        thickness: i32,
        argb: u32,
    );
    fn ewok_dui_shadow(
        pixels: *mut u32,
        w: i32,
        h: i32,
        stride_bytes: u32,
        x: i32,
        y: i32,
        rw: i32,
        rh: i32,
        radius: i32,
        blur: i32,
        dx: i32,
        dy: i32,
        argb: u32,
    );
    #[allow(clippy::too_many_arguments)]
    fn ewok_dui_draw_text(
        pixels: *mut u32,
        w: i32,
        h: i32,
        stride_bytes: u32,
        x: i32,
        y: i32,
        box_w: i32,
        box_h: i32,
        has_box_w: u8,
        has_box_h: u8,
        argb: u32,
        size: i32,
        bold: u8,
        align: u8,
        vcenter: u8,
        role: i32,
        has_clip: u8,
        cx: i32,
        cy: i32,
        cw: i32,
        ch: i32,
        text: *const c_char,
    );
    #[allow(clippy::too_many_arguments)]
    fn ewok_dui_blit_argb(
        pixels: *mut u32,
        w: i32,
        h: i32,
        stride_bytes: u32,
        src_argb: *const u8,
        sw: i32,
        sh: i32,
        dx: i32,
        dy: i32,
        has_clip: u8,
        cx: i32,
        cy: i32,
        cw: i32,
        ch: i32,
    );
    fn ewok_dev_exists(dev_path: *const c_char) -> i32;
    fn ewok_dev_cmd(dev_path: *const c_char, cmd: *const c_char, out: *mut u8, cap: u32) -> i32;
    fn ewok_net_tcp_probe(
        host: *const c_char,
        port: u16,
        timeout_ms: i32,
        out_rtt_ms: *mut i32,
    ) -> i32;
    #[allow(clippy::too_many_arguments)]
    fn ewok_net_http_request(
        host: *const c_char,
        port: u16,
        method: *const c_char,
        path: *const c_char,
        req_body: *const u8,
        req_body_len: u32,
        timeout_ms: i32,
        out: *mut u8,
        out_cap: u32,
    ) -> i32;
    fn ewok_tcp_connect(host: *const c_char, port: u16, timeout_ms: i32) -> i32;
    fn ewok_tcp_set_nonblock(fd: i32, enable: i32) -> i32;
    fn ewok_tcp_send(fd: i32, data: *const u8, len: u32) -> i32;
    fn ewok_tcp_recv(fd: i32, out: *mut u8, cap: u32) -> i32;
    fn ewok_tcp_close(fd: i32);
}

/// Logs a line to EwokOS serial `klog`.
pub fn klog_line(msg: &str) {
    let mut s = String::with_capacity(msg.len() + 1);
    s.push_str(msg);
    if !s.ends_with('\n') {
        s.push('\n');
    }
    unsafe { ewok_klog_write(s.as_ptr(), s.len()) };
}

/// Drops the full-screen wallpaper copy once no large repaint has used it for `idle_us`.
pub fn trim_wallpaper(idle_us: u64) {
    unsafe { ewok_bg_trim(idle_us) };
}

/// Immediately releases all decoded/scaled wallpaper mappings (e.g. switching to a solid backdrop).
pub fn clear_wallpaper() {
    unsafe { ewok_bg_clear() };
}

/// Process heap shape: `[live blocks, free blocks, live bytes, hole bytes, wallpaper bytes]`.
///
/// Walks every heap block, so call it on demand only.
pub fn mem_stat() -> [u64; 5] {
    let mut out = [0u64; 5];
    unsafe { ewok_mem_stat(out.as_mut_ptr()) };
    out
}

/// Monotonic timestamp in microseconds from `deskd`.
pub fn time_us() -> u64 {
    unsafe { ewok_time_us() }
}

/// Sleeps `ms` milliseconds.
pub fn sleep_ms(ms: u32) {
    unsafe { ewok_sleep_ms(ms) }
}

/// Wakes `/bin/nsh --zygote` immediately via EwokOS `proc_wakeup_by` cross-core IPI.
pub fn zygote_wakeup(pid: i32) {
    if pid > 0 {
        unsafe { ewok_zygote_wakeup(pid) };
    }
}

/// Lists entries of an EwokOS VFS directory via `vfs_get_by_name` + `vfs_kids`.
pub fn vfs_list(path: &str) -> Result<Vec<(String, &'static str, i64, u32)>, &'static str> {
    let cpath = CString::new(path).map_err(|_| "invalid path")?;
    let mut buf = vec![EwokVfsEntry::default(); 256];
    let rc = unsafe { ewok_vfs_list(cpath.as_ptr(), buf.as_mut_ptr(), buf.len() as u32) };
    if rc == -1 {
        return Err("not found");
    }
    if rc == -2 {
        return Err("not a directory");
    }
    if rc < 0 {
        return Err("vfs error");
    }
    let mut out = Vec::with_capacity(rc as usize);
    for e in &buf[..rc as usize] {
        let nul = e.name.iter().position(|&b| b == 0).unwrap_or(e.name.len());
        let name = String::from_utf8_lossy(&e.name[..nul]).into_owned();
        let kind = match e.kind {
            1 => "dir",
            2 => "file",
            3 => "link",
            4 => "pipe",
            5 => "char",
            6 => "block",
            _ => "unknown",
        };
        out.push((name, kind, e.size, e.mode));
    }
    Ok(out)
}

/// Decodes and bilinearly scales a PNG/JPG background image directly into
/// `surf.pixels` inside `clip = [x, y, w, h]`, eliminating full-screen heap copies.
/// (`fit_mode`: 0=cover, 1=contain, 2=fill).
pub fn blit_bg_scaled_rect(
    surf: &EwokSurfaceInfo,
    path: &str,
    fit_mode: i32,
    clip: [i32; 4],
) -> bool {
    if path.is_empty() || surf.pixels.is_null() || surf.width == 0 || surf.height == 0 {
        return false;
    }
    let Ok(cpath) = CString::new(path) else {
        return false;
    };
    let ok = unsafe {
        ewok_blit_bg_scaled_rect(
            cpath.as_ptr(),
            surf.pixels,
            surf.width as i32,
            surf.height as i32,
            surf.stride,
            fit_mode,
            clip[0],
            clip[1],
            clip[2],
            clip[3],
        )
    };
    ok != 0
}

/// Detaches any cached client-side `CAPTURE_FRAME` SHM mapping so the kernel
/// can immediately reclaim physical memory once `deskd` frees it.
pub fn release_capture_shm() {
    unsafe { ewok_desk_capture_release() };
}

/// Spawns a detached native EwokOS binary (`fork` + `proc_detach` + `execv`).
pub fn spawn_detached(program: &str, args: &[String]) -> i32 {
    let mut cstrings = Vec::with_capacity(1 + args.len());
    let Ok(p) = CString::new(program) else {
        return -1;
    };
    cstrings.push(p);
    for a in args {
        if let Ok(ca) = CString::new(a.as_str()) {
            cstrings.push(ca);
        }
    }
    let ptrs: Vec<*const c_char> = cstrings.iter().map(|s| s.as_ptr()).collect();
    unsafe { ewok_spawn_detached(ptrs.as_ptr(), ptrs.len() as i32) }
}

/// Active connection to `/dev/desk` shared by all apps inside the unified runtime.
pub struct DeskConn {
    raw: *mut c_void,
}

impl DeskConn {
    /// Connects to `/dev/desk` (or `path`) with explicit `conn_flag::*` flags.
    pub fn connect_ex(path: &str, flags: u32) -> Option<Self> {
        let cpath = CString::new(path).ok()?;
        for _ in 0..40 {
            let raw = unsafe { ewok_desk_connect_ex(cpath.as_ptr(), flags) };
            if !raw.is_null() {
                return Some(Self { raw });
            }
            sleep_ms(100);
        }
        None
    }

    /// Connects to `/dev/desk` (or `path`) with full Shell + Capture + InputInject + Touch flags.
    pub fn connect(path: &str) -> Option<Self> {
        let cpath = CString::new(path).ok()?;
        for _ in 0..40 {
            let raw = unsafe { ewok_desk_connect(cpath.as_ptr()) };
            if !raw.is_null() {
                return Some(Self { raw });
            }
            sleep_ms(100);
        }
        None
    }

    /// Queries display `index` (0 = primary).
    pub fn display(&self, index: u32) -> Option<EwokDisplayInfo> {
        let mut info = EwokDisplayInfo::default();
        let rc = unsafe { ewok_desk_get_display(self.raw, index, &mut info) };
        if rc == 0 { Some(info) } else { None }
    }

    /// Switches display `index` resolution at runtime via `DESK_REQ_SET_DISPLAY_MODE`.
    pub fn set_display_mode(&self, index: u32, width: u32, height: u32) -> i32 {
        unsafe { ewok_desk_set_display_mode(self.raw, index, width, height) }
    }

    /// Updates display rotation and/or scale via `DESK_REQ_SET_DISPLAY_CONFIG`.
    pub fn set_display_config(&self, index: u32, change_mask: u32, rotation: u32, scale: u32) -> i32 {
        unsafe { ewok_desk_set_display_config(self.raw, index, change_mask, rotation, scale) }
    }

    /// Updates system theme / color scheme / accent via Desk Protocol v1.3 `SET_THEME`.
    pub fn set_theme(&self, flags: u32, color_scheme: u32, accent_argb: u32, name: Option<&str>) -> i32 {
        let cname = name.and_then(|s| CString::new(s).ok());
        let ptr = cname.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        unsafe { ewok_desk_set_theme(self.raw, flags, color_scheme, accent_argb, ptr) }
    }

    /// Queries current active theme metadata via Desk Protocol v1.3 `GET_THEME`.
    pub fn get_theme(&self) -> Option<(u32, u32, u32, String)> {
        let mut generation = 0u32;
        let mut scheme = 0u32;
        let mut accent = 0u32;
        let mut buf = [0u8; 64];
        let n = unsafe {
            ewok_desk_get_theme(
                self.raw,
                &mut generation,
                &mut scheme,
                &mut accent,
                buf.as_mut_ptr(),
                buf.len() as u32,
            )
        };
        if n < 0 {
            return None;
        }
        let name = std::str::from_utf8(&buf[..n as usize]).unwrap_or("").to_string();
        Some((generation, scheme, accent, name))
    }

    /// Publishes dynamic safe-area and keyboard insets via `DESK_REQ_SET_INSETS`.
    #[allow(clippy::too_many_arguments)]
    pub fn set_insets(
        &self,
        index: u32,
        flags: u32,
        top: i32,
        bottom: i32,
        left: i32,
        right: i32,
        kb_h: i32,
        kb_anim_ms: u32,
    ) -> i32 {
        unsafe {
            ewok_desk_set_insets(self.raw, index, flags, top, bottom, left, right, kb_h, kb_anim_ms)
        }
    }

    /// Configures Shell WM policy (`DESKTOP` / `MOBILE` / `KIOSK`) via `SET_WM_POLICY`.
    #[allow(clippy::too_many_arguments)]
    pub fn set_wm_policy(
        &self,
        mode: u32,
        flags: u32,
        min_x: i32,
        min_y: i32,
        min_w: i32,
        min_h: i32,
    ) -> i32 {
        unsafe { ewok_desk_set_wm_policy(self.raw, mode, flags, min_x, min_y, min_w, min_h) }
    }

    /// Sets per-window Genie minimize/restore target rect (Shell only).
    pub fn win_set_min_target(&self, win_id: i32, x: i32, y: i32, w: i32, h: i32) -> i32 {
        unsafe { ewok_desk_win_set_min_target(self.raw, win_id, x, y, w, h) }
    }

    /// Grabs a system-wide touch gesture (Shell only). Returns `Some(grab_id)` on success.
    pub fn gesture_grab(&self, kind: u32, fingers: u32) -> Option<u32> {
        let mut gid = 0u32;
        let rc = unsafe { ewok_desk_gesture_grab(self.raw, kind, fingers, &mut gid) };
        if rc == 0 { Some(gid) } else { None }
    }

    /// Releases a previously grabbed gesture id.
    pub fn gesture_ungrab(&self, grab_id: u32) -> i32 {
        unsafe { ewok_desk_gesture_ungrab(self.raw, grab_id) }
    }

    /// Injects a synthetic HID key press/release (plus optional ASCII text) into the focused window.
    pub fn inject_key(&self, keycode: u32, pressed: bool, modifiers: u32, ascii: u32) -> i32 {
        unsafe {
            ewok_desk_inject_key(
                self.raw,
                keycode,
                if pressed { 1 } else { 0 },
                modifiers,
                ascii,
            )
        }
    }

    /// Commits UTF-8 text into `win_id` (or the focused window when `win_id <= 0`) via `DESK_REQ_IME_COMMIT`.
    pub fn ime_commit(&self, win_id: i32, text: &str) -> i32 {
        let bytes = text.as_bytes();
        if bytes.is_empty() {
            return 0;
        }
        // `desk_req_ime_commit_t.text` holds up to 64 UTF-8 bytes per call; chunk cleanly at char boundaries.
        let mut offset = 0usize;
        let mut last_rc = 0i32;
        while offset < bytes.len() {
            let mut end = (offset + 64).min(bytes.len());
            while end > offset && !text.is_char_boundary(end) {
                end -= 1;
            }
            if end == offset {
                break;
            }
            let chunk = &bytes[offset..end];
            last_rc = unsafe {
                ewok_desk_ime_commit(self.raw, win_id, chunk.as_ptr(), chunk.len() as u32)
            };
            if last_rc != 0 {
                return last_rc;
            }
            offset = end;
        }
        last_rc
    }

    /// Sends uncommitted IME preedit text to `win_id` (or focused window when `win_id <= 0`).
    pub fn ime_preedit(
        &self,
        win_id: i32,
        text: &str,
        cursor_begin: usize,
        cursor_end: usize,
    ) -> i32 {
        let mut end = text.len().min(64);
        while end > 0 && !text.is_char_boundary(end) {
            end -= 1;
        }
        let slice = &text.as_bytes()[..end];
        let cb = cursor_begin.min(end) as i32;
        let ce = cursor_end.min(end) as i32;
        unsafe {
            ewok_desk_ime_preedit(self.raw, win_id, slice.as_ptr(), slice.len() as u32, cb, ce)
        }
    }

    /// Enables or disables physical keyboard interception into `DESK_EVT_IME_KEY`.
    pub fn ime_set_active(&self, active: bool, flags: u32) -> i32 {
        unsafe { ewok_desk_ime_set_active(self.raw, if active { 1 } else { 0 }, flags) }
    }

    /// Reports the focused text field's active state, purpose, and window-local caret rect.
    pub fn text_input_state(
        &self,
        win_id: i32,
        active: bool,
        purpose: u32,
        cx: i32,
        cy: i32,
        cw: i32,
        ch: i32,
    ) -> i32 {
        unsafe {
            ewok_desk_text_input_state(
                self.raw,
                win_id,
                if active { 1 } else { 0 },
                purpose,
                cx,
                cy,
                cw,
                ch,
            )
        }
    }

    /// Registers or unregisters a global hotkey grab on `deskd`.
    pub fn key_grab(&self, keycode: u32, modifiers: u32, enable: bool, grab_id: u32) -> i32 {
        unsafe {
            ewok_desk_key_grab(
                self.raw,
                keycode,
                modifiers,
                if enable { 1 } else { 0 },
                grab_id,
            )
        }
    }

    /// Queries Desk Protocol v1.1 GPU / G2D / Subsurface capabilities.
    pub fn query_gpu(&self) -> Option<EwokGpuInfo> {
        let mut info = EwokGpuInfo::default();
        let rc = unsafe { ewok_desk_query_gpu(self.raw, &mut info) };
        if rc == 0 { Some(info) } else { None }
    }

    /// Allocates a shared-memory pixel surface of `w × h`.
    pub fn create_surface(&self, w: u32, h: u32, flags: u32) -> Option<EwokSurfaceInfo> {
        let mut info = EwokSurfaceInfo {
            handle: std::ptr::null_mut(),
            id: -1,
            width: 0,
            height: 0,
            stride: 0,
            double_buffered: 0,
            pixels: std::ptr::null_mut(),
        };
        let rc = unsafe { ewok_desk_surface_create(self.raw, w.max(1), h.max(1), flags, &mut info) };
        if rc == 0 { Some(info) } else { None }
    }

    /// Commits a surface with full-surface or partial damage, updating `surf.pixels`
    /// to the newly active back buffer when double-buffered.
    pub fn commit_surface(&self, surf: &mut EwokSurfaceInfo, rects: &[[i32; 4]]) -> i32 {
        let ptr = if rects.is_empty() {
            std::ptr::null()
        } else {
            rects.as_ptr().cast::<i32>()
        };
        let mut next_pixels = surf.pixels;
        let rc = unsafe {
            ewok_desk_surface_commit(
                self.raw,
                surf.handle,
                ptr,
                rects.len() as u32,
                &mut next_pixels,
            )
        };
        if rc == 0 && !next_pixels.is_null() {
            surf.pixels = next_pixels;
        }
        rc
    }

    /// Destroys a previously created surface.
    pub fn destroy_surface(&self, surf: &EwokSurfaceInfo) -> i32 {
        unsafe { ewok_desk_surface_destroy(self.raw, surf.handle) }
    }

    /// Creates a `deskd` window bound to `surf`.
    #[allow(clippy::too_many_arguments)]
    pub fn create_window(
        &self,
        surf: &EwokSurfaceInfo,
        kind: u32,
        flags: u32,
        x: i32,
        y: i32,
        title: &str,
        app_id: &str,
    ) -> Option<EwokWinConf> {
        let ct = CString::new(title).unwrap_or_else(|_| CString::new("").unwrap());
        let ca = CString::new(app_id).unwrap_or_else(|_| CString::new("nsh").unwrap());
        let mut conf = EwokWinConf::default();
        let rc = unsafe {
            ewok_desk_win_create(
                self.raw,
                surf.handle,
                kind,
                flags,
                x,
                y,
                ct.as_ptr(),
                ca.as_ptr(),
                &mut conf,
            )
        };
        if rc == 0 { Some(conf) } else { None }
    }

    /// Destroys a window.
    pub fn destroy_window(&self, win_id: i32) -> i32 {
        unsafe { ewok_desk_win_destroy(self.raw, win_id) }
    }

    /// Shows or hides a window.
    pub fn show_window(&self, win_id: i32, show: bool) -> i32 {
        unsafe { ewok_desk_win_show(self.raw, win_id, u8::from(show)) }
    }

    /// Maps a freshly created window from the Dock using the Genie restore
    /// animation (used when resuming a deeply hibernated app).
    pub fn show_window_genie(&self, win_id: i32) -> i32 {
        unsafe { ewok_desk_win_show(self.raw, win_id, 2) }
    }

    /// Updates a window's title.
    pub fn set_title(&self, win_id: i32, title: &str) -> i32 {
        let ct = CString::new(title).unwrap_or_else(|_| CString::new("").unwrap());
        unsafe { ewok_desk_win_set_title(self.raw, win_id, ct.as_ptr()) }
    }

    /// Updates a window's flags.
    pub fn set_flags(&self, win_id: i32, flags: u32) -> i32 {
        unsafe { ewok_desk_win_set_flags(self.raw, win_id, flags) }
    }

    /// Updates a window's state (`win_state::*`).
    pub fn set_state(&self, win_id: i32, state: u32) -> i32 {
        unsafe { ewok_desk_win_set_state(self.raw, win_id, state) }
    }

    /// Rebinds a window to a newly sized surface id.
    pub fn set_surface(&self, win_id: i32, surface_id: i32) -> i32 {
        unsafe { ewok_desk_win_set_surface(self.raw, win_id, surface_id) }
    }

    /// Sets window geometry (`x, y, w, h`).
    pub fn set_geometry(&self, win_id: i32, x: i32, y: i32, w: i32, h: i32) -> i32 {
        unsafe { ewok_desk_win_set_geometry(self.raw, win_id, x, y, w, h) }
    }

    /// Sets a panel strut reservation on a display edge.
    pub fn set_strut(&self, win_id: i32, edge: u32, size: i32) -> i32 {
        unsafe { ewok_desk_win_set_strut(self.raw, win_id, edge, size) }
    }

    /// Raises a window in its compositing layer.
    pub fn raise_window(&self, win_id: i32) -> i32 {
        unsafe { ewok_desk_win_raise(self.raw, win_id) }
    }

    /// Activates (unminimizes, maps, raises, focuses) a window.
    pub fn activate_window(&self, win_id: i32) -> i32 {
        unsafe { ewok_desk_win_activate(self.raw, win_id) }
    }

    /// Requests keyboard focus for a window.
    pub fn request_focus(&self, win_id: i32) -> i32 {
        unsafe { ewok_desk_win_request_focus(self.raw, win_id) }
    }

    /// Requests a window's owner to close it.
    pub fn request_close(&self, win_id: i32) -> i32 {
        unsafe { ewok_desk_win_request_close(self.raw, win_id) }
    }

    /// Sets cursor id for a window.
    pub fn set_cursor(&self, win_id: i32, cursor_id: u32) -> i32 {
        unsafe { ewok_desk_win_set_cursor(self.raw, win_id, cursor_id) }
    }

    /// Begins an interactive compositor window move.
    pub fn interactive_move(&self, win_id: i32) -> i32 {
        unsafe { ewok_desk_win_interactive_move(self.raw, win_id) }
    }

    /// Begins an interactive compositor window resize.
    pub fn interactive_resize(&self, win_id: i32, edges: u32) -> i32 {
        unsafe { ewok_desk_win_interactive_resize(self.raw, win_id, edges) }
    }

    /// Acknowledges a `DESK_EVT_WIN_CONFIGURE` epoch (v1.2 atomic configure).
    pub fn ack_configure(&self, win_id: i32, epoch: u32) -> i32 {
        unsafe { ewok_desk_win_ack_configure(self.raw, win_id, epoch) }
    }

    /// Declares min/max/step resize constraints for a window (v1.2).
    #[allow(clippy::too_many_arguments)]
    pub fn set_size_hints(
        &self,
        win_id: i32,
        min_w: i32,
        min_h: i32,
        max_w: i32,
        max_h: i32,
        step_w: i32,
        step_h: i32,
    ) -> i32 {
        unsafe {
            ewok_desk_win_set_size_hints(
                self.raw, win_id, min_w, min_h, max_w, max_h, step_w, step_h,
            )
        }
    }

    /// Configures compositor-side backdrop blur / acrylic material behind a window (v1.2).
    pub fn set_backdrop(
        &self,
        win_id: i32,
        style: u32,
        radius: u32,
        tint_argb: u32,
        corner_radius: u32,
    ) -> i32 {
        unsafe {
            ewok_desk_win_set_backdrop(self.raw, win_id, style, radius, tint_argb, corner_radius)
        }
    }

    /// Schedules a compositor visual transform (translate/scale/opacity + easing, v1.2).
    #[allow(clippy::too_many_arguments)]
    pub fn set_transform(
        &self,
        win_id: i32,
        flags: u32,
        tx: i32,
        ty: i32,
        scale_x: i32,
        scale_y: i32,
        opacity: u32,
        duration_ms: u32,
    ) -> i32 {
        unsafe {
            ewok_desk_win_set_transform(
                self.raw,
                win_id,
                flags,
                tx,
                ty,
                scale_x,
                scale_y,
                opacity,
                duration_ms,
            )
        }
    }

    /// Updates window-local opaque culling rects and/or click-through input rects (v1.2).
    pub fn set_regions(
        &self,
        win_id: i32,
        flags: u32,
        opaque: &[[i32; 4]],
        input: &[[i32; 4]],
    ) -> i32 {
        let op_ptr = if opaque.is_empty() {
            std::ptr::null()
        } else {
            opaque.as_ptr().cast::<i32>()
        };
        let in_ptr = if input.is_empty() {
            std::ptr::null()
        } else {
            input.as_ptr().cast::<i32>()
        };
        unsafe {
            ewok_desk_win_set_regions(
                self.raw,
                win_id,
                flags,
                op_ptr,
                opaque.len() as u32,
                in_ptr,
                input.len() as u32,
            )
        }
    }

    /// Switches display power state (`0=ON`, `1=DIM`, `2=OFF`, v1.2).
    pub fn set_display_power(&self, display_index: u32, state: u32) -> i32 {
        unsafe { ewok_desk_set_display_power(self.raw, display_index, state) }
    }

    /// Captures the full display (`target_win_id <= 0`) or a single window directly into `surf`.
    #[allow(clippy::too_many_arguments)]
    pub fn capture_blit(
        &self,
        surf: &EwokSurfaceInfo,
        target_win_id: i32,
        dx: i32,
        dy: i32,
        dw: i32,
        dh: i32,
        radius: i32,
        include_cursor: bool,
    ) -> i32 {
        unsafe {
            ewok_desk_capture_blit(
                self.raw,
                surf.handle,
                target_win_id,
                dx,
                dy,
                dw,
                dh,
                radius,
                u8::from(include_cursor),
            )
        }
    }

    /// Acquires or releases pointer grab for a popup window.
    pub fn pointer_grab(&self, win_id: i32, enable: bool) -> i32 {
        unsafe { ewok_desk_pointer_grab(self.raw, win_id, u8::from(enable)) }
    }

    /// Subscribes or unsubscribes to `DESK_EVT_WIN_INFO` window-list changes.
    pub fn win_subscribe(&self, enable: bool, filter: u32) -> i32 {
        unsafe { ewok_desk_win_subscribe(self.raw, u8::from(enable), filter) }
    }

    /// Queries the current list of windows matching `filter` (`0` = taskbar, `1` = all).
    pub fn win_list(&self, filter: u32) -> Vec<EwokWinInfo> {
        let mut buf = vec![EwokWinInfo::default(); 64];
        let mut total = 0u32;
        let rc = unsafe {
            ewok_desk_win_list(self.raw, filter, buf.as_mut_ptr(), buf.len() as u32, &mut total)
        };
        if rc <= 0 {
            return Vec::new();
        }
        buf.truncate(rc as usize);
        buf
    }

    /// Reads a window's UTF-8 title (`field = 0`) or app_id (`field = 1`).
    pub fn win_get_text(&self, win_id: i32, field: u32) -> String {
        let mut buf = [0u8; 256];
        let n = unsafe { ewok_desk_win_get_text(self.raw, win_id, field, buf.as_mut_ptr(), buf.len() as u32) };
        if n <= 0 {
            return String::new();
        }
        String::from_utf8_lossy(&buf[..n as usize]).into_owned()
    }

    /// Waits up to `timeout_ms` for a `deskd` event (`1` = got event, `0` = timeout, `< 0` = error).
    pub fn wait_event(&self, timeout_ms: i32) -> Option<EwokDeskEvent> {
        let mut ev = EwokDeskEvent::default();
        let rc = unsafe { ewok_desk_wait_event(self.raw, &mut ev, timeout_ms) };
        if rc == 1 { Some(ev) } else { None }
    }

    /// Pops a queued `deskd` event without blocking.
    pub fn peek_event(&self) -> Option<EwokDeskEvent> {
        let mut ev = EwokDeskEvent::default();
        let rc = unsafe { ewok_desk_peek_event(self.raw, &mut ev) };
        if rc == 1 { Some(ev) } else { None }
    }
}

impl Drop for DeskConn {
    fn drop(&mut self) {
        if !self.raw.is_null() {
            unsafe { ewok_desk_disconnect(self.raw) };
            self.raw = std::ptr::null_mut();
        }
    }
}

/// Low-level `libdui` drawing wrappers operating directly on an `EwokSurfaceInfo`.
pub mod dui {
    use super::*;

    /// Clears the surface to `argb`.
    pub fn clear(surf: &EwokSurfaceInfo, argb: u32) {
        unsafe {
            ewok_dui_clear(surf.pixels, surf.width as i32, surf.height as i32, surf.stride, argb);
        }
    }

    /// Overwrites `[x, y, w, h]` directly with `argb` (no alpha blending).
    pub fn clear_rect(surf: &EwokSurfaceInfo, x: i32, y: i32, w: i32, h: i32, argb: u32) {
        unsafe {
            ewok_dui_clear_rect(
                surf.pixels,
                surf.width as i32,
                surf.height as i32,
                surf.stride,
                x,
                y,
                w,
                h,
                argb,
            );
        }
    }

    /// Sets the active `libdui` clip rectangle.
    pub fn set_clip(x: i32, y: i32, w: i32, h: i32) {
        unsafe { ewok_dui_set_clip(x, y, w, h) };
    }

    /// Clears the active `libdui` clip rectangle (and any rounded-rect clip).
    pub fn clear_clip() {
        unsafe { ewok_dui_clear_clip() };
    }

    /// Sets an active anti-aliased rounded-rectangle clip mask.
    pub fn set_clip_rrect(x: i32, y: i32, w: i32, h: i32, r: i32) {
        unsafe { ewok_dui_set_clip_rrect(x, y, w, h, r) };
    }

    /// Clears the active rounded-rectangle clip mask.
    pub fn clear_clip_rrect() {
        unsafe { ewok_dui_clear_clip_rrect() };
    }

    /// Fills a rounded rectangle.
    pub fn fill_rrect(
        surf: &EwokSurfaceInfo,
        x: i32,
        y: i32,
        w: i32,
        h: i32,
        radius: i32,
        argb: u32,
    ) {
        unsafe {
            ewok_dui_fill_rrect(
                surf.pixels,
                surf.width as i32,
                surf.height as i32,
                surf.stride,
                x,
                y,
                w,
                h,
                radius,
                argb,
            );
        }
    }

    /// Fills a two-stop linear gradient rounded rectangle.
    #[allow(clippy::too_many_arguments)]
    pub fn gradient(
        surf: &EwokSurfaceInfo,
        x: i32,
        y: i32,
        w: i32,
        h: i32,
        radius: i32,
        c0: u32,
        c1: u32,
        horizontal: bool,
    ) {
        unsafe {
            ewok_dui_gradient(
                surf.pixels,
                surf.width as i32,
                surf.height as i32,
                surf.stride,
                x,
                y,
                w,
                h,
                radius,
                c0,
                c1,
                u8::from(horizontal),
            );
        }
    }

    /// Strokes a rounded rectangle outline.
    #[allow(clippy::too_many_arguments)]
    pub fn stroke_rrect(
        surf: &EwokSurfaceInfo,
        x: i32,
        y: i32,
        w: i32,
        h: i32,
        radius: i32,
        thickness: i32,
        argb: u32,
    ) {
        unsafe {
            ewok_dui_stroke_rrect(
                surf.pixels,
                surf.width as i32,
                surf.height as i32,
                surf.stride,
                x,
                y,
                w,
                h,
                radius,
                thickness,
                argb,
            );
        }
    }

    /// Draws a blurred drop shadow.
    #[allow(clippy::too_many_arguments)]
    pub fn shadow(
        surf: &EwokSurfaceInfo,
        x: i32,
        y: i32,
        w: i32,
        h: i32,
        radius: i32,
        blur: i32,
        dx: i32,
        dy: i32,
        argb: u32,
    ) {
        unsafe {
            ewok_dui_shadow(
                surf.pixels,
                surf.width as i32,
                surf.height as i32,
                surf.stride,
                x,
                y,
                w,
                h,
                radius,
                blur,
                dx,
                dy,
                argb,
            );
        }
    }

    /// Draws styled text (optionally boxed, aligned, vertically centered, clipped).
    #[allow(clippy::too_many_arguments)]
    pub fn draw_text(
        surf: &EwokSurfaceInfo,
        x: i32,
        y: i32,
        box_w: Option<i32>,
        box_h: Option<i32>,
        argb: u32,
        size: i32,
        bold: bool,
        align: u8,
        vcenter: bool,
        role: i32,
        clip: Option<[i32; 4]>,
        text: &str,
    ) {
        let Ok(ctext) = CString::new(text) else {
            return;
        };
        let (has_clip, cx, cy, cw, ch) = match clip {
            Some([x, y, w, h]) => (1u8, x, y, w, h),
            None => (0u8, 0, 0, 0, 0),
        };
        unsafe {
            ewok_dui_draw_text(
                surf.pixels,
                surf.width as i32,
                surf.height as i32,
                surf.stride,
                x,
                y,
                box_w.unwrap_or(0),
                box_h.unwrap_or(0),
                u8::from(box_w.is_some()),
                u8::from(box_h.is_some()),
                argb,
                size,
                u8::from(bold),
                align,
                u8::from(vcenter),
                role,
                has_clip,
                cx,
                cy,
                cw,
                ch,
                ctext.as_ptr(),
            );
        }
    }

    /// Blits straight-alpha ARGB8888 bytes (`[A, R, G, B, ...]`) onto `surf`.
    pub fn blit_argb(
        surf: &EwokSurfaceInfo,
        src: &[u8],
        sw: u32,
        sh: u32,
        dx: i32,
        dy: i32,
        clip: Option<[i32; 4]>,
    ) {
        if src.len() < (sw as usize) * (sh as usize) * 4 {
            return;
        }
        let (has_clip, cx, cy, cw, ch) = match clip {
            Some([x, y, w, h]) => (1u8, x, y, w, h),
            None => (0u8, 0, 0, 0, 0),
        };
        unsafe {
            ewok_dui_blit_argb(
                surf.pixels,
                surf.width as i32,
                surf.height as i32,
                surf.stride,
                src.as_ptr(),
                sw as i32,
                sh as i32,
                dx,
                dy,
                has_clip,
                cx,
                cy,
                cw,
                ch,
            );
        }
    }
}

/// Lock-free 4 KB shared-memory control & status channel between `/bin/nsh`
/// and a native Subsurface engine (`desk-audio`, `desk-video`, `desk-3d`).
pub struct SubCtlShm {
    /// EwokOS shared-memory segment identifier passed to the child engine.
    pub shm_id: i32,
    ptr: *mut c_void,
}

unsafe impl Send for SubCtlShm {}
unsafe impl Sync for SubCtlShm {}

impl SubCtlShm {
    /// Allocates and maps a fresh 4 KB shared-memory control channel.
    pub fn create() -> Option<Self> {
        let mut id: i32 = -1;
        let ptr = unsafe { ewok_sub_ctl_create(&mut id) };
        if ptr.is_null() || id <= 0 {
            return None;
        }
        Some(Self { shm_id: id, ptr })
    }

    /// Writes a single NUL-terminated control command into the shared ring.
    pub fn send_cmd(&self, cmd: &str) -> Result<(), String> {
        let c = CString::new(cmd).map_err(|_| "cmd contains NUL".to_string())?;
        let rc = unsafe { ewok_sub_ctl_send_cmd(self.ptr, c.as_ptr()) };
        if rc == 0 {
            Ok(())
        } else {
            Err("shm send_cmd failed".to_string())
        }
    }

    /// Reads the latest JSON status snapshot published by the child engine.
    pub fn read_status(&self) -> Option<String> {
        let mut buf = [0u8; 3072];
        let n = unsafe { ewok_sub_ctl_read_status(self.ptr, buf.as_mut_ptr(), buf.len() as u32) };
        if n <= 0 {
            return None;
        }
        std::str::from_utf8(&buf[..n as usize]).ok().map(str::to_string)
    }
}

impl Drop for SubCtlShm {
    fn drop(&mut self) {
        unsafe { ewok_sub_ctl_destroy(self.shm_id, self.ptr) };
        self.ptr = std::ptr::null_mut();
    }
}

// ---- Native EwokOS Terminal (`term_bridge.c`) safe wrappers ----------------

/// Spawns a new `/bin/shell` (or `shell_path`) attached to `/dev/term<pid>`.
/// Returns the positive session id (`sid`) on success.
pub fn term_spawn(
    cols: u16,
    rows: u16,
    shell_path: Option<&str>,
    cwd: Option<&str>,
) -> Result<i32, i32> {
    let c_shell = shell_path.and_then(|s| CString::new(s).ok());
    let c_cwd = cwd.and_then(|s| CString::new(s).ok());
    let rc = unsafe {
        ewok_term_spawn(
            cols,
            rows,
            c_shell.as_ref().map_or(std::ptr::null(), |s| s.as_ptr()),
            c_cwd.as_ref().map_or(std::ptr::null(), |s| s.as_ptr()),
        )
    };
    if rc > 0 { Ok(rc) } else { Err(rc) }
}

/// Writes UTF-8 / raw input bytes from `<Terminal>` to terminal session `sid`.
pub fn term_write(sid: i32, data: &[u8]) -> i32 {
    if data.is_empty() {
        return 0;
    }
    unsafe { ewok_term_write(sid, data.as_ptr(), data.len()) }
}

/// Updates the `TIOCGWINSZ` grid dimensions of terminal session `sid`.
pub fn term_resize(sid: i32, cols: u16, rows: u16) -> i32 {
    unsafe { ewok_term_resize(sid, cols, rows) }
}

/// Drains up to `buf.len()` pending output bytes from terminal session `sid`.
pub fn term_poll_output(sid: i32, buf: &mut [u8]) -> usize {
    if buf.is_empty() {
        return 0;
    }
    let n = unsafe { ewok_term_poll_output(sid, buf.as_mut_ptr(), buf.len()) };
    if n > 0 { n as usize } else { 0 }
}

/// Returns `Some(exit_code)` once when session `sid`'s shell process has exited.
pub fn term_poll_exit(sid: i32) -> Option<i32> {
    let mut code: i32 = 0;
    let exited = unsafe { ewok_term_poll_exit(sid, &mut code) };
    if exited != 0 { Some(code) } else { None }
}

/// Closes terminal session `sid` and terminates its shell process.
pub fn term_close(sid: i32) -> i32 {
    unsafe { ewok_term_close(sid) }
}

/// Closes all terminal sessions and stops this process's `/dev/term<pid>` vdevice.
pub fn term_shutdown_all() {
    unsafe { ewok_term_shutdown_all() };
}

/// Lock-free count of currently live terminal sessions in this process.
pub fn term_active_count() -> i32 {
    unsafe { ewok_term_active_count() }
}

/// Lock-free check for pending terminal output or exit events.
pub fn term_has_events() -> bool {
    unsafe { ewok_term_has_events() != 0 }
}

/// Returns the spawned shell's PID for terminal session `sid`.
pub fn term_shell_pid(sid: i32) -> i32 {
    unsafe { ewok_term_shell_pid(sid) }
}

/// Returns this process's mounted `/dev/term<pid>` device path, if started.
pub fn term_dev_path() -> String {
    let mut buf = [0u8; 64];
    let n = unsafe { ewok_term_dev_path(buf.as_mut_ptr() as *mut c_char, buf.len()) };
    if n <= 0 {
        return String::new();
    }
    String::from_utf8_lossy(&buf[..n as usize]).into_owned()
}

// ---- Real EwokOS Devices (/dev/net0, /dev/wl0, /dev/bt0) & Sockets ---------

/// Returns `true` if `dev_path` is currently mounted in EwokOS VFS.
pub fn dev_exists(dev_path: &str) -> bool {
    let Ok(cpath) = CString::new(dev_path) else {
        return false;
    };
    unsafe { ewok_dev_exists(cpath.as_ptr()) != 0 }
}

/// Sends a `dev_cmd` control verb to a mounted EwokOS vdevice (e.g. `/dev/net0`,
/// `/dev/wl0`, `/dev/bt0`) and returns its UTF-8 reply text.
pub fn dev_cmd(dev_path: &str, cmd: &str) -> Result<String, i32> {
    let cpath = CString::new(dev_path).map_err(|_| -1)?;
    let ccmd = CString::new(cmd).map_err(|_| -1)?;
    let mut buf = vec![0u8; 16_384];
    let n = unsafe {
        ewok_dev_cmd(
            cpath.as_ptr(),
            ccmd.as_ptr(),
            buf.as_mut_ptr(),
            buf.len() as u32,
        )
    };
    if n < 0 {
        return Err(n);
    }
    buf.truncate(n as usize);
    Ok(String::from_utf8_lossy(&buf).into_owned())
}

/// Performs a real TCP connect probe via EwokOS `libsocket` (`/dev/net0`),
/// returning the measured round-trip handshake time in milliseconds.
pub fn net_tcp_probe(host: &str, port: u16, timeout_ms: i32) -> Result<i32, i32> {
    let chost = CString::new(host).map_err(|_| -1)?;
    let mut rtt_ms: i32 = -1;
    let rc = unsafe { ewok_net_tcp_probe(chost.as_ptr(), port, timeout_ms, &mut rtt_ms) };
    if rc == 0 { Ok(rtt_ms) } else { Err(rc) }
}

/// Performs a real HTTP/1.0 request over EwokOS `libsocket` (`/dev/net0`),
/// returning the raw response buffer (up to 512 KiB).
pub fn net_http_request(
    host: &str,
    port: u16,
    method: &str,
    path: &str,
    body: Option<&[u8]>,
    timeout_ms: i32,
) -> Result<String, i32> {
    let chost = CString::new(host).map_err(|_| -1)?;
    let cmethod = CString::new(method).map_err(|_| -1)?;
    let cpath = CString::new(path).map_err(|_| -1)?;
    let (body_ptr, body_len) = match body {
        Some(b) if !b.is_empty() => (b.as_ptr(), b.len() as u32),
        _ => (std::ptr::null(), 0),
    };
    let mut buf = vec![0u8; 524_288];
    let n = unsafe {
        ewok_net_http_request(
            chost.as_ptr(),
            port,
            cmethod.as_ptr(),
            cpath.as_ptr(),
            body_ptr,
            body_len,
            timeout_ms,
            buf.as_mut_ptr(),
            buf.len() as u32,
        )
    };
    if n < 0 {
        return Err(n);
    }
    buf.truncate(n as usize);
    Ok(String::from_utf8_lossy(&buf).into_owned())
}

/// Connects a raw TCP socket via EwokOS `libsocket` (`/dev/net0`).
pub fn tcp_connect(host: &str, port: u16, timeout_ms: i32) -> Result<i32, i32> {
    let chost = CString::new(host).map_err(|_| -1)?;
    let fd = unsafe { ewok_tcp_connect(chost.as_ptr(), port, timeout_ms) };
    if fd >= 0 { Ok(fd) } else { Err(fd) }
}

/// Toggles `O_NONBLOCK` on an open TCP socket fd.
pub fn tcp_set_nonblock(fd: i32, enable: bool) -> i32 {
    unsafe { ewok_tcp_set_nonblock(fd, if enable { 1 } else { 0 }) }
}

/// Sends all bytes on a TCP socket fd.
pub fn tcp_send(fd: i32, data: &[u8]) -> Result<usize, i32> {
    if data.is_empty() {
        return Ok(0);
    }
    let rc = unsafe { ewok_tcp_send(fd, data.as_ptr(), data.len() as u32) };
    if rc >= 0 { Ok(rc as usize) } else { Err(rc) }
}

/// Outcome of a single TCP `recv` call.
pub enum TcpRecv {
    /// Received `usize` bytes into the caller's buffer.
    Data(usize),
    /// Non-blocking socket had no data ready (`EAGAIN` / `EWOULDBLOCK`).
    WouldBlock,
    /// Remote peer closed the connection gracefully.
    Eof,
    /// Socket read error code.
    Err(i32),
}

/// Performs one `recv` call on a TCP socket fd.
pub fn tcp_recv(fd: i32, out: &mut [u8]) -> TcpRecv {
    if out.is_empty() {
        return TcpRecv::Data(0);
    }
    let rc = unsafe { ewok_tcp_recv(fd, out.as_mut_ptr(), out.len() as u32) };
    if rc > 0 {
        TcpRecv::Data(rc as usize)
    } else if rc == 0 {
        TcpRecv::Eof
    } else if rc == -2 {
        TcpRecv::WouldBlock
    } else {
        TcpRecv::Err(rc)
    }
}

/// Closes a TCP socket fd.
pub fn tcp_close(fd: i32) {
    unsafe { ewok_tcp_close(fd) };
}
