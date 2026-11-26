//! The Host state machine. It owns capture; no client can stop it by going away.

use crate::{RecoveryJournal, SettingsSource};
use naddle_core::{
    AudioRoute, CaptureKind, CaptureMode, Document, HostStatus, RecorderPhase, RecorderSettings,
    StorageHealth, StoreError, V3Config,
};
use naddle_ipc::ReplyCode;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

#[derive(Clone, Debug)]
pub struct CaptureStart {
    pub settings: RecorderSettings,
    /// Capture nothing, not even a first frame, until unpaused.
    pub paused: bool,
}

/// The replay pipeline. The Windows implementation arrives with the capture adapters.
pub trait CapturePort: Send {
    fn start(&mut self, plan: &CaptureStart) -> Result<(), String>;
    fn stop(&mut self);
    fn set_paused(&mut self, paused: bool);
    /// False once the target closed or the device was lost.
    fn is_alive(&self) -> bool;
    /// Writes the clip to `partial`, then renames it to `finished`.
    fn save(&mut self, seconds: u32, partial: &Path, finished: &Path) -> Result<(), String>;
    fn add_marker(&mut self) -> Result<(), String>;
}

#[derive(Clone, Debug, PartialEq, Eq)]
enum State {
    Stopped,
    Running,
    Faulted(String),
}

pub struct HostLifecycle {
    capture: Box<dyn CapturePort>,
    source: Box<dyn SettingsSource>,
    journal: RecoveryJournal,
    config: V3Config,
    state: State,
    /// The user's choice. It outlives every restart.
    paused: bool,
    revision: u64,
    recovered: bool,
    /// A problem that does not stop the buffer, such as a failed save.
    notice: Option<String>,
}

/// Settings the running pipeline can pick up without losing its buffer are blanked out.
fn pipeline_settings(settings: &RecorderSettings) -> RecorderSettings {
    let defaults = RecorderSettings::default();
    RecorderSettings {
        focus_privacy: defaults.focus_privacy,
        reserve_bytes: defaults.reserve_bytes,
        ..settings.clone()
    }
}

impl HostLifecycle {
    pub fn new(
        capture: Box<dyn CapturePort>,
        source: Box<dyn SettingsSource>,
        journal: RecoveryJournal,
    ) -> Result<Self, StoreError> {
        let config = source.load()?;
        config.validate().map_err(StoreError::Invalid)?;
        Ok(Self {
            capture,
            source,
            journal,
            config,
            state: State::Stopped,
            paused: false,
            revision: 0,
            recovered: false,
            notice: None,
        })
    }

    pub fn start(&mut self) {
        if !self.recovered {
            self.recovered = true;
            if let Err(error) = self.journal.recover() {
                self.notice = Some(format!("recovery could not finish: {error}"));
            }
        }
        if self.state == State::Running {
            return;
        }
        let plan = CaptureStart {
            settings: self.config.defaults.clone(),
            paused: self.paused,
        };
        self.state = match self.capture.start(&plan) {
            Ok(()) => State::Running,
            Err(reason) => State::Faulted(reason),
        };
    }

    pub fn stop(&mut self) {
        if self.state == State::Running {
            self.capture.stop();
        }
        self.state = State::Stopped;
    }

    pub fn shutdown(&mut self) {
        // Saves are synchronous, so no journal entry is open once this is reachable.
        self.stop();
    }

    /// Restarts a pipeline whose capture target or device went away.
    pub fn tick(&mut self) {
        if self.state == State::Running && !self.capture.is_alive() {
            self.stop();
            self.start();
        }
    }

    /// Loads the saved settings. The old ones stay in force if the new ones are unusable.
    pub fn reload(&mut self, revision: u64) -> ReplyCode {
        let config = match self.source.load() {
            Ok(config) => config,
            Err(error) => return self.refuse(error.to_string()),
        };
        if let Err(reason) = config.validate() {
            return self.refuse(reason);
        }
        let restart = config.clip_root != self.config.clip_root
            || pipeline_settings(&config.defaults) != pipeline_settings(&self.config.defaults);
        self.config = config;
        self.revision = revision;
        self.notice = None;
        match self.state {
            State::Running if restart => {
                self.stop();
                self.start();
            }
            State::Faulted(_) => self.start(),
            _ => {}
        }
        ReplyCode::Ok
    }

    /// Unpausing a faulted Host is also how the user asks it to try again.
    pub fn set_paused(&mut self, paused: bool) -> ReplyCode {
        self.paused = paused;
        match self.state {
            State::Running => self.capture.set_paused(paused),
            State::Faulted(_) if !paused => self.start(),
            _ => {}
        }
        ReplyCode::Ok
    }

    pub fn save_replay(&mut self, seconds: u32) -> ReplyCode {
        if self.state != State::Running {
            return ReplyCode::Rejected;
        }
        let (partial, finished) = self.next_clip_paths();
        if let Err(error) = self.journal.begin(&partial) {
            return self.refuse(format!("the clip was not saved: {error}"));
        }
        if let Err(reason) = self.capture.save(seconds, &partial, &finished) {
            // The entry stays, so the next start sets any leftover aside.
            return self.refuse(format!("the clip was not saved: {reason}"));
        }
        self.notice = self
            .journal
            .complete(&partial)
            .err()
            .map(|error| format!("clip saved, but the journal was not updated: {error}"));
        ReplyCode::Ok
    }

    pub fn add_marker(&mut self) -> ReplyCode {
        if self.state != State::Running || self.paused {
            return ReplyCode::Rejected;
        }
        match self.capture.add_marker() {
            Ok(()) => ReplyCode::Ok,
            Err(reason) => self.refuse(reason),
        }
    }

    pub fn status(&self) -> HostStatus {
        let settings = &self.config.defaults;
        let mut audio_routes = Vec::new();
        if settings.system_audio {
            audio_routes.push(AudioRoute::System);
        }
        if settings.microphone {
            audio_routes.push(AudioRoute::Microphone);
        }
        let (phase, detail) = match &self.state {
            State::Stopped => (RecorderPhase::Idle, self.notice.clone()),
            State::Running if self.paused => (RecorderPhase::Paused, self.notice.clone()),
            State::Running => (RecorderPhase::Buffering, self.notice.clone()),
            State::Faulted(reason) => (RecorderPhase::Faulted, Some(reason.clone())),
        };
        HostStatus {
            phase,
            capture_mode: match settings.capture {
                CaptureMode::AutoGame => CaptureKind::AutoGame,
                CaptureMode::Window(_) => CaptureKind::Window,
                CaptureMode::Display(_) => CaptureKind::Display,
            },
            active_profile: None,
            storage: StorageHealth {
                free_bytes: None,
                reserve_bytes: settings.reserve_bytes,
            },
            audio_routes,
            revision: self.revision,
            detail,
        }
    }

    fn refuse(&mut self, reason: String) -> ReplyCode {
        self.notice = Some(reason);
        ReplyCode::Rejected
    }

    fn next_clip_paths(&self) -> (PathBuf, PathBuf) {
        let millis = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map_or(0, |elapsed| elapsed.as_millis());
        (0u32..)
            .map(|n| {
                let name = format!("naddle-{millis}-{n}.mp4");
                (
                    self.config.clip_root.join(format!("{name}.partial")),
                    self.config.clip_root.join(name),
                )
            })
            .find(|(partial, finished)| !partial.exists() && !finished.exists())
            .expect("an unused clip name exists")
    }
}
