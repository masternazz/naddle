//! The recorder must not end, unseen, because something around it or one part of it fails.

mod common;
use common::Rig;
use naddle_core::{LocalStore, V3Config};
use naddle_host::{
    CapturePort, CaptureStart, ClipWriter, FileSettings, HostApp, HostLifecycle, HostPaths,
    RecoveryJournal,
};
use naddle_windows::{ShellEvent, TrayAction, TrayView};
use std::path::Path;
use std::process::{Command, Stdio};
use std::time::{Duration, Instant};

/// Fails in the worst way whenever it is asked for a clip or whether it is alive.
struct Broken;

impl CapturePort for Broken {
    fn start(&mut self, _: &CaptureStart) -> Result<(), String> {
        Ok(())
    }
    fn stop(&mut self) {}
    fn set_paused(&mut self, _: bool) {}
    fn set_focus_privacy(&mut self, _: naddle_core::FocusPrivacy) {}
    fn is_masked(&self) -> bool {
        false
    }
    fn buffered_seconds(&self) -> u32 {
        0
    }
    fn is_alive(&self) -> bool {
        panic!("test: the health check fails")
    }
    fn failure(&self) -> Option<String> {
        None
    }
    fn freeze(&mut self, _: u32, _: &Path, _: &Path) -> Result<ClipWriter, String> {
        panic!("test: the save fails")
    }
    fn add_marker(&mut self) -> Result<(), String> {
        Ok(())
    }
}

#[tokio::test(flavor = "multi_thread")]
async fn an_internal_error_in_a_save_or_a_check_does_not_end_the_recorder() {
    let rig = Rig::new("broken");
    let config = rig.settings.0.lock().unwrap().clone();
    LocalStore::save_atomic(&rig.dir.join("config.json"), &config).unwrap();
    let paths = HostPaths {
        data: rig.dir.clone(),
        default_clip_root: rig.dir.join("clips"),
    };
    let pipe = format!(r"\\.\pipe\naddle-broken-test-{}", std::process::id());
    let app = HostApp::new(paths, &pipe, Box::new(Broken)).unwrap();
    let (events, receiver) = tokio::sync::mpsc::channel(8);
    let script = async move {
        events.send(ShellEvent::Hotkey(0)).await.unwrap();
        // Long enough for the save and for several checks.
        tokio::time::sleep(Duration::from_millis(1_300)).await;
        events.send(ShellEvent::Tray(TrayAction::Quit)).await
    };
    let messages = std::sync::Mutex::new(Vec::new());
    let tray = |_: TrayView, text: Option<&str>| {
        messages.lock().unwrap().extend(text.map(String::from));
    };
    let (outcome, sent) = tokio::join!(
        app.run(receiver, tray, |_, _| Vec::new(), |_, _| {}),
        script
    );
    assert_eq!(outcome.unwrap(), "Quit in the tray menu");
    sent.unwrap();
    assert!(messages.lock().unwrap()[0].contains("internal error"));
}

#[test]
fn damaged_settings_fall_back_to_the_ones_before() {
    let rig = Rig::new("damaged");
    let path = rig.dir.join("config.json");
    let mut config: V3Config = rig.settings.0.lock().unwrap().clone();
    config.defaults.microphone = false;
    LocalStore::save_atomic(&path, &config).unwrap();
    LocalStore::save_atomic(&path, &config).unwrap();
    std::fs::write(&path, b"").unwrap();
    let host = HostLifecycle::new(
        Box::new(Broken),
        Box::new(FileSettings {
            path: path.clone(),
            default_clip_root: rig.dir.join("other"),
        }),
        RecoveryJournal::open(&rig.dir.join("journal.json")).unwrap(),
    )
    .unwrap();
    assert!(host.status().detail.unwrap().contains("damaged"));
    let restored: V3Config = LocalStore::load(&path).unwrap();
    assert!(!restored.defaults.microphone);
}

/// Starts the real program as a terminal or an installer would, whose end of the output is then
/// gone. It has its own data folder and pipe, no hotkeys, and runs for about a second.
#[test]
fn the_program_outlives_the_one_that_started_it() {
    let rig = Rig::new("orphan");
    let data = rig.dir.join(r"Naddle\v3");
    let mut config = V3Config::new(rig.dir.join("clips"));
    config.hotkeys.clear();
    LocalStore::save_atomic(&data.join("config.json"), &config).unwrap();
    let mut host = Command::new(env!("CARGO_BIN_EXE_naddle-host"))
        .env("LOCALAPPDATA", &rig.dir)
        .env("USERPROFILE", &rig.dir)
        .env("USERNAME", format!("orphan-test-{}", std::process::id()))
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .unwrap();
    drop((host.stdout.take(), host.stderr.take()));
    let history = data.join("recorder.log");
    let deadline = Instant::now() + Duration::from_secs(10);
    let started = || std::fs::read_to_string(&history).is_ok_and(|text| text.contains("started"));
    while !started() && host.try_wait().unwrap().is_none() && Instant::now() < deadline {
        std::thread::sleep(Duration::from_millis(50));
    }
    // The first check prints too, after half a second.
    std::thread::sleep(Duration::from_millis(900));
    let ended = host.try_wait().unwrap();
    let _ = host.kill();
    let _ = host.wait();
    assert!(ended.is_none() && started(), "ended: {ended:?}");
}
