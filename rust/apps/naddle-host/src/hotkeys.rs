use naddle_core::{HostStatus, RecorderPhase};
use naddle_ipc::HostCommand;
use naddle_windows::Hotkey;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum HotkeyAction {
    Save(u32),
    TogglePause,
    Marker,
}

impl HotkeyAction {
    pub fn command(self, status: &HostStatus) -> HostCommand {
        match self {
            Self::Save(seconds) => HostCommand::SaveReplay { seconds },
            Self::TogglePause => HostCommand::SetPaused {
                paused: status.phase != RecorderPhase::Paused,
            },
            Self::Marker => HostCommand::AddMarker,
        }
    }
}

/// Ctrl+Shift+F8, F9 and F10, as in V2.
pub fn default_hotkeys() -> [(Hotkey, HotkeyAction); 3] {
    [
        (Hotkey::ctrl_shift_function(8), HotkeyAction::Save(30)),
        (Hotkey::ctrl_shift_function(9), HotkeyAction::Save(60)),
        (Hotkey::ctrl_shift_function(10), HotkeyAction::Save(120)),
    ]
}
