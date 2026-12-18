//! Platform-independent Naddle V3 types and policies.

pub mod addons;
mod assembler;
mod audio_plan;
mod auto_game;
mod buffer_plan;
mod catalog;
mod channels;
mod config;
mod edit;
mod error;
mod hotkey;
mod library;
mod overlay;
mod payload;
mod privacy;
mod profile;
mod quality;
mod replay;
mod share;
mod status;
mod storage;
mod storage_limit;
mod storage_policy;
mod update;
mod v2_import;
mod voice;
mod voice_clip;

pub use assembler::{
    Assembler, AudioFrame, ChannelMix, FRAME_SAMPLES, SAMPLE_RATE, Track, time_of,
};
pub use audio_plan::{
    AudioPlan, AudioSource, PlannedChannel, ProcessEntry, plan_audio, stamp_is_sane, voice_root,
};
pub use auto_game::{GameWindow, Settle, has_profile, is_game, rank};
pub use buffer_plan::{BufferKind, BufferPlan, plan_buffer};
pub use catalog::{Catalog, CatalogError, ClipRecord};
pub use channels::{
    AudioChannel, ChannelId, ChannelSource, MAX_CHANNELS, faded_level, level_of_peak,
    validate_channels,
};
pub use config::{
    BufferStorage, CaptureMode, EncoderChoice, FocusPrivacy, KEYFRAME_SECONDS, OUTPUT_HEIGHTS,
    RateControl, RecorderSettings, STORAGE_LIMIT_GB, V3Config, VideoCodec, parse_window_value,
    window_value,
};
pub use edit::{
    EditChoices, EditOutput, EditRequest, KeepRange, MIN_PART, Shape, TrackEdit,
    align_to_keyframes, check_preview, edited_tracks, join_touching, keeps_sound, move_markers,
    track_layout,
};
pub use error::StoreError;
pub use hotkey::{Chord, HotkeyAction, HotkeyBinding, RECORD_KEY, default_hotkeys};
pub use library::{
    ClipFile, ClipInfo, ClipTrack, Favorites, clip_inside, clip_key, marker_path, read_info,
    remember_length, rename_clip, restore, scan, thumbnail_at, thumbnail_is_current,
    thumbnail_path, trash, unused_path, write_info,
};
pub use overlay::{Corner, OverlaySettings};
pub use payload::{DiskStore, Payload};
pub use privacy::{ChannelSet, PrivacyOutput, PrivacyTimeline, ReplayClock, VideoOutput};
pub use profile::{
    EffectiveProfile, ExecutableIdentity, GameProfile, HeightOverride, Matcher, Overrides,
    resolve_profile,
};
pub use quality::{PcFacts, QualityPreset, estimated_bytes, recommend};
pub use replay::{AudioPacket, ClipJob, ReplayBuffer, ReplayError, VideoFrame};
pub use share::{ShareQuality, share_crop, share_quality, share_size};
pub use status::{CaptureKind, ChannelStatus, HostStatus, RecorderPhase, ShowClip, StorageHealth};
pub use storage::{Document, LocalStore};
pub use storage_limit::{Recycled, clips_to_recycle, empty_trash, enforce_storage_limit};
pub use storage_policy::{StorageDecision, decide_storage};
pub use update::{
    Asset, RELEASES_URL, Release, SUMS_FILE, UpdateSettings, Version, WebAddress, expected_sha256,
    newest_release, parse_releases, release_for, web_address,
};
pub use v2_import::{V2Import, import_v2};
pub use voice::{Downmix, VoiceChain, VoiceSettings, gate_for_floor};
pub use voice_clip::{
    AUTO_NAME_CHARS, AUTO_NAME_TIMEOUT_SECONDS, AutoNameSession, PendingAutoNames,
    VOICE_CLIP_SECONDS, VoiceAutoNameSettings, VoiceClipPhrase, VoiceClipSettings, VoiceGrammars,
    default_voice_phrases, match_trigger_phrase, normalize_phrase, sanitize_clip_label,
    voice_listener_was_stable, voice_retry_delay,
};

pub const PRODUCT_GENERATION: u32 = 3;
pub const PRODUCT_NAME: &str = "Naddle";
