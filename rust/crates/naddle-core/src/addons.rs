//! Add-ons: programs downloaded on request and started by the recorder.

use crate::VoiceClipSettings;
use serde::{Deserialize, Serialize};

/// Voice clipping's program, beside `naddle-host.exe`, and its asset name on GitHub.
pub const VOICE_PROGRAM: &str = "naddle-voice.exe";

/// The first line the recorder writes to the voice program: what to listen for, and with which microphone.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct VoiceStart {
    pub settings: VoiceClipSettings,
    pub microphone_device: Option<String>,
}

/// What the recorder writes after `VoiceStart`, one JSON object per line.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(tag = "request", rename_all = "snake_case")]
pub enum VoiceRequest {
    /// The save for trigger `id` failed, so its name is not wanted.
    CancelNaming { id: u64 },
}

/// What the voice program writes, one JSON object per line: the listener's events.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(tag = "event", rename_all = "snake_case")]
pub enum VoiceLine {
    Triggered {
        id: u64,
        phrase: String,
        seconds: u32,
        auto_name: bool,
    },
    Named {
        id: u64,
        label: Option<String>,
    },
    Listening {
        note: Option<String>,
    },
    Error {
        message: String,
    },
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn lines_are_one_json_object_each_way() {
        let line = VoiceLine::Triggered {
            id: 7,
            phrase: "clip that".into(),
            seconds: 30,
            auto_name: true,
        };
        let text = serde_json::to_string(&line).unwrap();
        assert!(!text.contains('\n'));
        assert_eq!(
            text,
            r#"{"event":"triggered","id":7,"phrase":"clip that","seconds":30,"auto_name":true}"#
        );
        assert_eq!(serde_json::from_str::<VoiceLine>(&text).unwrap(), line);
        let request = serde_json::to_string(&VoiceRequest::CancelNaming { id: 7 }).unwrap();
        assert_eq!(request, r#"{"request":"cancel_naming","id":7}"#);
    }

    #[test]
    fn the_start_line_carries_the_settings() {
        let start = VoiceStart {
            settings: VoiceClipSettings::default(),
            microphone_device: Some("mic".into()),
        };
        let text = serde_json::to_string(&start).unwrap();
        assert_eq!(serde_json::from_str::<VoiceStart>(&text).unwrap(), start);
    }
}
