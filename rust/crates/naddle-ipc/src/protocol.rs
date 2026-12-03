use naddle_core::HostStatus;
use serde::{Deserialize, Serialize};

pub const PROTOCOL_VERSION: u32 = 1;

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum HostCommand {
    GetStatus,
    SaveReplay {
        seconds: u32,
    },
    SetPaused {
        paused: bool,
    },
    AddMarker,
    /// Records the whole session to one file, beside the replay.
    StartRecording,
    StopRecording,
    ReloadConfiguration {
        revision: u64,
    },
}

#[derive(Serialize, Deserialize)]
pub(crate) struct Request {
    pub version: u32,
    pub token: String,
    pub command: HostCommand,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum ReplyCode {
    Ok,
    Unauthenticated,
    Malformed,
    UnsupportedVersion,
    StaleRevision,
    /// The Host understood the command and will not carry it out.
    Rejected,
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct Reply {
    pub version: u32,
    pub code: ReplyCode,
    /// Present only for authenticated requests that succeeded.
    pub status: Option<HostStatus>,
}

impl Reply {
    pub(crate) fn refused(code: ReplyCode) -> Self {
        Self {
            version: PROTOCOL_VERSION,
            code,
            status: None,
        }
    }
}
