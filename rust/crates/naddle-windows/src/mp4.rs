//! Writes a frozen clip to MP4. Video is stored as already encoded; audio is encoded to AAC.

use crate::CapabilityError;
use crate::encoder::{VideoFormat, ticks, video_type};
use crate::media_foundation::MediaFoundation;
use naddle_core::{AudioRoute, ClipJob, continuous_audio, mix_pcm};
use std::path::Path;
use std::time::Duration;
use windows::Win32::Media::MediaFoundation::*;
use windows::core::HSTRING;

pub const SAMPLE_RATE: u32 = 48_000;
pub const CHANNELS: u32 = 2;
/// 16-bit samples.
pub const BLOCK_BYTES: u32 = CHANNELS * 2;
const PCM_BYTES_PER_SECOND: u32 = SAMPLE_RATE * BLOCK_BYTES;
const AAC_BYTES_PER_SECOND: u32 = 24_000;
/// Audio is handed to the writer in tenths of a second.
const CHUNK_BYTES: usize = (PCM_BYTES_PER_SECOND / 10) as usize;

fn audio_type(aac: bool) -> Result<IMFMediaType, CapabilityError> {
    // SAFETY: a new media type, filled with plain attribute values.
    unsafe {
        let kind = MFCreateMediaType()?;
        kind.SetGUID(&MF_MT_MAJOR_TYPE, &MFMediaType_Audio)?;
        let subtype = if aac {
            MFAudioFormat_AAC
        } else {
            MFAudioFormat_PCM
        };
        kind.SetGUID(&MF_MT_SUBTYPE, &subtype)?;
        kind.SetUINT32(&MF_MT_AUDIO_BITS_PER_SAMPLE, 16)?;
        kind.SetUINT32(&MF_MT_AUDIO_SAMPLES_PER_SECOND, SAMPLE_RATE)?;
        kind.SetUINT32(&MF_MT_AUDIO_NUM_CHANNELS, CHANNELS)?;
        let bytes = if aac {
            AAC_BYTES_PER_SECOND
        } else {
            PCM_BYTES_PER_SECOND
        };
        kind.SetUINT32(&MF_MT_AUDIO_AVG_BYTES_PER_SECOND, bytes)?;
        if !aac {
            kind.SetUINT32(&MF_MT_AUDIO_BLOCK_ALIGNMENT, BLOCK_BYTES)?;
        }
        Ok(kind)
    }
}

fn sample(data: &[u8], time: Duration, duration: Duration) -> Result<IMFSample, CapabilityError> {
    // SAFETY: the buffer is created with room for `data` and written only while locked.
    unsafe {
        let buffer = MFCreateMemoryBuffer(data.len() as u32)?;
        let mut start = std::ptr::null_mut();
        buffer.Lock(&mut start, None, None)?;
        std::ptr::copy_nonoverlapping(data.as_ptr(), start, data.len());
        buffer.Unlock()?;
        buffer.SetCurrentLength(data.len() as u32)?;
        let sample = MFCreateSample()?;
        sample.AddBuffer(&buffer)?;
        sample.SetSampleTime(ticks(time))?;
        sample.SetSampleDuration(ticks(duration))?;
        Ok(sample)
    }
}

/// Writes `job` to `path`, whatever its extension. With several audio routes the first track is
/// their mix, which is the one ordinary players use; each route follows on its own track.
pub fn write_mp4(
    path: &Path,
    format: &VideoFormat,
    job: &ClipJob,
    routes: &[AudioRoute],
) -> Result<(), CapabilityError> {
    let _started = MediaFoundation::start()?;
    let end = job.video.last().map_or(Duration::ZERO, |f| {
        (f.start + f.duration).saturating_sub(job.zero)
    });
    let end_bytes = (end.as_nanos() * u128::from(PCM_BYTES_PER_SECOND) / 1_000_000_000) as usize
        / BLOCK_BYTES as usize
        * BLOCK_BYTES as usize;
    let mut tracks: Vec<Vec<u8>> = routes
        .iter()
        .map(|&route| {
            continuous_audio(
                &job.audio,
                route,
                job.zero,
                PCM_BYTES_PER_SECOND,
                BLOCK_BYTES as usize,
            )
        })
        .filter(|pcm| !pcm.is_empty())
        // Every track must reach the end of the picture. The writer waits for a lagging stream,
        // and Windows delivers nothing while the computer is silent.
        .map(|mut pcm| {
            pcm.resize(end_bytes, 0);
            pcm
        })
        .collect();
    if tracks.len() > 1 {
        tracks.insert(0, mix_pcm(&tracks));
    }
    // SAFETY: the writer is configured before BeginWriting and used only on this thread.
    unsafe {
        let mut attributes = None;
        MFCreateAttributes(&mut attributes, 2)?;
        let attributes = attributes.ok_or_else(|| CapabilityError("no attributes".into()))?;
        // The path ends in `.partial`, so the container cannot be inferred from it.
        attributes.SetGUID(&MF_TRANSCODE_CONTAINERTYPE, &MFTranscodeContainerType_MPEG4)?;
        // A file is written as fast as the disk allows; there is no live source to pace.
        attributes.SetUINT32(&MF_SINK_WRITER_DISABLE_THROTTLING, 1)?;
        let writer = MFCreateSinkWriterFromURL(&HSTRING::from(path), None, &attributes)?;
        let video = video_type(&MFVideoFormat_H264, format)?;
        let video_stream = writer.AddStream(&video)?;
        writer.SetInputMediaType(video_stream, &video, None)?;
        let mut audio_streams = Vec::new();
        for _ in &tracks {
            let stream = writer.AddStream(&audio_type(true)?)?;
            writer.SetInputMediaType(stream, &audio_type(false)?, None)?;
            audio_streams.push(stream);
        }
        writer.BeginWriting()?;

        let mut written = vec![0usize; tracks.len()];
        // Interleaved by time, so the writer never has to hold a whole stream back.
        let mut write_audio_until = |limit: Duration| -> Result<(), CapabilityError> {
            for (index, pcm) in tracks.iter().enumerate() {
                while written[index] < pcm.len() {
                    let offset = written[index];
                    let time = Duration::from_nanos(
                        offset as u64 * 1_000_000_000 / u64::from(PCM_BYTES_PER_SECOND),
                    );
                    if time >= limit {
                        break;
                    }
                    let chunk = &pcm[offset..pcm.len().min(offset + CHUNK_BYTES)];
                    let length = Duration::from_nanos(
                        chunk.len() as u64 * 1_000_000_000 / u64::from(PCM_BYTES_PER_SECOND),
                    );
                    writer.WriteSample(audio_streams[index], &sample(chunk, time, length)?)?;
                    written[index] += chunk.len();
                }
            }
            Ok(())
        };
        for frame in &job.video {
            let time = frame.start - job.zero;
            write_audio_until(time)?;
            let picture = sample(&frame.data, time, frame.duration)?;
            picture.SetUINT32(&MFSampleExtension_CleanPoint, u32::from(frame.keyframe))?;
            writer.WriteSample(video_stream, &picture)?;
        }
        // Sound after the last picture is cut off with it.
        write_audio_until(end)?;
        writer.Finalize()?;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::write_mp4;
    use crate::encoder::VideoFormat;
    use crate::media_foundation::MediaFoundation;
    use crate::software::SoftwareEncoder;
    use crate::video::{create_device, create_texture};
    use naddle_core::{AudioPacket, AudioRoute, ClipJob, VideoFrame};
    use std::sync::Arc;
    use std::sync::mpsc;
    use std::time::Duration;
    use windows::Win32::Graphics::Dxgi::Common::DXGI_FORMAT_B8G8R8A8_UNORM;

    const FRAME: Duration = Duration::from_micros(33_333);

    /// Twenty seconds of black video, encoded for real.
    fn video() -> Option<(VideoFormat, Vec<Arc<VideoFrame>>)> {
        let (device, context) = create_device().ok()?;
        let format = VideoFormat {
            width: 320,
            height: 240,
            frames_per_second: 30,
            bits_per_second: 4_000_000,
            sequence_header: Vec::new(),
        };
        let mut encoder = SoftwareEncoder::new(&device, &context, (320, 240), format).ok()?;
        let picture = create_texture(&device, 320, 240, DXGI_FORMAT_B8G8R8A8_UNORM).ok()?;
        let mut encoded = Vec::new();
        for index in 0..600u32 {
            encoder
                .submit(Some(&picture), FRAME * index, FRAME)
                .unwrap();
        }
        encoder.poll(&mut encoded);
        let frames = encoded
            .into_iter()
            .map(|frame| {
                Arc::new(VideoFrame {
                    start: frame.time,
                    duration: FRAME,
                    keyframe: frame.keyframe,
                    data: frame.data,
                })
            })
            .collect();
        Some((encoder.format().unwrap(), frames))
    }

    #[test]
    fn a_sound_track_that_stops_early_does_not_stall_the_writer() {
        let (done, finished) = mpsc::channel();
        std::thread::spawn(move || {
            let _media = MediaFoundation::start().unwrap();
            let Some((format, video)) = video() else {
                // No Direct3D device or encoder on this machine.
                let _ = done.send(Ok(()));
                return;
            };
            // The computer was silent after the first second; the microphone was not.
            let packet = |route, index: u64| {
                Arc::new(AudioPacket {
                    route,
                    start: Duration::from_millis(10 * index),
                    duration: Duration::from_millis(10),
                    data: vec![0; 1_920],
                })
            };
            let mut audio: Vec<_> = (0..100).map(|i| packet(AudioRoute::System, i)).collect();
            audio.extend((0..2_000).map(|i| packet(AudioRoute::Microphone, i)));
            let job = ClipJob {
                id: 0,
                zero: Duration::ZERO,
                video,
                audio,
            };
            let path =
                std::env::temp_dir().join(format!("naddle-v3-stall-{}.mp4", std::process::id()));
            let _ = std::fs::remove_file(&path);
            let routes = [AudioRoute::System, AudioRoute::Microphone];
            let result = write_mp4(&path, &format, &job, &routes);
            let _ = std::fs::remove_file(&path);
            let _ = done.send(result.map_err(|error| error.to_string()));
        });
        let result = finished
            .recv_timeout(Duration::from_secs(40))
            .expect("writing the clip stalled");
        assert_eq!(result, Ok(()));
    }
}
