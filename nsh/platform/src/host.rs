//! EwokOS desktop/mobile GUI environment defaults for [`nsh_engine::LocalEngine`].

use nsh_core::{
    Edges, Points, Size,
    element::AdaptiveColor,
    platform::{ColorScheme, Environment, Idiom, Lifecycle, Os},
};

/// Default NSH text scale on EwokOS (`1.0×` — matches `nsh-core`'s neutral
/// baseline so text and layout share a 1:1 scale; overall HiDPI scaling should
/// be driven via `ui_scale` / logical display scale rather than text-only scaling).
pub const DEFAULT_FONT_SCALE: f32 = 1.0;

/// Full platform environment parameters derived from `deskd` v1.3 display,
/// safe-area insets, theme, and window lifecycle events.
#[derive(Debug, Clone, Copy)]
pub struct EwokEnvironmentOptions {
    /// Physical surface width in pixels.
    pub width: u32,
    /// Physical surface height in pixels.
    pub height: u32,
    /// Light or dark color scheme.
    pub color_scheme: ColorScheme,
    /// Optional ARGB8888 (`0xAARRGGBB`) system accent color (`0` = default).
    pub accent_argb: u32,
    /// Display scale factor (`1.0`, `1.5`, `2.0`, `3.0`).
    pub ui_scale: f32,
    /// Explicit idiom override (`None` infers from logical dimensions).
    pub idiom: Option<Idiom>,
    /// Safe-area insets in physical pixels `[top, right, bottom, left]`.
    pub safe_area_px: [i32; 4],
    /// Software keyboard height in physical pixels (`0` = hidden).
    pub keyboard_height_px: i32,
    /// Keyboard show/hide animation duration in milliseconds.
    pub keyboard_duration_ms: u32,
    /// App lifecycle state (`Active`, `Inactive`, `Background`).
    pub lifecycle: Lifecycle,
}

impl Default for EwokEnvironmentOptions {
    fn default() -> Self {
        Self {
            width: 1280,
            height: 720,
            color_scheme: ColorScheme::Dark,
            accent_argb: 0,
            ui_scale: 1.0,
            idiom: None,
            safe_area_px: [0, 0, 0, 0],
            keyboard_height_px: 0,
            keyboard_duration_ms: 0,
            lifecycle: Lifecycle::Active,
        }
    }
}

/// Infers `Idiom::Phone`, `Idiom::Pad`, or `Idiom::Desktop` from physical
/// display dimensions and HiDPI scale factor.
pub fn infer_idiom(width_px: u32, height_px: u32, ui_scale: f32) -> Idiom {
    let s = if ui_scale.is_finite() && ui_scale > 0.0 {
        ui_scale.clamp(0.5, 4.0)
    } else {
        1.0
    };
    let lw = width_px as f32 / s;
    let lh = height_px as f32 / s;
    let min_side = lw.min(lh);
    let max_side = lw.max(lh);
    if min_side <= 540.0 && max_side >= min_side * 1.45 {
        Idiom::Phone
    } else if min_side <= 900.0 && max_side <= 1200.0 && s >= 2.0 {
        Idiom::Pad
    } else {
        Idiom::Desktop
    }
}

/// Converts a `0xAARRGGBB` integer into an NSH `AdaptiveColor`.
fn argb_to_adaptive(argb: u32) -> Option<AdaptiveColor> {
    if argb == 0 {
        return None;
    }
    let rgb = argb & 0x00FF_FFFF;
    Some(AdaptiveColor::rgb(rgb, rgb))
}

/// Builds a complete EwokOS [`Environment`] from `opts`.
pub fn ewokos_environment_full(opts: &EwokEnvironmentOptions) -> Environment {
    let ui_scale = if opts.ui_scale.is_finite() && opts.ui_scale > 0.0 {
        opts.ui_scale.clamp(0.5, 4.0)
    } else {
        1.0
    };
    let idiom = opts
        .idiom
        .unwrap_or_else(|| infer_idiom(opts.width, opts.height, ui_scale));
    let safe_area = Edges {
        top: Points(opts.safe_area_px[0].max(0) as f32),
        right: Points(opts.safe_area_px[1].max(0) as f32),
        bottom: Points(opts.safe_area_px[2].max(0) as f32),
        left: Points(opts.safe_area_px[3].max(0) as f32),
    };
    Environment {
        window: Size::new(Points(opts.width as f32), Points(opts.height as f32)),
        os: Os::Linux,
        platform: Some("ewokos"),
        idiom,
        safe_area,
        keyboard_height: Points(opts.keyboard_height_px.max(0) as f32),
        keyboard_duration: opts.keyboard_duration_ms as f32,
        color_scheme: opts.color_scheme,
        accent_color: argb_to_adaptive(opts.accent_argb),
        pixel_ratio: 1.0,
        font_scale: DEFAULT_FONT_SCALE,
        ui_scale,
        lifecycle: opts.lifecycle,
        ..Environment::default()
    }
}

/// Builds the EwokOS desktop GUI [`Environment`] for a surface of `(width, height)` px.
pub fn ewokos_environment(width: u32, height: u32, color_scheme: ColorScheme) -> Environment {
    ewokos_environment_with_ui_scale(width, height, color_scheme, 1.0)
}

/// Builds the EwokOS `Environment` with an explicit display `font_scale`.
pub fn ewokos_environment_with_scale(
    width: u32,
    height: u32,
    color_scheme: ColorScheme,
    font_scale: f32,
) -> Environment {
    let font_scale = if font_scale.is_finite() && font_scale > 0.0 {
        font_scale
    } else {
        DEFAULT_FONT_SCALE
    };
    Environment {
        window: Size::new(Points(width as f32), Points(height as f32)),
        os: Os::Linux,
        platform: Some("ewokos"),
        idiom: Idiom::Desktop,
        color_scheme,
        pixel_ratio: 1.0,
        font_scale,
        ui_scale: 1.0,
        ..Environment::default()
    }
}

/// Builds the EwokOS `Environment` with a logical HiDPI `ui_scale` (`1.0`, `1.5`, `2.0`, `3.0`).
///
/// `width` and `height` are physical pixels; `nsh-core` divides them by `ui_scale`
/// for JS layout, sets `app.pixel_ratio = ui_scale`, scales all emitted `MountItem`
/// geometry/typography by `ui_scale` into physical pixels, and unscales pointer
/// events back into logical points.
pub fn ewokos_environment_with_ui_scale(
    width: u32,
    height: u32,
    color_scheme: ColorScheme,
    ui_scale: f32,
) -> Environment {
    ewokos_environment_full(&EwokEnvironmentOptions {
        width,
        height,
        color_scheme,
        ui_scale,
        ..EwokEnvironmentOptions::default()
    })
}
