//! Per-game profiles: a matcher plus only the settings that differ from the defaults.

use crate::RecorderSettings;
use serde::{Deserialize, Serialize};
use std::path::PathBuf;

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum Matcher {
    ExactPath(PathBuf),
    FileName(String),
}

impl Matcher {
    /// Windows paths compare without regard to case or slash direction.
    pub(crate) fn key(&self) -> (bool, String) {
        match self {
            Self::ExactPath(path) => (true, normalise(&path.to_string_lossy())),
            Self::FileName(name) => (false, normalise(name)),
        }
    }
}

fn normalise(text: &str) -> String {
    text.replace('/', r"\").to_lowercase()
}

/// A profile either keeps the native height or sets one. Leaving the field out keeps the default.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum HeightOverride {
    Native,
    Height(u32),
}

#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct Overrides {
    pub replay_seconds: Option<u32>,
    pub frames_per_second: Option<u32>,
    pub bitrate_bits_per_second: Option<u32>,
    pub microphone: Option<bool>,
    pub system_audio: Option<bool>,
    pub output_height: Option<HeightOverride>,
    /// No overlay over this game, whatever the overlay settings say.
    #[serde(default)]
    pub hide_overlay: bool,
}

impl Overrides {
    pub(crate) fn apply(&self, defaults: &RecorderSettings) -> RecorderSettings {
        let mut settings = defaults.clone();
        settings.replay_seconds = self.replay_seconds.unwrap_or(settings.replay_seconds);
        settings.frames_per_second = self.frames_per_second.unwrap_or(settings.frames_per_second);
        settings.bitrate_bits_per_second = self
            .bitrate_bits_per_second
            .unwrap_or(settings.bitrate_bits_per_second);
        settings.microphone = self.microphone.unwrap_or(settings.microphone);
        settings.system_audio = self.system_audio.unwrap_or(settings.system_audio);
        settings.output_height = match self.output_height {
            None => settings.output_height,
            Some(HeightOverride::Native) => None,
            Some(HeightOverride::Height(height)) => Some(height),
        };
        settings
    }
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct GameProfile {
    pub name: String,
    pub matcher: Matcher,
    #[serde(default)]
    pub overrides: Overrides,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ExecutableIdentity {
    pub path: PathBuf,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct EffectiveProfile {
    pub profile_name: Option<String>,
    pub settings: RecorderSettings,
    pub hide_overlay: bool,
}

/// An exact-path profile wins over a file-name profile.
pub fn resolve_profile(
    defaults: &RecorderSettings,
    profiles: &[GameProfile],
    game: &ExecutableIdentity,
) -> EffectiveProfile {
    let path = Matcher::ExactPath(game.path.clone()).key();
    let name = path.1.rsplit('\\').next().unwrap_or_default().to_string();
    let found = [path, (false, name)].iter().find_map(|wanted| {
        profiles
            .iter()
            .find(|profile| profile.matcher.key() == *wanted)
    });
    EffectiveProfile {
        profile_name: found.map(|profile| profile.name.clone()),
        settings: found.map_or_else(
            || defaults.clone(),
            |profile| profile.overrides.apply(defaults),
        ),
        hide_overlay: found.is_some_and(|profile| profile.overrides.hide_overlay),
    }
}
