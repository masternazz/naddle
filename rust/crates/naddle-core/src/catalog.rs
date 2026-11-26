use crate::Document;
use serde::{Deserialize, Serialize};
use std::collections::{BTreeSet, HashSet};
use std::path::PathBuf;

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct ClipRecord {
    pub id: String,
    pub path: PathBuf,
    pub game: String,
    pub created_unix_ms: u64,
    pub duration_ms: u64,
    pub favorite: bool,
    pub tags: BTreeSet<String>,
    pub trashed: bool,
}

impl ClipRecord {
    pub fn new(
        id: &str,
        path: PathBuf,
        game: &str,
        created_unix_ms: u64,
        duration_ms: u64,
    ) -> Self {
        Self {
            id: id.into(),
            path,
            game: game.into(),
            created_unix_ms,
            duration_ms,
            favorite: false,
            tags: BTreeSet::new(),
            trashed: false,
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum CatalogError {
    DuplicateId,
    NotFound,
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct Catalog {
    pub schema_version: u64,
    clips: Vec<ClipRecord>,
}

impl Default for Catalog {
    fn default() -> Self {
        Self {
            schema_version: Self::SCHEMA_VERSION,
            clips: Vec::new(),
        }
    }
}

impl Catalog {
    pub fn clips(&self) -> &[ClipRecord] {
        &self.clips
    }

    pub fn get(&self, id: &str) -> Option<&ClipRecord> {
        self.clips.iter().find(|clip| clip.id == id)
    }

    pub fn add(&mut self, clip: ClipRecord) -> Result<(), CatalogError> {
        if self.get(&clip.id).is_some() {
            return Err(CatalogError::DuplicateId);
        }
        self.clips.push(clip);
        Ok(())
    }

    pub fn set_favorite(&mut self, id: &str, favorite: bool) -> Result<(), CatalogError> {
        self.edit(id, |clip| clip.favorite = favorite)
    }

    pub fn set_tags(
        &mut self,
        id: &str,
        tags: impl IntoIterator<Item = String>,
    ) -> Result<(), CatalogError> {
        self.edit(id, |clip| clip.tags = tags.into_iter().collect())
    }

    /// Records the trash state only. Moving the file belongs to the Host.
    pub fn set_trashed(&mut self, id: &str, trashed: bool) -> Result<(), CatalogError> {
        self.edit(id, |clip| clip.trashed = trashed)
    }

    fn edit(&mut self, id: &str, change: impl FnOnce(&mut ClipRecord)) -> Result<(), CatalogError> {
        let clip = self
            .clips
            .iter_mut()
            .find(|clip| clip.id == id)
            .ok_or(CatalogError::NotFound)?;
        change(clip);
        Ok(())
    }
}

impl Document for Catalog {
    const SCHEMA_VERSION: u64 = 1;

    fn validate(&self) -> Result<(), String> {
        if self.schema_version != Self::SCHEMA_VERSION {
            return Err("wrong schema version".into());
        }
        let mut ids = HashSet::new();
        if self.clips.iter().all(|clip| ids.insert(&clip.id)) {
            Ok(())
        } else {
            Err("two clips share an identifier".into())
        }
    }
}
