//! The Host's capture port, backed by the Windows recorder.

use crate::{CapturePort, CaptureStart, ClipWriter, SessionWait};
use naddle_core::{
    BufferKind, BufferStorage, CaptureMode, ChannelStatus, ClipInfo, EncoderChoice, FocusPrivacy,
    GameWindow, RecorderSettings, VoiceSettings, estimated_bytes, parse_window_value, plan_audio,
    plan_buffer,
};
use naddle_windows::{Recorder, RecorderOptions, SourceHandle, capture, free_bytes, system_facts};
use std::path::{Path, PathBuf};
use std::time::Duration;

#[derive(Default)]
pub struct WindowsCapture {
    /// Where a disk buffer keeps its files. `None` keeps the replay in memory.
    replay_folder: Option<PathBuf>,
    recorder: Option<Recorder>,
    /// The length asked for at start, which bounds what a save can return.
    retention: Duration,
    /// The program being recorded, which decides the sources of a live channel change.
    game_process: Option<u32>,
}

impl WindowsCapture {
    pub fn new(replay_folder: PathBuf) -> Self {
        Self {
            replay_folder: Some(replay_folder),
            ..Self::default()
        }
    }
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
        CaptureMode::Window(value) => {
            window_target(value).map(|(window, _)| SourceHandle::Window(window))
        }
        CaptureMode::AutoGame => game
            .map(|game| SourceHandle::Window(game.window))
            .ok_or_else(|| "no game has been chosen".into()),
    }
}

fn window_target(value: &str) -> Result<(isize, PathBuf), String> {
    parse_window_value(value).ok_or_else(|| "the chosen window needs choosing again".into())
}

/// Window handles are reused, so a saved one is only trusted while the same program owns it.
fn check_owner(window: isize, expected: &Path) -> Result<(), String> {
    let (_, executable) =
        naddle_windows::window_owner(window).ok_or("the chosen window is closed")?;
    if executable
        .as_os_str()
        .eq_ignore_ascii_case(expected.as_os_str())
    {
        Ok(())
    } else {
        Err("the chosen window is closed; choose the window again".into())
    }
}

/// Which program Auto Game records, for the output beside the phase lines: its file name only, never
/// its folder or a window title.
fn recording_line(game: Option<&GameWindow>) -> Option<String> {
    let name = game?.executable.file_name()?;
    Some(format!("recording {}", name.to_string_lossy()))
}

impl CapturePort for WindowsCapture {
    fn start(&mut self, plan: &CaptureStart) -> Result<(), String> {
        let settings = &plan.settings;
        let retention = Duration::from_secs(settings.replay_seconds.into());
        // Auto Game may retry a window some time after it was seen.
        match (&settings.capture, &plan.game) {
            (CaptureMode::Window(value), _) => {
                let (window, executable) = window_target(value)?;
                check_owner(window, &executable)?;
            }
            (CaptureMode::AutoGame, Some(game)) => check_owner(game.window, &game.executable)?,
            _ => {}
        }
        let target = source(&settings.capture, plan.game.as_ref())?;
        // A display has no program of its own, so its sound is the whole output.
        let game_process = match target {
            // Windows owns the frame of a Store app, so the app's own sound cannot be told apart.
            SourceHandle::Window(window) => naddle_windows::window_owner(window)
                .filter(|(_, program)| !program.ends_with("ApplicationFrameHost.exe"))
                .map(|(process, _)| process),
            _ => None,
        };
        let audio = plan_audio(
            settings,
            game_process,
            naddle_windows::process_audio_supported(),
        );
        let plan_for_buffer = match &self.replay_folder {
            Some(folder) => plan_buffer(
                settings.buffer,
                estimated_bytes(settings),
                system_facts::installed_memory().unwrap_or(0),
                free_bytes(folder).map_or(0, |free| free.saturating_sub(settings.reserve_bytes)),
            ),
            // No folder to use.
            None => plan_buffer(BufferStorage::Memory, estimated_bytes(settings), 0, 0),
        };
        let on_disk = plan_for_buffer.kind == BufferKind::Disk;
        let recorder = Recorder::start(RecorderOptions {
            source: target,
            // An explicitly chosen target is recorded whatever is in front.
            focus_privacy: plan.game.is_some().then_some(settings.focus_privacy),
            frames_per_second: settings.frames_per_second,
            bits_per_second: settings.bitrate_bits_per_second,
            codec: settings.codec,
            retention,
            audio,
            force_cpu: settings.encoder == EncoderChoice::Cpu,
            adapter_vendor: None,
            output_height: settings.output_height,
            synthetic_audio: false,
            voice: settings.voice,
            show_cursor: settings.show_cursor,
            rate_control: settings.rate_control,
            keyframe_seconds: settings.keyframe_seconds,
            start_paused: plan.paused,
            replay_folder: self.replay_folder.clone().filter(|_| on_disk),
            memory_limit_bytes: plan_for_buffer.memory_limit_bytes,
            buffer_notice: plan_for_buffer.notice.map(String::from),
        })
        .map_err(|error| error.to_string())?;
        println!(
            "encoding {:?} with {}",
            recorder.started.codec, recorder.started.encoder
        );
        if let Some(line) = recording_line(plan.game.as_ref()) {
            println!("{line}");
        }
        for missing in &recorder.started.missing_audio {
            eprintln!("audio not captured: {missing}");
        }
        self.recorder = Some(recorder);
        self.retention = retention;
        self.game_process = game_process;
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

    fn channels(&self) -> Option<Vec<ChannelStatus>> {
        self.recorder.as_ref().map(Recorder::channels)
    }

    fn set_channels(&mut self, settings: &RecorderSettings) {
        if let Some(recorder) = &self.recorder {
            let plan = plan_audio(
                settings,
                self.game_process,
                naddle_windows::process_audio_supported(),
            );
            recorder.set_channels(&plan.channels);
        }
    }

    fn set_voice(&mut self, voice: &VoiceSettings) {
        if let Some(recorder) = &self.recorder {
            recorder.set_voice(voice);
        }
    }

    fn set_cursor(&mut self, show: bool) {
        if let Some(recorder) = &self.recorder {
            recorder.set_cursor(show);
        }
    }

    fn audio_notice(&self) -> Option<String> {
        self.recorder.as_ref().and_then(Recorder::audio_notice)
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
        let info = ClipInfo {
            markers: clip.markers().to_vec(),
            tracks: clip.tracks().to_vec(),
            ..ClipInfo::default()
        };
        let (partial, finished) = (partial.to_path_buf(), finished.to_path_buf());
        Ok(Box::new(move || {
            clip.write(&partial).map_err(|error| error.to_string())?;
            std::fs::rename(&partial, &finished).map_err(|error| error.to_string())?;
            // The info file is a convenience: a failure never fails the saved clip.
            let _ = naddle_core::write_info(&finished, &info);
            Ok(())
        }))
    }

    fn start_session(&mut self, partial: &Path) -> Result<(), String> {
        let recorder = self.recorder.as_ref().ok_or("nothing is being captured")?;
        recorder
            .start_session(partial)
            .map_err(|error| error.to_string())
    }

    fn session_seconds(&self) -> Option<u32> {
        self.recorder.as_ref().and_then(Recorder::session_seconds)
    }

    fn stop_session(&mut self) -> Option<SessionWait> {
        let ending = self.recorder.as_ref()?.stop_session()?;
        Some(Box::new(move || ending.wait()))
    }

    fn add_marker(&mut self) -> Result<(), String> {
        let recorder = self.recorder.as_ref().ok_or("nothing is being captured")?;
        recorder.add_marker().map_err(|error| error.to_string())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_recorded_program_is_named_by_its_file_name_only() {
        let game = GameWindow {
            window: 1,
            executable: r"D:\Games\Some Game\game.exe".into(),
            fills_monitor: false,
            known_game: true,
        };
        assert_eq!(
            recording_line(Some(&game)).as_deref(),
            Some("recording game.exe")
        );
        assert_eq!(recording_line(None), None);
    }
}
