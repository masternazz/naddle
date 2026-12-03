//! Platform-independent Naddle V3 types and policies.

mod assembler;
mod audio_plan;
mod auto_game;
mod buffer_plan;
mod catalog;
mod config;
mod error;
mod hotkey;
mod library;
mod payload;
mod privacy;
mod profile;
mod quality;
mod replay;
mod status;
mod storage;
mod storage_policy;
mod v2_import;
mod voice;

pub use assembler::{Assembler, AudioFrame, FRAME_SAMPLES, SAMPLE_RATE, Track};
pub use audio_plan::{AudioPlan, AudioSource, ProcessEntry, plan_audio, stamp_is_sane, voice_root};
pub use auto_game::{GameWindow, Settle, has_profile, is_game};
pub use buffer_plan::{BufferKind, BufferPlan, plan_buffer};
pub use catalog::{Catalog, CatalogError, ClipRecord};
pub use config::{
    BufferStorage, CaptureMode, EncoderChoice, FocusPrivacy, OUTPUT_HEIGHTS, RecorderSettings,
    V3Config, VideoCodec, parse_window_value, window_value,
};
pub use error::StoreError;
pub use hotkey::{Chord, HotkeyAction, HotkeyBinding, default_hotkeys};
pub use library::{
    ClipFile, Favorites, clip_inside, clip_key, marker_path, markers_after_trim, read_markers,
    restore, scan, thumbnail_is_current, thumbnail_path, trash, unused_path, write_markers,
};
pub use payload::{DiskStore, Payload};
pub use privacy::{AudioRouteSet, PrivacyOutput, PrivacyTimeline, ReplayClock, VideoOutput};
pub use profile::{
    EffectiveProfile, ExecutableIdentity, GameProfile, HeightOverride, Matcher, Overrides,
    resolve_profile,
};
pub use quality::{PcFacts, QualityPreset, estimated_bytes, recommend};
pub use replay::{AudioPacket, ClipJob, ReplayBuffer, ReplayError, VideoFrame};
pub use status::{AudioRoute, CaptureKind, HostStatus, RecorderPhase, StorageHealth};
pub use storage::{Document, LocalStore};
pub use storage_policy::{StorageDecision, decide_storage};
pub use v2_import::{V2Import, import_v2};
pub use voice::{VoiceChain, VoiceSettings, gate_for_floor};

pub const PRODUCT_GENERATION: u32 = 3;
pub const PRODUCT_NAME: &str = "Naddle";
