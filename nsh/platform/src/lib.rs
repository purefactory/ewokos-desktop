//! Native GUI platform library for Native Shell on EwokOS (`nsh-platform-ewokos`).
//!
//! Provides the shared pixel-layout UI pipeline used by the on-device `/bin/nsh`
//! runtime (`runtime/`) and host-side integration tests: Taffy pixel Flexbox
//! layout (`LocalEngine`), TrueType-backed pixel [`text::EwokTextEngine`],
//! retained [`tree::ViewTree`] driven by [`nsh_engine::MountSink`], pixel-accurate
//! hit-testing ([`input`]), `<Window>` surface tracking ([`windows`]), SVG/image
//! rasterization ([`raster`]), and display-list encoding ([`paint`]).

pub mod host;
pub mod input;
pub mod nsp;
pub mod paint;
pub mod raster;
pub mod services;
pub mod text;
pub mod tree;
pub mod windows;

pub use crate::{
    host::{
        DEFAULT_FONT_SCALE, EwokEnvironmentOptions, ewokos_environment, ewokos_environment_full,
        ewokos_environment_with_scale, ewokos_environment_with_ui_scale, infer_idiom,
    },
    input::{
        DESK_AXIS_UNIT, InputController, TouchAction, WHEEL_STEP_LOGICAL_PT, wheel_axis_to_px,
    },
    nsp::{DisplayInfo, KeyAction, PointerAction, WireModifiers},
    paint::{
        DEFAULT_CLEAR_ARGB, DrawCmd, FontRole, PaintedFrame, TRANSPARENT_CLEAR_ARGB, paint_root,
        paint_tree,
    },
    raster::{DecodedImage, ImageTable, SourceImageCache},
    text::{EwokTextEngine, EwokTextLayout},
    tree::{FocusedInputState, TreeSink, ViewNode, ViewTree},
    windows::{Role, Surface, Surfaces},
};
pub use nsh_engine::{App, Bundle};
