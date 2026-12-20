//! Direct-to-shm renderer for `nsh_platform_ewokos::paint::PaintedFrame`.
//!
//! Renders display-list ops (`rect`, `shadow`, `clip_push`, `clip_pop`, `text`,
//! `image`) straight into a `deskd` shared-memory surface via `libdui`, blitting
//! rasterized image strips directly from `ImageTable` with zero JSON/base64 hop.

use nsh_platform_ewokos::paint::PaintedFrame;
use nsh_platform_ewokos::raster::ImageTable;
use serde_json::Value;

use crate::desk_ffi::{EwokSurfaceInfo, dui};

const MAX_CLIP_STACK: usize = 16;

/// Parses a `#RRGGBB` or `#RRGGBBAA` (CSS RGBA, matching `nsp::format_color`)
/// hex string into EwokOS `0xAARRGGBB`.
pub fn parse_hex_color(s: &str) -> Option<u32> {
    let hex = s.strip_prefix('#').unwrap_or(s);
    match hex.len() {
        8 => u32::from_str_radix(hex, 16).ok().map(|rgba| {
            let r = (rgba >> 24) & 0xff;
            let g = (rgba >> 16) & 0xff;
            let b = (rgba >> 8) & 0xff;
            let a = rgba & 0xff;
            (a << 24) | (r << 16) | (g << 8) | b
        }),
        6 => u32::from_str_radix(hex, 16).ok().map(|rgb| 0xFF00_0000 | rgb),
        _ => None,
    }
}

fn json_i32(v: &Value, key: &str) -> i32 {
    v.get(key)
        .and_then(Value::as_f64)
        .map_or(0, |f| f.round() as i32)
}

fn json_opt_i32(v: &Value, key: &str) -> Option<i32> {
    v.get(key).and_then(Value::as_f64).map(|f| f.round() as i32)
}

fn json_color(v: &Value, key: &str) -> Option<u32> {
    v.get(key).and_then(Value::as_str).and_then(parse_hex_color)
}

fn intersect_clip(a: [i32; 4], b: [i32; 4]) -> [i32; 4] {
    let x0 = a[0].max(b[0]);
    let y0 = a[1].max(b[1]);
    let x1 = (a[0] + a[2]).min(b[0] + b[2]);
    let y1 = (a[1] + a[3]).min(b[1] + b[3]);
    [x0, y0, (x1 - x0).max(0), (y1 - y0).max(0)]
}

/// Renders a `PaintedFrame` (and optional pre-scaled wallpaper buffer) directly
/// into `surf`'s mapped ARGB8888 pixels.
pub fn render_frame(
    surf: &EwokSurfaceInfo,
    frame: &PaintedFrame,
    images: &ImageTable,
    bg_pixels: Option<&[u32]>,
) {
    if surf.pixels.is_null() || surf.width == 0 || surf.height == 0 {
        return;
    }

    dui::clear_clip();

    if let Some(bg) = bg_pixels
        && bg.len() == (surf.width as usize) * (surf.height as usize)
    {
        let stride_px = (surf.stride / 4) as usize;
        let w = surf.width as usize;
        let h = surf.height as usize;
        unsafe {
            if stride_px == w {
                std::ptr::copy_nonoverlapping(bg.as_ptr(), surf.pixels, w * h);
            } else {
                for y in 0..h {
                    std::ptr::copy_nonoverlapping(
                        bg.as_ptr().add(y * w),
                        surf.pixels.add(y * stride_px),
                        w,
                    );
                }
            }
        }
    } else {
        let clear_argb = parse_hex_color(&frame.clear).unwrap_or(0x0000_0000);
        dui::clear(surf, clear_argb);
    }

    let mut clip_stack: Vec<[i32; 4]> = Vec::with_capacity(MAX_CLIP_STACK);

    for op in &frame.ops {
        let Some(kind) = op.get("op").and_then(Value::as_str) else {
            continue;
        };
        match kind {
            "clip_push" => {
                let rect = [
                    json_i32(op, "x"),
                    json_i32(op, "y"),
                    json_i32(op, "w"),
                    json_i32(op, "h"),
                ];
                let eff = match clip_stack.last().copied() {
                    Some(prev) => intersect_clip(prev, rect),
                    None => rect,
                };
                if clip_stack.len() < MAX_CLIP_STACK {
                    clip_stack.push(eff);
                }
                dui::set_clip(eff[0], eff[1], eff[2], eff[3]);
            }
            "clip_pop" => {
                clip_stack.pop();
                if let Some(prev) = clip_stack.last().copied() {
                    dui::set_clip(prev[0], prev[1], prev[2], prev[3]);
                } else {
                    dui::clear_clip();
                }
            }
            "shadow" => {
                let Some(color) = json_color(op, "color") else {
                    continue;
                };
                dui::shadow(
                    surf,
                    json_i32(op, "x"),
                    json_i32(op, "y"),
                    json_i32(op, "w"),
                    json_i32(op, "h"),
                    json_i32(op, "radius"),
                    json_i32(op, "blur"),
                    json_i32(op, "dx"),
                    json_i32(op, "dy"),
                    color,
                );
            }
            "rect" => {
                let x = json_i32(op, "x");
                let y = json_i32(op, "y");
                let w = json_i32(op, "w");
                let h = json_i32(op, "h");
                let r = json_i32(op, "radius");

                if let (Some(c0), Some(c1)) = (json_color(op, "fill"), json_color(op, "fill_to")) {
                    let horiz = op
                        .get("grad_dir")
                        .and_then(Value::as_str)
                        .is_some_and(|d| d == "h");
                    dui::gradient(surf, x, y, w, h, r, c0, c1, horiz);
                } else if let Some(fill) = json_color(op, "fill") {
                    dui::fill_rrect(surf, x, y, w, h, r, fill);
                }

                if let Some(stroke) = json_color(op, "stroke") {
                    let sw = json_opt_i32(op, "stroke_w").unwrap_or(1).max(1);
                    dui::stroke_rrect(surf, x, y, w, h, r, sw, stroke);
                }
            }
            "text" => {
                let Some(text) = op.get("text").and_then(Value::as_str) else {
                    continue;
                };
                if text.is_empty() {
                    continue;
                }
                let color = json_color(op, "color").unwrap_or(0xFF00_0000);
                let size = json_opt_i32(op, "size").unwrap_or(14);
                let bold = op.get("bold").and_then(Value::as_bool).unwrap_or(false);
                let align = match op.get("align").and_then(Value::as_str) {
                    Some("center") => 1,
                    Some("right") => 2,
                    _ => 0,
                };
                let vcenter = op.get("vcenter").and_then(Value::as_bool).unwrap_or(false);
                let role = match op.get("font").and_then(Value::as_str) {
                    Some("mono") => 1,
                    Some("title") => 2,
                    _ => 0,
                };
                dui::draw_text(
                    surf,
                    json_i32(op, "x"),
                    json_i32(op, "y"),
                    json_opt_i32(op, "w"),
                    json_opt_i32(op, "h"),
                    color,
                    size,
                    bold,
                    align,
                    vcenter,
                    role,
                    clip_stack.last().copied(),
                    text,
                );
            }
            "image" => {
                let Some(id) = op.get("id").and_then(Value::as_u64).map(|v| v as u32) else {
                    continue;
                };
                if let Some((sw, sh, data)) = images.get_strip(id) {
                    dui::blit_argb(
                        surf,
                        data,
                        sw,
                        sh,
                        json_i32(op, "x"),
                        json_i32(op, "y"),
                        clip_stack.last().copied(),
                    );
                }
            }
            _ => {}
        }
    }

    dui::clear_clip();
}
