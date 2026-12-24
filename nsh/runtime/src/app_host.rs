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
    wheel_axis_to_px, windows::DEFAULT_SIZE,
};
use serde_json::{Value, json};

use crate::desk_ffi::{
    DeskConn, EwokDeskEvent, EwokDisplayInfo, conn_flag, evt, gesture, input, klog_line, lifecycle,
    time_us, win_state, win_type,
};
use crate::hibernate::{self, HibernateBounds, HibernateSnapshot};
use crate::ime::{CaretRect, EngineOutcome, HID as IME_HID, ImeManager, MOD as IME_MOD};
use crate::services::{
    RuntimeAction, build_wm_windows_json, dispatch_service, display_info_json, display_scale,
};
use crate::surface_mgr::DeskSurfaceSlot;
use crate::tsx_loader::{LoadedApp, load_app, load_session_shell, shell_mode_for_path};

/// PID file written by `/bin/nsh --zygote` (COW read-only page supervisor).
pub const ZYGOTE_PID_PATH: &str = "/tmp/nsh.zygote.pid";
/// Race-free per-request dropbox directory polled by `/bin/nsh --zygote`.
pub const ZYGOTE_QUEUE_DIR: &str = "/tmp/nsh.zygote.d";
/// Per-PID identity metadata directory read by `/bin/taskmgr` (`/tmp/nsh-procs/<pid>`).
pub const NSH_PROCS_DIR: &str = "/tmp/nsh-procs";
/// Atomic live shell-switch handoff file polled by `--shell`.
pub const SHELL_SWITCH_PATH: &str = "/tmp/nsh.shell.switch";
/// Privileged control command dropbox directory forwarded from isolated apps to `--shell`.
/// Senders write to `w.<pid>.<seq>`, close the fd, and rename to `c.<pid>.<seq>` so
/// EwokOS `ramfsd` never sees an `unlink` while another process holds an open fd.
pub const SHELL_CTL_DIR: &str = "/tmp/nsh.shell.d";
/// Legacy single-file control hook (e.g. `echo mem > /tmp/nsh.shell.cmd` from SSH).
pub const SHELL_CTL_PATH: &str = "/tmp/nsh.shell.cmd";
/// Shared live settings snapshot synced across isolated NSH processes.
pub const DESK_SETTINGS_PATH: &str = "/tmp/desk-settings.json";
/// How long decoded images and the full-screen wallpaper copy outlive their last use.
const CACHE_IDLE_US: u64 = 4_000_000;
/// Grace period before detaching & freeing SHM framebuffers of background/minimized windows.
const BG_RECLAIM_DELAY_US: u64 = 1_500_000;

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
        if let Some(app_rel) = relative.strip_prefix("__apps__/") {
            let path = Path::new("/apps").join(app_rel);
            return fs::read(&path).map_err(|e| format!("{}: {e}", path.display()));
        }
        let path = self.0.join(relative);
        fs::read(&path).map_err(|e| format!("{}: {e}", path.display()))
    }
}

/// Process isolation mode for `/bin/nsh`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RuntimeMode {
    /// Strictly isolated single-app OS process (`WANT_TOUCH` only; exits when its app exits).
    App,
    /// Privileged `--shell` OS process (`SHELL | CAPTURE | INPUT_INJECT | WANT_TOUCH`;
    /// hosts ONLY the active session shell from `/etc/desk/session.json`).
    Shell,
}

impl RuntimeMode {
    /// Returns `true` for the resident `--shell` process (which stays alive across shell hot-swaps).
    pub fn is_resident(self) -> bool {
        matches!(self, RuntimeMode::Shell)
    }

    /// Returns `true` if this runtime should request privileged `DESK_CONN_FLAG_SHELL` roles.
    pub fn is_privileged_shell(self) -> bool {
        matches!(self, RuntimeMode::Shell)
    }
}

/// One isolated NSH app running inside the unified `MultiAppRuntime`.
pub struct AppInstance {
    /// Unique monotonic instance id inside the runtime.
    pub instance_id: u32,
    /// Logical app id (`nsh.json` `"id"`, passed to `deskd` as `app_id`).
    pub app_id: String,
    /// Short alias (`nsh.json` `"shortId"`, e.g. `"finder"`).
    pub short_id: String,
    /// Whether this app declares `"role": "shell"` in `nsh.json`.
    pub is_shell: bool,
    /// Whether this app permits deep background hibernation (`nsh.json` `"hibernatable"`).
    pub hibernatable: bool,
    /// Whether the app currently declared active background work (`ewok.lifecycle.setKeepAlive`).
    pub keep_alive: bool,
    /// Latest serializable UI state (`ewok.state.save` or restored from snapshot).
    pub saved_state: Option<Value>,
    /// Physical window geometry to restore on Desktop when opening the main `<Window>`.
    pub restore_bounds: Option<HibernateBounds>,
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
    /// Active native Terminal session ids (`term_bridge.c`) owned by this app.
    term_sessions: Vec<i32>,
    /// Incomplete trailing UTF-8 bytes per terminal session across chunk boundaries.
    term_utf8_tail: HashMap<i32, Vec<u8>>,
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
    /// Cumulative active microseconds spent pumping/painting this app.
    cpu_us_total: u64,
}

/// Pure-EwokOS Tokio timer runtime for NSH component async tasks (such as
/// `<Terminal>` cursor blink / input timers).
///
/// EwokOS does not provide Linux `epoll` (`epoll_create1` returns `ENOSYS`), so
/// `nsh-engine`'s default `Builder::enable_all()` panics when the first
/// component task spawns. Enabling only `.enable_time()` uses `Condvar` +
/// `clock_gettime` via `musl_shim.c` with zero `epoll` syscalls, and is created
/// lazily inside each forked app process (never inside `--zygote`).
fn ewokos_task_runtime() -> tokio::runtime::Handle {
    static RT: std::sync::OnceLock<tokio::runtime::Runtime> = std::sync::OnceLock::new();
    RT.get_or_init(|| {
        tokio::runtime::Builder::new_multi_thread()
            .worker_threads(1)
            .thread_name("nsh-tasks")
            .enable_time()
            .build()
            .expect("ewokos tokio timer runtime starts")
    })
    .handle()
    .clone()
}

impl AppInstance {
    #[allow(clippy::too_many_arguments)]
    fn start(
        instance_id: u32,
        source_path: &str,
        loaded: LoadedApp,
        restore: Option<HibernateSnapshot>,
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
        let sink = TreeSink::new(tree.clone(), wake.clone()).with_error_reporter(Arc::new(
            move |msg: &str| {
                klog_line(&format!("nsh [app error]: {msg}"));
            },
        ));

        let (services_tx, services_rx) = crossbeam_channel::unbounded();
        let host = HostChannel::new();
        nsh_services::register(&host, &services_tx, &wake);

        let assets_dir = loaded.root_dir.join("assets");
        let assets: Option<Arc<dyn nsh_engine::Assets>> = Some(Arc::new(DirectoryAssets(assets_dir)));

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
        cfg.ui_sets = vec![crate::base_registry()];
        cfg.runtime = Some(ewokos_task_runtime());
        cfg.cache = CacheOptions::off();
        cfg.data_dir = Some(data_dir);
        cfg.assets = assets.clone();
        cfg.host = host.clone();

        let mut engine = LocalEngine::start(cfg, text_engine.clone(), sink)
            .ok_or_else(|| format!("LocalEngine::start failed for {}", loaded.app_id))?;
        engine.set_wake(wake);
        let control = engine.control();

        let (saved_state, restore_bounds) = match restore {
            Some(snap) => (
                snap.state,
                (snap.bounds.w > 0 && snap.bounds.h > 0).then_some(snap.bounds),
            ),
            None => (None, None),
        };

        let mut inst = Self {
            instance_id,
            app_id: loaded.app_id,
            short_id: loaded.short_id,
            is_shell,
            hibernatable: loaded.hibernatable,
            keep_alive: false,
            saved_state,
            restore_bounds,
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
            term_sessions: Vec::new(),
            term_utf8_tail: HashMap::new(),
            assets,
            input: {
                let mut ic = InputController::new();
                ic.set_ui_scale(scale);
                ic.set_smooth_scroll(true);
                ic
            },
            wm_subscribed: false,
            wm_filter: 0,
            had_windows: false,
            ended: false,
            lifecycle: Lifecycle::Active,
            viewport,
            moving_win: None,
            cpu_us_total: 0,
        };

        // Provide display geometry, deliver any hibernation snapshot before
        // `ewok.connected` so initial mount hooks see restored state directly,
        // then emit `ewok.connected`.
        inst.sync_display(display);
        let _ = inst.pump();
        if let Some(ref st) = inst.saved_state
            && !st.is_null()
        {
            let _ = inst
                .host
                .send("ewok.state.restored", json!({ "state": st }));
            let _ = inst.pump();
        }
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
        let mut deadline = self.engine.pump();
        for _ in 0..4 {
            let (new_roots, actions_dispatched) = {
                let mut t = self.tree.lock().unwrap();
                let pending = !t.pending_root_sizes.is_empty();
                t.sync_root_sizes(&self.control);
                let actions = t.drain_pending_actions(&self.control);
                (pending, actions)
            };
            if !new_roots && !actions_dispatched {
                break;
            }
            if let Some(dl) = self.engine.pump() {
                deadline = Some(match deadline {
                    Some(cur) => cur.min(dl),
                    None => dl,
                });
            }
        }
        deadline
    }

    /// Drains output bytes and exit notifications from all native terminal
    /// sessions owned by this app, delivering `ewok.term.data` / `ewok.term.exit`.
    fn drain_terminal_events(&mut self) -> bool {
        if self.term_sessions.is_empty() {
            return false;
        }
        let mut any = false;
        let mut buf = [0u8; 4096];
        let sids = self.term_sessions.clone();
        for sid in sids {
            for _ in 0..4 {
                let n = crate::desk_ffi::term_poll_output(sid, &mut buf);
                if n == 0 {
                    break;
                }
                any = true;
                let mut combined = self.term_utf8_tail.remove(&sid).unwrap_or_default();
                combined.extend_from_slice(&buf[..n]);
                let text = decode_utf8_streaming(&mut combined);
                if !combined.is_empty() {
                    self.term_utf8_tail.insert(sid, combined);
                }
                if !text.is_empty() {
                    let _ = self.host.send(
                        "ewok.term.data",
                        json!({ "sid": sid, "data": text }),
                    );
                }
                if n < buf.len() {
                    break;
                }
            }
            if let Some(code) = crate::desk_ffi::term_poll_exit(sid) {
                any = true;
                if let Some(tail) = self.term_utf8_tail.remove(&sid)
                    && !tail.is_empty()
                {
                    let text = String::from_utf8_lossy(&tail).into_owned();
                    let _ = self.host.send(
                        "ewok.term.data",
                        json!({ "sid": sid, "data": text }),
                    );
                }
                let _ = self.host.send(
                    "ewok.term.exit",
                    json!({ "sid": sid, "code": code }),
                );
            }
        }
        any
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
        let mut genie_restore = false;
        let mut restore_maximized = false;
        if let Some(rb) = self.restore_bounds.take() {
            genie_restore = true;
            if shell_mode_for_path(&load_session_shell()) != "mobile" {
                surface.size = ((rb.w as u32).max(240), (rb.h as u32).max(180));
                surface.position = Some((rb.x, rb.y));
                restore_maximized = rb.was_maximized;
            }
        }
        if let Some(mut slot) = DeskSurfaceSlot::create(
            desk,
            &surface,
            &self.app_id,
            1.0,
            genie_restore,
        ) {
            let win_id = slot.conf.win_id;
            if restore_maximized {
                let _ = desk.set_state(win_id, win_state::MAXIMIZED);
                slot.was_maximized = true;
            }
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
                let mut restore_maximized = false;
                let mut genie_restore = false;
                if main {
                    if !surface.centered && role != Role::Widget {
                        surface.position = None;
                    }
                    surface.default_title = self.title.clone();
                    if role == Role::Normal
                        && let Some(rb) = self.restore_bounds.take()
                    {
                        genie_restore = true;
                        if shell_mode_for_path(&load_session_shell()) != "mobile" {
                            let rw = (rb.w as u32).clamp(240, display.width.max(240));
                            let rh = (rb.h as u32).clamp(180, display.height.max(180));
                            surface.size = (rw, rh);
                            surface.position = Some((rb.x, rb.y));
                            restore_maximized = rb.was_maximized;
                        }
                    }
                }
                surface.background = self.backgrounds.get(&surface.id).cloned();

                // Remove any implicit root placeholder if the app opened an explicit main window.
                if main && self.slots.contains_key(&0) {
                    self.destroy_slot(desk, win_index, 0);
                    self.surfaces.remove(ROOT_ID);
                }

                if let Some(mut slot) = DeskSurfaceSlot::create(
                    desk,
                    &surface,
                    &self.app_id,
                    scale,
                    genie_restore,
                ) {
                    let win_id = slot.conf.win_id;
                    if restore_maximized {
                        let _ = desk.set_state(win_id, win_state::MAXIMIZED);
                        slot.was_maximized = true;
                    }
                    let w = slot.conf.w.max(1) as u32;
                    let h = slot.conf.h.max(1) as u32;
                    if (w, h) != surface.size {
                        surface.size = (w, h);
                    }
                    win_index.insert(win_id, (self.instance_id, sid));
                    self.slots.insert(sid, slot);
                } else {
                    klog_line(&format!(
                        "nsh: DeskSurfaceSlot::create failed for {} ({}x{}, role={:?})",
                        self.app_id, surface.size.0, surface.size.1, role
                    ));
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

        let any_unpainted = self
            .slots
            .values()
            .any(|s| s.shown && (!s.has_frame() || (!s.in_flight && s.repaint_pending)));
        let painted_any = dirty_all || !dirty_roots.is_empty() || any_unpainted;
        if painted_any {
            // Pin all strips touched or interned across every surface painted in
            // this pass until after `slot.flush` has blitted them into SHM.
            images.begin_frame();
            let t = self.tree.lock().unwrap();
            let assets = self.assets.as_deref();
            for surface in self.surfaces.iter_mut() {
                if !surface.visible {
                    continue;
                }
                let Some(slot) = self.slots.get_mut(&surface.sid) else {
                    continue;
                };
                let needs_paint = dirty_all
                    || dirty_roots.contains(&surface.root)
                    || !slot.has_frame()
                    || slot.repaint_pending;
                if !needs_paint {
                    continue;
                }
                // Skip burning CPU on `paint_root` while a window is hidden,
                // minimized, occluded, or has reclaimed SHM; defer until visible.
                if slot.reclaimed
                    || slot.conf.state == win_state::MINIMIZED
                    || slot.lifecycle >= lifecycle::BACKGROUND
                {
                    slot.repaint_pending = true;
                    continue;
                }
                // Coalesce rapid updates while a frame is already in flight to `deskd`
                // so we never waste CPU painting intermediate frames before `FRAME_DONE`.
                if slot.in_flight && slot.has_frame() {
                    slot.repaint_pending = true;
                    continue;
                }
                slot.repaint_pending = false;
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

        // Report focused `<Input>` caret rect & purpose to `deskd` whenever it changes.
        if !self.is_shell {
            let t = self.tree.lock().unwrap();
            for surface in self.surfaces.iter_mut() {
                if !surface.visible {
                    continue;
                }
                let Some(slot) = self.slots.get_mut(&surface.sid) else {
                    continue;
                };
                if !slot.shown {
                    continue;
                }
                let next_input = self.input.focused_input_state(&t, surface.root, text_engine);
                if next_input != slot.last_input_state {
                    slot.last_input_state = next_input;
                    let _ = desk.text_input_state(
                        slot.conf.win_id,
                        next_input.active,
                        next_input.purpose,
                        next_input.cursor_x,
                        next_input.cursor_y,
                        next_input.cursor_w,
                        next_input.cursor_h,
                    );
                }
            }
        }

        for slot in self.slots.values_mut() {
            if slot.reclaimed
                && slot.shown
                && slot.conf.state != win_state::MINIMIZED
                && slot.lifecycle < lifecycle::BACKGROUND
            {
                slot.restore_surface(desk, images);
            }
            slot.flush(desk, images);
        }
        if painted_any {
            images.end_frame();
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
        for sid in self.term_sessions.drain(..) {
            let _ = crate::desk_ffi::term_close(sid);
        }
        self.term_utf8_tail.clear();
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
}

/// Pure-EwokOS isolated NSH runtime owning one `/dev/desk` connection and one
/// loaded app (`RuntimeMode::App`) or session shell (`RuntimeMode::Shell`).
pub struct MultiAppRuntime {
    desk: DeskConn,
    display: EwokDisplayInfo,
    text_engine: EwokTextEngine,
    /// Bounded source-image decode cache (evicted after idle timeout).
    source_images: SourceImageCache,
    /// Bounded ARGB strip & fitted-image cache.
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
    wm_dirty: bool,
    last_trim_us: u64,
    /// `SourceImageCache::activity` at the last trim check.
    trim_image_activity: u64,
    /// Most recent `ewok.settings.changed` payload synced via `/tmp/desk-settings.json`.
    last_settings: Option<Value>,
    /// System-wide multi-language Input Source & IME manager.
    ime: ImeManager,
    /// Last `ime_set_active` boolean sent to `deskd` (avoids redundant RPCs).
    ime_hw_capture: bool,
}

impl MultiAppRuntime {
    /// Connects to `/dev/desk`, queries primary display, and loads the shared font once.
    pub fn new(mode: RuntimeMode) -> Result<Self, String> {
        let t_start = time_us();
        let flags = if mode.is_privileged_shell() {
            conn_flag::SHELL
                | conn_flag::IME
                | conn_flag::CAPTURE
                | conn_flag::INPUT_INJECT
                | conn_flag::WANT_TOUCH
        } else {
            // `deskd` grants CAPTURE only to an app Zygote registered for it.
            conn_flag::WANT_TOUCH | conn_flag::CAPTURE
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
        let t_desk = time_us();

        let (text_engine, font_src) = load_shared_font();
        let t_font = time_us();
        klog_line(&format!(
            "nsh: runtime ready ({}x{}@{:.2}x, safe={}x{}@{},{}, mode={:?}, connect={:.1}ms font={:.1}ms/{font_src})",
            display.width,
            display.height,
            display_scale(&display),
            display.safe_w,
            display.safe_h,
            display.safe_x,
            display.safe_y,
            mode,
            t_desk.saturating_sub(t_start) as f64 / 1000.0,
            t_font.saturating_sub(t_desk) as f64 / 1000.0,
        ));

        let ime = ImeManager::new();
        let mut ime_hw_capture = false;
        if mode.is_privileged_shell() {
            let _ = fs::create_dir_all(SHELL_CTL_DIR);
            let _ = fs::write(SHELL_CTL_PATH, "");
            // Register standard Ctrl+Space global input-source switcher.
            let _ = desk.key_grab(IME_HID::SPACE, IME_MOD::CTRL, true, 1);
            ime_hw_capture = ime.should_capture_hardware_keys();
            let _ = desk.ime_set_active(ime_hw_capture, 0);
        }

        let (src_cap, src_bytes, strip_cap, strip_bytes) = match mode {
            RuntimeMode::Shell => (12, 1024 * 1024, 192, 6 * 1024 * 1024),
            RuntimeMode::App => (32, 8 * 1024 * 1024, 512, 16 * 1024 * 1024),
        };

        let mut init_settings = fs::read_to_string("/etc/desk/settings.json")
            .ok()
            .and_then(|s| serde_json::from_str::<Value>(&s).ok())
            .and_then(|v| v.as_object().cloned())
            .unwrap_or_default();
        if let Some(etc_t) = fs::read_to_string("/etc/desk/theme.json")
            .ok()
            .and_then(|s| serde_json::from_str::<Value>(&s).ok())
            .and_then(|v| v.get("theme").and_then(Value::as_str).map(str::to_string))
            && !etc_t.is_empty()
            && !init_settings.contains_key("theme")
        {
            init_settings.insert("theme".to_string(), Value::String(etc_t));
        }
        if let Some(live_map) = fs::read_to_string(DESK_SETTINGS_PATH)
            .ok()
            .and_then(|s| serde_json::from_str::<Value>(&s).ok())
            .and_then(|v| v.as_object().cloned())
        {
            for (k, v) in live_map {
                init_settings.insert(k, v);
            }
        }
        if let Some((_, _, _, name)) = desk.get_theme()
            && !name.is_empty()
        {
            init_settings.insert("theme".to_string(), Value::String(name));
        }
        let active_tid = init_settings
            .get("theme")
            .and_then(Value::as_str)
            .filter(|s| !s.is_empty())
            .unwrap_or("macos-dark")
            .to_string();
        let init_rprefs = crate::theme_registry::ThemeResolvePrefs {
            accent: init_settings
                .get("accent")
                .and_then(Value::as_str)
                .map(str::to_string),
            glass_style: init_settings
                .get("glassStyle")
                .and_then(Value::as_str)
                .map(str::to_string),
            glass_radius: init_settings
                .get("glassRadius")
                .and_then(Value::as_i64)
                .map(|n| n as i32),
            glass_tint: init_settings
                .get("glassTint")
                .and_then(Value::as_str)
                .map(str::to_string),
        };
        init_settings.insert(
            "resolvedTheme".to_string(),
            crate::theme_registry::resolve_theme(&active_tid, &init_rprefs),
        );
        let last_settings = Some(Value::Object(init_settings));

        Ok(Self {
            desk,
            display,
            text_engine,
            source_images: SourceImageCache::with_limits(src_cap, src_bytes),
            images: ImageTable::with_limits(strip_cap, strip_bytes),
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
            wm_dirty: false,
            last_trim_us: 0,
            trim_image_activity: 0,
            last_settings,
            ime,
            ime_hw_capture,
        })
    }

    /// Registers this process's logical app identity in `/tmp/nsh-procs/<pid>`
    /// so `/bin/taskmgr` labels the real OS process with its app id & source path.
    fn write_proc_identity(app_id: &str, title: &str, source_path: &str) {
        let _ = fs::create_dir_all(NSH_PROCS_DIR);
        let pid = std::process::id();
        let clean = |s: &str| s.replace(['\t', '\n', '\r'], " ");
        let body = format!("{}\t{}\t{}\n", clean(app_id), clean(title), clean(source_path));
        let _ = fs::write(format!("{NSH_PROCS_DIR}/{pid}"), body);
    }

    /// Removes `/tmp/nsh-procs/<pid>` on clean exit.
    fn remove_proc_identity() {
        let pid = std::process::id();
        let _ = fs::remove_file(format!("{NSH_PROCS_DIR}/{pid}"));
    }

    /// Reclaims SHM framebuffers of windows that have stayed occluded,
    /// minimized, or hidden for at least `BG_RECLAIM_DELAY_US`.
    fn reclaim_background_surfaces(&mut self, now: u64) {
        let mut any_reclaimed = false;
        let mut has_live_surface = false;
        for app in &mut self.apps {
            for slot in app.slots.values_mut() {
                if !slot.reclaimed
                    && slot.is_reclaimable()
                    && (slot.lifecycle >= lifecycle::BACKGROUND
                        || slot.conf.state == win_state::MINIMIZED
                        || !slot.shown)
                {
                    if slot.bg_since_us == 0 {
                        slot.note_background(now);
                    } else if now.saturating_sub(slot.bg_since_us) >= BG_RECLAIM_DELAY_US
                        && slot.reclaim_surface(&self.desk)
                    {
                        any_reclaimed = true;
                    }
                }
                if !slot.reclaimed {
                    has_live_surface = true;
                }
            }
        }
        // Keep strips referenced by `last_frame` so `restore_surface` paints
        // pixel-identically with zero flash, while dropping decoded file caches
        // and any historical bitmap strips no longer referenced by current frames.
        if any_reclaimed && !has_live_surface {
            self.source_images.clear();
            crate::desk_ffi::trim_wallpaper(0);
            let mut keep = std::collections::HashSet::new();
            for app in &self.apps {
                for slot in app.slots.values() {
                    slot.collect_image_ids(&mut keep);
                }
            }
            let freed = self.images.retain_ids(&keep);
            if freed > 0 {
                klog_line(&format!(
                    "nsh: background cache trim freed {} KiB unused strips (kept {})",
                    freed / 1024,
                    keep.len()
                ));
            }
        }
    }

    fn all_surfaces_reclaimed(&self) -> bool {
        if self.mode.is_privileged_shell() || self.apps.is_empty() {
            return false;
        }
        let mut saw_slot = false;
        for app in &self.apps {
            for slot in app.slots.values() {
                saw_slot = true;
                if !slot.reclaimed {
                    return false;
                }
            }
        }
        saw_slot
    }

    /// Returns the timestamp when the sole isolated app became eligible for
    /// deep background hibernation, or `None` if it must stay alive.
    fn eligible_hibernate_since_us(&self) -> Option<u64> {
        if self.mode != RuntimeMode::App || self.apps.len() != 1 {
            return None;
        }
        let app = &self.apps[0];
        if !app.hibernatable || app.keep_alive || !app.had_windows || app.ended {
            return None;
        }
        let mut latest_bg_us = 0u64;
        let mut has_normal = false;
        for slot in app.slots.values() {
            if slot.role != Role::Normal || !slot.reclaimed || slot.bg_since_us == 0 {
                return None;
            }
            let live_mode = shell_mode_for_path(&load_session_shell());
            let bg_ok = if live_mode == "mobile" {
                slot.lifecycle >= lifecycle::BACKGROUND
                    || slot.conf.state == win_state::MINIMIZED
                    || !slot.shown
            } else {
                slot.conf.state == win_state::MINIMIZED || !slot.shown
            };
            if !bg_ok {
                return None;
            }
            has_normal = true;
            latest_bg_us = latest_bg_us.max(slot.bg_since_us);
        }
        has_normal.then_some(latest_bg_us)
    }

    fn next_hibernate_wait_ms(&self, now: u64) -> Option<i32> {
        let since = self.eligible_hibernate_since_us()?;
        let delay = hibernate::effective_hibernate_delay_us()?;
        let deadline = since.saturating_add(delay);
        let rem_us = deadline.saturating_sub(now);
        let rem_ms = (rem_us / 1000).min(i32::MAX as u64) as i32;
        Some(rem_ms.max(50))
    }

    /// Snapshots and terminates an isolated app that has stayed in background
    /// past `effective_hibernate_delay_us()`, freeing 100% of its private RAM.
    fn maybe_hibernate_background_app(&mut self, now: u64) -> bool {
        let Some(since) = self.eligible_hibernate_since_us() else {
            return false;
        };
        let Some(delay) = hibernate::effective_hibernate_delay_us() else {
            return false;
        };
        if now.saturating_sub(since) < delay {
            return false;
        }

        // Notify the app synchronously so it can push its latest UI state via `ewok.state.save`.
        let _ = self.apps[0]
            .host
            .send("ewok.lifecycle.willHibernate", json!({ "reason": "background_timeout" }));
        for _ in 0..2 {
            let _ = self.apps[0].pump();
            self.serve_all_services();
        }

        // Re-check after `willHibernate` in case the app opted into keep-alive or exited.
        if self.apps.is_empty() || self.apps[0].keep_alive || self.apps[0].ended {
            return false;
        }

        let app = &self.apps[0];
        let Some(primary) = app
            .slots
            .get(&0)
            .or_else(|| app.slots.values().find(|s| s.role == Role::Normal))
        else {
            return false;
        };
        let orig_win_id = primary.conf.win_id;
        if orig_win_id <= 0 {
            return false;
        }
        let tid = hibernate::tombstone_id_for_win(orig_win_id);
        let title = if !primary.title().is_empty() {
            primary.title().to_string()
        } else {
            app.title.clone()
        };
        let snap = HibernateSnapshot {
            id: tid,
            orig_win_id,
            app_id: app.app_id.clone(),
            short_id: app.short_id.clone(),
            title,
            source_path: app.source_path.clone(),
            hibernated_at_us: now,
            bounds: HibernateBounds {
                x: primary.conf.x,
                y: primary.conf.y,
                w: primary.conf.w,
                h: primary.conf.h,
                was_maximized: primary.was_maximized,
            },
            state: app.saved_state.clone(),
        };

        match hibernate::write_snapshot(&snap) {
            Ok(bytes) => {
                klog_line(&format!(
                    "nsh: hibernated '{}' (pid={}, win={}, tombstone={}, snap={}B)",
                    snap.app_id,
                    std::process::id(),
                    orig_win_id,
                    tid,
                    bytes
                ));
                true
            }
            Err(err) => {
                klog_line(&format!(
                    "nsh: hibernate snapshot failed for '{}': {err}",
                    snap.app_id
                ));
                // Back off so a transient ramfs error never spins the event loop.
                for slot in self.apps[0].slots.values_mut() {
                    if slot.bg_since_us > 0 {
                        slot.bg_since_us = now;
                    }
                }
                false
            }
        }
    }

    /// Gives back memory only an animation or a first paint needed.
    fn trim_idle_caches(&mut self, now: u64) {
        if now.saturating_sub(self.last_trim_us) < CACHE_IDLE_US {
            return;
        }
        self.last_trim_us = now;
        crate::desk_ffi::trim_wallpaper(CACHE_IDLE_US);
        let activity = self.source_images.activity();
        if activity == self.trim_image_activity && !self.source_images.is_empty() {
            self.source_images.clear();
        }
        self.trim_image_activity = activity;
    }

    /// Logs what this process really holds (`ps` HEAP is only the break's high-water mark).
    ///
    /// Triggered by a `mem` line in `/tmp/nsh.shell.cmd`.
    fn log_memory(&self) {
        let [live, holes, used, hole_bytes, wallpaper] = crate::desk_ffi::mem_stat();
        klog_line(&format!(
            "nsh-mem: mode={:?} live={}K/{live} hole={}K/{holes} wallpaper={}K src_img={}K/{} strips={}K/{} apps={}",
            self.mode,
            used / 1024,
            hole_bytes / 1024,
            wallpaper / 1024,
            self.source_images.total_bytes() / 1024,
            self.source_images.len(),
            self.images.total_bytes() / 1024,
            self.images.len(),
            self.apps.len(),
        ));
    }

    /// Loads and starts an NSH app inside this isolated runtime process.
    pub fn launch_app(&mut self, target: &str, app_id: Option<&str>) -> Result<u32, String> {
        self.launch_app_with_restore(target, app_id, None)
    }

    /// Loads and starts an NSH app, optionally restoring saved state & bounds
    /// from a prior deep background hibernation snapshot.
    pub fn launch_app_with_restore(
        &mut self,
        target: &str,
        app_id: Option<&str>,
        restore: Option<HibernateSnapshot>,
    ) -> Result<u32, String> {
        let t0 = time_us();
        let was_restored = restore.is_some();
        let restored_state_bytes = restore
            .as_ref()
            .and_then(|s| s.state.as_ref())
            .and_then(|v| serde_json::to_string(v).ok())
            .map_or(0, |s| s.len());
        let loaded = load_app(target, app_id)?;
        let t_load = time_us();
        let id = self.next_instance_id;
        self.next_instance_id += 1;
        let name = loaded.app_id.clone();
        let title = loaded.title.clone();

        let mut inst = AppInstance::start(
            id,
            target,
            loaded,
            restore,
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
        if inst.is_shell && self.mode.is_privileged_shell() {
            let _ = inst.host.send("ewok.ime.state", self.ime.state_json());
        }
        let t_engine = time_us();
        inst.paint_and_flush(
            &self.desk,
            &self.text_engine,
            &mut self.source_images,
            &mut self.images,
            &mut self.win_index,
        );
        let t_paint = time_us();

        let dt_us = t_paint.saturating_sub(t0);
        inst.cpu_us_total = inst.cpu_us_total.saturating_add(dt_us);
        let dt_ms = dt_us / 1000;
        self.apps.push(inst);
        Self::write_proc_identity(&name, &title, target);
        if was_restored {
            klog_line(&format!(
                "nsh: restored '{}' from hibernate snapshot (pid={}, {dt_ms} ms [load={:.1}ms engine={:.1}ms paint={:.1}ms], state={}B)",
                name,
                std::process::id(),
                t_load.saturating_sub(t0) as f64 / 1000.0,
                t_engine.saturating_sub(t_load) as f64 / 1000.0,
                t_paint.saturating_sub(t_engine) as f64 / 1000.0,
                restored_state_bytes,
            ));
        } else {
            klog_line(&format!(
                "nsh: launched '{name}' from {target} (pid={}, {dt_ms} ms [load={:.1}ms engine={:.1}ms paint={:.1}ms], mode={:?})",
                std::process::id(),
                t_load.saturating_sub(t0) as f64 / 1000.0,
                t_engine.saturating_sub(t_load) as f64 / 1000.0,
                t_paint.saturating_sub(t_engine) as f64 / 1000.0,
                self.mode,
            ));
        }
        Ok(id)
    }

    /// Runs the process event loop until the app exits (or forever in `--shell` mode).
    pub fn run(&mut self) {
        let mut last_shell_check_us = time_us();

        loop {
            // 1. Drain pending `ewok.*` service calls & native terminal I/O.
            self.serve_all_services();
            for app in &mut self.apps {
                app.drain_terminal_events();
            }

            // 2. Pump engines, apply window commands, paint & flush dirty surfaces.
            let mut next_wakeup: Option<Instant> = None;
            let now_inst = Instant::now();
            for app in &mut self.apps {
                let t0 = time_us();
                if let Ok(mut t) = app.tree.lock() {
                    if let Some(sb_dl) = t.expire_overlay_scrollbars(now_inst) {
                        next_wakeup = Some(match next_wakeup {
                            Some(cur) => cur.min(sb_dl),
                            None => sb_dl,
                        });
                    }
                    if let Some(sc_dl) = app.input.tick_scroll(&mut t, &app.control, now_inst) {
                        next_wakeup = Some(match next_wakeup {
                            Some(cur) => cur.min(sc_dl),
                            None => sc_dl,
                        });
                    }
                }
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

            // 4. Reap ended app and exit isolated process so the kernel reclaims 100% of RAM.
            let _ = self.reap_ended_apps();
            if !self.mode.is_resident() && self.apps.is_empty() {
                klog_line(&format!(
                    "nsh: app exited (pid={}), shutting down",
                    std::process::id()
                ));
                break;
            }

            // 5. Poll privileged `--shell` control commands & shell hot-switch triggers.
            let now_poll = time_us();
            if self.mode.is_privileged_shell()
                && now_poll.saturating_sub(last_shell_check_us) >= 60_000
            {
                last_shell_check_us = now_poll;
                self.poll_shell_switch();
            }

            self.reclaim_background_surfaces(now_poll);
            if self.maybe_hibernate_background_app(now_poll) {
                break;
            }
            self.trim_idle_caches(now_poll);

            // 6. Wait for the next `deskd` event (bounded by timer wakeup or shell poll).
            // When an isolated app has all surfaces reclaimed in the background,
            // sleep up to 10 s (or until the deep-hibernate deadline) between idle
            // housekeeping ticks (`desk_wait_event` still wakes in microseconds).
            let mut wait_ms = if self.wm_dirty {
                50
            } else if self.mode.is_privileged_shell() {
                60
            } else if self.all_surfaces_reclaimed() && capture_wait_ms.is_none() {
                10_000
            } else {
                250
            };
            if let Some(h_ms) = self.next_hibernate_wait_ms(now_poll) {
                wait_ms = wait_ms.min(h_ms);
            }
            if let Some(c_ms) = capture_wait_ms {
                wait_ms = wait_ms.min(c_ms);
            }
            if crate::desk_ffi::term_active_count() > 0 && !self.all_surfaces_reclaimed() {
                wait_ms = wait_ms.min(16);
            }
            if let Some(dl) = next_wakeup {
                let rem = dl.saturating_duration_since(Instant::now());
                let rem_ms = rem.as_millis().min(i32::MAX as u128) as i32;
                wait_ms = wait_ms.min(rem_ms.max(1));
            }
            if self.any_pending_wake() || crate::desk_ffi::term_has_events() {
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
        crate::desk_ffi::term_shutdown_all();
        Self::remove_proc_identity();
    }

    fn any_pending_wake(&self) -> bool {
        self.apps
            .iter()
            .any(|a| !a.wake_rx.is_empty() || !a.services_rx.is_empty())
    }

    fn serve_all_services(&mut self) {
        let mut pending_shell_switch: Option<String> = None;
        let mut pending_shell_cmds: Vec<Value> = Vec::new();
        let mut bg_updates: Vec<(usize, String, Option<Value>)> = Vec::new();
        let mut broadcasts: Vec<(String, Value)> = Vec::new();
        let mut refresh_display = false;
        let mut refresh_wm = false;
        let mut ime_broadcast = false;
        let runtime_is_privileged = self.mode.is_privileged_shell();

        for (idx, app) in self.apps.iter_mut().enumerate() {
            let caller_win_id = app.primary_desk_win_id();
            let caller_inst_id = app.instance_id;
            let caller_is_shell = app.is_shell && runtime_is_privileged;
            while let Ok(req) = app.services_rx.try_recv() {
                if req.name.starts_with("ime.") {
                    let args = req.call.data();
                    match req.name {
                        "ime.catalog" => {
                            req.call.reply(Ok(
                                json!({ "ok": true, "catalog": ImeManager::catalog_json() }),
                            ));
                        }
                        "ime.state" => {
                            if !runtime_is_privileged {
                                self.ime.load_persisted();
                            }
                            req.call.reply(Ok(
                                json!({ "ok": true, "state": self.ime.state_json() }),
                            ));
                        }
                        "ime.selectSource" => {
                            if args.get("next").and_then(Value::as_bool).unwrap_or(false) {
                                let _ = self.ime.cycle_source();
                            } else if let Some(id) = args.get("id").and_then(Value::as_str) {
                                let _ = self.ime.select_source(id);
                            }
                            if runtime_is_privileged {
                                if let Some((pe, cb, ce)) = self.ime.take_preedit_delta() {
                                    let _ = self.desk.ime_preedit(0, &pe, cb, ce);
                                }
                                let cap = self.ime.should_capture_hardware_keys();
                                if cap != self.ime_hw_capture {
                                    self.ime_hw_capture = cap;
                                    let _ = self.desk.ime_set_active(cap, 0);
                                }
                                ime_broadcast = true;
                            } else {
                                pending_shell_cmds.push(json!({
                                    "cmd": "ime.selectSource",
                                    "id": self.ime.active_id(),
                                }));
                            }
                            req.call.reply(Ok(
                                json!({ "ok": true, "state": self.ime.state_json() }),
                            ));
                        }
                        "ime.setSources" => {
                            self.ime.apply_config_json(args, true);
                            if runtime_is_privileged {
                                if let Some((pe, cb, ce)) = self.ime.take_preedit_delta() {
                                    let _ = self.desk.ime_preedit(0, &pe, cb, ce);
                                }
                                let cap = self.ime.should_capture_hardware_keys();
                                if cap != self.ime_hw_capture {
                                    self.ime_hw_capture = cap;
                                    let _ = self.desk.ime_set_active(cap, 0);
                                }
                                ime_broadcast = true;
                            } else {
                                pending_shell_cmds.push(json!({
                                    "cmd": "ime.setSources",
                                    "config": args.clone(),
                                }));
                            }
                            req.call.reply(Ok(
                                json!({ "ok": true, "state": self.ime.state_json() }),
                            ));
                        }
                        "ime.key" => {
                            if !caller_is_shell {
                                req.call
                                    .reply(Err("access denied: ime.key requires shell role".to_string()));
                                continue;
                            }
                            let keycode =
                                args.get("keycode").and_then(Value::as_u64).unwrap_or(0) as u32;
                            let modifiers =
                                args.get("modifiers").and_then(Value::as_u64).unwrap_or(0) as u32;
                            let ascii = args
                                .get("ascii")
                                .and_then(Value::as_u64)
                                .map(|v| (v & 0xFF) as u8)
                                .or_else(|| {
                                    args.get("ch")
                                        .and_then(Value::as_str)
                                        .and_then(|s| s.as_bytes().first().copied())
                                        .filter(|&b| (0x20..0x7f).contains(&b))
                                })
                                .unwrap_or(0);
                            let outcome = self.ime.process_key_event(keycode, true, modifiers, ascii);
                            let _ = self.ime.process_key_event(keycode, false, modifiers, 0);
                            if !outcome.consumed {
                                let _ = self.desk.inject_key(keycode, true, modifiers, ascii as u32);
                                let _ = self.desk.inject_key(keycode, false, modifiers, 0);
                            } else {
                                if let Some(ref commit) = outcome.commit {
                                    let _ = self.desk.ime_commit(0, commit);
                                }
                                if let Some((pe, cb, ce)) = self.ime.take_preedit_delta() {
                                    let _ = self.desk.ime_preedit(0, &pe, cb, ce);
                                }
                                if outcome.state_changed {
                                    ime_broadcast = true;
                                }
                            }
                            req.call.reply(Ok(json!({
                                "ok": true,
                                "consumed": outcome.consumed,
                                "state": self.ime.state_json(),
                            })));
                        }
                        "ime.pick" => {
                            if !caller_is_shell {
                                req.call
                                    .reply(Err("access denied: ime.pick requires shell role".to_string()));
                                continue;
                            }
                            let outcome = if args.get("reset").and_then(Value::as_bool).unwrap_or(false) {
                                self.ime.reset_composition();
                                EngineOutcome::consumed_preedit_cleared()
                            } else if args.get("raw").and_then(Value::as_bool).unwrap_or(false) {
                                self.ime.commit_raw()
                            } else if let Some(delta) = args.get("delta").and_then(Value::as_i64) {
                                self.ime.page_candidates(delta as i32)
                            } else if let Some(index) = args.get("index").and_then(Value::as_u64) {
                                self.ime.select_candidate(index as usize)
                            } else {
                                EngineOutcome::consumed_noop()
                            };
                            if let Some(ref commit) = outcome.commit {
                                let _ = self.desk.ime_commit(0, commit);
                            }
                            if let Some((pe, cb, ce)) = self.ime.take_preedit_delta() {
                                let _ = self.desk.ime_preedit(0, &pe, cb, ce);
                            }
                            ime_broadcast = true;
                            req.call.reply(Ok(
                                json!({ "ok": true, "state": self.ime.state_json() }),
                            ));
                        }
                        _ => {
                            req.call.reply(Err("unknown ime service".to_string()));
                        }
                    }
                    continue;
                }
                let target_win_id = match req.call.data().get("window").and_then(Value::as_str) {
                    Some(name) if !name.is_empty() => app.desk_win_id_for_name(name),
                    _ => caller_win_id,
                };
                let outcome = dispatch_service(
                    &self.desk,
                    &self.display,
                    target_win_id,
                    caller_inst_id,
                    caller_is_shell,
                    runtime_is_privileged,
                    app.saved_state.as_ref(),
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
                        RuntimeAction::TrackTerm { sid } => {
                            if !app.term_sessions.contains(&sid) {
                                app.term_sessions.push(sid);
                            }
                        }
                        RuntimeAction::UntrackTerm { sid } => {
                            app.term_sessions.retain(|&s| s != sid);
                            app.term_utf8_tail.remove(&sid);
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
                        RuntimeAction::ForwardShellCommand { command } => {
                            pending_shell_cmds.push(command);
                        }
                        RuntimeAction::SaveAppState { state } => {
                            app.saved_state = if state.is_null() { None } else { Some(state) };
                        }
                        RuntimeAction::SetKeepAlive { active } => {
                            app.keep_alive = active;
                        }
                        RuntimeAction::RefreshWmWindows => {
                            refresh_wm = true;
                        }
                    }
                }
            }
        }

        if refresh_wm {
            self.wm_dirty = true;
        }
        if refresh_display {
            self.refresh_display();
        }
        if ime_broadcast {
            self.broadcast_ime_state();
        }

        for (name, mut payload) in broadcasts {
            if name == "ewok.settings.changed" {
                self.merge_and_persist_settings(&payload);
                if let Some(ref cur) = self.last_settings
                    && let Some(rt) = cur.get("resolvedTheme")
                    && let Some(obj) = payload.as_object_mut()
                {
                    obj.insert("resolvedTheme".to_string(), rt.clone());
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

        if let Some(shell) = pending_shell_switch {
            if self.mode.is_privileged_shell() {
                self.switch_shell(&shell);
            } else {
                // Isolated unprivileged app (e.g. System Settings): hand off to `--shell`
                // through the race-free per-command queue (`SHELL_CTL_DIR/c.<pid>.<seq>`)
                // so EwokOS `ramfsd` never suffers partial-read / open-fd unlink races on
                // a shared single file.
                pending_shell_cmds.push(json!({
                    "op": "shell.switch",
                    "shell": shell,
                }));
                let mode = crate::tsx_loader::shell_mode_for_path(&shell);
                for app in &self.apps {
                    let _ = app.host.send(
                        "ewok.session.changed",
                        json!({ "shell": shell, "mode": mode }),
                    );
                }
            }
        }

        if !pending_shell_cmds.is_empty() {
            use std::sync::atomic::{AtomicU32, Ordering};
            static CTL_SEQ: AtomicU32 = AtomicU32::new(1);

            for cmd in pending_shell_cmds {
                if self.mode.is_privileged_shell() {
                    self.execute_shell_command(&cmd);
                } else if let Ok(line) = serde_json::to_string(&cmd) {
                    let _ = fs::create_dir_all(SHELL_CTL_DIR);
                    let pid = std::process::id();
                    let seq = CTL_SEQ.fetch_add(1, Ordering::Relaxed);
                    let payload = format!("{line}\n");
                    let staging = format!("{SHELL_CTL_DIR}/w.{pid}.{seq}");
                    let ready = format!("{SHELL_CTL_DIR}/c.{pid}.{seq}");
                    // Write + close staging file completely BEFORE exposing as `c.*`
                    // so the shell never opens or unlinks an fd-open ramfs inode.
                    let ok = if fs::write(&staging, payload.as_bytes()).is_ok() {
                        if fs::rename(&staging, &ready).is_ok() {
                            true
                        } else {
                            let _ = fs::remove_file(&staging);
                            fs::write(&ready, payload.as_bytes()).is_ok()
                        }
                    } else {
                        false
                    };
                    if !ok {
                        klog_line(&format!("nsh: failed to forward shell cmd: {line}"));
                    }
                }
            }
        }
    }

    fn poll_shell_switch(&mut self) {
        // Drain race-free per-command files from `/tmp/nsh.shell.d/c.*`.
        // Senders finish writing & closing `w.*` before renaming to `c.*`, and we
        // finish reading & closing each `c.*` before unlinking it — zero open-fd
        // overlap in EwokOS `ramfsd`.
        if let Ok(entries) = fs::read_dir(SHELL_CTL_DIR) {
            let mut ready_files: Vec<String> = entries
                .flatten()
                .filter_map(|e| {
                    let name = e.file_name().into_string().ok()?;
                    name.starts_with("c.").then_some(name)
                })
                .collect();
            ready_files.sort();
            for name in ready_files {
                let path = format!("{SHELL_CTL_DIR}/{name}");
                let Ok(content) = fs::read_to_string(&path) else {
                    continue;
                };
                if !content.ends_with('\n') {
                    // Fallback direct-write still in flight; retry next tick.
                    continue;
                }
                let _ = fs::remove_file(&path);
                for line in content.lines() {
                    let trimmed = line.trim();
                    if trimmed.is_empty() {
                        continue;
                    }
                    if trimmed == "mem" {
                        self.log_memory();
                        continue;
                    }
                    match serde_json::from_str::<Value>(trimmed) {
                        Ok(cmd) => self.execute_shell_command(&cmd),
                        Err(e) => klog_line(&format!("nsh-shell: invalid ctl cmd '{trimmed}': {e}")),
                    }
                }
            }
        }

        // Legacy single-file hook (e.g. manual `echo mem > /tmp/nsh.shell.cmd`).
        // Truncate in-place — NEVER rename/unlink a shared file on ramfsd.
        if let Ok(raw_cmds) = fs::read_to_string(SHELL_CTL_PATH)
            && !raw_cmds.trim().is_empty()
        {
            let _ = fs::write(SHELL_CTL_PATH, "");
            for line in raw_cmds.lines() {
                let trimmed = line.trim();
                if trimmed.is_empty() {
                    continue;
                }
                if trimmed == "mem" {
                    self.log_memory();
                    continue;
                }
                match serde_json::from_str::<Value>(trimmed) {
                    Ok(cmd) => self.execute_shell_command(&cmd),
                    Err(e) => klog_line(&format!("nsh-shell: invalid ctl cmd '{trimmed}': {e}")),
                }
            }
        }

        let Ok(raw) = fs::read_to_string(SHELL_SWITCH_PATH) else {
            return;
        };
        if !raw.ends_with('\n') {
            // Direct write still in flight on ramfsd; retry next tick without unlinking.
            return;
        }
        let _ = fs::remove_file(SHELL_SWITCH_PATH);
        let target = raw.trim();
        if crate::tsx_loader::is_valid_shell_target(target) {
            self.switch_shell(target);
        }
    }

    fn execute_shell_command(&mut self, cmd: &Value) {
        let Some(op) = cmd.get("op").and_then(Value::as_str) else {
            return;
        };
        match op {
            "theme.set" => {
                // Persist /tmp/desk-settings.json FIRST (single authoritative writer)
                // BEFORE `desk.set_theme` broadcasts DESK_EVT_THEME_CHANGED to all apps,
                // guaranteeing every app reads the freshly written snapshot with zero races.
                if let Some(bc) = cmd.get("broadcast") {
                    self.merge_and_persist_settings(bc);
                }
                let flags = cmd.get("flags").and_then(Value::as_u64).unwrap_or(0) as u32;
                let scheme = cmd.get("scheme").and_then(Value::as_u64).unwrap_or(0) as u32;
                let accent = cmd.get("accent").and_then(Value::as_u64).unwrap_or(0) as u32;
                let theme = cmd
                    .get("theme")
                    .and_then(Value::as_str)
                    .filter(|s| !s.is_empty());
                let rc = self.desk.set_theme(flags, scheme, accent, theme);
                if rc != 0 {
                    klog_line(&format!("nsh-shell: delegated theme.set failed (rc={rc})"));
                }
                if let Some(bc) = cmd.get("broadcast") {
                    for app in &self.apps {
                        let _ = app.host.send("ewok.settings.changed", bc.clone());
                    }
                }
            }
            "window.setTransform" => {
                let int = |k: &str| cmd.get(k).and_then(Value::as_i64).unwrap_or(0) as i32;
                let win_id = int("winId");
                // Apps may move each other's windows, never the shell's own surfaces.
                let is_app_window = self.desk.win_list(0).iter().any(|w| {
                    w.win_id == win_id && matches!(w.kind, win_type::NORMAL | win_type::DIALOG)
                });
                if is_app_window {
                    let rc = self.desk.set_transform(
                        win_id,
                        int("flags") as u32,
                        int("tx"),
                        int("ty"),
                        int("scaleX"),
                        int("scaleY"),
                        int("opacity") as u32,
                        int("durationMs") as u32,
                    );
                    if rc != 0 {
                        klog_line(&format!(
                            "nsh-shell: delegated window.setTransform({win_id}) failed (rc={rc})"
                        ));
                    }
                }
            }
            "display.setMode" => {
                let w = cmd.get("width").and_then(Value::as_u64).unwrap_or(0) as u32;
                let h = cmd.get("height").and_then(Value::as_u64).unwrap_or(0) as u32;
                if w >= 640 && h >= 480 {
                    let rc = self.desk.set_display_mode(0, w, h);
                    if rc == 0 {
                        self.refresh_display();
                    } else {
                        klog_line(&format!(
                            "nsh-shell: delegated display.setMode({w}x{h}) failed (rc={rc})"
                        ));
                    }
                }
            }
            "ime.selectSource" => {
                if let Some(id) = cmd.get("id").and_then(Value::as_str) {
                    let _ = self.ime.select_source(id);
                } else {
                    let _ = self.ime.cycle_source();
                }
                self.sync_ime_to_desk_and_shell(None, true);
            }
            "ime.setSources" => {
                if let Some(cfg) = cmd.get("config") {
                    self.ime.apply_config_json(cfg, true);
                    self.sync_ime_to_desk_and_shell(None, true);
                }
            }
            "shell.switch" => {
                if let Some(target) = cmd.get("shell").and_then(Value::as_str) {
                    self.switch_shell(target);
                }
            }
            "display.setConfig" => {
                let mask = cmd.get("mask").and_then(Value::as_u64).unwrap_or(0) as u32;
                let rot = cmd.get("rotation").and_then(Value::as_u64).unwrap_or(0) as u32;
                let scale = cmd.get("scale").and_then(Value::as_u64).unwrap_or(0) as u32;
                if mask != 0 {
                    let rc = self.desk.set_display_config(0, mask, rot, scale);
                    if rc == 0 {
                        self.refresh_display();
                    } else {
                        klog_line(&format!(
                            "nsh-shell: delegated display.setConfig(mask={mask}) failed (rc={rc})"
                        ));
                    }
                }
            }
            _ => {}
        }
    }

    fn switch_shell(&mut self, target: &str) {
        if !crate::tsx_loader::is_valid_shell_target(target) {
            klog_line(&format!("nsh-shell: invalid switch target: {target}"));
            return;
        }
        if self.apps.iter().any(|a| a.is_shell && a.source_path == target) {
            // Notify active shell so it can re-assert its authoritative WM policy
            // (preserving flags like NO_IMPLICIT_MENUBAR for Win11 themes).
            let mode = crate::tsx_loader::shell_mode_for_path(target);
            for app in &self.apps {
                let _ = app.host.send(
                    "ewok.session.changed",
                    json!({ "shell": target, "mode": mode }),
                );
            }
            return;
        }
        klog_line(&format!("nsh-shell: live switching active shell -> {target}"));

        // Remember currently active shell instance(s) so we keep their surfaces on
        // screen until the replacement shell has painted (no black flash frame),
        // while immediately revoking their shell privilege and draining queued
        // requests so the outgoing shell can never clobber the incoming shell's
        // WM policy or display insets during warm-pump.
        let mut old_shell_ids: Vec<u32> = Vec::new();
        for app in &mut self.apps {
            if app.is_shell {
                old_shell_ids.push(app.instance_id);
                app.is_shell = false;
                while app.services_rx.try_recv().is_ok() {}
            }
        }

        let new_id = match self.launch_app(target, None) {
            Ok(id) => id,
            Err(err) => {
                for app in &mut self.apps {
                    if old_shell_ids.contains(&app.instance_id) {
                        app.is_shell = true;
                    }
                }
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
        // Evict raster strips & decoded source icons owned by the previous shell
        // so desktop <-> desktop-mobile switches do not accumulate stale strips.
        self.source_images.clear();
        self.images.clear();
        self.last_trim_us = time_us();
        self.trim_image_activity = self.source_images.activity();

        self.wm_dirty = true;
        let mode = crate::tsx_loader::shell_mode_for_path(target);
        for app in &self.apps {
            let _ = app.host.send(
                "ewok.session.changed",
                json!({ "shell": target, "mode": mode }),
            );
        }
    }

    fn broadcast_ime_state(&self) {
        let payload = self.ime.state_json();
        for app in &self.apps {
            if app.is_shell {
                let _ = app.host.send("ewok.ime.state", payload.clone());
            }
        }
    }

    fn sync_ime_to_desk_and_shell(&mut self, outcome: Option<EngineOutcome>, force_broadcast: bool) {
        let mut changed = force_broadcast;
        if let Some(out) = outcome {
            if let Some(ref text) = out.commit {
                let _ = self.desk.ime_commit(0, text);
            }
            if out.state_changed {
                changed = true;
            }
        }
        if let Some((preedit, cb, ce)) = self.ime.take_preedit_delta() {
            let _ = self.desk.ime_preedit(0, &preedit, cb, ce);
            changed = true;
        }
        let cap = self.ime.should_capture_hardware_keys();
        if cap != self.ime_hw_capture {
            self.ime_hw_capture = cap;
            let _ = self.desk.ime_set_active(cap, 0);
        }
        if changed {
            self.broadcast_ime_state();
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
        if reaped && self.apps.is_empty() {
            self.source_images.clear();
            self.images.clear();
        }
        reaped
    }

    fn merge_and_persist_settings(&mut self, patch: &Value) {
        match (&mut self.last_settings, patch) {
            (Some(Value::Object(dst)), Value::Object(src)) => {
                for (k, v) in src {
                    if k != "resolvedTheme" {
                        dst.insert(k.clone(), v.clone());
                    }
                }
            }
            _ => {
                self.last_settings = Some(patch.clone());
            }
        }
        if let Some(Value::Object(cur)) = &mut self.last_settings {
            let mut to_persist = cur.clone();
            to_persist.remove("resolvedTheme");
            if let Ok(text) = serde_json::to_string(&Value::Object(to_persist)) {
                let _ = fs::write(DESK_SETTINGS_PATH, text);
            }
            let tid = cur
                .get("theme")
                .and_then(Value::as_str)
                .filter(|s| !s.is_empty())
                .map(str::to_string)
                .or_else(|| self.desk.get_theme().map(|(_, _, _, n)| n))
                .unwrap_or_else(|| "macos-dark".to_string());
            if !tid.is_empty() {
                let _ = fs::write("/tmp/desk-theme.txt", &tid);
            }
            let rprefs = crate::theme_registry::ThemeResolvePrefs {
                accent: cur
                    .get("accent")
                    .and_then(Value::as_str)
                    .map(str::to_string),
                glass_style: cur
                    .get("glassStyle")
                    .and_then(Value::as_str)
                    .map(str::to_string),
                glass_radius: cur
                    .get("glassRadius")
                    .and_then(Value::as_i64)
                    .map(|n| n as i32),
                glass_tint: cur
                    .get("glassTint")
                    .and_then(Value::as_str)
                    .map(str::to_string),
            };
            cur.insert(
                "resolvedTheme".to_string(),
                crate::theme_registry::resolve_theme(&tid, &rprefs),
            );
        }
    }

    fn push_env_to_all(&mut self) {
        let scale = display_scale(&self.display);
        for app in &mut self.apps {
            app.input.set_ui_scale(scale);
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
                app.input.set_ui_scale(new_scale);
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
                // Cross-process sync: read the serialized /tmp/desk-settings.json snapshot
                // written by `--shell` prior to broadcasting THEME_CHANGED, with pure-IPC
                // `desk.get_theme()` fallback so apps still switch themes even without /tmp.
                let mut synced = fs::read_to_string(DESK_SETTINGS_PATH)
                    .ok()
                    .and_then(|text| serde_json::from_str::<Value>(&text).ok())
                    .and_then(|v| v.as_object().cloned())
                    .unwrap_or_default();
                if !synced.contains_key("theme")
                    && let Some((_, scheme, accent, name)) = self.desk.get_theme()
                {
                    if !name.is_empty() {
                        synced.insert("theme".to_string(), Value::String(name));
                    }
                    synced.insert(
                        "colorScheme".to_string(),
                        Value::String(if scheme == 1 { "dark" } else { "light" }.to_string()),
                    );
                    if accent != 0 {
                        synced.insert(
                            "accent".to_string(),
                            Value::String(format!("#{:06x}", accent & 0x00ff_ffff)),
                        );
                    }
                }
                if !synced.is_empty() {
                    let theme_id = synced
                        .get("theme")
                        .and_then(Value::as_str)
                        .filter(|s| !s.is_empty())
                        .map(str::to_string)
                        .or_else(|| self.desk.get_theme().map(|(_, _, _, n)| n))
                        .unwrap_or_else(|| "macos-dark".to_string());
                    let rprefs = crate::theme_registry::ThemeResolvePrefs {
                        accent: synced
                            .get("accent")
                            .and_then(Value::as_str)
                            .map(str::to_string),
                        glass_style: synced
                            .get("glassStyle")
                            .and_then(Value::as_str)
                            .map(str::to_string),
                        glass_radius: synced
                            .get("glassRadius")
                            .and_then(Value::as_i64)
                            .map(|n| n as i32),
                        glass_tint: synced
                            .get("glassTint")
                            .and_then(Value::as_str)
                            .map(str::to_string),
                    };
                    synced.insert(
                        "resolvedTheme".to_string(),
                        crate::theme_registry::resolve_theme(&theme_id, &rprefs),
                    );
                    let val = Value::Object(synced);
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
            evt::GLOBAL_KEY => {
                // Global hotkey grab id 1 = Ctrl+Space (switch active input source).
                if self.mode.is_privileged_shell() && ev.u1 != 0 && ev.u3 == 1 {
                    self.ime.reset_composition();
                    let _ = self.ime.cycle_source();
                    self.sync_ime_to_desk_and_shell(None, true);
                }
                return;
            }
            evt::TEXT_INPUT_STATE => {
                if self.mode.is_privileged_shell() {
                    let scale = display_scale(&self.display).max(1.0);
                    let rect = CaretRect {
                        x: (ev.i0 as f32 / scale).round() as i32,
                        y: (ev.i1 as f32 / scale).round() as i32,
                        w: (ev.i2 as f32 / scale).round() as i32,
                        h: (ev.i3 as f32 / scale).round() as i32,
                    };
                    let changed = self
                        .ime
                        .set_text_input_state(ev.win_id, ev.u0 != 0, ev.u1, ev.u2, rect);
                    if changed {
                        self.sync_ime_to_desk_and_shell(None, true);
                    }
                }
                return;
            }
            evt::IME_KEY => {
                if self.mode.is_privileged_shell() {
                    let keycode = ev.u0;
                    let pressed = ev.u1 != 0;
                    let modifiers = ev.u2;
                    let ascii = (ev.u3 & 0xFF) as u8;
                    let outcome = self.ime.process_key_event(keycode, pressed, modifiers, ascii);
                    if !outcome.consumed {
                        let _ = self.desk.inject_key(
                            keycode,
                            pressed,
                            modifiers,
                            if pressed { ascii as u32 } else { 0 },
                        );
                    } else {
                        self.sync_ime_to_desk_and_shell(Some(outcome), false);
                    }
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
                let mut needs_repaint = false;
                if let Some(slot) = app.slots.get_mut(&sid) {
                    slot.on_frame_done(&self.desk, &self.images);
                    needs_repaint = slot.repaint_pending;
                }
                if needs_repaint {
                    app.paint_and_flush(
                        &self.desk,
                        &self.text_engine,
                        &mut self.source_images,
                        &mut self.images,
                        &mut self.win_index,
                    );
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
                    if !is_min {
                        slot.was_maximized = ev.u0 == win_state::MAXIMIZED;
                    }
                    slot.conf.flags = ev.u1;
                    slot.conf.epoch = ev.u2;
                    if w != slot.surf.width || h != slot.surf.height {
                        slot.resize_surface(&self.desk, w, h);
                        slot.invalidate_frame();
                    }
                    if is_min {
                        slot.note_background(time_us());
                    } else if was_min {
                        slot.clear_background_timer();
                        // Immediately lift lifecycle out of BACKGROUND so the
                        // very next `paint_and_flush` paints & commits without
                        // waiting for a separate `WIN_LIFECYCLE` round-trip.
                        if slot.lifecycle >= lifecycle::BACKGROUND {
                            slot.lifecycle = lifecycle::INACTIVE;
                        }
                        if slot.reclaimed {
                            slot.restore_surface(&self.desk, &self.images);
                        }
                        slot.repaint_pending = true;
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
                    app.input.handle_window_blur(&mut t, &app.control);
                }
                if let Some(slot) = app.slots.get_mut(&sid) {
                    slot.last_input_state = Default::default();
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
                let scale = display_scale(&self.display);
                app.input.set_ui_scale(scale);
                let delta = wheel_axis_to_px(ev.i2, scale);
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
                // Per `desk/input.h`, `deskd` always delivers printable UTF-8
                // text via `DESK_EVT_TEXT_INPUT` (both physical and synthetic
                // keys), so pass `None` here to avoid double-inserting every
                // printable character into `<Input>` / `<Terminal>`.
                if let Some(root) = app.surfaces.by_sid(sid).map(|s| s.root)
                    && let Ok(mut t) = app.tree.lock()
                {
                    app.input.set_root(root);
                    app.input.handle_key(
                        &mut t,
                        &app.control,
                        action,
                        code,
                        None,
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
            evt::IME_PREEDIT => {
                let len = (ev.text_len as usize).min(ev.text.len());
                if let Ok(s) = std::str::from_utf8(&ev.text[..len])
                    && let Some(root) = app.surfaces.by_sid(sid).map(|s| s.root)
                    && let Ok(mut t) = app.tree.lock()
                {
                    app.input.set_root(root);
                    let cb = ev.i0.max(0) as usize;
                    let ce = ev.i1.max(0) as usize;
                    let _ = app.input.handle_ime_preedit(&mut t, s, cb, ce);
                }
            }
            evt::WIN_LIFECYCLE => {
                let new_state = ev.u0;
                let mut need_repaint = false;
                if let Some(slot) = app.slots.get_mut(&sid) {
                    let was_bg = slot.lifecycle >= lifecycle::BACKGROUND;
                    slot.lifecycle = new_state;
                    if new_state >= lifecycle::BACKGROUND {
                        slot.note_background(time_us());
                    } else {
                        slot.clear_background_timer();
                        if slot.reclaimed {
                            slot.restore_surface(&self.desk, &self.images);
                            if !slot.has_frame() || slot.dirty || slot.repaint_pending {
                                need_repaint = true;
                            }
                        } else if was_bg && (slot.dirty || slot.repaint_pending) {
                            if slot.repaint_pending {
                                need_repaint = true;
                            } else {
                                slot.flush(&self.desk, &self.images);
                            }
                        }
                    }
                }
                if need_repaint {
                    if let Some(root) = app.surfaces.by_sid(sid).map(|s| s.root) {
                        app.mark_root_dirty(root);
                    }
                    app.paint_and_flush(
                        &self.desk,
                        &self.text_engine,
                        &mut self.source_images,
                        &mut self.images,
                        &mut self.win_index,
                    );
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

fn read_zygote_pid() -> Option<u32> {
    let text = fs::read_to_string(ZYGOTE_PID_PATH).ok()?;
    let pid = text.split_whitespace().next()?.parse::<u32>().ok()?;
    (pid > 0).then_some(pid)
}

/// Returns `true` when `/bin/nsh --zygote` has advertised a live PID.
pub fn zygote_is_active() -> bool {
    read_zygote_pid().is_some()
}

/// Requests `/bin/nsh --zygote` to COW-fork an isolated NSH app process (sharing
/// `.text`/`.rodata`/`.data.rel.ro` physical pages) via an atomic per-request
/// file inside `/tmp/nsh.zygote.d/` (zero concurrent overwrite races), then
/// wakes Zygote immediately via `proc_wakeup_by` cross-core IPI.
pub fn try_spawn_via_zygote(args: &[String]) -> bool {
    use std::sync::atomic::{AtomicU32, Ordering};
    static SEQ: AtomicU32 = AtomicU32::new(1);

    let Some(zpid) = read_zygote_pid() else {
        return false;
    };
    if args.is_empty() {
        return false;
    }
    if args.iter().any(|a| {
        a.is_empty()
            || a.contains('\n')
            || a.contains('\r')
            || a.contains(' ')
            || a.contains('\t')
            || matches!(
                a.as_str(),
                "--shell" | "--zygote" | "--daemon" | "--app-daemon" | "-d"
            )
    }) {
        return false;
    }
    let _ = fs::create_dir_all(ZYGOTE_QUEUE_DIR);
    let pid = std::process::id();
    let seq = SEQ.fetch_add(1, Ordering::Relaxed);
    let req_path = format!("{ZYGOTE_QUEUE_DIR}/r.{pid}.{seq}");
    let line = format!("{}\n", args.join(" "));
    if fs::write(&req_path, line.as_bytes()).is_err() {
        return false;
    }
    crate::desk_ffi::zygote_wakeup(zpid as i32);
    true
}

const FONT_RODATA_STAMP_PATH: &str = "/tmp/nsh.font.rodata";

fn font_file_stamp(path: &Path) -> Option<(u64, u64)> {
    let meta = fs::metadata(path).ok()?;
    if !meta.is_file() {
        return None;
    }
    let mtime = meta
        .modified()
        .ok()
        .and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok())
        .map_or(0, |d| d.as_secs());
    Some((mtime, meta.len()))
}

fn load_shared_font() -> (EwokTextEngine, &'static str) {
    let cached = fs::read_to_string(FONT_RODATA_STAMP_PATH).ok();
    for candidate in [
        "/usr/system/fonts/SarasaMonoSC-Regular.ttf",
        "/usr/system/fonts/system.ttf",
        "/usr/share/fonts/SarasaMonoSC-Regular.ttf",
    ] {
        let p = Path::new(candidate);
        let Some((mtime, len)) = font_file_stamp(p) else {
            continue;
        };
        let expected_line = format!("{candidate}\t{mtime}\t{len}\n");
        if cached.as_deref() == Some(expected_line.as_str())
            && let Some(engine) = EwokTextEngine::from_builtin()
        {
            return (engine, "rodata-fast");
        }
        klog_line(&format!("nsh: loading shared font {candidate}"));
        let engine = EwokTextEngine::new(Some(p));
        if engine.uses_builtin_metrics() {
            let _ = fs::write(FONT_RODATA_STAMP_PATH, expected_line.as_bytes());
            return (engine, "rodata");
        }
        return (engine, "parsed");
    }
    klog_line("nsh: warning: system TTF not found, using fallback metrics");
    (EwokTextEngine::new(None), "fallback")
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

/// Decodes the longest valid UTF-8 prefix from `buf`, leaving any incomplete
/// trailing multi-byte sequence (1..=3 bytes) in `buf` for the next read chunk.
fn decode_utf8_streaming(buf: &mut Vec<u8>) -> String {
    let mut out = String::new();
    let mut pos = 0usize;
    while pos < buf.len() {
        match std::str::from_utf8(&buf[pos..]) {
            Ok(valid) => {
                out.push_str(valid);
                pos = buf.len();
                break;
            }
            Err(err) => {
                let good = err.valid_up_to();
                if good > 0 {
                    out.push_str(unsafe { std::str::from_utf8_unchecked(&buf[pos..pos + good]) });
                    pos += good;
                }
                match err.error_len() {
                    Some(bad_len) => {
                        out.push('\u{FFFD}');
                        pos += bad_len;
                    }
                    None => {
                        // Incomplete multi-byte UTF-8 sequence at chunk tail; keep for next poll.
                        break;
                    }
                }
            }
        }
    }
    if pos > 0 {
        buf.drain(..pos);
    }
    out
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
