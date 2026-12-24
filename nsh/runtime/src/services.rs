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

use crate::desk_ffi::{
    DeskConn, EwokDisplayInfo, SubCtlShm, gesture, spawn_detached, vfs_list, win_state, win_type,
    wm_policy,
};
use crate::hibernate;
use crate::tsx_loader::{discover_apps_registry, load_session_shell};

static NEXT_SUB_SEQ: AtomicU32 = AtomicU32::new(1);

fn sub_ctl_map() -> &'static Mutex<HashMap<String, SubCtlShm>> {
    static MAP: OnceLock<Mutex<HashMap<String, SubCtlShm>>> = OnceLock::new();
    MAP.get_or_init(|| Mutex::new(HashMap::new()))
}

/// Actions requested by a service call that must be executed by `MultiAppRuntime`.
#[derive(Debug, Clone)]
pub enum RuntimeAction {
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
    /// Track a newly spawned native terminal session id on the calling app.
    TrackTerm {
        /// Positive terminal session id returned by `ewok_term_spawn`.
        sid: i32,
    },
    /// Untrack a closed native terminal session id on the calling app.
    UntrackTerm {
        /// Terminal session id to stop polling.
        sid: i32,
    },
    /// Broadcast a live host event (e.g. `ewok.settings.changed`) to every running app.
    BroadcastEvent {
        /// Event name delivered via `host.on(...)`.
        name: String,
        /// JSON event payload.
        payload: Value,
    },
    /// Configure or clear a live `CAPTURE_FRAME` preview overlay on the calling app's window.
    SetCapturePreview {
        /// Optional preview config (`None` clears).
        preview: Option<crate::surface_mgr::CapturePreview>,
    },
    /// Re-query `deskd` display geometry and push updated `ewok.connected` to all apps.
    RefreshDisplay,
    /// Hot-swap the active session shell (`/apps/desktop` <-> `/apps/desktop-mobile`).
    SwitchShell {
        /// Canonical shell directory path.
        shell: String,
    },
    /// Forward a privileged display/theme control command from an isolated
    /// unprivileged app (e.g. System Settings) to the privileged `--shell` process.
    ForwardShellCommand {
        /// Structured JSON command executed by `--shell` on its privileged connection.
        command: Value,
    },
    /// Persist serializable UI state in memory on the calling app (flushed to
    /// ramfs if/when the app enters deep background hibernation).
    SaveAppState {
        /// Arbitrary JSON payload (capped at `hibernate::MAX_SNAPSHOT_BYTES`).
        state: Value,
    },
    /// Mark the calling app as actively doing background work (e.g. playing
    /// audio/video), blocking deep background process hibernation while `true`.
    SetKeepAlive {
        /// `true` prevents hibernation; `false` allows hibernation when idle.
        active: bool,
    },
    /// Push an updated `ewok.wm.windows` snapshot to subscribed shell/clients
    /// (used when a hibernated tombstone is resumed or discarded).
    RefreshWmWindows,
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
#[allow(clippy::too_many_arguments)]
pub fn dispatch_service(
    desk: &DeskConn,
    display: &EwokDisplayInfo,
    caller_win_id: i32,
    caller_instance_id: u32,
    caller_is_shell: bool,
    runtime_is_privileged_shell: bool,
    caller_saved_state: Option<&Value>,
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
        "apps.list" => {
            let role = args.get("role").and_then(Value::as_str);
            let ff = args.get("formFactor").and_then(Value::as_str);
            ServiceOutcome {
                reply: Ok(json!({
                    "ok": true,
                    "apps": discover_apps_registry(role, ff),
                })),
                action: None,
            }
        }
        "settings.broadcast" => {
            // Push theme/accent/scheme directly to deskd via Desk Protocol v1.3 RPC.
            let theme_name = args
                .get("theme")
                .and_then(Value::as_str)
                .filter(|s| !s.is_empty());
            let mut tflags = 0u32;
            let mut scheme = 0u32;
            let mut accent = 0u32;
            if theme_name.is_some() {
                tflags |= 1 << 0; // DESK_THEME_FLAG_NAME
            }
            if let Some(cs) = args.get("colorScheme").and_then(Value::as_str) {
                tflags |= 1 << 1; // DESK_THEME_FLAG_COLOR_SCHEME
                scheme = if cs == "dark" { 1 } else { 0 };
            }
            if let Some(hex) = args.get("accent").and_then(Value::as_str)
                && let Some(argb) = parse_hex_argb(hex)
            {
                tflags |= 1 << 2; // DESK_THEME_FLAG_ACCENT
                accent = argb;
            }
            if runtime_is_privileged_shell {
                // Single authoritative writer for /tmp/desk-settings.json & /tmp/desk-theme.txt
                // BEFORE `desk.set_theme` broadcasts DESK_EVT_THEME_CHANGED to all apps.
                let mut merged = std::fs::read_to_string("/tmp/desk-settings.json")
                    .ok()
                    .and_then(|s| serde_json::from_str::<Value>(&s).ok())
                    .and_then(|v| v.as_object().cloned())
                    .unwrap_or_default();
                if let Some(obj) = args.as_object() {
                    for (k, v) in obj {
                        merged.insert(k.clone(), v.clone());
                    }
                }
                if let Ok(settings_json) = serde_json::to_string(&Value::Object(merged)) {
                    let _ = std::fs::write("/tmp/desk-settings.json", settings_json);
                }
                if let Some(nm) = theme_name {
                    let _ = std::fs::write("/tmp/desk-theme.txt", nm);
                }
                let _ = desk.set_theme(tflags, scheme, accent, theme_name);
            } else {
                // Forward atomically to `--shell` without writing /tmp/desk-settings.json
                // concurrently from unprivileged app processes (prevents ramfsd races).
                return ServiceOutcome {
                    reply: Ok(json!({ "ok": true, "delegated": true })),
                    action: Some(RuntimeAction::ForwardShellCommand {
                        command: json!({
                            "op": "theme.set",
                            "flags": tflags,
                            "scheme": scheme,
                            "accent": accent,
                            "theme": theme_name.unwrap_or(""),
                            "broadcast": args,
                        }),
                    }),
                };
            }
            ServiceOutcome {
                reply: Ok(json!({ "ok": true })),
                action: Some(RuntimeAction::BroadcastEvent {
                    name: "ewok.settings.changed".to_string(),
                    payload: args.clone(),
                }),
            }
        }
        "theme.get" => {
            if let Some((generation, scheme, accent, name)) = desk.get_theme() {
                ServiceOutcome {
                    reply: Ok(json!({
                        "ok": true,
                        "generation": generation,
                        "colorScheme": if scheme == 1 { "dark" } else { "light" },
                        "accentArgb": accent,
                        "theme": name,
                    })),
                    action: None,
                }
            } else {
                ServiceOutcome {
                    reply: Ok(json!({ "ok": false })),
                    action: None,
                }
            }
        }
        "theme.set" => {
            let theme_name = args
                .get("theme")
                .and_then(Value::as_str)
                .filter(|s| !s.is_empty());
            let mut tflags = 0u32;
            let mut scheme = 0u32;
            let mut accent = 0u32;
            if theme_name.is_some() {
                tflags |= 1 << 0;
            }
            if let Some(cs) = args.get("colorScheme").and_then(Value::as_str) {
                tflags |= 1 << 1;
                scheme = if cs == "dark" { 1 } else { 0 };
            }
            if let Some(hex) = args.get("accent").and_then(Value::as_str)
                && let Some(argb) = parse_hex_argb(hex)
            {
                tflags |= 1 << 2;
                accent = argb;
            }
            if !runtime_is_privileged_shell {
                return ServiceOutcome {
                    reply: Ok(json!({ "ok": true, "delegated": true })),
                    action: Some(RuntimeAction::ForwardShellCommand {
                        command: json!({
                            "op": "theme.set",
                            "flags": tflags,
                            "scheme": scheme,
                            "accent": accent,
                            "theme": theme_name.unwrap_or(""),
                        }),
                    }),
                };
            }
            let rc = desk.set_theme(tflags, scheme, accent, theme_name);
            ServiceOutcome {
                reply: Ok(json!({ "ok": rc == 0, "rc": rc })),
                action: None,
            }
        }
        "theme.list" => ServiceOutcome {
            reply: Ok(json!({
                "ok": true,
                "themes": crate::theme_registry::list_themes(),
            })),
            action: None,
        },
        "theme.resolve" => {
            let theme_id = args
                .get("theme")
                .or_else(|| args.get("id"))
                .and_then(Value::as_str)
                .filter(|s| !s.is_empty())
                .map(str::to_string)
                .or_else(|| desk.get_theme().map(|(_, _, _, n)| n))
                .unwrap_or_else(|| "macos-dark".to_string());
            let prefs = crate::theme_registry::ThemeResolvePrefs {
                accent: args.get("accent").and_then(Value::as_str).map(str::to_string),
                glass_style: args
                    .get("glassStyle")
                    .and_then(Value::as_str)
                    .map(str::to_string),
                glass_radius: args
                    .get("glassRadius")
                    .and_then(Value::as_i64)
                    .map(|n| n as i32),
                glass_tint: args
                    .get("glassTint")
                    .and_then(Value::as_str)
                    .map(str::to_string),
            };
            ServiceOutcome {
                reply: Ok(crate::theme_registry::resolve_theme(&theme_id, &prefs)),
                action: None,
            }
        }
        "theme.validate" => {
            let raw = if let Some(j) = args.get("json").and_then(Value::as_str) {
                Ok(j.to_string())
            } else if let Some(p) = args.get("path").and_then(Value::as_str) {
                std::fs::read_to_string(p).map_err(|e| format!("Cannot read '{p}': {e}"))
            } else {
                Err("Expected 'json' or 'path'".to_string())
            };
            let reply = match raw {
                Ok(txt) => {
                    let for_install = args
                        .get("forInstall")
                        .and_then(Value::as_bool)
                        .unwrap_or(true);
                    let base = crate::theme_registry::theme_base_dir();
                    let rep = crate::theme_registry::validate_theme_json_in(&base, &txt, for_install);
                    json!({
                        "ok": rep.errors.is_empty(),
                        "id": rep.id,
                        "errors": rep.errors,
                        "warnings": rep.warnings,
                    })
                }
                Err(e) => json!({ "ok": false, "errors": [e], "warnings": [] }),
            };
            ServiceOutcome {
                reply: Ok(reply),
                action: None,
            }
        }
        "theme.install" => {
            let raw = if let Some(j) = args.get("json").and_then(Value::as_str) {
                Ok(j.to_string())
            } else if let Some(p) = args.get("path").and_then(Value::as_str) {
                std::fs::read_to_string(p).map_err(|e| format!("Cannot read '{p}': {e}"))
            } else {
                Err("Expected 'json' or 'path'".to_string())
            };
            let res = match raw {
                Ok(txt) => {
                    let base = crate::theme_registry::theme_base_dir();
                    crate::theme_registry::install_theme_in(&base, &txt)
                }
                Err(e) => json!({ "ok": false, "errors": [e] }),
            };
            let ok = res.get("ok").and_then(Value::as_bool) == Some(true);
            let id = res
                .get("id")
                .and_then(Value::as_str)
                .unwrap_or("")
                .to_string();
            ServiceOutcome {
                reply: Ok(res),
                action: if ok {
                    Some(RuntimeAction::BroadcastEvent {
                        name: "ewok.theme.catalogChanged".to_string(),
                        payload: json!({ "action": "install", "id": id }),
                    })
                } else {
                    None
                },
            }
        }
        "theme.uninstall" => {
            let id = args.get("id").and_then(Value::as_str).unwrap_or("");
            let force = args.get("force").and_then(Value::as_bool).unwrap_or(false);
            let base = crate::theme_registry::theme_base_dir();
            let res = crate::theme_registry::uninstall_theme_in(&base, id, force);
            let ok = res.get("ok").and_then(Value::as_bool) == Some(true);
            ServiceOutcome {
                reply: Ok(res),
                action: if ok {
                    Some(RuntimeAction::BroadcastEvent {
                        name: "ewok.theme.catalogChanged".to_string(),
                        payload: json!({ "action": "uninstall", "id": id }),
                    })
                } else {
                    None
                },
            }
        }
        "theme.export" => {
            let id = args.get("id").and_then(Value::as_str).unwrap_or("");
            let base = crate::theme_registry::theme_base_dir();
            ServiceOutcome {
                reply: Ok(crate::theme_registry::export_theme_in(&base, id)),
                action: None,
            }
        }
        "display.info" => ServiceOutcome {
            reply: Ok(display_info_json(display)),
            action: None,
        },
        "display.setMode" => {
            let Some(w_raw) = args.get("width").and_then(Value::as_u64) else {
                return ServiceOutcome {
                    reply: Ok(json!({ "ok": false, "error": "missing width" })),
                    action: None,
                };
            };
            let Some(h_raw) = args.get("height").and_then(Value::as_u64) else {
                return ServiceOutcome {
                    reply: Ok(json!({ "ok": false, "error": "missing height" })),
                    action: None,
                };
            };
            let w = (w_raw as u32) & !1u32;
            let h = (h_raw as u32) & !1u32;
            if !(640..=3840).contains(&w)
                || !(480..=3840).contains(&h)
                || (w as u64) * (h as u64) > (3840u64 * 2160u64)
            {
                return ServiceOutcome {
                    reply: Ok(json!({
                        "ok": false,
                        "error": format!("resolution {w}x{h} out of range (max 3840x3840, <= 4K pixels)"),
                    })),
                    action: None,
                };
            }
            if !runtime_is_privileged_shell {
                // Persist /etc/display.json and delegate the privileged deskd
                // mode change to `--shell` (deskd will broadcast DISPLAY_CHANGED).
                let mut cfg = std::fs::read_to_string("/etc/display.json")
                    .ok()
                    .and_then(|s| serde_json::from_str::<Value>(&s).ok())
                    .and_then(|v| v.as_object().cloned())
                    .unwrap_or_default();
                cfg.insert("width".to_string(), json!(w));
                cfg.insert("height".to_string(), json!(h));
                cfg.entry("depth".to_string()).or_insert_with(|| json!(32));
                cfg.entry("rotate".to_string()).or_insert_with(|| json!(0));
                let persisted = serde_json::to_string_pretty(&Value::Object(cfg))
                    .ok()
                    .and_then(|text| {
                        let _ = std::fs::remove_file("/etc/display.json");
                        std::fs::write("/etc/display.json", format!("{text}\n")).ok()
                    })
                    .is_some();
                let (long_s, short_s) = if w > h { (w, h) } else { (h, w) };
                let scale: f32 = if short_s > 0
                    && short_s <= 1440
                    && long_s >= 2200
                    && (long_s as u64) * 100 >= (short_s as u64) * 185
                {
                    3.0
                } else if long_s >= 2200 {
                    2.0
                } else if long_s >= 1600 {
                    1.5
                } else {
                    1.0
                };
                let log_w = ((w as f32) / scale).round() as u32;
                let log_h = ((h as f32) / scale).round() as u32;
                return ServiceOutcome {
                    reply: Ok(json!({
                        "ok": true,
                        "delegated": true,
                        "persisted": persisted,
                        "width": log_w,
                        "height": log_h,
                        "physicalWidth": w,
                        "physicalHeight": h,
                        "scale": scale,
                    })),
                    action: Some(RuntimeAction::ForwardShellCommand {
                        command: json!({
                            "op": "display.setMode",
                            "width": w,
                            "height": h,
                        }),
                    }),
                };
            }
            let rc = desk.set_display_mode(0, w, h);
            if rc != 0 {
                return ServiceOutcome {
                    reply: Ok(json!({
                        "ok": false,
                        "error": format!("deskd set_display_mode({w}x{h}) failed (rc={rc})"),
                    })),
                    action: None,
                };
            }
            // Persist updated geometry to /etc/display.json (preserving existing keys).
            let mut cfg = std::fs::read_to_string("/etc/display.json")
                .ok()
                .and_then(|s| serde_json::from_str::<Value>(&s).ok())
                .and_then(|v| v.as_object().cloned())
                .unwrap_or_default();
            cfg.insert("width".to_string(), json!(w));
            cfg.insert("height".to_string(), json!(h));
            cfg.entry("depth".to_string()).or_insert_with(|| json!(32));
            cfg.entry("rotate".to_string()).or_insert_with(|| json!(0));
            let persisted = serde_json::to_string_pretty(&Value::Object(cfg))
                .ok()
                .and_then(|text| {
                    let _ = std::fs::remove_file("/etc/display.json");
                    std::fs::write("/etc/display.json", format!("{text}\n")).ok()
                })
                .is_some();

            let updated = desk.display(0).unwrap_or(*display);
            ServiceOutcome {
                reply: Ok(json!({
                    "ok": true,
                    "persisted": persisted,
                    "display": display_info_json(&updated),
                })),
                action: Some(RuntimeAction::RefreshDisplay),
            }
        }
        "wm.subscribe" => {
            let enabled = args.get("enable").and_then(Value::as_bool).unwrap_or(true);
            let include_all = args.get("all").and_then(Value::as_bool).unwrap_or(false);
            let filter = u32::from(include_all);
            let _ = desk.win_subscribe(enabled, filter);
            let scale = display_scale(display);
            ServiceOutcome {
                reply: Ok(json!({
                    "windows": build_wm_windows_json(desk, filter, scale),
                })),
                action: Some(RuntimeAction::SetWmSubscribe { enabled, filter }),
            }
        }
        "wm.activate" => svc_wm_hibernated_or(args, HibOp::Wake, |id| desk.activate_window(id)),
        "wm.minimize" => svc_wm_hibernated_or(args, HibOp::Noop, |id| {
            desk.set_state(id, win_state::MINIMIZED)
        }),
        "wm.maximize" => svc_wm_hibernated_or(args, HibOp::Wake, |id| {
            desk.set_state(id, win_state::MAXIMIZED)
        }),
        "wm.restore" => svc_wm_hibernated_or(args, HibOp::Wake, |id| {
            desk.set_state(id, win_state::NORMAL)
        }),
        "wm.close" => svc_wm_hibernated_or(args, HibOp::Close, |id| desk.request_close(id)),
        "wm.setGeometry" => {
            let Some(id) = args.get("id").and_then(Value::as_i64) else {
                return ServiceOutcome {
                    reply: Err("wm.setGeometry: missing window id".into()),
                    action: None,
                };
            };
            let s = display_scale(display);
            let x = (args.get("x").and_then(Value::as_f64).unwrap_or(0.0) as f32 * s).round() as i32;
            let y = (args.get("y").and_then(Value::as_f64).unwrap_or(0.0) as f32 * s).round() as i32;
            let w = (args.get("width").or_else(|| args.get("w")).and_then(Value::as_f64).unwrap_or(0.0) as f32 * s).round() as i32;
            let h = (args.get("height").or_else(|| args.get("h")).and_then(Value::as_f64).unwrap_or(0.0) as f32 * s).round() as i32;
            let rc = desk.set_geometry(id as i32, x, y, w, h);
            ServiceOutcome {
                reply: Ok(json!({ "ok": rc == 0, "rc": rc })),
                action: None,
            }
        }
        "wm.setPolicy" => {
            if !caller_is_shell {
                return ServiceOutcome {
                    reply: Err("access denied: wm.setPolicy requires shell role".to_string()),
                    action: None,
                };
            }
            let mode = match args.get("mode").and_then(Value::as_str).unwrap_or("desktop") {
                "mobile" => wm_policy::MOBILE,
                "kiosk" => wm_policy::KIOSK,
                _ => wm_policy::DESKTOP,
            };
            let mut flags = 0u32;
            if args.get("stripDecorations").and_then(Value::as_bool).unwrap_or(mode != wm_policy::DESKTOP) {
                flags |= wm_policy::FLAG_STRIP_DECORATIONS;
            }
            if args.get("noImplicitMenubar").and_then(Value::as_bool).unwrap_or(mode != wm_policy::DESKTOP) {
                flags |= wm_policy::FLAG_NO_IMPLICIT_MENUBAR;
            }
            if args.get("autoMaximize").and_then(Value::as_bool).unwrap_or(mode != wm_policy::DESKTOP) {
                flags |= wm_policy::FLAG_AUTO_MAXIMIZE;
            }
            let scale = display_scale(display);
            let (mut mx, mut my, mut mw, mut mh) = (0i32, 0i32, 0i32, 0i32);
            if let Some(mt) = args.get("minTarget") {
                mx = (mt.get("x").and_then(Value::as_f64).unwrap_or(0.0) as f32 * scale).round() as i32;
                my = (mt.get("y").and_then(Value::as_f64).unwrap_or(0.0) as f32 * scale).round() as i32;
                mw = (mt.get("w").and_then(Value::as_f64).unwrap_or(0.0) as f32 * scale).round() as i32;
                mh = (mt.get("h").and_then(Value::as_f64).unwrap_or(0.0) as f32 * scale).round() as i32;
                if mw > 0 && mh > 0 {
                    flags |= wm_policy::FLAG_HAS_MIN_TARGET;
                }
            }
            let rc = desk.set_wm_policy(mode, flags, mx, my, mw, mh);
            ServiceOutcome {
                reply: Ok(json!({ "ok": rc == 0, "rc": rc })),
                action: None,
            }
        }
        "wm.setMinTarget" => {
            if !caller_is_shell {
                return ServiceOutcome {
                    reply: Err("access denied: wm.setMinTarget requires shell role".to_string()),
                    action: None,
                };
            }
            let Some(id) = args.get("id").and_then(Value::as_i64) else {
                return ServiceOutcome {
                    reply: Err("wm.setMinTarget: missing window id".into()),
                    action: None,
                };
            };
            let s = display_scale(display);
            let x = (args.get("x").and_then(Value::as_f64).unwrap_or(0.0) as f32 * s).round() as i32;
            let y = (args.get("y").and_then(Value::as_f64).unwrap_or(0.0) as f32 * s).round() as i32;
            let w = (args.get("width").or_else(|| args.get("w")).and_then(Value::as_f64).unwrap_or(0.0) as f32 * s).round() as i32;
            let h = (args.get("height").or_else(|| args.get("h")).and_then(Value::as_f64).unwrap_or(0.0) as f32 * s).round() as i32;
            let rc = desk.win_set_min_target(id as i32, x, y, w, h);
            ServiceOutcome {
                reply: Ok(json!({ "ok": rc == 0, "rc": rc })),
                action: None,
            }
        }
        "display.setConfig" => {
            let mut mask = 0u32;
            let mut rot = display.rotation;
            let mut scale = display.scale;
            if let Some(r) = args.get("rotation").and_then(Value::as_u64) {
                mask |= 1 << 1; // DESK_DISPLAY_CHG_ROTATION
                rot = match r {
                    90 | 1 => 1,
                    180 | 2 => 2,
                    270 | 3 => 3,
                    _ => 0,
                };
            }
            if let Some(s) = args.get("scale").and_then(Value::as_f64) {
                mask |= 1 << 2; // DESK_DISPLAY_CHG_SCALE
                scale = if s > 10.0 {
                    s.round() as u32
                } else {
                    (s * 1000.0).round() as u32
                };
            }
            if !runtime_is_privileged_shell && mask != 0 {
                return ServiceOutcome {
                    reply: Ok(json!({ "ok": true, "delegated": true })),
                    action: Some(RuntimeAction::ForwardShellCommand {
                        command: json!({
                            "op": "display.setConfig",
                            "mask": mask,
                            "rotation": rot,
                            "scale": scale,
                        }),
                    }),
                };
            }
            let rc = if mask != 0 {
                desk.set_display_config(0, mask, rot, scale)
            } else {
                0
            };
            ServiceOutcome {
                reply: Ok(json!({ "ok": rc == 0, "rc": rc })),
                action: if rc == 0 && mask != 0 {
                    Some(RuntimeAction::RefreshDisplay)
                } else {
                    None
                },
            }
        }
        "display.setInsets" => {
            if !caller_is_shell {
                return ServiceOutcome {
                    reply: Err("access denied: display.setInsets requires shell role".to_string()),
                    action: None,
                };
            }
            let scale = display_scale(display);
            let mut flags = 0u32;
            let mut top = 0i32;
            let mut bottom = 0i32;
            let mut left = 0i32;
            let mut right = 0i32;
            let mut kb_h = 0i32;
            let mut kb_ms = 0u32;
            if args.get("top").is_some()
                || args.get("bottom").is_some()
                || args.get("left").is_some()
                || args.get("right").is_some()
            {
                flags |= 1 << 0; // DESK_INSETS_FLAG_SAFE_AREA
                top = (args.get("top").and_then(Value::as_f64).unwrap_or(0.0) as f32 * scale).round() as i32;
                bottom = (args.get("bottom").and_then(Value::as_f64).unwrap_or(0.0) as f32 * scale).round() as i32;
                left = (args.get("left").and_then(Value::as_f64).unwrap_or(0.0) as f32 * scale).round() as i32;
                right = (args.get("right").and_then(Value::as_f64).unwrap_or(0.0) as f32 * scale).round() as i32;
            }
            if let Some(kh) = args.get("keyboardHeight").and_then(Value::as_f64) {
                flags |= 1 << 1; // DESK_INSETS_FLAG_KEYBOARD
                kb_h = (kh as f32 * scale).round() as i32;
                kb_ms = args.get("keyboardAnimMs").and_then(Value::as_u64).unwrap_or(220) as u32;
            }
            let rc = desk.set_insets(0, flags, top, bottom, left, right, kb_h, kb_ms);
            ServiceOutcome {
                reply: Ok(json!({ "ok": rc == 0, "rc": rc })),
                action: None,
            }
        }
        "gesture.grab" => {
            if !caller_is_shell {
                return ServiceOutcome {
                    reply: Err("access denied: gesture.grab requires shell role".to_string()),
                    action: None,
                };
            }
            let kind = match args.get("kind").and_then(Value::as_str).unwrap_or("") {
                "edge_bottom" | "edgeSwipeBottom" => gesture::EDGE_SWIPE_BOTTOM,
                "edge_top" | "edgeSwipeTop" => gesture::EDGE_SWIPE_TOP,
                "edge_left" | "edgeSwipeLeft" => gesture::EDGE_SWIPE_LEFT,
                "edge_right" | "edgeSwipeRight" => gesture::EDGE_SWIPE_RIGHT,
                "swipe" => gesture::SWIPE,
                "pinch" => gesture::PINCH,
                "long_press" | "longPress" => gesture::LONG_PRESS,
                "double_tap" | "doubleTap" => gesture::DOUBLE_TAP,
                _ => args.get("kind").and_then(Value::as_u64).unwrap_or(0) as u32,
            };
            let fingers = args.get("fingers").and_then(Value::as_u64).unwrap_or(1) as u32;
            if let Some(gid) = desk.gesture_grab(kind, fingers) {
                ServiceOutcome {
                    reply: Ok(json!({ "ok": true, "grabId": gid })),
                    action: None,
                }
            } else {
                ServiceOutcome {
                    reply: Ok(json!({ "ok": false })),
                    action: None,
                }
            }
        }
        "gesture.ungrab" => {
            if !caller_is_shell {
                return ServiceOutcome {
                    reply: Err("access denied: gesture.ungrab requires shell role".to_string()),
                    action: None,
                };
            }
            let gid = args.get("grabId").and_then(Value::as_u64).unwrap_or(0) as u32;
            let rc = desk.gesture_ungrab(gid);
            ServiceOutcome {
                reply: Ok(json!({ "ok": rc == 0, "rc": rc })),
                action: None,
            }
        }
        "wm.list" => {
            let include_all = args.get("all").and_then(Value::as_bool).unwrap_or(false);
            let filter = u32::from(include_all);
            ServiceOutcome {
                reply: Ok(json!({
                    "selfWinId": caller_win_id,
                    "windows": build_wm_windows_json(desk, filter, display_scale(display)),
                })),
                action: None,
            }
        }
        "window.selfId" => ServiceOutcome {
            reply: Ok(json!({ "winId": caller_win_id })),
            action: None,
        },
        "window.setBackdrop" => ServiceOutcome {
            reply: Ok(svc_window_set_backdrop(desk, caller_win_id, args, display_scale(display))),
            action: None,
        },
        "window.setTransform" => {
            svc_window_set_transform(desk, caller_win_id, args, display_scale(display))
        }
        "window.setRegions" => ServiceOutcome {
            reply: Ok(svc_window_set_regions(desk, caller_win_id, args, display_scale(display))),
            action: None,
        },
        "window.setSizeHints" => ServiceOutcome {
            reply: Ok(svc_window_set_size_hints(desk, caller_win_id, args, display_scale(display))),
            action: None,
        },
        "window.setCursor" => ServiceOutcome {
            reply: Ok(svc_window_set_cursor(desk, caller_win_id, args)),
            action: None,
        },
        "window.startMove" => {
            let wid = resolve_win_id(args, caller_win_id);
            let rc = if wid > 0 { desk.interactive_move(wid) } else { -1 };
            ServiceOutcome {
                reply: Ok(json!({ "ok": rc == 0, "rc": rc })),
                action: None,
            }
        }
        "window.startResize" => {
            let wid = resolve_win_id(args, caller_win_id);
            let edges = args.get("edges").and_then(Value::as_u64).unwrap_or(10) as u32;
            let rc = if wid > 0 { desk.interactive_resize(wid, edges) } else { -1 };
            ServiceOutcome {
                reply: Ok(json!({ "ok": rc == 0, "rc": rc })),
                action: None,
            }
        }
        "window.setCapturePreview" => svc_window_set_capture_preview(args, display_scale(display)),
        "display.setPower" => {
            if !caller_is_shell {
                return ServiceOutcome {
                    reply: Err("access denied: display.setPower requires shell role".to_string()),
                    action: None,
                };
            }
            let state = match args.get("state").and_then(Value::as_str).unwrap_or("on") {
                "off" => 2u32,
                "dim" => 1u32,
                _ => 0u32,
            };
            let rc = desk.set_display_power(0, state);
            ServiceOutcome {
                reply: Ok(json!({ "ok": rc == 0, "rc": rc })),
                action: None,
            }
        }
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
        "runtime.info" => ServiceOutcome {
            reply: Ok(json!({
                "ok": true,
                "abiVersion": 1,
                "isolation": "per-app-process",
                "zygoteActive": crate::app_host::zygote_is_active(),
                "features": crate::compiled_features(),
            })),
            action: None,
        },
        "session.info" => {
            let shell = load_session_shell();
            let mode = crate::tsx_loader::shell_mode_for_path(&shell);
            ServiceOutcome {
                reply: Ok(json!({
                    "ok": true,
                    "version": 1,
                    "shell": shell,
                    "mode": mode,
                    "formFactor": mode,
                    "isolateShell": true,
                })),
                action: None,
            }
        }
        "session.switchShell" => {
            let req_shell = args
                .get("shell")
                .and_then(Value::as_str)
                .map(|s| s.trim())
                .filter(|s| !s.is_empty());
            let req_mode = args
                .get("mode")
                .and_then(Value::as_str)
                .map(|s| s.trim());
            let target: Option<String> = match (req_shell, req_mode) {
                (Some(s), _) => Some(s.to_string()),
                (None, Some("desktop")) => Some("/apps/desktop".to_string()),
                (None, Some("mobile")) => Some("/apps/desktop-mobile".to_string()),
                _ => None,
            };
            match target {
                Some(shell) if crate::tsx_loader::is_valid_shell_target(&shell) => {
                    let mode = crate::tsx_loader::shell_mode_for_path(&shell);
                    let doc = json!({
                        "version": 1,
                        "shell": shell,
                        "mode": mode,
                        "formFactor": mode,
                        "isolateShell": true,
                    });
                    let serialized = serde_json::to_string_pretty(&doc).unwrap_or_default() + "\n";
                    if let Err(err) = std::fs::write("/tmp/desk-session.json", &serialized) {
                        return ServiceOutcome {
                            reply: Ok(json!({
                                "ok": false,
                                "error": format!("failed to persist session override: {err}"),
                            })),
                            action: None,
                        };
                    }
                    let _ = std::fs::write("/etc/desk/session.json", &serialized);
                    ServiceOutcome {
                        reply: Ok(json!({
                            "ok": true,
                            "shell": shell,
                            "mode": mode,
                        })),
                        action: Some(RuntimeAction::SwitchShell { shell }),
                    }
                }
                Some(shell) => ServiceOutcome {
                    reply: Ok(json!({
                        "ok": false,
                        "error": format!("invalid or uninstalled shell (must declare role=shell): {shell}"),
                    })),
                    action: None,
                },
                None => ServiceOutcome {
                    reply: Ok(json!({
                        "ok": false,
                        "error": "invalid shell target (expected shell path or desktop/mobile mode)",
                    })),
                    action: None,
                },
            }
        }
        "subsurface.attach" => svc_subsurface_attach(
            caller_win_id,
            caller_instance_id,
            args,
            display_scale(display),
        ),
        "subsurface.cmd" => svc_subsurface_cmd(args, display_scale(display)),
        "subsurface.status" => ServiceOutcome {
            reply: Ok(svc_subsurface_status(args)),
            action: None,
        },
        "subsurface.detach" => svc_subsurface_detach(args),
        "state.save" => {
            let state = args.get("state").cloned().unwrap_or(Value::Null);
            ServiceOutcome {
                reply: Ok(json!({ "ok": true })),
                action: Some(RuntimeAction::SaveAppState { state }),
            }
        }
        "state.load" => ServiceOutcome {
            reply: Ok(match caller_saved_state {
                Some(state) if !state.is_null() => json!({ "restored": true, "state": state }),
                _ => json!({ "restored": false, "state": Value::Null }),
            }),
            action: None,
        },
        "lifecycle.setKeepAlive" => {
            let active = args
                .get("active")
                .and_then(Value::as_bool)
                .unwrap_or(false);
            ServiceOutcome {
                reply: Ok(json!({ "ok": true, "active": active })),
                action: Some(RuntimeAction::SetKeepAlive { active }),
            }
        }
        "term.spawn" => {
            let cols = args
                .get("cols")
                .and_then(Value::as_u64)
                .unwrap_or(80)
                .clamp(10, 500) as u16;
            let rows = args
                .get("rows")
                .and_then(Value::as_u64)
                .unwrap_or(24)
                .clamp(4, 200) as u16;
            let shell = args
                .get("shell")
                .and_then(Value::as_str)
                .filter(|s| !s.is_empty());
            let cwd = args
                .get("cwd")
                .and_then(Value::as_str)
                .filter(|s| !s.is_empty());
            match crate::desk_ffi::term_spawn(cols, rows, shell, cwd) {
                Ok(sid) => {
                    let pid = crate::desk_ffi::term_shell_pid(sid);
                    let dev = crate::desk_ffi::term_dev_path();
                    ServiceOutcome {
                        reply: Ok(json!({
                            "ok": true,
                            "sid": sid,
                            "pid": pid,
                            "dev": dev,
                            "cols": cols,
                            "rows": rows,
                        })),
                        action: Some(RuntimeAction::TrackTerm { sid }),
                    }
                }
                Err(code) => ServiceOutcome {
                    reply: Ok(json!({
                        "ok": false,
                        "error": format!("term_spawn failed (rc={code})"),
                    })),
                    action: None,
                },
            }
        }
        "term.write" => {
            let sid = args.get("sid").and_then(Value::as_i64).unwrap_or(0) as i32;
            let data = args.get("data").and_then(Value::as_str).unwrap_or("");
            let written = if sid > 0 {
                crate::desk_ffi::term_write(sid, data.as_bytes())
            } else {
                -1
            };
            ServiceOutcome {
                reply: Ok(json!({ "ok": written >= 0, "written": written.max(0) })),
                action: None,
            }
        }
        "term.resize" => {
            let sid = args.get("sid").and_then(Value::as_i64).unwrap_or(0) as i32;
            let cols = args
                .get("cols")
                .and_then(Value::as_u64)
                .unwrap_or(80)
                .clamp(10, 500) as u16;
            let rows = args
                .get("rows")
                .and_then(Value::as_u64)
                .unwrap_or(24)
                .clamp(4, 200) as u16;
            let rc = if sid > 0 {
                crate::desk_ffi::term_resize(sid, cols, rows)
            } else {
                -1
            };
            ServiceOutcome {
                reply: Ok(json!({ "ok": rc == 0, "cols": cols, "rows": rows })),
                action: None,
            }
        }
        "input.key" => {
            if !caller_is_shell {
                return ServiceOutcome {
                    reply: Err("access denied: input.key requires shell role".to_string()),
                    action: None,
                };
            }
            let keycode = args.get("keycode").and_then(Value::as_u64).unwrap_or(0) as u32;
            let modifiers = args.get("modifiers").and_then(Value::as_u64).unwrap_or(0) as u32;
            let ascii = args
                .get("ascii")
                .and_then(Value::as_u64)
                .map(|v| v as u32)
                .or_else(|| {
                    args.get("char")
                        .and_then(Value::as_str)
                        .and_then(|s| s.bytes().next())
                        .filter(|&b| (0x20..0x7f).contains(&b))
                        .map(|b| b as u32)
                })
                .unwrap_or(0);
            let tap = args.get("tap").and_then(Value::as_bool).unwrap_or(true);
            let rc = if tap {
                let r1 = desk.inject_key(keycode, true, modifiers, ascii);
                let r2 = desk.inject_key(keycode, false, modifiers, 0);
                if r1 != 0 { r1 } else { r2 }
            } else {
                let pressed = args.get("pressed").and_then(Value::as_bool).unwrap_or(true);
                desk.inject_key(keycode, pressed, modifiers, if pressed { ascii } else { 0 })
            };
            ServiceOutcome {
                reply: Ok(json!({ "ok": rc == 0, "rc": rc })),
                action: None,
            }
        }
        "input.text" => {
            if !caller_is_shell {
                return ServiceOutcome {
                    reply: Err("access denied: input.text requires shell role".to_string()),
                    action: None,
                };
            }
            let text = args.get("text").and_then(Value::as_str).unwrap_or("");
            let win_id = args.get("winId").and_then(Value::as_i64).unwrap_or(0) as i32;
            let rc = if text.is_empty() {
                0
            } else {
                desk.ime_commit(win_id, text)
            };
            ServiceOutcome {
                reply: Ok(json!({ "ok": rc == 0, "rc": rc })),
                action: None,
            }
        }
        "term.close" => {
            let sid = args.get("sid").and_then(Value::as_i64).unwrap_or(0) as i32;
            if sid > 0 {
                let _ = crate::desk_ffi::term_close(sid);
            }
            ServiceOutcome {
                reply: Ok(json!({ "ok": sid > 0 })),
                action: (sid > 0).then_some(RuntimeAction::UntrackTerm { sid }),
            }
        }
        "net.info" => ServiceOutcome {
            reply: Ok(svc_net_info()),
            action: None,
        },
        "net.probe" => ServiceOutcome {
            reply: Ok(svc_net_probe(args)),
            action: None,
        },
        "net.fetch" => ServiceOutcome {
            reply: Ok(svc_net_fetch(args)),
            action: None,
        },
        "ws.connect" => ServiceOutcome {
            reply: Ok(svc_ws_connect(args)),
            action: None,
        },
        "ws.send" => ServiceOutcome {
            reply: Ok(svc_ws_send(args)),
            action: None,
        },
        "ws.poll" => ServiceOutcome {
            reply: Ok(svc_ws_poll(args)),
            action: None,
        },
        "ws.close" => ServiceOutcome {
            reply: Ok(svc_ws_close(args)),
            action: None,
        },
        "sse.open" => ServiceOutcome {
            reply: Ok(svc_sse_open(args)),
            action: None,
        },
        "sse.poll" => ServiceOutcome {
            reply: Ok(svc_sse_poll(args)),
            action: None,
        },
        "sse.close" => ServiceOutcome {
            reply: Ok(svc_sse_close(args)),
            action: None,
        },
        "wifi.state" => ServiceOutcome {
            reply: Ok(svc_wifi_state()),
            action: None,
        },
        "wifi.scan" => ServiceOutcome {
            reply: Ok(svc_wifi_scan()),
            action: None,
        },
        "wifi.list" => ServiceOutcome {
            reply: Ok(svc_wifi_list()),
            action: None,
        },
        "wifi.connect" => ServiceOutcome {
            reply: Ok(svc_wifi_connect(args)),
            action: None,
        },
        "wifi.disconnect" => ServiceOutcome {
            reply: Ok(svc_wifi_disconnect()),
            action: None,
        },
        "bt.state" => ServiceOutcome {
            reply: Ok(svc_bt_state()),
            action: None,
        },
        "bt.devices" => ServiceOutcome {
            reply: Ok(svc_bt_devices()),
            action: None,
        },
        "bt.cmd" => ServiceOutcome {
            reply: Ok(svc_bt_cmd(args)),
            action: None,
        },
        other => ServiceOutcome {
            reply: Err(format!("unknown service: ewok.{other}")),
            action: None,
        },
    }
}

/// Logical HiDPI UI scale factor (`deskd` milli-units / 1000.0, clamped to `0.5..=3.0`).
pub fn display_scale(d: &EwokDisplayInfo) -> f32 {
    if d.scale >= 250 {
        (d.scale as f32 / 1000.0).clamp(0.5, 3.0)
    } else {
        1.0
    }
}

/// Formats display geometry JSON matching `apps/desktop/system.ts` `Display`.
///
/// `width`, `height`, `radius`, and `safe` are expressed in logical points
/// (`physical / scale`), while `physicalWidth`, `physicalHeight`, and `scale`
/// expose the native framebuffer geometry for Settings / Display diagnostics.
pub fn display_info_json(d: &EwokDisplayInfo) -> Value {
    let shape = match d.shape_type {
        1 => "round",
        2 => "rounded_rect",
        _ => "rect",
    };
    let s = display_scale(d);
    let lw = (d.width as f32 / s).round().max(1.0) as u32;
    let lh = (d.height as f32 / s).round().max(1.0) as u32;
    let sx = (d.safe_x as f32 / s).round() as i32;
    let sy = (d.safe_y as f32 / s).round() as i32;
    let sw = (d.safe_w as f32 / s).round().max(1.0) as i32;
    let sh = (d.safe_h as f32 / s).round().max(1.0) as i32;
    let rad = (d.shape_radius as f32 / s).round() as u32;
    let rot_deg = match d.rotation {
        1 => 90u32,
        2 => 180u32,
        3 => 270u32,
        90 | 180 | 270 => d.rotation,
        _ => 0u32,
    };
    json!({
        "width": lw,
        "height": lh,
        "physicalWidth": d.width,
        "physicalHeight": d.height,
        "scale": s,
        "rotation": rot_deg,
        "shape": shape,
        "radius": rad,
        "safe": {
            "x": sx,
            "y": sy,
            "width": sw,
            "height": sh,
        }
    })
}

/// Builds the `WinInfo[]` JSON array matching `apps/desktop/system.ts` in logical points.
pub fn build_wm_windows_json(desk: &DeskConn, filter: u32, scale: f32) -> Value {
    let s = if scale.is_finite() && scale > 0.0 { scale } else { 1.0 };
    let list = desk.win_list(filter);
    let mut live_ids = std::collections::HashSet::with_capacity(list.len());
    let mut items = Vec::with_capacity(list.len());
    for w in list {
        live_ids.insert(w.win_id);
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
            "hibernated": false,
            "x": (w.x as f32 / s).round() as i32,
            "y": (w.y as f32 / s).round() as i32,
            "w": (w.w as f32 / s).round() as i32,
            "h": (w.h as f32 / s).round() as i32,
            "type": w.kind,
        }));
    }
    for snap in hibernate::list_snapshots() {
        if live_ids.contains(&snap.orig_win_id) {
            continue;
        }
        items.push(json!({
            "id": snap.id,
            "title": snap.title,
            "app": snap.app_id,
            "state": "minimized",
            "focused": false,
            "mapped": false,
            "hibernated": true,
            "x": (snap.bounds.x as f32 / s).round() as i32,
            "y": (snap.bounds.y as f32 / s).round() as i32,
            "w": (snap.bounds.w as f32 / s).round() as i32,
            "h": (snap.bounds.h as f32 / s).round() as i32,
            "type": win_type::NORMAL,
        }));
    }
    Value::Array(items)
}

#[derive(Clone, Copy)]
enum HibOp {
    Wake,
    Close,
    Noop,
}

fn svc_wm_hibernated_or(
    args: &Value,
    hib_op: HibOp,
    f: impl FnOnce(i32) -> i32,
) -> ServiceOutcome {
    let Some(id) = args.get("id").and_then(Value::as_i64).map(|v| v as i32) else {
        return ServiceOutcome {
            reply: Err("missing window id".to_string()),
            action: None,
        };
    };
    if hibernate::is_hibernated_win_id(id) {
        return match hib_op {
            HibOp::Noop => ServiceOutcome {
                reply: Ok(Value::Null),
                action: None,
            },
            HibOp::Close => {
                let _ = hibernate::discard_snapshot(id);
                ServiceOutcome {
                    reply: Ok(Value::Null),
                    action: Some(RuntimeAction::RefreshWmWindows),
                }
            }
            HibOp::Wake => {
                if let Some((source_path, resume_path)) = hibernate::prepare_resume(id) {
                    let zargs = vec![
                        "--restore".to_string(),
                        resume_path,
                        source_path.clone(),
                    ];
                    if !crate::app_host::try_spawn_via_zygote(&zargs) {
                        let mut fallback = vec!["--no-zygote".to_string()];
                        fallback.extend(zargs);
                        let _ = spawn_detached("/bin/nsh", &fallback);
                    }
                    ServiceOutcome {
                        reply: Ok(Value::Null),
                        action: Some(RuntimeAction::RefreshWmWindows),
                    }
                } else {
                    // Already claimed by a paired `restore` right before `activate`.
                    ServiceOutcome {
                        reply: Ok(Value::Null),
                        action: None,
                    }
                }
            }
        };
    }
    let rc = f(id);
    ServiceOutcome {
        reply: if rc == 0 {
            Ok(Value::Null)
        } else {
            Err(format!("desk error rc={rc}"))
        },
        action: None,
    }
}

fn is_safe_fs_read_path(path: &str) -> bool {
    if path.is_empty() || !path.starts_with('/') || path.contains('\0') {
        return false;
    }
    if path.split('/').any(|seg| seg == "..") {
        return false;
    }
    // Block reading/listing raw character/block devices under /dev to prevent
    // input/compositor snooping or blocking the single-threaded runtime.
    if path == "/dev" || path.starts_with("/dev/") {
        return false;
    }
    true
}

fn svc_fs_list(args: &Value) -> Value {
    let path = args.get("path").and_then(Value::as_str).unwrap_or("/");
    if !is_safe_fs_read_path(path) {
        return json!({ "ok": false, "path": path, "error": "path not permitted" });
    }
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
    if !is_safe_fs_read_path(path) {
        return json!({ "ok": false, "path": path, "error": "path not permitted" });
    }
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
        let mut zargs = Vec::new();
        if let Some(ref id) = app_id {
            zargs.push("--app-id".to_string());
            zargs.push(id.clone());
        }
        zargs.push(target.clone());
        if crate::app_host::try_spawn_via_zygote(&zargs) {
            return ServiceOutcome {
                reply: Ok(json!({ "pid": 0, "isolated": true, "zygote": true })),
                action: None,
            };
        }
        let mut fallback_args = vec!["--no-zygote".to_string()];
        fallback_args.extend(zargs);
        let pid = spawn_detached("/bin/nsh", &fallback_args);
        if pid > 0 {
            return ServiceOutcome {
                reply: Ok(json!({ "pid": pid, "isolated": true, "zygote": false })),
                action: None,
            };
        }
        return ServiceOutcome {
            reply: Err(format!("failed to spawn isolated NSH app: {target}")),
            action: None,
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
/// in its own isolated `/bin/nsh` process (via Zygote COW).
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
                "--standalone" | "-s" | "--no-zygote" => i += 1,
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
            "capsMask": g.caps_mask,
            "capsHi": g.caps_hi,
            "backdropBlurSupported": (g.caps_hi & (1u32 << 3)) != 0,
            "regionsSupported": (g.caps_hi & (1u32 << 4)) != 0,
            "captureSupported": (g.caps_hi & (1u32 << 6)) != 0,
            "transformSupported": (g.caps_hi & (1u32 << 8)) != 0,
            "maxSubsurfaces": g.max_subsurfaces,
            "activeSubsurfaces": g.active_subsurfaces,
            "fps": g.compositor_fps,
        })
    } else {
        json!({
            "ok": false,
            "deskVersion": "1.0",
            "g2dAvailable": false,
            "pgl3dAvailable": false,
            "subsurfaceSupported": false,
            "swapchainSupported": false,
            "capsMask": 0,
            "capsHi": 0,
            "backdropBlurSupported": false,
            "regionsSupported": false,
            "captureSupported": false,
            "transformSupported": false,
            "fps": 0,
        })
    }
}

fn resolve_win_id(args: &Value, caller_win_id: i32) -> i32 {
    args.get("winId")
        .or_else(|| args.get("id"))
        .and_then(Value::as_i64)
        .map(|v| v as i32)
        .filter(|&v| v > 0)
        .unwrap_or(caller_win_id)
}

fn parse_argb_hex(s: &str) -> u32 {
    let hex = s.strip_prefix('#').or_else(|| s.strip_prefix("0x")).unwrap_or(s);
    match hex.len() {
        8 => u32::from_str_radix(hex, 16).unwrap_or(0),
        6 => 0xFF00_0000 | u32::from_str_radix(hex, 16).unwrap_or(0),
        _ => 0,
    }
}

fn svc_window_set_backdrop(desk: &DeskConn, caller_win_id: i32, args: &Value, scale: f32) -> Value {
    let wid = resolve_win_id(args, caller_win_id);
    if wid <= 0 {
        return json!({ "ok": false, "error": "window not mapped yet" });
    }
    let style = match args.get("style").and_then(Value::as_str).unwrap_or("none") {
        "blur" => 1u32,
        "acrylic" => 2u32,
        _ => args.get("style").and_then(Value::as_u64).unwrap_or(0) as u32,
    };
    let radius = (args.get("radius").and_then(Value::as_f64).unwrap_or(16.0) * scale as f64)
        .round()
        .max(0.0) as u32;
    let tint = args
        .get("tint")
        .and_then(|v| {
            v.as_u64()
                .map(|n| n as u32)
                .or_else(|| v.as_str().map(parse_argb_hex))
        })
        .unwrap_or(0);
    let corner = (args.get("cornerRadius").and_then(Value::as_f64).unwrap_or(0.0) * scale as f64)
        .round()
        .max(0.0) as u32;
    let rc = desk.set_backdrop(wid, style, radius, tint, corner);
    json!({ "ok": rc == 0, "rc": rc, "winId": wid })
}

fn svc_window_set_transform(
    desk: &DeskConn,
    caller_win_id: i32,
    args: &Value,
    scale: f32,
) -> ServiceOutcome {
    let wid = resolve_win_id(args, caller_win_id);
    if wid <= 0 {
        return ServiceOutcome {
            reply: Ok(json!({ "ok": false, "error": "window not mapped yet" })),
            action: None,
        };
    }
    let reset = args.get("reset").and_then(Value::as_bool).unwrap_or(false);
    let ease = match args.get("ease").and_then(Value::as_str).unwrap_or("out") {
        "none" => 0u32,
        "spring" => 2u32,
        _ => 1u32,
    };
    let flags = ease | if reset { 1u32 << 8 } else { 0u32 };
    let tx = (args.get("tx").and_then(Value::as_f64).unwrap_or(0.0) * scale as f64).round() as i32;
    let ty = (args.get("ty").and_then(Value::as_f64).unwrap_or(0.0) * scale as f64).round() as i32;
    let sx = (args.get("scaleX").and_then(Value::as_f64).unwrap_or(1.0) * 65536.0).round() as i32;
    let sy = (args.get("scaleY").and_then(Value::as_f64).unwrap_or(1.0) * 65536.0).round() as i32;
    let opacity = args
        .get("opacity")
        .and_then(Value::as_f64)
        .map(|v| {
            if v <= 1.0 {
                (v.clamp(0.0, 1.0) * 255.0).round() as u32
            } else {
                v.clamp(0.0, 255.0).round() as u32
            }
        })
        .unwrap_or(255u32);
    let duration_ms = args.get("durationMs").and_then(Value::as_u64).unwrap_or(0) as u32;
    let rc = desk.set_transform(wid, flags, tx, ty, sx, sy, opacity, duration_ms);
    // `deskd` lets an isolated app transform its own windows only; the shell
    // does it for another app's (Mission Control).
    if rc != 0 && wid != caller_win_id {
        return ServiceOutcome {
            reply: Ok(json!({ "ok": true, "delegated": true, "winId": wid })),
            action: Some(RuntimeAction::ForwardShellCommand {
                command: json!({
                    "op": "window.setTransform",
                    "winId": wid,
                    "flags": flags,
                    "tx": tx,
                    "ty": ty,
                    "scaleX": sx,
                    "scaleY": sy,
                    "opacity": opacity,
                    "durationMs": duration_ms,
                }),
            }),
        };
    }
    ServiceOutcome {
        reply: Ok(json!({ "ok": rc == 0, "rc": rc, "winId": wid })),
        action: None,
    }
}

fn parse_rect_array(val: Option<&Value>, scale: f32) -> Vec<[i32; 4]> {
    let Some(arr) = val.and_then(Value::as_array) else {
        return Vec::new();
    };
    let s = scale as f64;
    let mut out = Vec::with_capacity(arr.len().min(4));
    for item in arr.iter().take(4) {
        let x = (item.get("x").and_then(Value::as_f64).unwrap_or(0.0) * s).round() as i32;
        let y = (item.get("y").and_then(Value::as_f64).unwrap_or(0.0) * s).round() as i32;
        let w = (item.get("w").or_else(|| item.get("width")).and_then(Value::as_f64).unwrap_or(0.0) * s).round() as i32;
        let h = (item.get("h").or_else(|| item.get("height")).and_then(Value::as_f64).unwrap_or(0.0) * s).round() as i32;
        out.push([x, y, w, h]);
    }
    out
}

fn svc_window_set_regions(desk: &DeskConn, caller_win_id: i32, args: &Value, scale: f32) -> Value {
    let wid = resolve_win_id(args, caller_win_id);
    if wid <= 0 {
        return json!({ "ok": false, "error": "window not mapped yet" });
    }
    let mut flags = 0u32;
    let opaque = if args.get("opaque").is_some() {
        flags |= 1u32 << 0;
        parse_rect_array(args.get("opaque"), scale)
    } else {
        Vec::new()
    };
    let input = if args.get("input").is_some() {
        flags |= 1u32 << 1;
        parse_rect_array(args.get("input"), scale)
    } else {
        Vec::new()
    };
    let rc = desk.set_regions(wid, flags, &opaque, &input);
    json!({ "ok": rc == 0, "rc": rc, "winId": wid })
}

fn svc_window_set_size_hints(desk: &DeskConn, caller_win_id: i32, args: &Value, scale: f32) -> Value {
    let wid = resolve_win_id(args, caller_win_id);
    if wid <= 0 {
        return json!({ "ok": false, "error": "window not mapped yet" });
    }
    let s = scale as f64;
    let g = |k: &str| {
        let v = args.get(k).and_then(Value::as_f64).unwrap_or(0.0);
        if v > 0.0 { (v * s).round() as i32 } else { 0 }
    };
    let rc = desk.set_size_hints(wid, g("minW"), g("minH"), g("maxW"), g("maxH"), g("stepW"), g("stepH"));
    json!({ "ok": rc == 0, "rc": rc })
}

fn svc_window_set_cursor(desk: &DeskConn, caller_win_id: i32, args: &Value) -> Value {
    let wid = resolve_win_id(args, caller_win_id);
    if wid <= 0 {
        return json!({ "ok": false, "error": "window not mapped yet" });
    }
    let cid = match args.get("cursor").and_then(Value::as_str).unwrap_or("default") {
        "pointer" => 1u32,
        "text" => 2u32,
        "crosshair" => 3u32,
        "move" => 4u32,
        "wait" => 5u32,
        "not-allowed" => 6u32,
        "resize-h" => 7u32,
        "resize-v" => 8u32,
        "resize-d1" => 9u32,
        "resize-d2" => 10u32,
        "hand" => 11u32,
        "hidden" => 0xFFFF_FFFFu32,
        _ => args.get("cursor").and_then(Value::as_u64).unwrap_or(0) as u32,
    };
    let rc = desk.set_cursor(wid, cid);
    json!({ "ok": rc == 0, "rc": rc })
}

fn svc_window_set_capture_preview(args: &Value, scale: f32) -> ServiceOutcome {
    let enabled = args.get("enabled").and_then(Value::as_bool).unwrap_or(true);
    if !enabled {
        return ServiceOutcome {
            reply: Ok(json!({ "ok": true, "enabled": false })),
            action: Some(RuntimeAction::SetCapturePreview { preview: None }),
        };
    }
    let s = scale as f64;
    let target_win_id = args.get("targetWinId").and_then(Value::as_i64).unwrap_or(0) as i32;
    let x = (args.get("x").and_then(Value::as_f64).unwrap_or(0.0) * s).round() as i32;
    let y = (args.get("y").and_then(Value::as_f64).unwrap_or(0.0) * s).round() as i32;
    let w = (args.get("w").or_else(|| args.get("width")).and_then(Value::as_f64).unwrap_or(320.0) * s).round() as i32;
    let h = (args.get("h").or_else(|| args.get("height")).and_then(Value::as_f64).unwrap_or(200.0) * s).round() as i32;
    let radius = (args.get("radius").and_then(Value::as_f64).unwrap_or(12.0) * s).round() as i32;
    let include_cursor = args.get("includeCursor").and_then(Value::as_bool).unwrap_or(true);
    let fps = args.get("fps").and_then(Value::as_u64).unwrap_or(15).clamp(2, 120);
    let preview = crate::surface_mgr::CapturePreview {
        target_win_id,
        x,
        y,
        w: w.max(32),
        h: h.max(32),
        radius: radius.max(0),
        include_cursor,
        interval_us: 1_000_000u64 / fps,
        last_us: 0,
    };
    ServiceOutcome {
        reply: Ok(json!({ "ok": true, "enabled": true, "targetWinId": target_win_id })),
        action: Some(RuntimeAction::SetCapturePreview {
            preview: Some(preview),
        }),
    }
}

fn svc_subsurface_attach(
    caller_win_id: i32,
    caller_instance_id: u32,
    args: &Value,
    scale: f32,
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

    let s = scale as f64;
    let x = (args.get("x").and_then(Value::as_f64).unwrap_or(0.0) * s).round() as i32;
    let y = (args.get("y").and_then(Value::as_f64).unwrap_or(0.0) * s).round() as i32;
    let w = (args
        .get("width")
        .or_else(|| args.get("w"))
        .and_then(Value::as_f64)
        .unwrap_or(480.0)
        * s)
        .round()
        .clamp(32.0, 4096.0) as i32;
    let h = (args
        .get("height")
        .or_else(|| args.get("h"))
        .and_then(Value::as_f64)
        .unwrap_or(320.0)
        * s)
        .round()
        .clamp(32.0, 4096.0) as i32;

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

fn svc_subsurface_cmd(args: &Value, scale: f32) -> ServiceOutcome {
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
    let scaled_cmd = if let Some(rest) = cmd.strip_prefix("rect ") {
        let nums: Vec<f64> = rest
            .split_whitespace()
            .filter_map(|p| p.parse::<f64>().ok())
            .collect();
        if nums.len() >= 4 {
            let s = scale as f64;
            let x = (nums[0] * s).round() as i32;
            let y = (nums[1] * s).round() as i32;
            let w = (nums[2] * s).round().max(1.0) as i32;
            let h = (nums[3] * s).round().max(1.0) as i32;
            if nums.len() >= 5 {
                format!("rect {x} {y} {w} {h} {}", nums[4].round() as i32)
            } else {
                format!("rect {x} {y} {w} {h}")
            }
        } else {
            cmd.to_string()
        }
    } else {
        cmd.to_string()
    };
    match send_subsurface_cmd(ctl_id, &scaled_cmd) {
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

/// Signals a subsurface engine to quit and releases its SHM control entry.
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
    // Remove first only for on-disk /etc/desk/ (ext2d) so a shorter JSON config
    // never leaves trailing bytes; /tmp/ (ramfsd) supports O_TRUNC natively and
    // must not be unlinked while concurrent readers (e.g. deskd) poll it.
    if !path.starts_with("/tmp/") {
        let _ = std::fs::remove_file(path);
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

fn parse_hex_argb(s: &str) -> Option<u32> {
    let hex = s.trim().strip_prefix('#')?;
    match hex.len() {
        6 => u32::from_str_radix(hex, 16).ok().map(|rgb| 0xFF00_0000 | rgb),
        8 => u32::from_str_radix(hex, 16).ok(),
        _ => None,
    }
}

// ---- Real Network (/dev/net0), Wi-Fi (/dev/wl0), and Bluetooth (/dev/bt0) --

fn svc_net_info() -> Value {
    let has_net0 = crate::desk_ffi::dev_exists("/dev/net0");
    let has_eth0 = crate::desk_ffi::dev_exists("/dev/eth0");
    let has_wl0 = crate::desk_ffi::dev_exists("/dev/wl0");
    if !has_net0 {
        return json!({
            "ok": true,
            "available": false,
            "connected": false,
            "kind": "none",
            "interface": "",
            "linkDev": "",
            "ip": "",
            "netmask": "",
            "gateway": "",
            "broadcast": "",
            "mac": "",
            "interfaces": [],
            "reason": "/dev/net0 not mounted",
        });
    }

    let raw = crate::desk_ffi::dev_cmd("/dev/net0", "ip").unwrap_or_default();
    let ifaces: Vec<Value> = serde_json::from_str::<Value>(&raw)
        .ok()
        .and_then(|v| v.as_array().cloned())
        .unwrap_or_default();

    let primary = ifaces.iter().find(|entry| {
        let ip = entry.get("ip").and_then(Value::as_str).unwrap_or("");
        !ip.is_empty() && ip != "0.0.0.0" && !ip.starts_with("127.")
    });

    let ip = primary
        .and_then(|e| e.get("ip"))
        .and_then(Value::as_str)
        .unwrap_or("");
    let netmask = primary
        .and_then(|e| e.get("netmask"))
        .and_then(Value::as_str)
        .unwrap_or("");
    let gateway = primary
        .and_then(|e| e.get("gateway"))
        .and_then(Value::as_str)
        .unwrap_or("");
    let broadcast = primary
        .and_then(|e| e.get("broadcast"))
        .and_then(Value::as_str)
        .unwrap_or("");
    let mac = primary
        .and_then(|e| e.get("mac"))
        .and_then(Value::as_str)
        .unwrap_or("");

    let kind = if has_wl0 {
        "wifi"
    } else if has_eth0 {
        "ethernet"
    } else {
        "net"
    };
    let link_dev = if has_wl0 {
        "/dev/wl0"
    } else if has_eth0 {
        "/dev/eth0"
    } else {
        "/dev/net0"
    };

    json!({
        "ok": true,
        "available": true,
        "connected": !ip.is_empty(),
        "kind": kind,
        "interface": "/dev/net0",
        "linkDev": link_dev,
        "ip": ip,
        "netmask": netmask,
        "gateway": gateway,
        "broadcast": broadcast,
        "mac": mac,
        "interfaces": ifaces,
    })
}

fn svc_net_probe(args: &Value) -> Value {
    let host = args
        .get("host")
        .and_then(Value::as_str)
        .unwrap_or("")
        .trim();
    let port = args
        .get("port")
        .and_then(Value::as_u64)
        .filter(|&p| p > 0 && p <= 65535)
        .unwrap_or(80) as u16;
    let timeout_ms = args
        .get("timeoutMs")
        .and_then(Value::as_i64)
        .unwrap_or(2500)
        .clamp(200, 15000) as i32;
    if host.is_empty() {
        return json!({ "ok": false, "reachable": false, "error": "missing host" });
    }
    match crate::desk_ffi::net_tcp_probe(host, port, timeout_ms) {
        Ok(rtt_ms) => json!({
            "ok": true,
            "reachable": true,
            "host": host,
            "port": port,
            "rttMs": rtt_ms,
        }),
        Err(rc) => json!({
            "ok": true,
            "reachable": false,
            "host": host,
            "port": port,
            "error": format!("connect failed (rc={rc})"),
        }),
    }
}

fn parse_http_url(url: &str) -> Option<(String, u16, String)> {
    let rest = url.trim().strip_prefix("http://")?;
    let (host_port, path) = match rest.find('/') {
        Some(idx) => (&rest[..idx], &rest[idx..]),
        None => (rest, "/"),
    };
    let (host, port) = match host_port.rsplit_once(':') {
        Some((h, p)) => (h, p.parse::<u16>().ok()?),
        None => (host_port, 80u16),
    };
    if host.is_empty() || port == 0 {
        return None;
    }
    Some((host.to_string(), port, path.to_string()))
}

fn svc_net_fetch(args: &Value) -> Value {
    let (host, port, path) = if let Some(url) = args.get("url").and_then(Value::as_str) {
        match parse_http_url(url) {
            Some(parts) => parts,
            None => {
                return json!({
                    "ok": false,
                    "error": "invalid url (only http://host[:port][/path] supported)",
                });
            }
        }
    } else {
        let host = args.get("host").and_then(Value::as_str).unwrap_or("").trim();
        let port = args
            .get("port")
            .and_then(Value::as_u64)
            .filter(|&p| p > 0 && p <= 65535)
            .unwrap_or(80) as u16;
        let path = args.get("path").and_then(Value::as_str).unwrap_or("/");
        if host.is_empty() {
            return json!({ "ok": false, "error": "missing url or host" });
        }
        (host.to_string(), port, path.to_string())
    };

    let method = args
        .get("method")
        .and_then(Value::as_str)
        .unwrap_or("GET")
        .trim()
        .to_uppercase();
    let method = match method.as_str() {
        "GET" | "POST" | "PUT" | "DELETE" | "HEAD" => method,
        _ => return json!({ "ok": false, "error": "unsupported HTTP method" }),
    };
    let timeout_ms = args
        .get("timeoutMs")
        .and_then(Value::as_i64)
        .unwrap_or(4000)
        .clamp(200, 15000) as i32;
    let body_str = args.get("body").and_then(Value::as_str);

    let t0 = crate::desk_ffi::time_us();
    match crate::desk_ffi::net_http_request(
        &host,
        port,
        &method,
        &path,
        body_str.map(str::as_bytes),
        timeout_ms,
    ) {
        Ok(raw) => {
            let latency_ms = crate::desk_ffi::time_us().saturating_sub(t0) / 1000;
            let (head, body) = match raw.find("\r\n\r\n") {
                Some(pos) => (&raw[..pos], &raw[pos + 4..]),
                None => match raw.find("\n\n") {
                    Some(pos) => (&raw[..pos], &raw[pos + 2..]),
                    None => (raw.as_str(), ""),
                },
            };
            let mut lines = head.lines();
            let status_line = lines.next().unwrap_or("").trim().to_string();
            let status = status_line
                .split_whitespace()
                .nth(1)
                .and_then(|s| s.parse::<u16>().ok())
                .unwrap_or(0);
            let mut headers = serde_json::Map::new();
            for line in lines {
                if let Some((k, v)) = line.split_once(':') {
                    headers.insert(k.trim().to_lowercase(), Value::String(v.trim().to_string()));
                }
            }
            json!({
                "ok": status > 0,
                "status": status,
                "statusLine": status_line,
                "headers": Value::Object(headers),
                "body": body,
                "latencyMs": latency_ms,
            })
        }
        Err(rc) => json!({
            "ok": false,
            "error": format!("http request failed (rc={rc})"),
        }),
    }
}

fn svc_ws_connect(args: &Value) -> Value {
    let url = args.get("url").and_then(Value::as_str).unwrap_or("").trim();
    if url.is_empty() {
        return json!({ "ok": false, "error": "missing ws url" });
    }
    let timeout_ms = args
        .get("timeoutMs")
        .and_then(Value::as_i64)
        .unwrap_or(5000)
        .clamp(200, 15000) as i32;
    match crate::ws_client::ws_connect(url, timeout_ms) {
        Ok(id) => json!({ "ok": true, "id": id }),
        Err(err) => json!({ "ok": false, "error": err }),
    }
}

fn svc_ws_send(args: &Value) -> Value {
    let id = args.get("id").and_then(Value::as_u64).unwrap_or(0) as u32;
    let text = args.get("text").and_then(Value::as_str).unwrap_or("");
    if id == 0 {
        return json!({ "ok": false, "error": "missing ws id" });
    }
    match crate::ws_client::ws_send(id, text) {
        Ok(()) => json!({ "ok": true }),
        Err(err) => json!({ "ok": false, "error": err }),
    }
}

fn svc_ws_poll(args: &Value) -> Value {
    let id = args.get("id").and_then(Value::as_u64).unwrap_or(0) as u32;
    if id == 0 {
        return json!({ "ok": false, "connected": false, "messages": [], "closed": true, "error": "missing ws id" });
    }
    match crate::ws_client::ws_poll(id) {
        Ok((messages, closed)) => json!({
            "ok": true,
            "connected": !closed,
            "messages": messages,
            "closed": closed,
        }),
        Err(err) => json!({
            "ok": false,
            "connected": false,
            "messages": [],
            "closed": true,
            "error": err,
        }),
    }
}

fn svc_ws_close(args: &Value) -> Value {
    let id = args.get("id").and_then(Value::as_u64).unwrap_or(0) as u32;
    if id > 0 {
        crate::ws_client::ws_close(id);
    }
    json!({ "ok": true })
}

fn svc_sse_open(args: &Value) -> Value {
    let url = args.get("url").and_then(Value::as_str).unwrap_or("").trim();
    if url.is_empty() {
        return json!({ "ok": false, "error": "missing sse url" });
    }
    let last_event_id = args
        .get("lastEventId")
        .and_then(Value::as_str)
        .filter(|s| !s.trim().is_empty());
    let timeout_ms = args
        .get("timeoutMs")
        .and_then(Value::as_i64)
        .unwrap_or(6000)
        .clamp(200, 15000) as i32;
    match crate::sse_client::sse_open(url, last_event_id, timeout_ms) {
        Ok(id) => json!({ "ok": true, "id": id }),
        Err(err) => json!({ "ok": false, "error": err }),
    }
}

fn svc_sse_poll(args: &Value) -> Value {
    let id = args.get("id").and_then(Value::as_u64).unwrap_or(0) as u32;
    if id == 0 {
        return json!({
            "ok": false,
            "connected": false,
            "events": [],
            "closed": true,
            "error": "missing sse id",
        });
    }
    match crate::sse_client::sse_poll(id) {
        Ok((events, closed)) => {
            let list: Vec<Value> = events
                .into_iter()
                .map(|ev| {
                    json!({
                        "event": ev.event,
                        "id": ev.id,
                        "data": ev.data,
                    })
                })
                .collect();
            json!({
                "ok": true,
                "connected": !closed,
                "events": list,
                "closed": closed,
            })
        }
        Err(err) => json!({
            "ok": false,
            "connected": false,
            "events": [],
            "closed": true,
            "error": err,
        }),
    }
}

fn svc_sse_close(args: &Value) -> Value {
    let id = args.get("id").and_then(Value::as_u64).unwrap_or(0) as u32;
    if id > 0 {
        crate::sse_client::sse_close(id);
    }
    json!({ "ok": true })
}

fn svc_wifi_state() -> Value {
    let net = svc_net_info();
    if !crate::desk_ffi::dev_exists("/dev/wl0") {
        return json!({
            "ok": true,
            "available": false,
            "connected": false,
            "state": "unavailable",
            "ssid": "",
            "bssid": "",
            "rssi": 0,
            "channel": 0,
            "auth": "",
            "mac": "",
            "reason": "No Wi-Fi hardware (/dev/wl0 not mounted)",
            "net": net,
        });
    }
    let raw = crate::desk_ffi::dev_cmd("/dev/wl0", "state").unwrap_or_default();
    let parsed = serde_json::from_str::<Value>(&raw).unwrap_or_else(|_| json!({}));
    let state = parsed
        .get("state")
        .and_then(Value::as_str)
        .unwrap_or("unknown");
    let ssid = parsed.get("ssid").and_then(Value::as_str).unwrap_or("");
    json!({
        "ok": true,
        "available": true,
        "connected": state == "connected" && !ssid.is_empty(),
        "state": state,
        "ssid": ssid,
        "bssid": parsed.get("bssid").and_then(Value::as_str).unwrap_or(""),
        "rssi": parsed.get("rssi").and_then(Value::as_i64).unwrap_or(0),
        "channel": parsed.get("channel").and_then(Value::as_i64).unwrap_or(0),
        "auth": parsed.get("auth").and_then(Value::as_str).unwrap_or(""),
        "cipher": parsed.get("cipher").and_then(Value::as_str).unwrap_or(""),
        "mac": parsed.get("mac").and_then(Value::as_str).unwrap_or(""),
        "net": net,
    })
}

fn svc_wifi_scan() -> Value {
    if !crate::desk_ffi::dev_exists("/dev/wl0") {
        return json!({ "ok": false, "available": false, "error": "/dev/wl0 not mounted" });
    }
    match crate::desk_ffi::dev_cmd("/dev/wl0", "scan") {
        Ok(raw) => json!({ "ok": true, "available": true, "reply": raw.trim() }),
        Err(rc) => json!({ "ok": false, "available": true, "error": format!("scan failed rc={rc}") }),
    }
}

fn svc_wifi_list() -> Value {
    if !crate::desk_ffi::dev_exists("/dev/wl0") {
        return json!({ "ok": true, "available": false, "networks": [] });
    }
    let raw = crate::desk_ffi::dev_cmd("/dev/wl0", "list").unwrap_or_default();
    let arr = serde_json::from_str::<Value>(&raw)
        .ok()
        .and_then(|v| v.as_array().cloned())
        .unwrap_or_default();
    let mut by_ssid: HashMap<String, Value> = HashMap::new();
    for item in arr {
        let ssid = item
            .get("ssid")
            .and_then(Value::as_str)
            .unwrap_or("")
            .trim()
            .to_string();
        if ssid.is_empty() {
            continue;
        }
        let rssi = item.get("rssi").and_then(Value::as_i64).unwrap_or(-100);
        let replace = by_ssid
            .get(&ssid)
            .and_then(|cur| cur.get("rssi").and_then(Value::as_i64))
            .is_none_or(|cur_rssi| rssi > cur_rssi);
        if replace {
            by_ssid.insert(ssid, item);
        }
    }
    let mut networks: Vec<Value> = by_ssid.into_values().collect();
    networks.sort_by(|a, b| {
        let ra = a.get("rssi").and_then(Value::as_i64).unwrap_or(-100);
        let rb = b.get("rssi").and_then(Value::as_i64).unwrap_or(-100);
        rb.cmp(&ra)
    });
    json!({ "ok": true, "available": true, "networks": networks })
}

fn svc_wifi_connect(args: &Value) -> Value {
    if !crate::desk_ffi::dev_exists("/dev/wl0") {
        return json!({ "ok": false, "available": false, "error": "/dev/wl0 not mounted" });
    }
    let ssid = args.get("ssid").and_then(Value::as_str).unwrap_or("").trim();
    let password = args.get("password").and_then(Value::as_str).unwrap_or("");
    if ssid.is_empty() || ssid.chars().any(|c| c.is_control() || c == ' ') {
        return json!({ "ok": false, "available": true, "error": "invalid ssid" });
    }
    if password.chars().any(|c| c.is_control()) {
        return json!({ "ok": false, "available": true, "error": "invalid password" });
    }
    let cmd = if password.is_empty() {
        format!("connect {ssid}")
    } else {
        format!("connect {ssid} {password}")
    };
    match crate::desk_ffi::dev_cmd("/dev/wl0", &cmd) {
        Ok(reply) => json!({ "ok": true, "available": true, "reply": reply.trim() }),
        Err(rc) => json!({ "ok": false, "available": true, "error": format!("connect failed rc={rc}") }),
    }
}

fn svc_wifi_disconnect() -> Value {
    if !crate::desk_ffi::dev_exists("/dev/wl0") {
        return json!({ "ok": false, "available": false, "error": "/dev/wl0 not mounted" });
    }
    match crate::desk_ffi::dev_cmd("/dev/wl0", "disconnect") {
        Ok(reply) => json!({ "ok": true, "available": true, "reply": reply.trim() }),
        Err(rc) => json!({ "ok": false, "available": true, "error": format!("disconnect failed rc={rc}") }),
    }
}

fn parse_bt_kv_i64(line: &str, key: &str) -> Option<i64> {
    let idx = line.find(key)?;
    let rest = &line[idx + key.len()..];
    let tok = rest.split_whitespace().next()?;
    tok.parse::<i64>().ok()
}

fn parse_bt_kv_hex(line: &str, key: &str) -> Option<u32> {
    let idx = line.find(key)?;
    let rest = &line[idx + key.len()..];
    let tok = rest.split_whitespace().next()?;
    let hex = tok.strip_prefix("0x").or_else(|| tok.strip_prefix("0X")).unwrap_or(tok);
    u32::from_str_radix(hex, 16).ok()
}

fn is_valid_bt_addr(addr: &str) -> bool {
    let b = addr.as_bytes();
    if b.len() != 17 {
        return false;
    }
    for (i, &ch) in b.iter().enumerate() {
        if i % 3 == 2 {
            if ch != b':' {
                return false;
            }
        } else if !ch.is_ascii_hexdigit() {
            return false;
        }
    }
    true
}

fn svc_bt_state() -> Value {
    if !crate::desk_ffi::dev_exists("/dev/bt0") {
        return json!({
            "ok": true,
            "available": false,
            "powered": false,
            "ready": false,
            "scanning": false,
            "deviceCount": 0,
            "pending": 0,
            "reason": "No Bluetooth adapter (/dev/bt0 not mounted)",
        });
    }
    let raw = crate::desk_ffi::dev_cmd("/dev/bt0", "state").unwrap_or_default();
    let powered = parse_bt_kv_i64(&raw, "powered=").unwrap_or(0) != 0;
    let ready = parse_bt_kv_i64(&raw, "ready=").unwrap_or(0) != 0;
    let scanning = parse_bt_kv_i64(&raw, "scanning=").unwrap_or(0) != 0;
    let device_count = parse_bt_kv_i64(&raw, "devices=").unwrap_or(0);
    let pending = parse_bt_kv_i64(&raw, "pending=").unwrap_or(0);
    json!({
        "ok": true,
        "available": true,
        "powered": powered,
        "ready": ready,
        "scanning": scanning,
        "deviceCount": device_count,
        "pending": pending,
        "raw": raw.trim(),
    })
}

fn svc_bt_devices() -> Value {
    if !crate::desk_ffi::dev_exists("/dev/bt0") {
        return json!({ "ok": true, "available": false, "devices": [] });
    }
    let raw = crate::desk_ffi::dev_cmd("/dev/bt0", "devices").unwrap_or_default();
    let mut devices = Vec::new();
    for line in raw.lines() {
        let Some(pos) = line.find("device ") else {
            continue;
        };
        let after = &line[pos + 7..];
        let Some(addr) = after.split_whitespace().next() else {
            continue;
        };
        if !is_valid_bt_addr(addr) {
            continue;
        }
        let cod = parse_bt_kv_hex(line, "class=").unwrap_or(0);
        let rssi = parse_bt_kv_i64(line, "rssi=").unwrap_or(0);
        let connected = parse_bt_kv_i64(line, "connected=").unwrap_or(0) != 0;
        let paired = parse_bt_kv_i64(line, "paired=").unwrap_or(0) != 0;
        let name = line
            .find("name=")
            .map(|i| line[i + 5..].trim())
            .filter(|s| !s.is_empty() && *s != "-")
            .unwrap_or(addr);
        devices.push(json!({
            "addr": addr,
            "name": name,
            "cod": cod,
            "rssi": rssi,
            "connected": connected,
            "paired": paired,
        }));
    }
    json!({ "ok": true, "available": true, "devices": devices })
}

fn svc_bt_cmd(args: &Value) -> Value {
    if !crate::desk_ffi::dev_exists("/dev/bt0") {
        return json!({ "ok": false, "available": false, "error": "/dev/bt0 not mounted" });
    }
    let op = args.get("op").and_then(Value::as_str).unwrap_or("").trim();
    let addr = args.get("addr").and_then(Value::as_str).unwrap_or("").trim();
    let cmd = match op {
        "open" | "close" | "scan" | "stop" => op.to_string(),
        "connect" | "pair" | "disconnect" | "unpair" | "forget" => {
            if !is_valid_bt_addr(addr) {
                return json!({ "ok": false, "available": true, "error": "invalid bluetooth address" });
            }
            format!("{op} {addr}")
        }
        _ => return json!({ "ok": false, "available": true, "error": "unsupported bt op" }),
    };
    match crate::desk_ffi::dev_cmd("/dev/bt0", &cmd) {
        Ok(reply) => json!({ "ok": true, "available": true, "reply": reply.trim() }),
        Err(rc) => json!({ "ok": false, "available": true, "error": format!("bt cmd failed rc={rc}") }),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn fs_read_path_guard_blocks_traversal_and_dev_nodes() {
        assert!(is_safe_fs_read_path("/"));
        assert!(is_safe_fs_read_path("/etc/desk/settings.json"));
        assert!(is_safe_fs_read_path("/usr/media/audio"));
        assert!(!is_safe_fs_read_path(""));
        assert!(!is_safe_fs_read_path("relative/path"));
        assert!(!is_safe_fs_read_path("/etc/desk/../../etc/passwd"));
        assert!(!is_safe_fs_read_path("/dev"));
        assert!(!is_safe_fs_read_path("/dev/mouse0"));
        assert!(!is_safe_fs_read_path("/dev/desk"));
    }
}
