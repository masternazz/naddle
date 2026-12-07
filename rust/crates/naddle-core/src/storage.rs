//! Versioned JSON documents with validated, atomic replacement.

use crate::StoreError;
use serde::{Serialize, de::DeserializeOwned};
use std::ffi::OsString;
use std::fs;
use std::io::Write;
use std::path::{Path, PathBuf};

pub trait Document: Serialize + DeserializeOwned {
    const SCHEMA_VERSION: u64;
    fn validate(&self) -> Result<(), String>;
    /// Fills in what an older file lacks, in memory only; the file changes when it is next saved.
    fn upgrade(&mut self) {}
}

pub struct LocalStore;

enum Rejected {
    Version(u64),
    Content(String),
}

fn parse<T: Document>(bytes: &[u8]) -> Result<T, Rejected> {
    let content = |error: serde_json::Error| Rejected::Content(error.to_string());
    let value: serde_json::Value = serde_json::from_slice(bytes).map_err(content)?;
    let version = value
        .get("schema_version")
        .and_then(serde_json::Value::as_u64)
        .ok_or_else(|| Rejected::Content("schema_version is missing".into()))?;
    if version != T::SCHEMA_VERSION {
        return Err(Rejected::Version(version));
    }
    let mut document: T = serde_json::from_value(value).map_err(content)?;
    document.upgrade();
    document.validate().map_err(Rejected::Content)?;
    Ok(document)
}

pub(crate) fn sibling(path: &Path, suffix: &str) -> PathBuf {
    let mut name = OsString::from(path.as_os_str());
    name.push(suffix);
    PathBuf::from(name)
}

impl LocalStore {
    pub fn load<T: Document>(path: &Path) -> Result<T, StoreError> {
        match parse(&fs::read(path)?) {
            Ok(document) => Ok(document),
            Err(Rejected::Version(version)) => Err(StoreError::UnsupportedVersion(version)),
            Err(Rejected::Content(reason)) => {
                let quarantined = (1u32..)
                    .map(|n| sibling(path, &format!(".corrupt-{n}")))
                    .find(|candidate| !candidate.exists())
                    .expect("an unused quarantine name exists");
                fs::rename(path, &quarantined)?;
                Err(StoreError::Corrupt {
                    quarantined,
                    reason,
                })
            }
        }
    }

    /// Replaces `path`, keeping the previous valid document as `<path>.bak`.
    pub fn save_atomic<T: Document>(path: &Path, document: &T) -> Result<(), StoreError> {
        document.validate().map_err(StoreError::Invalid)?;
        let bytes = serde_json::to_vec_pretty(document)
            .map_err(|error| StoreError::Invalid(error.to_string()))?;
        match fs::read(path) {
            Ok(current) => match parse::<T>(&current) {
                Ok(_) => {
                    fs::copy(path, sibling(path, ".bak"))?;
                }
                Err(Rejected::Version(version)) => {
                    return Err(StoreError::UnsupportedVersion(version));
                }
                // An unreadable current file must not overwrite a good backup.
                Err(Rejected::Content(_)) => {}
            },
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => {}
            Err(error) => return Err(error.into()),
        }
        if let Some(parent) = path.parent() {
            fs::create_dir_all(parent)?;
        }
        let temporary = sibling(path, &format!(".tmp-{}", std::process::id()));
        let written = fs::File::create(&temporary)
            .and_then(|mut file| file.write_all(&bytes).and_then(|()| file.sync_all()))
            .and_then(|()| fs::rename(&temporary, path));
        if written.is_err() {
            let _ = fs::remove_file(&temporary);
        }
        Ok(written?)
    }
}
