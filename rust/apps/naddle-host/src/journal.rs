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

    pub fn complete(&mut self, partial: &Path) -> Result<(), StoreError> {
        self.pending.partials.retain(|entry| entry != partial);
        self.save()
    }

    /// Renames leftover `.partial` files to `.incomplete` and returns their new paths. Nothing is
    /// deleted, and any other file is left alone whatever the journal says.
    pub fn recover(&mut self) -> Result<Vec<PathBuf>, StoreError> {
        let mut moved = Vec::new();
        let mut unresolved = Vec::new();
        for partial in std::mem::take(&mut self.pending.partials) {
            if partial.extension() != Some(OsStr::new("partial")) || !partial.is_file() {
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
        self.save()?;
        Ok(moved)
    }

    fn save(&self) -> Result<(), StoreError> {
        LocalStore::save_atomic(&self.path, &self.pending)
    }
}

fn empty() -> Pending {
    Pending {
        schema_version: Pending::SCHEMA_VERSION,
        partials: Vec::new(),
    }
}
