#![allow(dead_code)]
use naddle_core::{
    ExecutableIdentity, GameProfile, Matcher, Overrides, RecorderSettings, V3Config,
};
use std::path::PathBuf;

pub fn defaults() -> RecorderSettings {
    RecorderSettings::default()
}

pub fn exe(path: &str) -> ExecutableIdentity {
    ExecutableIdentity {
        path: PathBuf::from(path),
    }
}

pub fn profiles() -> Vec<GameProfile> {
    vec![
        GameProfile {
            name: "Valorant anywhere".into(),
            matcher: Matcher::FileName("valorant.exe".into()),
            overrides: Overrides::default(),
        },
        GameProfile {
            name: "Valorant competitive".into(),
            matcher: Matcher::ExactPath(r"C:\Games\Valorant\valorant.exe".into()),
            overrides: Overrides {
                frames_per_second: Some(144),
                ..Overrides::default()
            },
        },
    ]
}

pub fn config() -> V3Config {
    let mut config = V3Config::new(PathBuf::from(r"C:\Clips"));
    config.profiles = profiles();
    config
}

/// A fresh empty directory unique to one test.
pub fn scratch(name: &str) -> PathBuf {
    let path = std::env::temp_dir().join(format!("naddle-v3-{name}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&path);
    std::fs::create_dir_all(&path).unwrap();
    path
}
