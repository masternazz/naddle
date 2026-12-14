//! Which sound sources a recording uses, decided from settings. No I/O.

use crate::{ChannelId, ChannelMix, ChannelSource, RecorderSettings};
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

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PlannedChannel {
    pub id: ChannelId,
    pub name: String,
    pub source: AudioSource,
    pub record: bool,
    pub in_mix: bool,
    pub volume_percent: u16,
    pub delay_ms: i16,
    pub voice: bool,
}

impl PlannedChannel {
    pub fn mix(&self) -> ChannelMix {
        ChannelMix {
            on: self.record,
            in_mix: self.in_mix,
            volume_percent: self.volume_percent,
            delay_ms: self.delay_ms,
        }
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct AudioPlan {
    /// In the order of the tracks in a clip, after the mix.
    pub channels: Vec<PlannedChannel>,
    /// The game's own sound was wanted but this Windows cannot isolate one program.
    pub process_audio_unsupported: bool,
}

impl AudioPlan {
    /// Channels that all record, named and sourced as given: for tools and tests.
    pub fn of(channels: &[(&str, AudioSource)]) -> Self {
        Self {
            channels: channels
                .iter()
                .enumerate()
                .map(|(n, (name, source))| planned(n, name, source.clone(), false))
                .collect(),
            process_audio_unsupported: false,
        }
    }

    pub fn mixes(&self) -> Vec<ChannelMix> {
        self.channels.iter().map(PlannedChannel::mix).collect()
    }
}

fn planned(index: usize, name: &str, source: AudioSource, voice: bool) -> PlannedChannel {
    PlannedChannel {
        id: ChannelId(index as u8),
        name: name.into(),
        source,
        record: true,
        in_mix: true,
        volume_percent: 100,
        delay_ms: 0,
        voice,
    }
}

/// `game_process` is the program being recorded, if the capture has one (a display has none).
/// `process_loopback` is whether Windows can record one program's sound. A program channel on a
/// Windows without it stays in the plan; the recorder reports it and leaves it silent.
pub fn plan_audio(
    settings: &RecorderSettings,
    game_process: Option<u32>,
    process_loopback: bool,
) -> AudioPlan {
    let mut plan = AudioPlan::default();
    let fallback = || AudioSource::Output(settings.output_device.clone());
    if settings.channels.is_empty() {
        let mut add = |name: &str, source, voice| {
            let channel = planned(plan.channels.len(), name, source, voice);
            plan.channels.push(channel);
        };
        if settings.system_audio {
            match game_process {
                Some(pid) if settings.separate_audio && process_loopback => {
                    add("Game", AudioSource::Process(pid), false);
                    add(
                        "Voice chat",
                        AudioSource::Program(settings.voice_programs.clone()),
                        false,
                    );
                    if settings.has_music_programs() {
                        add(
                            "Music",
                            AudioSource::Program(settings.music_programs.clone()),
                            false,
                        );
                    }
                }
                _ => {
                    plan.process_audio_unsupported =
                        game_process.is_some() && settings.separate_audio && !process_loopback;
                    add("System", fallback(), false);
                }
            }
        }
        if settings.microphone {
            add(
                "Microphone",
                AudioSource::Input(settings.microphone_device.clone()),
                true,
            );
        }
        return plan;
    }
    for (index, channel) in settings.channels.iter().enumerate() {
        let source = match &channel.source {
            ChannelSource::Game => match game_process {
                Some(pid) if process_loopback => AudioSource::Process(pid),
                _ => {
                    plan.process_audio_unsupported |= game_process.is_some() && !process_loopback;
                    fallback()
                }
            },
            ChannelSource::Programs(list) => AudioSource::Program(list.clone()),
            ChannelSource::Output(device) => AudioSource::Output(device.clone()),
            ChannelSource::Input(device) => AudioSource::Input(device.clone()),
        };
        let input = matches!(source, AudioSource::Input(_));
        // A profile that turns the microphone or the PC's sound off silences all of that kind.
        let allowed = if input {
            settings.microphone
        } else {
            settings.system_audio
        };
        plan.channels.push(PlannedChannel {
            id: ChannelId(index as u8),
            name: channel.name.trim().into(),
            source,
            record: channel.record && allowed,
            in_mix: channel.in_mix,
            volume_percent: channel.volume_percent,
            delay_ms: channel.delay_ms,
            voice: channel.voice,
        });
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
    use crate::AudioChannel;

    fn settings() -> RecorderSettings {
        RecorderSettings {
            microphone_device: Some("mic".into()),
            output_device: Some("out".into()),
            voice_programs: vec!["Discord.exe".into(), "Mumble.exe".into()],
            ..RecorderSettings::default()
        }
    }

    fn names(plan: &AudioPlan) -> Vec<&str> {
        plan.channels.iter().map(|c| c.name.as_str()).collect()
    }

    fn channel(name: &str, source: ChannelSource) -> AudioChannel {
        AudioChannel {
            name: name.into(),
            source,
            record: true,
            in_mix: true,
            volume_percent: 100,
            delay_ms: 0,
            voice: false,
        }
    }

    fn custom(channels: Vec<AudioChannel>) -> RecorderSettings {
        RecorderSettings {
            channels,
            ..settings()
        }
    }

    #[test]
    fn game_with_separate_audio_gets_game_voice_music_and_mic() {
        let plan = plan_audio(&settings(), Some(42), true);
        assert_eq!(names(&plan), ["Game", "Voice chat", "Music", "Microphone"]);
        assert_eq!(plan.channels[0].source, AudioSource::Process(42));
        assert_eq!(
            plan.channels[2].source,
            AudioSource::Program(vec!["Spotify.exe".into()])
        );
        assert_eq!(
            plan.channels[3].source,
            AudioSource::Input(Some("mic".into()))
        );
        assert!(plan.channels[3].voice && !plan.channels[0].voice && !plan.channels[2].voice);
        let ids: Vec<_> = plan.channels.iter().map(|c| c.id.0).collect();
        assert_eq!(ids, [0, 1, 2, 3]);
        assert!(!plan.process_audio_unsupported);
    }

    #[test]
    fn a_music_list_without_a_program_has_no_music_track() {
        for music in [Vec::new(), vec![" ".to_string()]] {
            let quiet = RecorderSettings {
                music_programs: music,
                ..settings()
            };
            assert_eq!(
                names(&plan_audio(&quiet, Some(42), true)),
                ["Game", "Voice chat", "Microphone"]
            );
        }
    }

    #[test]
    fn unsupported_windows_records_the_chosen_output_and_says_so() {
        let plan = plan_audio(&settings(), Some(42), false);
        assert_eq!(names(&plan), ["System", "Microphone"]);
        assert_eq!(
            plan.channels[0].source,
            AudioSource::Output(Some("out".into()))
        );
        assert!(plan.process_audio_unsupported);
    }

    #[test]
    fn display_capture_and_separate_audio_off_use_the_output() {
        let plan = plan_audio(&settings(), None, true);
        assert_eq!(names(&plan), ["System", "Microphone"]);
        assert!(!plan.process_audio_unsupported);
        let off = RecorderSettings {
            separate_audio: false,
            ..settings()
        };
        let plan = plan_audio(&off, Some(42), true);
        assert_eq!(names(&plan), ["System", "Microphone"]);
        assert!(!plan.process_audio_unsupported);
    }

    #[test]
    fn switches_remove_their_channels() {
        let quiet = RecorderSettings {
            system_audio: false,
            microphone: false,
            ..settings()
        };
        assert!(plan_audio(&quiet, Some(42), true).channels.is_empty());
        let no_mic = RecorderSettings {
            microphone: false,
            ..settings()
        };
        assert_eq!(names(&plan_audio(&no_mic, None, true)), ["System"]);
    }

    #[test]
    fn each_channel_source_becomes_its_own_audio_source() {
        let plan = plan_audio(
            &custom(vec![
                channel("Game", ChannelSource::Game),
                channel("Chat", ChannelSource::Programs(vec!["Discord.exe".into()])),
                channel("Music", ChannelSource::Output(Some("Sonar".into()))),
                channel("Mic", ChannelSource::Input(None)),
            ]),
            Some(7),
            true,
        );
        let sources: Vec<_> = plan.channels.iter().map(|c| c.source.clone()).collect();
        assert_eq!(
            sources,
            [
                AudioSource::Process(7),
                AudioSource::Program(vec!["Discord.exe".into()]),
                AudioSource::Output(Some("Sonar".into())),
                AudioSource::Input(None),
            ]
        );
        let ids: Vec<_> = plan.channels.iter().map(|c| c.id.0).collect();
        assert_eq!(ids, [0, 1, 2, 3]);
    }

    #[test]
    fn the_game_channel_falls_back_to_the_output_and_programs_stay() {
        let channels = vec![
            channel("Game", ChannelSource::Game),
            channel("Chat", ChannelSource::Programs(vec!["Discord.exe".into()])),
        ];
        // No program being recorded: the output, and nothing to complain about.
        let plan = plan_audio(&custom(channels.clone()), None, true);
        assert_eq!(
            plan.channels[0].source,
            AudioSource::Output(Some("out".into()))
        );
        assert!(!plan.process_audio_unsupported);
        // Windows cannot isolate a program: the output, with the notice. The chat channel keeps
        // its own source (the recorder leaves it silent) instead of becoming the whole output.
        let plan = plan_audio(&custom(channels), Some(7), false);
        assert_eq!(
            plan.channels[0].source,
            AudioSource::Output(Some("out".into()))
        );
        assert!(plan.process_audio_unsupported);
        assert!(matches!(plan.channels[1].source, AudioSource::Program(_)));
    }

    #[test]
    fn profile_switches_turn_off_inputs_or_everything_else() {
        let channels = vec![
            channel("Game", ChannelSource::Output(None)),
            channel("Mic", ChannelSource::Input(None)),
        ];
        let no_mic = RecorderSettings {
            microphone: false,
            ..custom(channels.clone())
        };
        let record: Vec<_> = plan_audio(&no_mic, None, true)
            .channels
            .iter()
            .map(|c| c.record)
            .collect();
        assert_eq!(record, [true, false]);
        let no_pc = RecorderSettings {
            system_audio: false,
            ..custom(channels)
        };
        let record: Vec<_> = plan_audio(&no_pc, None, true)
            .channels
            .iter()
            .map(|c| c.record)
            .collect();
        assert_eq!(record, [false, true]);
    }

    #[test]
    fn a_channels_own_settings_carry_into_the_plan() {
        let loud = AudioChannel {
            record: false,
            in_mix: false,
            volume_percent: 150,
            delay_ms: -40,
            voice: true,
            ..channel(" Aux ", ChannelSource::Input(None))
        };
        let plan = plan_audio(&custom(vec![loud]), None, true);
        let c = &plan.channels[0];
        assert_eq!(c.name, "Aux");
        assert_eq!(
            (c.record, c.in_mix, c.volume_percent, c.delay_ms, c.voice),
            (false, false, 150, -40, true)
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
