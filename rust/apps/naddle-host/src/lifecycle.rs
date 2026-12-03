//! The Host state machine. It owns capture; no client can stop it by going away.

use crate::{RecoveryJournal, SettingsSource};
use naddle_core::{
    AudioRoute, CaptureKind, CaptureMode, Document, ExecutableIdentity, FocusPrivacy, GameWindow,
    HostStatus, HotkeyBinding, RecorderPhase, RecorderSettings, StorageDecision, StorageHealth,
    StoreError, V3Config, decide_storage, has_profile, is_game, resolve_profile,
};
use naddle_ipc::ReplyCode;
use std::path::{Path, PathBuf};

/// Health checks run twice a second, so a failed target is retried every five seconds.
const RETRY_TICKS: u32 = 10;

const GAME_CLOSED: &str = "The game closed. Its replay can still be saved.";

/// Writes one frozen clip.
pub type ClipWriter = Box<dyn FnOnce() -> Result<(), String> + Send>;

/// A save that has been frozen and not yet written.
pub struct PendingSave {
    partial: PathBuf,
    writer: ClipWriter,
}

impl PendingSave {
    /// Does the slow part. Call it without holding the Host.
    pub fn write(self) -> (PathBuf, Result<(), String>) {
        (self.partial, (self.writer)())
    }
}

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
    /// Why capture failed. `None` while it runs, or when its window simply closed.
    fn failure(&self) -> Option<String>;
    /// The sound tracks being recorded, while capture runs.
    fn audio_routes(&self) -> Option<Vec<AudioRoute>> {
        None
    }
    /// Missing or replaced sound, while capture runs. Less important than any other message.
    fn audio_notice(&self) -> Option<String> {
        None
    }
    /// Freezes the last `seconds`. The returned job writes the clip to `partial`, then renames it
    /// to `finished`; it runs without the Host waiting on it.
    fn freeze(
        &mut self,
        seconds: u32,
        partial: &Path,
        finished: &Path,
    ) -> Result<ClipWriter, String>;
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
    /// A closed Auto Game window's replay is still held by the capture port.
    kept: bool,
    /// The folder name of whatever was captured last, so a late save is filed correctly.
    group: String,
    /// The user's choice. It outlives every restart.
    paused: bool,
    storage_paused: bool,
    free_bytes: Option<u64>,
    revision: u64,
    recovered: bool,
    /// Ticks spent faulted since the last try.
    waited: u32,
    /// Capture failed while running, so Auto Game retries the same window.
    broke: bool,
    /// A problem that does not stop the buffer, such as a failed save.
    notice: Option<String>,
    /// Hotkey chords another program holds, as the Shell reported them.
    unavailable_hotkeys: Vec<String>,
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
            kept: false,
            group: String::new(),
            paused: false,
            storage_paused: false,
            free_bytes: None,
            revision: 0,
            recovered: false,
            waited: 0,
            broke: false,
            notice: None,
            unavailable_hotkeys: Vec::new(),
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
        self.kept = false;
        self.group = clip_group(&plan.settings.capture, plan.game.as_ref());
        self.state = match self.capture.start(&plan) {
            Ok(()) => {
                self.broke = false;
                State::Running
            }
            Err(reason) => State::Faulted(reason),
        };
    }

    pub fn stop(&mut self) {
        if self.state == State::Running || self.kept {
            self.capture.stop();
            self.kept = false;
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

    /// Whether a finished save plays the confirmation sound.
    pub fn save_sound(&self) -> bool {
        self.config.save_sound
    }

    /// The hotkeys as saved. The app registers them and reports back with `set_unavailable_hotkeys`.
    pub fn hotkeys(&self) -> Vec<HotkeyBinding> {
        self.config.hotkeys.clone()
    }

    pub fn set_unavailable_hotkeys(&mut self, chords: Vec<String>) {
        self.unavailable_hotkeys = chords;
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
        // A chosen screen or window may come back, for instance after a display is replugged.
        // Auto Game instead waits for a different window.
        if matches!(self.state, State::Faulted(_)) && (!self.auto_game() || self.broke) {
            self.waited += 1;
            if self.waited >= RETRY_TICKS {
                self.waited = 0;
                self.start();
            }
        }
        if self.state == State::Running && !self.capture.is_alive() {
            if let Some(reason) = self.capture.failure() {
                // The buffer went with the failed pipeline. Say so, and try again shortly.
                let reason = format!("Capture failed: {reason}");
                self.capture.stop();
                self.state = State::Faulted(reason.clone());
                self.notice = Some(reason);
                self.broke = true;
                self.waited = 0;
            } else if self.auto_game() {
                // Keep what was recorded, and wait for the next game rather than reopening a
                // window that has gone.
                self.kept = true;
                self.state = State::Waiting;
                self.game = None;
                self.notice = Some(GAME_CLOSED.into());
            } else {
                self.stop();
                self.start();
            }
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
            self.broke = false;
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

    /// Saves in one step, for callers that own the Host outright.
    pub fn save_replay(&mut self, seconds: u32) -> ReplyCode {
        match self.begin_save(seconds) {
            Ok(pending) => {
                let (partial, written) = pending.write();
                self.finish_save(&partial, written)
            }
            Err(code) => code,
        }
    }

    /// Freezes the clip and records that its file is about to be created.
    pub fn begin_save(&mut self, seconds: u32) -> Result<PendingSave, ReplyCode> {
        // Writing a clip would eat into the reserve. A game that has just closed can still be
        // saved, because its buffer is kept until the next capture starts.
        let holds_replay = match self.state {
            State::Running => true,
            State::Waiting => self.kept,
            _ => false,
        };
        if !holds_replay || self.storage_paused {
            return Err(ReplyCode::Rejected);
        }
        let (partial, finished) = self.next_clip_paths();
        if let Err(error) = self.journal.begin(&partial) {
            return Err(self.refuse(format!("the clip was not saved: {error}")));
        }
        match self.capture.freeze(seconds, &partial, &finished) {
            Ok(writer) => Ok(PendingSave { partial, writer }),
            Err(reason) => Err(self.refuse(format!("the clip was not saved: {reason}"))),
        }
    }

    pub fn finish_save(&mut self, partial: &Path, written: Result<(), String>) -> ReplyCode {
        if let Err(reason) = written {
            // The journal entry stays, so the next start sets any leftover aside.
            return self.refuse(format!("the clip was not saved: {reason}"));
        }
        self.notice = self
            .journal
            .complete(partial)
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
        let audio_routes = self.capture.audio_routes().unwrap_or_else(|| {
            // What settings ask for, until a capture knows more.
            let wanted = [
                (settings.system_audio, AudioRoute::System),
                (settings.microphone, AudioRoute::Microphone),
            ];
            wanted
                .into_iter()
                .filter_map(|(on, route)| on.then_some(route))
                .collect()
        });
        // Shown only where nothing more important is.
        let notice = || self.notice.clone().or_else(|| self.capture.audio_notice());
        let (phase, detail) = match &self.state {
            State::Stopped => (RecorderPhase::Idle, self.notice.clone()),
            State::Waiting => (
                RecorderPhase::WaitingForGame,
                Some(match &self.notice {
                    // A save error outranks the reminder that the replay is still here.
                    Some(notice) if self.kept => notice.clone(),
                    None if self.kept => GAME_CLOSED.into(),
                    _ => "Open a full-screen game, or one that has a profile.".into(),
                }),
            ),
            State::Running if self.storage_paused => (
                RecorderPhase::StoragePaused,
                Some("Free space is below the reserve. No clips were deleted.".into()),
            ),
            State::Running if self.paused => (RecorderPhase::Paused, notice()),
            State::Running if self.capture.is_masked() => (RecorderPhase::PrivacyMasking, notice()),
            State::Running => (RecorderPhase::Buffering, notice()),
            State::Faulted(reason) => (RecorderPhase::Faulted, Some(reason.clone())),
        };
        HostStatus {
            phase,
            paused: self.paused,
            buffered_seconds: if self.state == State::Running || self.kept {
                self.capture.buffered_seconds().min(settings.replay_seconds)
            } else {
                0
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
            unavailable_hotkeys: self.unavailable_hotkeys.clone(),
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
        let game = self.group.clone();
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
