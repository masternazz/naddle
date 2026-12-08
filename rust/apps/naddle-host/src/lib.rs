//! The Naddle V3 recorder Host.

mod app;
mod hotkeys;
mod journal;
mod lifecycle;
mod run_history;
mod service;
mod settings_source;
mod tray_view;
mod windows_capture;

pub use app::{HostApp, HostPaths, VoiceController, VoiceFactory};
pub use journal::RecoveryJournal;
pub use lifecycle::{
    CapturePort, CaptureStart, ClipWriter, HostLifecycle, PendingSave, SessionWait,
};
pub use run_history::RunHistory;
pub use service::HostService;
pub use settings_source::{FileSettings, SettingsSource};
pub use windows_capture::WindowsCapture;
