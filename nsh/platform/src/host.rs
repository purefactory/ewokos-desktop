//! EwokOS desktop GUI environment defaults for [`nsh_engine::LocalEngine`].

use nsh_core::{
    Points, Size,
    platform::{ColorScheme, Environment, Idiom, Os},
};

/// Default NSH text scale on EwokOS (`1.0×` — matches `nsh-core`'s neutral
/// baseline so text and layout share a 1:1 scale; overall HiDPI scaling should
/// be driven via `ui_scale` / logical display scale rather than text-only scaling).
pub const DEFAULT_FONT_SCALE: f32 = 1.0;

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

/// Builds the EwokOS `Environment` with a logical HiDPI `ui_scale` (`1.0`, `1.5`, `2.0`, …).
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
    let ui_scale = if ui_scale.is_finite() && ui_scale > 0.0 {
        ui_scale.clamp(0.5, 3.0)
    } else {
        1.0
    };
    Environment {
        window: Size::new(Points(width as f32), Points(height as f32)),
        os: Os::Linux,
        platform: Some("ewokos"),
        idiom: Idiom::Desktop,
        color_scheme,
        pixel_ratio: 1.0,
        font_scale: DEFAULT_FONT_SCALE,
        ui_scale,
        ..Environment::default()
    }
}
