//! A full quality copy: the picture is copied as it is and all the sound is made again to fit it.

use super::sound::{RATE, Stage};
use super::{Source, cancelled, seconds_to_ticks};
use crate::CapabilityError;
use crate::aac::{AacEncoder, aac_type};
use crate::media_foundation::MediaFoundation;
use crate::mp4::sample;
use naddle_core::{EditOutput, EditRequest, KeepRange, join_touching, keeps_sound};
use std::path::{Path, PathBuf};
use std::sync::atomic::AtomicBool;
use std::time::Duration;
use windows::Win32::Media::MediaFoundation::*;
use windows::core::HSTRING;

/// Frames in one AAC packet.
const PACKET: usize = 1024;

/// Writes the parts of `clip` named by `request` to the new file `target` and returns the parts
/// really kept (each begins at a keyframe), which play one after another. Nothing is left at
/// `target` unless it all worked. `progress` runs from 0 to 1.
pub fn export_edit(
    clip: &Path,
    target: &Path,
    request: &EditRequest,
    progress: &dyn Fn(f32),
    cancel: &AtomicBool,
) -> Result<Vec<KeepRange>, CapabilityError> {
    if target.exists() {
        return Err(CapabilityError("the new file already exists".into()));
    }
    let mut name = target.as_os_str().to_owned();
    name.push(".partial");
    let partial = PathBuf::from(name);
    let _ = std::fs::remove_file(&partial);
    let made = match request.output {
        EditOutput::Copy => run(clip, &partial, request, progress, cancel),
        EditOutput::Share { .. } => super::share::run(clip, &partial, request, progress, cancel),
    };
    let result = made.and_then(|kept| {
        std::fs::rename(&partial, target)?;
        Ok(kept)
    });
    if result.is_err() {
        let _ = std::fs::remove_file(&partial);
    }
    result
}

fn run(
    clip: &Path,
    partial: &Path,
    request: &EditRequest,
    progress: &dyn Fn(f32),
    cancel: &AtomicBool,
) -> Result<Vec<KeepRange>, CapabilityError> {
    let _started = MediaFoundation::start()?;
    let video = Source::open(clip)?;
    let length = video.duration().unwrap_or(f64::MAX);
    request
        .validate(length, video.tracks.len())
        .map_err(CapabilityError)?;
    let ranges = kept_ranges(&video, &request.keep, length)?;
    if ranges.len() == 1 && keeps_sound(request, &video.tracks, video.has_mix) {
        copy_packets(&video, partial, ranges[0], progress, cancel)?;
    } else {
        remake(clip, &video, partial, request, &ranges, progress, cancel)?;
    }
    Ok(ranges)
}

/// Each part moved back to the keyframe the picture will start at, found by asking the file, and
/// parts that now meet joined.
fn kept_ranges(
    source: &Source,
    keep: &[KeepRange],
    length: f64,
) -> Result<Vec<KeepRange>, CapabilityError> {
    source.select(&[source.video], true)?;
    let mut found = Vec::new();
    for part in keep {
        // A hair after the start, so a start that is on a keyframe stays on it.
        let time = source
            .keyframe_before(seconds_to_ticks(part.start) + 10)?
            .ok_or_else(|| CapabilityError("that range holds no video".into()))?;
        found.push(KeepRange {
            start: time as f64 / 1e7,
            end: part.end.min(length),
        });
    }
    Ok(join_touching(found))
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

/// `Some` while the stream has samples before `end`.
fn next(source: &Source, stream: usize, end: i64) -> Result<Timed, CapabilityError> {
    Ok(source.read(stream)?.filter(|(time, _)| *time < end))
}

fn writer(
    path: &Path,
    video: &IMFMediaType,
    audio: &[IMFMediaType],
) -> Result<IMFSinkWriter, CapabilityError> {
    // SAFETY: the attributes and writer are created and configured on this thread, with valid
    // local pointers, before writing begins.
    unsafe {
        let mut attributes = None;
        MFCreateAttributes(&mut attributes, 2)?;
        let attributes = attributes.ok_or_else(|| CapabilityError("no attributes".into()))?;
        // The path ends in `.partial`, so the container cannot be inferred from it.
        attributes.SetGUID(&MF_TRANSCODE_CONTAINERTYPE, &MFTranscodeContainerType_MPEG4)?;
        // Packets are already timed; the writer must not pace them.
        attributes.SetUINT32(&MF_SINK_WRITER_DISABLE_THROTTLING, 1)?;
        let writer = MFCreateSinkWriterFromURL(&HSTRING::from(path), None, &attributes)?;
        for kind in std::iter::once(video).chain(audio) {
            let stream = writer.AddStream(kind)?;
            writer.SetInputMediaType(stream, kind, None)?;
        }
        writer.BeginWriting()?;
        Ok(writer)
    }
}

/// One range, everything copied as stored: used when no sound changes, so nothing is decoded.
/// Sound that starts before the picture does is left out.
fn copy_packets(
    source: &Source,
    path: &Path,
    range: KeepRange,
    progress: &dyn Fn(f32),
    cancel: &AtomicBool,
) -> Result<(), CapabilityError> {
    let streams: Vec<usize> = (0..source.types.len()).collect();
    source.select(&streams, true)?;
    let cut = seconds_to_ticks(range.start);
    let end = seconds_to_ticks(range.end);
    source.seek(cut)?;
    let mut waiting = Vec::new();
    for &stream in &streams {
        waiting.push(next(source, stream, end)?);
    }
    let audio: Vec<IMFMediaType> = source
        .sound
        .iter()
        .map(|&n| source.types[n].clone())
        .collect();
    let out = writer(path, &source.types[source.video], &audio)?;
    let mut count = 0u32;
    while let Some(stream) = earliest(&waiting) {
        let following = next(source, stream, end)?;
        let Some((time, sample)) = std::mem::replace(&mut waiting[stream], following) else {
            break;
        };
        if time < cut {
            continue;
        }
        if streams[stream] == source.video {
            source.mark_keyframe(&sample)?;
        }
        // SAFETY: the sample and writer are live on this thread for the duration of the call.
        unsafe {
            sample.SetSampleTime(time - cut)?;
            // Streams are numbered in the order they were added: picture, then sound.
            let number = match streams[stream] {
                n if n == source.video => 0,
                n => 1 + source.sound.iter().position(|&s| s == n).unwrap_or(0),
            };
            out.WriteSample(number as u32, &sample)?;
        }
        count += 1;
        if count.is_multiple_of(64) {
            cancelled(cancel)?;
            progress(((time - cut) as f64 / (end - cut).max(1) as f64).clamp(0.0, 1.0) as f32);
        }
    }
    // SAFETY: the writer was started above and is finished exactly once.
    unsafe { out.Finalize()? };
    progress(1.0);
    Ok(())
}

/// One finished track: sound goes in as it is made, and packets come out in order.
pub(super) struct Output {
    encoder: AacEncoder,
    pending: Vec<i16>,
    packets: u64,
}

impl Output {
    pub fn new() -> Result<Self, CapabilityError> {
        Ok(Self {
            encoder: AacEncoder::new()?,
            pending: Vec::new(),
            packets: 0,
        })
    }

    /// How the file describes this encoder's packets.
    pub fn config(&self) -> Result<Vec<u8>, CapabilityError> {
        self.encoder.user_data()
    }

    /// Takes sound and returns the packets that are ready to be written.
    pub fn push(&mut self, pcm: &[i16], total: i64) -> Result<Vec<IMFSample>, CapabilityError> {
        self.pending.extend_from_slice(pcm);
        let mut out = Vec::new();
        while self.pending.len() >= PACKET * 2 {
            let chunk: Vec<i16> = self.pending.drain(..PACKET * 2).collect();
            let packets = self.encoder.encode(&chunk)?;
            self.samples(packets, total, &mut out)?;
        }
        Ok(out)
    }

    /// Pads the last packet with silence and empties the encoder.
    pub fn finish(&mut self, total: i64) -> Result<Vec<IMFSample>, CapabilityError> {
        let mut out = Vec::new();
        if !self.pending.is_empty() {
            self.pending.resize(PACKET * 2, 0);
            let chunk = std::mem::take(&mut self.pending);
            let packets = self.encoder.encode(&chunk)?;
            self.samples(packets, total, &mut out)?;
        }
        let packets = self.encoder.finish()?;
        self.samples(packets, total, &mut out)?;
        Ok(out)
    }

    /// Packet `n` holds the sound from frame `n * 1024`. Packets that begin after the last
    /// picture's time are dropped.
    fn samples(
        &mut self,
        packets: Vec<Vec<u8>>,
        total: i64,
        out: &mut Vec<IMFSample>,
    ) -> Result<(), CapabilityError> {
        for data in packets {
            let first = self.packets as i64 * PACKET as i64;
            self.packets += 1;
            if first >= total {
                continue;
            }
            let at = Duration::from_nanos((first * 1_000_000_000 / RATE) as u64);
            let length = Duration::from_nanos(PACKET as u64 * 1_000_000_000 / RATE as u64);
            let packet = sample(&data, at, length)?;
            // SAFETY: the sample is live on this thread.
            unsafe { packet.SetUINT32(&MFSampleExtension_CleanPoint, 1)? };
            out.push(packet);
        }
        Ok(())
    }
}

fn put(out: &IMFSinkWriter, stream: u32, samples: Vec<IMFSample>) -> Result<(), CapabilityError> {
    for packet in samples {
        // SAFETY: the sample and writer are live on this thread for the duration of the call.
        unsafe { out.WriteSample(stream, &packet)? };
    }
    Ok(())
}

/// `pcm` scaled by `percent`, saturating.
pub(super) fn scaled(pcm: &[i16], percent: u16) -> Vec<i16> {
    pcm.iter()
        .map(|&v| {
            (i32::from(v) * i32::from(percent) / 100)
                .clamp(i32::from(i16::MIN), i32::from(i16::MAX)) as i16
        })
        .collect()
}

pub(super) fn frames_to_ticks(frames: i64) -> i64 {
    frames * 10_000_000 / RATE
}

/// The picture is copied and every sound track is decoded, changed and compressed again. Parts
/// are read one after another and written without gaps, a second of sound at a time.
fn remake(
    clip: &Path,
    pictures: &Source,
    path: &Path,
    request: &EditRequest,
    ranges: &[KeepRange],
    progress: &dyn Fn(f32),
    cancel: &AtomicBool,
) -> Result<(), CapabilityError> {
    let kept: Vec<usize> = (0..request.tracks.len())
        .filter(|&n| !request.tracks[n].muted)
        .collect();
    // A clip with every channel muted has no sound at all, not a silent mix.
    let mix = pictures.has_mix && !kept.is_empty();
    let mut outputs = Vec::new();
    for _ in 0..usize::from(mix) + kept.len() {
        outputs.push(Output::new()?);
    }
    let config = outputs.first().map(Output::config).transpose()?;
    let audio_types = outputs
        .iter()
        .map(|_| aac_type(config.as_deref()))
        .collect::<Result<Vec<_>, _>>()?;
    let out = writer(path, &pictures.types[pictures.video], &audio_types)?;

    // The sound is read through its own reader, so picture and sound never wait for each other.
    let sound = Source::open(clip)?;
    let streams: Vec<usize> = kept
        .iter()
        .map(|&n| sound.sound[n + usize::from(mix)])
        .collect();
    sound.select(&streams, false)?;
    let mut stages: Vec<Stage> = kept
        .iter()
        .zip(&streams)
        .map(|(&n, &stream)| Stage::new(stream, request.tracks[n].clean_voice))
        .collect();
    pictures.select(&[pictures.video], true)?;

    let length = |r: &KeepRange| ((r.end - r.start) * RATE as f64).round() as i64;
    let total: i64 = ranges.iter().map(length).sum();
    let mut written = 0i64;
    for range in ranges {
        let from = (range.start * RATE as f64).round() as i64;
        let frames = length(range);
        // The picture starts at its keyframe. A seek in a session file can land before it.
        let cut = seconds_to_ticks(range.start);
        pictures.seek(cut)?;
        let mut ahead = pictures.read(pictures.video)?;
        while ahead.as_ref().is_some_and(|(time, _)| *time < cut) {
            ahead = pictures.read(pictures.video)?;
        }
        let end = seconds_to_ticks(range.end);
        let shift = frames_to_ticks(written) - cut;
        if !stages.is_empty() {
            sound.seek(frames_to_ticks(Stage::seek_for(from)))?;
            for stage in &mut stages {
                stage.begin(&sound, from)?;
            }
        }
        let mut done = 0i64;
        while done < frames {
            cancelled(cancel)?;
            let count = (frames - done).min(RATE) as usize;
            let mut sum = vec![0i32; count * 2];
            for (j, stage) in stages.iter_mut().enumerate() {
                let (pcm, _) = stage.block(&sound, from + done, count)?;
                let edit = request.tracks[kept[j]];
                if mix && edit.in_mix {
                    let gain = i32::from(edit.volume_percent);
                    for (total, value) in sum.iter_mut().zip(&pcm) {
                        *total += i32::from(*value) * gain / 100;
                    }
                }
                // With no mix the track is the only sound there is, so the volume is its own.
                let own = if mix {
                    pcm
                } else {
                    scaled(&pcm, edit.volume_percent)
                };
                let packets = outputs[usize::from(mix) + j].push(&own, total)?;
                put(&out, 1 + (usize::from(mix) + j) as u32, packets)?;
            }
            if mix {
                let pcm: Vec<i16> = sum
                    .iter()
                    .map(|&v| v.clamp(i32::from(i16::MIN), i32::from(i16::MAX)) as i16)
                    .collect();
                let packets = outputs[0].push(&pcm, total)?;
                put(&out, 1, packets)?;
            }
            done += count as i64;
            // The picture up to the end of what was just written.
            let limit = frames_to_ticks(written + done);
            write_pictures(&out, pictures, &mut ahead, shift, end, limit)?;
            progress(((written + done) as f64 / total.max(1) as f64) as f32);
        }
        write_pictures(&out, pictures, &mut ahead, shift, end, i64::MAX)?;
        written += frames;
    }
    for (n, output) in outputs.iter_mut().enumerate() {
        let packets = output.finish(total)?;
        put(&out, 1 + n as u32, packets)?;
    }
    // SAFETY: the writer was started above and is finished exactly once.
    unsafe { out.Finalize()? };
    progress(1.0);
    Ok(())
}

/// Writes pictures from `ahead` while they are before `end` (source time) and before `limit`
/// (new file time).
fn write_pictures(
    out: &IMFSinkWriter,
    source: &Source,
    ahead: &mut Timed,
    shift: i64,
    end: i64,
    limit: i64,
) -> Result<(), CapabilityError> {
    while let Some((time, picture)) = ahead.as_ref() {
        if *time >= end || *time + shift >= limit {
            break;
        }
        source.mark_keyframe(picture)?;
        // SAFETY: the sample and writer are live on this thread for the duration of the call.
        unsafe {
            picture.SetSampleTime(time + shift)?;
            out.WriteSample(0, picture)?;
        }
        *ahead = source.read(source.video)?;
    }
    Ok(())
}
