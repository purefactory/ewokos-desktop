//! Declarative keyboard layout (`keymap`) input sources and US passthrough.
//!
//! Adding a new non-compositional language (e.g. Italian, Portuguese, Greek,
//! Arabic, Dvorak, Colemak) is purely declarative: add one [`KeymapSpec`] entry
//! here and register it in `ime::mod`'s [`InputSourceRegistry`].

use super::{CompositionView, EngineOutcome, HID, InputEngine, InputSourceInfo, MOD};

/// Declarative mapping from USB HID Usage Page 0x07 keycode to `(normal, shifted)` UTF-8 strings.
pub struct KeymapSpec {
    /// Source descriptor exposed to Settings, MenuBar, and VirtualKeyboard.
    pub info: InputSourceInfo,
    /// `(hid_keycode, normal_text, shifted_text)` overrides over standard US ASCII.
    pub table: &'static [(u32, &'static str, &'static str)],
    /// Optional dead keys: `(hid_keycode, shifted, accent_char)`.
    pub dead_keys: &'static [(u32, bool, char)],
}

/// Passthrough `en-US` source: never intercepts physical keys (`captures_keys() == false`).
pub static SPEC_EN_US: InputSourceInfo = InputSourceInfo {
    id: "en-US",
    language: "en-US",
    name: "U.S.",
    english_name: "English (US)",
    short_label: "EN",
    kind: "passthrough",
    layout: "qwerty",
    description: "Standard US QWERTY hardware & touch layout",
};

/// French AZERTY layout with accented letters (`é è ç à ù`) and circumflex dead key.
pub static SPEC_FR_FR: KeymapSpec = KeymapSpec {
    info: InputSourceInfo {
        id: "fr-FR",
        language: "fr-FR",
        name: "Français",
        english_name: "French — AZERTY",
        short_label: "FR",
        kind: "keymap",
        layout: "azerty",
        description: "Standard French AZERTY with é è ç à ù and ^ dead key",
    },
    table: &[
        (HID::Q, "a", "A"),
        (HID::W, "z", "Z"),
        (HID::A, "q", "Q"),
        (HID::Z, "w", "W"),
        (HID::SEMICOLON, "m", "M"),
        (HID::M, ",", "?"),
        (HID::COMMA, ";", "."),
        (HID::DOT, ":", "/"),
        (HID::SLASH, "!", "§"),
        (HID::K1, "&", "1"),
        (HID::K2, "é", "2"),
        (HID::K3, "\"", "3"),
        (HID::K4, "'", "4"),
        (HID::K5, "(", "5"),
        (HID::K6, "-", "6"),
        (HID::K7, "è", "7"),
        (HID::K8, "_", "8"),
        (HID::K9, "ç", "9"),
        (HID::K0, "à", "0"),
        (HID::MINUS, ")", "°"),
        (HID::EQUAL, "=", "+"),
        (HID::RIGHTBRACE, "$", "£"),
        (HID::APOSTROPHE, "ù", "%"),
        (HID::GRAVE, "²", "~"),
    ],
    dead_keys: &[(HID::LEFTBRACE, false, '^'), (HID::LEFTBRACE, true, '¨')],
};

/// German QWERTZ layout with umlauts (`ä ö ü`) and Eszett (`ß`).
pub static SPEC_DE_DE: KeymapSpec = KeymapSpec {
    info: InputSourceInfo {
        id: "de-DE",
        language: "de-DE",
        name: "Deutsch",
        english_name: "German — QWERTZ",
        short_label: "DE",
        kind: "keymap",
        layout: "qwertz",
        description: "Standard German QWERTZ with ä ö ü ß",
    },
    table: &[
        (HID::Y, "z", "Z"),
        (HID::Z, "y", "Y"),
        (HID::MINUS, "ß", "?"),
        (HID::LEFTBRACE, "ü", "Ü"),
        (HID::RIGHTBRACE, "+", "*"),
        (HID::SEMICOLON, "ö", "Ö"),
        (HID::APOSTROPHE, "ä", "Ä"),
        (HID::SLASH, "-", "_"),
        (HID::COMMA, ",", ";"),
        (HID::DOT, ".", ":"),
        (HID::K2, "2", "\""),
        (HID::K3, "3", "§"),
        (HID::K6, "6", "&"),
        (HID::K7, "7", "/"),
        (HID::K8, "8", "("),
        (HID::K9, "9", ")"),
        (HID::K0, "0", "="),
    ],
    dead_keys: &[(HID::EQUAL, false, '´'), (HID::EQUAL, true, '`')],
};

/// Spanish QWERTY layout with `ñ`, `¡`, `¿`, and acute accent dead key.
pub static SPEC_ES_ES: KeymapSpec = KeymapSpec {
    info: InputSourceInfo {
        id: "es-ES",
        language: "es-ES",
        name: "Español",
        english_name: "Spanish",
        short_label: "ES",
        kind: "keymap",
        layout: "qwerty",
        description: "Standard Spanish layout with ñ ¿ ¡ and acute accents",
    },
    table: &[
        (HID::SEMICOLON, "ñ", "Ñ"),
        (HID::MINUS, "'", "?"),
        (HID::EQUAL, "¡", "¿"),
        (HID::RIGHTBRACE, "+", "*"),
        (HID::SLASH, "-", "_"),
        (HID::COMMA, ",", ";"),
        (HID::DOT, ".", ":"),
    ],
    dead_keys: &[(HID::APOSTROPHE, false, '´'), (HID::LEFTBRACE, false, '`')],
};

/// Russian ЙЦУКЕН (JCUKEN) Cyrillic layout.
pub static SPEC_RU_RU: KeymapSpec = KeymapSpec {
    info: InputSourceInfo {
        id: "ru-RU",
        language: "ru-RU",
        name: "Русский",
        english_name: "Russian — JCUKEN",
        short_label: "RU",
        kind: "keymap",
        layout: "jcuken",
        description: "Standard Russian Cyrillic ЙЦУКЕН keyboard layout",
    },
    table: &[
        (HID::GRAVE, "ё", "Ё"),
        (HID::Q, "й", "Й"),
        (HID::W, "ц", "Ц"),
        (HID::E, "у", "У"),
        (HID::R, "к", "К"),
        (HID::T, "е", "Е"),
        (HID::Y, "н", "Н"),
        (HID::U, "г", "Г"),
        (HID::I, "ш", "Ш"),
        (HID::O, "щ", "Щ"),
        (HID::P, "з", "З"),
        (HID::LEFTBRACE, "х", "Х"),
        (HID::RIGHTBRACE, "ъ", "Ъ"),
        (HID::A, "ф", "Ф"),
        (HID::S, "ы", "Ы"),
        (HID::D, "в", "В"),
        (HID::F, "а", "А"),
        (HID::G, "п", "П"),
        (HID::H, "р", "Р"),
        (HID::J, "о", "О"),
        (HID::K, "л", "Л"),
        (HID::L, "д", "Д"),
        (HID::SEMICOLON, "ж", "Ж"),
        (HID::APOSTROPHE, "э", "Э"),
        (HID::Z, "я", "Я"),
        (HID::X, "ч", "Ч"),
        (HID::C, "с", "С"),
        (HID::V, "м", "М"),
        (HID::B, "и", "И"),
        (HID::N, "т", "Т"),
        (HID::M, "ь", "Ь"),
        (HID::COMMA, "б", "Б"),
        (HID::DOT, "ю", "Ю"),
        (HID::SLASH, ".", ","),
    ],
    dead_keys: &[],
};

/// Passthrough engine for `en-US` (all hardware keys bypass IME capture).
pub struct PassthroughEngine;

impl InputEngine for PassthroughEngine {
    fn info(&self) -> &'static InputSourceInfo {
        &SPEC_EN_US
    }

    fn captures_hardware_keys(&self) -> bool {
        false
    }

    fn process_key(
        &mut self,
        _keycode: u32,
        _modifiers: u32,
        _ascii: u8,
        _full_width_punct: bool,
    ) -> EngineOutcome {
        EngineOutcome::unconsumed()
    }

    fn select_candidate(&mut self, _index: usize) -> EngineOutcome {
        EngineOutcome::consumed_noop()
    }

    fn page_candidates(&mut self, _delta: i32) -> EngineOutcome {
        EngineOutcome::consumed_noop()
    }

    fn commit_raw(&mut self) -> EngineOutcome {
        EngineOutcome::consumed_noop()
    }

    fn reset(&mut self) {}

    fn composition(&self) -> CompositionView {
        CompositionView::default()
    }
}

/// Table-driven keymap engine supporting optional dead-key accents.
pub struct KeymapEngine {
    spec: &'static KeymapSpec,
    pending_dead: Option<char>,
}

impl KeymapEngine {
    pub fn new(spec: &'static KeymapSpec) -> Self {
        Self {
            spec,
            pending_dead: None,
        }
    }

    fn combine_dead(accent: char, base: &str) -> Option<&'static str> {
        let mut chars = base.chars();
        let ch = chars.next()?;
        if chars.next().is_some() {
            return None;
        }
        match (accent, ch) {
            ('^', 'a') => Some("â"),
            ('^', 'e') => Some("ê"),
            ('^', 'i') => Some("î"),
            ('^', 'o') => Some("ô"),
            ('^', 'u') => Some("û"),
            ('^', 'A') => Some("Â"),
            ('^', 'E') => Some("Ê"),
            ('^', 'I') => Some("Î"),
            ('^', 'O') => Some("Ô"),
            ('^', 'U') => Some("Û"),
            ('¨', 'a') => Some("ä"),
            ('¨', 'e') => Some("ë"),
            ('¨', 'i') => Some("ï"),
            ('¨', 'o') => Some("ö"),
            ('¨', 'u') => Some("ü"),
            ('¨', 'y') => Some("ÿ"),
            ('´', 'a') => Some("á"),
            ('´', 'e') => Some("é"),
            ('´', 'i') => Some("í"),
            ('´', 'o') => Some("ó"),
            ('´', 'u') => Some("ú"),
            ('´', 'A') => Some("Á"),
            ('´', 'E') => Some("É"),
            ('´', 'I') => Some("Í"),
            ('´', 'O') => Some("Ó"),
            ('´', 'U') => Some("Ú"),
            ('`', 'a') => Some("à"),
            ('`', 'e') => Some("è"),
            ('`', 'i') => Some("ì"),
            ('`', 'o') => Some("ò"),
            ('`', 'u') => Some("ù"),
            ('`', 'A') => Some("À"),
            ('`', 'E') => Some("È"),
            ('`', 'I') => Some("Ì"),
            ('`', 'O') => Some("Ò"),
            ('`', 'U') => Some("Ù"),
            _ => None,
        }
    }
}

impl InputEngine for KeymapEngine {
    fn info(&self) -> &'static InputSourceInfo {
        &self.spec.info
    }

    fn captures_hardware_keys(&self) -> bool {
        true
    }

    fn process_key(
        &mut self,
        keycode: u32,
        modifiers: u32,
        ascii: u8,
        _full_width_punct: bool,
    ) -> EngineOutcome {
        if (modifiers & (MOD::CTRL | MOD::ALT | MOD::META)) != 0 {
            return EngineOutcome::unconsumed();
        }
        let shifted = (modifiers & MOD::SHIFT) != 0;
        let caps = (modifiers & MOD::CAPS) != 0;

        // Dead key cancellation on Escape or Backspace.
        if let Some(dead) = self.pending_dead {
            if keycode == HID::ESC || keycode == HID::BACKSPACE {
                self.pending_dead = None;
                return EngineOutcome::consumed_preedit_cleared();
            }
            if keycode == HID::SPACE {
                self.pending_dead = None;
                return EngineOutcome::commit(dead.to_string());
            }
        }

        // Check dead-key activation.
        for &(dk_code, dk_shift, accent) in self.spec.dead_keys {
            if dk_code == keycode && dk_shift == shifted {
                if let Some(prev) = self.pending_dead.take() {
                    let mut out = String::new();
                    out.push(prev);
                    out.push(accent);
                    return EngineOutcome::commit(out);
                }
                self.pending_dead = Some(accent);
                return EngineOutcome::consumed_update();
            }
        }

        // Resolve mapped output string.
        let mut mapped: Option<String> = None;
        for &(code, normal, shift_str) in self.spec.table {
            if code == keycode {
                let is_letter = normal.chars().all(|c| c.is_alphabetic());
                let upper = if is_letter { shifted ^ caps } else { shifted };
                mapped = Some((if upper { shift_str } else { normal }).to_string());
                break;
            }
        }
        if mapped.is_none() && (0x20..0x7f).contains(&ascii) && keycode != HID::SPACE {
            mapped = Some((ascii as char).to_string());
        }

        if let Some(text) = mapped {
            if let Some(dead) = self.pending_dead.take() {
                if let Some(combined) = Self::combine_dead(dead, &text) {
                    return EngineOutcome::commit(combined.to_string());
                }
                let mut out = String::new();
                out.push(dead);
                out.push_str(&text);
                return EngineOutcome::commit(out);
            }
            return EngineOutcome::commit(text);
        }

        // Non-mapped control key (Enter, Space, Backspace, arrows, etc.)
        if let Some(dead) = self.pending_dead.take() {
            // Flush dead key before passing through if needed.
            let _ = dead;
        }
        EngineOutcome::unconsumed()
    }

    fn select_candidate(&mut self, _index: usize) -> EngineOutcome {
        EngineOutcome::consumed_noop()
    }

    fn page_candidates(&mut self, _delta: i32) -> EngineOutcome {
        EngineOutcome::consumed_noop()
    }

    fn commit_raw(&mut self) -> EngineOutcome {
        if let Some(dead) = self.pending_dead.take() {
            return EngineOutcome::commit(dead.to_string());
        }
        EngineOutcome::consumed_noop()
    }

    fn reset(&mut self) {
        self.pending_dead = None;
    }

    fn composition(&self) -> CompositionView {
        if let Some(dead) = self.pending_dead {
            let s = dead.to_string();
            let len = s.len();
            CompositionView {
                preedit: s,
                cursor_begin: 0,
                cursor_end: len,
                ..Default::default()
            }
        } else {
            CompositionView::default()
        }
    }
}
