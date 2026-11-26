//! Windows APIs behind the interfaces the Host uses.

mod capability;
pub mod capture;
mod free_space;
mod hotkeys;
pub mod media_foundation;
mod tray;
pub mod wasapi;

pub use capability::CapabilityError;
pub use free_space::free_bytes;
pub use hotkeys::Hotkey;
pub use tray::{Shell, ShellEvent, TrayAction};
