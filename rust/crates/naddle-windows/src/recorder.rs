//! The replay pipeline: one thread owns capture and the encoder, and keeps the rolling buffer.

use crate::CapabilityError;
use crate::audio::{AudioChunk, AudioStream};
use crate::encoder::{H264Encoder, VideoFormat};
use crate::media_foundation::MediaFoundation;
use crate::mp4::{BLOCK_BYTES, SAMPLE_RATE, write_mp4};
use crate::screen::{ScreenSource, SourceHandle};
use crate::video::{Converter, create_device};
use naddle_core::{AudioPacket, AudioRoute, ClipJob, ReplayBuffer, ReplayClock, VideoFrame};
use std::path::Path;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{self, Receiver, Sender, TryRecvError};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;
use std::time::Duration;
use windows::Win32::System::Performance::{QueryPerformanceCounter, QueryPerformanceFrequency};

#[derive(Clone, Debug)]
pub struct RecorderOptions {
    pub source: SourceHandle,
    pub frames_per_second: u32,
    pub bits_per_second: u32,
    pub retention: Duration,
    /// `System` records the default output, `Microphone` the default microphone.
    pub routes: Vec<AudioRoute>,
    /// Encode nothing, not even a first frame, until unpaused.
    pub start_paused: bool,
}

#[derive(Clone, Debug)]
pub struct Started {
    pub width: u32,
    pub height: u32,
    pub encoder: String,
    /// Audio routes that could not be opened, with the reason.
    pub missing_audio: Vec<String>,
}

struct Frozen {
    format: VideoFormat,
    job: ClipJob,
}

enum Command {
    Pause(bool),
    Save(Duration, Sender<Result<Frozen, String>>),
    Finished(u64),
    Stop,
}

pub struct Recorder {
    commands: Sender<Command>,
    thread: Option<JoinHandle<()>>,
    alive: Arc<AtomicBool>,
    failure: Arc<Mutex<Option<String>>>,
    routes: Vec<AudioRoute>,
    pub started: Started,
}

/// The performance counter, which stamps both captured frames and audio.
fn now() -> Duration {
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
        let (commands, inbox) = mpsc::channel();
        let (ready, started) = mpsc::channel();
        let alive = Arc::new(AtomicBool::new(true));
        let failure = Arc::new(Mutex::new(None));
        let routes = options.routes.clone();
        let (running, reason) = (alive.clone(), failure.clone());
        let thread = std::thread::spawn(move || {
            if let Err(error) = run(options, &inbox, &ready) {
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
            failure,
            routes,
            started,
        })
    }

    /// False once the target closed or capture failed.
    pub fn is_alive(&self) -> bool {
        self.alive.load(Ordering::SeqCst)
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

    /// Writes the last `window` to `path`. Capture continues while the file is written.
    pub fn save(&self, window: Duration, path: &Path) -> Result<(), CapabilityError> {
        let stopped = || CapabilityError("capture has stopped".into());
        let (reply, answer) = mpsc::channel();
        self.commands
            .send(Command::Save(window, reply))
            .map_err(|_| stopped())?;
        let frozen = answer
            .recv_timeout(Duration::from_secs(5))
            .map_err(|_| stopped())?
            .map_err(CapabilityError)?;
        let written = write_mp4(path, &frozen.format, &frozen.job, &self.routes);
        let _ = self.commands.send(Command::Finished(frozen.job.id));
        written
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

fn run(
    options: RecorderOptions,
    inbox: &Receiver<Command>,
    ready: &Sender<Result<Started, CapabilityError>>,
) -> Result<(), CapabilityError> {
    let _media = MediaFoundation::start()?;
    let (device, context) = create_device()?;
    let screen = ScreenSource::start(&device, options.source)?;
    // H.264 needs even dimensions.
    let size = (screen.width & !1, screen.height & !1);
    let converter = Converter::new(
        &device,
        &context,
        (screen.width, screen.height),
        size,
        options.frames_per_second,
    )?;
    let mut encoder = H264Encoder::new(
        &device,
        VideoFormat {
            width: size.0,
            height: size.1,
            frames_per_second: options.frames_per_second,
            bits_per_second: options.bits_per_second,
            sequence_header: Vec::new(),
        },
    )?;
    let (sink, sound) = mpsc::channel::<AudioChunk>();
    let mut streams = Vec::new();
    let mut missing_audio = Vec::new();
    for &route in &options.routes {
        match AudioStream::start(route, sink.clone()) {
            Ok(stream) => streams.push(stream),
            Err(error) => missing_audio.push(format!("{route:?}: {error}")),
        }
    }

    let interval = Duration::from_secs(1) / options.frames_per_second;
    let mut replay = ReplayBuffer::new(options.retention, 2);
    let epoch = now();
    let mut clock = ReplayClock::new(epoch);
    if options.start_paused {
        clock.pause(epoch);
    }
    let _ = ready.send(Ok(Started {
        width: size.0,
        height: size.1,
        encoder: encoder.name.clone(),
        missing_audio,
    }));

    let mut next = epoch;
    let mut have_picture = false;
    let mut encoded = Vec::new();
    loop {
        loop {
            match inbox.try_recv() {
                Ok(Command::Pause(true)) => clock.pause(now()),
                Ok(Command::Pause(false)) => {
                    clock.resume(now());
                    next = now();
                }
                Ok(Command::Save(window, reply)) => {
                    let frozen = encoder.format().map_err(|e| e.0).and_then(|format| {
                        let job = replay
                            .save_last(window)
                            .map_err(|error| format!("nothing to save: {error:?}"))?;
                        Ok(Frozen { format, job })
                    });
                    let _ = reply.send(frozen);
                }
                Ok(Command::Finished(job)) => replay.finished(job),
                Ok(Command::Stop) | Err(TryRecvError::Disconnected) => return Ok(()),
                Err(TryRecvError::Empty) => break,
            }
        }
        if screen.closed() {
            return Err(CapabilityError("the captured window closed".into()));
        }
        // Windows delivers a frame only when something changes, so the last one is re-encoded
        // to keep a steady frame rate.
        have_picture |= screen.copy_latest(&context, &converter.source)?;
        encoder.poll(&mut encoded)?;
        for frame in encoded.drain(..) {
            // An out-of-order frame would corrupt the file; it is left out.
            let _ = replay.push_video(VideoFrame {
                start: frame.time,
                duration: interval,
                keyframe: frame.keyframe,
                data: frame.data,
            });
        }
        let present = now();
        if have_picture && present >= next {
            if let Some(time) = clock.map(next)
                && encoder.ready()
            {
                encoder.submit(&converter.convert()?, time, interval)?;
            }
            next += interval;
            // After a stall, resume at the present rather than encoding a burst.
            if present > next + interval * 4 {
                next = present;
            }
        }
        for chunk in sound.try_iter() {
            let blocks = chunk.data.len() as u64 / u64::from(BLOCK_BYTES);
            let duration = Duration::from_nanos(blocks * 1_000_000_000 / u64::from(SAMPLE_RATE));
            // A buffer that touches a pause is dropped whole.
            let (Some(start), Some(end)) = (
                clock.map(chunk.captured_at),
                clock.map(chunk.captured_at + duration),
            ) else {
                continue;
            };
            if end - start == duration {
                replay.push_audio(AudioPacket {
                    route: chunk.route,
                    start,
                    duration,
                    data: chunk.data,
                });
            }
        }
        std::thread::sleep(Duration::from_millis(1));
    }
}
