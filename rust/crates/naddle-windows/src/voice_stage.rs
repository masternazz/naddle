//! Runs the voice chain on the chunks of a microphone channel, in that channel's own thread, and
//! follows the live settings without reopening the device.
//!
//! Noise suppression delays the sound by `delay_samples`. The chunk is stamped that much earlier,
//! so the voice stays in line with the picture. When the delay changes (suppression turned on or
//! off) the seam is kept exact: the new chain's first `delay` samples are silence and are dropped,
//! and the old chain's last `delay` samples are pushed out with silence, so nothing shifts and
//! nothing is heard twice.

use crate::audio::AudioChunk;
use naddle_core::{VoiceChain, VoiceSettings};
use std::sync::mpsc::Sender;
use std::sync::{Arc, Mutex};
use std::time::Duration;

/// The settings a recorder shares with its voice channels' threads.
pub(crate) type LiveVoice = Arc<Mutex<VoiceSettings>>;

fn span(samples: usize) -> Duration {
    Duration::from_nanos(samples as u64 * 1_000_000_000 / u64::from(crate::mp4::SAMPLE_RATE))
}

pub(crate) struct VoiceStage {
    live: LiveVoice,
    applied: VoiceSettings,
    chain: VoiceChain,
    /// Interleaved samples of fill the new chain still has to drop.
    skip: usize,
    /// Where the input heard so far ends.
    input_end: Option<Duration>,
    pcm: Vec<i16>,
}

impl VoiceStage {
    pub fn new(live: LiveVoice) -> Self {
        let applied = *live.lock().unwrap_or_else(|p| p.into_inner());
        Self {
            live,
            chain: VoiceChain::new(&applied),
            applied,
            skip: 0,
            input_end: None,
            pcm: Vec::new(),
        }
    }

    /// Cleans one chunk and passes on what comes out, which is sometimes nothing (the fill after a
    /// change) and sometimes two chunks (the old chain's tail, then this one).
    pub fn push(&mut self, chunk: AudioChunk, send: &mut impl FnMut(AudioChunk)) {
        let wanted = *self.live.lock().unwrap_or_else(|p| p.into_inner());
        if wanted != self.applied {
            self.change(wanted, chunk.channel, send);
        }
        let length = chunk.data.len() / 2;
        let end = chunk.captured_at + span(length / 2);
        self.input_end = Some(end);
        if !VoiceChain::is_active(&self.applied) {
            return send(chunk);
        }
        self.pcm.clear();
        self.pcm.extend(
            chunk
                .data
                .chunks_exact(2)
                .map(|b| i16::from_le_bytes([b[0], b[1]])),
        );
        self.chain.process(&mut self.pcm);
        let dropped = self.skip.min(self.pcm.len());
        self.skip -= dropped;
        if dropped == self.pcm.len() {
            return;
        }
        let delay = self.chain.delay_samples();
        // The first kept sample is `dropped / 2` samples into the chunk's output.
        let captured_at = (chunk.captured_at + span(dropped / 2)).saturating_sub(span(delay));
        send(AudioChunk {
            channel: chunk.channel,
            captured_at,
            data: self.pcm[dropped..]
                .iter()
                .flat_map(|s| s.to_le_bytes())
                .collect(),
        });
    }

    fn change(
        &mut self,
        wanted: VoiceSettings,
        channel: naddle_core::ChannelId,
        send: &mut impl FnMut(AudioChunk),
    ) {
        let delay = self.chain.delay_samples();
        // Pushing silence through the old chain brings out the sound it still holds.
        if let (true, Some(end)) = (delay > 0 && self.skip == 0, self.input_end) {
            let mut tail = vec![0i16; delay * 2];
            self.chain.process(&mut tail);
            send(AudioChunk {
                channel,
                captured_at: end.saturating_sub(span(delay)),
                data: tail.iter().flat_map(|s| s.to_le_bytes()).collect(),
            });
        }
        self.applied = wanted;
        self.chain = VoiceChain::new(&wanted);
        self.skip = self.chain.delay_samples() * 2;
    }
}

/// Where a stream's chunks go: straight to the recorder, or through the voice chain first.
pub(crate) struct Sink {
    out: Sender<AudioChunk>,
    voice: Option<VoiceStage>,
}

impl Sink {
    pub fn new(out: Sender<AudioChunk>, voice: Option<LiveVoice>) -> Self {
        Self {
            out,
            voice: voice.map(VoiceStage::new),
        }
    }

    pub fn send(&mut self, chunk: AudioChunk) {
        match &mut self.voice {
            Some(stage) => {
                let out = &self.out;
                stage.push(chunk, &mut |c| {
                    let _ = out.send(c);
                });
            }
            None => {
                let _ = self.out.send(chunk);
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use naddle_core::ChannelId;

    const RATE: usize = 48_000;

    /// A noisy tone that varies with time, so that a shift of a few samples is detectable.
    fn signal(len: usize) -> Vec<i16> {
        let mut seed = 7u32;
        (0..len)
            .flat_map(|n| {
                seed = seed.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
                let noise = f32::from((seed >> 16) as i16) / 32_768.0 * 3_000.0;
                let tone = (n as f32 * 0.07).sin() * 6_000.0 * ((n / 4_800 % 2) as f32 + 0.3);
                let v = (tone + noise) as i16;
                [v, v]
            })
            .collect()
    }

    fn chunks(pcm: &[i16], frames: usize) -> Vec<AudioChunk> {
        pcm.chunks(frames * 2)
            .enumerate()
            .map(|(i, part)| AudioChunk {
                channel: ChannelId(0),
                captured_at: span(i * frames),
                data: part.iter().flat_map(|s| s.to_le_bytes()).collect(),
            })
            .collect()
    }

    /// Lays the output (left side) on a timeline by timestamp, the way the assembler does,
    /// counting how many chunks claimed each sample.
    fn timeline(out: &[AudioChunk], len: usize) -> (Vec<i16>, Vec<u8>) {
        let (mut pcm, mut claims) = (vec![0i16; len], vec![0u8; len]);
        for chunk in out {
            // Stamps are whole nanoseconds, so round to the nearest sample.
            let start = ((chunk.captured_at.as_nanos() * RATE as u128 + 500_000_000)
                / 1_000_000_000) as usize;
            for (i, b) in chunk.data.chunks_exact(4).enumerate() {
                if let Some(slot) = pcm.get_mut(start + i) {
                    *slot = i16::from_le_bytes([b[0], b[1]]);
                    claims[start + i] += 1;
                }
            }
        }
        (pcm, claims)
    }

    fn run(settings: &[(usize, VoiceSettings)], pcm: &[i16], frames: usize) -> Vec<AudioChunk> {
        let live: LiveVoice = Arc::new(Mutex::new(VoiceSettings::default()));
        let mut stage = VoiceStage::new(live.clone());
        let mut out = Vec::new();
        for (i, chunk) in chunks(pcm, frames).into_iter().enumerate() {
            if let Some((_, s)) = settings.iter().find(|(at, _)| *at == i) {
                *live.lock().unwrap() = *s;
            }
            stage.push(chunk, &mut |c| out.push(c));
        }
        out
    }

    const SUPPRESS: VoiceSettings = VoiceSettings {
        noise_suppression: true,
        gate: false,
        gate_open_db: -45,
        gain_db: 0,
    };

    #[test]
    fn inactive_settings_pass_chunks_through_untouched() {
        let pcm = signal(RATE / 2);
        let out = run(&[], &pcm, 480);
        let sent = chunks(&pcm, 480);
        assert_eq!(out.len(), sent.len());
        assert!(
            out.iter()
                .zip(&sent)
                .all(|(a, b)| a.data == b.data && a.captured_at == b.captured_at)
        );
    }

    #[test]
    fn suppression_is_stamped_earlier_by_its_delay() {
        let pcm = signal(RATE);
        // On from the start: every chunk after the fill is stamped `delay` before its input time.
        let out = run(&[(0, SUPPRESS)], &pcm, 480);
        let delay = VoiceChain::new(&SUPPRESS).delay_samples();
        // The first two chunks are all fill (480 frames each, delay 960) and are dropped. The
        // third holds the sound of input time zero, and is stamped there.
        assert_eq!(out[0].captured_at, Duration::ZERO);
        assert_eq!(out[1].captured_at, span(480));
        assert_eq!(delay, 960);
    }

    #[test]
    fn toggling_suppression_on_and_off_never_shifts_sound_gaps_or_doubles_it() {
        let pcm = signal(RATE * 2);
        let frames = 480;
        // Off, then on at 0.5 s, then off at 1.25 s.
        let out = run(
            &[(50, SUPPRESS), (125, VoiceSettings::default())],
            &pcm,
            frames,
        );
        let (heard, claims) = timeline(&out, RATE * 2);
        // Before the switch on and after the switch off the sound is exactly the input.
        let exact = |from: usize, to: usize| (from..to).all(|i| heard[i] == pcm[i * 2]);
        assert!(exact(0, 50 * frames), "start");
        // After switching off the old chain's tail is flushed: nothing is lost or repeated.
        assert!(claims.iter().all(|&n| n <= 1), "a sample was claimed twice");
        assert!(claims[..RATE * 2 - frames].iter().all(|&n| n == 1), "a gap");
        // Following switch off the sound is the input again, aligned.
        assert!(exact(125 * frames, 190 * frames), "tail");
        // While on, the cleaned sound lines up with the input: the lag that fits best is zero.
        let mono = |p: &[i16], from: usize, len: usize| -> Vec<f64> {
            (from..from + len).map(|i| f64::from(p[i])).collect()
        };
        let (from, len) = (60 * frames, 24_000);
        let left: Vec<i16> = pcm.chunks_exact(2).map(|p| p[0]).collect();
        let a = mono(&left, from, len);
        let mut best = (0i32, f64::MIN);
        for lag in -400..=400i32 {
            let b = mono(&heard, (from as i32 + lag) as usize, len);
            let c: f64 = a.iter().zip(&b).map(|(x, y)| x * y).sum();
            if c > best.1 {
                best = (lag, c);
            }
        }
        // RNNoise's own phase and the 80 Hz high-pass leave a few samples at most.
        assert!(best.0.abs() <= 12, "off by {} samples", best.0);
    }

    #[test]
    fn short_chunks_work_too() {
        let pcm = signal(RATE / 2);
        let out = run(&[(0, SUPPRESS)], &pcm, 100);
        let (_, claims) = timeline(&out, RATE / 2);
        assert!(claims[..RATE / 2 - 1100].iter().all(|&n| n == 1));
    }
}
