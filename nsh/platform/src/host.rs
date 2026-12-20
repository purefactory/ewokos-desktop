//! EwokOS desktop GUI environment defaults for [`nsh_engine::LocalEngine`].

use nsh_core::{
    Points, Size,
    platform::{ColorScheme, Environment, Idiom, Os},
};

/// Default NSH text scale on EwokOS (`14 px` default -> `18 px`, legible on 1260×1680).
pub const DEFAULT_FONT_SCALE: f32 = 1.25;

/// Builds the EwokOS desktop GUI [`Environment`] for a surface of `(width, height)` px.
pub fn ewokos_environment(width: u32, height: u32, color_scheme: ColorScheme) -> Environment {
    ewokos_environment_with_scale(width, height, color_scheme, DEFAULT_FONT_SCALE)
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
