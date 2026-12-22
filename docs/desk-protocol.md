# Desk Protocol v1.3 Specification

`libs/protocol/include/desk/*.h` is the single normative source of truth for Desk Protocol v1.3 (`DESK_VERSION = 0x00010003`). This specification matches the wire headers, `libs/protocol/src/desk_protocol.c`, `libs/libdesk`, and `native/deskd` verbatim.

## 1. Scope & Boundaries

Desk Protocol is the window-system protocol between the EwokOS compositor (`/drivers/deskd` -> `/dev/desk`) and desktop/mobile clients:

- **In scope:** connection handshake, role & capability negotiation, display descriptors/shapes/rotation/power, shared-memory surfaces & zero-copy swapchains, native Subsurfaces, windows, shell-driven WM policy, phased multi-touch & gestures, global grabs, safe-area/IME insets, window lifecycle notifications, theme RPC, clipboard, drag-and-drop, IME, screen capture, and hardware G2D/GPU queries.
- **Out of scope:** UI widget toolkits and layout engines (NSH / `libdui`), shell visuals (MenuBar, Dock, Home Screen, Recents live in replaceable shell apps), and app packaging/registry (see `docs/app-manifest-and-shell-spec.md`).

## 2. Wire Format & Transport

All headers are freestanding C11 (`<stdint.h>` only), little-endian, fixed-width, pointer-free, bitfield-free, and guarded by `DESK_STATIC_ASSERT` size checks:

- **Message header (`desk_msg_hdr_t`, 24 bytes):**
  `magic` (`0x4B534544`, `"DESK"`), `type` (`uint16_t`), `flags` (`uint16_t`: `REPLY`, `VARIABLE`, `MORE`), `size` (`uint32_t`, total header + payload bytes, multiple of 8, hard cap `DESK_MAX_MSG_SIZE = 8192`), `seq` (`uint32_t`), `status` (`int32_t`: `DESK_OK = 0` or `DESK_ERR_*`), `reserved` (`uint32_t`, must be `0`).
- **Requests (`0x0001..0x7FFF`) & Replies:** synchronous RPC via `vfs_fcntl(fd, DESK_CNTL_CALL, in, out)`. Replies echo `type` and `seq` with `DESK_MSG_FLAG_REPLY` set.
- **Event ring (`DESK_CNTL_GET_EVT_RING`):** per-connection SPSC shared-memory ring (`DESK_EVT_RING_MAGIC`, slot size `DESK_EVENT_MAX_SIZE = 128` bytes, default `256` slots, minimum `64`, maximum `1024`).
  - **SPSC ownership invariant:** `head` is owned solely by `deskd`; `tail` is owned solely by the client. The server NEVER mutates `tail`.
  - **Backpressure & coalescing:** when the SHM ring is full, `deskd` buffers events in a per-connection private overflow queue (`desk_ring`), coalescing consecutive `POINTER_MOTION`, `TOUCH_MOTION`, and `GESTURE` (`UPDATE` phase) events in place and protecting critical events (`KEY_*`, `POINTER_BUTTON`, `TOUCH_DOWN/UP/CANCEL`, `WIN_CONFIGURE`, `WIN_STATE`, `WIN_LIFECYCLE`, `WIN_CLOSE`, `FRAME_DONE`). Only if the overflow queue itself saturates with critical events does `deskd` schedule a `DESK_WIN_INFO_RESYNC`.

## 3. Handshake, Roles & Capabilities

The first request on every connection MUST be `DESK_REQ_HELLO` (`0x0001`):

- Major version must match (`DESK_VERSION_MAJOR == 1`). Negotiated minor is `min(client, server)`.
- **Strict connection roles (v1.3 `DESK_CAP2_STRICT_PERMS`):**
  - `DESK_CONN_FLAG_WANT_TOUCH` — any connection may opt into raw touch events.
  - `DESK_CONN_FLAG_SHELL` — privileged (`uid <= 1`) explicit Shell/WM role. Required to create `PANEL`, `DESKTOP`, or `NOTIFICATION` windows, manage other apps' windows, register global key/gesture grabs, set WM policy, or change display config/theme. Owning a panel NEVER implicitly elevates an unprivileged client to shell.
  - `DESK_CONN_FLAG_IME` — privileged IME / virtual keyboard provider role.
  - `DESK_CONN_FLAG_CAPTURE` — privileged `CAPTURE_FRAME` role (separate from `SHELL`).
  - `DESK_CONN_FLAG_INPUT_INJECT` — privileged `INJECT_INPUT` role (separate from `SHELL`).
- **Capability words:** `server_caps` (v1.0–v1.1 bits 0..28) and `server_caps_hi` (v1.2 bits 0..8, v1.3 bits 9..14):
  - **v1.0–v1.1 (`server_caps`):** display shape/round/rounded-rect, `FRAME_DONE`, pointer lock/grab, touch, gestures, DnD, clipboard MIME, SHM surfaces, `WIN_LIST`/`SUBSCRIBE`/`ACTIVATE`/`REQUEST_CLOSE`, `SHELL_WM`, `CSD_INTERACTIVE`, `GLOBAL_GRAB`, `DISPLAY_HOTPLUG`, `IME`/`IME_PREEDIT`, `WIN_PARENT`, `SUBSURFACE`, `SWAPCHAIN`, `G2D_ACCEL`, `GPU_BUFFER_SHARING`.
  - **v1.2 (`server_caps_hi` bits 0..8):** `DISPLAY_POWER`, `ATOMIC_CONFIGURE`, `SIZE_HINTS`, `BACKDROP_BLUR`, `WIN_REGIONS`, `INPUT_INJECT`, `SCREEN_CAPTURE`, `THEME_EVENTS`, `WIN_TRANSFORM`.
  - **v1.3 (`server_caps_hi` bits 9..14):** `THEME_RPC`, `WM_POLICY`, `GESTURE_PHASES`, `INSETS`, `APP_LIFECYCLE`, `STRICT_PERMS`.

## 4. Object & Request Catalog

### 4.1 Display, Power, Theme & Insets (`0x00xx`)
- `DESK_REQ_GET_DISPLAY` (`0x0002`) -> `desk_display_t` (136 B): logical `width`/`height` (post-rotation), `rotation`, `scale` (x1000; phone high-DPI defaults to 3000 = 3.0x, desktop 2752x2064 defaults to 2000 = 2.0x), `dpi_x`/`dpi_y`, `refresh_hz`, `flags`, `shape` (`RECT`/`ROUND`/`ROUNDED_RECT`), safe rect.
- `DESK_REQ_SET_DISPLAY_CONFIG` (`0x0004`, Shell): runtime rotation (`0/90/180/270`) and scale. Emits `DESK_EVT_DISPLAY_CHANGED`.
- `DESK_REQ_SET_DISPLAY_MODE` (`0x0005`): runtime resolution switch. Emits `DESK_EVT_DISPLAY_CHANGED`.
- `DESK_REQ_SET_DISPLAY_POWER` (`0x0006`, Shell/privileged): `ON`/`DIM`/`OFF`. Emits `DESK_EVT_DISPLAY_POWER`.
- `DESK_REQ_SET_THEME` (`0x0007`, v1.3 Shell/privileged) & `DESK_REQ_GET_THEME` (`0x0008`, v1.3): protocol-native theme/accent/color-scheme update & query (replaces `/tmp` file polling). Broadcasts `DESK_EVT_THEME_CHANGED`.
- `DESK_REQ_SET_INSETS` (`0x0009`, v1.3 Shell/IME): publishes dynamic safe-area insets (`safe_top/bottom/left/right`) and software `keyboard_height` / `keyboard_anim_ms`. Broadcasts `DESK_EVT_INSETS_CHANGED` (`0x800B`).

### 4.2 Surfaces, Swapchains, Subsurfaces & GPU (`0x01xx`)
- Pixel formats: `DESK_FORMAT_XRGB8888`, `DESK_FORMAT_ARGB8888`, `DESK_FORMAT_NV12`.
- `DESK_REQ_SURFACE_CREATE` / `DESTROY` / `COMMIT` (`0x0100..0x0102`): `DOUBLE_BUFFER` enables zero-copy ping-pong swapchains; `COMMIT` accepts up to `DESK_DAMAGE_MAX = 8` rects and coalesces to the display refresh cadence before emitting `DESK_EVT_FRAME_DONE`.
- `DESK_REQ_SUBSURFACE_CREATE` / `DESTROY` / `SET_RECT` / `SET_SURFACE` (`0x0110..0x0113`): native engines (`desk-audio`, `desk-video`, `desk-3d`) composite directly inside parent windows, including during window transform/zoom animations.
- `DESK_REQ_QUERY_GPU` (`0x0114`) -> `desk_rep_query_gpu_t` (32 B).

### 4.3 Windows, Shell WM Policy & Lifecycle (`0x02xx`)
- **Window types:** `NORMAL (0)`, `DIALOG (1)`, `POPUP (2)`, `TOOLTIP (3)`, `PANEL (4, Shell)`, `DESKTOP (5, Shell)`, `NOTIFICATION (6, Shell)`, `WIDGET (7)`.
- **Compositing layers:** `DESKTOP (0) < WIDGET (1) < NORMAL/DIALOG (2) < PANEL (3) < POPUP/TOOLTIP (4) < NOTIFICATION (5)`.
- **States:** `NORMAL (0)`, `MAXIMIZED (1)`, `MINIMIZED (2)`, `FULLSCREEN (3)`.
- **Shell WM controls:** `WIN_LIST`, `WIN_SUBSCRIBE`, `WIN_GET_TEXT`, `WIN_ACTIVATE`, `WIN_REQUEST_CLOSE`, `WIN_SET_GEOMETRY`, `WIN_SET_STRUT`, `WIN_SET_PARENT`, `WIN_INTERACTIVE_MOVE/RESIZE`, `WIN_ACK_CONFIGURE`, `WIN_SET_SIZE_HINTS`, `WIN_SET_BACKDROP`, `WIN_SET_REGIONS`, `WIN_SET_TRANSFORM`.
- **`DESK_REQ_SET_WM_POLICY` (`0x021A`, v1.3 Shell):** switches compositor policy between `DESK_WM_POLICY_DESKTOP`, `DESK_WM_POLICY_MOBILE` (undecorated full-workarea task stack), and `DESK_WM_POLICY_KIOSK`; controls `NO_IMPLICIT_MENUBAR`, `HIDE_DECORATIONS`, `AUTO_MAXIMIZE`, and explicit `min_target` rect (eliminating hardcoded dock/menubar heuristics in `deskd`).
- **`DESK_EVT_WIN_LIFECYCLE` (`0x800C`, v1.3):** notifies windows of `ACTIVE`, `INACTIVE`, `BACKGROUND` (minimized / hidden / occluded), and `SUSPENDED` transitions with `reason` (`FOCUS`, `MINIMIZE`, `OCCLUDED`, `SHELL`, `POWER`).

### 4.4 Input, Phased Gestures, IME & Capture (`0x03xx..0x08xx`)
- Pointer (`ENTER/LEAVE/MOTION/BUTTON/AXIS`), keyboard (`KEY_PRESS/RELEASE`, `TEXT_INPUT`, `GLOBAL_KEY`), raw multi-touch (`TOUCH_DOWN/MOTION/UP/CANCEL`, up to 10 contacts), clipboard (`0x04xx`), IME (`0x07xx`), screen/window capture (`0x0800`).
- **Phased Gestures (`DESK_EVT_GESTURE`, v1.3 `DESK_CAP2_GESTURE_PHASES`):**
  - Thresholds are density-independent logical points (`pt * scale / 1000`).
  - `desk_evt_gesture_t.reserved` packs `(phase << 16) | grab_id` via `DESK_GESTURE_META(phase, grab_id)`, keeping `phase == DISCRETE (0)` wire-identical to v1.0.
  - Continuous gestures (`EDGE_SWIPE_*`, `DRAG`, `PINCH`) emit `BEGIN -> UPDATE -> END` (or `CANCEL`) live during finger motion. Discrete gestures emit `TAP`, `DOUBLE_TAP`, `LONG_PRESS`, `SWIPE`.
  - **Arbitration:** when a shell `GESTURE_GRAB` claims a gesture on `BEGIN`, `deskd` immediately sends `DESK_EVT_TOUCH_CANCEL` (or synthetic pointer release/leave) to the underlying app window so no contact or press ever gets stuck.

## 5. Compatibility & Verification

1. **Additive only:** never alter existing struct sizes or renumber existing opcodes.
2. **Automated conformance:** every protocol change must pass `make test` (`test_protocol`, `test_geometry`, `test_deskd_core`).
