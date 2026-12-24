//! High-performance Simplified Chinese Pinyin IME (`zh-CN-pinyin`).
//!
//! Features:
//! - O(log N) binary-search dictionary lookup over static `.rodata` tables
//! - Multi-syllable segmentation (`nihao` -> `ni'hao`, `shurufa` -> `shu'ru'fa`)
//! - Initial-consonant abbreviation matching (`nh` -> `你好`, `srf` -> `输入法`)
//! - Dynamic MRU frequency boosting for recently picked words
//! - Full-width Chinese punctuation with alternating paired quotes (`“ ”`, `‘ ’`)

use std::collections::HashMap;

use super::pinyin_dict::{ABBREVS, PHRASES, SYLLABLES};
use super::{CandidateItem, CompositionView, EngineOutcome, HID, InputEngine, InputSourceInfo, MOD};

pub static SPEC_ZH_PINYIN: InputSourceInfo = InputSourceInfo {
    id: "zh-CN-pinyin",
    language: "zh-Hans",
    name: "简体拼音",
    english_name: "Chinese, Simplified — Pinyin",
    short_label: "拼",
    kind: "ime",
    layout: "qwerty",
    description: "Simplified Chinese Pinyin with phrase segmentation & Chinese punctuation",
};

const PAGE_SIZE: usize = 7;

#[derive(Clone)]
struct PinyinCandidate {
    text: String,
    /// Number of raw pinyin bytes consumed when this candidate is chosen.
    consumed_len: usize,
    score: i32,
}

fn lookup_exact<'a>(table: &'static [(&'static str, &'static str)], key: &str) -> Option<&'a str> {
    table
        .binary_search_by_key(&key, |&(k, _)| k)
        .ok()
        .map(|i| table[i].1)
}

fn lookup_prefix(
    table: &'static [(&'static str, &'static str)],
    prefix: &str,
    limit: usize,
) -> Vec<(&'static str, &'static str)> {
    let idx = table.partition_point(|&(k, _)| k < prefix);
    let mut out = Vec::new();
    for &(k, v) in &table[idx..] {
        if !k.starts_with(prefix) {
            break;
        }
        out.push((k, v));
        if out.len() >= limit {
            break;
        }
    }
    out
}

fn is_valid_syllable(s: &str) -> bool {
    lookup_exact(SYLLABLES, s).is_some()
}

fn is_valid_syllable_prefix(s: &str) -> bool {
    !s.is_empty() && !lookup_prefix(SYLLABLES, s, 1).is_empty()
}

fn starts_with_valid_syllable(rest: &str) -> bool {
    if rest.is_empty() || rest.starts_with('\'') {
        return true;
    }
    let max_len = rest.len().min(6);
    for len in (1..=max_len).rev() {
        if is_valid_syllable(&rest[..len]) {
            return true;
        }
    }
    // Allow trailing incomplete syllable prefix at end of buffer (e.g. "zh", "sh", "ti").
    rest.len() <= 5 && is_valid_syllable_prefix(rest)
}

/// Segments raw ASCII pinyin into valid syllables using longest-match with
/// lookahead backtracking so `fangan` -> `fang'an`, `banian` -> `ba'nian`,
/// `jintiantianqi` -> `jin'tian'tian'qi`, and `nihaoshijie` -> `ni'hao'shi'jie`.
pub fn segment_pinyin(raw: &str) -> Vec<&str> {
    let bytes = raw.as_bytes();
    let n = bytes.len();
    let mut out = Vec::new();
    let mut i = 0;
    while i < n {
        if bytes[i] == b'\'' {
            i += 1;
            continue;
        }
        let max_len = (n - i).min(6);
        let mut chosen = 0;
        let mut fallback = 0;
        for len in (1..=max_len).rev() {
            let cand = &raw[i..i + len];
            if is_valid_syllable(cand) {
                if fallback == 0 {
                    fallback = len;
                }
                let rest = &raw[i + len..];
                if starts_with_valid_syllable(rest) {
                    chosen = len;
                    break;
                }
            }
        }
        if chosen == 0 {
            chosen = fallback;
        }
        if chosen > 0 {
            out.push(&raw[i..i + chosen]);
            i += chosen;
        } else {
            // Incomplete trailing prefix (e.g. "zh", "ch", "sh", "t", "ti")
            let mut end = i + 1;
            while end < n && bytes[end] != b'\'' && end - i < 5 {
                let slice = &raw[i..=end];
                if is_valid_syllable_prefix(slice) {
                    end += 1;
                } else {
                    break;
                }
            }
            out.push(&raw[i..end]);
            i = end;
        }
    }
    out
}

pub struct PinyinEngine {
    raw: String,
    candidates: Vec<PinyinCandidate>,
    selected: usize,
    page: usize,
    /// Dynamic user MRU frequency boost (`word -> pick_count`).
    user_freq: HashMap<String, u32>,
    open_dquote: bool,
    open_squote: bool,
}

impl PinyinEngine {
    pub fn new() -> Self {
        Self {
            raw: String::new(),
            candidates: Vec::new(),
            selected: 0,
            page: 0,
            user_freq: HashMap::new(),
            open_dquote: false,
            open_squote: false,
        }
    }

    fn clean_raw(&self) -> String {
        self.raw.chars().filter(|&c| c != '\'').collect()
    }

    fn push_unique(&mut self, text: &str, consumed_len: usize, base_score: i32) {
        if text.is_empty() {
            return;
        }
        let boost = self.user_freq.get(text).copied().unwrap_or(0) as i32 * 50;
        let score = base_score + boost;
        if let Some(existing) = self.candidates.iter_mut().find(|c| c.text == text) {
            if score > existing.score {
                existing.score = score;
                existing.consumed_len = consumed_len;
            }
            return;
        }
        self.candidates.push(PinyinCandidate {
            text: text.to_string(),
            consumed_len,
            score,
        });
    }

    /// Dynamic-programming (Viterbi) whole-sentence composer over segmented syllables.
    /// Finds the highest-scoring partition into dictionary phrases (`PHRASES`),
    /// single-syllable Hanzi (`SYLLABLES`), and trailing incomplete syllable prefixes
    /// so continuous Pinyin (`nihaoshijie`, `jintiantianqihenhao`, `woshiyigehaoren`,
    /// or even mid-typing `nihaoshij`) ALWAYS surfaces a fluent full-sentence candidate!
    fn compose_sentence_dp(&self, segs: &[String]) -> Option<(String, i32)> {
        let m = segs.len();
        if m < 2 {
            return None;
        }
        // dp[i] = best (score, text) covering segs[0..i]
        let mut dp: Vec<Option<(i32, String)>> = vec![None; m + 1];
        dp[0] = Some((0, String::new()));

        for i in 0..m {
            let Some((base_score, base_text)) = dp[i].clone() else {
                continue;
            };
            let max_span = (m - i).min(6);
            let mut joined = String::new();
            for span in 1..=max_span {
                let j = i + span;
                joined.push_str(&segs[j - 1]);

                let edge: Option<(&str, i32)> = if span >= 2 {
                    if let Some(words) = lookup_exact(PHRASES, &joined) {
                        let first = words.split_whitespace().next()?;
                        let freq_boost = self.user_freq.get(first).copied().unwrap_or(0) as i32 * 40;
                        // Strongly prefer longer multi-syllable dictionary words over char-by-char.
                        Some((first, (span as i32) * 320 + freq_boost))
                    } else if j == m && joined.len() >= 3 {
                        // Trailing partial phrase prediction (e.g. `nihaoshij` -> `你好世界`).
                        lookup_prefix(PHRASES, &joined, 1)
                            .into_iter()
                            .next()
                            .and_then(|(_, words)| words.split_whitespace().next())
                            .map(|w| (w, (span as i32) * 210))
                    } else {
                        None
                    }
                } else {
                    let seg = &segs[i];
                    if let Some(chars) = lookup_exact(SYLLABLES, seg) {
                        // Pick the highest-priority char (respecting MRU user frequency).
                        let mut best_slice = &chars[..chars.chars().next()?.len_utf8()];
                        let mut best_boost = self.user_freq.get(best_slice).copied().unwrap_or(0);
                        let mut offset = 0usize;
                        for ch in chars.chars().take(6) {
                            let len = ch.len_utf8();
                            let s = &chars[offset..offset + len];
                            offset += len;
                            let f = self.user_freq.get(s).copied().unwrap_or(0);
                            if f > best_boost {
                                best_boost = f;
                                best_slice = s;
                            }
                        }
                        Some((best_slice, 110 + (best_boost as i32) * 25))
                    } else if j == m && is_valid_syllable_prefix(seg) {
                        // Trailing incomplete syllable (e.g. "nihaoz" -> "你好在").
                        lookup_prefix(SYLLABLES, seg, 1)
                            .into_iter()
                            .next()
                            .and_then(|(_, chars)| {
                                chars.chars().next().map(|c| &chars[..c.len_utf8()])
                            })
                            .map(|s| (s, 45))
                    } else {
                        None
                    }
                };

                if let Some((piece, edge_score)) = edge {
                    let cand_score = base_score + edge_score;
                    let replace = match &dp[j] {
                        None => true,
                        Some((prev_score, _)) => cand_score > *prev_score,
                    };
                    if replace {
                        let mut next_text = String::with_capacity(base_text.len() + piece.len());
                        next_text.push_str(&base_text);
                        next_text.push_str(piece);
                        dp[j] = Some((cand_score, next_text));
                    }
                }
            }
        }

        dp[m].clone().map(|(s, t)| (t, s))
    }

    fn rebuild(&mut self) {
        self.candidates.clear();
        self.selected = 0;
        self.page = 0;
        let clean = self.clean_raw();
        if clean.is_empty() {
            return;
        }
        let full_len = self.raw.len();

        // 1. Exact phrase match on full input (highest priority).
        if let Some(words) = lookup_exact(PHRASES, &clean) {
            for (rank, w) in words.split_whitespace().enumerate() {
                self.push_unique(w, full_len, 12_000 - (rank as i32) * 15);
            }
        }

        // 2. Viterbi DP whole-sentence composition for >= 2 syllables.
        // Always generates a full-sentence candidate (even while the last syllable
        // is still being typed!), plus secondary multi-syllable prefix phrases for
        // partial selection like macOS / Windows Pinyin.
        let segs: Vec<String> = segment_pinyin(&self.raw)
            .into_iter()
            .map(str::to_string)
            .collect();
        if segs.len() >= 2 {
            if let Some((sentence, _dp_score)) = self.compose_sentence_dp(&segs) {
                self.push_unique(&sentence, full_len, 11_000);
            }

            // Multi-syllable prefix phrases from longest down to 2 syllables
            // (partial selection: picking consumes only those prefix syllables!).
            let max_prefix_segs = segs.len().min(5);
            for k in (2..=max_prefix_segs).rev() {
                let prefix_key: String = segs[..k].iter().map(String::as_str).collect();
                let prefix_raw_len = prefix_key.len();
                if prefix_raw_len >= clean.len() {
                    continue;
                }
                if let Some(words) = lookup_exact(PHRASES, &prefix_key) {
                    for (rank, w) in words.split_whitespace().take(3).enumerate() {
                        self.push_unique(
                            w,
                            prefix_raw_len,
                            7_000 + (k as i32) * 200 - (rank as i32) * 15,
                        );
                    }
                }
            }
        }

        // 3. Initial-consonant abbreviation match (e.g. "nh" -> "你好", "srf" -> "输入法").
        if clean.len() >= 2 {
            if let Some(words) = lookup_exact(ABBREVS, &clean) {
                for (rank, w) in words.split_whitespace().enumerate() {
                    self.push_unique(w, full_len, 9_500 - (rank as i32) * 15);
                }
            }
        }

        // 4. Prefix phrase matches for partial multi-syllable input (e.g. "caozuox" -> "操作系统").
        if clean.len() >= 2 {
            for (k, words) in lookup_prefix(PHRASES, &clean, 6) {
                if k == clean {
                    continue;
                }
                for (rank, w) in words.split_whitespace().take(2).enumerate() {
                    self.push_unique(
                        w,
                        full_len,
                        6_200 - (k.len() as i32) * 20 - (rank as i32) * 15,
                    );
                }
            }
        }

        // 5. Exact single-syllable Hanzi on full input OR first syllable (for partial pick).
        if let Some(chars) = lookup_exact(SYLLABLES, &clean) {
            for (rank, ch) in chars.chars().enumerate() {
                let mut buf = [0u8; 4];
                let s = ch.encode_utf8(&mut buf);
                self.push_unique(s, full_len, 9_000 - (rank as i32) * 15);
            }
        } else if let Some(first) = segs.first() {
            if let Some(chars) = lookup_exact(SYLLABLES, first) {
                let consume = first.len();
                for (rank, ch) in chars.chars().take(18).enumerate() {
                    let mut buf = [0u8; 4];
                    let s = ch.encode_utf8(&mut buf);
                    self.push_unique(s, consume, 4_500 - (rank as i32) * 15);
                }
            } else {
                // Prefix syllable match (e.g. "zh" -> 中 这 在 只 ...).
                for (si, (_, chars)) in lookup_prefix(SYLLABLES, first, 6).into_iter().enumerate() {
                    for (rank, ch) in chars.chars().take(5).enumerate() {
                        let mut buf = [0u8; 4];
                        let s = ch.encode_utf8(&mut buf);
                        self.push_unique(
                            s,
                            full_len,
                            4_000 - (si as i32) * 60 - (rank as i32) * 15,
                        );
                    }
                }
            }
        }

        self.candidates.sort_by(|a, b| b.score.cmp(&a.score));
    }

    fn formatted_preedit(&self) -> String {
        if self.raw.is_empty() {
            return String::new();
        }
        segment_pinyin(&self.raw).join("'")
    }

    fn map_punctuation(&mut self, ascii: u8) -> Option<&'static str> {
        match ascii {
            b',' => Some("，"),
            b'.' => Some("。"),
            b'?' => Some("？"),
            b'!' => Some("！"),
            b':' => Some("："),
            b';' => Some("；"),
            b'(' => Some("（"),
            b')' => Some("）"),
            b'<' => Some("《"),
            b'>' => Some("》"),
            b'\\' => Some("、"),
            b'^' => Some("……"),
            b'_' => Some("——"),
            b'"' => {
                self.open_dquote = !self.open_dquote;
                Some(if self.open_dquote { "“" } else { "”" })
            }
            b'\'' => {
                self.open_squote = !self.open_squote;
                Some(if self.open_squote { "‘" } else { "’" })
            }
            _ => None,
        }
    }

    fn commit_candidate_at(&mut self, idx: usize) -> EngineOutcome {
        let Some(cand) = self.candidates.get(idx).cloned() else {
            return EngineOutcome::consumed_noop();
        };
        *self.user_freq.entry(cand.text.clone()).or_insert(0) += 1;
        // Consume the matched prefix of `self.raw` (ignoring apostrophes).
        if cand.consumed_len >= self.raw.len() {
            self.raw.clear();
        } else {
            let mut stripped = 0usize;
            let mut cut = 0usize;
            for (bidx, ch) in self.raw.char_indices() {
                if stripped >= cand.consumed_len {
                    cut = bidx;
                    break;
                }
                if ch != '\'' {
                    stripped += ch.len_utf8();
                }
                cut = bidx + ch.len_utf8();
            }
            self.raw.drain(..cut.min(self.raw.len()));
            while self.raw.starts_with('\'') {
                self.raw.remove(0);
            }
        }
        self.rebuild();
        EngineOutcome {
            consumed: true,
            commit: Some(cand.text),
            state_changed: true,
        }
    }
}

impl InputEngine for PinyinEngine {
    fn info(&self) -> &'static InputSourceInfo {
        &SPEC_ZH_PINYIN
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

        // Lowercase a-z enters Pinyin buffer (note: 'v' maps to 'v' for lv/nv).
        if ascii.is_ascii_lowercase() && (modifiers & MOD::SHIFT) == 0 {
            if self.raw.len() < 48 {
                self.raw.push(ascii as char);
                self.rebuild();
            }
            return EngineOutcome::consumed_update();
        }

        // Syllable separator apostrophe inside active composition (e.g. xi'an).
        if ascii == b'\'' && !self.raw.is_empty() && !self.raw.ends_with('\'') {
            self.raw.push('\'');
            self.rebuild();
            return EngineOutcome::consumed_update();
        }

        if self.raw.is_empty() {
            if full_width_punct && let Some(p) = self.map_punctuation(ascii) {
                return EngineOutcome::commit(p.to_string());
            }
            return EngineOutcome::unconsumed();
        }

        match keycode {
            HID::BACKSPACE => {
                self.raw.pop();
                self.rebuild();
                EngineOutcome::consumed_update()
            }
            HID::ESC => {
                self.reset();
                EngineOutcome::consumed_preedit_cleared()
            }
            HID::ENTER => {
                let raw = self.raw.clone();
                self.reset();
                EngineOutcome::commit(raw)
            }
            HID::SPACE => {
                if !self.candidates.is_empty() {
                    let idx = self.selected.min(self.candidates.len() - 1);
                    self.commit_candidate_at(idx)
                } else {
                    let raw = self.raw.clone();
                    self.reset();
                    EngineOutcome::commit(raw)
                }
            }
            HID::MINUS | HID::COMMA | HID::PAGEUP => self.page_candidates(-1),
            HID::EQUAL | HID::DOT | HID::PAGEDOWN => self.page_candidates(1),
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
                    if slot < PAGE_SIZE {
                        let idx = self.page * PAGE_SIZE + slot;
                        if idx < self.candidates.len() {
                            return self.commit_candidate_at(idx);
                        }
                    }
                    return EngineOutcome::consumed_noop();
                }
                // Punctuation during active composition commits best candidate + punctuation.
                if full_width_punct && let Some(p) = self.map_punctuation(ascii) {
                    let mut out = String::new();
                    if !self.candidates.is_empty() {
                        let idx = self.selected.min(self.candidates.len() - 1);
                        out.push_str(&self.candidates[idx].text);
                        *self.user_freq.entry(out.clone()).or_insert(0) += 1;
                    } else {
                        out.push_str(&self.raw);
                    }
                    out.push_str(p);
                    self.reset();
                    return EngineOutcome::commit(out);
                }
                EngineOutcome::consumed_noop()
            }
        }
    }

    fn select_candidate(&mut self, index: usize) -> EngineOutcome {
        if index < self.candidates.len() {
            self.commit_candidate_at(index)
        } else {
            EngineOutcome::consumed_noop()
        }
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
        let raw = self.raw.clone();
        self.reset();
        if raw.is_empty() {
            EngineOutcome::consumed_noop()
        } else {
            EngineOutcome::commit(raw)
        }
    }

    fn reset(&mut self) {
        self.raw.clear();
        self.candidates.clear();
        self.selected = 0;
        self.page = 0;
    }

    fn composition(&self) -> CompositionView {
        if self.raw.is_empty() {
            return CompositionView::default();
        }
        let preedit = self.formatted_preedit();
        let len = preedit.len();
        let start = self.page * PAGE_SIZE;
        let end = (start + PAGE_SIZE).min(self.candidates.len());
        let candidates = self.candidates[start..end]
            .iter()
            .enumerate()
            .map(|(i, c)| CandidateItem {
                index: start + i,
                label: (i + 1).to_string(),
                text: c.text.clone(),
                hint: String::new(),
            })
            .collect();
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
