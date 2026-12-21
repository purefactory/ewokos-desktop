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
use serde_json::Value;

use crate::desk_ffi::klog_line;

/// Resolved NSH app ready to launch inside `MultiAppRuntime`.
pub struct LoadedApp {
    /// Logical app id (from `nsh.json` `"id"`, CLI override, or directory name).
    pub app_id: String,
    /// Human-readable default window title.
    pub title: String,
    /// App root directory (used for `assets/` resolution).
    pub root_dir: PathBuf,
    /// Ready-to-run `Bundle` (entry module + sibling chunks + policy).
    pub bundle: Bundle,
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

    let mut bundle = load_bundle(&root_dir, explicit_file.as_deref())?;
    apply_manifest(&mut bundle, &app_id, manifest.as_ref())?;

    Ok(LoadedApp {
        app_id,
        title,
        root_dir,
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

    bundle.policy = policy;
    Ok(())
}

fn load_bundle(root: &Path, explicit_file: Option<&Path>) -> Result<Bundle, String> {
    if let Some(file) = explicit_file {
        return load_single_entry(root, file);
    }

    // Prefer native `.tsx` / `.ts` compilation when `tsx` feature is enabled
    // and source files exist; fall back seamlessly to prebuilt `bundle.nshc` / `bundle.js`.
    let tsx_entry = find_tsx_entry(root);
    let prebuilt_nshc = root.join("bundle.nshc");
    let prebuilt_js = root.join("bundle.js");

    // If a prebuilt bundle exists AND is at least as new as the source tree,
    // use it directly for instant startup.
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

    if prebuilt_js.is_file() {
        let code = fs::read_to_string(&prebuilt_js).map_err(|e| format!("read bundle.js: {e}"))?;
        return Ok(Bundle::source(code));
    }
    if prebuilt_nshc.is_file() {
        let bytes = fs::read(&prebuilt_nshc).map_err(|e| format!("read bundle.nshc: {e}"))?;
        return Ok(unsafe { Bundle::bytecode(bytes) });
    }

    Err(format!("no App.tsx, bundle.js, or bundle.nshc found in {}", root.display()))
}

fn load_single_entry(root: &Path, file: &Path) -> Result<Bundle, String> {
    match file.extension().and_then(|e| e.to_str()) {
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
    let ui_sets: Vec<SetDescription> = vec![nsh_base::registry().into()];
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
