//! Quality presets, the size of a replay, and the preset a PC can comfortably record.

use crate::RecorderSettings;
use serde::{Deserialize, Serialize};

const GIB: u64 = 1 << 30;
/// Bits per second for each audio track.
const AUDIO_BITS_PER_TRACK: u64 = 192_000;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum QualityPreset {
    Low,
    Medium,
    High,
    Native,
}

/// What a preset sets. `height` of `None` is the native height.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Quality {
    pub height: Option<u32>,
    pub frames_per_second: u32,
    pub bitrate_bits_per_second: u32,
}

impl QualityPreset {
    pub fn quality(self) -> Quality {
        let (height, frames_per_second, mbps) = match self {
            Self::Low => (Some(720), 30, 5),
            Self::Medium => (Some(1080), 60, 12),
            Self::High => (Some(1440), 60, 20),
            Self::Native => (None, 60, 30),
        };
        Quality {
            height,
            frames_per_second,
            bitrate_bits_per_second: mbps * 1_000_000,
        }
    }
}

/// What this PC has, as far as the recommendation cares.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct PcFacts {
    pub memory_bytes: u64,
    pub hardware_encoder: bool,
    pub dedicated_video_memory_bytes: u64,
    pub display_height: u32,
}

/// Size of a full replay: the video bitrate plus 192 kbit/s for each audio track.
pub fn estimated_bytes(settings: &RecorderSettings) -> u64 {
    // Separate audio splits what the PC plays into game, voice chat and, with a music list,
    // music. Two or more sources also get a mixed track.
    let (sources, planned) = if settings.channels.is_empty() {
        let programs =
            u64::from(settings.separate_audio) * (1 + u64::from(settings.has_music_programs()));
        let played = u64::from(settings.system_audio) * (1 + programs);
        let sources = played + u64::from(settings.microphone);
        (sources, sources)
    } else {
        // A channel that is off has no track in most clips; the mix exists from two channels.
        let plan = crate::plan_audio(settings, None, true).channels;
        (
            plan.iter().filter(|c| c.record).count() as u64,
            plan.len() as u64,
        )
    };
    let tracks = sources + u64::from(planned > 1);
    let bits_per_second =
        u64::from(settings.bitrate_bits_per_second) + tracks * AUDIO_BITS_PER_TRACK;
    bits_per_second * u64::from(settings.replay_seconds) / 8
}

/// Without a hardware encoder a game and the recorder fight for the processor, so Low. Integrated
/// graphics (little memory of their own) encode 1080p60 easily, but share the PC's RAM with the
/// game, so they need more of it. An "8 GB" PC reports a little under 8. Never above the screen.
pub fn recommend(facts: &PcFacts) -> QualityPreset {
    let integrated = facts.dedicated_video_memory_bytes < GIB;
    let enough = if integrated { 12 * GIB } else { 7 * GIB };
    if !facts.hardware_encoder || facts.memory_bytes < enough {
        return QualityPreset::Low;
    }
    if facts.display_height >= 1440 && facts.dedicated_video_memory_bytes >= 6 * GIB {
        QualityPreset::High
    } else if facts.display_height >= 1080 {
        QualityPreset::Medium
    } else {
        QualityPreset::Low
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const FULL: PcFacts = PcFacts {
        memory_bytes: 32 * GIB,
        hardware_encoder: true,
        dedicated_video_memory_bytes: 8 * GIB,
        display_height: 1440,
    };

    #[test]
    fn strong_pc_gets_high_and_never_above_the_screen() {
        assert_eq!(recommend(&FULL), QualityPreset::High);
        let small_screen = PcFacts {
            display_height: 1080,
            ..FULL
        };
        assert_eq!(recommend(&small_screen), QualityPreset::Medium);
        let laptop = PcFacts {
            display_height: 900,
            ..FULL
        };
        assert_eq!(recommend(&laptop), QualityPreset::Low);
    }

    #[test]
    fn weak_or_encoderless_pcs_get_low() {
        let no_encoder = PcFacts {
            hardware_encoder: false,
            ..FULL
        };
        let little_ram = PcFacts {
            memory_bytes: 4 * GIB,
            ..FULL
        };
        let integrated = PcFacts {
            dedicated_video_memory_bytes: GIB / 2,
            memory_bytes: 8 * GIB,
            ..FULL
        };
        assert_eq!(recommend(&no_encoder), QualityPreset::Low);
        assert_eq!(recommend(&little_ram), QualityPreset::Low);
        assert_eq!(recommend(&integrated), QualityPreset::Low);
        let roomier = PcFacts {
            memory_bytes: 15 * GIB,
            ..integrated
        };
        assert_eq!(recommend(&roomier), QualityPreset::Medium);
    }

    #[test]
    fn estimate_counts_video_and_every_track() {
        let settings = RecorderSettings {
            replay_seconds: 120,
            bitrate_bits_per_second: 20_000_000,
            microphone: true,
            system_audio: true,
            ..RecorderSettings::default()
        };
        // (20 Mbps + mix, game, voice, music and microphone at 192 kbps) x 120 s / 8
        assert_eq!(estimated_bytes(&settings), 314_400_000);
        let no_music = RecorderSettings {
            music_programs: Vec::new(),
            ..settings.clone()
        };
        assert_eq!(estimated_bytes(&no_music), 311_520_000);
        let silent = RecorderSettings {
            microphone: false,
            system_audio: false,
            ..settings
        };
        assert_eq!(estimated_bytes(&silent), 300_000_000);
    }
}
