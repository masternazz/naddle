//! One serialised entry point for Studio, hotkeys and the tray.

use crate::{HostLifecycle, hotkeys};
use naddle_core::{HostStatus, HotkeyAction};
use naddle_ipc::{HostCommand, HostHandler, ReplyCode};
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Mutex, MutexGuard};

pub struct HostService {
    lifecycle: Mutex<HostLifecycle>,
    /// Clips being written now.
    saving: AtomicUsize,
}

/// Counts one clip as being written until dropped, also if writing panics.
struct Saving<'a>(&'a AtomicUsize);

impl Drop for Saving<'_> {
    fn drop(&mut self) {
        self.0.fetch_sub(1, Ordering::SeqCst);
    }
}

impl HostService {
    pub fn new(lifecycle: HostLifecycle) -> Self {
        Self {
            lifecycle: Mutex::new(lifecycle),
            saving: AtomicUsize::new(0),
        }
    }

    /// Whether a clip is being written, by a hotkey, the tray or Studio.
    pub fn is_saving(&self) -> bool {
        self.saving.load(Ordering::SeqCst) > 0
    }

    pub fn lifecycle(&self) -> MutexGuard<'_, HostLifecycle> {
        self.lifecycle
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
}

impl HostHandler for HostService {
    fn status(&self) -> HostStatus {
        self.status_now()
    }

    fn execute(&self, command: &HostCommand) -> ReplyCode {
        if let HostCommand::SaveReplay { seconds } = *command {
            self.saving.fetch_add(1, Ordering::SeqCst);
            let _saving = Saving(&self.saving);
            let pending = self.lifecycle().begin_save(seconds);
            return match pending {
                Ok(pending) => {
                    // Writing happens unlocked, so status and hotkeys keep answering.
                    let (partial, written) = pending.write();
                    let code = self.lifecycle().finish_save(&partial, written);
                    if code == ReplyCode::Ok {
                        // The thumbnail is a convenience: a failure never fails the save.
                        let _ = naddle_windows::write_thumbnail(&partial.with_extension(""));
                    }
                    code
                }
                Err(code) => code,
            };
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
