//! Wires the Host together and runs it until the user quits.

use crate::{
    CapturePort, FileSettings, HostLifecycle, HostService, HotkeyAction, RecoveryJournal,
    default_hotkeys,
};
use naddle_core::{GameWindow, HostStatus, RecorderPhase, Settle};
use naddle_ipc::{AuthenticatedPipeServer, ReplyCode, load_or_create_token};
use naddle_windows::{ShellEvent, TrayAction};
use std::error::Error;
use std::path::PathBuf;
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
}

impl HostApp {
    /// Claims the pipe before touching the journal, so a second Host cannot disturb the first.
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
        let server = AuthenticatedPipeServer::bind(pipe, &token, service.clone())
            .map_err(|error| format!("is the recorder already running? {error}"))?;
        Ok(Self { service, server })
    }

    pub fn service(&self) -> Arc<HostService> {
        self.service.clone()
    }

    /// Runs until Quit, Ctrl+C or the end of `events`, then shuts down in order.
    /// `tray` receives the tooltip text and, for a finished save, a message to pop up.
    pub async fn run(
        self,
        mut events: Receiver<ShellEvent>,
        tray: impl Fn(&str, Option<&str>),
    ) -> Result<(), Box<dyn Error>> {
        let Self { service, server } = self;
        check_health(&service);
        service.lifecycle().start();
        let mut serving = tokio::spawn(server.run());
        let mut tick = tokio::time::interval(Duration::from_millis(500));
        let mut reported = None;
        let started = Instant::now();
        let mut front = Settle::new(Duration::from_secs(2));
        // Actions run beside the loop, so writing a clip never delays ticks or other presses.
        let mut actions = JoinSet::new();
        let outcome = loop {
            tokio::select! {
                event = events.recv() => match event {
                    None | Some(ShellEvent::Tray(TrayAction::Quit)) => break Ok(()),
                    Some(event) => {
                        actions.spawn(dispatch(service.clone(), event));
                    }
                },
                Some(done) = actions.join_next() => {
                    if let Some(message) = done?? {
                        tray(&tooltip(&service.status_now()), Some(&message));
                    }
                }
                _ = tick.tick() => {
                    let service = service.clone();
                    // A window must stay in front for a moment before Auto Game takes it.
                    let game = front.observe(naddle_windows::foreground(), started.elapsed());
                    let status = tokio::task::spawn_blocking(move || {
                        check_health(&service);
                        observe(&service, game.as_ref());
                        service.status_now()
                    })
                    .await?;
                    if reported.as_ref() != Some(&(status.phase, status.detail.clone())) {
                        println!("{:?} {}", status.phase, status.detail.as_deref().unwrap_or(""));
                        tray(&tooltip(&status), None);
                        reported = Some((status.phase, status.detail));
                    }
                }
                result = &mut serving => break Err(format!("the pipe server stopped: {result:?}").into()),
                result = tokio::signal::ctrl_c() => break result.map_err(Into::into),
            }
        };
        serving.abort();
        // A clip still being written is finished before capture is torn down.
        while actions.join_next().await.is_some() {}
        service.lifecycle().shutdown();
        outcome
    }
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

fn tooltip(status: &HostStatus) -> String {
    let state = match status.phase {
        RecorderPhase::Idle => "idle",
        RecorderPhase::WaitingForGame => "waiting for a game",
        RecorderPhase::Buffering => "replay ready",
        RecorderPhase::Paused => "paused",
        RecorderPhase::Saving => "saving",
        RecorderPhase::PrivacyMasking => "privacy on",
        RecorderPhase::StoragePaused => "paused, disk space is low",
        RecorderPhase::Faulted => "needs attention",
    };
    format!("Naddle: {state}")
}

/// Carries out a tray or hotkey action. A save returns the message that confirms it.
async fn dispatch(
    service: Arc<HostService>,
    event: ShellEvent,
) -> Result<Option<String>, tokio::task::JoinError> {
    tokio::task::spawn_blocking(move || {
        let action = match event {
            ShellEvent::Hotkey(index) => default_hotkeys().get(index).map(|(_, action)| *action),
            ShellEvent::Tray(TrayAction::SaveReplay) => Some(default_hotkeys()[0].1),
            ShellEvent::Tray(TrayAction::PauseResume) => Some(HotkeyAction::TogglePause),
            ShellEvent::Tray(TrayAction::OpenStudio) => {
                open_studio();
                None
            }
            ShellEvent::Tray(TrayAction::Quit) => None,
        }?;
        let code = service.perform(action);
        match action {
            HotkeyAction::Save(_) if code == ReplyCode::Ok => Some("Replay saved.".into()),
            HotkeyAction::Save(_) => Some(
                service
                    .status_now()
                    .detail
                    .unwrap_or_else(|| "There is nothing to save yet.".into()),
            ),
            _ => None,
        }
    })
    .await
}

/// Studio is a separate process; the Host neither waits for it nor depends on it.
fn open_studio() {
    let studio = std::env::current_exe()
        .map(|host| host.with_file_name("naddle-studio.exe"))
        .unwrap_or_default();
    if let Err(error) = Command::new(&studio).spawn() {
        eprintln!("Studio could not be opened ({}): {error}", studio.display());
    }
}
