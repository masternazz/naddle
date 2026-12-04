//! The sharing export: exact cuts, one mixed sound track, a smaller H.264 picture, and an
//! optional size limit that the finished file is checked against. It runs beside a game, so
//! pictures go through one at a time and the cancel switch is looked at for every one.

use super::copy::{Output, frames_to_ticks, scaled};
use super::sound::{RATE, Stage};
use super::{Source, cancelled, seconds_to_ticks};
use crate::CapabilityError;
use crate::capability::frame_size;
use crate::encoder::{EncodedFrame, Tuning, VideoFormat};
use crate::media_foundation::MediaFoundation;
use crate::mp4::{open_writer, sample};
use crate::recorder::Video;
use crate::video::{create_device, create_texture};
use naddle_core::{
    EditOutput, EditRequest, KeepRange, RateControl, VideoCodec, share_crop, share_quality,
    share_size,
};
use std::path::Path;
use std::time::{Duration, Instant};
use windows::Win32::Graphics::Direct3D11::{
    D3D11_BOX, D3D11_TEXTURE2D_DESC, ID3D11Device, ID3D11DeviceContext, ID3D11Texture2D,
};
use windows::Win32::Graphics::Dxgi::Common::{
    DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_B8G8R8X8_UNORM,
};
use windows::Win32::Media::MediaFoundation::*;
use windows::core::Interface;

/// Encoding again at a lower rate when the file came out over the limit, at most this often.
const RETRIES: u32 = 3;
const MAX_FPS: u32 = 60;
const SECOND: i64 = 10_000_000;

/// How the work is done: on the graphics card where possible, or all on the processor.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub(super) enum Mode {
    Graphics,
    Processor,
}

pub(super) fn run(
    clip: &Path,
    partial: &Path,
    request: &EditRequest,
    progress: &dyn Fn(f32),
    cancel: &std::sync::atomic::AtomicBool,
) -> Result<Vec<KeepRange>, CapabilityError> {
    run_in(
        clip,
        partial,
        request,
        progress,
        cancel,
        Mode::Graphics,
        1.0,
    )
}

pub(super) fn run_in(
    clip: &Path,
    partial: &Path,
    request: &EditRequest,
    progress: &dyn Fn(f32),
    cancel: &std::sync::atomic::AtomicBool,
    mode: Mode,
    // Multiplies the first bitrate tried; tests make it too high to see the retries work.
    boost: f64,
) -> Result<Vec<KeepRange>, CapabilityError> {
    let EditOutput::Share {
        height,
        shape,
        max_megabytes,
    } = request.output
    else {
        return Err(CapabilityError("this is not a sharing export".into()));
    };
    let _started = MediaFoundation::start()?;
    let info = Source::open(clip)?;
    let length = info.duration().unwrap_or(f64::MAX);
    request
        .validate(length, info.tracks.len())
        .map_err(CapabilityError)?;
    let (source, rate) = picture_facts(&info)?;
    info.select(&[info.video], true)?;
    let keep: Vec<KeepRange> = request
        .keep
        .iter()
        .map(|part| KeepRange {
            start: part.start,
            end: part.end.min(length),
        })
        .collect();
    let seconds: f64 = keep.iter().map(|part| part.end - part.start).sum();
    let crop = share_crop(source, shape);
    let fps = (rate.round() as u32).clamp(1, MAX_FPS);
    let wanted = share_size(crop, height);
    let quality = share_quality(seconds, wanted.0, wanted.1, fps, max_megabytes);
    let size = share_size(crop, quality.height);
    let mut bits = (f64::from(quality.bits_per_second) * boost) as u32;
    let limit = max_megabytes.map(|megabytes| u64::from(megabytes) * 1_000_000);
    for attempt in 0..=RETRIES {
        cancelled(cancel)?;
        let _ = std::fs::remove_file(partial);
        let job = Job {
            clip,
            partial,
            request,
            keep: &keep,
            info: &info,
            crop,
            size,
            fps,
            rate,
            bits,
            steady: limit.is_some(),
            mode,
        };
        // Anything that goes wrong on the graphics card is tried again on the processor.
        job.encode(progress, cancel).or_else(|error| {
            if mode == Mode::Graphics && error.0 != "cancelled" {
                Job {
                    mode: Mode::Processor,
                    ..job
                }
                .encode(progress, cancel)
            } else {
                Err(error)
            }
        })?;
        let bytes = std::fs::metadata(partial)?.len();
        let Some(limit) = limit.filter(|&limit| bytes > limit) else {
            return Ok(request.keep.clone());
        };
        if attempt == RETRIES {
            return Err(CapabilityError(format!(
                "This clip is still {:.1} MB after {} tries and the limit is {} MB. \
                 Keep less of the clip, or pick a bigger size limit.",
                bytes as f64 / 1e6,
                RETRIES + 1,
                limit / 1_000_000
            )));
        }
        // Only the picture can shrink: ask for what is left of the limit once the sound and the
        // container are taken off, with a margin, and never less than a tenth off.
        let fixed = seconds * 24_000.0 + 30_000.0;
        let now = (bytes as f64 - fixed).max(1.0);
        let wanted = (limit as f64 * 0.92 - fixed).max(1.0);
        bits = ((f64::from(bits) * (wanted / now).min(0.9)) as u32).max(100_000);
    }
    unreachable!("the last attempt returns")
}

/// The size of the picture that is shown and its frame rate, as the file states them. Encoders pad
/// a picture to whole blocks (HEVC files give 1080 lines as 1088), so the shown part counts.
fn picture_facts(source: &Source) -> Result<((u32, u32), f64), CapabilityError> {
    // SAFETY: plain attribute reads on a media type this thread owns.
    unsafe {
        let kind = &source.types[source.video];
        let size = kind.GetUINT64(&MF_MT_FRAME_SIZE)?;
        let rate = kind.GetUINT64(&MF_MT_FRAME_RATE).unwrap_or(30 << 32 | 1);
        let (num, den) = ((rate >> 32) as f64, (rate & 0xFFFF_FFFF).max(1) as f64);
        let (mut width, mut height) = frame_size(size)?;
        // An `MFVideoArea`: two offsets, then the shown width and height as 32-bit numbers.
        let mut area = [0u8; 16];
        if kind
            .GetBlob(&MF_MT_MINIMUM_DISPLAY_APERTURE, &mut area, None)
            .is_ok()
        {
            let shown = |at: usize| {
                u32::from_le_bytes([area[at], area[at + 1], area[at + 2], area[at + 3]])
            };
            if (2..=width).contains(&shown(8)) && (2..=height).contains(&shown(12)) {
                (width, height) = (shown(8), shown(12));
            }
        }
        Ok(((width, height), if num > 0.0 { num / den } else { 30.0 }))
    }
}

#[derive(Clone, Copy)]
struct Job<'a> {
    clip: &'a Path,
    partial: &'a Path,
    request: &'a EditRequest,
    keep: &'a [KeepRange],
    info: &'a Source,
    crop: (u32, u32, u32, u32),
    size: (u32, u32),
    fps: u32,
    /// The frame rate of the source.
    rate: f64,
    bits: u32,
    /// Constant bitrate, so the size can be planned.
    steady: bool,
    mode: Mode,
}

impl Job<'_> {
    fn encode(
        &self,
        progress: &dyn Fn(f32),
        cancel: &std::sync::atomic::AtomicBool,
    ) -> Result<(), CapabilityError> {
        let (device, context) = create_device()?;
        let format = VideoFormat {
            width: self.size.0,
            height: self.size.1,
            frames_per_second: self.fps,
            bits_per_second: self.bits,
            codec: VideoCodec::H264,
            tuning: Tuning {
                rate_control: if self.steady {
                    RateControl::Steady
                } else {
                    RateControl::Variable
                },
                keyframe_seconds: 2,
            },
            sequence_header: Vec::new(),
        };
        let source = (self.crop.2, self.crop.3);
        let mut video = match self.mode {
            Mode::Graphics => Video::open(&device, &context, source, format.clone(), false)
                .or_else(|_| Video::open(&device, &context, source, format.clone(), true)),
            Mode::Processor => Video::open(&device, &context, source, format, true),
        }?;
        #[cfg(test)]
        println!(
            "sharing with {}, decoding on the {}",
            video.name(),
            if self.mode == Mode::Graphics {
                "card"
            } else {
                "processor"
            }
        );
        let mut frames = Frames::open(self.clip, &device, &context, self.crop, self.mode)?;
        let mut audio = Audio::open(self.clip, self.request, self.info)?;
        let interval = (SECOND / i64::from(self.fps)).max(1);
        let mut sink = Sink {
            path: self.partial,
            config: audio.output.as_ref().map(Output::config).transpose()?,
            writer: None,
            held: Vec::new(),
            interval: Duration::from_nanos(interval as u64 * 100),
        };

        let length = |part: &KeepRange| ((part.end - part.start) * RATE as f64).round() as i64;
        let total: i64 = self.keep.iter().map(length).sum();
        // A rate above the limit loses pictures evenly; any other keeps every one.
        let thin = self.rate > f64::from(MAX_FPS) + 0.5;
        let mut written = 0i64;
        for part in self.keep {
            let (start, end) = (seconds_to_ticks(part.start), seconds_to_ticks(part.end));
            let from = (part.start * RATE as f64).round() as i64;
            let count = length(part);
            let offset = frames_to_ticks(written);
            audio.begin(from)?;
            // Decoding starts at a picture that stands alone; the ones before `start` are skipped.
            frames.seek(self.info.keyframe_before(start)?.unwrap_or(start))?;
            let (mut done, mut due) = (0i64, offset);
            while let Some(picture) = frames.next(start)? {
                cancelled(cancel)?;
                // A picture belongs to the part when its middle does.
                if 2 * picture.time + picture.duration >= 2 * end {
                    break;
                }
                let at = offset + (picture.time - start).max(0);
                // The sound stays about a second ahead of the picture.
                while done < count && frames_to_ticks(written + done) < at + SECOND {
                    done += audio.block(from + done, count - done, total, &mut sink)?;
                }
                if thin && at < due - interval / 4 {
                    continue;
                }
                due = at + interval;
                submit(
                    &mut video,
                    &mut sink,
                    &frames.texture()?,
                    at,
                    interval,
                    cancel,
                )?;
                progress(
                    ((written + done.min(count)) as f64 / total.max(1) as f64).min(0.99) as f32,
                );
            }
            while done < count {
                cancelled(cancel)?;
                done += audio.block(from + done, count - done, total, &mut sink)?;
            }
            written += count;
        }
        cancelled(cancel)?;
        if let Some(packets) = audio.finish(total)? {
            sink.audio(packets)?;
        }
        let mut rest = Vec::new();
        video.finish(&mut rest)?;
        sink.video(rest, &video)?;
        sink.finish()?;
        progress(1.0);
        Ok(())
    }
}

/// Hands the encoder one picture, waiting for it to be ready for it, and writes what comes out.
fn submit(
    video: &mut Video,
    sink: &mut Sink,
    picture: &ID3D11Texture2D,
    time: i64,
    interval: i64,
    cancel: &std::sync::atomic::AtomicBool,
) -> Result<(), CapabilityError> {
    let until = Instant::now() + Duration::from_secs(10);
    loop {
        let mut out = Vec::new();
        video.poll(&mut out)?;
        sink.video(out, video)?;
        if video.ready() {
            break;
        }
        cancelled(cancel)?;
        if Instant::now() > until {
            return Err(CapabilityError(
                "the video encoder stopped responding".into(),
            ));
        }
        std::thread::sleep(Duration::from_millis(1));
    }
    let ticks = |t: i64| Duration::from_nanos(t.max(0) as u64 * 100);
    video.submit(Some(picture), ticks(time), ticks(interval))?;
    let mut out = Vec::new();
    video.poll(&mut out)?;
    sink.video(out, video)
}

/// The file being written. It opens when the first picture comes out of the encoder, which is
/// when its sequence header is known; the sound before that waits.
struct Sink<'a> {
    path: &'a Path,
    /// How the file describes the sound packets; `None` for a clip without sound.
    config: Option<Vec<u8>>,
    writer: Option<IMFSinkWriter>,
    held: Vec<IMFSample>,
    interval: Duration,
}

impl Sink<'_> {
    fn audio(&mut self, packets: Vec<IMFSample>) -> Result<(), CapabilityError> {
        let Some(writer) = &self.writer else {
            self.held.extend(packets);
            return Ok(());
        };
        for packet in packets {
            // SAFETY: the sample and writer are live on this thread for the duration of the call.
            unsafe { writer.WriteSample(1, &packet)? };
        }
        Ok(())
    }

    fn video(&mut self, frames: Vec<EncodedFrame>, video: &Video) -> Result<(), CapabilityError> {
        for frame in frames {
            if self.writer.is_none() {
                let format = video.format()?;
                // SAFETY: Media Foundation is started by the caller and this thread alone uses
                // the writer.
                let (writer, ..) = unsafe {
                    open_writer(
                        self.path,
                        &MFTranscodeContainerType_MPEG4,
                        &format,
                        self.config.as_deref().unwrap_or_default(),
                        usize::from(self.config.is_some()),
                    )?
                };
                self.writer = Some(writer);
                let held = std::mem::take(&mut self.held);
                self.audio(held)?;
            }
            let picture = sample(&frame.data, frame.time, self.interval)?;
            // SAFETY: the sample and writer are live on this thread for the duration of the call.
            unsafe {
                picture.SetUINT32(&MFSampleExtension_CleanPoint, u32::from(frame.keyframe))?;
                if let Some(writer) = &self.writer {
                    writer.WriteSample(0, &picture)?;
                }
            }
        }
        Ok(())
    }

    fn finish(self) -> Result<(), CapabilityError> {
        let writer = self
            .writer
            .ok_or_else(|| CapabilityError("no picture was made".into()))?;
        // SAFETY: the writer was started and is finished exactly once.
        unsafe { writer.Finalize()? };
        Ok(())
    }
}

/// The sound of the new clip: the channels that are not muted, mixed into one track.
struct Audio {
    sound: Source,
    stages: Vec<Stage>,
    edits: Vec<naddle_core::TrackEdit>,
    /// Whether the source has a mix of its own; without one a channel's `in_mix` means nothing.
    has_mix: bool,
    output: Option<Output>,
}

impl Audio {
    fn open(clip: &Path, request: &EditRequest, info: &Source) -> Result<Self, CapabilityError> {
        let sound = Source::open(clip)?;
        let kept: Vec<usize> = (0..request.tracks.len())
            .filter(|&n| !request.tracks[n].muted)
            .collect();
        let streams: Vec<usize> = kept
            .iter()
            .map(|&n| sound.sound[n + usize::from(info.has_mix)])
            .collect();
        sound.select(&streams, false)?;
        let stages = kept
            .iter()
            .zip(&streams)
            .map(|(&n, &stream)| Stage::new(stream, request.tracks[n].clean_voice))
            .collect();
        let output = if kept.is_empty() {
            None
        } else {
            Some(Output::new()?)
        };
        Ok(Self {
            sound,
            stages,
            edits: kept.iter().map(|&n| request.tracks[n]).collect(),
            has_mix: info.has_mix,
            output,
        })
    }

    /// Starts a part at frame `from` of the clip.
    fn begin(&mut self, from: i64) -> Result<(), CapabilityError> {
        if self.stages.is_empty() {
            return Ok(());
        }
        self.sound.seek(frames_to_ticks(Stage::seek_for(from)))?;
        for stage in &mut self.stages {
            stage.begin(&self.sound, from)?;
        }
        Ok(())
    }

    /// Up to a second of sound from frame `at`, mixed, compressed and passed on; how many frames.
    fn block(
        &mut self,
        at: i64,
        left: i64,
        total: i64,
        sink: &mut Sink,
    ) -> Result<i64, CapabilityError> {
        let count = left.min(RATE);
        let Some(output) = &mut self.output else {
            return Ok(count);
        };
        let mut sum = vec![0i32; count as usize * 2];
        for (stage, edit) in self.stages.iter_mut().zip(&self.edits) {
            let (pcm, _) = stage.block(&self.sound, at, count as usize)?;
            if self.has_mix && !edit.in_mix {
                continue;
            }
            for (total, value) in sum.iter_mut().zip(scaled(&pcm, edit.volume_percent)) {
                *total += i32::from(value);
            }
        }
        let pcm: Vec<i16> = sum
            .iter()
            .map(|&v| v.clamp(i32::from(i16::MIN), i32::from(i16::MAX)) as i16)
            .collect();
        sink.audio(output.push(&pcm, total)?)?;
        Ok(count)
    }

    fn finish(&mut self, total: i64) -> Result<Option<Vec<IMFSample>>, CapabilityError> {
        self.output.as_mut().map(|o| o.finish(total)).transpose()
    }
}

/// A picture from the clip, cut to the crop, in a texture that the next picture overwrites.
struct Picture {
    time: i64,
    duration: i64,
}

/// Decoded pictures of the clip, cropped. Decoding is on the graphics card when the reader
/// allows it and on the processor otherwise.
pub(super) struct Frames {
    clip: std::path::PathBuf,
    pub(super) reader: Source,
    device: ID3D11Device,
    context: ID3D11DeviceContext,
    crop: (u32, u32, u32, u32),
    graphics: bool,
    /// Where the last seek went, to start again from there if the card cannot decode.
    seek: i64,
    produced: bool,
    /// The cropped picture, made on the first one.
    cropped: Option<ID3D11Texture2D>,
    /// The duration to assume for a picture that states none.
    fallback: i64,
    /// Whether a picture in memory is stored bottom up.
    bottom_up: bool,
    /// The whole decoded picture.
    size: (u32, u32),
}

impl Frames {
    fn open(
        clip: &Path,
        device: &ID3D11Device,
        context: &ID3D11DeviceContext,
        crop: (u32, u32, u32, u32),
        mode: Mode,
    ) -> Result<Self, CapabilityError> {
        let wanted = mode == Mode::Graphics;
        let (reader, graphics) = match Self::reader(clip, device, wanted) {
            Ok(reader) => (reader, wanted),
            Err(_) if wanted => (Self::reader(clip, device, false)?, false),
            Err(error) => return Err(error),
        };
        let (size, rate) = picture_facts(&reader)?;
        let bottom_up = bottom_up(&reader)?;
        Ok(Self {
            clip: clip.to_owned(),
            reader,
            device: device.clone(),
            context: context.clone(),
            crop,
            graphics,
            seek: 0,
            produced: false,
            cropped: None,
            fallback: (SECOND as f64 / rate.max(1.0)) as i64,
            bottom_up,
            size,
        })
    }

    /// A reader that delivers only the picture, as 32-bit colour.
    pub(super) fn reader(
        clip: &Path,
        device: &ID3D11Device,
        graphics: bool,
    ) -> Result<Source, CapabilityError> {
        // SAFETY: the attributes, device manager and media type are created and used on this
        // thread; the reader keeps its own reference to the manager.
        unsafe {
            let mut attributes = None;
            MFCreateAttributes(&mut attributes, 2)?;
            let attributes: IMFAttributes =
                attributes.ok_or_else(|| CapabilityError("no attributes".into()))?;
            if graphics {
                let (mut token, mut manager) = (0, None);
                MFCreateDXGIDeviceManager(&mut token, &mut manager)?;
                let manager = manager.ok_or_else(|| CapabilityError("no device manager".into()))?;
                manager.ResetDevice(device, token)?;
                attributes.SetUnknown(&MF_SOURCE_READER_D3D_MANAGER, &manager)?;
                attributes.SetUINT32(&MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, 1)?;
            } else {
                attributes.SetUINT32(&MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, 1)?;
            }
            let source = Source::open_with(clip, Some(&attributes))?;
            let kind = MFCreateMediaType()?;
            kind.SetGUID(&MF_MT_MAJOR_TYPE, &MFMediaType_Video)?;
            // Windows' own colour converter makes 32-bit colour without an alpha channel; the
            // card's can make one with.
            let subtype = if graphics {
                MFVideoFormat_ARGB32
            } else {
                MFVideoFormat_RGB32
            };
            kind.SetGUID(&MF_MT_SUBTYPE, &subtype)?;
            source
                .reader
                .SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS.0 as u32, false)?;
            source
                .reader
                .SetStreamSelection(source.video as u32, true)?;
            source
                .reader
                .SetCurrentMediaType(source.video as u32, None, &kind)?;
            Ok(source)
        }
    }

    fn seek(&mut self, time: i64) -> Result<(), CapabilityError> {
        self.seek = time;
        self.reader.seek(time)
    }

    /// The next picture whose middle is at or after `start`.
    fn next(&mut self, start: i64) -> Result<Option<Picture>, CapabilityError> {
        loop {
            match self.step(start) {
                Err(_) if self.graphics && !self.produced => self.leave_graphics()?,
                other => return other,
            }
        }
    }

    /// The card could not decode this clip into colour; do it on the processor.
    fn leave_graphics(&mut self) -> Result<(), CapabilityError> {
        let reader = Self::reader(&self.clip, &self.device, false)?;
        reader.seek(self.seek)?;
        self.reader = reader;
        self.graphics = false;
        Ok(())
    }

    fn step(&mut self, start: i64) -> Result<Option<Picture>, CapabilityError> {
        loop {
            let Some((time, sample)) = self.reader.read(self.reader.video)? else {
                return Ok(None);
            };
            // SAFETY: the sample was just returned by the reader.
            let duration = unsafe { sample.GetSampleDuration().unwrap_or(0) };
            let duration = if duration > 0 {
                duration
            } else {
                self.fallback
            };
            if 2 * time + duration < 2 * start {
                continue;
            }
            if self.graphics {
                self.copy_from_card(&sample)?;
            } else {
                self.copy_from_memory(&sample)?;
            }
            self.produced = true;
            return Ok(Some(Picture { time, duration }));
        }
    }

    fn texture_for(
        &mut self,
        format: windows::Win32::Graphics::Dxgi::Common::DXGI_FORMAT,
    ) -> Result<ID3D11Texture2D, CapabilityError> {
        if self.cropped.is_none() {
            self.cropped = Some(create_texture(
                &self.device,
                self.crop.2,
                self.crop.3,
                format,
            )?);
        }
        Ok(self.cropped.clone().expect("made above"))
    }

    fn texture(&self) -> Result<ID3D11Texture2D, CapabilityError> {
        self.cropped
            .clone()
            .ok_or_else(|| CapabilityError("no picture was decoded".into()))
    }

    fn copy_from_card(&mut self, sample: &IMFSample) -> Result<(), CapabilityError> {
        // SAFETY: the buffer, its texture and the box are valid for the copy; the texture is a
        // decoder surface of this device and is only read.
        unsafe {
            let buffer = sample.GetBufferByIndex(0)?;
            let dxgi: IMFDXGIBuffer = buffer.cast()?;
            let mut raw = std::ptr::null_mut();
            dxgi.GetResource(&ID3D11Texture2D::IID, &mut raw)?;
            let decoded = ID3D11Texture2D::from_raw(raw);
            let index = dxgi.GetSubresourceIndex()?;
            let mut description = D3D11_TEXTURE2D_DESC::default();
            decoded.GetDesc(&mut description);
            if description.Format != DXGI_FORMAT_B8G8R8A8_UNORM
                && description.Format != DXGI_FORMAT_B8G8R8X8_UNORM
            {
                return Err(CapabilityError("the card gave no colour picture".into()));
            }
            let target = self.texture_for(description.Format)?;
            let (x, y, w, h) = self.crop;
            let part = D3D11_BOX {
                left: x,
                top: y,
                front: 0,
                right: x + w,
                bottom: y + h,
                back: 1,
            };
            self.context
                .CopySubresourceRegion(&target, 0, 0, 0, 0, &decoded, index, Some(&part));
        }
        Ok(())
    }

    fn copy_from_memory(&mut self, sample: &IMFSample) -> Result<(), CapabilityError> {
        let w = self.crop.2 as usize;
        let mut rows = read_rows(sample, self.bottom_up, self.size, self.crop)?;
        // No alpha channel arrives; the converter must not read it as transparent.
        rows.chunks_exact_mut(4).for_each(|pixel| pixel[3] = 255);
        let target = self.texture_for(DXGI_FORMAT_B8G8R8A8_UNORM)?;
        // SAFETY: `rows` covers the whole texture at the pitch given.
        unsafe {
            self.context
                .UpdateSubresource(&target, 0, None, rows.as_ptr().cast(), w as u32 * 4, 0);
        }
        Ok(())
    }
}

/// Whether the pictures the reader delivers in memory are stored bottom up, which is how Windows
/// keeps 32-bit colour unless the type says otherwise.
pub(super) fn bottom_up(source: &Source) -> Result<bool, CapabilityError> {
    // SAFETY: a plain attribute read on a media type this thread owns.
    unsafe {
        let kind = source.reader.GetCurrentMediaType(source.video as u32)?;
        Ok(kind
            .GetUINT32(&MF_MT_DEFAULT_STRIDE)
            .is_ok_and(|stride| (stride as i32) < 0)
            || kind.GetUINT32(&MF_MT_DEFAULT_STRIDE).is_err())
    }
}

/// The pixels of a decoded picture in memory inside `crop` (left, top, width, height), top row
/// first, four bytes each. `size` is the whole picture. The decoder pads each row and the number
/// of rows to a multiple of 16, so the row length is found from the buffer's length.
pub(super) fn read_rows(
    sample: &IMFSample,
    bottom_up: bool,
    size: (u32, u32),
    crop: (u32, u32, u32, u32),
) -> Result<Vec<u8>, CapabilityError> {
    let (x, y, w, h) = (
        crop.0 as usize,
        crop.1 as usize,
        crop.2 as usize,
        crop.3 as usize,
    );
    let padded = |n: u32| (n as usize + 15) & !15;
    let mut rows = vec![0u8; w * h * 4];
    // SAFETY: the buffer is locked until the matching unlock; `lines * pitch` is no more than
    // its length, every line read is below `lines`, and the crop lies inside the picture.
    unsafe {
        let buffer = sample.ConvertToContiguousBuffer()?;
        let (mut start, mut length) = (std::ptr::null_mut(), 0);
        buffer.Lock(&mut start, None, Some(&mut length))?;
        let (mut pitch, mut lines) = (padded(size.0) * 4, padded(size.1));
        if pitch * lines != length as usize {
            // Not padded the way decoders usually do: rows exactly as wide as the picture.
            (pitch, lines) = (size.0 as usize * 4, length as usize / (size.0 as usize * 4));
        }
        let result = if lines < y + h || pitch < (x + w) * 4 {
            Err(CapabilityError(
                "the decoded picture is smaller than its type".into(),
            ))
        } else {
            for row in 0..h {
                let line = if bottom_up {
                    lines - 1 - (y + row)
                } else {
                    y + row
                };
                std::ptr::copy_nonoverlapping(
                    start.add(line * pitch + x * 4),
                    rows[row * w * 4..].as_mut_ptr(),
                    w * 4,
                );
            }
            Ok(())
        };
        buffer.Unlock()?;
        result?;
    }
    Ok(rows)
}
