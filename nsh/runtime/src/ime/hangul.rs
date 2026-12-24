//! Standard Korean 2-Bulsik (`ko-KR-2bulsik`, KS X 5002) Hangul IME engine.
//!
//! Pure finite-state Unicode Hangul syllable composer (`U+AC00..U+D7A3`):
//! - Zero dictionary required (composes all 11,172 modern Hangul syllables).
//! - Handles compound Jungseong (vowels like `ㅘ ㅙ ㅚ ㅝ ㅞ ㅟ ㅢ`) and
//!   compound Jongseong (final consonants like `ㄳ ㄵ ㄶ ㄺ ㄻ ㄼ ㄽ ㄾ ㄿ ㅀ ㅄ`).
//! - Performs standard syllable splitting when a vowel follows a final consonant
//!   (e.g. `한` + `ㅏ` -> commits `하`, preedits `나`) and step-by-step Backspace
//!   decomposition.

use super::{CompositionView, EngineOutcome, HID, InputEngine, InputSourceInfo, MOD};

pub static SPEC_KO_2BULSIK: InputSourceInfo = InputSourceInfo {
    id: "ko-KR-2bulsik",
    language: "ko-KR",
    name: "한국어 (두벌식)",
    english_name: "Korean — 2-Bulsik",
    short_label: "한",
    kind: "ime",
    layout: "2bulsik",
    description: "Standard KS X 5002 2-Bulsik Hangul syllable composer",
};

// Compatibility Jamo for standalone display before a vowel is typed.
const CHOSEONG_COMPAT: [char; 19] = [
    'ㄱ', 'ㄲ', 'ㄴ', 'ㄷ', 'ㄸ', 'ㄹ', 'ㅁ', 'ㅂ', 'ㅃ', 'ㅅ', 'ㅆ', 'ㅇ', 'ㅈ', 'ㅉ', 'ㅊ',
    'ㅋ', 'ㅌ', 'ㅍ', 'ㅎ',
];

const JUNGSEONG_COMPAT: [char; 21] = [
    'ㅏ', 'ㅐ', 'ㅑ', 'ㅒ', 'ㅓ', 'ㅔ', 'ㅕ', 'ㅖ', 'ㅗ', 'ㅘ', 'ㅙ', 'ㅚ', 'ㅛ', 'ㅜ', 'ㅝ',
    'ㅞ', 'ㅟ', 'ㅠ', 'ㅡ', 'ㅢ', 'ㅣ',
];

#[derive(Clone, Copy)]
enum Jamo {
    Consonant(u8), // choseong index 0..18
    Vowel(u8),     // jungseong index 0..20
}

fn hid_to_jamo(keycode: u32, shifted: bool) -> Option<Jamo> {
    use Jamo::{Consonant as C, Vowel as V};
    match (keycode, shifted) {
        (HID::Q, false) => Some(C(7)),  // ㅂ
        (HID::Q, true) => Some(C(8)),   // ㅃ
        (HID::W, false) => Some(C(12)), // ㅈ
        (HID::W, true) => Some(C(13)),  // ㅉ
        (HID::E, false) => Some(C(3)),  // ㄷ
        (HID::E, true) => Some(C(4)),   // ㄸ
        (HID::R, false) => Some(C(0)),  // ㄱ
        (HID::R, true) => Some(C(1)),   // ㄲ
        (HID::T, false) => Some(C(9)),  // ㅅ
        (HID::T, true) => Some(C(10)),  // ㅆ
        (HID::Y, _) => Some(V(12)),     // ㅛ
        (HID::U, _) => Some(V(6)),      // ㅕ
        (HID::I, _) => Some(V(2)),      // ㅑ
        (HID::O, false) => Some(V(1)),  // ㅐ
        (HID::O, true) => Some(V(3)),   // ㅒ
        (HID::P, false) => Some(V(5)),  // ㅔ
        (HID::P, true) => Some(V(7)),   // ㅖ
        (HID::A, _) => Some(C(6)),      // ㅁ
        (HID::S, _) => Some(C(2)),      // ㄴ
        (HID::D, _) => Some(C(11)),     // ㅇ
        (HID::F, _) => Some(C(5)),      // ㄹ
        (HID::G, _) => Some(C(18)),     // ㅎ
        (HID::H, _) => Some(V(8)),      // ㅗ
        (HID::J, _) => Some(V(4)),      // ㅓ
        (HID::K, _) => Some(V(0)),      // ㅏ
        (HID::L, _) => Some(V(20)),     // ㅣ
        (HID::Z, _) => Some(C(15)),     // ㅋ
        (HID::X, _) => Some(C(16)),     // ㅌ
        (HID::C, _) => Some(C(14)),     // ㅊ
        (HID::V, _) => Some(C(17)),     // ㅍ
        (HID::B, _) => Some(V(17)),     // ㅠ
        (HID::N, _) => Some(V(13)),     // ㅜ
        (HID::M, _) => Some(V(18)),     // ㅡ
        _ => None,
    }
}

/// Maps Choseong index (0..18) to Jongseong index (1..27); `None` for ㄸ/ㅃ/ㅉ.
fn cho_to_jong(cho: u8) -> Option<u8> {
    match cho {
        0 => Some(1),   // ㄱ
        1 => Some(2),   // ㄲ
        2 => Some(4),   // ㄴ
        3 => Some(7),   // ㄷ
        5 => Some(8),   // ㄹ
        6 => Some(16),  // ㅁ
        7 => Some(17),  // ㅂ
        9 => Some(19),  // ㅅ
        10 => Some(20), // ㅆ
        11 => Some(21), // ㅇ
        12 => Some(22), // ㅈ
        14 => Some(23), // ㅊ
        15 => Some(24), // ㅋ
        16 => Some(25), // ㅌ
        17 => Some(26), // ㅍ
        18 => Some(27), // ㅎ
        _ => None,
    }
}

/// Maps single Jongseong index (1..27) back to Choseong index (0..18).
fn jong_to_cho(jong: u8) -> Option<u8> {
    match jong {
        1 => Some(0),
        2 => Some(1),
        4 => Some(2),
        7 => Some(3),
        8 => Some(5),
        16 => Some(6),
        17 => Some(7),
        19 => Some(9),
        20 => Some(10),
        21 => Some(11),
        22 => Some(12),
        23 => Some(14),
        24 => Some(15),
        25 => Some(16),
        26 => Some(17),
        27 => Some(18),
        _ => None,
    }
}

fn combine_vowel(v1: u8, v2: u8) -> Option<u8> {
    match (v1, v2) {
        (8, 0) => Some(9),   // ㅗ + ㅏ = ㅘ
        (8, 1) => Some(10),  // ㅗ + ㅐ = ㅙ
        (8, 20) => Some(11), // ㅗ + ㅣ = ㅚ
        (13, 4) => Some(14), // ㅜ + ㅓ = ㅝ
        (13, 5) => Some(15), // ㅜ + ㅔ = ㅞ
        (13, 20) => Some(16),// ㅜ + ㅣ = ㅟ
        (18, 20) => Some(19),// ㅡ + ㅣ = ㅢ
        _ => None,
    }
}

fn split_vowel(v: u8) -> Option<(u8, u8)> {
    match v {
        9 => Some((8, 0)),
        10 => Some((8, 1)),
        11 => Some((8, 20)),
        14 => Some((13, 4)),
        15 => Some((13, 5)),
        16 => Some((13, 20)),
        19 => Some((18, 20)),
        _ => None,
    }
}

fn combine_jong(j1: u8, cho2: u8) -> Option<u8> {
    match (j1, cho2) {
        (1, 9) => Some(3),   // ㄱ + ㅅ = ㄳ
        (4, 12) => Some(5),  // ㄴ + ㅈ = ㄵ
        (4, 18) => Some(6),  // ㄴ + ㅎ = ㄶ
        (8, 0) => Some(9),   // ㄹ + ㄱ = ㄺ
        (8, 6) => Some(10),  // ㄹ + ㅁ = ㄻ
        (8, 7) => Some(11),  // ㄹ + ㅂ = ㄼ
        (8, 9) => Some(12),  // ㄹ + ㅅ = ㄽ
        (8, 16) => Some(13), // ㄹ + ㅌ = ㄾ
        (8, 17) => Some(14), // ㄹ + ㅍ = ㄿ
        (8, 18) => Some(15), // ㄹ + ㅎ = ㅀ
        (17, 9) => Some(18), // ㅂ + ㅅ = ㅄ
        _ => None,
    }
}

/// Splits compound Jongseong into `(remaining_jong, detached_choseong)`.
fn split_jong(j: u8) -> Option<(u8, u8)> {
    match j {
        3 => Some((1, 9)),
        5 => Some((4, 12)),
        6 => Some((4, 18)),
        9 => Some((8, 0)),
        10 => Some((8, 6)),
        11 => Some((8, 7)),
        12 => Some((8, 9)),
        13 => Some((8, 16)),
        14 => Some((8, 17)),
        15 => Some((8, 18)),
        18 => Some((17, 9)),
        _ => None,
    }
}

#[derive(Default)]
pub struct HangulEngine {
    cho: Option<u8>,
    jung: Option<u8>,
    jong: u8,
}

impl HangulEngine {
    pub fn new() -> Self {
        Self::default()
    }

    fn current_char(&self) -> Option<char> {
        match (self.cho, self.jung) {
            (Some(c), Some(v)) => {
                let code = 0xAC00u32 + (c as u32) * 588 + (v as u32) * 28 + (self.jong as u32);
                char::from_u32(code)
            }
            (Some(c), None) => CHOSEONG_COMPAT.get(c as usize).copied(),
            (None, Some(v)) => JUNGSEONG_COMPAT.get(v as usize).copied(),
            (None, None) => None,
        }
    }

    fn take_flush(&mut self) -> Option<String> {
        let ch = self.current_char();
        self.cho = None;
        self.jung = None;
        self.jong = 0;
        ch.map(|c| c.to_string())
    }
}

impl InputEngine for HangulEngine {
    fn info(&self) -> &'static InputSourceInfo {
        &SPEC_KO_2BULSIK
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

        if let Some(jamo) = hid_to_jamo(keycode, shifted) {
            let mut committed = String::new();
            match jamo {
                Jamo::Consonant(c) => match (self.cho, self.jung, self.jong) {
                    (None, None, _) => {
                        self.cho = Some(c);
                    }
                    (None, Some(_), _) => {
                        if let Some(s) = self.take_flush() {
                            committed.push_str(&s);
                        }
                        self.cho = Some(c);
                    }
                    (Some(_), None, _) => {
                        if let Some(s) = self.take_flush() {
                            committed.push_str(&s);
                        }
                        self.cho = Some(c);
                    }
                    (Some(_), Some(_), 0) => {
                        if let Some(j) = cho_to_jong(c) {
                            self.jong = j;
                        } else {
                            if let Some(s) = self.take_flush() {
                                committed.push_str(&s);
                            }
                            self.cho = Some(c);
                        }
                    }
                    (Some(_), Some(_), j) => {
                        if let Some(comp) = combine_jong(j, c) {
                            self.jong = comp;
                        } else {
                            if let Some(s) = self.take_flush() {
                                committed.push_str(&s);
                            }
                            self.cho = Some(c);
                        }
                    }
                },
                Jamo::Vowel(v) => match (self.cho, self.jung, self.jong) {
                    (None, None, _) => {
                        self.jung = Some(v);
                    }
                    (None, Some(v1), _) => {
                        if let Some(cv) = combine_vowel(v1, v) {
                            self.jung = Some(cv);
                        } else {
                            if let Some(s) = self.take_flush() {
                                committed.push_str(&s);
                            }
                            self.jung = Some(v);
                        }
                    }
                    (Some(_), None, _) => {
                        self.jung = Some(v);
                    }
                    (Some(_), Some(v1), 0) => {
                        if let Some(cv) = combine_vowel(v1, v) {
                            self.jung = Some(cv);
                        } else {
                            if let Some(s) = self.take_flush() {
                                committed.push_str(&s);
                            }
                            self.jung = Some(v);
                        }
                    }
                    (Some(_), Some(_), j) => {
                        if let Some((rem_j, next_cho)) = split_jong(j) {
                            self.jong = rem_j;
                            if let Some(s) = self.take_flush() {
                                committed.push_str(&s);
                            }
                            self.cho = Some(next_cho);
                            self.jung = Some(v);
                        } else if let Some(next_cho) = jong_to_cho(j) {
                            self.jong = 0;
                            if let Some(s) = self.take_flush() {
                                committed.push_str(&s);
                            }
                            self.cho = Some(next_cho);
                            self.jung = Some(v);
                        } else {
                            if let Some(s) = self.take_flush() {
                                committed.push_str(&s);
                            }
                            self.jung = Some(v);
                        }
                    }
                },
            }
            return EngineOutcome {
                consumed: true,
                commit: if committed.is_empty() {
                    None
                } else {
                    Some(committed)
                },
                state_changed: true,
            };
        }

        // Backspace decomposes the active Hangul syllable step-by-step.
        if keycode == HID::BACKSPACE && self.current_char().is_some() {
            if self.jong != 0 {
                if let Some((rem_j, _)) = split_jong(self.jong) {
                    self.jong = rem_j;
                } else {
                    self.jong = 0;
                }
            } else if let Some(v) = self.jung {
                if let Some((v1, _)) = split_vowel(v) {
                    self.jung = Some(v1);
                } else {
                    self.jung = None;
                }
            } else {
                self.cho = None;
            }
            return EngineOutcome::consumed_update();
        }

        if keycode == HID::ESC && self.current_char().is_some() {
            self.reset();
            return EngineOutcome::consumed_preedit_cleared();
        }

        // Flush composing Hangul syllable before passing Space / Enter / punctuation.
        if let Some(flushed) = self.take_flush() {
            if keycode == HID::SPACE {
                let mut out = flushed;
                out.push(' ');
                return EngineOutcome::commit(out);
            }
            if (0x21..0x7f).contains(&ascii) {
                let mut out = flushed;
                out.push(ascii as char);
                return EngineOutcome::commit(out);
            }
            // For Enter / arrows / etc., commit the syllable first.
            return EngineOutcome::commit(flushed);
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
        if let Some(flushed) = self.take_flush() {
            return EngineOutcome::commit(flushed);
        }
        EngineOutcome::consumed_noop()
    }

    fn reset(&mut self) {
        self.cho = None;
        self.jung = None;
        self.jong = 0;
    }

    fn composition(&self) -> CompositionView {
        if let Some(ch) = self.current_char() {
            let s = ch.to_string();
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
