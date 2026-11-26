//! Windows APIs behind the interfaces the Host uses.

pub mod audio;
mod capability;
pub mod capture;
mod com;
mod encoder;
mod foreground;
mod free_space;
mod hotkeys;
pub mod media_foundation;
mod mp4;
mod nv12;
mod recorder;
mod screen;
mod software;
mod tray;
mod video;
pub mod wasapi;

pub use capability::CapabilityError;
pub use foreground::foreground;
pub use free_space::free_bytes;
pub use hotkeys::Hotkey;
pub use recorder::{Recorder, RecorderOptions, Started};
pub use screen::SourceHandle;
pub use tray::{Shell, ShellEvent, TrayAction};
