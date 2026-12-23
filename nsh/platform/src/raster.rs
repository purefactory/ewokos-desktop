//! Pixel image decoding, caching, and content-addressed ARGB strip packing.
//!
//! Completely standalone:
//! - decodes PNG, JPEG, GIF, WebP (`image` crate) and SVG (`nsh-core::svg`)
//!   from inline `data:`/`ImageData`, `asset:/` (via [`nsh_engine::Assets`]),
//!   or local file paths;
//! - fits into the view's pixel bounds using [`nsh_core::ResizeMode::fit`] and
//!   [`nsh_core::ObjectPosition`], applies `tint_color` and `opacity`,
//!   and converts to straight-alpha **A,R,G,B** byte order;
//! - cuts large bitmaps into ≤128 KiB (32,768 px) vertical strips addressed by
//!   31-bit FNV-1a content ids (`1..=0x7FFFFFFF`).

use std::{cell::Cell, collections::HashMap, sync::Arc};

use nsh_core::{Color, ImageSource, ObjectPosition, Points, ResizeMode, Size};

use crate::{
    nsp::{MAX_IMAGE_BYTES, MAX_IMAGE_PIXELS},
    paint::{DrawCmd, MAX_FRAME_OPS},
};

/// Maximum `image` ops emitted per frame.
pub const MAX_IMAGE_OPS: usize = 256;

/// Default maximum cached decoded source images per app.
pub const DEFAULT_MAX_SOURCE_ENTRIES: usize = 64;
/// Default decoded source image memory budget per app (32 MiB).
pub const DEFAULT_MAX_SOURCE_BYTES: usize = 32 * 1024 * 1024;
/// Default maximum interned ARGB bitmap strips per app.
pub const DEFAULT_MAX_STRIPS: usize = 512;
/// Default interned ARGB strip memory budget per app (24 MiB).
pub const DEFAULT_MAX_STRIP_BYTES: usize = 24 * 1024 * 1024;

/// One decoded source image in straight-alpha RGBA8888 (`[R, G, B, A]`).
#[derive(Debug, Clone)]
pub struct DecodedImage {
    /// Natural width in pixels.
    pub width: u32,
    /// Natural height in pixels.
    pub height: u32,
    /// Straight-alpha RGBA bytes (`width * height * 4`).
    pub rgba: Vec<u8>,
}

struct SourceCacheEntry {
    image: Option<Arc<DecodedImage>>,
    bytes: usize,
    last_used: u64,
}

/// Bounded LRU cache of decoded source images keyed by URI and target size.
pub struct SourceImageCache {
    entries: HashMap<String, SourceCacheEntry>,
    total_bytes: usize,
    max_entries: usize,
    max_bytes: usize,
    tick: u64,
}

impl Default for SourceImageCache {
    fn default() -> Self {
        Self::with_limits(DEFAULT_MAX_SOURCE_ENTRIES, DEFAULT_MAX_SOURCE_BYTES)
    }
}

impl SourceImageCache {
    /// Creates a decoded source image cache with custom entry and byte budgets.
    pub fn with_limits(max_entries: usize, max_bytes: usize) -> Self {
        Self {
            entries: HashMap::new(),
            total_bytes: 0,
            max_entries: max_entries.max(1),
            max_bytes: max_bytes.max(1),
            tick: 0,
        }
    }

    /// Number of currently cached source image keys.
    pub fn len(&self) -> usize {
        self.entries.len()
    }

    /// Returns `true` when the cache contains no entries.
    pub fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }

    /// Total decoded RGBA bytes currently held in the cache.
    pub fn total_bytes(&self) -> usize {
        self.total_bytes
    }

    /// Lookup counter: unchanged between two reads means nothing used the cache.
    pub fn activity(&self) -> u64 {
        self.tick
    }

    /// Drops every decoded image. Fitted strips live in [`ImageTable`], so
    /// what is on screen keeps painting; a new size decodes again.
    pub fn clear(&mut self) {
        self.entries.clear();
        self.entries.shrink_to_fit();
        self.total_bytes = 0;
    }

    fn next_tick(&mut self) -> u64 {
        self.tick = self.tick.wrapping_add(1);
        self.tick
    }

    fn evict_for(&mut self, incoming_bytes: usize) {
        while !self.entries.is_empty()
            && (self.entries.len() >= self.max_entries
                || self.total_bytes.saturating_add(incoming_bytes) > self.max_bytes)
        {
            let Some(victim) = self
                .entries
                .iter()
                .min_by_key(|(_, e)| e.last_used)
                .map(|(k, _)| k.clone())
            else {
                break;
            };
            if let Some(removed) = self.entries.remove(&victim) {
                self.total_bytes = self.total_bytes.saturating_sub(removed.bytes);
            }
        }
    }

    /// Loads (or returns cached) decoded RGBA bytes for `source`.
    pub fn resolve(
        &mut self,
        source: &ImageSource,
        assets: Option<&dyn nsh_engine::Assets>,
        target_px: u32,
    ) -> Option<Arc<DecodedImage>> {
        let key = format!("{}@{}", source.uri, target_px.clamp(64, 2048));
        let now = self.next_tick();
        if let Some(cached) = self.entries.get_mut(&key) {
            cached.last_used = now;
            return cached.image.clone();
        }
        let decoded = decode_source(source, assets, target_px).map(Arc::new);
        let bytes = decoded.as_ref().map_or(0, |d| d.rgba.len());
        self.evict_for(bytes);
        self.total_bytes = self.total_bytes.saturating_add(bytes);
        self.entries.insert(
            key,
            SourceCacheEntry {
                image: decoded.clone(),
                bytes,
                last_used: now,
            },
        );
        decoded
    }
}

#[allow(unused_variables)]
fn decode_source(
    source: &ImageSource,
    assets: Option<&dyn nsh_engine::Assets>,
    target_px: u32,
) -> Option<DecodedImage> {
    let raw: Vec<u8> = if let Some(data) = &source.data {
        data.bytes().to_vec()
    } else if source.uri.starts_with("data:") {
        let (_, bytes) = nsh_core::image::decode_data_uri(&source.uri).ok()?;
        bytes
    } else if source.uri.starts_with("asset:/") {
        assets?.read(&source.uri).ok()?
    } else if let Some(path) = source.uri.strip_prefix("file://") {
        std::fs::read(path).ok()?
    } else if std::path::Path::new(source.uri.as_ref()).is_file() {
        std::fs::read(source.uri.as_ref()).ok()?
    } else {
        return None;
    };

    #[cfg(feature = "svg")]
    if looks_like_svg(&raw)
        && let Ok(raster) = nsh_core::svg::rasterize(&raw, target_px.clamp(64, 2048))
    {
        let mut rgba = raster.pixels;
        for px in rgba.chunks_exact_mut(4) {
            let a = px[3] as u32;
            if a > 0 && a < 255 {
                px[0] = ((px[0] as u32 * 255 + a / 2) / a).min(255) as u8;
                px[1] = ((px[1] as u32 * 255 + a / 2) / a).min(255) as u8;
                px[2] = ((px[2] as u32 * 255 + a / 2) / a).min(255) as u8;
            }
        }
        return Some(DecodedImage {
            width: raster.width,
            height: raster.height,
            rgba,
        });
    }

    let img = image::load_from_memory(&raw).ok()?.to_rgba8();
    let (width, height) = img.dimensions();
    Some(DecodedImage {
        width,
        height,
        rgba: img.into_raw(),
    })
}

#[cfg(feature = "svg")]
fn looks_like_svg(bytes: &[u8]) -> bool {
    let head = &bytes[..bytes.len().min(256)];
    let s = std::str::from_utf8(head).unwrap_or("");
    let trimmed = s.trim_start();
    trimmed.starts_with("<svg") || (trimmed.starts_with("<?xml") && s.contains("<svg"))
}

/// Returns `true` when `source` is an inline `data:` URI or SVG whose decoded
/// raster is sized directly for the target box and immediately interned in
/// [`ImageTable::fitted`], so retaining a duplicate supersampled RGBA copy in
/// [`SourceImageCache`] only inflates the process heap break.
fn is_ephemeral_source(source: &ImageSource) -> bool {
    let uri = source.uri.as_ref();
    if uri.starts_with("data:") || uri.ends_with(".svg") || uri.ends_with(".SVG") {
        return true;
    }
    #[cfg(feature = "svg")]
    if let Some(data) = &source.data
        && looks_like_svg(data.bytes())
    {
        return true;
    }
    false
}

/// Renders `src` into a `dst_w × dst_h` straight-alpha **A,R,G,B** buffer
/// (straight-alpha ARGB) with `resize_mode`, `position`, optional
/// `tint`, and `opacity`.
///
/// Uses exact premultiplied-alpha area-box integration when downscaling (ideal
/// for 2× supersampled SVG icons and high-res thumbnails) and premultiplied
/// bilinear interpolation when upscaling, eliminating nearest-neighbor jaggies
/// and dark alpha fringes.
pub fn fit_to_argb(
    src: &DecodedImage,
    dst_w: u32,
    dst_h: u32,
    resize_mode: ResizeMode,
    position: ObjectPosition,
    tint: Option<Color>,
    opacity: f32,
) -> Vec<u8> {
    let mut out = vec![0u8; (dst_w as usize) * (dst_h as usize) * 4];
    let op = opacity.clamp(0.0, 1.0);
    if src.width == 0 || src.height == 0 || dst_w == 0 || dst_h == 0 || op <= 0.001 {
        return out;
    }

    let fitted = resize_mode.fit(
        Size::new(Points(src.width as f32), Points(src.height as f32)),
        Size::new(Points(dst_w as f32), Points(dst_h as f32)),
        position,
    );
    let fw = fitted.size.width.0.max(1.0);
    let fh = fitted.size.height.0.max(1.0);
    let fx = fitted.origin.x.0;
    let fy = fitted.origin.y.0;

    let tint_rgb = tint.map(|c| {
        (
            ((c.0 >> 24) & 0xff) as u8,
            ((c.0 >> 16) & 0xff) as u8,
            ((c.0 >> 8) & 0xff) as u8,
            (c.0 & 0xff) as f32 / 255.0,
        )
    });

    let sw = src.width as usize;
    let sh = src.height as usize;
    let sw_f = src.width as f32;
    let sh_f = src.height as f32;

    // Fast path: exact 1:1 pixel match (e.g. native-res wallpapers / pre-sized bitmaps).
    if src.width == dst_w
        && src.height == dst_h
        && fx.abs() < 1e-3
        && fy.abs() < 1e-3
        && (fw - dst_w as f32).abs() < 1e-3
        && (fh - dst_h as f32).abs() < 1e-3
    {
        if tint_rgb.is_none() && op >= 0.999 {
            for (spx, dpx) in src.rgba.chunks_exact(4).zip(out.chunks_exact_mut(4)) {
                let a = spx[3];
                if a == 0 {
                    continue;
                }
                dpx[0] = a;
                dpx[1] = spx[0];
                dpx[2] = spx[1];
                dpx[3] = spx[2];
            }
            return out;
        }
        for i in 0..(sw * sh) {
            let si = i * 4;
            let mut r = src.rgba[si];
            let mut g = src.rgba[si + 1];
            let mut b = src.rgba[si + 2];
            let mut a = src.rgba[si + 3] as f32;
            if let Some((tr, tg, tb, ta)) = tint_rgb {
                r = tr;
                g = tg;
                b = tb;
                a *= ta;
            }
            let alpha = (a * op).round().clamp(0.0, 255.0) as u8;
            if alpha == 0 {
                continue;
            }
            out[si] = alpha;
            out[si + 1] = r;
            out[si + 2] = g;
            out[si + 3] = b;
        }
        return out;
    }

    let scale_x = sw_f / fw;
    let scale_y = sh_f / fh;
    let use_area_box = scale_x > 1.001 || scale_y > 1.001;

    if use_area_box {
        // Premultiplied-alpha area-box integration over each destination pixel footprint.
        let dy_min = (fy.floor() as i32).max(0) as u32;
        let dy_max = ((fy + fh).ceil() as i32).clamp(0, dst_h as i32) as u32;
        let dx_min = (fx.floor() as i32).max(0) as u32;
        let dx_max = ((fx + fw).ceil() as i32).clamp(0, dst_w as i32) as u32;

        for dy in dy_min..dy_max {
            let v0_raw = ((dy as f32 - fy) / fh) * sh_f;
            let v1_raw = (((dy + 1) as f32 - fy) / fh) * sh_f;
            let v0 = v0_raw.clamp(0.0, sh_f);
            let v1 = v1_raw.clamp(0.0, sh_f);
            if v1 <= v0 {
                continue;
            }
            let sy0 = (v0.floor() as usize).min(sh - 1);
            let sy1 = ((v1.ceil() as usize).saturating_sub(1)).min(sh - 1);
            let full_v = (v1_raw - v0_raw).max(1e-6);

            for dx in dx_min..dx_max {
                let u0_raw = ((dx as f32 - fx) / fw) * sw_f;
                let u1_raw = (((dx + 1) as f32 - fx) / fw) * sw_f;
                let u0 = u0_raw.clamp(0.0, sw_f);
                let u1 = u1_raw.clamp(0.0, sw_f);
                if u1 <= u0 {
                    continue;
                }
                let sx0 = (u0.floor() as usize).min(sw - 1);
                let sx1 = ((u1.ceil() as usize).saturating_sub(1)).min(sw - 1);
                let box_area = ((u1_raw - u0_raw).max(1e-6)) * full_v;

                let mut acc_r = 0.0f32;
                let mut acc_g = 0.0f32;
                let mut acc_b = 0.0f32;
                let mut acc_a = 0.0f32;

                for sy in sy0..=sy1 {
                    let wy = ((sy + 1) as f32).min(v1) - (sy as f32).max(v0);
                    if wy <= 0.0 {
                        continue;
                    }
                    let row_off = sy * sw;
                    for sx in sx0..=sx1 {
                        let wx = ((sx + 1) as f32).min(u1) - (sx as f32).max(u0);
                        if wx <= 0.0 {
                            continue;
                        }
                        let si = (row_off + sx) * 4;
                        let sa = src.rgba[si + 3] as f32;
                        if sa <= 0.0 {
                            continue;
                        }
                        let w = wx * wy;
                        let wa = w * (sa * (1.0 / 255.0));
                        acc_a += wa;
                        if tint_rgb.is_none() {
                            acc_r += src.rgba[si] as f32 * wa;
                            acc_g += src.rgba[si + 1] as f32 * wa;
                            acc_b += src.rgba[si + 2] as f32 * wa;
                        }
                    }
                }

                if acc_a <= 1e-6 {
                    continue;
                }
                let norm_a = (acc_a / box_area).clamp(0.0, 1.0);
                let (r, g, b, a_f) = if let Some((tr, tg, tb, ta)) = tint_rgb {
                    (tr, tg, tb, norm_a * ta * 255.0)
                } else {
                    let inv_a = 1.0 / acc_a;
                    (
                        (acc_r * inv_a).round().clamp(0.0, 255.0) as u8,
                        (acc_g * inv_a).round().clamp(0.0, 255.0) as u8,
                        (acc_b * inv_a).round().clamp(0.0, 255.0) as u8,
                        norm_a * 255.0,
                    )
                };
                let alpha = (a_f * op).round().clamp(0.0, 255.0) as u8;
                if alpha == 0 {
                    continue;
                }
                let di = ((dy * dst_w + dx) * 4) as usize;
                out[di] = alpha;
                out[di + 1] = r;
                out[di + 2] = g;
                out[di + 3] = b;
            }
        }
        return out;
    }

    // Premultiplied-alpha bilinear interpolation for upscaling or 1:1 with subpixel offset.
    for dy in 0..dst_h {
        let ny = (dy as f32 + 0.5 - fy) / fh;
        if !(0.0..1.0).contains(&ny) {
            continue;
        }
        let fy_src = (ny * sh_f - 0.5).clamp(0.0, (sh_f - 1.0).max(0.0));
        let sy0 = fy_src.floor() as usize;
        let sy1 = (sy0 + 1).min(sh - 1);
        let ty = fy_src - sy0 as f32;
        let wy0 = 1.0 - ty;
        let wy1 = ty;

        for dx in 0..dst_w {
            let nx = (dx as f32 + 0.5 - fx) / fw;
            if !(0.0..1.0).contains(&nx) {
                continue;
            }
            let fx_src = (nx * sw_f - 0.5).clamp(0.0, (sw_f - 1.0).max(0.0));
            let sx0 = fx_src.floor() as usize;
            let sx1 = (sx0 + 1).min(sw - 1);
            let tx = fx_src - sx0 as f32;
            let wx0 = 1.0 - tx;
            let wx1 = tx;

            let i00 = (sy0 * sw + sx0) * 4;
            let i10 = (sy0 * sw + sx1) * 4;
            let i01 = (sy1 * sw + sx0) * 4;
            let i11 = (sy1 * sw + sx1) * 4;

            let w00 = wx0 * wy0;
            let w10 = wx1 * wy0;
            let w01 = wx0 * wy1;
            let w11 = wx1 * wy1;

            let a00 = src.rgba[i00 + 3] as f32 * (1.0 / 255.0) * w00;
            let a10 = src.rgba[i10 + 3] as f32 * (1.0 / 255.0) * w10;
            let a01 = src.rgba[i01 + 3] as f32 * (1.0 / 255.0) * w01;
            let a11 = src.rgba[i11 + 3] as f32 * (1.0 / 255.0) * w11;
            let acc_a = a00 + a10 + a01 + a11;
            if acc_a <= 1e-6 {
                continue;
            }

            let (r, g, b, a_f) = if let Some((tr, tg, tb, ta)) = tint_rgb {
                (tr, tg, tb, acc_a * ta * 255.0)
            } else {
                let inv_a = 1.0 / acc_a;
                let r = (src.rgba[i00] as f32 * a00
                    + src.rgba[i10] as f32 * a10
                    + src.rgba[i01] as f32 * a01
                    + src.rgba[i11] as f32 * a11)
                    * inv_a;
                let g = (src.rgba[i00 + 1] as f32 * a00
                    + src.rgba[i10 + 1] as f32 * a10
                    + src.rgba[i01 + 1] as f32 * a01
                    + src.rgba[i11 + 1] as f32 * a11)
                    * inv_a;
                let b = (src.rgba[i00 + 2] as f32 * a00
                    + src.rgba[i10 + 2] as f32 * a10
                    + src.rgba[i01 + 2] as f32 * a01
                    + src.rgba[i11 + 2] as f32 * a11)
                    * inv_a;
                (
                    r.round().clamp(0.0, 255.0) as u8,
                    g.round().clamp(0.0, 255.0) as u8,
                    b.round().clamp(0.0, 255.0) as u8,
                    acc_a * 255.0,
                )
            };
            let alpha = (a_f * op).round().clamp(0.0, 255.0) as u8;
            if alpha == 0 {
                continue;
            }
            let di = ((dy * dst_w + dx) * 4) as usize;
            // Straight-alpha byte order: A, R, G, B.
            out[di] = alpha;
            out[di + 1] = r;
            out[di + 2] = g;
            out[di + 3] = b;
        }
    }
    out
}

/// One stored bitmap strip (straight-alpha A,R,G,B bytes).
#[derive(Debug, Clone)]
pub struct StoredStrip {
    /// Width in pixels.
    pub w: u32,
    /// Height in pixels.
    pub h: u32,
    /// Straight-alpha A,R,G,B bytes (`w * h * 4`).
    pub data: Vec<u8>,
    last_used: Cell<u64>,
}

/// Bounded LRU content-addressed in-memory ARGB bitmap strip cache.
/// Maximum cached fitted-image strip recipes per app.
const MAX_FITTED_ENTRIES: usize = 256;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
struct FittedKey {
    uri_hash: u64,
    uri_len: usize,
    data_hash: u64,
    dst_w: u32,
    dst_h: u32,
    resize_mode: u8,
    pos_x_a: u32,
    pos_x_b: u32,
    pos_y_a: u32,
    pos_y_b: u32,
    tint_raw: u32,
    has_tint: bool,
    opacity_u8: u8,
}

#[derive(Debug, Clone)]
struct FittedRecord {
    uri: String,
    /// Horizontal strips `(y_offset, width, height, strip_id)` covering `dst_w × dst_h`.
    strips: Vec<(i32, u32, u32, u32)>,
    last_used: u64,
}

#[inline]
fn fnv1a_64(bytes: &[u8]) -> u64 {
    let mut h: u64 = 0xcbf2_9ce4_8422_2325;
    for &b in bytes {
        h ^= u64::from(b);
        h = h.wrapping_mul(0x0100_0000_01b3);
    }
    h
}

#[inline]
fn f32_norm_bits(v: f32) -> u32 {
    if v == 0.0 { 0 } else { v.to_bits() }
}

#[inline]
fn encode_resize_mode(mode: ResizeMode) -> u8 {
    match mode {
        ResizeMode::Cover => 0,
        ResizeMode::Contain => 1,
        ResizeMode::Stretch => 2,
        ResizeMode::Center => 3,
        ResizeMode::ScaleDown => 4,
    }
}

/// Bounded LRU content-addressed in-memory ARGB bitmap strip cache with a
/// zero-allocation fitted-image recipe cache (eliminates per-frame `fit_to_argb`
/// resampling and FNV-1a strip hashing on unchanged images/SVGs).
#[derive(Debug)]
pub struct ImageTable {
    entries: HashMap<u32, StoredStrip>,
    fitted: HashMap<FittedKey, FittedRecord>,
    total_bytes: usize,
    max_strips: usize,
    max_bytes: usize,
    tick: Cell<u64>,
    /// Non-zero tick marking the start of the active frame; strips with
    /// `last_used >= frame_epoch` are pinned against intra-frame eviction so
    /// high-image-density panes (e.g. Wallpaper grid at 2× Retina) can never
    /// evict earlier icons/images emitted in the same display list.
    frame_epoch: u64,
}

impl Default for ImageTable {
    fn default() -> Self {
        Self::with_limits(DEFAULT_MAX_STRIPS, DEFAULT_MAX_STRIP_BYTES)
    }
}

impl ImageTable {
    /// Creates an empty bitmap strip table with default LRU limits.
    pub fn new() -> Self {
        Self::default()
    }

    /// Creates an empty bitmap strip table with custom strip and byte budgets.
    pub fn with_limits(max_strips: usize, max_bytes: usize) -> Self {
        Self {
            entries: HashMap::new(),
            fitted: HashMap::new(),
            total_bytes: 0,
            max_strips: max_strips.max(1),
            max_bytes: max_bytes.max(1),
            tick: Cell::new(0),
            frame_epoch: 0,
        }
    }

    /// Marks the beginning of a frame paint/flush pass so strips touched or
    /// interned during this frame cannot be evicted before rendering finishes.
    pub fn begin_frame(&mut self) {
        self.frame_epoch = self.next_tick();
    }

    /// Ends the current frame pin window, allowing normal LRU eviction on later frames.
    pub fn end_frame(&mut self) {
        self.frame_epoch = 0;
    }

    /// Returns the active frame epoch (`0` when no frame pin is active).
    pub fn frame_epoch(&self) -> u64 {
        self.frame_epoch
    }

    /// Number of currently interned bitmap strips.
    pub fn len(&self) -> usize {
        self.entries.len()
    }

    /// Returns `true` when no strips are stored.
    pub fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }

    /// Drops all cached bitmap strips and fitted-image recipes.
    pub fn clear(&mut self) {
        self.entries.clear();
        self.entries.shrink_to_fit();
        self.fitted.clear();
        self.fitted.shrink_to_fit();
        self.total_bytes = 0;
        self.frame_epoch = 0;
    }

    /// Retains only bitmap strips whose IDs are in `keep` (e.g. strips
    /// referenced by a backgrounded window's `last_frame` for zero-flash
    /// restore), dropping historical strips from scrolled/previous views and
    /// shrinking internal hash maps. Returns the number of ARGB bytes freed.
    pub fn retain_ids(&mut self, keep: &std::collections::HashSet<u32>) -> usize {
        let before = self.total_bytes;
        self.entries.retain(|id, _| keep.contains(id));
        self.fitted
            .retain(|_, rec| rec.strips.iter().all(|(_, _, _, sid)| keep.contains(sid)));
        self.total_bytes = self.entries.values().map(|s| s.data.len()).sum();
        if self.entries.capacity() > self.entries.len().saturating_mul(2).saturating_add(16) {
            self.entries.shrink_to_fit();
        }
        if self.fitted.capacity() > self.fitted.len().saturating_mul(2).saturating_add(16) {
            self.fitted.shrink_to_fit();
        }
        before.saturating_sub(self.total_bytes)
    }

    /// Total ARGB bytes currently held across all stored strips.
    pub fn total_bytes(&self) -> usize {
        self.total_bytes
    }

    fn next_tick(&self) -> u64 {
        let next = self.tick.get().wrapping_add(1);
        self.tick.set(next);
        next
    }

    /// Returns `(width, height, straight-alpha ARGB bytes)` for an interned strip id.
    pub fn get_strip(&self, id: u32) -> Option<(u32, u32, &[u8])> {
        let now = self.next_tick();
        self.entries.get(&id).map(|s| {
            s.last_used.set(now);
            (s.w, s.h, s.data.as_slice())
        })
    }

    fn clamp_id(raw: u32) -> u32 {
        let id = raw & 0x7FFF_FFFF;
        if id == 0 { 1 } else { id }
    }

    fn next_probe(id: u32) -> u32 {
        Self::clamp_id(id.wrapping_add(1))
    }

    fn content_id(w: u32, h: u32, data: &[u8]) -> u32 {
        let mut hash: u32 = 0x811c_9dc5;
        let mut eat = |bytes: &[u8]| {
            for &byte in bytes {
                hash ^= u32::from(byte);
                hash = hash.wrapping_mul(0x0100_0193);
            }
        };
        eat(&w.to_le_bytes());
        eat(&h.to_le_bytes());
        eat(data);
        Self::clamp_id(hash)
    }

    fn evict_for(&mut self, incoming_bytes: usize) {
        while !self.entries.is_empty()
            && (self.entries.len() >= self.max_strips
                || self.total_bytes.saturating_add(incoming_bytes) > self.max_bytes)
        {
            let Some(&victim) = self
                .entries
                .iter()
                .filter(|(_, s)| self.frame_epoch == 0 || s.last_used.get() < self.frame_epoch)
                .min_by_key(|(_, s)| s.last_used.get())
                .map(|(k, _)| k)
            else {
                break;
            };
            if let Some(removed) = self.entries.remove(&victim) {
                self.total_bytes = self.total_bytes.saturating_sub(removed.data.len());
            }
        }
    }

    fn intern(&mut self, w: u32, h: u32, data: &[u8]) -> u32 {
        let now = self.next_tick();
        let mut id = Self::content_id(w, h, data);
        loop {
            match self.entries.get(&id) {
                Some(stored) if stored.w == w && stored.h == h && stored.data == data => {
                    stored.last_used.set(now);
                    return id;
                }
                Some(_) => id = Self::next_probe(id),
                None => {
                    self.evict_for(data.len());
                    // Re-probe from content hash in case eviction cleared a closer slot.
                    id = Self::content_id(w, h, data);
                    while self.entries.contains_key(&id) {
                        id = Self::next_probe(id);
                    }
                    self.total_bytes = self.total_bytes.saturating_add(data.len());
                    self.entries.insert(
                        id,
                        StoredStrip {
                            w,
                            h,
                            data: data.to_vec(),
                            last_used: Cell::new(now),
                        },
                    );
                    return id;
                }
            }
        }
    }

    /// Resolves, caches, and emits typed [`DrawCmd::Image`] ops for `source`
    /// fitted into `(w, h)` at `(x, y)`.
    ///
    /// On cache hits (the 99% steady-state case), skips decoding, `fit_to_argb`
    /// area-box resampling, strip allocation, and FNV-1a content hashing entirely.
    #[allow(clippy::too_many_arguments)]
    pub fn emit_fitted_image(
        &mut self,
        source: &ImageSource,
        source_images: &mut SourceImageCache,
        assets: Option<&dyn nsh_engine::Assets>,
        x: i32,
        y: i32,
        w: u32,
        h: u32,
        resize_mode: ResizeMode,
        position: ObjectPosition,
        tint: Option<Color>,
        opacity: f32,
        viewport_w: i32,
        viewport_h: i32,
        ops: &mut Vec<DrawCmd>,
    ) {
        if w == 0 || h == 0 || w > u32::from(u16::MAX) || h > u32::from(u16::MAX) || w > MAX_IMAGE_PIXELS {
            return;
        }
        // Quick viewport visibility cull before touching caches.
        if x + w as i32 <= 0 || y + h as i32 <= 0 || x >= viewport_w || y >= viewport_h {
            return;
        }

        let uri_str: &str = source.uri.as_ref();
        let data_hash = source
            .data
            .as_ref()
            .map_or(0u64, |d| fnv1a_64(d.bytes()));
        let key = FittedKey {
            uri_hash: fnv1a_64(uri_str.as_bytes()),
            uri_len: uri_str.len(),
            data_hash,
            dst_w: w,
            dst_h: h,
            resize_mode: encode_resize_mode(resize_mode),
            pos_x_a: f32_norm_bits(position.x.resolve(Points(0.0)).0),
            pos_x_b: f32_norm_bits(position.x.resolve(Points(1024.0)).0),
            pos_y_a: f32_norm_bits(position.y.resolve(Points(0.0)).0),
            pos_y_b: f32_norm_bits(position.y.resolve(Points(1024.0)).0),
            tint_raw: tint.map_or(0, |c| c.0),
            has_tint: tint.is_some(),
            opacity_u8: (opacity.clamp(0.0, 1.0) * 255.0).round() as u8,
        };

        let now = self.next_tick();
        if let Some(rec) = self.fitted.get_mut(&key)
            && rec.uri == uri_str
            && rec.strips.iter().all(|&(_, _, _, id)| {
                if let Some(s) = self.entries.get(&id) {
                    s.last_used.set(now);
                    true
                } else {
                    false
                }
            })
        {
            rec.last_used = now;
            for &(sy, sw, sh, id) in &rec.strips {
                if ops.len() >= MAX_FRAME_OPS {
                    break;
                }
                let dy = y + sy;
                if dy + sh as i32 <= 0 || dy >= viewport_h {
                    continue;
                }
                ops.push(DrawCmd::Image { id, x, y: dy, w: sw, h: sh });
            }
            return;
        }

        // Cache miss: decode/resolve source at supersampled resolution, fit once, intern strips.
        let side = w.max(h);
        let is_inline_or_svg = is_ephemeral_source(source);
        let target_px = if is_inline_or_svg {
            // 2× supersampling gives crisp area-box AA on Retina displays while
            // avoiding 4× (up to 1 MiB/icon) transient heap spikes.
            side.saturating_mul(2).clamp(64, 384)
        } else {
            side.saturating_mul(2).clamp(64, 2048)
        };
        // Inline/SVG sources are already rasterized directly for `(w, h)` and
        // immediately interned as fitted strips in `ImageTable::fitted`. Skipping
        // `SourceImageCache` avoids retaining multi-MiB supersampled RGBA copies
        // on the process `sbrk` heap (which permanently inflates the heap break).
        let argb = if is_inline_or_svg {
            let Some(decoded) = decode_source(source, assets, target_px) else {
                return;
            };
            fit_to_argb(&decoded, w, h, resize_mode, position, tint, opacity)
        } else {
            let Some(decoded) = source_images.resolve(source, assets, target_px) else {
                return;
            };
            fit_to_argb(&decoded, w, h, resize_mode, position, tint, opacity)
        };

        let row_bytes = w as usize * 4;
        let rows_per_strip = (MAX_IMAGE_PIXELS / w).max(1);
        let mut strips = Vec::new();
        let mut row = 0u32;
        while row < h {
            let sh = (h - row).min(rows_per_strip);
            let start = row as usize * row_bytes;
            let end = start + sh as usize * row_bytes;
            let strip = &argb[start..end];
            debug_assert!(strip.len() <= MAX_IMAGE_BYTES);
            let id = self.intern(w, sh, strip);
            strips.push((row as i32, w, sh, id));
            row += sh;
        }

        if self.fitted.len() >= MAX_FITTED_ENTRIES
            && let Some(victim) = self
                .fitted
                .iter()
                .filter(|(_, r)| self.frame_epoch == 0 || r.last_used < self.frame_epoch)
                .min_by_key(|(_, r)| r.last_used)
                .map(|(&k, _)| k)
        {
            self.fitted.remove(&victim);
        }

        for &(sy, sw, sh, id) in &strips {
            if ops.len() >= MAX_FRAME_OPS {
                break;
            }
            let dy = y + sy;
            if dy + sh as i32 <= 0 || dy >= viewport_h {
                continue;
            }
            ops.push(DrawCmd::Image { id, x, y: dy, w: sw, h: sh });
        }

        self.fitted.insert(
            key,
            FittedRecord {
                uri: uri_str.to_owned(),
                strips,
                last_used: now,
            },
        );
    }

    /// Emits `Image` ops for an A,R,G,B bitmap placed at `(x, y)` inside a
    /// viewport of `(viewport_w, viewport_h)`.
    #[allow(clippy::too_many_arguments)]
    pub fn emit_argb(
        &mut self,
        x: i32,
        y: i32,
        w: u32,
        h: u32,
        argb: &[u8],
        viewport_w: i32,
        viewport_h: i32,
        ops: &mut Vec<DrawCmd>,
    ) {
        if w == 0 || h == 0 || argb.len() != (w as usize) * (h as usize) * 4 {
            return;
        }
        let gx0 = x.max(0);
        let gy0 = y.max(0);
        let gx1 = (x + w as i32).min(viewport_w);
        let gy1 = (y + h as i32).min(viewport_h);
        if gx1 <= gx0 || gy1 <= gy0 {
            return;
        }
        let cw = (gx1 - gx0) as u32;
        let ch = (gy1 - gy0) as u32;
        if cw == 0 || cw > u32::from(u16::MAX) || ch > u32::from(u16::MAX) || cw > MAX_IMAGE_PIXELS
        {
            return;
        }
        let ox = (gx0 - x) as usize;
        let oy = (gy0 - y) as usize;
        let row_bytes = cw as usize * 4;
        let stride = w as usize * 4;
        let mut cropped = vec![0u8; row_bytes * ch as usize];
        for row in 0..ch as usize {
            let from = (oy + row) * stride + ox * 4;
            let to = row * row_bytes;
            cropped[to..to + row_bytes].copy_from_slice(&argb[from..from + row_bytes]);
        }

        let rows_per_strip = (MAX_IMAGE_PIXELS / cw).max(1);
        let mut row = 0u32;
        while row < ch && ops.len() < MAX_FRAME_OPS {
            let sh = (ch - row).min(rows_per_strip);
            let start = row as usize * row_bytes;
            let end = start + sh as usize * row_bytes;
            let strip = &cropped[start..end];
            debug_assert!(strip.len() <= MAX_IMAGE_BYTES);
            let id = self.intern(cw, sh, strip);
            ops.push(DrawCmd::Image {
                id,
                x: gx0,
                y: gy0 + row as i32,
                w: cw,
                h: sh,
            });
            row += sh;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn image_table_evicts_lru_strips_under_budget() {
        let mut table = ImageTable::with_limits(2, 64);
        let a = vec![1u8; 16]; // 2x2
        let b = vec![2u8; 16]; // 2x2
        let c = vec![3u8; 16]; // 2x2

        let id_a = table.intern(2, 2, &a);
        let id_b = table.intern(2, 2, &b);
        assert_eq!(table.len(), 2);
        assert_eq!(table.total_bytes(), 32);

        // Touch `a` so `b` becomes the LRU victim.
        assert!(table.get_strip(id_a).is_some());

        let id_c = table.intern(2, 2, &c);
        assert_eq!(table.len(), 2);
        assert_eq!(table.total_bytes(), 32);
        assert!(table.get_strip(id_a).is_some());
        assert!(table.get_strip(id_b).is_none());
        assert!(table.get_strip(id_c).is_some());
    }

    #[test]
    fn image_table_pins_current_frame_strips_against_intra_frame_eviction() {
        // Tiny budget (32 bytes = 2 strips) simulating a high-DPI Wallpaper grid
        // whose thumbnails exceed max_bytes after sidebar icons were emitted first.
        let mut table = ImageTable::with_limits(2, 32);
        let stale = vec![9u8; 16];
        let id_stale = table.intern(2, 2, &stale);

        table.begin_frame();
        let icon1 = vec![1u8; 16];
        let icon2 = vec![2u8; 16];
        let wp1 = vec![3u8; 16];
        let wp2 = vec![4u8; 16];

        let id_icon1 = table.intern(2, 2, &icon1);
        let id_icon2 = table.intern(2, 2, &icon2);
        // Inserting wallpapers past the 32-byte cap must evict the stale previous-frame
        // strip, NEVER the sidebar icons emitted earlier in this same frame.
        let id_wp1 = table.intern(2, 2, &wp1);
        let id_wp2 = table.intern(2, 2, &wp2);

        assert!(table.get_strip(id_stale).is_none());
        assert!(table.get_strip(id_icon1).is_some());
        assert!(table.get_strip(id_icon2).is_some());
        assert!(table.get_strip(id_wp1).is_some());
        assert!(table.get_strip(id_wp2).is_some());
        table.end_frame();

        // On the next frame, unreferenced strips from the previous frame become evictable.
        table.begin_frame();
        let next = vec![5u8; 16];
        let id_next = table.intern(2, 2, &next);
        assert!(table.get_strip(id_next).is_some());
        assert!(table.len() <= 2);
        table.end_frame();
    }

    #[test]
    fn source_image_cache_evicts_lru_entries_under_budget() {
        let mut cache = SourceImageCache::with_limits(2, 1024);
        let src1 = ImageSource { uri: "nonexistent://one.png".into(), ..Default::default() };
        let src2 = ImageSource { uri: "nonexistent://two.png".into(), ..Default::default() };
        let src3 = ImageSource { uri: "nonexistent://three.png".into(), ..Default::default() };

        let _ = cache.resolve(&src1, None, 64);
        let _ = cache.resolve(&src2, None, 64);
        assert_eq!(cache.len(), 2);

        // Re-touch src1 so src2 is evicted when src3 is inserted.
        let _ = cache.resolve(&src1, None, 64);
        let _ = cache.resolve(&src3, None, 64);
        assert_eq!(cache.len(), 2);
        assert!(cache.entries.contains_key("nonexistent://one.png@64"));
        assert!(!cache.entries.contains_key("nonexistent://two.png@64"));
        assert!(cache.entries.contains_key("nonexistent://three.png@64"));
    }

    #[test]
    fn fit_to_argb_area_box_avoids_dark_alpha_fringes() {
        // 2x2 image: two white opaque pixels + two transparent black pixels.
        // Premultiplied area-box downscale to 1x1 must yield ~50% alpha PURE WHITE
        // (255, 255, 255), NOT dark gray (128, 128, 128) or nearest-neighbor 0%/100%.
        let src = DecodedImage {
            width: 2,
            height: 2,
            rgba: vec![
                255, 255, 255, 255, 0, 0, 0, 0,
                0, 0, 0, 0, 255, 255, 255, 255,
            ],
        };
        let out = fit_to_argb(
            &src,
            1,
            1,
            ResizeMode::Stretch,
            ObjectPosition::CENTER,
            None,
            1.0,
        );
        assert_eq!(out.len(), 4);
        assert!((out[0] as i32 - 128).abs() <= 1, "expected ~50% alpha, got {}", out[0]);
        assert_eq!(&out[1..4], &[255, 255, 255], "expected pure white without dark fringe");
    }

    #[cfg(feature = "svg")]
    #[test]
    fn inline_svg_skips_source_image_cache_and_caches_fitted_strips() {
        let mut src_cache = SourceImageCache::default();
        let mut table = ImageTable::new();
        let mut ops = Vec::new();
        let svg_uri = "data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><rect width='16' height='16' fill='%230A84FF'/></svg>";
        let src = ImageSource { uri: svg_uri.into(), ..Default::default() };

        table.emit_fitted_image(
            &src,
            &mut src_cache,
            None,
            0,
            0,
            32,
            32,
            ResizeMode::Contain,
            ObjectPosition::CENTER,
            None,
            1.0,
            200,
            200,
            &mut ops,
        );

        assert_eq!(ops.len(), 1);
        assert_eq!(table.len(), 1);
        assert_eq!(src_cache.len(), 0);
        assert_eq!(src_cache.total_bytes(), 0);
    }
}
