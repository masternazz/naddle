//! The Host's capture port, backed by the Windows recorder.

use crate::{CapturePort, CaptureStart};
use naddle_core::{AudioRoute, CaptureMode, EncoderChoice};
use naddle_windows::{Recorder, RecorderOptions, SourceHandle, capture};
use std::path::Path;
use std::time::Duration;

#[derive(Default)]
pub struct WindowsCapture {
    recorder: Option<Recorder>,
    /// The length asked for at start, which bounds what a save can return.
    retention: Duration,
}

/// Turns saved settings into a live handle. Window handles are only valid for this session.
fn source(mode: &CaptureMode) -> Result<SourceHandle, String> {
    match mode {
        CaptureMode::Display(id) => capture::displays()
            .map_err(|error| error.to_string())?
            .iter()
            .find(|display| display.id == *id)
            .map(capture::Display::source)
            .ok_or_else(|| "the chosen display is not connected".into()),
        CaptureMode::Window(id) => id
            .strip_prefix("window:0x")
            .and_then(|hex| isize::from_str_radix(hex, 16).ok())
            .map(SourceHandle::Window)
            .ok_or_else(|| "the chosen window is not valid".into()),
        CaptureMode::AutoGame => {
            Err("Auto Game is not built in V3 yet; choose a display or window".into())
        }
    }
}

impl CapturePort for WindowsCapture {
    fn start(&mut self, plan: &CaptureStart) -> Result<(), String> {
        let settings = &plan.settings;
        if settings.encoder == EncoderChoice::Cpu {
            return Err("CPU encoding is not built in V3 yet".into());
        }
        let mut routes = Vec::new();
        if settings.system_audio {
            routes.push(AudioRoute::System);
        }
        if settings.microphone {
            routes.push(AudioRoute::Microphone);
        }
        let retention = Duration::from_secs(settings.replay_seconds.into());
        let recorder = Recorder::start(RecorderOptions {
            source: source(&settings.capture)?,
            frames_per_second: settings.frames_per_second,
            bits_per_second: settings.bitrate_bits_per_second,
            retention,
            routes,
            start_paused: plan.paused,
        })
        .map_err(|error| error.to_string())?;
        for missing in &recorder.started.missing_audio {
            eprintln!("audio not captured: {missing}");
        }
        self.recorder = Some(recorder);
        self.retention = retention;
        Ok(())
    }

    fn stop(&mut self) {
        self.recorder = None;
    }

    fn set_paused(&mut self, paused: bool) {
        if let Some(recorder) = &self.recorder {
            recorder.set_paused(paused);
        }
    }

    fn is_alive(&self) -> bool {
        self.recorder.as_ref().is_some_and(Recorder::is_alive)
    }

    fn save(&mut self, seconds: u32, partial: &Path, finished: &Path) -> Result<(), String> {
        let recorder = self.recorder.as_ref().ok_or("nothing is being captured")?;
        if let Some(folder) = partial.parent() {
            std::fs::create_dir_all(folder).map_err(|error| error.to_string())?;
        }
        let window = Duration::from_secs(seconds.into()).min(self.retention);
        recorder
            .save(window, partial)
            .map_err(|error| error.to_string())?;
        std::fs::rename(partial, finished).map_err(|error| error.to_string())
    }

    fn add_marker(&mut self) -> Result<(), String> {
        Err("markers are not built in V3 yet".into())
    }
}
