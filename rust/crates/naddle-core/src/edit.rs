//! The maths behind the clip editor: checking a request, lining cuts up with keyframes, working
//! out which tracks a clip has and moving markers. No files, no Windows.

use crate::library::ClipTrack;
use serde::{Deserialize, Serialize};
use std::time::Duration;

/// Shortest part that can be kept.
pub const MIN_PART: f64 = 0.1;
/// Times closer than this are the same time (the page rounds to milliseconds).
const EPS: f64 = 1e-6;

/// A stretch of the clip to keep, in seconds.
#[derive(Clone, Copy, Debug, PartialEq, Serialize, Deserialize)]
pub struct KeepRange {
    pub start: f64,
    pub end: f64,
}

/// What to do with one channel. `tracks[i]` is channel `i`; the mix is never in the list.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct TrackEdit {
    pub volume_percent: u16,
    pub in_mix: bool,
    /// Left out of the new file completely.
    pub muted: bool,
    pub clean_voice: bool,
    /// Both sides into the middle, keeping a one-sided mic at its level (see `Downmix`).
    /// Older edit data has none of these two: stereo, centred.
    #[serde(default)]
    pub mono: bool,
    /// -100 (left only) to 100 (right only). The other side is turned down; nothing gets louder.
    #[serde(default)]
    pub balance: i8,
}

impl TrackEdit {
    /// The gain of the left and the right side for the balance.
    pub fn side_gains(&self) -> [f32; 2] {
        let b = f32::from(self.balance.clamp(-100, 100)) / 100.0;
        [1.0 - b.max(0.0), 1.0 + b.min(0.0)]
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum Shape {
    Original,
    Vertical { center_percent: u8 },
    Square { center_percent: u8 },
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum EditOutput {
    /// Video is copied as it is; every kept part starts at a keyframe.
    Copy,
    Share {
        height: u32,
        shape: Shape,
        max_megabytes: Option<u32>,
    },
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct EditRequest {
    pub keep: Vec<KeepRange>,
    pub tracks: Vec<TrackEdit>,
    pub output: EditOutput,
}

impl EditRequest {
    /// `seconds` is the length of the clip and `channels` how many sound channels it has.
    pub fn validate(&self, seconds: f64, channels: usize) -> Result<(), String> {
        if self.keep.is_empty() {
            return Err("keep at least one part of the clip".into());
        }
        let mut before = 0.0;
        for part in &self.keep {
            if !(part.start.is_finite() && part.end.is_finite()) || part.start < 0.0 {
                return Err("a part starts before the clip or has no time".into());
            }
            if part.end > seconds + 0.05 {
                return Err("a part ends after the clip does".into());
            }
            if part.end - part.start < MIN_PART - EPS {
                return Err("every part must be at least 0.1 seconds long".into());
            }
            if part.start < before - EPS {
                return Err("the parts must be in order and not overlap".into());
            }
            before = part.end;
        }
        if self.tracks.len() != channels {
            return Err(format!(
                "the clip has {channels} sound channels but the request has {}",
                self.tracks.len()
            ));
        }
        if self.tracks.iter().any(|track| track.volume_percent > 200) {
            return Err("volume goes from 0 to 200 percent".into());
        }
        if self
            .tracks
            .iter()
            .any(|track| !(-100..=100).contains(&track.balance))
        {
            return Err("balance goes from -100 to 100".into());
        }
        Ok(())
    }
}

/// The heights a smaller file for sharing can have, as Studio offers them (`SHARE_HEIGHTS`).
const SHARE_HEIGHTS: [u32; 3] = [1080, 720, 480];

fn twenty() -> Option<u32> {
    Some(20)
}

fn full_hd() -> u32 {
    1080
}

/// The editor's Save as as it was last used, so the next edit starts the same way. Kept in
/// `config.json`; Studio writes it and the recorder does not use it.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct EditChoices {
    /// A smaller file for sharing rather than a full quality copy.
    #[serde(default)]
    pub share: bool,
    /// The biggest shared file in MB; `None` is no limit.
    #[serde(default = "twenty")]
    pub max_megabytes: Option<u32>,
    #[serde(default = "full_hd")]
    pub height: u32,
}

impl Default for EditChoices {
    fn default() -> Self {
        Self {
            share: false,
            max_megabytes: twenty(),
            height: full_hd(),
        }
    }
}

impl EditChoices {
    /// Only what Studio offers: one of its heights and a limit its field takes.
    pub fn validate(&self) -> Result<(), String> {
        if !SHARE_HEIGHTS.contains(&self.height) {
            return Err("the height must be 1080, 720 or 480".into());
        }
        if self
            .max_megabytes
            .is_some_and(|mb| !(1..=100_000).contains(&mb))
        {
            return Err("the size limit must be 1 to 100000 MB".into());
        }
        Ok(())
    }
}

/// The last keyframe at or before `time`; `time` itself when none is.
fn keyframe_before(keyframes: &[f64], time: f64) -> f64 {
    keyframes
        .iter()
        .copied()
        .filter(|&k| k <= time + EPS)
        .fold(None, |best: Option<f64>, k| {
            Some(best.map_or(k, |b| b.max(k)))
        })
        .unwrap_or(time)
}

/// Parts that meet or overlap become one, so nothing plays twice. `parts` are in order.
pub fn join_touching(parts: Vec<KeepRange>) -> Vec<KeepRange> {
    let mut out: Vec<KeepRange> = Vec::new();
    for part in parts {
        match out.last_mut() {
            Some(last) if part.start <= last.end + EPS => last.end = last.end.max(part.end),
            _ => out.push(part),
        }
    }
    out
}

/// What a full quality copy really holds: each part starts at its keyframe. Mirrors
/// `copyRanges` in Studio's `timeline.ts`.
pub fn align_to_keyframes(keep: &[KeepRange], keyframes: &[f64]) -> Vec<KeepRange> {
    join_touching(
        keep.iter()
            .map(|part| KeepRange {
                start: keyframe_before(keyframes, part.start),
                end: part.end,
            })
            .collect(),
    )
}

/// Bytes in a second of a preview file: 48 kHz, 16 bits, two sides.
const PREVIEW_BYTES_PER_SECOND: f64 = 192_000.0;

/// Whether a preview of `seconds` of sound can be made: it must leave `reserve_bytes` of the disk
/// free, so that it never stops a recording, and a WAV file cannot pass 4 GB.
pub fn check_preview(
    seconds: f64,
    free_bytes: Option<u64>,
    reserve_bytes: u64,
) -> Result<(), String> {
    let bytes = (seconds.max(0.0) * PREVIEW_BYTES_PER_SECOND) as u64 + 44;
    if bytes > u64::from(u32::MAX) {
        return Err("The clip is too long for a preview.".into());
    }
    if free_bytes.is_some_and(|free| free < bytes.saturating_add(reserve_bytes)) {
        return Err("There is not enough free space on the disk for a preview.".into());
    }
    Ok(())
}

/// Where the sound tracks of a clip come from. `sound_tracks` is how many the file has and
/// `names` the channels its info file lists. The first track is the mix when there are more
/// tracks than names, or, with no names at all, when there are two or more. Returns whether
/// there is a mix and one entry per channel, made up when the info has none.
pub fn track_layout(sound_tracks: usize, names: &[ClipTrack]) -> (bool, Vec<ClipTrack>) {
    let has_mix = if names.is_empty() {
        sound_tracks >= 2
    } else {
        sound_tracks > names.len()
    };
    let channels = sound_tracks - usize::from(has_mix);
    let tracks = (0..channels)
        .map(|n| {
            names.get(n).cloned().unwrap_or_else(|| ClipTrack {
                name: format!("Track {}", n + 1),
                in_mix: true,
                volume_percent: 100,
            })
        })
        .collect();
    (has_mix, tracks)
}

/// True when the request leaves every channel's sound as it is in the file. Without a mix
/// (one channel) the volume applies to the track itself, which is stored at 100, and `in_mix`
/// means nothing.
pub fn keeps_sound(request: &EditRequest, tracks: &[ClipTrack], has_mix: bool) -> bool {
    request.tracks.len() == tracks.len()
        && request.tracks.iter().zip(tracks).all(|(edit, track)| {
            !edit.muted
                && !edit.clean_voice
                && !edit.mono
                && edit.balance == 0
                && if has_mix {
                    edit.in_mix == track.in_mix && edit.volume_percent == track.volume_percent
                } else {
                    edit.volume_percent == 100
                }
        })
}

/// The channels of the new clip: the ones not muted, with the volume and in-mix they were mixed
/// at. Without a mix the volume is already in the track, so it is written as 100.
pub fn edited_tracks(request: &EditRequest, tracks: &[ClipTrack], has_mix: bool) -> Vec<ClipTrack> {
    request
        .tracks
        .iter()
        .zip(tracks)
        .filter(|(edit, _)| !edit.muted)
        .map(|(edit, track)| ClipTrack {
            name: track.name.clone(),
            in_mix: edit.in_mix,
            volume_percent: if has_mix { edit.volume_percent } else { 100 },
        })
        .collect()
}

/// Markers of the new clip. `kept` are the parts really copied, in order, and play one after
/// another; a marker in a removed stretch is dropped.
pub fn move_markers(markers: &[Duration], kept: &[KeepRange]) -> Vec<Duration> {
    let mut starts = Vec::with_capacity(kept.len());
    let mut offset = 0.0;
    for part in kept {
        starts.push(offset);
        offset += part.end - part.start;
    }
    markers
        .iter()
        .filter_map(|marker| {
            let at = marker.as_secs_f64();
            let n = kept
                .iter()
                .position(|part| at >= part.start - EPS && at < part.end - EPS)?;
            Duration::try_from_secs_f64((starts[n] + at - kept[n].start).max(0.0)).ok()
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn range(start: f64, end: f64) -> KeepRange {
        KeepRange { start, end }
    }

    fn edit() -> TrackEdit {
        TrackEdit {
            volume_percent: 100,
            in_mix: true,
            muted: false,
            clean_voice: false,
            mono: false,
            balance: 0,
        }
    }

    fn request(keep: Vec<KeepRange>) -> EditRequest {
        EditRequest {
            keep,
            tracks: vec![edit(); 2],
            output: EditOutput::Copy,
        }
    }

    #[test]
    fn a_preview_needs_its_size_above_the_reserve_and_stays_under_four_gigabytes() {
        let two_hours = 7_200.0 * 192_000.0;
        let (free, reserve) = (two_hours as u64 + 1_000_044, 1_000_000);
        assert!(check_preview(7_200.0, Some(free), reserve).is_ok());
        assert!(check_preview(7_200.0, Some(free), reserve + 1_000_000).is_err());
        assert!(check_preview(7_200.0, None, reserve).is_ok(), "not known");
        assert!(check_preview(22_000.0, None, 0).is_ok());
        assert!(check_preview(22_400.0, None, 0).is_err(), "over 4 GB");
    }

    #[test]
    fn a_request_must_be_sorted_inside_the_clip_and_long_enough() {
        let ok = |keep| request(keep).validate(10.0, 2);
        assert!(ok(vec![range(0.0, 10.0)]).is_ok());
        assert!(ok(vec![range(1.0, 2.0), range(2.0, 3.0)]).is_ok());
        assert!(ok(vec![]).is_err());
        assert!(ok(vec![range(2.0, 3.0), range(1.0, 1.5)]).is_err(), "order");
        assert!(
            ok(vec![range(1.0, 3.0), range(2.5, 4.0)]).is_err(),
            "overlap"
        );
        assert!(ok(vec![range(1.0, 1.05)]).is_err(), "too short");
        assert!(ok(vec![range(-1.0, 2.0)]).is_err());
        assert!(ok(vec![range(9.0, 11.0)]).is_err(), "past the end");
        assert!(ok(vec![range(f64::NAN, 2.0)]).is_err());
        assert!(
            request(vec![range(0.0, 1.0)]).validate(10.0, 3).is_err(),
            "tracks"
        );
        let mut loud = request(vec![range(0.0, 1.0)]);
        loud.tracks[0].volume_percent = 201;
        assert!(loud.validate(10.0, 2).is_err());
    }

    #[test]
    fn parts_start_at_their_keyframe_and_parts_that_meet_are_joined() {
        let keyframes = [0.0, 2.0, 4.0, 6.0];
        let aligned = |keep: &[KeepRange]| align_to_keyframes(keep, &keyframes);
        assert_eq!(aligned(&[range(2.5, 3.0)]), [range(2.0, 3.0)]);
        // The second part starts back at 4.0, which is where the first ends.
        assert_eq!(
            aligned(&[range(1.0, 4.0), range(4.5, 5.0)]),
            [range(0.0, 5.0)]
        );
        // Keyframe 2.0 is before the first part's end, so nothing plays twice.
        assert_eq!(
            aligned(&[range(0.5, 2.5), range(3.0, 3.5)]),
            [range(0.0, 3.5)]
        );
        assert_eq!(
            aligned(&[range(0.5, 1.0), range(5.0, 7.0)]),
            [range(0.0, 1.0), range(4.0, 7.0)]
        );
        assert_eq!(
            align_to_keyframes(&[range(1.0, 2.0)], &[]),
            [range(1.0, 2.0)]
        );
        // A start a hair before a keyframe counts as on it, like the page.
        assert_eq!(aligned(&[range(1.9999995, 3.0)]), [range(2.0, 3.0)]);
    }

    fn named(names: &[&str]) -> Vec<ClipTrack> {
        names
            .iter()
            .map(|name| ClipTrack {
                name: (*name).into(),
                in_mix: false,
                volume_percent: 150,
            })
            .collect()
    }

    #[test]
    fn a_mix_is_the_track_nobody_named() {
        let (mix, tracks) = track_layout(3, &named(&["Game", "Mic"]));
        assert!(mix);
        assert_eq!(tracks, named(&["Game", "Mic"]));
        let (mix, tracks) = track_layout(2, &named(&["Game", "Mic"]));
        assert!(!mix, "two names, two tracks");
        assert_eq!(tracks.len(), 2);
        let (mix, tracks) = track_layout(1, &named(&["Game"]));
        assert!(!mix);
        assert_eq!(tracks.len(), 1);
        // No info: two or more tracks start with the mix.
        let (mix, tracks) = track_layout(3, &[]);
        assert!(mix);
        assert_eq!(
            tracks.iter().map(|t| t.name.as_str()).collect::<Vec<_>>(),
            ["Track 1", "Track 2"]
        );
        assert!(!track_layout(1, &[]).0);
        assert_eq!(track_layout(1, &[]).1.len(), 1);
        assert_eq!(track_layout(0, &[]), (false, vec![]));
    }

    #[test]
    fn muted_channels_leave_the_info_and_unchanged_sound_is_recognised() {
        let old = named(&["Game", "Music", "Mic"]);
        let mut asked = EditRequest {
            keep: vec![range(0.0, 1.0)],
            tracks: old
                .iter()
                .map(|t| TrackEdit {
                    volume_percent: t.volume_percent,
                    in_mix: t.in_mix,
                    muted: false,
                    clean_voice: false,
                    mono: false,
                    balance: 0,
                })
                .collect(),
            output: EditOutput::Copy,
        };
        assert!(keeps_sound(&asked, &old, true));
        asked.tracks[1].muted = true;
        asked.tracks[2].volume_percent = 80;
        asked.tracks[2].in_mix = true;
        assert!(!keeps_sound(&asked, &old, true));
        let new = edited_tracks(&asked, &old, true);
        assert_eq!(
            new.iter().map(|t| t.name.as_str()).collect::<Vec<_>>(),
            ["Game", "Mic"]
        );
        assert_eq!((new[1].volume_percent, new[1].in_mix), (80, true));
        asked.tracks[2].muted = false;
        asked.tracks[2].volume_percent = 150;
        asked.tracks[2].in_mix = false;
        asked.tracks[1].muted = false;
        asked.tracks[0].clean_voice = true;
        assert!(!keeps_sound(&asked, &old, true));
    }

    #[test]
    fn without_a_mix_the_volume_is_in_the_track_and_written_as_100() {
        let old = named(&["Game"]);
        let mut asked = EditRequest {
            keep: vec![range(0.0, 1.0)],
            tracks: vec![TrackEdit {
                volume_percent: 100,
                in_mix: false,
                muted: false,
                clean_voice: false,
                mono: false,
                balance: 0,
            }],
            output: EditOutput::Copy,
        };
        // in_mix means nothing; the stored 150 is not a change to the track.
        assert!(keeps_sound(&asked, &old, false));
        asked.tracks[0].volume_percent = 150;
        assert!(!keeps_sound(&asked, &old, false));
        assert_eq!(edited_tracks(&asked, &old, false)[0].volume_percent, 100);
        assert_eq!(edited_tracks(&asked, &old, true)[0].volume_percent, 150);
        asked.tracks[0].volume_percent = 100;
        asked.tracks[0].mono = true;
        assert!(!keeps_sound(&asked, &old, false), "mono changes the sound");
        asked.tracks[0].mono = false;
        asked.tracks[0].balance = -20;
        assert!(
            !keeps_sound(&asked, &old, false),
            "balance changes the sound"
        );
    }

    #[test]
    fn edit_data_without_mono_or_balance_is_stereo_and_centred() {
        let old: TrackEdit = serde_json::from_str(
            r#"{"volume_percent":100,"in_mix":true,"muted":false,"clean_voice":false}"#,
        )
        .unwrap();
        assert_eq!((old.mono, old.balance), (false, 0));
        assert_eq!(old.side_gains(), [1.0, 1.0]);
        let gains = |balance| TrackEdit { balance, ..old }.side_gains();
        assert_eq!(gains(100), [0.0, 1.0]);
        assert_eq!(gains(-50), [1.0, 0.5]);
        let mut request = EditRequest {
            keep: vec![range(0.0, 1.0)],
            tracks: vec![TrackEdit {
                balance: 101,
                ..old
            }],
            output: EditOutput::Copy,
        };
        assert!(request.validate(1.0, 1).is_err());
        request.tracks[0].balance = -100;
        assert!(request.validate(1.0, 1).is_ok());
    }

    #[test]
    fn markers_follow_the_parts_they_were_in() {
        let at = |s: f64| Duration::from_secs_f64(s);
        let kept = [range(2.0, 4.0), range(10.0, 12.0)];
        let moved = move_markers(&[at(1.0), at(3.0), at(5.0), at(11.5), at(12.0)], &kept);
        assert_eq!(moved, [at(1.0), at(3.5)]);
    }

    #[test]
    fn edit_choices_start_as_a_copy_and_take_only_what_studio_offers() {
        let old: EditChoices = serde_json::from_str("{}").unwrap();
        assert_eq!(old, EditChoices::default());
        assert_eq!(
            old,
            EditChoices {
                share: false,
                max_megabytes: Some(20),
                height: 1080
            }
        );
        let no_limit: EditChoices =
            serde_json::from_str(r#"{"share":true,"max_megabytes":null,"height":720}"#).unwrap();
        assert_eq!(no_limit.max_megabytes, None);
        assert!(no_limit.validate().is_ok());
        for bad in [
            EditChoices {
                height: 1440,
                ..old
            },
            EditChoices {
                max_megabytes: Some(0),
                ..old
            },
            EditChoices {
                max_megabytes: Some(100_001),
                ..old
            },
        ] {
            assert!(bad.validate().is_err(), "{bad:?}");
        }
    }
}
