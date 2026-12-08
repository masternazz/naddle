//! The only recorder state that leaves the Host. No capture targets, samples or device IDs.

use serde::{Deserialize, Serialize};
use std::path::PathBuf;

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

/// The recorder asking Studio to show a clip: a click on its "Clip saved" message. Studio acts on
/// an `id` it has not seen. `path` is `None` when that clip is gone: Studio shows the Library.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct ShowClip {
    pub id: u64,
    pub path: Option<PathBuf>,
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
    /// The newest request to show a clip; Studio remembers the last id it handled.
    #[serde(default)]
    pub show_clip: Option<ShowClip>,
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_status_from_before_show_clip_still_reads() {
        let old = r#"{"phase":"Buffering","buffered_seconds":30,"capture_mode":"AutoGame",
            "active_profile":null,"storage":{"free_bytes":null,"reserve_bytes":0},
            "channels":[],"revision":1,"detail":null}"#;
        let status: HostStatus = serde_json::from_str(old).unwrap();
        assert_eq!(status.show_clip, None);
    }
}
