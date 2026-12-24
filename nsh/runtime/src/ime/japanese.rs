//! Japanese Romaji → Hiragana / Katakana / common Kanji IME (`ja-JP-romaji`).

use super::{CandidateItem, CompositionView, EngineOutcome, HID, InputEngine, InputSourceInfo, MOD};

pub static SPEC_JA_ROMAJI: InputSourceInfo = InputSourceInfo {
    id: "ja-JP-romaji",
    language: "ja-JP",
    name: "日本語 (ローマ字)",
    english_name: "Japanese — Romaji",
    short_label: "あ",
    kind: "ime",
    layout: "qwerty",
    description: "Romaji to Hiragana, Katakana, and common Kanji conversion",
};

const ROMAJI_TABLE: &[(&str, &str)] = &[
    // 3-letter yoon & special sequences
    ("kya", "きゃ"), ("kyu", "きゅ"), ("kyo", "きょ"),
    ("sha", "しゃ"), ("shu", "しゅ"), ("sho", "しょ"), ("shi", "し"),
    ("sya", "しゃ"), ("syu", "しゅ"), ("syo", "しょ"),
    ("cha", "ちゃ"), ("chu", "ちゅ"), ("cho", "ちょ"), ("chi", "ち"),
    ("tya", "ちゃ"), ("tyu", "ちゅ"), ("tyo", "ちょ"),
    ("tsu", "つ"),
    ("nya", "にゃ"), ("nyu", "にゅ"), ("nyo", "にょ"),
    ("hya", "ひゃ"), ("hyu", "ひゅ"), ("hyo", "ひょ"),
    ("mya", "みゃ"), ("myu", "みゅ"), ("myo", "みょ"),
    ("rya", "りゃ"), ("ryu", "りゅ"), ("ryo", "りょ"),
    ("gya", "ぎゃ"), ("gyu", "ぎゅ"), ("gyo", "ぎょ"),
    ("zya", "じゃ"), ("zyu", "じゅ"), ("zyo", "じょ"),
    ("jya", "じゃ"), ("jyu", "じゅ"), ("jyo", "じょ"),
    ("bya", "びゃ"), ("byu", "びゅ"), ("byo", "びょ"),
    ("pya", "ぴゃ"), ("pyu", "ぴゅ"), ("pyo", "ぴょ"),
    // 2-letter
    ("ka", "か"), ("ki", "き"), ("ku", "く"), ("ke", "け"), ("ko", "こ"),
    ("sa", "さ"), ("si", "し"), ("su", "す"), ("se", "せ"), ("so", "そ"),
    ("ta", "た"), ("ti", "ち"), ("tu", "つ"), ("te", "て"), ("to", "と"),
    ("na", "な"), ("ni", "に"), ("nu", "ぬ"), ("ne", "ね"), ("no", "の"),
    ("ha", "は"), ("hi", "ひ"), ("hu", "ふ"), ("fu", "ふ"), ("he", "へ"), ("ho", "ほ"),
    ("ma", "ま"), ("mi", "み"), ("mu", "む"), ("me", "め"), ("mo", "も"),
    ("ya", "や"), ("yu", "ゆ"), ("yo", "よ"),
    ("ra", "ら"), ("ri", "り"), ("ru", "る"), ("re", "れ"), ("ro", "ろ"),
    ("wa", "わ"), ("wo", "を"), ("nn", "ん"), ("n'", "ん"),
    ("ga", "が"), ("gi", "ぎ"), ("gu", "ぐ"), ("ge", "げ"), ("go", "ご"),
    ("za", "ざ"), ("zi", "じ"), ("ji", "じ"), ("zu", "ず"), ("ze", "ぜ"), ("zo", "ぞ"),
    ("ja", "じゃ"), ("ju", "じゅ"), ("jo", "じょ"),
    ("da", "だ"), ("di", "ぢ"), ("du", "づ"), ("de", "で"), ("do", "ど"),
    ("ba", "ば"), ("bi", "び"), ("bu", "ぶ"), ("be", "べ"), ("bo", "ぼ"),
    ("pa", "ぱ"), ("pi", "ぴ"), ("pu", "ぷ"), ("pe", "ぺ"), ("po", "ぽ"),
    ("fa", "ふぁ"), ("fi", "ふぃ"), ("fe", "ふぇ"), ("fo", "ふぉ"),
    // 1-letter vowels & long dash
    ("a", "あ"), ("i", "い"), ("u", "う"), ("e", "え"), ("o", "お"), ("-", "ー"),
];

const KANJI_DICT: &[(&str, &[&str])] = &[
    ("にほん", &["日本", "二本"]),
    ("にほんご", &["日本語"]),
    ("とうきょう", &["東京"]),
    ("おおさか", &["大阪"]),
    ("きょうと", &["京都"]),
    ("わたし", &["私", "渡し"]),
    ("あなた", &["貴方", "あなた"]),
    ("こんにちは", &["こんにちは", "今日は"]),
    ("こんばんは", &["こんばんは", "今晩は"]),
    ("おはよう", &["おはよう", "お早う"]),
    ("ありがとう", &["ありがとう", "有難う"]),
    ("すみません", &["すみません"]),
    ("せかい", &["世界"]),
    ("げんご", &["言語"]),
    ("にゅうりょく", &["入力"]),
    ("へんかん", &["変換"]),
    ("せってい", &["設定"]),
    ("がめん", &["画面"]),
    ("じかん", &["時間"]),
    ("きょう", &["今日", "京"]),
    ("あした", &["明日"]),
    ("きのう", &["昨日"]),
    ("てんき", &["天気"]),
    ("おんがく", &["音楽"]),
    ("でんわ", &["電話"]),
    ("しごと", &["仕事"]),
    ("べんきょう", &["勉強"]),
    ("もんだい", &["問題"]),
    ("かいぎ", &["会議"]),
    ("けんさく", &["検索"]),
    ("ほぞん", &["保存"]),
    ("さくせい", &["作成"]),
    ("しゅうりょう", &["終了"]),
    ("かいし", &["開始"]),
    ("ひと", &["人"]),
    ("みず", &["水"]),
    ("やま", &["山"]),
    ("かわ", &["川"]),
    ("そら", &["空"]),
    ("はな", &["花"]),
    ("いぬ", &["犬"]),
    ("ねこ", &["猫"]),
];

fn hiragana_to_katakana(s: &str) -> String {
    s.chars()
        .map(|c| {
            let u = c as u32;
            if (0x3041..=0x3096).contains(&u) {
                char::from_u32(u + 0x60).unwrap_or(c)
            } else {
                c
            }
        })
        .collect()
}

fn is_romaji_prefix(s: &str) -> bool {
    ROMAJI_TABLE.iter().any(|(k, _)| k.starts_with(s))
}

const PAGE_SIZE: usize = 7;

#[derive(Default)]
pub struct JapaneseEngine {
    kana: String,
    romaji: String,
    candidates: Vec<String>,
    selected: usize,
    page: usize,
}

impl JapaneseEngine {
    pub fn new() -> Self {
        Self::default()
    }

    fn flush_pending_romaji(&mut self) {
        if self.romaji == "n" {
            self.kana.push('ん');
            self.romaji.clear();
        }
    }

    fn rebuild_candidates(&mut self) {
        self.candidates.clear();
        self.selected = 0;
        self.page = 0;
        let mut hira = self.kana.clone();
        if self.romaji == "n" {
            hira.push('ん');
        } else {
            hira.push_str(&self.romaji);
        }
        if hira.is_empty() {
            return;
        }
        for &(reading, kanjis) in KANJI_DICT {
            if reading == hira {
                for &k in kanjis {
                    if !self.candidates.iter().any(|c| c == k) {
                        self.candidates.push(k.to_string());
                    }
                }
            }
        }
        if !self.candidates.iter().any(|c| c == &hira) {
            self.candidates.push(hira.clone());
        }
        let kata = hiragana_to_katakana(&hira);
        if kata != hira && !self.candidates.iter().any(|c| c == &kata) {
            self.candidates.push(kata);
        }
    }

    fn feed_romaji_char(&mut self, ch: char) {
        // Double consonant sokuon (e.g. "tt" -> "っt", excluding "nn").
        if self.romaji.len() == 1 {
            let prev = self.romaji.chars().next().unwrap();
            if prev == ch && ch != 'n' && !"aeiou-".contains(ch) {
                self.kana.push('っ');
                self.rebuild_candidates();
                return;
            }
            // Standalone 'n' followed by non-vowel / non-y / non-n becomes 'ん'.
            if prev == 'n' && !"aeiouyn'".contains(ch) {
                self.kana.push('ん');
                self.romaji.clear();
            }
        }
        self.romaji.push(ch);
        if let Some(&(_, out)) = ROMAJI_TABLE.iter().find(|&&(k, _)| k == self.romaji) {
            self.kana.push_str(out);
            self.romaji.clear();
        } else if !is_romaji_prefix(&self.romaji) {
            // Try matching the tail as a fresh syllable.
            let tail = self.romaji.pop().unwrap();
            self.kana.push_str(&self.romaji);
            self.romaji.clear();
            self.romaji.push(tail);
            if let Some(&(_, out)) = ROMAJI_TABLE.iter().find(|&&(k, _)| k == self.romaji) {
                self.kana.push_str(out);
                self.romaji.clear();
            }
        }
        self.rebuild_candidates();
    }

    fn is_composing(&self) -> bool {
        !self.kana.is_empty() || !self.romaji.is_empty()
    }
}

impl InputEngine for JapaneseEngine {
    fn info(&self) -> &'static InputSourceInfo {
        &SPEC_JA_ROMAJI
    }

    fn captures_hardware_keys(&self) -> bool {
        true
    }

    fn process_key(
        &mut self,
        keycode: u32,
        modifiers: u32,
        ascii: u8,
        full_width_punct: bool,
    ) -> EngineOutcome {
        if (modifiers & (MOD::CTRL | MOD::ALT | MOD::META)) != 0 {
            return EngineOutcome::unconsumed();
        }

        if ascii.is_ascii_lowercase() || (ascii == b'-' && self.is_composing()) {
            self.feed_romaji_char(ascii as char);
            return EngineOutcome::consumed_update();
        }

        if !self.is_composing() {
            if full_width_punct {
                let mapped = match ascii {
                    b',' => Some("、"),
                    b'.' => Some("。"),
                    b'[' => Some("「"),
                    b']' => Some("」"),
                    _ => None,
                };
                if let Some(p) = mapped {
                    return EngineOutcome::commit(p.to_string());
                }
            }
            return EngineOutcome::unconsumed();
        }

        match keycode {
            HID::BACKSPACE => {
                if !self.romaji.is_empty() {
                    self.romaji.pop();
                } else {
                    self.kana.pop();
                }
                self.rebuild_candidates();
                EngineOutcome::consumed_update()
            }
            HID::ESC => {
                self.reset();
                EngineOutcome::consumed_preedit_cleared()
            }
            HID::SPACE => {
                if self.candidates.len() > 1 {
                    self.selected = (self.selected + 1) % self.candidates.len();
                    self.page = self.selected / PAGE_SIZE;
                    EngineOutcome::consumed_update()
                } else {
                    self.select_candidate(0)
                }
            }
            HID::ENTER => {
                let idx = self.selected.min(self.candidates.len().saturating_sub(1));
                self.select_candidate(idx)
            }
            HID::LEFT | HID::UP => {
                if self.selected > 0 {
                    self.selected -= 1;
                    self.page = self.selected / PAGE_SIZE;
                }
                EngineOutcome::consumed_update()
            }
            HID::RIGHT | HID::DOWN => {
                if self.selected + 1 < self.candidates.len() {
                    self.selected += 1;
                    self.page = self.selected / PAGE_SIZE;
                }
                EngineOutcome::consumed_update()
            }
            _ => {
                if (b'1'..=b'9').contains(&ascii) {
                    let slot = (ascii - b'1') as usize;
                    let idx = self.page * PAGE_SIZE + slot;
                    if idx < self.candidates.len() {
                        return self.select_candidate(idx);
                    }
                }
                self.flush_pending_romaji();
                let mut out = self
                    .candidates
                    .get(self.selected)
                    .cloned()
                    .unwrap_or_else(|| format!("{}{}", self.kana, self.romaji));
                self.reset();
                if (0x20..0x7f).contains(&ascii) {
                    out.push(ascii as char);
                }
                EngineOutcome::commit(out)
            }
        }
    }

    fn select_candidate(&mut self, index: usize) -> EngineOutcome {
        let global = if index < self.candidates.len() {
            index
        } else {
            return EngineOutcome::consumed_noop();
        };
        let text = self.candidates[global].clone();
        self.reset();
        EngineOutcome::commit(text)
    }

    fn page_candidates(&mut self, delta: i32) -> EngineOutcome {
        let total_pages = self.candidates.len().div_ceil(PAGE_SIZE).max(1);
        if delta < 0 && self.page > 0 {
            self.page -= 1;
            self.selected = self.page * PAGE_SIZE;
        } else if delta > 0 && self.page + 1 < total_pages {
            self.page += 1;
            self.selected = self.page * PAGE_SIZE;
        }
        EngineOutcome::consumed_update()
    }

    fn commit_raw(&mut self) -> EngineOutcome {
        let out = format!("{}{}", self.kana, self.romaji);
        self.reset();
        if out.is_empty() {
            EngineOutcome::consumed_noop()
        } else {
            EngineOutcome::commit(out)
        }
    }

    fn reset(&mut self) {
        self.kana.clear();
        self.romaji.clear();
        self.candidates.clear();
        self.selected = 0;
        self.page = 0;
    }

    fn composition(&self) -> CompositionView {
        if !self.is_composing() {
            return CompositionView::default();
        }
        let preedit = self
            .candidates
            .get(self.selected)
            .cloned()
            .unwrap_or_else(|| format!("{}{}", self.kana, self.romaji));
        let start = self.page * PAGE_SIZE;
        let end = (start + PAGE_SIZE).min(self.candidates.len());
        let candidates = self.candidates[start..end]
            .iter()
            .enumerate()
            .map(|(i, t)| CandidateItem {
                index: start + i,
                label: (i + 1).to_string(),
                text: t.clone(),
                hint: String::new(),
            })
            .collect();
        let len = preedit.len();
        CompositionView {
            preedit,
            cursor_begin: 0,
            cursor_end: len,
            candidates,
            selected_in_page: self.selected.saturating_sub(start),
            page: self.page,
            has_prev: self.page > 0,
            has_next: end < self.candidates.len(),
        }
    }
}
