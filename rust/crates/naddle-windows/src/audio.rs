//! Captures an output (loopback), a microphone, or one program's sound as 48 kHz 16-bit stereo.

use crate::CapabilityError;
use crate::mp4::{BLOCK_BYTES, CHANNELS, SAMPLE_RATE};
use crate::process_audio::Target;
use crate::voice_stage::{LiveVoice, Sink};
use crate::wait::Wake;
use naddle_core::{AudioSource, ChannelId, stamp_is_sane};
use std::collections::BTreeMap;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{self, Sender};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;
use std::time::{Duration, Instant};
use windows::Win32::Media::Audio::*;
use windows::Win32::System::Com::{CLSCTX_ALL, CoCreateInstance, CoTaskMemFree};
use windows::core::HSTRING;

/// One captured buffer, stamped with the performance-counter time of its first sample.
pub struct AudioChunk {
    pub channel: ChannelId,
    pub captured_at: Duration,
    pub data: Vec<u8>,
}

/// Audio problems the user should hear about, keyed so each clears when its cause goes.
#[derive(Default)]
pub struct Notices(Mutex<BTreeMap<String, String>>);

impl Notices {
    pub fn set(&self, key: &str, text: String) {
        self.0
            .lock()
            .unwrap_or_else(|p| p.into_inner())
            .insert(key.into(), text);
    }

    pub fn clear(&self, key: &str) {
        self.0.lock().unwrap_or_else(|p| p.into_inner()).remove(key);
    }

    /// Drops the sound notices. The codec and the buffer do not change with the sound.
    pub fn clear_all(&self) {
        self.0
            .lock()
            .unwrap_or_else(|p| p.into_inner())
            .retain(|key, _| {
                matches!(key.as_str(), "codec" | "buffer" | "buffer plan" | "session")
            });
    }

    pub fn text(&self) -> Option<String> {
        let all = self.0.lock().unwrap_or_else(|p| p.into_inner());
        (!all.is_empty()).then(|| all.values().cloned().collect::<Vec<_>>().join(" "))
    }
}

/// A channel's key in [`Notices`]. The prefix keeps a channel named "codec" from clearing the
/// codec notice.
pub fn notice_key(name: &str) -> String {
    format!("audio: {name}")
}

/// One captured buffer as the device reports it.
pub(crate) struct Packet<'a> {
    pub frames: u32,
    pub silent: bool,
    pub timestamp_error: bool,
    /// The performance-counter time of the first sample, as the device reports it.
    pub position: Duration,
    /// Empty when `silent`.
    pub data: &'a [u8],
}

/// Gives each buffer a start time on the performance counter. The device's own time is used when
/// it is plausible. Otherwise (process loopback may report zero) the time comes from when the
/// buffer arrived, continuing the previous buffer so that several delivered together do not
/// overlap.
#[derive(Default)]
pub(crate) struct Stamper {
    end: Option<Duration>,
}

impl Stamper {
    pub fn stamp(&mut self, packet: &Packet, arrival: Duration) -> Duration {
        let length =
            Duration::from_nanos(u64::from(packet.frames) * 1_000_000_000 / u64::from(SAMPLE_RATE));
        let start = if !packet.timestamp_error && stamp_is_sane(packet.position, arrival) {
            packet.position
        } else {
            let derived = arrival.saturating_sub(length);
            match self.end {
                Some(end) if end.abs_diff(derived) < Duration::from_millis(20) => end,
                _ => derived,
            }
        };
        self.end = Some(start + length);
        start
    }
}

/// Captures until dropped.
pub struct AudioStream {
    stop: Arc<AtomicBool>,
    thread: Option<JoinHandle<()>>,
}

impl AudioStream {
    /// Output and input sources fail here if no device can be opened. Process sources always
    /// start: the program may not be running yet, and they retry about every two seconds.
    pub fn start(
        channel: ChannelId,
        name: String,
        source: AudioSource,
        sink: Sender<AudioChunk>,
        notices: Arc<Notices>,
        voice: Option<LiveVoice>,
    ) -> Result<Self, CapabilityError> {
        let mut sink = Sink::new(sink, voice);
        let stop = Arc::new(AtomicBool::new(false));
        let stopping = stop.clone();
        let microphone = matches!(source, AudioSource::Input(_));
        let thread = match source {
            AudioSource::Process(_) | AudioSource::Program(_) => {
                if !crate::process_audio::supported() {
                    return Err(CapabilityError(
                        "this Windows cannot record one program's sound".into(),
                    ));
                }
                let target = match source {
                    AudioSource::Process(pid) => Target::Fixed(pid),
                    AudioSource::Program(list) => Target::Program(list),
                    _ => unreachable!("checked above"),
                };
                std::thread::spawn(move || {
                    crate::process_audio::run(
                        channel, &name, target, &mut sink, &notices, &stopping,
                    );
                })
            }
            AudioSource::Output(device) | AudioSource::Input(device) => {
                let (ready, started) = mpsc::channel();
                let thread = std::thread::spawn(move || {
                    endpoint(
                        (channel, &name),
                        microphone,
                        device,
                        &mut sink,
                        &notices,
                        &stopping,
                        &ready,
                    );
                });
                started.recv().map_err(|_| {
                    CapabilityError("the audio thread ended during startup".into())
                })??;
                thread
            }
        };
        Ok(Self {
            stop,
            thread: Some(thread),
        })
    }
}

fn endpoint(
    (channel, name): (ChannelId, &str),
    microphone: bool,
    chosen: Option<String>,
    sink: &mut Sink,
    notices: &Notices,
    stopping: &AtomicBool,
    ready: &Sender<Result<(), CapabilityError>>,
) {
    let key = notice_key(name);
    let report = |replaced: bool| {
        if replaced {
            notices.set(
                &key,
                format!("{name}: the chosen device is not available, using the default."),
            );
        } else {
            notices.clear(&key);
        }
    };
    let mut capture = match open(microphone, chosen.as_deref()) {
        Ok((capture, replaced)) => {
            report(replaced);
            capture
        }
        Err(error) => {
            let _ = ready.send(Err(error));
            return;
        }
    };
    let _ = ready.send(Ok(()));
    let mut lost = false;
    let mut checked = Instant::now();
    let mut stamper = Stamper::default();
    while !stopping.load(Ordering::Relaxed) {
        // Woken by the device when it has data. The timeout covers a loopback that plays
        // nothing, Windows before 1703 (which signals no event for loopback), and the stop flag;
        // the one-second device buffer holds everything meanwhile.
        capture
            .event
            .wait(Duration::from_millis(if capture.events { 30 } else { 10 }));
        if !lost {
            lost = drain(&capture.capture, channel, sink, &mut stamper).is_err();
        }
        // A device that was unplugged, a new default, or the chosen device coming back is
        // picked up within seconds.
        if checked.elapsed() >= Duration::from_secs(2) {
            checked = Instant::now();
            let current = resolve(microphone, chosen.as_deref()).ok();
            if lost
                || current
                    .as_ref()
                    .is_some_and(|(_, id, _)| *id != capture.device)
            {
                match open(microphone, chosen.as_deref()) {
                    Ok((reopened, replaced)) => {
                        capture.stop();
                        capture = reopened;
                        lost = false;
                        report(replaced);
                    }
                    Err(_) if lost => {
                        notices.set(&key, format!("{name}: the device was lost, trying again."));
                    }
                    Err(_) => {}
                }
            }
        }
    }
    capture.stop();
}

impl AudioStream {
    /// A generated tone in place of a device, for `naddle-doctor bench`. It delivers in real time
    /// like a device does, and never plays.
    pub fn synthetic(
        channel: ChannelId,
        sink: Sender<AudioChunk>,
        voice: Option<LiveVoice>,
    ) -> Self {
        let mut sink = Sink::new(sink, voice);
        let stop = Arc::new(AtomicBool::new(false));
        let stopping = stop.clone();
        let thread = std::thread::spawn(move || {
            let begin = crate::recorder::now();
            // Each channel its own pitch.
            let hertz = 440.0 + 110.0 * f32::from(channel.0);
            let mut done = 0u64;
            while !stopping.load(Ordering::Relaxed) {
                std::thread::sleep(Duration::from_millis(10));
                let due = (crate::recorder::now() - begin).as_nanos() as u64
                    * u64::from(SAMPLE_RATE)
                    / 1_000_000_000;
                let data = (done..due)
                    .flat_map(|n| {
                        let phase = n as f32 * hertz * std::f32::consts::TAU / SAMPLE_RATE as f32;
                        let sample = (phase.sin() * 6_000.0) as i16;
                        [sample, sample]
                    })
                    .flat_map(i16::to_le_bytes)
                    .collect();
                let captured_at =
                    begin + Duration::from_nanos(done * 1_000_000_000 / u64::from(SAMPLE_RATE));
                done = due;
                sink.send(AudioChunk {
                    channel,
                    captured_at,
                    data,
                });
            }
        });
        Self {
            stop,
            thread: Some(thread),
        }
    }
}

impl Drop for AudioStream {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
        if let Some(thread) = self.thread.take() {
            let _ = thread.join();
        }
    }
}

pub(crate) struct Open {
    pub client: IAudioClient,
    pub capture: IAudioCaptureClient,
    pub device: String,
    pub event: Wake,
    /// Whether the device was asked to signal `event` when data is ready.
    pub events: bool,
}

impl Open {
    pub fn stop(&self) {
        // SAFETY: stopping the client this value started.
        unsafe {
            let _ = self.client.Stop();
        }
    }
}

/// The chosen device if it is there and working, else the default, with whether it was replaced.
fn resolve(
    microphone: bool,
    chosen: Option<&str>,
) -> Result<(IMMDevice, String, bool), CapabilityError> {
    crate::com::initialise()?;
    let flow = if microphone { eCapture } else { eRender };
    // SAFETY: creating a system COM class and asking it for endpoints.
    unsafe {
        let enumerator: IMMDeviceEnumerator =
            CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL)?;
        if let Some(id) = chosen
            && let Ok(device) = enumerator.GetDevice(&HSTRING::from(id))
            && device
                .GetState()
                .is_ok_and(|state| state == DEVICE_STATE_ACTIVE)
        {
            return Ok((device, id.to_string(), false));
        }
        let device = enumerator.GetDefaultAudioEndpoint(flow, eConsole)?;
        let id = device_id(&device)?;
        Ok((device, id, chosen.is_some()))
    }
}

fn device_id(device: &IMMDevice) -> Result<String, CapabilityError> {
    // SAFETY: Windows allocates the string, which is copied once and freed.
    unsafe {
        let text = device.GetId()?;
        let id = text.to_string().unwrap_or_default();
        CoTaskMemFree(Some(text.0.cast()));
        Ok(id)
    }
}

/// 48 kHz 16-bit stereo, which Windows converts to from whatever the source is.
pub(crate) fn format() -> WAVEFORMATEX {
    WAVEFORMATEX {
        wFormatTag: 1, // PCM
        nChannels: CHANNELS as u16,
        nSamplesPerSec: SAMPLE_RATE,
        nAvgBytesPerSec: SAMPLE_RATE * BLOCK_BYTES,
        nBlockAlign: BLOCK_BYTES as u16,
        wBitsPerSample: 16,
        cbSize: 0,
    }
}

/// Opens the chosen device, or the default; the flag says the default was used instead.
fn open(microphone: bool, chosen: Option<&str>) -> Result<(Open, bool), CapabilityError> {
    let format = format();
    // Windows converts from the device's own format, so no resampling happens here.
    let mut flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    if !microphone {
        flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
    }
    let (device, id, replaced) = resolve(microphone, chosen)?;
    let event = Wake::new()?;
    // SAFETY: standard shared-mode capture set-up; `format` and the event outlive the calls.
    unsafe {
        // A one-second buffer, in 100 ns units. A client whose set-up failed cannot be reused,
        // so a device that refuses events gets a fresh one that is polled.
        let start = |events: bool| -> windows::core::Result<IAudioClient> {
            let client: IAudioClient = device.Activate(CLSCTX_ALL, None)?;
            let wanted = if events {
                flags | AUDCLNT_STREAMFLAGS_EVENTCALLBACK
            } else {
                flags
            };
            client.Initialize(
                AUDCLNT_SHAREMODE_SHARED,
                wanted,
                10_000_000,
                0,
                &format,
                None,
            )?;
            if events {
                client.SetEventHandle(event.handle())?;
            }
            Ok(client)
        };
        let (client, events) = match start(true) {
            Ok(client) => (client, true),
            Err(_) => (start(false)?, false),
        };
        let capture: IAudioCaptureClient = client.GetService()?;
        client.Start()?;
        let open = Open {
            client,
            capture,
            device: id,
            event,
            events,
        };
        Ok((open, replaced))
    }
}

/// Hands every waiting buffer to `each`, which must copy what it keeps.
pub(crate) fn drain_with(
    capture: &IAudioCaptureClient,
    mut each: impl FnMut(Packet),
) -> windows::core::Result<()> {
    // SAFETY: each buffer is valid for `frames` blocks until released, and is read first.
    unsafe {
        while capture.GetNextPacketSize()? > 0 {
            let mut start = std::ptr::null_mut();
            let mut frames = 0;
            let mut flags = 0;
            let mut position = 0;
            capture.GetBuffer(
                &mut start,
                &mut frames,
                &mut flags,
                None,
                Some(&mut position),
            )?;
            let silent = flags & AUDCLNT_BUFFERFLAGS_SILENT.0 as u32 != 0;
            each(Packet {
                frames,
                silent,
                timestamp_error: flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR.0 as u32 != 0,
                position: Duration::from_nanos(position * 100),
                data: if silent {
                    &[]
                } else {
                    std::slice::from_raw_parts(start, (frames * BLOCK_BYTES) as usize)
                },
            });
            capture.ReleaseBuffer(frames)?;
        }
    }
    Ok(())
}

/// Sends what the device captured to the recorder.
pub(crate) fn drain(
    capture: &IAudioCaptureClient,
    channel: ChannelId,
    sink: &mut Sink,
    stamper: &mut Stamper,
) -> windows::core::Result<()> {
    drain_with(capture, |packet| {
        let arrival = crate::recorder::now();
        let data = if packet.silent {
            vec![0; (packet.frames * BLOCK_BYTES) as usize]
        } else {
            packet.data.to_vec()
        };
        sink.send(AudioChunk {
            channel,
            captured_at: stamper.stamp(&packet, arrival),
            data,
        });
    })
}
