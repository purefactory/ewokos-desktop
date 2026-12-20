//! Native in-process implementation of EwokOS `ewok.*` host services.
//!
//! Matches `platform/src/services.rs` and `apps/desktop/system.ts` verbatim,
//! answering all 11 services locally with zero TCP/NSP hop and routing NSH
//! app launches into the same unified `/bin/nsh` process.

use std::collections::HashMap;
use std::fs::{File, OpenOptions};
use std::io::{Read, Write};
use std::path::Path;
use std::sync::{Mutex, OnceLock};
use std::sync::atomic::{AtomicU32, Ordering};

use nsh_platform_ewokos::services::ServiceRequest;
use serde_json::{Value, json};

use crate::desk_ffi::{DeskConn, EwokDisplayInfo, SubCtlShm, spawn_detached, vfs_list, win_state};

static NEXT_SUB_SEQ: AtomicU32 = AtomicU32::new(1);

fn sub_ctl_map() -> &'static Mutex<HashMap<String, SubCtlShm>> {
    static MAP: OnceLock<Mutex<HashMap<String, SubCtlShm>>> = OnceLock::new();
    MAP.get_or_init(|| Mutex::new(HashMap::new()))
}

/// Actions requested by a service call that must be executed by `MultiAppRuntime`.
#[derive(Debug, Clone)]
pub enum RuntimeAction {
    /// Launch an NSH app in-process inside the unified `/bin/nsh` runtime.
    LaunchNshApp {
        /// Directory or entry file path on EwokOS VFS (e.g. `/apps/finder`).
        target: String,
        /// Optional override app id.
        app_id: Option<String>,
    },
    /// Enable/disable `ewok.wm.windows` event pushes for the calling app.
    SetWmSubscribe {
        /// Whether subscription is enabled.
        enabled: bool,
        /// Filter (`0` = taskbar windows, `1` = all).
        filter: u32,
    },
    /// Bind or clear a wallpaper image under one of the calling app's windows.
    SetSurfaceBackground {
        /// Logical NSH window id (`<Window id="...">`).
        window_id: String,
        /// Optional `{ "image": ..., "fit": ... }` descriptor (`None` clears).
        spec: Option<Value>,
    },
    /// Track a newly attached native Subsurface worker id on the calling app.
    TrackSubsurface {
        /// Control id used for `/tmp/desk-sub-<ctl_id>.cmd/.json`.
        ctl_id: String,
    },
    /// Untrack a detached Subsurface worker id on the calling app.
    UntrackSubsurface {
        /// Control id to remove.
        ctl_id: String,
    },
    /// Broadcast a live host event (e.g. `ewok.settings.changed`) to every running app.
    BroadcastEvent {
        /// Event name delivered via `host.on(...)`.
        name: String,
        /// JSON event payload.
        payload: Value,
    },
}

/// Sends one command line to a Subsurface worker (preferring lock-free SHM).
pub fn send_subsurface_cmd(ctl_id: &str, cmd: &str) -> Result<(), String> {
    if ctl_id.is_empty()
        || !ctl_id
            .chars()
            .all(|c| c.is_ascii_alphanumeric() || c == '_' || c == '-')
    {
        return Err("invalid subsurface id".to_string());
    }
    if let Ok(map) = sub_ctl_map().lock()
        && let Some(shm) = map.get(ctl_id)
    {
        return shm.send_cmd(cmd);
    }
    let path = format!("/tmp/desk-sub-{ctl_id}.cmd");
    let mut f = OpenOptions::new()
        .create(true)
        .append(true)
        .open(&path)
        .map_err(|e| format!("open {path}: {e}"))?;
    writeln!(f, "{cmd}").map_err(|e| format!("write {path}: {e}"))?;
    Ok(())
}

/// Result of handling one `ewok.*` service call.
pub struct ServiceOutcome {
    /// Result sent back to the calling app's JS promise.
    pub reply: Result<Value, String>,
    /// Optional side effect to apply on `MultiAppRuntime`.
    pub action: Option<RuntimeAction>,
}

/// Executes a single `ewok.*` service call locally on EwokOS.
pub fn dispatch_service(
    desk: &DeskConn,
    display: &EwokDisplayInfo,
    caller_win_id: i32,
    caller_instance_id: u32,
    req: &ServiceRequest,
) -> ServiceOutcome {
    let args = req.call.data();
    match req.name {
        "fs.list" => ServiceOutcome {
            reply: Ok(svc_fs_list(args)),
            action: None,
        },
        "fs.read" => ServiceOutcome {
            reply: Ok(svc_fs_read(args)),
            action: None,
        },
        "fs.write" => ServiceOutcome {
            reply: Ok(svc_fs_write(args)),
            action: None,
        },
        "settings.broadcast" => ServiceOutcome {
            reply: Ok(json!({ "ok": true })),
            action: Some(RuntimeAction::BroadcastEvent {
                name: "ewok.settings.changed".to_string(),
                payload: args.clone(),
            }),
        },
        "display.info" => ServiceOutcome {
            reply: Ok(display_info_json(display)),
            action: None,
        },
        "wm.subscribe" => {
            let enabled = args.get("enable").and_then(Value::as_bool).unwrap_or(true);
            let include_all = args.get("all").and_then(Value::as_bool).unwrap_or(false);
            let filter = u32::from(include_all);
            let _ = desk.win_subscribe(enabled, filter);
            ServiceOutcome {
                reply: Ok(json!({
                    "windows": build_wm_windows_json(desk, filter),
                })),
                action: Some(RuntimeAction::SetWmSubscribe { enabled, filter }),
            }
        }
        "wm.activate" => ServiceOutcome {
            reply: svc_wm_win_op(args, |id| desk.activate_window(id)),
            action: None,
        },
        "wm.minimize" => ServiceOutcome {
            reply: svc_wm_win_op(args, |id| desk.set_state(id, win_state::MINIMIZED)),
            action: None,
        },
        "wm.maximize" => ServiceOutcome {
            reply: svc_wm_win_op(args, |id| desk.set_state(id, win_state::MAXIMIZED)),
            action: None,
        },
        "wm.restore" => ServiceOutcome {
            reply: svc_wm_win_op(args, |id| desk.set_state(id, win_state::NORMAL)),
            action: None,
        },
        "wm.close" => ServiceOutcome {
            reply: svc_wm_win_op(args, |id| desk.request_close(id)),
            action: None,
        },
        "window.background" => {
            let window_id = args
                .get("window")
                .or_else(|| args.get("id"))
                .and_then(Value::as_str)
                .unwrap_or("")
                .to_string();
            let image = args
                .get("image")
                .or_else(|| args.get("path"))
                .and_then(Value::as_str)
                .filter(|s| !s.is_empty());
            let fit = args
                .get("fit")
                .and_then(Value::as_str)
                .unwrap_or("cover");
            let spec = image.map(|img| json!({ "path": img, "fit": fit }));
            ServiceOutcome {
                reply: Ok(Value::Null),
                action: Some(RuntimeAction::SetSurfaceBackground { window_id, spec }),
            }
        }
        "sys.launch" => svc_sys_launch(args),
        "gpu.info" => ServiceOutcome {
            reply: Ok(svc_gpu_info(desk)),
            action: None,
        },
        "subsurface.attach" => svc_subsurface_attach(caller_win_id, caller_instance_id, args),
        "subsurface.cmd" => svc_subsurface_cmd(args),
        "subsurface.status" => ServiceOutcome {
            reply: Ok(svc_subsurface_status(args)),
            action: None,
        },
        "subsurface.detach" => svc_subsurface_detach(args),
        other => ServiceOutcome {
            reply: Err(format!("unknown service: ewok.{other}")),
            action: None,
        },
    }
}

/// Formats display geometry JSON matching `apps/desktop/system.ts` `Display`.
pub fn display_info_json(d: &EwokDisplayInfo) -> Value {
    let shape = match d.shape_type {
        1 => "round",
        2 => "rounded_rect",
        _ => "rect",
    };
    json!({
        "width": d.width,
        "height": d.height,
        "shape": shape,
        "radius": d.shape_radius,
        "safe": {
            "x": d.safe_x,
            "y": d.safe_y,
            "width": d.safe_w,
            "height": d.safe_h,
        }
    })
}

/// Builds the `WinInfo[]` JSON array matching `apps/desktop/system.ts`.
pub fn build_wm_windows_json(desk: &DeskConn, filter: u32) -> Value {
    let list = desk.win_list(filter);
    let mut items = Vec::with_capacity(list.len());
    for w in list {
        let title = desk.win_get_text(w.win_id, 0);
        let app = desk.win_get_text(w.win_id, 1);
        let state_str = match w.state {
            win_state::MAXIMIZED => "maximized",
            win_state::MINIMIZED => "minimized",
            win_state::FULLSCREEN => "fullscreen",
            _ => "normal",
        };
        items.push(json!({
            "id": w.win_id,
            "title": title,
            "app": app,
            "state": state_str,
            "focused": w.focused != 0,
            "mapped": w.mapped != 0,
        }));
    }
    Value::Array(items)
}

fn svc_wm_win_op(args: &Value, f: impl FnOnce(i32) -> i32) -> Result<Value, String> {
    let id = args
        .get("id")
        .and_then(Value::as_i64)
        .ok_or_else(|| "missing window id".to_string())? as i32;
    let rc = f(id);
    if rc == 0 {
        Ok(Value::Null)
    } else {
        Err(format!("desk error rc={rc}"))
    }
}

fn svc_fs_list(args: &Value) -> Value {
    let path = args.get("path").and_then(Value::as_str).unwrap_or("/");
    match vfs_list(path) {
        Ok(entries) => {
            let arr: Vec<Value> = entries
                .into_iter()
                .map(|(name, kind, size, mode)| {
                    json!({
                        "name": name,
                        "kind": kind,
                        "size": size,
                        "mode": mode,
                    })
                })
                .collect();
            json!({ "ok": true, "path": path, "entries": arr })
        }
        Err(err) => json!({ "ok": false, "path": path, "error": err }),
    }
}

fn svc_fs_read(args: &Value) -> Value {
    let Some(path) = args.get("path").and_then(Value::as_str) else {
        return json!({ "ok": false, "path": "", "error": "missing path" });
    };
    let max_bytes = args
        .get("max")
        .and_then(Value::as_u64)
        .unwrap_or(16_384)
        .clamp(1, 65_536) as usize;

    let mut file = match File::open(path) {
        Ok(f) => f,
        Err(_) => return json!({ "ok": false, "path": path, "error": "open failed" }),
    };

    let mut buf = vec![0u8; max_bytes + 1];
    let mut total = 0usize;
    while total < buf.len() {
        match file.read(&mut buf[total..]) {
            Ok(0) => break,
            Ok(n) => total += n,
            Err(_) => break,
        }
    }
    let truncated = total > max_bytes;
    let len = total.min(max_bytes);
    let slice = &buf[..len];

    let is_binary = slice
        .iter()
        .any(|&b| b == 0 || (b < 0x09) || (b > 0x0D && b < 0x20));
    if is_binary {
        let mut hex = String::with_capacity(len.min(2048) * 3);
        for (i, &b) in slice.iter().take(2048).enumerate() {
            if i > 0 {
                hex.push(if i % 16 == 0 { '\n' } else { ' ' });
            }
            use std::fmt::Write as _;
            let _ = write!(&mut hex, "{b:02x}");
        }
        json!({
            "ok": true,
            "path": path,
            "size": len,
            "binary": true,
            "truncated": truncated || len > 2048,
            "hex": hex,
            "text": hex,
        })
    } else {
        let text = String::from_utf8_lossy(slice).into_owned();
        json!({
            "ok": true,
            "path": path,
            "size": len,
            "binary": false,
            "truncated": truncated,
            "text": text,
        })
    }
}

fn svc_sys_launch(args: &Value) -> ServiceOutcome {
    let Some(program) = args
        .get("path")
        .or_else(|| args.get("program"))
        .and_then(Value::as_str)
    else {
        return ServiceOutcome {
            reply: Err("missing path".to_string()),
            action: None,
        };
    };

    let argv: Vec<String> = args
        .get("args")
        .and_then(Value::as_array)
        .map(|arr| {
            arr.iter()
                .filter_map(Value::as_str)
                .map(ToString::to_string)
                .collect()
        })
        .unwrap_or_default();

    if let Some((target, app_id)) = resolve_nsh_launch_target(program, &argv) {
        return ServiceOutcome {
            reply: Ok(json!({ "pid": std::process::id(), "in_process": true })),
            action: Some(RuntimeAction::LaunchNshApp { target, app_id }),
        };
    }

    let pid = spawn_detached(program, &argv);
    if pid > 0 {
        ServiceOutcome {
            reply: Ok(json!({ "pid": pid })),
            action: None,
        }
    } else {
        ServiceOutcome {
            reply: Err(format!("spawn failed: {program}")),
            action: None,
        }
    }
}

/// Detects whether a `sys.launch` request refers to an NSH app that should run
/// directly inside the unified `/bin/nsh` daemon process.
pub fn resolve_nsh_launch_target(
    program: &str,
    argv: &[String],
) -> Option<(String, Option<String>)> {
    if let Some(rest) = program.strip_prefix("nsh:") {
        return Some((rest.to_string(), None));
    }

    if program == "/bin/nsh" || program == "nsh" {
        let mut target: Option<String> = None;
        let mut app_id: Option<String> = None;
        let mut i = 0;
        while i < argv.len() {
            match argv[i].as_str() {
                "--app-id" | "-a" if i + 1 < argv.len() => {
                    app_id = Some(argv[i + 1].clone());
                    i += 2;
                }
                "--daemon" | "--standalone" => i += 1,
                s if !s.starts_with('-') => {
                    target = Some(s.to_string());
                    i += 1;
                }
                _ => i += 1,
            }
        }
        return target.map(|t| (t, app_id));
    }

    if looks_like_nsh_app(program) {
        return Some((program.to_string(), None));
    }

    None
}

/// Returns `true` if `path` is an NSH app directory or `.tsx`/`.js`/`.nshc` entry file.
pub fn looks_like_nsh_app(path: &str) -> bool {
    let p = Path::new(path);
    if p.is_file() {
        return matches!(
            p.extension().and_then(|e| e.to_str()),
            Some("tsx" | "ts" | "jsx" | "js" | "nshc")
        );
    }
    if p.is_dir() {
        return p.join("nsh.json").exists()
            || p.join("App.tsx").exists()
            || p.join("src/App.tsx").exists()
            || p.join("bundle.js").exists()
            || p.join("bundle.nshc").exists();
    }
    false
}

fn svc_gpu_info(desk: &DeskConn) -> Value {
    if let Some(g) = desk.query_gpu() {
        let major = (g.server_version >> 16) & 0xFFFF;
        let minor = g.server_version & 0xFFFF;
        json!({
            "ok": true,
            "deskVersion": format!("{major}.{minor}"),
            "g2dAvailable": g.g2d_available != 0,
            "gpuVersion": g.gpu_version,
            "clockHz": g.clock_hz,
            "clockMHz": g.clock_hz / 1_000_000,
            "pgl3dAvailable": g.pgl_3d_available != 0,
            "subsurfaceSupported": (g.caps_mask & (1u32 << 26)) != 0,
            "swapchainSupported": (g.caps_mask & (1u32 << 27)) != 0,
            "g2dAccel": (g.caps_mask & (1u32 << 28)) != 0,
            "maxSubsurfaces": g.max_subsurfaces,
            "activeSubsurfaces": g.active_subsurfaces,
        })
    } else {
        json!({
            "ok": false,
            "deskVersion": "1.0",
            "g2dAvailable": false,
            "pgl3dAvailable": false,
            "subsurfaceSupported": false,
            "swapchainSupported": false,
        })
    }
}

fn svc_subsurface_attach(
    caller_win_id: i32,
    caller_instance_id: u32,
    args: &Value,
) -> ServiceOutcome {
    let parent_win_id = args
        .get("parentWinId")
        .and_then(Value::as_i64)
        .map(|v| v as i32)
        .filter(|&v| v > 0)
        .unwrap_or(caller_win_id);
    if parent_win_id <= 0 {
        return ServiceOutcome {
            reply: Ok(json!({ "ok": false, "error": "window not mapped yet" })),
            action: None,
        };
    }

    let kind = args.get("kind").and_then(Value::as_str).unwrap_or("");
    let program = match kind {
        "audio" => "/bin/desk-audio",
        "video" => "/bin/desk-video",
        "scene3d" | "3d" => "/bin/desk-3d",
        _ => {
            return ServiceOutcome {
                reply: Err(format!("unknown subsurface engine kind: {kind}")),
                action: None,
            };
        }
    };

    let x = args.get("x").and_then(Value::as_i64).unwrap_or(0) as i32;
    let y = args.get("y").and_then(Value::as_i64).unwrap_or(0) as i32;
    let w = args
        .get("width")
        .or_else(|| args.get("w"))
        .and_then(Value::as_i64)
        .unwrap_or(480)
        .clamp(32, 4096) as i32;
    let h = args
        .get("height")
        .or_else(|| args.get("h"))
        .and_then(Value::as_i64)
        .unwrap_or(320)
        .clamp(32, 4096) as i32;

    let seq = NEXT_SUB_SEQ.fetch_add(1, Ordering::Relaxed);
    let (ctl_id, shm_opt) = if let Some(shm) = SubCtlShm::create() {
        (format!("shm_{}", shm.shm_id), Some(shm))
    } else {
        (format!("s{caller_instance_id}_{seq}"), None)
    };

    let mut argv = vec![
        parent_win_id.to_string(),
        ctl_id.clone(),
        x.to_string(),
        y.to_string(),
        w.to_string(),
        h.to_string(),
    ];
    if let Some(media) = args.get("media").and_then(Value::as_str)
        && !media.is_empty()
    {
        argv.push(media.to_string());
    }

    let pid = spawn_detached(program, &argv);
    if pid > 0 {
        if let Some(shm) = shm_opt
            && let Ok(mut map) = sub_ctl_map().lock()
        {
            map.insert(ctl_id.clone(), shm);
        }
        ServiceOutcome {
            reply: Ok(json!({
                "ok": true,
                "id": ctl_id,
                "parentWinId": parent_win_id,
                "pid": pid,
                "kind": kind,
            })),
            action: Some(RuntimeAction::TrackSubsurface { ctl_id }),
        }
    } else {
        ServiceOutcome {
            reply: Ok(json!({ "ok": false, "error": format!("spawn failed: {program}") })),
            action: None,
        }
    }
}

fn svc_subsurface_cmd(args: &Value) -> ServiceOutcome {
    let Some(ctl_id) = args.get("id").and_then(Value::as_str) else {
        return ServiceOutcome {
            reply: Err("missing subsurface id".to_string()),
            action: None,
        };
    };
    let Some(cmd) = args.get("cmd").and_then(Value::as_str) else {
        return ServiceOutcome {
            reply: Err("missing cmd".to_string()),
            action: None,
        };
    };
    match send_subsurface_cmd(ctl_id, cmd) {
        Ok(()) => ServiceOutcome {
            reply: Ok(json!({ "ok": true })),
            action: None,
        },
        Err(e) => ServiceOutcome {
            reply: Ok(json!({ "ok": false, "error": e })),
            action: None,
        },
    }
}

fn svc_subsurface_status(args: &Value) -> Value {
    let Some(ctl_id) = args.get("id").and_then(Value::as_str) else {
        return json!({ "ok": false, "error": "missing subsurface id" });
    };
    if ctl_id.is_empty()
        || !ctl_id
            .chars()
            .all(|c| c.is_ascii_alphanumeric() || c == '_' || c == '-')
    {
        return json!({ "ok": false, "error": "invalid subsurface id" });
    }
    if let Ok(map) = sub_ctl_map().lock()
        && let Some(shm) = map.get(ctl_id)
    {
        return match shm.read_status() {
            Some(text) => serde_json::from_str::<Value>(&text)
                .unwrap_or_else(|_| json!({ "ok": false, "pending": true })),
            None => json!({ "ok": false, "pending": true }),
        };
    }
    let path = format!("/tmp/desk-sub-{ctl_id}.json");
    match std::fs::read_to_string(&path) {
        Ok(text) => serde_json::from_str::<Value>(&text)
            .unwrap_or_else(|_| json!({ "ok": false, "pending": true })),
        Err(_) => json!({ "ok": false, "pending": true }),
    }
}

pub fn cleanup_subsurface(ctl_id: &str) {
    let _ = send_subsurface_cmd(ctl_id, "quit");
    if let Ok(mut map) = sub_ctl_map().lock() {
        map.remove(ctl_id);
    }
}

fn svc_fs_write(args: &Value) -> Value {
    let Some(path) = args.get("path").and_then(Value::as_str) else {
        return json!({ "ok": false, "error": "missing path" });
    };
    let Some(text) = args.get("text").and_then(Value::as_str) else {
        return json!({ "ok": false, "error": "missing text" });
    };
    if path.contains("..")
        || (!path.starts_with("/etc/desk/") && !path.starts_with("/tmp/"))
    {
        return json!({ "ok": false, "error": "path not permitted" });
    }
    if text.len() > 256 * 1024 {
        return json!({ "ok": false, "error": "content too large" });
    }
    match OpenOptions::new()
        .create(true)
        .write(true)
        .truncate(true)
        .open(path)
    {
        Ok(mut f) => match f.write_all(text.as_bytes()) {
            Ok(()) => json!({ "ok": true, "path": path, "bytes": text.len() }),
            Err(e) => json!({ "ok": false, "path": path, "error": e.to_string() }),
        },
        Err(e) => json!({ "ok": false, "path": path, "error": e.to_string() }),
    }
}

fn svc_subsurface_detach(args: &Value) -> ServiceOutcome {
    let Some(ctl_id) = args.get("id").and_then(Value::as_str) else {
        return ServiceOutcome {
            reply: Ok(json!({ "ok": false })),
            action: None,
        };
    };
    cleanup_subsurface(ctl_id);
    ServiceOutcome {
        reply: Ok(json!({ "ok": true })),
        action: Some(RuntimeAction::UntrackSubsurface {
            ctl_id: ctl_id.to_string(),
        }),
    }
}
