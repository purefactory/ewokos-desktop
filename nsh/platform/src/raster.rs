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
use serde_json::Value;

use crate::nsp::{self, MAX_IMAGE_BYTES, MAX_IMAGE_PIXELS};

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
        && let Ok(raster) = nsh_core::svg::rasterize(&raw, target_px.clamp(32, 2048))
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

/// Renders `src` into a `dst_w × dst_h` straight-alpha **A,R,G,B** buffer
/// (straight-alpha ARGB) with `resize_mode`, `position`, optional
/// `tint`, and `opacity`.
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
    if src.width == 0 || src.height == 0 || dst_w == 0 || dst_h == 0 || opacity <= 0.001 {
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

    for dy in 0..dst_h {
        let ny = (dy as f32 + 0.5 - fy) / fh;
        if !(0.0..1.0).contains(&ny) {
            continue;
        }
        let sy = ((ny * src.height as f32) as u32).min(src.height - 1);
        for dx in 0..dst_w {
            let nx = (dx as f32 + 0.5 - fx) / fw;
            if !(0.0..1.0).contains(&nx) {
                continue;
            }
            let sx = ((nx * src.width as f32) as u32).min(src.width - 1);
            let si = ((sy * src.width + sx) * 4) as usize;
            let (mut r, mut g, mut b, mut a) = (
                src.rgba[si],
                src.rgba[si + 1],
                src.rgba[si + 2],
                src.rgba[si + 3] as f32,
            );
            if let Some((tr, tg, tb, ta)) = tint_rgb {
                r = tr;
                g = tg;
                b = tb;
                a *= ta;
            }
            let alpha = (a * opacity.clamp(0.0, 1.0)).round().clamp(0.0, 255.0) as u8;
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
#[derive(Debug)]
pub struct ImageTable {
    entries: HashMap<u32, StoredStrip>,
    total_bytes: usize,
    max_strips: usize,
    max_bytes: usize,
    tick: Cell<u64>,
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
            total_bytes: 0,
            max_strips: max_strips.max(1),
            max_bytes: max_bytes.max(1),
            tick: Cell::new(0),
        }
    }

    /// Number of currently interned bitmap strips.
    pub fn len(&self) -> usize {
        self.entries.len()
    }

    /// Returns `true` when no strips are stored.
    pub fn is_empty(&self) -> bool {
        self.entries.is_empty()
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

    /// Emits `image` ops for an A,R,G,B bitmap placed at `(x, y)` inside a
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
        ops: &mut Vec<Value>,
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
        while row < ch && ops.len() < 4096 {
            let sh = (ch - row).min(rows_per_strip);
            let start = row as usize * row_bytes;
            let end = start + sh as usize * row_bytes;
            let strip = &cropped[start..end];
            debug_assert!(strip.len() <= MAX_IMAGE_BYTES);
            let id = self.intern(cw, sh, strip);
            ops.push(nsp::image_op(id, gx0, gy0 + row as i32));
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
}
