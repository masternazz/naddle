use std::fmt;

/// Why Windows could not answer a capability question.
#[derive(Debug)]
pub struct CapabilityError(pub String);

impl fmt::Display for CapabilityError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.0)
    }
}

impl std::error::Error for CapabilityError {}

impl From<windows::core::Error> for CapabilityError {
    fn from(error: windows::core::Error) -> Self {
        Self(error.to_string())
    }
}

impl From<std::io::Error> for CapabilityError {
    fn from(error: std::io::Error) -> Self {
        Self(error.to_string())
    }
}
