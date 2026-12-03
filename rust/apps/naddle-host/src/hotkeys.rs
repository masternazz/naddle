use naddle_core::{HostStatus, HotkeyAction};
use naddle_ipc::HostCommand;

/// The command a hotkey or tray item sends to the Host.
pub(crate) fn command(action: &HotkeyAction, status: &HostStatus) -> HostCommand {
    match *action {
        HotkeyAction::SaveReplay { seconds } => HostCommand::SaveReplay { seconds },
        HotkeyAction::PauseResume => HostCommand::SetPaused {
            paused: !status.paused,
        },
        HotkeyAction::Marker => HostCommand::AddMarker,
        HotkeyAction::ToggleRecording if status.recording_seconds.is_some() => {
            HostCommand::StopRecording
        }
        HotkeyAction::ToggleRecording => HostCommand::StartRecording,
    }
}
