//! Display-list encoder: walks a [`ViewTree`] in painter's order and emits
//! compact, strongly-typed pixel vector commands (`Shadow`, `Rect`, `Gradient`,
//! `Border`, `ClipPush`/`ClipPop`, `Text`, and `Image`) with native `0xAARRGGBB`
//! colors — zero JSON or hex-string allocation per frame.

use std::hash::{Hash, Hasher};
use std::sync::Arc;

use nsh_core::{Color, FamilyName, Gradient, GradientKind, NodeId, ROOT_ID, TextAlign, ViewKind};

use crate::{
    nsp,
    raster::{ImageTable, SourceImageCache},
    text::{EwokTextEngine, EwokTextLayout},
    tree::{ViewNode, ViewTree},
};

/// Default window clear color (`#0b0f16` in native `0xAARRGGBB`).
pub const DEFAULT_CLEAR_ARGB: u32 = 0xFF0B_0F16;
/// Clear color of a transparent window (`<Window transparent>`).
pub const TRANSPARENT_CLEAR_ARGB: u32 = 0x0000_0000;
/// Hard cap on ops per painted frame.
pub const MAX_FRAME_OPS: usize = 4096;

/// Font family role selector matching `libdui` (`DUI_FONT_ROLE_*`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum FontRole {
    /// Default proportional UI face.
    Ui = 0,
    /// Monospace / code face.
    Mono = 1,
    /// Window title / display face.
    Title = 2,
}

/// Compact, strongly-typed display-list command emitted by [`paint_root`] and
/// rendered directly into `deskd` shared-memory surfaces.
///
/// All colors use native EwokOS `0xAARRGGBB` byte order.
#[derive(Debug, Clone, PartialEq, Eq, Hash)]
pub enum DrawCmd {
    /// Push a clip rectangle (optionally rounded when `radius > 0`) onto the renderer's clip stack.
    ClipPush {
        /// Left coordinate in surface pixels.
        x: i32,
        /// Top coordinate in surface pixels.
        y: i32,
        /// Clip width in pixels.
        w: i32,
        /// Clip height in pixels.
        h: i32,
        /// Corner radius in pixels (`0` for sharp rectangular clip).
        radius: i32,
    },
    /// Pop the most recently pushed clip rectangle.
    ClipPop,
    /// Filled rounded (or sharp when `radius == 0`) rectangle.
    Rect {
        /// Left coordinate.
        x: i32,
        /// Top coordinate.
        y: i32,
        /// Width in pixels.
        w: i32,
        /// Height in pixels.
        h: i32,
        /// Fill color (`0xAARRGGBB`).
        fill: u32,
        /// Corner radius in pixels.
        radius: i32,
    },
    /// Two-stop linear gradient rounded rectangle.
    Gradient {
        /// Left coordinate.
        x: i32,
        /// Top coordinate.
        y: i32,
        /// Width in pixels.
        w: i32,
        /// Height in pixels.
        h: i32,
        /// Start color (`0xAARRGGBB`).
        c0: u32,
        /// End color (`0xAARRGGBB`).
        c1: u32,
        /// `true` for left-to-right, `false` for top-to-bottom.
        horizontal: bool,
        /// Corner radius in pixels.
        radius: i32,
    },
    /// Rounded rectangle outline / border stroke.
    Border {
        /// Left coordinate.
        x: i32,
        /// Top coordinate.
        y: i32,
        /// Width in pixels.
        w: i32,
        /// Height in pixels.
        h: i32,
        /// Stroke color (`0xAARRGGBB`).
        stroke: u32,
        /// Stroke thickness in pixels (`>= 1`).
        stroke_w: i32,
        /// Corner radius in pixels.
        radius: i32,
    },
    /// Soft Gaussian drop shadow under a rounded rectangle.
    Shadow {
        /// Cast-box left coordinate.
        x: i32,
        /// Cast-box top coordinate.
        y: i32,
        /// Cast-box width in pixels.
        w: i32,
        /// Cast-box height in pixels.
        h: i32,
        /// Cast-box corner radius in pixels.
        radius: i32,
        /// Blur radius in pixels (`>= 1`).
        blur: i32,
        /// Horizontal shadow offset in pixels.
        dx: i32,
        /// Vertical shadow offset in pixels.
        dy: i32,
        /// Shadow color (`0xAARRGGBB`).
        color: u32,
    },
    /// Pixel-positioned styled text run.
    Text {
        /// Left pen origin in pixels.
        x: i32,
        /// Top glyph-box origin in pixels.
        y: i32,
        /// Conservative laid-out bounding width in pixels.
        w: i32,
        /// Conservative laid-out bounding height in pixels.
        h: i32,
        /// UTF-8 text content.
        text: Arc<str>,
        /// Font size in physical pixels (`8..=128`).
        size: u32,
        /// Foreground color (`0xAARRGGBB`).
        color: u32,
        /// Semibold/bold synthesis flag.
        bold: bool,
        /// Font family role.
        role: FontRole,
    },
    /// Interned ARGB bitmap strip drawn 1:1 at `(x, y)`.
    Image {
        /// Content-addressed strip id in [`ImageTable`].
        id: u32,
        /// Destination left coordinate.
        x: i32,
        /// Destination top coordinate.
        y: i32,
        /// Strip width in pixels.
        w: u32,
        /// Strip height in pixels.
        h: u32,
    },
}

impl DrawCmd {
    /// Returns the conservative pixel bounding box `[x, y, w, h]` of a drawing
    /// command, or `None` for non-drawing stack commands (`ClipPush`/`ClipPop`).
    #[inline]
    pub fn bounds(&self) -> Option<[i32; 4]> {
        match *self {
            DrawCmd::ClipPush { .. } | DrawCmd::ClipPop => None,
            DrawCmd::Rect { x, y, w, h, .. } | DrawCmd::Gradient { x, y, w, h, .. } => {
                (w > 0 && h > 0).then_some([x - 1, y - 1, w + 2, h + 2])
            }
            DrawCmd::Border {
                x, y, w, h, stroke_w, ..
            } => {
                let pad = stroke_w.max(1) + 1;
                (w > 0 && h > 0).then_some([x - pad, y - pad, w + pad * 2, h + pad * 2])
            }
            DrawCmd::Shadow {
                x, y, w, h, blur, dx, dy, ..
            } => {
                let b = blur.max(1) + 2;
                (w > 0 && h > 0).then_some([x + dx - b, y + dy - b, w + b * 2, h + b * 2])
            }
            DrawCmd::Text { x, y, w, h, size, .. } => {
                // Include generous overhang margin for italic/bold/ascender/descender tails.
                let pad_x = 4;
                let pad_y = (size as i32 / 4).max(4);
                let bw = w.max(size as i32) + pad_x * 2;
                let bh = h.max(size as i32 + pad_y) + pad_y * 2;
                Some([x - pad_x, y - pad_y, bw, bh])
            }
            DrawCmd::Image { x, y, w, h, .. } => {
                (w > 0 && h > 0).then_some([x, y, w as i32, h as i32])
            }
        }
    }
}

/// Fast non-cryptographic 64-bit FNV-1a hasher for O(1) frame fingerprinting.
struct Fnv64Hasher(u64);

impl Default for Fnv64Hasher {
    #[inline]
    fn default() -> Self {
        Self(0xcbf2_9ce4_8422_2325)
    }
}

impl Hasher for Fnv64Hasher {
    #[inline]
    fn finish(&self) -> u64 {
        self.0
    }

    #[inline]
    fn write(&mut self, bytes: &[u8]) {
        let mut h = self.0;
        for &b in bytes {
            h ^= u64::from(b);
            h = h.wrapping_mul(0x0100_0000_01b3);
        }
        self.0 = h;
    }
}

/// Output of painting one frame of a [`ViewTree`].
#[derive(Debug, Default)]
pub struct PaintedFrame {
    /// Background clear color in native `0xAARRGGBB`.
    pub clear: u32,
    /// Strongly-typed display-list commands rendered directly to shared memory.
    pub ops: Vec<DrawCmd>,
    /// Fast 64-bit content fingerprint for O(1) frame equality rejection.
    pub hash: u64,
}

impl PaintedFrame {
    /// Returns `true` if `self` and `other` produce identical pixels.
    #[inline]
    pub fn content_eq(&self, other: &Self) -> bool {
        self.hash == other.hash && self.clear == other.clear && self.ops == other.ops
    }

    /// Appends every [`ImageTable`] strip id referenced by this frame into `out`.
    pub fn collect_image_ids(&self, out: &mut std::collections::HashSet<u32>) {
        for cmd in &self.ops {
            if let DrawCmd::Image { id, .. } = cmd {
                out.insert(*id);
            }
        }
    }

    /// Computes a conservative pixel dirty rectangle `[x, y, w, h]` covering
    /// every pixel whose visual output differs between `prev` and `self`.
    ///
    /// Returns `None` when the two frames are identical (or all differences fall
    /// completely outside the viewport).
    pub fn compute_dirty_rect(
        &self,
        prev: &PaintedFrame,
        viewport_w: i32,
        viewport_h: i32,
    ) -> Option<[i32; 4]> {
        if viewport_w <= 0 || viewport_h <= 0 {
            return None;
        }
        if self.content_eq(prev) {
            return None;
        }
        let full = RectI {
            x0: 0,
            y0: 0,
            x1: viewport_w,
            y1: viewport_h,
        };
        if self.clear != prev.clear {
            return Some([0, 0, viewport_w, viewport_h]);
        }

        let a = &prev.ops;
        let b = &self.ops;
        let min_len = a.len().min(b.len());

        // Longest common prefix & suffix (handles typical localized UI updates in O(N)).
        let mut prefix = 0usize;
        while prefix < min_len && a[prefix] == b[prefix] {
            prefix += 1;
        }
        let mut suffix = 0usize;
        while prefix + suffix < min_len && a[a.len() - 1 - suffix] == b[b.len() - 1 - suffix] {
            suffix += 1;
        }

        let mut dirty: Option<RectI> = None;
        let mut union_rect = |r: RectI| {
            let clipped = r.intersect(full);
            if clipped.is_empty() {
                return;
            }
            dirty = Some(match dirty {
                Some(cur) => RectI {
                    x0: cur.x0.min(clipped.x0),
                    y0: cur.y0.min(clipped.y0),
                    x1: cur.x1.max(clipped.x1),
                    y1: cur.y1.max(clipped.y1),
                },
                None => clipped,
            });
        };

        let mut clip_a = Vec::with_capacity(8);
        let mut clip_b = Vec::with_capacity(8);
        let mut clip_a_changed = false;
        let mut clip_b_changed = false;

        let end_a = a.len() - suffix;
        for (idx, cmd) in a[..end_a].iter().enumerate() {
            match *cmd {
                DrawCmd::ClipPush { x, y, w, h, .. } => {
                    let r = RectI {
                        x0: x,
                        y0: y,
                        x1: x + w.max(0),
                        y1: y + h.max(0),
                    };
                    let eff = clip_a.last().copied().unwrap_or(full).intersect(r);
                    clip_a.push(eff);
                    if idx >= prefix {
                        clip_a_changed = true;
                        union_rect(eff);
                    }
                }
                DrawCmd::ClipPop => {
                    if let Some(popped) = clip_a.pop()
                        && idx >= prefix
                    {
                        clip_a_changed = true;
                        union_rect(popped);
                    }
                }
                _ if idx >= prefix => {
                    if let Some([x, y, w, h]) = cmd.bounds() {
                        let active = clip_a.last().copied().unwrap_or(full);
                        union_rect(
                            RectI {
                                x0: x,
                                y0: y,
                                x1: x + w,
                                y1: y + h,
                            }
                            .intersect(active),
                        );
                    }
                }
                _ => {}
            }
        }

        let end_b = b.len() - suffix;
        for (idx, cmd) in b[..end_b].iter().enumerate() {
            match *cmd {
                DrawCmd::ClipPush { x, y, w, h, .. } => {
                    let r = RectI {
                        x0: x,
                        y0: y,
                        x1: x + w.max(0),
                        y1: y + h.max(0),
                    };
                    let eff = clip_b.last().copied().unwrap_or(full).intersect(r);
                    clip_b.push(eff);
                    if idx >= prefix {
                        clip_b_changed = true;
                        union_rect(eff);
                    }
                }
                DrawCmd::ClipPop => {
                    if let Some(popped) = clip_b.pop()
                        && idx >= prefix
                    {
                        clip_b_changed = true;
                        union_rect(popped);
                    }
                }
                _ if idx >= prefix => {
                    if let Some([x, y, w, h]) = cmd.bounds() {
                        let active = clip_b.last().copied().unwrap_or(full);
                        union_rect(
                            RectI {
                                x0: x,
                                y0: y,
                                x1: x + w,
                                y1: y + h,
                            }
                            .intersect(active),
                        );
                    }
                }
                _ => {}
            }
        }

        // If the clip stack diverged at the suffix boundary, fall back safely to full viewport.
        if (clip_a_changed || clip_b_changed) && clip_a != clip_b {
            return Some([0, 0, viewport_w, viewport_h]);
        }

        dirty.map(|r| [r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0])
    }

    /// Derives the largest guaranteed-opaque rectangle `[x, y, w, h]` in surface
    /// coordinates from the actual display list.
    ///
    /// Used by `<Window transparent>` apps so `deskd` can accurately detect
    /// full-window occlusion and reclaim background SHM under opaque themes
    /// (Dark/Light/Midnight/Emerald/AR) while keeping translucent glass or
    /// portal themes (`alpha < 0xFF`) non-occluding.
    pub fn compute_opaque_rect(&self, viewport_w: i32, viewport_h: i32) -> Option<[i32; 4]> {
        if viewport_w <= 0 || viewport_h <= 0 {
            return None;
        }
        if (self.clear >> 24) == 0xFF {
            return Some([0, 0, viewport_w, viewport_h]);
        }

        let full = RectI {
            x0: 0,
            y0: 0,
            x1: viewport_w,
            y1: viewport_h,
        };
        let min_area = ((viewport_w as i64) * (viewport_h as i64)) / 4;
        let mut best: Option<(i64, [i32; 4])> = None;
        let mut clip_stack: Vec<(RectI, bool)> = Vec::new();

        for op in &self.ops {
            match *op {
                DrawCmd::ClipPush { x, y, w, h, radius } => {
                    let prev = clip_stack.last().copied().unwrap_or((full, false));
                    let next = prev.0.intersect(RectI {
                        x0: x,
                        y0: y,
                        x1: x + w.max(0),
                        y1: y + h.max(0),
                    });
                    clip_stack.push((next, prev.1 || radius > 0));
                }
                DrawCmd::ClipPop => {
                    clip_stack.pop();
                }
                DrawCmd::Rect {
                    x,
                    y,
                    w,
                    h,
                    fill,
                    radius,
                } if (fill >> 24) == 0xFF && w > 0 && h > 0 => {
                    let (clip, has_rclip) = clip_stack.last().copied().unwrap_or((full, false));
                    if has_rclip {
                        continue;
                    }
                    let inset = if radius > 0 {
                        radius.min(w / 2).min(h / 2)
                    } else {
                        0
                    };
                    let rect = RectI {
                        x0: x,
                        y0: y + inset,
                        x1: x + w,
                        y1: y + h - inset,
                    }
                    .intersect(clip);
                    if rect.is_empty() {
                        continue;
                    }
                    let rw = rect.x1 - rect.x0;
                    let rh = rect.y1 - rect.y0;
                    if rect.x0 == 0 && rect.y0 == 0 && rw == viewport_w && rh == viewport_h {
                        return Some([0, 0, viewport_w, viewport_h]);
                    }
                    let area = (rw as i64) * (rh as i64);
                    if area >= min_area && best.is_none_or(|(ba, _)| area > ba) {
                        best = Some((area, [rect.x0, rect.y0, rw, rh]));
                    }
                }
                DrawCmd::Gradient {
                    x,
                    y,
                    w,
                    h,
                    c0,
                    c1,
                    radius,
                    ..
                } if (c0 >> 24) == 0xFF && (c1 >> 24) == 0xFF && w > 0 && h > 0 => {
                    let (clip, has_rclip) = clip_stack.last().copied().unwrap_or((full, false));
                    if has_rclip {
                        continue;
                    }
                    let inset = if radius > 0 {
                        radius.min(w / 2).min(h / 2)
                    } else {
                        0
                    };
                    let rect = RectI {
                        x0: x,
                        y0: y + inset,
                        x1: x + w,
                        y1: y + h - inset,
                    }
                    .intersect(clip);
                    if rect.is_empty() {
                        continue;
                    }
                    let rw = rect.x1 - rect.x0;
                    let rh = rect.y1 - rect.y0;
                    if rect.x0 == 0 && rect.y0 == 0 && rw == viewport_w && rh == viewport_h {
                        return Some([0, 0, viewport_w, viewport_h]);
                    }
                    let area = (rw as i64) * (rh as i64);
                    if area >= min_area && best.is_none_or(|(ba, _)| area > ba) {
                        best = Some((area, [rect.x0, rect.y0, rw, rh]));
                    }
                }
                _ => {}
            }
        }
        best.map(|(_, r)| r)
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
struct RectI {
    x0: i32,
    y0: i32,
    x1: i32,
    y1: i32,
}

impl RectI {
    #[inline]
    fn intersect(self, other: RectI) -> RectI {
        let x0 = self.x0.max(other.x0);
        let y0 = self.y0.max(other.y0);
        let x1 = self.x1.min(other.x1).max(x0);
        let y1 = self.y1.min(other.y1).max(y0);
        RectI { x0, y0, x1, y1 }
    }

    #[inline]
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
    ops: Vec<DrawCmd>,
}

/// Walks `tree` from [`ROOT_ID`] and produces a strongly-typed display list.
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

    let own_frame = images.frame_epoch() == 0;
    if own_frame {
        images.begin_frame();
    }

    let clear = if transparent {
        TRANSPARENT_CLEAR_ARGB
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
    if own_frame {
        ctx.images.end_frame();
    }

    let mut hasher = Fnv64Hasher::default();
    clear.hash(&mut hasher);
    ctx.ops.len().hash(&mut hasher);
    for op in &ctx.ops {
        op.hash(&mut hasher);
    }

    PaintedFrame {
        clear,
        ops: ctx.ops,
        hash: hasher.finish(),
    }
}

fn pick_clear_color(tree: &ViewTree, root: NodeId) -> u32 {
    if let Some(root) = tree.nodes.get(&root) {
        if (root.style.background_color.0 & 0xff) == 0xff {
            return nsp::color_to_argb(root.style.background_color, 1.0);
        }
        if let Some(&first_child) = root.children.first()
            && let Some(child) = tree.nodes.get(&first_child)
            && (child.style.background_color.0 & 0xff) == 0xff
        {
            return nsp::color_to_argb(child.style.background_color, 1.0);
        }
    }
    DEFAULT_CLEAR_ARGB
}

impl<'a> PaintCtx<'a> {
    #[inline]
    fn push_op(&mut self, op: DrawCmd) {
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

        let radius = effective_radius(node, w, h);

        // Cull subtrees completely outside the current clip when clipping applies.
        let clips_self = node.style.overflow_hidden
            || node.kind == ViewKind::Scroll
            || node.kind == ViewKind::Input
            || node.style.clip_path().is_some()
            || (node.kind == ViewKind::Image && radius > 0);

        let (own_clip_rect, clip_radius) = if let Some(cp) = node.style.clip_path() {
            let (rect, _) = cp.resolve(node.frame.size);
            (
                RectI {
                    x0: (fx + rect.origin.x.0).round() as i32,
                    y0: (fy + rect.origin.y.0).round() as i32,
                    x1: (fx + rect.origin.x.0 + rect.size.width.0).round() as i32,
                    y1: (fy + rect.origin.y.0 + rect.size.height.0).round() as i32,
                },
                0,
            )
        } else {
            (node_box, radius)
        };

        let child_clip = if clips_self {
            clip.intersect(own_clip_rect)
        } else {
            clip
        };

        if clips_self && child_clip.is_empty() {
            return;
        }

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
                let col = nsp::color_to_argb(sh.color, opacity);
                if (col >> 24) == 0 {
                    continue;
                }
                if blur > 0 {
                    self.push_op(DrawCmd::Shadow {
                        x: x - spread,
                        y: y - spread,
                        w: sw,
                        h: sh_h,
                        radius: (radius + spread).max(0),
                        blur: blur.max(1),
                        dx,
                        dy,
                        color: col,
                    });
                } else {
                    self.push_op(DrawCmd::Rect {
                        x: x - spread + dx,
                        y: y - spread + dy,
                        w: sw,
                        h: sh_h,
                        fill: col,
                        radius: (radius + spread).max(0),
                    });
                }
            }
        }

        // 2. Background fill & linear gradients.
        if w > 0 && h > 0 && !node_box.intersect(clip).is_empty() {
            if !node.style.background_color.is_transparent() {
                let fill = nsp::color_to_argb(node.style.background_color, opacity);
                if (fill >> 24) != 0 {
                    self.push_op(DrawCmd::Rect { x, y, w, h, fill, radius });
                }
            }
            if let Some(effects) = node.style.effects.as_deref() {
                for grad in effects.background_images.iter().rev() {
                    self.paint_gradient(x, y, w, h, radius, grad, opacity);
                }
            }
        }

        // 3. Push clip rect (with rounded corners when `clip_radius > 0`) for children & inner content.
        let pushed_clip = clips_self && !child_clip.is_empty();
        if pushed_clip {
            self.push_op(DrawCmd::ClipPush {
                x: own_clip_rect.x0,
                y: own_clip_rect.y0,
                w: own_clip_rect.x1 - own_clip_rect.x0,
                h: own_clip_rect.y1 - own_clip_rect.y0,
                radius: clip_radius,
            });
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
        for &child_id in &node.children {
            self.paint_node(child_id, child_ox, child_oy, opacity, child_clip);
        }

        // 6. macOS-style overlay scrollbar thumb (hidden by default at rest,
        //    shown only while actively scrolled by the user).
        if node.kind == ViewKind::Scroll
            && node.scroll.scrollbar_visible
            && node.scroll.scrollbar_hide_at.is_some()
            && w > 8
            && h > 8
        {
            self.paint_scrollbar(node, x, y, w, h, opacity);
        }

        // 7. Pop clip rect before drawing borders/outlines so edges stay crisp.
        if pushed_clip {
            self.push_op(DrawCmd::ClipPop);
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
            let col = nsp::color_to_argb(node.style.outline.color, opacity);
            if (col >> 24) != 0 {
                self.push_op(DrawCmd::Border {
                    x: x - off - out_w,
                    y: y - off - out_w,
                    w: w + (off + out_w) * 2,
                    h: h + (off + out_w) * 2,
                    stroke: col,
                    stroke_w: out_w.max(1),
                    radius: (radius + off + out_w).max(0),
                });
            }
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
                    if right { (first, last, true) } else { (last, first, true) }
                } else if bottom {
                    (first, last, false)
                } else {
                    (last, first, false)
                }
            }
            _ => (first, last, false),
        };
        self.push_op(DrawCmd::Gradient {
            x,
            y,
            w,
            h,
            c0: nsp::color_to_argb(c0, opacity),
            c1: nsp::color_to_argb(c1, opacity),
            horizontal,
            radius,
        });
    }

    #[allow(clippy::too_many_arguments)]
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
                let stroke = nsp::color_to_argb(col, opacity);
                if (stroke >> 24) != 0 {
                    self.push_op(DrawCmd::Border {
                        x,
                        y,
                        w,
                        h,
                        stroke,
                        stroke_w: t.max(1),
                        radius,
                    });
                }
            }
            return;
        }
        let sides = [
            (borders.widths.top.0.round() as i32, borders.colors[0]),
            (borders.widths.right.0.round() as i32, borders.colors[1]),
            (borders.widths.bottom.0.round() as i32, borders.colors[2]),
            (borders.widths.left.0.round() as i32, borders.colors[3]),
        ];
        if sides[0].0 > 0 && !sides[0].1.is_transparent() {
            let fill = nsp::color_to_argb(sides[0].1, opacity);
            self.push_op(DrawCmd::Rect { x, y, w, h: sides[0].0, fill, radius: 0 });
        }
        if sides[1].0 > 0 && !sides[1].1.is_transparent() {
            let fill = nsp::color_to_argb(sides[1].1, opacity);
            self.push_op(DrawCmd::Rect { x: x + w - sides[1].0, y, w: sides[1].0, h, fill, radius: 0 });
        }
        if sides[2].0 > 0 && !sides[2].1.is_transparent() {
            let fill = nsp::color_to_argb(sides[2].1, opacity);
            self.push_op(DrawCmd::Rect { x, y: y + h - sides[2].0, w, h: sides[2].0, fill, radius: 0 });
        }
        if sides[3].0 > 0 && !sides[3].1.is_transparent() {
            let fill = nsp::color_to_argb(sides[3].1, opacity);
            self.push_op(DrawCmd::Rect { x, y, w: sides[3].0, h, fill, radius: 0 });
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
                let baseline_y = base_y + line.y + line.baseline - run.style.baseline_shift.0;
                let glyph_y = (baseline_y - run_m.ascent).round() as i32;

                if let Some(bg) = run.style.background
                    && !bg.color.is_transparent()
                    && rw > 0
                {
                    let fill = nsp::color_to_argb(bg.color, opacity);
                    let r = bg.radius.0.round() as i32;
                    self.push_op(DrawCmd::Rect {
                        x: rx,
                        y: ly,
                        w: rw,
                        h: lh.max(px as i32),
                        fill,
                        radius: r,
                    });
                }

                if !run.style.color.is_transparent() {
                    let color = nsp::color_to_argb(run.style.color, opacity);
                    let bold = run.style.font_weight >= 600;
                    let role = if run.style.font_family.is_some_and(|ff| {
                        nsh_core::font_families(&ff.name())
                            .any(|f| matches!(f, FamilyName::Monospace))
                    }) {
                        FontRole::Mono
                    } else {
                        FontRole::Ui
                    };
                    self.push_op(DrawCmd::Text {
                        x: rx,
                        y: glyph_y,
                        w: rw.max(1),
                        h: lh.max(run_m.height.ceil() as i32),
                        text: Arc::<str>::from(run.text.as_str()),
                        size: px,
                        color,
                        bold,
                        role,
                    });
                }

                if run.style.decoration.underline && rw > 0 {
                    let fill = nsp::color_to_argb(
                        run.style.decoration_color.unwrap_or(run.style.color),
                        opacity,
                    );
                    let thick = run
                        .style
                        .decoration_thickness
                        .map_or(1, |t| t.0.round().max(1.0) as i32);
                    self.push_op(DrawCmd::Rect {
                        x: rx,
                        y: (baseline_y + 2.0).round() as i32,
                        w: rw,
                        h: thick,
                        fill,
                        radius: 0,
                    });
                }
                if run.style.decoration.line_through && rw > 0 {
                    let fill = nsp::color_to_argb(
                        run.style.decoration_color.unwrap_or(run.style.color),
                        opacity,
                    );
                    let thick = run
                        .style
                        .decoration_thickness
                        .map_or(1, |t| t.0.round().max(1.0) as i32);
                    self.push_op(DrawCmd::Rect {
                        x: rx,
                        y: (baseline_y - run_m.x_height * 0.5).round() as i32,
                        w: rw,
                        h: thick,
                        fill,
                        radius: 0,
                    });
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
        let is_focused = self.tree.focused == Some(node.id);
        let has_preedit = is_focused && !cfg.secure && !node.input.preedit.is_empty();
        let is_empty = node.input.value.is_empty() && !has_preedit;
        let caret_clamped = node.input.caret.min(node.input.value.len());
        let display: String = if is_empty {
            cfg.placeholder.clone()
        } else if cfg.secure {
            "•".repeat(node.input.value.chars().count())
        } else if has_preedit {
            let mut s = String::with_capacity(node.input.value.len() + node.input.preedit.len());
            s.push_str(&node.input.value[..caret_clamped]);
            s.push_str(&node.input.preedit);
            s.push_str(&node.input.value[caret_clamped..]);
            s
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

        let sel_top = ty + (m.ascent - m.cap_height - 3.0).round() as i32;
        let sel_h = (m.cap_height + 6.0).round().max(14.0) as i32;

        if is_focused && !is_empty && !has_preedit && let Some((start, end)) = node.input.selection_range() {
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
            let fill = nsp::color_to_argb(Color::rgba(0x0a, 0x84, 0xff, 0x66), opacity);
            self.push_op(DrawCmd::Rect { x: sx, y: sel_top, w: sw, h: sel_h, fill, radius: 3 });
        }

        if has_preedit {
            let prefix_w = self
                .text_engine
                .measure_plain(&node.input.value[..caret_clamped], px as f32);
            let preedit_w = self.text_engine.measure_plain(&node.input.preedit, px as f32);
            let ux = (tx + prefix_w).round() as i32;
            let uw = preedit_w.round().max(4.0) as i32;
            let bg = nsp::color_to_argb(Color::rgba(0x0a, 0x84, 0xff, 0x24), opacity);
            self.push_op(DrawCmd::Rect { x: ux, y: sel_top, w: uw, h: sel_h, fill: bg, radius: 3 });
            let underline_y = ty + (m.ascent + 2.0).round() as i32;
            let ucol = nsp::color_to_argb(
                cfg.caret_color.unwrap_or(Color::rgba(0x4f, 0x8c, 0xff, 0xff)),
                opacity,
            );
            self.push_op(DrawCmd::Rect { x: ux, y: underline_y, w: uw, h: 2, fill: ucol, radius: 1 });
        }

        if !display.is_empty() && !color.is_transparent() {
            let col = nsp::color_to_argb(color, opacity);
            let bold = cfg.style.font_weight >= 600;
            self.push_op(DrawCmd::Text {
                x: tx.round() as i32,
                y: ty,
                w: text_w.ceil().max(1.0) as i32,
                h: m.height.ceil().max(px as f32) as i32,
                text: Arc::<str>::from(display.as_str()),
                size: px,
                color: col,
                bold,
                role: FontRole::Ui,
            });
        }

        if is_focused && !cfg.caret_hidden && (has_preedit || node.input.selection_range().is_none()) {
            let before_caret = if cfg.secure {
                let n = node.input.value[..caret_clamped].chars().count();
                "•".repeat(n)
            } else if has_preedit {
                let pe_end = node.input.preedit_cursor.1.min(node.input.preedit.len());
                let mut pe_end = pe_end;
                while pe_end > 0 && !node.input.preedit.is_char_boundary(pe_end) {
                    pe_end -= 1;
                }
                let mut s = String::with_capacity(caret_clamped + pe_end);
                s.push_str(&node.input.value[..caret_clamped]);
                s.push_str(&node.input.preedit[..pe_end]);
                s
            } else {
                node.input.value[..caret_clamped].to_owned()
            };
            let caret_offset = self.text_engine.measure_plain(&before_caret, px as f32);
            let cx = (tx + caret_offset).round() as i32;
            let fill = nsp::color_to_argb(
                cfg.caret_color.unwrap_or(Color::rgba(0x4f, 0x8c, 0xff, 0xff)),
                opacity,
            );
            let caret_top = ty + (m.ascent - m.cap_height - 2.0).round() as i32;
            let caret_h = (m.cap_height + 4.0).round().max(12.0) as i32;
            self.push_op(DrawCmd::Rect { x: cx, y: caret_top, w: 2, h: caret_h, fill, radius: 1 });
        }
    }

    fn paint_image(&mut self, node: &ViewNode, x: i32, y: i32, w: i32, h: i32, opacity: f32) {
        if w <= 0 || h <= 0 {
            return;
        }
        let Some(img_node) = &node.image else {
            return;
        };
        self.images.emit_fitted_image(
            &img_node.source,
            self.source_images,
            self.assets,
            x,
            y,
            w as u32,
            h as u32,
            img_node.resize_mode,
            img_node.options.position,
            node.style.tint_color,
            opacity,
            self.viewport_w,
            self.viewport_h,
            &mut self.ops,
        );
    }

    fn paint_scrollbar(&mut self, node: &ViewNode, x: i32, y: i32, w: i32, h: i32, opacity: f32) {
        let fill = nsp::color_to_argb(Color::rgba(0x94, 0xa3, 0xb8, 0x66), opacity);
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
            self.push_op(DrawCmd::Rect {
                x: thumb_x,
                y: y + h - 7,
                w: thumb_w.round() as i32,
                h: 4,
                fill,
                radius: 2,
            });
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
            self.push_op(DrawCmd::Rect {
                x: x + w - 7,
                y: thumb_y,
                w: 4,
                h: thumb_h.round() as i32,
                fill,
                radius: 2,
            });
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

#[cfg(test)]
mod tests {
    use super::*;

    fn make_frame(clear: u32, ops: Vec<DrawCmd>) -> PaintedFrame {
        let mut hasher = Fnv64Hasher::default();
        clear.hash(&mut hasher);
        ops.len().hash(&mut hasher);
        for op in &ops {
            op.hash(&mut hasher);
        }
        PaintedFrame {
            clear,
            ops,
            hash: hasher.finish(),
        }
    }

    #[test]
    fn dirty_rect_isolates_single_changed_rect() {
        let base_bg = DrawCmd::Rect {
            x: 0,
            y: 0,
            w: 1000,
            h: 800,
            fill: 0xFF10_141C,
            radius: 0,
        };
        let prev = make_frame(
            0xFF10_141C,
            vec![
                base_bg.clone(),
                DrawCmd::Rect {
                    x: 100,
                    y: 700,
                    w: 120,
                    h: 8,
                    fill: 0xFF0A_84FF,
                    radius: 4,
                },
            ],
        );
        let cur = make_frame(
            0xFF10_141C,
            vec![
                base_bg,
                DrawCmd::Rect {
                    x: 100,
                    y: 700,
                    w: 140,
                    h: 8,
                    fill: 0xFF0A_84FF,
                    radius: 4,
                },
            ],
        );
        assert!(prev.compute_dirty_rect(&prev, 1000, 800).is_none());
        let dirty = cur
            .compute_dirty_rect(&prev, 1000, 800)
            .expect("progress bar change must produce localized dirty rect");
        assert!(dirty[0] <= 100 && dirty[1] <= 700);
        assert!(dirty[2] <= 150 && dirty[3] <= 20, "expected tight rect, got {dirty:?}");
    }

    #[test]
    fn opaque_rect_distinguishes_solid_from_translucent_glass_themes() {
        let solid = make_frame(
            TRANSPARENT_CLEAR_ARGB,
            vec![DrawCmd::Rect {
                x: 0,
                y: 0,
                w: 1200,
                h: 800,
                fill: 0xFF16_1619,
                radius: 0,
            }],
        );
        assert_eq!(solid.compute_opaque_rect(1200, 800), Some([0, 0, 1200, 800]));

        // Glass theme (`#0B101B24` -> alpha 0x24) with small opaque accent pill must stay non-occluding.
        let glass = make_frame(
            TRANSPARENT_CLEAR_ARGB,
            vec![
                DrawCmd::Rect {
                    x: 0,
                    y: 0,
                    w: 1200,
                    h: 800,
                    fill: 0x240B_101B,
                    radius: 0,
                },
                DrawCmd::Rect {
                    x: 20,
                    y: 20,
                    w: 140,
                    h: 36,
                    fill: 0xFF0A_84FF,
                    radius: 8,
                },
            ],
        );
        assert_eq!(glass.compute_opaque_rect(1200, 800), None);

        // Rounded solid sheet must inset vertically by corner radius.
        let rounded = make_frame(
            TRANSPARENT_CLEAR_ARGB,
            vec![DrawCmd::Rect {
                x: 0,
                y: 0,
                w: 1200,
                h: 800,
                fill: 0xFF16_1619,
                radius: 16,
            }],
        );
        assert_eq!(
            rounded.compute_opaque_rect(1200, 800),
            Some([0, 16, 1200, 768])
        );
    }
}
