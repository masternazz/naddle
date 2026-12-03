//! Platform-independent Naddle V3 types and policies.

mod assembler;
mod auto_game;
mod catalog;
mod config;
mod error;
mod library;
mod privacy;
mod profile;
mod replay;
mod status;
mod storage;
mod storage_policy;
mod v2_import;

pub use assembler::{Assembler, AudioFrame, FRAME_SAMPLES, SAMPLE_RATE, Track};
pub use auto_game::{GameWindow, Settle, has_profile, is_game};
pub use catalog::{Catalog, CatalogError, ClipRecord};
pub use config::{CaptureMode, EncoderChoice, FocusPrivacy, RecorderSettings, V3Config};
pub use error::StoreError;
pub use library::{ClipFile, Favorites, clip_inside, clip_key, restore, scan, trash, unused_path};
pub use privacy::{AudioRouteSet, PrivacyOutput, PrivacyTimeline, ReplayClock, VideoOutput};
pub use profile::{
    EffectiveProfile, ExecutableIdentity, GameProfile, Matcher, Overrides, resolve_profile,
};
pub use replay::{AudioPacket, ClipJob, ReplayBuffer, ReplayError, VideoFrame};
pub use status::{AudioRoute, CaptureKind, HostStatus, RecorderPhase, StorageHealth};
pub use storage::{Document, LocalStore};
pub use storage_policy::{StorageDecision, decide_storage};
pub use v2_import::{V2Import, import_v2};

pub const PRODUCT_GENERATION: u32 = 3;
pub const PRODUCT_NAME: &str = "Naddle";
