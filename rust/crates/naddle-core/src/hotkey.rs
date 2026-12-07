//! Hotkey chords: text form, parsing and the rules for which keys may be bound.

use serde::{Deserialize, Serialize};
use std::fmt;

/// What a hotkey does. A save takes the same 5 to 1200 seconds as the replay length.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum HotkeyAction {
    SaveReplay {
        seconds: u32,
    },
    PauseResume,
    Marker,
    /// Starts a session recording, or finishes the one that is running.
    ToggleRecording,
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct HotkeyBinding {
    /// Chord text such as `Ctrl+Shift+F8`.
    pub keys: String,
    pub action: HotkeyAction,
}

impl HotkeyBinding {
    pub fn chord(&self) -> Result<Chord, String> {
        let chord = Chord::parse(&self.keys)?;
        match self.action {
            HotkeyAction::SaveReplay { seconds } if !(5..=1200).contains(&seconds) => {
                Err(format!("{chord} must save 5 to 1200 seconds"))
            }
            _ => Ok(chord),
        }
    }
}

/// The key that starts and stops a long recording. F12 would be the natural one, but Windows keeps it.
pub const RECORD_KEY: &str = "Ctrl+Shift+F11";

/// Ctrl+Shift+F8, F9 and F10, saving 30, 60 and 120 seconds, and F11 for a long recording.
pub fn default_hotkeys() -> Vec<HotkeyBinding> {
    let saves = [(8, 30), (9, 60), (10, 120)]
        .into_iter()
        .map(|(number, seconds)| HotkeyBinding {
            keys: format!("Ctrl+Shift+F{number}"),
            action: HotkeyAction::SaveReplay { seconds },
        });
    let record = HotkeyBinding {
        keys: RECORD_KEY.into(),
        action: HotkeyAction::ToggleRecording,
    };
    saves.chain([record]).collect()
}

/// Modifiers and one key. Its text form is canonical: Ctrl, Alt, Shift, Win, then the key.
#[derive(Clone, Debug, PartialEq, Eq, Hash)]
pub struct Chord {
    pub ctrl: bool,
    pub alt: bool,
    pub shift: bool,
    pub win: bool,
    /// Canonical key name, such as `A`, `5`, `F8` or `PageUp`.
    pub key: String,
}

const NAMED_KEYS: &[&str] = &[
    "Insert",
    "Delete",
    "Home",
    "End",
    "PageUp",
    "PageDown",
    "Up",
    "Down",
    "Left",
    "Right",
    "Pause",
    "PrintScreen",
    "ScrollLock",
    "Numpad0",
    "Numpad1",
    "Numpad2",
    "Numpad3",
    "Numpad4",
    "Numpad5",
    "Numpad6",
    "Numpad7",
    "Numpad8",
    "Numpad9",
    "NumpadMultiply",
    "NumpadAdd",
    "NumpadSubtract",
    "NumpadDecimal",
    "NumpadDivide",
];

fn canonical_key(text: &str) -> Option<String> {
    let upper = text.to_ascii_uppercase();
    if upper.len() == 1 && upper.as_bytes()[0].is_ascii_alphanumeric() {
        return Some(upper);
    }
    // F12 belongs to Windows and cannot be registered.
    if let Some(number) = upper
        .strip_prefix('F')
        .and_then(|digits| digits.parse::<u32>().ok())
    {
        return ((1..=24).contains(&number) && number != 12).then(|| format!("F{number}"));
    }
    NAMED_KEYS
        .iter()
        .find(|name| name.to_ascii_uppercase() == upper)
        .map(|name| (*name).to_string())
}

impl Chord {
    pub fn parse(text: &str) -> Result<Self, String> {
        let mut chord = Self {
            ctrl: false,
            alt: false,
            shift: false,
            win: false,
            key: String::new(),
        };
        let mut key = None;
        for part in text.split('+').map(str::trim) {
            match part.to_ascii_lowercase().as_str() {
                "ctrl" => chord.ctrl = true,
                "alt" => chord.alt = true,
                "shift" => chord.shift = true,
                "win" => chord.win = true,
                _ if key.is_some() => return Err(format!("{text} has more than one key")),
                _ => {
                    key = Some(
                        canonical_key(part)
                            .ok_or_else(|| format!("{part} is not a key Naddle can use"))?,
                    );
                }
            }
        }
        chord.key = key.ok_or_else(|| format!("{text} has no key"))?;
        // Letters, digits and arrows would stop typing if bound on their own or with Shift only.
        let typed =
            chord.key.len() == 1 || matches!(chord.key.as_str(), "Up" | "Down" | "Left" | "Right");
        if typed && !(chord.ctrl || chord.alt || chord.win) {
            return Err(format!("{} needs Ctrl, Alt or Win", chord.key));
        }
        Ok(chord)
    }
}

impl fmt::Display for Chord {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        for (on, name) in [
            (self.ctrl, "Ctrl"),
            (self.alt, "Alt"),
            (self.shift, "Shift"),
            (self.win, "Win"),
        ] {
            if on {
                write!(f, "{name}+")?;
            }
        }
        write!(f, "{}", self.key)
    }
}
