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

/// Largest width or height accepted from a file; a hostile file could claim billions of pixels.
pub(crate) const MAX_PICTURE_SIDE: u32 = 16_384;

/// Unpacks `MF_MT_FRAME_SIZE` (width in the high 32 bits, height in the low) and refuses 0 and
/// anything above `MAX_PICTURE_SIDE`.
pub(crate) fn frame_size(packed: u64) -> Result<(u32, u32), CapabilityError> {
    let (width, height) = ((packed >> 32) as u32, packed as u32);
    if (1..=MAX_PICTURE_SIDE).contains(&width) && (1..=MAX_PICTURE_SIDE).contains(&height) {
        Ok((width, height))
    } else {
        Err(CapabilityError(format!(
            "the clip's picture size {width}x{height} is not usable"
        )))
    }
}

#[cfg(test)]
mod tests {
    use super::frame_size;

    #[test]
    fn hostile_picture_sizes_are_refused() {
        assert_eq!(frame_size(1920 << 32 | 1080).unwrap(), (1920, 1080));
        assert_eq!(frame_size(16_384 << 32 | 16_384).unwrap(), (16_384, 16_384));
        for packed in [
            0,
            1920 << 32,
            1080,
            16_385 << 32 | 100,
            100 << 32 | 16_385,
            u64::MAX,
        ] {
            assert!(frame_size(packed).is_err(), "{packed:#x}");
        }
    }
}
