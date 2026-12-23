//! Native on-device NSH app loader supporting:
//! 1. Multi-file `.tsx`/`.ts`/`.jsx`/`.js` apps compiled directly on EwokOS via
//!    pure-Rust `oxc` (`nsh_bundler::compile_module`) + QuickJS `Bundle.chunks`,
//!    with mtime-validated on-device JS caching in `/tmp/nsh-cache/`.
//! 2. Prebuilt `bundle.js` / `bundle.nshc` fallback (zero-compile fast path).
//! 3. Full `nsh.json` manifest loading (`id`, `name`, `window`, `capabilities`).

use std::fs;
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::UNIX_EPOCH;

use nsh_core::access::Capabilities;
use nsh_core::desktop::{ApplicationOptions, MainWindowOptions};
use nsh_core::element::description::SetDescription;
use nsh_engine::{Bundle, Chunk, Policy};
use serde_json::{Value, json};

use crate::desk_ffi::klog_line;

/// Resolved NSH app ready to launch inside `MultiAppRuntime`.
pub struct LoadedApp {
    /// Logical app id (from `nsh.json` `"id"`, CLI override, or directory name).
    pub app_id: String,
    /// Short alias (e.g. `"finder"`, `"music"`).
    pub short_id: String,
    /// App role: `"app"` (default) or `"shell"`.
    pub role: String,
    /// Human-readable default window title.
    pub title: String,
    /// App root directory (used for `assets/` resolution).
    pub root_dir: PathBuf,
    /// Whether this app may hibernate (snapshot + exit) after extended background idle.
    pub hibernatable: bool,
    /// Ready-to-run `Bundle` (entry module + sibling chunks + policy).
    pub bundle: Bundle,
}

impl LoadedApp {
    /// Returns `true` when this app declares `"role": "shell"` in `nsh.json`.
    pub fn is_shell(&self) -> bool {
        self.role == "shell"
    }
}

/// Returns `true` if `path` is an installed NSH shell directory (`nsh.json`
/// declares `"role": "shell"`). Rejects non-shell apps and missing paths.
pub fn is_valid_shell_target(path: &str) -> bool {
    let p = Path::new(path);
    if !p.is_dir() {
        return false;
    }
    if let Some(m) = read_manifest(p) {
        return m.get("role").and_then(Value::as_str) == Some("shell");
    }
    path == "/apps/desktop" || path == "/apps/desktop-mobile"
}

/// Derives the logical session mode string (`"mobile"` or `"desktop"`) for a
/// shell directory path using its manifest `formFactors` or well-known name.
pub fn shell_mode_for_path(path: &str) -> &'static str {
    if path == "/apps/desktop-mobile" {
        return "mobile";
    }
    if path == "/apps/desktop" {
        return "desktop";
    }
    if let Some(m) = read_manifest(Path::new(path))
        && let Some(arr) = m.get("formFactors").and_then(Value::as_array)
    {
        let has_mobile = arr.iter().any(|v| v.as_str() == Some("mobile"));
        let has_desktop = arr.iter().any(|v| v.as_str() == Some("desktop"));
        if has_mobile && !has_desktop {
            return "mobile";
        }
    }
    "desktop"
}

/// Reads `/tmp/desk-session.json` (live runtime override) or `/etc/desk/session.json`
/// and returns the configured shell target path (e.g. `"/apps/desktop"` or
/// `"/apps/desktop-mobile"`), falling back cleanly.
pub fn load_session_shell() -> String {
    for path in ["/tmp/desk-session.json", "/etc/desk/session.json"] {
        if let Ok(text) = fs::read_to_string(path)
            && let Ok(v) = serde_json::from_str::<Value>(&text)
        {
            if let Some(shell) = v.get("shell").and_then(Value::as_str)
                && !shell.is_empty()
                && is_valid_shell_target(shell)
            {
                return shell.to_string();
            }
            if let Some(mode) = v
                .get("mode")
                .or_else(|| v.get("formFactor"))
                .and_then(Value::as_str)
            {
                let candidate = if mode == "mobile" {
                    "/apps/desktop-mobile"
                } else {
                    "/apps/desktop"
                };
                if is_valid_shell_target(candidate) {
                    return candidate.to_string();
                }
            }
        }
    }
    if Path::new("/apps/desktop").exists() {
        return "/apps/desktop".to_string();
    }
    if Path::new("/apps/desktop-mobile").exists() {
        return "/apps/desktop-mobile".to_string();
    }
    "/apps/desktop".to_string()
}

/// Curated metadata for native EwokOS X applications discovered under `/apps/<dir>`.
struct XAppMeta {
    name: &'static str,
    category: &'static str,
    dock_order: i64,
    accent: &'static str,
}

fn x_app_meta(dir_name: &str) -> Option<XAppMeta> {
    Some(match dir_name {
        "xterm" => XAppMeta { name: "XTerm", category: "system", dock_order: 110, accent: "#1e293b" },
        "calculator" => XAppMeta { name: "Calculator", category: "utilities", dock_order: 112, accent: "#f59e0b" },
        "calendar" => XAppMeta { name: "Calendar", category: "productivity", dock_order: 114, accent: "#ef4444" },
        "clock" => XAppMeta { name: "Clock", category: "utilities", dock_order: 116, accent: "#f97316" },
        "xfinder" => XAppMeta { name: "XFinder", category: "system", dock_order: 118, accent: "#3b82f6" },
        "ximg" => XAppMeta { name: "XImage", category: "media", dock_order: 120, accent: "#06b6d4" },
        "xread" => XAppMeta { name: "XReader", category: "productivity", dock_order: 122, accent: "#8b5cf6" },
        "SndPlayer" => XAppMeta { name: "Sound Player", category: "media", dock_order: 124, accent: "#ec4899" },
        "xprocs" => XAppMeta { name: "XProcs", category: "system", dock_order: 126, accent: "#10b981" },
        "xcores" => XAppMeta { name: "XCores", category: "system", dock_order: 128, accent: "#14b8a6" },
        "xlog" => XAppMeta { name: "XLog", category: "system", dock_order: 130, accent: "#64748b" },
        "xfonts" => XAppMeta { name: "XFonts", category: "utilities", dock_order: 132, accent: "#6366f1" },
        "xwifi" => XAppMeta { name: "XWiFi", category: "system", dock_order: 134, accent: "#0ea5e9" },
        "xbt" => XAppMeta { name: "XBluetooth", category: "system", dock_order: 136, accent: "#2563eb" },
        "xtheme" => XAppMeta { name: "XTheme", category: "system", dock_order: 138, accent: "#a855f7" },
        "xwm_theme" => XAppMeta { name: "XWM Theme", category: "system", dock_order: 140, accent: "#d946ef" },
        "xeyes" => XAppMeta { name: "XEyes", category: "utilities", dock_order: 142, accent: "#22c55e" },
        "multitouch" => XAppMeta { name: "MultiTouch", category: "utilities", dock_order: 144, accent: "#f43f5e" },
        "xapps" => XAppMeta { name: "XApps", category: "system", dock_order: 146, accent: "#0284c7" },
        "xDemo" => XAppMeta { name: "X Demo", category: "demos", dock_order: 148, accent: "#84cc16" },
        "wDemo" => XAppMeta { name: "Widget Demo", category: "demos", dock_order: 150, accent: "#eab308" },
        _ => return None,
    })
}

fn format_x_app_name(dir_name: &str) -> String {
    let mut out = String::with_capacity(dir_name.len());
    for (idx, part) in dir_name.split(['_', '-']).filter(|s| !s.is_empty()).enumerate() {
        if idx > 0 {
            out.push(' ');
        }
        let mut chars = part.chars();
        if let Some(first) = chars.next() {
            for c in first.to_uppercase() {
                out.push(c);
            }
            out.push_str(chars.as_str());
        }
    }
    if out.is_empty() {
        dir_name.to_string()
    } else {
        out
    }
}

fn discover_icon_file(path: &Path, dir_name: &str) -> Option<String> {
    let meta = fs::metadata(path).ok()?;
    let len = meta.len();
    if !meta.is_file() || len == 0 || len > 256 * 1024 {
        return None;
    }
    Some(format!("asset:/__apps__/{dir_name}/res/icon.png"))
}

/// Scans `/apps/*/nsh.json`, native EwokOS X applications (`/apps/<dir>/<dir>`),
/// and optional `/etc/desk/apps.json` native apps to produce the App Manifest v1
/// registry returned by `ewok.apps.list`.
pub fn discover_apps_registry(filter_role: Option<&str>, form_factor: Option<&str>) -> Vec<Value> {
    discover_apps_in_root(
        Path::new("/apps"),
        Some(Path::new("/etc/desk/apps.json")),
        filter_role,
        form_factor,
    )
}

/// Scans an explicit `apps_root` directory (and optional `apps.json` manifest)
/// for both NSH apps (`nsh.json`) and native EwokOS X apps (`<dir>/<dir>`).
pub fn discover_apps_in_root(
    apps_root: &Path,
    apps_json_path: Option<&Path>,
    filter_role: Option<&str>,
    form_factor: Option<&str>,
) -> Vec<Value> {
    let mut entries: Vec<Value> = Vec::new();
    let apps_root_str = apps_root.to_string_lossy();
    let apps_root_prefix = apps_root_str.trim_end_matches('/');

    if let Ok(rd) = fs::read_dir(apps_root) {
        for ent in rd.flatten() {
            let p = ent.path();
            if !p.is_dir() {
                continue;
            }
            let dir_name = p
                .file_name()
                .and_then(|s| s.to_str())
                .unwrap_or("")
                .to_string();
            if dir_name.is_empty() || dir_name == "shared" || dir_name.starts_with('.') {
                continue;
            }
            let Some(m) = read_manifest(&p) else {
                // Native EwokOS X app fallback: `/apps/<dir>/<dir>` executable
                // with optional native PNG icon `/apps/<dir>/res/icon.png`.
                let bin_path = p.join(&dir_name);
                if !bin_path.is_file() {
                    continue;
                }
                if let Some(want_role) = filter_role
                    && want_role != "app"
                {
                    continue;
                }
                let form_factors = vec![
                    "desktop".to_string(),
                    "tablet".to_string(),
                    "mobile".to_string(),
                ];
                if let Some(ff) = form_factor
                    && !form_factors.iter().any(|x| x == ff)
                {
                    continue;
                }
                let meta = x_app_meta(&dir_name);
                let name = meta
                    .as_ref()
                    .map(|m| m.name.to_string())
                    .unwrap_or_else(|| format_x_app_name(&dir_name));
                let category = meta
                    .as_ref()
                    .map(|m| m.category)
                    .unwrap_or("utilities");
                let dock_order = meta.as_ref().map(|m| m.dock_order).unwrap_or(160);
                let accent = meta.as_ref().map(|m| m.accent).unwrap_or("#64748b");
                let icon_png = p.join("res").join("icon.png");
                let icon_file = discover_icon_file(&icon_png, &dir_name);
                let short_id = dir_name.to_ascii_lowercase();
                let mut entry = json!({
                    "id": format!("org.ewokos.x.{short_id}"),
                    "shortId": short_id,
                    "name": name,
                    "role": "app",
                    "path": format!("{apps_root_prefix}/{dir_name}/{dir_name}"),
                    "icon": dir_name,
                    "category": category,
                    "formFactors": form_factors,
                    "orientation": "any",
                    "launchMode": "multiInstance",
                    "dockOrder": dock_order,
                    "pinned": false,
                    "accent": accent,
                    "native": true,
                    "xapp": true,
                });
                if let Some(uri) = icon_file
                    && let Some(obj) = entry.as_object_mut()
                {
                    obj.insert("iconFile".to_string(), Value::String(uri));
                }
                entries.push(entry);
                continue;
            };
            let id = m
                .get("id")
                .and_then(Value::as_str)
                .unwrap_or(&dir_name)
                .to_string();
            let short_id = m
                .get("shortId")
                .and_then(Value::as_str)
                .unwrap_or(&dir_name)
                .to_string();
            let name = m
                .get("name")
                .and_then(Value::as_str)
                .unwrap_or(&short_id)
                .to_string();
            let role = m
                .get("role")
                .and_then(Value::as_str)
                .unwrap_or("app")
                .to_string();
            if let Some(want_role) = filter_role
                && role != want_role
            {
                continue;
            }
            let form_factors: Vec<String> = m
                .get("formFactors")
                .and_then(Value::as_array)
                .map(|arr| {
                    arr.iter()
                        .filter_map(Value::as_str)
                        .map(ToString::to_string)
                        .collect()
                })
                .unwrap_or_else(|| vec!["desktop".to_string(), "mobile".to_string()]);
            if let Some(ff) = form_factor
                && !form_factors.iter().any(|x| x == ff)
            {
                continue;
            }
            let icon = m
                .get("icon")
                .and_then(Value::as_str)
                .unwrap_or(&short_id)
                .to_string();
            let category = m
                .get("category")
                .and_then(Value::as_str)
                .unwrap_or("utilities")
                .to_string();
            let launch_mode = m
                .get("launchMode")
                .and_then(Value::as_str)
                .unwrap_or("singleInstance")
                .to_string();
            let orientation = m
                .get("orientation")
                .and_then(Value::as_str)
                .unwrap_or("any")
                .to_string();
            let dock_order = m.get("dockOrder").and_then(Value::as_i64).unwrap_or(100);
            let pinned = m.get("pinned").and_then(Value::as_bool).unwrap_or(false);
            let accent = m
                .get("accent")
                .and_then(Value::as_str)
                .unwrap_or("#3b82f6")
                .to_string();
            let path = format!("{apps_root_prefix}/{dir_name}");
            entries.push(json!({
                "id": id,
                "shortId": short_id,
                "name": name,
                "role": role,
                "path": path,
                "icon": icon,
                "category": category,
                "formFactors": form_factors,
                "orientation": orientation,
                "launchMode": launch_mode,
                "dockOrder": dock_order,
                "pinned": pinned,
                "accent": accent,
                "native": false,
            }));
        }
    }

    // Optional native binary app entries (e.g. /bin/taskmgr) in /etc/desk/apps.json.
    if let Some(json_path) = apps_json_path
        && let Ok(text) = fs::read_to_string(json_path)
        && let Ok(Value::Array(arr)) = serde_json::from_str::<Value>(&text)
    {
        for item in arr {
            let role = item.get("role").and_then(Value::as_str).unwrap_or("app");
            if let Some(want_role) = filter_role
                && role != want_role
            {
                continue;
            }
            if let Some(ff) = form_factor
                && let Some(ffs) = item.get("formFactors").and_then(Value::as_array)
                && !ffs.iter().any(|x| x.as_str() == Some(ff))
            {
                continue;
            }
            entries.push(item);
        }
    }

    entries.sort_by(|a, b| {
        let oa = a.get("dockOrder").and_then(Value::as_i64).unwrap_or(100);
        let ob = b.get("dockOrder").and_then(Value::as_i64).unwrap_or(100);
        oa.cmp(&ob).then_with(|| {
            let na = a.get("name").and_then(Value::as_str).unwrap_or("");
            let nb = b.get("name").and_then(Value::as_str).unwrap_or("");
            na.cmp(nb)
        })
    });
    entries
}

/// Loads an NSH app from `target` (either a directory like `/apps/desktop` or a
/// single `.tsx`/`.js`/`.nshc` file).
pub fn load_app(target: &str, app_id_override: Option<&str>) -> Result<LoadedApp, String> {
    let target_path = Path::new(target);
    if !target_path.exists() {
        return Err(format!("app path does not exist: {target}"));
    }

    let (root_dir, explicit_file) = if target_path.is_dir() {
        (target_path.to_path_buf(), None)
    } else {
        (
            target_path
                .parent()
                .map(Path::to_path_buf)
                .unwrap_or_else(|| PathBuf::from(".")),
            Some(target_path.to_path_buf()),
        )
    };

    let manifest = read_manifest(&root_dir);
    let dir_name = root_dir
        .file_name()
        .and_then(|s| s.to_str())
        .unwrap_or("app")
        .to_string();

    let app_id = app_id_override
        .map(ToString::to_string)
        .or_else(|| {
            manifest
                .as_ref()
                .and_then(|m| m.get("id"))
                .and_then(Value::as_str)
                .map(ToString::to_string)
        })
        .unwrap_or_else(|| dir_name.clone());

    let short_id = manifest
        .as_ref()
        .and_then(|m| m.get("shortId"))
        .and_then(Value::as_str)
        .map(ToString::to_string)
        .unwrap_or_else(|| dir_name.clone());

    let role = manifest
        .as_ref()
        .and_then(|m| m.get("role"))
        .and_then(Value::as_str)
        .unwrap_or("app")
        .to_string();

    let title = manifest
        .as_ref()
        .and_then(|m| {
            m.get("window")
                .and_then(|w| w.get("title"))
                .and_then(Value::as_str)
                .or_else(|| m.get("name").and_then(Value::as_str))
        })
        .unwrap_or(&dir_name)
        .to_string();

    let hibernatable = manifest
        .as_ref()
        .and_then(|m| m.get("hibernatable"))
        .and_then(Value::as_bool)
        .unwrap_or(true);

    let mut bundle = load_bundle(&root_dir, explicit_file.as_deref())?;
    apply_manifest(&mut bundle, &app_id, manifest.as_ref())?;

    Ok(LoadedApp {
        app_id,
        short_id,
        role,
        title,
        root_dir,
        hibernatable,
        bundle,
    })
}

fn read_manifest(root: &Path) -> Option<Value> {
    for name in ["nsh.json", "app.json"] {
        let p = root.join(name);
        if let Ok(text) = fs::read_to_string(&p)
            && let Ok(v) = serde_json::from_str::<Value>(&text)
        {
            return Some(v);
        }
    }
    None
}

fn apply_manifest(
    bundle: &mut Bundle,
    app_id: &str,
    manifest: Option<&Value>,
) -> Result<(), String> {
    bundle.app_id = Some(app_id.to_string());
    let mut policy = Policy::development();
    // Default-deny: an app without an explicit `"capabilities"` block in
    // `nsh.json` receives zero host capabilities instead of `Capabilities::all()`.
    policy.declared = Some(Capabilities::default());

    if let Some(m) = manifest {
        if let Some(caps) = m.get("capabilities") {
            let (declared, _dropped) = Capabilities::from_json_lenient(caps)?;
            policy.declared = Some(declared);
        }
        if let Some(window) = m.get("window") {
            bundle.main_window = MainWindowOptions::from_json(window).ok();
        }
        if let Some(application) = m.get("application") {
            bundle.application = ApplicationOptions::from_json(application).ok();
        }
    }

    // Built-in private lifecycle & state-preservation primitives are safe for
    // every app (scoped strictly to the calling process's own snapshot/flag).
    if let Some(ref mut caps) = policy.declared {
        let has_wildcard = caps.host.iter().any(|h| h == "ewok.*" || h == "*");
        if !has_wildcard {
            for builtin in [
                "ewok.state.save",
                "ewok.state.load",
                "ewok.lifecycle.setKeepAlive",
            ] {
                if !caps.host.iter().any(|h| h == builtin) {
                    caps.host.push(builtin.to_string());
                }
            }
        }
    }

    bundle.policy = policy;
    Ok(())
}

fn load_bundle(root: &Path, explicit_file: Option<&Path>) -> Result<Bundle, String> {
    if let Some(file) = explicit_file {
        return load_single_entry(root, file);
    }

    // Prefer precompiled `bundle.nshb` (QuickJS bytecode pack for entry + chunks)
    // when it exists, matches this runtime's QuickJS `BYTECODE_VERSION`, and is
    // at least as new as the app & shared `.tsx/.ts` source trees.
    let tsx_entry = find_tsx_entry(root);
    let prebuilt_nshb = root.join("bundle.nshb");
    let prebuilt_nshc = root.join("bundle.nshc");
    let prebuilt_js = root.join("bundle.js");

    if prebuilt_nshb.is_file()
        && !sources_newer_than(root, &prebuilt_nshb)
        && !shared_sources_newer_than(root, &prebuilt_nshb)
    {
        match load_nshb(&prebuilt_nshb) {
            Ok(bundle) => return Ok(bundle),
            Err(err) => {
                klog_line(&format!(
                    "nsh: ignoring stale/incompatible {}: {err}",
                    prebuilt_nshb.display()
                ));
            }
        }
    }

    // If a single-file prebuilt bundle exists AND is at least as new as the
    // source tree, use it directly for instant startup.
    if prebuilt_nshc.is_file() && !sources_newer_than(root, &prebuilt_nshc) {
        let bytes = fs::read(&prebuilt_nshc).map_err(|e| format!("read bundle.nshc: {e}"))?;
        return Ok(unsafe { Bundle::bytecode(bytes) });
    }
    if prebuilt_js.is_file() && !sources_newer_than(root, &prebuilt_js) {
        let code = fs::read_to_string(&prebuilt_js).map_err(|e| format!("read bundle.js: {e}"))?;
        return Ok(Bundle::source(code));
    }

    if let Some(entry) = tsx_entry {
        return compile_tsx_project(root, &entry);
    }

    if prebuilt_nshb.is_file() {
        return load_nshb(&prebuilt_nshb);
    }
    if prebuilt_js.is_file() {
        let code = fs::read_to_string(&prebuilt_js).map_err(|e| format!("read bundle.js: {e}"))?;
        return Ok(Bundle::source(code));
    }
    if prebuilt_nshc.is_file() {
        let bytes = fs::read(&prebuilt_nshc).map_err(|e| format!("read bundle.nshc: {e}"))?;
        return Ok(unsafe { Bundle::bytecode(bytes) });
    }

    Err(format!(
        "no App.tsx, bundle.nshb, bundle.js, or bundle.nshc found in {}",
        root.display()
    ))
}

fn load_nshb(path: &Path) -> Result<Bundle, String> {
    const MAGIC: &[u8; 4] = b"NSHB";
    const FORMAT_VERSION: u32 = 1;

    let raw = fs::read(path).map_err(|e| format!("read {}: {e}", path.display()))?;
    let mut pos = 0usize;
    let take_u32 = |pos: &mut usize| -> Result<u32, String> {
        let end = pos.checked_add(4).ok_or_else(|| "nshb overflow".to_string())?;
        let slice = raw
            .get(*pos..end)
            .ok_or_else(|| "truncated nshb header".to_string())?;
        *pos = end;
        Ok(u32::from_le_bytes([slice[0], slice[1], slice[2], slice[3]]))
    };
    let take_bytes = |pos: &mut usize, len: usize| -> Result<&[u8], String> {
        let end = pos
            .checked_add(len)
            .ok_or_else(|| "nshb length overflow".to_string())?;
        let slice = raw
            .get(*pos..end)
            .ok_or_else(|| "truncated nshb payload".to_string())?;
        *pos = end;
        Ok(slice)
    };

    if take_bytes(&mut pos, 4)? != MAGIC {
        return Err("invalid nshb magic".to_string());
    }
    let fmt_ver = take_u32(&mut pos)?;
    if fmt_ver != FORMAT_VERSION {
        return Err(format!("unsupported nshb format v{fmt_ver}"));
    }
    let bc_ver_len = take_u32(&mut pos)? as usize;
    let bc_ver_bytes = take_bytes(&mut pos, bc_ver_len)?;
    let bc_ver = std::str::from_utf8(bc_ver_bytes)
        .map_err(|_| "invalid utf-8 bytecode version in nshb".to_string())?;
    if bc_ver != nsh_js::BYTECODE_VERSION {
        return Err(format!(
            "bytecode version mismatch (file '{bc_ver}' != runtime '{}')",
            nsh_js::BYTECODE_VERSION
        ));
    }

    let entry_len = take_u32(&mut pos)? as usize;
    let entry_bytes = take_bytes(&mut pos, entry_len)?.to_vec();
    let chunk_count = take_u32(&mut pos)? as usize;
    let mut chunks = Vec::with_capacity(chunk_count);
    for _ in 0..chunk_count {
        let id_len = take_u32(&mut pos)? as usize;
        let id_bytes = take_bytes(&mut pos, id_len)?;
        let id = std::str::from_utf8(id_bytes)
            .map_err(|_| "invalid utf-8 chunk id in nshb".to_string())?
            .to_string();
        let bc_len = take_u32(&mut pos)? as usize;
        let bc = take_bytes(&mut pos, bc_len)?.to_vec();
        // SAFETY: verified magic, format version, and exact `nsh_js::BYTECODE_VERSION`
        // from our own build-time `nsh-precompile` binary.
        chunks.push(unsafe { Chunk::bytecode(id, bc) });
    }

    // SAFETY: verified magic, format version, and exact `nsh_js::BYTECODE_VERSION`.
    let mut bundle = unsafe { Bundle::bytecode(entry_bytes) };
    if !chunks.is_empty() {
        bundle.chunks = Arc::new(chunks);
    }
    Ok(bundle)
}

fn shared_sources_newer_than(root: &Path, artifact: &Path) -> bool {
    let shared_dir = root
        .parent()
        .map(|p| p.join("shared"))
        .filter(|p| p.is_dir())
        .or_else(|| {
            let p = PathBuf::from("/apps/shared");
            p.is_dir().then_some(p)
        });
    shared_dir.is_some_and(|dir| sources_newer_than(&dir, artifact))
}

fn load_single_entry(root: &Path, file: &Path) -> Result<Bundle, String> {
    match file.extension().and_then(|e| e.to_str()) {
        Some("nshb") => load_nshb(file),
        Some("nshc") => {
            let bytes = fs::read(file).map_err(|e| format!("read {}: {e}", file.display()))?;
            Ok(unsafe { Bundle::bytecode(bytes) })
        }
        Some("js") => {
            let code =
                fs::read_to_string(file).map_err(|e| format!("read {}: {e}", file.display()))?;
            Ok(Bundle::source(code))
        }
        Some("tsx" | "ts" | "jsx") => compile_tsx_project(root, file),
        _ => Err(format!("unsupported entry file: {}", file.display())),
    }
}

fn find_tsx_entry(root: &Path) -> Option<PathBuf> {
    for rel in ["App.tsx", "src/App.tsx", "index.tsx", "src/index.tsx"] {
        let p = root.join(rel);
        if p.is_file() {
            return Some(p);
        }
    }
    None
}

fn file_stamp(path: &Path) -> (u64, u64) {
    let Ok(meta) = fs::metadata(path) else {
        return (0, 0);
    };
    let len = meta.len();
    let mtime = meta
        .modified()
        .ok()
        .and_then(|t| t.duration_since(UNIX_EPOCH).ok())
        .map_or(0, |d| d.as_secs());
    (mtime, len)
}

fn sources_newer_than(root: &Path, artifact: &Path) -> bool {
    let (art_mtime, _) = file_stamp(artifact);
    if art_mtime == 0 {
        return false;
    }
    let mut files = Vec::new();
    collect_source_files(root, root, &mut files);
    files
        .iter()
        .any(|(p, _)| file_stamp(p).0 > art_mtime)
}

fn collect_source_files(root: &Path, dir: &Path, out: &mut Vec<(PathBuf, String)>) {
    let Ok(rd) = fs::read_dir(dir) else {
        return;
    };
    let mut entries: Vec<PathBuf> = rd.filter_map(|e| e.ok().map(|e| e.path())).collect();
    entries.sort();

    for path in entries {
        let Some(name) = path.file_name().and_then(|n| n.to_str()) else {
            continue;
        };
        if name.starts_with('.') || name == "node_modules" || name == "dist" || name == "build" {
            continue;
        }
        if path.is_dir() {
            collect_source_files(root, &path, out);
            continue;
        }
        if name.contains(".test.") || name.ends_with(".d.ts") || name == "bundle.js" {
            continue;
        }
        let ext = path.extension().and_then(|e| e.to_str()).unwrap_or("");
        if matches!(ext, "tsx" | "ts" | "jsx" | "js")
            && let Ok(rel) = path.strip_prefix(root)
            && let Some(rel_str) = rel.to_str()
        {
            out.push((path.clone(), rel_str.replace('\\', "/")));
        }
    }
}

#[cfg(feature = "tsx")]
fn compile_tsx_project(root: &Path, entry: &Path) -> Result<Bundle, String> {
    let ui_sets: Vec<SetDescription> = vec![crate::base_registry().into()];
    let module_root = entry.parent().unwrap_or(root);
    let entry_rel = entry
        .strip_prefix(module_root)
        .ok()
        .and_then(|p| p.to_str())
        .unwrap_or("App.tsx")
        .replace('\\', "/");

    let entry_code = compile_file_cached(entry, &entry_rel, &ui_sets)?;

    let mut all_files = Vec::new();
    collect_source_files(module_root, module_root, &mut all_files);

    let mut chunks = Vec::new();
    for (abs, rel) in all_files {
        if abs == entry {
            continue;
        }
        let code = compile_file_cached(&abs, &rel, &ui_sets)?;
        let stem = strip_script_ext(&rel);
        chunks.push(Chunk::source(stem, code));
    }

    // Automatically inject shared CSS-token modules from `/apps/shared/*.{ts,tsx}`
    // so every app can `import { ... } from "./shared/theme"` cleanly.
    let shared_dir = module_root
        .parent()
        .map(|p| p.join("shared"))
        .filter(|p| p.is_dir())
        .or_else(|| {
            let p = PathBuf::from("/apps/shared");
            p.is_dir().then_some(p)
        });
    if let Some(sdir) = shared_dir {
        let mut shared_files = Vec::new();
        collect_source_files(&sdir, &sdir, &mut shared_files);
        for (abs, rel) in shared_files {
            let code = compile_file_cached(&abs, &format!("shared/{rel}"), &ui_sets)?;
            let stem = strip_script_ext(&rel);
            chunks.push(Chunk::source(format!("shared/{stem}"), code));
        }
    }

    let mut bundle = Bundle::source(entry_code);
    if !chunks.is_empty() {
        bundle.chunks = Arc::new(chunks);
    }
    Ok(bundle)
}

#[cfg(not(feature = "tsx"))]
fn compile_tsx_project(_root: &Path, entry: &Path) -> Result<Bundle, String> {
    Err(format!(
        "cannot compile {} (runtime built without `tsx` feature)",
        entry.display()
    ))
}

#[cfg(feature = "tsx")]
fn compile_file_cached(
    abs_path: &Path,
    rel_name: &str,
    ui_sets: &[SetDescription],
) -> Result<String, String> {
    let (mtime, size) = file_stamp(abs_path);
    let cache_path = cache_file_for(abs_path, mtime, size);
    if let Ok(cached) = fs::read_to_string(&cache_path) {
        return Ok(cached);
    }

    let source =
        fs::read_to_string(abs_path).map_err(|e| format!("read {}: {e}", abs_path.display()))?;
    let compiled = nsh_bundler::compile_module(rel_name, &source, ui_sets)
        .map_err(|e| format!("compile {rel_name}: {e}"))?;

    if let Some(parent) = cache_path.parent() {
        let _ = fs::create_dir_all(parent);
    }
    let _ = fs::write(&cache_path, &compiled);
    klog_line(&format!("nsh: compiled {rel_name} ({} B)", compiled.len()));
    Ok(compiled)
}

#[cfg(feature = "tsx")]
fn cache_file_for(abs_path: &Path, mtime: u64, size: u64) -> PathBuf {
    let mut hash: u64 = 0xcbf2_9ce4_8422_2325;
    for b in abs_path.to_string_lossy().as_bytes() {
        hash ^= u64::from(*b);
        hash = hash.wrapping_mul(0x0100_0000_01b3);
    }
    PathBuf::from(format!("/tmp/nsh-cache/{hash:016x}_{mtime}_{size}.js"))
}

fn strip_script_ext(rel: &str) -> String {
    for ext in [".tsx", ".ts", ".jsx", ".js"] {
        if let Some(stem) = rel.strip_suffix(ext) {
            return stem.to_string();
        }
    }
    rel.to_string()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn discovers_nsh_and_native_x_apps_with_icon_files() {
        let tmp = std::env::temp_dir().join(format!("nsh_discover_x_{}", std::process::id()));
        let _ = fs::remove_dir_all(&tmp);
        fs::create_dir_all(tmp.join("finder")).unwrap();
        fs::write(
            tmp.join("finder/nsh.json"),
            r#"{"id":"org.ewokos.finder","shortId":"finder","name":"Finder","role":"app","dockOrder":10,"pinned":true}"#,
        )
        .unwrap();

        fs::create_dir_all(tmp.join("xterm/res")).unwrap();
        fs::write(tmp.join("xterm/xterm"), b"ELF").unwrap();
        fs::write(tmp.join("xterm/res/icon.png"), b"PNG").unwrap();

        fs::create_dir_all(tmp.join("xeyes/res")).unwrap();
        fs::write(tmp.join("xeyes/xeyes"), b"ELF").unwrap();
        fs::write(tmp.join("xeyes/res/icon.png"), b"PNG").unwrap();

        // Directory without nsh.json or matching binary should be ignored.
        fs::create_dir_all(tmp.join("empty_dir")).unwrap();

        let list = discover_apps_in_root(&tmp, None, Some("app"), Some("desktop"));

        let _ = fs::remove_dir_all(&tmp);

        assert_eq!(list.len(), 3);
        assert_eq!(list[0]["shortId"], "finder");
        assert_eq!(list[0]["native"], false);

        assert_eq!(list[1]["shortId"], "xterm");
        assert_eq!(list[1]["name"], "XTerm");
        assert_eq!(list[1]["native"], true);
        assert_eq!(list[1]["xapp"], true);
        assert!(list[1]["path"].as_str().unwrap().ends_with("/xterm/xterm"));
        assert_eq!(
            list[1]["iconFile"].as_str().unwrap(),
            "asset:/__apps__/xterm/res/icon.png"
        );

        assert_eq!(list[2]["shortId"], "xeyes");
        assert_eq!(list[2]["name"], "XEyes");
    }
}
