use naddle_core::{HostStatus, HotkeyAction, RecorderPhase};
use naddle_ipc::HostCommand;

/// The command a hotkey or tray item sends to the Host.
pub(crate) fn command(action: &HotkeyAction, status: &HostStatus) -> HostCommand {
    match *action {
        HotkeyAction::SaveReplay { seconds } => HostCommand::SaveReplay { seconds },
        // After a fault it asks the Host to try again, like the button in the app.
        HotkeyAction::PauseResume => HostCommand::SetPaused {
            paused: !status.paused && status.phase != RecorderPhase::Faulted,
        },
        HotkeyAction::Marker => HostCommand::AddMarker,
        HotkeyAction::ToggleRecording if status.recording_seconds.is_some() => {
            HostCommand::StopRecording
        }
        HotkeyAction::ToggleRecording => HostCommand::StartRecording,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::app::tests::status;

    #[test]
    fn pause_toggles_and_after_a_fault_tries_again() {
        let sent = |phase, paused| {
            let mut status = status(phase, None);
            status.paused = paused;
            command(&HotkeyAction::PauseResume, &status)
        };
        let set = |paused| HostCommand::SetPaused { paused };
        assert_eq!(sent(RecorderPhase::Buffering, false), set(true));
        assert_eq!(sent(RecorderPhase::Paused, true), set(false));
        assert_eq!(sent(RecorderPhase::Faulted, false), set(false));
    }
}
