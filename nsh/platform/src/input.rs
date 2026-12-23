//! Pixel-accurate hit-testing, hover/press/focus state tracking, scrolling,
//! and keyboard / `<TextInput>` handling for [`ViewTree`].

use std::time::Instant;

use nsh_core::{
    ContextMenuEvent, EventKind, EventPayload, KeyEvent, MouseButton, MouseEvent, NodeId,
    PasteBehavior, PasteEvent, PayloadValue, Point, PointerEvents, PointerType, Points, PressEvent,
    ROOT_ID, TouchEvent, TouchPhase, TouchPoint, ViewKind, WheelDelta, WheelEvent,
    element::SharedString,
    keymap::{Key as KeymapKey, KeyFocus, KeyMatch, Keystroke},
    platform::InputModality,
    tailwind::state as tw_state,
};
use nsh_engine::EngineControl;

use crate::{
    nsp::{KeyAction, PointerAction, WireModifiers},
    tree::{ViewNode, ViewTree},
};

/// Discrete touch contact transitions delivered by `deskd` v1.3.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TouchAction {
    /// Finger touched the screen.
    Down,
    /// Finger moved while in contact.
    Move,
    /// Finger lifted cleanly.
    Up,
    /// System gesture grab cancelled the contact.
    Cancel,
}

#[derive(Debug, Clone)]
struct ActiveTouch {
    id: u32,
    target: NodeId,
    path: Vec<NodeId>,
    start: Point<Points>,
    pos: Point<Points>,
    pressure: f32,
    scroll_node: Option<NodeId>,
    scrolling: bool,
}

#[derive(Debug, Clone, Copy)]
struct PointerScrollDrag {
    root: NodeId,
    scroll_node: NodeId,
    horizontal: bool,
    start: Point<Points>,
    last: Point<Points>,
    active: bool,
}

/// Interaction controller that translates raw NSP pointer/wheel/key/touch messages
/// into pixel-accurate NSH engine events and state updates.
pub struct InputController {
    /// Nodes currently in the hovered ancestor chain.
    hovered: Vec<NodeId>,
    /// Node currently pressed by the primary pointer button (and its press origin).
    pressed: Option<(NodeId, Point<Points>)>,
    /// Active pointer drag-to-scroll tracking for `<Scroll>` containers.
    pointer_scroll: Option<PointerScrollDrag>,
    /// Last pointer position in surface pixels.
    last_pos: Point<Points>,
    /// Last click timestamp + position + click count (for double-click detection).
    last_click: Option<(Instant, Point<Points>, u32)>,
    /// Last `<Input>` click for double-click select-all without disturbing `last_click`.
    last_input_click: Option<(Instant, NodeId, Point<Points>)>,
    /// Monotonic epoch for `KeyEvent::timestamp`.
    epoch: Instant,
    /// Root of the surface the current event belongs to: the main tree
    /// ([`ROOT_ID`]) or a `<Window>` root shown on a surface of its own.
    root: NodeId,
    /// Plain-text clipboard synced with the EwokOS desktop clipboard.
    clipboard: String,
    /// Pending clipboard text to publish back to the desktop (`deskd`).
    pending_clipboard: Option<String>,
    /// Whether the most recent `PointerAction::Down` hit an interactive node
    /// (pressable control, `<Input>`, or explicit mouse handler). Used by
    /// desktop widgets to initiate blank-area window dragging automatically.
    last_down_interactive: bool,
    /// Currently active multi-touch contacts (in surface coordinates).
    touches: Vec<ActiveTouch>,
    /// Key code currently held down (for keymap auto-repeat detection).
    held_key: Option<String>,
}

impl Default for InputController {
    fn default() -> Self {
        Self::new()
    }
}

impl InputController {
    /// Creates a new interaction controller.
    pub fn new() -> Self {
        Self {
            hovered: Vec::new(),
            pressed: None,
            pointer_scroll: None,
            last_pos: Point::default(),
            last_click: None,
            last_input_click: None,
            epoch: Instant::now(),
            root: ROOT_ID,
            clipboard: String::new(),
            pending_clipboard: None,
            last_down_interactive: false,
            touches: Vec::new(),
            held_key: None,
        }
    }

    /// Returns whether the last `PointerAction::Down` hit an interactive element.
    pub fn last_down_interactive(&self) -> bool {
        self.last_down_interactive
    }

    /// Updates the local clipboard cache from the desktop (`deskd` clipboard event).
    pub fn set_clipboard(&mut self, text: String) {
        self.clipboard = text;
    }

    /// Returns any clipboard text written by a copy/cut shortcut since the last call.
    pub fn take_clipboard_update(&mut self) -> Option<String> {
        self.pending_clipboard.take()
    }

    /// Routes the next events to the surface whose tree starts at `root`.
    pub fn set_root(&mut self, root: NodeId) {
        self.root = root;
    }

    /// Cancels any active pointer press or drag-scroll (e.g. when the compositor
    /// takes over an interactive window move/resize and consumes the mouse-up).
    pub fn cancel_press(&mut self, tree: &mut ViewTree, control: &EngineControl) {
        self.pointer_scroll = None;
        if let Some((pressed_id, _)) = self.pressed.take() {
            set_node_state_bit(tree, control, pressed_id, tw_state::PRESSED, false);
        }
    }

    /// Handles a pointer event (`down`, `up`, `move`) in content pixels.
    #[allow(clippy::too_many_arguments)]
    pub fn handle_pointer(
        &mut self,
        tree: &mut ViewTree,
        control: &EngineControl,
        action: PointerAction,
        x: i32,
        y: i32,
        button: u32,
        mods: WireModifiers,
    ) {
        let page = Point {
            x: Points(x as f32),
            y: Points(y as f32),
        };
        self.last_pos = page;
        let nsh_mods = mods.to_nsh();
        let mb = map_button(button);

        match action {
            PointerAction::Move => {
                // Pointer drag-to-scroll on `<Scroll>` containers (supports both
                // horizontal tab/chip bars and vertical panes via mouse/trackpad drag).
                if let Some(mut ps) = self.pointer_scroll
                    && ps.root == self.root
                {
                    let dx = page.x.0 - ps.last.x.0;
                    let dy = page.y.0 - ps.last.y.0;
                    let total_dx = page.x.0 - ps.start.x.0;
                    let total_dy = page.y.0 - ps.start.y.0;
                    let mut delta_to_apply: Option<(f32, f32)> = None;

                    if !ps.active {
                        let crossed = if ps.horizontal {
                            total_dx.abs() >= 6.0 && total_dx.abs() >= total_dy.abs() * 0.75
                        } else {
                            total_dy.abs() >= 6.0 && total_dy.abs() >= total_dx.abs() * 0.75
                        };
                        let cross_axis = if ps.horizontal {
                            total_dy.abs() >= 10.0 && total_dy.abs() > total_dx.abs() * 1.15
                        } else {
                            total_dx.abs() >= 10.0 && total_dx.abs() > total_dy.abs() * 1.15
                        };
                        if crossed {
                            ps.active = true;
                            if let Some((pid, _)) = self.pressed.take() {
                                set_node_state_bit(tree, control, pid, tw_state::PRESSED, false);
                            }
                            delta_to_apply = Some((-total_dx, -total_dy));
                        } else if cross_axis {
                            // Cross-axis gesture committed (e.g. vertical swipe-up inside a
                            // horizontal card deck): relinquish scroll tracking so diagonal
                            // motion cannot hijack mid-gesture.
                            self.pointer_scroll = None;
                        }
                    } else {
                        delta_to_apply = Some((-dx, -dy));
                    }

                    if self.pointer_scroll.is_some() {
                        ps.last = page;
                        self.pointer_scroll = Some(ps);
                    }

                    if let Some((sdx, sdy)) = delta_to_apply {
                        if let Some(snode) = tree.nodes.get_mut(&ps.scroll_node) {
                            let max_x = (snode.scroll.content_size.width.0
                                - snode.frame.size.width.0)
                                .max(0.0);
                            let max_y = (snode.scroll.content_size.height.0
                                - snode.frame.size.height.0)
                                .max(0.0);
                            if ps.horizontal {
                                snode.scroll.offset.x =
                                    Points((snode.scroll.offset.x.0 + sdx).clamp(0.0, max_x));
                            } else {
                                snode.scroll.offset.y =
                                    Points((snode.scroll.offset.y.0 + sdy).clamp(0.0, max_y));
                            }
                            snode.scroll.note_user_scroll();
                            let offset = snode.scroll.offset;
                            let applied = snode.scroll.applied;
                            tree.mark_root_dirty(self.root);
                            control.scroll(ps.scroll_node, offset, applied);
                        }
                        return;
                    }
                }

                let hit = hit_test_in(tree, self.root, page.x.0, page.y.0);
                self.update_hover(tree, control, hit, page, nsh_mods);
                if let Some(target) = hit {
                    for nid in tree.ancestors(target) {
                        if let Some(node) = tree.nodes.get(&nid)
                            && node.events.contains(EventKind::MouseMove)
                        {
                            let local = to_local(tree, nid, page);
                            let pressed_btn = self.pressed.map(|_| MouseButton::Left);
                            control.dispatch_event(
                                nid,
                                EventKind::MouseMove,
                                EventPayload::Mouse(MouseEvent::new(
                                    local,
                                    page,
                                    nsh_mods,
                                    pressed_btn,
                                )),
                            );
                        }
                    }
                }
            }
            PointerAction::Down => {
                self.last_down_interactive = false;
                self.pointer_scroll = None;
                control.set_input_modality(InputModality::Pointer);
                let hit = hit_test_in(tree, self.root, page.x.0, page.y.0);
                self.update_hover(tree, control, hit, page, nsh_mods);

                // Secondary click -> ContextMenu.
                if mb == MouseButton::Right {
                    if let Some(target) = hit {
                        for nid in tree.ancestors(target) {
                            if let Some(node) = tree.nodes.get(&nid)
                                && node.events.contains(EventKind::ContextMenu)
                            {
                                self.last_down_interactive = true;
                                let local = to_local(tree, nid, page);
                                control.dispatch_event(
                                    nid,
                                    EventKind::ContextMenu,
                                    EventPayload::ContextMenu(ContextMenuEvent::new(
                                        local,
                                        page,
                                        nsh_mods,
                                        Some(PointerType::Mouse),
                                    )),
                                );
                                break;
                            }
                        }
                    }
                    return;
                }

                // Update keyboard focus if clicking a focusable node or input.
                let new_focus = hit.and_then(|t| find_focus_target(tree, t));
                self.set_focus(tree, control, new_focus);

                // Double-clicking an `<Input>` selects all text; single-click clears selection.
                if let Some(fid) = new_focus
                    && let Some(node) = tree.nodes.get_mut(&fid)
                    && node.kind == ViewKind::Input
                {
                    self.last_down_interactive = true;
                    let now = Instant::now();
                    let is_dbl = self.last_input_click.is_some_and(|(t, prev_id, p)| {
                        prev_id == fid
                            && now.duration_since(t).as_millis() <= 450
                            && (p.x.0 - page.x.0).abs() <= 6.0
                            && (p.y.0 - page.y.0).abs() <= 6.0
                    });
                    if is_dbl {
                        node.input.select_all();
                        self.last_input_click = None;
                        tree.mark_root_dirty(self.root);
                    } else {
                        if node.input.selection_anchor.is_some() {
                            node.input.clear_selection();
                            tree.mark_root_dirty(self.root);
                        }
                        self.last_input_click = Some((now, fid, page));
                    }
                } else {
                    self.last_input_click = None;
                }

                // Track nearest scrollable `<Scroll>` ancestor for pointer drag-to-scroll
                // unless an inner `<Input>` or explicit `MouseMove` handler owns dragging.
                if let Some(target) = hit {
                    for nid in tree.ancestors(target) {
                        let Some(node) = tree.nodes.get(&nid) else {
                            continue;
                        };
                        if node.kind == ViewKind::Input
                            || node.events.contains(EventKind::MouseMove)
                        {
                            break;
                        }
                        if node.kind == ViewKind::Scroll {
                            let max_x = (node.scroll.content_size.width.0
                                - node.frame.size.width.0)
                                .max(0.0);
                            let max_y = (node.scroll.content_size.height.0
                                - node.frame.size.height.0)
                                .max(0.0);
                            if (node.scroll.horizontal && max_x > 0.5)
                                || (!node.scroll.horizontal && max_y > 0.5)
                            {
                                self.last_down_interactive = true;
                                self.pointer_scroll = Some(PointerScrollDrag {
                                    root: self.root,
                                    scroll_node: nid,
                                    horizontal: node.scroll.horizontal,
                                    start: page,
                                    last: page,
                                    active: false,
                                });
                                break;
                            }
                        }
                    }
                }

                // Find nearest pressable ancestor.
                if let Some(target) = hit
                    && let Some(press_target) = find_press_target(tree, target)
                {
                    self.last_down_interactive = true;
                    self.pressed = Some((press_target, page));
                    set_node_state_bit(tree, control, press_target, tw_state::PRESSED, true);
                    if let Some(node) = tree.nodes.get(&press_target)
                        && node.events.contains(EventKind::PressDown)
                    {
                        let local = to_local(tree, press_target, page);
                        control.dispatch_event(
                            press_target,
                            EventKind::PressDown,
                            EventPayload::Press(PressEvent {
                                position: local,
                                page_position: page,
                                modifiers: nsh_mods,
                                clicks: 1,
                            }),
                        );
                    }
                }
            }
            PointerAction::Up => {
                let was_scrolling = self
                    .pointer_scroll
                    .take()
                    .map(|ps| ps.active)
                    .unwrap_or(false);
                if was_scrolling {
                    if let Some((pressed_id, _)) = self.pressed.take() {
                        set_node_state_bit(tree, control, pressed_id, tw_state::PRESSED, false);
                    }
                    return;
                }
                let hit = hit_test_in(tree, self.root, page.x.0, page.y.0);
                if let Some((pressed_id, _)) = self.pressed.take() {
                    set_node_state_bit(tree, control, pressed_id, tw_state::PRESSED, false);
                    let local = to_local(tree, pressed_id, page);
                    let clicks = self.register_click(page);
                    let press_ev = PressEvent {
                        position: local,
                        page_position: page,
                        modifiers: nsh_mods,
                        clicks,
                    };
                    if let Some(node) = tree.nodes.get(&pressed_id) {
                        if node.events.contains(EventKind::PressUp) {
                            control.dispatch_event(
                                pressed_id,
                                EventKind::PressUp,
                                EventPayload::Press(press_ev),
                            );
                        }
                        // Fire `Press` when released over the pressed view or its subtree.
                        let still_inside = hit
                            .map(|h| tree.ancestors(h).contains(&pressed_id))
                            .unwrap_or(false);
                        if still_inside && node.events.contains(EventKind::Press) {
                            control.dispatch_event(
                                pressed_id,
                                EventKind::Press,
                                EventPayload::Press(press_ev),
                            );
                        }
                    }
                }
                if let Some(target) = hit {
                    for nid in tree.ancestors(target) {
                        if let Some(node) = tree.nodes.get(&nid)
                            && node.events.contains(EventKind::MouseUp)
                        {
                            let local = to_local(tree, nid, page);
                            control.dispatch_event(
                                nid,
                                EventKind::MouseUp,
                                EventPayload::Mouse(MouseEvent::released(
                                    local, page, nsh_mods, mb,
                                )),
                            );
                        }
                    }
                }
            }
        }
    }

    /// Handles a mouse wheel scroll event at `(x, y)` with pixel deltas `(dx, dy)`.
    #[allow(clippy::too_many_arguments)]
    pub fn handle_wheel(
        &mut self,
        tree: &mut ViewTree,
        control: &EngineControl,
        x: i32,
        y: i32,
        dx: i32,
        dy: i32,
        mods: WireModifiers,
    ) {
        let page = Point {
            x: Points(x as f32),
            y: Points(y as f32),
        };
        let Some(hit) = hit_test_in(tree, self.root, page.x.0, page.y.0) else {
            return;
        };
        let nsh_mods = mods.to_nsh();
        for nid in tree.ancestors(hit) {
            let Some(node) = tree.nodes.get(&nid) else {
                continue;
            };
            if node.events.contains(EventKind::Wheel) {
                let local = to_local(tree, nid, page);
                control.dispatch_event(
                    nid,
                    EventKind::Wheel,
                    EventPayload::Wheel(WheelEvent::new(
                        local,
                        page,
                        WheelDelta::Points(Point {
                            x: Points(dx as f32),
                            y: Points(dy as f32),
                        }),
                        nsh_mods,
                    )),
                );
                return;
            }
            if node.kind == ViewKind::Scroll {
                let horizontal = node.scroll.horizontal;
                let max_x = (node.scroll.content_size.width.0 - node.frame.size.width.0).max(0.0);
                let max_y = (node.scroll.content_size.height.0 - node.frame.size.height.0).max(0.0);
                let can_scroll = if horizontal { max_x > 0.5 } else { max_y > 0.5 };
                if !can_scroll {
                    continue;
                }
                if let Some(snode) = tree.nodes.get_mut(&nid) {
                    if horizontal {
                        let step = if dx != 0 { dx as f32 } else { dy as f32 };
                        snode.scroll.offset.x = Points((snode.scroll.offset.x.0 + step).clamp(0.0, max_x));
                    } else {
                        snode.scroll.offset.y = Points((snode.scroll.offset.y.0 + dy as f32).clamp(0.0, max_y));
                    }
                    snode.scroll.note_user_scroll();
                    let offset = snode.scroll.offset;
                    let applied = snode.scroll.applied;
                    tree.mark_root_dirty(self.root);
                    control.scroll(nid, offset, applied);
                    return;
                }
            }
        }
    }

    /// Handles a native multi-touch contact (`Down`, `Move`, `Up`, `Cancel`) in
    /// surface coordinates. Dispatches NSH `Touch` responder events, drives
    /// direct finger-drag scrolling on `<Scroll>` containers, and synthesizes
    /// press/tap events for pressable controls when the finger doesn't scroll
    /// or get cancelled by a system gesture grab.
    #[allow(clippy::too_many_arguments)]
    pub fn handle_touch(
        &mut self,
        tree: &mut ViewTree,
        control: &EngineControl,
        action: TouchAction,
        touch_id: u32,
        x: i32,
        y: i32,
        pressure: f32,
    ) {
        let page = Point {
            x: Points(x as f32),
            y: Points(y as f32),
        };
        let norm_pressure = if pressure.is_finite() {
            pressure.clamp(0.0, 1.0)
        } else {
            0.5
        };
        let timestamp = self.epoch.elapsed().as_secs_f64() * 1000.0;
        let mods = WireModifiers(0).to_nsh();

        match action {
            TouchAction::Down => {
                control.set_input_modality(InputModality::Pointer);
                let hit = hit_test_in(tree, self.root, page.x.0, page.y.0);
                let target = hit.unwrap_or(self.root);
                let mut path = Vec::new();
                let mut scroll_node = None;
                for nid in tree.ancestors(target) {
                    if let Some(node) = tree.nodes.get(&nid) {
                        if node.events.contains(EventKind::Touch) {
                            path.push(nid);
                        }
                        if scroll_node.is_none() && node.kind == ViewKind::Scroll {
                            let max_x = (node.scroll.content_size.width.0 - node.frame.size.width.0)
                                .max(0.0);
                            let max_y = (node.scroll.content_size.height.0
                                - node.frame.size.height.0)
                                .max(0.0);
                            if (node.scroll.horizontal && max_x > 0.5)
                                || (!node.scroll.horizontal && max_y > 0.5)
                            {
                                scroll_node = Some(nid);
                            }
                        }
                    }
                }
                self.touches.retain(|t| t.id != touch_id);
                let is_primary = self.touches.is_empty();
                self.touches.push(ActiveTouch {
                    id: touch_id,
                    target,
                    path,
                    start: page,
                    pos: page,
                    pressure: if norm_pressure > 0.0 {
                        norm_pressure
                    } else {
                        0.5
                    },
                    scroll_node,
                    scrolling: false,
                });

                self.dispatch_touch_event(tree, control, TouchPhase::Start, touch_id, timestamp, mods);

                if is_primary {
                    let new_focus = hit.and_then(|t| find_focus_target(tree, t));
                    self.set_focus(tree, control, new_focus);
                    if let Some(t) = hit
                        && let Some(press_target) = find_press_target(tree, t)
                    {
                        self.pressed = Some((press_target, page));
                        set_node_state_bit(tree, control, press_target, tw_state::PRESSED, true);
                        if let Some(node) = tree.nodes.get(&press_target)
                            && node.events.contains(EventKind::PressDown)
                        {
                            let local = to_local(tree, press_target, page);
                            control.dispatch_event(
                                press_target,
                                EventKind::PressDown,
                                EventPayload::Press(PressEvent {
                                    position: local,
                                    page_position: page,
                                    modifiers: mods,
                                    clicks: 1,
                                }),
                            );
                        }
                    }
                }
            }
            TouchAction::Move => {
                let mut scroll_update: Option<(NodeId, f32, f32)> = None;
                let mut cancel_press = false;
                if let Some(t) = self.touches.iter_mut().find(|t| t.id == touch_id) {
                    let dx = page.x.0 - t.pos.x.0;
                    let dy = page.y.0 - t.pos.y.0;
                    let total_dx = page.x.0 - t.start.x.0;
                    let total_dy = page.y.0 - t.start.y.0;
                    t.pos = page;
                    t.pressure = if norm_pressure > 0.0 {
                        norm_pressure
                    } else {
                        0.5
                    };
                    if !t.scrolling && (total_dx.abs() >= 10.0 || total_dy.abs() >= 10.0) {
                        if let Some(sn) = t.scroll_node {
                            let horiz = tree
                                .nodes
                                .get(&sn)
                                .map(|n| n.scroll.horizontal)
                                .unwrap_or(false);
                            let matches_axis = if horiz {
                                total_dx.abs() >= 10.0 && total_dx.abs() >= total_dy.abs() * 0.75
                            } else {
                                total_dy.abs() >= 10.0 && total_dy.abs() >= total_dx.abs() * 0.75
                            };
                            if matches_axis {
                                t.scrolling = true;
                            } else {
                                // Cross-axis swipe (e.g. vertical swipe-up inside a horizontal
                                // card deck): relinquish scroll ownership for this touch.
                                t.scroll_node = None;
                            }
                        }
                        cancel_press = true;
                    }
                    if t.scrolling
                        && let Some(sn) = t.scroll_node
                    {
                        scroll_update = Some((sn, -dx, -dy));
                    }
                }
                if cancel_press
                    && let Some((pressed_id, _)) = self.pressed.take()
                {
                    set_node_state_bit(tree, control, pressed_id, tw_state::PRESSED, false);
                }
                if let Some((sn, sdx, sdy)) = scroll_update
                    && let Some(snode) = tree.nodes.get_mut(&sn)
                {
                    let max_x =
                        (snode.scroll.content_size.width.0 - snode.frame.size.width.0).max(0.0);
                    let max_y =
                        (snode.scroll.content_size.height.0 - snode.frame.size.height.0).max(0.0);
                    if snode.scroll.horizontal {
                        snode.scroll.offset.x =
                            Points((snode.scroll.offset.x.0 + sdx).clamp(0.0, max_x));
                    } else {
                        snode.scroll.offset.y =
                            Points((snode.scroll.offset.y.0 + sdy).clamp(0.0, max_y));
                    }
                    snode.scroll.note_user_scroll();
                    let offset = snode.scroll.offset;
                    let applied = snode.scroll.applied;
                    tree.mark_root_dirty(self.root);
                    control.scroll(sn, offset, applied);
                }
                self.dispatch_touch_event(tree, control, TouchPhase::Move, touch_id, timestamp, mods);
            }
            TouchAction::Up | TouchAction::Cancel => {
                let cancelled = action == TouchAction::Cancel;
                let was_scrolling = self
                    .touches
                    .iter()
                    .find(|t| t.id == touch_id)
                    .map(|t| t.scrolling)
                    .unwrap_or(false);
                if let Some(t) = self.touches.iter_mut().find(|t| t.id == touch_id) {
                    t.pos = page;
                    t.pressure = 0.0;
                }
                self.dispatch_touch_event(
                    tree,
                    control,
                    if cancelled {
                        TouchPhase::Cancel
                    } else {
                        TouchPhase::End
                    },
                    touch_id,
                    timestamp,
                    mods,
                );
                self.touches.retain(|t| t.id != touch_id);

                if let Some((pressed_id, _)) = self.pressed.take() {
                    set_node_state_bit(tree, control, pressed_id, tw_state::PRESSED, false);
                    if !cancelled && !was_scrolling {
                        let hit = hit_test_in(tree, self.root, page.x.0, page.y.0);
                        let local = to_local(tree, pressed_id, page);
                        let clicks = self.register_click(page);
                        let press_ev = PressEvent {
                            position: local,
                            page_position: page,
                            modifiers: mods,
                            clicks,
                        };
                        if let Some(node) = tree.nodes.get(&pressed_id) {
                            if node.events.contains(EventKind::PressUp) {
                                control.dispatch_event(
                                    pressed_id,
                                    EventKind::PressUp,
                                    EventPayload::Press(press_ev),
                                );
                            }
                            let still_inside = hit
                                .map(|h| tree.ancestors(h).contains(&pressed_id))
                                .unwrap_or(false);
                            if still_inside && node.events.contains(EventKind::Press) {
                                control.dispatch_event(
                                    pressed_id,
                                    EventKind::Press,
                                    EventPayload::Press(press_ev),
                                );
                            }
                        }
                    }
                }
            }
        }
    }

    fn dispatch_touch_event(
        &self,
        tree: &ViewTree,
        control: &EngineControl,
        phase: TouchPhase,
        changed_id: u32,
        timestamp: f64,
        modifiers: nsh_core::keymap::Modifiers,
    ) {
        let mut points = Vec::with_capacity(self.touches.len());
        let mut dispatch_target: Option<NodeId> = None;
        for t in &self.touches {
            if t.id == changed_id {
                dispatch_target = t.path.first().copied();
            }
            points.push(TouchPoint {
                id: t.id,
                target: t.target,
                path: t.path.clone(),
                page: t.pos,
                location: to_local(tree, t.target, t.pos),
                changed: t.id == changed_id,
                pointer_type: PointerType::Touch,
                pressure: t.pressure,
                tilt_x: 0.0,
                tilt_y: 0.0,
                coalesced: Vec::new(),
                eraser: false,
                barrel: false,
            });
        }
        if let Some(nid) = dispatch_target {
            control.dispatch_event(
                nid,
                EventKind::Touch,
                EventPayload::Touch(Box::new(TouchEvent {
                    phase,
                    timestamp,
                    points,
                    activated: None,
                    modifiers,
                })),
            );
        }
    }

    /// Handles a keyboard press or release.
    pub fn handle_key(
        &mut self,
        tree: &mut ViewTree,
        control: &EngineControl,
        action: KeyAction,
        code: &str,
        text: Option<&str>,
        mods: WireModifiers,
    ) {
        let nsh_mods = mods.to_nsh();
        let is_down = action == KeyAction::Down;

        if is_down && !is_modifier_key(code) {
            control.set_input_modality(InputModality::Keyboard);
        }

        // Dispatch KeyDown / KeyUp to focused node (or the active surface root).
        let target = tree.focused.unwrap_or(self.root);
        let kind = if is_down {
            EventKind::KeyDown
        } else {
            EventKind::KeyUp
        };
        let mut ke = KeyEvent::default();
        ke.key = SharedString::from(
            text.filter(|t| !t.is_empty() && !is_named_key(code))
                .unwrap_or(if code == "Space" { " " } else { code })
                .to_owned(),
        );
        ke.code = SharedString::from(code.to_owned());
        ke.modifiers = nsh_mods;
        ke.timestamp = self.epoch.elapsed().as_secs_f64() * 1000.0;

        let mut dispatched = false;
        for nid in tree.ancestors(target) {
            if let Some(node) = tree.nodes.get(&nid)
                && node.events.contains(kind)
            {
                control.dispatch_event(nid, kind, EventPayload::Key(ke.clone()));
                dispatched = true;
            }
        }
        // When no specific control is focused, fall back to dispatching window-level
        // key listeners mounted on top-level `<View onKeyDown={...}>` descendants.
        if !dispatched && tree.focused.is_none() {
            let mut queue = std::collections::VecDeque::new();
            if let Some(root_node) = tree.nodes.get(&self.root) {
                for &child in &root_node.children {
                    queue.push_back(child);
                }
            }
            while let Some(nid) = queue.pop_front() {
                if let Some(node) = tree.nodes.get(&nid) {
                    if node.events.contains(kind) {
                        control.dispatch_event(nid, kind, EventPayload::Key(ke.clone()));
                        break;
                    }
                    for &child in &node.children {
                        queue.push_back(child);
                    }
                }
            }
        }

        if !is_down {
            if self.held_key.as_deref() == Some(code) {
                self.held_key = None;
            }
            return;
        }

        // Application keymap (`nsh/keymap`, used by `<Terminal>`, shortcuts, etc.):
        // matched before Tab focus cycling, `<Input>` editing, and button activation.
        let editing = tree
            .focused
            .and_then(|fid| tree.nodes.get(&fid))
            .is_some_and(|n| n.kind == ViewKind::Input);
        let control_focused = !editing
            && tree
                .focused
                .and_then(|fid| tree.nodes.get(&fid))
                .is_some_and(|n| n.events.contains(EventKind::Press));
        let is_repeat = if is_modifier_key(code) || code.is_empty() {
            false
        } else {
            let repeated = self.held_key.as_deref() == Some(code);
            if !repeated {
                self.held_key = Some(code.to_owned());
            }
            repeated
        };

        if let Some(table) = tree.keymap.clone() {
            let mut kfocus = KeyFocus::default();
            kfocus.editing = editing;
            kfocus.control = control_focused;
            let found = match keymap_keystroke(code, nsh_mods) {
                Some(stroke) => table.find_with(self.root, stroke, kfocus, is_repeat),
                None => KeyMatch::None,
            };
            if let Some(id) = found.fired() {
                control.dispatch_event(
                    ROOT_ID,
                    EventKind::KeyCommand,
                    EventPayload::Value(PayloadValue::Number(id as f64)),
                );
            }
            if found != KeyMatch::None {
                if found.consumed() {
                    return;
                }
            } else if table.takes_typed()
                && let Some(t) = text
                && !t.is_empty()
            {
                match table.find_typed(self.root, t, nsh_mods, kfocus, is_repeat, false) {
                    KeyMatch::Fire(id) => {
                        control.dispatch_event(
                            ROOT_ID,
                            EventKind::KeyCommand,
                            nsh_core::keymap::typed_payload(id, t),
                        );
                        return;
                    }
                    KeyMatch::Held => return,
                    KeyMatch::None | KeyMatch::Notify(_) => {}
                }
            }
        }

        // Tab / Shift+Tab focus cycling.
        if code == "Tab" {
            let stops = collect_focus_stops(tree, self.root);
            if !stops.is_empty() {
                let next = match tree.focused.and_then(|f| stops.iter().position(|&id| id == f)) {
                    Some(idx) if nsh_mods.shift => {
                        stops[(idx + stops.len() - 1) % stops.len()]
                    }
                    Some(idx) => stops[(idx + 1) % stops.len()],
                    None if nsh_mods.shift => *stops.last().unwrap(),
                    None => stops[0],
                };
                self.set_focus(tree, control, Some(next));
            }
            return;
        }

        // Focused `<TextInput>` editing.
        if let Some(fid) = tree.focused
            && tree.nodes.get(&fid).is_some_and(|n| n.kind == ViewKind::Input)
        {
            self.edit_input(tree, control, fid, code, text, nsh_mods);
            return;
        }

        // Activate focused pressable button with Enter or Space.
        if (code == "Enter" || code == "Space")
            && let Some(fid) = tree.focused
            && let Some(node) = tree.nodes.get(&fid)
            && node.events.contains(EventKind::Press)
        {
            control.dispatch_event(
                fid,
                EventKind::Press,
                EventPayload::Press(PressEvent {
                    position: Point::default(),
                    page_position: Point::default(),
                    modifiers: nsh_mods,
                    clicks: 0,
                }),
            );
        }
    }

    /// Clears hover / press states when the window loses focus.
    pub fn handle_window_focus(
        &mut self,
        tree: &mut ViewTree,
        control: &EngineControl,
        focused: bool,
    ) {
        if !focused {
            self.held_key = None;
            self.update_hover(tree, control, None, self.last_pos, Default::default());
            if let Some((pid, _)) = self.pressed.take() {
                set_node_state_bit(tree, control, pid, tw_state::PRESSED, false);
            }
        }
    }

    fn edit_input(
        &mut self,
        tree: &mut ViewTree,
        control: &EngineControl,
        fid: NodeId,
        code: &str,
        text: Option<&str>,
        mods: nsh_core::keymap::Modifiers,
    ) {
        let Some(node) = tree.nodes.get_mut(&fid) else {
            return;
        };
        let editable = node.input.config.as_ref().is_none_or(|c| c.editable);
        let secure = node.input.config.as_ref().is_some_and(|c| c.secure);
        let max_len = node.input.config.as_ref().and_then(|c| c.max_length);
        let multiline = node.input.config.as_ref().is_some_and(|c| c.multiline);
        let listen_keypress = node.events.contains(EventKind::KeyPress);
        let primary = mods.ctrl || mods.cmd;
        node.input.clamp_caret();

        let emit_keypress = |key_label: &str| {
            if listen_keypress {
                let mut kp = KeyEvent::default();
                kp.key = SharedString::from(key_label.to_owned());
                kp.code = SharedString::from(code.to_owned());
                kp.modifiers = mods;
                control.dispatch_event(fid, EventKind::KeyPress, EventPayload::Key(kp));
            }
        };

        let mut changed = false;
        let mut caret_dirty = false;
        match code {
            // Select All: Ctrl+A / Cmd+A (allowed even when read-only).
            "a" | "A" if primary && !mods.alt => {
                node.input.select_all();
                caret_dirty = true;
            }
            // Copy: Ctrl+C / Cmd+C (allowed when read-only; blocked on password fields).
            "c" | "C" if primary && !mods.alt => {
                if !secure && let Some(sel) = node.input.selected_text() {
                    let copied = sel.to_owned();
                    self.clipboard = copied.clone();
                    self.pending_clipboard = Some(copied);
                }
            }
            // Cut: Ctrl+X / Cmd+X.
            "x" | "X" if primary && !mods.alt => {
                if editable && !secure && let Some(sel) = node.input.selected_text() {
                    let copied = sel.to_owned();
                    node.input.push_undo();
                    node.input.delete_selection();
                    self.clipboard = copied.clone();
                    self.pending_clipboard = Some(copied);
                    changed = true;
                }
            }
            // Paste: Ctrl+V / Cmd+V.
            "v" | "V" if primary && !mods.alt => {
                let paste_report = node
                    .input
                    .config
                    .as_ref()
                    .is_some_and(|c| c.paste_behavior == PasteBehavior::Report);
                if paste_report && node.events.contains(EventKind::Paste) {
                    if !self.clipboard.is_empty() {
                        control.dispatch_event(
                            fid,
                            EventKind::Paste,
                            EventPayload::Paste(Box::new(PasteEvent::new(self.clipboard.clone()))),
                        );
                    }
                    return;
                }
                if editable && !self.clipboard.is_empty() {
                    let raw = if multiline {
                        self.clipboard.replace("\r\n", "\n").replace('\r', "\n")
                    } else {
                        self.clipboard
                            .replace("\r\n", " ")
                            .replace(['\r', '\n'], " ")
                    };
                    if !raw.is_empty() {
                        node.input.push_undo();
                        let deleted = node.input.delete_selection();
                        let cur_chars = node.input.value.chars().count() as u32;
                        let allowed =
                            max_len.map_or(usize::MAX, |m| m.saturating_sub(cur_chars) as usize);
                        let to_insert: String = raw.chars().take(allowed).collect();
                        if !to_insert.is_empty() {
                            node.input.value.insert_str(node.input.caret, &to_insert);
                            node.input.caret += to_insert.len();
                            changed = true;
                        } else if deleted {
                            changed = true;
                        }
                    }
                }
            }
            // Redo: Ctrl+Shift+Z / Cmd+Shift+Z / Ctrl+Y.
            "z" | "Z" if primary && mods.shift && !mods.alt => {
                if editable && let Some((next_val, next_caret)) = node.input.redo_stack.pop() {
                    node.input
                        .undo_stack
                        .push((node.input.value.clone(), node.input.caret));
                    node.input.value = next_val;
                    node.input.caret = next_caret;
                    node.input.clear_selection();
                    node.input.clamp_caret();
                    changed = true;
                }
            }
            "y" | "Y" if mods.ctrl && !mods.alt => {
                if editable && let Some((next_val, next_caret)) = node.input.redo_stack.pop() {
                    node.input
                        .undo_stack
                        .push((node.input.value.clone(), node.input.caret));
                    node.input.value = next_val;
                    node.input.caret = next_caret;
                    node.input.clear_selection();
                    node.input.clamp_caret();
                    changed = true;
                }
            }
            // Undo: Ctrl+Z / Cmd+Z.
            "z" | "Z" if primary && !mods.alt => {
                if editable && let Some((prev_val, prev_caret)) = node.input.undo_stack.pop() {
                    node.input
                        .redo_stack
                        .push((node.input.value.clone(), node.input.caret));
                    node.input.value = prev_val;
                    node.input.caret = prev_caret;
                    node.input.clear_selection();
                    node.input.clamp_caret();
                    changed = true;
                }
            }
            "Backspace" if editable && mods.cmd => {
                emit_keypress("Backspace");
                if node.input.selection_range().is_some() {
                    node.input.push_undo();
                    node.input.delete_selection();
                    changed = true;
                } else if node.input.caret > 0 {
                    node.input.push_undo();
                    node.input.value.drain(..node.input.caret);
                    node.input.caret = 0;
                    changed = true;
                }
            }
            "Backspace" if editable && mods.alt => {
                emit_keypress("Backspace");
                if node.input.selection_range().is_some() {
                    node.input.push_undo();
                    node.input.delete_selection();
                    changed = true;
                } else if node.input.caret > 0 {
                    node.input.push_undo();
                    let cut = prev_word_boundary(&node.input.value, node.input.caret);
                    node.input.value.drain(cut..node.input.caret);
                    node.input.caret = cut;
                    changed = true;
                }
            }
            "Backspace" if editable => {
                emit_keypress("Backspace");
                if node.input.selection_range().is_some() {
                    node.input.push_undo();
                    node.input.delete_selection();
                    changed = true;
                } else if node.input.caret > 0 {
                    node.input.push_undo();
                    let prev = prev_char_boundary(&node.input.value, node.input.caret);
                    node.input.value.drain(prev..node.input.caret);
                    node.input.caret = prev;
                    changed = true;
                }
            }
            "Delete" if editable => {
                if node.input.selection_range().is_some() {
                    node.input.push_undo();
                    node.input.delete_selection();
                    changed = true;
                } else if node.input.caret < node.input.value.len() {
                    node.input.push_undo();
                    let next = next_char_boundary(&node.input.value, node.input.caret);
                    node.input.value.drain(node.input.caret..next);
                    changed = true;
                }
            }
            "ArrowLeft" => {
                let next_pos = if mods.cmd {
                    0
                } else if mods.alt {
                    prev_word_boundary(&node.input.value, node.input.caret)
                } else if !mods.shift && let Some((start, _)) = node.input.selection_range() {
                    start
                } else {
                    prev_char_boundary(&node.input.value, node.input.caret)
                };
                move_caret(&mut node.input, next_pos, mods.shift);
                caret_dirty = true;
            }
            "ArrowRight" => {
                let next_pos = if mods.cmd {
                    node.input.value.len()
                } else if mods.alt {
                    next_word_boundary(&node.input.value, node.input.caret)
                } else if !mods.shift && let Some((_, end)) = node.input.selection_range() {
                    end
                } else {
                    next_char_boundary(&node.input.value, node.input.caret)
                };
                move_caret(&mut node.input, next_pos, mods.shift);
                caret_dirty = true;
            }
            "Home" => {
                move_caret(&mut node.input, 0, mods.shift);
                caret_dirty = true;
            }
            "End" => {
                let end = node.input.value.len();
                move_caret(&mut node.input, end, mods.shift);
                caret_dirty = true;
            }
            "e" | "E" if mods.ctrl && !mods.alt => {
                let end = node.input.value.len();
                move_caret(&mut node.input, end, mods.shift);
                caret_dirty = true;
            }
            "u" | "U" if editable && mods.ctrl && !mods.alt => {
                if node.input.selection_range().is_some() {
                    node.input.push_undo();
                    node.input.delete_selection();
                    changed = true;
                } else if node.input.caret > 0 {
                    node.input.push_undo();
                    node.input.value.drain(..node.input.caret);
                    node.input.caret = 0;
                    changed = true;
                }
            }
            "k" | "K" if editable && mods.ctrl && !mods.alt => {
                if node.input.selection_range().is_some() {
                    node.input.push_undo();
                    node.input.delete_selection();
                    changed = true;
                } else if node.input.caret < node.input.value.len() {
                    node.input.push_undo();
                    node.input.value.truncate(node.input.caret);
                    changed = true;
                }
            }
            "w" | "W" if editable && mods.ctrl && !mods.alt => {
                if node.input.selection_range().is_some() {
                    node.input.push_undo();
                    node.input.delete_selection();
                    changed = true;
                } else if node.input.caret > 0 {
                    node.input.push_undo();
                    let cut = prev_word_boundary(&node.input.value, node.input.caret);
                    node.input.value.drain(cut..node.input.caret);
                    node.input.caret = cut;
                    changed = true;
                }
            }
            "Enter" if editable => {
                emit_keypress("Enter");
                if multiline && !mods.ctrl && !mods.cmd {
                    node.input.push_undo();
                    node.input.delete_selection();
                    node.input.value.insert(node.input.caret, '\n');
                    node.input.caret += 1;
                    changed = true;
                } else {
                    let payload = EventPayload::Text {
                        text: node.input.value.clone(),
                        count: node.input.edit_count,
                    };
                    let blur = node
                        .input
                        .config
                        .as_ref()
                        .is_some_and(|c| c.blur_on_submit);
                    if node.events.contains(EventKind::SubmitEditing) {
                        control.dispatch_event(fid, EventKind::SubmitEditing, payload);
                    }
                    if blur {
                        self.set_focus(tree, control, None);
                    }
                    return;
                }
            }
            "Escape" => {
                if node.input.selection_anchor.is_some() {
                    node.input.clear_selection();
                    tree.mark_root_dirty(self.root);
                    return;
                }
                self.set_focus(tree, control, None);
                return;
            }
            _ => {
                if editable
                    && !mods.ctrl
                    && !mods.alt
                    && !mods.cmd
                    && let Some(t) = text
                    && !t.is_empty()
                {
                    emit_keypress(t);
                    node.input.push_undo();
                    let deleted = node.input.delete_selection();
                    let cur_chars = node.input.value.chars().count() as u32;
                    let allowed =
                        max_len.map_or(usize::MAX, |m| m.saturating_sub(cur_chars) as usize);
                    let to_insert: String = t.chars().take(allowed).collect();
                    if !to_insert.is_empty() {
                        node.input.value.insert_str(node.input.caret, &to_insert);
                        node.input.caret += to_insert.len();
                        changed = true;
                    } else if deleted {
                        changed = true;
                    }
                }
            }
        }

        if changed {
            node.input.edit_count = node.input.edit_count.wrapping_add(1);
            let value = node.input.value.clone();
            let count = node.input.edit_count;
            let listen_change = node.events.contains(EventKind::ChangeText);
            tree.mark_root_dirty(self.root);
            if listen_change {
                control.dispatch_event(
                    fid,
                    EventKind::ChangeText,
                    EventPayload::Text { text: value, count },
                );
            }
        } else if caret_dirty {
            tree.mark_root_dirty(self.root);
        }
    }

    fn update_hover(
        &mut self,
        tree: &mut ViewTree,
        control: &EngineControl,
        hit: Option<NodeId>,
        page: Point<Points>,
        mods: nsh_core::keymap::Modifiers,
    ) {
        let next = hit.map(|t| tree.ancestors(t)).unwrap_or_default();
        if next == self.hovered {
            return;
        }
        let pressed_btn = self.pressed.map(|_| MouseButton::Left);

        for &old in &self.hovered {
            if !next.contains(&old) {
                set_node_state_bit(tree, control, old, tw_state::HOVERED, false);
                if let Some(node) = tree.nodes.get(&old)
                    && node.events.contains(EventKind::MouseLeave)
                {
                    let local = to_local(tree, old, page);
                    control.dispatch_event(
                        old,
                        EventKind::MouseLeave,
                        EventPayload::Mouse(MouseEvent::new(local, page, mods, pressed_btn)),
                    );
                }
            }
        }
        for &new_id in &next {
            if !self.hovered.contains(&new_id) {
                set_node_state_bit(tree, control, new_id, tw_state::HOVERED, true);
                if let Some(node) = tree.nodes.get(&new_id)
                    && node.events.contains(EventKind::MouseEnter)
                {
                    let local = to_local(tree, new_id, page);
                    control.dispatch_event(
                        new_id,
                        EventKind::MouseEnter,
                        EventPayload::Mouse(MouseEvent::new(local, page, mods, pressed_btn)),
                    );
                }
            }
        }
        self.hovered = next;
    }

    fn set_focus(&mut self, tree: &mut ViewTree, control: &EngineControl, next: Option<NodeId>) {
        let prev = tree.focused;
        if prev == next {
            return;
        }
        if let Some(old_id) = prev {
            if let Some(node) = tree.nodes.get_mut(&old_id)
                && node.kind == ViewKind::Input
            {
                node.input.clear_selection();
            }
            set_node_state_bit(
                tree,
                control,
                old_id,
                tw_state::FOCUSED | tw_state::FOCUS_VISIBLE,
                false,
            );
            if let Some(node) = tree.nodes.get(&old_id)
                && node.events.contains(EventKind::Blur)
            {
                control.dispatch_event(old_id, EventKind::Blur, EventPayload::None);
            }
        }
        tree.focused = next;
        tree.mark_root_dirty(self.root);
        if let Some(new_id) = next {
            if let Some(node) = tree.nodes.get_mut(&new_id)
                && node.kind == ViewKind::Input
            {
                node.input.caret = node.input.value.len();
                node.input.clear_selection();
            }
            set_node_state_bit(
                tree,
                control,
                new_id,
                tw_state::FOCUSED | tw_state::FOCUS_VISIBLE,
                true,
            );
            if let Some(node) = tree.nodes.get(&new_id)
                && node.events.contains(EventKind::Focus)
            {
                control.dispatch_event(new_id, EventKind::Focus, EventPayload::None);
            }
        }
    }

    fn register_click(&mut self, page: Point<Points>) -> u32 {
        let now = Instant::now();
        let clicks = match self.last_click {
            Some((t, p, count))
                if now.duration_since(t).as_millis() <= 450
                    && (p.x.0 - page.x.0).abs() <= 6.0
                    && (p.y.0 - page.y.0).abs() <= 6.0 =>
            {
                count + 1
            }
            _ => 1,
        };
        self.last_click = Some((now, page, clicks));
        clicks
    }
}

/// Topmost node under `(px, py)` in surface coordinates, respecting clipping,
/// scroll offsets, `visibility: hidden`, `hit_slop`, and `pointerEvents`.
pub fn hit_test(tree: &ViewTree, px: f32, py: f32) -> Option<NodeId> {
    hit_node(tree, ROOT_ID, px, py)
}

/// [`hit_test`] within the surface whose tree starts at `root`.
pub fn hit_test_in(tree: &ViewTree, root: NodeId, px: f32, py: f32) -> Option<NodeId> {
    hit_node(tree, root, px, py)
}

fn hit_node(tree: &ViewTree, id: NodeId, lx: f32, ly: f32) -> Option<NodeId> {
    let node = tree.nodes.get(&id)?;
    if node.style.hidden || node.props.pointer_events == PointerEvents::None {
        return None;
    }

    let fw = node.frame.size.width.0;
    let fh = node.frame.size.height.0;
    let slop = &node.props.hit_slop;
    let in_self = lx >= -slop.left.0
        && ly >= -slop.top.0
        && lx < fw + slop.right.0
        && ly < fh + slop.bottom.0;

    let clips = node.style.overflow_hidden
        || node.kind == ViewKind::Scroll
        || node.style.clip_path().is_some();

    if clips && !in_self {
        return None;
    }

    if !in_self
        && let Some(ov) = node.overflow
    {
        let in_ov = lx >= ov.origin.x.0
            && ly >= ov.origin.y.0
            && lx < ov.origin.x.0 + ov.size.width.0
            && ly < ov.origin.y.0 + ov.size.height.0;
        if !in_ov {
            return None;
        }
    }

    if node.props.pointer_events != PointerEvents::BoxOnly {
        let (sx, sy) = if node.kind == ViewKind::Scroll {
            (node.scroll.offset.x.0, node.scroll.offset.y.0)
        } else {
            (0.0, 0.0)
        };
        for &child_id in node.children.iter().rev() {
            let Some(child) = tree.nodes.get(&child_id) else {
                continue;
            };
            let (tx, ty) = child.transform_offset();
            let cx = lx + sx - (child.frame.origin.x.0 + tx);
            let cy = ly + sy - (child.frame.origin.y.0 + ty);
            if let Some(hit) = hit_node(tree, child_id, cx, cy) {
                return Some(hit);
            }
        }
    }

    if in_self && node.props.pointer_events != PointerEvents::BoxNone {
        Some(id)
    } else {
        None
    }
}

fn find_press_target(tree: &ViewTree, hit: NodeId) -> Option<NodeId> {
    for nid in tree.ancestors(hit) {
        let Some(node) = tree.nodes.get(&nid) else {
            continue;
        };
        if node.events.contains(EventKind::Press)
            || node.events.contains(EventKind::PressDown)
            || (node.track_states & tw_state::PRESSED) != 0
        {
            return Some(nid);
        }
    }
    None
}

fn find_focus_target(tree: &ViewTree, hit: NodeId) -> Option<NodeId> {
    for nid in tree.ancestors(hit) {
        let Some(node) = tree.nodes.get(&nid) else {
            continue;
        };
        if is_focusable(node) {
            return Some(nid);
        }
    }
    None
}

fn is_focusable(node: &ViewNode) -> bool {
    if node.style.hidden {
        return false;
    }
    if let Some(explicit) = node.props.focusable {
        return explicit;
    }
    node.kind == ViewKind::Input
        || node.events.contains(EventKind::Press)
        || node.events.contains(EventKind::Focus)
}

fn collect_focus_stops(tree: &ViewTree, root: NodeId) -> Vec<NodeId> {
    let mut stops = Vec::new();
    collect_focus_rec(tree, root, &mut stops);
    stops
}

fn collect_focus_rec(tree: &ViewTree, id: NodeId, out: &mut Vec<NodeId>) {
    let Some(node) = tree.nodes.get(&id) else {
        return;
    };
    if node.style.hidden {
        return;
    }
    if node.parent.is_some() && is_focusable(node) {
        out.push(id);
    }
    for &child in &node.children {
        collect_focus_rec(tree, child, out);
    }
}

fn set_node_state_bit(
    tree: &mut ViewTree,
    control: &EngineControl,
    id: NodeId,
    mask: u16,
    enabled: bool,
) {
    let Some(node) = tree.nodes.get_mut(&id) else {
        return;
    };
    let tracked = node.track_states;
    if (tracked & mask) == 0 {
        return;
    }
    let next = if enabled {
        (node.active_states | mask) & tracked
    } else {
        (node.active_states & !mask) & tracked
    };
    if next != node.active_states {
        node.active_states = next;
        control.set_states(id, next);
    }
}

fn to_local(tree: &ViewTree, id: NodeId, page: Point<Points>) -> Point<Points> {
    let origin = tree.absolute_origin(id);
    Point {
        x: Points(page.x.0 - origin.x.0),
        y: Points(page.y.0 - origin.y.0),
    }
}

fn map_button(button: u32) -> MouseButton {
    match button {
        2 => MouseButton::Middle,
        3 => MouseButton::Right,
        _ => MouseButton::Left,
    }
}

fn is_modifier_key(code: &str) -> bool {
    matches!(code, "Shift" | "Control" | "Alt" | "Meta")
}

fn is_named_key(code: &str) -> bool {
    matches!(
        code,
        "Enter"
            | "Escape"
            | "Backspace"
            | "Tab"
            | "Delete"
            | "Home"
            | "End"
            | "PageUp"
            | "PageDown"
            | "Insert"
            | "ArrowLeft"
            | "ArrowRight"
            | "ArrowUp"
            | "ArrowDown"
            | "F1"
            | "F2"
            | "F3"
            | "F4"
            | "F5"
            | "F6"
            | "F7"
            | "F8"
            | "F9"
            | "F10"
            | "F11"
            | "F12"
            | "Shift"
            | "Control"
            | "Alt"
            | "Meta"
    )
}

fn keymap_keystroke(code: &str, modifiers: nsh_core::keymap::Modifiers) -> Option<Keystroke> {
    let key = match code {
        "Enter" => KeymapKey::Enter,
        "Escape" => KeymapKey::Escape,
        "Tab" => KeymapKey::Tab,
        "Backspace" => KeymapKey::Backspace,
        "Delete" => KeymapKey::Delete,
        "Insert" => KeymapKey::Insert,
        "ArrowUp" => KeymapKey::Up,
        "ArrowDown" => KeymapKey::Down,
        "ArrowLeft" => KeymapKey::Left,
        "ArrowRight" => KeymapKey::Right,
        "Home" => KeymapKey::Home,
        "End" => KeymapKey::End,
        "PageUp" => KeymapKey::PageUp,
        "PageDown" => KeymapKey::PageDown,
        "Space" | " " => KeymapKey::Char(' '),
        "F1" => KeymapKey::F(1),
        "F2" => KeymapKey::F(2),
        "F3" => KeymapKey::F(3),
        "F4" => KeymapKey::F(4),
        "F5" => KeymapKey::F(5),
        "F6" => KeymapKey::F(6),
        "F7" => KeymapKey::F(7),
        "F8" => KeymapKey::F(8),
        "F9" => KeymapKey::F(9),
        "F10" => KeymapKey::F(10),
        "F11" => KeymapKey::F(11),
        "F12" => KeymapKey::F(12),
        _ => {
            let mut chars = code.chars();
            let ch = chars.next()?;
            if chars.next().is_some() || !ch.is_ascii() || ch.is_ascii_control() {
                return None;
            }
            KeymapKey::Char(ch.to_ascii_lowercase())
        }
    };
    Some(Keystroke { modifiers, key })
}

fn move_caret(input: &mut crate::tree::InputState, target: usize, extend: bool) {
    if extend {
        if input.selection_anchor.is_none() {
            input.selection_anchor = Some(input.caret);
        }
        input.caret = target;
        input.clamp_caret();
    } else {
        input.caret = target;
        input.clear_selection();
        input.clamp_caret();
    }
}

fn prev_char_boundary(s: &str, pos: usize) -> usize {
    s[..pos.min(s.len())]
        .char_indices()
        .next_back()
        .map_or(0, |(i, _)| i)
}

fn next_char_boundary(s: &str, pos: usize) -> usize {
    let pos = pos.min(s.len());
    s[pos..]
        .chars()
        .next()
        .map_or(s.len(), |c| pos + c.len_utf8())
}

fn prev_word_boundary(s: &str, pos: usize) -> usize {
    let before = &s[..pos.min(s.len())];
    let trimmed = before.trim_end();
    trimmed
        .rfind(|c: char| c.is_whitespace() || c == '/' || c == '\\')
        .map_or(0, |i| i + 1)
}

fn next_word_boundary(s: &str, pos: usize) -> usize {
    let pos = pos.min(s.len());
    let after = &s[pos..];
    let mut iter = after.char_indices().peekable();
    while let Some(&(_, c)) = iter.peek() {
        if c.is_whitespace() {
            iter.next();
        } else {
            break;
        }
    }
    while let Some(&(i, c)) = iter.peek() {
        if c.is_whitespace() || c == '/' || c == '\\' {
            return pos + i;
        }
        iter.next();
    }
    s.len()
}
