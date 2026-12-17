use crate::{
    AudioChannel, Chord, Document, EditChoices, GameProfile, HotkeyAction, HotkeyBinding,
    OverlaySettings, RECORD_KEY, UpdateSettings, VoiceClipSettings, VoiceSettings, default_hotkeys,
    validate_channels,
};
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

/// The heights a replay can be scaled to. `None` in settings means the native height.
pub const OUTPUT_HEIGHTS: [u32; 4] = [1440, 1080, 720, 480];

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
pub enum VideoCodec {
    #[default]
    H264,
    Hevc,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
pub enum BufferStorage {
    #[default]
    Auto,
    Memory,
    Disk,
}

/// How the encoder spends bits. Variable saves space on still scenes; Steady keeps a constant rate.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
pub enum RateControl {
    #[default]
    Variable,
    Steady,
}

/// Seconds between keyframes that settings may choose.
pub const KEYFRAME_SECONDS: [u32; 3] = [1, 2, 4];

/// The smallest and largest storage limit, in GB (1024^3 bytes).
pub const STORAGE_LIMIT_GB: std::ops::RangeInclusive<u32> = 5..=100_000;

fn yes() -> bool {
    true
}

fn two() -> u32 {
    2
}

fn seventy() -> u8 {
    70
}

fn default_music_programs() -> Vec<String> {
    vec!["Spotify.exe".into()]
}

fn default_voice_programs() -> Vec<String> {
    [
        "Discord.exe",
        "DiscordPTB.exe",
        "DiscordCanary.exe",
        "Vesktop.exe",
        "ts3client_win64.exe",
        "TeamSpeak.exe",
        "mumble.exe",
    ]
    .map(String::from)
    .into()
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
    /// `None` is the native height; otherwise one of `OUTPUT_HEIGHTS`.
    #[serde(default)]
    pub output_height: Option<u32>,
    #[serde(default)]
    pub codec: VideoCodec,
    /// `None` is the Windows default device.
    #[serde(default)]
    pub microphone_device: Option<String>,
    #[serde(default)]
    pub output_device: Option<String>,
    #[serde(default = "yes")]
    pub separate_audio: bool,
    #[serde(default = "default_voice_programs")]
    pub voice_programs: Vec<String>,
    /// The first running one is the Music track of Automatic with separate tracks. A list
    /// without a program has no Music track.
    #[serde(default = "default_music_programs")]
    pub music_programs: Vec<String>,
    #[serde(default)]
    pub buffer: BufferStorage,
    /// Empty is Automatic: the game, voice chat, music and the microphone.
    #[serde(default)]
    pub channels: Vec<AudioChannel>,
    /// Clean-up of the channels marked as the microphone.
    #[serde(default)]
    pub voice: VoiceSettings,
    #[serde(default = "yes")]
    pub show_cursor: bool,
    #[serde(default)]
    pub rate_control: RateControl,
    /// One of `KEYFRAME_SECONDS`. A shorter gap makes saves start closer to the chosen moment.
    #[serde(default = "two")]
    pub keyframe_seconds: u32,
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
            output_height: None,
            codec: VideoCodec::default(),
            microphone_device: None,
            output_device: None,
            separate_audio: true,
            voice_programs: default_voice_programs(),
            music_programs: default_music_programs(),
            buffer: BufferStorage::default(),
            channels: Vec::new(),
            voice: VoiceSettings::default(),
            show_cursor: true,
            rate_control: RateControl::default(),
            keyframe_seconds: two(),
        }
    }
}

impl RecorderSettings {
    /// Whether the music list names a program, so Automatic with separate tracks has a Music track.
    pub fn has_music_programs(&self) -> bool {
        self.music_programs.iter().any(|p| !p.trim().is_empty())
    }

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
        if let Some(height) = self.output_height
            && !OUTPUT_HEIGHTS.contains(&height)
        {
            return Err("output height must be 1440, 1080, 720 or 480".into());
        }
        for device in [&self.microphone_device, &self.output_device]
            .into_iter()
            .flatten()
        {
            if device.is_empty() {
                return Err("a device name cannot be empty".into());
            }
        }
        validate_channels(&self.channels)?;
        self.voice.validate()?;
        if !KEYFRAME_SECONDS.contains(&self.keyframe_seconds) {
            return Err("keyframes must come every 1, 2 or 4 seconds".into());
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
    /// Set once the long-recording key has been offered to a file that predates it.
    #[serde(default)]
    pub record_key_offered: bool,
    #[serde(default = "yes")]
    pub save_sound: bool,
    /// 0 to 100.
    #[serde(default = "seventy")]
    pub save_sound_volume: u8,
    /// The sound the person chose, copied beside the settings, instead of the built-in one.
    #[serde(default)]
    pub own_save_sound: bool,
    /// Above this many GB of clips, the oldest that are not favorites go to the Recycle Bin.
    #[serde(default)]
    pub storage_limit_gb: Option<u32>,
    #[serde(default)]
    pub overlay: OverlaySettings,
    #[serde(default)]
    pub updates: UpdateSettings,
    #[serde(default)]
    pub voice_clip: VoiceClipSettings,
    /// The editor's Save as as it was last used. Studio writes it; the recorder does not use it.
    #[serde(default)]
    pub edit_choices: EditChoices,
    /// True only in a config made fresh, until Studio has set a quality for this PC and shown the first-start card.
    /// Missing in an older file means false, so people who already use Naddle never see the card.
    #[serde(default)]
    pub welcome_pending: bool,
    /// Shows the one-time note that Voice clipping is now an add-on. Missing in an older file
    /// means true; a new config has nothing to explain, so false.
    #[serde(default = "yes")]
    pub addons_note_pending: bool,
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
            record_key_offered: true,
            save_sound: true,
            save_sound_volume: seventy(),
            own_save_sound: false,
            storage_limit_gb: None,
            overlay: OverlaySettings::default(),
            updates: UpdateSettings::default(),
            voice_clip: VoiceClipSettings::default(),
            edit_choices: EditChoices::default(),
            welcome_pending: true,
            addons_note_pending: false,
        }
    }
}

/// `C:\` and the like. A network share (`\\server\share`) is not one: clips may live on a NAS.
pub(crate) fn is_drive_root(path: &Path) -> bool {
    use std::path::{Component, Prefix};
    let mut parts = path.components();
    matches!(
        parts.next(),
        Some(Component::Prefix(p)) if matches!(p.kind(), Prefix::Disk(_) | Prefix::VerbatimDisk(_))
    ) && parts.all(|part| matches!(part, Component::RootDir | Component::CurDir))
}

impl Document for V3Config {
    const SCHEMA_VERSION: u64 = 1;

    /// Offers the long-recording key once: not if the person has a recording key, or the chord is taken.
    fn upgrade(&mut self) {
        if std::mem::replace(&mut self.record_key_offered, true) {
            return;
        }
        let record = Chord::parse(RECORD_KEY).ok();
        let taken = |keys: &str| Chord::parse(keys).ok() == record;
        let has_recording = self
            .hotkeys
            .iter()
            .any(|binding| binding.action == HotkeyAction::ToggleRecording);
        let used = self.hotkeys.iter().any(|binding| taken(&binding.keys))
            || self.overlay.panel_hotkey.as_deref().is_some_and(taken);
        if !has_recording && !used {
            self.hotkeys.push(HotkeyBinding {
                keys: RECORD_KEY.into(),
                action: HotkeyAction::ToggleRecording,
            });
        }
    }

    fn validate(&self) -> Result<(), String> {
        if self.schema_version != Self::SCHEMA_VERSION {
            return Err("wrong schema version".into());
        }
        if !self.clip_root.is_absolute() {
            return Err("clip folder must be an absolute path".into());
        }
        if is_drive_root(&self.clip_root) {
            return Err("pick a folder, not a whole drive".into());
        }
        self.defaults.validate()?;
        if self.save_sound_volume > 100 {
            return Err("the save sound volume must be 0 to 100 percent".into());
        }
        if let Some(gb) = self.storage_limit_gb
            && !STORAGE_LIMIT_GB.contains(&gb)
        {
            return Err("the storage limit must be 5 to 100000 GB".into());
        }
        let mut chords = HashSet::new();
        for binding in &self.hotkeys {
            let chord = binding.chord()?;
            if !chords.insert(chord.clone()) {
                return Err(format!("two hotkeys use {chord}"));
            }
        }
        if let Some(keys) = &self.overlay.panel_hotkey {
            let chord = Chord::parse(keys)?;
            if chords.contains(&chord) {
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
        self.voice_clip.validate()?;
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn old_settings_file_loads_with_new_defaults() {
        // A settings file written before the new fields existed.
        let old = r#"{"replay_seconds":120,"frames_per_second":60,"bitrate_bits_per_second":20000000,
            "encoder":"PreferHardware","capture":"AutoGame","focus_privacy":"MaskVideoKeepMic",
            "reserve_bytes":2147483648,"microphone":true,"system_audio":true}"#;
        let loaded: RecorderSettings = serde_json::from_str(old).unwrap();
        assert_eq!(loaded, RecorderSettings::default());
        assert!(loaded.separate_audio);
        assert_eq!(loaded.music_programs, ["Spotify.exe"]);
        assert!(loaded.has_music_programs());
        // A list emptied by the person stays empty, and blank lines name nothing.
        let none = RecorderSettings {
            music_programs: vec![" ".into()],
            ..RecorderSettings::default()
        };
        assert!(!none.has_music_programs());
        let empty = RecorderSettings {
            music_programs: Vec::new(),
            ..RecorderSettings::default()
        };
        let text = serde_json::to_string(&empty).unwrap();
        assert!(
            serde_json::from_str::<RecorderSettings>(&text)
                .unwrap()
                .music_programs
                .is_empty()
        );
        assert_eq!(loaded.codec, VideoCodec::H264);
        assert!(loaded.show_cursor);
        assert_eq!(loaded.rate_control, RateControl::Variable);
        assert_eq!(
            (loaded.keyframe_seconds, loaded.voice),
            (2, VoiceSettings::default())
        );
        let text = serde_json::to_string(&loaded).unwrap();
        assert_eq!(
            serde_json::from_str::<RecorderSettings>(&text).unwrap(),
            loaded
        );
    }

    #[test]
    fn old_config_file_loads_and_advanced_settings_are_checked() {
        let old = r#"{"schema_version":1,"clip_root":"C:/Clips","defaults":{"replay_seconds":120,
            "frames_per_second":60,"bitrate_bits_per_second":20000000,"encoder":"PreferHardware",
            "capture":"AutoGame","focus_privacy":"MaskVideoKeepMic","reserve_bytes":2147483648,
            "microphone":true,"system_audio":true},"profiles":[]}"#;
        let mut config: V3Config = serde_json::from_str(old).unwrap();
        assert_eq!(config.storage_limit_gb, None);
        assert_eq!(config.overlay, OverlaySettings::default());
        assert!(config.save_sound);
        assert_eq!(config.save_sound_volume, 70);
        assert!(!config.own_save_sound);
        assert!(!config.overlay.enabled);
        assert!(config.updates.test_versions);
        assert!(!config.voice_clip.enabled);
        assert_eq!(config.edit_choices, EditChoices::default());
        assert!(config.validate().is_ok());
        for (gb, ok) in [(4, false), (5, true), (100_000, true), (100_001, false)] {
            config.storage_limit_gb = Some(gb);
            assert_eq!(config.validate().is_ok(), ok, "{gb} GB");
        }
        config.storage_limit_gb = None;
        config.save_sound_volume = 101;
        assert!(config.validate().is_err());
        config.save_sound_volume = 100;
        assert!(config.validate().is_ok());
        config.defaults.keyframe_seconds = 3;
        assert!(config.validate().is_err());
        config.defaults.keyframe_seconds = 4;
        config.defaults.voice.gain_db = 31;
        assert!(config.validate().is_err());
        config.defaults.voice.gain_db = 0;
        config.voice_clip.auto_name.max_chars = 5;
        assert!(config.validate().is_err());
    }

    #[test]
    fn the_overlay_is_filled_in_and_its_key_must_be_free() {
        let mut config = V3Config::new(std::env::temp_dir());
        config.overlay = serde_json::from_str(r#"{"enabled":true}"#).unwrap();
        assert!(config.overlay.dot && config.overlay.messages);
        assert_eq!(config.overlay.corner, crate::Corner::TopRight);
        assert_eq!(config.overlay.panel_hotkey, None);
        for (keys, ok) in [
            ("Ctrl+Shift+F7", true),
            ("shift+ctrl+f8", false),
            ("F", false),
        ] {
            config.overlay.panel_hotkey = Some(keys.into());
            assert_eq!(config.validate().is_ok(), ok, "{keys}");
        }
    }

    fn old_file(hotkeys: &str, panel: &str) -> V3Config {
        let text = format!(
            r#"{{"schema_version":1,"clip_root":"C:/Clips","profiles":[],"hotkeys":{hotkeys},
            "overlay":{{"panel_hotkey":{panel}}},"defaults":{{"replay_seconds":120,"frames_per_second":60,
            "bitrate_bits_per_second":20000000,"encoder":"PreferHardware","capture":"AutoGame",
            "focus_privacy":"MaskVideoKeepMic","reserve_bytes":2147483648,"microphone":true,
            "system_audio":true}}}}"#
        );
        let mut config: V3Config = serde_json::from_str(&text).unwrap();
        config.upgrade();
        config
    }

    fn record_keys(config: &V3Config) -> usize {
        let toggle = |binding: &&HotkeyBinding| binding.action == HotkeyAction::ToggleRecording;
        config.hotkeys.iter().filter(toggle).count()
    }

    #[test]
    fn the_record_key_is_added_once_to_an_older_file() {
        let save = r#"{"keys":"Ctrl+Shift+F8","action":{"SaveReplay":{"seconds":30}}}"#;
        let mut config = old_file(&format!("[{save}]"), "null");
        assert!(config.record_key_offered && record_keys(&config) == 1);
        assert!(config.validate().is_ok());
        // Deleted later: the flag is saved as true, so it does not come back.
        config.hotkeys.clear();
        let text = serde_json::to_string(&config).unwrap();
        let mut again: V3Config = serde_json::from_str(&text).unwrap();
        again.upgrade();
        assert_eq!(record_keys(&again), 0);
    }

    #[test]
    fn the_record_key_is_not_added_when_taken_or_when_one_exists() {
        let marker = r#"{"keys":"shift+ctrl+f11","action":"Marker"}"#;
        let config = old_file(&format!("[{marker}]"), "null");
        assert!(config.record_key_offered && record_keys(&config) == 0);
        let config = old_file("[]", r#""Ctrl+Shift+F11""#);
        assert!(config.record_key_offered && record_keys(&config) == 0);
        let own = r#"{"keys":"Alt+F5","action":"ToggleRecording"}"#;
        let config = old_file(&format!("[{own}]"), "null");
        assert_eq!(config.hotkeys.len(), 1);
    }

    #[test]
    fn channels_round_trip_and_bad_ones_are_refused() {
        let mut config = V3Config::new(std::env::temp_dir());
        config.defaults.channels = vec![AudioChannel {
            name: "Music".into(),
            source: crate::ChannelSource::Output(Some("Sonar Media".into())),
            record: true,
            in_mix: false,
            volume_percent: 80,
            delay_ms: 20,
            voice: false,
        }];
        assert!(config.validate().is_ok());
        let text = serde_json::to_string(&config).unwrap();
        assert_eq!(serde_json::from_str::<V3Config>(&text).unwrap(), config);
        config.defaults.channels[0].name = String::new();
        assert!(config.validate().is_err());
    }

    #[test]
    fn a_new_config_waits_for_the_first_start_and_an_older_file_does_not() {
        assert!(V3Config::new(PathBuf::from(r"C:\Clips")).welcome_pending);
        let mut old = serde_json::to_value(V3Config::new(PathBuf::from(r"C:\Clips"))).unwrap();
        old.as_object_mut().unwrap().remove("welcome_pending");
        let read: V3Config = serde_json::from_value(old).unwrap();
        assert!(!read.welcome_pending);
    }

    #[test]
    fn the_add_ons_note_is_pending_in_an_older_file_and_not_in_a_new_config() {
        assert!(!V3Config::new(PathBuf::from(r"C:\Clips")).addons_note_pending);
        let mut old = serde_json::to_value(V3Config::new(PathBuf::from(r"C:\Clips"))).unwrap();
        old.as_object_mut().unwrap().remove("addons_note_pending");
        let read: V3Config = serde_json::from_value(old).unwrap();
        assert!(read.addons_note_pending);
    }
}
