# Desk Protocol v1.0 Specification

`libs/protocol/include/desk/*.h` is the single normative source of truth for Desk Protocol v1.0. This document describes the protocol model, wire framing, capability negotiation, object lifecycles, and compatibility guarantees shared by `deskd`, the desktop shell, `/bin/nsh`, and native clients.

## 1. Scope & Boundaries

Desk Protocol is the **window-system protocol between the EwokOS compositor (`/drivers/deskd` → `/dev/desk`) and desktop clients**:

- **In scope:** connection handshake & capability negotiation, display descriptors & non-rectangular display shapes, shared-memory surfaces (including double-buffered swapchains), Subsurface composition, window hierarchy & WM controls, input & global grabs, clipboard, drag-and-drop, application menus, IME, notifications, and hardware G2D/GPU capability queries.
- **Out of scope:** widget toolkits and layout engines (handled by NSH / `libdui`), desktop shell policy & visuals (wallpaper, MenuBar, Dock live in replaceable shell apps), and process launching policy.

## 2. Wire Format & Transport

All protocol headers are freestanding C11 (`<stdint.h>` only), little-endian, fixed-width, pointer-free, bitfield-free, and guarded by `DESK_STATIC_ASSERT` size checks:

- **Message header:** every request and reply starts with a 24-byte `desk_msg_hdr_t` (`magic`, `version`, `type`, `seq`, `len`, `status`), followed by `len` bytes of payload (hard cap: `DESK_MAX_MSG_SIZE = 8192`).
- **Request/Reply:** synchronous RPC matched by `seq`. Reply `status >= 0` indicates success (`DESK_OK = 0`); negative values indicate errors (`DESK_ERR_INVAL`, `DESK_ERR_NOMEM`, `DESK_ERR_NOSUCH`, `DESK_ERR_BUSY`, `DESK_ERR_AGAIN`, `DESK_ERR_VERSION`, `DESK_ERR_NOTSUP`, `DESK_ERR_ACCESS`, `DESK_ERR_TOOBIG`, `DESK_ERR_STATE`, `DESK_ERR_CLOSED`, `DESK_ERR_LIMIT`).
- **Event ring:** each client receives asynchronous events via a dedicated shared-memory ring buffer (`DESK_EVT_RING_MIN_SLOTS = 64`, slot size `DESK_EVENT_MAX_SIZE = 128` bytes), consumed via `desk_wait_event()` / `desk_poll_event()`.

## 3. Handshake & Capabilities

The first request on a new `/dev/desk` connection must be `DESK_REQ_HELLO`:

- Client and server must share the same major version (`DESK_VERSION_MAJOR == 1`). Optional features are gated by the `caps` bitmask returned in the `HELLO` reply; clients must not invoke features whose capability bit was not advertised.
- **v1.0 Capability Families** (`libs/protocol/include/desk/version.h`):
  - **Display & sync:** `DESK_CAP_DISPLAY_SHAPE`, `DESK_CAP_ROUND_DISPLAY`, `DESK_CAP_ROUNDED_RECT`, `DESK_CAP_DISPLAY_HOTPLUG`, `DESK_CAP_FRAME_DONE`
  - **Surfaces & acceleration:** `DESK_CAP_SHARED_MEM_SURFACE`, `DESK_CAP_SUBSURFACE`, `DESK_CAP_SWAPCHAIN`, `DESK_CAP_G2D_ACCEL`, `DESK_CAP_GPU_BUFFER_SHARING`
  - **Window & shell WM:** `DESK_CAP_WIN_LIST`, `DESK_CAP_WIN_SUBSCRIBE`, `DESK_CAP_WIN_ACTIVATE`, `DESK_CAP_WIN_REQUEST_CLOSE`, `DESK_CAP_SHELL_WM`, `DESK_CAP_CSD_INTERACTIVE`, `DESK_CAP_WIN_PARENT`
  - **Input & desktop integration:** `DESK_CAP_POINTER_LOCK`, `DESK_CAP_POINTER_GRAB`, `DESK_CAP_TOUCH`, `DESK_CAP_GESTURES`, `DESK_CAP_GLOBAL_GRAB`, `DESK_CAP_DRAG_DROP`, `DESK_CAP_APP_MENU`, `DESK_CAP_CLIPBOARD_MIME`, `DESK_CAP_IME`, `DESK_CAP_IME_PREEDIT`, `DESK_CAP_NOTIFICATIONS`

## 4. Object Model

### 4.1 Displays
- `DESK_REQ_GET_DISPLAYS` returns physical resolution, DPI, display `shape` (`RECT`, `ROUND`, or `ROUNDED_RECT`), corner radius, and the usable work area (`safe_rect`).
- `deskd` clips scanout and pointer hit-testing to the declared display shape via precomputed scanline spans.

### 4.2 Surfaces & Double-Buffered Swapchains
- Pixel formats: `DESK_FORMAT_ARGB8888` (`0xAARRGGBB` premultiplied alpha), `DESK_FORMAT_XRGB8888`, and `DESK_FORMAT_NV12` (Y + interleaved UV planes for video pipelines).
- `DESK_REQ_SURFACE_CREATE` allocates shared memory and returns `shm_id`. Setting `DESK_SURFACE_FLAG_DOUBLE_BUFFER` enables a zero-copy ping-pong swapchain with atomic `front_idx` flips.
- `DESK_REQ_SURFACE_COMMIT` submits up to `DESK_DAMAGE_MAX = 8` damage rectangles; the compositor emits `DESK_EVT_FRAME_DONE` once the committed frame has been composited.

### 4.3 Subsurfaces
- Allows an independent native renderer (`desk-audio`, `desk-video`, `desk-3d`) to attach a high-frame-rate surface inside any parent window rectangle:
  - `DESK_REQ_SUBSURFACE_CREATE` — bind `surface_id` to `parent_win_id` at `(x, y, w, h)`.
  - `DESK_REQ_SUBSURFACE_SET_RECT` — live-sync relative geometry and visibility as the parent window resizes or toggles sidebars.
  - `DESK_REQ_SUBSURFACE_SET_SURFACE` / `DESK_REQ_SUBSURFACE_DESTROY` — swap backing buffers or detach cleanly.
- `deskd` composites subsurfaces directly against the parent window clip region (with optional `/dev/g2d` hardware blit/scale), avoiding extra copies through the UI process.

### 4.4 Windows & Shell Window Management
- **Window types:** `DESKTOP`, `NORMAL`, `DIALOG`, `PANEL`, `POPUP`, `OVERLAY`.
- **Window flags:** `DECORATED`, `RESIZABLE`, `TAKE_FOCUS`, `ALWAYS_ON_TOP`, `POSITION_FIXED`, `SKIP_TASKBAR`.
- **Window states:** `NORMAL`, `MINIMIZED`, `MAXIMIZED`, `FULLSCREEN`.
- **Shell & Task Manager RPCs:**
  - `DESK_REQ_WIN_LIST` / `DESK_REQ_WIN_GET_TEXT` — paginated enumeration and UTF-8 title / `app_id` retrieval.
  - `DESK_REQ_WIN_SUBSCRIBE` + `DESK_EVT_WIN_INFO` — live event stream for window creation, focus changes, state transitions, title updates, and close events.
  - `DESK_REQ_WIN_ACTIVATE`, `DESK_REQ_WIN_SET_STATE`, `DESK_REQ_WIN_SET_GEOMETRY`, `DESK_REQ_WIN_REQUEST_CLOSE` — allow authorized shell/WM clients to manage any application window.

### 4.5 Input, Focus & Grabs
- Events: `POINTER_ENTER/LEAVE/MOVE/BUTTON/AXIS`, `KEY`, `TEXT_INPUT`, `TOUCH`, `GESTURE`, `GLOBAL_KEY`, `WIN_CONFIGURE`, `WIN_FOCUS`, `WIN_CLOSE`, and `FRAME_DONE`.
- `POPUP` windows and `DESK_REQ_POINTER_GRAB` automatically dismiss when the user clicks outside the popup bounds, ensuring clean menu and popover interaction.

### 4.6 Hardware Acceleration Query
- `DESK_REQ_GPU_INFO` (`desk_gpu_info()` in `libdesk`) reports `/dev/g2d` hardware availability, GPU revision, clock frequency, and 3D offload capability to runtimes, media engines, and System Settings.

## 5. Protocol Evolution Rules

1. **Additive only:** new message types and capability bits never alter existing struct sizes or semantics.
2. **Headers are authoritative:** every wire struct modification must maintain `DESK_STATIC_ASSERT` invariants and pass `make test` (`tests/test_protocol.c`, `tests/test_geometry.c`).
