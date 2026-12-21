//! The app's `<Window>`s mapped onto `deskd` surfaces.
//!
//! Window model v2: the app's root is an invisible host; every window the
//! app opens (`<Window>`, `Window.open`) is a `deskd` window of its own,
//! painted from its root node. How an NSH window maps onto the Desk Protocol:
//!
//! | NSH                          | desk window type | flags                        |
//! |------------------------------|------------------|------------------------------|
//! | `level: "desktopIcon"` (fixed)| DESKTOP         | bottom layer, full display   |
//! | `level: "desktopIcon"`       | WIDGET           | alpha hit-test, mini-bar     |
//! | `kind: "panel"`              | PANEL            | fixed position, edge strut   |
//! | `kind: "popup"`              | POPUP            | fixed position, pointer grab |
//! | `kind: "overlay"`            | NOTIFICATION     | no input                     |
//! | `kind: "dialog"`             | DIALOG           | decorated unless frameless   |
//! | `kind: "normal"`             | NORMAL           | decorated unless frameless   |
//!
//! `frame: "none"` or `titleBar.style: "hidden"` drops deskd's decoration,
//! `focusable: false` never takes the keyboard, `taskbar: false` keeps the
//! window out of the shell's window list, `transparent` blends it.

use nsh_core::{
    NodeId,
    desktop::{
        OpenWindow, TitleBarStyle, WindowAttributes, WindowFrameStyle, WindowKind, WindowLevel,
        WindowPosition,
    },
};
use serde_json::{Value, json};

/// A window's content size when it opens without `defaultSize`.
pub const DEFAULT_SIZE: (u32, u32) = (800, 600);

impl Role {
    /// Whether a window of this role can own the implicit main surface (surface 0):
    /// the app's first document window, dialog, or desktop widget does, so a
    /// one-window app opens no second desk window.
    pub fn can_be_main(self) -> bool {
        matches!(self, Role::Normal | Role::Dialog | Role::Widget)
    }
}

/// The desk window role of a surface.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Role {
    /// A document window.
    Normal,
    /// A dialog.
    Dialog,
    /// A floating desktop widget (alpha hit-test, slim top mini-bar, body drag).
    Widget,
    /// An edge bar (menu bar, Dock, status bar).
    Panel,
    /// A menu or popover: fixed position, dismissed by a press outside it.
    Popup,
    /// The wallpaper / home screen under every other window.
    Desktop,
    /// A HUD or a toast that never takes input.
    Overlay,
}

impl Role {
    /// The wire name (`surface.role`).
    pub fn as_str(self) -> &'static str {
        match self {
            Role::Normal => "normal",
            Role::Dialog => "dialog",
            Role::Widget => "widget",
            Role::Panel => "panel",
            Role::Popup => "popup",
            Role::Desktop => "desktop",
            Role::Overlay => "overlay",
        }
    }

    /// The role of a window of `kind` at `level`.
    pub fn of(kind: WindowKind, level: Option<WindowLevel>) -> Role {
        if level == Some(WindowLevel::DesktopIcon) {
            return Role::Desktop;
        }
        match kind {
            WindowKind::Normal => Role::Normal,
            WindowKind::Dialog => Role::Dialog,
            WindowKind::Panel => Role::Panel,
            WindowKind::Popup => Role::Popup,
            WindowKind::Overlay => Role::Overlay,
        }
    }

    /// The role of a window given its full attributes: distinguishes the fixed,
    /// non-closable desktop wallpaper (`Role::Desktop`) from interactive/floating
    /// desktop widgets (`Role::Widget`) that also use `level: "desktopIcon"`.
    pub fn of_window(kind: WindowKind, attrs: &WindowAttributes) -> Role {
        if attrs.level == Some(WindowLevel::DesktopIcon) {
            if attrs.closable == Some(false) && attrs.movable == Some(false) {
                return Role::Desktop;
            }
            return Role::Widget;
        }
        Self::of(kind, attrs.level)
    }
}

/// One `<Window>` shown as a desk surface.
#[derive(Debug, Clone)]
pub struct Surface {
    /// The surface id (0 is the implicit main window).
    pub sid: u32,
    /// The window's root node.
    pub root: NodeId,
    /// The app's id for the window (`<Window id>`).
    pub id: String,
    /// Its title while the app gives it none (the main window: the app's).
    pub default_title: String,
    /// The window it belongs to; it closes with it.
    pub parent: Option<NodeId>,
    /// Its kind.
    pub kind: WindowKind,
    /// Its attributes, resolved by the core and updated by `SetAttributes`.
    pub attributes: WindowAttributes,
    /// Content origin on the display; `None` lets the window manager place it.
    pub position: Option<(i32, i32)>,
    /// Whether `defaultPosition: "center"` was requested (re-centered once display is known).
    pub centered: bool,
    /// Content size in pixels.
    pub size: (u32, u32),
    /// Shown (not hidden by the app or closed by a policy).
    pub visible: bool,
    /// A device image under the content (`ewok.window.background`).
    pub background: Option<Value>,
    /// The last frame sent on this connection (identical frames are skipped).
    pub last_frame: Option<(String, Vec<Value>)>,
}

impl Surface {
    /// A surface for `open`, on a display of `display` pixels when known,
    /// `fallback` pixels big without a `defaultSize`.
    pub fn open(
        sid: u32,
        root: NodeId,
        open: &OpenWindow,
        display: Option<(u32, u32)>,
        fallback: (u32, u32),
    ) -> Surface {
        let options = &open.options;
        let role = Role::of_window(options.kind, &options.attributes);
        let size = match (options.default_size, role, display) {
            (Some(size), _, _) => (
                size.width.0.round().max(1.0) as u32,
                size.height.0.round().max(1.0) as u32,
            ),
            (None, Role::Desktop, Some(display)) => display,
            _ => fallback,
        };
        let centered = matches!(options.default_position, Some(WindowPosition::Center));
        let position = match (options.default_position, display) {
            (Some(WindowPosition::At(p)), _) => Some((p.x.0.round() as i32, p.y.0.round() as i32)),
            (Some(WindowPosition::Center), Some((dw, dh))) => Some((
                (dw as i32 - size.0 as i32) / 2,
                (dh as i32 - size.1 as i32) / 2,
            )),
            _ if role == Role::Desktop => Some((0, 0)),
            _ => None,
        };
        Surface {
            sid,
            root,
            id: options.id.clone(),
            default_title: options.id.clone(),
            parent: open.parent,
            kind: options.kind,
            attributes: options.attributes.clone(),
            position,
            centered,
            size,
            visible: true,
            background: None,
            last_frame: None,
        }
    }

    /// Computes centered coordinates inside `safe = [sx, sy, sw, sh]` when `centered` is true.
    pub fn recenter_in(&mut self, safe: [i32; 4]) {
        if !self.centered {
            return;
        }
        let [sx, sy, sw, sh] = safe;
        let x = sx + (sw - self.size.0 as i32) / 2;
        // macOS optical center (~40% from top) for balanced visual weight above Dock.
        let y = sy + ((sh - self.size.1 as i32).max(0) * 2) / 5;
        self.position = Some((x.max(sx), y.max(sy)));
    }

    /// Its desk window role.
    pub fn role(&self) -> Role {
        Role::of_window(self.kind, &self.attributes)
    }

    /// Whether it blends over what is below (desktop widgets always clear to
    /// transparent so irregular shapes blend cleanly and pass alpha hit-testing
    /// even when `<Window transparent>` is omitted; opaque widgets simply fill
    /// their root `<View>`).
    pub fn transparent(&self) -> bool {
        self.role() == Role::Widget || self.attributes.transparent.unwrap_or(false)
    }

    /// Whether deskd draws its title bar and border.
    pub fn decorated(&self) -> bool {
        matches!(self.role(), Role::Normal | Role::Dialog)
            && self.attributes.frame != Some(WindowFrameStyle::None)
            && self
                .attributes
                .title_bar
                .is_none_or(|bar| bar.style != TitleBarStyle::Hidden)
    }

    /// Serialized surface metadata (used by tests and surface inspection).
    pub fn spec(&self) -> Value {
        let a = &self.attributes;
        let title = a.title.as_deref().filter(|t| !t.is_empty()).unwrap_or(&self.default_title);
        let resizable = a.resizable.unwrap_or(true);
        let normal = self.role() == Role::Normal;
        let mut spec = json!({
            "t": "surface",
            "sid": self.sid,
            "role": self.role().as_str(),
            "w": self.size.0,
            "h": self.size.1,
            "title": crate::nsp::sanitize_title(title),
            "window": self.id,
            "decorated": self.decorated(),
            "focusable": a.focusable.unwrap_or(true),
            "taskbar": a.taskbar.unwrap_or(normal),
            "resizable": resizable,
            "minimizable": a.minimizable.unwrap_or(normal),
            "maximizable": a.maximizable.unwrap_or(resizable && normal),
            "closable": a.closable.unwrap_or(true),
            "input": !a.passes_pointer(),
            "alpha": self.transparent(),
            "visible": self.visible,
            "background": self.background.clone().unwrap_or(Value::Null),
        });
        if let Some((x, y)) = self.position {
            spec["x"] = Value::from(x);
            spec["y"] = Value::from(y);
        }
        spec
    }

    /// Whether a press outside it closes it (`closeOnBlur`).
    pub fn closes_on_blur(&self) -> bool {
        self.attributes
            .close_on_blur
            .unwrap_or(self.role() == Role::Popup)
    }

    /// Whether the user's close press closes it (`closeOnPress`).
    pub fn closes_on_press(&self) -> bool {
        self.attributes.close_on_press.unwrap_or(true)
    }
}

/// The app's surfaces, by root node and by wire id.
#[derive(Debug, Default)]
pub struct Surfaces {
    list: Vec<Surface>,
    next_sid: u32,
}

impl Surfaces {
    /// Allocates the next surface id.
    pub fn next_sid(&mut self) -> u32 {
        self.next_sid += 1;
        self.next_sid
    }

    /// Adds `surface`.
    pub fn insert(&mut self, surface: Surface) {
        self.list.retain(|s| s.root != surface.root);
        self.list.push(surface);
    }

    /// Removes the surface of `root`.
    pub fn remove(&mut self, root: NodeId) -> Option<Surface> {
        let at = self.list.iter().position(|s| s.root == root)?;
        Some(self.list.remove(at))
    }

    /// The surface of window root `root`.
    pub fn by_root(&mut self, root: NodeId) -> Option<&mut Surface> {
        self.list.iter_mut().find(|s| s.root == root)
    }

    /// The surface with wire id `sid`.
    pub fn by_sid(&mut self, sid: u32) -> Option<&mut Surface> {
        self.list.iter_mut().find(|s| s.sid == sid)
    }

    /// The surface of the app's window `id` (`<Window id>`).
    pub fn by_window_id(&mut self, id: &str) -> Option<&mut Surface> {
        self.list.iter_mut().find(|s| s.id == id)
    }

    /// Every surface, in opening order.
    pub fn iter_mut(&mut self) -> impl Iterator<Item = &mut Surface> {
        self.list.iter_mut()
    }

    /// Whether any window is shown.
    pub fn any_visible(&self) -> bool {
        self.list.iter().any(|s| s.visible)
    }

    /// Whether the app has no window.
    pub fn is_empty(&self) -> bool {
        self.list.is_empty()
    }

    /// Whether a window owns surface 0 (the implicit main window).
    pub fn has_main(&self) -> bool {
        self.list.iter().any(|s| s.sid == 0)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn desktop_icon_distinguishes_wallpaper_from_widget() {
        // Wallpaper (Desktop.tsx): level=desktopIcon, closable=false, movable=false -> Role::Desktop
        let mut wall = WindowAttributes::default();
        wall.level = Some(WindowLevel::DesktopIcon);
        wall.closable = Some(false);
        wall.movable = Some(false);
        assert_eq!(Role::of_window(WindowKind::Normal, &wall), Role::Desktop);

        // Floating desktop widget: level=desktopIcon (default closable/movable) -> Role::Widget
        let mut widget = WindowAttributes::default();
        widget.level = Some(WindowLevel::DesktopIcon);
        assert_eq!(Role::of_window(WindowKind::Normal, &widget), Role::Widget);
        assert!(Role::Widget.can_be_main());
        assert_eq!(Role::Widget.as_str(), "widget");
    }
}
