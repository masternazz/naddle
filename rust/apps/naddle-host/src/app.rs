//! Wires the Host together and runs it until the user quits.

use crate::tray_view::{length, tray_view, with_update};
use crate::updates;
use crate::{CapturePort, FileSettings, HostLifecycle, HostService, RecoveryJournal};
use naddle_core::{Chord, GameWindow, HostStatus, HotkeyAction, RecorderPhase, Settle};
use naddle_ipc::{AuthenticatedPipeServer, ReplyCode, load_or_create_token};
use naddle_windows::{ShellEvent, TrayAction, TrayView};
use std::cell::RefCell;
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

pub struct HostApp {
    service: Arc<HostService>,
    server: AuthenticatedPipeServer,
    data: PathBuf,
}

impl HostApp {
    /// Claims the pipe before touching the journal, so a second Host cannot disturb the first. The
    /// second one gets an `AddrInUse` error.
    pub fn new(
        paths: HostPaths,
        pipe: &str,
        capture: Box<dyn CapturePort>,
    ) -> Result<Self, Box<dyn Error>> {
        let data = paths.data.clone();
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
        Ok(Self {
            service,
            server,
            data,
        })
    }

    pub fn service(&self) -> Arc<HostService> {
        self.service.clone()
    }

    /// Runs until Quit, Ctrl+C or the end of `events`, then shuts down in order and says which it
    /// was. An internal error in one action or check does not end it.
    /// `tray` receives what the tray shows, changed or not, and, for a finished save, a message to pop up.
    /// `register` replaces the system hotkeys, one of which may be the overlay's, and returns the
    /// indexes another program holds.
    /// `sound` plays the confirmation after a save, when the settings ask for it.
    /// Once a day, never during a save, it looks for a newer Naddle (`updates`).
    pub async fn run(
        self,
        mut events: Receiver<ShellEvent>,
        tray: impl Fn(TrayView, Option<&str>),
        register: impl Fn(&[Chord], Option<usize>) -> Vec<usize>,
        sound: impl Fn(),
    ) -> Result<&'static str, Box<dyn Error>> {
        let Self {
            service,
            server,
            data,
        } = self;
        // A newer version is shown in the menu, and announced once (`updates::look`).
        let available = RefCell::new(None::<String>);
        let tray = |mut view: TrayView, balloon: Option<&str>| {
            if let Some(version) = available.borrow().as_deref() {
                with_update(&mut view.menu, version);
            }
            tray(view, balloon);
        };
        let (found_sender, mut found) = tokio::sync::mpsc::channel(1);
        let mut look_at = tokio::time::Instant::now() + updates::FIRST_LOOK;
        check_health(&service);
        service.lifecycle().start();
        // The chords and actions in force; a hotkey event indexes into this list.
        // The overlay's has no action here: the shell opens the panel itself.
        let mut applied = Vec::new();
        apply_hotkeys(&service, &register, &mut applied);
        let mut serving = tokio::spawn(server.run());
        let mut tick = tokio::time::interval(Duration::from_millis(500));
        let mut reported = None;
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
                            actions.spawn(dispatch(service.clone(), action.clone()));
                        }
                    }
                    Some(ShellEvent::Tray(TrayAction::Run(action))) => {
                        actions.spawn(dispatch(service.clone(), Some(action)));
                    }
                    Some(ShellEvent::Tray(TrayAction::OpenClips)) => {
                        let root = service.lifecycle().clip_root().to_path_buf();
                        actions.spawn(open("The clips folder", move || open_clips(&root)));
                    }
                    Some(ShellEvent::Tray(TrayAction::OpenStudio)) => {
                        actions.spawn(open("Naddle", open_studio));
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
                Some(done) = actions.join_next() => {
                    let result = done.and_then(|result| result).unwrap_or_else(|_| {
                        Some(("That did not work because of an internal error.".into(), false))
                    });
                    if let Some((message, saved)) = result {
                        if saved && service.lifecycle().save_sound() {
                            sound();
                        }
                        tray(view_now(&service), Some(&message));
                    }
                }
                _ = tick.tick() => {
                    apply_hotkeys(&service, &register, &mut applied);
                    let service = service.clone();
                    // A window must stay in front for a moment before Auto Game takes it.
                    let game = front.observe(naddle_windows::foreground(), started.elapsed());
                    let checked = tokio::task::spawn_blocking(move || {
                        check_health(&service);
                        observe(&service, game.as_ref());
                        let mut host = service.lifecycle();
                        let finished = host.take_finished_session().then(|| host.save_sound());
                        drop(host);
                        (service.status_now(), view_now(&service), finished)
                    })
                    .await;
                    let Ok((status, view, finished)) = checked else { continue };
                    // A session that ended by itself (the reserve, a closed game) is saved too.
                    if let Some(with_sound) = finished {
                        if with_sound {
                            sound();
                        }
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
                _ = tokio::time::sleep_until(look_at) => {
                    let settings = service.lifecycle().update_settings();
                    let saving = service.is_saving() || !actions.is_empty();
                    look_at = tokio::time::Instant::now()
                        + if saving { updates::AFTER_SAVE } else { updates::LOOK_AGAIN };
                    if !settings.check {
                        available.replace(None);
                    } else if !saving {
                        // Its own thread: a slow network must not hold up the loop or the exit.
                        let (sender, data) = (found_sender.clone(), data.clone());
                        std::thread::spawn(move || {
                            let _ = sender.blocking_send(updates::look(&data, settings.test_versions));
                        });
                    }
                }
                Some(newer) = found.recv() => {
                    let message = newer
                        .as_ref()
                        .filter(|(_, first)| *first)
                        .map(|(version, _)| updates::message(version));
                    available.replace(newer.map(|(version, _)| version));
                    tray(view_now(&service), message.as_deref());
                }
                result = &mut serving => break Err(format!("the pipe server stopped: {result:?}").into()),
                result = tokio::signal::ctrl_c() => break result.map(|()| "Ctrl+C").map_err(Into::into),
            }
        };
        serving.abort();
        // A clip still being written is finished before capture is torn down.
        while actions.join_next().await.is_some() {}
        service.lifecycle().shutdown();
        outcome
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
    TrayView {
        overlay: host.overlay(),
        ..tray_view(&host.status(), host.source_name(), &host.hotkeys())
    }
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

/// Carries out a hotkey or tray action. A save returns the message that confirms it, and whether
/// the clip was saved.
async fn dispatch(
    service: Arc<HostService>,
    action: Option<HotkeyAction>,
) -> Result<Option<(String, bool)>, tokio::task::JoinError> {
    tokio::task::spawn_blocking(move || {
        let action = action?;
        let before = service.status_now();
        let was_recording = before.recording_seconds.is_some();
        let code = service.perform(&action);
        match action {
            HotkeyAction::SaveReplay { seconds } if code == ReplyCode::Ok => {
                // A replay that has just begun is shorter than what was asked for.
                let saved = length(seconds.min(before.buffered_seconds.max(1)));
                Some((format!("Clip saved, last {saved}"), true))
            }
            HotkeyAction::SaveReplay { .. } => Some((
                service
                    .status_now()
                    .detail
                    .unwrap_or_else(|| "There is nothing to save yet.".into()),
                false,
            )),
            HotkeyAction::Marker if code == ReplyCode::Ok => Some(("Marker added".into(), false)),
            HotkeyAction::Marker => Some((
                service
                    .status_now()
                    .detail
                    .unwrap_or_else(|| "No marker: nothing is being recorded.".into()),
                false,
            )),
            HotkeyAction::ToggleRecording if code == ReplyCode::Ok => {
                // A stopped recording is announced, with its sound, by the loop's tick, which
                // sees it finish; this only confirms a start.
                (!was_recording).then(|| ("Recording started".into(), false))
            }
            HotkeyAction::ToggleRecording => Some((
                service
                    .status_now()
                    .detail
                    .unwrap_or_else(|| "The recording did not start.".into()),
                false,
            )),
            _ => None,
        }
    })
    .await
}

/// Opens something from the tray. Like `dispatch`, it returns a message if that did not work.
async fn open(
    what: &str,
    open: impl FnOnce() -> std::io::Result<()> + Send + 'static,
) -> Result<Option<(String, bool)>, tokio::task::JoinError> {
    let outcome = tokio::task::spawn_blocking(open).await?;
    Ok(outcome
        .err()
        .map(|error| (format!("{what} could not be opened: {error}"), false)))
}

/// Studio is a separate process; the Host neither waits for it nor depends on it.
/// If it is already open, the new copy shows that window and ends.
fn open_studio() -> std::io::Result<()> {
    let studio = std::env::current_exe()?.with_file_name("naddle-studio.exe");
    Command::new(studio).spawn().map(drop)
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
