//! The Host state machine. It owns capture; no client can stop it by going away.

use crate::{RecoveryJournal, SettingsSource};
use naddle_core::{
    AudioRoute, CaptureKind, CaptureMode, Document, ExecutableIdentity, FocusPrivacy, GameWindow,
    HostStatus, RecorderPhase, RecorderSettings, StorageDecision, StorageHealth, StoreError,
    V3Config, decide_storage, has_profile, is_game, resolve_profile,
};
use naddle_ipc::ReplyCode;
use std::path::{Path, PathBuf};

#[derive(Clone, Debug)]
pub struct CaptureStart {
    /// The settings in force, with any game profile already applied.
    pub settings: RecorderSettings,
    /// Capture nothing, not even a first frame, until unpaused.
    pub paused: bool,
    /// The window to record in Auto Game.
    pub game: Option<GameWindow>,
}

/// The replay pipeline.
pub trait CapturePort: Send {
    fn start(&mut self, plan: &CaptureStart) -> Result<(), String>;
    fn stop(&mut self);
    fn set_paused(&mut self, paused: bool);
    fn set_focus_privacy(&mut self, policy: FocusPrivacy);
    /// True while privacy is masking or pausing because the game is not in front.
    fn is_masked(&self) -> bool;
    /// Whole seconds of replay held.
    fn buffered_seconds(&self) -> u32;
    /// False once the target closed or the device was lost.
    fn is_alive(&self) -> bool;
    /// Writes the clip to `partial`, then renames it to `finished`.
    fn save(&mut self, seconds: u32, partial: &Path, finished: &Path) -> Result<(), String>;
    fn add_marker(&mut self) -> Result<(), String>;
}

#[derive(Clone, Debug, PartialEq, Eq)]
enum State {
    Stopped,
    /// Auto Game has no game to record.
    Waiting,
    Running,
    Faulted(String),
}

pub struct HostLifecycle {
    capture: Box<dyn CapturePort>,
    source: Box<dyn SettingsSource>,
    journal: RecoveryJournal,
    config: V3Config,
    state: State,
    /// The Auto Game window being recorded, or the one that last failed.
    game: Option<GameWindow>,
    /// The user's choice. It outlives every restart.
    paused: bool,
    storage_paused: bool,
    free_bytes: Option<u64>,
    revision: u64,
    recovered: bool,
    /// A problem that does not stop the buffer, such as a failed save.
    notice: Option<String>,
}

/// The folder a clip belongs in: the game's program name, or what kind of source was recorded.
fn clip_group(mode: &CaptureMode, game: Option<&GameWindow>) -> String {
    let name = match (mode, game) {
        (CaptureMode::AutoGame, Some(game)) => game
            .executable
            .file_stem()
            .map(|stem| stem.to_string_lossy().into_owned())
            .unwrap_or_default(),
        (CaptureMode::Display(_), _) => "Desktop".into(),
        _ => "Window".into(),
    };
    let safe: String = name
        .chars()
        .filter(|c| c.is_alphanumeric() || matches!(c, ' ' | '-' | '_'))
        .collect();
    match safe.trim() {
        "" => "Game".into(),
        safe => safe.into(),
    }
}

/// Settings the running pipeline can pick up without losing its buffer are blanked out.
fn pipeline_settings(settings: &RecorderSettings) -> RecorderSettings {
    let defaults = RecorderSettings::default();
    RecorderSettings {
        focus_privacy: defaults.focus_privacy,
        reserve_bytes: defaults.reserve_bytes,
        excluded_executables: defaults.excluded_executables,
        ..settings.clone()
    }
}

/// The defaults, or the profile of the game being recorded.
fn effective(config: &V3Config, game: Option<&GameWindow>) -> (RecorderSettings, Option<String>) {
    match game {
        Some(game) if config.defaults.capture == CaptureMode::AutoGame => {
            let identity = ExecutableIdentity {
                path: game.executable.clone(),
            };
            let found = resolve_profile(&config.defaults, &config.profiles, &identity);
            (found.settings, found.profile_name)
        }
        _ => (config.defaults.clone(), None),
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
            game: None,
            paused: false,
            storage_paused: false,
            free_bytes: None,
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
        if self.auto_game() && self.game.is_none() {
            self.state = State::Waiting;
            return;
        }
        let plan = CaptureStart {
            settings: effective(&self.config, self.game.as_ref()).0,
            paused: self.holding(),
            game: self.game.clone().filter(|_| self.auto_game()),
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

    pub fn clip_root(&self) -> &Path {
        &self.config.clip_root
    }

    /// Applies the storage reserve, then restarts a pipeline whose target or device went away.
    pub fn tick(&mut self, free_bytes: Option<u64>) {
        self.free_bytes = free_bytes;
        let was_holding = self.holding();
        self.storage_paused = decide_storage(
            free_bytes,
            self.config.defaults.reserve_bytes,
            self.paused,
            self.storage_paused,
        ) == StorageDecision::PauseForStorage;
        self.apply_hold(was_holding);
        if self.state == State::Running && !self.capture.is_alive() {
            self.stop();
            // Auto Game waits for the next game rather than reopening a window that has gone.
            self.game = None;
            self.start();
        }
    }

    /// Auto Game's choice of window, given the one that has stayed in front. The game being
    /// recorded is kept, so looking at something else does not discard its buffer; only an app
    /// with a profile takes over from one without.
    pub fn observe_foreground(&mut self, front: Option<&GameWindow>) {
        if !self.auto_game() {
            return;
        }
        let excluded = &self.config.defaults.excluded_executables;
        let Some(front) = front.filter(|w| is_game(w, &self.config.profiles, excluded)) else {
            return;
        };
        let new_window = self
            .game
            .as_ref()
            .is_none_or(|game| game.window != front.window);
        let switch = match &self.state {
            State::Stopped => false,
            State::Waiting => true,
            State::Faulted(_) => new_window,
            State::Running => {
                new_window
                    && has_profile(front, &self.config.profiles)
                    && self
                        .game
                        .as_ref()
                        .is_some_and(|game| !has_profile(game, &self.config.profiles))
            }
        };
        if switch {
            self.stop();
            self.game = Some(front.clone());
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
        let before = effective(&self.config, self.game.as_ref()).0;
        let after = effective(&config, self.game.as_ref()).0;
        let restart = config.clip_root != self.config.clip_root
            || pipeline_settings(&before) != pipeline_settings(&after);
        if config.defaults.capture != self.config.defaults.capture {
            self.game = None;
        }
        self.config = config;
        self.revision = revision;
        self.notice = None;
        match self.state {
            State::Running if restart => {
                self.stop();
                self.start();
            }
            State::Running if before.focus_privacy != after.focus_privacy => {
                self.capture.set_focus_privacy(after.focus_privacy);
            }
            State::Waiting | State::Faulted(_) => self.start(),
            _ => {}
        }
        ReplyCode::Ok
    }

    /// Unpausing a faulted Host is also how the user asks it to try again.
    pub fn set_paused(&mut self, paused: bool) -> ReplyCode {
        let was_holding = self.holding();
        self.paused = paused;
        match self.state {
            State::Faulted(_) if !paused => self.start(),
            _ => self.apply_hold(was_holding),
        }
        ReplyCode::Ok
    }

    pub fn save_replay(&mut self, seconds: u32) -> ReplyCode {
        // Writing a clip would eat into the reserve.
        if self.state != State::Running || self.storage_paused {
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
        if self.state != State::Running || self.holding() {
            return ReplyCode::Rejected;
        }
        match self.capture.add_marker() {
            Ok(()) => ReplyCode::Ok,
            Err(reason) => self.refuse(reason),
        }
    }

    pub fn status(&self) -> HostStatus {
        let (settings, active_profile) = effective(&self.config, self.game.as_ref());
        let mut audio_routes = Vec::new();
        if settings.system_audio {
            audio_routes.push(AudioRoute::System);
        }
        if settings.microphone {
            audio_routes.push(AudioRoute::Microphone);
        }
        let (phase, detail) = match &self.state {
            State::Stopped => (RecorderPhase::Idle, self.notice.clone()),
            State::Waiting => (
                RecorderPhase::WaitingForGame,
                Some("open a full-screen game, or one that has a profile".into()),
            ),
            State::Running if self.storage_paused => (
                RecorderPhase::StoragePaused,
                Some("free space is below the reserve; no clips were deleted".into()),
            ),
            State::Running if self.paused => (RecorderPhase::Paused, self.notice.clone()),
            State::Running if self.capture.is_masked() => {
                (RecorderPhase::PrivacyMasking, self.notice.clone())
            }
            State::Running => (RecorderPhase::Buffering, self.notice.clone()),
            State::Faulted(reason) => (RecorderPhase::Faulted, Some(reason.clone())),
        };
        HostStatus {
            phase,
            buffered_seconds: match self.state {
                State::Running => self.capture.buffered_seconds().min(settings.replay_seconds),
                _ => 0,
            },
            capture_mode: match settings.capture {
                CaptureMode::AutoGame => CaptureKind::AutoGame,
                CaptureMode::Window(_) => CaptureKind::Window,
                CaptureMode::Display(_) => CaptureKind::Display,
            },
            active_profile,
            storage: StorageHealth {
                free_bytes: self.free_bytes,
                reserve_bytes: settings.reserve_bytes,
            },
            audio_routes,
            revision: self.revision,
            detail,
        }
    }

    fn auto_game(&self) -> bool {
        self.config.defaults.capture == CaptureMode::AutoGame
    }

    /// True while either the user or the storage reserve keeps capture paused.
    fn holding(&self) -> bool {
        self.paused || self.storage_paused
    }

    fn apply_hold(&mut self, was_holding: bool) {
        if self.state == State::Running && self.holding() != was_holding {
            self.capture.set_paused(self.holding());
        }
    }

    fn refuse(&mut self, reason: String) -> ReplyCode {
        self.notice = Some(reason);
        ReplyCode::Rejected
    }

    /// `<clips>/<game>/<game> <date time>.mp4`, with the partial file beside it.
    fn next_clip_paths(&self) -> (PathBuf, PathBuf) {
        let game = clip_group(&self.config.defaults.capture, self.game.as_ref());
        let folder = self.config.clip_root.join(&game);
        let stem = format!("{game} {}", naddle_windows::local_timestamp());
        (1u32..)
            .map(|n| {
                let name = match n {
                    1 => format!("{stem}.mp4"),
                    n => format!("{stem} ({n}).mp4"),
                };
                (folder.join(format!("{name}.partial")), folder.join(name))
            })
            .find(|(partial, finished)| !partial.exists() && !finished.exists())
            .expect("an unused clip name exists")
    }
}
