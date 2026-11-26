//! Captures the default output (loopback) or microphone as 48 kHz 16-bit stereo.

use crate::CapabilityError;
use crate::mp4::{BLOCK_BYTES, CHANNELS, SAMPLE_RATE};
use naddle_core::AudioRoute;
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{self, Sender};
use std::thread::JoinHandle;
use std::time::Duration;
use windows::Win32::Media::Audio::*;
use windows::Win32::System::Com::{CLSCTX_ALL, CoCreateInstance};

/// One captured buffer, stamped with the performance-counter time of its first sample.
pub struct AudioChunk {
    pub route: AudioRoute,
    pub captured_at: Duration,
    pub data: Vec<u8>,
}

/// Captures until dropped.
pub struct AudioStream {
    stop: Arc<AtomicBool>,
    thread: Option<JoinHandle<()>>,
}

impl AudioStream {
    /// `AudioRoute::Microphone` records the default microphone; any other route records what the
    /// default output plays.
    pub fn start(route: AudioRoute, sink: Sender<AudioChunk>) -> Result<Self, CapabilityError> {
        let stop = Arc::new(AtomicBool::new(false));
        let stopping = stop.clone();
        let (ready, started) = mpsc::channel();
        let thread = std::thread::spawn(move || {
            let capture = match open(route) {
                Ok(capture) => capture,
                Err(error) => {
                    let _ = ready.send(Err(error));
                    return;
                }
            };
            let _ = ready.send(Ok(()));
            while !stopping.load(Ordering::Relaxed) {
                std::thread::sleep(Duration::from_millis(10));
                // A lost device ends this route; video carries on.
                if drain(&capture.1, route, &sink).is_err() {
                    break;
                }
            }
            // SAFETY: stopping the client this thread started.
            unsafe {
                let _ = capture.0.Stop();
            }
        });
        started
            .recv()
            .map_err(|_| CapabilityError("the audio thread ended during startup".into()))??;
        Ok(Self {
            stop,
            thread: Some(thread),
        })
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

fn open(route: AudioRoute) -> Result<(IAudioClient, IAudioCaptureClient), CapabilityError> {
    let microphone = route == AudioRoute::Microphone;
    let format = WAVEFORMATEX {
        wFormatTag: 1, // PCM
        nChannels: CHANNELS as u16,
        nSamplesPerSec: SAMPLE_RATE,
        nAvgBytesPerSec: SAMPLE_RATE * BLOCK_BYTES,
        nBlockAlign: BLOCK_BYTES as u16,
        wBitsPerSample: 16,
        cbSize: 0,
    };
    // Windows converts from the device's own format, so no resampling happens here.
    let mut flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    if !microphone {
        flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
    }
    crate::com::initialise()?;
    // SAFETY: standard shared-mode capture set-up; `format` outlives the call.
    unsafe {
        let enumerator: IMMDeviceEnumerator =
            CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL)?;
        let flow = if microphone { eCapture } else { eRender };
        let device = enumerator.GetDefaultAudioEndpoint(flow, eConsole)?;
        let client: IAudioClient = device.Activate(CLSCTX_ALL, None)?;
        // A one-second buffer, in 100 ns units.
        client.Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            flags,
            10_000_000,
            0,
            &format,
            None,
        )?;
        let capture: IAudioCaptureClient = client.GetService()?;
        client.Start()?;
        Ok((client, capture))
    }
}

fn drain(
    capture: &IAudioCaptureClient,
    route: AudioRoute,
    sink: &Sender<AudioChunk>,
) -> windows::core::Result<()> {
    // SAFETY: each buffer is valid for `frames` blocks until released, and is copied first.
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
            let length = (frames * BLOCK_BYTES) as usize;
            let data = if flags & AUDCLNT_BUFFERFLAGS_SILENT.0 as u32 != 0 {
                vec![0; length]
            } else {
                std::slice::from_raw_parts(start, length).to_vec()
            };
            capture.ReleaseBuffer(frames)?;
            let _ = sink.send(AudioChunk {
                route,
                captured_at: Duration::from_nanos(position * 100),
                data,
            });
        }
    }
    Ok(())
}
