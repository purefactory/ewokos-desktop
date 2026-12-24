//! Pure-EwokOS native NSH runtime (`/bin/nsh`).
//!
//! Runs every NSH app (`.tsx` / `.ts` / `bundle.js` / `bundle.nshc`) in its own
//! strictly isolated OS process directly on `/dev/desk`. `/bin/nsh --zygote`
//! holds one physical copy of the read-only ELF segment (~26.8 MiB) and
//! COW-forks both the privileged `--shell` and every unprivileged app process
//! on demand.

#![allow(unsafe_code)]

/// Single-process NSH app/shell host loop (`MultiAppRuntime` + `AppInstance`).
pub mod app_host;
/// Safe FFI bindings to `libdesk`, `libdui`, and EwokOS VFS (`desk_bridge.c`).
pub mod desk_ffi;
/// Deep background process hibernation (state snapshot + tombstone store).
pub mod hibernate;
/// Standard OS multi-language Input Source & IME framework.
pub mod ime;
/// Direct-to-shm `PaintedFrame` renderer via `libdui`.
pub mod renderer;
/// In-process `ewok.*` system services (`fs`, `wm`, `display`, `window`, `sys.launch`).
pub mod services;
/// Non-blocking HTTP/1.1 Server-Sent Events (`text/event-stream`) client.
pub mod sse_client;
/// Live `deskd` window and shared-memory surface lifecycle manager.
pub mod surface_mgr;
/// Unified theme registry, validator, and single-source-of-truth resolver.
pub mod theme_registry;
/// Native multi-file `.tsx`/`.ts` compiler (`oxc`) + manifest & cache loader.
pub mod tsx_loader;
/// Lightweight non-blocking RFC 6455 WebSocket client over EwokOS `libsocket`.
pub mod ws_client;

use std::ffi::{CStr, c_char, c_int};
use std::sync::{Arc, Mutex};

use nsh_core::platform::ColorScheme;
use nsh_core::{NO_NATIVE_HEADER, Points, Size};
use nsh_engine::{Bundle, CacheOptions, EngineConfig, LocalEngine, Policy};
use nsh_platform_ewokos::{
    DEFAULT_FONT_SCALE, EwokTextEngine, ImageTable, SourceImageCache, TreeSink, ViewTree,
    ewokos_environment_with_scale, paint_tree,
};

use crate::app_host::{MultiAppRuntime, RuntimeMode, try_spawn_via_zygote};
use crate::desk_ffi::{DeskConn, klog_line, sleep_ms, surf_flag, win_flag, win_type};
use crate::renderer::render_frame;
use crate::tsx_loader::load_session_shell;

/// The `nsh/base` set this binary serves: every always-built part, plus the
/// optional ones this crate's own features ask for.
///
/// `nsh_base::registry()` would link all of them: `nsh-bundler` depends on
/// `nsh-base` with its default features, Cargo unifies the two, and the
/// registry keeps every compiled part alive.
pub fn base_registry() -> nsh_core::element::Registry {
    use nsh_base::parts::{self, Part};
    const PARTS: &[Part] = &[
        parts::core,
        parts::menu,
        parts::overlays,
        parts::select,
        parts::command,
        parts::combobox,
        parts::toast,
        parts::pickers,
        parts::color_picker,
        #[cfg(feature = "emoji-picker")]
        parts::emoji_picker,
        parts::carousel,
        parts::tree,
        parts::fields,
        parts::text_view,
        #[cfg(feature = "editor")]
        parts::editor,
        #[cfg(feature = "editor")]
        parts::diff,
        #[cfg(feature = "rich-editor")]
        parts::rich_editor,
        parts::data_table,
        parts::table,
        parts::dock,
        parts::resizable,
        #[cfg(feature = "plot")]
        parts::plot,
        #[cfg(feature = "term")]
        parts::term,
    ];
    nsh_base::registry_of(PARTS.iter().copied())
}

/// Returns the list of optional NSH capabilities compiled into this `/bin/nsh` binary.
///
/// Exposed both on the CLI (`/bin/nsh --features`) and to apps via `ewok.runtime.info`,
/// so enabling new NSH features via `NSH_FEATURES=...` is discoverable at runtime.
pub fn compiled_features() -> Vec<&'static str> {
    let mut out = Vec::new();
    #[cfg(feature = "tsx")]
    out.push("tsx");
    #[cfg(feature = "svg")]
    out.push("svg");
    #[cfg(feature = "editor")]
    out.push("editor");
    #[cfg(feature = "rich-editor")]
    out.push("rich-editor");
    #[cfg(feature = "term")]
    out.push("term");
    #[cfg(feature = "plot")]
    out.push("plot");
    #[cfg(feature = "highlight")]
    out.push("highlight");
    #[cfg(feature = "emoji-picker")]
    out.push("emoji-picker");
    #[cfg(feature = "math")]
    out.push("math");
    #[cfg(feature = "zlib")]
    out.push("zlib");
    #[cfg(feature = "crypto")]
    out.push("crypto");
    #[cfg(feature = "updater")]
    out.push("updater");
    out
}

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
  insert(sub, () => text("Isolated pure-EwokOS QuickJS + Taffy + oxc (" + count() + ")"));
  root.appendChild(title);
  root.appendChild(sub);
  return root;
}
mount(App);
"##;

/// C entry point invoked by `runtime/ewok_abi/main_entry.c`.
#[unsafe(no_mangle)]
pub extern "C" fn nsh_ewokos_main(argc: c_int, argv: *const *const c_char) -> c_int {
    std::panic::set_hook(Box::new(|info| {
        klog_line(&format!("nsh: PANIC (pid={}): {info}", std::process::id()));
    }));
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

    let mut mode = RuntimeMode::App;
    let mut no_zygote = false;
    let mut self_test = false;
    let mut show_features = false;
    let mut app_id_override: Option<String> = None;
    let mut restore_path: Option<String> = None;
    let mut targets: Vec<String> = Vec::new();

    let mut i = 1;
    while i < args.len() {
        match args[i].as_str() {
            "--shell" => {
                mode = RuntimeMode::Shell;
                i += 1;
            }
            "--standalone" | "-s" => {
                // Harmless alias: every NSH app runs in its own isolated OS process.
                i += 1;
            }
            "--no-zygote" => {
                no_zygote = true;
                i += 1;
            }
            "--self-test" => {
                self_test = true;
                i += 1;
            }
            "--features" => {
                show_features = true;
                i += 1;
            }
            "--app-id" | "-a" if i + 1 < args.len() => {
                app_id_override = Some(args[i + 1].clone());
                i += 2;
            }
            "--restore" if i + 1 < args.len() => {
                restore_path = Some(args[i + 1].clone());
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

    if show_features {
        let feats = compiled_features().join(",");
        println!("{feats}");
        klog_line(&format!("nsh: features={feats}"));
        return 0;
    }

    if self_test {
        return run_self_test();
    }

    if targets.is_empty() {
        match mode {
            RuntimeMode::Shell => {
                let shell_path = load_session_shell();
                if std::path::Path::new(&shell_path).exists() {
                    targets.push(shell_path);
                }
            }
            RuntimeMode::App => {
                print_usage();
                return 1;
            }
        }
    }

    // For CLI app launches, delegate to `/bin/nsh --zygote` when active so each
    // app gets its own strictly isolated OS process via COW fork (0 MB extra
    // read-only ELF pages) instead of loading a second ELF copy via exec.
    if mode == RuntimeMode::App && !no_zygote && !targets.is_empty() {
        let mut all_delegated = true;
        for (idx, target) in targets.iter().enumerate() {
            let mut zargs = Vec::new();
            if idx == 0
                && let Some(ref id) = app_id_override
            {
                zargs.push("--app-id".to_string());
                zargs.push(id.clone());
            }
            if idx == 0
                && let Some(ref rp) = restore_path
            {
                zargs.push("--restore".to_string());
                zargs.push(rp.clone());
            }
            zargs.push(target.clone());
            if try_spawn_via_zygote(&zargs) {
                klog_line(&format!("nsh: delegated '{target}' to zygote (cow-ro)"));
            } else {
                all_delegated = false;
                break;
            }
        }
        if all_delegated {
            return 0;
        }
    }

    // Strict 1:1 process isolation: one NSH process hosts at most one app.
    let target = match targets.first() {
        Some(t) => t.clone(),
        None => {
            print_usage();
            return 1;
        }
    };

    let mut runtime = match MultiAppRuntime::new(mode) {
        Ok(rt) => rt,
        Err(err) => {
            klog_line(&format!("nsh: startup failed: {err}"));
            return 1;
        }
    };

    let restore_snap = restore_path
        .as_deref()
        .and_then(crate::hibernate::consume_resume_file);
    if let Err(err) = runtime.launch_app_with_restore(
        &target,
        app_id_override.as_deref(),
        restore_snap,
    ) {
        klog_line(&format!("nsh: failed to launch '{target}': {err}"));
        if mode != RuntimeMode::Shell {
            return 1;
        }
    }

    runtime.run();
    0
}

fn print_usage() {
    klog_line("usage: /bin/nsh [--zygote|--shell|--no-zygote] [--app-id <id>] <app-dir|file>");
    klog_line("       /bin/nsh --features | --self-test");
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
    cfg.ui_sets = vec![base_registry()];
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
