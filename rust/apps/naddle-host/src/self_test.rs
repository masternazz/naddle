//! Exercises the pipe, hotkey dispatch and shutdown against a capture that records nothing.

use naddle_core::{CaptureMode, FocusPrivacy, HotkeyAction, LocalStore, RecorderPhase, V3Config};
use naddle_host::{CapturePort, CaptureStart, ClipWriter, HostApp, HostPaths};
use naddle_ipc::{HostCommand, PipeClient, ReplyCode, load_or_create_token};
use naddle_windows::{ShellEvent, TrayAction};
use std::error::Error;
use std::path::Path;
use std::sync::Arc;
use std::sync::atomic::{AtomicU32, Ordering};
use std::time::Duration;

/// Counts saves and creates no media.
struct Dry(Arc<AtomicU32>);

impl CapturePort for Dry {
    fn failure(&self) -> Option<String> {
        None
    }

    fn start(&mut self, _: &CaptureStart) -> Result<(), String> {
        Ok(())
    }

    fn stop(&mut self) {}
    fn set_paused(&mut self, _: bool) {}

    fn set_focus_privacy(&mut self, _: FocusPrivacy) {}

    fn is_masked(&self) -> bool {
        false
    }

    fn buffered_seconds(&self) -> u32 {
        0
    }

    fn is_alive(&self) -> bool {
        true
    }

    fn freeze(&mut self, _: u32, _: &Path, _: &Path) -> Result<ClipWriter, String> {
        let saves = self.0.clone();
        Ok(Box::new(move || {
            saves.fetch_add(1, Ordering::SeqCst);
            Ok(())
        }))
    }

    fn add_marker(&mut self) -> Result<(), String> {
        Ok(())
    }
}

fn expect(condition: bool, what: &str) -> Result<(), Box<dyn Error>> {
    if condition {
        println!("self-test: {what}: ok");
        Ok(())
    } else {
        Err(format!("self-test failed: {what}").into())
    }
}

pub async fn run() -> Result<(), Box<dyn Error>> {
    let root = std::env::temp_dir().join(format!("naddle-v3-selftest-{}", std::process::id()));
    let pipe = format!(r"\\.\pipe\naddle-v3-selftest-{}", std::process::id());
    let saves = Arc::new(AtomicU32::new(0));
    let paths = HostPaths {
        data: root.join("data"),
        default_clip_root: root.join("clips"),
    };
    // A fixed target, so the test does not depend on a game being open.
    let mut config = V3Config::new(root.join("clips"));
    config.defaults.capture = CaptureMode::Display("self-test".into());
    LocalStore::save_atomic(&paths.data.join("config.json"), &config)?;
    let app = HostApp::new(paths, &pipe, Box::new(Dry(saves.clone())))?;
    let service = app.service();
    let token = load_or_create_token(&root.join(r"data\host.token"))?;
    let client = PipeClient::new(&pipe, &token, Duration::from_secs(5));
    let (events, receiver) = tokio::sync::mpsc::channel(8);

    // Owns the sender, so a failure closes the channel and the Host stops.
    let script = async move {
        let reply = client
            .request(HostCommand::SaveReplay { seconds: 30 })
            .await?;
        expect(reply.code == ReplyCode::Ok, "save through the pipe")?;
        events.send(ShellEvent::Hotkey(0)).await?;
        events
            .send(ShellEvent::Tray(TrayAction::Run(HotkeyAction::PauseResume)))
            .await?;
        events.send(ShellEvent::Tray(TrayAction::Quit)).await?;
        Ok::<_, Box<dyn Error>>(())
    };
    // Started first so the pipe is served while the script runs.
    let (outcome, scripted) = tokio::join!(
        app.run(receiver, |_, _| {}, |_, _| Vec::new(), |_, _| {}),
        script
    );
    scripted?;
    outcome?;

    expect(saves.load(Ordering::SeqCst) == 2, "hotkey save dispatched")?;
    expect(
        service.status_now().phase == RecorderPhase::Idle,
        "orderly shutdown",
    )?;
    expect(!root.join("clips").exists(), "no media written")?;
    std::fs::remove_dir_all(&root)?;
    println!("self-test: PASS");
    Ok(())
}
