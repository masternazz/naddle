use std::fmt;
use std::path::PathBuf;

#[derive(Debug)]
pub enum StoreError {
    Io(std::io::Error),
    /// Unreadable content. The file was moved aside, never deleted.
    Corrupt {
        quarantined: PathBuf,
        reason: String,
    },
    /// Written by a different Naddle version. The file is left as it is.
    UnsupportedVersion(u64),
    /// The document breaks a rule and was not written.
    Invalid(String),
}

impl fmt::Display for StoreError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Io(error) => write!(f, "file access failed: {error}"),
            Self::Corrupt {
                quarantined,
                reason,
            } => write!(
                f,
                "unreadable file moved to {}: {reason}",
                quarantined.display()
            ),
            Self::UnsupportedVersion(version) => {
                write!(f, "unsupported schema version {version}")
            }
            Self::Invalid(reason) => write!(f, "invalid document: {reason}"),
        }
    }
}

impl std::error::Error for StoreError {}

impl From<std::io::Error> for StoreError {
    fn from(error: std::io::Error) -> Self {
        Self::Io(error)
    }
}
