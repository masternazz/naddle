//! The Naddle V3 recorder Host.

mod app;
mod hotkeys;
mod journal;
mod lifecycle;
mod run_history;
mod service;
mod settings_source;
mod tray_view;
mod voice_child;
mod windows_capture;

#[doc(hidden)]
pub use app::apply_voice_clip;
pub use app::{HostApp, HostPaths, VoiceController, VoiceFactory, VoiceProgram};
pub use journal::RecoveryJournal;
pub use lifecycle::{
    CapturePort, CaptureStart, ClipWriter, HostLifecycle, PendingSave, SessionWait,
};
pub use run_history::RunHistory;
pub use service::HostService;
pub use settings_source::{FileSettings, SettingsSource};
#[doc(hidden)]
pub use voice_child::Restarts;
pub use voice_child::{NOT_INSTALLED, OTHER_VERSION};
pub use windows_capture::WindowsCapture;
