//! Session recording: the replay's own encoded packets, also written to one fragmented MP4 as
//! they arrive. The recorder thread only hands packets over; a second thread owns the file.

use crate::CapabilityError;
use crate::encoder::VideoFormat;
use crate::media_foundation::MediaFoundation;
use crate::mp4::{SETTLE_EVERY, bytes, open_writer, sample, settle};
use naddle_core::{AudioPacket, ClipJob, ClipTrack, Payload, Track, VideoCodec, VideoFrame};
use std::collections::VecDeque;
use std::path::PathBuf;
use std::sync::atomic::{AtomicU32, AtomicU64, Ordering};
use std::sync::mpsc::{Receiver, Sender, channel};
use std::sync::{Arc, Condvar, Mutex};
use std::thread::JoinHandle;
use std::time::Duration;
use windows::Win32::Media::MediaFoundation::*;

/// Encoded bytes waiting for the disk. Past this the session is finished rather than the
/// recorder made to wait.
const QUEUE_LIMIT_BYTES: u64 = 64 << 20;
/// How long the writer waits for a stream that has nothing, before writing the others anyway.
const HOLD: Duration = Duration::from_secs(1);

/// How a session ended.
#[derive(Clone, Debug, Default)]
pub struct SessionEnd {
    /// Pictures in the file.
    pub frames: u64,
    /// Marker times as offsets from the start of the file.
    pub markers: Vec<Duration>,
    /// The channels behind the sound tracks after the mix, in file order.
    pub tracks: Vec<ClipTrack>,
    /// Why the session stopped by itself, with the file finished as far as it got. `None` for a
    /// stop that was asked for.
    pub error: Option<String>,
}

#[derive(Default)]
pub(crate) struct Shared {
    /// Length of the picture written so far, in whole seconds.
    seconds: AtomicU32,
    reason: Mutex<Option<String>>,
    markers: Mutex<Vec<Duration>>,
    end: Mutex<Option<SessionEnd>>,
    done: Condvar,
}

impl Shared {
    /// The first reason wins.
    fn fail(&self, reason: String) {
        self.reason
            .lock()
            .unwrap_or_else(|p| p.into_inner())
            .get_or_insert(reason);
    }

    pub fn reason(&self) -> Option<String> {
        self.reason
            .lock()
            .unwrap_or_else(|p| p.into_inner())
            .clone()
    }

    pub fn seconds(&self) -> u32 {
        self.seconds.load(Ordering::Relaxed)
    }

    pub fn is_done(&self) -> bool {
        self.end.lock().unwrap_or_else(|p| p.into_inner()).is_some()
    }
}

/// A session that has been told to stop. `wait` returns once its file is finished.
pub struct SessionEnding(pub(crate) Arc<Shared>);

impl SessionEnding {
    pub fn wait(self) -> SessionEnd {
        let mut end = self.0.end.lock().unwrap_or_else(|p| p.into_inner());
        loop {
            if let Some(end) = end.as_ref() {
                return end.clone();
            }
            end = self.0.done.wait(end).unwrap_or_else(|p| p.into_inner());
        }
    }
}

enum Item {
    Video(Arc<VideoFrame>),
    /// The stream number among the audio tracks, and the packet.
    Audio(usize, Arc<AudioPacket>),
}

/// The recorder thread's end of a session.
pub(crate) struct Session {
    sender: Option<Sender<Item>>,
    queued: Arc<AtomicU64>,
    shared: Arc<Shared>,
    tracks: Vec<Track>,
    /// The replay time of the first keyframe, which is time zero in the file.
    zero: Option<Duration>,
    thread: Option<JoinHandle<()>>,
}

impl Session {
    /// `tracks` are the sound tracks of the file, in order; none when there is no audio encoder.
    pub fn start(
        path: PathBuf,
        format: VideoFormat,
        audio_config: Vec<u8>,
        tracks: Vec<Track>,
        info: Vec<ClipTrack>,
    ) -> Self {
        let (sender, inbox) = channel();
        let queued = Arc::new(AtomicU64::new(0));
        let shared = Arc::new(Shared::default());
        let (waiting, writing, count) = (queued.clone(), shared.clone(), tracks.len());
        let thread = std::thread::spawn(move || {
            let (frames, error) =
                match write(&path, &format, &audio_config, count, &inbox, &waiting) {
                    Ok(frames) => (frames, None),
                    Err((frames, error)) => (frames, Some(error.0)),
                };
            if let Some(error) = &error {
                writing.fail(error.clone());
            }
            // Before the end is announced. A failure leaves the file in fragments, as it was.
            let _ = crate::index::index_recording(&path);
            // Dropped before the end is announced, so a sender sees the disconnect first.
            drop(inbox);
            *writing.end.lock().unwrap_or_else(|p| p.into_inner()) = Some(SessionEnd {
                frames,
                markers: writing
                    .markers
                    .lock()
                    .unwrap_or_else(|p| p.into_inner())
                    .clone(),
                tracks: info,
                error: writing.reason().or(error),
            });
            writing.done.notify_all();
        });
        Self {
            sender: Some(sender),
            queued,
            shared,
            tracks,
            zero: None,
            thread: Some(thread),
        }
    }

    pub fn shared(&self) -> Arc<Shared> {
        self.shared.clone()
    }

    /// From the first keyframe on; before that nothing is kept.
    pub fn push_video(&mut self, frame: &Arc<VideoFrame>) {
        if self.zero.is_none() {
            if !frame.keyframe {
                return;
            }
            self.zero = Some(frame.start);
        }
        let zero = self.zero.unwrap_or_default();
        self.shared.seconds.store(
            (frame.start + frame.duration)
                .saturating_sub(zero)
                .as_secs() as u32,
            Ordering::Relaxed,
        );
        self.send(Item::Video(frame.clone()), frame.data.len());
    }

    /// What the replay already holds, picture and sound in time order. The writer waits [`HOLD`]
    /// at most for a stream, so seconds of picture first would fill fragments with no sound.
    pub fn push_held(&mut self, job: &ClipJob) {
        let mut sound: Vec<_> = job.audio.iter().collect();
        sound.sort_by_key(|packet| packet.start);
        let mut sound = sound.into_iter().peekable();
        for frame in &job.video {
            while let Some(packet) = sound.next_if(|p| p.start < frame.start) {
                self.push_audio(packet);
            }
            self.push_video(frame);
        }
        sound.for_each(|packet| self.push_audio(packet));
    }

    /// Marks `at` on the replay clock.
    pub fn push_marker(&self, at: Duration) {
        if let Some(offset) = self.zero.and_then(|zero| at.checked_sub(zero)) {
            let mut markers = self
                .shared
                .markers
                .lock()
                .unwrap_or_else(|p| p.into_inner());
            markers.push(offset);
        }
    }

    pub fn push_audio(&mut self, packet: &Arc<AudioPacket>) {
        if self.zero.is_none_or(|zero| packet.start < zero) {
            return;
        }
        if let Some(stream) = self.tracks.iter().position(|&t| t == packet.track) {
            self.send(Item::Audio(stream, packet.clone()), packet.data.len());
        }
    }

    fn send(&mut self, item: Item, length: usize) {
        let Some(sender) = &self.sender else { return };
        if self.queued.fetch_add(length as u64, Ordering::Relaxed) + length as u64
            > QUEUE_LIMIT_BYTES
        {
            self.shared
                .fail("the disk could not keep up, so the recording was finished early".into());
            self.sender = None;
        } else if sender.send(item).is_err() {
            // The writer has stopped; it has said why.
            self.sender = None;
        }
    }

    /// Asks the writer to finish and lets it do so on its own, without waiting for it.
    pub fn close(mut self) {
        self.sender = None;
        self.thread = None;
    }
}

impl Drop for Session {
    /// Finishes the file before returning.
    fn drop(&mut self) {
        self.sender = None;
        if let Some(thread) = self.thread.take() {
            let _ = thread.join();
        }
    }
}

/// A packet waiting to be written in time order.
struct Waiting {
    time: Duration,
    duration: Duration,
    keyframe: bool,
    data: Payload,
}

/// Writes packets to `path` until the sender goes away, then finishes the file. On failure the
/// file is still finished as far as it got. Returns the pictures written.
fn write(
    path: &std::path::Path,
    format: &VideoFormat,
    audio_config: &[u8],
    audio_tracks: usize,
    inbox: &Receiver<Item>,
    queued: &AtomicU64,
) -> Result<u64, (u64, CapabilityError)> {
    let _started = MediaFoundation::start().map_err(|e| (0, e))?;
    // Windows cannot write HEVC in fragments, so a crash during an HEVC session loses its file.
    // Studio says so beside the choice.
    let container = match format.codec {
        VideoCodec::H264 => &MFTranscodeContainerType_FMPEG4,
        VideoCodec::Hevc => &MFTranscodeContainerType_MPEG4,
    };
    // SAFETY: the writer is used only on this thread, and finalised before it is dropped.
    unsafe {
        let (writer, video_stream, audio_streams) =
            open_writer(path, container, format, audio_config, audio_tracks).map_err(|e| (0, e))?;
        // Stream 0 is the picture, then the audio tracks.
        let streams: Vec<u32> = std::iter::once(video_stream).chain(audio_streams).collect();
        let mut pending: Vec<VecDeque<Waiting>> = streams.iter().map(|_| VecDeque::new()).collect();
        let (mut zero, mut newest, mut frames) = (None::<Duration>, Duration::ZERO, 0u64);
        let mut outcome = Ok(());
        let mut settled = Duration::ZERO;
        let mut write_ready = |pending: &mut Vec<VecDeque<Waiting>>,
                               newest: Duration,
                               flush: bool|
         -> Result<u64, CapabilityError> {
            let mut pictures = 0;
            loop {
                // A picture waits for the next one, which says how long it lasts.
                let has = |i: usize, q: &VecDeque<Waiting>| q.len() > usize::from(i == 0 && !flush);
                let Some((index, time)) = pending
                    .iter()
                    .enumerate()
                    .filter(|&(i, q)| has(i, q))
                    .filter_map(|(i, q)| Some((i, q.front()?.time)))
                    .min_by_key(|&(_, time)| time)
                else {
                    return Ok(pictures);
                };
                // A stream with nothing to say must not hold the others back for long.
                let ready = flush
                    || pending.iter().enumerate().all(|(i, q)| has(i, q))
                    || newest.saturating_sub(time) >= HOLD;
                if !ready {
                    return Ok(pictures);
                }
                let Some(packet) = pending[index].pop_front() else {
                    return Ok(pictures);
                };
                // Windows gives the last picture of a fragment the length stated here and begins the
                // next fragment where that ends. Stated too short, as where pictures were left out,
                // everything after it would be shown too early, more so with every fragment.
                let lasts = match pending[index].front() {
                    Some(next) if index == 0 => next.time - packet.time,
                    _ => packet.duration,
                };
                let length = packet.data.len() as u64;
                let result = bytes(&packet.data).and_then(|data| {
                    let sample = sample(&data, packet.time, lasts)?;
                    sample.SetUINT32(&MFSampleExtension_CleanPoint, u32::from(packet.keyframe))?;
                    writer.WriteSample(streams[index], &sample)?;
                    Ok(())
                });
                queued.fetch_sub(length, Ordering::Relaxed);
                result?;
                if packet.time >= settled + SETTLE_EVERY {
                    settled = packet.time;
                    settle(&writer, &streams)?;
                }
                pictures += u64::from(index == 0);
            }
        };
        'receiving: loop {
            let item = match inbox.recv() {
                Ok(item) => item,
                Err(_) => break,
            };
            let (index, start, duration, keyframe, data) = match item {
                Item::Video(frame) => (
                    0,
                    frame.start,
                    frame.duration,
                    frame.keyframe,
                    frame.data.clone(),
                ),
                Item::Audio(stream, packet) => (
                    stream + 1,
                    packet.start,
                    packet.duration,
                    true,
                    packet.data.clone(),
                ),
            };
            let zero = *zero.get_or_insert(start);
            let Some(time) = start.checked_sub(zero) else {
                queued.fetch_sub(data.len() as u64, Ordering::Relaxed);
                continue;
            };
            newest = newest.max(time);
            pending[index].push_back(Waiting {
                time,
                duration,
                keyframe,
                data,
            });
            match write_ready(&mut pending, newest, false) {
                Ok(pictures) => frames += pictures,
                Err(error) => {
                    outcome = Err(error);
                    break 'receiving;
                }
            }
        }
        if outcome.is_ok() {
            match write_ready(&mut pending, newest, true) {
                Ok(pictures) => frames += pictures,
                Err(error) => outcome = Err(error),
            }
        }
        // Finishing writes the last fragment, even after a failure part way.
        let finished = writer.Finalize().map_err(CapabilityError::from);
        match outcome.and(finished) {
            Ok(()) => Ok(frames),
            Err(error) => Err((frames, error)),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::{Item, Session, SessionEnd, SessionEnding};
    use crate::encoder::VideoFormat;
    use crate::media_foundation::MediaFoundation;
    use crate::recorder::{Recorder, RecorderOptions};
    use crate::screen::SourceHandle;
    use crate::software::SoftwareEncoder;
    use crate::video::create_device;
    use naddle_core::{
        AudioPacket, AudioPlan, AudioSource, ChannelId, ClipJob, Track, VideoCodec, VideoFrame,
    };
    use std::path::Path;
    use std::sync::Arc;
    use std::sync::mpsc::channel;
    use std::time::Duration;
    use windows::Win32::Media::MediaFoundation::*;
    use windows::Win32::System::Com::StructuredStorage::PROPVARIANT;
    use windows::core::HSTRING;

    fn start(codec: VideoCodec) -> Option<Recorder> {
        start_with(
            codec,
            AudioPlan::of(&[
                ("System", AudioSource::Output(None)),
                ("Microphone", AudioSource::Input(None)),
            ]),
            2,
        )
    }

    fn start_with(codec: VideoCodec, audio: AudioPlan, keyframe_seconds: u32) -> Option<Recorder> {
        Recorder::start(RecorderOptions {
            source: SourceHandle::Synthetic(640, 360),
            frames_per_second: 30,
            bits_per_second: 2_000_000,
            codec,
            retention: Duration::from_secs(10),
            audio,
            synthetic_audio: true,
            voice: Default::default(),
            show_cursor: true,
            rate_control: Default::default(),
            keyframe_seconds,
            adapter_vendor: None,
            force_cpu: true,
            output_height: None,
            start_paused: false,
            focus_privacy: None,
            replay_folder: None,
            memory_limit_bytes: u64::MAX,
            buffer_notice: None,
        })
        .ok()
    }

    /// Streams, pictures read, and duration in seconds, read the way Studio's tools read a clip.
    fn inspect(path: &Path) -> (usize, usize, f64) {
        // SAFETY: a reader on this thread; every output pointer is a valid local.
        unsafe {
            let reader = MFCreateSourceReaderFromURL(&HSTRING::from(path), None).unwrap();
            let streams = (0..)
                .take_while(|&i| reader.GetNativeMediaType(i, 0).is_ok())
                .count();
            let duration = reader
                .GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE.0 as u32, &MF_PD_DURATION)
                .ok()
                .and_then(|v| u64::try_from(&v).ok())
                .map_or(0.0, |ticks| ticks as f64 / 1e7);
            let video = MF_SOURCE_READER_FIRST_VIDEO_STREAM.0 as u32;
            reader
                .SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS.0 as u32, false)
                .unwrap();
            reader.SetStreamSelection(video, true).unwrap();
            // Seekable: jump to 2 s, or the middle of a short file, and the next picture is near it.
            let target = ((duration * 5e6) as i64).min(20_000_000);
            reader
                .SetCurrentPosition(&windows::core::GUID::zeroed(), &PROPVARIANT::from(target))
                .unwrap();
            let (mut flags, mut time) = (0, 0i64);
            let mut sample = None;
            reader
                .ReadSample(
                    video,
                    0,
                    None,
                    Some(&mut flags),
                    Some(&mut time),
                    Some(&mut sample),
                )
                .unwrap();
            assert!(
                sample.is_some() && (time - target).abs() < 25_000_000,
                "seek landed at {time}"
            );
            reader
                .SetCurrentPosition(&windows::core::GUID::zeroed(), &PROPVARIANT::from(0i64))
                .unwrap();
            let mut pictures = 0;
            loop {
                let mut flags = 0;
                let mut sample = None;
                reader
                    .ReadSample(video, 0, None, Some(&mut flags), None, Some(&mut sample))
                    .unwrap();
                pictures += usize::from(sample.is_some());
                if flags & MF_SOURCE_READERF_ENDOFSTREAM.0 as u32 != 0 {
                    break;
                }
            }
            (streams, pictures, duration)
        }
    }

    #[test]
    fn a_four_second_session_is_a_seekable_file_with_every_track() {
        // HEVC becomes H.264 where the PC cannot encode it, which then runs the same check twice.
        for codec in [VideoCodec::H264, VideoCodec::Hevc] {
            check_session(codec);
        }
    }

    fn check_session(codec: VideoCodec) {
        let _media = MediaFoundation::start().unwrap();
        let Some(recorder) = start(codec) else { return };
        let path = std::env::temp_dir().join(format!("naddle-session-{}.mp4", std::process::id()));
        let _ = std::fs::remove_file(&path);
        recorder.start_session(&path).unwrap();
        assert!(recorder.start_session(&path).is_err(), "a second session");
        std::thread::sleep(Duration::from_secs(2));
        recorder.add_marker().unwrap();
        std::thread::sleep(Duration::from_secs(2));
        assert!(recorder.session_seconds().is_some());
        let given = recorder.stats().submitted;
        let end = recorder.stop_session().unwrap().wait();
        let stats = recorder.stats();
        assert_eq!(end.error, None);
        // Up to one group of pictures from before the start is in the file.
        assert!(
            matches!(end.markers[..], [at] if (1.8..4.5).contains(&at.as_secs_f64())),
            "{:?}",
            end.markers
        );
        assert!(recorder.session_seconds().is_none());
        drop(recorder);
        let (streams, pictures, duration) = inspect(&path);
        let thumbnail = crate::thumbnail::write_thumbnail(&path);
        if let Ok(image) = &thumbnail {
            let _ = std::fs::remove_file(image);
        }
        let trimmed = path.with_extension("trim.mp4");
        let (_, tracks) = crate::edit::sound_layout(&path).unwrap();
        let request = naddle_core::EditRequest {
            keep: vec![naddle_core::KeepRange {
                start: 1.0,
                end: 2.0,
            }],
            tracks: tracks
                .iter()
                .map(|t| naddle_core::TrackEdit {
                    volume_percent: t.volume_percent,
                    in_mix: t.in_mix,
                    muted: false,
                    clean_voice: false,
                    mono: false,
                    balance: 0,
                })
                .collect(),
            output: naddle_core::EditOutput::Copy,
        };
        let cut = crate::edit::export_edit(
            &path,
            &trimmed,
            &request,
            &|_| {},
            &std::sync::atomic::AtomicBool::new(false),
        );
        // A channel left out remakes the sound: the picture, the mix and one channel remain.
        let mut remade = request.clone();
        remade.tracks[0].muted = true;
        remade.keep[0].end = 3.0;
        let remade_path = path.with_extension("remade.mp4");
        let made = crate::edit::export_edit(
            &path,
            &remade_path,
            &remade,
            &|_| {},
            &std::sync::atomic::AtomicBool::new(false),
        );
        let remade_streams = inspect(&remade_path).0;
        let _ = std::fs::remove_file(&remade_path);
        assert!(made.is_ok(), "{made:?}");
        assert_eq!(remade_streams, 3);
        let _ = std::fs::remove_file(&path);
        let _ = std::fs::remove_file(&trimmed);
        assert!(cut.unwrap()[0].start <= 1.0);
        // The picture, the mix, and the two routes.
        assert!(thumbnail.is_ok(), "thumbnail: {thumbnail:?}");
        assert_eq!(streams, 4);
        assert_eq!(pictures as u64, end.frames);
        // A slow PC leaves pictures out, but counts them. What it did encode is in the file, up to
        // the last one before the stop.
        assert!(stats.submitted + stats.dropped >= 90, "{stats:?}");
        assert!(
            end.frames >= given,
            "{pictures} pictures of at least {given}"
        );
        assert!((3.8..=6.3).contains(&duration), "{duration} s");
    }

    #[test]
    fn what_the_replay_holds_goes_to_the_writer_in_time_order() {
        let at = Duration::from_millis;
        let video = |ms| {
            Arc::new(VideoFrame {
                start: at(ms),
                duration: at(1_000),
                keyframe: ms == 0,
                data: vec![0].into(),
            })
        };
        let sound = |index, ms| {
            Arc::new(AudioPacket {
                track: Track::Channel(ChannelId(index)),
                start: at(ms),
                duration: at(500),
                data: vec![0].into(),
                live: true,
            })
        };
        let job = ClipJob {
            id: 0,
            zero: at(0),
            video: vec![video(0), video(1_000), video(2_000)],
            // One channel after the other, as it may come.
            audio: [0, 1]
                .into_iter()
                .flat_map(|c| [0, 900, 1_500, 2_400].map(|ms| sound(c, ms)))
                .collect(),
        };
        let (sender, inbox) = channel();
        let mut session = Session {
            sender: Some(sender),
            queued: Arc::default(),
            shared: Arc::default(),
            tracks: vec![Track::Channel(ChannelId(0)), Track::Channel(ChannelId(1))],
            zero: None,
            thread: None,
        };
        session.push_held(&job);
        drop(session);
        let order: Vec<_> = inbox
            .iter()
            .map(|item| match item {
                Item::Video(frame) => frame.start.as_millis(),
                Item::Audio(_, packet) => packet.start.as_millis(),
            })
            .collect();
        assert_eq!(
            order,
            [0, 0, 0, 900, 900, 1_000, 1_500, 1_500, 2_000, 2_400, 2_400]
        );
    }

    /// When each picture of `path` is shown, in seconds.
    fn picture_times(path: &Path) -> Vec<f64> {
        let video = MF_SOURCE_READER_FIRST_VIDEO_STREAM.0 as u32;
        let mut times = Vec::new();
        // SAFETY: a reader on this thread; every output pointer is a valid local.
        unsafe {
            let reader = MFCreateSourceReaderFromURL(&HSTRING::from(path), None).unwrap();
            loop {
                let (mut flags, mut time, mut sample) = (0, 0i64, None);
                reader
                    .ReadSample(
                        video,
                        0,
                        None,
                        Some(&mut flags),
                        Some(&mut time),
                        Some(&mut sample),
                    )
                    .unwrap();
                if sample.is_some() {
                    times.push(time as f64 / 1e7);
                }
                if flags & MF_SOURCE_READERF_ENDOFSTREAM.0 as u32 != 0 {
                    return times;
                }
            }
        }
    }

    /// Black pictures at `times`, encoded for real.
    fn black_pictures(
        times: impl Iterator<Item = Duration>,
    ) -> Option<(VideoFormat, Vec<Arc<VideoFrame>>)> {
        let (device, context) = create_device().ok()?;
        let interval = Duration::from_micros(33_333);
        let format = VideoFormat {
            width: 320,
            height: 240,
            frames_per_second: 30,
            bits_per_second: 1_000_000,
            codec: VideoCodec::H264,
            tuning: Default::default(),
            sequence_header: Vec::new(),
        };
        let mut encoder = SoftwareEncoder::new(&device, &context, (320, 240), format).ok()?;
        for time in times {
            encoder.submit(None, time, interval).unwrap();
        }
        let mut encoded = Vec::new();
        encoder.poll(&mut encoded);
        let frames = encoded.into_iter().map(|frame| {
            Arc::new(VideoFrame {
                start: frame.time,
                duration: interval,
                keyframe: frame.keyframe,
                data: frame.data.into(),
            })
        });
        Some((encoder.format().unwrap(), frames.collect()))
    }

    /// A whole session of `video` alone.
    fn record(path: &Path, format: &VideoFormat, video: &[Arc<VideoFrame>]) -> SessionEnd {
        let mut session = Session::start(path.into(), format.clone(), vec![], vec![], vec![]);
        video.iter().for_each(|frame| session.push_video(frame));
        let end = SessionEnding(session.shared());
        session.close();
        end.wait()
    }

    #[test]
    fn pictures_keep_their_times_where_others_were_left_out() {
        let _media = MediaFoundation::start().unwrap();
        // As from a PC that leaves out none to six pictures at a time.
        let mut at = 0;
        let times: Vec<_> = (0..90u32)
            .map(|n| {
                at += 1 + n * n % 7;
                Duration::from_micros(33_333) * at
            })
            .collect();
        let Some((format, video)) = black_pictures(times.iter().copied()) else {
            return;
        };
        let path = std::env::temp_dir().join(format!("naddle-gaps-{}.mp4", std::process::id()));
        assert_eq!(record(&path, &format, &video).error, None);
        let recorded = picture_times(&path);
        let job = ClipJob {
            id: 0,
            zero: video[0].start,
            video,
            audio: vec![],
        };
        crate::mp4::write_mp4(&path, &format, &[], &job, &[]).unwrap();
        let saved = picture_times(&path);
        let _ = std::fs::remove_file(&path);
        for (name, shown) in [("recording", recorded), ("clip", saved)] {
            assert_eq!(shown.len(), times.len(), "{name}");
            for (shown, time) in shown.iter().zip(&times) {
                let off = shown - (*time - times[0]).as_secs_f64();
                assert!(off.abs() < 0.005, "{name}: {time:?} is {off} s off");
            }
        }
    }

    /// Left in fragments, this file is read by Windows only up to one of the fragment headers that
    /// lie across a multiple of 256 KiB (see `index.rs`).
    #[test]
    fn a_long_recording_is_read_to_its_end_by_windows() {
        let _media = MediaFoundation::start().unwrap();
        let interval = Duration::from_secs(1) / 30;
        let Some((format, group)) = black_pictures((0..60).map(|n| interval * n)) else {
            return;
        };
        // As large as real pictures, and of uneven sizes, so that headers lie anywhere.
        let data = |frame: &VideoFrame, n: u32| {
            let mut data = frame.data.read().unwrap().into_owned();
            data.resize(2_500 + (n * n % 1_000) as usize, 0);
            data
        };
        let Ok(sound) = crate::aac::AudioPipeline::new(&[Default::default(); 2]) else {
            return;
        };
        let tracks = [
            Track::Mix,
            Track::Channel(ChannelId(0)),
            Track::Channel(ChannelId(1)),
        ];
        let path = std::env::temp_dir().join(format!("naddle-long-{}.mp4", std::process::id()));
        let config = sound.user_data.clone();
        let mut session = Session::start(path.clone(), format, config, tracks.into(), vec![]);
        // Ten minutes from a PC that leaves out none to six pictures at a time. Nobody decodes the
        // sound, so any bytes will do.
        let packet = |n: u64| naddle_core::time_of(n * 1024);
        let (mut packets, mut at) = (0, 0);
        for (n, frame) in (0..6_000).zip(group.iter().cycle()) {
            let start = interval * at;
            at += 1 + n * n % 7;
            session.push_video(&Arc::new(VideoFrame {
                start,
                duration: interval,
                keyframe: frame.keyframe,
                data: data(frame, n).into(),
            }));
            while packet(packets) < interval * at {
                for track in tracks {
                    session.push_audio(&Arc::new(AudioPacket {
                        track,
                        start: packet(packets),
                        duration: packet(packets + 1) - packet(packets),
                        data: vec![0; 30].into(),
                        live: true,
                    }));
                }
                packets += 1;
            }
        }
        let end = SessionEnding(session.shared());
        session.close();
        let end = end.wait();
        let (shown, lengths) = (picture_times(&path).len(), lengths(&path));
        let size = path.metadata().unwrap().len();
        // Once more changes nothing.
        crate::index_recording(&path).unwrap();
        let again = path.metadata().unwrap().len();
        let _ = std::fs::remove_file(&path);
        assert_eq!((end.error, end.frames), (None, 6_000));
        assert_eq!(shown, 6_000);
        assert_eq!(lengths.len(), 4);
        assert!(
            lengths
                .iter()
                .flat_map(|&(end, held)| [end, held])
                .all(|seconds| (seconds - (interval * at).as_secs_f64()).abs() < 0.25),
            "{lengths:?}"
        );
        assert_eq!(size, again);
    }

    /// For each stream the end of the last thing it holds and how much it holds, in seconds.
    fn lengths(path: &Path) -> Vec<(f64, f64)> {
        // SAFETY: a reader on this thread; every output pointer is a valid local.
        unsafe {
            let reader = MFCreateSourceReaderFromURL(&HSTRING::from(path), None).unwrap();
            let count = (0..)
                .take_while(|&i| reader.GetNativeMediaType(i, 0).is_ok())
                .count();
            let mut lengths = vec![(0.0, 0.0); count];
            let all = MF_SOURCE_READER_ALL_STREAMS.0 as u32;
            reader.SetStreamSelection(all, true).unwrap();
            let mut open = count;
            while open > 0 {
                let (mut stream, mut flags, mut time, mut sample) = (0, 0, 0i64, None);
                reader
                    .ReadSample(
                        MF_SOURCE_READER_ANY_STREAM.0 as u32,
                        0,
                        Some(&mut stream),
                        Some(&mut flags),
                        Some(&mut time),
                        Some(&mut sample),
                    )
                    .unwrap();
                if let Some(sample) = sample {
                    let length = sample.GetSampleDuration().unwrap_or(0);
                    let (end, held) = &mut lengths[stream as usize];
                    *end = (time + length) as f64 / 1e7;
                    *held += length as f64 / 1e7;
                }
                open -= usize::from(flags & MF_SOURCE_READERF_ENDOFSTREAM.0 as u32 != 0);
            }
            lengths
        }
    }

    #[test]
    fn a_session_that_begins_late_in_a_long_keyframe_group_is_read_to_its_end() {
        let _media = MediaFoundation::start().unwrap();
        let audio = AudioPlan::of(&[
            ("System", AudioSource::Output(None)),
            ("Microphone", AudioSource::Input(None)),
        ]);
        let Some(recorder) = start_with(VideoCodec::H264, audio, 4) else {
            return;
        };
        let path = std::env::temp_dir().join(format!("naddle-late-{}.mp4", std::process::id()));
        let _ = std::fs::remove_file(&path);
        std::thread::sleep(Duration::from_millis(3_600));
        recorder.start_session(&path).unwrap();
        recorder.add_marker().unwrap();
        std::thread::sleep(Duration::from_secs(5));
        recorder.add_marker().unwrap();
        let end = recorder.stop_session().unwrap().wait();
        drop(recorder);
        let lengths = lengths(&path);
        let _ = std::fs::remove_file(&path);
        assert_eq!(end.error, None);
        let [first, last] = end.markers[..] else {
            panic!("{:?}", end.markers);
        };
        assert!(first.as_secs_f64() > 2.5, "began {first:?} into the group");
        assert_eq!(lengths.len(), 4);
        // The picture, the mix and both channels.
        assert!(
            lengths
                .iter()
                .flat_map(|&(end, held)| [end, held])
                .all(|seconds| (seconds - last.as_secs_f64()).abs() < 0.5),
            "{lengths:?}, stopped at {last:?}"
        );
    }

    #[test]
    fn a_file_whose_writer_was_killed_still_plays_up_to_its_last_fragment() {
        let _media = MediaFoundation::start().unwrap();
        let Some(recorder) = start(VideoCodec::H264) else {
            return;
        };
        let path = std::env::temp_dir().join(format!("naddle-killed-{}.mp4", std::process::id()));
        let copy = path.with_extension("copy.mp4");
        let _ = std::fs::remove_file(&path);
        recorder.start_session(&path).unwrap();
        std::thread::sleep(Duration::from_secs(5));
        let given = recorder.stats().submitted;
        // What a power cut would leave: the file as it is while the writer runs.
        std::fs::copy(&path, &copy).unwrap();
        let _ = recorder.stop_session().map(|e| e.wait());
        drop(recorder);
        let _ = std::fs::remove_file(&path);
        let (_, pictures, _) = inspect(&copy);
        let _ = std::fs::remove_file(&copy);
        assert!(
            pictures as u64 * 4 > given,
            "only {pictures} of {given} pictures survived"
        );
    }

    #[test]
    fn a_session_ends_whole_with_another_at_once_while_paused_and_when_the_recorder_goes() {
        let _media = MediaFoundation::start().unwrap();
        let Some(recorder) = start(VideoCodec::H264) else {
            return;
        };
        let paths = [1, 2, 3].map(|n| {
            std::env::temp_dir().join(format!("naddle-ends-{n}-{}.mp4", std::process::id()))
        });
        let second = Duration::from_secs(1);
        recorder.start_session(&paths[0]).unwrap();
        std::thread::sleep(second);
        let given = recorder.stats().submitted;
        let first = recorder.stop_session().unwrap();
        recorder.start_session(&paths[1]).unwrap();
        let first = first.wait();
        assert_eq!(first.error, None);
        assert!(first.frames >= given, "{} of {given}", first.frames);

        recorder.set_paused(true);
        std::thread::sleep(second / 2);
        let given = recorder.stats().submitted;
        let paused = recorder.stop_session().unwrap().wait();
        assert_eq!(paused.error, None);
        assert!(paused.frames >= given, "{} of {given}", paused.frames);
        recorder.set_paused(false);

        recorder.start_session(&paths[2]).unwrap();
        std::thread::sleep(second);
        let last = recorder.stop_session().unwrap();
        drop(recorder);
        let last = last.wait();
        assert_eq!(last.error, None);
        for (path, end) in paths.iter().zip([first, paused, last]) {
            let shown = picture_times(path).len();
            let _ = std::fs::remove_file(path);
            assert_eq!(shown as u64, end.frames);
        }
    }

    #[test]
    fn a_writer_that_cannot_open_its_file_ends_the_session_with_a_reason() {
        let _media = MediaFoundation::start().unwrap();
        let Some(recorder) = start(VideoCodec::H264) else {
            return;
        };
        let path = std::env::temp_dir()
            .join(format!("naddle-no-folder-{}", std::process::id()))
            .join("session.mp4");
        recorder.start_session(&path).unwrap();
        let end = recorder.stop_session().unwrap().wait();
        assert!(end.error.is_some(), "{end:?}");
        // The replay itself carries on.
        assert!(recorder.is_alive());
    }

    fn eight() -> AudioPlan {
        let names: Vec<String> = (1..=8).map(|n| format!("Channel {n}")).collect();
        let sources: Vec<_> = names
            .iter()
            .map(|n| (n.as_str(), AudioSource::Output(None)))
            .collect();
        AudioPlan::of(&sources)
    }

    #[test]
    fn eight_channels_make_nine_sound_tracks_in_a_clip_and_in_a_session() {
        let _media = MediaFoundation::start().unwrap();
        let Some(recorder) = start_with(VideoCodec::H264, eight(), 2) else {
            return;
        };
        let session =
            std::env::temp_dir().join(format!("naddle-eight-s-{}.mp4", std::process::id()));
        let clip = session.with_extension("clip.mp4");
        recorder.start_session(&session).unwrap();
        std::thread::sleep(Duration::from_secs(3));
        recorder.save(Duration::from_secs(2), &clip).unwrap();
        let frozen = recorder.freeze(Duration::from_secs(2)).unwrap();
        let end = recorder.stop_session().unwrap().wait();
        drop(recorder);
        let names: Vec<_> = end.tracks.iter().map(|t| t.name.as_str()).collect();
        assert_eq!(names.len(), 8);
        assert_eq!(names[0], "Channel 1");
        assert_eq!(frozen.tracks().len(), 8);
        let (clip_streams, ..) = inspect(&clip);
        let (session_streams, ..) = inspect(&session);
        let _ = std::fs::remove_file(&clip);
        let _ = std::fs::remove_file(&session);
        // The picture, the mix and eight channels.
        assert_eq!((clip_streams, session_streams), (10, 10));
    }

    #[test]
    fn a_channel_turned_on_or_off_while_recording_keeps_its_place_and_its_earlier_sound() {
        let _media = MediaFoundation::start().unwrap();
        let mut plan = AudioPlan::of(&[
            ("A", AudioSource::Output(None)),
            ("B", AudioSource::Output(None)),
            ("C", AudioSource::Output(None)),
        ]);
        plan.channels[1].record = false;
        let Some(recorder) = start_with(VideoCodec::H264, plan.clone(), 2) else {
            return;
        };
        let save = |name: &str| {
            let path =
                std::env::temp_dir().join(format!("naddle-live-{name}-{}.mp4", std::process::id()));
            let clip = recorder.freeze(Duration::from_secs(10)).unwrap();
            let tracks: Vec<_> = clip.tracks().iter().map(|t| t.name.clone()).collect();
            clip.write(&path).unwrap();
            let streams = inspect(&path).0;
            let _ = std::fs::remove_file(&path);
            (streams, tracks)
        };
        std::thread::sleep(Duration::from_secs(3));
        // Off for the whole clip: no track, and the others keep their order.
        assert_eq!(save("off"), (4, vec!["A".into(), "C".into()]));
        assert_eq!(
            recorder
                .channels()
                .iter()
                .map(|c| c.record)
                .collect::<Vec<_>>(),
            [true, false, true]
        );
        plan.channels[1].record = true;
        recorder.set_channels(&plan.channels);
        std::thread::sleep(Duration::from_secs(3));
        assert_eq!(save("on").1, ["A", "B", "C"]);
        // Turned off again: its earlier sound is still in the buffer, so it keeps its track.
        plan.channels[1].record = false;
        recorder.set_channels(&plan.channels);
        std::thread::sleep(Duration::from_millis(300));
        assert_eq!(save("again"), (5, vec!["A".into(), "B".into(), "C".into()]));
        assert!(recorder.channels()[1].level_percent == 0);
        assert!(recorder.channels()[0].level_percent > 0);
    }
}
