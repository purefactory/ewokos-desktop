//! Live `deskd` surface & window lifecycle manager for NSH surfaces.
//!
//! Direct Rust ownership of `EwokSurfaceInfo` and `EwokWinConf` — zero wire
//! serialization between NSH `Surface` state and `deskd`.

use nsh_platform_ewokos::paint::PaintedFrame;
use nsh_platform_ewokos::raster::ImageTable;
use nsh_platform_ewokos::windows::{Role, Surface};
use serde_json::Value;

use crate::desk_ffi::{
    DeskConn, EwokSurfaceInfo, EwokWinConf, klog_line, load_bg_scaled, surf_flag, win_flag,
    win_state, win_type,
};
use crate::renderer::render_frame;

/// One live `deskd` window + shm pixel buffer backing an NSH `Surface`.
pub struct DeskSurfaceSlot {
    /// NSH surface id (`0` = main window, `1..` = auxiliary panels/popups/windows).
    pub sid: u32,
    /// Active `deskd` shared-memory surface.
    pub surf: EwokSurfaceInfo,
    /// Latest window configure snapshot from `deskd`.
    pub conf: EwokWinConf,
    /// Last applied role.
    pub role: Role,
    /// Whether the surface uses alpha blending.
    pub alpha: bool,
    /// Whether the window is currently mapped (`win_show(true)`).
    pub shown: bool,
    /// Whether this surface currently holds a `deskd` pointer grab (popups).
    pub grabbed: bool,
    /// Whether a committed frame is waiting for `DESK_EVT_FRAME_DONE`.
    pub in_flight: bool,
    /// Whether new pixels should be rendered & committed when ready.
    pub dirty: bool,
    /// Cached scaled wallpaper path + fit mode + pixel buffer.
    bg_spec: Option<(String, String)>,
    bg_pixels: Option<Vec<u32>>,
    /// Cached last rendered frame (for resize / background repaints).
    last_frame: Option<PaintedFrame>,
    /// Last title sent to `deskd`.
    last_title: String,
    /// Last flags sent to `deskd`.
    last_flags: u32,
}

fn surface_title(surface: &Surface) -> &str {
    surface
        .attributes
        .title
        .as_deref()
        .filter(|t| !t.is_empty())
        .unwrap_or(&surface.default_title)
}

fn extract_bg(val: Option<&Value>) -> Option<(String, String)> {
    let v = val?;
    let path = v
        .get("path")
        .or_else(|| v.get("image"))
        .and_then(Value::as_str)
        .filter(|s| !s.is_empty())?;
    let fit = v.get("fit").and_then(Value::as_str).unwrap_or("cover");
    Some((path.to_string(), fit.to_string()))
}

impl DeskSurfaceSlot {
    /// Creates a new `deskd` shm surface and window for `surface`.
    pub fn create(desk: &DeskConn, surface: &Surface, app_id: &str) -> Option<Self> {
        let w = surface.size.0.max(1);
        let h = surface.size.1.max(1);
        let role = surface.role();
        let alpha = surface.transparent()
            || matches!(role, Role::Panel | Role::Popup | Role::Overlay);
        let sflags = if alpha {
            surf_flag::ALPHA
        } else {
            surf_flag::OPAQUE
        };
        let surf = desk.create_surface(w, h, sflags)?;

        let (kind, wflags) = desk_type_and_flags(surface);
        let (x, y) = surface.position.unwrap_or((0, 0));
        let title = surface_title(surface);

        let Some(conf) = desk.create_window(&surf, kind, wflags, x, y, title, app_id) else {
            desk.destroy_surface(&surf);
            return None;
        };

        let mut slot = Self {
            sid: surface.sid,
            surf,
            conf,
            role,
            alpha,
            shown: false,
            grabbed: false,
            in_flight: false,
            dirty: true,
            bg_spec: None,
            bg_pixels: None,
            last_frame: None,
            last_title: title.to_string(),
            last_flags: wflags,
        };

        if let Some((path, fit)) = extract_bg(surface.background.as_ref()) {
            slot.set_background(&path, &fit);
        }

        if surface.visible {
            slot.apply_visibility(desk, true);
        }
        Some(slot)
    }

    /// Reconciles `deskd` window metadata (size, position, title, flags, visibility,
    /// background, raise/state) with the updated NSH `Surface`.
    pub fn sync_from_surface(
        &mut self,
        desk: &DeskConn,
        surface: &Surface,
        extra_state: Option<u32>,
        raise: bool,
    ) {
        let title = surface_title(surface);
        if title != self.last_title {
            desk.set_title(self.conf.win_id, title);
            self.last_title.clear();
            self.last_title.push_str(title);
        }

        let (_, wflags) = desk_type_and_flags(surface);
        if wflags != self.last_flags {
            desk.set_flags(self.conf.win_id, wflags);
            self.last_flags = wflags;
        }

        let (want_w, want_h) = (surface.size.0.max(1), surface.size.1.max(1));
        if want_w != self.surf.width || want_h != self.surf.height {
            self.resize_surface(desk, want_w, want_h);
        }

        if let Some((x, y)) = surface.position
            && (x != self.conf.x || y != self.conf.y)
        {
            desk.set_geometry(
                self.conf.win_id,
                x,
                y,
                self.surf.width as i32,
                self.surf.height as i32,
            );
            self.conf.x = x;
            self.conf.y = y;
        }

        match extract_bg(surface.background.as_ref()) {
            Some((path, fit)) => self.set_background(&path, &fit),
            None => self.clear_background(),
        }

        if let Some(st) = extra_state {
            desk.set_state(self.conf.win_id, st);
        }

        if surface.visible != self.shown {
            self.apply_visibility(desk, surface.visible);
        }

        if raise && self.shown {
            desk.raise_window(self.conf.win_id);
            if (self.last_flags & win_flag::NO_FOCUS) == 0 {
                desk.request_focus(self.conf.win_id);
            }
        }
    }

    /// Updates the wallpaper spec and regenerates the scaled buffer if needed.
    pub fn set_background(&mut self, path: &str, fit: &str) {
        if path.is_empty() {
            self.clear_background();
            return;
        }
        let changed = self
            .bg_spec
            .as_ref()
            .is_none_or(|(p, f)| p != path || f != fit);
        if !changed && self.bg_pixels.is_some() {
            return;
        }
        self.bg_spec = Some((path.to_string(), fit.to_string()));
        self.reload_background();
        self.dirty = true;
    }

    /// Clears any bound wallpaper image.
    pub fn clear_background(&mut self) {
        if self.bg_spec.is_some() || self.bg_pixels.is_some() {
            self.bg_spec = None;
            self.bg_pixels = None;
            self.dirty = true;
        }
    }

    fn reload_background(&mut self) {
        let Some((ref path, ref fit)) = self.bg_spec else {
            self.bg_pixels = None;
            return;
        };
        let fit_mode = match fit.as_str() {
            "contain" => 1,
            "fill" => 2,
            _ => 0,
        };
        self.bg_pixels = load_bg_scaled(path, self.surf.width, self.surf.height, fit_mode);
        if self.bg_pixels.is_none() {
            klog_line(&format!("nsh: bg load failed for {path}"));
        }
    }

    /// Resizes the backing shm surface and rebinds it to this window.
    pub fn resize_surface(&mut self, desk: &DeskConn, w: u32, h: u32) {
        let w = w.max(1);
        let h = h.max(1);
        if w == self.surf.width && h == self.surf.height {
            return;
        }
        let sflags = if self.alpha {
            surf_flag::ALPHA
        } else {
            surf_flag::OPAQUE
        };
        let Some(new_surf) = desk.create_surface(w, h, sflags) else {
            return;
        };
        if desk.set_surface(self.conf.win_id, new_surf.id) == 0 {
            let old = self.surf;
            self.surf = new_surf;
            self.conf.surface_id = new_surf.id;
            self.conf.w = w as i32;
            self.conf.h = h as i32;
            desk.destroy_surface(&old);
            if self.bg_spec.is_some() {
                self.reload_background();
            }
            self.dirty = true;
            self.in_flight = false;
        } else {
            desk.destroy_surface(&new_surf);
        }
    }

    /// Updates cached `PaintedFrame` only when clear color or display ops changed.
    ///
    /// Returns `true` if the frame changed and the surface was marked dirty.
    pub fn update_frame(&mut self, frame: PaintedFrame) -> bool {
        if self
            .last_frame
            .as_ref()
            .is_some_and(|prev| prev.clear == frame.clear && prev.ops == frame.ops)
        {
            return false;
        }
        self.last_frame = Some(frame);
        self.dirty = true;
        true
    }

    /// Returns `true` if at least one `PaintedFrame` has been stored for this slot.
    pub fn has_frame(&self) -> bool {
        self.last_frame.is_some()
    }

    /// Drops the cached frame (e.g. after resize) so the next paint commits fresh ops.
    pub fn invalidate_frame(&mut self) {
        self.last_frame = None;
        self.dirty = true;
    }

    /// Renders and commits the latest frame if dirty and not blocked on `FRAME_DONE`.
    pub fn flush(&mut self, desk: &DeskConn, images: &ImageTable) {
        if !self.dirty || !self.shown || self.in_flight {
            return;
        }
        let Some(ref frame) = self.last_frame else {
            return;
        };
        render_frame(&self.surf, frame, images, self.bg_pixels.as_deref());
        let rc = desk.commit_surface(&self.surf, &[]);
        self.dirty = false;
        if rc == 0 {
            self.in_flight = true;
        }
    }

    /// Called on `DESK_EVT_FRAME_DONE`; immediately flushes any queued dirty frame.
    pub fn on_frame_done(&mut self, desk: &DeskConn, images: &ImageTable) {
        self.in_flight = false;
        if self.dirty {
            self.flush(desk, images);
        }
    }

    /// Applies visibility and popup pointer grab (`deskd` delivers click-outside to grabbed popup).
    pub fn apply_visibility(&mut self, desk: &DeskConn, show: bool) {
        if show == self.shown {
            return;
        }
        if !show && self.grabbed {
            desk.pointer_grab(self.conf.win_id, false);
            self.grabbed = false;
        }
        desk.show_window(self.conf.win_id, show);
        self.shown = show;
        if show {
            if matches!(self.role, Role::Popup) && desk.pointer_grab(self.conf.win_id, true) == 0 {
                self.grabbed = true;
            }
            self.dirty = true;
        }
    }

    /// Exact shared-memory framebuffer footprint (`width * height * 4`).
    pub fn shm_bytes(&self) -> u64 {
        (self.surf.width as u64) * (self.surf.height as u64) * 4
    }

    /// Cached scaled wallpaper pixel buffer footprint on the heap.
    pub fn bg_bytes(&self) -> u64 {
        self.bg_pixels
            .as_ref()
            .map_or(0, |v| (v.capacity() as u64) * 4)
    }

    /// Destroys the window and its backing shm surface cleanly.
    pub fn destroy(mut self, desk: &DeskConn) {
        if self.grabbed {
            desk.pointer_grab(self.conf.win_id, false);
            self.grabbed = false;
        }
        desk.destroy_window(self.conf.win_id);
        desk.destroy_surface(&self.surf);
    }
}

/// Maps NSH `Surface` role + attributes to exact `deskd` window type & flags
/// Maps an NSH `Surface` into `deskd` window type and flags.
pub fn desk_type_and_flags(surface: &Surface) -> (u32, u32) {
    let role = surface.role();
    let kind = match role {
        Role::Desktop => win_type::DESKTOP,
        Role::Panel => win_type::PANEL,
        Role::Popup => win_type::POPUP,
        Role::Overlay => win_type::NOTIFICATION,
        Role::Dialog => win_type::DIALOG,
        Role::Normal => win_type::NORMAL,
    };

    let mut flags = 0u32;
    let a = &surface.attributes;
    match role {
        Role::Desktop | Role::Panel => {
            flags |= win_flag::NO_FOCUS | win_flag::SKIP_TASKBAR | win_flag::POSITION_FIXED;
        }
        Role::Popup => {
            flags |= win_flag::SKIP_TASKBAR | win_flag::POSITION_FIXED;
            if !a.focusable.unwrap_or(false) {
                flags |= win_flag::NO_FOCUS;
            }
        }
        Role::Overlay => {
            flags |= win_flag::NO_FOCUS
                | win_flag::NO_INPUT
                | win_flag::SKIP_TASKBAR
                | win_flag::POSITION_FIXED;
        }
        Role::Normal | Role::Dialog => {
            let fixed_size = match (a.min_size, a.max_size) {
                (Some(Some(min)), Some(Some(max))) => {
                    (min.width.0 - max.width.0).abs() < 0.5
                        && (min.height.0 - max.height.0).abs() < 0.5
                }
                _ => false,
            };
            let resizable = a.resizable.unwrap_or(true) && !fixed_size;
            if surface.decorated() {
                flags |= win_flag::DECORATED;
            }
            if resizable {
                flags |= win_flag::RESIZABLE;
            }
            if a.minimizable.unwrap_or(role == Role::Normal) {
                flags |= win_flag::MINIMIZABLE;
            }
            if a.maximizable.unwrap_or(role == Role::Normal) && resizable {
                flags |= win_flag::MAXIMIZABLE;
            }
            if a.focusable.unwrap_or(true) {
                flags |= win_flag::TAKE_FOCUS;
            } else {
                flags |= win_flag::NO_FOCUS;
            }
            if !a.taskbar.unwrap_or(true) {
                flags |= win_flag::SKIP_TASKBAR;
            }
            if surface.position.is_some() {
                flags |= win_flag::POSITION_FIXED;
            }
        }
    }

    if a.passes_pointer() {
        flags |= win_flag::NO_INPUT;
    }

    (kind, flags)
}

/// Converts a state string (`"minimized"`, `"maximized"`, `"fullscreen"`, `"normal"`) to `win_state::*`.
pub fn parse_win_state(state: &str) -> u32 {
    match state {
        "minimized" => win_state::MINIMIZED,
        "maximized" => win_state::MAXIMIZED,
        "fullscreen" => win_state::FULLSCREEN,
        _ => win_state::NORMAL,
    }
}
