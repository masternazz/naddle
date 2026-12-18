//! When there is an overlay, and what its panel may change.

mod common;
use common::{FakeCapture, Rig};
use naddle_core::{
    AudioChannel, CaptureMode, ChannelSource, GameProfile, GameWindow, LocalStore, Matcher,
    Overrides, V3Config, window_value,
};
use naddle_host::{HostApp, HostPaths};
use naddle_ipc::ReplyCode;
use naddle_windows::{ShellEvent, TrayAction, TrayView};
use std::path::Path;
use std::sync::Mutex;

/// The overlay is on, with two channels, and Auto Game waits for a game.
fn rig(name: &str) -> Rig {
    let rig = Rig::new(name);
    {
        let mut config = rig.settings.0.lock().unwrap();
        config.overlay.enabled = true;
        config.overlay.panel_hotkey = Some("Ctrl+Shift+F7".into());
        config.defaults.capture = CaptureMode::AutoGame;
        config.defaults.channels = ["Game", "Voice chat"]
            .map(|name| AudioChannel {
                name: name.into(),
                source: ChannelSource::Output(None),
                record: true,
                in_mix: true,
                volume_percent: 100,
                delay_ms: 0,
                voice: false,
            })
            .into();
    }
    rig
}

fn game(id: isize, exe: &str) -> GameWindow {
    GameWindow {
        window: id,
        executable: format!(r"C:\Games\{exe}").into(),
        fills_monitor: true,
        known_game: false,
    }
}

#[test]
fn the_overlay_is_there_only_while_a_game_is_kept() {
    let rig = rig("overlay");
    let mut host = rig.lifecycle();
    host.start();
    assert_eq!(host.overlay(), None);
    host.observe_foreground(Some(&game(7, "game.exe")));
    let shown = host.overlay().unwrap();
    assert_eq!((shown.game, shown.source.as_str()), (7, "game"));
    assert_eq!(shown.channels[1], ("Voice chat".into(), 100));
    // It says that the recording is paused.
    host.set_paused(true);
    assert!(host.overlay().is_some());
    rig.capture.lock().unwrap().alive = false;
    host.tick(None);
    assert_eq!(host.overlay(), None);
}

#[test]
fn it_can_be_switched_off_for_one_game_and_for_all() {
    let rig = rig("overlay-off");
    rig.settings.0.lock().unwrap().profiles.push(GameProfile {
        name: "Special".into(),
        matcher: Matcher::FileName("special.exe".into()),
        overrides: Overrides {
            hide_overlay: true,
            ..Overrides::default()
        },
    });
    let mut host = rig.lifecycle();
    host.start();
    host.observe_foreground(Some(&game(7, "game.exe")));
    assert!(host.overlay().is_some());
    host.observe_foreground(Some(&game(8, "special.exe")));
    assert_eq!(host.overlay(), None);
    assert!(host.panel_hotkey().is_some());

    rig.settings.0.lock().unwrap().overlay.enabled = false;
    assert_eq!(host.reload(1), ReplyCode::Ok);
    assert_eq!(host.panel_hotkey(), None);
}

fn settings(rig: &Rig) -> V3Config {
    rig.settings.0.lock().unwrap().clone()
}

#[test]
fn a_chosen_window_has_the_overlay_and_a_whole_screen_has_not() {
    let rig = rig("overlay-window");
    let start = |capture| {
        rig.settings.0.lock().unwrap().defaults.capture = capture;
        let mut host = rig.lifecycle();
        host.start();
        host.overlay().map(|shown| shown.game)
    };
    let window = window_value(0x2a, Path::new(r"C:\Games\game.exe"));
    assert_eq!(start(CaptureMode::Window(window)), Some(0x2a));
    assert_eq!(start(CaptureMode::Display("d".into())), None);
}

#[test]
fn a_volume_is_saved_and_applied_without_a_restart_and_changes_nothing_else() {
    let rig = rig("overlay-volume");
    let mut host = rig.lifecycle();
    host.start();
    host.observe_foreground(Some(&game(7, "game.exe")));
    rig.calls();
    // Saved by Studio a moment ago, and not yet read by the Host.
    rig.settings.0.lock().unwrap().save_sound = false;
    let mut expected = settings(&rig);
    expected.defaults.channels[1].volume_percent = 140;

    assert_eq!(host.set_volume("Voice chat", 140), ReplyCode::Ok);
    assert_eq!(settings(&rig), expected);
    assert_eq!(rig.calls(), ["channels [true, true]"]);
    assert_eq!(host.overlay().unwrap().channels[1].1, 140);

    assert_eq!(host.set_volume("Renamed", 50), ReplyCode::Rejected);
    assert_eq!(settings(&rig), expected);
}

#[tokio::test(flavor = "multi_thread")]
async fn the_panels_key_is_registered_for_the_shell_and_its_volumes_reach_the_file() {
    let rig = rig("overlay-app");
    let file = rig.dir.join("config.json");
    {
        // No game of the user's may be found.
        let mut config = rig.settings.0.lock().unwrap();
        config.defaults.capture = CaptureMode::Display("d".into());
        LocalStore::save_atomic(&file, &*config).unwrap();
    }
    let paths = HostPaths {
        data: rig.dir.clone(),
        default_clip_root: rig.dir.join("clips"),
    };
    let pipe = format!(r"\\.\pipe\naddle-overlay-test-{}", std::process::id());
    let capture = Box::new(FakeCapture(rig.capture.clone()));
    let app = HostApp::new(paths, &pipe, capture).unwrap();
    let (events, receiver) = tokio::sync::mpsc::channel(8);
    for event in [
        // The panel's own key does nothing here.
        ShellEvent::Hotkey(4),
        ShellEvent::Volume {
            channel: "Game".into(),
            percent: 55,
        },
        ShellEvent::Tray(TrayAction::Quit),
    ] {
        events.send(event).await.unwrap();
    }
    let registered = Mutex::new(Vec::new());
    let register = |chords: &[naddle_core::Chord], panel: Option<usize>| {
        let panel = panel.map(|index| (index, chords[index].to_string()));
        registered.lock().unwrap().push((chords.len(), panel));
        Vec::new()
    };
    let tray = |_: TrayView, _: Option<&str>| {};
    app.run(receiver, tray, register, |_, _| {}).await.unwrap();
    let panel = Some((4, "Ctrl+Shift+F7".into()));
    assert_eq!(*registered.lock().unwrap(), [(5, panel)]);
    let saved: V3Config = LocalStore::load(&file).unwrap();
    assert_eq!(saved.defaults.channels[0].volume_percent, 55);
    assert!(!rig.calls().iter().any(|call| call.starts_with("save")));
}
