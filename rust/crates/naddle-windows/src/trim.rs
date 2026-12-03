//! Cuts a range out of a clip without encoding it again.

use crate::CapabilityError;
use crate::encoder::ticks;
use crate::media_foundation::MediaFoundation;
use std::path::Path;
use std::time::Duration;
use windows::Win32::Media::MediaFoundation::*;
use windows::Win32::System::Com::StructuredStorage::PROPVARIANT;
use windows::core::{GUID, HSTRING};

/// Copies `start..end` of `source` into the new file `target`. The cut begins at the last
/// keyframe at or before `start`, because video cannot start anywhere else without re-encoding.
/// Returns that cut: time `cut` of the source is time zero of the new file.
/// Only the range is read, so a short piece of a long recording is quick.
pub fn trim_clip(
    source: &Path,
    target: &Path,
    start: Duration,
    end: Duration,
) -> Result<Duration, CapabilityError> {
    if end <= start {
        return Err(CapabilityError("the end must be after the start".into()));
    }
    if target.exists() {
        return Err(CapabilityError("the new file already exists".into()));
    }
    let _started = MediaFoundation::start()?;
    let (start, end) = (ticks(start), ticks(end));
    let Source {
        reader,
        types,
        video,
    } = open(source)?;
    // SAFETY: a seek with a valid position on this thread's reader. It lands on the keyframe at
    // or before the position.
    unsafe { reader.SetCurrentPosition(&GUID::zeroed(), &PROPVARIANT::from(start))? };
    // The next sample of each stream, so that they are written in time order.
    let mut waiting = Vec::new();
    for stream in 0..types.len() {
        waiting.push(next(&reader, stream, end)?);
    }
    let cut = waiting[video]
        .as_ref()
        .map(|(time, _)| *time)
        .ok_or_else(|| CapabilityError("that range holds no video".into()))?;

    let writer = create_writer(target, &types)?;
    while let Some(stream) = earliest(&waiting) {
        let following = next(&reader, stream, end)?;
        let Some((time, sample)) = std::mem::replace(&mut waiting[stream], following) else {
            break;
        };
        // Sound may begin a moment before the picture it was found with.
        if time < cut {
            continue;
        }
        // SAFETY: the sample and writer are live on this thread for the duration of the call.
        unsafe {
            sample.SetSampleTime(time - cut)?;
            writer.WriteSample(stream as u32, &sample)?;
        }
    }
    // SAFETY: the writer was started above and is finished exactly once.
    unsafe { writer.Finalize()? };
    Ok(Duration::from_nanos(cut as u64 * 100))
}

type Timed = Option<(i64, IMFSample)>;

/// The stream whose waiting sample comes first, or `None` when every stream is done.
fn earliest(waiting: &[Timed]) -> Option<usize> {
    waiting
        .iter()
        .enumerate()
        .filter_map(|(stream, sample)| Some((sample.as_ref()?.0, stream)))
        .min()
        .map(|(_, stream)| stream)
}

struct Source {
    reader: IMFSourceReader,
    types: Vec<IMFMediaType>,
    video: usize,
}

/// Opens the clip and asks for its stored types, so the samples stay compressed.
fn open(source: &Path) -> Result<Source, CapabilityError> {
    // SAFETY: the reader lives on this thread; the calls take only valid local pointers.
    unsafe {
        let reader = MFCreateSourceReaderFromURL(&HSTRING::from(source), None)?;
        // Only the first picture and sound streams are selected at first.
        reader.SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS.0 as u32, true)?;
        let mut types: Vec<IMFMediaType> = Vec::new();
        while let Ok(kind) = reader.GetNativeMediaType(types.len() as u32, 0) {
            // Asking for the stored type hands back compressed samples.
            reader.SetCurrentMediaType(types.len() as u32, None, &kind)?;
            types.push(kind);
        }
        let video = types
            .iter()
            .position(|kind| {
                kind.GetGUID(&MF_MT_MAJOR_TYPE)
                    .is_ok_and(|major| major == MFMediaType_Video)
            })
            .ok_or_else(|| CapabilityError("the clip has no video".into()))?;
        Ok(Source {
            reader,
            types,
            video,
        })
    }
}

fn create_writer(target: &Path, types: &[IMFMediaType]) -> Result<IMFSinkWriter, CapabilityError> {
    // SAFETY: the writer is created and configured on this thread with valid local pointers.
    unsafe {
        let writer = MFCreateSinkWriterFromURL(&HSTRING::from(target), None, None)?;
        // Streams are numbered in the order they are added, as the samples are read.
        for kind in types {
            let stream = writer.AddStream(kind)?;
            writer.SetInputMediaType(stream, kind, None)?;
        }
        writer.BeginWriting()?;
        Ok(writer)
    }
}

/// The next sample of one stream and its time, or `None` at `end` or the end of the file.
fn next(reader: &IMFSourceReader, stream: usize, end: i64) -> Result<Timed, CapabilityError> {
    loop {
        let mut flags = 0;
        let mut sample = None;
        // SAFETY: every output pointer is a valid local that outlives the call.
        unsafe {
            reader.ReadSample(
                stream as u32,
                0,
                None,
                Some(&mut flags),
                None,
                Some(&mut sample),
            )?;
        }
        if flags & MF_SOURCE_READERF_ERROR.0 as u32 != 0 {
            return Err(CapabilityError("the clip could not be read".into()));
        }
        if let Some(sample) = sample {
            // SAFETY: the sample was just returned by the reader.
            let time = unsafe { sample.GetSampleTime()? };
            return Ok((time < end).then_some((time, sample)));
        }
        if flags & MF_SOURCE_READERF_ENDOFSTREAM.0 as u32 != 0 {
            return Ok(None);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::{MediaFoundation, next, open, trim_clip};
    use crate::test_clip::write_synthetic_clip;
    use std::fs;
    use std::time::Duration;

    /// How many samples each stream of a file holds.
    fn samples(path: &std::path::Path) -> Vec<usize> {
        let _media = MediaFoundation::start().unwrap();
        let source = open(path).unwrap();
        (0..source.types.len())
            .map(|stream| {
                std::iter::from_fn(|| next(&source.reader, stream, i64::MAX).unwrap()).count()
            })
            .collect()
    }

    #[test]
    fn a_range_is_copied_out_and_a_bad_range_is_refused() {
        let folder = std::env::temp_dir().join(format!("naddle-v3-trim-{}", std::process::id()));
        let _ = fs::remove_dir_all(&folder);
        fs::create_dir_all(&folder).unwrap();
        let source = folder.join("clip.mp4");
        if write_synthetic_clip(&source) {
            let target = folder.join("trimmed.mp4");
            let cut = trim_clip(
                &source,
                &target,
                Duration::from_secs(1),
                Duration::from_secs(2),
            )
            .unwrap();
            assert!(cut <= Duration::from_secs(1), "cut at {cut:?}");
            // Picture, the mix and both routes are all still there, with sound in each.
            let (before, after) = (samples(&source), samples(&target));
            assert_eq!(before.len(), 4);
            assert_eq!(after.len(), 4);
            assert!(after.iter().all(|&count| count > 10), "{after:?}");
            assert!(
                after.iter().zip(&before).all(|(a, b)| a < b),
                "{after:?} of {before:?}"
            );
            let whole = fs::metadata(&source).unwrap().len();
            let part = fs::metadata(&target).unwrap().len();
            assert!(part > 0 && part < whole, "{part} of {whole} bytes");
            assert!(
                trim_clip(
                    &source,
                    &folder.join("backwards.mp4"),
                    Duration::from_secs(2),
                    Duration::from_secs(1)
                )
                .is_err()
            );
            assert!(
                trim_clip(
                    &source,
                    &target,
                    Duration::from_secs(1),
                    Duration::from_secs(2)
                )
                .is_err()
            );
        }
        let _ = fs::remove_dir_all(&folder);
    }
}
