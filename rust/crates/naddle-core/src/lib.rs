//! Platform-independent Naddle V3 types and policies.

mod catalog;
mod config;
mod error;
mod profile;
mod status;
mod storage;

pub use catalog::{Catalog, CatalogError, ClipRecord};
pub use config::{CaptureMode, EncoderChoice, FocusPrivacy, RecorderSettings, V3Config};
pub use error::StoreError;
pub use profile::{
    EffectiveProfile, ExecutableIdentity, GameProfile, Matcher, Overrides, resolve_profile,
};
pub use status::{AudioRoute, CaptureKind, HostStatus, RecorderPhase, StorageHealth};
pub use storage::{Document, LocalStore};

pub const PRODUCT_GENERATION: u32 = 3;
pub const PRODUCT_NAME: &str = "Naddle";
