//! Microphone clean-up: high-pass, gain, noise suppression (RNNoise), gate, limiter.
//! Interleaved stereo 48 kHz `i16`; the output is as long as the input from the first call.

use nnnoiseless::{DenoiseState, FRAME_SIZE};
use serde::{Deserialize, Serialize};

const RATE: f32 = 48_000.0;
const FULL_SCALE: f32 = 32_768.0;
/// Limiter ceiling, -1 dBFS, in sample units.
const CEILING: f32 = 0.891_250_9 * FULL_SCALE;
const GATE_ATTACK: f32 = 0.005 * RATE;
const GATE_RELEASE: f32 = 0.150 * RATE;
const GATE_ENV_DECAY_S: f32 = 0.010;
const GATE_HOLD: u32 = (0.200 * RATE) as u32;
const GATE_CLOSE_BELOW_DB: f32 = 6.0;
/// Measured by correlation (see `delay_matches_correlation`): our 480 sample frame buffer plus
/// one more RNNoise frame inside its overlapping windows (959 to 960 samples, 20 ms).
const SUPPRESSION_DELAY: usize = 2 * FRAME_SIZE;
const RING: usize = 1024; // holds at most FRAME_SIZE + 1 samples; power of two for the mask

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct VoiceSettings {
    #[serde(default)]
    pub noise_suppression: bool,
    #[serde(default)]
    pub gate: bool,
    #[serde(default = "default_gate_open_db")]
    pub gate_open_db: i8,
    #[serde(default)]
    pub gain_db: i8,
}

fn default_gate_open_db() -> i8 {
    -45
}

impl Default for VoiceSettings {
    fn default() -> Self {
        Self {
            noise_suppression: false,
            gate: false,
            gate_open_db: default_gate_open_db(),
            gain_db: 0,
        }
    }
}

impl VoiceSettings {
    pub fn validate(&self) -> Result<(), String> {
        if !(-80..=-10).contains(&self.gate_open_db) {
            return Err("gate level must be -80 to -10 dB".into());
        }
        if !(-20..=30).contains(&self.gain_db) {
            return Err("voice gain must be -20 to 30 dB".into());
        }
        Ok(())
    }
}

fn db_to_linear(db: f32) -> f32 {
    10f32.powf(db / 20.0)
}

/// Peak envelope: jumps up at once, falls away with `decay_s`. The gate judges level with this,
/// and so does `gate_for_floor`, so the two agree.
struct Envelope {
    value: f32,
    decay: f32,
}

impl Envelope {
    fn new(decay_s: f32) -> Self {
        Self {
            value: 0.0,
            decay: (-1.0 / (decay_s * RATE)).exp(),
        }
    }

    fn step(&mut self, level: f32) -> f32 {
        self.value = level.max(self.value * self.decay);
        self.value
    }
}

/// Folds stereo into one sound placed in the centre ("Mono"). Many microphones deliver the voice
/// on one side only, so a plain average would lose 6 dB, and a plain sum would make a real stereo
/// microphone 6 dB louder and clip. Instead the sum is divided by `1 + quiet / loud`, from each
/// side's peak envelope (0.3 s):
///
/// - one side silent: `quiet / loud` is 0, so the output is that side at its own level;
/// - equal sides: the ratio is 1, so `(l + r) / 2` gives back the same level;
/// - uncorrelated sides of equal level: the average, about 3 dB below either side, never louder.
///
/// It never clips: each envelope is at least its side's current sample (`a >= |l|`, `b >= |r|`),
/// and with `a >= b` the output is `|l + r| * a / (a + b) <= (a + b) * a / (a + b) = a`, the louder
/// side's recent peak.
pub struct Downmix {
    sides: [Envelope; 2],
}

impl Default for Downmix {
    fn default() -> Self {
        Self {
            sides: [Envelope::new(0.3), Envelope::new(0.3)],
        }
    }
}

impl Downmix {
    /// One stereo sample pair in, the centred sample out.
    pub fn step(&mut self, l: f32, r: f32) -> f32 {
        let (a, b) = (self.sides[0].step(l.abs()), self.sides[1].step(r.abs()));
        let (quiet, loud) = (a.min(b), a.max(b));
        let ratio = if loud > 1.0 { quiet / loud } else { 1.0 };
        (l + r) / (1.0 + ratio)
    }

    /// Interleaved stereo in place: both sides get the centred sound.
    pub fn process(&mut self, pcm: &mut [i16]) {
        for pair in pcm.chunks_exact_mut(2) {
            let centre = self.step(f32::from(pair[0]), f32::from(pair[1]));
            let value = centre.round().clamp(-32768.0, 32767.0) as i16;
            pair[0] = value;
            pair[1] = value;
        }
    }
}

/// Dead band above the measured noise, in dB. Chosen with the tests below: 3 s of white or
/// low-passed noise measured, then 10 s more of it (other seeds, several levels) stays shut.
const FLOOR_MARGIN_DB: f32 = 6.0;

/// Quiet-room recording to a gate level. Runs the gate's own envelope over it, takes the loudest
/// envelope in each 20 ms block, ignores the top 5% of blocks (a cough) and adds a margin.
pub fn gate_for_floor(quiet_stereo_pcm: &[i16]) -> i8 {
    let mut env = Envelope::new(GATE_ENV_DECAY_S);
    let mut peaks: Vec<f32> = quiet_stereo_pcm
        .chunks_exact(1920) // 20 ms of stereo
        .map(|block| {
            block
                .chunks_exact(2)
                .map(|p| env.step(f32::from(p[0]).abs().max(f32::from(p[1]).abs())))
                .fold(0.0, f32::max)
        })
        .collect();
    if peaks.is_empty() {
        return default_gate_open_db();
    }
    peaks.sort_by(f32::total_cmp);
    let kept = (peaks.len() * 95 / 100).max(1);
    let db = 20.0 * (peaks[kept - 1] / FULL_SCALE).max(1e-6).log10();
    (db + FLOOR_MARGIN_DB).round().clamp(-80.0, -10.0) as i8
}

/// RBJ high-pass, 80 Hz, Q 0.707, transposed direct form II.
#[derive(Clone, Copy)]
struct HighPass {
    b0: f32,
    b1: f32,
    a1: f32,
    a2: f32,
    z1: f32,
    z2: f32,
}

impl HighPass {
    fn new() -> Self {
        let w = 2.0 * std::f32::consts::PI * 80.0 / RATE;
        let alpha = w.sin() / (2.0 * 0.707);
        let a0 = 1.0 + alpha;
        let b0 = (1.0 + w.cos()) / 2.0 / a0;
        Self {
            b0,
            b1: -2.0 * b0,
            a1: -2.0 * w.cos() / a0,
            a2: (1.0 - alpha) / a0,
            z1: 0.0,
            z2: 0.0,
        }
    }

    fn step(&mut self, x: f32) -> f32 {
        let y = self.b0 * x + self.z1;
        self.z1 = self.b1 * x - self.a1 * y + self.z2;
        self.z2 = self.b0 * x - self.a2 * y;
        y
    }
}

/// RNNoise on the mono mix. Fixed buffers: no allocation after `new`.
struct Suppressor {
    state: Box<DenoiseState<'static>>,
    input: [f32; FRAME_SIZE],
    fill: usize,
    out: [f32; FRAME_SIZE],
    ring: [f32; RING],
    head: usize,
    len: usize,
}

impl Suppressor {
    fn new() -> Self {
        // `len` starts at one frame of silence so every input sample has an output sample.
        Self {
            state: DenoiseState::new(),
            input: [0.0; FRAME_SIZE],
            fill: 0,
            out: [0.0; FRAME_SIZE],
            ring: [0.0; RING],
            head: 0,
            len: FRAME_SIZE,
        }
    }

    fn step(&mut self, x: f32) -> f32 {
        self.input[self.fill] = x;
        self.fill += 1;
        if self.fill == FRAME_SIZE {
            self.fill = 0;
            self.state.process_frame(&mut self.out, &self.input);
            for &v in &self.out {
                self.ring[(self.head + self.len) & (RING - 1)] = v;
                self.len += 1;
            }
        }
        let v = self.ring[self.head];
        self.head = (self.head + 1) & (RING - 1);
        self.len -= 1;
        v
    }
}

struct Gate {
    open_at: f32,
    close_at: f32,
    env: Envelope,
    open: bool,
    hold_left: u32,
    gain: f32,
}

impl Gate {
    fn new(open_db: i8) -> Self {
        let open = f32::from(open_db);
        Self {
            open_at: db_to_linear(open) * FULL_SCALE,
            close_at: db_to_linear(open - GATE_CLOSE_BELOW_DB) * FULL_SCALE,
            env: Envelope::new(GATE_ENV_DECAY_S),
            open: false,
            hold_left: 0,
            gain: 0.0,
        }
    }

    /// Gain to apply to this sample pair; the level is the louder side.
    fn step(&mut self, level: f32) -> f32 {
        let env = self.env.step(level);
        if !self.open && env > self.open_at {
            self.open = true;
            self.hold_left = GATE_HOLD;
        } else if self.open {
            if env > self.close_at {
                self.hold_left = GATE_HOLD;
            } else if self.hold_left > 0 {
                self.hold_left -= 1;
            } else {
                self.open = false;
            }
        }
        self.gain = if self.open {
            (self.gain + 1.0 / GATE_ATTACK).min(1.0)
        } else {
            (self.gain - 1.0 / GATE_RELEASE).max(0.0)
        };
        self.gain * self.gain // squared: fewer clicks
    }
}

/// Instant attack, 60 ms release, so the output never passes the ceiling.
struct Limiter {
    gain: f32,
    release: f32,
}

impl Limiter {
    fn new() -> Self {
        Self {
            gain: 1.0,
            release: 1.0 - (-1.0 / (0.060 * RATE)).exp(),
        }
    }

    fn step(&mut self, peak: f32) -> f32 {
        let target = if peak > CEILING { CEILING / peak } else { 1.0 };
        self.gain = (self.gain + (1.0 - self.gain) * self.release).min(target);
        self.gain
    }
}

pub struct VoiceChain {
    active: bool,
    gain: f32,
    high_pass: Option<[HighPass; 2]>,
    suppressor: Option<Box<Suppressor>>,
    downmix: Downmix,
    gate: Option<Gate>,
    limiter: Option<Limiter>,
}

impl VoiceChain {
    pub fn is_active(settings: &VoiceSettings) -> bool {
        settings.noise_suppression || settings.gate || settings.gain_db != 0
    }

    pub fn new(settings: &VoiceSettings) -> Self {
        let limit = settings.noise_suppression || settings.gain_db != 0;
        Self {
            active: Self::is_active(settings),
            gain: db_to_linear(f32::from(settings.gain_db)),
            high_pass: settings.noise_suppression.then(|| [HighPass::new(); 2]),
            suppressor: settings
                .noise_suppression
                .then(|| Box::new(Suppressor::new())),
            downmix: Downmix::default(),
            gate: settings.gate.then(|| Gate::new(settings.gate_open_db)),
            limiter: limit.then(Limiter::new),
        }
    }

    /// Samples of silence the chain puts in front of the sound; the caller takes this off its
    /// timestamps. Zero unless noise suppression is on.
    pub fn delay_samples(&self) -> usize {
        if self.suppressor.is_some() {
            SUPPRESSION_DELAY
        } else {
            0
        }
    }

    /// Cleans interleaved stereo in place. Any length; a trailing odd sample is left alone.
    pub fn process(&mut self, pcm: &mut [i16]) {
        if !self.active {
            return;
        }
        for pair in pcm.chunks_exact_mut(2) {
            let mut l = f32::from(pair[0]);
            let mut r = f32::from(pair[1]);
            if let Some(hp) = &mut self.high_pass {
                l = hp[0].step(l);
                r = hp[1].step(r);
            }
            l *= self.gain;
            r *= self.gain;
            if let Some(s) = &mut self.suppressor {
                // RNNoise works on one side; a mic on one side only keeps its level.
                l = s.step(self.downmix.step(l, r));
                r = l;
            }
            if let Some(g) = &mut self.gate {
                let k = g.step(l.abs().max(r.abs()));
                l *= k;
                r *= k;
            }
            if let Some(lim) = &mut self.limiter {
                let k = lim.step(l.abs().max(r.abs()));
                l *= k;
                r *= k;
            }
            pair[0] = l.round().clamp(-32768.0, 32767.0) as i16;
            pair[1] = r.round().clamp(-32768.0, 32767.0) as i16;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    struct Rng(u64);
    impl Rng {
        fn next(&mut self) -> f32 {
            self.0 ^= self.0 << 13;
            self.0 ^= self.0 >> 7;
            self.0 ^= self.0 << 17;
            (self.0 >> 40) as f32 / (1u64 << 24) as f32 * 2.0 - 1.0 // -1..1
        }
    }

    fn noise(frames: usize, amp: f32, seed: u64) -> Vec<i16> {
        let mut rng = Rng(seed);
        (0..frames * 2).map(|_| (rng.next() * amp) as i16).collect()
    }

    /// Harmonics of about 150 Hz (drifting) with syllable-like bursts, plus white noise.
    fn speech(frames: usize, peak: f32, noise_amp: f32, seed: u64) -> Vec<i16> {
        let mut rng = Rng(seed);
        let mut phase = 0.0f32;
        let mut out = Vec::with_capacity(frames * 2);
        for n in 0..frames {
            let t = n as f32 / RATE;
            let f0 = 150.0 + 30.0 * (2.0 * std::f32::consts::PI * 0.7 * t).sin();
            phase += 2.0 * std::f32::consts::PI * f0 / RATE;
            let syllable = (t * 4.0).fract(); // 4 syllables a second, 60% voiced
            let env = if syllable < 0.6 {
                (std::f32::consts::PI * syllable / 0.6).sin().powi(2)
            } else {
                0.0
            };
            let voiced: f32 = (1..=25).map(|k| (phase * k as f32).sin() / k as f32).sum();
            let s = peak * env * voiced / 2.0 + noise_amp * rng.next();
            let v = s.clamp(-32768.0, 32767.0) as i16;
            out.push(v);
            out.push(v);
        }
        out
    }

    fn run(settings: &VoiceSettings, input: &[i16], chunk: usize) -> Vec<i16> {
        let mut chain = VoiceChain::new(settings);
        let mut out = input.to_vec();
        for part in out.chunks_mut(chunk * 2) {
            chain.process(part);
        }
        out
    }

    fn rms_db(pcm: &[i16]) -> f32 {
        let sum: f64 = pcm.iter().map(|&s| f64::from(s) * f64::from(s)).sum();
        20.0 * ((sum / pcm.len() as f64).sqrt() as f32 / FULL_SCALE)
            .max(1e-9)
            .log10()
    }

    fn suppress() -> VoiceSettings {
        VoiceSettings {
            noise_suppression: true,
            ..Default::default()
        }
    }

    #[test]
    fn defaults_and_validation() {
        let d = VoiceSettings::default();
        assert_eq!(
            (d.noise_suppression, d.gate, d.gate_open_db, d.gain_db),
            (false, false, -45, 0)
        );
        assert_eq!(serde_json::from_str::<VoiceSettings>("{}").unwrap(), d);
        assert!(d.validate().is_ok());
        assert!(
            VoiceSettings {
                gate_open_db: -9,
                ..d
            }
            .validate()
            .is_err()
        );
        assert!(
            VoiceSettings {
                gate_open_db: -81,
                ..d
            }
            .validate()
            .is_err()
        );
        assert!(VoiceSettings { gain_db: 31, ..d }.validate().is_err());
        assert!(VoiceSettings { gain_db: -21, ..d }.validate().is_err());
    }

    #[test]
    fn inactive_settings_change_nothing() {
        let input = speech(48_000, 20_000.0, 500.0, 1);
        let d = VoiceSettings::default();
        assert!(!VoiceChain::is_active(&d));
        assert_eq!(run(&d, &input, 1000), input);
        assert_eq!(VoiceChain::new(&d).delay_samples(), 0);
    }

    #[test]
    fn noise_alone_drops_at_least_10_db_with_suppression() {
        let input = noise(48_000 * 3, 1500.0, 7);
        let out = run(&suppress(), &input, 1024);
        let tail = 48_000 * 2 * 2; // judge the last second, after the fade-in
        let drop = rms_db(&input[tail..]) - rms_db(&out[tail..]);
        println!("steady noise drop: {drop:.1} dB");
        assert!(drop >= 10.0, "only {drop:.1} dB");
    }

    #[test]
    fn speech_like_bursts_pass_and_noise_between_them_drops() {
        // Honest note: RNNoise is trained on real speech; this checks what it does with the
        // synthetic voice, it does not assume it.
        let input = speech(48_000 * 4, 14_000.0, 300.0, 3);
        let out = run(&suppress(), &input, 1024);
        let d = SUPPRESSION_DELAY * 2;
        // Compare the voiced middle of each syllable in the last two seconds (shifted by the delay).
        let (mut kept_in, mut kept_out, mut gap_in, mut gap_out) = (vec![], vec![], vec![], vec![]);
        for syl in 8..15usize {
            let start = (syl * 12_000) * 2; // 0.25 s a syllable
            kept_in.extend_from_slice(&input[start + 2 * 2400..start + 2 * 9600]);
            kept_out.extend_from_slice(&out[start + d + 2 * 2400..start + d + 2 * 9600]);
            gap_in.extend_from_slice(&input[start + 2 * 9600..start + 2 * 12_000]);
            gap_out.extend_from_slice(&out[start + d + 2 * 9600..start + d + 2 * 12_000]);
        }
        let voice_change = rms_db(&kept_out) - rms_db(&kept_in);
        let gap_change = rms_db(&gap_out) - rms_db(&gap_in);
        println!("voiced change {voice_change:.1} dB, gap change {gap_change:.1} dB");
        assert!(
            voice_change > -6.0,
            "synthetic voice lost {voice_change:.1} dB"
        );
        assert!(gap_change < -3.0, "gaps only changed {gap_change:.1} dB");
    }

    #[test]
    fn delay_matches_correlation() {
        let input = speech(48_000 * 2, 14_000.0, 100.0, 5);
        let mut chain = VoiceChain::new(&suppress());
        let mut out = input.clone();
        chain.process(&mut out);
        let mono = |p: &[i16]| {
            p.chunks_exact(2)
                .map(|s| f64::from(s[0]))
                .collect::<Vec<_>>()
        };
        let (a, b) = (mono(&input), mono(&out));
        let (from, len) = (48_000, 24_000);
        let mut best = (0usize, f64::MIN);
        for lag in 0..2400 {
            let c: f64 = (from..from + len).map(|i| a[i] * b[i + lag]).sum();
            if c > best.1 {
                best = (lag, c);
            }
        }
        println!("measured delay {} samples", best.0);
        // The 80 Hz high-pass leads the phase of voice harmonics by about 5 samples (0.1 ms), so the
        // correlation peak sits a hair before the structural 960; without it the peak is at 959.
        assert!(
            best.0.abs_diff(chain.delay_samples()) <= 8,
            "lag {}",
            best.0
        );
    }

    #[test]
    fn delay_is_zero_without_suppression() {
        let all = VoiceSettings {
            gate: true,
            gain_db: 6,
            ..Default::default()
        };
        assert_eq!(VoiceChain::new(&all).delay_samples(), 0);
    }

    fn dc(value: i16, frames: usize) -> Vec<i16> {
        vec![value; frames * 2]
    }

    #[test]
    fn gate_opens_holds_and_closes_without_clicks() {
        // Opens at -20 dB (3277), closes below -26 dB (1642).
        let gate = VoiceSettings {
            gate: true,
            gate_open_db: -20,
            ..Default::default()
        };
        let mut input = dc(1000, 4800); // quiet: closed
        input.extend(dc(20_000, 48_000)); // loud: opens
        input.extend(dc(1000, 48_000)); // quiet again: hold, then close
        let out = run(&gate, &input, 480);
        let at = |frame: usize| out[frame * 2];
        assert_eq!(at(4000), 0, "quiet start must be gated");
        assert!(at(4800 + 480) >= 19_800, "open after 10 ms");
        let quiet = 4800 + 48_000;
        assert_eq!(at(quiet + 4800), 1000, "held open 100 ms after the drop");
        assert_eq!(at(quiet + 48_000 - 1), 0, "closed at the end");
        // Input only ever has the same level on both sides of a step, so the gain is out / in.
        let gain: Vec<f32> = (0..input.len() / 2)
            .map(|i| f32::from(out[i * 2]) / f32::from(input[i * 2]))
            .collect();
        let click = gain
            .windows(2)
            .map(|w| (w[1] - w[0]).abs())
            .fold(0.0, f32::max);
        assert!(click <= 0.01, "gain steps by {click} in one sample");
    }

    #[test]
    fn gain_with_limiter_never_passes_minus_1_db() {
        for db in [6, 18, 30] {
            let s = VoiceSettings {
                gain_db: db,
                ..Default::default()
            };
            let out = run(&s, &speech(48_000 * 2, 30_000.0, 2000.0, 11), 777);
            let peak = out.iter().map(|v| i32::from(*v).abs()).max().unwrap();
            assert!(peak <= 29_205, "{db} dB peaked at {peak}");
            assert!(peak > 20_000, "limiter should not flatten everything");
        }
        let out = run(
            &VoiceSettings {
                gain_db: 30,
                ..Default::default()
            },
            &dc(32_767, 4800),
            100,
        );
        assert!(out.iter().all(|v| i32::from(*v).abs() <= 29_205));
    }

    #[test]
    fn negative_gain_lowers_level() {
        let input = speech(48_000, 10_000.0, 0.0, 2);
        let out = run(
            &VoiceSettings {
                gain_db: -20,
                ..Default::default()
            },
            &input,
            1024,
        );
        let drop = rms_db(&input) - rms_db(&out);
        assert!((drop - 20.0).abs() < 0.5, "{drop}");
    }

    #[test]
    fn any_chunk_size_gives_identical_output() {
        let all = VoiceSettings {
            noise_suppression: true,
            gate: true,
            gate_open_db: -50,
            gain_db: 9,
        };
        let input = speech(48_000, 12_000.0, 400.0, 4);
        let whole = run(&all, &input, input.len() / 2);
        for chunk in (1..=4096)
            .step_by(37)
            .chain([1, 2, 480, 960, 1024, 2048, 4096])
        {
            assert_eq!(run(&all, &input, chunk), whole, "chunk {chunk}");
        }
    }

    #[test]
    fn suppression_writes_the_same_sound_to_both_sides() {
        let mut input = speech(9600, 10_000.0, 200.0, 6);
        for pair in input.chunks_exact_mut(2) {
            pair[1] /= 2; // unequal sides in
        }
        let out = run(&suppress(), &input, 1024);
        assert!(out.chunks_exact(2).all(|p| p[0] == p[1]));
    }

    #[test]
    fn floor_to_gate() {
        let mut quiet = noise(48_000 * 3, 33.0, 9);
        for v in &mut quiet[96_000..96_000 + 1920] {
            *v = 20_000; // one loud block, inside the ignored 5%
        }
        let g = gate_for_floor(&quiet);
        assert!((-56..=-52).contains(&g), "{g}");
        assert_eq!(gate_for_floor(&[]), -45);
        assert_eq!(gate_for_floor(&vec![0; 48_000 * 2]), -80);
        assert_eq!(gate_for_floor(&noise(48_000, 30_000.0, 1)), -10);
    }

    /// Low-passed ("brown-ish") noise, one pole at about 300 Hz, scaled back up.
    fn brown(frames: usize, amp: f32, seed: u64) -> Vec<i16> {
        let mut rng = Rng(seed);
        let mut y = 0.0f32;
        (0..frames)
            .flat_map(|_| {
                y += 0.04 * (rng.next() - y);
                let v = (y * amp * 5.0).clamp(-32768.0, 32767.0) as i16;
                [v, v]
            })
            .collect()
    }

    #[test]
    fn measured_floor_keeps_the_gate_shut_on_the_same_noise() {
        for (i, amp) in [30.0f32, 300.0, 3000.0].into_iter().enumerate() {
            for (name, make) in [
                ("white", noise as fn(usize, f32, u64) -> Vec<i16>),
                ("brown", brown),
            ] {
                let level = gate_for_floor(&make(48_000 * 3, amp, 100 + i as u64));
                let gate = VoiceSettings {
                    gate: true,
                    gate_open_db: level,
                    ..Default::default()
                };
                let later = make(48_000 * 10, amp, 200 + i as u64);
                let out = run(&gate, &later, 1024);
                let loudest = out.iter().map(|v| v.unsigned_abs()).max().unwrap();
                assert_eq!(loudest, 0, "{name} {amp}: gate at {level} dB opened");
            }
        }
    }

    #[test]
    fn measured_floor_still_opens_for_speech() {
        for amp in [30.0f32, 300.0] {
            let level = gate_for_floor(&noise(48_000 * 3, amp, 5));
            let gate = VoiceSettings {
                gate: true,
                gate_open_db: level,
                ..Default::default()
            };
            let voice = speech(48_000 * 2, amp * 10.0, 0.0, 6); // peaks 20 dB over the noise
            let out = run(&gate, &voice, 1024);
            assert!(
                out.iter().any(|v| v.unsigned_abs() as f32 > amp * 5.0),
                "{amp}"
            );
        }
    }

    #[test]
    fn one_sided_microphone_keeps_its_level_under_suppression() {
        let both = speech(48_000 * 4, 14_000.0, 300.0, 3);
        let mut left = both.clone();
        for pair in left.chunks_exact_mut(2) {
            pair[1] = 0;
        }
        let tail = 48_000 * 2 * 2;
        let a = rms_db(&run(&suppress(), &both, 1024)[tail..]);
        let b = rms_db(&run(&suppress(), &left, 1024)[tail..]);
        println!("both sides {a:.1} dB, left only {b:.1} dB");
        assert!((a - b).abs() < 1.0, "{a} vs {b}");
    }

    fn mono(input: &[i16]) -> Vec<i16> {
        let mut out = input.to_vec();
        Downmix::default().process(&mut out);
        assert!(out.chunks_exact(2).all(|p| p[0] == p[1]), "both ears");
        out
    }

    fn side(pcm: &[i16], n: usize) -> Vec<i16> {
        pcm.chunks_exact(2).map(|p| p[n]).collect()
    }

    fn peak(pcm: &[i16]) -> u16 {
        pcm.iter().map(|v| v.unsigned_abs()).max().unwrap()
    }

    #[test]
    fn mono_keeps_a_one_sided_mic_at_its_level_in_both_ears() {
        let voice = speech(48_000, 16_000.0, 100.0, 4);
        for (silent, loud) in [(1, 0), (0, 1)] {
            let mut one = voice.clone();
            for pair in one.chunks_exact_mut(2) {
                pair[silent] = 0;
            }
            let out = mono(&one);
            // Exactly the side that had the voice: no 6 dB loss.
            assert_eq!(side(&out, 0), side(&one, loud));
        }
    }

    #[test]
    fn mono_of_equal_sides_is_unchanged() {
        let voice = speech(48_000, 30_000.0, 100.0, 5);
        assert_eq!(mono(&voice), voice);
    }

    #[test]
    fn mono_of_a_real_stereo_mic_is_not_louder_and_does_not_clip() {
        // Two different loud signals, one per side.
        let (a, b) = (noise(48_000, 30_000.0, 11), noise(48_000, 30_000.0, 12));
        let both: Vec<i16> = side(&a, 0)
            .into_iter()
            .zip(side(&b, 0))
            .flat_map(|(l, r)| [l, r])
            .collect();
        let out = mono(&both);
        assert!(peak(&out) <= peak(&both), "louder than the input");
        assert!(peak(&out) < i16::MAX as u16, "clipped");
        let (out_db, in_db) = (rms_db(&out), rms_db(&both));
        assert!(
            out_db <= in_db && out_db > in_db - 4.0,
            "{out_db} vs {in_db}"
        );
    }

    /// `cargo test --release -p naddle-core cpu_cost -- --ignored --nocapture`
    #[test]
    #[ignore]
    fn cpu_cost() {
        let all = VoiceSettings {
            noise_suppression: true,
            gate: true,
            gate_open_db: -50,
            gain_db: 6,
        };
        let mut audio = speech(48_000 * 20, 12_000.0, 400.0, 8);
        let mut chain = VoiceChain::new(&all);
        let start = std::time::Instant::now();
        for part in audio.chunks_mut(2048) {
            chain.process(part);
        }
        let used = start.elapsed().as_secs_f64();
        println!(
            "20 s of audio in {used:.3} s = {:.2}% of one core",
            used / 20.0 * 100.0
        );
    }
}
