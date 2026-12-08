//! The only recorder state that leaves the Host. No capture targets, samples or device IDs.

use serde::{Deserialize, Serialize};

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum RecorderPhase {
    Idle,
    WaitingForGame,
    Buffering,
    /// Paused by the user. The buffer keeps what it already holds.
    Paused,
    Saving,
    PrivacyMasking,
    StoragePaused,
    Faulted,
}

/// The capture mode without its window or display identifier.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum CaptureKind {
    AutoGame,
    Window,
    Display,
}

/// One sound channel as the app shows it.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct ChannelStatus {
    pub name: String,
    pub record: bool,
    /// 0 is -60 dBFS or quieter, 100 is full scale.
    pub level_percent: u8,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct StorageHealth {
    /// `None` when free space cannot be read.
    pub free_bytes: Option<u64>,
    pub reserve_bytes: u64,
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct HostStatus {
    pub phase: RecorderPhase,
    /// The user's own choice, which holds even while another phase is shown.
    #[serde(default)]
    pub paused: bool,
    /// How much replay a save could return right now.
    pub buffered_seconds: u32,
    pub capture_mode: CaptureKind,
    pub active_profile: Option<String>,
    pub storage: StorageHealth,
    pub channels: Vec<ChannelStatus>,
    /// Configuration revision; it only increases.
    pub revision: u64,
    pub detail: Option<String>,
    /// Chords another program already holds, as their text.
    #[serde(default)]
    pub unavailable_hotkeys: Vec<String>,
    /// How long the session recording has run; `None` when none is running.
    #[serde(default)]
    pub recording_seconds: Option<u32>,
    /// Why opt-in voice clipping is not running, if it failed to start or encountered an error.
    #[serde(default)]
    pub voice_clip_error: Option<String>,
}
