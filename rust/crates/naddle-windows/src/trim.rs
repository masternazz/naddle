//! Cuts a range out of a clip without encoding it again.

use crate::CapabilityError;
use crate::encoder::ticks;
use crate::media_foundation::MediaFoundation;
use std::path::Path;
use std::time::Duration;
use windows::Win32::Media::MediaFoundation::*;
use windows::core::HSTRING;

/// Copies `start..end` of `source` into the new file `target`. The cut begins at the last
/// keyframe at or before `start`, because video cannot start anywhere else without re-encoding.
/// Returns that cut: time `cut` of the source is time zero of the new file.
/// The clip is read twice, once to find the cut and once to write, so only one sample is held
/// in memory at a time.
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
    let (cut, has_video) = find_cut(source, start, end)?;
    if !has_video {
        return Err(CapabilityError("that range holds no video".into()));
    }

    let Source { reader, types, .. } = open(source)?;
    let writer = create_writer(target, &types)?;
    read_until_end(&reader, types.len(), end, |stream, time, sample| {
        if time < cut {
            return Ok(());
        }
        // SAFETY: the sample and writer are live on this thread for the duration of the call.
        unsafe {
            sample.SetSampleTime(time - cut)?;
            writer.WriteSample(stream as u32, &sample)?;
        }
        Ok(())
    })?;
    // SAFETY: the writer was started above and is finished exactly once.
    unsafe { writer.Finalize()? };
    Ok(Duration::from_nanos(cut as u64 * 100))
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

/// The time of the last video keyframe at or before `start`, and whether any video falls in the
/// range. Only the first pass uses this, so it keeps nothing but two numbers.
fn find_cut(source: &Path, start: i64, end: i64) -> Result<(i64, bool), CapabilityError> {
    let Source {
        reader,
        types,
        video,
    } = open(source)?;
    let mut cut = 0i64;
    let mut last_video: Option<i64> = None;
    read_until_end(&reader, types.len(), end, |stream, time, sample| {
        if stream != video {
            return Ok(());
        }
        // SAFETY: the sample is live for the duration of the call.
        let keyframe = unsafe {
            sample
                .GetUINT32(&MFSampleExtension_CleanPoint)
                .is_ok_and(|v| v != 0)
        };
        if keyframe && time <= start {
            cut = time;
        }
        last_video = Some(last_video.map_or(time, |last| last.max(time)));
        Ok(())
    })?;
    Ok((cut, last_video.is_some_and(|time| time >= cut)))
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

/// Reads samples in file order and hands each to `visit`. A stream is dropped once it passes
/// `end` or runs out; samples at or after `end` are never passed on.
fn read_until_end(
    reader: &IMFSourceReader,
    streams: usize,
    end: i64,
    mut visit: impl FnMut(usize, i64, IMFSample) -> Result<(), CapabilityError>,
) -> Result<(), CapabilityError> {
    let mut finished = vec![false; streams];
    while finished.iter().any(|done| !done) {
        let mut stream = 0;
        let mut flags = 0;
        let mut sample = None;
        // SAFETY: every output pointer is a valid local that outlives the call.
        unsafe {
            reader.ReadSample(
                MF_SOURCE_READER_ANY_STREAM.0 as u32,
                0,
                Some(&mut stream),
                Some(&mut flags),
                None,
                Some(&mut sample),
            )?;
        }
        let stream = stream as usize;
        if flags & MF_SOURCE_READERF_ERROR.0 as u32 != 0 {
            return Err(CapabilityError("the clip could not be read".into()));
        }
        if let Some(sample) = sample {
            // SAFETY: the sample was just returned by the reader.
            let time = unsafe { sample.GetSampleTime()? };
            if time >= end {
                finished[stream] = true;
                // SAFETY: the stream index came from the reader.
                unsafe { reader.SetStreamSelection(stream as u32, false)? };
            } else {
                visit(stream, time, sample)?;
            }
        }
        if flags & MF_SOURCE_READERF_ENDOFSTREAM.0 as u32 != 0 {
            finished[stream] = true;
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::trim_clip;
    use crate::test_clip::write_synthetic_clip;
    use std::fs;
    use std::time::Duration;

    #[test]
    fn a_range_is_copied_out_and_a_bad_range_is_refused() {
        let folder = std::env::temp_dir().join(format!("naddle-v3-trim-{}", std::process::id()));
        let _ = fs::remove_dir_all(&folder);
        fs::create_dir_all(&folder).unwrap();
        let source = folder.join("clip.mp4");
        if write_synthetic_clip(&source) {
            let target = folder.join("trimmed.mp4");
            trim_clip(
                &source,
                &target,
                Duration::from_secs(1),
                Duration::from_secs(2),
            )
            .unwrap();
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
