//! Windows APIs behind the interfaces the Host uses.

mod aac;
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
mod time;
mod tray;
mod trim;
mod usage;
mod video;
mod wait;
pub mod wasapi;

pub use capability::CapabilityError;
pub use foreground::{foreground, window_owner};
pub use free_space::free_bytes;
pub use hotkeys::Hotkey;
pub use recorder::{Clip, Recorder, RecorderOptions, Started, Stats};
pub use screen::SourceHandle;
pub use time::local_timestamp;
pub use tray::{Notifier, Shell, ShellEvent, TrayAction};
pub use trim::trim_clip;
pub use usage::{Usage, process_usage};
