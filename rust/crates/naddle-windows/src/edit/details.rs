//! What the editor needs to know about a clip before it opens.

use super::{Source, seconds_to_ticks};
use crate::CapabilityError;
use crate::media_foundation::MediaFoundation;
use naddle_core::ClipTrack;
use std::io::{Read, Seek, SeekFrom};
use std::path::Path;
use windows::Win32::Media::MediaFoundation::IMFSample;

#[derive(Clone, Debug, PartialEq)]
pub struct ClipDetails {
    pub seconds: f64,
    /// Where the picture can be cut without encoding it again.
    pub keyframes: Vec<f64>,
    pub has_mix: bool,
    pub tracks: Vec<ClipTrack>,
}

/// Keyframe times (in 100 ns) and where the picture ends.
type Found = (Vec<i64>, i64);

fn duration(sample: &IMFSample) -> i64 {
    // SAFETY: the sample was just returned by the reader.
    unsafe { sample.GetSampleDuration().unwrap_or(0) }
}

/// Finds the keyframes by asking the file for each one, from the last backwards, so a two hour
/// session is not read through. Only the last stretch is read, for the end. `None` when the
/// file does not answer the way this needs (no length, a seek that lands on something other
/// than a keyframe): the caller reads it all then.
pub(super) fn by_seeking(source: &Source) -> Result<Option<Found>, CapabilityError> {
    let Some(length) = source.duration() else {
        return Ok(None);
    };
    source.seek(seconds_to_ticks(length) - 1)?;
    let Some((mut at, sample)) = source.read(source.video)? else {
        return Ok(None);
    };
    if !source.stands_alone(&sample)? {
        return Ok(None);
    }
    let mut end = at + duration(&sample);
    while let Some((time, sample)) = source.read(source.video)? {
        end = end.max(time + duration(&sample));
    }
    let mut found = vec![at];
    while at > 0 {
        source.seek(at - 1)?;
        let Some((time, sample)) = source.read(source.video)? else {
            return Ok(None);
        };
        if time >= at {
            // Nothing before this one.
            break;
        }
        if !source.stands_alone(&sample)? {
            return Ok(None);
        }
        found.push(time);
        at = time;
    }
    found.reverse();
    Ok(Some((found, end)))
}

/// Whether the file is written in fragments, as a recorded session is: it has a `moof` box at the
/// top level. Seeking there finds fragments, not keyframes, and can skip some.
pub(super) fn is_fragmented(clip: &Path) -> std::io::Result<bool> {
    let mut file = std::fs::File::open(clip)?;
    let mut header = [0u8; 16];
    while file.read_exact(&mut header).is_ok() {
        if &header[4..8] == b"moof" {
            return Ok(true);
        }
        let short = u32::from_be_bytes([header[0], header[1], header[2], header[3]]);
        let size = match short {
            // The last box, up to the end of the file.
            0 => return Ok(false),
            1 => header[8..].iter().fold(0, |n, &b| n << 8 | u64::from(b)),
            size => u64::from(size),
        };
        let Some(rest) = size.checked_sub(8).and_then(|n| i64::try_from(n).ok()) else {
            return Ok(false);
        };
        file.seek(SeekFrom::Current(rest - 8))?;
    }
    Ok(false)
}

/// Reads through the whole picture once, without decoding it.
fn by_scanning(source: &Source) -> Result<Found, CapabilityError> {
    let (mut keyframes, mut end) = (Vec::new(), 0i64);
    while let Some((time, sample)) = source.read(source.video)? {
        if source.stands_alone(&sample)? {
            keyframes.push(time);
        }
        end = end.max(time + duration(&sample));
    }
    Ok((keyframes, end))
}

fn details(clip: &Path, seek: bool) -> Result<ClipDetails, CapabilityError> {
    let open = || -> Result<Source, CapabilityError> {
        let source = Source::open(clip)?;
        source.select(&[source.video], true)?;
        Ok(source)
    };
    let source = open()?;
    let found = if seek { by_seeking(&source)? } else { None };
    let (keyframes, end) = match found {
        Some(found) => found,
        // A fresh reader, so the answer is the same whether or not seeking was tried first.
        None if seek => by_scanning(&open()?)?,
        None => by_scanning(&source)?,
    };
    Ok(ClipDetails {
        seconds: end as f64 / 1e7,
        keyframes: keyframes.into_iter().map(|t| t as f64 / 1e7).collect(),
        has_mix: source.has_mix,
        tracks: source.tracks.clone(),
    })
}

pub fn clip_details(clip: &Path) -> Result<ClipDetails, CapabilityError> {
    let _started = MediaFoundation::start()?;
    details(clip, !is_fragmented(clip)?)
}

/// The same answer found by reading everything: what the seeking is checked against.
#[cfg(test)]
pub(super) fn clip_details_by_scanning(clip: &Path) -> Result<ClipDetails, CapabilityError> {
    let _started = MediaFoundation::start()?;
    details(clip, false)
}
