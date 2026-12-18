use naddle_core::{GameProfile, GameWindow, Matcher, Overrides, Settle, is_game};
use std::time::Duration;

fn window(exe: &str, fills_monitor: bool) -> GameWindow {
    GameWindow {
        window: 1,
        executable: exe.into(),
        fills_monitor,
        known_game: false,
    }
}

fn profile(name: &str) -> GameProfile {
    GameProfile {
        name: name.into(),
        matcher: Matcher::FileName(name.into()),
        overrides: Overrides::default(),
    }
}

#[test]
fn a_full_screen_app_or_a_profiled_one_is_a_game() {
    let profiles = [profile("windowed.exe")];
    let game = |exe, full| is_game(&window(exe, full), &profiles, &[], &[]);
    assert!(game(r"C:\Games\full.exe", true));
    assert!(game(r"C:\Games\Windowed.EXE", false));
    assert!(!game(r"C:\Apps\chat.exe", false), "an ordinary window");
}

#[test]
fn windows_itself_and_naddle_are_never_games() {
    for exe in [
        r"C:\Windows\explorer.exe",
        r"C:\Windows\System32\LockApp.exe",
        r"C:\Naddle\naddle-studio.exe",
    ] {
        assert!(!is_game(&window(exe, true), &[], &[], &[]), "{exe}");
    }
}

#[test]
fn the_users_exclusions_beat_full_screen_and_profiles() {
    let profiles = [profile("video.exe")];
    let excluded = ["Video.exe".to_string()];
    assert!(!is_game(
        &window(r"C:\video.exe", true),
        &profiles,
        &excluded,
        &[]
    ));
}

#[test]
fn a_window_must_stay_in_front_before_it_counts() {
    let mut settle = Settle::new(Duration::from_secs(2));
    let at = Duration::from_secs;
    assert_eq!(settle.observe(Some(1), at(0)), None);
    assert_eq!(settle.observe(Some(1), at(1)), None);
    assert_eq!(settle.observe(Some(2), at(2)), None, "changed, start again");
    assert_eq!(settle.observe(Some(2), at(4)), Some(2));
    assert_eq!(settle.observe(Some(2), at(9)), Some(2), "stays settled");
    assert_eq!(settle.observe(None, at(10)), None);
    assert_eq!(settle.observe(Some(2), at(11)), None);
}
