//! Puts each channel's PCM on one common 1024-sample grid and mixes the channels. No I/O: the
//! caller supplies the packets and the time.

use crate::ChannelId;
use std::collections::VecDeque;
use std::time::Duration;

pub const SAMPLE_RATE: u32 = 48_000;
/// Samples per frame, which is also the size of one AAC packet.
pub const FRAME_SAMPLES: usize = 1024;
/// Stereo, so each frame holds twice this many `i16` values.
const FRAME_VALUES: usize = FRAME_SAMPLES * 2;
/// A channel that has delivered nothing for this long is silent, not late. A loopback device that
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
/// The most one `advance` completes for a channel, so a jump of hours cannot fill the memory. What
/// is left comes out of the next calls.
const MAX_STEP: u64 = SAMPLE_RATE as u64 * 2;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Track {
    Mix,
    Channel(ChannelId),
}

/// One 1024-sample stereo frame of a track. `index` counts frames from time zero on the replay
/// clock, so frame `n` starts at `n * 1024` samples.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct AudioFrame {
    pub track: Track,
    pub index: u64,
    /// Whether the channel was being recorded when the frame was made. A recorded channel that
    /// plays nothing is silent but still has its track.
    pub live: bool,
    pub pcm: Vec<i16>,
}

/// What can change about a channel while it records.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct ChannelMix {
    /// Being recorded.
    pub on: bool,
    pub in_mix: bool,
    pub volume_percent: u16,
    pub delay_ms: i16,
}

impl Default for ChannelMix {
    fn default() -> Self {
        Self {
            on: true,
            in_mix: true,
            volume_percent: 100,
            delay_ms: 0,
        }
    }
}

impl ChannelMix {
    fn target_gain(&self) -> f32 {
        if self.in_mix {
            f32::from(self.volume_percent) / 100.0
        } else {
            0.0
        }
    }
}

struct Lane {
    settings: ChannelMix,
    /// The gain the last mixed frame ended on, so a change ramps over the next frame.
    gain: f32,
    /// Samples not yet emitted, interleaved, starting at grid position `base`.
    pending: Vec<i16>,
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
    // Divided before it is cut to 64 bits, which the product passes after four days.
    ((time.as_nanos() * u128::from(SAMPLE_RATE) + 500_000_000) / 1_000_000_000) as u64
}

/// How long `samples` last, right however many there are.
pub fn time_of(samples: u64) -> Duration {
    let nanos = u128::from(samples) * 1_000_000_000 / u128::from(SAMPLE_RATE);
    Duration::from_nanos(nanos as u64)
}

impl Assembler {
    /// One lane per channel, in the order given; a channel's id is its position. With two or
    /// more channels the mix is produced too.
    pub fn new(channels: &[ChannelMix]) -> Self {
        Self {
            lanes: channels
                .iter()
                .map(|&settings| Lane {
                    settings,
                    gain: settings.target_gain(),
                    pending: Vec::new(),
                    base: 0,
                    end: None,
                    drift: 0.0,
                    unmixed: VecDeque::new(),
                })
                .collect(),
            mix: channels.len() > 1,
            mixed: 0,
        }
    }

    /// Applies new settings to the channels, which must be the same ones. A channel that stops
    /// being recorded loses the sound it had not yet emitted, so it falls silent at once.
    pub fn set_channels(&mut self, channels: &[ChannelMix]) {
        for (lane, &settings) in self.lanes.iter_mut().zip(channels) {
            if lane.settings.on && !settings.on {
                lane.pending.fill(0);
            }
            lane.settings = settings;
        }
    }

    /// Adds interleaved stereo samples that began at `start` on the replay clock. A channel that
    /// is not in the assembler is ignored.
    pub fn push(&mut self, channel: ChannelId, start: Duration, pcm: &[i16]) {
        let Some(lane) = self.lanes.get_mut(usize::from(channel.0)) else {
            return;
        };
        let mut pcm = &pcm[..pcm.len() / 2 * 2];
        let delay = samples_at(Duration::from_millis(
            lane.settings.delay_ms.unsigned_abs().into(),
        ));
        let mut at = samples_at(start);
        at = if lane.settings.delay_ms < 0 {
            at.saturating_sub(delay)
        } else {
            at + delay
        };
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
        lane.end = Some(at + (pcm.len() / 2) as u64);
    }

    /// Every frame that is complete as of `now` on the replay clock. A channel's frames are
    /// complete up to its last sample, or up to the lateness limit before `now` if that is later:
    /// silence fills what never arrived. A channel that is made earlier waits that long more. One
    /// call completes at most [`MAX_STEP`].
    pub fn advance(&mut self, now: Duration) -> Vec<AudioFrame> {
        let mut frames = Vec::new();
        for (index, lane) in self.lanes.iter_mut().enumerate() {
            let early = Duration::from_millis(lane.settings.delay_ms.min(0).unsigned_abs().into());
            let horizon = samples_at(now.saturating_sub(LATE_LIMIT + early));
            let limit = lane.end.unwrap_or(0).max(horizon).min(lane.base + MAX_STEP);
            while lane.base + FRAME_SAMPLES as u64 <= limit {
                lane.pending.resize(lane.pending.len().max(FRAME_VALUES), 0);
                let pcm: Vec<i16> = lane.pending.drain(..FRAME_VALUES).collect();
                let n = lane.base / FRAME_SAMPLES as u64;
                lane.base += FRAME_SAMPLES as u64;
                if self.mix {
                    lane.unmixed.push_back(pcm.clone());
                }
                frames.push(AudioFrame {
                    track: Track::Channel(ChannelId(index as u8)),
                    index: n,
                    live: lane.settings.on,
                    pcm,
                });
            }
        }
        while self.mix && self.lanes.iter().all(|lane| !lane.unmixed.is_empty()) {
            let mut sum = vec![0i32; FRAME_VALUES];
            for lane in &mut self.lanes {
                let frame = lane.unmixed.pop_front().unwrap_or_default();
                let (from, to) = (lane.gain, lane.settings.target_gain());
                lane.gain = to;
                if from == 1.0 && to == 1.0 {
                    sum.iter_mut()
                        .zip(frame)
                        .for_each(|(total, sample)| *total += i32::from(sample));
                } else if from != 0.0 || to != 0.0 {
                    // Over one frame, so a change makes no click. Both sides share the gain.
                    let step = (to - from) / FRAME_SAMPLES as f32;
                    for (n, pair) in frame.chunks_exact(2).enumerate() {
                        let gain = from + step * (n + 1) as f32;
                        for (total, &sample) in sum[n * 2..n * 2 + 2].iter_mut().zip(pair) {
                            *total += (f32::from(sample) * gain).round() as i32;
                        }
                    }
                }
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

    const SYS: ChannelId = ChannelId(0);
    const ONE: ChannelId = ChannelId(0);
    const MIC: ChannelId = ChannelId(1);

    /// `count` channels with the default settings.
    fn lanes(count: usize) -> Vec<ChannelMix> {
        vec![ChannelMix::default(); count]
    }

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
        let mut assembler = Assembler::new(&lanes(1));
        let mut frames = Vec::new();
        for k in 0..200u64 {
            // Stamps wander by up to 3 ms either way (30% of a 10 ms buffer).
            let wander = [0i64, 3_000, -3_000, 1_500][k as usize % 4];
            let start = Duration::from_micros((k as i64 * 10_000 + wander) as u64);
            assembler.push(ONE, start, &ramp(k * 480, 480));
            frames.extend(assembler.advance(start + ms(30)));
        }
        let pcm = of(&frames, Track::Channel(ONE));
        // Every sample is the one the device produced, in order, with nothing inserted.
        assert_eq!(pcm, ramp(0, (pcm.len() / 2) as u64));
        assert!(pcm.len() / 2 >= 90_000);
    }

    #[test]
    fn a_real_gap_becomes_silence_and_an_overlap_is_trimmed() {
        let mut assembler = Assembler::new(&lanes(1));
        assembler.push(ONE, ms(0), &ramp(0, 4_800));
        // 50 ms of nothing, then sound again.
        assembler.push(ONE, ms(150), &ramp(7_200, 4_800));
        // The device repeats 20 ms (960 samples): they are already there.
        assembler.push(ONE, ms(230), &ramp(11_040, 4_800));
        let pcm = of(&assembler.advance(ms(1_000)), Track::Channel(ONE));
        assert!(pcm[..9_600].iter().eq(ramp(0, 4_800).iter()));
        assert!(pcm[9_600..14_400].iter().all(|&s| s == 0));
        assert_eq!(&pcm[14_400..14_404], &ramp(7_200, 2)[..]);
        // 7_200 + 4_800 = 12_000 ends at 240 ms, so the repeat starting at 230 ms is trimmed.
        assert_eq!(&pcm[24_000..24_004], &ramp(12_000, 2)[..]);
    }

    #[test]
    fn a_silent_device_is_filled_once_the_lateness_limit_passes() {
        let mut assembler = Assembler::new(&lanes(1));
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
                .all(|f| f.live && f.pcm.iter().all(|&s| s == 0))
        );
        assert!(frames.iter().enumerate().all(|(i, f)| f.index == i as u64));
    }

    #[test]
    fn a_packet_that_is_a_little_late_is_still_used() {
        let mut assembler = Assembler::new(&lanes(1));
        assert!(assembler.advance(ms(90)).is_empty());
        assembler.push(ONE, ms(0), &ramp(0, 4_800));
        let frames = assembler.advance(ms(150));
        assert!(frames.iter().all(|f| f.live));
        assert_eq!(of(&frames, Track::Channel(ONE))[..4], ramp(0, 2)[..]);
    }

    #[test]
    fn the_mix_adds_routes_clamps_and_waits_for_every_route() {
        let mut assembler = Assembler::new(&lanes(2));
        let loud = vec![i16::MAX; 4_800 * 2];
        assembler.push(SYS, ms(0), &loud);
        assembler.push(MIC, ms(0), &ramp(0, 4_800));
        let frames = assembler.advance(ms(1_000));
        let mix = of(&frames, Track::Mix);
        let mic = of(&frames, Track::Channel(MIC));
        assert_eq!(mix.len(), mic.len());
        assert_eq!(mix[0], i16::MAX, "clamped, not wrapped");
        // After the sound ends, the quiet route is silent and the mix is silent too.
        assert_eq!(*mix.last().unwrap(), 0);
        // Only one lane has data for a while: the mix does not run ahead of the other.
        let mut lagging = Assembler::new(&lanes(2));
        lagging.push(SYS, ms(0), &loud);
        lagging.push(MIC, ms(0), &ramp(0, 480));
        let frames = lagging.advance(ms(50));
        assert!(of(&frames, Track::Mix).is_empty());
    }

    #[test]
    fn a_single_route_has_no_mix() {
        let mut assembler = Assembler::new(&lanes(1));
        assert!(
            assembler
                .advance(ms(2_000))
                .iter()
                .all(|f| f.track == Track::Channel(ONE))
        );
    }

    #[test]
    fn device_clock_drift_stays_bounded_over_a_long_run() {
        // The device's clock runs 0.1% slow against the replay clock: it says 10 ms passed after
        // 10.01 ms really did. Five minutes of that is 300 ms, and must not pile up.
        let mut assembler = Assembler::new(&lanes(1));
        let mut grid = 0u64;
        for k in 0..30_000u64 {
            let real = Duration::from_micros(k * 10_010);
            assembler.push(ONE, real, &vec![5; 480 * 2]);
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

    fn ramp_of(frames: &[AudioFrame], track: Track) -> Vec<i16> {
        of(frames, track)
    }

    fn tone(amplitude: i16, samples: usize) -> Vec<i16> {
        vec![amplitude; samples * 2]
    }

    #[test]
    fn volume_and_in_mix_change_only_the_mix() {
        let mut settings = lanes(3);
        settings[0].volume_percent = 50;
        settings[1].in_mix = false;
        settings[2].volume_percent = 200;
        let mut assembler = Assembler::new(&settings);
        for id in 0..3 {
            assembler.push(ChannelId(id), ms(0), &tone(1_000, 4_800));
        }
        let frames = assembler.advance(ms(1_000));
        let mix = of(&frames, Track::Mix);
        // 500 + 0 + 2000
        assert_eq!(mix[0], 2_500);
        // Each channel's own track is what was captured.
        for id in 0..3 {
            assert_eq!(of(&frames, Track::Channel(ChannelId(id)))[0], 1_000);
        }
    }

    #[test]
    fn the_mix_saturates_with_gain() {
        let mut settings = lanes(2);
        settings[0].volume_percent = 200;
        let mut assembler = Assembler::new(&settings);
        assembler.push(ChannelId(0), ms(0), &tone(30_000, 4_800));
        assembler.push(ChannelId(1), ms(0), &tone(-30_000, 4_800));
        assembler.push(ChannelId(1), ms(100), &tone(-30_000, 4_800));
        let mix = of(&assembler.advance(ms(1_000)), Track::Mix);
        assert_eq!(mix[0], 30_000);
        let mut loud = Assembler::new(&settings);
        loud.push(ChannelId(0), ms(0), &tone(30_000, 4_800));
        loud.push(ChannelId(1), ms(0), &tone(30_000, 4_800));
        assert_eq!(of(&loud.advance(ms(1_000)), Track::Mix)[0], i16::MAX);
    }

    #[test]
    fn a_gain_change_ramps_over_one_frame_without_a_step() {
        let mut assembler = Assembler::new(&lanes(2));
        let second = Duration::from_nanos(20_480 * 1_000_000_000 / 48_000);
        assembler.push(ChannelId(0), ms(0), &tone(10_000, 20_480));
        assembler.push(ChannelId(1), ms(0), &tone(0, 20_480));
        let first = of(&assembler.advance(ms(60)), Track::Mix);
        assert_eq!(first.len(), 20 * 2_048);
        assert!(first.iter().all(|&s| s == 10_000));
        let mut changed = lanes(2);
        changed[0].in_mix = false;
        assembler.set_channels(&changed);
        assembler.push(ChannelId(0), second, &tone(10_000, 20_480));
        assembler.push(ChannelId(1), second, &tone(0, 20_480));
        let next = of(&assembler.advance(ms(2_000)), Track::Mix);
        let left: Vec<i32> = next.chunks_exact(2).map(|p| i32::from(p[0])).collect();
        let biggest_step = left.windows(2).map(|w| (w[1] - w[0]).abs()).max().unwrap();
        assert!(biggest_step < 20, "step of {biggest_step}");
        assert!(left[0] > 9_900, "starts where it was");
        assert_eq!(left[1_023], 0, "reaches the new gain after one frame");
        assert!(left[1_024..].iter().all(|&s| s == 0));
    }

    #[test]
    fn a_channel_with_a_delay_is_later_and_one_with_a_negative_delay_is_earlier() {
        let mut settings = lanes(3);
        settings[1].delay_ms = 100;
        settings[2].delay_ms = -100;
        let mut assembler = Assembler::new(&settings);
        for id in 0..3 {
            // A click 100 ms into a packet that starts at 500 ms.
            let mut pcm = tone(0, 9_600);
            pcm[9_600] = 9_000;
            pcm[9_601] = 9_000;
            assembler.push(ChannelId(id), ms(500), &pcm);
        }
        let frames = assembler.advance(ms(2_000));
        let at = |id: u8| {
            of(&frames, Track::Channel(ChannelId(id)))
                .chunks_exact(2)
                .position(|p| p[0] == 9_000)
                .unwrap()
        };
        assert_eq!(at(0), 28_800);
        assert_eq!(at(1), 28_800 + 4_800);
        assert_eq!(at(2), 28_800 - 4_800);
    }

    #[test]
    fn a_channel_that_stops_recording_loses_what_was_not_yet_emitted() {
        let mut assembler = Assembler::new(&lanes(1));
        assembler.push(ONE, ms(0), &tone(5_000, 2_000));
        let mut off = lanes(1);
        off[0].on = false;
        assembler.set_channels(&off);
        let frames = assembler.advance(ms(1_000));
        assert!(frames.iter().all(|f| !f.live));
        assert!(
            ramp_of(&frames, Track::Channel(ONE))
                .iter()
                .all(|&s| s == 0)
        );
    }

    #[test]
    fn a_jump_of_hours_comes_out_in_small_steps() {
        let mut assembler = Assembler::new(&lanes(8));
        let day = Duration::from_secs(86_400);
        for step in 1..=3u64 {
            let frames = assembler.advance(day);
            // Eight channels and the mix, two seconds each at most.
            assert!(!frames.is_empty() && frames.len() <= 9 * 94);
            assert!(assembler.lanes.iter().all(|l| l.unmixed.is_empty()));
            assert!(assembler.lanes[0].base <= step * MAX_STEP);
        }
    }

    #[test]
    fn sound_goes_on_after_weeks() {
        let start = Duration::from_secs(30 * 86_400);
        assert_eq!(samples_at(start), 30 * 86_400 * 48_000);
        assert_eq!(time_of(samples_at(start)), start);
        let mut assembler = Assembler::new(&lanes(1));
        // As if it had run all that time.
        assembler.lanes[0].base = samples_at(start);
        assembler.lanes[0].end = Some(samples_at(start));
        assembler.push(ONE, start, &tone(5_000, 4_800));
        let pcm = of(&assembler.advance(start + ms(100)), Track::Channel(ONE));
        assert!(pcm.len() >= 4 * 2_048 && pcm.iter().all(|&s| s == 5_000));
    }

    #[test]
    fn a_recorded_channel_that_plays_nothing_is_still_live() {
        let mut assembler = Assembler::new(&lanes(2));
        let frames = assembler.advance(ms(500));
        assert!(frames.iter().all(|f| f.live));
    }
}
