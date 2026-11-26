//! One serialised entry point for Studio, hotkeys and the tray.

use crate::{HostLifecycle, HotkeyAction};
use naddle_core::HostStatus;
use naddle_ipc::{HostCommand, HostHandler, ReplyCode};
use std::sync::{Mutex, MutexGuard};

// ponytail: one lock, held while a clip saves. The capture adapters move saving to a worker.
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

    pub fn perform(&self, action: HotkeyAction) -> ReplyCode {
        let command = action.command(&self.status_now());
        self.execute(&command)
    }
}

impl HostHandler for HostService {
    fn status(&self) -> HostStatus {
        self.status_now()
    }

    fn execute(&self, command: &HostCommand) -> ReplyCode {
        let mut host = self.lifecycle();
        match *command {
            HostCommand::GetStatus => ReplyCode::Ok,
            HostCommand::SaveReplay { seconds } => host.save_replay(seconds),
            HostCommand::SetPaused { paused } => host.set_paused(paused),
            HostCommand::AddMarker => host.add_marker(),
            HostCommand::ReloadConfiguration { revision } => host.reload(revision),
        }
    }
}
