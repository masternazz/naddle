//! The Naddle V3 recorder Host.

mod app;
mod hotkeys;
mod journal;
mod lifecycle;
mod service;
mod settings_source;
mod windows_capture;

pub use app::{HostApp, HostPaths};
pub use hotkeys::{HotkeyAction, default_hotkeys};
pub use journal::RecoveryJournal;
pub use lifecycle::{CapturePort, CaptureStart, ClipWriter, HostLifecycle, PendingSave};
pub use service::HostService;
pub use settings_source::{FileSettings, SettingsSource};
pub use windows_capture::WindowsCapture;
