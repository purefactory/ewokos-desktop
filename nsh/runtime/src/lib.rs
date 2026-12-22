//! Unified pure-EwokOS native NSH runtime (`/bin/nsh`).
//!
//! Runs multiple NSH apps (`.tsx` / `.ts` / `bundle.js` / `bundle.nshc`) inside
//! a single resident process directly on `/dev/desk`, sharing QuickJS/Taffy/oxc
//! code pages, the `/dev/desk` connection, and the system TrueType font engine.

#![allow(unsafe_code)]

/// Multi-app cooperative host loop (`MultiAppRuntime` + `AppInstance`).
pub mod app_host;
/// Safe FFI bindings to `libdesk`, `libdui`, and EwokOS VFS (`desk_bridge.c`).
pub mod desk_ffi;
/// Direct-to-shm `PaintedFrame` renderer via `libdui`.
pub mod renderer;
/// In-process `ewok.*` system services (`fs`, `wm`, `display`, `window`, `sys.launch`).
pub mod services;
/// Live `deskd` window and shared-memory surface lifecycle manager.
pub mod surface_mgr;
/// Native multi-file `.tsx`/`.ts` compiler (`oxc`) + manifest & cache loader.
pub mod tsx_loader;

use std::ffi::{CStr, c_char, c_int};
use std::sync::{Arc, Mutex};

use nsh_core::platform::ColorScheme;
use nsh_core::{NO_NATIVE_HEADER, Points, Size};
use nsh_engine::{Bundle, CacheOptions, EngineConfig, LocalEngine, Policy};
use nsh_platform_ewokos::{
    DEFAULT_FONT_SCALE, EwokTextEngine, ImageTable, SourceImageCache, TreeSink, ViewTree,
    ewokos_environment_with_scale, paint_tree,
};

use crate::app_host::{MultiAppRuntime, RuntimeMode, try_delegate_to_daemon};
use crate::desk_ffi::{DeskConn, klog_line, sleep_ms, surf_flag, win_flag, win_type};
use crate::renderer::render_frame;
use crate::tsx_loader::load_session_shell;

const SELF_TEST_BUNDLE: &str = r##"
import { mount, signal } from "nsh";
import { element, insert, prop, text } from "nsh:rt";
function App() {
  const count = signal(42);
  const root = element("View");
  prop(root, "style", {
    width: "100%", height: "100%", padding: 24, gap: 12,
    backgroundColor: "#141926", justifyContent: "center", alignItems: "center",
  });
  const title = element("Text");
  prop(title, "style", { fontSize: 22, fontWeight: "700", color: "#ffffff" });
  insert(title, () => text("EwokOS Native NSH Runtime OK"));
  const sub = element("Text");
  prop(sub, "style", { fontSize: 14, color: "#93c5fd" });
  insert(sub, () => text("Unified pure-EwokOS QuickJS + Taffy + oxc (" + count() + ")"));
  root.appendChild(title);
  root.appendChild(sub);
  return root;
}
mount(App);
"##;

/// C entry point invoked by `runtime/ewok_abi/main_entry.c`.
#[unsafe(no_mangle)]
pub extern "C" fn nsh_ewokos_main(argc: c_int, argv: *const *const c_char) -> c_int {
    let mut args = Vec::new();
    for i in 0..argc.max(0) as usize {
        if !argv.is_null() {
            let p = unsafe { *argv.add(i) };
            if !p.is_null()
                && let Ok(s) = unsafe { CStr::from_ptr(p) }.to_str()
            {
                args.push(s.to_string());
            }
        }
    }

    let mut mode = RuntimeMode::Standalone;
    let mut standalone = false;
    let mut self_test = false;
    let mut app_id_override: Option<String> = None;
    let mut targets: Vec<String> = Vec::new();

    let mut i = 1;
    while i < args.len() {
        match args[i].as_str() {
            "--daemon" | "-d" => {
                mode = RuntimeMode::CombinedDaemon;
                i += 1;
            }
            "--shell" => {
                mode = RuntimeMode::Shell;
                i += 1;
            }
            "--app-daemon" => {
                mode = RuntimeMode::AppDaemon;
                i += 1;
            }
            "--standalone" | "-s" => {
                standalone = true;
                i += 1;
            }
            "--self-test" => {
                self_test = true;
                i += 1;
            }
            "--app-id" | "-a" if i + 1 < args.len() => {
                app_id_override = Some(args[i + 1].clone());
                i += 2;
            }
            "--help" | "-h" => {
                print_usage();
                return 0;
            }
            s if !s.starts_with('-') => {
                targets.push(s.to_string());
                i += 1;
            }
            _ => i += 1,
        }
    }

    if self_test {
        return run_self_test();
    }

    if targets.is_empty() {
        match mode {
            RuntimeMode::CombinedDaemon | RuntimeMode::Shell => {
                let shell_path = load_session_shell();
                if std::path::Path::new(&shell_path).exists() {
                    targets.push(shell_path);
                }
            }
            RuntimeMode::AppDaemon => {
                // Starts idle and serves apps queued via /tmp/nsh.queue.
            }
            RuntimeMode::Standalone => {
                print_usage();
                return 1;
            }
        }
    }

    // If not resident and not `--standalone`, delegate to the resident app daemon
    // when one is already running so we never duplicate a multi-MB runtime process!
    if !mode.is_resident() && !standalone && targets.len() == 1 {
        if try_delegate_to_daemon(&targets[0], app_id_override.as_deref()) {
            klog_line(&format!("nsh: delegated '{}' to resident daemon", targets[0]));
            return 0;
        }
    }

    let mut runtime = match MultiAppRuntime::new(mode) {
        Ok(rt) => rt,
        Err(err) => {
            klog_line(&format!("nsh: startup failed: {err}"));
            return 1;
        }
    };

    for (idx, target) in targets.iter().enumerate() {
        let id = if idx == 0 {
            app_id_override.as_deref()
        } else {
            None
        };
        if let Err(err) = runtime.launch_app(target, id) {
            klog_line(&format!("nsh: failed to launch '{target}': {err}"));
            if !mode.is_resident() {
                return 1;
            }
        }
    }

    runtime.run();
    0
}

fn print_usage() {
    klog_line("usage: /bin/nsh [--daemon|--shell|--app-daemon|--standalone] [--app-id <id>] <app-dir|file> [...]");
    klog_line("       /bin/nsh --self-test");
}

fn run_self_test() -> c_int {
    klog_line("nsh: running built-in self-test...");
    let w = 480u32;
    let h = 180u32;
    let viewport = Size {
        width: Points(w as f32),
        height: Points(h as f32),
    };
    let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
    let wake: Arc<dyn Fn() + Send + Sync> = Arc::new(|| {});
    let sink = TreeSink::new(tree.clone(), wake.clone());
    let text_engine = EwokTextEngine::new(None);

    let mut bundle = Bundle::source(SELF_TEST_BUNDLE.to_string());
    bundle.policy = Policy::development();

    let mut cfg = EngineConfig::new(bundle);
    cfg.viewport = viewport;
    cfg.environment =
        ewokos_environment_with_scale(w, h, ColorScheme::Dark, DEFAULT_FONT_SCALE);
    cfg.header_heights = NO_NATIVE_HEADER;
    cfg.ui_sets = vec![nsh_base::registry()];
    cfg.cache = CacheOptions::off();

    let Some(mut engine) = LocalEngine::start(cfg, text_engine.clone(), sink) else {
        klog_line("nsh: self-test FAIL: LocalEngine::start returned None");
        return 1;
    };
    engine.set_wake(wake);
    for _ in 0..4 {
        let _ = engine.pump();
    }

    let mut src_cache = SourceImageCache::default();
    let mut img_table = ImageTable::new();
    let frame = {
        let t = tree.lock().unwrap();
        paint_tree(&t, &text_engine, None, &mut src_cache, &mut img_table)
    };
    let nodes = tree.lock().unwrap().nodes.len();
    klog_line(&format!(
        "nsh: self-test PASS: LocalEngine+QuickJS+Taffy OK (nodes={nodes}, ops={})",
        frame.ops.len()
    ));

    if let Some(desk) = DeskConn::connect("/dev/desk")
        && let Some(mut surf) = desk.create_surface(w, h, surf_flag::OPAQUE)
        && let Some(conf) = desk.create_window(
            &surf,
            win_type::NORMAL,
            win_flag::DECORATED | win_flag::RESIZABLE | win_flag::TAKE_FOCUS,
            120,
            120,
            "EwokOS Native NSH",
            "nsh.selftest",
        )
    {
        render_frame(&surf, &frame, &img_table, None, None);
        desk.commit_surface(&mut surf, &[]);
        desk.show_window(conf.win_id, true);
        klog_line("nsh: self-test window visible on /dev/desk");
        sleep_ms(3000);
        desk.destroy_window(conf.win_id);
        desk.destroy_surface(&surf);
    }
    0
}
