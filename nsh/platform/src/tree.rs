//! Retained pixel view tree and [`nsh_engine::MountSink`] implementation.
//!
//! Every commit from `nsh-engine` delivers a [`MountBatch`] whose [`MountItem`]s
//! mutate this tree in order. Layout frames (`Bounds<Points>`) are final pixel
//! coordinates computed by Taffy — the tree never runs its own layout pass.

use std::{
    collections::{HashMap, HashSet},
    sync::{Arc, Mutex},
    time::{Duration, Instant},
};

use nsh_core::{
    AttributedText, Bounds, Command, EdgeInsets, EventKind, EventMask, EventPayload, ImageOptions,
    ImageSource, InputConfig, ModalPresentation, MountBatch, MountItem, NodeId, Point, Points,
    ROOT_ID, ResizeMode, Size, TextLayout, ViewKind, ViewProps, ViewStyle,
    desktop::DesktopCommand,
    keymap::Keymap,
    tailwind::state as tw_state,
};
use nsh_engine::{EngineControl, MountSink};

/// How long a macOS-style overlay scrollbar stays visible after user scrolling.
pub const OVERLAY_SCROLLBAR_HIDE_DELAY: Duration = Duration::from_millis(900);

/// Scroll state maintained for a [`ViewKind::Scroll`] node.
#[derive(Debug, Clone, Default)]
pub struct ScrollState {
    /// Whether scrolling is primarily horizontal.
    pub horizontal: bool,
    /// Allow showing the overlay scrollbar thumb when content overflows.
    pub scrollbar_visible: bool,
    /// When `Some(deadline)`, the overlay scrollbar is currently shown (active
    /// user scroll) and should auto-hide once `Instant::now() >= deadline`.
    /// Defaults to `None` (hidden at rest, matching macOS overlay scrollbars).
    pub scrollbar_hide_at: Option<Instant>,
    /// Total scrollable content size reported by the core.
    pub content_size: Size<Points>,
    /// Current scroll offset (non-negative, clamped to content - viewport).
    pub offset: Point<Points>,
    /// Count of core-requested `ScrollBy` / `ScrollTo` operations applied.
    pub applied: u32,
}

impl ScrollState {
    /// Marks this scroll container as actively scrolled by the user so its
    /// overlay scrollbar fades in and auto-hides after [`OVERLAY_SCROLLBAR_HIDE_DELAY`].
    pub fn note_user_scroll(&mut self) {
        self.scrollbar_hide_at = Some(Instant::now() + OVERLAY_SCROLLBAR_HIDE_DELAY);
    }
}

/// Editable text state maintained for a [`ViewKind::Input`] node.
#[derive(Debug, Clone, Default)]
pub struct InputState {
    /// Input configuration from `MountItem::Input`.
    pub config: Option<InputConfig>,
    /// Current plain text value.
    pub value: String,
    /// Monotonic edit counter reported back in `EventPayload::Text`.
    pub edit_count: u32,
    /// Inner content box relative to the view frame.
    pub content: Bounds<Points>,
    /// Caret position as a UTF-8 byte offset (always on a char boundary).
    pub caret: usize,
    /// Selection anchor as a UTF-8 byte offset when a range is selected.
    pub selection_anchor: Option<usize>,
    /// Undo history snapshots `(value, caret)`.
    pub undo_stack: Vec<(String, usize)>,
    /// Redo history snapshots `(value, caret)`.
    pub redo_stack: Vec<(String, usize)>,
    /// Active uncommitted IME composition text (inserted visually at `caret`).
    pub preedit: String,
    /// Selection / cursor byte range inside `preedit`.
    pub preedit_cursor: (usize, usize),
}

/// Snapshot of the focused text input's state and surface-local caret rect,
/// reported to `deskd` via `DESK_REQ_TEXT_INPUT_STATE` for IME candidate positioning.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct FocusedInputState {
    /// Whether an editable `<Input>` currently holds focus in this surface.
    pub active: bool,
    /// `DESK_INPUT_PURPOSE_*`: 0 = text, 1 = number, 2 = password.
    pub purpose: u32,
    /// Caret X coordinate in surface-local logical pixels.
    pub cursor_x: i32,
    /// Caret Y coordinate in surface-local logical pixels.
    pub cursor_y: i32,
    /// Caret width in logical pixels.
    pub cursor_w: i32,
    /// Caret height in logical pixels.
    pub cursor_h: i32,
}

impl InputState {
    /// Ensures `caret` and `selection_anchor` lie on valid UTF-8 char
    /// boundaries inside `value`.
    pub fn clamp_caret(&mut self) {
        self.caret = clamp_utf8(&self.value, self.caret);
        if let Some(a) = self.selection_anchor {
            let ca = clamp_utf8(&self.value, a);
            self.selection_anchor = (ca != self.caret).then_some(ca);
        }
    }

    /// Returns the ordered `(start, end)` UTF-8 byte range when text is selected.
    pub fn selection_range(&self) -> Option<(usize, usize)> {
        let anchor = self.selection_anchor?;
        let a = clamp_utf8(&self.value, anchor);
        let b = clamp_utf8(&self.value, self.caret);
        if a == b {
            None
        } else if a < b {
            Some((a, b))
        } else {
            Some((b, a))
        }
    }

    /// Returns the currently selected substring, if any.
    pub fn selected_text(&self) -> Option<&str> {
        let (start, end) = self.selection_range()?;
        self.value.get(start..end)
    }

    /// Clears the selection without moving the caret.
    pub fn clear_selection(&mut self) {
        self.selection_anchor = None;
    }

    /// Selects the entire value (`0..value.len()`).
    pub fn select_all(&mut self) {
        if self.value.is_empty() {
            self.selection_anchor = None;
            self.caret = 0;
        } else {
            self.selection_anchor = Some(0);
            self.caret = self.value.len();
        }
    }

    /// Deletes the active selection and places the caret at its start.
    pub fn delete_selection(&mut self) -> bool {
        let Some((start, end)) = self.selection_range() else {
            return false;
        };
        self.value.drain(start..end);
        self.caret = start;
        self.selection_anchor = None;
        true
    }

    /// Clears any active IME preedit text; returns `true` if preedit was non-empty.
    pub fn clear_preedit(&mut self) -> bool {
        if self.preedit.is_empty() && self.preedit_cursor == (0, 0) {
            return false;
        }
        self.preedit.clear();
        self.preedit_cursor = (0, 0);
        true
    }

    /// Pushes the current `(value, caret)` onto the undo stack and clears redo.
    pub fn push_undo(&mut self) {
        const MAX_UNDO: usize = 64;
        if self
            .undo_stack
            .last()
            .is_some_and(|(v, _)| v == &self.value)
        {
            return;
        }
        if self.undo_stack.len() >= MAX_UNDO {
            self.undo_stack.remove(0);
        }
        self.undo_stack.push((self.value.clone(), self.caret));
        self.redo_stack.clear();
    }
}

fn clamp_utf8(s: &str, mut idx: usize) -> usize {
    if idx > s.len() {
        idx = s.len();
    }
    while idx > 0 && !s.is_char_boundary(idx) {
        idx -= 1;
    }
    idx
}

fn utf16_to_utf8(s: &str, utf16_offset: u32) -> usize {
    let mut units = 0u32;
    for (byte_idx, ch) in s.char_indices() {
        if units >= utf16_offset {
            return byte_idx;
        }
        units = units.saturating_add(ch.len_utf16() as u32);
    }
    s.len()
}

/// Image properties mounted on a [`ViewKind::Image`] node.
#[derive(Debug, Clone)]
pub struct ImageNode {
    /// Source URI / inline bytes.
    pub source: ImageSource,
    /// Fit mode (`Cover`, `Contain`, `Stretch`, ...).
    pub resize_mode: ResizeMode,
    /// Extra options (`position`, `rendering`, ...).
    pub options: ImageOptions,
}

/// One node in the retained pixel view tree.
#[derive(Debug, Clone)]
pub struct ViewNode {
    /// Node id.
    pub id: NodeId,
    /// Kind of view.
    pub kind: ViewKind,
    /// Parent view id (`None` for root or detached views).
    pub parent: Option<NodeId>,
    /// Children in bottom-to-top painter stacking order.
    pub children: Vec<NodeId>,
    /// Frame relative to `parent`, in pixels/points.
    pub frame: Bounds<Points>,
    /// Optional descendant overflow extent (for hit-testing outside bounds).
    pub overflow: Option<Bounds<Points>>,
    /// Visual style (background, radii, borders, opacity, shadows, gradients, clipping).
    pub style: ViewStyle,
    /// Touch/focus/accessibility properties.
    pub props: ViewProps,
    /// Events this view listens to.
    pub events: EventMask,
    /// Interaction state bits (`tailwind::state`) the core asked us to report.
    pub track_states: u16,
    /// Interaction state bits currently active on this node.
    pub active_states: u16,
    /// Mounted text content + platform layout + inner content rect.
    pub text: Option<(Arc<AttributedText>, TextLayout, Bounds<Points>)>,
    /// Scroll state (`ViewKind::Scroll`).
    pub scroll: ScrollState,
    /// Editable input state (`ViewKind::Input`).
    pub input: InputState,
    /// Image source (`ViewKind::Image`).
    pub image: Option<ImageNode>,
    /// Optional canvas drawing (`ViewKind::Canvas`).
    pub canvas: Option<Arc<nsh_core::canvas::Drawing>>,
    /// Pending imperative focus request (`Command::Focus`).
    pub wants_focus: bool,
}

impl ViewNode {
    /// Creates a detached node with default style and props.
    pub fn new(id: NodeId, kind: ViewKind) -> Self {
        Self {
            id,
            kind,
            parent: None,
            children: Vec::new(),
            frame: Bounds::default(),
            overflow: None,
            style: ViewStyle::default(),
            props: ViewProps::default(),
            events: EventMask::default(),
            track_states: 0,
            active_states: 0,
            text: None,
            scroll: ScrollState::default(),
            input: InputState::default(),
            image: None,
            canvas: None,
            wants_focus: false,
        }
    }

    /// Effective 2D translation `(dx, dy)` in points from `style.transform`,
    /// resolving fractional offsets (`translate-x-1/2`, `translate-y-1/2`)
    /// against this node's laid-out frame size.
    pub fn transform_offset(&self) -> (f32, f32) {
        if self.style.transform.is_identity() {
            return (0.0, 0.0);
        }
        let resolved = self.style.transform.resolve_fractions(self.frame.size);
        let mut dx = 0.0f32;
        let mut dy = 0.0f32;
        for op in resolved.ops() {
            match op.kind {
                nsh_core::TransformKind::TranslateX => dx += op.value,
                nsh_core::TransformKind::TranslateY => dy += op.value,
                _ => {}
            }
        }
        (dx, dy)
    }
}

/// Deferred engine notification produced while applying a [`MountBatch`]
/// (e.g. `Command::Focus`, `Command::Blur`, `Command::InsertText`, or
/// `InputConfig::auto_focus`). Drained via [`ViewTree::drain_pending_actions`].
#[derive(Debug, Clone)]
pub enum PendingTreeAction {
    /// Focus moved from `prev` to `next`.
    FocusChanged {
        /// Previously focused node, if any.
        prev: Option<NodeId>,
        /// Newly focused node, if any.
        next: Option<NodeId>,
    },
    /// Synthetic `EventKind::ChangeText` produced by `Command::InsertText`.
    ChangeText {
        /// Target `<Input>` node id.
        id: NodeId,
        /// Updated text value.
        text: String,
        /// Monotonic edit counter.
        count: u32,
    },
    /// Programmatic scroll (`ScrollTo` / `ScrollToEnd` / `ScrollBy`) updated a
    /// scroll view's offset; flush to `control.scroll` so core & `onScroll` stay
    /// synchronized with the view tree.
    ScrollChanged {
        /// Target `<Scroll>` node id.
        id: NodeId,
        /// New clamped scroll offset.
        offset: Point<Points>,
        /// Monotonic applied counter.
        applied: u32,
    },
}

/// The retained view tree of an EwokOS NSH surface.
#[derive(Debug)]
pub struct ViewTree {
    /// All live nodes by [`NodeId`], always containing [`ROOT_ID`].
    pub nodes: HashMap<NodeId, ViewNode>,
    /// Currently focused node id (keyboard focus).
    pub focused: Option<NodeId>,
    /// Active application keymap mounted via `MountItem::Keymap`.
    pub keymap: Option<Arc<Keymap>>,
    /// Deferred focus/text events queued while applying `MountItem`s.
    pub pending_actions: Vec<PendingTreeAction>,
    /// Set when the app sent `Command::ExitApp`.
    pub exit_requested: bool,
    /// Set when `MountSink::request_frame` was invoked since last frame tick.
    pub frame_requested: bool,
    /// Set whenever a mount batch mutated the tree.
    pub dirty: bool,
    /// Set when all windows/roots must be repainted (e.g. viewport change).
    pub dirty_all: bool,
    /// Window roots (`ROOT_ID` or entries in `window_roots`) mutated since last paint.
    pub dirty_roots: HashSet<NodeId>,
    /// Viewport size in pixels.
    pub viewport: Size<Points>,
    /// Live fullscreen `Modal` / `<Window>` roots that should track `viewport`.
    pub fullscreen_modals: HashSet<NodeId>,
    /// Newly mounted fullscreen modals awaiting an initial `set_root_size`.
    pub pending_root_sizes: Vec<NodeId>,
    /// Roots of the app's `<Window>`s: each shows on a surface of its own,
    /// so it is detached from the main tree (and from its own parent).
    pub window_roots: HashSet<NodeId>,
    /// Window commands (open, attributes, requests) not yet handled by the host.
    pub window_commands: Vec<(NodeId, DesktopCommand)>,
    /// Window roots deleted since the host last looked.
    pub closed_windows: Vec<NodeId>,
}

impl ViewTree {
    /// Creates a tree initialized with [`ROOT_ID`] sized to `viewport`.
    pub fn new(viewport: Size<Points>) -> Self {
        let mut nodes = HashMap::new();
        let mut root = ViewNode::new(ROOT_ID, ViewKind::View);
        root.frame = Bounds::new(Point::default(), viewport);
        nodes.insert(ROOT_ID, root);
        Self {
            nodes,
            focused: None,
            keymap: None,
            pending_actions: Vec::new(),
            exit_requested: false,
            frame_requested: false,
            dirty: true,
            dirty_all: true,
            dirty_roots: HashSet::new(),
            viewport,
            fullscreen_modals: HashSet::new(),
            pending_root_sizes: Vec::new(),
            window_roots: HashSet::new(),
            window_commands: Vec::new(),
            closed_windows: Vec::new(),
        }
    }

    /// Dispatches deferred focus/blur/text notifications queued during mount
    /// commits back to `control`. Returns `true` if any action was dispatched.
    pub fn drain_pending_actions(&mut self, control: &EngineControl) -> bool {
        if self.pending_actions.is_empty() {
            return false;
        }
        let actions = std::mem::take(&mut self.pending_actions);
        let mut dispatched = false;
        for action in actions {
            match action {
                PendingTreeAction::FocusChanged { prev, next } => {
                    if let Some(old_id) = prev
                        && prev != next
                    {
                        if let Some(node) = self.nodes.get_mut(&old_id) {
                            let bits = tw_state::FOCUSED | tw_state::FOCUS_VISIBLE;
                            let next_states = node.active_states & !bits;
                            if node.active_states != next_states {
                                node.active_states = next_states;
                                if (node.track_states & bits) != 0 {
                                    control.set_states(old_id, node.active_states);
                                }
                            }
                            if node.events.contains(EventKind::Blur) {
                                control.dispatch_event(old_id, EventKind::Blur, EventPayload::None);
                                dispatched = true;
                            }
                        }
                    }
                    if let Some(new_id) = next
                        && self.focused == Some(new_id)
                        && let Some(node) = self.nodes.get_mut(&new_id)
                    {
                        let bits = tw_state::FOCUSED | tw_state::FOCUS_VISIBLE;
                        let next_states = node.active_states | bits;
                        if node.active_states != next_states {
                            node.active_states = next_states;
                            if (node.track_states & bits) != 0 {
                                control.set_states(new_id, node.active_states);
                            }
                        }
                        if node.events.contains(EventKind::Focus) {
                            control.dispatch_event(new_id, EventKind::Focus, EventPayload::None);
                            dispatched = true;
                        }
                    }
                }
                PendingTreeAction::ChangeText { id, text, count } => {
                    if let Some(node) = self.nodes.get(&id)
                        && node.events.contains(EventKind::ChangeText)
                    {
                        control.dispatch_event(
                            id,
                            EventKind::ChangeText,
                            EventPayload::Text { text, count },
                        );
                        dispatched = true;
                    }
                }
                PendingTreeAction::ScrollChanged {
                    id,
                    offset,
                    applied,
                } => {
                    if self.nodes.contains_key(&id) {
                        control.scroll(id, offset, applied);
                        dispatched = true;
                    }
                }
            }
        }
        dispatched
    }

    /// Updates the stored viewport size, root frame, and queues `set_root_size`
    /// for all mounted fullscreen modals / `<Window>` roots.
    pub fn set_viewport(&mut self, viewport: Size<Points>) {
        self.viewport = viewport;
        if let Some(root) = self.nodes.get_mut(&ROOT_ID) {
            root.frame = Bounds::new(Point::default(), viewport);
        }
        self.pending_root_sizes
            .extend(self.fullscreen_modals.iter().copied());
        self.mark_all_dirty();
    }

    /// Walks up `parent` pointers to find the window root (`ROOT_ID` or a
    /// member of [`Self::window_roots`]) owning `id`.
    pub fn owning_root(&self, mut id: NodeId) -> NodeId {
        for _ in 0..256 {
            if id == ROOT_ID || self.window_roots.contains(&id) {
                return id;
            }
            match self.nodes.get(&id).and_then(|n| n.parent) {
                Some(parent) => id = parent,
                None => return id,
            }
        }
        ROOT_ID
    }

    /// Marks one specific window root dirty without forcing sibling windows to repaint.
    pub fn mark_root_dirty(&mut self, root: NodeId) {
        self.dirty = true;
        self.dirty_roots.insert(root);
    }

    /// Marks the window root owning `id` dirty.
    pub fn mark_node_dirty(&mut self, id: NodeId) {
        let root = self.owning_root(id);
        self.mark_root_dirty(root);
    }

    /// Marks all window roots dirty.
    pub fn mark_all_dirty(&mut self) {
        self.dirty = true;
        self.dirty_all = true;
    }

    /// Hides any macOS-style overlay scrollbars whose idle timer has elapsed,
    /// marking their owning window roots dirty, and returns the soonest
    /// remaining hide deadline (if any overlay scrollbar is still visible).
    pub fn expire_overlay_scrollbars(&mut self, now: Instant) -> Option<Instant> {
        let mut expired = Vec::new();
        let mut soonest: Option<Instant> = None;
        for (&id, node) in &mut self.nodes {
            if let Some(deadline) = node.scroll.scrollbar_hide_at {
                if now >= deadline {
                    node.scroll.scrollbar_hide_at = None;
                    expired.push(id);
                } else {
                    soonest = Some(match soonest {
                        Some(cur) => cur.min(deadline),
                        None => deadline,
                    });
                }
            }
        }
        for id in expired {
            self.mark_node_dirty(id);
        }
        soonest
    }

    /// Drains pending dirty state and returns `(dirty_all, dirty_roots)`.
    ///
    /// If a caller set `self.dirty = true` directly without populating
    /// `dirty_roots`, conservatively returns `dirty_all = true`.
    pub fn take_dirty_roots(&mut self) -> (bool, HashSet<NodeId>) {
        let all = self.dirty_all || (self.dirty && self.dirty_roots.is_empty());
        self.dirty = false;
        self.dirty_all = false;
        (all, std::mem::take(&mut self.dirty_roots))
    }

    /// Flushes any queued fullscreen modal / `<Window>` root sizes to `control`.
    pub fn sync_root_sizes(&mut self, control: &EngineControl) {
        if self.pending_root_sizes.is_empty() {
            return;
        }
        let size = self.viewport;
        for id in self.pending_root_sizes.drain(..) {
            if self.fullscreen_modals.contains(&id) {
                control.set_root_size(id, size, EdgeInsets::default());
            }
        }
    }

    /// Applies every [`MountItem`] in `batch`, in order.
    pub fn apply_batch(&mut self, batch: MountBatch) {
        if batch.items.is_empty() {
            return;
        }
        let mut touched_nodes: Vec<NodeId> = Vec::with_capacity(batch.items.len());
        let detaches = batch
            .items
            .iter()
            .any(|i| matches!(i, MountItem::Remove { .. } | MountItem::Delete { .. }));
        for item in batch.items {
            self.apply_item(item, &mut touched_nodes);
        }
        // Removing an ancestor of the focused node leaves focus on a detached
        // node, which would swallow the next key press. Checked after the whole
        // batch so a subtree that is only moved keeps its focus.
        if detaches && let Some(focused) = self.focused {
            let root = self.owning_root(focused);
            if root != ROOT_ID && !self.window_roots.contains(&root) {
                self.focused = None;
            }
        }
        self.dirty = true;
        for id in touched_nodes {
            let root = self.owning_root(id);
            self.dirty_roots.insert(root);
        }
    }

    fn apply_item(&mut self, item: MountItem, touched: &mut Vec<NodeId>) {
        match item {
            MountItem::Create { id, kind } => {
                if let Some(existing) = self.nodes.get_mut(&id) {
                    existing.kind = kind;
                } else {
                    self.nodes.insert(id, ViewNode::new(id, kind));
                }
                if kind == ViewKind::Modal
                    && !self.window_roots.contains(&id)
                    && self.fullscreen_modals.insert(id)
                {
                    self.pending_root_sizes.push(id);
                }
                touched.push(id);
            }
            MountItem::Insert {
                parent,
                child,
                before,
            } => {
                if let Some(old_parent) = self.nodes.get(&child).and_then(|c| c.parent) {
                    touched.push(old_parent);
                }
                self.detach_child(child);
                if self.window_roots.contains(&child) {
                    touched.push(child);
                    return;
                }
                if let Some(c) = self.nodes.get_mut(&child) {
                    c.parent = Some(parent);
                }
                if let Some(p) = self.nodes.get_mut(&parent) {
                    if let Some(before_id) = before
                        && let Some(pos) = p.children.iter().position(|&id| id == before_id)
                    {
                        p.children.insert(pos, child);
                    } else {
                        p.children.push(child);
                    }
                }
                touched.push(parent);
            }
            MountItem::Remove { id } => {
                if let Some(old_parent) = self.nodes.get(&id).and_then(|c| c.parent) {
                    touched.push(old_parent);
                }
                self.detach_child(id);
                if self.focused == Some(id) {
                    self.focused = None;
                }
            }
            MountItem::Delete { id } => {
                if let Some(old_parent) = self.nodes.get(&id).and_then(|c| c.parent) {
                    touched.push(old_parent);
                }
                self.detach_child(id);
                if id != ROOT_ID {
                    self.nodes.remove(&id);
                }
                self.fullscreen_modals.remove(&id);
                if self.window_roots.remove(&id) {
                    self.closed_windows.push(id);
                }
                if self.focused == Some(id) {
                    self.focused = None;
                }
            }
            MountItem::Frame { id, mut frame } => {
                if self.window_roots.contains(&id) {
                    frame.origin = Point::default();
                }
                if let Some(node) = self.nodes.get_mut(&id) {
                    node.frame = frame;
                    if node.kind == ViewKind::Scroll {
                        Self::clamp_scroll_node(node);
                    }
                }
                touched.push(id);
            }
            MountItem::Overflow { id, extent } => {
                if let Some(node) = self.nodes.get_mut(&id) {
                    node.overflow = extent;
                }
                touched.push(id);
            }
            MountItem::ViewStyle { id, style } => {
                if let Some(node) = self.nodes.get_mut(&id) {
                    node.style = *style;
                }
                touched.push(id);
            }
            MountItem::ViewProps { id, props } => {
                if let Some(node) = self.nodes.get_mut(&id) {
                    node.props = *props;
                }
                touched.push(id);
            }
            MountItem::Text {
                id,
                text,
                layout,
                content,
            } => {
                if let Some(node) = self.nodes.get_mut(&id) {
                    node.text = Some((text, layout, content));
                }
                touched.push(id);
            }
            MountItem::Events { id, events } => {
                if let Some(node) = self.nodes.get_mut(&id) {
                    node.events = events;
                }
            }
            MountItem::TrackStates { id, states } => {
                if let Some(node) = self.nodes.get_mut(&id) {
                    node.track_states = states;
                    node.active_states &= states;
                }
                touched.push(id);
            }
            MountItem::Image {
                id,
                source,
                resize_mode,
                options,
            } => {
                if let Some(node) = self.nodes.get_mut(&id) {
                    node.image = source.map(|source| ImageNode {
                        source,
                        resize_mode,
                        options,
                    });
                }
                touched.push(id);
            }
            MountItem::ScrollConfig {
                id,
                horizontal,
                scrollbar_visible,
                replaced,
                ..
            } => {
                if let Some(node) = self.nodes.get_mut(&id) {
                    node.scroll.horizontal = horizontal;
                    node.scroll.scrollbar_visible = scrollbar_visible && !replaced;
                }
                touched.push(id);
            }
            MountItem::ScrollContent { id, size } => {
                if let Some(node) = self.nodes.get_mut(&id) {
                    node.scroll.content_size = size;
                    Self::clamp_scroll_node(node);
                }
                touched.push(id);
            }
            MountItem::ScrollBy { id, dx, dy } => {
                if let Some(node) = self.nodes.get_mut(&id) {
                    node.scroll.offset.x = Points(node.scroll.offset.x.0 + dx.0);
                    node.scroll.offset.y = Points(node.scroll.offset.y.0 + dy.0);
                    node.scroll.applied = node.scroll.applied.wrapping_add(1);
                    Self::clamp_scroll_node(node);
                    let offset = node.scroll.offset;
                    let applied = node.scroll.applied;
                    self.pending_actions.push(PendingTreeAction::ScrollChanged {
                        id,
                        offset,
                        applied,
                    });
                }
                touched.push(id);
            }
            MountItem::Canvas { id, drawing } => {
                if let Some(node) = self.nodes.get_mut(&id) {
                    node.canvas = Some(drawing);
                }
                touched.push(id);
            }
            MountItem::Keymap(keymap) => {
                let used = !keymap.is_empty() || keymap.takes_typed();
                self.keymap = used.then_some(keymap);
            }
            MountItem::Input { id, config } => {
                if let Some(node) = self.nodes.get_mut(&id) {
                    let auto_focus = config.auto_focus;
                    node.input.config = Some(*config);
                    if auto_focus && self.focused.is_none() {
                        self.focused = Some(id);
                        self.pending_actions.push(PendingTreeAction::FocusChanged {
                            prev: None,
                            next: Some(id),
                        });
                    }
                }
                touched.push(id);
            }
            MountItem::InputValue { id, text, count } => {
                if let Some(node) = self.nodes.get_mut(&id)
                    && count >= node.input.edit_count
                {
                    node.input.value = text;
                    node.input.caret = node.input.value.len();
                    node.input.selection_anchor = None;
                    node.input.edit_count = count;
                }
                touched.push(id);
            }
            MountItem::InputContent { id, content } => {
                if let Some(node) = self.nodes.get_mut(&id) {
                    node.input.content = content;
                }
                touched.push(id);
            }
            MountItem::ModalConfig { id, config } => {
                if config.presentation == ModalPresentation::FullScreen
                    && !self.window_roots.contains(&id)
                {
                    if self.fullscreen_modals.insert(id) {
                        self.pending_root_sizes.push(id);
                    }
                } else {
                    self.fullscreen_modals.remove(&id);
                }
                touched.push(id);
            }
            MountItem::Command { id, command } => match command {
                Command::Focus => {
                    if self.nodes.contains_key(&id) {
                        let prev = self.focused;
                        if let Some(p) = prev {
                            touched.push(p);
                        }
                        self.focused = Some(id);
                        if let Some(node) = self.nodes.get_mut(&id) {
                            node.wants_focus = true;
                        }
                        if prev != Some(id) {
                            self.pending_actions.push(PendingTreeAction::FocusChanged {
                                prev,
                                next: Some(id),
                            });
                        }
                        touched.push(id);
                    }
                }
                Command::Blur => {
                    if id == ROOT_ID || self.focused == Some(id) {
                        let prev = self.focused.take();
                        if let Some(p) = prev {
                            touched.push(p);
                            self.pending_actions.push(PendingTreeAction::FocusChanged {
                                prev: Some(p),
                                next: None,
                            });
                        }
                    }
                }
                Command::SetSelection { start, end } => {
                    if let Some(node) = self.nodes.get_mut(&id) {
                        let s = utf16_to_utf8(&node.input.value, start);
                        let e = utf16_to_utf8(&node.input.value, end);
                        node.input.selection_anchor = (s != e).then_some(s);
                        node.input.caret = e;
                        node.input.clamp_caret();
                        touched.push(id);
                    }
                }
                Command::InsertText(text) => {
                    if let Some(node) = self.nodes.get_mut(&id) {
                        node.input.clamp_caret();
                        let deleted = node.input.delete_selection();
                        if !text.is_empty() {
                            node.input.value.insert_str(node.input.caret, &text);
                            node.input.caret += text.len();
                        }
                        if deleted || !text.is_empty() {
                            node.input.edit_count = node.input.edit_count.wrapping_add(1);
                            self.pending_actions.push(PendingTreeAction::ChangeText {
                                id,
                                text: node.input.value.clone(),
                                count: node.input.edit_count,
                            });
                        }
                        touched.push(id);
                    }
                }
                Command::ScrollTo { x, y, .. } => {
                    if let Some(node) = self.nodes.get_mut(&id) {
                        node.scroll.offset = Point { x, y };
                        node.scroll.applied = node.scroll.applied.wrapping_add(1);
                        Self::clamp_scroll_node(node);
                        let offset = node.scroll.offset;
                        let applied = node.scroll.applied;
                        self.pending_actions.push(PendingTreeAction::ScrollChanged {
                            id,
                            offset,
                            applied,
                        });
                    }
                    touched.push(id);
                }
                Command::ScrollToEnd { .. } => {
                    if let Some(node) = self.nodes.get_mut(&id) {
                        let max_x =
                            (node.scroll.content_size.width.0 - node.frame.size.width.0).max(0.0);
                        let max_y =
                            (node.scroll.content_size.height.0 - node.frame.size.height.0).max(0.0);
                        if node.scroll.horizontal {
                            node.scroll.offset.x = Points(max_x);
                        } else {
                            node.scroll.offset.y = Points(max_y);
                        }
                        node.scroll.applied = node.scroll.applied.wrapping_add(1);
                        Self::clamp_scroll_node(node);
                        let offset = node.scroll.offset;
                        let applied = node.scroll.applied;
                        self.pending_actions.push(PendingTreeAction::ScrollChanged {
                            id,
                            offset,
                            applied,
                        });
                    }
                    touched.push(id);
                }
                Command::ExitApp => {
                    self.exit_requested = true;
                }
                Command::Desktop(desktop) => {
                    if matches!(*desktop, DesktopCommand::OpenWindow(_)) && id != ROOT_ID {
                        if let Some(old_parent) = self.nodes.get(&id).and_then(|c| c.parent) {
                            touched.push(old_parent);
                        }
                        self.detach_child(id);
                        self.fullscreen_modals.remove(&id);
                        self.window_roots.insert(id);
                        if let Some(node) = self.nodes.get_mut(&id) {
                            node.frame.origin = Point::default();
                        }
                    }
                    touched.push(id);
                    self.window_commands.push((id, *desktop));
                }
                _ => {}
            },
            _ => {}
        }
    }

    fn detach_child(&mut self, child: NodeId) {
        let old_parent = self.nodes.get_mut(&child).and_then(|c| c.parent.take());
        if let Some(pid) = old_parent
            && let Some(p) = self.nodes.get_mut(&pid)
        {
            p.children.retain(|&id| id != child);
        }
    }

    /// Clamps a scroll node's offset to `0..=max(0, content - viewport)`.
    pub fn clamp_scroll_node(node: &mut ViewNode) {
        let max_x = (node.scroll.content_size.width.0 - node.frame.size.width.0).max(0.0);
        let max_y = (node.scroll.content_size.height.0 - node.frame.size.height.0).max(0.0);
        node.scroll.offset.x = Points(node.scroll.offset.x.0.clamp(0.0, max_x));
        node.scroll.offset.y = Points(node.scroll.offset.y.0.clamp(0.0, max_y));
    }

    /// Collects the ancestor chain from `id` up to [`ROOT_ID`] (inclusive).
    pub fn ancestors(&self, mut id: NodeId) -> Vec<NodeId> {
        let mut chain = Vec::new();
        while let Some(node) = self.nodes.get(&id) {
            chain.push(id);
            match node.parent {
                Some(p) if p != id => id = p,
                _ => break,
            }
        }
        chain
    }

    /// Computes a node's absolute top-left origin in surface pixels (accounting
    /// for all ancestor frames and scroll offsets).
    pub fn absolute_origin(&self, id: NodeId) -> Point<Points> {
        let mut x = 0.0f32;
        let mut y = 0.0f32;
        let mut cur = Some(id);
        while let Some(nid) = cur {
            let Some(node) = self.nodes.get(&nid) else {
                break;
            };
            let (tx, ty) = node.transform_offset();
            x += node.frame.origin.x.0 + tx;
            y += node.frame.origin.y.0 + ty;
            if let Some(pid) = node.parent
                && let Some(parent) = self.nodes.get(&pid)
                && parent.kind == ViewKind::Scroll
            {
                x -= parent.scroll.offset.x.0;
                y -= parent.scroll.offset.y.0;
            }
            cur = node.parent;
        }
        Point {
            x: Points(x),
            y: Points(y),
        }
    }
}

/// Shared [`MountSink`] feeding a [`ViewTree`] behind a mutex and invoking an
/// optional wake callback on every commit or `request_frame`.
#[derive(Clone)]
pub struct TreeSink {
    tree: Arc<Mutex<ViewTree>>,
    wake: Arc<dyn Fn() + Send + Sync>,
    on_error: Option<Arc<dyn Fn(&str) + Send + Sync>>,
}

impl TreeSink {
    /// Creates a sink backed by `tree`, calling `wake` whenever batches arrive.
    pub fn new(tree: Arc<Mutex<ViewTree>>, wake: Arc<dyn Fn() + Send + Sync>) -> Self {
        Self {
            tree,
            wake,
            on_error: None,
        }
    }

    /// Attaches an error callback invoked by [`MountSink::report_error`].
    pub fn with_error_reporter(mut self, on_error: Arc<dyn Fn(&str) + Send + Sync>) -> Self {
        self.on_error = Some(on_error);
        self
    }
}

impl MountSink for TreeSink {
    fn submit(&self, batch: MountBatch) {
        if let Ok(mut tree) = self.tree.lock() {
            tree.apply_batch(batch);
        }
        (self.wake)();
    }

    fn request_frame(&self) {
        if let Ok(mut tree) = self.tree.lock() {
            tree.frame_requested = true;
        }
        (self.wake)();
    }

    fn report_error(&self, message: &str) {
        if let Some(cb) = &self.on_error {
            cb(message);
        } else {
            eprintln!("nsh-platform-ewokos [app error]: {message}");
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn dirty_roots_isolates_sibling_windows() {
        let mut tree = ViewTree::new(Size::new(Points(800.0), Points(600.0)));
        let _ = tree.take_dirty_roots();

        let win_a: NodeId = 10;
        let child_a: NodeId = 11;
        let win_b: NodeId = 20;
        let child_b: NodeId = 21;
        tree.window_roots.insert(win_a);
        tree.window_roots.insert(win_b);
        tree.nodes.insert(win_a, ViewNode::new(win_a, ViewKind::View));
        tree.nodes.insert(win_b, ViewNode::new(win_b, ViewKind::View));

        let mut init = MountBatch::default();
        init.items.push(MountItem::Create { id: child_a, kind: ViewKind::View });
        init.items.push(MountItem::Insert { parent: win_a, child: child_a, before: None });
        init.items.push(MountItem::Create { id: child_b, kind: ViewKind::View });
        init.items.push(MountItem::Insert { parent: win_b, child: child_b, before: None });
        tree.apply_batch(init);
        let _ = tree.take_dirty_roots();

        // Mutate only child_a: only win_a should be marked dirty.
        let mut batch = MountBatch::default();
        batch.items.push(MountItem::Frame {
            id: child_a,
            frame: Bounds::new(Point::default(), Size::new(Points(50.0), Points(20.0))),
        });
        tree.apply_batch(batch);

        let (all, roots) = tree.take_dirty_roots();
        assert!(!all);
        assert!(roots.contains(&win_a));
        assert!(!roots.contains(&win_b));
    }

    #[test]
    fn removing_an_ancestor_clears_focus_but_moving_it_does_not() {
        let mut tree = ViewTree::new(Size::new(Points(800.0), Points(600.0)));
        let (row, button): (NodeId, NodeId) = (10, 11);
        let insert_row = || MountItem::Insert { parent: ROOT_ID, child: row, before: None };
        let mut init = MountBatch::default();
        init.items.push(MountItem::Create { id: row, kind: ViewKind::View });
        init.items.push(MountItem::Create { id: button, kind: ViewKind::View });
        init.items.push(insert_row());
        init.items.push(MountItem::Insert { parent: row, child: button, before: None });
        tree.apply_batch(init);
        tree.focused = Some(button);

        let mut moved = MountBatch::default();
        moved.items.push(MountItem::Remove { id: row });
        moved.items.push(insert_row());
        tree.apply_batch(moved);
        assert_eq!(tree.focused, Some(button));

        let mut removed = MountBatch::default();
        removed.items.push(MountItem::Remove { id: row });
        tree.apply_batch(removed);
        assert_eq!(tree.focused, None);
    }
}
