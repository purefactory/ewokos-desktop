//! Display-list encoder: walks a [`ViewTree`] in painter's order and emits
//! pixel-accurate vector ops (`shadow`, `rect` fill/gradient/border,
//! `clip_push`/`clip_pop`, `text`, and `image`).

use nsh_core::{Color, FamilyName, Gradient, GradientKind, NodeId, ROOT_ID, TextAlign, ViewKind};
use serde_json::Value;

use crate::{
    nsp,
    raster::{ImageTable, SourceImageCache, fit_to_argb},
    text::{EwokTextEngine, EwokTextLayout},
    tree::{ViewNode, ViewTree},
};

/// Default window clear background when the root view has no opaque fill.
pub const DEFAULT_CLEAR: &str = "#0b0f16";
/// Clear color of a transparent window (`<Window transparent>`).
pub const TRANSPARENT_CLEAR: &str = "#00000000";
/// Hard cap on ops per painted frame.
const MAX_FRAME_OPS: usize = 4096;

/// Output of painting one frame of a [`ViewTree`].
#[derive(Debug, Default)]
pub struct PaintedFrame {
    /// Background clear color (`#rrggbb` or `#rrggbbaa`).
    pub clear: String,
    /// Display list ops rendered directly to shared memory.
    pub ops: Vec<Value>,
}

#[derive(Clone, Copy)]
struct RectI {
    x0: i32,
    y0: i32,
    x1: i32,
    y1: i32,
}

impl RectI {
    fn intersect(self, other: RectI) -> RectI {
        let x0 = self.x0.max(other.x0);
        let y0 = self.y0.max(other.y0);
        let x1 = self.x1.min(other.x1).max(x0);
        let y1 = self.y1.min(other.y1).max(y0);
        RectI { x0, y0, x1, y1 }
    }

    fn is_empty(self) -> bool {
        self.x1 <= self.x0 || self.y1 <= self.y0
    }
}

struct PaintCtx<'a> {
    tree: &'a ViewTree,
    text_engine: &'a EwokTextEngine,
    assets: Option<&'a dyn nsh_engine::Assets>,
    source_images: &'a mut SourceImageCache,
    images: &'a mut ImageTable,
    viewport_w: i32,
    viewport_h: i32,
    ops: Vec<Value>,
}

/// Walks `tree` from [`ROOT_ID`] and produces a display list.
pub fn paint_tree(
    tree: &ViewTree,
    text_engine: &EwokTextEngine,
    assets: Option<&dyn nsh_engine::Assets>,
    source_images: &mut SourceImageCache,
    images: &mut ImageTable,
) -> PaintedFrame {
    let size = (tree.viewport.width.0, tree.viewport.height.0);
    paint_root(tree, ROOT_ID, size, false, text_engine, assets, source_images, images)
}

/// Walks the subtree at `root` (the main tree or a `<Window>` root) into the
/// display list of a `size` surface. A `transparent` surface clears to fully
/// transparent so the desk compositor blends it over what is below.
#[allow(clippy::too_many_arguments)]
pub fn paint_root(
    tree: &ViewTree,
    root: NodeId,
    size: (f32, f32),
    transparent: bool,
    text_engine: &EwokTextEngine,
    assets: Option<&dyn nsh_engine::Assets>,
    source_images: &mut SourceImageCache,
    images: &mut ImageTable,
) -> PaintedFrame {
    let viewport_w = size.0.round().max(1.0) as i32;
    let viewport_h = size.1.round().max(1.0) as i32;

    let clear = if transparent {
        TRANSPARENT_CLEAR.to_owned()
    } else {
        pick_clear_color(tree, root)
    };

    let mut ctx = PaintCtx {
        tree,
        text_engine,
        assets,
        source_images,
        images,
        viewport_w,
        viewport_h,
        ops: Vec::with_capacity(256),
    };

    let full_clip = RectI {
        x0: 0,
        y0: 0,
        x1: viewport_w,
        y1: viewport_h,
    };

    ctx.paint_node(root, 0.0, 0.0, 1.0, full_clip);

    PaintedFrame {
        clear,
        ops: ctx.ops,
    }
}

fn pick_clear_color(tree: &ViewTree, root: NodeId) -> String {
    if let Some(root) = tree.nodes.get(&root) {
        if (root.style.background_color.0 & 0xff) == 0xff {
            return nsp::format_color(root.style.background_color, 1.0);
        }
        if let Some(&first_child) = root.children.first()
            && let Some(child) = tree.nodes.get(&first_child)
            && (child.style.background_color.0 & 0xff) == 0xff
        {
            return nsp::format_color(child.style.background_color, 1.0);
        }
    }
    DEFAULT_CLEAR.to_owned()
}

impl<'a> PaintCtx<'a> {
    fn push_op(&mut self, op: Value) {
        if self.ops.len() < MAX_FRAME_OPS {
            self.ops.push(op);
        }
    }

    fn paint_node(&mut self, id: NodeId, parent_x: f32, parent_y: f32, parent_opacity: f32, clip: RectI) {
        if self.ops.len() >= MAX_FRAME_OPS {
            return;
        }
        let Some(node) = self.tree.nodes.get(&id) else {
            return;
        };
        if node.style.hidden {
            return;
        }
        let opacity = (parent_opacity * node.style.opacity).clamp(0.0, 1.0);
        if opacity <= 0.004 {
            return;
        }

        let (tx, ty) = node.transform_offset();
        let fx = parent_x + node.frame.origin.x.0 + tx;
        let fy = parent_y + node.frame.origin.y.0 + ty;
        let fw = node.frame.size.width.0;
        let fh = node.frame.size.height.0;

        let x = fx.round() as i32;
        let y = fy.round() as i32;
        let w = fw.round() as i32;
        let h = fh.round() as i32;

        let node_box = RectI {
            x0: x,
            y0: y,
            x1: x + w.max(0),
            y1: y + h.max(0),
        };

        // Cull subtrees completely outside the current clip when clipping applies.
        let clips_self = node.style.overflow_hidden
            || node.kind == ViewKind::Scroll
            || node.kind == ViewKind::Input
            || node.style.clip_path().is_some();

        let child_clip = if clips_self {
            let own = if let Some(cp) = node.style.clip_path() {
                let (rect, _) = cp.resolve(node.frame.size);
                RectI {
                    x0: (fx + rect.origin.x.0).round() as i32,
                    y0: (fy + rect.origin.y.0).round() as i32,
                    x1: (fx + rect.origin.x.0 + rect.size.width.0).round() as i32,
                    y1: (fy + rect.origin.y.0 + rect.size.height.0).round() as i32,
                }
            } else {
                node_box
            };
            clip.intersect(own)
        } else {
            clip
        };

        if clips_self && child_clip.is_empty() {
            return;
        }

        let radius = effective_radius(node, w, h);

        // 1. Outer drop shadows (drawn underneath background & outside clip).
        if w > 0
            && h > 0
            && let Some(effects) = node.style.effects.as_deref()
        {
            for sh in effects.box_shadows.iter().rev() {
                if sh.inset || !sh.is_visible() {
                    continue;
                }
                let blur = sh.blur.0.round() as i32;
                let spread = sh.spread.0.round() as i32;
                let dx = sh.offset_x.0.round() as i32;
                let dy = sh.offset_y.0.round() as i32;
                let sw = w + spread * 2;
                let sh_h = h + spread * 2;
                if sw <= 0 || sh_h <= 0 {
                    continue;
                }
                let col = nsp::format_color(sh.color, opacity);
                if blur > 0 {
                    self.push_op(nsp::shadow_op(
                        x - spread,
                        y - spread,
                        sw,
                        sh_h,
                        (radius + spread).max(0),
                        blur,
                        dx,
                        dy,
                        &col,
                    ));
                } else {
                    self.push_op(nsp::rect_op(
                        x - spread + dx,
                        y - spread + dy,
                        sw,
                        sh_h,
                        &col,
                        (radius + spread).max(0),
                    ));
                }
            }
        }

        // 2. Background fill & linear gradients.
        if w > 0 && h > 0 && !node_box.intersect(clip).is_empty() {
            if !node.style.background_color.is_transparent() {
                let fill = nsp::format_color(node.style.background_color, opacity);
                self.push_op(nsp::rect_op(x, y, w, h, &fill, radius));
            }
            if let Some(effects) = node.style.effects.as_deref() {
                for grad in effects.background_images.iter().rev() {
                    self.paint_gradient(x, y, w, h, radius, grad, opacity);
                }
            }
        }

        // 3. Push clip rect for children & inner content if required.
        let pushed_clip = clips_self && !child_clip.is_empty();
        if pushed_clip {
            self.push_op(nsp::clip_push_op(
                child_clip.x0,
                child_clip.y0,
                child_clip.x1 - child_clip.x0,
                child_clip.y1 - child_clip.y0,
            ));
        }

        // 4. Kind-specific content.
        match node.kind {
            ViewKind::Text => self.paint_text(node, fx, fy, opacity, child_clip),
            ViewKind::Input => self.paint_input(node, fx, fy, opacity),
            ViewKind::Image => self.paint_image(node, x, y, w, h, opacity),
            _ => {}
        }

        // 5. Recurse into children (applying scroll offset for Scroll views).
        let (child_ox, child_oy) = if node.kind == ViewKind::Scroll {
            (fx - node.scroll.offset.x.0, fy - node.scroll.offset.y.0)
        } else {
            (fx, fy)
        };
        let children = node.children.clone();
        for child_id in children {
            self.paint_node(child_id, child_ox, child_oy, opacity, child_clip);
        }

        // 6. Scrollbar thumb overlay for Scroll views.
        if node.kind == ViewKind::Scroll && node.scroll.scrollbar_visible && w > 8 && h > 8 {
            self.paint_scrollbar(node, x, y, w, h, opacity);
        }

        // 7. Pop clip rect before drawing borders/outlines so edges stay crisp.
        if pushed_clip {
            self.push_op(nsp::clip_pop_op());
        }

        // 8. Borders (uniform rounded outline or per-side edges).
        if w > 0 && h > 0 && node.style.borders.is_visible() && !node_box.intersect(clip).is_empty()
        {
            self.paint_borders(node, x, y, w, h, radius, opacity);
        }

        // 9. Focus ring / CSS outline.
        let out_w = node.style.outline.width.0.round() as i32;
        if out_w > 0 && !node.style.outline.color.is_transparent() && w > 0 && h > 0 {
            let off = node.style.outline.offset.0.round() as i32;
            let col = nsp::format_color(node.style.outline.color, opacity);
            self.push_op(nsp::border_op(
                x - off - out_w,
                y - off - out_w,
                w + (off + out_w) * 2,
                h + (off + out_w) * 2,
                &col,
                out_w,
                (radius + off + out_w).max(0),
            ));
        }
    }

    #[allow(clippy::too_many_arguments)]
    fn paint_gradient(
        &mut self,
        x: i32,
        y: i32,
        w: i32,
        h: i32,
        radius: i32,
        grad: &Gradient,
        opacity: f32,
    ) {
        if grad.stops.len() < 2 {
            return;
        }
        let first = grad.stops.first().unwrap().color;
        let last = grad.stops.last().unwrap().color;
        let (c0, c1, horizontal) = match grad.kind {
            GradientKind::Linear { angle } => {
                // CSS angles: 0 deg = bottom->top, 90 deg = left->right,
                // 180 deg = top->bottom, 270 deg = right->left.
                let deg = angle.0.to_degrees().rem_euclid(360.0);
                if (45.0..135.0).contains(&deg) {
                    (first, last, true)
                } else if (225.0..315.0).contains(&deg) {
                    (last, first, true)
                } else if !(135.0..225.0).contains(&deg) {
                    (last, first, false)
                } else {
                    (first, last, false)
                }
            }
            GradientKind::LinearCorner { right, bottom } => {
                if w >= h {
                    if right {
                        (first, last, true)
                    } else {
                        (last, first, true)
                    }
                } else if bottom {
                    (first, last, false)
                } else {
                    (last, first, false)
                }
            }
            _ => (first, last, false),
        };
        let fill = nsp::format_color(c0, opacity);
        let fill_to = nsp::format_color(c1, opacity);
        self.push_op(nsp::gradient_op(x, y, w, h, &fill, &fill_to, horizontal, radius));
    }

    fn paint_borders(
        &mut self,
        node: &ViewNode,
        x: i32,
        y: i32,
        w: i32,
        h: i32,
        radius: i32,
        opacity: f32,
    ) {
        let borders = &node.style.borders;
        if let Some((bw, col)) = borders.uniform() {
            let t = bw.0.round() as i32;
            if t > 0 && !col.is_transparent() {
                let s = nsp::format_color(col, opacity);
                self.push_op(nsp::border_op(x, y, w, h, &s, t, radius));
            }
            return;
        }
        // Per-side borders (e.g. hairline dividers, sidebar borders, tab underlines).
        let sides = [
            (borders.widths.top.0.round() as i32, borders.colors[0]),
            (borders.widths.right.0.round() as i32, borders.colors[1]),
            (borders.widths.bottom.0.round() as i32, borders.colors[2]),
            (borders.widths.left.0.round() as i32, borders.colors[3]),
        ];
        if sides[0].0 > 0 && !sides[0].1.is_transparent() {
            let c = nsp::format_color(sides[0].1, opacity);
            self.push_op(nsp::rect_op(x, y, w, sides[0].0, &c, 0));
        }
        if sides[1].0 > 0 && !sides[1].1.is_transparent() {
            let c = nsp::format_color(sides[1].1, opacity);
            self.push_op(nsp::rect_op(x + w - sides[1].0, y, sides[1].0, h, &c, 0));
        }
        if sides[2].0 > 0 && !sides[2].1.is_transparent() {
            let c = nsp::format_color(sides[2].1, opacity);
            self.push_op(nsp::rect_op(x, y + h - sides[2].0, w, sides[2].0, &c, 0));
        }
        if sides[3].0 > 0 && !sides[3].1.is_transparent() {
            let c = nsp::format_color(sides[3].1, opacity);
            self.push_op(nsp::rect_op(x, y, sides[3].0, h, &c, 0));
        }
    }

    fn paint_text(&mut self, node: &ViewNode, fx: f32, fy: f32, opacity: f32, clip: RectI) {
        let Some((_, layout, content)) = &node.text else {
            return;
        };
        let Some(laid) = layout.downcast::<EwokTextLayout>() else {
            return;
        };
        let base_x = fx + content.origin.x.0;
        let base_y = fy + content.origin.y.0;

        for line in &laid.lines {
            let ly = (base_y + line.y).round() as i32;
            let lh = line.height.round() as i32;
            if ly + lh < clip.y0 || ly > clip.y1 {
                continue;
            }
            for run in &line.runs {
                if run.style.hidden || run.text.is_empty() {
                    continue;
                }
                let rx = (base_x + run.x).round() as i32;
                let rw = run.width.ceil() as i32;
                let px = run.style.font_size.0.round().clamp(8.0, 128.0) as u32;
                let run_m = self.text_engine.vertical_metrics(px as f32);
                // Align every run on the line to the line's shared CSS half-leading
                // baseline; libdui places the glyph baseline at `glyph_y + ascent`.
                let baseline_y = base_y + line.y + line.baseline - run.style.baseline_shift.0;
                let glyph_y = (baseline_y - run_m.ascent).round() as i32;

                // Optional inline span background pill.
                if let Some(bg) = run.style.background
                    && !bg.color.is_transparent()
                    && rw > 0
                {
                    let bg_col = nsp::format_color(bg.color, opacity);
                    let r = bg.radius.0.round() as i32;
                    self.push_op(nsp::rect_op(rx, ly, rw, lh.max(px as i32), &bg_col, r));
                }

                if !run.style.color.is_transparent() {
                    let col = nsp::format_color(run.style.color, opacity);
                    let bold = run.style.font_weight >= 600;
                    let role = if run.style.font_family.is_some_and(|ff| {
                        nsh_core::font_families(&ff.name())
                            .any(|f| matches!(f, FamilyName::Monospace))
                    }) {
                        Some("mono")
                    } else {
                        None
                    };
                    self.push_op(nsp::text_op(rx, glyph_y, &run.text, px, &col, bold, role));
                }

                // Underline / strikethrough decorations.
                if run.style.decoration.underline && rw > 0 {
                    let dcol = nsp::format_color(
                        run.style.decoration_color.unwrap_or(run.style.color),
                        opacity,
                    );
                    let thick = run
                        .style
                        .decoration_thickness
                        .map_or(1, |t| t.0.round().max(1.0) as i32);
                    self.push_op(nsp::rect_op(
                        rx,
                        (baseline_y + 2.0).round() as i32,
                        rw,
                        thick,
                        &dcol,
                        0,
                    ));
                }
                if run.style.decoration.line_through && rw > 0 {
                    let dcol = nsp::format_color(
                        run.style.decoration_color.unwrap_or(run.style.color),
                        opacity,
                    );
                    let thick = run
                        .style
                        .decoration_thickness
                        .map_or(1, |t| t.0.round().max(1.0) as i32);
                    self.push_op(nsp::rect_op(
                        rx,
                        (baseline_y - run_m.x_height * 0.5).round() as i32,
                        rw,
                        thick,
                        &dcol,
                        0,
                    ));
                }
            }
        }
    }

    fn paint_input(&mut self, node: &ViewNode, fx: f32, fy: f32, opacity: f32) {
        let Some(cfg) = &node.input.config else {
            return;
        };
        let box_x = fx + node.input.content.origin.x.0;
        let box_y = fy + node.input.content.origin.y.0;
        let box_w = if node.input.content.size.width.0 > 0.0 {
            node.input.content.size.width.0
        } else {
            (node.frame.size.width.0 - 16.0).max(1.0)
        };
        let box_h = if node.input.content.size.height.0 > 0.0 {
            node.input.content.size.height.0
        } else {
            node.frame.size.height.0.max(16.0)
        };

        let px = cfg.style.font_size.0.round().clamp(8.0, 128.0) as u32;
        let is_empty = node.input.value.is_empty();
        let display: String = if is_empty {
            cfg.placeholder.clone()
        } else if cfg.secure {
            "•".repeat(node.input.value.chars().count())
        } else {
            node.input.value.clone()
        };

        let color = if is_empty {
            cfg.placeholder_color
                .unwrap_or(Color::rgba(0x7c, 0x89, 0x9b, 0xff))
        } else {
            cfg.style.color
        };

        let m = self.text_engine.vertical_metrics(px as f32);
        let face_h = m.ascent + m.descent;
        let ty = (box_y + (box_h - face_h) * 0.5).round() as i32;
        let text_w = self.text_engine.measure_plain(&display, px as f32);
        let tx = match cfg.align {
            TextAlign::Center => box_x + ((box_w - text_w) * 0.5).max(0.0),
            TextAlign::Right => box_x + (box_w - text_w).max(0.0),
            _ => box_x,
        };

        let is_focused = self.tree.focused == Some(node.id);
        let sel_top = ty + (m.ascent - m.cap_height - 3.0).round() as i32;
        let sel_h = (m.cap_height + 6.0).round().max(14.0) as i32;

        // Draw selection highlight behind text when focused and a range is selected.
        if is_focused && !is_empty && let Some((start, end)) = node.input.selection_range() {
            let prefix = if cfg.secure {
                "•".repeat(node.input.value[..start].chars().count())
            } else {
                node.input.value[..start].to_owned()
            };
            let selected = if cfg.secure {
                "•".repeat(node.input.value[start..end].chars().count())
            } else {
                node.input.value[start..end].to_owned()
            };
            let sx = (tx + self.text_engine.measure_plain(&prefix, px as f32)).round() as i32;
            let sw = self.text_engine.measure_plain(&selected, px as f32).round().max(2.0) as i32;
            let sel_col = nsp::format_color(Color::rgba(0x0a, 0x84, 0xff, 0x66), opacity);
            self.push_op(nsp::rect_op(sx, sel_top, sw, sel_h, &sel_col, 3));
        }

        if !display.is_empty() && !color.is_transparent() {
            let col_s = nsp::format_color(color, opacity);
            let bold = cfg.style.font_weight >= 600;
            self.push_op(nsp::text_op(
                tx.round() as i32,
                ty,
                &display,
                px,
                &col_s,
                bold,
                None,
            ));
        }

        // Draw crisp caret when focused (hide caret while a range is selected).
        if is_focused && !cfg.caret_hidden && node.input.selection_range().is_none() {
            let before_caret = if cfg.secure {
                let n = node.input.value[..node.input.caret.min(node.input.value.len())]
                    .chars()
                    .count();
                "•".repeat(n)
            } else {
                node.input.value[..node.input.caret.min(node.input.value.len())].to_owned()
            };
            let caret_offset = self.text_engine.measure_plain(&before_caret, px as f32);
            let cx = (tx + caret_offset).round() as i32;
            let caret_col = nsp::format_color(
                cfg.caret_color.unwrap_or(Color::rgba(0x4f, 0x8c, 0xff, 0xff)),
                opacity,
            );
            let caret_top = ty + (m.ascent - m.cap_height - 2.0).round() as i32;
            let caret_h = (m.cap_height + 4.0).round().max(12.0) as i32;
            self.push_op(nsp::rect_op(cx, caret_top, 2, caret_h, &caret_col, 1));
        }
    }

    fn paint_image(&mut self, node: &ViewNode, x: i32, y: i32, w: i32, h: i32, opacity: f32) {
        if w <= 0 || h <= 0 {
            return;
        }
        let Some(img_node) = &node.image else {
            return;
        };
        let target_px = (w.max(h) as u32).clamp(32, 2048);
        let Some(decoded) =
            self.source_images
                .resolve(&img_node.source, self.assets, target_px)
        else {
            return;
        };
        let argb = fit_to_argb(
            &decoded,
            w as u32,
            h as u32,
            img_node.resize_mode,
            img_node.options.position,
            node.style.tint_color,
            opacity,
        );
        self.images.emit_argb(
            x,
            y,
            w as u32,
            h as u32,
            &argb,
            self.viewport_w,
            self.viewport_h,
            &mut self.ops,
        );
    }

    fn paint_scrollbar(&mut self, node: &ViewNode, x: i32, y: i32, w: i32, h: i32, opacity: f32) {
        let thumb_col = nsp::format_color(Color::rgba(0x94, 0xa3, 0xb8, 0x66), opacity);
        if node.scroll.horizontal {
            let cw = node.scroll.content_size.width.0;
            let vw = node.frame.size.width.0;
            if cw <= vw + 1.0 {
                return;
            }
            let track = (w - 8).max(16) as f32;
            let thumb_w = ((vw / cw) * track).clamp(24.0, track);
            let max_off = (cw - vw).max(1.0);
            let thumb_x = x + 4 + ((node.scroll.offset.x.0 / max_off) * (track - thumb_w)).round() as i32;
            self.push_op(nsp::rect_op(thumb_x, y + h - 7, thumb_w.round() as i32, 4, &thumb_col, 2));
        } else {
            let ch = node.scroll.content_size.height.0;
            let vh = node.frame.size.height.0;
            if ch <= vh + 1.0 {
                return;
            }
            let track = (h - 8).max(16) as f32;
            let thumb_h = ((vh / ch) * track).clamp(24.0, track);
            let max_off = (ch - vh).max(1.0);
            let thumb_y = y + 4 + ((node.scroll.offset.y.0 / max_off) * (track - thumb_h)).round() as i32;
            self.push_op(nsp::rect_op(x + w - 7, thumb_y, 4, thumb_h.round() as i32, &thumb_col, 2));
        }
    }
}

fn effective_radius(node: &ViewNode, w: i32, h: i32) -> i32 {
    let radii = node.style.radii().fit(node.frame.size);
    let r = radii
        .top_left
        .0
        .max(radii.top_right.0)
        .max(radii.bottom_right.0)
        .max(radii.bottom_left.0);
    let max_r = (w.min(h) / 2).max(0);
    (r.round() as i32).clamp(0, max_r)
}
