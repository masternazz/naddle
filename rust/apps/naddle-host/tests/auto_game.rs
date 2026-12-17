mod common;
use common::Rig;
use naddle_core::{
    CaptureMode, FocusPrivacy, GameProfile, GameWindow, Matcher, Overrides, RecorderPhase,
};
use naddle_ipc::ReplyCode;

fn window(id: isize, exe: &str) -> GameWindow {
    GameWindow {
        window: id,
        executable: format!(r"C:\Games\{exe}").into(),
        fills_monitor: true,
        known_game: false,
    }
}

/// Auto Game with one profile, for `special.exe`.
fn rig(name: &str) -> Rig {
    let rig = Rig::new(name);
    {
        let mut config = rig.settings.0.lock().unwrap();
        config.defaults.capture = CaptureMode::AutoGame;
        config.profiles.push(GameProfile {
            name: "Special".into(),
            matcher: Matcher::FileName("special.exe".into()),
            overrides: Overrides {
                frames_per_second: Some(30),
                microphone: Some(false),
                ..Overrides::default()
            },
        });
    }
    rig
}

#[test]
fn waits_for_a_game_then_records_it() {
    let rig = rig("wait");
    let mut host = rig.lifecycle();
    host.start();
    assert_eq!(host.status().phase, RecorderPhase::WaitingForGame);
    assert_eq!(host.save_replay(30), ReplyCode::Rejected);
    let mut ordinary = window(9, "chat.exe");
    ordinary.fills_monitor = false;
    host.observe_foreground(Some(&ordinary));
    host.observe_foreground(None);
    assert!(rig.calls().is_empty());

    host.observe_foreground(Some(&window(1, "game.exe")));
    assert_eq!(rig.calls(), ["start paused=false window=1 fps=60"]);
    assert_eq!(host.status().phase, RecorderPhase::Buffering);
}

#[test]
fn chat_and_music_apps_in_front_are_not_the_game() {
    let rig = rig("chatmusic");
    rig.settings
        .0
        .lock()
        .unwrap()
        .defaults
        .music_programs
        .push("player.exe".into());
    let mut host = rig.lifecycle();
    host.start();
    host.observe_foreground(Some(&window(7, "Discord.exe")));
    host.observe_foreground(Some(&window(8, "player.exe")));
    assert!(rig.calls().is_empty());

    host.observe_foreground(Some(&window(1, "game.exe")));
    assert_eq!(rig.calls(), ["start paused=false window=1 fps=60"]);
}

#[test]
fn stays_with_the_game_when_another_app_comes_forward() {
    let rig = rig("sticky");
    let mut host = rig.lifecycle();
    host.start();
    host.observe_foreground(Some(&window(1, "game.exe")));
    rig.calls();
    host.observe_foreground(Some(&window(2, "video.exe")));
    host.observe_foreground(None);
    assert!(rig.calls().is_empty(), "the buffer is not thrown away");
}

#[test]
fn a_profiled_game_takes_over_and_applies_its_settings() {
    let rig = rig("profile");
    let mut host = rig.lifecycle();
    host.start();
    host.observe_foreground(Some(&window(1, "game.exe")));
    rig.calls();

    host.observe_foreground(Some(&window(2, "special.exe")));
    assert_eq!(rig.calls(), ["stop", "start paused=false window=2 fps=30"]);
    let status = host.status();
    assert_eq!(status.active_profile.as_deref(), Some("Special"));
    assert_eq!(status.channels.len(), 1);

    host.observe_foreground(Some(&window(2, "special.exe")));
    host.observe_foreground(Some(&window(1, "game.exe")));
    assert!(rig.calls().is_empty(), "no takeover back");
}

#[test]
fn a_closed_game_returns_to_waiting_and_the_next_one_arms() {
    let rig = rig("closed");
    let mut host = rig.lifecycle();
    host.start();
    host.observe_foreground(Some(&window(1, "game.exe")));
    rig.calls();
    rig.capture.lock().unwrap().alive = false;
    host.tick(None);
    assert!(rig.calls().is_empty(), "the replay is not thrown away");
    assert_eq!(host.status().phase, RecorderPhase::WaitingForGame);
    assert!(host.status().buffered_seconds > 0);
    assert_eq!(host.save_replay(30), ReplyCode::Ok);
    assert_eq!(rig.calls(), ["save 30"]);
    let detail = host.status().detail.unwrap();
    assert!(detail.contains("can still be saved"), "{detail}");
    assert!(
        rig.files()[0].starts_with("game "),
        "filed under the closed game"
    );
    // Within a minute only a full-screen known game replaces the kept replay.
    host.observe_foreground(Some(&shaped(2, "next.exe", true, true)));
    assert_eq!(rig.calls(), ["stop", "start paused=false window=2 fps=60"]);
    host.shutdown();
}

#[test]
fn a_failed_window_is_not_retried_until_another_comes() {
    let rig = rig("failed");
    rig.capture.lock().unwrap().fail_start = true;
    let mut host = rig.lifecycle();
    host.start();
    host.observe_foreground(Some(&window(1, "game.exe")));
    host.observe_foreground(Some(&window(1, "game.exe")));
    assert_eq!(rig.calls().len(), 1);
    rig.capture.lock().unwrap().fail_start = false;
    host.observe_foreground(Some(&window(2, "next.exe")));
    assert_eq!(host.status().phase, RecorderPhase::Buffering);
}

#[test]
fn nothing_arms_after_shutdown() {
    let rig = rig("shutdown");
    let mut host = rig.lifecycle();
    host.start();
    host.shutdown();
    host.observe_foreground(Some(&window(1, "game.exe")));
    assert!(rig.calls().is_empty());
}

#[test]
fn masking_is_reported_and_a_privacy_change_applies_without_a_restart() {
    let rig = rig("privacy");
    let mut host = rig.lifecycle();
    host.start();
    host.observe_foreground(Some(&window(1, "game.exe")));
    rig.calls();
    rig.capture.lock().unwrap().masked = true;
    assert_eq!(host.status().phase, RecorderPhase::PrivacyMasking);

    rig.settings.0.lock().unwrap().defaults.focus_privacy = FocusPrivacy::Continue;
    assert_eq!(host.reload(1), ReplyCode::Ok);
    assert_eq!(rig.calls(), ["privacy Continue"]);
}

#[test]
fn switching_to_a_display_starts_without_waiting_for_a_game() {
    let rig = rig("modes");
    let mut host = rig.lifecycle();
    host.start();
    rig.settings.0.lock().unwrap().defaults.capture = CaptureMode::Display("d".into());
    assert_eq!(host.reload(1), ReplyCode::Ok);
    assert_eq!(rig.calls(), ["start paused=false"]);
}

#[test]
fn clips_are_filed_under_the_game() {
    let rig = rig("folders");
    let mut host = rig.lifecycle();
    host.start();
    host.observe_foreground(Some(&window(1, "game.exe")));
    assert_eq!(host.save_replay(30), ReplyCode::Ok);
    assert_eq!(host.save_replay(30), ReplyCode::Ok);
    let folder = rig.dir.join("clips").join("game");
    assert_eq!(std::fs::read_dir(folder).unwrap().count(), 2);
    assert!(rig.files()[0].starts_with("game 2"), "{:?}", rig.files());
}

fn shaped(id: isize, exe: &str, fills_monitor: bool, known_game: bool) -> GameWindow {
    GameWindow {
        fills_monitor,
        known_game,
        ..window(id, exe)
    }
}

#[test]
fn a_known_game_in_a_window_arms() {
    let rig = rig("windowed");
    let mut host = rig.lifecycle();
    host.start();
    host.observe_foreground(Some(&shaped(3, "game.exe", false, true)));
    assert_eq!(rig.calls(), ["start paused=false window=3 fps=60"]);
}

#[test]
fn a_full_screen_known_game_takes_over_from_a_windowed_one() {
    let rig = rig("better");
    let mut host = rig.lifecycle();
    host.start();
    host.observe_foreground(Some(&shaped(1, "launcher.exe", false, true)));
    rig.calls();

    host.observe_foreground(Some(&shaped(2, "game.exe", true, true)));
    assert_eq!(rig.calls(), ["stop", "start paused=false window=2 fps=60"]);
}

#[test]
fn a_windowed_known_program_does_not_take_over_from_a_full_screen_game() {
    let rig = rig("equal");
    let mut host = rig.lifecycle();
    host.start();
    host.observe_foreground(Some(&shaped(1, "game.exe", true, false)));
    rig.calls();
    host.observe_foreground(Some(&shaped(2, "other.exe", false, true)));
    assert!(rig.calls().is_empty(), "equal rank, the buffer is kept");
}

#[test]
fn a_full_screen_app_does_not_take_over_from_a_known_game() {
    let rig = rig("lower");
    let mut host = rig.lifecycle();
    host.start();
    host.observe_foreground(Some(&shaped(1, "game.exe", true, true)));
    rig.calls();
    host.observe_foreground(Some(&shaped(2, "app.exe", true, false)));
    assert!(rig.calls().is_empty(), "lower rank, the buffer is kept");
}

/// Records `game.exe` full screen and known, then closes it, so its replay is kept.
fn closed(name: &str) -> (Rig, naddle_host::HostLifecycle) {
    let rig = rig(name);
    let mut host = rig.lifecycle();
    host.start();
    host.observe_foreground(Some(&shaped(1, "game.exe", true, true)));
    rig.capture.lock().unwrap().alive = false;
    host.tick(None);
    rig.calls();
    rig.capture.lock().unwrap().alive = true;
    (rig, host)
}

#[test]
fn a_windowed_program_does_not_throw_away_a_closed_games_replay() {
    let (rig, mut host) = closed("keep");
    host.observe_foreground(Some(&shaped(2, "launcher.exe", false, true)));
    assert!(rig.calls().is_empty(), "the replay is kept");
    assert_eq!(host.save_replay(30), ReplyCode::Ok);
}

#[test]
fn a_full_screen_known_game_arms_soon_after_one_closed() {
    let (rig, mut host) = closed("next");
    host.observe_foreground(Some(&shaped(2, "next.exe", true, true)));
    assert_eq!(rig.calls(), ["stop", "start paused=false window=2 fps=60"]);
}

#[test]
fn after_a_minute_any_game_arms_again() {
    let (rig, mut host) = closed("minute");
    for _ in 0..120 {
        host.tick(None);
    }
    host.observe_foreground(Some(&shaped(2, "launcher.exe", false, true)));
    assert_eq!(rig.calls(), ["stop", "start paused=false window=2 fps=60"]);
}

#[test]
fn a_game_that_goes_full_screen_keeps_its_new_rank() {
    let rig = rig("refresh");
    let mut host = rig.lifecycle();
    host.start();
    host.observe_foreground(Some(&shaped(1, "game.exe", false, true)));
    rig.calls();
    host.observe_foreground(Some(&shaped(1, "game.exe", true, true)));
    assert!(rig.calls().is_empty(), "the same window is not restarted");
    host.observe_foreground(Some(&shaped(2, "other.exe", true, true)));
    assert!(rig.calls().is_empty(), "equal rank now, the game stays");
}
