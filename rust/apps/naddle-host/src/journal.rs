//! Remembers every file that may be half written, so a crash can be cleaned up safely.

use naddle_core::{Document, LocalStore, StoreError};
use serde::{Deserialize, Serialize};
use std::ffi::OsStr;
use std::fs;
use std::path::{Path, PathBuf};

#[derive(Serialize, Deserialize)]
struct Pending {
    schema_version: u64,
    partials: Vec<PathBuf>,
    /// The partials that are session recordings, which a crash must keep.
    #[serde(default)]
    sessions: Vec<PathBuf>,
}

impl Document for Pending {
    const SCHEMA_VERSION: u64 = 1;

    fn validate(&self) -> Result<(), String> {
        Ok(())
    }
}

pub struct RecoveryJournal {
    path: PathBuf,
    pending: Pending,
}

impl RecoveryJournal {
    pub fn open(path: &Path) -> Result<Self, StoreError> {
        let pending = match LocalStore::load::<Pending>(path) {
            Ok(pending) => pending,
            Err(StoreError::Io(error)) if error.kind() == std::io::ErrorKind::NotFound => empty(),
            // The damaged journal has been moved aside; recording must still be possible.
            Err(StoreError::Corrupt { .. }) => empty(),
            Err(error) => return Err(error),
        };
        Ok(Self {
            path: path.into(),
            pending,
        })
    }

    /// Call before creating `partial`. The entry is on disk when this returns.
    pub fn begin(&mut self, partial: &Path) -> Result<(), StoreError> {
        self.pending.partials.push(partial.into());
        self.save()
    }

    /// Like `begin`, for a session recording: after a crash its file is kept as a video.
    pub fn begin_session(&mut self, partial: &Path) -> Result<(), StoreError> {
        self.pending.sessions.push(partial.into());
        self.begin(partial)
    }

    pub fn complete(&mut self, partial: &Path) -> Result<(), StoreError> {
        self.pending.partials.retain(|entry| entry != partial);
        self.pending.sessions.retain(|entry| entry != partial);
        self.save()
    }

    /// Renames leftover `.partial` files to `.incomplete` and returns their new paths. A leftover
    /// session recording is instead made a playable `.mp4` (it is fragmented, so it holds all but
    /// its last moments), or removed if it is empty. Nothing else is deleted, and
    /// any other file is left alone whatever the journal says.
    pub fn recover(&mut self) -> Result<Vec<PathBuf>, StoreError> {
        let mut moved = Vec::new();
        let mut unresolved = Vec::new();
        for partial in std::mem::take(&mut self.pending.partials) {
            if partial.extension() != Some(OsStr::new("partial")) || !partial.is_file() {
                continue;
            }
            if self.pending.sessions.contains(&partial) {
                match keep_session(&partial) {
                    Ok(kept) => moved.extend(kept),
                    Err(()) => unresolved.push(partial),
                }
                continue;
            }
            let mut name = partial.clone().into_os_string();
            name.push(".incomplete");
            let target = PathBuf::from(name);
            if !target.exists() && fs::rename(&partial, &target).is_ok() {
                moved.push(target);
            } else {
                unresolved.push(partial);
            }
        }
        self.pending.partials = unresolved;
        self.pending
            .sessions
            .retain(|s| self.pending.partials.contains(s));
        self.save()?;
        Ok(moved)
    }

    fn save(&self) -> Result<(), StoreError> {
        LocalStore::save_atomic(&self.path, &self.pending)
    }
}

/// Names a crashed session's file as its video. `Ok(None)` means it was empty and was removed; `Err` means it could not be moved yet.
fn keep_session(partial: &Path) -> Result<Option<PathBuf>, ()> {
    if partial.metadata().is_ok_and(|file| file.len() == 0) {
        let _ = fs::remove_file(partial);
        return Ok(None);
    }
    let mut target = partial.with_extension("");
    if target.exists() {
        target.set_extension("recovered.mp4");
    }
    fs::rename(partial, &target).map_err(|_| ())?;
    // Windows may otherwise read only its beginning. A failure leaves the file as it was.
    let _ = naddle_windows::index_recording(&target);
    // Kept whether or not a picture can be made of it: this PC may lack the decoder.
    let recording = naddle_core::ClipInfo {
        session: true,
        ..naddle_core::ClipInfo::default()
    };
    let _ = naddle_core::write_info(&target, &recording);
    let _ = naddle_windows::write_thumbnail(&target);
    Ok(Some(target))
}

fn empty() -> Pending {
    Pending {
        schema_version: Pending::SCHEMA_VERSION,
        partials: Vec::new(),
        sessions: Vec::new(),
    }
}
