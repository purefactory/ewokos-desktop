//! Display-list op builders and input/display value types shared between
//! `nsh-platform-ewokos` and the on-device `/bin/nsh` runtime.

use serde_json::{Value, json};

/// Largest single rasterized strip in bytes (128 KiB = 32,768 ARGB pixels).
pub const MAX_IMAGE_BYTES: usize = 131_072;
/// Largest pixel count per interned strip (`w * h`).
pub const MAX_IMAGE_PIXELS: u32 = 32_768;

/// Pointer action delivered to [`crate::input::InputController`].
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PointerAction {
    /// A pointer button was pressed.
    Down,
    /// A pointer button was released.
    Up,
    /// The pointer moved.
    Move,
}

/// Key action delivered to [`crate::input::InputController`].
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum KeyAction {
    /// A key was pressed.
    Down,
    /// A key was released.
    Up,
}

/// Modifier bitmask (`1` Shift, `2` Ctrl, `4` Alt, `8` Meta).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct WireModifiers(pub u32);

impl WireModifiers {
    /// Converts modifier bits into NSH's [`nsh_core::keymap::Modifiers`].
    pub fn to_nsh(self) -> nsh_core::keymap::Modifiers {
        nsh_core::keymap::Modifiers {
            shift: (self.0 & 1) != 0,
            ctrl: (self.0 & 2) != 0,
            alt: (self.0 & 4) != 0,
            cmd: (self.0 & 8) != 0,
            alt_graph: false,
        }
    }
}

/// Display geometry reported by `deskd` in display pixels.
#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct DisplayInfo {
    /// Display width in pixels.
    pub width: u32,
    /// Display height in pixels.
    pub height: u32,
    /// Display shape: `"rect"`, `"round"`, or `"rounded_rect"`.
    pub shape: String,
    /// Corner radius of a `"rounded_rect"` display.
    pub radius: u32,
    /// Safe work-area rect `[x, y, w, h]`.
    pub safe: [i32; 4],
}

impl DisplayInfo {
    /// Serializes display geometry for `ewok.display.info` and `ewok.connected`.
    pub fn to_json(&self) -> Value {
        json!({
            "width": self.width,
            "height": self.height,
            "shape": self.shape,
            "radius": self.radius,
            "safe": {
                "x": self.safe[0],
                "y": self.safe[1],
                "width": self.safe[2],
                "height": self.safe[3],
            },
        })
    }
}

/// Sanitizes a window title to a single trimmed line without control chars.
pub fn sanitize_title(text: &str) -> String {
    text.chars()
        .map(|c| if c.is_control() { ' ' } else { c })
        .collect::<String>()
        .trim()
        .to_owned()
}

/// Converts an NSH [`nsh_core::Color`] (packed `0xRRGGBBAA`) scaled by
/// `opacity` directly into native EwokOS `0xAARRGGBB` without heap allocation.
#[inline]
pub fn color_to_argb(color: nsh_core::Color, opacity: f32) -> u32 {
    let r = (color.0 >> 24) & 0xff;
    let g = (color.0 >> 16) & 0xff;
    let b = (color.0 >> 8) & 0xff;
    let raw_a = color.0 & 0xff;
    let a = if opacity >= 0.999 {
        raw_a
    } else if opacity <= 0.0 {
        0
    } else {
        ((raw_a as f32 * opacity).round() as u32).min(255)
    };
    (a << 24) | (r << 16) | (g << 8) | b
}

/// Formats an NSH [`nsh_core::Color`] (packed `0xRRGGBBAA`) scaled by `opacity`
/// as `#rrggbb` (when opaque) or `#rrggbbaa`.
pub fn format_color(color: nsh_core::Color, opacity: f32) -> String {
    let r = (color.0 >> 24) & 0xff;
    let g = (color.0 >> 16) & 0xff;
    let b = (color.0 >> 8) & 0xff;
    let a = ((color.0 & 0xff) as f32 * opacity.clamp(0.0, 1.0))
        .round()
        .clamp(0.0, 255.0) as u32;
    if a == 0xff {
        format!("#{r:02x}{g:02x}{b:02x}")
    } else {
        format!("#{r:02x}{g:02x}{b:02x}{a:02x}")
    }
}

/// A filled rounded-rect op (`radius == 0` omits the field).
pub fn rect_op(x: i32, y: i32, w: i32, h: i32, fill: &str, radius: i32) -> Value {
    let mut op = json!({
        "op": "rect",
        "x": x,
        "y": y,
        "w": w,
        "h": h,
        "fill": fill,
    });
    if radius > 0 {
        op["radius"] = Value::from(radius);
    }
    op
}

/// A two-stop linear gradient rounded-rect op (`horizontal` = `"h"`, else `"v"`).
#[allow(clippy::too_many_arguments)]
pub fn gradient_op(
    x: i32,
    y: i32,
    w: i32,
    h: i32,
    fill: &str,
    fill_to: &str,
    horizontal: bool,
    radius: i32,
) -> Value {
    let mut op = json!({
        "op": "rect",
        "x": x,
        "y": y,
        "w": w,
        "h": h,
        "fill": fill,
        "fill_to": fill_to,
        "dir": if horizontal { "h" } else { "v" },
    });
    if radius > 0 {
        op["radius"] = Value::from(radius);
    }
    op
}

/// A rounded-rect outline/border op (`stroke` + `stroke_w`, no fill).
pub fn border_op(
    x: i32,
    y: i32,
    w: i32,
    h: i32,
    stroke: &str,
    stroke_w: i32,
    radius: i32,
) -> Value {
    let mut op = json!({
        "op": "rect",
        "x": x,
        "y": y,
        "w": w,
        "h": h,
        "stroke": stroke,
        "stroke_w": stroke_w.max(1),
    });
    if radius > 0 {
        op["radius"] = Value::from(radius);
    }
    op
}

/// A soft drop shadow op under a rounded rect.
#[allow(clippy::too_many_arguments)]
pub fn shadow_op(
    x: i32,
    y: i32,
    w: i32,
    h: i32,
    radius: i32,
    blur: i32,
    dx: i32,
    dy: i32,
    color: &str,
) -> Value {
    let mut op = json!({
        "op": "shadow",
        "x": x,
        "y": y,
        "w": w,
        "h": h,
        "blur": blur.max(1),
        "color": color,
    });
    if radius > 0 {
        op["radius"] = Value::from(radius);
    }
    if dx != 0 {
        op["dx"] = Value::from(dx);
    }
    if dy != 0 {
        op["dy"] = Value::from(dy);
    }
    op
}

/// Pushes a clip rectangle onto the renderer's clip stack.
pub fn clip_push_op(x: i32, y: i32, w: i32, h: i32) -> Value {
    json!({
        "op": "clip_push",
        "x": x,
        "y": y,
        "w": w,
        "h": h,
    })
}

/// Pops the top clip rectangle from the renderer's clip stack.
pub fn clip_pop_op() -> Value {
    json!({ "op": "clip_pop" })
}

/// One `text` op drawn at `(x, y)` with pixel `size`, `color`, optional `bold`,
/// and optional `font` role (`"ui"`, `"mono"`, `"title"`).
pub fn text_op(
    x: i32,
    y: i32,
    text: &str,
    size: u32,
    color: &str,
    bold: bool,
    font_role: Option<&str>,
) -> Value {
    let mut op = json!({
        "op": "text",
        "x": x,
        "y": y,
        "text": text,
        "size": size.max(1),
        "color": color,
    });
    if bold {
        op["bold"] = Value::Bool(true);
    }
    if let Some(role) = font_role {
        op["font"] = Value::String(role.to_owned());
    }
    op
}

/// One `image` op drawing interned bitmap strip `id` 1:1 at `(x, y)`.
pub fn image_op(id: u32, x: i32, y: i32) -> Value {
    json!({
        "op": "image",
        "id": id,
        "x": x,
        "y": y,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn formats_colors_and_ops() {
        assert_eq!(format_color(nsh_core::Color::rgba(0x10, 0x20, 0x30, 0xff), 1.0), "#102030");
        assert_eq!(format_color(nsh_core::Color::rgba(0x10, 0x20, 0x30, 0xff), 0.5), "#10203080");
        let r = rect_op(10, 20, 100, 50, "#ffffff", 8);
        assert_eq!(r["op"], "rect");
        assert_eq!(r["radius"], 8);
        let t = text_op(4, 8, "Hello", 18, "#ffffff", true, Some("mono"));
        assert_eq!(t["op"], "text");
        assert_eq!(t["bold"], true);
        assert_eq!(t["font"], "mono");
    }
}
