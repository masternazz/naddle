//! Audio channels: what the user lists in settings, and the meter a channel shows.

use serde::{Deserialize, Serialize};
use std::collections::HashSet;
use std::time::Duration;

pub const MAX_CHANNELS: usize = 8;

/// A channel's position in the list. It is the channel's identity while a recording runs.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash, Serialize, Deserialize)]
pub struct ChannelId(pub u8);

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum ChannelSource {
    /// The program being recorded.
    Game,
    /// The first running program of this list.
    Programs(Vec<String>),
    /// What an output device plays. `None` is the Windows default.
    Output(Option<String>),
    /// An input device. `None` is the Windows default.
    Input(Option<String>),
}

fn yes() -> bool {
    true
}

fn hundred() -> u16 {
    100
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct AudioChannel {
    pub name: String,
    pub source: ChannelSource,
    #[serde(default = "yes")]
    pub record: bool,
    #[serde(default = "yes")]
    pub in_mix: bool,
    /// 0 to 200. Changes the mix only.
    #[serde(default = "hundred")]
    pub volume_percent: u16,
    /// -500 to 500 milliseconds; a positive delay makes the sound later.
    #[serde(default)]
    pub delay_ms: i16,
    /// The microphone: the only sound kept while privacy hides the game.
    #[serde(default)]
    pub voice: bool,
}

pub fn validate_channels(channels: &[AudioChannel]) -> Result<(), String> {
    if channels.len() > MAX_CHANNELS {
        return Err(format!("at most {MAX_CHANNELS} sound channels"));
    }
    let mut names = HashSet::new();
    for channel in channels {
        let name = channel.name.trim();
        if name.is_empty() {
            return Err("a sound channel needs a name".into());
        }
        if !names.insert(name.to_lowercase()) {
            return Err(format!("two sound channels are called {name}"));
        }
        if channel.volume_percent > 200 {
            return Err("volume must be 0 to 200 percent".into());
        }
        if !(-500..=500).contains(&channel.delay_ms) {
            return Err("delay must be -500 to 500 ms".into());
        }
        match &channel.source {
            ChannelSource::Output(Some(device)) | ChannelSource::Input(Some(device))
                if device.is_empty() =>
            {
                return Err("a device name cannot be empty".into());
            }
            ChannelSource::Programs(list) if list.iter().all(|p| p.trim().is_empty()) => {
                return Err(format!("{name} needs at least one program"));
            }
            _ => {}
        }
    }
    Ok(())
}

/// How fast a meter falls, in level points a second.
const FALL_PER_SECOND: f64 = 40.0;

/// 0 is -60 dBFS or quieter, 100 is full scale. `peak` is the largest absolute sample.
pub fn level_of_peak(peak: u16) -> u8 {
    if peak == 0 {
        return 0;
    }
    let db = 20.0 * (f64::from(peak) / 32_768.0).log10();
    ((db + 60.0) / 60.0 * 100.0).clamp(0.0, 100.0).round() as u8
}

/// A level that was reached `age` ago, after falling by itself.
pub fn faded_level(level: u8, age: Duration) -> u8 {
    (f64::from(level) - FALL_PER_SECOND * age.as_secs_f64()).max(0.0) as u8
}

#[cfg(test)]
mod tests {
    use super::*;

    fn channel(name: &str) -> AudioChannel {
        AudioChannel {
            name: name.into(),
            source: ChannelSource::Game,
            record: true,
            in_mix: true,
            volume_percent: 100,
            delay_ms: 0,
            voice: false,
        }
    }

    #[test]
    fn the_limits_are_enforced() {
        assert!(validate_channels(&[channel("Game"), channel("Chat")]).is_ok());
        let nine: Vec<_> = (0..9).map(|n| channel(&format!("c{n}"))).collect();
        assert!(validate_channels(&nine).is_err());
        assert!(validate_channels(&nine[..8]).is_ok());
        assert!(validate_channels(&[channel("  ")]).is_err());
        assert!(validate_channels(&[channel("Game"), channel("game")]).is_err());
        let loud = AudioChannel {
            volume_percent: 201,
            ..channel("a")
        };
        assert!(validate_channels(&[loud]).is_err());
        let late = AudioChannel {
            delay_ms: 501,
            ..channel("a")
        };
        assert!(validate_channels(&[late]).is_err());
        let early = AudioChannel {
            delay_ms: -500,
            ..channel("a")
        };
        assert!(validate_channels(&[early]).is_ok());
        let empty = AudioChannel {
            source: ChannelSource::Programs(vec![]),
            ..channel("a")
        };
        assert!(validate_channels(&[empty]).is_err());
    }

    #[test]
    fn a_channel_written_with_only_its_name_and_source_gets_the_defaults() {
        let channel: AudioChannel =
            serde_json::from_str(r#"{"name":"Music","source":{"Input":null}}"#).unwrap();
        assert!(channel.record && channel.in_mix && !channel.voice);
        assert_eq!((channel.volume_percent, channel.delay_ms), (100, 0));
    }

    #[test]
    fn levels_map_decibels_and_fall_by_themselves() {
        assert_eq!(level_of_peak(0), 0);
        assert_eq!(level_of_peak(32_767), 100);
        assert_eq!(level_of_peak(32), 0, "about -60 dBFS");
        assert_eq!(level_of_peak(1_036), 50, "-30 dBFS");
        assert_eq!(faded_level(100, Duration::from_millis(500)), 80);
        assert_eq!(faded_level(10, Duration::from_secs(5)), 0);
    }
}
