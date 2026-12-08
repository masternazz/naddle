//! One serialised entry point for Studio, hotkeys and the tray.

use crate::{HostLifecycle, hotkeys};
use naddle_core::{HostStatus, HotkeyAction};
use naddle_ipc::{HostCommand, HostHandler, ReplyCode};
use std::path::PathBuf;
use std::sync::{Mutex, MutexGuard};

pub struct HostService(Mutex<HostLifecycle>);

impl HostService {
    pub fn new(lifecycle: HostLifecycle) -> Self {
        Self(Mutex::new(lifecycle))
    }

    pub fn lifecycle(&self) -> MutexGuard<'_, HostLifecycle> {
        self.0
            .lock()
            .unwrap_or_else(|poisoned| poisoned.into_inner())
    }

    pub fn status_now(&self) -> HostStatus {
        self.lifecycle().status()
    }

    pub fn perform(&self, action: &HotkeyAction) -> ReplyCode {
        let command = hotkeys::command(action, &self.status_now());
        self.execute(&command)
    }

    /// Saves the last `seconds`. `accepted` runs once the clip is frozen, before the slow write,
    /// and not at all when there is nothing to save.
    pub fn save(&self, seconds: u32, accepted: impl FnOnce()) -> ReplyCode {
        self.save_returning_path(seconds, accepted).0
    }

    /// Saves the last `seconds` and returns the finished `.mp4` path on success.
    pub fn save_returning_path(
        &self,
        seconds: u32,
        accepted: impl FnOnce(),
    ) -> (ReplyCode, Option<PathBuf>) {
        let pending = self.lifecycle().begin_save(seconds);
        match pending {
            Ok(pending) => {
                let finished = pending.finished_path();
                accepted();
                // Writing happens unlocked, so status and hotkeys keep answering.
                let (partial, written) = pending.write();
                let code = self.lifecycle().finish_save(&partial, written);
                if code == ReplyCode::Ok {
                    // The thumbnail is a convenience: a failure never fails the save.
                    let _ = naddle_windows::write_thumbnail(&finished);
                    (code, Some(finished))
                } else {
                    (code, None)
                }
            }
            Err(code) => (code, None),
        }
    }
}

impl HostHandler for HostService {
    fn status(&self) -> HostStatus {
        self.status_now()
    }

    fn execute(&self, command: &HostCommand) -> ReplyCode {
        if let HostCommand::SaveReplay { seconds } = *command {
            return self.save(seconds, || {});
        }
        let mut host = self.lifecycle();
        match *command {
            HostCommand::GetStatus => ReplyCode::Ok,
            HostCommand::SaveReplay { .. } => unreachable!("handled above"),
            HostCommand::SetPaused { paused } => host.set_paused(paused),
            HostCommand::AddMarker => host.add_marker(),
            HostCommand::StartRecording => host.start_recording(),
            HostCommand::StopRecording => host.stop_recording(),
            HostCommand::ReloadConfiguration { revision } => host.reload(revision),
        }
    }
}
