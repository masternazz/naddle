//! Wires the Host together and runs it until the user quits.

use crate::tray_view::{length, tray_view};
use crate::voice_child::{ChildVoice, NOT_INSTALLED, OTHER_VERSION, Restarts, program_stamp};
use crate::{CapturePort, FileSettings, HostLifecycle, HostService, RecoveryJournal};
use naddle_core::addons::{VOICE_PROGRAM, VoiceStart};
use naddle_core::{
    Chord, GameWindow, HostStatus, HotkeyAction, PendingAutoNames, RecorderPhase, Settle,
};
use naddle_ipc::{AuthenticatedPipeServer, ReplyCode, load_or_create_token};
use naddle_windows::program_version;
use naddle_windows::{
    ShellEvent, TrayAction, TrayView, VoiceClipper, VoiceEvent, VoiceListenerConfig,
};
use std::error::Error;
use std::io::ErrorKind;
use std::os::windows::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::Arc;
use std::time::{Duration, Instant};
use tokio::sync::mpsc::Receiver;
use tokio::task::JoinSet;

pub struct HostPaths {
    /// Settings, token and journal.
    pub data: PathBuf,
    pub default_clip_root: PathBuf,
}

/// Controls a running voice-clip listener (real SAPI listener or a test double).
pub trait VoiceController: Send {
    fn cancel_naming(&self, id: u64);
    /// True once the listener ended by itself. A test double that never ends keeps the default.
    fn ended(&self) -> bool {
        false
    }
}

impl VoiceController for VoiceClipper {
    fn cancel_naming(&self, id: u64) {
        VoiceClipper::cancel_naming(self, id);
    }
}

pub type VoiceFactory = Box<
    dyn Fn(
            VoiceListenerConfig,
            tokio::sync::mpsc::Sender<VoiceEvent>,
        ) -> Result<Box<dyn VoiceController>, String>
        + Send,
>;

/// Starts the voice listener and says whether it is installed.
pub struct VoiceProgram {
    pub start: VoiceFactory,
    /// Changes when the add-on is installed, replaced or removed; None when it is not installed.
    pub stamp: Box<dyn Fn() -> Option<String> + Send>,
}

enum ActionOutcome {
    Message(Option<String>),
    /// A clip was saved or named: the message announces it, and a click on the message opens it.
    Saved {
        clip: PathBuf,
        message: String,
    },
    VoiceSave {
        id: u64,
        auto_name: bool,
        code: ReplyCode,
        finished_path: Option<PathBuf>,
        message: Option<String>,
    },
}

pub struct HostApp {
    service: Arc<HostService>,
    server: AuthenticatedPipeServer,
}

impl HostApp {
    /// Claims the pipe before touching the journal, so a second Host cannot disturb the first. The
    /// second one gets an `AddrInUse` error.
    pub fn new(
        paths: HostPaths,
        pipe: &str,
        capture: Box<dyn CapturePort>,
    ) -> Result<Self, Box<dyn Error>> {
        let token = load_or_create_token(&paths.data.join("host.token"))?;
        let settings = FileSettings {
            path: paths.data.join("config.json"),
            default_clip_root: paths.default_clip_root,
        };
        let journal = RecoveryJournal::open(&paths.data.join("journal.json"))?;
        let lifecycle = HostLifecycle::new(capture, Box::new(settings), journal)?;
        let service = Arc::new(HostService::new(lifecycle));
        let server =
            AuthenticatedPipeServer::bind(pipe, &token, service.clone()).map_err(|error| {
                match error.kind() {
                    ErrorKind::PermissionDenied => {
                        std::io::Error::new(ErrorKind::AddrInUse, "the recorder is already running")
                    }
                    _ => error,
                }
            })?;
        Ok(Self { service, server })
    }

    pub fn service(&self) -> Arc<HostService> {
        self.service.clone()
    }

    /// Runs until Quit, Ctrl+C or the end of `events`, then shuts down in order and says which it
    /// was. An internal error in one action or check does not end it.
    /// `tray` receives what the tray shows, changed or not, and, for a finished save, a message to pop up.
    /// `register` replaces the system hotkeys, one of which may be the overlay's, and returns the
    /// indexes another program holds.
    /// `sound` plays the confirmation (volume, and whether it is the person's own sound) when the
    /// settings ask for it: as soon as a save from a hotkey, the tray or the overlay is accepted,
    /// and when a session is saved.
    pub async fn run(
        self,
        events: Receiver<ShellEvent>,
        tray: impl Fn(TrayView, Option<&str>),
        register: impl Fn(&[Chord], Option<usize>) -> Vec<usize>,
        sound: fn(u8, bool),
    ) -> Result<&'static str, Box<dyn Error>> {
        let program = std::env::current_exe()
            .ok()
            .map(|exe| exe.with_file_name(VOICE_PROGRAM));
        let stamp_of = program.clone();
        let version: std::sync::Mutex<Option<(String, String)>> = Default::default();
        let voice = VoiceProgram {
            stamp: Box::new(move || stamp_of.as_deref().and_then(program_stamp)),
            start: Box::new(move |config, tx| {
                let program = program.as_deref().ok_or(NOT_INSTALLED)?;
                // `--version` runs once per installed file; only an answer is kept, so a slow
                // first run (a virus scan) is tried again.
                let stamp = program_stamp(program);
                let mut cached = version.lock().map_err(|_| "internal error")?;
                if cached
                    .as_ref()
                    .is_none_or(|(at, _)| Some(at) != stamp.as_ref())
                {
                    *cached = match (stamp, program_version(program)) {
                        (Some(at), Some(read)) => Some((at, read)),
                        _ => None,
                    };
                }
                let read = cached.as_ref().map(|(_, read)| read.clone());
                drop(cached);
                version_verdict(read.as_deref(), env!("CARGO_PKG_VERSION"))?;
                let start = VoiceStart {
                    settings: config.settings,
                    microphone_device: config.microphone_device,
                };
                ChildVoice::start(program, &start, move |event| {
                    let _ = tx.try_send(event);
                })
                .map(|child| Box::new(child) as Box<dyn VoiceController>)
            }),
        };
        self.run_with_voice(events, tray, register, sound, voice)
            .await
    }

    pub async fn run_with_voice(
        self,
        mut events: Receiver<ShellEvent>,
        tray: impl Fn(TrayView, Option<&str>),
        register: impl Fn(&[Chord], Option<usize>) -> Vec<usize>,
        sound: fn(u8, bool),
        voice: VoiceProgram,
    ) -> Result<&'static str, Box<dyn Error>> {
        let Self { service, server } = self;
        check_health(&service);
        service.lifecycle().start();
        // The chords and actions in force; a hotkey event indexes into this list.
        // The overlay's has no action here: the shell opens the panel itself.
        let mut applied = Vec::new();
        apply_hotkeys(&service, &register, &mut applied);
        // Each listener gets its own channel, so a replaced one's late events are dropped.
        let (_, mut voice_rx) = tokio::sync::mpsc::channel::<VoiceEvent>(1);
        let mut applied_voice = None;
        let mut active_voice = None;
        let mut restarts = Restarts::default();
        if let Some(msg) = apply_voice_clip(
            &service,
            &voice,
            &mut voice_rx,
            &mut applied_voice,
            &mut active_voice,
            &mut restarts,
            Instant::now(),
        ) {
            tray(view_now(&service), Some(&msg));
        }
        let mut pending_names = PendingAutoNames::default();
        let mut last_voice_error = None;
        let mut serving = tokio::spawn(server.run());
        let mut tick = tokio::time::interval(Duration::from_millis(500));
        let mut reported = None;
        // The clip the last "saved" message announced, for a click on that message.
        let mut announced: Option<PathBuf> = None;
        let mut last_phase = None;
        let started = Instant::now();
        let mut front = Settle::new(Duration::from_secs(2));
        // Actions run beside the loop, so writing a clip never delays ticks or other presses.
        let mut actions = JoinSet::new();
        let outcome = loop {
            tokio::select! {
                event = events.recv() => match event {
                    None => break Ok("closed by Windows, the installer or another program"),
                    Some(ShellEvent::Tray(TrayAction::Quit)) => break Ok("Quit in the tray menu"),
                    Some(ShellEvent::Hotkey(index)) => {
                        if let Some((_, action)) = applied.get(index) {
                            actions.spawn(dispatch(service.clone(), action.clone(), sound));
                        }
                    }
                    Some(ShellEvent::Tray(TrayAction::Run(action))) => {
                        actions.spawn(dispatch(service.clone(), Some(action), sound));
                    }
                    Some(ShellEvent::Tray(TrayAction::OpenClips)) => {
                        let root = service.lifecycle().clip_root().to_path_buf();
                        actions.spawn(open("The clips folder", move || open_clips(&root)));
                    }
                    Some(ShellEvent::Tray(TrayAction::OpenStudio)) => {
                        actions.spawn(open("Naddle", || open_studio(None)));
                    }
                    Some(ShellEvent::Tray(TrayAction::OpenSavedClip)) => {
                        let clip = clip_to_show(announced.as_deref());
                        // An open Studio finds it in the status; a new one in its argument.
                        service.lifecycle().show_clip(clip.clone());
                        actions.spawn(open("Naddle", move || open_studio(clip)));
                    }
                    Some(ShellEvent::Volume { channel, percent }) => {
                        let service = service.clone();
                        // Waited for, so that two changes are saved in their order.
                        let saved = tokio::task::spawn_blocking(move || {
                            let code = service.lifecycle().set_volume(&channel, percent);
                            let trouble = (code != ReplyCode::Ok).then(|| service.status_now().detail);
                            (view_now(&service), trouble.flatten())
                        })
                        .await;
                        if let Ok((view, trouble)) = saved {
                            tray(view, trouble.as_deref());
                        }
                    }
                },
                Some(voice_event) = voice_rx.recv() => match voice_event {
                    VoiceEvent::Triggered { id, seconds, auto_name, .. } => {
                        // The microphone works, so a later failure is news again.
                        last_voice_error = None;
                        if auto_name {
                            pending_names.register(id);
                        }
                        actions.spawn(voice_save(service.clone(), id, seconds, auto_name, sound));
                    }
                    VoiceEvent::Named { id, label } => {
                        if let Some((path, Some(label))) = pending_names.on_named(id, label) {
                            actions.spawn(rename_saved_clip(path, label));
                        }
                    }
                    VoiceEvent::Listening { note } => {
                        service.lifecycle().set_voice_clip_error(note);
                    }
                    // The listener retries by itself; the same problem is shown once.
                    VoiceEvent::Error(error) => {
                        let changed = service.lifecycle().set_voice_clip_error(Some(error.clone()));
                        // A listener that flaps between listening and failing says it once.
                        if changed && last_voice_error.as_ref() != Some(&error) {
                            tray(view_now(&service), Some(&error));
                            last_voice_error = Some(error);
                        }
                    }
                },
                Some(done) = actions.join_next() => {
                    let outcome = done
                        .unwrap_or_else(|_| {
                            Ok(ActionOutcome::Message(Some(
                                "That did not work because of an internal error.".into(),
                            )))
                        })
                        .unwrap_or_else(|_| {
                            ActionOutcome::Message(Some(
                                "That did not work because of an internal error.".into(),
                            ))
                        });
                    match outcome {
                        ActionOutcome::Message(Some(message)) => {
                            tray(view_now(&service), Some(&message));
                        }
                        ActionOutcome::Message(None) => {}
                        ActionOutcome::Saved { clip, message } => {
                            announced = Some(clip);
                            tray(view_now(&service), Some(&message));
                        }
                        ActionOutcome::VoiceSave {
                            id,
                            auto_name,
                            code,
                            finished_path,
                            message,
                        } => {
                            if code == ReplyCode::Ok {
                                announced.clone_from(&finished_path);
                            }
                            if code != ReplyCode::Ok {
                                if auto_name {
                                    pending_names.cancel(id);
                                    if let Some(voice) = active_voice.as_ref() {
                                        voice.cancel_naming(id);
                                    }
                                }
                                if let Some(message) = message {
                                    tray(view_now(&service), Some(&message));
                                }
                            } else if auto_name {
                                if let Some(path) = finished_path {
                                    if let Some((clip_path, label)) = pending_names.on_saved(id, path) {
                                        if let Some(label) = label {
                                            actions.spawn(rename_saved_clip(clip_path, label));
                                        } else if let Some(message) = message {
                                            tray(view_now(&service), Some(&message));
                                        }
                                    } else {
                                        let stop_word = applied_voice
                                            .as_ref()
                                            .map(|(c, _)| c.settings.auto_name.stop_phrase.as_str())
                                            .unwrap_or("stop");
                                        let prompt = format!(
                                            "{} — say a name or \"{stop_word}\"",
                                            message.as_deref().unwrap_or("Clip saved")
                                        );
                                        tray(view_now(&service), Some(&prompt));
                                    }
                                }
                            } else if let Some(message) = message {
                                tray(view_now(&service), Some(&message));
                            }
                        }
                    }
                }
                _ = tick.tick() => {
                    apply_hotkeys(&service, &register, &mut applied);
                    if let Some(msg) = apply_voice_clip(
                        &service,
                        &voice,
                        &mut voice_rx,
                        &mut applied_voice,
                        &mut active_voice,
                        &mut restarts,
                        Instant::now(),
                    ) {
                        tray(view_now(&service), Some(&msg));
                    }
                    let service = service.clone();
                    // A window must stay in front for a moment before Auto Game takes it.
                    let game = front.observe(naddle_windows::foreground(), started.elapsed());
                    let checked = tokio::task::spawn_blocking(move || {
                        check_health(&service);
                        observe(&service, game.as_ref());
                        let mut host = service.lifecycle();
                        let finished = host.take_finished_session().map(|clip| (clip, host.save_sound()));
                        drop(host);
                        (service.status_now(), view_now(&service), finished)
                    })
                    .await;
                    let Ok((status, view, finished)) = checked else { continue };
                    // A session that ended by itself (the reserve, a closed game) is saved too.
                    if let Some((clip, with_sound)) = finished {
                        if let Some((volume, own)) = with_sound {
                            sound(volume, own);
                        }
                        announced = Some(clip);
                        tray(view.clone(), Some("Recording saved"));
                    }
                    if let Some(message) = trouble_message(last_phase, &status) {
                        tray(view.clone(), Some(&message));
                    }
                    tray(view, None);
                    last_phase = Some(status.phase);
                    if reported.as_ref() != Some(&(status.phase, status.detail.clone())) {
                        println!("{:?} {}", status.phase, status.detail.as_deref().unwrap_or(""));
                        reported = Some((status.phase, status.detail));
                    }
                }
                result = &mut serving => break Err(format!("the pipe server stopped: {result:?}").into()),
                result = tokio::signal::ctrl_c() => break result.map(|()| "Ctrl+C").map_err(Into::into),
            }
        };
        drop(active_voice);
        serving.abort();
        // A clip still being written is finished before capture is torn down.
        while actions.join_next().await.is_some() {}
        service.lifecycle().shutdown();
        outcome
    }
}

/// Only a version that was read and differs from ours is another version; no answer is retried.
pub(crate) fn version_verdict(read: Option<&str>, ours: &str) -> Result<(), String> {
    match read {
        Some(read) if read == ours => Ok(()),
        Some(_) => Err(OTHER_VERSION.into()),
        None => Err("it did not answer in time".into()),
    }
}

/// Starts, restarts or stops the voice listener when its settings or the add-on change, and
/// starts it again, after a back-off, when it ended by itself. Starting returns at once: the
/// listener reports on `voice_rx` whether it is listening.
#[doc(hidden)]
pub fn apply_voice_clip(
    service: &HostService,
    voice: &VoiceProgram,
    voice_rx: &mut tokio::sync::mpsc::Receiver<VoiceEvent>,
    applied: &mut Option<(VoiceListenerConfig, Option<String>)>,
    active: &mut Option<Box<dyn VoiceController>>,
    restarts: &mut Restarts,
    now: Instant,
) -> Option<String> {
    let (settings, microphone_device) = service.lifecycle().voice_clip_config();
    let wanted = settings.enabled.then(|| {
        (
            VoiceListenerConfig {
                settings,
                microphone_device,
            },
            (voice.stamp)(),
        )
    });
    let mut voice_tx = None;
    if wanted != *applied {
        // Stopping waits for the process, so it happens beside the loop.
        if let Some(old) = active.take() {
            tokio::task::spawn_blocking(move || drop(old));
        }
        restarts.reset();
        *applied = wanted.clone();
        let (tx, rx) = tokio::sync::mpsc::channel(64);
        *voice_rx = rx;
        voice_tx = Some(tx);
        match wanted {
            None => {
                service.lifecycle().set_voice_clip_error(None);
                return None;
            }
            Some((_, None)) => {
                service
                    .lifecycle()
                    .set_voice_clip_error(Some(NOT_INSTALLED.into()));
                return None;
            }
            Some(_) => {}
        }
    } else if active.as_ref().is_some_and(|child| child.ended()) {
        if let Some(old) = active.take() {
            tokio::task::spawn_blocking(move || drop(old));
        }
        let delay = restarts.ended(now);
        let text = format!(
            "Voice clipping stopped. It starts again in {} s.",
            delay.as_secs()
        );
        service.lifecycle().set_voice_clip_error(Some(text.clone()));
        return Some(text);
    } else if active.is_some() || !restarts.may_start(now) {
        return None;
    }
    let Some((cfg, Some(_))) = applied.clone() else {
        return None;
    };
    if active.is_some() {
        return None;
    }
    if voice_tx.is_none() {
        if service.lifecycle().voice_clip_error().as_deref() == Some(OTHER_VERSION) {
            return None;
        }
        // A restart gets a fresh channel too, so the ended listener's late events are dropped.
        let (tx, rx) = tokio::sync::mpsc::channel(64);
        *voice_rx = rx;
        voice_tx = Some(tx);
    }
    let tx = voice_tx?;
    match (voice.start)(cfg, tx) {
        Ok(controller) => {
            *active = Some(controller);
            restarts.started(now);
            service.lifecycle().set_voice_clip_error(None);
            None
        }
        Err(error) => {
            let changed = service
                .lifecycle()
                .set_voice_clip_error(Some(error.clone()));
            if error != OTHER_VERSION {
                restarts.ended(now);
            }
            changed.then(|| format!("Voice clipping did not start: {error}"))
        }
    }
}

/// Registers the saved hotkeys whenever they differ from the ones in force.
fn apply_hotkeys(
    service: &HostService,
    register: &impl Fn(&[Chord], Option<usize>) -> Vec<usize>,
    applied: &mut Vec<(Chord, Option<HotkeyAction>)>,
) {
    let (hotkeys, panel) = {
        let host = service.lifecycle();
        (host.hotkeys(), host.panel_hotkey())
    };
    // A binding that does not parse is skipped; saving validates them, so this is a guard only.
    let wanted: Vec<(Chord, Option<HotkeyAction>)> = hotkeys
        .into_iter()
        .filter_map(|binding| Some((binding.chord().ok()?, Some(binding.action))))
        .chain(panel.map(|chord| (chord, None)))
        .collect();
    if wanted == *applied {
        return;
    }
    let chords: Vec<Chord> = wanted.iter().map(|(chord, _)| chord.clone()).collect();
    let panel = wanted.iter().position(|(_, action)| action.is_none());
    let taken = register(&chords, panel)
        .into_iter()
        .filter_map(|index| chords.get(index))
        .map(ToString::to_string)
        .collect();
    service.lifecycle().set_unavailable_hotkeys(taken);
    *applied = wanted;
}

fn observe(service: &HostService, game: Option<&GameWindow>) {
    service.lifecycle().observe_foreground(game);
}

fn check_health(service: &HostService) {
    // Read outside the lock: a slow or missing drive must not stall commands.
    let root = service.lifecycle().clip_root().to_path_buf();
    let free = naddle_windows::free_bytes(&root);
    service.lifecycle().tick(free);
}

fn view_now(service: &HostService) -> TrayView {
    let host = service.lifecycle();
    let status = host.status();
    let mut view = TrayView {
        overlay: host.overlay(),
        ..tray_view(&status, host.source_name(), &host.hotkeys())
    };
    if let Some(overlay) = view.overlay.as_mut() {
        overlay.recording_seconds = status.recording_seconds;
    }
    view
}

/// The pop-up for recording that stopped by itself or cannot go on, once each time it happens: on
/// the tick the phase changes into the trouble, not on every tick it lasts.
fn trouble_message(before: Option<RecorderPhase>, status: &HostStatus) -> Option<String> {
    if before == Some(status.phase) {
        return None;
    }
    let reason = status.detail.as_deref().unwrap_or("");
    match status.phase {
        RecorderPhase::Faulted => Some(format!("Recording stopped. {reason}").trim().into()),
        RecorderPhase::StoragePaused => Some(
            format!("Recording paused because the disk is nearly full. {reason}")
                .trim()
                .into(),
        ),
        _ => None,
    }
}

/// Carries out a hotkey or tray action, and returns the message to show. A save plays `sound`
/// as soon as the clip is frozen, before it is written; a failed write says so in the message.
async fn dispatch(
    service: Arc<HostService>,
    action: Option<HotkeyAction>,
    sound: fn(u8, bool),
) -> Result<ActionOutcome, tokio::task::JoinError> {
    tokio::task::spawn_blocking(move || {
        let Some(action) = action else {
            return ActionOutcome::Message(None);
        };
        let before = service.status_now();
        let was_recording = before.recording_seconds.is_some();
        let (code, saved) = match action {
            HotkeyAction::SaveReplay { seconds } => {
                let with_sound = service.lifecycle().save_sound();
                service.save_returning_path(seconds, || {
                    if let Some((volume, own)) = with_sound {
                        sound(volume, own);
                    }
                })
            }
            _ => (service.perform(&action), None),
        };
        let message = match action {
            HotkeyAction::SaveReplay { seconds } => {
                Some(save_message(&service, &before, seconds, code))
            }
            HotkeyAction::Marker if code == ReplyCode::Ok => Some("Marker added".into()),
            HotkeyAction::Marker => Some(
                service
                    .status_now()
                    .detail
                    .unwrap_or_else(|| "No marker: nothing is being recorded.".into()),
            ),
            HotkeyAction::ToggleRecording if code == ReplyCode::Ok => {
                // A stopped recording is announced, with its sound, by the loop's tick, which
                // sees it finish; this only confirms a start.
                (!was_recording).then(|| "Recording started".into())
            }
            HotkeyAction::ToggleRecording => Some(
                service
                    .status_now()
                    .detail
                    .unwrap_or_else(|| "The recording did not start.".into()),
            ),
            _ => None,
        };
        match (saved, message) {
            (Some(clip), Some(message)) => ActionOutcome::Saved { clip, message },
            (_, message) => ActionOutcome::Message(message),
        }
    })
    .await
}

/// What a save of the last `seconds` says, from a hotkey, the tray or a voice phrase.
fn save_message(
    service: &HostService,
    before: &HostStatus,
    seconds: u32,
    code: ReplyCode,
) -> String {
    if code == ReplyCode::Ok {
        // A replay that has just begun is shorter than what was asked for.
        let saved = length(seconds.min(before.buffered_seconds.max(1)));
        format!("Clip saved, last {saved}")
    } else {
        service
            .status_now()
            .detail
            .unwrap_or_else(|| "There is nothing to save yet.".into())
    }
}

async fn voice_save(
    service: Arc<HostService>,
    id: u64,
    seconds: u32,
    auto_name: bool,
    sound: fn(u8, bool),
) -> Result<ActionOutcome, tokio::task::JoinError> {
    tokio::task::spawn_blocking(move || {
        let before = service.status_now();
        let with_sound = service.lifecycle().save_sound();
        let (code, finished_path) = service.save_returning_path(seconds, || {
            if let Some((volume, own)) = with_sound {
                sound(volume, own);
            }
        });
        let message = Some(save_message(&service, &before, seconds, code));
        ActionOutcome::VoiceSave {
            id,
            auto_name,
            code,
            finished_path,
            message,
        }
    })
    .await
}

async fn rename_saved_clip(
    clip_path: PathBuf,
    label: String,
) -> Result<ActionOutcome, tokio::task::JoinError> {
    tokio::task::spawn_blocking(move || match naddle_core::rename_clip(&clip_path, &label) {
        Ok(renamed) => {
            let stem = renamed
                .file_stem()
                .map(|s| s.to_string_lossy().into_owned())
                .unwrap_or(label);
            ActionOutcome::Saved {
                clip: renamed,
                message: format!("Clip named: {stem}"),
            }
        }
        Err(error) => {
            ActionOutcome::Message(Some(format!("Clip saved, but could not be named: {error}")))
        }
    })
    .await
}

/// Opens something from the tray. Like `dispatch`, it returns a message if that did not work.
async fn open(
    what: &str,
    open: impl FnOnce() -> std::io::Result<()> + Send + 'static,
) -> Result<ActionOutcome, tokio::task::JoinError> {
    let outcome = tokio::task::spawn_blocking(open).await?;
    Ok(ActionOutcome::Message(outcome.err().map(|error| {
        format!("{what} could not be opened: {error}")
    })))
}

/// Studio is a separate process; the Host neither waits for it nor depends on it.
/// If it is already open, the new copy shows that window and ends; the open one finds the clip
/// in the status.
fn open_studio(clip: Option<PathBuf>) -> std::io::Result<()> {
    let studio = std::env::current_exe()?.with_file_name("naddle-studio.exe");
    let mut command = Command::new(studio);
    if let Some(clip) = clip {
        command.arg("--clip").arg(clip);
    }
    command.spawn().map(drop)
}

/// The clip a click on the message means: the one it announced, while it is still there.
/// `None` opens the Library with nothing chosen.
fn clip_to_show(announced: Option<&Path>) -> Option<PathBuf> {
    announced
        .filter(|clip| clip.is_file())
        .map(Path::to_path_buf)
}

/// The folder is made with the first clip, which may not have been saved yet.
fn open_clips(root: &Path) -> std::io::Result<()> {
    std::fs::create_dir_all(root)?;
    Command::new(naddle_windows::windows_dir().join("explorer.exe"))
        // Quoted always: Explorer also splits its arguments at commas.
        .raw_arg(format!("\"{}\"", root.display()))
        .spawn()
        .map(drop)
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use naddle_core::{CaptureKind, StorageHealth};

    #[test]
    fn only_a_version_that_was_read_and_differs_is_another_version() {
        assert_eq!(version_verdict(Some("0.10.0"), "0.10.0"), Ok(()));
        assert_eq!(
            version_verdict(Some("0.9.0"), "0.10.0"),
            Err(OTHER_VERSION.into())
        );
        assert_ne!(version_verdict(None, "0.10.0"), Err(OTHER_VERSION.into()));
        assert!(version_verdict(None, "0.10.0").is_err());
    }

    #[test]
    fn a_click_on_the_saved_message_shows_that_clip_while_it_is_there() {
        let clip =
            std::env::temp_dir().join(format!("naddle-announced-{}.mp4", std::process::id()));
        std::fs::write(&clip, b"clip").unwrap();
        assert_eq!(clip_to_show(Some(clip.as_path())), Some(clip.clone()));
        // The test's own temp file.
        std::fs::remove_file(&clip).unwrap();
        assert_eq!(clip_to_show(Some(clip.as_path())), None);
        assert_eq!(clip_to_show(None), None);
    }

    pub(crate) fn status(phase: RecorderPhase, detail: Option<&str>) -> HostStatus {
        HostStatus {
            phase,
            paused: false,
            buffered_seconds: 0,
            capture_mode: CaptureKind::AutoGame,
            active_profile: None,
            storage: StorageHealth {
                free_bytes: None,
                reserve_bytes: 0,
            },
            channels: Vec::new(),
            revision: 0,
            detail: detail.map(String::from),
            unavailable_hotkeys: Vec::new(),
            recording_seconds: None,
            voice_clip_error: None,
            show_clip: None,
        }
    }

    #[test]
    fn a_fault_is_announced_once_per_occurrence() {
        use RecorderPhase::*;
        let sequence = [Buffering, Faulted, Faulted, Faulted, Buffering, Faulted];
        let mut before = None;
        let mut announced = 0;
        for phase in sequence {
            // The reason may change while it lasts; that is not a new occurrence.
            let detail = format!("reason {announced}");
            announced +=
                usize::from(trouble_message(before, &status(phase, Some(&detail))).is_some());
            before = Some(phase);
        }
        assert_eq!(announced, 2);
    }

    #[test]
    fn low_disk_is_announced_and_a_pause_by_the_user_is_not() {
        let low = status(
            RecorderPhase::StoragePaused,
            Some("Free space is below the reserve."),
        );
        let text = trouble_message(Some(RecorderPhase::Buffering), &low).unwrap();
        assert!(text.contains("disk is nearly full") && text.contains("below the reserve"));
        assert!(trouble_message(Some(RecorderPhase::StoragePaused), &low).is_none());
        let paused = status(RecorderPhase::Paused, None);
        assert!(trouble_message(Some(RecorderPhase::Buffering), &paused).is_none());
        // Starting up already in trouble is an occurrence too.
        assert!(trouble_message(None, &status(RecorderPhase::Faulted, None)).is_some());
    }
}
