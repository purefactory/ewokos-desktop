//! Unified Theme Registry & Single-Source-of-Truth Resolver for EwokOS Desktop.
//!
//! Supports:
//! - Two-tier storage: read-only built-ins in `<base>/themes/` and user-installed
//!   custom themes in `<base>/user-themes/` (built-in IDs can never be shadowed).
//! - Both v1 flat token JSON files (`deploy/themes/*.json`) and v2 declarative
//!   themes (`schemaVersion: 2`, `unit: "pt"`, `seed` auto-palette derivation,
//!   `chrome` and `shell` layout blocks).
//! - Strict ID validation (`[a-z0-9][a-z0-9._-]{0,62}`, no `..` / `/` / `\`),
//!   cycle-safe `extends` resolution, numeric bounds, mandatory close button,
//!   and WCAG contrast diagnostics.
//! - Installing a v2 theme compiles `seed` / `chrome` / `shell` into canonical
//!   flat `tokens` (with `"unit": "pt"`) so C `libdui` + `deskd` and Rust/NSH
//!   read the exact same on-disk JSON file with 100% parity.

use std::collections::{BTreeMap, HashSet};
use std::fs;
use std::path::{Path, PathBuf};

use serde_json::{Map, Value, json};

/// Maximum theme ID length (excluding NUL), matching `DESK_MAX_THEME_NAME - 1`.
pub const MAX_THEME_ID_LEN: usize = 63;
/// Maximum inheritance depth, matching `THEME_MAX_CHAIN` in `libdui`.
pub const MAX_EXTENDS_DEPTH: usize = 8;
/// Maximum custom theme JSON size (256 KiB).
pub const MAX_THEME_JSON_BYTES: usize = 256 * 1024;

/// Glass tint presets matching `GLASS_TINTS` in `apps/shared/theme.ts` & `libdui`.
fn resolve_glass_tint(id: &str) -> (&'static str, &'static str) {
    match id {
        "glacier" => ("0x4C122A44", "#0E223A20"),
        "aurora" => ("0x4C102E2B", "#0B242120"),
        "nebula" => ("0x5423123A", "#1E103224"),
        "clear" => ("0x180F172A", "#0B101B12"),
        _ => ("0x580B101B", "#0B101B24"),
    }
}

/// Resolves the active theme config root (`DUI_THEME_DIR` override or `/etc/desk`).
pub fn theme_base_dir() -> PathBuf {
    if let Ok(env) = std::env::var("DUI_THEME_DIR")
        && !env.trim().is_empty()
    {
        return PathBuf::from(env);
    }
    PathBuf::from("/etc/desk")
}

/// Validates a theme identifier (`[a-z0-9][a-z0-9._-]{0,62}`, never contains `..`).
pub fn is_valid_theme_id(id: &str) -> bool {
    if id.is_empty() || id.len() > MAX_THEME_ID_LEN {
        return false;
    }
    let bytes = id.as_bytes();
    for (i, &b) in bytes.iter().enumerate() {
        let ok = b.is_ascii_lowercase()
            || b.is_ascii_digit()
            || (i > 0 && matches!(b, b'-' | b'_' | b'.'));
        if !ok {
            return false;
        }
        if b == b'.' && i + 1 < bytes.len() && bytes[i + 1] == b'.' {
            return false;
        }
    }
    true
}

/// Returns `(path, is_builtin)` for a given theme ID. Built-in themes are always
/// checked first so user-installed themes can never shadow system fallbacks.
pub fn locate_theme_in(base: &Path, id: &str) -> Option<(PathBuf, bool)> {
    if !is_valid_theme_id(id) {
        return None;
    }
    let builtins = [
        base.join("themes").join(format!("{id}.json")),
        base.join("themes").join(id).join("theme.json"),
    ];
    for p in builtins {
        if p.is_file() {
            return Some((p, true));
        }
    }
    let users = [
        base.join("user-themes").join(format!("{id}.json")),
        base.join("user-themes").join(id).join("theme.json"),
    ];
    for p in users {
        if p.is_file() {
            return Some((p, false));
        }
    }
    None
}

fn is_builtin_id(base: &Path, id: &str) -> bool {
    locate_theme_in(base, id).is_some_and(|(_, builtin)| builtin)
}

/// Parses `#RGB`, `#RRGGBB`, or `#RRGGBBAA` (CSS alpha-last) into `(r, g, b, a)`.
pub fn parse_css_hex(s: &str) -> Option<(u8, u8, u8, u8)> {
    let hex = s.trim().strip_prefix('#')?;
    match hex.len() {
        3 => {
            let r = u8::from_str_radix(&hex[0..1], 16).ok()?;
            let g = u8::from_str_radix(&hex[1..2], 16).ok()?;
            let b = u8::from_str_radix(&hex[2..3], 16).ok()?;
            Some((r * 17, g * 17, b * 17, 255))
        }
        6 => {
            let r = u8::from_str_radix(&hex[0..2], 16).ok()?;
            let g = u8::from_str_radix(&hex[2..4], 16).ok()?;
            let b = u8::from_str_radix(&hex[4..6], 16).ok()?;
            Some((r, g, b, 255))
        }
        8 => {
            let r = u8::from_str_radix(&hex[0..2], 16).ok()?;
            let g = u8::from_str_radix(&hex[2..4], 16).ok()?;
            let b = u8::from_str_radix(&hex[4..6], 16).ok()?;
            let a = u8::from_str_radix(&hex[6..8], 16).ok()?;
            Some((r, g, b, a))
        }
        _ => None,
    }
}

fn format_hex_rgb(r: u8, g: u8, b: u8) -> String {
    format!("#{r:02X}{g:02X}{b:02X}")
}

fn format_hex_rgba(r: u8, g: u8, b: u8, a: u8) -> String {
    format!("#{r:02X}{g:02X}{b:02X}{a:02X}")
}

fn css_hex_to_argb_str(s: &str) -> String {
    if let Some((r, g, b, a)) = parse_css_hex(s) {
        format!("0x{a:02X}{r:02X}{g:02X}{b:02X}")
    } else {
        "0x00000000".to_string()
    }
}

fn hex_with_alpha(s: &str, alpha: u8) -> String {
    if let Some((r, g, b, _)) = parse_css_hex(s) {
        format_hex_rgba(r, g, b, alpha)
    } else {
        s.to_string()
    }
}

fn mix_rgb(a: (u8, u8, u8), b: (u8, u8, u8), t: f32) -> (u8, u8, u8) {
    let t = t.clamp(0.0, 1.0);
    let ch = |x: u8, y: u8| -> u8 { ((x as f32) * (1.0 - t) + (y as f32) * t).round() as u8 };
    (ch(a.0, b.0), ch(a.1, b.1), ch(a.2, b.2))
}

fn rel_luminance(r: u8, g: u8, b: u8) -> f32 {
    let lin = |c: u8| -> f32 {
        let s = c as f32 / 255.0;
        if s <= 0.03928 {
            s / 12.92
        } else {
            ((s + 0.055) / 1.055).powf(2.4)
        }
    };
    0.2126 * lin(r) + 0.7152 * lin(g) + 0.0722 * lin(b)
}

/// Computes WCAG 2.1 contrast ratio between two opaque RGB colors (1.0..=21.0).
pub fn contrast_ratio(c1: (u8, u8, u8), c2: (u8, u8, u8)) -> f32 {
    let l1 = rel_luminance(c1.0, c1.1, c1.2);
    let l2 = rel_luminance(c2.0, c2.1, c2.2);
    let (hi, lo) = if l1 >= l2 { (l1, l2) } else { (l2, l1) };
    (hi + 0.05) / (lo + 0.05)
}

/// Parses an integer pixel/point value with optional `"px"` or `"pt"` suffix.
pub fn parse_px_value(v: &Value) -> Option<i32> {
    if let Some(n) = v.as_i64() {
        return Some(n.clamp(-100_000, 100_000) as i32);
    }
    if let Some(n) = v.as_f64() {
        return Some(n.round().clamp(-100_000.0, 100_000.0) as i32);
    }
    let s = v.as_str()?.trim();
    let s = s
        .strip_suffix("px")
        .or_else(|| s.strip_suffix("pt"))
        .unwrap_or(s)
        .trim();
    s.parse::<i32>().ok()
}

/// Geometry tokens that v1 JSON files authored at 2x Retina pixel baseline.
/// v2 JSON files with `"unit": "pt"` author them directly in logical points.
fn is_v1_2x_token(tok: &str) -> bool {
    matches!(
        tok,
        "--win-radius"
            | "--title-h"
            | "--win-shadow-blur"
            | "--win-shadow-dy"
            | "--traffic-d"
            | "--traffic-pitch"
            | "--traffic-pad"
            | "--traffic-hit"
            | "--win-btn-w"
            | "--win-btn-h"
            | "--text-caption-px"
            | "--text-small-px"
            | "--text-body-px"
            | "--text-title-px"
    )
}

/// Synthesizes a full, readable semantic token table from a minimal v2 `seed` object:
/// `{ "accent": "#...", "surface": "#...", "text"?: "#...", "chrome"?: "#...", "colorScheme"?: "dark"|"light" }`.
fn derive_tokens_from_seed(seed: &Map<String, Value>, out: &mut BTreeMap<String, String>) {
    let surface = seed
        .get("surface")
        .and_then(Value::as_str)
        .and_then(parse_css_hex)
        .unwrap_or((22, 22, 25, 255));
    let surface_rgb = (surface.0, surface.1, surface.2);
    let is_light = match seed.get("colorScheme").and_then(Value::as_str) {
        Some("light") => true,
        Some("dark") => false,
        _ => rel_luminance(surface.0, surface.1, surface.2) > 0.35,
    };
    let accent = seed
        .get("accent")
        .and_then(Value::as_str)
        .and_then(parse_css_hex)
        .unwrap_or(if is_light {
            (0, 122, 255, 255)
        } else {
            (10, 132, 255, 255)
        });
    let accent_rgb = (accent.0, accent.1, accent.2);
    let text = seed
        .get("text")
        .and_then(Value::as_str)
        .and_then(parse_css_hex)
        .unwrap_or(if is_light {
            (29, 29, 31, 255)
        } else {
            (245, 245, 247, 255)
        });
    let text_rgb = (text.0, text.1, text.2);
    let chrome = seed
        .get("chrome")
        .and_then(Value::as_str)
        .and_then(parse_css_hex)
        .map(|(r, g, b, _)| (r, g, b))
        .unwrap_or_else(|| {
            if is_light {
                mix_rgb(surface_rgb, (220, 224, 232), 0.35)
            } else {
                mix_rgb(surface_rgb, (255, 255, 255), 0.06)
            }
        });

    let lift_target = if is_light { (255, 255, 255) } else { (255, 255, 255) };
    let sink_target = if is_light { (215, 220, 230) } else { (0, 0, 0) };

    let bg_card = if is_light {
        (255, 255, 255)
    } else {
        mix_rgb(surface_rgb, lift_target, 0.055)
    };
    let bg_sidebar = if is_light {
        mix_rgb(surface_rgb, sink_target, 0.16)
    } else {
        mix_rgb(surface_rgb, lift_target, 0.03)
    };
    let bg_inspector = if is_light {
        mix_rgb(surface_rgb, sink_target, 0.10)
    } else {
        mix_rgb(surface_rgb, lift_target, 0.022)
    };
    let bg_surface = if is_light {
        mix_rgb(surface_rgb, sink_target, 0.22)
    } else {
        mix_rgb(surface_rgb, lift_target, 0.095)
    };
    let bg_control = if is_light {
        mix_rgb(surface_rgb, sink_target, 0.30)
    } else {
        mix_rgb(surface_rgb, lift_target, 0.13)
    };
    let bg_control_hover = if is_light {
        mix_rgb(surface_rgb, sink_target, 0.42)
    } else {
        mix_rgb(surface_rgb, lift_target, 0.19)
    };
    let bg_control_active = if is_light {
        mix_rgb(surface_rgb, sink_target, 0.54)
    } else {
        mix_rgb(surface_rgb, lift_target, 0.25)
    };
    let bg_field = if is_light {
        (255, 255, 255)
    } else {
        mix_rgb(surface_rgb, sink_target, 0.18)
    };
    let bg_stage = mix_rgb(surface_rgb, (0, 0, 0), 0.45);
    let border_hairline = if is_light {
        mix_rgb(surface_rgb, (0, 0, 0), 0.14)
    } else {
        mix_rgb(surface_rgb, (255, 255, 255), 0.12)
    };
    let border_control = if is_light {
        mix_rgb(surface_rgb, (0, 0, 0), 0.20)
    } else {
        mix_rgb(surface_rgb, (255, 255, 255), 0.18)
    };

    let text_secondary = mix_rgb(text_rgb, surface_rgb, 0.32);
    let text_muted = mix_rgb(text_rgb, surface_rgb, 0.52);
    let text_disabled = mix_rgb(text_rgb, surface_rgb, 0.68);
    let text_on_accent = if contrast_ratio(accent_rgb, (255, 255, 255))
        >= contrast_ratio(accent_rgb, (0, 0, 0))
    {
        "#FFFFFF"
    } else {
        "#000000"
    };

    let title_top = if is_light {
        mix_rgb(chrome, (255, 255, 255), 0.35)
    } else {
        mix_rgb(chrome, (255, 255, 255), 0.04)
    };
    let title_inact = mix_rgb(chrome, surface_rgb, 0.45);

    out.insert(
        "--color-scheme".into(),
        if is_light { "light" } else { "dark" }.into(),
    );
    out.insert(
        "--color-accent".into(),
        format_hex_rgb(accent.0, accent.1, accent.2),
    );
    out.insert("--color-text".into(), format_hex_rgb(text.0, text.1, text.2));
    out.insert(
        "--color-text-secondary".into(),
        format_hex_rgb(text_secondary.0, text_secondary.1, text_secondary.2),
    );
    out.insert(
        "--color-text-muted".into(),
        format_hex_rgb(text_muted.0, text_muted.1, text_muted.2),
    );
    out.insert(
        "--bg-window".into(),
        format_hex_rgb(surface.0, surface.1, surface.2),
    );
    out.insert(
        "--bg-titlebar".into(),
        format_hex_rgb(chrome.0, chrome.1, chrome.2),
    );
    out.insert(
        "--bg-sidebar".into(),
        format_hex_rgb(bg_sidebar.0, bg_sidebar.1, bg_sidebar.2),
    );
    out.insert(
        "--bg-inspector".into(),
        format_hex_rgb(bg_inspector.0, bg_inspector.1, bg_inspector.2),
    );
    out.insert(
        "--bg-card".into(),
        format_hex_rgb(bg_card.0, bg_card.1, bg_card.2),
    );
    out.insert(
        "--bg-surface".into(),
        format_hex_rgb(bg_surface.0, bg_surface.1, bg_surface.2),
    );
    out.insert(
        "--bg-control".into(),
        format_hex_rgb(bg_control.0, bg_control.1, bg_control.2),
    );
    out.insert(
        "--bg-control-hover".into(),
        format_hex_rgb(bg_control_hover.0, bg_control_hover.1, bg_control_hover.2),
    );
    out.insert(
        "--bg-control-active".into(),
        format_hex_rgb(
            bg_control_active.0,
            bg_control_active.1,
            bg_control_active.2,
        ),
    );
    out.insert(
        "--bg-field".into(),
        format_hex_rgb(bg_field.0, bg_field.1, bg_field.2),
    );
    out.insert(
        "--bg-zebra".into(),
        if is_light { "#00000006" } else { "#FFFFFF08" }.into(),
    );
    out.insert(
        "--bg-hover".into(),
        if is_light { "#0000000A" } else { "#FFFFFF12" }.into(),
    );
    out.insert(
        "--bg-stage".into(),
        format_hex_rgb(bg_stage.0, bg_stage.1, bg_stage.2),
    );
    out.insert(
        "--border-hairline".into(),
        format_hex_rgb(border_hairline.0, border_hairline.1, border_hairline.2),
    );
    out.insert(
        "--border-control".into(),
        format_hex_rgb(border_control.0, border_control.1, border_control.2),
    );
    out.insert(
        "--win-border-outer".into(),
        if is_light { "#0000002E" } else { "#000000A8" }.into(),
    );
    out.insert(
        "--win-border-inner".into(),
        if is_light { "#FFFFFF99" } else { "#FFFFFF24" }.into(),
    );
    out.insert(
        "--text-primary".into(),
        format_hex_rgb(text.0, text.1, text.2),
    );
    out.insert(
        "--text-secondary".into(),
        format_hex_rgb(text_secondary.0, text_secondary.1, text_secondary.2),
    );
    out.insert(
        "--text-muted".into(),
        format_hex_rgb(text_muted.0, text_muted.1, text_muted.2),
    );
    out.insert(
        "--text-disabled".into(),
        format_hex_rgb(text_disabled.0, text_disabled.1, text_disabled.2),
    );
    out.insert("--text-on-accent".into(), text_on_accent.into());
    out.insert(
        "--color-success".into(),
        if is_light { "#248A3D" } else { "#30D158" }.into(),
    );
    out.insert(
        "--color-warning".into(),
        if is_light { "#C96A00" } else { "#FF9F0A" }.into(),
    );
    out.insert(
        "--color-danger".into(),
        if is_light { "#D70015" } else { "#FF453A" }.into(),
    );
    out.insert(
        "--color-icon".into(),
        format_hex_rgb(text_secondary.0, text_secondary.1, text_secondary.2),
    );
    out.insert(
        "--titlebar-active-top".into(),
        format_hex_rgba(title_top.0, title_top.1, title_top.2, 0xF5),
    );
    out.insert(
        "--titlebar-active-bottom".into(),
        format_hex_rgba(chrome.0, chrome.1, chrome.2, 0xF5),
    );
    out.insert(
        "--titlebar-inactive-top".into(),
        format_hex_rgba(title_inact.0, title_inact.1, title_inact.2, 0xEB),
    );
    out.insert(
        "--titlebar-inactive-bottom".into(),
        format_hex_rgba(title_inact.0, title_inact.1, title_inact.2, 0xEB),
    );
    out.insert(
        "--titlebar-highlight".into(),
        if is_light { "#FFFFFFCC" } else { "#FFFFFF20" }.into(),
    );
    out.insert(
        "--titlebar-hairline".into(),
        if is_light { "#0000001C" } else { "#00000073" }.into(),
    );
    out.insert(
        "--color-title-active".into(),
        format_hex_rgb(text.0, text.1, text.2),
    );
    out.insert(
        "--color-title-inactive".into(),
        format_hex_rgb(text_muted.0, text_muted.1, text_muted.2),
    );
    out.insert("--win-btn-fg".into(), format_hex_rgb(text.0, text.1, text.2));
    out.insert(
        "--win-btn-fg-inactive".into(),
        format_hex_rgb(text_muted.0, text_muted.1, text_muted.2),
    );
    out.insert(
        "--win-btn-hover-bg".into(),
        if is_light { "#00000012" } else { "#FFFFFF16" }.into(),
    );
    out.insert(
        "--win-btn-pressed-bg".into(),
        if is_light { "#00000022" } else { "#FFFFFF26" }.into(),
    );
    out.insert(
        "--shell-dock-bg-top".into(),
        format_hex_rgba(chrome.0, chrome.1, chrome.2, 0xE6),
    );
    out.insert(
        "--shell-dock-bg-bottom".into(),
        format_hex_rgba(surface.0, surface.1, surface.2, 0xE6),
    );
    out.insert(
        "--shell-dock-border".into(),
        if is_light { "#00000022" } else { "#FFFFFF26" }.into(),
    );
    out.insert(
        "--shell-dock-dot".into(),
        format_hex_rgba(text.0, text.1, text.2, 0xA6),
    );
    out.insert(
        "--shell-dock-dot-active".into(),
        format_hex_rgb(accent.0, accent.1, accent.2),
    );
    out.insert(
        "--shell-dock-ring".into(),
        format_hex_rgb(accent.0, accent.1, accent.2),
    );
}

/// Expands optional structured v2 `chrome`, `shell`, and `effects` blocks into
/// canonical flat tokens (in logical `pt` units).
fn expand_structured_v2_blocks(doc: &Map<String, Value>, out: &mut BTreeMap<String, String>) {
    if let Some(chrome) = doc.get("chrome").and_then(Value::as_object) {
        if let Some(h) = chrome.get("titlebarHeight").and_then(parse_px_value) {
            out.insert("--title-h".into(), format!("{h}px"));
        }
        if let Some(r) = chrome.get("windowRadius").and_then(parse_px_value) {
            out.insert("--win-radius".into(), format!("{r}px"));
        }
        if let Some(bw) = chrome.get("borderWidth").and_then(parse_px_value) {
            out.insert("--win-border".into(), format!("{bw}px"));
        }
        if let Some(align) = chrome.get("titleAlign").and_then(Value::as_str) {
            out.insert("--win-title-align".into(), align.to_string());
        }
        if let Some(preset) = chrome.get("preset").and_then(Value::as_str) {
            match preset {
                "caption-right" | "windows" => {
                    out.insert("--win-btn-side".into(), "right".into());
                    out.insert("--win-btn-order".into(), "minimize,maximize,close".into());
                    out.insert("--win-btn-style".into(), "caption".into());
                    out.insert("--win-title-align".into(), "left".into());
                    out.insert("--win-btn-w".into(), "46px".into());
                    out.insert("--win-btn-h".into(), "32px".into());
                }
                "pill-right" => {
                    out.insert("--win-btn-side".into(), "right".into());
                    out.insert("--win-btn-order".into(), "minimize,maximize,close".into());
                    out.insert("--win-btn-style".into(), "pill".into());
                    out.insert("--win-btn-w".into(), "26px".into());
                    out.insert("--win-btn-h".into(), "20px".into());
                }
                "traffic-left" | "macos" => {
                    out.insert("--win-btn-side".into(), "left".into());
                    out.insert("--win-btn-order".into(), "close,minimize,maximize".into());
                    out.insert("--win-btn-style".into(), "traffic-light".into());
                    out.insert("--win-title-align".into(), "center".into());
                }
                _ => {}
            }
        }
        if let Some(side) = chrome
            .get("buttonSide")
            .or_else(|| chrome.get("btnSide"))
            .and_then(Value::as_str)
        {
            out.insert("--win-btn-side".into(), side.to_string());
        }
        if let Some(style) = chrome
            .get("buttonStyle")
            .or_else(|| chrome.get("btnStyle"))
            .and_then(Value::as_str)
        {
            out.insert("--win-btn-style".into(), style.to_string());
            if style == "caption" {
                out.entry("--win-btn-w".into()).or_insert_with(|| "46px".into());
                out.entry("--win-btn-h".into()).or_insert_with(|| "32px".into());
            } else if style == "pill" {
                out.entry("--win-btn-w".into()).or_insert_with(|| "26px".into());
                out.entry("--win-btn-h".into()).or_insert_with(|| "20px".into());
            }
        }
        if let Some(ord) = chrome.get("buttonOrder").or_else(|| chrome.get("btnOrder")) {
            if let Some(arr) = ord.as_array() {
                let parts: Vec<&str> = arr.iter().filter_map(Value::as_str).collect();
                if !parts.is_empty() {
                    out.insert("--win-btn-order".into(), parts.join(","));
                }
            } else if let Some(s) = ord.as_str() {
                out.insert("--win-btn-order".into(), s.to_string());
            }
        }
        if let Some(mono) = chrome.get("trafficMono").and_then(Value::as_bool) {
            out.insert("--traffic-mono".into(), if mono { "true" } else { "false" }.into());
        }
        if let Some(btns) = chrome.get("buttons").and_then(Value::as_object) {
            if let Some(side) = btns.get("side").and_then(Value::as_str) {
                out.insert("--win-btn-side".into(), side.to_string());
            }
            if let Some(style) = btns.get("style").and_then(Value::as_str) {
                out.insert("--win-btn-style".into(), style.to_string());
            }
            if let Some(arr) = btns.get("order").and_then(Value::as_array) {
                let parts: Vec<&str> = arr.iter().filter_map(Value::as_str).collect();
                if !parts.is_empty() {
                    out.insert("--win-btn-order".into(), parts.join(","));
                }
            } else if let Some(s) = btns.get("order").and_then(Value::as_str) {
                out.insert("--win-btn-order".into(), s.to_string());
            }
            if let Some(w) = btns.get("width").and_then(parse_px_value) {
                out.insert("--win-btn-w".into(), format!("{w}px"));
            }
            if let Some(h) = btns.get("height").and_then(parse_px_value) {
                out.insert("--win-btn-h".into(), format!("{h}px"));
            }
            if let Some(c) = btns.get("closeHoverBg").and_then(Value::as_str) {
                out.insert("--win-btn-close-hover-bg".into(), c.to_string());
            }
            if let Some(c) = btns.get("closeHoverFg").and_then(Value::as_str) {
                out.insert("--win-btn-close-hover-fg".into(), c.to_string());
            }
            if let Some(c) = btns.get("hoverBg").and_then(Value::as_str) {
                out.insert("--win-btn-hover-bg".into(), c.to_string());
            }
        }
    }
    if let Some(ui) = doc.get("uiStyle").and_then(Value::as_str) {
        out.insert("--ui-style".into(), ui.to_string());
    }
    if let Some(shell) = doc.get("shell").and_then(Value::as_object) {
        if let Some(ui) = shell.get("uiStyle").and_then(Value::as_str) {
            out.insert("--ui-style".into(), ui.to_string());
        }
        if let Some(st) = shell.get("dockStyle").and_then(Value::as_str) {
            out.insert("--shell-dock-style".into(), st.to_string());
        }
        if let Some(al) = shell.get("dockAlign").and_then(Value::as_str) {
            out.insert("--shell-dock-align".into(), al.to_string());
        }
        if let Some(ind) = shell.get("dockIndicator").and_then(Value::as_str) {
            out.insert("--shell-dock-indicator".into(), ind.to_string());
        }
        if let Some(r) = shell.get("dockRadius").and_then(parse_px_value) {
            out.insert("--shell-dock-radius".into(), format!("{r}px"));
        }
        if let Some(st) = shell.get("menuBarStyle").and_then(Value::as_str) {
            out.insert("--shell-menubar-style".into(), st.to_string());
        }
        if let Some(v) = shell.get("taskbarStart").and_then(Value::as_bool) {
            out.insert("--shell-taskbar-start".into(), if v { "true" } else { "false" }.into());
        }
        if let Some(v) = shell.get("taskbarTray").and_then(Value::as_bool) {
            out.insert("--shell-taskbar-tray".into(), if v { "true" } else { "false" }.into());
        }
        if let Some(wp) = shell.get("wallpaper").and_then(Value::as_str) {
            out.insert("--shell-desktop-wallpaper".into(), wp.to_string());
        }
        if let Some(dt) = shell.get("desktopTitle").and_then(Value::as_str) {
            out.insert("--shell-desktop-title".into(), dt.to_string());
        }
        if let Some(dock) = shell.get("dock").and_then(Value::as_object) {
            if let Some(st) = dock.get("style").and_then(Value::as_str) {
                out.insert("--shell-dock-style".into(), st.to_string());
            }
            if let Some(al) = dock.get("align").and_then(Value::as_str) {
                out.insert("--shell-dock-align".into(), al.to_string());
            }
            if let Some(ind) = dock.get("indicator").and_then(Value::as_str) {
                out.insert("--shell-dock-indicator".into(), ind.to_string());
            }
            if let Some(r) = dock.get("radius").and_then(parse_px_value) {
                out.insert("--shell-dock-radius".into(), format!("{r}px"));
            }
            if let Some(v) = dock.get("startButton").and_then(Value::as_bool) {
                out.insert("--shell-taskbar-start".into(), if v { "true" } else { "false" }.into());
            }
            if let Some(v) = dock.get("tray").and_then(Value::as_bool) {
                out.insert("--shell-taskbar-tray".into(), if v { "true" } else { "false" }.into());
            }
        }
        if let Some(mb) = shell.get("menuBar").and_then(Value::as_object)
            && let Some(st) = mb.get("style").and_then(Value::as_str)
        {
            out.insert("--shell-menubar-style".into(), st.to_string());
        }
    }
    if let Some(eff) = doc.get("effects").and_then(Value::as_object) {
        if let Some(st) = eff.get("backdropStyle").and_then(Value::as_str) {
            out.insert("--backdrop-style".into(), st.to_string());
        }
        if let Some(r) = eff.get("backdropRadius").and_then(parse_px_value) {
            out.insert("--backdrop-radius".into(), format!("{r}px"));
        }
        if let Some(t) = eff.get("backdropTint").and_then(Value::as_str) {
            out.insert("--backdrop-tint".into(), t.to_string());
        }
        if let Some(m) = eff.get("displayColorMode").and_then(Value::as_str) {
            out.insert("--display-color-mode".into(), m.to_string());
        }
        if let Some(c) = eff.get("displayColorTint").and_then(Value::as_str) {
            out.insert("--display-color-tint".into(), c.to_string());
        }
    }
}

/// Extracts all tokens from a single theme document normalized into logical `pt`
/// units (v1 2x-baseline geometry tokens are divided by 2; v2 `"unit": "pt"`
/// tokens are kept as-is).
fn extract_doc_tokens_pt(doc: &Map<String, Value>) -> BTreeMap<String, String> {
    let mut out = BTreeMap::new();
    let unit_is_pt = doc
        .get("unit")
        .and_then(Value::as_str)
        .is_some_and(|u| u == "pt");

    if let Some(seed) = doc.get("seed").and_then(Value::as_object) {
        derive_tokens_from_seed(seed, &mut out);
    }
    expand_structured_v2_blocks(doc, &mut out);

    if let Some(toks) = doc.get("tokens").and_then(Value::as_object) {
        for (k, v) in toks {
            let Some(raw) = v.as_str() else { continue };
            if !unit_is_pt && is_v1_2x_token(k) {
                if let Some(px2x) = parse_px_value(v) {
                    let pt = ((px2x as f32) * 0.5).round() as i32;
                    out.insert(k.clone(), format!("{pt}px"));
                    continue;
                }
            }
            out.insert(k.clone(), raw.to_string());
        }
    }
    out
}

/// Default logical-pt fallback tokens matching `macos-dark`.
fn default_tokens_pt() -> BTreeMap<String, String> {
    let mut m = BTreeMap::new();
    for &(k, v) in &[
        ("--color-scheme", "dark"),
        ("--allow-accent-override", "true"),
        ("--color-accent", "#0A84FF"),
        ("--win-radius", "10px"),
        ("--win-border", "1px"),
        ("--title-h", "28px"),
        ("--traffic-d", "9px"),
        ("--traffic-pitch", "14px"),
        ("--traffic-pad", "11px"),
        ("--traffic-hit", "12px"),
        ("--traffic-mono", "false"),
        ("--win-btn-side", "left"),
        ("--win-btn-order", "close,minimize,maximize"),
        ("--win-btn-style", "traffic-light"),
        ("--win-title-align", "center"),
        ("--win-btn-w", "12px"),
        ("--win-btn-h", "12px"),
        ("--win-btn-fg", "#F5F6F8"),
        ("--win-btn-fg-inactive", "#8A909C"),
        ("--win-btn-hover-bg", "#FFFFFF1A"),
        ("--win-btn-pressed-bg", "#FFFFFF2E"),
        ("--win-btn-close-hover-bg", "#C42B1C"),
        ("--win-btn-close-hover-fg", "#FFFFFF"),
        ("--radius-card", "10px"),
        ("--radius-control", "8px"),
        ("--radius-pill", "10px"),
        ("--bg-window", "#161619"),
        ("--bg-titlebar", "#212126"),
        ("--bg-sidebar", "#1D1D21"),
        ("--bg-inspector", "#1B1B1F"),
        ("--bg-card", "#232328"),
        ("--bg-surface", "#2C2C32"),
        ("--bg-control", "#34343C"),
        ("--bg-control-hover", "#42424C"),
        ("--bg-control-active", "#4E4E5A"),
        ("--bg-field", "#1A1A1E"),
        ("--bg-zebra", "#FFFFFF08"),
        ("--bg-hover", "#FFFFFF12"),
        ("--bg-stage", "#0B0C10"),
        ("--win-border-outer", "#000000A8"),
        ("--win-border-inner", "#FFFFFF28"),
        ("--border-hairline", "#2F2F36"),
        ("--border-control", "#3E3E48"),
        ("--text-primary", "#F5F5F7"),
        ("--text-secondary", "#A1A1AA"),
        ("--text-muted", "#71717A"),
        ("--text-disabled", "#52525B"),
        ("--text-on-accent", "#FFFFFF"),
        ("--color-success", "#30D158"),
        ("--color-warning", "#FF9F0A"),
        ("--color-danger", "#FF453A"),
        ("--color-icon", "#D4D4D8"),
        ("--backdrop-style", "none"),
        ("--backdrop-radius", "0px"),
        ("--backdrop-tint", "#00000000"),
        ("--display-color-mode", "none"),
        ("--display-color-tint", "#FFFFFF"),
        ("--display-color-shadow", "#000000"),
        ("--shell-dock-style", "floating-pill"),
        ("--shell-dock-align", "center"),
        ("--shell-dock-indicator", "dot"),
        ("--shell-dock-bg-top", "#15171DEB"),
        ("--shell-dock-bg-bottom", "#0B0C10EB"),
        ("--shell-dock-border", "#FFFFFF24"),
        ("--shell-dock-radius", "18px"),
        ("--shell-dock-dot", "#FFFFFFA6"),
        ("--shell-dock-dot-active", "#FFFFFFF2"),
        ("--shell-dock-ring", "#0A84FF"),
        ("--shell-taskbar-start", "false"),
        ("--shell-taskbar-tray", "false"),
        ("--shell-desktop-wallpaper", ""),
        ("--shell-desktop-title", "auto"),
        ("--ui-style", "macos"),
        ("--shell-menubar-style", "transparent"),
        ("--shell-menubar-bg-top", "#0E1014F0"),
        ("--shell-menubar-bg-bottom", "#08090CF0"),
        ("--shell-menubar-border", "#FFFFFF1A"),
        ("--shell-menubar-app-fg", "#FFFFFF"),
    ] {
        m.insert(k.to_string(), v.to_string());
    }
    m
}

struct LoadedChain {
    id: String,
    builtin: bool,
    root_doc: Map<String, Value>,
    merged_tokens: BTreeMap<String, String>,
}

fn load_theme_chain(base: &Path, id: &str) -> Option<LoadedChain> {
    let (_, root_builtin) = locate_theme_in(base, id)?;
    let mut chain: Vec<(String, Map<String, Value>)> = Vec::new();
    let mut seen: HashSet<String> = HashSet::new();
    let mut cur = id.to_string();

    while !cur.is_empty() && chain.len() < MAX_EXTENDS_DEPTH {
        if !seen.insert(cur.clone()) {
            break;
        }
        let Some((path, _)) = locate_theme_in(base, &cur) else {
            if chain.is_empty() {
                return None;
            }
            break;
        };
        let text = fs::read_to_string(&path).ok()?;
        let val: Value = serde_json::from_str(&text).ok()?;
        let obj = val.as_object()?.clone();
        let next = obj
            .get("extends")
            .and_then(Value::as_str)
            .unwrap_or("")
            .to_string();
        chain.push((cur, obj));
        cur = next;
    }

    if chain.is_empty() {
        return None;
    }

    let mut merged = default_tokens_pt();
    for (_, doc) in chain.iter().rev() {
        for (k, v) in extract_doc_tokens_pt(doc) {
            merged.insert(k, v);
        }
    }
    let root_doc = chain.into_iter().next()?.1;
    Some(LoadedChain {
        id: id.to_string(),
        builtin: root_builtin,
        root_doc,
        merged_tokens: merged,
    })
}

fn tok_px(tokens: &BTreeMap<String, String>, key: &str, default: i32) -> i32 {
    tokens
        .get(key)
        .and_then(|s| parse_px_value(&Value::String(s.clone())))
        .unwrap_or(default)
}

fn tok_str<'a>(tokens: &'a BTreeMap<String, String>, key: &str, default: &'a str) -> &'a str {
    tokens.get(key).map(String::as_str).unwrap_or(default)
}

fn build_meta(id: &str, builtin: bool, doc: &Map<String, Value>, tokens: &BTreeMap<String, String>) -> Value {
    let label = doc
        .get("displayName")
        .and_then(Value::as_str)
        .filter(|s| !s.is_empty())
        .unwrap_or(id);
    let subtitle = doc
        .get("subtitle")
        .and_then(Value::as_str)
        .unwrap_or(if builtin { "Built-in" } else { "Custom" });
    let author = doc
        .get("author")
        .and_then(Value::as_str)
        .unwrap_or(if builtin { "EwokOS" } else { "User" });
    let version = doc
        .get("version")
        .and_then(Value::as_str)
        .unwrap_or("1.0.0");
    let order = doc
        .get("order")
        .and_then(Value::as_i64)
        .unwrap_or(if builtin { 500 } else { 1000 });
    let hidden = doc
        .get("hidden")
        .and_then(Value::as_bool)
        .unwrap_or(false);
    let is_light = tok_str(tokens, "--color-scheme", "dark") == "light";
    let backdrop_style = tok_str(tokens, "--backdrop-style", "none");
    let is_glass = backdrop_style != "none";
    let is_pixel = tok_str(tokens, "--display-color-mode", "none") != "none";
    let chrome_color = tok_str(tokens, "--bg-titlebar", "#24272E");
    let body_color = tok_str(tokens, "--bg-window", "#16171B");
    let accent_color = tok_str(tokens, "--color-accent", "#0A84FF");
    let btn_side = tok_str(tokens, "--win-btn-side", "left");
    let btn_style = tok_str(tokens, "--win-btn-style", "traffic-light");
    let dock_style = tok_str(tokens, "--shell-dock-style", "floating-pill");
    let allow_accent = tok_str(tokens, "--allow-accent-override", "true") != "false";

    json!({
        "id": id,
        "label": label,
        "sub": subtitle,
        "author": author,
        "version": version,
        "order": order,
        "hidden": hidden,
        "builtin": builtin,
        "removable": !builtin,
        "colorScheme": if is_light { "light" } else { "dark" },
        "chrome": chrome_color,
        "body": body_color,
        "accent": accent_color,
        "glass": is_glass,
        "pixel": is_pixel,
        "btnSide": btn_side,
        "btnStyle": btn_style,
        "dockStyle": dock_style,
        "allowAccentOverride": allow_accent,
        "extends": doc.get("extends").and_then(Value::as_str),
    })
}

/// Discovers all valid built-in and user-installed themes under `base`.
pub fn list_themes_in(base: &Path) -> Vec<Value> {
    let mut ids: Vec<String> = Vec::new();
    let mut seen: HashSet<String> = HashSet::new();

    for sub in ["themes", "user-themes"] {
        let dir = base.join(sub);
        let Ok(rd) = fs::read_dir(&dir) else { continue };
        for entry in rd.flatten() {
            let path = entry.path();
            let id = if path.is_file() && path.extension().and_then(|e| e.to_str()) == Some("json")
            {
                path.file_stem().and_then(|s| s.to_str()).map(str::to_string)
            } else if path.is_dir() && path.join("theme.json").is_file() {
                path.file_name().and_then(|s| s.to_str()).map(str::to_string)
            } else {
                None
            };
            if let Some(id) = id
                && is_valid_theme_id(&id)
                && seen.insert(id.clone())
            {
                ids.push(id);
            }
        }
    }

    let mut items: Vec<(i64, bool, String, Value)> = Vec::new();
    for id in ids {
        if let Some(chain) = load_theme_chain(base, &id) {
            let meta = build_meta(&chain.id, chain.builtin, &chain.root_doc, &chain.merged_tokens);
            if meta.get("hidden").and_then(Value::as_bool) == Some(true) {
                continue;
            }
            let order = meta.get("order").and_then(Value::as_i64).unwrap_or(500);
            items.push((order, !chain.builtin, chain.id, meta));
        }
    }
    items.sort_by(|a, b| a.0.cmp(&b.0).then(a.1.cmp(&b.1)).then(a.2.cmp(&b.2)));
    items.into_iter().map(|(_, _, _, v)| v).collect()
}

/// Lists all visible built-in and user themes from the default theme base directory.
pub fn list_themes() -> Vec<Value> {
    list_themes_in(&theme_base_dir())
}

/// Optional user overrides applied on top of a theme's resolved tokens.
#[derive(Default, Clone, Debug)]
pub struct ThemeResolvePrefs {
    /// Optional user accent hex override.
    pub accent: Option<String>,
    /// Optional user glass backdrop style override (`frosted`, `liquid`, `solid`, `off`).
    pub glass_style: Option<String>,
    /// Optional user glass blur radius override in pt.
    pub glass_radius: Option<i32>,
    /// Optional user glass tint hex override (`#RRGGBBAA`).
    pub glass_tint: Option<String>,
}

/// Resolves a theme by ID (falling back to `macos-dark` if unknown) and returns
/// the unified payload consumed directly by `apps/shared/theme.ts` and `apps/desktop/theme.ts`.
pub fn resolve_theme_in(base: &Path, theme_id: &str, prefs: &ThemeResolvePrefs) -> Value {
    let loaded = load_theme_chain(base, theme_id)
        .or_else(|| load_theme_chain(base, "macos-dark"))
        .unwrap_or_else(|| LoadedChain {
            id: "macos-dark".to_string(),
            builtin: true,
            root_doc: Map::new(),
            merged_tokens: default_tokens_pt(),
        });

    let t = &loaded.merged_tokens;
    let is_light = tok_str(t, "--color-scheme", "dark") == "light";
    let is_pixel = tok_str(t, "--display-color-mode", "none") != "none";
    let allow_accent = !is_pixel && tok_str(t, "--allow-accent-override", "true") != "false";

    let raw_accent = if allow_accent {
        prefs
            .accent
            .as_deref()
            .filter(|a| parse_css_hex(a).is_some())
            .unwrap_or_else(|| tok_str(t, "--color-accent", "#0A84FF"))
    } else {
        tok_str(t, "--color-accent", "#00FF41")
    };
    let accent = raw_accent.to_string();
    let accent_soft = hex_with_alpha(&accent, if is_pixel { 0x2B } else { 0x28 });

    let base_bd_style = tok_str(t, "--backdrop-style", "none");
    let is_glass = base_bd_style != "none";
    let (bd_style, bd_radius, bd_tint, bg_window) = if is_glass {
        let style = match prefs.glass_style.as_deref() {
            Some("blur") => "blur",
            Some("acrylic") => "acrylic",
            _ => base_bd_style,
        };
        let radius = prefs
            .glass_radius
            .filter(|&r| r >= 4)
            .unwrap_or_else(|| tok_px(t, "--backdrop-radius", 18).max(4));
        if let Some(gt_id) = prefs.glass_tint.as_deref() {
            let (tint_argb, shell_bg) = resolve_glass_tint(gt_id);
            (
                style.to_string(),
                radius,
                tint_argb.to_string(),
                shell_bg.to_string(),
            )
        } else {
            (
                style.to_string(),
                radius,
                css_hex_to_argb_str(tok_str(t, "--backdrop-tint", "#0B101B58")),
                tok_str(t, "--bg-window", "#0B101B24").to_string(),
            )
        }
    } else {
        (
            "none".to_string(),
            0,
            "0x00000000".to_string(),
            tok_str(t, "--bg-window", "#161619").to_string(),
        )
    };

    let success = tok_str(t, "--color-success", "#30D158");
    let warning = tok_str(t, "--color-warning", "#FF9F0A");
    let danger = tok_str(t, "--color-danger", "#FF453A");
    let soft_alpha = if is_light { 0x1F } else { 0x24 };

    let win_radius = tok_px(t, "--win-radius", 10).clamp(0, 28);
    let win_titlebar_h = tok_px(t, "--title-h", 28).clamp(22, 64);
    let win_border_w = tok_px(t, "--win-border", 1).clamp(0, 4);
    let radius_card = tok_px(t, "--radius-card", 10).clamp(0, 24);
    let radius_control = tok_px(t, "--radius-control", 8).clamp(0, 20);
    let radius_pill = tok_px(t, "--radius-pill", 10).clamp(0, 24);

    let mut tm = Map::new();
    tm.insert("--is-light".into(), json!(is_light));
    tm.insert("--is-glass".into(), json!(is_glass));
    tm.insert("--is-pixel".into(), json!(is_pixel));
    tm.insert("--ui-style".into(), json!(tok_str(t, "--ui-style", "macos")));
    tm.insert("--win-radius".into(), json!(win_radius));
    tm.insert("--win-titlebar-h".into(), json!(win_titlebar_h));
    tm.insert("--win-border-w".into(), json!(win_border_w));
    tm.insert("--win-pad-x".into(), json!(16));
    tm.insert("--win-pad-y".into(), json!(14));
    tm.insert("--traffic-size".into(), json!(12));
    tm.insert("--traffic-gap".into(), json!(8));
    tm.insert("--radius-card".into(), json!(radius_card));
    tm.insert("--radius-control".into(), json!(radius_control));
    tm.insert("--radius-pill".into(), json!(radius_pill));
    tm.insert("--bg-window".into(), json!(bg_window));
    tm.insert("--bg-titlebar".into(), json!(tok_str(t, "--bg-titlebar", "#212126")));
    tm.insert("--bg-sidebar".into(), json!(tok_str(t, "--bg-sidebar", "#1D1D21")));
    tm.insert("--bg-inspector".into(), json!(tok_str(t, "--bg-inspector", "#1B1B1F")));
    tm.insert("--bg-card".into(), json!(tok_str(t, "--bg-card", "#232328")));
    tm.insert("--bg-surface".into(), json!(tok_str(t, "--bg-surface", "#2C2C32")));
    tm.insert("--bg-control".into(), json!(tok_str(t, "--bg-control", "#34343C")));
    tm.insert("--bg-control-hover".into(), json!(tok_str(t, "--bg-control-hover", "#42424C")));
    tm.insert("--bg-control-active".into(), json!(tok_str(t, "--bg-control-active", "#4E4E5A")));
    tm.insert("--bg-field".into(), json!(tok_str(t, "--bg-field", "#1A1A1E")));
    tm.insert("--bg-zebra".into(), json!(tok_str(t, "--bg-zebra", "#FFFFFF08")));
    tm.insert("--bg-hover".into(), json!(tok_str(t, "--bg-hover", "#FFFFFF12")));
    tm.insert("--bg-active".into(), json!(accent_soft));
    tm.insert("--bg-stage".into(), json!(tok_str(t, "--bg-stage", "#0B0C10")));
    tm.insert("--border-outer".into(), json!(tok_str(t, "--win-border-outer", "#000000A8")));
    tm.insert("--border-inner".into(), json!(tok_str(t, "--win-border-inner", "#FFFFFF28")));
    tm.insert("--border-hairline".into(), json!(tok_str(t, "--border-hairline", "#2F2F36")));
    tm.insert("--border-control".into(), json!(tok_str(t, "--border-control", "#3E3E48")));
    tm.insert("--text-primary".into(), json!(tok_str(t, "--text-primary", "#F5F5F7")));
    tm.insert("--text-secondary".into(), json!(tok_str(t, "--text-secondary", "#A1A1AA")));
    tm.insert("--text-muted".into(), json!(tok_str(t, "--text-muted", "#71717A")));
    tm.insert("--text-disabled".into(), json!(tok_str(t, "--text-disabled", "#52525B")));
    let base_accent = tok_str(t, "--color-accent", "#0A84FF");
    let text_on_accent: String = if allow_accent && !accent.eq_ignore_ascii_case(base_accent) {
        parse_css_hex(&accent)
            .map(|(r, g, b, _)| {
                let lum = rel_luminance(r, g, b);
                if lum > 0.42 { "#000000" } else { "#FFFFFF" }.to_string()
            })
            .unwrap_or_else(|| tok_str(t, "--text-on-accent", "#FFFFFF").to_string())
    } else {
        tok_str(t, "--text-on-accent", "#FFFFFF").to_string()
    };
    tm.insert("--text-on-accent".into(), json!(text_on_accent));
    tm.insert("--color-accent".into(), json!(accent));
    tm.insert("--color-accent-soft".into(), json!(accent_soft));
    tm.insert("--color-success".into(), json!(success));
    tm.insert("--color-success-soft".into(), json!(hex_with_alpha(success, soft_alpha)));
    tm.insert("--color-warning".into(), json!(warning));
    tm.insert("--color-warning-soft".into(), json!(hex_with_alpha(warning, soft_alpha)));
    tm.insert("--color-danger".into(), json!(danger));
    tm.insert("--color-danger-soft".into(), json!(hex_with_alpha(danger, soft_alpha)));
    tm.insert("--color-icon".into(), json!(tok_str(t, "--color-icon", "#D4D4D8")));
    tm.insert("--backdrop-style".into(), json!(bd_style));
    tm.insert("--backdrop-radius".into(), json!(bd_radius));
    tm.insert("--backdrop-tint".into(), json!(bd_tint));
    let tokens_json = Value::Object(tm);

    let chrome_json = json!({
        "btnSide": tok_str(t, "--win-btn-side", "left"),
        "btnOrder": tok_str(t, "--win-btn-order", "close,minimize,maximize"),
        "btnStyle": tok_str(t, "--win-btn-style", "traffic-light"),
        "titleAlign": tok_str(t, "--win-title-align", "center"),
        "titlebarHeight": win_titlebar_h,
        "windowRadius": win_radius,
    });

    let shell_json = json!({
        "dockStyle": tok_str(t, "--shell-dock-style", "floating-pill"),
        "dockAlign": tok_str(t, "--shell-dock-align", "center"),
        "dockIndicator": tok_str(t, "--shell-dock-indicator", "dot"),
        "dockBg": tok_str(t, "--shell-dock-bg-top", "#15171DEB"),
        "dockBorder": tok_str(t, "--shell-dock-border", "#FFFFFF24"),
        "dockRadius": tok_px(t, "--shell-dock-radius", 18),
        "dockDot": tok_str(t, "--shell-dock-dot", "#FFFFFFA6"),
        "dockDotActive": tok_str(t, "--shell-dock-dot-active", "#FFFFFFF2"),
        "menuBarStyle": tok_str(t, "--shell-menubar-style", "transparent"),
        "menuBarBg": tok_str(t, "--shell-menubar-bg-top", "#0E1014F0"),
        "menuBarBorder": tok_str(t, "--shell-menubar-border", "#FFFFFF1A"),
        "taskbarStart": tok_str(t, "--shell-taskbar-start", "false") == "true",
        "taskbarTray": tok_str(t, "--shell-taskbar-tray", "false") == "true",
        "wallpaper": tok_str(t, "--shell-desktop-wallpaper", ""),
        "desktopTitle": tok_str(t, "--shell-desktop-title", "auto"),
    });

    let meta = build_meta(&loaded.id, loaded.builtin, &loaded.root_doc, t);

    json!({
        "ok": true,
        "theme": loaded.id,
        "tokens": tokens_json,
        "chrome": chrome_json,
        "shell": shell_json,
        "meta": meta,
    })
}

/// Resolves a theme from the default theme base directory.
pub fn resolve_theme(theme_id: &str, prefs: &ThemeResolvePrefs) -> Value {
    resolve_theme_in(&theme_base_dir(), theme_id, prefs)
}

/// Validation result for a candidate theme JSON document.
pub struct ValidationReport {
    /// Parsed theme ID (empty when missing or invalid).
    pub id: String,
    /// Hard validation errors preventing installation.
    pub errors: Vec<String>,
    /// Non-fatal warnings (e.g., WCAG contrast or clamped bounds).
    pub warnings: Vec<String>,
    /// Canonical v2 JSON document materialized with `"unit": "pt"` flat `"tokens"`.
    pub normalized_doc: Option<Value>,
}

/// Validates raw theme JSON and compiles any v2 `seed` / `chrome` / `shell`
/// blocks into a canonical disk JSON with `"unit": "pt"` so both C `libdui`
/// and Rust/NSH load the exact same file.
pub fn validate_theme_json_in(
    base: &Path,
    raw: &str,
    for_install: bool,
) -> ValidationReport {
    let mut errors = Vec::new();
    let mut warnings = Vec::new();

    if raw.len() > MAX_THEME_JSON_BYTES {
        errors.push(format!(
            "Theme JSON exceeds maximum size ({MAX_THEME_JSON_BYTES} bytes)"
        ));
        return ValidationReport {
            id: String::new(),
            errors,
            warnings,
            normalized_doc: None,
        };
    }

    let val: Value = match serde_json::from_str(raw) {
        Ok(v) => v,
        Err(e) => {
            errors.push(format!("Invalid JSON syntax: {e}"));
            return ValidationReport {
                id: String::new(),
                errors,
                warnings,
                normalized_doc: None,
            };
        }
    };

    let Some(obj) = val.as_object() else {
        errors.push("Theme root must be a JSON object".into());
        return ValidationReport {
            id: String::new(),
            errors,
            warnings,
            normalized_doc: None,
        };
    };

    let id = obj
        .get("id")
        .or_else(|| obj.get("name"))
        .and_then(Value::as_str)
        .unwrap_or("")
        .trim()
        .to_string();

    if !is_valid_theme_id(&id) {
        errors.push(format!(
            "Invalid theme id '{id}': must match [a-z0-9][a-z0-9._-]{{0,62}} with no '..'"
        ));
    } else if for_install && is_builtin_id(base, &id) {
        errors.push(format!(
            "Cannot overwrite built-in system theme '{id}'; choose a distinct custom id"
        ));
    }

    if let Some(sv) = obj.get("schemaVersion").and_then(Value::as_u64)
        && sv != 1
        && sv != 2
    {
        errors.push(format!("Unsupported schemaVersion {sv} (supported: 1 or 2)"));
    }

    if let Some(ext) = obj.get("extends").and_then(Value::as_str)
        && !ext.is_empty()
    {
        if !is_valid_theme_id(ext) {
            errors.push(format!("Invalid extends id '{ext}'"));
        } else if ext == id {
            errors.push(format!("Theme '{id}' cannot extend itself"));
        } else if locate_theme_in(base, ext).is_none() {
            errors.push(format!("Parent theme '{ext}' referenced by extends was not found"));
        }
    }

    let extracted = extract_doc_tokens_pt(obj);

    // Validate explicit colors, geometry bounds, and mandatory close button.
    for (k, v) in &extracted {
        if k.starts_with("--bg-")
            || k.starts_with("--border-")
            || k.starts_with("--text-")
            || k.starts_with("--color-")
            || k.starts_with("--titlebar-")
            || k.starts_with("--traffic-")
            || k.starts_with("--win-border-")
            || k.starts_with("--win-shadow-color")
            || k.starts_with("--win-btn-fg")
            || k.starts_with("--win-btn-hover")
            || k.starts_with("--win-btn-pressed")
            || k.starts_with("--win-btn-close")
            || k.starts_with("--backdrop-tint")
            || k.starts_with("--display-color-tint")
            || k.starts_with("--display-color-shadow")
        {
            if k != "--color-scheme"
                && k != "--traffic-d"
                && k != "--traffic-pitch"
                && k != "--traffic-pad"
                && k != "--traffic-hit"
                && k != "--traffic-hover-pct"
                && k != "--traffic-glyph-alpha-disabled"
                && k != "--traffic-mono"
                && !k.ends_with("-px")
                && parse_css_hex(v).is_none()
            {
                errors.push(format!(
                    "Invalid color '{v}' for {k} (expected #RGB, #RRGGBB, or #RRGGBBAA)"
                ));
            }
        }
    }

    if let Some(th_s) = extracted.get("--title-h")
        && let Some(th) = parse_px_value(&Value::String(th_s.clone()))
        && !(22..=64).contains(&th)
    {
        errors.push(format!("--title-h ({th}pt) out of safe range 22..64pt"));
    }
    if let Some(r_s) = extracted.get("--win-radius")
        && let Some(r) = parse_px_value(&Value::String(r_s.clone()))
        && !(0..=28).contains(&r)
    {
        errors.push(format!("--win-radius ({r}pt) out of safe range 0..28pt"));
    }
    if let Some(side) = extracted.get("--win-btn-side")
        && !matches!(side.as_str(), "left" | "right")
    {
        errors.push(format!(
            "Invalid --win-btn-side '{side}' (expected 'left' or 'right')"
        ));
    }
    if let Some(style) = extracted.get("--win-btn-style")
        && !matches!(style.as_str(), "traffic-light" | "caption" | "pill")
    {
        errors.push(format!(
            "Invalid --win-btn-style '{style}' (expected 'traffic-light', 'caption', or 'pill')"
        ));
    }
    if let Some(ord) = extracted.get("--win-btn-order") {
        let parts: Vec<&str> = ord.split(',').map(str::trim).collect();
        if !parts.contains(&"close") {
            errors.push("--win-btn-order must include 'close' (close button cannot be hidden)".into());
        }
    }

    // Contrast advisory check on opaque window backgrounds.
    if let (Some(bg_s), Some(fg_s)) = (
        extracted.get("--bg-window"),
        extracted.get("--text-primary"),
    ) && let (Some((br, bg, bb, ba)), Some((fr, fg, fb, _))) =
        (parse_css_hex(bg_s), parse_css_hex(fg_s))
        && ba >= 240
    {
        let ratio = contrast_ratio((br, bg, bb), (fr, fg, fb));
        if ratio < 4.5 {
            warnings.push(format!(
                "Low text contrast ({ratio:.2}:1) between --text-primary ({fg_s}) and --bg-window ({bg_s}); recommended >= 4.5:1"
            ));
        }
    }

    if !errors.is_empty() {
        return ValidationReport {
            id,
            errors,
            warnings,
            normalized_doc: None,
        };
    }

    // Materialize a clean v2 disk JSON with `"unit": "pt"` and flat `"tokens"`
    // so C `libdui` + `deskd` and Rust/NSH load the exact same file.
    let mut disk = Map::new();
    disk.insert("schemaVersion".into(), json!(2));
    disk.insert("id".into(), json!(id));
    disk.insert("name".into(), json!(id));
    let display_name = obj
        .get("displayName")
        .and_then(Value::as_str)
        .filter(|s| !s.is_empty())
        .unwrap_or(&id);
    disk.insert("displayName".into(), json!(display_name));
    if let Some(sub) = obj.get("subtitle").and_then(Value::as_str) {
        disk.insert("subtitle".into(), json!(sub));
    }
    if let Some(author) = obj.get("author").and_then(Value::as_str) {
        disk.insert("author".into(), json!(author));
    }
    disk.insert(
        "version".into(),
        json!(obj.get("version").and_then(Value::as_str).unwrap_or("1.0.0")),
    );
    disk.insert("unit".into(), json!("pt"));
    if let Some(ext) = obj.get("extends").and_then(Value::as_str)
        && !ext.is_empty()
    {
        disk.insert("extends".into(), json!(ext));
    } else {
        disk.insert("extends".into(), json!("macos-dark"));
    }
    if let Some(seed) = obj.get("seed") {
        disk.insert("seed".into(), seed.clone());
    }
    let mut tok_map = Map::new();
    for (k, v) in extracted {
        tok_map.insert(k, Value::String(v));
    }
    disk.insert("tokens".into(), Value::Object(tok_map));

    ValidationReport {
        id,
        errors,
        warnings,
        normalized_doc: Some(Value::Object(disk)),
    }
}

/// Validates and atomically installs a custom theme JSON into `<base>/user-themes/<id>.json`.
pub fn install_theme_in(base: &Path, raw: &str) -> Value {
    let report = validate_theme_json_in(base, raw, true);
    let Some(doc) = report.normalized_doc else {
        return json!({
            "ok": false,
            "errors": report.errors,
            "warnings": report.warnings,
        });
    };

    let user_dir = base.join("user-themes");
    if !user_dir.is_dir() {
        if let Err(e) = fs::create_dir_all(&user_dir) {
            if !user_dir.is_dir() {
                return json!({
                    "ok": false,
                    "errors": [format!("Failed to create {}: {e}", user_dir.display())],
                });
            }
        }
    }

    let final_path = user_dir.join(format!("{}.json", report.id));
    let tmp_path = user_dir.join(format!(".{}.tmp", report.id));
    let pretty = match serde_json::to_string_pretty(&doc) {
        Ok(s) => s,
        Err(e) => {
            return json!({ "ok": false, "errors": [format!("Serialize error: {e}")] });
        }
    };
    if let Err(e) = fs::write(&tmp_path, pretty.as_bytes()) {
        return json!({ "ok": false, "errors": [format!("Write failed: {e}")] });
    }
    if let Err(e) = fs::rename(&tmp_path, &final_path) {
        // Fallback direct write on filesystems without atomic overwrite rename.
        let _ = fs::remove_file(&tmp_path);
        if let Err(e2) = fs::write(&final_path, pretty.as_bytes()) {
            return json!({
                "ok": false,
                "errors": [format!("Install write failed: {e} / {e2}")],
            });
        }
    }

    let resolved = resolve_theme_in(base, &report.id, &ThemeResolvePrefs::default());
    json!({
        "ok": true,
        "id": report.id,
        "path": final_path.to_string_lossy(),
        "meta": resolved.get("meta").cloned().unwrap_or(Value::Null),
        "warnings": report.warnings,
    })
}

/// Removes a user-installed theme (built-in themes cannot be removed).
pub fn uninstall_theme_in(base: &Path, id: &str, force: bool) -> Value {
    if !is_valid_theme_id(id) {
        return json!({ "ok": false, "error": format!("Invalid theme id '{id}'") });
    }
    let Some((path, builtin)) = locate_theme_in(base, id) else {
        return json!({ "ok": false, "error": format!("Theme '{id}' not found") });
    };
    if builtin {
        return json!({ "ok": false, "error": format!("Built-in theme '{id}' cannot be removed") });
    }

    // Check if any other user theme extends this theme.
    if !force {
        let mut dependents: Vec<String> = Vec::new();
        for item in list_themes_in(base) {
            if item.get("extends").and_then(Value::as_str) == Some(id)
                && let Some(dep_id) = item.get("id").and_then(Value::as_str)
                && dep_id != id
            {
                dependents.push(dep_id.to_string());
            }
        }
        if !dependents.is_empty() {
            return json!({
                "ok": false,
                "error": format!("Theme '{id}' is extended by: {}", dependents.join(", ")),
                "dependents": dependents,
            });
        }
    }

    let res = if path.file_name().and_then(|s| s.to_str()) == Some("theme.json") {
        path.parent().map(fs::remove_dir_all).unwrap_or(Ok(()))
    } else {
        fs::remove_file(&path)
    };
    match res {
        Ok(()) => json!({ "ok": true, "id": id }),
        Err(e) => json!({ "ok": false, "error": format!("Failed to remove '{id}': {e}") }),
    }
}

/// Reads the raw JSON source of an installed theme (for cloning/editing).
pub fn export_theme_in(base: &Path, id: &str) -> Value {
    let Some((path, builtin)) = locate_theme_in(base, id) else {
        return json!({ "ok": false, "error": format!("Theme '{id}' not found") });
    };
    match fs::read_to_string(&path) {
        Ok(json_text) => json!({
            "ok": true,
            "id": id,
            "builtin": builtin,
            "path": path.to_string_lossy(),
            "json": json_text,
        }),
        Err(e) => json!({ "ok": false, "error": format!("Failed to read '{id}': {e}") }),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn temp_dir(tag: &str) -> PathBuf {
        let p = std::env::temp_dir().join(format!(
            "ewok_theme_reg_{}_{}",
            tag,
            std::process::id()
        ));
        let _ = fs::remove_dir_all(&p);
        fs::create_dir_all(p.join("themes")).unwrap();
        fs::create_dir_all(p.join("user-themes")).unwrap();
        p
    }

    #[test]
    fn validates_ids_and_blocks_traversal() {
        assert!(is_valid_theme_id("macos-dark"));
        assert!(is_valid_theme_id("windows-11.dark_v2"));
        assert!(!is_valid_theme_id(""));
        assert!(!is_valid_theme_id("../etc/passwd"));
        assert!(!is_valid_theme_id("foo/bar"));
        assert!(!is_valid_theme_id("a..b"));
        assert!(!is_valid_theme_id("UpperCase"));
        assert!(!is_valid_theme_id("-leading-dash"));
    }

    #[test]
    fn seed_derivation_install_resolve_and_uninstall_roundtrip() {
        let base = temp_dir("roundtrip");
        // Seed a minimal built-in macos-dark base.
        fs::write(
            base.join("themes/macos-dark.json"),
            r##"{"name":"macos-dark","displayName":"Dark","order":10,"tokens":{"--color-scheme":"dark","--bg-window":"#161619","--color-accent":"#0A84FF"}}"##,
        )
        .unwrap();

        // Install a tiny 10-line v2 seed theme with Windows right caption chrome.
        let custom = r##"{
            "schemaVersion": 2,
            "id": "nord-win",
            "displayName": "Nord Fluent",
            "subtitle": "Arctic Blue",
            "author": "Creator",
            "extends": "macos-dark",
            "seed": {
                "colorScheme": "dark",
                "surface": "#2E3440",
                "accent": "#88C0D0",
                "text": "#ECEFF4"
            },
            "chrome": { "preset": "caption-right", "windowRadius": 8, "titlebarHeight": 32 },
            "shell": { "dock": { "style": "full-taskbar", "indicator": "pill-bar" } }
        }"##;

        let inst = install_theme_in(&base, custom);
        assert_eq!(inst["ok"], true, "install failed: {inst}");

        // Rejects shadowing built-in id.
        let shadow = custom.replace("nord-win", "macos-dark");
        let shadow_res = install_theme_in(&base, &shadow);
        assert_eq!(shadow_res["ok"], false);

        // Lists both built-in and custom theme.
        let list = list_themes_in(&base);
        assert_eq!(list.len(), 2);
        assert_eq!(list[0]["id"], "macos-dark");
        assert_eq!(list[0]["builtin"], true);
        assert_eq!(list[1]["id"], "nord-win");
        assert_eq!(list[1]["builtin"], false);
        assert_eq!(list[1]["btnSide"], "right");
        assert_eq!(list[1]["btnStyle"], "caption");

        // Resolves derived tokens + chrome + shell.
        let resolved = resolve_theme_in(&base, "nord-win", &ThemeResolvePrefs::default());
        assert_eq!(resolved["tokens"]["--bg-window"], "#2E3440");
        assert_eq!(resolved["tokens"]["--color-accent"], "#88C0D0");
        assert_eq!(resolved["chrome"]["btnSide"], "right");
        assert_eq!(resolved["chrome"]["btnStyle"], "caption");
        assert_eq!(resolved["shell"]["dockStyle"], "full-taskbar");

        // Cannot uninstall built-in; can uninstall user theme.
        assert_eq!(uninstall_theme_in(&base, "macos-dark", false)["ok"], false);
        assert_eq!(uninstall_theme_in(&base, "nord-win", false)["ok"], true);
        assert_eq!(list_themes_in(&base).len(), 1);

        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn rejects_missing_close_button_and_low_contrast_warns() {
        let base = temp_dir("validate");
        fs::write(base.join("themes/macos-dark.json"), r#"{"name":"macos-dark","tokens":{}}"#).unwrap();

        let bad = r##"{
            "schemaVersion": 2,
            "id": "no-close",
            "extends": "macos-dark",
            "tokens": { "--win-btn-order": "minimize,maximize" }
        }"##;
        let rep = validate_theme_json_in(&base, bad, true);
        assert!(!rep.errors.is_empty());

        let low_c = r##"{
            "schemaVersion": 2,
            "id": "low-contrast",
            "extends": "macos-dark",
            "tokens": { "--bg-window": "#333333", "--text-primary": "#444444" }
        }"##;
        let rep2 = validate_theme_json_in(&base, low_c, true);
        assert!(rep2.errors.is_empty());
        assert!(!rep2.warnings.is_empty());

        let _ = fs::remove_dir_all(&base);
    }
}
