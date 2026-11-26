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
// ponytail: the kept samples are held in memory; stream them if clips grow past a few gigabytes.
pub fn trim_clip(
    source: &Path,
    target: &Path,
    start: Duration,
    end: Duration,
) -> Result<(), CapabilityError> {
    if end <= start {
        return Err(CapabilityError("the end must be after the start".into()));
    }
    if target.exists() {
        return Err(CapabilityError("the new file already exists".into()));
    }
    let _started = MediaFoundation::start()?;
    // SAFETY: the reader and writer live on this thread; every output pointer is a valid local.
    unsafe {
        let reader = MFCreateSourceReaderFromURL(&HSTRING::from(source), None)?;
        let mut types = Vec::new();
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

        let mut samples = Vec::new();
        let mut finished = vec![false; types.len()];
        let mut cut = 0i64;
        while finished.iter().any(|done| !done) {
            let mut stream = 0;
            let mut flags = 0;
            let mut sample = None;
            reader.ReadSample(
                MF_SOURCE_READER_ANY_STREAM.0 as u32,
                0,
                Some(&mut stream),
                Some(&mut flags),
                None,
                Some(&mut sample),
            )?;
            let stream = stream as usize;
            if flags & MF_SOURCE_READERF_ERROR.0 as u32 != 0 {
                return Err(CapabilityError("the clip could not be read".into()));
            }
            if let Some(sample) = sample {
                let time = sample.GetSampleTime()?;
                if time >= ticks(end) {
                    finished[stream] = true;
                    reader.SetStreamSelection(stream as u32, false)?;
                } else {
                    let keyframe = stream == video
                        && sample
                            .GetUINT32(&MFSampleExtension_CleanPoint)
                            .is_ok_and(|v| v != 0);
                    if keyframe && time <= ticks(start) {
                        cut = time;
                    }
                    samples.push((time, stream, sample));
                }
            }
            if flags & MF_SOURCE_READERF_ENDOFSTREAM.0 as u32 != 0 {
                finished[stream] = true;
            }
        }
        samples.retain(|&(time, _, _)| time >= cut);
        samples.sort_by_key(|&(time, stream, _)| (time, stream));
        if !samples.iter().any(|&(_, stream, _)| stream == video) {
            return Err(CapabilityError("that range holds no video".into()));
        }

        let writer = MFCreateSinkWriterFromURL(&HSTRING::from(target), None, None)?;
        let mut streams = Vec::new();
        for kind in &types {
            let index = writer.AddStream(kind)?;
            writer.SetInputMediaType(index, kind, None)?;
            streams.push(index);
        }
        writer.BeginWriting()?;
        for (time, stream, sample) in samples {
            sample.SetSampleTime(time - cut)?;
            writer.WriteSample(streams[stream], &sample)?;
        }
        writer.Finalize()?;
    }
    Ok(())
}
