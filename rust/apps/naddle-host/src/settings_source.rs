use naddle_core::{Favorites, LocalStore, StoreError, V3Config};
use std::io::ErrorKind;
use std::path::PathBuf;

pub trait SettingsSource: Send {
    fn load(&self) -> Result<V3Config, StoreError>;
    fn save(&self, config: &V3Config) -> Result<(), StoreError>;
    /// What to start with after `load` found damaged settings and moved them aside.
    fn restore(&self) -> Result<V3Config, StoreError> {
        self.load()
    }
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

    /// The same way Studio saves them.
    fn save(&self, config: &V3Config) -> Result<(), StoreError> {
        LocalStore::save_atomic(&self.path, config)
    }

    /// The settings before the last change, put back so that Studio shows the same ones; without
    /// them, the defaults.
    fn restore(&self) -> Result<V3Config, StoreError> {
        if let Ok(before) =
            LocalStore::load::<V3Config>(&self.path.with_file_name("config.json.bak"))
        {
            LocalStore::save_atomic(&self.path, &before)?;
        }
        self.load()
    }

    /// Studio keeps the list beside the settings. A list that cannot be read protects nothing, so
    /// the caller must not go on without it.
    fn favorites(&self) -> Option<Favorites> {
        Favorites::load(&self.path.with_file_name("favorites.json")).ok()
    }
}
