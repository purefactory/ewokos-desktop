//! Pixel-accurate [`nsh_core::TextEngine`] for EwokOS.
//!
//! Measures glyph advances directly from the same TrueType font EwokOS's
//! `fontd` loads (via `skrifa`), falling back to Unicode width heuristics if
//! no font file is available. Produces laid-out lines and styled runs that
//! [`crate::paint`] emits as pixel-positioned NSP `text` ops, so Taffy's
//! flexbox layout and `libdui`'s FreeType rendering match cleanly at any font
//! size (`8..=128 px`).

use std::{
    borrow::Cow,
    cell::RefCell,
    fs::File,
    io::{Read as _, Seek as _, SeekFrom},
    path::{Path, PathBuf},
    sync::Arc,
};

use nsh_core::{
    AttachmentAlignments, AttributedText, EllipsizeMode, Points, ResolvedTextStyle, Size,
    TextAlign, TextEngine, TextLayout, TextLine, TextOptions,
};
use skrifa::{MetadataProvider as _, instance::LocationRef, prelude::Size as SkrifaSize};
use unicode_linebreak::linebreaks;
use unicode_width::UnicodeWidthChar;

/// Default line-height multiplier when `ResolvedTextStyle::line_height == 0`
/// and no TTF font file is loaded.
const DEFAULT_LINE_HEIGHT_RATIO: f32 = 1.33;

/// Typographic vertical metrics of the UI font at a given pixel size, in pixels.
///
/// Matches FreeType's `face->size->metrics` so `platform` layout and `libdui`
/// rendering agree on baseline position and line box height to the sub-pixel.
#[derive(Debug, Clone, Copy)]
pub struct VerticalMetrics {
    /// Distance from the top of the face box to the baseline (positive).
    pub ascent: f32,
    /// Distance from the baseline to the bottom of the face box (positive).
    pub descent: f32,
    /// Natural line box height (`ascent + descent`, at least `px`).
    pub height: f32,
    /// Capital letter height above baseline (positive).
    pub cap_height: f32,
    /// Lowercase x height above baseline (positive).
    pub x_height: f32,
}

/// One styled run on a laid-out line.
#[derive(Debug, Clone)]
pub struct LaidRun {
    /// Horizontal offset from the text content box's left edge, in pixels.
    pub x: f32,
    /// Width of this run, in pixels.
    pub width: f32,
    /// Exact UTF-8 substring to draw.
    pub text: String,
    /// Resolved style of this run.
    pub style: ResolvedTextStyle,
}

/// One visual line produced by [`EwokTextEngine::layout`].
#[derive(Debug, Clone)]
pub struct LaidLine {
    /// Horizontal start of the line after paragraph alignment, in pixels.
    pub x: f32,
    /// Vertical top of the line box, in pixels.
    pub y: f32,
    /// Total typographic width of the line, in pixels.
    pub width: f32,
    /// Height of the line box, in pixels.
    pub height: f32,
    /// Typographic baseline offset from `y` (CSS half-leading), in pixels.
    pub baseline: f32,
    /// Dominant font size on this line.
    pub font_size: f32,
    /// UTF-16 start offset in the source [`AttributedText`].
    pub start_utf16: u32,
    /// UTF-16 end offset in the source [`AttributedText`].
    pub end_utf16: u32,
    /// Styled runs in visual left-to-right order.
    pub runs: Vec<LaidRun>,
}

/// Platform layout object stored inside [`TextLayout`].
#[derive(Debug, Clone)]
pub struct EwokTextLayout {
    /// Visual lines ready to draw.
    pub lines: Vec<LaidLine>,
    /// Final bounding size of the laid-out text.
    pub size: Size<Points>,
}

/// Compact run-length encoded codepoint advance range (`start..=end` inclusive).
#[derive(Debug, Clone, Copy)]
struct AdvanceRange {
    start: u32,
    end: u32,
    advance_units: u16,
}

/// Build-time pre-generated font metrics stored in `.rodata` so `--zygote`
/// child processes share one read-only copy via COW and skip per-process
/// SFNT/skrifa parsing entirely.
struct BuiltinFontMetrics {
    sfnt_dir_len: u32,
    sfnt_dir_hash: u64,
    units_per_em: f32,
    ascii_adv: [u16; 128],
    ranges: &'static [AdvanceRange],
    ascent_per_px: f32,
    descent_per_px: f32,
    leading_per_px: f32,
    cap_height_per_px: Option<f32>,
    x_height_per_px: Option<f32>,
}

include!(concat!(env!("OUT_DIR"), "/builtin_font_metrics.rs"));

/// TrueType metrics handle shared across text measurements.
///
/// Drops the raw TTF/OTF bytes (e.g. 24 MiB for `SarasaMonoSC-Regular.ttf`)
/// immediately after extracting compact font-unit advances and vertical ratios,
/// keeping steady-state footprint under ~50 KiB with O(1) ASCII and O(log N)
/// Unicode lookups. When the target font matches the build-time bundled font,
/// `ranges` points directly into `.rodata` with zero heap allocation.
struct FontMetrics {
    units_per_em: f32,
    ascii_adv: [u16; 128],
    ranges: Cow<'static, [AdvanceRange]>,
    ascent_per_px: f32,
    descent_per_px: f32,
    leading_per_px: f32,
    cap_height_per_px: Option<f32>,
    x_height_per_px: Option<f32>,
    /// O(1) pixel-size LUT (`8..=128`) so `paint_text` never recomputes metrics.
    vertical_cache: RefCell<[Option<VerticalMetrics>; 129]>,
}

/// Reads only the lightweight SFNT tables required for text metrics (`head`,
/// `hhea`, `maxp`, `hmtx`, `cmap`, `OS/2`) into a minimal synthetic SFNT
/// container (~200–400 KiB instead of reading a 24 MiB font with `glyf`
/// outlines into RAM). Returns `None` for non-SFNT files (e.g. `.ttc`) so the
/// caller can fall back to `std::fs::read`.
fn read_sfnt_metrics_tables(path: &Path) -> Option<Vec<u8>> {
    const KEEP_TAGS: &[[u8; 4]] = &[
        *b"head", *b"hhea", *b"maxp", *b"hmtx", *b"cmap", *b"OS/2",
    ];
    let mut file = File::open(path).ok()?;
    let mut hdr = [0u8; 12];
    file.read_exact(&mut hdr).ok()?;
    let sfnt_ver = u32::from_be_bytes([hdr[0], hdr[1], hdr[2], hdr[3]]);
    // Accept TrueType (0x00010000 / 'true') and OpenType CFF ('OTTO').
    if sfnt_ver != 0x0001_0000 && sfnt_ver != 0x7472_7565 && sfnt_ver != 0x4F54_544F {
        return None;
    }
    let num_tables = usize::from(u16::from_be_bytes([hdr[4], hdr[5]]));
    if num_tables == 0 || num_tables > 128 {
        return None;
    }
    let mut dir = vec![0u8; num_tables * 16];
    file.read_exact(&mut dir).ok()?;

    let mut picked: Vec<([u8; 4], u32, u32, u32)> = Vec::with_capacity(KEEP_TAGS.len());
    let mut total_data: usize = 0;
    for chunk in dir.chunks_exact(16) {
        let tag = [chunk[0], chunk[1], chunk[2], chunk[3]];
        if !KEEP_TAGS.contains(&tag) {
            continue;
        }
        let checksum = u32::from_be_bytes([chunk[4], chunk[5], chunk[6], chunk[7]]);
        let offset = u32::from_be_bytes([chunk[8], chunk[9], chunk[10], chunk[11]]);
        let length = u32::from_be_bytes([chunk[12], chunk[13], chunk[14], chunk[15]]);
        // Guard against corrupt or unreasonably huge tables (> 8 MiB).
        if length == 0 || length > 8 * 1024 * 1024 {
            return None;
        }
        let padded = ((length as usize) + 3) & !3;
        total_data = total_data.checked_add(padded)?;
        picked.push((tag, checksum, offset, length));
    }
    // Must contain at least `head`, `hhea`, `maxp`, `hmtx`, `cmap`.
    if picked.len() < 5 {
        return None;
    }
    picked.sort_unstable_by_key(|t| t.0);

    let out_tables = picked.len() as u16;
    let max_pow2 = out_tables.next_power_of_two() >> usize::from(!out_tables.is_power_of_two());
    let search_range = max_pow2 * 16;
    let entry_selector = max_pow2.trailing_zeros() as u16;
    let range_shift = out_tables * 16 - search_range;

    let header_len = 12 + picked.len() * 16;
    let mut out = vec![0u8; header_len + total_data];
    out[0..4].copy_from_slice(&hdr[0..4]);
    out[4..6].copy_from_slice(&out_tables.to_be_bytes());
    out[6..8].copy_from_slice(&search_range.to_be_bytes());
    out[8..10].copy_from_slice(&entry_selector.to_be_bytes());
    out[10..12].copy_from_slice(&range_shift.to_be_bytes());

    let mut cursor = header_len;
    for (idx, (tag, checksum, offset, length)) in picked.into_iter().enumerate() {
        let rec = 12 + idx * 16;
        out[rec..rec + 4].copy_from_slice(&tag);
        out[rec + 4..rec + 8].copy_from_slice(&checksum.to_be_bytes());
        out[rec + 8..rec + 12].copy_from_slice(&(cursor as u32).to_be_bytes());
        out[rec + 12..rec + 16].copy_from_slice(&length.to_be_bytes());

        file.seek(SeekFrom::Start(u64::from(offset))).ok()?;
        let len = length as usize;
        file.read_exact(&mut out[cursor..cursor + len]).ok()?;
        cursor += (len + 3) & !3;
    }
    Some(out)
}

impl FontMetrics {
    fn from_bytes(data: &[u8]) -> Option<Self> {
        let font = skrifa::FontRef::from_index(data, 0).ok()?;
        let m_unscaled = font.metrics(SkrifaSize::unscaled(), LocationRef::default());
        let upem = f32::from(m_unscaled.units_per_em);
        if !upem.is_finite() || upem <= 0.0 {
            return None;
        }

        let gm_unscaled = font.glyph_metrics(SkrifaSize::unscaled(), LocationRef::default());
        let mut ascii_adv = [0u16; 128];
        let mut non_ascii: Vec<(u32, u16)> = Vec::new();

        for (cp, gid) in font.charmap().mappings() {
            let Some(adv_f) = gm_unscaled.advance_width(gid) else {
                continue;
            };
            if adv_f <= 0.0 || !adv_f.is_finite() {
                continue;
            }
            let adv = adv_f.round().clamp(1.0, f32::from(u16::MAX)) as u16;
            if cp < 128 {
                ascii_adv[cp as usize] = adv;
            } else {
                non_ascii.push((cp, adv));
            }
        }

        non_ascii.sort_unstable_by_key(|&(cp, _)| cp);
        let mut ranges: Vec<AdvanceRange> = Vec::new();
        for (cp, adv) in non_ascii {
            if let Some(last) = ranges.last_mut() {
                if cp == last.end {
                    continue;
                }
                if cp == last.end + 1 && adv == last.advance_units {
                    last.end = cp;
                    continue;
                }
            }
            ranges.push(AdvanceRange {
                start: cp,
                end: cp,
                advance_units: adv,
            });
        }
        ranges.shrink_to_fit();

        Some(Self {
            units_per_em: upem,
            ascii_adv,
            ranges: Cow::Owned(ranges),
            ascent_per_px: m_unscaled.ascent / upem,
            descent_per_px: m_unscaled.descent / upem,
            leading_per_px: m_unscaled.leading / upem,
            cap_height_per_px: m_unscaled.cap_height.map(|v| v / upem),
            x_height_per_px: m_unscaled.x_height.map(|v| v / upem),
            vertical_cache: RefCell::new([None; 129]),
        })
    }

    /// Returns `.rodata`-backed pre-generated font metrics directly without
    /// opening or reading the TTF file. Callers should only invoke this after
    /// verifying that the on-disk font file matches the bundled font (e.g. via
    /// a per-boot verified marker in `/tmp`).
    fn from_builtin_static() -> Option<Self> {
        let builtin = BUILTIN_FONT_METRICS.as_ref()?;
        Some(Self {
            units_per_em: builtin.units_per_em,
            ascii_adv: builtin.ascii_adv,
            ranges: Cow::Borrowed(builtin.ranges),
            ascent_per_px: builtin.ascent_per_px,
            descent_per_px: builtin.descent_per_px,
            leading_per_px: builtin.leading_per_px,
            cap_height_per_px: builtin.cap_height_per_px,
            x_height_per_px: builtin.x_height_per_px,
            vertical_cache: RefCell::new([None; 129]),
        })
    }

    /// Zero-parse fast path: reads only the SFNT 12-byte header + table
    /// directory (~332 B in one `read()`, zero `fstat()`), hashes all table
    /// tags/checksums/offsets/lengths, and returns `.rodata`-backed metrics
    /// immediately on match (< 0.1 ms, zero heap allocation).
    fn from_builtin_path(path: &Path) -> Option<Self> {
        let builtin = BUILTIN_FONT_METRICS.as_ref()?;
        let expected_len = builtin.sfnt_dir_len as usize;
        if expected_len < 28 || expected_len > 12 + 128 * 16 {
            return None;
        }
        let mut file = File::open(path).ok()?;
        let mut buf = [0u8; 12 + 128 * 16];
        let slice = &mut buf[..expected_len];
        file.read_exact(slice).ok()?;
        let mut h: u64 = 0xcbf2_9ce4_8422_2325;
        for &b in slice.iter() {
            h ^= u64::from(b);
            h = h.wrapping_mul(0x0100_0000_01b3);
        }
        if h != builtin.sfnt_dir_hash {
            return None;
        }
        Some(Self {
            units_per_em: builtin.units_per_em,
            ascii_adv: builtin.ascii_adv,
            ranges: Cow::Borrowed(builtin.ranges),
            ascent_per_px: builtin.ascent_per_px,
            descent_per_px: builtin.descent_per_px,
            leading_per_px: builtin.leading_per_px,
            cap_height_per_px: builtin.cap_height_per_px,
            x_height_per_px: builtin.x_height_per_px,
            vertical_cache: RefCell::new([None; 129]),
        })
    }

    fn from_path(path: &Path) -> Option<Self> {
        if let Some(metrics) = Self::from_builtin_path(path) {
            return Some(metrics);
        }
        if let Some(mini) = read_sfnt_metrics_tables(path)
            && let Some(metrics) = Self::from_bytes(&mini)
        {
            return Some(metrics);
        }
        // Fallback for TTC collections or unusual tables: read full file,
        // extract compact tables, and drop the raw bytes immediately.
        let full = std::fs::read(path).ok()?;
        Self::from_bytes(&full)
    }

    #[inline]
    fn lookup_non_ascii(&self, cp: u32) -> u16 {
        let idx = self.ranges.partition_point(|r| r.end < cp);
        if let Some(r) = self.ranges.get(idx)
            && cp >= r.start
            && cp <= r.end
        {
            return r.advance_units;
        }
        0
    }

    fn advance(&self, ch: char, px: f32) -> f32 {
        let key_px = px.round().clamp(8.0, 256.0);
        let cp = ch as u32;
        let adv_units = if cp < 128 {
            self.ascii_adv[cp as usize]
        } else {
            self.lookup_non_ascii(cp)
        };
        if adv_units > 0 {
            f32::from(adv_units) * (key_px / self.units_per_em)
        } else {
            fallback_char_width(ch, key_px)
        }
    }

    fn vertical_metrics(&self, px: f32) -> VerticalMetrics {
        let key_px = px.round().clamp(8.0, 128.0) as usize;
        if let Some(cached) = self.vertical_cache.borrow()[key_px] {
            return cached;
        }
        let fpx = key_px as f32;
        let ascent = (self.ascent_per_px * fpx).max(fpx * 0.7);
        let descent = (-self.descent_per_px * fpx).max(fpx * 0.15);
        let leading = (self.leading_per_px * fpx).max(0.0);
        let height = (ascent + descent + leading).max(fpx);
        let cap_height = self
            .cap_height_per_px
            .map(|r| r * fpx)
            .filter(|&v| v > 0.0)
            .unwrap_or(fpx * 0.73);
        let x_height = self
            .x_height_per_px
            .map(|r| r * fpx)
            .filter(|&v| v > 0.0)
            .unwrap_or(fpx * 0.54);
        let computed = if ascent.is_finite() && descent.is_finite() && height.is_finite() {
            VerticalMetrics {
                ascent,
                descent,
                height,
                cap_height,
                x_height,
            }
        } else {
            fallback_vertical_metrics(fpx)
        };
        self.vertical_cache.borrow_mut()[key_px] = Some(computed);
        computed
    }
}

fn fallback_vertical_metrics(px: f32) -> VerticalMetrics {
    let ascent = px * 0.98;
    let descent = px * 0.32;
    VerticalMetrics {
        ascent,
        descent,
        height: (px * DEFAULT_LINE_HEIGHT_RATIO).max(ascent + descent),
        cap_height: px * 0.73,
        x_height: px * 0.54,
    }
}

/// Fallback advance width when no TTF font is loaded or a glyph is absent.
fn fallback_char_width(ch: char, px: f32) -> f32 {
    if ch == '\t' {
        return px * 2.0;
    }
    let w = ch.width().unwrap_or(1);
    if w >= 2 { px } else { px * 0.52 }
}

/// EwokOS pixel text engine.
#[derive(Clone)]
pub struct EwokTextEngine {
    font: Option<Arc<FontMetrics>>,
}

impl Default for EwokTextEngine {
    fn default() -> Self {
        Self::new(None)
    }
}

impl EwokTextEngine {
    /// Creates a text engine, optionally loading a TrueType/OpenType font file.
    /// When `font_path` is `None`, auto-discovers `SarasaMonoSC-Regular.ttf`
    /// from common local `ewokos-desktop` locations if present.
    pub fn new(font_path: Option<&Path>) -> Self {
        let candidate = font_path
            .map(PathBuf::from)
            .or_else(Self::discover_default_font);
        let font = candidate
            .and_then(|p| FontMetrics::from_path(&p))
            .map(Arc::new);
        Self { font }
    }

    /// Creates a text engine directly from the compile-time `.rodata` font
    /// metrics without touching the filesystem (zero I/O, zero heap allocation).
    pub fn from_builtin() -> Option<Self> {
        FontMetrics::from_builtin_static().map(|m| Self {
            font: Some(Arc::new(m)),
        })
    }

    /// Creates a text engine from raw TTF/OTF bytes (useful in tests).
    pub fn from_bytes(bytes: Vec<u8>) -> Self {
        Self {
            font: FontMetrics::from_bytes(&bytes).map(Arc::new),
        }
    }

    /// Returns `true` when metrics are backed directly by `.rodata` pre-generated
    /// static tables (zero heap allocation, COW-shared across Zygote children).
    pub fn uses_builtin_metrics(&self) -> bool {
        self.font
            .as_ref()
            .is_some_and(|f| matches!(f.ranges, Cow::Borrowed(_)))
    }

    fn discover_default_font() -> Option<PathBuf> {
        let mut candidates = Vec::new();
        if let Ok(env_path) = std::env::var("EWOKOS_FONT") {
            candidates.push(PathBuf::from(env_path));
        }
        if let Some(repo_root) = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .parent()
            .and_then(|p| p.parent())
        {
            candidates.push(repo_root.join("deploy/assets/fonts/SarasaMonoSC-Regular.ttf"));
        }
        candidates.push(PathBuf::from("deploy/assets/fonts/SarasaMonoSC-Regular.ttf"));
        candidates.into_iter().find(|p| p.is_file())
    }

    /// Measures one character's advance width at `style`.
    pub fn char_width(&self, ch: char, style: &ResolvedTextStyle) -> f32 {
        let px = style.font_size.0.clamp(8.0, 128.0);
        let base = match &self.font {
            Some(f) => f.advance(ch, px),
            None => fallback_char_width(ch, px),
        };
        (base + style.letter_spacing.0).max(0.0)
    }

    /// Measures a plain string at `px` pixels (used by `<TextInput>` caret layout).
    pub fn measure_plain(&self, text: &str, px: f32) -> f32 {
        let style = ResolvedTextStyle {
            font_size: Points(px.clamp(8.0, 128.0)),
            ..ResolvedTextStyle::default()
        };
        text.chars().map(|ch| self.char_width(ch, &style)).sum()
    }

    /// Exact typographic vertical metrics at `px` pixels (matching FreeType).
    pub fn vertical_metrics(&self, px: f32) -> VerticalMetrics {
        let px = px.clamp(8.0, 128.0);
        match &self.font {
            Some(f) => f.vertical_metrics(px),
            None => fallback_vertical_metrics(px),
        }
    }

    /// Natural line height for a resolved style.
    pub fn resolved_line_height(&self, style: &ResolvedTextStyle) -> f32 {
        let px = style.font_size.0.clamp(8.0, 128.0);
        let natural = self.vertical_metrics(px).height.ceil();
        if style.line_height.0 > 0.0 {
            return style.line_height.0.max(px);
        }
        if style.line_height_multiple > 0.0 {
            return (style.line_height_multiple * px).ceil().max(px);
        }
        natural
    }
}

/// Prepared character entry with its style and advance.
#[derive(Clone)]
struct StyledChar {
    ch: char,
    byte_end: usize,
    utf16_start: u32,
    utf16_end: u32,
    width: f32,
    line_height: f32,
    style: ResolvedTextStyle,
}

/// Prepared text ready for fast multi-width measurement and final layout.
pub struct EwokPrepared {
    text: String,
    chars: Vec<StyledChar>,
    align: TextAlign,
    max_lines: u32,
    ellipsize: EllipsizeMode,
    no_wrap: bool,
    rtl: bool,
    indent: f32,
    strut_height: f32,
    strut_font_size: f32,
    /// Byte offsets where Unicode line-breaking allows a soft wrap.
    break_bytes: Vec<usize>,
}

impl EwokTextEngine {
    fn layout_lines(&self, prepared: &EwokPrepared, max_width: Option<f32>) -> (Vec<LaidLine>, f32, f32) {
        let limit = if prepared.no_wrap {
            None
        } else {
            max_width.filter(|w| w.is_finite() && *w >= 0.0)
        };

        if prepared.chars.is_empty() {
            return (Vec::new(), 0.0, prepared.strut_height);
        }

        // Split into hard-break paragraphs on '\n'.
        let mut raw_lines: Vec<(usize, usize, bool)> = Vec::new(); // (char_start, char_end, is_first_of_para)
        let mut para_start = 0usize;
        while para_start <= prepared.chars.len() {
            let para_end = prepared.chars[para_start..]
                .iter()
                .position(|c| c.ch == '\n')
                .map_or(prepared.chars.len(), |i| para_start + i);
            self.wrap_paragraph(prepared, para_start, para_end, limit, &mut raw_lines);
            if para_end == prepared.chars.len() {
                break;
            }
            para_start = para_end + 1;
            if para_start == prepared.chars.len() {
                // Trailing empty line after final '\n'
                raw_lines.push((para_start, para_start, true));
                break;
            }
        }

        let truncated = prepared.max_lines > 0 && raw_lines.len() > prepared.max_lines as usize;
        if truncated {
            raw_lines.truncate(prepared.max_lines as usize);
        }

        let mut lines = Vec::with_capacity(raw_lines.len());
        let mut y = 0.0f32;
        let mut widest = 0.0f32;

        for (line_idx, &(start, end, is_first)) in raw_lines.iter().enumerate() {
            let indent = if is_first { prepared.indent } else { 0.0 };
            let is_last_truncated = truncated && line_idx + 1 == raw_lines.len();
            let mut line = self.build_line(
                prepared,
                start,
                end,
                indent,
                y,
                limit,
                is_last_truncated,
            );
            // Apply alignment if we know the box width.
            if let Some(box_w) = limit {
                let effective_align = match prepared.align {
                    TextAlign::Auto => {
                        if prepared.rtl {
                            TextAlign::Right
                        } else {
                            TextAlign::Left
                        }
                    }
                    other => other,
                };
                let offset = match effective_align {
                    TextAlign::Center => ((box_w - line.width) * 0.5).max(0.0),
                    TextAlign::Right => (box_w - line.width).max(0.0),
                    _ => 0.0,
                };
                if offset > 0.0 {
                    line.x += offset;
                    for run in &mut line.runs {
                        run.x += offset;
                    }
                }
            }
            widest = widest.max(line.width);
            y += line.height;
            lines.push(line);
        }

        (lines, widest, y)
    }

    fn wrap_paragraph(
        &self,
        prepared: &EwokPrepared,
        para_start: usize,
        para_end: usize,
        limit: Option<f32>,
        out: &mut Vec<(usize, usize, bool)>,
    ) {
        if para_start >= para_end {
            out.push((para_start, para_end, true));
            return;
        }
        let Some(max_w) = limit else {
            out.push((para_start, para_end, true));
            return;
        };

        let mut line_start = para_start;
        let mut is_first = true;
        while line_start < para_end {
            let avail = (max_w - if is_first { prepared.indent } else { 0.0 }).max(0.0);
            let mut width = 0.0f32;
            let mut idx = line_start;
            let mut last_break: Option<usize> = None;

            while idx < para_end {
                let sc = &prepared.chars[idx];
                // Allow trailing space to hang without forcing an early wrap.
                if width + sc.width > avail + 0.01 && idx > line_start && !sc.ch.is_whitespace() {
                    break;
                }
                width += sc.width;
                idx += 1;
                if idx < para_end
                    && prepared
                        .break_bytes
                        .binary_search(&sc.byte_end)
                        .is_ok()
                {
                    last_break = Some(idx);
                }
            }

            let line_end = if idx == para_end {
                para_end
            } else if let Some(brk) = last_break.filter(|&b| b > line_start) {
                brk
            } else {
                // Unbreakable long token: break at the last character that fit.
                idx.max(line_start + 1)
            };

            // Trim trailing spaces on wrapped lines so alignment looks crisp.
            let mut visible_end = line_end;
            if line_end < para_end {
                while visible_end > line_start && prepared.chars[visible_end - 1].ch == ' ' {
                    visible_end -= 1;
                }
            }
            out.push((line_start, visible_end, is_first));
            line_start = line_end;
            while line_start < para_end && prepared.chars[line_start].ch == ' ' {
                line_start += 1;
            }
            is_first = false;
        }
    }

    #[allow(clippy::too_many_arguments)]
    fn build_line(
        &self,
        prepared: &EwokPrepared,
        start: usize,
        end: usize,
        indent: f32,
        y: f32,
        limit: Option<f32>,
        add_ellipsis: bool,
    ) -> LaidLine {
        let mut chars_slice: Vec<StyledChar> = prepared.chars[start..end].to_vec();

        if add_ellipsis && prepared.ellipsize != EllipsizeMode::Clip && !chars_slice.is_empty() {
            let last_style = chars_slice.last().unwrap().style;
            let ell_w = self.char_width('…', &last_style);
            if let Some(max_w) = limit {
                let mut total: f32 = indent + chars_slice.iter().map(|c| c.width).sum::<f32>();
                while !chars_slice.is_empty() && total + ell_w > max_w {
                    total -= chars_slice.pop().unwrap().width;
                }
            }
            let end_u16 = chars_slice.last().map_or(0, |c| c.utf16_end);
            chars_slice.push(StyledChar {
                ch: '…',
                byte_end: 0,
                utf16_start: end_u16,
                utf16_end: end_u16,
                width: ell_w,
                line_height: self.resolved_line_height(&last_style),
                style: last_style,
            });
        }

        let (line_h, dom_font) = if chars_slice.is_empty() {
            (prepared.strut_height, prepared.strut_font_size)
        } else {
            let mut lh = 0.0f32;
            let mut df = 0.0f32;
            for sc in &chars_slice {
                if sc.line_height > lh {
                    lh = sc.line_height;
                }
                if sc.style.font_size.0 > df {
                    df = sc.style.font_size.0;
                }
            }
            (
                lh.max(prepared.strut_height.min(df * 1.5)),
                df.max(8.0),
            )
        };
        let dom_m = self.vertical_metrics(dom_font);
        let baseline = ((line_h - (dom_m.ascent + dom_m.descent)) * 0.5) + dom_m.ascent;

        let mut runs: Vec<LaidRun> = Vec::new();
        let mut pen_x = indent;
        for sc in &chars_slice {
            if let Some(last) = runs.last_mut()
                && last.style == sc.style
            {
                last.text.push(sc.ch);
                last.width += sc.width;
            } else {
                runs.push(LaidRun {
                    x: pen_x,
                    width: sc.width,
                    text: sc.ch.to_string(),
                    style: sc.style,
                });
            }
            pen_x += sc.width;
        }

        let start_utf16 = prepared.chars.get(start).map_or(0, |c| c.utf16_start);
        let end_utf16 = if end > start {
            prepared.chars[end - 1].utf16_end
        } else {
            start_utf16
        };

        LaidLine {
            x: indent,
            y,
            width: pen_x,
            height: line_h,
            baseline,
            font_size: dom_font,
            start_utf16,
            end_utf16,
            runs,
        }
    }
}

impl TextEngine for EwokTextEngine {
    type Prepared = EwokPrepared;

    fn prepare(&self, text: &AttributedText) -> Self::Prepared {
        self.prepare_with(text, &AttachmentAlignments::default(), &TextOptions::default())
    }

    fn prepare_with(
        &self,
        text: &AttributedText,
        _alignments: &AttachmentAlignments,
        options: &TextOptions,
    ) -> Self::Prepared {
        let default_style = text
            .paragraph_strut
            .or_else(|| text.spans.first().map(|s| s.style))
            .unwrap_or_default();

        let mut chars = Vec::with_capacity(text.text.len());
        let mut utf16_pos = 0u32;
        let mut span_idx = 0usize;

        for (byte_start, ch) in text.text.char_indices() {
            let byte_end = byte_start + ch.len_utf8();
            let u16_len = ch.len_utf16() as u32;
            let utf16_start = utf16_pos;
            let utf16_end = utf16_pos + u16_len;
            utf16_pos = utf16_end;

            while span_idx < text.spans.len() && text.spans[span_idx].end <= utf16_start {
                span_idx += 1;
            }
            let style = text
                .spans
                .get(span_idx)
                .filter(|s| utf16_start >= s.start && utf16_start < s.end)
                .map_or(default_style, |s| s.style);

            let width = if ch == '\n' || ch == '\r' {
                0.0
            } else {
                self.char_width(ch, &style)
            };
            let line_height = self.resolved_line_height(&style);
            chars.push(StyledChar {
                ch,
                byte_end,
                utf16_start,
                utf16_end,
                width,
                line_height,
                style,
            });
        }

        let break_bytes: Vec<usize> = linebreaks(&text.text).map(|(b, _)| b).collect();

        EwokPrepared {
            text: text.text.clone(),
            chars,
            align: text.align,
            max_lines: text.max_lines,
            ellipsize: text.ellipsize,
            no_wrap: text.no_wrap,
            rtl: text.rtl,
            indent: options.indent.map_or(0.0, |p| p.0),
            strut_height: self.resolved_line_height(&default_style),
            strut_font_size: default_style.font_size.0.clamp(8.0, 128.0),
            break_bytes,
        }
    }

    fn breaks_lines_greedily(&self) -> bool {
        true
    }

    fn first_baseline(&self, prepared: &Self::Prepared, _width: Points) -> Option<Points> {
        let m = self.vertical_metrics(prepared.strut_font_size);
        let bl = ((prepared.strut_height - (m.ascent + m.descent)) * 0.5) + m.ascent;
        Some(Points(bl.max(m.ascent)))
    }

    fn measure(&self, prepared: &Self::Prepared, max_width: Option<Points>) -> Size<Points> {
        let (_, w, h) = self.layout_lines(prepared, max_width.map(|p| p.0));
        Size::new(Points(w.ceil()), Points(h.ceil()))
    }

    fn layout(&self, prepared: &Self::Prepared, size: Size<Points>) -> TextLayout {
        let (lines, w, h) = self.layout_lines(prepared, Some(size.width.0.max(1.0)));
        let _ = &prepared.text;
        TextLayout(Arc::new(EwokTextLayout {
            lines,
            size: Size::new(Points(w.ceil()), Points(h.ceil())),
        }))
    }

    fn lines(&self, layout: &TextLayout) -> Vec<TextLine> {
        let Some(laid) = layout.downcast::<EwokTextLayout>() else {
            return Vec::new();
        };
        laid.lines
            .iter()
            .map(|l| {
                let m = self.vertical_metrics(l.font_size);
                TextLine {
                    text: String::new(),
                    start: l.start_utf16,
                    end: l.end_utf16,
                    x: Points(l.x),
                    y: Points(l.y),
                    width: Points(l.width),
                    height: Points(l.height),
                    ascender: Points(m.ascent),
                    descender: Points(m.descent),
                    cap_height: Points(m.cap_height),
                    x_height: Points(m.x_height),
                }
            })
            .collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use nsh_core::TextSpan;

    #[test]
    fn measures_and_wraps_multi_size_text() {
        let engine = EwokTextEngine::default();
        let style = ResolvedTextStyle {
            font_size: Points(24.0),
            ..ResolvedTextStyle::default()
        };
        let text = AttributedText {
            text: "Hello EwokOS custom GUI layout".into(),
            spans: vec![TextSpan {
                start: 0,
                end: 30,
                style,
            }],
            paragraph_strut: Some(style),
            ..AttributedText::default()
        };
        let prep = engine.prepare(&text);
        let unbounded = engine.measure(&prep, None);
        let wrapped = engine.measure(&prep, Some(Points(160.0)));
        assert!(unbounded.width.0 > wrapped.width.0);
        assert!(wrapped.height.0 > unbounded.height.0);
        let laid = engine.layout(&prep, wrapped);
        let inner = laid.downcast::<EwokTextLayout>().unwrap();
        assert!(inner.lines.len() >= 2);
    }

    #[test]
    fn vertical_metrics_and_half_leading_baseline_alignment() {
        let engine = EwokTextEngine::default();
        let style = ResolvedTextStyle {
            font_size: Points(20.0),
            line_height: Points(36.0),
            ..ResolvedTextStyle::default()
        };
        let text = AttributedText {
            text: "Aligned".into(),
            spans: vec![TextSpan {
                start: 0,
                end: 7,
                style,
            }],
            paragraph_strut: Some(style),
            ..AttributedText::default()
        };
        let prep = engine.prepare(&text);
        let m = engine.vertical_metrics(20.0);
        let size = engine.measure(&prep, None);
        let laid = engine.layout(&prep, size);
        let inner = laid.downcast::<EwokTextLayout>().unwrap();
        assert_eq!(inner.lines.len(), 1);
        let line = &inner.lines[0];
        let expected_top = (line.height - (m.ascent + m.descent)) * 0.5;
        let actual_top = line.baseline - m.ascent;
        assert!(
            (actual_top - expected_top).abs() < 0.01,
            "expected half-leading top {expected_top}, got {actual_top}"
        );
        let first_bl = engine.first_baseline(&prep, size.width).unwrap().0;
        assert!(
            (first_bl - line.baseline).abs() < 0.01,
            "first_baseline {first_bl} should match laid line baseline {}",
            line.baseline
        );
    }

    #[test]
    fn builtin_font_metrics_match_dynamic_sfnt_parse() {
        let font_path = Path::new(env!("CARGO_MANIFEST_DIR"))
            .join("../../deploy/assets/fonts/SarasaMonoSC-Regular.ttf");
        if !font_path.is_file() {
            return;
        }
        let builtin = FontMetrics::from_builtin_path(&font_path)
            .expect("bundled font must hit .rodata fast path");
        assert!(matches!(builtin.ranges, Cow::Borrowed(_)));
        let mini = read_sfnt_metrics_tables(&font_path).expect("SFNT metrics tables");
        let dynamic = FontMetrics::from_bytes(&mini).expect("dynamic skrifa parse");

        assert_eq!(builtin.units_per_em.to_bits(), dynamic.units_per_em.to_bits());
        assert_eq!(builtin.ascii_adv, dynamic.ascii_adv);
        assert_eq!(builtin.ranges.len(), dynamic.ranges.len());
        for (a, b) in builtin.ranges.iter().zip(dynamic.ranges.iter()) {
            assert_eq!((a.start, a.end, a.advance_units), (b.start, b.end, b.advance_units));
        }
        assert_eq!(builtin.ascent_per_px.to_bits(), dynamic.ascent_per_px.to_bits());
        assert_eq!(builtin.descent_per_px.to_bits(), dynamic.descent_per_px.to_bits());
        assert_eq!(builtin.leading_per_px.to_bits(), dynamic.leading_per_px.to_bits());
        assert_eq!(
            builtin.cap_height_per_px.map(f32::to_bits),
            dynamic.cap_height_per_px.map(f32::to_bits)
        );
        assert_eq!(
            builtin.x_height_per_px.map(f32::to_bits),
            dynamic.x_height_per_px.map(f32::to_bits)
        );
        for ch in ['A', ' ', '0', '中', '文', '—', '★'] {
            assert_eq!(builtin.advance(ch, 16.0), dynamic.advance(ch, 16.0));
        }
    }
}
