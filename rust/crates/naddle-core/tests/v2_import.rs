use naddle_core::{CaptureMode, Matcher, import_v2};
use std::path::PathBuf;

const V2: &str = include_str!("fixtures/v2-config.naddle");

#[test]
fn settings_profiles_and_the_clip_folder_carry_over() {
    let imported = import_v2(V2, PathBuf::from(r"C:\default")).unwrap();
    let config = imported.config;
    assert_eq!(config.clip_root, PathBuf::from(r"D:\Clips"));
    assert_eq!(config.defaults.frames_per_second, 30);
    assert_eq!(config.defaults.bitrate_bits_per_second, 12_000_000);
    assert_eq!(config.defaults.replay_seconds, 120);
    assert_eq!(config.defaults.capture, CaptureMode::AutoGame);
    assert_eq!(config.defaults.excluded_executables, ["obs64.exe"]);
    assert!(config.defaults.microphone && config.defaults.system_audio);
    let [profile] = config.profiles.as_slice() else {
        panic!("one profile");
    };
    assert_eq!(profile.name, "Portal \"2\"");
    assert_eq!(profile.matcher, Matcher::FileName("portal2.exe".into()));
    assert_eq!(profile.overrides.frames_per_second, Some(120));
    assert_eq!(profile.overrides.microphone, Some(false));
    assert_eq!(
        profile.overrides.replay_seconds, None,
        "same as the default"
    );
}

#[test]
fn anything_else_is_refused() {
    let root = || PathBuf::from(r"C:\default");
    assert!(import_v2("{}", root()).is_err());
    assert!(import_v2("NADDLE-CONFIG\t9\n", root()).is_err());
    assert!(import_v2("NADDLE-CONFIG\t3\n", root()).is_err());
}
