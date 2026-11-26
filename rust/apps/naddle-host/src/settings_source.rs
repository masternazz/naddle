use naddle_core::{LocalStore, StoreError, V3Config};
use std::io::ErrorKind;
use std::path::PathBuf;

pub trait SettingsSource: Send {
    fn load(&self) -> Result<V3Config, StoreError>;
}

/// The settings document on disk. A missing file means defaults.
pub struct FileSettings {
    pub path: PathBuf,
    pub default_clip_root: PathBuf,
}

impl SettingsSource for FileSettings {
    fn load(&self) -> Result<V3Config, StoreError> {
        match LocalStore::load(&self.path) {
            Err(StoreError::Io(error)) if error.kind() == ErrorKind::NotFound => {
                Ok(V3Config::new(self.default_clip_root.clone()))
            }
            result => result,
        }
    }
}
