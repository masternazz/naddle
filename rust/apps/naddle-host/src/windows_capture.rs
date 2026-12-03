//! The Host's capture port, backed by the Windows recorder.

use crate::{CapturePort, CaptureStart, ClipWriter};
use naddle_core::{AudioRoute, CaptureMode, EncoderChoice, FocusPrivacy, GameWindow};
use naddle_windows::{Recorder, RecorderOptions, SourceHandle, capture};
use std::path::Path;
use std::time::Duration;

#[derive(Default)]
pub struct WindowsCapture {
    recorder: Option<Recorder>,
    /// The length asked for at start, which bounds what a save can return.
    retention: Duration,
    /// A chosen window and the process that owned it when it was first captured.
    bound: Option<(isize, u32)>,
}

/// Turns saved settings into a live handle. Window handles are only valid for this session.
fn source(mode: &CaptureMode, game: Option<&GameWindow>) -> Result<SourceHandle, String> {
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
        CaptureMode::AutoGame => game
            .map(|game| SourceHandle::Window(game.window))
            .ok_or_else(|| "no game has been chosen".into()),
    }
}

impl WindowsCapture {
    /// Refuses a window handle that now belongs to something else.
    fn check_owner(&mut self, window: isize, game: Option<&GameWindow>) -> Result<(), String> {
        let (process, executable) =
            naddle_windows::window_owner(window).ok_or("the chosen window is closed")?;
        let same = match game {
            Some(game) => game.executable == executable,
            None => self
                .bound
                .is_none_or(|(bound, owner)| bound != window || owner == process),
        };
        if !same {
            return Err("the chosen window is closed".into());
        }
        if game.is_none() {
            self.bound = Some((window, process));
        }
        Ok(())
    }
}

impl CapturePort for WindowsCapture {
    fn start(&mut self, plan: &CaptureStart) -> Result<(), String> {
        let settings = &plan.settings;
        let mut routes = Vec::new();
        if settings.system_audio {
            routes.push(AudioRoute::System);
        }
        if settings.microphone {
            routes.push(AudioRoute::Microphone);
        }
        let retention = Duration::from_secs(settings.replay_seconds.into());
        let target = source(&settings.capture, plan.game.as_ref())?;
        if let SourceHandle::Window(window) = target {
            self.check_owner(window, plan.game.as_ref())?;
        }
        let recorder = Recorder::start(RecorderOptions {
            source: target,
            // An explicitly chosen target is recorded whatever is in front.
            focus_privacy: plan.game.is_some().then_some(settings.focus_privacy),
            frames_per_second: settings.frames_per_second,
            bits_per_second: settings.bitrate_bits_per_second,
            retention,
            routes,
            force_cpu: settings.encoder == EncoderChoice::Cpu,
            adapter_vendor: None,
            output_height: None,
            synthetic_audio: false,
            start_paused: plan.paused,
        })
        .map_err(|error| error.to_string())?;
        println!("encoding with {}", recorder.started.encoder);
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

    fn set_focus_privacy(&mut self, policy: FocusPrivacy) {
        if let Some(recorder) = &self.recorder {
            recorder.set_focus_privacy(policy);
        }
    }

    fn is_masked(&self) -> bool {
        self.recorder.as_ref().is_some_and(Recorder::is_masked)
    }

    fn buffered_seconds(&self) -> u32 {
        self.recorder.as_ref().map_or(0, Recorder::buffered_seconds)
    }

    fn is_alive(&self) -> bool {
        self.recorder.as_ref().is_some_and(Recorder::is_alive)
    }

    fn failure(&self) -> Option<String> {
        self.recorder.as_ref().and_then(Recorder::failure)
    }

    fn freeze(
        &mut self,
        seconds: u32,
        partial: &Path,
        finished: &Path,
    ) -> Result<ClipWriter, String> {
        let recorder = self.recorder.as_ref().ok_or("nothing is being captured")?;
        if let Some(folder) = partial.parent() {
            std::fs::create_dir_all(folder).map_err(|error| error.to_string())?;
        }
        let window = Duration::from_secs(seconds.into()).min(self.retention);
        let clip = recorder.freeze(window).map_err(|error| error.to_string())?;
        let (partial, finished) = (partial.to_path_buf(), finished.to_path_buf());
        Ok(Box::new(move || {
            clip.write(&partial).map_err(|error| error.to_string())?;
            std::fs::rename(&partial, &finished).map_err(|error| error.to_string())
        }))
    }

    fn add_marker(&mut self) -> Result<(), String> {
        Err("markers are not built in V3 yet".into())
    }
}
