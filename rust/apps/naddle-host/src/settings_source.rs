use naddle_core::{Favorites, LocalStore, StoreError, V3Config};
use std::io::ErrorKind;
use std::path::PathBuf;

pub trait SettingsSource: Send {
    fn load(&self) -> Result<V3Config, StoreError>;
    /// The clips the user marked as favorites; `None` when the list exists but cannot be read.
    fn favorites(&self) -> Option<Favorites> {
        Some(Favorites::default())
    }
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

    /// Studio keeps the list beside the settings. Without a list there are no favorites; a list
    /// that cannot be read protects nothing, so the caller must not go on without it.
    fn favorites(&self) -> Option<Favorites> {
        match LocalStore::load(&self.path.with_file_name("favorites.json")) {
            Ok(list) => Some(list),
            Err(StoreError::Io(error)) if error.kind() == ErrorKind::NotFound => {
                Some(Favorites::default())
            }
            Err(_) => None,
        }
    }
}
