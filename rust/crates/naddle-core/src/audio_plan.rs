//! Which sound sources a recording uses, decided from settings. No I/O.

use crate::{AudioRoute, RecorderSettings};
use std::time::Duration;

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum AudioSource {
    /// What an output device plays. `None` is the Windows default.
    Output(Option<String>),
    /// A microphone or other input device. `None` is the Windows default.
    Input(Option<String>),
    /// One program and the programs it started.
    Process(u32),
    /// The first running program of this list, found again whenever it restarts.
    Program(Vec<String>),
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct AudioPlan {
    /// In the order of the tracks in a clip, after the mix.
    pub sources: Vec<(AudioRoute, AudioSource)>,
    /// Separate audio was wanted for a game but this Windows cannot isolate one program.
    pub process_audio_unsupported: bool,
}

impl AudioPlan {
    pub fn routes(&self) -> Vec<AudioRoute> {
        self.sources.iter().map(|(route, _)| *route).collect()
    }
}

/// `game_process` is the program being recorded, if the capture has one (a display has none).
/// `process_loopback` is whether Windows can record one program's sound.
pub fn plan_audio(
    settings: &RecorderSettings,
    game_process: Option<u32>,
    process_loopback: bool,
) -> AudioPlan {
    let mut plan = AudioPlan::default();
    if settings.system_audio {
        match game_process {
            Some(pid) if settings.separate_audio && process_loopback => {
                plan.sources
                    .push((AudioRoute::Game, AudioSource::Process(pid)));
                plan.sources.push((
                    AudioRoute::VoiceChat,
                    AudioSource::Program(settings.voice_programs.clone()),
                ));
            }
            _ => {
                plan.process_audio_unsupported =
                    game_process.is_some() && settings.separate_audio && !process_loopback;
                plan.sources.push((
                    AudioRoute::System,
                    AudioSource::Output(settings.output_device.clone()),
                ));
            }
        }
    }
    if settings.microphone {
        plan.sources.push((
            AudioRoute::Microphone,
            AudioSource::Input(settings.microphone_device.clone()),
        ));
    }
    plan
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ProcessEntry {
    pub id: u32,
    pub parent: u32,
    /// The program's file name, such as `Discord.exe`.
    pub executable: String,
}

/// The main process of the first listed program that is running. A program such as Discord runs
/// as many processes; the main one is the one whose parent is not the same program, and recording
/// its tree covers the others.
pub fn voice_root(processes: &[ProcessEntry], programs: &[String]) -> Option<u32> {
    programs.iter().find_map(|program| {
        let name = program.rsplit(['\\', '/']).next().unwrap_or(program);
        let same = |a: &str| a.eq_ignore_ascii_case(name);
        processes
            .iter()
            .filter(|p| same(&p.executable))
            .filter(|p| {
                !processes
                    .iter()
                    .any(|parent| parent.id == p.parent && same(&parent.executable))
            })
            .map(|p| p.id)
            .min()
    })
}

/// Whether a capture position can be trusted: not zero, and near the moment the buffer arrived.
/// Both are on the performance counter. Otherwise the caller stamps by arrival.
pub fn stamp_is_sane(position: Duration, arrival: Duration) -> bool {
    !position.is_zero() && position.abs_diff(arrival) <= Duration::from_secs(2)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn settings() -> RecorderSettings {
        RecorderSettings {
            microphone_device: Some("mic".into()),
            output_device: Some("out".into()),
            voice_programs: vec!["Discord.exe".into(), "Mumble.exe".into()],
            ..RecorderSettings::default()
        }
    }

    fn routes(plan: &AudioPlan) -> Vec<AudioRoute> {
        plan.routes()
    }

    #[test]
    fn game_with_separate_audio_gets_game_voice_and_mic() {
        let plan = plan_audio(&settings(), Some(42), true);
        assert_eq!(
            routes(&plan),
            [
                AudioRoute::Game,
                AudioRoute::VoiceChat,
                AudioRoute::Microphone
            ]
        );
        assert_eq!(plan.sources[0].1, AudioSource::Process(42));
        assert_eq!(plan.sources[2].1, AudioSource::Input(Some("mic".into())));
        assert!(!plan.process_audio_unsupported);
    }

    #[test]
    fn unsupported_windows_records_the_chosen_output_and_says_so() {
        let plan = plan_audio(&settings(), Some(42), false);
        assert_eq!(routes(&plan), [AudioRoute::System, AudioRoute::Microphone]);
        assert_eq!(plan.sources[0].1, AudioSource::Output(Some("out".into())));
        assert!(plan.process_audio_unsupported);
    }

    #[test]
    fn display_capture_and_separate_audio_off_use_the_output() {
        let plan = plan_audio(&settings(), None, true);
        assert_eq!(routes(&plan), [AudioRoute::System, AudioRoute::Microphone]);
        assert!(!plan.process_audio_unsupported);
        let off = RecorderSettings {
            separate_audio: false,
            ..settings()
        };
        let plan = plan_audio(&off, Some(42), true);
        assert_eq!(routes(&plan), [AudioRoute::System, AudioRoute::Microphone]);
        assert!(!plan.process_audio_unsupported);
    }

    #[test]
    fn switches_remove_their_routes() {
        let quiet = RecorderSettings {
            system_audio: false,
            microphone: false,
            ..settings()
        };
        assert!(plan_audio(&quiet, Some(42), true).sources.is_empty());
        let no_mic = RecorderSettings {
            microphone: false,
            ..settings()
        };
        assert_eq!(
            routes(&plan_audio(&no_mic, None, true)),
            [AudioRoute::System]
        );
    }

    fn entry(id: u32, parent: u32, executable: &str) -> ProcessEntry {
        ProcessEntry {
            id,
            parent,
            executable: executable.into(),
        }
    }

    #[test]
    fn voice_root_is_the_process_whose_parent_is_another_program() {
        let list = [
            entry(1, 0, "explorer.exe"),
            entry(50, 1, "Discord.exe"),
            entry(20, 50, "discord.exe"),
            entry(30, 50, "Discord.exe"),
            entry(60, 1, "Mumble.exe"),
        ];
        let programs = [
            "C:\\Apps\\Discord.exe".to_string(),
            "Mumble.exe".to_string(),
        ];
        assert_eq!(voice_root(&list, &programs), Some(50));
        // The list order decides which running program wins.
        let mumble_first = ["Mumble.exe".to_string(), "Discord.exe".to_string()];
        assert_eq!(voice_root(&list, &mumble_first), Some(60));
        assert_eq!(voice_root(&list[..1], &programs), None);
        assert_eq!(voice_root(&list, &[]), None);
    }

    #[test]
    fn timestamps_far_from_arrival_or_zero_are_not_used() {
        let arrival = Duration::from_secs(100);
        assert!(stamp_is_sane(Duration::from_millis(99_990), arrival));
        assert!(!stamp_is_sane(Duration::ZERO, arrival));
        assert!(!stamp_is_sane(Duration::from_secs(10), arrival));
        assert!(!stamp_is_sane(Duration::from_secs(500), arrival));
    }
}
