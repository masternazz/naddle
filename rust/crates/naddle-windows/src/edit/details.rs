//! What the editor needs to know about a clip before it opens.

use super::Source;
use crate::CapabilityError;
use crate::media_foundation::MediaFoundation;
use naddle_core::ClipTrack;
use std::path::Path;
use windows::Win32::Media::MediaFoundation::MFSampleExtension_CleanPoint;

#[derive(Clone, Debug, PartialEq)]
pub struct ClipDetails {
    pub seconds: f64,
    /// Where the picture can be cut without encoding it again.
    pub keyframes: Vec<f64>,
    pub has_mix: bool,
    pub tracks: Vec<ClipTrack>,
}

/// Reads through the picture once, without decoding it.
pub fn clip_details(clip: &Path) -> Result<ClipDetails, CapabilityError> {
    let _started = MediaFoundation::start()?;
    let source = Source::open(clip)?;
    source.select(&[source.video], true)?;
    let (mut keyframes, mut end) = (Vec::new(), 0i64);
    while let Some((time, sample)) = source.read(source.video)? {
        // SAFETY: the sample was just returned by the reader.
        let (clean, duration) = unsafe {
            (
                sample.GetUINT32(&MFSampleExtension_CleanPoint).unwrap_or(0) == 1,
                sample.GetSampleDuration().unwrap_or(0),
            )
        };
        if clean {
            keyframes.push(time as f64 / 1e7);
        }
        end = end.max(time + duration);
    }
    Ok(ClipDetails {
        seconds: end as f64 / 1e7,
        keyframes,
        has_mix: source.has_mix,
        tracks: source.tracks.clone(),
    })
}
