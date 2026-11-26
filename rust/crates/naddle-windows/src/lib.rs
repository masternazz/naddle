//! Windows APIs behind the interfaces the Host uses.

mod hotkeys;
mod tray;

pub use hotkeys::Hotkey;
pub use tray::{Shell, ShellEvent, TrayAction};
