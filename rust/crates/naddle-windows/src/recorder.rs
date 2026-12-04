//! The replay pipeline: one thread owns capture and the encoder, and keeps the rolling buffer.

use crate::CapabilityError;
use crate::aac::AudioPipeline;
use crate::audio::{AudioChunk, Notices};
use crate::audio_streams::Streams;
use crate::encoder::{EncodedFrame, HardwareEncoder, Tuning, VideoFormat};
use crate::foreground::is_foreground;
use crate::media_foundation::MediaFoundation;
use crate::mp4::{BLOCK_BYTES, SAMPLE_RATE, write_mp4};
use crate::screen::{ScreenSource, SourceHandle};
use crate::session::{Session, SessionEnding, Shared};
use crate::software::SoftwareEncoder;
use crate::video::{Converter, adapter_name, create_device_on, create_texture, gpus, output_size};
use crate::voice_stage::LiveVoice;
use crate::wait::{Timer, Wake};
use naddle_core::{AudioPacket, DiskStore, Payload};
use naddle_core::{
    AudioPlan, ChannelId, ChannelMix, ChannelSet, ChannelStatus, ClipJob, ClipTrack, FocusPrivacy,
    PlannedChannel, PrivacyTimeline, RateControl, ReplayBuffer, ReplayClock, Track, VideoCodec,
    VideoFrame, VoiceSettings, faded_level, level_of_peak,
};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, Ordering};
use std::sync::mpsc::{self, Receiver, Sender, TryRecvError};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;
use std::time::Duration;
use windows::Win32::Foundation::HWND;
use windows::Win32::Graphics::Direct3D11::{ID3D11Device, ID3D11DeviceContext, ID3D11Texture2D};
use windows::Win32::Graphics::Dxgi::Common::DXGI_FORMAT_B8G8R8A8_UNORM;
use windows::Win32::Graphics::Dxgi::IDXGIAdapter1;
use windows::Win32::Graphics::Gdi::{HMONITOR, MONITOR_DEFAULTTONEAREST, MonitorFromWindow};
use windows::Win32::System::Performance::{QueryPerformanceCounter, QueryPerformanceFrequency};

#[derive(Clone, Debug)]
pub struct RecorderOptions {
    pub source: SourceHandle,
    pub frames_per_second: u32,
    pub bits_per_second: u32,
    /// The codec asked for. Where the PC cannot encode it, the clips are H.264 and `Started` says so.
    pub codec: VideoCodec,
    pub retention: Duration,
    /// Where each track's sound comes from.
    pub audio: AudioPlan,
    /// Clean-up for the channels marked as the microphone. It can change while recording.
    pub voice: VoiceSettings,
    /// Draw the mouse pointer into the picture. It can change while recording.
    pub show_cursor: bool,
    pub rate_control: RateControl,
    /// Seconds between keyframes: 1, 2 or 4.
    pub keyframe_seconds: u32,
    /// Generate a tone for each channel instead of opening a device. For `naddle-doctor bench`.
    pub synthetic_audio: bool,
    /// Record on this maker's graphics card (a PCI vendor number) instead of the default one.
    pub adapter_vendor: Option<u32>,
    /// Encode on the processor even where a graphics encoder exists.
    pub force_cpu: bool,
    /// Scale the picture down to this height, keeping its shape. `None` keeps the source size,
    /// except that the processor encoder then records at most 1080p at 30 frames a second.
    pub output_height: Option<u32>,
    /// Encode nothing, not even a first frame, until unpaused.
    pub start_paused: bool,
    /// What to do while the captured window is not in front. `None` records regardless.
    pub focus_privacy: Option<FocusPrivacy>,
    /// Keep packets in files in this folder instead of memory. `None` keeps them in memory.
    pub replay_folder: Option<PathBuf>,
    /// The most packet bytes held in memory (see `plan_buffer`); older pictures go beyond it.
    pub memory_limit_bytes: u64,
    /// A choice that was not honoured, told to the user while the recorder runs.
    pub buffer_notice: Option<String>,
}

#[derive(Clone, Debug)]
pub struct Started {
    pub width: u32,
    pub height: u32,
    /// The rate actually recorded, which the processor encoder may lower.
    pub frames_per_second: u32,
    pub encoder: String,
    /// The codec in use, which differs from the one asked for when this PC cannot encode that.
    pub codec: VideoCodec,
    /// The graphics card capture and encoding run on.
    pub adapter: String,
    /// Sound channels that could not be opened, with the reason.
    pub missing_audio: Vec<String>,
}

/// Frame counts since start: pictures given to the encoder, and due frames skipped because the
/// encoder was busy.
#[derive(Clone, Copy, Debug, Default)]
pub struct Stats {
    pub submitted: u64,
    pub dropped: u64,
}

#[derive(Default)]
struct Counters {
    submitted: AtomicU64,
    dropped: AtomicU64,
    /// Audio problems, which the streams update from their own threads.
    notices: Arc<Notices>,
    /// The session being recorded, or the last one until it is collected.
    session: Mutex<Option<Arc<Shared>>>,
}

/// What one channel shows the app, shared with the capture thread.
struct ChannelLive {
    name: String,
    record: AtomicBool,
    /// The newest peak: its level in the low 8 bits, the microseconds it was heard at above.
    peak: AtomicU64,
}

impl ChannelLive {
    fn raise(&self, level: u8, at: Duration) {
        if level > self.level(at) {
            self.peak.store(
                (at.as_micros() as u64) << 8 | u64::from(level),
                Ordering::Relaxed,
            );
        }
    }

    /// The peak, after falling by itself since it was heard.
    fn level(&self, at: Duration) -> u8 {
        let stored = self.peak.load(Ordering::Relaxed);
        let heard = Duration::from_micros(stored >> 8);
        faded_level(stored as u8, at.saturating_sub(heard))
    }
}

struct Frozen {
    format: VideoFormat,
    /// The sound tracks of the file, in order.
    tracks: Vec<Track>,
    /// The channels behind the tracks after the mix, for the info kept beside the clip.
    info: Vec<ClipTrack>,
    /// How the audio packets are described to the file.
    audio_config: Vec<u8>,
    job: ClipJob,
    /// Marker times as offsets from the clip start.
    markers: Vec<Duration>,
}

enum Command {
    Pause(bool),
    Channels(Vec<ChannelMix>),
    Cursor(bool),
    Marker,
    Privacy(FocusPrivacy),
    Save(Duration, Sender<Result<Frozen, String>>),
    Finished(u64),
    StartSession(PathBuf, Sender<Result<(), String>>),
    StopSession,
    Stop,
}

/// Whichever way pictures are turned into H.264 or HEVC (the processor makes only H.264).
pub(crate) enum Video {
    Graphics(Box<(Converter, HardwareEncoder)>),
    Processor(Box<SoftwareEncoder>),
}

impl Video {
    /// The graphics encoder for `format.codec`, or with `processor` the processor (H.264).
    pub(crate) fn open(
        device: &ID3D11Device,
        context: &ID3D11DeviceContext,
        source: (u32, u32),
        format: VideoFormat,
        processor: bool,
    ) -> Result<Self, CapabilityError> {
        if processor {
            return SoftwareEncoder::new(device, context, source, format)
                .map(|encoder| Self::Processor(Box::new(encoder)));
        }
        let converter = Converter::new(
            device,
            context,
            source,
            (format.width, format.height),
            format.frames_per_second,
        )?;
        let encoder = HardwareEncoder::new(device, format)?;
        Ok(Self::Graphics(Box::new((converter, encoder))))
    }

    pub(crate) fn name(&self) -> String {
        match self {
            Self::Graphics(parts) => parts.1.name.clone(),
            Self::Processor(encoder) => format!("{} (processor)", encoder.name),
        }
    }

    /// Scales a source of a new size into the same output. Without a video processor the caller
    /// keeps the old picture size and the change is cropped or padded.
    fn rescale(
        &mut self,
        device: &ID3D11Device,
        context: &ID3D11DeviceContext,
        source: (u32, u32),
    ) -> Result<bool, CapabilityError> {
        match self {
            Self::Graphics(parts) => {
                let format = &parts.1.format()?;
                parts.0 = Converter::new(
                    device,
                    context,
                    source,
                    (format.width, format.height),
                    format.frames_per_second,
                )?;
                Ok(true)
            }
            Self::Processor(encoder) => encoder.rescale(device, source),
        }
    }

    pub(crate) fn ready(&self) -> bool {
        match self {
            Self::Graphics(parts) => parts.1.ready() && parts.0.ready(),
            Self::Processor(_) => true,
        }
    }

    pub(crate) fn submit(
        &mut self,
        picture: Option<&ID3D11Texture2D>,
        time: Duration,
        duration: Duration,
    ) -> Result<(), CapabilityError> {
        match self {
            Self::Graphics(parts) => {
                let converted = parts.0.convert(picture, time)?;
                parts.1.submit(&converted, time, duration)
            }
            Self::Processor(encoder) => encoder.submit(picture, time, duration),
        }
    }

    pub(crate) fn poll(&mut self, output: &mut Vec<EncodedFrame>) -> Result<(), CapabilityError> {
        match self {
            Self::Graphics(parts) => {
                let first = output.len();
                parts.1.poll(output)?;
                for frame in &output[first..] {
                    parts.0.release_through(frame.time);
                }
                Ok(())
            }
            Self::Processor(encoder) => {
                encoder.poll(output);
                Ok(())
            }
        }
    }

    pub(crate) fn format(&self) -> Result<VideoFormat, CapabilityError> {
        match self {
            Self::Graphics(parts) => parts.1.format(),
            Self::Processor(encoder) => encoder.format(),
        }
    }

    /// Takes every frame still inside the encoder. No pictures can follow.
    pub(crate) fn finish(&mut self, output: &mut Vec<EncodedFrame>) -> Result<(), CapabilityError> {
        match self {
            Self::Graphics(parts) => parts.1.finish(output),
            Self::Processor(encoder) => {
                encoder.finish()?;
                encoder.poll(output);
                Ok(())
            }
        }
    }
}

/// Everything tied to one graphics card: device, capture, and the encoder on it.
struct Pipeline {
    device: ID3D11Device,
    context: ID3D11DeviceContext,
    screen: ScreenSource,
    captured: ID3D11Texture2D,
    video: Video,
    size: (u32, u32),
    frames_per_second: u32,
    codec: VideoCodec,
}

impl Pipeline {
    /// `codec` is what the card's encoder makes; `None` encodes H.264 on the processor instead.
    fn open(
        adapter: Option<&IDXGIAdapter1>,
        options: &RecorderOptions,
        codec: Option<VideoCodec>,
    ) -> Result<Self, CapabilityError> {
        let processor = codec.is_none();
        let codec = codec.unwrap_or(VideoCodec::H264);
        let (device, context) = create_device_on(adapter)?;
        let screen = ScreenSource::start(&device, options.source, options.show_cursor)?;
        let size = output_size((screen.width, screen.height), options.output_height);
        // The processor encoder cannot keep up with big pictures at high rates, least of all when
        // the processor also does the graphics card's work (no adapter: no graphics driver).
        let capped = processor && options.output_height.is_none();
        let size = if capped {
            output_size(size, Some(if adapter.is_some() { 1080 } else { 720 }))
        } else {
            size
        };
        let frames_per_second = if capped {
            options.frames_per_second.min(30)
        } else {
            options.frames_per_second
        };
        let captured = create_texture(
            &device,
            screen.width,
            screen.height,
            DXGI_FORMAT_B8G8R8A8_UNORM,
        )?;
        let video = Video::open(
            &device,
            &context,
            (screen.width, screen.height),
            VideoFormat {
                width: size.0,
                height: size.1,
                frames_per_second,
                bits_per_second: options.bits_per_second,
                codec,
                tuning: Tuning {
                    rate_control: options.rate_control,
                    keyframe_seconds: options.keyframe_seconds,
                },
                sequence_header: Vec::new(),
            },
            processor,
        )?;
        Ok(Self {
            device,
            context,
            screen,
            captured,
            video,
            size,
            frames_per_second,
            codec,
        })
    }
}

/// The card that drives the captured display first, then the others: a hardware encoder on any
/// card beats the processor. With HEVC asked for, HEVC on each card comes before H.264 on any. A chosen maker narrows the list to its cards.
fn open_pipeline(options: &RecorderOptions) -> Result<Pipeline, CapabilityError> {
    let monitor = match options.source {
        SourceHandle::Monitor(monitor) => Some(HMONITOR(monitor as *mut _)),
        // SAFETY: a stale handle gives no monitor rather than a fault.
        SourceHandle::Window(window) => {
            Some(unsafe { MonitorFromWindow(HWND(window as *mut _), MONITOR_DEFAULTTONEAREST) })
        }
        SourceHandle::Synthetic(..) | SourceHandle::SyntheticHdr(..) => None,
    };
    let cards = gpus(monitor, options.adapter_vendor)?;
    let mut refusals = Vec::new();
    if !options.force_cpu {
        let mut codecs = vec![VideoCodec::H264];
        if options.codec == VideoCodec::Hevc {
            codecs.insert(0, VideoCodec::Hevc);
        }
        for codec in codecs {
            for card in &cards {
                match Pipeline::open(Some(card), options, Some(codec)) {
                    Ok(pipeline) => return Ok(pipeline),
                    Err(error) => refusals.push(format!("{codec:?}: {}", error.0)),
                }
            }
        }
    }
    // Without a graphics driver the only "card" is Windows' basic display adapter, which cannot make
    // a video device, so the last try lets Windows choose and falls back to its software renderer.
    for card in cards.first().map(Some).into_iter().chain([None]) {
        match Pipeline::open(card, options, None) {
            Ok(pipeline) => return Ok(pipeline),
            Err(error) => refusals.push(format!("on the processor: {error}")),
        }
    }
    Err(CapabilityError(refusals.join("; ")))
}

/// Commands to the capture thread; each one also wakes it.
#[derive(Clone)]
struct Commands {
    sender: Sender<Command>,
    wake: Arc<Wake>,
}

impl Commands {
    fn send(&self, command: Command) -> Result<(), mpsc::SendError<Command>> {
        let sent = self.sender.send(command);
        self.wake.set();
        sent
    }
}

pub struct Recorder {
    commands: Commands,
    thread: Option<JoinHandle<()>>,
    alive: Arc<AtomicBool>,
    masked: Arc<AtomicBool>,
    buffered: Arc<AtomicU32>,
    counters: Arc<Counters>,
    failure: Arc<Mutex<Option<String>>>,
    channels: Arc<Vec<ChannelLive>>,
    voice: LiveVoice,
    pub started: Started,
}

/// The performance counter, which stamps both captured frames and audio.
pub(crate) fn now() -> Duration {
    let mut counter = 0;
    let mut frequency = 0;
    // SAFETY: both outputs are valid; these calls cannot fail on supported Windows.
    unsafe {
        let _ = QueryPerformanceCounter(&mut counter);
        let _ = QueryPerformanceFrequency(&mut frequency);
    }
    let nanos = i128::from(counter) * 1_000_000_000 / i128::from(frequency.max(1));
    Duration::from_nanos(nanos as u64)
}

impl Recorder {
    pub fn start(options: RecorderOptions) -> Result<Self, CapabilityError> {
        let (sender, inbox) = mpsc::channel();
        let wake = Arc::new(Wake::new()?);
        let commands = Commands {
            sender,
            wake: wake.clone(),
        };
        let (ready, started) = mpsc::channel();
        let alive = Arc::new(AtomicBool::new(true));
        let failure = Arc::new(Mutex::new(None));
        let channels = Arc::new(
            options
                .audio
                .channels
                .iter()
                .map(|c| ChannelLive {
                    name: c.name.clone(),
                    record: AtomicBool::new(c.record),
                    peak: AtomicU64::new(0),
                })
                .collect::<Vec<_>>(),
        );
        let shown = channels.clone();
        let voice = Arc::new(Mutex::new(options.voice));
        let cleaning = voice.clone();
        let masked = Arc::new(AtomicBool::new(false));
        let masking = masked.clone();
        let buffered = Arc::new(AtomicU32::new(0));
        let filling = buffered.clone();
        let counters = Arc::new(Counters::default());
        let counting = counters.clone();
        let (running, reason) = (alive.clone(), failure.clone());
        let thread = std::thread::spawn(move || {
            if let Err(error) = run(
                options,
                (&inbox, &wake),
                &ready,
                &running,
                &masking,
                &filling,
                (&counting, &shown, &cleaning),
            ) {
                // Before readiness this answers `start`; afterwards nobody is listening.
                let _ = ready.send(Err(CapabilityError(error.0.clone())));
                *reason.lock().unwrap_or_else(|p| p.into_inner()) = Some(error.0);
            }
            running.store(false, Ordering::SeqCst);
        });
        let started = started
            .recv()
            .map_err(|_| CapabilityError("the capture thread ended during startup".into()))??;
        Ok(Self {
            commands,
            thread: Some(thread),
            alive,
            masked,
            buffered,
            counters,
            failure,
            channels,
            voice,
            started,
        })
    }

    /// False once the target closed or capture failed.
    pub fn is_alive(&self) -> bool {
        self.alive.load(Ordering::SeqCst)
    }

    /// Every sound channel, with whether it records and how loud it is now.
    pub fn channels(&self) -> Vec<ChannelStatus> {
        let at = now();
        self.channels
            .iter()
            .map(|c| {
                let record = c.record.load(Ordering::Relaxed);
                ChannelStatus {
                    name: c.name.clone(),
                    record,
                    level_percent: if record { c.level(at) } else { 0 },
                }
            })
            .collect()
    }

    /// Applies record, in mix, volume and delay to the running channels, which must be the ones
    /// the recorder started with. Never waits: a stream that has to open does so on its own
    /// thread, and the picture is not held up.
    pub fn set_channels(&self, channels: &[PlannedChannel]) {
        if channels.len() != self.channels.len() {
            return;
        }
        for (live, channel) in self.channels.iter().zip(channels) {
            live.record.store(channel.record, Ordering::Relaxed);
        }
        let _ = self.commands.send(Command::Channels(
            channels.iter().map(PlannedChannel::mix).collect(),
        ));
    }

    /// Changes the microphone clean-up of the running channels. The device stays open, and the
    /// sound stays in line with the picture whether or not suppression adds its delay.
    pub fn set_voice(&self, voice: &VoiceSettings) {
        *self.voice.lock().unwrap_or_else(|p| p.into_inner()) = *voice;
    }

    /// Shows or hides the mouse pointer in the picture, from the next frame.
    pub fn set_cursor(&self, show: bool) {
        let _ = self.commands.send(Command::Cursor(show));
    }

    /// Sound that is missing or from another device than chosen, in words; `None` when all is
    /// as asked. It clears when the cause goes away.
    pub fn audio_notice(&self) -> Option<String> {
        self.counters.notices.text()
    }

    pub fn failure(&self) -> Option<String> {
        self.failure
            .lock()
            .unwrap_or_else(|p| p.into_inner())
            .clone()
    }

    pub fn set_paused(&self, paused: bool) {
        let _ = self.commands.send(Command::Pause(paused));
    }

    /// Stamps the current moment into the replay. Errors when capture has stopped.
    pub fn add_marker(&self) -> Result<(), CapabilityError> {
        self.commands
            .send(Command::Marker)
            .map_err(|_| CapabilityError("capture has stopped".into()))
    }

    pub fn set_focus_privacy(&self, policy: FocusPrivacy) {
        let _ = self.commands.send(Command::Privacy(policy));
    }

    /// True while privacy is masking or pausing capture.
    pub fn is_masked(&self) -> bool {
        self.masked.load(Ordering::SeqCst)
    }

    /// Whole seconds of replay held.
    pub fn buffered_seconds(&self) -> u32 {
        self.buffered.load(Ordering::SeqCst)
    }

    pub fn stats(&self) -> Stats {
        Stats {
            submitted: self.counters.submitted.load(Ordering::SeqCst),
            dropped: self.counters.dropped.load(Ordering::SeqCst),
        }
    }

    /// Starts writing everything from the newest keyframe on to one fragmented MP4 at `path`,
    /// beside the replay. The file is finished when the session stops, ends by itself, or the
    /// recorder goes.
    pub fn start_session(&self, path: &Path) -> Result<(), CapabilityError> {
        let stopped = || CapabilityError("capture has stopped".into());
        let (reply, answer) = mpsc::channel();
        self.commands
            .send(Command::StartSession(path.to_path_buf(), reply))
            .map_err(|_| stopped())?;
        answer
            .recv_timeout(Duration::from_secs(5))
            .map_err(|_| stopped())?
            .map_err(CapabilityError)
    }

    /// Seconds recorded so far, while a session runs. `None` when there is none, or it has ended.
    pub fn session_seconds(&self) -> Option<u32> {
        let slot = self
            .counters
            .session
            .lock()
            .unwrap_or_else(|p| p.into_inner());
        slot.as_ref()
            .filter(|shared| !shared.is_done())
            .map(|shared| shared.seconds())
    }

    /// Asks the session to finish, if there is one (running or ended by itself), and hands back
    /// the way to wait for its file.
    pub fn stop_session(&self) -> Option<SessionEnding> {
        let _ = self.commands.send(Command::StopSession);
        self.counters
            .session
            .lock()
            .unwrap_or_else(|p| p.into_inner())
            .take()
            .map(SessionEnding)
    }

    /// Writes the last `window` to `path`. Capture continues while the file is written.
    pub fn save(&self, window: Duration, path: &Path) -> Result<(), CapabilityError> {
        self.freeze(window)?.write(path)
    }

    /// Takes the last `window` out of the buffer, to be written whenever convenient, even after
    /// the recorder has gone.
    pub fn freeze(&self, window: Duration) -> Result<Clip, CapabilityError> {
        let stopped = || CapabilityError("capture has stopped".into());
        let (reply, answer) = mpsc::channel();
        self.commands
            .send(Command::Save(window, reply))
            .map_err(|_| stopped())?;
        let frozen = answer
            .recv_timeout(Duration::from_secs(5))
            .map_err(|_| stopped())?
            .map_err(CapabilityError)?;
        Ok(Clip {
            frozen,
            commands: self.commands.clone(),
        })
    }
}

/// A frozen stretch of replay.
pub struct Clip {
    frozen: Frozen,
    commands: Commands,
}

impl Clip {
    /// The channels behind the tracks after the mix, in file order.
    pub fn tracks(&self) -> &[ClipTrack] {
        &self.frozen.info
    }

    /// Marker times as offsets from the start of the clip.
    pub fn markers(&self) -> &[Duration] {
        &self.frozen.markers
    }

    pub fn write(self, path: &Path) -> Result<(), CapabilityError> {
        write_mp4(
            path,
            &self.frozen.format,
            &self.frozen.audio_config,
            &self.frozen.job,
            &self.frozen.tracks,
        )
    }
}

impl Drop for Clip {
    fn drop(&mut self) {
        let _ = self.commands.send(Command::Finished(self.frozen.job.id));
    }
}

impl Drop for Recorder {
    fn drop(&mut self) {
        let _ = self.commands.send(Command::Stop);
        if let Some(thread) = self.thread.take() {
            let _ = thread.join();
        }
    }
}

/// How long a stopped session may wait for its last pictures.
const LAST_PICTURES: Duration = Duration::from_secs(2);

/// A session that has been stopped, but whose last pictures are still in the encoder or, where
/// encoding is slow, not made yet.
struct Ending {
    session: Session,
    /// The clip time it was stopped at.
    until: Duration,
    give_up: Duration,
}

/// Lets `session` go on until its file has the picture of `until`.
fn end_session(ending: &mut Option<Ending>, session: Session, until: Option<Duration>) {
    let new = Ending {
        session,
        until: until.unwrap_or_default(),
        give_up: now() + LAST_PICTURES,
    };
    if let Some(earlier) = ending.replace(new) {
        earlier.session.close();
    }
}

fn place(store: &mut Option<DiskStore>, payload: Payload) -> Payload {
    match store {
        Some(store) => store.place(payload),
        None => payload,
    }
}

fn run(
    options: RecorderOptions,
    (inbox, wake): (&Receiver<Command>, &Wake),
    ready: &Sender<Result<Started, CapabilityError>>,
    alive: &AtomicBool,
    masked: &AtomicBool,
    buffered: &AtomicU32,
    (counters, shown, voice): (&Counters, &Arc<Vec<ChannelLive>>, &LiveVoice),
) -> Result<(), CapabilityError> {
    let _media = MediaFoundation::start()?;
    let Pipeline {
        device,
        context,
        screen,
        mut captured,
        video: mut encoder,
        size,
        frames_per_second,
        codec,
    } = open_pipeline(&options)?;
    let timer = Timer::new()?;
    let (sink, sound) = mpsc::channel::<AudioChunk>();
    let notices = counters.notices.clone();
    if codec != options.codec {
        let why = if options.force_cpu {
            "The processor encoder makes only H.264, so clips are H.264."
        } else {
            "This PC cannot encode HEVC, so clips are H.264."
        };
        notices.set("codec", why.into());
    }
    if options.audio.process_audio_unsupported {
        notices.set(
            "process",
            "This Windows cannot record one program's sound, so everything the speakers play is recorded."
                .into(),
        );
    }
    // Only channels that record open a device. All of them open together.
    let mut streams = Streams::new(
        &options.audio.channels,
        sink,
        notices.clone(),
        options.synthetic_audio,
        voice.clone(),
    );
    for channel in options.audio.channels.iter().filter(|c| c.record) {
        streams.want(usize::from(channel.id.0), true);
    }
    let mut missing_audio = streams.settle();
    // What each channel does now; the assembler holds its own copy.
    let mut mixes = options.audio.mixes();
    let names: Vec<String> = options
        .audio
        .channels
        .iter()
        .map(|c| c.name.clone())
        .collect();
    // Every channel has its own sound track, silent while it is off. Without an AAC encoder
    // there is no audio.
    let mut audio = if mixes.is_empty() {
        None
    } else {
        match AudioPipeline::new(&mixes) {
            Ok(pipeline) => Some(pipeline),
            Err(error) => {
                missing_audio.push(format!("AAC encoder: {error}"));
                notices.clear_all();
                notices.set(
                    "aac",
                    "No sound: Windows could not start the audio encoder.".into(),
                );
                streams.clear();
                None
            }
        }
    };
    // Kept apart, since the buffer still holds packets if the encoder later fails.
    let audio_config = audio
        .as_ref()
        .map(|a| a.user_data.clone())
        .unwrap_or_default();

    let interval = Duration::from_secs(1) / frames_per_second;
    let mut replay =
        ReplayBuffer::new(options.retention, 2).with_memory_limit(options.memory_limit_bytes);
    // Only this thread places packets, so the encoder never waits for the disk.
    let mut store = options.replay_folder.as_deref().map(DiskStore::open);
    let mut disk_failed = false;
    if let Some(text) = &options.buffer_notice {
        notices.set("buffer plan", text.clone());
    }
    let epoch = now();
    let mut clock = ReplayClock::new(epoch);
    let mut paused = options.start_paused;
    if paused {
        clock.pause(epoch);
    }
    let channel_set = |keep: fn(&PlannedChannel) -> bool| -> ChannelSet {
        options
            .audio
            .channels
            .iter()
            .filter(|c| keep(c))
            .map(|c| c.id)
            .collect()
    };
    let mut privacy = PrivacyTimeline::new(channel_set(|_| true), channel_set(|c| c.voice));
    let mut focus_privacy = options.focus_privacy;
    // What is in force now because the window is not in front.
    let mut policy = None;
    let mut holding = paused;
    let _ = ready.send(Ok(Started {
        width: size.0,
        height: size.1,
        frames_per_second,
        encoder: encoder.name(),
        codec,
        adapter: adapter_name(&device),
        missing_audio,
    }));

    let mut next = epoch;
    let mut have_picture = false;
    let mut ended = false;
    // Clip time of the last picture handed to the encoder.
    let mut last_time: Option<Duration> = None;
    // Clip time of the last picture that came out of it.
    let mut last_out: Option<Duration> = None;
    let mut encoded = Vec::new();
    // Dropped last-but-before-return, which finishes its file.
    let mut session: Option<Session> = None;
    let mut ending: Option<Ending> = None;
    loop {
        // The PC slept since the last pass: the clip goes on as if it had not.
        let woke = now();
        if clock.awake(woke) {
            next = woke;
        }
        // Before the commands, so that a save or the end of a session has every finished picture.
        encoder.poll(&mut encoded)?;
        for frame in encoded.drain(..) {
            last_out = Some(frame.time);
            // An out-of-order frame would corrupt the file; it is left out.
            if let Ok(Some(frame)) = replay.push_video(VideoFrame {
                start: frame.time,
                duration: interval,
                keyframe: frame.keyframe,
                data: place(&mut store, frame.data.into()),
            }) {
                let stopping = ending.iter_mut().map(|ending| &mut ending.session);
                for session in session.iter_mut().chain(stopping) {
                    session.push_video(&frame);
                }
            }
        }
        if let Some(done) = ending.take_if(|ending| {
            // With no new pictures on their way, those already given are all there will be.
            let last = if ended || holding || !have_picture {
                last_time
            } else {
                Some(ending.until)
            };
            let complete = last.is_none_or(|t| last_out.is_some_and(|out| out + interval / 2 >= t));
            complete || woke >= ending.give_up
        }) {
            done.session.close();
        }
        loop {
            match inbox.try_recv() {
                Ok(Command::StartSession(path, reply)) => {
                    let started = if session.is_some() {
                        Err("already recording".to_string())
                    } else if ended {
                        Err("capture has stopped".to_string())
                    } else {
                        encoder.format().map_err(|e| e.0).map(|format| {
                            notices.clear("session");
                            // Every channel gets a track, so one that is off now can be turned
                            // on during the session. Without the audio encoder: only the picture.
                            let (tracks, info) = if audio.is_some() {
                                (
                                    file_tracks(mixes.len(), |_| true),
                                    clip_tracks(&names, &mixes, |_| true),
                                )
                            } else {
                                (Vec::new(), Vec::new())
                            };
                            let mut started =
                                Session::start(path, format, audio_config.clone(), tracks, info);
                            // Begins with the newest keyframe the replay holds, so that nothing
                            // after the key press is missed.
                            if let Ok((job, markers)) = replay.save_last(Duration::ZERO) {
                                started.push_held(&job);
                                markers
                                    .iter()
                                    .for_each(|&at| started.push_marker(job.zero + at));
                                replay.finished(job.id);
                            }
                            *counters.session.lock().unwrap_or_else(|p| p.into_inner()) =
                                Some(started.shared());
                            session = Some(started);
                        })
                    };
                    let _ = reply.send(started);
                }
                Ok(Command::StopSession) => {
                    if let Some(session) = session.take() {
                        end_session(&mut ending, session, clock.map(now()).or(last_time));
                    }
                }
                Ok(Command::Pause(pause)) => paused = pause,
                Ok(Command::Cursor(show)) => screen.set_cursor(show),
                Ok(Command::Channels(new)) => {
                    for (index, (old, new)) in mixes.iter().zip(&new).enumerate() {
                        if old.on != new.on {
                            streams.want(index, new.on);
                        }
                    }
                    if let Some(audio) = audio.as_mut() {
                        audio.set_channels(&new);
                    }
                    mixes = new;
                }
                Ok(Command::Marker) => {
                    if !paused
                        && !ended
                        && let Some(at) = clock.map(now())
                    {
                        replay.push_marker(at);
                        if let Some(session) = session.as_ref() {
                            session.push_marker(at);
                        }
                    }
                }
                // Only a recorder that follows focus has a policy to change.
                Ok(Command::Privacy(chosen)) => {
                    focus_privacy = focus_privacy.map(|_| chosen);
                }
                Ok(Command::Save(window, reply)) => {
                    let frozen = encoder.format().map_err(|e| e.0).and_then(|format| {
                        let (job, markers) = replay
                            .save_last(window)
                            .map_err(|error| format!("nothing to save: {error:?}"))?;
                        // A channel is left out only if it is off now and the clip holds none of
                        // its sound.
                        let kept = |index: usize| {
                            mixes[index].on
                                || job.audio.iter().any(|p| {
                                    p.live && p.track == Track::Channel(ChannelId(index as u8))
                                })
                        };
                        let (tracks, info) = if audio.is_some() {
                            (
                                file_tracks(mixes.len(), kept),
                                clip_tracks(&names, &mixes, kept),
                            )
                        } else {
                            (Vec::new(), Vec::new())
                        };
                        Ok(Frozen {
                            format,
                            tracks,
                            info,
                            audio_config: audio_config.clone(),
                            job,
                            markers,
                        })
                    });
                    let _ = reply.send(frozen);
                }
                Ok(Command::Finished(job)) => replay.finished(job),
                Ok(Command::Stop) | Err(TryRecvError::Disconnected) => return Ok(()),
                Err(TryRecvError::Empty) => break,
            }
        }
        // The window has gone: capture ends, but the buffer stays until the recorder is dropped.
        if !ended && screen.closed() {
            ended = true;
            alive.store(false, Ordering::SeqCst);
            streams.clear();
            if let Some(session) = session.take() {
                end_session(&mut ending, session, last_time);
            }
        }
        if ended {
            timer.sleep(wake, Duration::from_millis(200));
            continue;
        }
        // Decided before any audio or picture from this moment is handled.
        let wanted = match options.source {
            SourceHandle::Window(window) if !is_foreground(window) => focus_privacy,
            _ => None,
        };
        if wanted != policy {
            policy = wanted;
            privacy.change(now(), policy);
            masked.store(
                matches!(
                    policy,
                    Some(FocusPrivacy::MaskVideoKeepMic | FocusPrivacy::PauseCapture)
                ),
                Ordering::SeqCst,
            );
        }
        let hold = paused || policy == Some(FocusPrivacy::PauseCapture);
        if hold != holding {
            holding = hold;
            if hold {
                clock.pause(now());
            } else {
                clock.resume(now());
                next = now();
            }
        }
        // Windows delivers a frame only when something changes, so the last one is re-encoded
        // to keep a steady frame rate.
        have_picture |= screen.copy_latest(&context, &captured)?;
        if let Some((width, height)) = screen.take_resize()
            && encoder.rescale(&device, &context, (width, height))?
        {
            captured = create_texture(&device, width, height, DXGI_FORMAT_B8G8R8A8_UNORM)?;
            have_picture = false;
        }
        if !disk_failed && store.as_ref().is_some_and(|s| s.failure().is_some()) {
            disk_failed = true;
            notices.set(
                "buffer",
                "The replay is kept in memory and may be shorter: the disk could not keep up."
                    .into(),
            );
        }
        // A session that failed has said why; the replay goes on without it.
        if let Some(why) = session.as_ref().and_then(|s| s.shared().reason()) {
            notices.set("session", format!("Recording stopped: {why}"));
            if let Some(session) = session.take() {
                session.close();
            }
        }
        buffered.store(replay.span().as_secs() as u32, Ordering::SeqCst);
        let present = now();
        let mut busy = false;
        if have_picture && present >= next {
            // Just after a pause the cadence can land almost on the previous picture; two frames
            // that close upset players, so the second one is skipped.
            let due = clock
                .map(next)
                .filter(|&time| last_time.is_none_or(|last| time >= last + interval * 3 / 4));
            match due {
                // A busy encoder is given until the next frame is due before this one is dropped.
                Some(_) if !encoder.ready() && present < next + interval => busy = true,
                due => {
                    if due.is_some() && !encoder.ready() {
                        counters.dropped.fetch_add(1, Ordering::Relaxed);
                    }
                    if let Some(time) = due.filter(|_| encoder.ready()) {
                        last_time = Some(time);
                        counters.submitted.fetch_add(1, Ordering::Relaxed);
                        // Masking encodes black: the converter's background, with no input.
                        let masked = policy == Some(FocusPrivacy::MaskVideoKeepMic);
                        encoder.submit((!masked).then_some(&captured), time, interval)?;
                    }
                    next += interval;
                }
            }
            // After a stall, resume at the present rather than encoding a burst.
            if present > next + interval * 4 {
                let missed = (present - next).as_nanos() / interval.as_nanos();
                counters.dropped.fetch_add(missed as u64, Ordering::Relaxed);
                next = present;
            }
        }
        // Failures say why through their own notice.
        streams.poll();
        for chunk in sound.try_iter() {
            let index = usize::from(chunk.channel.0);
            // A channel that was just turned off is silent at once, sound already on its way
            // included.
            if !mixes.get(index).is_some_and(|mix| mix.on) {
                continue;
            }
            let blocks = chunk.data.len() as u64 / u64::from(BLOCK_BYTES);
            let duration = Duration::from_nanos(blocks * 1_000_000_000 / u64::from(SAMPLE_RATE));
            // Judged by when it was captured, not by when it arrived here.
            let until = chunk.captured_at + duration;
            if !privacy.allows(chunk.channel, chunk.captured_at, until) {
                continue;
            }
            // A buffer that touches a pause is dropped whole.
            let (Some(start), Some(end)) = (
                clock.map(chunk.captured_at),
                clock.map(chunk.captured_at + duration),
            ) else {
                continue;
            };
            if end - start == duration
                && let Some(audio) = audio.as_mut()
            {
                let pcm: Vec<i16> = chunk
                    .data
                    .chunks_exact(2)
                    .map(|pair| i16::from_le_bytes([pair[0], pair[1]]))
                    .collect();
                let peak = pcm.iter().fold(0, |top, s| top.max(s.unsigned_abs()));
                shown[index].raise(level_of_peak(peak), present);
                audio.push(chunk.channel, start, &pcm);
            }
        }
        // A silent device sends nothing, so time itself completes the frames.
        if let (Some(pipeline), Some(at)) = (audio.as_mut(), clock.map(now())) {
            match pipeline.advance(at) {
                Ok(packets) => packets.into_iter().for_each(|p| {
                    let packet = replay.push_audio(AudioPacket {
                        data: place(&mut store, p.data),
                        ..p
                    });
                    if let Some(session) = session.as_mut() {
                        session.push_audio(&packet);
                    }
                    if let Some(ending) = ending.as_mut().filter(|e| packet.start < e.until) {
                        ending.session.push_audio(&packet);
                    }
                }),
                // The picture is what matters: keep recording it, and say the sound is gone.
                Err(_) => {
                    audio = None;
                    streams.clear();
                    notices.clear_all();
                    notices.set("aac", "Sound stopped: the audio encoder failed.".into());
                }
            }
        }
        // Sleep until the next frame is due; commands cut the sleep short.
        let mut delay = if holding {
            Duration::from_millis(50)
        } else if !have_picture {
            Duration::from_millis(4)
        } else if busy {
            Duration::from_millis(2)
        } else {
            next.saturating_sub(now())
        };
        // Focus changes are noticed by polling, so keep that quick.
        if focus_privacy.is_some() && matches!(options.source, SourceHandle::Window(_)) {
            delay = delay.min(Duration::from_millis(10));
        }
        timer.sleep(wake, delay);
    }
}

/// The sound tracks of a file: the mix when there are two channels or more, then each kept channel.
fn file_tracks(channels: usize, keep: impl Fn(usize) -> bool) -> Vec<Track> {
    let kept = (0..channels)
        .filter(|&n| keep(n))
        .map(|n| Track::Channel(ChannelId(n as u8)));
    let mix = (channels > 1).then_some(Track::Mix);
    mix.into_iter().chain(kept).collect()
}

/// What is kept beside a clip about its channels, in file order.
fn clip_tracks(
    names: &[String],
    mixes: &[ChannelMix],
    keep: impl Fn(usize) -> bool,
) -> Vec<ClipTrack> {
    (0..mixes.len())
        .filter(|&n| keep(n))
        .map(|n| ClipTrack {
            name: names[n].clone(),
            in_mix: mixes[n].in_mix,
            volume_percent: mixes[n].volume_percent,
        })
        .collect()
}
