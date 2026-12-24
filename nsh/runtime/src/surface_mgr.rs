//! Live `deskd` surface & window lifecycle manager for NSH surfaces.
//!
//! Direct Rust ownership of `EwokSurfaceInfo` and `EwokWinConf` with zero-copy
//! double-buffered swapchains (`DESK_SURFACE_FLAG_DOUBLE_BUFFER`) and exact
//! per-buffer dirty-rect tracking for partial rendering and minimal damage commits.

use nsh_platform_ewokos::paint::PaintedFrame;
use nsh_platform_ewokos::raster::ImageTable;
use nsh_platform_ewokos::windows::{Role, Surface};
use serde_json::Value;

use crate::desk_ffi::{
    DeskConn, EwokSurfaceInfo, EwokWinConf, klog_line, lifecycle, region_flag, surf_flag, time_us,
    win_flag, win_state, win_type,
};
use crate::renderer::render_frame;

/// Optional live `DESK_REQ_CAPTURE_FRAME` mirror blitted directly into a surface rect.
#[derive(Debug, Clone, Copy)]
pub struct CapturePreview {
    /// Target window id (`<= 0` captures the full composited display).
    pub target_win_id: i32,
    /// Destination X in surface coordinates.
    pub x: i32,
    /// Destination Y in surface coordinates.
    pub y: i32,
    /// Destination width in pixels.
    pub w: i32,
    /// Destination height in pixels.
    pub h: i32,
    /// Rounded-corner clipping radius in pixels.
    pub radius: i32,
    /// Whether to include the hardware/software cursor.
    pub include_cursor: bool,
    /// Minimum refresh interval in microseconds (e.g. 66_000 for 15 fps).
    pub interval_us: u64,
    /// Last capture timestamp in microseconds.
    pub last_us: u64,
}

#[inline]
fn union_rect_raw(a: [i32; 4], b: [i32; 4]) -> [i32; 4] {
    let x0 = a[0].min(b[0]);
    let y0 = a[1].min(b[1]);
    let x1 = (a[0] + a[2]).max(b[0] + b[2]);
    let y1 = (a[1] + a[3]).max(b[1] + b[3]);
    [x0, y0, x1 - x0, y1 - y0]
}

#[inline]
fn merge_damage(slot: &mut Option<[i32; 4]>, r: [i32; 4]) {
    *slot = Some(match *slot {
        Some(prev) => union_rect_raw(prev, r),
        None => r,
    });
}

fn surface_flags_for(role: Role, alpha: bool) -> u32 {
    let base = if alpha {
        surf_flag::ALPHA
    } else {
        surf_flag::OPAQUE
    };
    // Double-buffer all interactive surfaces (windows, panels, popups, dialogs, widgets)
    // so `deskd` skips synchronous `surface_snapshot()` memcpy on every commit.
    // Keep the full-screen Desktop wallpaper layer single-buffered with NO_SNAPSHOT
    // so neither `nsh` nor `deskd` keeps redundant full-screen copies in RAM/SHM.
    if matches!(role, Role::Desktop) {
        base | surf_flag::NO_SNAPSHOT
    } else {
        base | surf_flag::DOUBLE_BUFFER
    }
}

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
    /// Whether the view tree became dirty while `in_flight` was true so we
    /// coalesce `paint_root` until `DESK_EVT_FRAME_DONE` arrives.
    pub repaint_pending: bool,
    /// Latest Desk Protocol v1.3 window lifecycle (`ACTIVE`/`INACTIVE`/`BACKGROUND`/`SUSPENDED`).
    pub lifecycle: u32,
    /// True after the SHM backing surface was detached & destroyed while backgrounded/minimized.
    pub reclaimed: bool,
    /// Monotonic timestamp (us) when this slot entered background/minimized (`0` when visible).
    pub bg_since_us: u64,
    /// Whether new pixels should be rendered & committed when ready.
    pub dirty: bool,
    /// Active back-buffer index (`0` or `1`) mirroring `libdesk`'s `draw_idx`.
    draw_idx: usize,
    /// Per-swapchain-buffer full-repaint flags.
    buf_full_dirty: [bool; 2],
    /// Per-swapchain-buffer accumulated dirty rectangles (exact buffer-age-2 tracking).
    buf_damage: [Option<[i32; 4]>; 2],
    /// Whether the next commit to `deskd` requires full-surface damage.
    commit_full_dirty: bool,
    /// Accumulated screen-facing damage for the next `deskd` commit.
    commit_damage: Option<[i32; 4]>,
    /// Wallpaper path + fit mode (stream-blitted directly into shm on repaint).
    bg_spec: Option<(String, String)>,
    /// Optional live compositor capture mirror overlay (v1.2).
    pub capture_preview: Option<CapturePreview>,
    /// Cached last rendered frame (for resize / background repaints / frame diffing).
    last_frame: Option<PaintedFrame>,
    /// Last title sent to `deskd`.
    last_title: String,
    /// Last flags sent to `deskd`.
    last_flags: u32,
    /// Whether this window was maximized prior to being minimized.
    pub was_maximized: bool,
    /// Last opaque culling rect reported to `deskd` for `<Window transparent>` apps.
    reported_opaque: Option<[i32; 4]>,
    /// Last focused `<Input>` state reported via `DESK_REQ_TEXT_INPUT_STATE`.
    pub last_input_state: nsh_platform_ewokos::FocusedInputState,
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
    pub fn create(
        desk: &DeskConn,
        surface: &Surface,
        app_id: &str,
        ui_scale: f32,
        genie_restore: bool,
    ) -> Option<Self> {
        let w = surface.size.0.max(1);
        let h = surface.size.1.max(1);
        let role = surface.role();
        let alpha = surface.transparent()
            || matches!(
                role,
                Role::Panel | Role::Popup | Role::Overlay | Role::Widget
            );
        let sflags = surface_flags_for(role, alpha);
        let surf = desk.create_surface(w, h, sflags)?;

        let (kind, wflags) = desk_type_and_flags(surface);
        // Pass (-1, -1) when no explicit position is set so deskd applies
        // macOS optical-center + cascade placement instead of pinning to (0, 0).
        let (x, y) = surface.position.unwrap_or((-1, -1));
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
            repaint_pending: false,
            lifecycle: lifecycle::ACTIVE,
            reclaimed: false,
            bg_since_us: 0,
            dirty: true,
            draw_idx: 0,
            buf_full_dirty: [true, true],
            buf_damage: [None, None],
            commit_full_dirty: true,
            commit_damage: None,
            bg_spec: None,
            capture_preview: None,
            last_frame: None,
            last_title: title.to_string(),
            last_flags: wflags,
            was_maximized: conf.state == win_state::MAXIMIZED,
            reported_opaque: None,
            last_input_state: Default::default(),
        };

        // If deskd clamped an oversized window to fit the active work area
        // (e.g. iPhone Air portrait/landscape), resize our SHM surface immediately
        // so the first painted frame matches the clamped window bounds 1:1.
        let cw = slot.conf.w.max(1) as u32;
        let ch = slot.conf.h.max(1) as u32;
        if cw != slot.surf.width || ch != slot.surf.height {
            slot.resize_surface(desk, cw, ch);
        }

        if matches!(role, Role::Normal | Role::Dialog) {
            let s = ui_scale.clamp(0.5, 3.0);
            let min_w = surface
                .attributes
                .min_size
                .flatten()
                .map(|sz| (sz.width.0 * s).round().max(1.0) as i32)
                .unwrap_or(0);
            let min_h = surface
                .attributes
                .min_size
                .flatten()
                .map(|sz| (sz.height.0 * s).round().max(1.0) as i32)
                .unwrap_or(0);
            let max_w = surface
                .attributes
                .max_size
                .flatten()
                .map(|sz| (sz.width.0 * s).round().max(1.0) as i32)
                .unwrap_or(0);
            let max_h = surface
                .attributes
                .max_size
                .flatten()
                .map(|sz| (sz.height.0 * s).round().max(1.0) as i32)
                .unwrap_or(0);
            if min_w > 0 || min_h > 0 || max_w > 0 || max_h > 0 {
                desk.set_size_hints(slot.conf.win_id, min_w, min_h, max_w, max_h, 0, 0);
            }
        }

        if let Some((path, fit)) = extract_bg(surface.background.as_ref()) {
            slot.set_background(&path, &fit);
        }

        if surface.visible {
            slot.apply_visibility_mode(desk, true, genie_restore);
        }
        Some(slot)
    }

    fn mark_full_dirty(&mut self) {
        self.buf_full_dirty = [true, true];
        self.buf_damage = [None, None];
        self.commit_full_dirty = true;
        self.commit_damage = None;
        self.dirty = true;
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
        let size_changed = want_w != self.surf.width || want_h != self.surf.height;
        if size_changed {
            self.resize_surface(desk, want_w, want_h);
        }

        let (x, y) = surface.position.unwrap_or((self.conf.x, self.conf.y));
        let pos_changed = surface.position.is_some() && (x != self.conf.x || y != self.conf.y);
        if size_changed || pos_changed {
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
        if !changed {
            return;
        }
        self.bg_spec = Some((path.to_string(), fit.to_string()));
        self.mark_full_dirty();
    }

    /// Clears any bound wallpaper image and immediately releases cached wallpaper mappings.
    pub fn clear_background(&mut self) {
        if self.bg_spec.is_some() {
            self.bg_spec = None;
            crate::desk_ffi::clear_wallpaper();
            self.mark_full_dirty();
        }
    }

    /// Resizes the backing shm surface and rebinds it to this window.
    pub fn resize_surface(&mut self, desk: &DeskConn, w: u32, h: u32) {
        let w = w.max(1);
        let h = h.max(1);
        if w == self.surf.width && h == self.surf.height {
            return;
        }
        // Keep reclaimed background slots SHM-free; record the new logical
        // bounds so `restore_surface` allocates directly at the new size.
        if self.reclaimed {
            self.surf.width = w;
            self.surf.height = h;
            self.conf.w = w as i32;
            self.conf.h = h as i32;
            if self.conf.epoch > 0 {
                let _ = desk.ack_configure(self.conf.win_id, self.conf.epoch);
            }
            self.mark_full_dirty();
            return;
        }
        let sflags = surface_flags_for(self.role, self.alpha);
        let Some(new_surf) = desk.create_surface(w, h, sflags) else {
            return;
        };
        if desk.set_surface(self.conf.win_id, new_surf.id) == 0 {
            let old = self.surf;
            self.surf = new_surf;
            self.conf.surface_id = new_surf.id;
            self.conf.w = w as i32;
            self.conf.h = h as i32;
            if self.conf.epoch > 0 {
                let _ = desk.ack_configure(self.conf.win_id, self.conf.epoch);
            }
            desk.destroy_surface(&old);
            self.draw_idx = 0;
            self.in_flight = false;
            self.mark_full_dirty();
        } else {
            desk.destroy_surface(&new_surf);
        }
    }

    /// Collects all [`ImageTable`] strip IDs referenced by this slot's cached
    /// `last_frame`, used by background cache trimming to keep restore strips.
    pub fn collect_image_ids(&self, out: &mut std::collections::HashSet<u32>) {
        if let Some(ref frame) = self.last_frame {
            frame.collect_image_ids(out);
        }
    }

    /// Returns the last window title sent to `deskd`.
    pub fn title(&self) -> &str {
        &self.last_title
    }

    /// Returns `true` when this slot's SHM surface may be reclaimed in background.
    ///
    /// Keeps `Desktop` wallpaper, `Panel` status/menubar, `Popup`, and `Overlay`
    /// surfaces permanently resident for instant home/panel rendering.
    pub fn is_reclaimable(&self) -> bool {
        matches!(self.role, Role::Normal | Role::Dialog | Role::Widget)
            && self.capture_preview.is_none()
    }

    /// Starts the background reclaim grace timer if not already running.
    pub fn note_background(&mut self, now_us: u64) {
        if self.is_reclaimable() && !self.reclaimed && self.bg_since_us == 0 {
            self.bg_since_us = now_us.max(1);
        }
    }

    /// Cancels any pending background reclaim grace timer.
    pub fn clear_background_timer(&mut self) {
        self.bg_since_us = 0;
    }

    /// Detaches and destroys the SHM surface while keeping the `deskd` window
    /// entry, geometry, z-order, and cached `PaintedFrame` intact.
    pub fn reclaim_surface(&mut self, desk: &DeskConn) -> bool {
        if !self.is_reclaimable()
            || self.reclaimed
            || self.surf.handle.is_null()
            || self.surf.id <= 0
        {
            return false;
        }
        if desk.set_surface(self.conf.win_id, 0) != 0 {
            return false;
        }
        let freed_kb = self.shm_bytes() / 1024;
        let w = self.surf.width;
        let h = self.surf.height;
        desk.destroy_surface(&self.surf);
        self.surf.handle = std::ptr::null_mut();
        self.surf.id = -1;
        self.surf.stride = 0;
        self.surf.double_buffered = 0;
        self.surf.pixels = std::ptr::null_mut();
        self.conf.surface_id = -1;
        self.reclaimed = true;
        // Keep `bg_since_us` intact so deep background hibernation measures
        // total continuous background duration since `note_background`.
        self.in_flight = false;
        self.mark_full_dirty();
        klog_line(&format!(
            "nsh: reclaimed background SHM win={} ({}x{}, freed {} KB)",
            self.conf.win_id, w, h, freed_kb
        ));
        true
    }

    /// Reallocates SHM on foreground return, pre-painting `last_frame` into
    /// buffer 0 BEFORE binding & committing so `deskd` never flashes black.
    pub fn restore_surface(&mut self, desk: &DeskConn, images: &ImageTable) -> bool {
        if !self.reclaimed {
            return true;
        }
        let t0 = time_us();
        let w = self.conf.w.max(1) as u32;
        let h = self.conf.h.max(1) as u32;
        let sflags = surface_flags_for(self.role, self.alpha);
        let Some(mut new_surf) = desk.create_surface(w, h, sflags) else {
            return false;
        };

        let (painted_cached, next_opaque) = if let Some(ref frame) = self.last_frame {
            let bg_ref = self
                .bg_spec
                .as_ref()
                .map(|(p, f)| (p.as_str(), f.as_str()));
            render_frame(&new_surf, frame, images, bg_ref, None);
            let opq = if self.alpha && matches!(self.role, Role::Normal | Role::Dialog) {
                Some(frame.compute_opaque_rect(w as i32, h as i32))
            } else {
                None
            };
            (true, opq)
        } else {
            (false, None)
        };

        if desk.set_surface(self.conf.win_id, new_surf.id) != 0 {
            desk.destroy_surface(&new_surf);
            return false;
        }

        if let Some(next) = next_opaque {
            self.apply_opaque_region(desk, next);
        }

        let mut committed = false;
        if painted_cached {
            committed = desk.commit_surface(&mut new_surf, &[]) == 0;
        }

        self.surf = new_surf;
        self.conf.surface_id = self.surf.id;
        self.reclaimed = false;
        self.bg_since_us = 0;
        if committed {
            let dbl = self.surf.double_buffered != 0;
            self.draw_idx = if dbl { 1 } else { 0 };
            self.buf_full_dirty = if dbl { [false, true] } else { [false, false] };
            self.buf_damage = [None, None];
            self.commit_full_dirty = false;
            self.commit_damage = None;
            self.dirty = false;
            self.in_flight = true;
        } else {
            self.draw_idx = 0;
            self.in_flight = false;
            self.mark_full_dirty();
        }
        klog_line(&format!(
            "nsh: restored SHM win={} ({}x{}, cached={}, {} ms)",
            self.conf.win_id,
            w,
            h,
            painted_cached,
            time_us().saturating_sub(t0) / 1000
        ));
        true
    }

    /// Updates cached `PaintedFrame` only when clear color or display ops changed.
    ///
    /// Returns `true` if the frame changed and the surface was marked dirty.
    pub fn update_frame(&mut self, frame: PaintedFrame) -> bool {
        if let Some(ref prev) = self.last_frame {
            if prev.content_eq(&frame) {
                return false;
            }
            let dmg = frame.compute_dirty_rect(
                prev,
                self.surf.width as i32,
                self.surf.height as i32,
            );
            match dmg {
                Some(r) => {
                    for b in 0..2 {
                        if !self.buf_full_dirty[b] {
                            merge_damage(&mut self.buf_damage[b], r);
                        }
                    }
                    if !self.commit_full_dirty {
                        merge_damage(&mut self.commit_damage, r);
                    }
                    self.dirty = true;
                }
                None => {
                    self.mark_full_dirty();
                }
            }
        } else {
            self.mark_full_dirty();
        }
        self.last_frame = Some(frame);
        true
    }

    /// Returns `true` if at least one `PaintedFrame` has been stored for this slot.
    pub fn has_frame(&self) -> bool {
        self.last_frame.is_some()
    }

    /// Drops the cached frame (e.g. after resize) so the next paint commits fresh ops.
    pub fn invalidate_frame(&mut self) {
        self.last_frame = None;
        self.mark_full_dirty();
    }

    /// Reports the frame's actual guaranteed-opaque rectangle to `deskd` for
    /// `<Window transparent>` application windows whenever it changes.
    fn apply_opaque_region(&mut self, desk: &DeskConn, next: Option<[i32; 4]>) {
        if next == self.reported_opaque {
            return;
        }
        let rc = match next {
            Some(r) => desk.set_regions(self.conf.win_id, region_flag::SET_OPAQUE, &[r], &[]),
            None => desk.set_regions(self.conf.win_id, region_flag::SET_OPAQUE, &[], &[]),
        };
        if rc == 0 {
            self.reported_opaque = next;
        }
    }

    /// Renders and commits the latest frame if dirty and not blocked on `FRAME_DONE`,
    /// minimized, or fully occluded (`lifecycle >= BACKGROUND`).
    pub fn flush(&mut self, desk: &DeskConn, images: &ImageTable) {
        if !self.dirty
            || !self.shown
            || self.reclaimed
            || self.in_flight
            || self.conf.state == win_state::MINIMIZED
            || self.lifecycle >= lifecycle::BACKGROUND
        {
            return;
        }
        let Some(ref frame) = self.last_frame else {
            return;
        };

        let dbl = self.surf.double_buffered != 0;
        let idx = if dbl { self.draw_idx } else { 0 };
        let has_capture = self.capture_preview.is_some();

        let paint_clip = if has_capture || self.buf_full_dirty[idx] {
            None
        } else {
            self.buf_damage[idx]
        };

        let bg_ref = self
            .bg_spec
            .as_ref()
            .map(|(p, f)| (p.as_str(), f.as_str()));
        render_frame(&self.surf, frame, images, bg_ref, paint_clip);

        let next_opaque = if self.alpha && matches!(self.role, Role::Normal | Role::Dialog) {
            Some(frame.compute_opaque_rect(self.surf.width as i32, self.surf.height as i32))
        } else {
            None
        };

        if let Some(ref cp) = self.capture_preview {
            let _ = desk.capture_blit(
                &self.surf,
                cp.target_win_id,
                cp.x,
                cp.y,
                cp.w,
                cp.h,
                cp.radius,
                cp.include_cursor,
            );
        }

        if let Some(next) = next_opaque {
            self.apply_opaque_region(desk, next);
        }

        let commit_rc = if has_capture || self.commit_full_dirty {
            desk.commit_surface(&mut self.surf, &[])
        } else if let Some(cd) = self.commit_damage {
            desk.commit_surface(&mut self.surf, &[cd])
        } else {
            desk.commit_surface(&mut self.surf, &[])
        };

        self.dirty = false;
        if commit_rc == 0 {
            self.buf_full_dirty[idx] = false;
            self.buf_damage[idx] = None;
            self.commit_full_dirty = false;
            self.commit_damage = None;
            if dbl {
                self.draw_idx ^= 1;
            }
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
        self.apply_visibility_mode(desk, show, false);
    }

    fn apply_visibility_mode(&mut self, desk: &DeskConn, show: bool, genie_restore: bool) {
        if show == self.shown {
            return;
        }
        if !show && self.grabbed {
            desk.pointer_grab(self.conf.win_id, false);
            self.grabbed = false;
        }
        if show && genie_restore {
            desk.show_window_genie(self.conf.win_id);
        } else {
            desk.show_window(self.conf.win_id, show);
        }
        self.shown = show;
        if show {
            self.clear_background_timer();
            if matches!(self.role, Role::Popup) && desk.pointer_grab(self.conf.win_id, true) == 0 {
                self.grabbed = true;
            }
            self.mark_full_dirty();
        } else {
            self.note_background(time_us());
        }
    }

    /// Exact shared-memory framebuffer footprint (`width * height * 4 * buffers`).
    pub fn shm_bytes(&self) -> u64 {
        if self.reclaimed || self.surf.handle.is_null() {
            return 0;
        }
        let mult = if self.surf.double_buffered != 0 { 2 } else { 1 };
        (self.surf.width as u64) * (self.surf.height as u64) * 4 * mult
    }

    /// Cached scaled wallpaper pixel buffer footprint on the heap (zero: stream-blitted to shm).
    pub fn bg_bytes(&self) -> u64 {
        0
    }

    /// Destroys the window and its backing shm surface cleanly.
    pub fn destroy(mut self, desk: &DeskConn) {
        if self.grabbed {
            desk.pointer_grab(self.conf.win_id, false);
            self.grabbed = false;
        }
        desk.destroy_window(self.conf.win_id);
        if !self.reclaimed && !self.surf.handle.is_null() {
            desk.destroy_surface(&self.surf);
        }
    }
}

/// Maps an NSH `Surface` into `deskd` window type and flags.
pub fn desk_type_and_flags(surface: &Surface) -> (u32, u32) {
    let role = surface.role();
    let kind = match role {
        Role::Desktop => win_type::DESKTOP,
        Role::Widget => win_type::WIDGET,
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
        Role::Widget => {
            flags |= win_flag::SKIP_TASKBAR;
            if a.focusable.unwrap_or(true) {
                flags |= win_flag::TAKE_FOCUS;
            } else {
                flags |= win_flag::NO_FOCUS;
            }
            if surface.position.is_some() {
                flags |= win_flag::POSITION_FIXED;
            }
            if a.closable == Some(false) {
                flags |= win_flag::NO_WIDGET_BAR;
            }
        }
        Role::Popup => {
            flags |= win_flag::SKIP_TASKBAR | win_flag::POSITION_FIXED;
            if !a.focusable.unwrap_or(false) {
                flags |= win_flag::NO_FOCUS;
            }
        }
        Role::Overlay => {
            flags |= win_flag::NO_FOCUS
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
