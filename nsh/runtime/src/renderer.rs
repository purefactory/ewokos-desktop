//! Direct-to-shm renderer for `nsh_platform_ewokos::paint::PaintedFrame`.
//!
//! Renders strongly-typed [`DrawCmd`] display-list ops straight into a `deskd`
//! shared-memory surface via `libdui`, supporting optional dirty-rect partial
//! repainting with per-op bounding-box culling and zero JSON/hex parsing.

use nsh_platform_ewokos::paint::{DrawCmd, FontRole, PaintedFrame};
use nsh_platform_ewokos::raster::ImageTable;

use crate::desk_ffi::{EwokSurfaceInfo, blit_bg_scaled_rect, dui};

const MAX_CLIP_STACK: usize = 16;

#[inline]
fn intersect_clip(a: [i32; 4], b: [i32; 4]) -> [i32; 4] {
    let x0 = a[0].max(b[0]);
    let y0 = a[1].max(b[1]);
    let x1 = (a[0] + a[2]).min(b[0] + b[2]);
    let y1 = (a[1] + a[3]).min(b[1] + b[3]);
    [x0, y0, (x1 - x0).max(0), (y1 - y0).max(0)]
}

#[inline]
fn rects_intersect(a: [i32; 4], b: [i32; 4]) -> bool {
    a[2] > 0
        && a[3] > 0
        && b[2] > 0
        && b[3] > 0
        && a[0] < b[0] + b[2]
        && a[0] + a[2] > b[0]
        && a[1] < b[1] + b[3]
        && a[1] + a[3] > b[1]
}

/// Renders a `PaintedFrame` (and optional wallpaper spec `(path, fit)`) directly
/// into `surf`'s mapped ARGB8888 pixels.
///
/// When `dirty_clip` is `Some([x, y, w, h])`, only pixels inside that rectangle
/// are cleared and repainted, and drawing ops whose bounding boxes do not
/// intersect the active clip are skipped before crossing the C FFI boundary.
pub fn render_frame(
    surf: &EwokSurfaceInfo,
    frame: &PaintedFrame,
    images: &ImageTable,
    bg_spec: Option<(&str, &str)>,
    dirty_clip: Option<[i32; 4]>,
) {
    if surf.pixels.is_null() || surf.width == 0 || surf.height == 0 {
        return;
    }

    let sw = surf.width as i32;
    let sh = surf.height as i32;
    let full = [0, 0, sw, sh];
    let base_clip = match dirty_clip {
        Some(r) => {
            let clamped = intersect_clip(r, full);
            if clamped[2] <= 0 || clamped[3] <= 0 {
                return;
            }
            if clamped == full { None } else { Some(clamped) }
        }
        None => None,
    };

    dui::clear_clip();

    // Clear or stream-blit wallpaper strictly within the dirty region.
    let clear_r = base_clip.unwrap_or(full);
    let bg_drawn = if let Some((path, fit)) = bg_spec {
        let fit_mode = match fit {
            "contain" => 1,
            "fill" => 2,
            _ => 0,
        };
        blit_bg_scaled_rect(surf, path, fit_mode, clear_r)
    } else {
        false
    };
    if !bg_drawn {
        if let Some([cx, cy, cw, ch]) = base_clip {
            dui::clear_rect(surf, cx, cy, cw, ch, frame.clear);
        } else {
            dui::clear(surf, frame.clear);
        }
    }

    if let Some([cx, cy, cw, ch]) = base_clip {
        dui::set_clip(cx, cy, cw, ch);
    }

    let mut clip_stack: Vec<([i32; 4], Option<[i32; 5]>)> = Vec::with_capacity(MAX_CLIP_STACK);

    for op in &frame.ops {
        let active_clip = clip_stack.last().map(|c| c.0).or(base_clip);
        let active_rclip = clip_stack.last().and_then(|c| c.1);
        match op {
            DrawCmd::ClipPush { x, y, w, h, radius } => {
                let rect = [*x, *y, *w, *h];
                let eff = match active_clip {
                    Some(prev) => intersect_clip(prev, rect),
                    None => rect,
                };
                let eff_rr = if *radius > 0 {
                    Some([*x, *y, *w, *h, *radius])
                } else {
                    active_rclip
                };
                if clip_stack.len() < MAX_CLIP_STACK {
                    clip_stack.push((eff, eff_rr));
                }
                dui::set_clip(eff[0], eff[1], eff[2], eff[3]);
                if let Some([rx, ry, rw, rh, rr]) = eff_rr {
                    dui::set_clip_rrect(rx, ry, rw, rh, rr);
                } else {
                    dui::clear_clip_rrect();
                }
            }
            DrawCmd::ClipPop => {
                clip_stack.pop();
                if let Some((prev, prev_rr)) = clip_stack.last().copied() {
                    dui::set_clip(prev[0], prev[1], prev[2], prev[3]);
                    if let Some([rx, ry, rw, rh, rr]) = prev_rr {
                        dui::set_clip_rrect(rx, ry, rw, rh, rr);
                    } else {
                        dui::clear_clip_rrect();
                    }
                } else if let Some(base) = base_clip {
                    dui::set_clip(base[0], base[1], base[2], base[3]);
                    dui::clear_clip_rrect();
                } else {
                    dui::clear_clip();
                }
            }
            DrawCmd::Shadow {
                x,
                y,
                w,
                h,
                radius,
                blur,
                dx,
                dy,
                color,
            } => {
                if let Some(c) = active_clip
                    && let Some(b) = op.bounds()
                    && !rects_intersect(b, c)
                {
                    continue;
                }
                dui::shadow(surf, *x, *y, *w, *h, *radius, *blur, *dx, *dy, *color);
            }
            DrawCmd::Rect {
                x,
                y,
                w,
                h,
                radius,
                fill,
            } => {
                if let Some(c) = active_clip
                    && !rects_intersect([*x, *y, *w, *h], c)
                {
                    continue;
                }
                dui::fill_rrect(surf, *x, *y, *w, *h, *radius, *fill);
            }
            DrawCmd::Gradient {
                x,
                y,
                w,
                h,
                radius,
                c0,
                c1,
                horizontal,
            } => {
                if let Some(c) = active_clip
                    && !rects_intersect([*x, *y, *w, *h], c)
                {
                    continue;
                }
                dui::gradient(surf, *x, *y, *w, *h, *radius, *c0, *c1, *horizontal);
            }
            DrawCmd::Border {
                x,
                y,
                w,
                h,
                radius,
                stroke_w,
                stroke,
            } => {
                if let Some(c) = active_clip
                    && !rects_intersect([*x, *y, *w, *h], c)
                {
                    continue;
                }
                dui::stroke_rrect(surf, *x, *y, *w, *h, *radius, (*stroke_w).max(1), *stroke);
            }
            DrawCmd::Text {
                x,
                y,
                text,
                color,
                size,
                bold,
                role,
                ..
            } => {
                if text.is_empty() {
                    continue;
                }
                if let Some(c) = active_clip {
                    if c[2] <= 0 || c[3] <= 0 {
                        continue;
                    }
                    if let Some(b) = op.bounds()
                        && !rects_intersect(b, c)
                    {
                        continue;
                    }
                }
                let role_id = match role {
                    FontRole::Mono => 1,
                    FontRole::Title => 2,
                    FontRole::Ui => 0,
                };
                dui::draw_text(
                    surf,
                    *x,
                    *y,
                    None,
                    None,
                    *color,
                    *size as i32,
                    *bold,
                    0,
                    false,
                    role_id,
                    active_clip,
                    text,
                );
            }
            DrawCmd::Image { id, x, y, w, h } => {
                if let Some(c) = active_clip
                    && !rects_intersect([*x, *y, *w as i32, *h as i32], c)
                {
                    continue;
                }
                if let Some((sw, sh, data)) = images.get_strip(*id) {
                    dui::blit_argb(surf, data, sw, sh, *x, *y, active_clip);
                }
            }
        }
    }

    dui::clear_clip();
}
