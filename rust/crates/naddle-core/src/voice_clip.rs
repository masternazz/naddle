//! Opt-in local voice clipping settings, phrase matching, and post-clip auto-naming.

use serde::{Deserialize, Serialize};
use std::collections::{HashMap, HashSet};
use std::ops::RangeInclusive;
use std::path::PathBuf;
use std::time::Duration;

/// Valid replay lengths for a voice phrase, matching [`crate::HotkeyAction::SaveReplay`].
pub const VOICE_CLIP_SECONDS: RangeInclusive<u32> = 5..=1200;
/// Maximum length of a trigger phrase in characters.
pub const VOICE_PHRASE_MAX_CHARS: usize = 100;
/// Allowed character limits for spoken clip names.
pub const AUTO_NAME_CHARS: RangeInclusive<u32> = 8..=120;
/// Maximum length of the auto-namer stop phrase in characters.
pub const AUTO_NAME_STOP_MAX_CHARS: usize = 40;
/// Allowed silence timeout (seconds) while waiting for spoken clip names.
pub const AUTO_NAME_TIMEOUT_SECONDS: RangeInclusive<u32> = 2..=30;

fn yes() -> bool {
    true
}

fn default_max_chars() -> u32 {
    48
}

fn default_stop_phrase() -> String {
    "stop".into()
}

fn default_timeout_seconds() -> u32 {
    8
}

/// One spoken phrase and how many seconds of replay it saves.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct VoiceClipPhrase {
    pub phrase: String,
    pub seconds: u32,
}

/// Settings for recording a spoken clip label right after a voice clip is saved.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct VoiceAutoNameSettings {
    #[serde(default = "yes")]
    pub enabled: bool,
    #[serde(default = "default_max_chars")]
    pub max_chars: u32,
    #[serde(default = "default_stop_phrase")]
    pub stop_phrase: String,
    #[serde(default = "default_timeout_seconds")]
    pub timeout_seconds: u32,
}

impl Default for VoiceAutoNameSettings {
    fn default() -> Self {
        Self {
            enabled: true,
            max_chars: default_max_chars(),
            stop_phrase: default_stop_phrase(),
            timeout_seconds: default_timeout_seconds(),
        }
    }
}

/// Default phrases offered when voice clipping is enabled.
pub fn default_voice_phrases() -> Vec<VoiceClipPhrase> {
    vec![
        VoiceClipPhrase {
            phrase: "clip that".into(),
            seconds: 30,
        },
        VoiceClipPhrase {
            phrase: "clip the last minute".into(),
            seconds: 60,
        },
    ]
}

/// Configurable voice clipping settings. Off by default; must be opted into by the user.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct VoiceClipSettings {
    pub enabled: bool,
    #[serde(default = "default_voice_phrases")]
    pub phrases: Vec<VoiceClipPhrase>,
    #[serde(default)]
    pub auto_name: VoiceAutoNameSettings,
}

impl Default for VoiceClipSettings {
    fn default() -> Self {
        Self {
            enabled: false,
            phrases: default_voice_phrases(),
            auto_name: VoiceAutoNameSettings::default(),
        }
    }
}

impl VoiceClipSettings {
    pub fn validate(&self) -> Result<(), String> {
        if !AUTO_NAME_CHARS.contains(&self.auto_name.max_chars) {
            return Err("auto-name character limit must be 8 to 120".into());
        }
        if !AUTO_NAME_TIMEOUT_SECONDS.contains(&self.auto_name.timeout_seconds) {
            return Err("auto-name timeout must be 2 to 30 seconds".into());
        }
        let stop = normalize_phrase(&self.auto_name.stop_phrase);
        if stop.is_empty() {
            return Err("auto-name stop phrase cannot be empty".into());
        }
        if self.auto_name.stop_phrase.trim().chars().count() > AUTO_NAME_STOP_MAX_CHARS {
            return Err("auto-name stop phrase is too long (max 40 characters)".into());
        }

        if self.enabled && self.phrases.is_empty() {
            return Err("add at least one voice phrase to turn voice clipping on".into());
        }

        let mut seen = HashSet::new();
        for entry in &self.phrases {
            if !VOICE_CLIP_SECONDS.contains(&entry.seconds) {
                return Err(format!(
                    "voice phrase \"{}\" must save 5 to 1200 seconds",
                    entry.phrase.trim()
                ));
            }
            let normalized = normalize_phrase(&entry.phrase);
            if normalized.is_empty() {
                return Err("voice trigger phrases cannot be empty".into());
            }
            if entry.phrase.trim().chars().count() > VOICE_PHRASE_MAX_CHARS {
                return Err("voice trigger phrase is too long (max 100 characters)".into());
            }
            if !seen.insert(normalized.clone()) {
                return Err(format!("two voice phrases use \"{normalized}\""));
            }
        }
        Ok(())
    }
}

/// Lowercases and strips punctuation into single-space-separated alphanumeric words.
pub fn normalize_phrase(text: &str) -> String {
    let mut cleaned = String::with_capacity(text.len());
    for ch in text.chars() {
        if ch.is_alphanumeric() {
            for lower in ch.to_lowercase() {
                cleaned.push(lower);
            }
        } else {
            cleaned.push(' ');
        }
    }
    cleaned.split_whitespace().collect::<Vec<_>>().join(" ")
}

/// Finds the longest configured phrase occurring on word boundaries inside `heard`.
pub fn match_trigger_phrase<'a>(
    heard: &str,
    phrases: &'a [VoiceClipPhrase],
) -> Option<&'a VoiceClipPhrase> {
    let norm_heard = normalize_phrase(heard);
    if norm_heard.is_empty() {
        return None;
    }
    let padded_heard = format!(" {norm_heard} ");
    phrases
        .iter()
        .filter_map(|entry| {
            let norm_phrase = normalize_phrase(&entry.phrase);
            if norm_phrase.is_empty() {
                return None;
            }
            let padded_phrase = format!(" {norm_phrase} ");
            padded_heard
                .contains(&padded_phrase)
                .then_some((norm_phrase.len(), entry))
        })
        .max_by_key(|(len, _)| *len)
        .map(|(_, entry)| entry)
}

fn is_forbidden_filename_char(ch: char) -> bool {
    ch.is_control() || matches!(ch, '<' | '>' | ':' | '"' | '/' | '\\' | '|' | '?' | '*')
}

fn is_windows_reserved_name(name: &str) -> bool {
    let upper = name.to_ascii_uppercase();
    matches!(
        upper.as_str(),
        "CON"
            | "PRN"
            | "AUX"
            | "NUL"
            | "COM1"
            | "COM2"
            | "COM3"
            | "COM4"
            | "COM5"
            | "COM6"
            | "COM7"
            | "COM8"
            | "COM9"
            | "LPT1"
            | "LPT2"
            | "LPT3"
            | "LPT4"
            | "LPT5"
            | "LPT6"
            | "LPT7"
            | "LPT8"
            | "LPT9"
    )
}

/// Cleans a spoken label so it is a safe Windows clip file stem within `max_chars`.
pub fn sanitize_clip_label(raw: &str, max_chars: usize) -> Option<String> {
    if max_chars == 0 {
        return None;
    }
    let replaced: String = raw
        .chars()
        .map(|ch| {
            if is_forbidden_filename_char(ch) {
                ' '
            } else {
                ch
            }
        })
        .collect();
    let collapsed = replaced.split_whitespace().collect::<Vec<_>>().join(" ");
    let trimmed = collapsed.trim_matches(|c: char| c == ' ' || c == '.');
    if trimmed.is_empty() {
        return None;
    }
    let truncated: String = trimmed.chars().take(max_chars).collect();
    let final_stem = truncated.trim_end_matches([' ', '.']).to_string();
    if final_stem.is_empty() {
        return None;
    }
    if is_windows_reserved_name(&final_stem) {
        if final_stem.chars().count() + 5 <= max_chars {
            return Some(format!("{final_stem} clip"));
        }
        let mut safe = final_stem;
        safe.push('_');
        return Some(safe.chars().take(max_chars).collect());
    }
    Some(final_stem)
}

fn clean_display_word(word: &str) -> String {
    let stripped: String = word
        .chars()
        .filter(|&ch| !is_forbidden_filename_char(ch))
        .collect();
    stripped.trim_matches('.').to_string()
}

fn joined_char_len(words: &[String]) -> usize {
    if words.is_empty() {
        0
    } else {
        words.iter().map(|w| w.chars().count()).sum::<usize>() + (words.len() - 1)
    }
}

/// Accumulates dictated words after a voice clip until the stop phrase or character limit hits.
#[derive(Clone, Debug)]
pub struct AutoNameSession {
    max_chars: usize,
    stop_words: Vec<String>,
    committed: Vec<String>,
    /// Holds words that match a multi-word stop-phrase prefix when near `max_chars`.
    pending_stop: Vec<(String, String)>,
    finished: bool,
}

impl AutoNameSession {
    pub fn new(max_chars: u32, stop_phrase: &str) -> Self {
        let stop_words = normalize_phrase(stop_phrase)
            .split_whitespace()
            .map(String::from)
            .collect();
        Self {
            max_chars: usize::try_from(max_chars).unwrap_or(usize::MAX).max(1),
            stop_words,
            committed: Vec::new(),
            pending_stop: Vec::new(),
            finished: false,
        }
    }

    pub fn is_finished(&self) -> bool {
        self.finished
    }

    /// Feeds one recognized utterance into the naming buffer. Returns `true` once finished.
    pub fn push(&mut self, spoken: &str) -> bool {
        if self.finished {
            return true;
        }
        for raw_word in spoken.split_whitespace() {
            let display = clean_display_word(raw_word);
            let norm = normalize_phrase(&display);
            if display.is_empty() && norm.is_empty() {
                continue;
            }
            if !self.pending_stop.is_empty() {
                let next_idx = self.pending_stop.len();
                if !norm.is_empty()
                    && self.stop_words.get(next_idx).map(String::as_str) == Some(norm.as_str())
                {
                    self.pending_stop.push((display, norm));
                    if self.pending_stop.len() == self.stop_words.len() {
                        self.pending_stop.clear();
                        self.finished = true;
                        return true;
                    }
                    continue;
                }
                // False alarm on multi-word stop prefix: try committing held words, then finish if over limit.
                let held = std::mem::take(&mut self.pending_stop);
                for (held_display, held_norm) in held {
                    if !self.try_commit_word(held_display, held_norm) {
                        self.finished = true;
                        return true;
                    }
                }
            }

            if self.stop_words.len() == 1 && norm == self.stop_words[0] {
                self.finished = true;
                return true;
            }

            if self.stop_words.len() > 1 && norm == self.stop_words[0] {
                let extra = if self.committed.is_empty() { 0 } else { 1 };
                let prospective =
                    joined_char_len(&self.committed) + extra + display.chars().count();
                if prospective > self.max_chars {
                    self.pending_stop.push((display, norm));
                    continue;
                }
            }

            if !self.try_commit_word(display, norm) {
                self.finished = true;
                return true;
            }

            if self.stop_words.len() > 1 && self.trailing_matches_stop() {
                let remove = self.stop_words.len();
                self.committed
                    .truncate(self.committed.len().saturating_sub(remove));
                self.finished = true;
                return true;
            }

            if joined_char_len(&self.committed) >= self.max_chars {
                self.finished = true;
                return true;
            }
        }
        self.finished
    }

    fn try_commit_word(&mut self, display: String, _norm: String) -> bool {
        if self.committed.is_empty() {
            if display.chars().count() > self.max_chars {
                self.committed
                    .push(display.chars().take(self.max_chars).collect());
                return false;
            }
            self.committed.push(display);
            return true;
        }
        let prospective = joined_char_len(&self.committed) + 1 + display.chars().count();
        if prospective > self.max_chars {
            return false;
        }
        self.committed.push(display);
        true
    }

    fn trailing_matches_stop(&self) -> bool {
        let k = self.stop_words.len();
        if k == 0 || self.committed.len() < k {
            return false;
        }
        let start = self.committed.len() - k;
        self.committed[start..]
            .iter()
            .zip(&self.stop_words)
            .all(|(word, stop)| normalize_phrase(word) == *stop)
    }

    /// Produces the final sanitized clip stem, or `None` if nothing usable was spoken.
    pub fn finish(&self) -> Option<String> {
        let mut words = self.committed.clone();
        for (display, _) in &self.pending_stop {
            let extra = if words.is_empty() { 0 } else { 1 };
            if joined_char_len(&words) + extra + display.chars().count() <= self.max_chars {
                words.push(display.clone());
            } else {
                break;
            }
        }
        let combined = words.join(" ");
        sanitize_clip_label(&combined, self.max_chars)
    }
}

#[derive(Default)]
struct PendingEntry {
    saved_path: Option<PathBuf>,
    spoken_label: Option<Option<String>>,
}

/// Pairs an asynchronously saved clip file with its asynchronously spoken auto-name.
#[derive(Default)]
pub struct PendingAutoNames {
    entries: HashMap<u64, PendingEntry>,
}

impl PendingAutoNames {
    pub fn register(&mut self, id: u64) {
        self.entries.insert(id, PendingEntry::default());
    }

    pub fn cancel(&mut self, id: u64) {
        self.entries.remove(&id);
    }

    pub fn on_saved(&mut self, id: u64, path: PathBuf) -> Option<(PathBuf, Option<String>)> {
        let entry = self.entries.get_mut(&id)?;
        if let Some(label) = entry.spoken_label.take() {
            self.entries.remove(&id);
            Some((path, label))
        } else {
            entry.saved_path = Some(path);
            None
        }
    }

    pub fn on_named(
        &mut self,
        id: u64,
        label: Option<String>,
    ) -> Option<(PathBuf, Option<String>)> {
        let entry = self.entries.get_mut(&id)?;
        if let Some(path) = entry.saved_path.take() {
            self.entries.remove(&id);
            Some((path, label))
        } else {
            entry.spoken_label = Some(label);
            None
        }
    }
}

/// Which recognizer grammars are live. Only the trigger phrases are listened for while waiting;
/// dictation and the stop phrase are on only while a clip is being named.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct VoiceGrammars {
    pub triggers: bool,
    pub dictation: bool,
    pub stop: bool,
}

impl VoiceGrammars {
    pub fn for_mode(auto_name: bool, naming: bool) -> Self {
        let naming = auto_name && naming;
        Self {
            triggers: !naming,
            dictation: naming,
            stop: naming,
        }
    }
}

/// How long the voice listener waits before trying again after its `failures`-th failure in a
/// row (counting from 0): 5 s, then 30 s, then every 60 s.
pub fn voice_retry_delay(failures: u32) -> Duration {
    Duration::from_secs(match failures {
        0 => 5,
        1 => 30,
        _ => 60,
    })
}

/// Whether a listener ran long enough to count as working, which resets the retry backoff.
/// A microphone that fails right after the engine starts must not.
pub fn voice_listener_was_stable(ran_for: Duration) -> bool {
    ran_for >= Duration::from_secs(60)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_listener_that_dies_quickly_is_not_stable() {
        assert!(!voice_listener_was_stable(Duration::from_secs(5)));
        assert!(voice_listener_was_stable(Duration::from_secs(60)));
    }

    #[test]
    fn voice_clipping_on_needs_a_phrase() {
        let mut settings = VoiceClipSettings {
            enabled: true,
            phrases: Vec::new(),
            ..Default::default()
        };
        assert!(settings.validate().is_err());
        settings.enabled = false;
        assert!(settings.validate().is_ok());
    }

    #[test]
    fn default_voice_clip_is_opt_in_and_valid() {
        let settings = VoiceClipSettings::default();
        assert!(!settings.enabled);
        assert_eq!(settings.phrases.len(), 2);
        assert!(settings.auto_name.enabled);
        assert_eq!(settings.auto_name.max_chars, 48);
        assert_eq!(settings.auto_name.stop_phrase, "stop");
        assert_eq!(settings.auto_name.timeout_seconds, 8);
        assert!(settings.validate().is_ok());
    }

    #[test]
    fn old_or_partial_json_loads_with_defaults() {
        let loaded: VoiceClipSettings = serde_json::from_str("{}").unwrap();
        assert_eq!(loaded, VoiceClipSettings::default());
        let enabled_only: VoiceClipSettings = serde_json::from_str(r#"{"enabled":true}"#).unwrap();
        assert!(enabled_only.enabled);
        assert_eq!(enabled_only.phrases, default_voice_phrases());
        assert_eq!(enabled_only.auto_name, VoiceAutoNameSettings::default());
    }

    #[test]
    fn validation_catches_bad_phrases_and_auto_name_bounds() {
        let mut settings = VoiceClipSettings {
            phrases: vec![VoiceClipPhrase {
                phrase: "   ".into(),
                seconds: 30,
            }],
            ..Default::default()
        };
        assert!(settings.validate().is_err());

        settings.phrases = vec![
            VoiceClipPhrase {
                phrase: "Clip That!".into(),
                seconds: 30,
            },
            VoiceClipPhrase {
                phrase: "clip   that".into(),
                seconds: 60,
            },
        ];
        assert!(settings.validate().is_err());

        settings.phrases = vec![VoiceClipPhrase {
            phrase: "clip that".into(),
            seconds: 4,
        }];
        assert!(settings.validate().is_err());

        settings.phrases[0].seconds = 1201;
        assert!(settings.validate().is_err());

        settings = VoiceClipSettings::default();
        settings.auto_name.max_chars = 7;
        assert!(settings.validate().is_err());
        settings.auto_name.max_chars = 121;
        assert!(settings.validate().is_err());
        settings.auto_name.max_chars = 48;

        settings.auto_name.timeout_seconds = 1;
        assert!(settings.validate().is_err());
        settings.auto_name.timeout_seconds = 31;
        assert!(settings.validate().is_err());
        settings.auto_name.timeout_seconds = 8;

        settings.auto_name.stop_phrase = "!!!".into();
        assert!(settings.validate().is_err());
    }

    #[test]
    fn trigger_matching_uses_word_boundaries_and_prefers_longest_phrase() {
        let phrases = vec![
            VoiceClipPhrase {
                phrase: "clip".into(),
                seconds: 15,
            },
            VoiceClipPhrase {
                phrase: "clip the last minute".into(),
                seconds: 60,
            },
        ];
        assert_eq!(
            match_trigger_phrase("Whoa, clip the last minute!", &phrases).map(|p| p.seconds),
            Some(60)
        );
        assert_eq!(
            match_trigger_phrase("eclipse now", &phrases),
            None,
            "substring inside another word must not trigger"
        );
    }

    #[test]
    fn auto_name_session_stops_on_single_or_multi_word_stop_phrase() {
        let mut single = AutoNameSession::new(48, "stop");
        assert!(!single.push("insane ace"));
        assert!(single.push("on mirage stop now ignore this"));
        assert!(single.is_finished());
        assert_eq!(single.finish().as_deref(), Some("insane ace on mirage"));

        let mut multi = AutoNameSession::new(48, "end naming");
        assert!(!multi.push("nice shot"));
        assert!(multi.push("end naming"));
        assert_eq!(multi.finish().as_deref(), Some("nice shot"));

        let mut nothing = AutoNameSession::new(48, "stop");
        assert!(nothing.push("stop"));
        assert_eq!(nothing.finish(), None);
    }

    #[test]
    fn auto_name_session_respects_character_limit_and_sanitizes() {
        let mut limited = AutoNameSession::new(12, "stop");
        assert!(limited.push("alpha beta gamma delta"));
        assert_eq!(limited.finish().as_deref(), Some("alpha beta"));

        let mut stop_at_limit = AutoNameSession::new(10, "stop");
        assert!(stop_at_limit.push("alpha beta stop"));
        assert_eq!(stop_at_limit.finish().as_deref(), Some("alpha beta"));

        assert_eq!(
            sanitize_clip_label("  bad:file/name*?..  ", 40).as_deref(),
            Some("bad file name")
        );
        assert_eq!(sanitize_clip_label("CON", 40).as_deref(), Some("CON clip"));
        assert_eq!(sanitize_clip_label("...", 40), None);
    }

    #[test]
    fn pending_auto_names_pairs_in_either_order_and_supports_cancel() {
        let mut pending = PendingAutoNames::default();
        pending.register(1);
        assert!(pending.on_saved(1, PathBuf::from("a.mp4")).is_none());
        assert_eq!(
            pending.on_named(1, Some("ace".into())),
            Some((PathBuf::from("a.mp4"), Some("ace".into())))
        );

        pending.register(2);
        assert!(pending.on_named(2, Some("clutch".into())).is_none());
        assert_eq!(
            pending.on_saved(2, PathBuf::from("b.mp4")),
            Some((PathBuf::from("b.mp4"), Some("clutch".into())))
        );

        pending.register(3);
        pending.cancel(3);
        assert!(pending.on_named(3, Some("late".into())).is_none());
    }

    #[test]
    fn only_trigger_phrases_are_live_unless_a_clip_is_being_named() {
        let waiting = VoiceGrammars {
            triggers: true,
            dictation: false,
            stop: false,
        };
        assert_eq!(VoiceGrammars::for_mode(true, false), waiting);
        assert_eq!(VoiceGrammars::for_mode(false, false), waiting);
        // Without auto-naming there is never a naming phase, so dictation never turns on.
        assert_eq!(VoiceGrammars::for_mode(false, true), waiting);
        assert_eq!(
            VoiceGrammars::for_mode(true, true),
            VoiceGrammars {
                triggers: false,
                dictation: true,
                stop: true,
            }
        );
    }

    #[test]
    fn voice_retries_back_off_to_once_a_minute() {
        let delays: Vec<u64> = (0..5).map(|n| voice_retry_delay(n).as_secs()).collect();
        assert_eq!(delays, [5, 30, 60, 60, 60]);
    }
}
