//! Puts each audio route's PCM on one common 1024-sample grid and mixes the routes. No I/O: the
//! caller supplies the packets and the time.

use crate::AudioRoute;
use std::collections::VecDeque;
use std::time::Duration;

pub const SAMPLE_RATE: u32 = 48_000;
/// Samples per frame, which is also the size of one AAC packet.
pub const FRAME_SAMPLES: usize = 1024;
/// Stereo, so each frame holds twice this many `i16` values.
const FRAME_VALUES: usize = FRAME_SAMPLES * 2;
/// A route that has delivered nothing for this long is silent, not late. A loopback device that
/// plays nothing delivers no packets at all.
const LATE_LIMIT: Duration = Duration::from_millis(100);
/// Timestamps wander by a fraction of a buffer. A packet within this many samples (10 ms) of where
/// the last one ended is treated as its continuation, so jitter makes no clicks; anything further
/// is a real gap or overlap.
const JITTER: u64 = 480;
/// Device and system clocks differ by parts per million. Once the smoothed difference passes this
/// many samples, one sample per packet is repeated or dropped, which nobody hears; waiting for
/// [`JITTER`] would cut or pad 10 ms every few minutes.
const DRIFT: f64 = 24.0;
/// Packets stamped further ahead than this are ignored, so a bad timestamp cannot grow memory.
const MAX_AHEAD: u64 = SAMPLE_RATE as u64 * 10;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Track {
    Mix,
    Route(AudioRoute),
}

/// One 1024-sample stereo frame of a track. `index` counts frames from time zero on the replay
/// clock, so frame `n` starts at `n * 1024` samples.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct AudioFrame {
    pub track: Track,
    pub index: u64,
    /// False for a frame that is entirely gap-filling silence.
    pub live: bool,
    pub pcm: Vec<i16>,
}

struct Lane {
    route: AudioRoute,
    /// Samples not yet emitted, interleaved, starting at grid position `base`.
    pending: Vec<i16>,
    /// Whether each pending frame holds any real sample.
    live: VecDeque<bool>,
    base: u64,
    /// Where the last real sample ended.
    end: Option<u64>,
    /// How far packets start after the previous one ended, smoothed, in samples.
    drift: f64,
    /// Emitted frames the mix has not used yet.
    unmixed: VecDeque<Vec<i16>>,
}

pub struct Assembler {
    lanes: Vec<Lane>,
    mix: bool,
    mixed: u64,
}

fn samples_at(time: Duration) -> u64 {
    (time.as_nanos() * u128::from(SAMPLE_RATE) + 500_000_000) as u64 / 1_000_000_000
}

impl Assembler {
    /// One lane per route, in the order given. With two or more routes the mix is produced too.
    pub fn new(routes: &[AudioRoute]) -> Self {
        Self {
            lanes: routes
                .iter()
                .map(|&route| Lane {
                    route,
                    pending: Vec::new(),
                    live: VecDeque::new(),
                    base: 0,
                    end: None,
                    drift: 0.0,
                    unmixed: VecDeque::new(),
                })
                .collect(),
            mix: routes.len() > 1,
            mixed: 0,
        }
    }

    /// Adds interleaved stereo samples that began at `start` on the replay clock. A route that is
    /// not in the assembler is ignored.
    pub fn push(&mut self, route: AudioRoute, start: Duration, pcm: &[i16]) {
        let Some(lane) = self.lanes.iter_mut().find(|lane| lane.route == route) else {
            return;
        };
        let mut pcm = &pcm[..pcm.len() / 2 * 2];
        let mut at = samples_at(start);
        let mut longer = Vec::new();
        if let Some(end) = lane.end {
            if at.abs_diff(end) <= JITTER {
                lane.drift += (at as f64 - end as f64 - lane.drift) / 64.0;
                at = end;
                if lane.drift > DRIFT && pcm.len() >= 2 {
                    longer.extend_from_slice(pcm);
                    longer.extend_from_slice(&pcm[pcm.len() - 2..]);
                    pcm = &longer;
                    lane.drift -= 1.0;
                } else if lane.drift < -DRIFT && pcm.len() > 2 {
                    pcm = &pcm[..pcm.len() - 2];
                    lane.drift += 1.0;
                }
            } else if at < end {
                // A real overlap: the earlier sound stays.
                let skip = ((end - at) as usize * 2).min(pcm.len());
                pcm = &pcm[skip..];
                at = end;
                lane.drift = 0.0;
            } else {
                lane.drift = 0.0;
            }
        }
        // Whatever was already emitted cannot change.
        if at < lane.base {
            let skip = ((lane.base - at) as usize * 2).min(pcm.len());
            pcm = &pcm[skip..];
            at = lane.base;
        }
        if pcm.is_empty() || at - lane.base > MAX_AHEAD {
            return;
        }
        let from = (at - lane.base) as usize * 2;
        let to = from + pcm.len();
        if lane.pending.len() < to {
            lane.pending.resize(to, 0);
        }
        lane.pending[from..to].copy_from_slice(pcm);
        let (first, last) = (from / FRAME_VALUES, (to - 1) / FRAME_VALUES);
        if lane.live.len() <= last {
            lane.live.resize(last + 1, false);
        }
        lane.live.range_mut(first..=last).for_each(|f| *f = true);
        lane.end = Some(at + (pcm.len() / 2) as u64);
    }

    /// Every frame that is complete as of `now` on the replay clock. A route's frames are complete
    /// up to its last sample, or up to the lateness limit before `now` if that is later: silence
    /// fills what never arrived.
    pub fn advance(&mut self, now: Duration) -> Vec<AudioFrame> {
        let horizon = samples_at(now.saturating_sub(LATE_LIMIT));
        let mut frames = Vec::new();
        for lane in &mut self.lanes {
            let limit = lane.end.unwrap_or(0).max(horizon);
            while lane.base + FRAME_SAMPLES as u64 <= limit {
                lane.pending.resize(lane.pending.len().max(FRAME_VALUES), 0);
                let pcm: Vec<i16> = lane.pending.drain(..FRAME_VALUES).collect();
                let live = lane.live.pop_front().unwrap_or(false);
                let index = lane.base / FRAME_SAMPLES as u64;
                lane.base += FRAME_SAMPLES as u64;
                if self.mix {
                    lane.unmixed.push_back(pcm.clone());
                }
                frames.push(AudioFrame {
                    track: Track::Route(lane.route),
                    index,
                    live,
                    pcm,
                });
            }
        }
        while self.mix && self.lanes.iter().all(|lane| !lane.unmixed.is_empty()) {
            let mut sum = vec![0i32; FRAME_VALUES];
            for lane in &mut self.lanes {
                let frame = lane.unmixed.pop_front().unwrap_or_default();
                sum.iter_mut()
                    .zip(frame)
                    .for_each(|(total, sample)| *total += i32::from(sample));
            }
            frames.push(AudioFrame {
                track: Track::Mix,
                index: self.mixed,
                live: true,
                pcm: sum
                    .into_iter()
                    .map(|v| v.clamp(i16::MIN.into(), i16::MAX.into()) as i16)
                    .collect(),
            });
            self.mixed += 1;
        }
        frames
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const MIC: AudioRoute = AudioRoute::Microphone;
    const SYS: AudioRoute = AudioRoute::System;

    fn ms(value: u64) -> Duration {
        Duration::from_millis(value)
    }

    /// A packet of `count` stereo samples whose value is the running sample number.
    fn ramp(first: u64, count: u64) -> Vec<i16> {
        (first..first + count)
            .flat_map(|n| [(n % 30_000) as i16 + 1; 2])
            .collect()
    }

    fn of(frames: &[AudioFrame], track: Track) -> Vec<i16> {
        frames
            .iter()
            .filter(|f| f.track == track)
            .flat_map(|f| f.pcm.iter().copied())
            .collect()
    }

    #[test]
    fn jittery_timestamps_stay_contiguous() {
        let mut assembler = Assembler::new(&[MIC]);
        let mut frames = Vec::new();
        for k in 0..200u64 {
            // Stamps wander by up to 3 ms either way (30% of a 10 ms buffer).
            let wander = [0i64, 3_000, -3_000, 1_500][k as usize % 4];
            let start = Duration::from_micros((k as i64 * 10_000 + wander) as u64);
            assembler.push(MIC, start, &ramp(k * 480, 480));
            frames.extend(assembler.advance(start + ms(30)));
        }
        let pcm = of(&frames, Track::Route(MIC));
        // Every sample is the one the device produced, in order, with nothing inserted.
        assert_eq!(pcm, ramp(0, (pcm.len() / 2) as u64));
        assert!(pcm.len() / 2 >= 90_000);
    }

    #[test]
    fn a_real_gap_becomes_silence_and_an_overlap_is_trimmed() {
        let mut assembler = Assembler::new(&[MIC]);
        assembler.push(MIC, ms(0), &ramp(0, 4_800));
        // 50 ms of nothing, then sound again.
        assembler.push(MIC, ms(150), &ramp(7_200, 4_800));
        // The device repeats 20 ms (960 samples): they are already there.
        assembler.push(MIC, ms(230), &ramp(11_040, 4_800));
        let pcm = of(&assembler.advance(ms(1_000)), Track::Route(MIC));
        assert!(pcm[..9_600].iter().eq(ramp(0, 4_800).iter()));
        assert!(pcm[9_600..14_400].iter().all(|&s| s == 0));
        assert_eq!(&pcm[14_400..14_404], &ramp(7_200, 2)[..]);
        // 7_200 + 4_800 = 12_000 ends at 240 ms, so the repeat starting at 230 ms is trimmed.
        assert_eq!(&pcm[24_000..24_004], &ramp(12_000, 2)[..]);
    }

    #[test]
    fn a_silent_device_is_filled_once_the_lateness_limit_passes() {
        let mut assembler = Assembler::new(&[SYS]);
        assert!(
            assembler.advance(ms(120)).is_empty(),
            "20 ms is not a frame yet"
        );
        let frames = assembler.advance(ms(1_100));
        // One second of grid is complete: 46 frames of 21.3 ms.
        assert_eq!(frames.len(), 46);
        assert!(
            frames
                .iter()
                .all(|f| !f.live && f.pcm.iter().all(|&s| s == 0))
        );
        assert!(frames.iter().enumerate().all(|(i, f)| f.index == i as u64));
    }

    #[test]
    fn a_packet_that_is_a_little_late_is_still_used() {
        let mut assembler = Assembler::new(&[MIC]);
        assert!(assembler.advance(ms(90)).is_empty());
        assembler.push(MIC, ms(0), &ramp(0, 4_800));
        let frames = assembler.advance(ms(150));
        assert!(frames.iter().all(|f| f.live));
        assert_eq!(of(&frames, Track::Route(MIC))[..4], ramp(0, 2)[..]);
    }

    #[test]
    fn the_mix_adds_routes_clamps_and_waits_for_every_route() {
        let mut assembler = Assembler::new(&[SYS, MIC]);
        let loud = vec![i16::MAX; 4_800 * 2];
        assembler.push(SYS, ms(0), &loud);
        assembler.push(MIC, ms(0), &ramp(0, 4_800));
        let frames = assembler.advance(ms(1_000));
        let mix = of(&frames, Track::Mix);
        let mic = of(&frames, Track::Route(MIC));
        assert_eq!(mix.len(), mic.len());
        assert_eq!(mix[0], i16::MAX, "clamped, not wrapped");
        // After the sound ends, the quiet route is silent and the mix is silent too.
        assert_eq!(*mix.last().unwrap(), 0);
        // Only one lane has data for a while: the mix does not run ahead of the other.
        let mut lagging = Assembler::new(&[SYS, MIC]);
        lagging.push(SYS, ms(0), &loud);
        lagging.push(MIC, ms(0), &ramp(0, 480));
        let frames = lagging.advance(ms(50));
        assert!(of(&frames, Track::Mix).is_empty());
    }

    #[test]
    fn a_single_route_has_no_mix() {
        let mut assembler = Assembler::new(&[MIC]);
        assert!(
            assembler
                .advance(ms(2_000))
                .iter()
                .all(|f| f.track == Track::Route(MIC))
        );
    }

    #[test]
    fn device_clock_drift_stays_bounded_over_a_long_run() {
        // The device's clock runs 0.1% slow against the replay clock: it says 10 ms passed after
        // 10.01 ms really did. Five minutes of that is 300 ms, and must not pile up.
        let mut assembler = Assembler::new(&[MIC]);
        let mut grid = 0u64;
        for k in 0..30_000u64 {
            let real = Duration::from_micros(k * 10_010);
            assembler.push(MIC, real, &vec![5; 480 * 2]);
            let frames = assembler.advance(real + ms(30));
            assert!(
                frames.iter().all(|frame| !frame.pcm.contains(&0)),
                "the correction must not be a burst of silence"
            );
            grid += frames.len() as u64;
        }
        let elapsed = 30_000 * 10_010 * 48 / 1_000; // samples of real time
        let emitted = grid * FRAME_SAMPLES as u64;
        assert!(
            emitted.abs_diff(elapsed) < 2_400,
            "off by {} samples",
            emitted.abs_diff(elapsed)
        );
    }
}
