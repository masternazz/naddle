use crate::{Document, GameProfile, HotkeyBinding, default_hotkeys};
use serde::{Deserialize, Serialize};
use std::collections::HashSet;
use std::path::Path;
use std::path::PathBuf;

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum CaptureMode {
    AutoGame,
    Window(String),
    Display(String),
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum FocusPrivacy {
    MaskVideoKeepMic,
    PauseCapture,
    Continue,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum EncoderChoice {
    PreferHardware,
    Cpu,
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct RecorderSettings {
    pub replay_seconds: u32,
    pub frames_per_second: u32,
    pub bitrate_bits_per_second: u32,
    pub encoder: EncoderChoice,
    pub capture: CaptureMode,
    pub focus_privacy: FocusPrivacy,
    pub reserve_bytes: u64,
    pub microphone: bool,
    pub system_audio: bool,
    /// Programs Auto Game must never record.
    #[serde(default)]
    pub excluded_executables: Vec<String>,
}

impl Default for RecorderSettings {
    fn default() -> Self {
        Self {
            // Long enough for every default hotkey.
            replay_seconds: 120,
            frames_per_second: 60,
            bitrate_bits_per_second: 20_000_000,
            encoder: EncoderChoice::PreferHardware,
            capture: CaptureMode::AutoGame,
            focus_privacy: FocusPrivacy::MaskVideoKeepMic,
            reserve_bytes: 2 << 30,
            microphone: true,
            system_audio: true,
            excluded_executables: Vec::new(),
        }
    }
}

impl RecorderSettings {
    fn validate(&self) -> Result<(), String> {
        if !(5..=1200).contains(&self.replay_seconds) {
            return Err("replay length must be 5 to 1200 seconds".into());
        }
        if !(1..=240).contains(&self.frames_per_second) {
            return Err("frame rate must be 1 to 240".into());
        }
        if self.bitrate_bits_per_second < 1_000_000 {
            return Err("bitrate must be at least 1 Mbps".into());
        }
        match &self.capture {
            CaptureMode::Window(id) | CaptureMode::Display(id) if id.is_empty() => {
                Err("choose a window or display to capture".into())
            }
            _ => Ok(()),
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct V3Config {
    pub schema_version: u64,
    pub clip_root: PathBuf,
    pub defaults: RecorderSettings,
    pub profiles: Vec<GameProfile>,
    /// Missing in an older file means the defaults; an empty list means no hotkeys.
    #[serde(default = "default_hotkeys")]
    pub hotkeys: Vec<HotkeyBinding>,
}

/// The saved form of a chosen window: its handle, then the program that owned it.
pub fn window_value(handle: isize, executable: &Path) -> String {
    format!("window:0x{handle:x}:{}", executable.display())
}

/// Reads a saved window back. `None` for values saved before the program was kept.
pub fn parse_window_value(value: &str) -> Option<(isize, PathBuf)> {
    let (hex, executable) = value.strip_prefix("window:0x")?.split_once(':')?;
    let handle = isize::from_str_radix(hex, 16).ok()?;
    (!executable.is_empty()).then(|| (handle, PathBuf::from(executable)))
}

impl V3Config {
    pub fn new(clip_root: PathBuf) -> Self {
        Self {
            schema_version: Self::SCHEMA_VERSION,
            clip_root,
            defaults: RecorderSettings::default(),
            profiles: Vec::new(),
            hotkeys: default_hotkeys(),
        }
    }
}

impl Document for V3Config {
    const SCHEMA_VERSION: u64 = 1;

    fn validate(&self) -> Result<(), String> {
        if self.schema_version != Self::SCHEMA_VERSION {
            return Err("wrong schema version".into());
        }
        if !self.clip_root.is_absolute() {
            return Err("clip folder must be an absolute path".into());
        }
        self.defaults.validate()?;
        let mut chords = HashSet::new();
        for binding in &self.hotkeys {
            let chord = binding.chord()?;
            if !chords.insert(chord.clone()) {
                return Err(format!("two hotkeys use {chord}"));
            }
        }
        let mut matchers = HashSet::new();
        for profile in &self.profiles {
            let key = profile.matcher.key();
            if profile.name.trim().is_empty() || key.1.trim().is_empty() {
                return Err("profiles need a name and an executable".into());
            }
            if !matchers.insert(key) {
                return Err(format!(
                    "two profiles match the same executable: {}",
                    profile.name
                ));
            }
            // Overrides are checked as the settings they produce.
            profile.overrides.apply(&self.defaults).validate()?;
        }
        Ok(())
    }
}
