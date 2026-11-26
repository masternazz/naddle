mod common;
use common::{defaults, exe, profiles};
use naddle_core::resolve_profile;

#[test]
fn exact_path_profile_beats_filename_profile() {
    let game = exe("C:/Games/Valorant/valorant.exe");
    let effective = resolve_profile(&defaults(), &profiles(), &game);
    assert_eq!(
        effective.profile_name.as_deref(),
        Some("Valorant competitive")
    );
    assert_eq!(effective.settings.frames_per_second, 144);
    assert_eq!(effective.settings.replay_seconds, defaults().replay_seconds);
}

#[test]
fn filename_profile_matches_any_folder_ignoring_case() {
    let game = exe(r"D:\Other\VALORANT.EXE");
    let effective = resolve_profile(&defaults(), &profiles(), &game);
    assert_eq!(effective.profile_name.as_deref(), Some("Valorant anywhere"));
}

#[test]
fn unmatched_game_inherits_the_defaults() {
    let game = exe("C:/Games/other.exe");
    let effective = resolve_profile(&defaults(), &profiles(), &game);
    assert_eq!(effective.profile_name, None);
    assert_eq!(effective.settings, defaults());
}
