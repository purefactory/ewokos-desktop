//! Standard OS Input Source & IME Framework for EwokOS (`/bin/nsh`).
//!
//! Architecture aligns with macOS Text Input Sources & Windows TSF:
//! - Every language / layout / IME is registered in [`CATALOG`] as an
//!   [`InputSourceInfo`] descriptor and instantiated via [`create_engine`].
//! - Both external hardware keyboards (via `deskd`'s `DESK_EVT_IME_KEY`) and the
//!   on-screen [`VirtualKeyboard`](apps/shared/keyboard.tsx) feed keys into the
//!   single [`ImeManager`] instance, guaranteeing identical composition,
//!   dictionaries, candidate selection, and language switching.
//! - User-enabled Input Sources persist in `/tmp/desk-input-sources.json` (and
//!   `/etc/desk/input-sources.json` when writable), synchronized live between
//!   System Settings, MenuBar, CandidatePopup, and VirtualKeyboard.

#![allow(missing_docs)]

pub mod hangul;
pub mod japanese;
pub mod keymap;
pub mod pinyin;
pub mod pinyin_dict;

use std::fs;

use serde_json::{Value, json};

/// USB HID Usage Page 0x07 keycodes (`libs/protocol/include/desk/input.h`).
#[allow(non_snake_case, dead_code)]
pub mod HID {
    pub const A: u32 = 0x04;
    pub const B: u32 = 0x05;
    pub const C: u32 = 0x06;
    pub const D: u32 = 0x07;
    pub const E: u32 = 0x08;
    pub const F: u32 = 0x09;
    pub const G: u32 = 0x0A;
    pub const H: u32 = 0x0B;
    pub const I: u32 = 0x0C;
    pub const J: u32 = 0x0D;
    pub const K: u32 = 0x0E;
    pub const L: u32 = 0x0F;
    pub const M: u32 = 0x10;
    pub const N: u32 = 0x11;
    pub const O: u32 = 0x12;
    pub const P: u32 = 0x13;
    pub const Q: u32 = 0x14;
    pub const R: u32 = 0x15;
    pub const S: u32 = 0x16;
    pub const T: u32 = 0x17;
    pub const U: u32 = 0x18;
    pub const V: u32 = 0x19;
    pub const W: u32 = 0x1A;
    pub const X: u32 = 0x1B;
    pub const Y: u32 = 0x1C;
    pub const Z: u32 = 0x1D;
    pub const K1: u32 = 0x1E;
    pub const K2: u32 = 0x1F;
    pub const K3: u32 = 0x20;
    pub const K4: u32 = 0x21;
    pub const K5: u32 = 0x22;
    pub const K6: u32 = 0x23;
    pub const K7: u32 = 0x24;
    pub const K8: u32 = 0x25;
    pub const K9: u32 = 0x26;
    pub const K0: u32 = 0x27;
    pub const ENTER: u32 = 0x28;
    pub const ESC: u32 = 0x29;
    pub const BACKSPACE: u32 = 0x2A;
    pub const TAB: u32 = 0x2B;
    pub const SPACE: u32 = 0x2C;
    pub const MINUS: u32 = 0x2D;
    pub const EQUAL: u32 = 0x2E;
    pub const LEFTBRACE: u32 = 0x2F;
    pub const RIGHTBRACE: u32 = 0x30;
    pub const BACKSLASH: u32 = 0x31;
    pub const SEMICOLON: u32 = 0x33;
    pub const APOSTROPHE: u32 = 0x34;
    pub const GRAVE: u32 = 0x35;
    pub const COMMA: u32 = 0x36;
    pub const DOT: u32 = 0x37;
    pub const SLASH: u32 = 0x38;
    pub const PAGEUP: u32 = 0x4B;
    pub const PAGEDOWN: u32 = 0x4E;
    pub const RIGHT: u32 = 0x4F;
    pub const LEFT: u32 = 0x50;
    pub const DOWN: u32 = 0x51;
    pub const UP: u32 = 0x52;
}

/// Desk modifier bitmask (`libs/protocol/include/desk/input.h`).
#[allow(non_snake_case, dead_code)]
pub mod MOD {
    pub const SHIFT: u32 = 1 << 0;
    pub const CTRL: u32 = 1 << 1;
    pub const ALT: u32 = 1 << 2;
    pub const META: u32 = 1 << 3;
    pub const CAPS: u32 = 1 << 4;
}

/// Static metadata describing an available system Input Source.
#[derive(Debug, Clone, Copy)]
pub struct InputSourceInfo {
    /// Stable identifier (e.g. `"en-US"`, `"zh-CN-pinyin"`).
    pub id: &'static str,
    /// BCP-47 language tag (e.g. `"zh-Hans"`, `"ja-JP"`, `"ko-KR"`).
    pub language: &'static str,
    /// Native display name (e.g. `"简体拼音"`, `"日本語 (ローマ字)"`).
    pub name: &'static str,
    /// English display name for search / accessibility.
    pub english_name: &'static str,
    /// Compact 1-2 glyph badge shown in MenuBar and keyboard indicator (`"EN"`, `"拼"`, `"あ"`, `"한"`).
    pub short_label: &'static str,
    /// Paradigm: `"passthrough"` | `"keymap"` | `"ime"`.
    pub kind: &'static str,
    /// Virtual keyboard keycap layout: `"qwerty"` | `"azerty"` | `"qwertz"` | `"jcuken"` | `"2bulsik"`.
    pub layout: &'static str,
    /// Human-readable description shown in System Settings → Keyboard.
    pub description: &'static str,
}

impl InputSourceInfo {
    pub fn to_json(&self) -> Value {
        json!({
            "id": self.id,
            "language": self.language,
            "name": self.name,
            "englishName": self.english_name,
            "shortLabel": self.short_label,
            "kind": self.kind,
            "layout": self.layout,
            "description": self.description,
        })
    }
}

/// One candidate item shown in the floating popup or virtual keyboard bar.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CandidateItem {
    /// Global candidate index passed back to `select_candidate`.
    pub index: usize,
    /// Display hotkey label (`"1"`, `"2"`, …).
    pub label: String,
    /// Candidate UTF-8 string.
    pub text: String,
    /// Optional annotation / reading hint.
    pub hint: String,
}

/// Active composition snapshot emitted to apps (`IME_PREEDIT`) and Shell UI.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct CompositionView {
    pub preedit: String,
    pub cursor_begin: usize,
    pub cursor_end: usize,
    pub candidates: Vec<CandidateItem>,
    pub selected_in_page: usize,
    pub page: usize,
    pub has_prev: bool,
    pub has_next: bool,
}

/// Result returned by an [`InputEngine`] after processing a key or UI action.
#[derive(Debug, Clone, Default)]
pub struct EngineOutcome {
    /// `true` if the IME consumed the key; `false` to forward to focused window.
    pub consumed: bool,
    /// Optional committed UTF-8 string to inject via `DESK_REQ_IME_COMMIT`.
    pub commit: Option<String>,
    /// `true` when preedit or candidate list changed.
    pub state_changed: bool,
}

impl EngineOutcome {
    pub fn unconsumed() -> Self {
        Self {
            consumed: false,
            commit: None,
            state_changed: false,
        }
    }

    pub fn consumed_noop() -> Self {
        Self {
            consumed: true,
            commit: None,
            state_changed: false,
        }
    }

    pub fn consumed_update() -> Self {
        Self {
            consumed: true,
            commit: None,
            state_changed: true,
        }
    }

    pub fn consumed_preedit_cleared() -> Self {
        Self {
            consumed: true,
            commit: None,
            state_changed: true,
        }
    }

    pub fn commit(text: String) -> Self {
        Self {
            consumed: true,
            commit: Some(text),
            state_changed: true,
        }
    }
}

/// Extensible input engine interface implemented by every language / layout / IME.
pub trait InputEngine: Send {
    fn info(&self) -> &'static InputSourceInfo;
    /// Whether `deskd` should intercept physical keys when this source is active.
    fn captures_hardware_keys(&self) -> bool;
    fn process_key(
        &mut self,
        keycode: u32,
        modifiers: u32,
        ascii: u8,
        full_width_punct: bool,
    ) -> EngineOutcome;
    fn select_candidate(&mut self, index: usize) -> EngineOutcome;
    fn page_candidates(&mut self, delta: i32) -> EngineOutcome;
    fn commit_raw(&mut self) -> EngineOutcome;
    fn reset(&mut self);
    fn composition(&self) -> CompositionView;
}

static CATALOG: &[&InputSourceInfo] = &[
    &keymap::SPEC_EN_US,
    &pinyin::SPEC_ZH_PINYIN,
    &japanese::SPEC_JA_ROMAJI,
    &hangul::SPEC_KO_2BULSIK,
    &keymap::SPEC_FR_FR.info,
    &keymap::SPEC_DE_DE.info,
    &keymap::SPEC_ES_ES.info,
    &keymap::SPEC_RU_RU.info,
];

/// Global catalog of all built-in Input Sources (standard macOS/Windows registry).
/// Adding a new language only requires registering it here and in [`create_engine`].
pub fn catalog() -> &'static [&'static InputSourceInfo] {
    CATALOG
}

/// Looks up metadata for an Input Source id.
pub fn find_source_info(id: &str) -> Option<&'static InputSourceInfo> {
    catalog().iter().copied().find(|s| s.id == id)
}

/// Instantiates the [`InputEngine`] for a given Input Source id.
pub fn create_engine(id: &str) -> Box<dyn InputEngine> {
    match id {
        "zh-CN-pinyin" => Box::new(pinyin::PinyinEngine::new()),
        "ja-JP-romaji" => Box::new(japanese::JapaneseEngine::new()),
        "ko-KR-2bulsik" => Box::new(hangul::HangulEngine::new()),
        "fr-FR" => Box::new(keymap::KeymapEngine::new(&keymap::SPEC_FR_FR)),
        "de-DE" => Box::new(keymap::KeymapEngine::new(&keymap::SPEC_DE_DE)),
        "es-ES" => Box::new(keymap::KeymapEngine::new(&keymap::SPEC_ES_ES)),
        "ru-RU" => Box::new(keymap::KeymapEngine::new(&keymap::SPEC_RU_RU)),
        _ => Box::new(keymap::PassthroughEngine),
    }
}

/// Persisted config paths (runtime tmp + persistent `/etc/desk`).
pub const IME_LIVE_CFG_PATH: &str = "/tmp/desk-input-sources.json";
pub const IME_ETC_CFG_PATH: &str = "/etc/desk/input-sources.json";

/// Cursor geometry reported by the focused app via `DESK_EVT_TEXT_INPUT_STATE`.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct CaretRect {
    pub x: i32,
    pub y: i32,
    pub w: i32,
    pub h: i32,
}

/// Unified system IME manager hosted inside `/bin/nsh --shell`.
pub struct ImeManager {
    enabled_ids: Vec<String>,
    active_id: String,
    engine: Box<dyn InputEngine>,
    full_width_punct: bool,
    shortcut: String,
    input_active: bool,
    focused_win_id: i32,
    purpose: u32,
    cursor_rect: CaretRect,
    hw_keyboard_present: bool,
    hw_keyboard_active: bool,
    soft_keyboard_mode: String,
    /// Tracks which HID keycodes were consumed on key-down so their matching
    /// key-up is also swallowed cleanly instead of leaking to the app.
    consumed_hid: [bool; 256],
    last_preedit_sent: String,
}

impl Default for ImeManager {
    fn default() -> Self {
        Self::new()
    }
}

impl ImeManager {
    /// Creates an [`ImeManager`] initialized from persisted input-source config
    /// (defaulting to `["en-US", "zh-CN-pinyin"]` with `en-US` active).
    pub fn new() -> Self {
        let mut mgr = Self {
            enabled_ids: vec!["en-US".to_string(), "zh-CN-pinyin".to_string()],
            active_id: "en-US".to_string(),
            engine: create_engine("en-US"),
            full_width_punct: true,
            shortcut: "ctrl+space".to_string(),
            input_active: false,
            focused_win_id: 0,
            purpose: 0,
            cursor_rect: CaretRect::default(),
            hw_keyboard_present: false,
            hw_keyboard_active: false,
            soft_keyboard_mode: "auto".to_string(),
            consumed_hid: [false; 256],
            last_preedit_sent: String::new(),
        };
        mgr.load_persisted();
        mgr
    }

    pub fn load_persisted(&mut self) {
        let raw = fs::read_to_string(IME_LIVE_CFG_PATH)
            .or_else(|_| fs::read_to_string(IME_ETC_CFG_PATH))
            .ok();
        let Some(text) = raw else {
            return;
        };
        let Ok(val) = serde_json::from_str::<Value>(&text) else {
            return;
        };
        self.apply_config_json(&val, false);
    }

    pub fn persist(&self) {
        let payload = json!({
            "enabledIds": self.enabled_ids,
            "activeId": self.active_id,
            "fullWidthPunct": self.full_width_punct,
            "shortcut": self.shortcut,
            "softKeyboardMode": self.soft_keyboard_mode,
        });
        if let Ok(text) = serde_json::to_string_pretty(&payload) {
            let line = format!("{text}\n");
            let _ = fs::write(IME_LIVE_CFG_PATH, &line);
            let _ = fs::write(IME_ETC_CFG_PATH, &line);
        }
    }

    /// Returns whether `deskd` should route physical hardware keys to this IME.
    pub fn should_capture_hardware_keys(&self) -> bool {
        self.engine.captures_hardware_keys()
    }

    pub fn active_id(&self) -> &str {
        &self.active_id
    }

    pub fn enabled_ids(&self) -> &[String] {
        &self.enabled_ids
    }

    /// Applies an input-source configuration update (from Settings or startup).
    pub fn apply_config_json(&mut self, val: &Value, save: bool) {
        if let Some(arr) = val.get("enabledIds").and_then(Value::as_array) {
            let mut next: Vec<String> = Vec::new();
            for item in arr {
                if let Some(id) = item.as_str()
                    && find_source_info(id).is_some()
                    && !next.iter().any(|x| x == id)
                {
                    next.push(id.to_string());
                }
            }
            if !next.is_empty() {
                self.enabled_ids = next;
            }
        }
        if let Some(fwp) = val.get("fullWidthPunct").and_then(Value::as_bool) {
            self.full_width_punct = fwp;
        }
        if let Some(sc) = val.get("shortcut").and_then(Value::as_str)
            && !sc.is_empty()
        {
            self.shortcut = sc.to_string();
        }
        if let Some(mode) = val.get("softKeyboardMode").and_then(Value::as_str)
            && matches!(mode, "auto" | "always" | "off")
        {
            self.soft_keyboard_mode = mode.to_string();
        }
        let target_active = val
            .get("activeId")
            .and_then(Value::as_str)
            .map(str::to_string)
            .unwrap_or_else(|| self.active_id.clone());
        if self.enabled_ids.iter().any(|x| x == &target_active) {
            if target_active != self.active_id {
                self.switch_engine(&target_active);
            }
        } else if let Some(first) = self.enabled_ids.first().cloned() {
            self.switch_engine(&first);
        }
        if save {
            self.persist();
        }
    }

    fn switch_engine(&mut self, id: &str) {
        self.engine.reset();
        self.consumed_hid = [false; 256];
        self.active_id = id.to_string();
        self.engine = create_engine(id);
    }

    /// Selects a specific enabled input source by id (adding it if valid).
    pub fn select_source(&mut self, id: &str) -> bool {
        if find_source_info(id).is_none() {
            return false;
        }
        if !self.enabled_ids.iter().any(|x| x == id) {
            self.enabled_ids.push(id.to_string());
        }
        if self.active_id != id {
            self.switch_engine(id);
        }
        self.persist();
        true
    }

    /// Cycles to the next enabled input source (used by `Ctrl+Space` and Globe key).
    pub fn cycle_source(&mut self) -> String {
        if self.enabled_ids.len() <= 1 {
            return self.active_id.clone();
        }
        let pos = self
            .enabled_ids
            .iter()
            .position(|x| x == &self.active_id)
            .unwrap_or(0);
        let next = self.enabled_ids[(pos + 1) % self.enabled_ids.len()].clone();
        self.switch_engine(&next);
        self.persist();
        next
    }

    /// Updates active text-input caret state and hardware keyboard status reported by `deskd`.
    pub fn set_text_input_state(
        &mut self,
        win_id: i32,
        active: bool,
        purpose: u32,
        flags: u32,
        rect: CaretRect,
    ) -> bool {
        let win_changed = self.focused_win_id != win_id && win_id > 0;
        self.hw_keyboard_present = (flags & (1u32 << 16)) != 0;
        self.hw_keyboard_active = (flags & (1u32 << 17)) != 0;
        self.input_active = active;
        self.purpose = if active { purpose } else { 0 };
        if active {
            self.focused_win_id = win_id;
            self.cursor_rect = rect;
        } else if win_id == 0 || self.focused_win_id == win_id {
            self.focused_win_id = 0;
        }
        if !active || win_changed || purpose == 2 {
            let had_preedit = !self.engine.composition().preedit.is_empty();
            self.engine.reset();
            return had_preedit || true;
        }
        true
    }

    /// Processes a physical or virtual keyboard event.
    pub fn process_key_event(
        &mut self,
        keycode: u32,
        pressed: bool,
        modifiers: u32,
        ascii: u8,
    ) -> EngineOutcome {
        let slot = (keycode as usize).min(255);
        if !pressed {
            if self.consumed_hid[slot] {
                self.consumed_hid[slot] = false;
                return EngineOutcome::consumed_noop();
            }
            return EngineOutcome::unconsumed();
        }
        let outcome = self
            .engine
            .process_key(keycode, modifiers, ascii, self.full_width_punct);
        if outcome.consumed {
            self.consumed_hid[slot] = true;
        }
        outcome
    }

    pub fn select_candidate(&mut self, index: usize) -> EngineOutcome {
        self.engine.select_candidate(index)
    }

    pub fn page_candidates(&mut self, delta: i32) -> EngineOutcome {
        self.engine.page_candidates(delta)
    }

    pub fn commit_raw(&mut self) -> EngineOutcome {
        self.engine.commit_raw()
    }

    pub fn reset_composition(&mut self) {
        self.engine.reset();
    }

    /// Returns `Some((preedit, cursor_begin, cursor_end))` only when the
    /// preedit string changed since the last sync to `deskd`.
    pub fn take_preedit_delta(&mut self) -> Option<(String, usize, usize)> {
        let comp = self.engine.composition();
        if comp.preedit == self.last_preedit_sent {
            return None;
        }
        self.last_preedit_sent = comp.preedit.clone();
        Some((comp.preedit, comp.cursor_begin, comp.cursor_end))
    }

    /// Full catalog payload for `ewok.ime.catalog`.
    pub fn catalog_json() -> Value {
        Value::Array(catalog().iter().map(|s| s.to_json()).collect())
    }

    /// Current live state payload for `ewok.ime.state` and `ewok.ime.state` events.
    pub fn state_json(&self) -> Value {
        let comp = self.engine.composition();
        let active_info = find_source_info(&self.active_id)
            .unwrap_or(&keymap::SPEC_EN_US)
            .to_json();
        let sources: Vec<Value> = self
            .enabled_ids
            .iter()
            .filter_map(|id| find_source_info(id).map(InputSourceInfo::to_json))
            .collect();
        let candidates: Vec<Value> = comp
            .candidates
            .iter()
            .map(|c| {
                json!({
                    "index": c.index,
                    "label": c.label,
                    "text": c.text,
                    "hint": c.hint,
                })
            })
            .collect();
        json!({
            "activeId": self.active_id,
            "enabledIds": self.enabled_ids,
            "active": active_info,
            "sources": sources,
            "preedit": comp.preedit,
            "cursorBegin": comp.cursor_begin,
            "cursorEnd": comp.cursor_end,
            "candidates": candidates,
            "selectedIndex": comp.selected_in_page,
            "page": comp.page,
            "hasPrev": comp.has_prev,
            "hasNext": comp.has_next,
            "inputActive": self.input_active,
            "focusedWinId": if self.input_active { self.focused_win_id } else { 0 },
            "hwKeyboardPresent": self.hw_keyboard_present,
            "hwKeyboardActive": self.hw_keyboard_active,
            "softKeyboardMode": self.soft_keyboard_mode,
            "purpose": match self.purpose {
                1 => "number",
                2 => "password",
                3 => "email",
                4 => "url",
                5 => "search",
                _ => "text",
            },
            "cursorRect": {
                "x": self.cursor_rect.x,
                "y": self.cursor_rect.y,
                "w": self.cursor_rect.w,
                "h": self.cursor_rect.h,
            },
            "fullWidthPunct": self.full_width_punct,
            "shortcut": self.shortcut,
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn static_pinyin_tables_are_strictly_sorted() {
        for w in pinyin_dict::SYLLABLES.windows(2) {
            assert!(w[0].0 < w[1].0, "SYLLABLES out of order: {} >= {}", w[0].0, w[1].0);
        }
        for w in pinyin_dict::PHRASES.windows(2) {
            assert!(w[0].0 < w[1].0, "PHRASES out of order: {} >= {}", w[0].0, w[1].0);
        }
        for w in pinyin_dict::ABBREVS.windows(2) {
            assert!(w[0].0 < w[1].0, "ABBREVS out of order: {} >= {}", w[0].0, w[1].0);
        }
    }

    #[test]
    fn pinyin_composes_phrases_abbreviations_and_punctuation() {
        let mut eng = pinyin::PinyinEngine::new();
        for ch in "nihao".bytes() {
            let out = eng.process_key(HID::A + (ch - b'a') as u32, 0, ch, true);
            assert!(out.consumed);
        }
        let comp = eng.composition();
        assert_eq!(comp.preedit, "ni'hao");
        assert_eq!(comp.candidates[0].text, "你好");
        let commit = eng.process_key(HID::SPACE, 0, b' ', true);
        assert_eq!(commit.commit.as_deref(), Some("你好"));
        assert!(eng.composition().preedit.is_empty());

        // Chinese punctuation when idle.
        let comma = eng.process_key(HID::COMMA, 0, b',', true);
        assert_eq!(comma.commit.as_deref(), Some("，"));

        // Abbreviation: "srf" -> "输入法"
        for ch in "srf".bytes() {
            eng.process_key(HID::A + (ch - b'a') as u32, 0, ch, true);
        }
        assert_eq!(eng.composition().candidates[0].text, "输入法");
        eng.reset();

        // Continuous full-sentence Pinyin composition (Viterbi DP over phrases + syllables)
        for ch in "jintiantianqihenhao".bytes() {
            eng.process_key(HID::A + (ch - b'a') as u32, 0, ch, true);
        }
        let view = eng.composition();
        assert_eq!(view.preedit, "jin'tian'tian'qi'hen'hao");
        assert_eq!(
            view.candidates.first().map(|c| c.text.as_str()),
            Some("今天天气很好"),
            "continuous pinyin must compose full sentence as top candidate"
        );
        // Partial prefix pick ("今天") commits prefix and keeps remaining pinyin
        let idx = view
            .candidates
            .iter()
            .position(|c| c.text == "今天")
            .expect("prefix phrase '今天' must also be offered");
        let partial = eng.select_candidate(idx);
        assert_eq!(partial.commit.as_deref(), Some("今天"));
        let rem = eng.composition();
        assert_eq!(rem.preedit, "tian'qi'hen'hao");
        assert_eq!(
            rem.candidates.first().map(|c| c.text.as_str()),
            Some("天气很好")
        );
        let rest_commit = eng.select_candidate(0);
        assert_eq!(rest_commit.commit.as_deref(), Some("天气很好"));
        assert!(eng.composition().preedit.is_empty());

        // Mid-typing sentence prediction (trailing incomplete syllable)
        for ch in "jintiantianqihenh".bytes() {
            eng.process_key(HID::A + (ch - b'a') as u32, 0, ch, true);
        }
        assert_eq!(
            eng.composition().candidates.first().map(|c| c.text.as_str()),
            Some("今天天气很好")
        );
    }

    #[test]
    fn hangul_2bulsik_composes_splits_and_backspaces() {
        let mut eng = hangul::HangulEngine::new();
        // Type "gks" -> ㅎ + ㅏ + ㄴ = 한
        eng.process_key(HID::G, 0, b'g', true);
        assert_eq!(eng.composition().preedit, "ㅎ");
        eng.process_key(HID::K, 0, b'k', true);
        assert_eq!(eng.composition().preedit, "하");
        eng.process_key(HID::S, 0, b's', true);
        assert_eq!(eng.composition().preedit, "한");
        // Next vowel 'k' (ㅏ) splits ㄴ into next syllable -> commits "하", preedits "나"
        let split = eng.process_key(HID::K, 0, b'k', true);
        assert_eq!(split.commit.as_deref(), Some("하"));
        assert_eq!(eng.composition().preedit, "나");
        // Backspace decomposes "나" -> "ㄴ"
        eng.process_key(HID::BACKSPACE, 0, 0, true);
        assert_eq!(eng.composition().preedit, "ㄴ");
    }

    #[test]
    fn japanese_romaji_converts_kana_and_kanji() {
        let mut eng = japanese::JapaneseEngine::new();
        for ch in "nihongo".bytes() {
            eng.process_key(HID::A + (ch - b'a') as u32, 0, ch, true);
        }
        let comp = eng.composition();
        assert!(comp.candidates.iter().any(|c| c.text == "日本語"));
        assert!(comp.candidates.iter().any(|c| c.text == "にほんご"));
        assert!(comp.candidates.iter().any(|c| c.text == "ニホンゴ"));
    }

    #[test]
    fn keymap_layouts_produce_non_english_scripts() {
        let mut ru = keymap::KeymapEngine::new(&keymap::SPEC_RU_RU);
        assert_eq!(
            ru.process_key(HID::Q, 0, b'q', true).commit.as_deref(),
            Some("й")
        );
        let mut fr = keymap::KeymapEngine::new(&keymap::SPEC_FR_FR);
        assert_eq!(
            fr.process_key(HID::K2, 0, b'2', true).commit.as_deref(),
            Some("é")
        );
        // Dead key ^ + e -> ê
        assert!(fr.process_key(HID::LEFTBRACE, 0, b'[', true).consumed);
        assert_eq!(
            fr.process_key(HID::E, 0, b'e', true).commit.as_deref(),
            Some("ê")
        );
    }
}
