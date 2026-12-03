//! Writes a frozen clip to MP4. Video and audio are both stored as already encoded.

use crate::CapabilityError;
use crate::aac::aac_type;
use crate::encoder::{VideoFormat, subtype, ticks, video_type};
use crate::media_foundation::MediaFoundation;
use naddle_core::{ClipJob, Payload, Track};
use std::path::Path;
use std::time::Duration;
use windows::Win32::Media::MediaFoundation::*;
use windows::core::HSTRING;

pub const SAMPLE_RATE: u32 = 48_000;
pub const CHANNELS: u32 = 2;
/// 16-bit samples.
pub const BLOCK_BYTES: u32 = CHANNELS * 2;

/// Reads a packet's bytes, from the disk buffer if it lives there.
pub(crate) fn bytes(payload: &Payload) -> Result<std::borrow::Cow<'_, [u8]>, CapabilityError> {
    payload
        .read()
        .map_err(|error| CapabilityError(format!("the replay could not be read back: {error}")))
}

pub(crate) fn sample(
    data: &[u8],
    time: Duration,
    duration: Duration,
) -> Result<IMFSample, CapabilityError> {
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

/// Opens a sink writer on `path` with one video stream and `audio_tracks` AAC streams, already
/// writing. The input types are the output types, so the writer copies packets without encoding.
/// The caller sends samples on the returned stream numbers (video, then audio in track order).
///
/// # Safety
/// Media Foundation must be started, and the writer used on one thread only.
pub(crate) unsafe fn open_writer(
    path: &Path,
    container: &windows::core::GUID,
    format: &VideoFormat,
    audio_config: &[u8],
    audio_tracks: usize,
) -> Result<(IMFSinkWriter, u32, Vec<u32>), CapabilityError> {
    // SAFETY: attributes and types are created here and handed only to the writer.
    unsafe {
        let mut attributes = None;
        MFCreateAttributes(&mut attributes, 3)?;
        let attributes = attributes.ok_or_else(|| CapabilityError("no attributes".into()))?;
        // The path ends in `.partial`, so the container cannot be inferred from it.
        attributes.SetGUID(&MF_TRANSCODE_CONTAINERTYPE, container)?;
        // Packets are already timed; the writer must not pace them.
        attributes.SetUINT32(&MF_SINK_WRITER_DISABLE_THROTTLING, 1)?;
        if *container == MFTranscodeContainerType_FMPEG4 {
            // A crash costs at most about the last second.
            attributes.SetUINT64(&MF_MPEG4SINK_MIN_FRAGMENT_DURATION, 10_000_000)?;
        }
        let writer = MFCreateSinkWriterFromURL(&HSTRING::from(path), None, &attributes)?;
        let video = video_type(&subtype(format.codec), format)?;
        let video_stream = writer.AddStream(&video)?;
        writer.SetInputMediaType(video_stream, &video, None)?;
        let mut audio_streams = Vec::new();
        for _ in 0..audio_tracks {
            let kind = aac_type(Some(audio_config))?;
            let stream = writer.AddStream(&kind)?;
            writer.SetInputMediaType(stream, &kind, None)?;
            audio_streams.push(stream);
        }
        writer.BeginWriting()?;
        Ok((writer, video_stream, audio_streams))
    }
}

/// How often, in the file's own time, a fragmented file's writer calls [`settle`].
pub(crate) const SETTLE_EVERY: Duration = Duration::from_millis(100);

/// Waits until the file has taken every sample given to its `streams`, 50 ms at most so that a
/// recording still keeps up. Each stream is written by a worker of its own, so after a burst a
/// fragment can hold one stream's second and nothing of the others, and Windows then reads such a
/// file back a second or more short.
///
/// # Safety
/// The writer must be started and used on this thread only.
pub(crate) unsafe fn settle(
    writer: &IMFSinkWriter,
    streams: &[u32],
) -> Result<(), CapabilityError> {
    let until = std::time::Instant::now() + Duration::from_millis(50);
    for &stream in streams {
        loop {
            let mut state = MF_SINK_WRITER_STATISTICS {
                cb: std::mem::size_of::<MF_SINK_WRITER_STATISTICS>() as u32,
                ..Default::default()
            };
            // SAFETY: the structure states its own size; the caller keeps the writer on this thread.
            unsafe { writer.GetStatistics(stream, &mut state)? };
            if state.qwNumSamplesProcessed >= state.qwNumSamplesReceived
                || std::time::Instant::now() > until
            {
                break;
            }
            std::thread::sleep(Duration::from_millis(1));
        }
    }
    Ok(())
}

/// Writes `job` to `path`, whatever its extension. `tracks` are the sound tracks in file order,
/// the mix first (the one ordinary players use), then channels; the caller decides which exist.
/// `audio_config` is the AAC encoder's description of its packets.
pub fn write_mp4(
    path: &Path,
    format: &VideoFormat,
    audio_config: &[u8],
    job: &ClipJob,
    tracks: &[Track],
) -> Result<(), CapabilityError> {
    let _started = MediaFoundation::start()?;
    let end = job.video.last().map_or(Duration::ZERO, |f| {
        (f.start + f.duration).saturating_sub(job.zero)
    });
    let packets: Vec<Vec<_>> = tracks
        .iter()
        .map(|&track| job.audio.iter().filter(|p| p.track == track).collect())
        .collect();
    // SAFETY: the writer is configured before BeginWriting and used only on this thread.
    unsafe {
        let (writer, video_stream, audio_streams) = open_writer(
            path,
            &MFTranscodeContainerType_MPEG4,
            format,
            audio_config,
            tracks.len(),
        )?;

        let mut written = vec![0usize; tracks.len()];
        // Interleaved by time, so the writer never has to hold a whole stream back.
        let mut write_audio_until = |limit: Duration| -> Result<(), CapabilityError> {
            for (index, track) in packets.iter().enumerate() {
                while let Some(packet) = track.get(written[index]) {
                    let Some(time) = packet.start.checked_sub(job.zero) else {
                        written[index] += 1;
                        continue;
                    };
                    if time >= limit {
                        break;
                    }
                    let sample = sample(&bytes(&packet.data)?, time, packet.duration)?;
                    sample.SetUINT32(&MFSampleExtension_CleanPoint, 1)?;
                    writer.WriteSample(audio_streams[index], &sample)?;
                    written[index] += 1;
                }
            }
            Ok(())
        };
        for frame in &job.video {
            let time = frame.start - job.zero;
            write_audio_until(time)?;
            let picture = sample(&bytes(&frame.data)?, time, frame.duration)?;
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
    use crate::aac::{AudioPipeline, pcm_type};
    use crate::encoder::VideoFormat;
    use crate::media_foundation::MediaFoundation;
    use crate::software::SoftwareEncoder;
    use crate::video::{create_device, create_texture};
    use naddle_core::{AudioPacket, ChannelId, ChannelMix, ClipJob, DiskStore, Track, VideoFrame};
    use std::sync::Arc;
    use std::sync::mpsc;
    use std::time::Duration;
    use windows::Win32::Graphics::Dxgi::Common::DXGI_FORMAT_B8G8R8A8_UNORM;
    use windows::Win32::Media::MediaFoundation::*;
    use windows::core::HSTRING;

    const FRAME: Duration = Duration::from_micros(33_333);

    /// Twenty seconds of black video, encoded for real.
    fn video() -> Option<(VideoFormat, Vec<Arc<VideoFrame>>)> {
        let (device, context) = create_device().ok()?;
        let format = VideoFormat {
            width: 320,
            height: 240,
            frames_per_second: 30,
            bits_per_second: 4_000_000,
            codec: naddle_core::VideoCodec::H264,
            tuning: Default::default(),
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
                    data: frame.data.into(),
                })
            })
            .collect();
        Some((encoder.format().unwrap(), frames))
    }

    /// Feeds each route's samples through the real audio pipeline in 10 ms pieces, as a device
    /// would deliver them, and returns the compressed packets and the stream description.
    fn compress(routes: &[(ChannelId, Vec<i16>)]) -> Option<(Vec<Arc<AudioPacket>>, Vec<u8>)> {
        let mut pipeline = AudioPipeline::new(&vec![ChannelMix::default(); routes.len()]).ok()?;
        let seconds = routes
            .iter()
            .map(|(_, pcm)| pcm.len() / 96_000)
            .max()
            .unwrap_or(0);
        let mut packets = Vec::new();
        for piece in 0..seconds * 100 {
            let start = Duration::from_millis(piece as u64 * 10);
            for (route, pcm) in routes {
                if let Some(part) = pcm.get(piece * 960..(piece + 1) * 960) {
                    pipeline.push(*route, start, part);
                }
            }
            packets.extend(pipeline.advance(start + Duration::from_millis(30)).unwrap());
        }
        packets.extend(
            pipeline
                .advance(Duration::from_secs(seconds as u64 + 1))
                .unwrap(),
        );
        let config = pipeline.user_data.clone();
        Some((packets.into_iter().map(Arc::new).collect(), config))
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
            let tone = |seconds: usize| vec![3_000i16; seconds * 96_000];
            let routes = [(ChannelId(0), tone(1)), (ChannelId(1), tone(19))];
            let Some((audio, config)) = compress(&routes) else {
                let _ = done.send(Ok(()));
                return;
            };
            let job = ClipJob {
                id: 0,
                zero: Duration::ZERO,
                video,
                audio,
            };
            let path =
                std::env::temp_dir().join(format!("naddle-v3-stall-{}.mp4", std::process::id()));
            let _ = std::fs::remove_file(&path);
            let result = write_mp4(
                &path,
                &format,
                &config,
                &job,
                &[
                    Track::Mix,
                    Track::Channel(ChannelId(0)),
                    Track::Channel(ChannelId(1)),
                ],
            );
            // SAFETY: a reader on this thread; the type outputs are valid locals.
            let streams = unsafe {
                let reader =
                    MFCreateSourceReaderFromURL(&HSTRING::from(path.as_path()), None).unwrap();
                (0..)
                    .take_while(|&i| reader.GetNativeMediaType(i, 0).is_ok())
                    .count()
            };
            let _ = std::fs::remove_file(&path);
            // Picture, the mix first, then the two routes.
            let _ = done.send(result.map_err(|error| error.to_string()).and_then(|()| {
                if streams == 4 {
                    Ok(())
                } else {
                    Err(format!("{streams} streams"))
                }
            }));
        });
        let result = finished
            .recv_timeout(Duration::from_secs(40))
            .expect("writing the clip stalled");
        assert_eq!(result, Ok(()));
    }

    #[test]
    fn a_clip_from_a_disk_buffer_is_the_same_as_one_from_memory() {
        let (done, finished) = mpsc::channel();
        std::thread::spawn(move || {
            let _media = MediaFoundation::start().unwrap();
            let Some((format, video)) = video() else {
                let _ = done.send(None);
                return;
            };
            let folder =
                std::env::temp_dir().join(format!("naddle-v3-disk-{}", std::process::id()));
            let mut store = DiskStore::open_with(&folder, 4096);
            let on_disk: Vec<_> = video
                .iter()
                .map(|f| {
                    // Chunks this small would fill the queue at once, which counts as a slow disk.
                    std::thread::sleep(Duration::from_millis(2));
                    Arc::new(VideoFrame {
                        start: f.start,
                        duration: f.duration,
                        keyframe: f.keyframe,
                        data: store.place(f.data.read().unwrap().into_owned().into()),
                    })
                })
                .collect();
            // Wait until the early pictures have left memory.
            let end = std::time::Instant::now() + Duration::from_secs(20);
            while on_disk[0].data.resident() != 0 && std::time::Instant::now() < end {
                std::thread::sleep(Duration::from_millis(10));
            }
            let written = on_disk[0].data.resident() == 0;
            let write = |name: &str, video| {
                let job = ClipJob {
                    id: 0,
                    zero: Duration::ZERO,
                    video,
                    audio: Vec::new(),
                };
                let path = std::env::temp_dir()
                    .join(format!("naddle-v3-{name}-{}.mp4", std::process::id()));
                let _ = std::fs::remove_file(&path);
                write_mp4(&path, &format, &[], &job, &[]).unwrap();
                let bytes = std::fs::read(&path).unwrap();
                let _ = std::fs::remove_file(&path);
                bytes
            };
            let (memory, disk) = (write("mem", video), write("disk", on_disk));
            let _ = std::fs::remove_dir_all(&folder);
            let _ = done.send(Some((written, memory == disk)));
        });
        let Some((written, same)) = finished
            .recv_timeout(Duration::from_secs(60))
            .expect("the disk clip test stalled")
        else {
            // No Direct3D device or H.264 encoder on this machine.
            return;
        };
        assert!(written, "the writer never moved the pictures to disk");
        assert!(same, "the clip from disk differs from the clip from memory");
    }

    /// Decodes the first audio track of `path` and returns the centre of its energy in seconds.
    fn energy_centre(path: &std::path::Path) -> f64 {
        let audio = MF_SOURCE_READER_FIRST_AUDIO_STREAM.0 as u32;
        let (mut weighted, mut total) = (0f64, 0f64);
        // SAFETY: the reader lives on this thread; every output pointer is a valid local, and
        // each locked buffer is valid for its length until Unlock.
        unsafe {
            let reader = MFCreateSourceReaderFromURL(&HSTRING::from(path), None).unwrap();
            reader
                .SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS.0 as u32, false)
                .unwrap();
            reader.SetStreamSelection(audio, true).unwrap();
            reader
                .SetCurrentMediaType(audio, None, &pcm_type().unwrap())
                .unwrap();
            loop {
                let mut flags = 0;
                let mut time = 0i64;
                let mut sample = None;
                reader
                    .ReadSample(
                        audio,
                        0,
                        None,
                        Some(&mut flags),
                        Some(&mut time),
                        Some(&mut sample),
                    )
                    .unwrap();
                if flags & MF_SOURCE_READERF_ENDOFSTREAM.0 as u32 != 0 {
                    break;
                }
                let Some(sample) = sample else { continue };
                let buffer = sample.ConvertToContiguousBuffer().unwrap();
                let (mut start, mut length) = (std::ptr::null_mut(), 0);
                buffer.Lock(&mut start, None, Some(&mut length)).unwrap();
                let bytes = std::slice::from_raw_parts(start, length as usize);
                for (n, pair) in bytes.chunks_exact(4).enumerate() {
                    let value = f64::from(i16::from_le_bytes([pair[0], pair[1]]));
                    let at = time as f64 / 1e7 + n as f64 / 48_000.0;
                    weighted += value * value * at;
                    total += value * value;
                }
                buffer.Unlock().unwrap();
            }
        }
        weighted / total
    }

    #[test]
    fn a_click_in_a_saved_clip_lines_up_with_the_picture() {
        let (done, finished) = mpsc::channel();
        std::thread::spawn(move || {
            let _media = MediaFoundation::start().unwrap();
            let Some((format, video)) = video() else {
                let _ = done.send(None);
                return;
            };
            // A 10 ms burst of 1 kHz at 5.5 s on the replay clock, in 10 s of silence.
            let mut pcm = vec![0i16; 10 * 96_000];
            for n in 0..480 {
                let wave = (n as f32 * std::f32::consts::TAU / 48.0).sin();
                let at = (5 * 48_000 + 24_000 + n) * 2;
                pcm[at] = (wave * 20_000.0) as i16;
                pcm[at + 1] = pcm[at];
            }
            let Some((audio, config)) = compress(&[(ChannelId(0), pcm)]) else {
                let _ = done.send(None);
                return;
            };
            // The clip begins at the keyframe at or after 2 s (the encoder's own spacing decides which), so the file's zero is not the
            // replay clock's.
            let first = video
                .iter()
                .position(|f| f.keyframe && f.start >= Duration::from_secs(2))
                .unwrap();
            let zero = video[first].start;
            let video: Vec<_> = video[first..]
                .iter()
                .filter(|f| f.start < Duration::from_secs(10))
                .cloned()
                .collect();
            let audio = audio.into_iter().filter(|p| p.start >= zero).collect();
            let job = ClipJob {
                id: 0,
                zero,
                video,
                audio,
            };
            let path =
                std::env::temp_dir().join(format!("naddle-v3-click-{}.mp4", std::process::id()));
            let _ = std::fs::remove_file(&path);
            write_mp4(
                &path,
                &format,
                &config,
                &job,
                &[Track::Channel(ChannelId(0))],
            )
            .unwrap();
            let centre = energy_centre(&path);
            let _ = std::fs::remove_file(&path);
            // The burst is centred 5 ms after its start.
            let expected = 5.5 + 0.005 - zero.as_secs_f64();
            let _ = done.send(Some((centre, expected)));
        });
        let Some((centre, expected)) = finished
            .recv_timeout(Duration::from_secs(60))
            .expect("the click test stalled")
        else {
            // No Direct3D device, H.264 or AAC encoder on this machine.
            return;
        };
        let off = (centre - expected) * 1000.0;
        eprintln!("click is {off:.2} ms from where the picture says");
        assert!(off.abs() <= 20.0, "audio is {off:.1} ms off the picture");
    }
}
