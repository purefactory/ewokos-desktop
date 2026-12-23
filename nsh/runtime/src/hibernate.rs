//! Deep background process hibernation (state snapshot + tombstone store).
//!
//! When an isolated `RuntimeMode::App` process stays in the background past
//! `BG_HIBERNATE_DELAY_US` (default 15 s, overridable via `/tmp/nsh.hibernate.ms`),
//! it captures its window geometry + app-supplied JSON state into
//! `/tmp/nsh-hibernate/h_<tombstone_id>.json` and exits cleanly so the EwokOS
//! kernel reclaims 100% of its private RAM (~6–9.5 MiB) and process slot.
//!
//! `--shell` surfaces live tombstones inside `ewok.wm.windows` as minimized
//! entries (`hibernated: true`) with synthetic IDs `>= HIBERNATE_ID_BASE`.
//! Activating or restoring a tombstone atomically moves `h_<id>.json` to
//! `.r_<id>.json` and COW-forks the app via Zygote with `--restore <path>`
//! (~36 ms cold-from-Zygote resume with exact saved UI state and bounds).
//! Closing a tombstone deletes its snapshot cleanly.

use std::fs;
use std::path::{Path, PathBuf};

use serde_json::{Value, json};

/// Ramfs directory storing active hibernation tombstones (`h_<id>.json`) and
/// transient resume payloads (`.r_<id>.json`).
pub const HIBERNATE_DIR: &str = "/tmp/nsh-hibernate";

/// Optional ramfs control file containing a single integer delay in milliseconds
/// (`0` disables hibernation; positive values override the default 15 s delay).
pub const HIBERNATE_DELAY_CFG: &str = "/tmp/nsh.hibernate.ms";

/// Default continuous background time before full process hibernation (15 s).
pub const DEFAULT_HIBERNATE_DELAY_US: u64 = 15_000_000;

/// Maximum serialized snapshot size per hibernated app (64 KiB).
pub const MAX_SNAPSHOT_BYTES: usize = 64 * 1024;

/// Synthetic window ID base for hibernated app tombstones (disjoint from real
/// `deskd` window IDs which start at `1` and grow monotonically).
pub const HIBERNATE_ID_BASE: i32 = 0x4000_0000;

/// Window geometry captured in physical pixels prior to hibernation.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct HibernateBounds {
    /// Window X origin in physical pixels.
    pub x: i32,
    /// Window Y origin in physical pixels.
    pub y: i32,
    /// Window width in physical pixels.
    pub w: i32,
    /// Window height in physical pixels.
    pub h: i32,
    /// Whether the window was maximized prior to minimizing/hibernating.
    pub was_maximized: bool,
}

/// Complete serializable snapshot of one hibernated NSH app instance.
#[derive(Debug, Clone)]
pub struct HibernateSnapshot {
    /// Synthetic tombstone window ID (`>= HIBERNATE_ID_BASE`).
    pub id: i32,
    /// Original `deskd` window ID before exit (prevents transient duplicates).
    pub orig_win_id: i32,
    /// Canonical app id (e.g. `"com.ewokos.finder"`).
    pub app_id: String,
    /// Short app alias (e.g. `"finder"`).
    pub short_id: String,
    /// Window title displayed in Recents / Dock / MenuBar.
    pub title: String,
    /// App launch target path (e.g. `"/apps/finder"`).
    pub source_path: String,
    /// Monotonic microsecond timestamp when the app hibernated.
    pub hibernated_at_us: u64,
    /// Saved physical window geometry (for Desktop restore).
    pub bounds: HibernateBounds,
    /// Optional app-supplied semantic UI state (`ewok.state.save`).
    pub state: Option<Value>,
}

/// Returns `true` if `win_id` refers to a hibernated tombstone rather than a
/// live `deskd` window.
#[inline]
pub fn is_hibernated_win_id(win_id: i32) -> bool {
    win_id >= HIBERNATE_ID_BASE
}

/// Derives a collision-free tombstone ID from a live `deskd` window ID.
#[inline]
pub fn tombstone_id_for_win(orig_win_id: i32) -> i32 {
    HIBERNATE_ID_BASE | (orig_win_id.max(1) & 0x0FFF_FFFF)
}

/// Reads the effective hibernation delay in microseconds (`None` = disabled).
///
/// Honors `/tmp/nsh.hibernate.ms` when present so tests or shell policy can
/// tune or disable deep hibernation without rebuilding.
pub fn effective_hibernate_delay_us() -> Option<u64> {
    if let Ok(text) = fs::read_to_string(HIBERNATE_DELAY_CFG)
        && let Ok(ms) = text.trim().parse::<u64>()
    {
        return if ms == 0 {
            None
        } else {
            Some(ms.saturating_mul(1000))
        };
    }
    Some(DEFAULT_HIBERNATE_DELAY_US)
}

/// Returns `true` if `path` is a valid, safe resume snapshot path inside `HIBERNATE_DIR`.
pub fn is_safe_snapshot_path(path: &str) -> bool {
    if !path.starts_with(HIBERNATE_DIR) || path.contains("..") || path.contains('\0') {
        return false;
    }
    Path::new(path).parent() == Some(Path::new(HIBERNATE_DIR))
}

fn tombstone_path_in(dir: &Path, id: i32) -> PathBuf {
    dir.join(format!("h_{id}.json"))
}

fn resume_path_in(dir: &Path, id: i32) -> PathBuf {
    dir.join(format!(".r_{id}.json"))
}

impl HibernateSnapshot {
    /// Serializes the snapshot to a compact JSON object.
    pub fn to_json(&self) -> Value {
        json!({
            "version": 1,
            "id": self.id,
            "origWinId": self.orig_win_id,
            "appId": self.app_id,
            "shortId": self.short_id,
            "title": self.title,
            "sourcePath": self.source_path,
            "hibernatedAtUs": self.hibernated_at_us,
            "bounds": {
                "x": self.bounds.x,
                "y": self.bounds.y,
                "w": self.bounds.w,
                "h": self.bounds.h,
                "wasMaximized": self.bounds.was_maximized,
            },
            "state": self.state.clone().unwrap_or(Value::Null),
        })
    }

    /// Parses a snapshot from JSON, validating required fields.
    pub fn from_json(v: &Value) -> Option<Self> {
        if v.get("version").and_then(Value::as_u64) != Some(1) {
            return None;
        }
        let id = v.get("id").and_then(Value::as_i64)? as i32;
        if !is_hibernated_win_id(id) {
            return None;
        }
        let orig_win_id = v.get("origWinId").and_then(Value::as_i64).unwrap_or(0) as i32;
        let app_id = v.get("appId").and_then(Value::as_str)?.to_string();
        let short_id = v
            .get("shortId")
            .and_then(Value::as_str)
            .unwrap_or(&app_id)
            .to_string();
        let title = v
            .get("title")
            .and_then(Value::as_str)
            .unwrap_or(&short_id)
            .to_string();
        let source_path = v.get("sourcePath").and_then(Value::as_str)?.to_string();
        if source_path.is_empty()
            || !source_path.starts_with('/')
            || source_path.contains("..")
            || source_path.contains(char::is_whitespace)
        {
            return None;
        }
        let hibernated_at_us = v.get("hibernatedAtUs").and_then(Value::as_u64).unwrap_or(0);
        let b = v.get("bounds");
        let bounds = HibernateBounds {
            x: b.and_then(|o| o.get("x")).and_then(Value::as_i64).unwrap_or(0) as i32,
            y: b.and_then(|o| o.get("y")).and_then(Value::as_i64).unwrap_or(0) as i32,
            w: b.and_then(|o| o.get("w")).and_then(Value::as_i64).unwrap_or(0) as i32,
            h: b.and_then(|o| o.get("h")).and_then(Value::as_i64).unwrap_or(0) as i32,
            was_maximized: b
                .and_then(|o| o.get("wasMaximized"))
                .and_then(Value::as_bool)
                .unwrap_or(false),
        };
        let state = match v.get("state") {
            Some(Value::Null) | None => None,
            Some(other) => Some(other.clone()),
        };
        Some(Self {
            id,
            orig_win_id,
            app_id,
            short_id,
            title,
            source_path,
            hibernated_at_us,
            bounds,
            state,
        })
    }
}

/// Writes a hibernation snapshot to `HIBERNATE_DIR/h_<id>.json`.
///
/// If the app-supplied `state` pushes the serialized JSON over
/// `MAX_SNAPSHOT_BYTES`, the state payload is dropped gracefully so window
/// metadata and geometry still hibernate safely.
pub fn write_snapshot(snap: &HibernateSnapshot) -> Result<usize, String> {
    write_snapshot_in(Path::new(HIBERNATE_DIR), snap)
}

pub(crate) fn write_snapshot_in(dir: &Path, snap: &HibernateSnapshot) -> Result<usize, String> {
    if !dir.is_dir() {
        let _ = fs::create_dir_all(dir);
    }
    let mut payload = serde_json::to_string(&snap.to_json())
        .map_err(|e| format!("serialize hibernate snapshot: {e}"))?;
    if payload.len() > MAX_SNAPSHOT_BYTES {
        let mut stripped = snap.clone();
        stripped.state = None;
        payload = serde_json::to_string(&stripped.to_json())
            .map_err(|e| format!("serialize stripped snapshot: {e}"))?;
    }
    payload.push('\n');
    let path = tombstone_path_in(dir, snap.id);
    fs::write(&path, payload.as_bytes()).map_err(|e| format!("write {}: {e}", path.display()))?;
    Ok(payload.len())
}

/// Lists all active hibernated tombstones sorted oldest-to-newest by `hibernated_at_us`.
pub fn list_snapshots() -> Vec<HibernateSnapshot> {
    list_snapshots_in(Path::new(HIBERNATE_DIR))
}

pub(crate) fn list_snapshots_in(dir: &Path) -> Vec<HibernateSnapshot> {
    let Ok(rd) = fs::read_dir(dir) else {
        return Vec::new();
    };
    let mut out = Vec::new();
    for entry in rd.flatten() {
        let name = entry.file_name();
        let Some(name_str) = name.to_str() else {
            continue;
        };
        if !name_str.starts_with("h_") || !name_str.ends_with(".json") {
            continue;
        }
        let Ok(text) = fs::read_to_string(entry.path()) else {
            continue;
        };
        let Ok(v) = serde_json::from_str::<Value>(&text) else {
            continue;
        };
        if let Some(snap) = HibernateSnapshot::from_json(&v) {
            out.push(snap);
        }
    }
    out.sort_by_key(|s| (s.hibernated_at_us, s.id));
    out
}

/// Atomically claims a tombstone for resume: copies its payload to a dotfile
/// (`.r_<id>.json`, invisible to `list_snapshots()`) and deletes `h_<id>.json`
/// so duplicate `restore` + `activate` calls never double-spawn the app.
///
/// Returns `Some((source_path, resume_path))` when the tombstone existed.
pub fn prepare_resume(id: i32) -> Option<(String, String)> {
    prepare_resume_in(Path::new(HIBERNATE_DIR), id)
}

pub(crate) fn prepare_resume_in(dir: &Path, id: i32) -> Option<(String, String)> {
    if !is_hibernated_win_id(id) {
        return None;
    }
    let src = tombstone_path_in(dir, id);
    let text = fs::read_to_string(&src).ok()?;
    let v = serde_json::from_str::<Value>(&text).ok()?;
    let snap = HibernateSnapshot::from_json(&v)?;
    let dst = resume_path_in(dir, id);
    fs::write(&dst, text.as_bytes()).ok()?;
    let _ = fs::remove_file(&src);
    Some((snap.source_path, dst.to_string_lossy().into_owned()))
}

/// Loads and deletes a transient `.r_<id>.json` resume file inside the
/// newly-forked app process.
pub fn consume_resume_file(path: &str) -> Option<HibernateSnapshot> {
    if !is_safe_snapshot_path(path) {
        return None;
    }
    consume_resume_file_unchecked(Path::new(path))
}

pub(crate) fn consume_resume_file_unchecked(path: &Path) -> Option<HibernateSnapshot> {
    let text = fs::read_to_string(path).ok()?;
    let _ = fs::remove_file(path);
    let v = serde_json::from_str::<Value>(&text).ok()?;
    HibernateSnapshot::from_json(&v)
}

/// Permanently discards a hibernated tombstone (e.g. swiped away in Recents or
/// closed via `wm.close`). Returns `true` if a tombstone file was removed.
pub fn discard_snapshot(id: i32) -> bool {
    discard_snapshot_in(Path::new(HIBERNATE_DIR), id)
}

pub(crate) fn discard_snapshot_in(dir: &Path, id: i32) -> bool {
    if !is_hibernated_win_id(id) {
        return false;
    }
    fs::remove_file(tombstone_path_in(dir, id)).is_ok()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn temp_dir(tag: &str) -> PathBuf {
        let p = std::env::temp_dir().join(format!(
            "nsh-hibernate-test-{}-{}",
            tag,
            std::process::id()
        ));
        let _ = fs::remove_dir_all(&p);
        fs::create_dir_all(&p).unwrap();
        p
    }

    #[test]
    fn snapshot_roundtrip_resume_and_idempotency() {
        let dir = temp_dir("roundtrip");
        let tid = tombstone_id_for_win(42);
        assert!(is_hibernated_win_id(tid));

        let snap = HibernateSnapshot {
            id: tid,
            orig_win_id: 42,
            app_id: "com.ewokos.finder".into(),
            short_id: "finder".into(),
            title: "Finder".into(),
            source_path: "/apps/finder".into(),
            hibernated_at_us: 99_000,
            bounds: HibernateBounds {
                x: 120,
                y: 80,
                w: 1600,
                h: 1100,
                was_maximized: false,
            },
            state: Some(json!({ "cwd": "/usr/media", "selected": "demo.mp4" })),
        };
        write_snapshot_in(&dir, &snap).unwrap();

        let listed = list_snapshots_in(&dir);
        assert_eq!(listed.len(), 1);
        assert_eq!(listed[0].id, tid);
        assert_eq!(listed[0].bounds.w, 1600);
        assert_eq!(
            listed[0].state.as_ref().unwrap()["cwd"],
            Value::String("/usr/media".into())
        );

        // First prepare_resume succeeds and hides the tombstone from list_snapshots.
        let (src, resume_path) = prepare_resume_in(&dir, tid).expect("resume prepared");
        assert_eq!(src, "/apps/finder");
        assert!(list_snapshots_in(&dir).is_empty());

        // Second prepare_resume (e.g. restore + activate pair) is an idempotent no-op.
        assert!(prepare_resume_in(&dir, tid).is_none());

        // Child consumes and removes the resume file.
        let restored = consume_resume_file_unchecked(Path::new(&resume_path)).expect("consumed");
        assert_eq!(restored.app_id, "com.ewokos.finder");
        assert_eq!(restored.bounds.x, 120);
        assert_eq!(
            restored.state.as_ref().unwrap()["selected"],
            Value::String("demo.mp4".into())
        );
        assert!(!Path::new(&resume_path).exists());
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn discard_removes_tombstone_cleanly() {
        let dir = temp_dir("discard");
        let tid = tombstone_id_for_win(7);
        let snap = HibernateSnapshot {
            id: tid,
            orig_win_id: 7,
            app_id: "com.ewokos.settings".into(),
            short_id: "settings".into(),
            title: "System Settings".into(),
            source_path: "/apps/settings".into(),
            hibernated_at_us: 1000,
            bounds: HibernateBounds {
                x: 0,
                y: 0,
                w: 1800,
                h: 1200,
                was_maximized: true,
            },
            state: Some(json!({ "section": "wallpaper" })),
        };
        write_snapshot_in(&dir, &snap).unwrap();
        assert!(discard_snapshot_in(&dir, tid));
        assert!(!discard_snapshot_in(&dir, tid));
        assert!(list_snapshots_in(&dir).is_empty());
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn oversized_state_falls_back_to_geometry_only_snapshot() {
        let dir = temp_dir("oversize");
        let tid = tombstone_id_for_win(9);
        let huge = "x".repeat(MAX_SNAPSHOT_BYTES + 4096);
        let snap = HibernateSnapshot {
            id: tid,
            orig_win_id: 9,
            app_id: "com.ewokos.hello".into(),
            short_id: "hello".into(),
            title: "Hello".into(),
            source_path: "/apps/hello".into(),
            hibernated_at_us: 2000,
            bounds: HibernateBounds {
                x: 10,
                y: 20,
                w: 800,
                h: 600,
                was_maximized: false,
            },
            state: Some(json!({ "blob": huge })),
        };
        let written = write_snapshot_in(&dir, &snap).unwrap();
        assert!(written < 1024);
        let listed = list_snapshots_in(&dir);
        assert_eq!(listed.len(), 1);
        assert!(listed[0].state.is_none());
        let _ = fs::remove_dir_all(&dir);
    }
}
