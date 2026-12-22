//! Unified multi-app NSH runtime (`MultiAppRuntime` + `AppInstance`).
//!
//! Runs any number of NSH apps inside ONE resident `/bin/nsh` process on
//! EwokOS, sharing:
//! - One `/dev/desk` connection (`DeskConn`)
//! - One loaded TrueType font engine (`EwokTextEngine`)
//! - One cooperative single-threaded event loop (using the main thread's
//!   64 MB auto-growing stack instead of EwokOS's 256 KB pthread stacks)
//! - Direct in-process `ewok.*` services and zero-copy `libdui` rendering

use std::collections::HashMap;
use std::fs;
use std::path::{Component, Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::time::Instant;

use crossbeam_channel::Receiver;
use nsh_core::desktop::{
    CloseReason, DesktopCommand, Display, DisplayId, WindowAttributes, WindowCloseCause,
    WindowEvent, WindowKind, WindowMode, WindowRequest,
};
use nsh_core::platform::{ColorScheme, Lifecycle};
use nsh_core::{
    Bounds, EdgeInsets, EventKind, EventPayload, NO_NATIVE_HEADER, NodeId, Point, Points, ROOT_ID,
    Size,
};
use nsh_engine::{CacheOptions, EngineConfig, EngineControl, HostChannel, LocalEngine};
use nsh_platform_ewokos::{
    EwokEnvironmentOptions, EwokTextEngine, ImageTable, InputController, KeyAction, PointerAction,
    Role, SourceImageCache, Surface, Surfaces, TouchAction, TreeSink, ViewTree, WireModifiers,
    ewokos_environment_full, paint_root, services as nsh_services, services::ServiceRequest,
    windows::DEFAULT_SIZE,
};
use serde_json::{Value, json};

use crate::desk_ffi::{
    DeskConn, EwokDeskEvent, EwokDisplayInfo, conn_flag, evt, gesture, input, klog_line, lifecycle,
    time_us, win_state,
};
use crate::services::{
    RuntimeAction, build_wm_windows_json, dispatch_service, display_info_json, display_scale,
};
use crate::surface_mgr::DeskSurfaceSlot;
use crate::tsx_loader::{LoadedApp, load_app};

/// Local IPC files used by CLI `/bin/nsh <app>` to delegate to the resident daemon.
pub const DAEMON_PID_PATH: &str = "/tmp/nsh.pid";
/// Append-only newline-delimited launch queue polled by `--daemon`.
pub const DAEMON_QUEUE_PATH: &str = "/tmp/nsh.queue";
/// Atomic live shell-switch handoff file polled by `--shell`.
pub const SHELL_SWITCH_PATH: &str = "/tmp/nsh.shell.switch";
/// Live per-app telemetry snapshot read by Task Manager (`/bin/taskmgr`).
pub const DAEMON_APPS_PATH: &str = "/tmp/nsh-apps.tsv";

fn points(size: (u32, u32)) -> Size<Points> {
    Size {
        width: Points(size.0 as f32),
        height: Points(size.1 as f32),
    }
}

fn bounds(x: i32, y: i32, w: i32, h: i32) -> Bounds<Points> {
    Bounds {
        origin: Point {
            x: Points(x as f32),
            y: Points(y as f32),
        },
        size: Size {
            width: Points(w.max(0) as f32),
            height: Points(h.max(0) as f32),
        },
    }
}

struct DirectoryAssets(PathBuf);

impl nsh_engine::Assets for DirectoryAssets {
    fn read(&self, uri: &str) -> Result<Vec<u8>, String> {
        let relative = uri
            .strip_prefix("asset:/")
            .ok_or_else(|| format!("not an asset URI: {uri}"))?;
        if !Path::new(relative)
            .components()
            .all(|part| matches!(part, Component::Normal(_)))
        {
            return Err(format!("invalid asset path: {uri}"));
        }
        let path = self.0.join(relative);
        fs::read(&path).map_err(|e| format!("{}: {e}", path.display()))
    }
}

/// Process isolation mode for `/bin/nsh`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RuntimeMode {
    /// Standalone single-app process (no daemon queue).
    Standalone,
    /// Legacy combined `--daemon` hosting shell + apps in one process.
    CombinedDaemon,
    /// Privileged `--shell` process (requests `SHELL | CAPTURE | INPUT_INJECT | WANT_TOUCH`,
    /// hosts the active shell from `/etc/desk/session.json`, delegates apps to `--app-daemon`).
    Shell,
    /// Unprivileged `--app-daemon` process (requests `WANT_TOUCH` only; owns `/tmp/nsh.queue`
    /// and hosts all user apps isolated from the privileged shell).
    AppDaemon,
}

impl RuntimeMode {
    /// Returns `true` for resident daemon modes that stay alive when empty.
    pub fn is_resident(self) -> bool {
        !matches!(self, RuntimeMode::Standalone)
    }

    /// Returns `true` if this runtime should request privileged `DESK_CONN_FLAG_SHELL` roles.
    pub fn is_privileged_shell(self) -> bool {
        matches!(self, RuntimeMode::Shell | RuntimeMode::CombinedDaemon)
    }

    /// Returns `true` if this runtime owns `/tmp/nsh.pid` and polls `/tmp/nsh.queue`.
    pub fn owns_launch_queue(self) -> bool {
        matches!(self, RuntimeMode::AppDaemon | RuntimeMode::CombinedDaemon)
    }
}

/// One isolated NSH app running inside the unified `MultiAppRuntime`.
pub struct AppInstance {
    /// Unique monotonic instance id inside the runtime.
    pub instance_id: u32,
    /// Logical app id (`nsh.json` `"id"`, passed to `deskd` as `app_id`).
    pub app_id: String,
    /// Whether this app declares `"role": "shell"` in `nsh.json`.
    pub is_shell: bool,
    /// Default window title for surfaces that omit one.
    pub title: String,
    /// Source path this app was loaded from (for logging/diagnostics).
    pub source_path: String,
    /// QuickJS + Taffy reactive engine for this app.
    engine: LocalEngine<EwokTextEngine>,
    /// Thread-safe handle for dispatching events and window size updates.
    control: EngineControl,
    /// Retained layout & style view tree.
    tree: Arc<Mutex<ViewTree>>,
    /// Channel woken whenever the engine or tree needs pumping.
    wake_rx: Receiver<()>,
    /// Incoming `ewok.*` service calls from this app's JS.
    services_rx: Receiver<ServiceRequest>,
    /// Host channel for emitting events (`ewok.connected`, `ewok.wm.windows`).
    host: HostChannel,
    /// Logical NSH `<Window>` surfaces.
    surfaces: Surfaces,
    /// Live `deskd` shm surfaces + windows keyed by NSH `sid`.
    slots: HashMap<u32, DeskSurfaceSlot>,
    /// Pending `ewok.window.background` specs for windows not opened yet.
    backgrounds: HashMap<String, Value>,
    /// Active native Subsurface worker control ids owned by this app instance.
    subsurfaces: Vec<String>,
    /// Optional app `assets/` provider (`asset:/...`).
    assets: Option<Arc<dyn nsh_engine::Assets>>,
    /// Pixel hit-testing & focus/hover/input controller.
    input: InputController,
    /// Whether this app subscribed to `ewok.wm.windows` pushes.
    wm_subscribed: bool,
    /// Filter (`0` = taskbar, `1` = all) for `wm.windows`.
    wm_filter: u32,
    /// Whether this app has opened at least one `<Window>` (`Window` v2 mode).
    had_windows: bool,
    /// Whether the app requested quit or closed all its windows.
    ended: bool,
    /// Latest NSH lifecycle state (`Active`, `Inactive`, `Background`).
    lifecycle: Lifecycle,
    /// Fallback root viewport size.
    viewport: (u32, u32),
    /// Logical window id currently being dragged via `ewok.window.startMove`.
    moving_win: Option<String>,
    /// Monotonic microsecond timestamp when this app instance started.
    started_us: u64,
    /// Cumulative active microseconds spent pumping/painting this app.
    cpu_us_total: u64,
}

impl AppInstance {
    fn start(
        instance_id: u32,
        source_path: &str,
        loaded: LoadedApp,
        text_engine: &EwokTextEngine,
        display: &EwokDisplayInfo,
        color_scheme: ColorScheme,
        accent_argb: u32,
        safe_area_px: [i32; 4],
        keyboard_height_px: i32,
        keyboard_duration_ms: u32,
    ) -> Result<Self, String> {
        let (wake_tx, wake_rx) = crossbeam_channel::unbounded::<()>();
        let wake: Arc<dyn Fn() + Send + Sync> = Arc::new(move || {
            let _ = wake_tx.send(());
        });

        let max_w = (display.safe_w.max(320) as u32).saturating_sub(48).max(320);
        let max_h = (display.safe_h.max(240) as u32).saturating_sub(96).max(240);
        let viewport = (
            1040u32.min(max_w).max(320),
            760u32.min(max_h).max(240),
        );
        let tree = Arc::new(Mutex::new(ViewTree::new(points(viewport))));
        let sink = TreeSink::new(tree.clone(), wake.clone());

        let (services_tx, services_rx) = crossbeam_channel::unbounded();
        let host = HostChannel::new();
        nsh_services::register(&host, &services_tx, &wake);

        let assets_dir = loaded.root_dir.join("assets");
        let assets: Option<Arc<dyn nsh_engine::Assets>> = if assets_dir.is_dir() {
            Some(Arc::new(DirectoryAssets(assets_dir)))
        } else {
            None
        };

        let data_dir = PathBuf::from(format!("/tmp/nsh-data/{}", loaded.app_id));
        let _ = fs::create_dir_all(&data_dir);

        let scale = display_scale(display);
        let is_shell = loaded.is_shell();
        let mut cfg = EngineConfig::new(loaded.bundle);
        cfg.viewport = points(viewport);
        cfg.environment = ewokos_environment_full(&EwokEnvironmentOptions {
            width: viewport.0,
            height: viewport.1,
            color_scheme,
            accent_argb,
            ui_scale: scale,
            idiom: None,
            safe_area_px,
            keyboard_height_px,
            keyboard_duration_ms,
            lifecycle: Lifecycle::Active,
        });
        cfg.header_heights = NO_NATIVE_HEADER;
        cfg.ui_sets = vec![nsh_base::registry()];
        cfg.cache = CacheOptions::off();
        cfg.data_dir = Some(data_dir);
        cfg.assets = assets.clone();
        cfg.host = host.clone();

        let mut engine = LocalEngine::start(cfg, text_engine.clone(), sink)
            .ok_or_else(|| format!("LocalEngine::start failed for {}", loaded.app_id))?;
        engine.set_wake(wake);
        let control = engine.control();

        let mut inst = Self {
            instance_id,
            app_id: loaded.app_id,
            is_shell,
            title: loaded.title,
            source_path: source_path.to_string(),
            engine,
            control,
            tree,
            wake_rx,
            services_rx,
            host,
            surfaces: Surfaces::default(),
            slots: HashMap::new(),
            backgrounds: HashMap::new(),
            subsurfaces: Vec::new(),
            assets,
            input: InputController::new(),
            wm_subscribed: false,
            wm_filter: 0,
            had_windows: false,
            ended: false,
            lifecycle: Lifecycle::Active,
            viewport,
            moving_win: None,
            started_us: time_us(),
            cpu_us_total: 0,
        };

        // Provide display geometry + emit `ewok.connected` after initial mount so
        // `host.on("ewok.connected", ...)` handlers are already registered.
        inst.sync_display(display);
        let _ = inst.pump();
        inst.emit_connected(display);
        let _ = inst.pump();
        Ok(inst)
    }

    fn sync_display(&self, display: &EwokDisplayInfo) {
        let s = display_scale(display);
        let lw = (display.width as f32 / s).round().max(1.0) as i32;
        let lh = (display.height as f32 / s).round().max(1.0) as i32;
        let sx = (display.safe_x as f32 / s).round() as i32;
        let sy = (display.safe_y as f32 / s).round() as i32;
        let sw = (display.safe_w as f32 / s).round().max(1.0) as i32;
        let sh = (display.safe_h as f32 / s).round().max(1.0) as i32;
        self.control.set_displays(vec![Display::new(
            DisplayId(1),
            bounds(0, 0, lw, lh),
            bounds(sx, sy, sw, sh),
            true,
        )]);
    }

    fn emit_connected(&self, display: &EwokDisplayInfo) {
        let s = display_scale(display);
        let lw = (self.viewport.0 as f32 / s).round().max(1.0) as u32;
        let lh = (self.viewport.1 as f32 / s).round().max(1.0) as u32;
        let _ = self.host.send(
            "ewok.connected",
            json!({
                "width": lw,
                "height": lh,
                "scale": s,
                "physicalWidth": self.viewport.0,
                "physicalHeight": self.viewport.1,
                "display": display_info_json(display),
            }),
        );
    }

    fn emit_window_resized(&self, display: &EwokDisplayInfo, phys_w: u32, phys_h: u32) {
        let s = display_scale(display);
        let lw = (phys_w as f32 / s).round().max(1.0) as u32;
        let lh = (phys_h as f32 / s).round().max(1.0) as u32;
        let _ = self.host.send(
            "ewok.window.resized",
            json!({
                "width": lw,
                "height": lh,
                "physicalWidth": phys_w,
                "physicalHeight": phys_h,
                "scale": s,
            }),
        );
    }

    fn pump(&mut self) -> Option<Instant> {
        while self.wake_rx.try_recv().is_ok() {}
        let frame_requested = {
            let mut t = self.tree.lock().unwrap();
            t.sync_root_sizes(&self.control);
            std::mem::take(&mut t.frame_requested)
        };
        if frame_requested {
            self.control.frame();
        }
        let deadline = self.engine.pump();
        let new_roots = {
            let mut t = self.tree.lock().unwrap();
            let pending = !t.pending_root_sizes.is_empty();
            t.sync_root_sizes(&self.control);
            pending
        };
        if new_roots {
            let _ = self.engine.pump();
        }
        deadline
    }

    fn mark_dirty(&self) {
        if let Ok(mut t) = self.tree.lock() {
            t.mark_all_dirty();
        }
    }

    fn mark_root_dirty(&self, root: NodeId) {
        if let Ok(mut t) = self.tree.lock() {
            t.mark_root_dirty(root);
        }
    }

    /// Synchronizes visibility of all native Subsurface workers owned by this app
    /// (pauses GPU/CPU rendering when minimized or hidden, resumes on restore).
    fn sync_subsurfaces_visibility(&self, visible: bool) {
        if self.subsurfaces.is_empty() {
            return;
        }
        let cmd = if visible { "visible 1" } else { "visible 0" };
        for ctl_id in &self.subsurfaces {
            let _ = crate::services::send_subsurface_cmd(ctl_id, cmd);
        }
    }

    fn report_window(&self, root: NodeId, event: WindowEvent) {
        self.control.dispatch_event(
            root,
            EventKind::Window,
            EventPayload::Window(Box::new(event)),
        );
    }

    fn apply_window_commands(
        &mut self,
        desk: &DeskConn,
        display: &EwokDisplayInfo,
        win_index: &mut HashMap<i32, (u32, u32)>,
    ) -> bool {
        let (commands, closed) = {
            let mut t = self.tree.lock().unwrap();
            (
                std::mem::take(&mut t.window_commands),
                std::mem::take(&mut t.closed_windows),
            )
        };

        let mut reported = false;
        for (root, cmd) in commands {
            reported |= self.handle_window_command(desk, display, win_index, root, cmd);
        }

        for root in closed {
            if let Some(surface) = self.surfaces.remove(root) {
                self.destroy_slot(desk, win_index, surface.sid);
                self.mark_dirty();
            }
        }

        // If the app opened any explicit `<Window>` after an implicit root slot
        // existed, drop the implicit root slot so no stray blank window appears.
        if self.had_windows && self.surfaces.by_root(ROOT_ID).is_some()
            && let Some(s) = self.surfaces.remove(ROOT_ID)
        {
            self.destroy_slot(desk, win_index, s.sid);
        }

        if self.had_windows && self.surfaces.is_empty() && self.slots.is_empty() {
            // All windows closed; let the daemon reclaim this app.
            self.ended = true;
        }

        reported
    }

    fn create_implicit_root_window(
        &mut self,
        desk: &DeskConn,
        win_index: &mut HashMap<i32, (u32, u32)>,
    ) {
        let mut attrs = WindowAttributes::default();
        attrs.title = Some(self.title.clone());
        let mut surface = Surface {
            sid: 0,
            root: ROOT_ID,
            id: "main".to_string(),
            default_title: self.title.clone(),
            parent: None,
            kind: WindowKind::Normal,
            attributes: attrs,
            position: None,
            centered: false,
            size: self.viewport,
            visible: true,
            background: self.backgrounds.get("main").cloned(),
            last_frame: None,
        };
        if let Some(slot) = DeskSurfaceSlot::create(desk, &surface, &self.app_id, 1.0) {
            let win_id = slot.conf.win_id;
            let actual = (slot.conf.w.max(1) as u32, slot.conf.h.max(1) as u32);
            if actual != self.viewport {
                self.viewport = actual;
                surface.size = actual;
                self.control.resize(points(actual));
                if let Ok(mut t) = self.tree.lock() {
                    t.set_viewport(points(actual));
                }
            }
            win_index.insert(win_id, (self.instance_id, 0));
            self.slots.insert(0, slot);
            self.surfaces.insert(surface);
            self.mark_dirty();
        }
    }

    fn handle_window_command(
        &mut self,
        desk: &DeskConn,
        display: &EwokDisplayInfo,
        win_index: &mut HashMap<i32, (u32, u32)>,
        root: NodeId,
        cmd: DesktopCommand,
    ) -> bool {
        let scale = display_scale(display);
        let logical_disp = (
            (display.width as f32 / scale).round().max(1.0) as u32,
            (display.height as f32 / scale).round().max(1.0) as u32,
        );
        let safe = [display.safe_x, display.safe_y, display.safe_w, display.safe_h];

        match cmd {
            DesktopCommand::OpenWindow(open) if root != ROOT_ID => {
                if self.surfaces.by_root(root).is_some() {
                    return false;
                }
                let role = Role::of_window(open.options.kind, &open.options.attributes);
                let main = role.can_be_main() && !self.surfaces.has_main();
                let (sid, fallback) = if main {
                    (
                        0,
                        (
                            (self.viewport.0 as f32 / scale).round().max(1.0) as u32,
                            (self.viewport.1 as f32 / scale).round().max(1.0) as u32,
                        ),
                    )
                } else {
                    (self.surfaces.next_sid(), DEFAULT_SIZE)
                };
                let mut surface = Surface::open(sid, root, &open, Some(logical_disp), fallback);
                if role == Role::Desktop {
                    surface.size = (display.width.max(1), display.height.max(1));
                } else {
                    surface.size = (
                        scale_len_snapped(surface.size.0 as f32, scale, display.width),
                        scale_len_snapped(surface.size.1 as f32, scale, display.height),
                    );
                }
                if surface.centered {
                    surface.recenter_in(safe);
                } else if let Some((lx, ly)) = surface.position {
                    surface.position = Some((
                        (lx as f32 * scale).round() as i32,
                        (ly as f32 * scale).round() as i32,
                    ));
                }
                if main {
                    if !surface.centered && role != Role::Widget {
                        surface.position = None;
                    }
                    surface.default_title = self.title.clone();
                }
                surface.background = self.backgrounds.get(&surface.id).cloned();

                // Remove any implicit root placeholder if the app opened an explicit main window.
                if main && self.slots.contains_key(&0) {
                    self.destroy_slot(desk, win_index, 0);
                    self.surfaces.remove(ROOT_ID);
                }

                if let Some(slot) = DeskSurfaceSlot::create(desk, &surface, &self.app_id, scale) {
                    let win_id = slot.conf.win_id;
                    let w = slot.conf.w.max(1) as u32;
                    let h = slot.conf.h.max(1) as u32;
                    if (w, h) != surface.size {
                        surface.size = (w, h);
                    }
                    win_index.insert(win_id, (self.instance_id, sid));
                    self.slots.insert(sid, slot);
                }

                self.control
                    .set_root_size(root, points(surface.size), EdgeInsets::default());
                let main_sz = if main { Some(surface.size) } else { None };
                self.surfaces.insert(surface);
                self.had_windows = true;
                self.mark_dirty();
                if let Some((mw, mh)) = main_sz {
                    self.emit_window_resized(display, mw, mh);
                }
            }
            DesktopCommand::SetAttributes(attrs) if root == ROOT_ID => {
                if let Some(title) = attrs.title.as_deref()
                    && let Some(slot) = self.slots.get_mut(&0)
                {
                    desk.set_title(slot.conf.win_id, title);
                }
            }
            DesktopCommand::SetAttributes(attrs) => {
                if let Some(surface) = self.surfaces.by_root(root) {
                    surface.attributes.merge(&attrs);
                    let sid = surface.sid;
                    let surface_clone = surface.clone();
                    if let Some(slot) = self.slots.get_mut(&sid) {
                        slot.sync_from_surface(desk, &surface_clone, None, false);
                    }
                }
            }
            DesktopCommand::Request(req) if root != ROOT_ID => {
                return self.handle_window_request(desk, display, win_index, root, req);
            }
            DesktopCommand::Request(WindowRequest::Close) | DesktopCommand::Quit => {
                self.ended = true;
            }
            _ => {}
        }
        false
    }

    fn handle_window_request(
        &mut self,
        desk: &DeskConn,
        display: &EwokDisplayInfo,
        _win_index: &mut HashMap<i32, (u32, u32)>,
        root: NodeId,
        request: WindowRequest,
    ) -> bool {
        if matches!(request, WindowRequest::Close) {
            return self.close_window(desk, root, WindowCloseCause::ClosePress);
        }
        let scale = display_scale(display);
        let safe = [display.safe_x, display.safe_y, display.safe_w, display.safe_h];
        let Some(surface) = self.surfaces.by_root(root) else {
            return false;
        };
        let old_size = surface.size;
        let mut extra_state: Option<u32> = None;
        let mut raise = false;

        match request {
            WindowRequest::Show => {
                if !surface.visible && surface.centered {
                    surface.recenter_in(safe);
                }
                surface.visible = true;
            }
            WindowRequest::Focus => {
                if !surface.visible && surface.centered {
                    surface.recenter_in(safe);
                }
                surface.visible = true;
                raise = true;
            }
            WindowRequest::Hide => {
                surface.visible = false;
            }
            WindowRequest::Minimize => extra_state = Some(win_state::MINIMIZED),
            WindowRequest::Restore => extra_state = Some(win_state::NORMAL),
            WindowRequest::SetMode(mode) => {
                extra_state = Some(match mode {
                    WindowMode::Maximized => win_state::MAXIMIZED,
                    WindowMode::FullScreen => win_state::FULLSCREEN,
                    _ => win_state::NORMAL,
                });
            }
            WindowRequest::SetBounds(frame) => {
                let (mut x, mut y) = surface.position.unwrap_or_default();
                x = frame.x.map_or(x, |v| (v.0 * scale).round() as i32);
                y = frame.y.map_or(y, |v| (v.0 * scale).round() as i32);
                if frame.x.is_some() || frame.y.is_some() {
                    surface.position = Some((x, y));
                }
                surface.size = (
                    frame.width.map_or(old_size.0, |w| {
                        scale_len_snapped(w.0, scale, display.width)
                    }),
                    frame.height.map_or(old_size.1, |h| {
                        scale_len_snapped(h.0, scale, display.height)
                    }),
                );
            }
            WindowRequest::SetContentSize { width, height } => {
                surface.size = (
                    width.map_or(old_size.0, |w| {
                        scale_len_snapped(w.0, scale, display.width)
                    }),
                    height.map_or(old_size.1, |h| {
                        scale_len_snapped(h.0, scale, display.height)
                    }),
                );
            }
            WindowRequest::Center { .. } => {
                surface.centered = true;
                surface.recenter_in(safe);
            }
            _ => return false,
        }

        let new_size = surface.size;
        let sid = surface.sid;
        let vis_now = surface.visible;
        let surface_clone = surface.clone();
        if new_size != old_size {
            self.control
                .set_root_size(root, points(new_size), EdgeInsets::default());
        }
        if let Some(slot) = self.slots.get_mut(&sid) {
            slot.sync_from_surface(desk, &surface_clone, extra_state, raise);
            if new_size != old_size {
                slot.invalidate_frame();
            }
        }
        if extra_state == Some(win_state::MINIMIZED) || !vis_now {
            self.sync_subsurfaces_visibility(false);
        } else if matches!(
            extra_state,
            Some(win_state::NORMAL | win_state::MAXIMIZED | win_state::FULLSCREEN)
        ) || vis_now
        {
            self.sync_subsurfaces_visibility(true);
        }
        self.mark_root_dirty(root);
        false
    }

    fn close_window(
        &mut self,
        desk: &DeskConn,
        root: NodeId,
        cause: WindowCloseCause,
    ) -> bool {
        let mut closing = vec![(root, cause)];
        let mut reported = false;
        while let Some((r, c)) = closing.pop() {
            let Some(surface) = self.surfaces.by_root(r) else {
                continue;
            };
            if !surface.visible {
                continue;
            }
            surface.visible = false;
            let sid = surface.sid;
            let surface_clone = surface.clone();
            if let Some(slot) = self.slots.get_mut(&sid) {
                slot.sync_from_surface(desk, &surface_clone, None, false);
            }
            self.report_window(r, WindowEvent::Closed { cause: c });
            reported = true;
            closing.extend(
                self.surfaces
                    .iter_mut()
                    .filter(|s| s.parent == Some(r))
                    .map(|s| (s.root, WindowCloseCause::ParentClose)),
            );
        }
        reported
    }

    fn on_close_press(&mut self, desk: &DeskConn, sid: u32) {
        if !self.had_windows && sid == 0 {
            self.ended = true;
            return;
        }
        let Some(surface) = self.surfaces.by_sid(sid) else {
            return;
        };
        let (root, closes) = (surface.root, surface.closes_on_press());
        self.report_window(
            root,
            WindowEvent::ClosePress {
                reason: CloseReason::CloseButton,
            },
        );
        if closes {
            self.close_window(desk, root, WindowCloseCause::ClosePress);
        }
    }

    fn on_blur(&mut self, desk: &DeskConn, sid: u32) {
        if let Some(surface) = self.surfaces.by_sid(sid)
            && surface.closes_on_blur()
        {
            let root = surface.root;
            self.close_window(desk, root, WindowCloseCause::Blur);
        }
    }

    fn paint_and_flush(
        &mut self,
        desk: &DeskConn,
        text_engine: &EwokTextEngine,
        source_images: &mut SourceImageCache,
        images: &mut ImageTable,
        win_index: &mut HashMap<i32, (u32, u32)>,
    ) {
        let (dirty_all, dirty_roots) = {
            let mut t = self.tree.lock().unwrap();
            t.take_dirty_roots()
        };

        // Single-root apps (no `<Window>`, e.g. `hello`) get an implicit main
        // window only once painting `ROOT_ID` actually produces visual ops.
        if !self.had_windows && !self.slots.contains_key(&0) {
            let has_ops = {
                let t = self.tree.lock().unwrap();
                let frame = paint_root(
                    &t,
                    ROOT_ID,
                    (self.viewport.0 as f32, self.viewport.1 as f32),
                    false,
                    text_engine,
                    self.assets.as_deref(),
                    source_images,
                    images,
                );
                !frame.ops.is_empty()
            };
            if has_ops {
                self.create_implicit_root_window(desk, win_index);
            }
        }

        let any_unpainted = self.slots.values().any(|s| s.shown && !s.has_frame());
        if dirty_all || !dirty_roots.is_empty() || any_unpainted {
            let t = self.tree.lock().unwrap();
            let assets = self.assets.as_deref();
            for surface in self.surfaces.iter_mut() {
                if !surface.visible {
                    continue;
                }
                let Some(slot) = self.slots.get_mut(&surface.sid) else {
                    continue;
                };
                if !dirty_all && !dirty_roots.contains(&surface.root) && slot.has_frame() {
                    continue;
                }
                let size = (surface.size.0 as f32, surface.size.1 as f32);
                let frame = paint_root(
                    &t,
                    surface.root,
                    size,
                    surface.transparent(),
                    text_engine,
                    assets,
                    source_images,
                    images,
                );
                // Guard against flashing a visible transparent window to empty
                // alpha pixels mid reactive-subtree teardown/rebuild (e.g.
                // theme switch). Desktop wallpaper windows may legitimately
                // have empty ops when the title overlay is hidden.
                if surface.transparent()
                    && frame.ops.is_empty()
                    && slot.has_frame()
                    && surface.id != "desktop"
                {
                    continue;
                }
                slot.update_frame(frame);
            }
        }

        for slot in self.slots.values_mut() {
            slot.flush(desk, images);
        }
    }

    fn set_surface_background(
        &mut self,
        desk: &DeskConn,
        images: &ImageTable,
        window_id: &str,
        spec: Option<Value>,
    ) {
        match &spec {
            Some(v) => {
                self.backgrounds.insert(window_id.to_string(), v.clone());
            }
            None => {
                self.backgrounds.remove(window_id);
            }
        }
        let mut target_sid = None;
        for s in self.surfaces.iter_mut() {
            if s.id == window_id {
                s.background = spec.clone();
                target_sid = Some(s.sid);
                break;
            }
        }
        if let Some(sid) = target_sid
            && let Some(slot) = self.slots.get_mut(&sid)
        {
            match spec.as_ref().and_then(|v| {
                let p = v.get("path").and_then(Value::as_str)?;
                let f = v.get("fit").and_then(Value::as_str).unwrap_or("cover");
                Some((p, f))
            }) {
                Some((p, f)) => slot.set_background(p, f),
                None => slot.clear_background(),
            }
            slot.flush(desk, images);
        }
    }

    fn destroy_slot(
        &mut self,
        desk: &DeskConn,
        win_index: &mut HashMap<i32, (u32, u32)>,
        sid: u32,
    ) {
        if let Some(slot) = self.slots.remove(&sid) {
            win_index.remove(&slot.conf.win_id);
            slot.destroy(desk);
        }
    }

    fn destroy_all(&mut self, desk: &DeskConn, win_index: &mut HashMap<i32, (u32, u32)>) {
        for ctl_id in self.subsurfaces.drain(..) {
            crate::services::cleanup_subsurface(&ctl_id);
        }
        let sids: Vec<u32> = self.slots.keys().copied().collect();
        for sid in sids {
            self.destroy_slot(desk, win_index, sid);
        }
    }

    fn primary_desk_win_id(&self) -> i32 {
        if let Some(slot) = self.slots.get(&0)
            && slot.conf.win_id > 0
        {
            return slot.conf.win_id;
        }
        self.slots
            .values()
            .find_map(|s| (s.conf.win_id > 0).then_some(s.conf.win_id))
            .unwrap_or(0)
    }

    fn desk_win_id_for_name(&mut self, name: &str) -> i32 {
        for s in self.surfaces.iter_mut() {
            if s.id == name
                && let Some(slot) = self.slots.get(&s.sid)
                && slot.conf.win_id > 0
            {
                return slot.conf.win_id;
            }
        }
        0
    }

    fn find_sibling_at(&self, exclude_sid: u32, gx: i32, gy: i32) -> Option<(u32, i32, i32)> {
        let mut best: Option<(u8, u32, i32, i32)> = None;
        for (&sid, slot) in &self.slots {
            if sid == exclude_sid || !slot.shown {
                continue;
            }
            let lx = gx - slot.conf.x;
            let ly = gy - slot.conf.y;
            if lx >= 0 && ly >= 0 && lx < slot.conf.w && ly < slot.conf.h {
                let layer = role_layer(slot.role);
                if best.is_none_or(|(best_layer, _, _, _)| layer > best_layer) {
                    best = Some((layer, sid, lx, ly));
                }
            }
        }
        best.map(|(_, sid, lx, ly)| (sid, lx, ly))
    }

    /// Formats one TSV telemetry record for `/tmp/nsh-apps.tsv` consumed by `/bin/taskmgr`.
    fn telemetry_line(&self, host_pid: u32, now_us: u64) -> String {
        let mut shm_bytes: u64 = 0;
        let mut bg_bytes: u64 = 0;
        let mut primary_win: i32 = 0;
        let mut fallback_win: i32 = 0;
        let mut surfaces: u32 = 0;
        for slot in self.slots.values() {
            surfaces += 1;
            shm_bytes = shm_bytes.saturating_add(slot.shm_bytes());
            bg_bytes = bg_bytes.saturating_add(slot.bg_bytes());
            if fallback_win == 0 && slot.conf.win_id > 0 {
                fallback_win = slot.conf.win_id;
            }
            if primary_win == 0
                && slot.conf.win_id > 0
                && matches!(slot.role, Role::Normal | Role::Dialog)
            {
                primary_win = slot.conf.win_id;
            }
        }
        let win_id = if primary_win != 0 { primary_win } else { fallback_win };
        // Per-instance isolated QuickJS VM + Taffy/ViewTree baseline (~1.5 MB) plus exact wallpaper/bg buffers.
        let heap_bytes = bg_bytes.saturating_add(1_536_000);
        let uptime_sec = now_us.saturating_sub(self.started_us) / 1_000_000;
        let clean = |s: &str| s.replace(['\t', '\n', '\r'], " ");
        format!(
            "{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\n",
            self.instance_id,
            host_pid,
            clean(&self.app_id),
            clean(&self.title),
            clean(&self.source_path),
            win_id,
            shm_bytes,
            heap_bytes,
            surfaces,
            uptime_sec,
            self.cpu_us_total,
        )
    }
}

/// Unified pure-EwokOS multi-app NSH runtime owning one `/dev/desk` connection
/// and one shared TrueType font engine.
pub struct MultiAppRuntime {
    desk: DeskConn,
    display: EwokDisplayInfo,
    text_engine: EwokTextEngine,
    /// Shared bounded source-image decode cache across all in-process apps (12 MiB cap).
    source_images: SourceImageCache,
    /// Shared bounded ARGB strip & fitted-image cache across all in-process apps (10 MiB cap).
    images: ImageTable,
    apps: Vec<AppInstance>,
    /// Fast `deskd win_id -> (instance_id, sid)` lookup table.
    win_index: HashMap<i32, (u32, u32)>,
    next_instance_id: u32,
    mode: RuntimeMode,
    color_scheme: ColorScheme,
    accent_argb: u32,
    safe_area_px: [i32; 4],
    keyboard_height_px: i32,
    keyboard_duration_ms: u32,
    last_wm_push_us: u64,
    last_telemetry_us: u64,
    wm_dirty: bool,
    /// Most recent `ewok.settings.changed` payload replayed to newly launched
    /// apps so windows opened after a live theme switch always match instantly.
    last_settings: Option<Value>,
}

impl MultiAppRuntime {
    /// Connects to `/dev/desk`, queries primary display, and loads the shared font once.
    pub fn new(mode: RuntimeMode) -> Result<Self, String> {
        let flags = if mode.is_privileged_shell() {
            conn_flag::SHELL
                | conn_flag::CAPTURE
                | conn_flag::INPUT_INJECT
                | conn_flag::WANT_TOUCH
        } else {
            conn_flag::WANT_TOUCH
        };
        let desk = DeskConn::connect_ex("/dev/desk", flags)
            .ok_or_else(|| "failed to connect to /dev/desk".to_string())?;
        let display = desk.display(0).unwrap_or(EwokDisplayInfo {
            index: 0,
            width: 1280,
            height: 720,
            scale: 1000,
            refresh_hz: 60,
            rotation: 0,
            shape_type: 0,
            shape_radius: 0,
            safe_x: 0,
            safe_y: 0,
            safe_w: 1280,
            safe_h: 720,
        });
        let (color_scheme, accent_argb) = match desk.get_theme() {
            Some((_, scheme, accent, _)) => (
                if scheme == 1 {
                    ColorScheme::Dark
                } else {
                    ColorScheme::Light
                },
                accent,
            ),
            None => (ColorScheme::Dark, 0),
        };

        let text_engine = load_shared_font();
        klog_line(&format!(
            "nsh: runtime ready ({}x{}@{:.2}x, safe={}x{}@{},{}, mode={:?})",
            display.width,
            display.height,
            display_scale(&display),
            display.safe_w,
            display.safe_h,
            display.safe_x,
            display.safe_y,
            mode
        ));

        if mode.owns_launch_queue() {
            let _ = fs::write(DAEMON_PID_PATH, format!("{}\n", std::process::id()));
            let _ = fs::write(DAEMON_QUEUE_PATH, "");
            let _ = fs::write(DAEMON_APPS_PATH, "");
        }

        Ok(Self {
            desk,
            display,
            text_engine,
            source_images: SourceImageCache::with_limits(48, 12 * 1024 * 1024),
            images: ImageTable::with_limits(384, 10 * 1024 * 1024),
            apps: Vec::new(),
            win_index: HashMap::new(),
            next_instance_id: 1,
            mode,
            color_scheme,
            accent_argb,
            safe_area_px: [0, 0, 0, 0],
            keyboard_height_px: 0,
            keyboard_duration_ms: 0,
            last_wm_push_us: 0,
            last_telemetry_us: 0,
            wm_dirty: false,
            last_settings: None,
        })
    }

    /// Writes `/tmp/nsh-apps.tsv` so Task Manager can inspect every in-process NSH app.
    fn write_apps_telemetry(&mut self) {
        if !self.mode.owns_launch_queue() {
            return;
        }
        let host_pid = std::process::id();
        let now = time_us();
        let mut out = String::with_capacity(self.apps.len() * 128);
        for app in &self.apps {
            out.push_str(&app.telemetry_line(host_pid, now));
        }
        let _ = fs::write(DAEMON_APPS_PATH, out);
        self.last_telemetry_us = now;
    }

    /// Loads and starts an NSH app in-process inside this runtime.
    pub fn launch_app(&mut self, target: &str, app_id: Option<&str>) -> Result<u32, String> {
        let t0 = time_us();
        let loaded = load_app(target, app_id)?;
        let id = self.next_instance_id;
        self.next_instance_id += 1;
        let name = loaded.app_id.clone();

        let mut inst = AppInstance::start(
            id,
            target,
            loaded,
            &self.text_engine,
            &self.display,
            self.color_scheme,
            self.accent_argb,
            self.safe_area_px,
            self.keyboard_height_px,
            self.keyboard_duration_ms,
        )?;
        inst.apply_window_commands(&self.desk, &self.display, &mut self.win_index);
        if let Some(ref settings) = self.last_settings {
            let _ = inst.host.send("ewok.settings.changed", settings.clone());
            let _ = inst.pump();
            inst.apply_window_commands(&self.desk, &self.display, &mut self.win_index);
        }
        inst.paint_and_flush(
            &self.desk,
            &self.text_engine,
            &mut self.source_images,
            &mut self.images,
            &mut self.win_index,
        );

        let dt_us = time_us().saturating_sub(t0);
        inst.cpu_us_total = inst.cpu_us_total.saturating_add(dt_us);
        let dt_ms = dt_us / 1000;
        klog_line(&format!(
            "nsh: launched '{name}' from {target} in-process (inst={id}, {dt_ms} ms, active_apps={})",
            self.apps.len() + 1
        ));
        self.apps.push(inst);
        self.write_apps_telemetry();
        Ok(id)
    }

    /// Runs the unified cooperative event loop until all apps exit (or forever in `--daemon` mode).
    pub fn run(&mut self) {
        let mut last_queue_check_us = time_us();
        let mut last_shell_check_us = last_queue_check_us;

        loop {
            // 1. Drain pending `ewok.*` service calls across all apps.
            self.serve_all_services();

            // 2. Pump engines, apply window commands, paint & flush dirty surfaces.
            let mut next_wakeup: Option<Instant> = None;
            for app in &mut self.apps {
                let t0 = time_us();
                if let Some(dl) = app.pump() {
                    next_wakeup = Some(match next_wakeup {
                        Some(cur) => cur.min(dl),
                        None => dl,
                    });
                }
                if app.apply_window_commands(&self.desk, &self.display, &mut self.win_index) {
                    let _ = app.pump();
                    app.apply_window_commands(&self.desk, &self.display, &mut self.win_index);
                }
                app.paint_and_flush(
                    &self.desk,
                    &self.text_engine,
                    &mut self.source_images,
                    &mut self.images,
                    &mut self.win_index,
                );
                let dt = time_us().saturating_sub(t0);
                app.cpu_us_total = app.cpu_us_total.saturating_add(dt);
            }

            // 2b. Tick live `CAPTURE_FRAME` preview overlays (zero-overhead when unused).
            let mut capture_wait_ms: Option<i32> = None;
            let now_cap = time_us();
            for app in &mut self.apps {
                for slot in app.slots.values_mut() {
                    if !slot.shown {
                        continue;
                    }
                    let Some(ref mut cp) = slot.capture_preview else {
                        continue;
                    };
                    let iv_ms = (cp.interval_us / 1000).clamp(8, 100) as i32;
                    let due = now_cap.saturating_sub(cp.last_us) >= cp.interval_us;
                    if due {
                        cp.last_us = now_cap;
                    }
                    if due {
                        slot.dirty = true;
                        slot.flush(&self.desk, &self.images);
                    }
                    capture_wait_ms = Some(capture_wait_ms.map_or(iv_ms, |c| c.min(iv_ms)));
                }
            }

            // 3. Push throttled `ewok.wm.windows` updates to subscribed apps.
            if self.wm_dirty {
                let now = time_us();
                if now.saturating_sub(self.last_wm_push_us) >= 50_000 {
                    self.push_wm_windows();
                    self.last_wm_push_us = now;
                    self.wm_dirty = false;
                }
            }

            // 4. Reap ended apps cleanly to free their JS VM & shm memory.
            let reaped = self.reap_ended_apps();
            if reaped {
                self.write_apps_telemetry();
            }
            if !self.mode.is_resident() && self.apps.is_empty() {
                klog_line("nsh: all apps exited, shutting down");
                break;
            }

            // 5. Poll `/tmp/nsh.queue` (AppDaemon) and `/tmp/nsh.shell.switch` (Shell)
            // using independent clocks so CombinedDaemon never starves either queue.
            let now_poll = time_us();
            if self.mode.owns_launch_queue() {
                if now_poll.saturating_sub(last_queue_check_us) >= 120_000 {
                    last_queue_check_us = now_poll;
                    self.poll_launch_queue();
                }
                if now_poll.saturating_sub(self.last_telemetry_us) >= 1_000_000 {
                    self.write_apps_telemetry();
                }
            }
            if self.mode.is_privileged_shell()
                && now_poll.saturating_sub(last_shell_check_us) >= 200_000
            {
                last_shell_check_us = now_poll;
                self.poll_shell_switch();
            }

            // 6. Wait for the next `deskd` event (bounded by timer wakeup or IPC poll).
            let mut wait_ms = if self.wm_dirty {
                50
            } else if self.mode.owns_launch_queue() {
                100
            } else {
                250
            };
            if let Some(c_ms) = capture_wait_ms {
                wait_ms = wait_ms.min(c_ms);
            }
            if let Some(dl) = next_wakeup {
                let rem = dl.saturating_duration_since(Instant::now());
                let rem_ms = rem.as_millis().min(i32::MAX as u128) as i32;
                wait_ms = wait_ms.min(rem_ms.max(1));
            }
            if self.any_pending_wake() {
                wait_ms = 0;
            }

            if let Some(first_ev) = self.desk.wait_event(wait_ms) {
                self.handle_desk_event(first_ev);
                while let Some(ev) = self.desk.peek_event() {
                    self.handle_desk_event(ev);
                }
                if self.mode.is_privileged_shell() {
                    last_shell_check_us = time_us();
                    self.poll_shell_switch();
                }
            }
        }

        for app in &mut self.apps {
            app.destroy_all(&self.desk, &mut self.win_index);
        }
        if self.mode.owns_launch_queue() {
            let _ = fs::remove_file(DAEMON_PID_PATH);
        }
    }

    fn any_pending_wake(&self) -> bool {
        self.apps
            .iter()
            .any(|a| !a.wake_rx.is_empty() || !a.services_rx.is_empty())
    }

    fn serve_all_services(&mut self) {
        let mut pending_launches: Vec<(String, Option<String>)> = Vec::new();
        let mut pending_shell_switch: Option<String> = None;
        let mut bg_updates: Vec<(usize, String, Option<Value>)> = Vec::new();
        let mut broadcasts: Vec<(String, Value)> = Vec::new();
        let mut refresh_display = false;

        for (idx, app) in self.apps.iter_mut().enumerate() {
            let caller_win_id = app.primary_desk_win_id();
            let caller_inst_id = app.instance_id;
            while let Ok(req) = app.services_rx.try_recv() {
                let target_win_id = match req.call.data().get("window").and_then(Value::as_str) {
                    Some(name) if !name.is_empty() => app.desk_win_id_for_name(name),
                    _ => caller_win_id,
                };
                let outcome = dispatch_service(
                    &self.desk,
                    &self.display,
                    target_win_id,
                    caller_inst_id,
                    &req,
                );
                if matches!(req.name, "window.startMove" | "window.startResize")
                    && outcome
                        .reply
                        .as_ref()
                        .ok()
                        .and_then(|v| v.get("ok"))
                        .and_then(Value::as_bool)
                        .unwrap_or(false)
                {
                    if req.name == "window.startMove" {
                        let win_name = req
                            .call
                            .data()
                            .get("window")
                            .and_then(Value::as_str)
                            .filter(|s| !s.is_empty())
                            .map(str::to_string)
                            .or_else(|| {
                                app.surfaces
                                    .iter_mut()
                                    .find(|s| s.sid == 0 && !s.id.is_empty())
                                    .map(|s| s.id.clone())
                            });
                        app.moving_win = win_name;
                    }
                    if let Ok(mut t) = app.tree.lock() {
                        app.input.cancel_press(&mut t, &app.control);
                    }
                }
                req.call.reply(outcome.reply);

                if let Some(action) = outcome.action {
                    match action {
                        RuntimeAction::LaunchNshApp { target, app_id } => {
                            pending_launches.push((target, app_id));
                        }
                        RuntimeAction::SetWmSubscribe { enabled, filter } => {
                            app.wm_subscribed = enabled;
                            app.wm_filter = filter;
                        }
                        RuntimeAction::SetSurfaceBackground { window_id, spec } => {
                            bg_updates.push((idx, window_id, spec));
                        }
                        RuntimeAction::TrackSubsurface { ctl_id } => {
                            if !app.subsurfaces.contains(&ctl_id) {
                                app.subsurfaces.push(ctl_id);
                            }
                        }
                        RuntimeAction::UntrackSubsurface { ctl_id } => {
                            app.subsurfaces.retain(|s| s != &ctl_id);
                        }
                        RuntimeAction::BroadcastEvent { name, payload } => {
                            broadcasts.push((name, payload));
                        }
                        RuntimeAction::SetCapturePreview { preview } => {
                            let clearing = preview.is_none();
                            if let Some(slot) = app.slots.values_mut().next() {
                                slot.capture_preview = preview;
                                slot.dirty = true;
                            }
                            if clearing {
                                crate::desk_ffi::release_capture_shm();
                            }
                        }
                        RuntimeAction::RefreshDisplay => {
                            refresh_display = true;
                        }
                        RuntimeAction::SwitchShell { shell } => {
                            pending_shell_switch = Some(shell);
                        }
                    }
                }
            }
        }

        if refresh_display {
            self.refresh_display();
        }

        for (name, payload) in broadcasts {
            if name == "ewok.settings.changed" {
                match (&mut self.last_settings, &payload) {
                    (Some(Value::Object(dst)), Value::Object(src)) => {
                        for (k, v) in src {
                            dst.insert(k.clone(), v.clone());
                        }
                    }
                    _ => {
                        self.last_settings = Some(payload.clone());
                    }
                }
            }
            for app in &self.apps {
                let _ = app.host.send(&name, payload.clone());
            }
        }

        for (idx, win_id, spec) in bg_updates {
            if let Some(app) = self.apps.get_mut(idx) {
                app.set_surface_background(&self.desk, &self.images, &win_id, spec);
            }
        }

        for (target, app_id) in pending_launches {
            // In separated `--shell` mode, hand off user apps to the unprivileged
            // `--app-daemon` process so shell & apps stay isolated.
            if self.mode == RuntimeMode::Shell
                && try_delegate_to_daemon(&target, app_id.as_deref())
            {
                klog_line(&format!("nsh-shell: delegated '{target}' to app-daemon"));
                continue;
            }
            if let Err(err) = self.launch_app(&target, app_id.as_deref()) {
                klog_line(&format!("nsh: in-process launch '{target}' failed: {err}"));
            }
        }

        if let Some(shell) = pending_shell_switch {
            if self.mode.is_privileged_shell() {
                self.switch_shell(&shell);
            } else {
                // Unprivileged AppDaemon (e.g. System Settings): hand off to `--shell`
                // via atomic trigger file and notify local apps.
                let tmp = format!("{SHELL_SWITCH_PATH}.tmp");
                if fs::write(&tmp, format!("{shell}\n")).is_ok() {
                    let _ = fs::rename(&tmp, SHELL_SWITCH_PATH);
                } else {
                    let _ = fs::write(SHELL_SWITCH_PATH, format!("{shell}\n"));
                }
                let mode = crate::tsx_loader::shell_mode_for_path(&shell);
                for app in &self.apps {
                    let _ = app.host.send(
                        "ewok.session.changed",
                        json!({ "shell": shell, "mode": mode }),
                    );
                }
            }
        }
    }

    fn poll_shell_switch(&mut self) {
        let Ok(raw) = fs::read_to_string(SHELL_SWITCH_PATH) else {
            return;
        };
        let _ = fs::remove_file(SHELL_SWITCH_PATH);
        let target = raw.trim();
        if crate::tsx_loader::is_valid_shell_target(target) {
            self.switch_shell(target);
        }
    }

    fn switch_shell(&mut self, target: &str) {
        if !crate::tsx_loader::is_valid_shell_target(target) {
            klog_line(&format!("nsh-shell: invalid switch target: {target}"));
            return;
        }
        if self.apps.iter().any(|a| a.is_shell && a.source_path == target) {
            return;
        }
        klog_line(&format!("nsh-shell: live switching active shell -> {target}"));

        // Remember currently active shell instance(s) so we keep them on screen
        // until the replacement shell has launched, applied policy, and painted
        // its initial surfaces (no black flash frame; automatic fallback on error).
        let old_shell_ids: Vec<u32> = self
            .apps
            .iter()
            .filter(|a| a.is_shell)
            .map(|a| a.instance_id)
            .collect();

        let new_id = match self.launch_app(target, None) {
            Ok(id) => id,
            Err(err) => {
                klog_line(&format!(
                    "nsh-shell: launch '{target}' failed (keeping current shell): {err}"
                ));
                return;
            }
        };

        // Warm-pump the new shell so its async config/wallpaper/settings reads
        // resolve and its desktop + panel surfaces commit before we tear down
        // the outgoing shell.
        let warm_start = time_us();
        for _ in 0..16 {
            self.serve_all_services();
            if let Some(app) = self.apps.iter_mut().find(|a| a.instance_id == new_id) {
                let _ = app.pump();
                if app.apply_window_commands(&self.desk, &self.display, &mut self.win_index) {
                    let _ = app.pump();
                    app.apply_window_commands(&self.desk, &self.display, &mut self.win_index);
                }
                app.paint_and_flush(
                    &self.desk,
                    &self.text_engine,
                    &mut self.source_images,
                    &mut self.images,
                    &mut self.win_index,
                );
                let ready = !app.slots.is_empty()
                    && app.wake_rx.is_empty()
                    && app.services_rx.is_empty();
                if ready && time_us().saturating_sub(warm_start) >= 25_000 {
                    break;
                }
            } else {
                break;
            }
            if time_us().saturating_sub(warm_start) >= 180_000 {
                break;
            }
            crate::desk_ffi::sleep_ms(8);
        }

        // Now tear down the outgoing shell cleanly without exposing a black frame.
        let mut i = 0;
        while i < self.apps.len() {
            if old_shell_ids.contains(&self.apps[i].instance_id) {
                let mut old = self.apps.remove(i);
                old.destroy_all(&self.desk, &mut self.win_index);
            } else {
                i += 1;
            }
        }

        self.wm_dirty = true;
        let mode = crate::tsx_loader::shell_mode_for_path(target);
        for app in &self.apps {
            let _ = app.host.send(
                "ewok.session.changed",
                json!({ "shell": target, "mode": mode }),
            );
        }
    }

    fn push_wm_windows(&mut self) {
        let scale = display_scale(&self.display);
        let mut cache: HashMap<u32, Value> = HashMap::new();
        for app in &self.apps {
            if !app.wm_subscribed {
                continue;
            }
            let list = cache
                .entry(app.wm_filter)
                .or_insert_with(|| build_wm_windows_json(&self.desk, app.wm_filter, scale));
            let _ = app
                .host
                .send("ewok.wm.windows", json!({ "windows": list.clone() }));
        }
    }

    fn reap_ended_apps(&mut self) -> bool {
        let mut reaped = false;
        let mut had_capture = false;
        let mut i = 0;
        while i < self.apps.len() {
            if self.apps[i].ended {
                let mut dead = self.apps.remove(i);
                if dead.slots.values().any(|s| s.capture_preview.is_some()) {
                    had_capture = true;
                }
                klog_line(&format!(
                    "nsh: app '{}' (inst={}) stopped, freeing resources",
                    dead.app_id, dead.instance_id
                ));
                dead.destroy_all(&self.desk, &mut self.win_index);
                reaped = true;
            } else {
                i += 1;
            }
        }
        if had_capture
            && !self
                .apps
                .iter()
                .any(|a| a.slots.values().any(|s| s.capture_preview.is_some()))
        {
            crate::desk_ffi::release_capture_shm();
        }
        reaped
    }

    fn poll_launch_queue(&mut self) {
        let Ok(content) = fs::read_to_string(DAEMON_QUEUE_PATH) else {
            return;
        };
        if content.trim().is_empty() {
            return;
        }
        let _ = fs::write(DAEMON_QUEUE_PATH, "");
        let mut need_reap = false;
        for line in content.lines() {
            let trimmed = line.trim();
            if trimmed.is_empty() {
                continue;
            }
            let mut parts = trimmed.splitn(2, '\t');
            let target = parts.next().unwrap_or("");
            let arg = parts.next().filter(|s| !s.is_empty());
            if target == "close" {
                if let Some(id_str) = arg
                    && let Ok(inst_id) = id_str.trim().parse::<u32>()
                {
                    for app in &mut self.apps {
                        if app.instance_id == inst_id && !app.is_shell {
                            app.ended = true;
                            need_reap = true;
                        }
                    }
                }
                continue;
            }
            if !target.is_empty()
                && let Err(err) = self.launch_app(target, arg)
            {
                klog_line(&format!("nsh: queued launch '{target}' failed: {err}"));
            }
        }
        if need_reap && self.reap_ended_apps() {
            self.write_apps_telemetry();
            self.wm_dirty = true;
        }
    }

    fn push_env_to_all(&mut self) {
        let scale = display_scale(&self.display);
        for app in &mut self.apps {
            app.control.set_environment(ewokos_environment_full(&EwokEnvironmentOptions {
                width: app.viewport.0,
                height: app.viewport.1,
                color_scheme: self.color_scheme,
                accent_argb: self.accent_argb,
                ui_scale: scale,
                idiom: None,
                safe_area_px: self.safe_area_px,
                keyboard_height_px: self.keyboard_height_px,
                keyboard_duration_ms: self.keyboard_duration_ms,
                lifecycle: app.lifecycle,
            }));
            app.mark_dirty();
        }
    }

    fn refresh_display(&mut self) {
        if let Some(d) = self.desk.display(0) {
            self.display = d;
            let new_scale = display_scale(&self.display);
            for app in &mut self.apps {
                app.moving_win = None;
                app.viewport = (d.width.max(1), d.height.max(1));
                app.control.set_environment(ewokos_environment_full(&EwokEnvironmentOptions {
                    width: app.viewport.0,
                    height: app.viewport.1,
                    color_scheme: self.color_scheme,
                    accent_argb: self.accent_argb,
                    ui_scale: new_scale,
                    idiom: None,
                    safe_area_px: self.safe_area_px,
                    keyboard_height_px: self.keyboard_height_px,
                    keyboard_duration_ms: self.keyboard_duration_ms,
                    lifecycle: app.lifecycle,
                }));
                app.sync_display(&self.display);
                app.emit_connected(&self.display);
                let mut roots: Vec<(NodeId, (u32, u32))> = Vec::new();
                for surface in app.surfaces.iter_mut() {
                    surface.last_frame = None;
                    roots.push((surface.root, surface.size));
                }
                for (root, sz) in roots {
                    if root == ROOT_ID {
                        app.control.resize(points(sz));
                        app.emit_window_resized(&self.display, sz.0, sz.1);
                    } else {
                        app.control.set_root_size(root, points(sz), EdgeInsets::default());
                    }
                }
                for slot in app.slots.values_mut() {
                    slot.invalidate_frame();
                }
                app.mark_dirty();
            }
            self.wm_dirty = true;
        }
    }

    fn handle_desk_event(&mut self, ev: EwokDeskEvent) {
        match ev.kind {
            evt::WIN_INFO => {
                self.wm_dirty = true;
                return;
            }
            evt::DISPLAY_CHANGED => {
                self.refresh_display();
                return;
            }
            evt::THEME_CHANGED => {
                self.color_scheme = if ev.u1 == 1 {
                    ColorScheme::Dark
                } else {
                    ColorScheme::Light
                };
                if ev.u2 != 0 {
                    self.accent_argb = ev.u2;
                }
                self.push_env_to_all();
                let payload = json!({
                    "generation": ev.u0,
                    "colorScheme": if ev.u1 == 1 { "dark" } else { "light" },
                    "accentArgb": ev.u2,
                });
                for app in &self.apps {
                    let _ = app.host.send("ewok.theme.changed", payload.clone());
                }
                // Cross-process sync: replay /tmp/desk-settings.json to apps when
                // theme changes arrive from a separate Shell process.
                if let Ok(text) = fs::read_to_string("/tmp/desk-settings.json")
                    && let Ok(val) = serde_json::from_str::<Value>(&text)
                {
                    self.last_settings = Some(val.clone());
                    for app in &self.apps {
                        let _ = app.host.send("ewok.settings.changed", val.clone());
                    }
                }
                return;
            }
            evt::INSETS_CHANGED => {
                if (ev.u2 & 1) != 0 {
                    self.safe_area_px = [ev.i0, ev.i3, ev.i1, ev.i2]; // [top, right, bottom, left]
                }
                if (ev.u2 & 2) != 0 {
                    self.keyboard_height_px = ev.u0 as i32;
                    self.keyboard_duration_ms = ev.u1;
                }
                self.push_env_to_all();
                let scale = display_scale(&self.display);
                let payload = json!({
                    "top": self.safe_area_px[0] as f32 / scale,
                    "right": self.safe_area_px[1] as f32 / scale,
                    "bottom": self.safe_area_px[2] as f32 / scale,
                    "left": self.safe_area_px[3] as f32 / scale,
                    "keyboardHeight": self.keyboard_height_px as f32 / scale,
                    "keyboardAnimMs": self.keyboard_duration_ms,
                });
                for app in &self.apps {
                    let _ = app.host.send("ewok.insets.changed", payload.clone());
                }
                return;
            }
            evt::GESTURE => {
                let scale = display_scale(&self.display);
                let kind_name = match ev.u0 {
                    gesture::TAP => "tap",
                    gesture::DOUBLE_TAP => "double_tap",
                    gesture::LONG_PRESS => "long_press",
                    gesture::SWIPE => "swipe",
                    gesture::PINCH => "pinch",
                    gesture::ROTATE => "rotate",
                    gesture::EDGE_SWIPE_LEFT => "edge_left",
                    gesture::EDGE_SWIPE_RIGHT => "edge_right",
                    gesture::EDGE_SWIPE_TOP => "edge_top",
                    gesture::EDGE_SWIPE_BOTTOM => "edge_bottom",
                    _ => "unknown",
                };
                let phase_name = match ev.u2 {
                    gesture::PHASE_BEGIN => "begin",
                    gesture::PHASE_UPDATE => "update",
                    gesture::PHASE_END => "end",
                    gesture::PHASE_CANCEL => "cancel",
                    _ => "discrete",
                };
                let payload = json!({
                    "kind": kind_name,
                    "phase": phase_name,
                    "grabId": ev.u3,
                    "winId": ev.win_id,
                    "x": ev.i0 as f32 / scale,
                    "y": ev.i1 as f32 / scale,
                    "dx": ev.i2 as f32 / scale,
                    "dy": ev.i3 as f32 / scale,
                    "fingers": ev.u1,
                });
                if ev.win_id == 0 {
                    for app in &self.apps {
                        if app.is_shell || app.wm_subscribed {
                            let _ = app.host.send("ewok.gesture", payload.clone());
                        }
                    }
                } else if let Some(&(inst_id, _)) = self.win_index.get(&ev.win_id)
                    && let Some(app) = self.apps.iter().find(|a| a.instance_id == inst_id)
                {
                    let _ = app.host.send("ewok.gesture", payload);
                }
                return;
            }
            _ => {}
        }

        let Some(&(inst_id, sid)) = self.win_index.get(&ev.win_id) else {
            return;
        };
        let Some(app) = self.apps.iter_mut().find(|a| a.instance_id == inst_id) else {
            return;
        };

        match ev.kind {
            evt::FRAME_DONE => {
                if let Some(slot) = app.slots.get_mut(&sid) {
                    slot.on_frame_done(&self.desk, &self.images);
                }
            }
            evt::WIN_CONFIGURE => {
                let (w, h) = (ev.i2.max(1) as u32, ev.i3.max(1) as u32);
                let mut vis_changed: Option<bool> = None;
                if let Some(slot) = app.slots.get_mut(&sid) {
                    let was_min = slot.conf.state == win_state::MINIMIZED;
                    let is_min = ev.u0 == win_state::MINIMIZED;
                    if was_min != is_min {
                        vis_changed = Some(!is_min);
                    }
                    slot.conf.x = ev.i0;
                    slot.conf.y = ev.i1;
                    slot.conf.w = ev.i2;
                    slot.conf.h = ev.i3;
                    slot.conf.state = ev.u0;
                    slot.conf.flags = ev.u1;
                    slot.conf.epoch = ev.u2;
                    if w != slot.surf.width || h != slot.surf.height {
                        slot.resize_surface(&self.desk, w, h);
                        slot.invalidate_frame();
                    }
                }
                if let Some(vis) = vis_changed {
                    app.sync_subsurfaces_visibility(vis);
                }
                let mut resized_main = false;
                let mut moved_surface: Option<(String, i32, i32, u32, u32)> = None;
                if let Some(surface) = app.surfaces.by_sid(sid) {
                    surface.position = Some((ev.i0, ev.i1));
                    if app.moving_win.as_deref() == Some(surface.id.as_str())
                        && !surface.id.is_empty()
                    {
                        app.moving_win = None;
                        moved_surface = Some((surface.id.clone(), ev.i0, ev.i1, w, h));
                    }
                    if surface.size != (w, h) {
                        surface.size = (w, h);
                        surface.last_frame = None;
                        let root = surface.root;
                        if root == ROOT_ID {
                            app.viewport = (w, h);
                            app.control.resize(points((w, h)));
                            if let Ok(mut t) = app.tree.lock() {
                                t.set_viewport(points((w, h)));
                            }
                        } else {
                            app.control
                                .set_root_size(root, points((w, h)), EdgeInsets::default());
                        }
                        app.mark_root_dirty(root);
                        if sid == 0 || root == ROOT_ID {
                            resized_main = true;
                        }
                    }
                }
                if let Some((win_name, x, y, width, height)) = moved_surface {
                    let scale = display_scale(&self.display).max(1.0);
                    let _ = app.host.send(
                        "ewok.window.moved",
                        json!({
                            "window": win_name,
                            "x": (x as f32 / scale).round() as i32,
                            "y": (y as f32 / scale).round() as i32,
                            "width": (width as f32 / scale).round() as i32,
                            "height": (height as f32 / scale).round() as i32,
                        }),
                    );
                }
                if resized_main {
                    app.emit_window_resized(&self.display, w, h);
                }
            }
            evt::WIN_CLOSE => {
                app.on_close_press(&self.desk, sid);
            }
            evt::WIN_FOCUS_IN => {
                if let Ok(mut t) = app.tree.lock() {
                    app.input.handle_window_focus(&mut t, &app.control, true);
                }
            }
            evt::WIN_FOCUS_OUT => {
                if let Ok(mut t) = app.tree.lock() {
                    app.input.handle_window_focus(&mut t, &app.control, false);
                }
                app.on_blur(&self.desk, sid);
            }
            evt::POINTER_LEAVE => {
                if let Ok(mut t) = app.tree.lock() {
                    app.input.handle_window_focus(&mut t, &app.control, false);
                }
            }
            evt::POINTER_ENTER | evt::POINTER_MOTION => {
                let Some(slot) = app.slots.get(&sid) else {
                    return;
                };
                let (lx, ly) = (ev.i0 - slot.conf.x, ev.i1 - slot.conf.y);
                let outside = lx < 0 || ly < 0 || lx >= slot.conf.w || ly >= slot.conf.h;
                let (target_sid, tx, ty) = if outside && slot.grabbed {
                    match app.find_sibling_at(sid, ev.i0, ev.i1) {
                        Some(found) => found,
                        None => (sid, lx, ly),
                    }
                } else {
                    (sid, lx, ly)
                };
                if let Some(root) = app.surfaces.by_sid(target_sid).map(|s| s.root)
                    && let Ok(mut t) = app.tree.lock()
                {
                    app.input.set_root(root);
                    app.input.handle_pointer(
                        &mut t,
                        &app.control,
                        PointerAction::Move,
                        tx,
                        ty,
                        0,
                        WireModifiers(ev.u2),
                    );
                }
            }
            evt::POINTER_BUTTON => {
                let Some(slot) = app.slots.get(&sid) else {
                    return;
                };
                let (lx, ly) = (ev.i0 - slot.conf.x, ev.i1 - slot.conf.y);
                let pressed = (ev.u1 & ev.u0) != 0;
                let outside = lx < 0 || ly < 0 || lx >= slot.conf.w || ly >= slot.conf.h;

                if outside && slot.grabbed {
                    if pressed {
                        app.on_blur(&self.desk, sid);
                    }
                    if let Some((sib_sid, sx, sy)) = app.find_sibling_at(sid, ev.i0, ev.i1)
                        && let Some(root) = app.surfaces.by_sid(sib_sid).map(|s| s.root)
                        && let Ok(mut t) = app.tree.lock()
                    {
                        let action = if pressed {
                            PointerAction::Down
                        } else {
                            PointerAction::Up
                        };
                        app.input.set_root(root);
                        app.input.handle_pointer(
                            &mut t,
                            &app.control,
                            action,
                            sx,
                            sy,
                            desk_button_to_wire(ev.u0),
                            WireModifiers(ev.u2),
                        );
                    }
                    return;
                }

                let action = if pressed {
                    PointerAction::Down
                } else {
                    PointerAction::Up
                };
                let slot_win_id = slot.conf.win_id;
                let slot_role = slot.role;
                let widget_movable = app
                    .surfaces
                    .by_sid(sid)
                    .map(|s| s.attributes.movable.unwrap_or(true))
                    .unwrap_or(true);
                if let Some(root) = app.surfaces.by_sid(sid).map(|s| s.root)
                    && let Ok(mut t) = app.tree.lock()
                {
                    app.input.set_root(root);
                    app.input.handle_pointer(
                        &mut t,
                        &app.control,
                        action,
                        lx,
                        ly,
                        desk_button_to_wire(ev.u0),
                        WireModifiers(ev.u2),
                    );
                }
                if pressed
                    && ev.u0 == input::BTN_LEFT
                    && slot_role == Role::Widget
                    && widget_movable
                    && !app.input.last_down_interactive()
                {
                    self.desk.interactive_move(slot_win_id);
                }
            }
            evt::POINTER_AXIS => {
                let Some(slot) = app.slots.get(&sid) else {
                    return;
                };
                let (lx, ly) = (ev.i0 - slot.conf.x, ev.i1 - slot.conf.y);
                let delta = ev.i2;
                let (dx, dy) = if ev.u0 == input::AXIS_HORIZONTAL {
                    (delta, 0)
                } else {
                    (0, delta)
                };
                if let Some(root) = app.surfaces.by_sid(sid).map(|s| s.root)
                    && let Ok(mut t) = app.tree.lock()
                {
                    app.input.set_root(root);
                    app.input.handle_wheel(
                        &mut t,
                        &app.control,
                        lx,
                        ly,
                        dx,
                        dy,
                        WireModifiers(ev.u2),
                    );
                }
            }
            evt::KEY_PRESS | evt::KEY_RELEASE => {
                let action = if ev.kind == evt::KEY_PRESS {
                    KeyAction::Down
                } else {
                    KeyAction::Up
                };
                let code = hid_key_name(ev.u0);
                let ch_buf = if action == KeyAction::Down
                    && (ev.u2 & (input::MOD_CTRL | input::MOD_ALT | input::MOD_META)) == 0
                {
                    hid_key_char(ev.u0, ev.u2)
                } else {
                    None
                };
                let mut tmp = [0u8; 4];
                let text = ch_buf.map(|c| c.encode_utf8(&mut tmp) as &str);
                if let Some(root) = app.surfaces.by_sid(sid).map(|s| s.root)
                    && let Ok(mut t) = app.tree.lock()
                {
                    app.input.set_root(root);
                    app.input.handle_key(
                        &mut t,
                        &app.control,
                        action,
                        code,
                        text,
                        WireModifiers(ev.u2),
                    );
                }
            }
            evt::TEXT_INPUT => {
                let len = (ev.text_len as usize).min(ev.text.len());
                if len > 0
                    && let Ok(s) = std::str::from_utf8(&ev.text[..len])
                    && let Some(root) = app.surfaces.by_sid(sid).map(|s| s.root)
                    && let Ok(mut t) = app.tree.lock()
                {
                    app.input.set_root(root);
                    app.input.handle_key(
                        &mut t,
                        &app.control,
                        KeyAction::Down,
                        "",
                        Some(s),
                        WireModifiers(0),
                    );
                }
            }
            evt::WIN_LIFECYCLE => {
                let new_state = ev.u0;
                if let Some(slot) = app.slots.get_mut(&sid) {
                    let was_bg = slot.lifecycle >= lifecycle::BACKGROUND;
                    slot.lifecycle = new_state;
                    if was_bg && new_state < lifecycle::BACKGROUND && slot.dirty {
                        slot.flush(&self.desk, &self.images);
                    }
                }
                let nsh_lc = match new_state {
                    lifecycle::ACTIVE => Lifecycle::Active,
                    lifecycle::INACTIVE => Lifecycle::Inactive,
                    _ => Lifecycle::Background,
                };
                if app.lifecycle != nsh_lc {
                    app.lifecycle = nsh_lc;
                    app.sync_subsurfaces_visibility(nsh_lc != Lifecycle::Background);
                    let scale = display_scale(&self.display);
                    app.control.set_environment(ewokos_environment_full(&EwokEnvironmentOptions {
                        width: app.viewport.0,
                        height: app.viewport.1,
                        color_scheme: self.color_scheme,
                        accent_argb: self.accent_argb,
                        ui_scale: scale,
                        idiom: None,
                        safe_area_px: self.safe_area_px,
                        keyboard_height_px: self.keyboard_height_px,
                        keyboard_duration_ms: self.keyboard_duration_ms,
                        lifecycle: nsh_lc,
                    }));
                }
            }
            evt::TOUCH_DOWN | evt::TOUCH_MOTION | evt::TOUCH_UP | evt::TOUCH_CANCEL => {
                let Some(slot) = app.slots.get(&sid) else {
                    return;
                };
                let (lx, ly) = (ev.i0 - slot.conf.x, ev.i1 - slot.conf.y);
                let action = match ev.kind {
                    evt::TOUCH_DOWN => TouchAction::Down,
                    evt::TOUCH_MOTION => TouchAction::Move,
                    evt::TOUCH_UP => TouchAction::Up,
                    _ => TouchAction::Cancel,
                };
                let pressure = (ev.u0 as f32 / 65535.0).clamp(0.0, 1.0);
                if let Some(root) = app.surfaces.by_sid(sid).map(|s| s.root)
                    && let Ok(mut t) = app.tree.lock()
                {
                    app.input.set_root(root);
                    app.input.handle_touch(
                        &mut t,
                        &app.control,
                        action,
                        ev.i3 as u32,
                        lx,
                        ly,
                        pressure,
                    );
                }
            }
            _ => {}
        }
    }
}

/// Attempts to forward a CLI launch request to an already-running `--daemon`
/// instance via `/tmp/nsh.queue`. Returns `true` if handed off cleanly.
pub fn try_delegate_to_daemon(target: &str, app_id: Option<&str>) -> bool {
    let Ok(pid_txt) = fs::read_to_string(DAEMON_PID_PATH) else {
        return false;
    };
    let Ok(pid) = pid_txt.trim().parse::<u32>() else {
        return false;
    };
    if pid == 0 || pid == std::process::id() {
        return false;
    }
    let line = match app_id {
        Some(id) => format!("{target}\t{id}\n"),
        None => format!("{target}\n"),
    };
    use std::io::Write as _;
    let Ok(mut f) = fs::OpenOptions::new()
        .create(true)
        .append(true)
        .open(DAEMON_QUEUE_PATH)
    else {
        return false;
    };
    f.write_all(line.as_bytes()).is_ok()
}

fn load_shared_font() -> EwokTextEngine {
    for candidate in [
        "/usr/system/fonts/SarasaMonoSC-Regular.ttf",
        "/usr/system/fonts/system.ttf",
        "/usr/share/fonts/SarasaMonoSC-Regular.ttf",
    ] {
        let p = Path::new(candidate);
        if p.is_file() {
            klog_line(&format!("nsh: loading shared font {candidate}"));
            return EwokTextEngine::new(Some(p));
        }
    }
    klog_line("nsh: warning: system TTF not found, using fallback metrics");
    EwokTextEngine::new(None)
}

fn role_layer(role: Role) -> u8 {
    match role {
        Role::Desktop => 0,
        Role::Widget => 1,
        Role::Normal | Role::Dialog => 2,
        Role::Panel => 3,
        Role::Popup => 4,
        Role::Overlay => 5,
    }
}

/// Scales a logical length (`pt`) to physical pixels (`px`), snapping to
/// `snap_target` when within 1 px so full-width/height panels & desktops never
/// show a fractional rounding seam at `1.5x` scale.
fn scale_len_snapped(logical: f32, scale: f32, snap_target: u32) -> u32 {
    let px = (logical * scale).round().max(1.0) as u32;
    if snap_target > 0 && px.abs_diff(snap_target) <= 1 {
        snap_target
    } else {
        px
    }
}

fn desk_button_to_wire(btn: u32) -> u32 {
    if (btn & input::BTN_MIDDLE) != 0 {
        2
    } else if (btn & input::BTN_RIGHT) != 0 {
        3
    } else {
        1
    }
}

/// Maps USB HID Usage Page 0x07 keycode to NSH key name.
fn hid_key_name(code: u32) -> &'static str {
    match code {
        0x04..=0x1D => match code {
            0x04 => "a",
            0x05 => "b",
            0x06 => "c",
            0x07 => "d",
            0x08 => "e",
            0x09 => "f",
            0x0A => "g",
            0x0B => "h",
            0x0C => "i",
            0x0D => "j",
            0x0E => "k",
            0x0F => "l",
            0x10 => "m",
            0x11 => "n",
            0x12 => "o",
            0x13 => "p",
            0x14 => "q",
            0x15 => "r",
            0x16 => "s",
            0x17 => "t",
            0x18 => "u",
            0x19 => "v",
            0x1A => "w",
            0x1B => "x",
            0x1C => "y",
            _ => "z",
        },
        0x1E => "1",
        0x1F => "2",
        0x20 => "3",
        0x21 => "4",
        0x22 => "5",
        0x23 => "6",
        0x24 => "7",
        0x25 => "8",
        0x26 => "9",
        0x27 => "0",
        0x28 | 0x58 => "Enter",
        0x29 => "Escape",
        0x2A => "Backspace",
        0x2B => "Tab",
        0x2C => " ",
        0x2D => "-",
        0x2E => "=",
        0x2F => "[",
        0x30 => "]",
        0x31 => "\\",
        0x33 => ";",
        0x34 => "'",
        0x35 => "`",
        0x36 => ",",
        0x37 => ".",
        0x38 => "/",
        0x3A => "F1",
        0x3B => "F2",
        0x3C => "F3",
        0x3D => "F4",
        0x3E => "F5",
        0x3F => "F6",
        0x40 => "F7",
        0x41 => "F8",
        0x42 => "F9",
        0x43 => "F10",
        0x44 => "F11",
        0x45 => "F12",
        0x4A => "Home",
        0x4B => "PageUp",
        0x4C => "Delete",
        0x4D => "End",
        0x4E => "PageDown",
        0x4F => "ArrowRight",
        0x50 => "ArrowLeft",
        0x51 => "ArrowDown",
        0x52 => "ArrowUp",
        0xE0 | 0xE4 => "Control",
        0xE1 | 0xE5 => "Shift",
        0xE2 | 0xE6 => "Alt",
        0xE3 | 0xE7 => "Meta",
        _ => "",
    }
}

/// US-layout printable character fallback for `DESK_EVT_KEY_PRESS`.
fn hid_key_char(code: u32, mods: u32) -> Option<char> {
    let shift = (mods & input::MOD_SHIFT) != 0;
    let caps = (mods & input::MOD_CAPS) != 0;
    let upper = shift ^ caps;
    match code {
        0x04..=0x1D => {
            let base = if upper { b'A' } else { b'a' };
            Some((base + (code - 0x04) as u8) as char)
        }
        0x1E => Some(if shift { '!' } else { '1' }),
        0x1F => Some(if shift { '@' } else { '2' }),
        0x20 => Some(if shift { '#' } else { '3' }),
        0x21 => Some(if shift { '$' } else { '4' }),
        0x22 => Some(if shift { '%' } else { '5' }),
        0x23 => Some(if shift { '^' } else { '6' }),
        0x24 => Some(if shift { '&' } else { '7' }),
        0x25 => Some(if shift { '*' } else { '8' }),
        0x26 => Some(if shift { '(' } else { '9' }),
        0x27 => Some(if shift { ')' } else { '0' }),
        0x2C => Some(' '),
        0x2D => Some(if shift { '_' } else { '-' }),
        0x2E => Some(if shift { '+' } else { '=' }),
        0x2F => Some(if shift { '{' } else { '[' }),
        0x30 => Some(if shift { '}' } else { ']' }),
        0x31 => Some(if shift { '|' } else { '\\' }),
        0x33 => Some(if shift { ':' } else { ';' }),
        0x34 => Some(if shift { '"' } else { '\'' }),
        0x35 => Some(if shift { '~' } else { '`' }),
        0x36 => Some(if shift { '<' } else { ',' }),
        0x37 => Some(if shift { '>' } else { '.' }),
        0x38 => Some(if shift { '?' } else { '/' }),
        _ => None,
    }
}
