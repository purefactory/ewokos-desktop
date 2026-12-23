//! Build-time pre-generation of `FontMetrics` for the bundled EwokOS UI font
//! (`deploy/assets/fonts/SarasaMonoSC-Regular.ttf`).
//!
//! Generating the run-length-encoded advance table into `.rodata` eliminates
//! ~45 ms of per-process SFNT table reads and `skrifa` cmap iteration at app
//! startup, and lets `/bin/nsh --zygote` share the metrics read-only via COW
//! across every isolated NSH app process.

use std::env;
use std::fs::{self, File};
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::Path;

use skrifa::MetadataProvider;
use skrifa::instance::{LocationRef, Size as SkrifaSize};

fn read_sfnt_metrics_tables(path: &Path) -> Option<Vec<u8>> {
    const KEEP_TAGS: &[[u8; 4]] = &[
        *b"head", *b"hhea", *b"maxp", *b"hmtx", *b"cmap", *b"OS/2",
    ];
    let mut file = File::open(path).ok()?;
    let mut hdr = [0u8; 12];
    file.read_exact(&mut hdr).ok()?;
    let sfnt_ver = u32::from_be_bytes([hdr[0], hdr[1], hdr[2], hdr[3]]);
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
        if length == 0 || length > 8 * 1024 * 1024 {
            return None;
        }
        let padded = ((length as usize) + 3) & !3;
        total_data = total_data.checked_add(padded)?;
        picked.push((tag, checksum, offset, length));
    }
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

fn format_opt_f32(v: Option<f32>) -> String {
    match v {
        Some(x) => format!("Some(f32::from_bits({:#010x}))", x.to_bits()),
        None => "None".to_string(),
    }
}

fn main() {
    println!("cargo:rerun-if-changed=build.rs");

    let manifest_dir = env::var("CARGO_MANIFEST_DIR").expect("CARGO_MANIFEST_DIR");
    let out_dir = env::var("OUT_DIR").expect("OUT_DIR");
    let out_path = Path::new(&out_dir).join("builtin_font_metrics.rs");

    let font_path = Path::new(&manifest_dir).join("../../deploy/assets/fonts/SarasaMonoSC-Regular.ttf");
    println!("cargo:rerun-if-changed={}", font_path.display());

    let generated = generate_metrics(&font_path);
    let mut out = File::create(&out_path).expect("create builtin_font_metrics.rs");
    out.write_all(generated.as_bytes())
        .expect("write builtin_font_metrics.rs");
}

fn fnv1a_64(bytes: &[u8]) -> u64 {
    let mut h: u64 = 0xcbf2_9ce4_8422_2325;
    for &b in bytes {
        h ^= u64::from(b);
        h = h.wrapping_mul(0x0100_0000_01b3);
    }
    h
}

/// Reads the SFNT 12-byte header + full table directory (`12 + num_tables * 16`
/// bytes) and returns `(dir_len, fnv1a_64(dir_bytes))`. Because every table
/// record contains `(tag, checksum, offset, length)` for every table in the
/// font, this uniquely fingerprints the font in a single tiny read with zero
/// `fstat` dependency.
fn sfnt_directory_fingerprint(path: &Path) -> Option<(u32, u64)> {
    let mut file = File::open(path).ok()?;
    let mut hdr = [0u8; 12];
    file.read_exact(&mut hdr).ok()?;
    let sfnt_ver = u32::from_be_bytes([hdr[0], hdr[1], hdr[2], hdr[3]]);
    if sfnt_ver != 0x0001_0000 && sfnt_ver != 0x7472_7565 && sfnt_ver != 0x4F54_544F {
        return None;
    }
    let num_tables = usize::from(u16::from_be_bytes([hdr[4], hdr[5]]));
    if num_tables == 0 || num_tables > 128 {
        return None;
    }
    let mut buf = vec![0u8; 12 + num_tables * 16];
    buf[..12].copy_from_slice(&hdr);
    file.read_exact(&mut buf[12..]).ok()?;
    Some((buf.len() as u32, fnv1a_64(&buf)))
}

fn generate_metrics(font_path: &Path) -> String {
    let fallback = String::from(
        "const BUILTIN_FONT_METRICS: Option<BuiltinFontMetrics> = None;\n",
    );
    let Some((sfnt_dir_len, sfnt_dir_hash)) = sfnt_directory_fingerprint(font_path) else {
        return fallback;
    };

    let data = match read_sfnt_metrics_tables(font_path) {
        Some(mini) => mini,
        None => match fs::read(font_path) {
            Ok(bytes) => bytes,
            Err(_) => return fallback,
        },
    };
    let Ok(font) = skrifa::FontRef::from_index(&data, 0) else {
        return fallback;
    };
    let m_unscaled = font.metrics(SkrifaSize::unscaled(), LocationRef::default());
    let upem = f32::from(m_unscaled.units_per_em);
    if !upem.is_finite() || upem <= 0.0 {
        return fallback;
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
    let mut ranges: Vec<(u32, u32, u16)> = Vec::new();
    for (cp, adv) in non_ascii {
        if let Some(last) = ranges.last_mut() {
            if cp == last.1 {
                continue;
            }
            if cp == last.1 + 1 && adv == last.2 {
                last.1 = cp;
                continue;
            }
        }
        ranges.push((cp, cp, adv));
    }

    let mut s = String::with_capacity(ranges.len() * 44 + 2048);
    s.push_str("static BUILTIN_FONT_RANGES: &[AdvanceRange] = &[\n");
    for (start, end, adv) in &ranges {
        s.push_str(&format!(
            "    AdvanceRange {{ start: {start}, end: {end}, advance_units: {adv} }},\n"
        ));
    }
    s.push_str("];\n\n");

    s.push_str("const BUILTIN_FONT_METRICS: Option<BuiltinFontMetrics> = Some(BuiltinFontMetrics {\n");
    s.push_str(&format!("    sfnt_dir_len: {sfnt_dir_len}u32,\n"));
    s.push_str(&format!("    sfnt_dir_hash: {sfnt_dir_hash:#018x}u64,\n"));
    s.push_str(&format!(
        "    units_per_em: f32::from_bits({:#010x}),\n",
        upem.to_bits()
    ));
    s.push_str("    ascii_adv: [");
    for (i, a) in ascii_adv.iter().enumerate() {
        if i > 0 {
            s.push_str(", ");
        }
        s.push_str(&format!("{a}u16"));
    }
    s.push_str("],\n");
    s.push_str("    ranges: BUILTIN_FONT_RANGES,\n");
    s.push_str(&format!(
        "    ascent_per_px: f32::from_bits({:#010x}),\n",
        (m_unscaled.ascent / upem).to_bits()
    ));
    s.push_str(&format!(
        "    descent_per_px: f32::from_bits({:#010x}),\n",
        (m_unscaled.descent / upem).to_bits()
    ));
    s.push_str(&format!(
        "    leading_per_px: f32::from_bits({:#010x}),\n",
        (m_unscaled.leading / upem).to_bits()
    ));
    s.push_str(&format!(
        "    cap_height_per_px: {},\n",
        format_opt_f32(m_unscaled.cap_height.map(|v| v / upem))
    ));
    s.push_str(&format!(
        "    x_height_per_px: {},\n",
        format_opt_f32(m_unscaled.x_height.map(|v| v / upem))
    ));
    s.push_str("});\n");
    s
}
