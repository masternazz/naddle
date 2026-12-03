# Naddle V3 - optional mic chain research (2026-12-03)

Primary sources only. "not found" means I could not confirm it from a primary page.
Maths in section 3 is standard DSP written by me, not quoted from a source.

## 1. Noise suppression engines

| Engine | Licence | Latest / upkeep | Rate, frame | Notes |
|---|---|---|---|---|
| nnnoiseless (Rust port of RNNoise) | BSD-3-Clause (crates.io) | 0.5.2, 2025-12-18; 1.28M downloads (https://crates.io/api/v1/crates/nnnoiseless) | 48 kHz mono; FRAME_SIZE = 120 << FRAME_SIZE_SHIFT (https://raw.githubusercontent.com/jneem/nnnoiseless/main/src/lib.rs). 480 samples = 10 ms (OBS uses 480 for RNNoise) | Pure Rust, no C compiler. Required dep: easyfft. Optional deps (clap, hound, hdf5...) sit behind features, so use `default-features = false` (https://raw.githubusercontent.com/jneem/nnnoiseless/main/Cargo.toml). Built-in model, custom models loadable (https://docs.rs/nnnoiseless/latest/nnnoiseless/). |
| RNNoise (C, Xiph) | BSD-3-Clause (GitHub page) | v0.2 has SSE4.1/AVX2 + runtime CPU detection, models trained on public datasets only (https://gitlab.xiph.org/xiph/rnnoise/-/tags). No GitHub releases listed. A user reports keyboard filtering worse in 0.2 (https://gitlab.xiph.org/xiph/rnnoise/-/issues/12) | 48 kHz mono 16-bit | Needs a C compiler. Model files are downloaded by autogen.sh and a "little" model exists (https://github.com/xiph/rnnoise). Model licence: not found. |
| DeepFilterNet (DF3) | Code and weights both MIT or Apache-2.0 (https://raw.githubusercontent.com/Rikorose/DeepFilterNet/main/README.md) | v0.5.6, 31 Aug (year not shown) (https://github.com/Rikorose/DeepFilterNet/releases). crates.io `deep_filter` is stuck at 0.2.5 (2022) (https://crates.io/api/v1/crates/deep_filter) | 48 kHz full band. 20 ms window, 10 ms hop, 2-frame lookahead = 40 ms latency; RTF 0.19 single thread on a notebook i5-8250U (https://arxiv.org/pdf/2305.08227) | Paper says Rust real-time loop uses tract. v0.5.1 notes "reverts the DNN inference framework because of audible artifacts". Binary and model size: not found. Heavier than RNNoise by a lot; crate on crates.io is outdated, so you would vendor from GitHub. |
| speexdsp (Rust bindings) | bindings MIT, 0.1.2 from 2022 (https://crates.io/api/v1/crates/speexdsp); Speex itself BSD-3 (https://raw.githubusercontent.com/xiph/speexdsp/master/COPYING) | Bindings stale | Frame = 10 ms in OBS (sample_rate/100) | Needs the C library. Old spectral-subtraction style; OBS default level -30 dB. Sounds worse than RNNoise. Skip. |
| WebRTC APM (`webrtc-audio-processing` 2.1.0) | "non-standard" on crates.io (https://crates.io/api/v1/crates/webrtc-audio-processing); WebRTC itself BSD-style (not fetched) | Updated 2026-05-13 | 10 ms frames (not confirmed on a primary page) | Default links a system library; static build needs clang/gcc, meson, ninja, pkg-config (https://docs.rs/webrtc-audio-processing/latest/webrtc_audio_processing/). docs.rs build fails for 2.1.0. Painful on Windows. Skip. |
| NVIDIA Maxine AFX SDK / Broadcast | NVIDIA licence, not open. Forum report that model download demands an AI Enterprise licence (https://forums.developer.nvidia.com/t/need-help-downloading-nvidia-maxine-audio-effects-sdk-for-real-time-speech-processing-project/363349). Redistribution terms: not found | SDK docs at release 3.0.0 | Feature packages per GPU arch, version and sample rate (https://developer.nvidia.com/audio-effects-sdk) | Needs RTX GPU with Tensor Cores, driver 572.61+, Win10/11 (https://docs.nvidia.com/maxine/afx/latest/WindowsAFXSDK/GetStartedOnWindows.html). Broadcast app: RTX 2060 or better (https://www.nvidia.com/broadcast-app-faq). Wrong fit for a small app for weak PCs. Skip. |
| Windows Voice Capture DSP (CLSID_CWMAudioAEC) | OS component | Doc last updated 2021 | Output only 8000/11025/16000/22050 Hz, 16-bit, 1/2/4 channels (https://learn.microsoft.com/en-us/windows/win32/medfound/voicecapturedmo) | Has NS, AGC, AEC, VAD, DMO-only (no IMFTransform). Cannot output 48 kHz, so it is unusable for our chain. Skip. |
| Windows communications category / Deep Noise Suppression | OS | Deep NS GUID added in Windows 11 24H2 | n/a | Apps tag a stream with a category; the driver maps it to a mode; apps cannot see or pick the mode. Raw mode must have no NS/AGC. Whether NS runs depends on the OEM driver (https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/audio-signal-processing-modes). Tagging Communications also makes Windows pause background music (same page): a trap for a game recorder. |
| Windows Studio Effects Voice Focus | OS | Page dated 2026-05 | n/a | Needs a supported NPU plus OEM opt-in driver; mic support described as "coming soon" in the page description; once on, it is on for every app (https://learn.microsoft.com/en-us/windows/ai/studio-effects/ - redirects to apps/develop/windows-integration/studio-effects). Gaming desktops mostly lack it. Skip. |

Not found for any engine: published CPU % figures other than DFN's RTF 0.19, binary sizes, and RNNoise's added delay in ms. Best proxy for RNNoise delay: OBS hard-codes 10 ms latency for its RNNoise filter (https://raw.githubusercontent.com/obsproject/obs-studio/master/plugins/obs-filters/noise-suppress-filter.c). Treat as one 10 ms frame; nnnoiseless test code drops its first output frame (lib.rs above). Measure it.

Recommendation: default = nnnoiseless, mono, `default-features = false`. Pure Rust, BSD, 48 kHz native like our pipeline, one 480-sample frame = 10 ms, no C compiler. Optional better one: DeepFilterNet only if you accept 40 ms latency, a heavier model, vendoring from GitHub (crates.io copy is 2022), and tract. I would not build it in v3.

How to feed it (from OBS source): OBS scales samples by 32768 going into RNNoise and divides coming out, i.e. it wants i16-range floats, and feeds 480-sample chunks at 48 kHz. Our frames are 1024, so keep a 480-sample ring buffer between them. Process mic as mono (downmix stereo, or run two states); do not share one state across channels.

## 2. OBS filter defaults (numbers only; OBS is GPL, do not copy code)

Source: https://github.com/obsproject/obs-studio/tree/master/plugins/obs-filters (files read from master).

- Noise suppression (noise-suppress-filter.c): methods speex and rnnoise (nvafx not in this file). Default is rnnoise when compiled in, else speex. Speex level default -30 dB (range -60..0). RNNoise frame 480 at 48 kHz, resampled if not 48 kHz, latency set to 10 ms.
- Noise gate (noise-gate-filter.c): open -26 dB, close -32 dB, attack 25 ms, hold 200 ms, release 150 ms. Level = peak across channels with a fast-falling envelope. Gain ramps linearly: up over attack, wait the hold time after close, down over release.
- Expander (expander-filter.c): default preset "expander": ratio 2:1, threshold -40 dB, attack 10 ms, release 50 ms, RMS detector (~10 ms window), reduction capped at -60 dB, output gain 0. "gate" preset: ratio 10:1, release 125 ms.
- Compressor (compressor-filter.c): ratio 10:1, threshold -18 dB, attack 6 ms, release 60 ms, output gain 0 dB, no knee, only reduces. Slope = 1 - 1/ratio.
- Limiter (limiter-filter.c): threshold -6 dB, release 60 ms, fixed 1 ms attack, no makeup gain.
- Gain (gain-filter.c): default 0 dB, range -30..+30 dB, step 0.1, linear factor from dB.
- High-pass: not looked up (not in the list you asked); not found.

Note: OBS's gate default thresholds are a loud-room guess. Our auto noise floor (3b) replaces guessing.

## 3. Maths in plain words (derived by me; not from a source)

Conventions: samples as f32 in -1..1. dB = 20*log10(x). Run per frame or per sample at 48 kHz. Use one level for both channels (max of abs of channels), so stereo does not drift.

### 3a. Gate with hysteresis, hold, attack, release
State: `open: bool`, `hold_left: samples`, `gain: f32` (0..1).
1. Level: `env = max(abs(x), env * decay)` with `decay = exp(-1 / (0.010 * 48000))` (about 10 ms fall). Fast rise, slow fall, so single zero crossings do not read as silence.
2. Decision, with two thresholds (close below open, e.g. open -26 dB, close -32 dB):
   - if closed and env > open_thr: open = true.
   - if open and env < close_thr: start hold: when hold_left hits 0, open = false. Any time env goes back above close_thr, reset hold_left = hold_samples.
   - between the two thresholds nothing changes. This gap is the hysteresis; it stops chatter.
3. Smooth gain: target = 1 if open else 0.
   - rising: `gain += 1 / attack_samples` (clamp at 1).
   - falling: `gain -= 1 / release_samples` (clamp at 0).
   Linear ramps like OBS; for fewer clicks, square the gain on output.
4. Output `x * gain`. Defaults: attack 25 ms (OBS) is slow and clips word starts. Start gate attack at 5-10 ms. Keep OBS release 150 ms and hold 200 ms. Look-ahead is the real cure for clipped starts but adds delay; skip it.
5. A gate placed after noise suppression needs a lower threshold than before it, since the suppressor already lowers the floor.

### 3b. Auto noise floor ("stay quiet 3 seconds")
1. UI says "stay quiet", start a 3 s timer (144000 samples at 48 kHz). Show a live meter.
2. Per 10 ms block compute RMS in dB (or peak, same as the gate detector; use the gate's detector so numbers compare).
3. Collect the block levels (300 values). Do not use the mean: a cough or click wrecks it. Take the 90th percentile (or max of the median-of-5 smoothed series). Discard the first 200 ms (user's click on the button).
4. If the 90th percentile is above about -30 dB, or the spread (p95 - p10) is above about 10 dB, the room was not quiet: tell the user and offer to retry.
5. Set close threshold = floor + 6 dB, open threshold = floor + 12 dB (hysteresis gap 6 dB). Clamp open to at most -20 dB. These offsets are my picks, tune by ear. Store floor and thresholds in config; also allow a manual slider.
6. If suppression is on, measure after suppression (that is what the gate sees).

### 3c. Peak limiter
Aim: never exceed a ceiling (say -1 dBFS = 0.891) without hard clipping.
1. `peak = max(abs(x))` over channels, per sample.
2. Wanted gain: `g_target = min(1, ceiling / peak)` (1 if peak <= ceiling).
3. Smooth: if `g_target < g`: jump down instantly (attack 0) or use a short ramp of about 1 ms; else `g += (g_target - g) * (1 - exp(-1 / (release_s * 48000)))` with release about 60 ms (OBS 60 ms).
4. Output `x * g`. Add a final hard `clamp(-1, 1)` as a safety net.
5. Instant attack without look-ahead is simple and safe but can crackle on big peaks; a 1-2 ms look-ahead delay line fixes that and costs 1-2 ms. Optional.
6. OBS limiter threshold -6 dB with 1 ms attack. For a mic in a clip recorder I'd use -1 dB ceiling so we only catch accidents.

High-pass if wanted: one biquad (RBJ cookbook) at 80-100 Hz, Q 0.707. Cheap, remove desk thumps before the gate and suppressor.

Order: high-pass, gain, noise suppression, gate, compressor (optional), limiter. Gain before suppression because RNNoise is level-sensitive (OBS feeds it i16-range); a too-quiet mic gets treated as noise.

## 4. Double processing

What was found:
- SteelSeries Sonar ClearCast AI runs in the Sonar software; Minimal/Medium/Maximum; must be running (https://steelseries.com/en-hr/blog/how-to-eliminate-noise-from-microphone-communication-869, https://support.steelseries.com/hc/en-us/articles/41269418834061-What-s-the-difference-between-ANC-and-ClearCast-AI-Noise-Cancellation). Sonar's virtual device routing and its advice on stacking: not found (support page returned 403).
- NVIDIA Broadcast: runs as RTX-accelerated virtual mic (https://www.nvidia.com/broadcast-app-faq). Vendor advice on stacking: not found.
- Discord Krisp: on-device third party filter, toggle in Voice & Video settings, filters only your side (https://support.discord.com/hc/en-us/articles/360040843952). Statement about Krisp standalone plus Discord stacking: not found.
- Voicemeeter: not searched; not found.
- Windows: if Raw mode is supported an app can ask for raw; raw has no NS/AGC. Otherwise the driver's default mode may already apply NS (audio-signal-processing-modes page above). Microsoft also warns of double effects for camera effects (Studio Effects page), same idea for mic.

Effects of stacking (reasoning, no vendor numbers): two denoisers in a row eat consonants and make voice watery; two gates make words clip; double AGC pumps. Naddle capturing a virtual mic that already denoised gets a clean signal, so our own denoise should do nothing useful.

Advice: default everything off. Capture whatever device the user picks. Show a short hint "your mic may already be cleaned by Sonar/Broadcast/Krisp; leave Naddle's suppression off". Do not try to detect them by name (fragile, not found as a documented API). Do not set the Communications category on the mic stream.

## 5. Process before recording, or at export?

- OBS processes before encoding: filters sit on the source and the recorded track is the filtered result; to keep both, route a filtered and an unfiltered copy to different tracks (https://obsproject.com/forum/threads/audio-questions-rnnoise-control-recording-with-and-without.163543). So the standard is "bake it in, with tracks to keep raw".
- Medal: nothing found.
- Trade-offs: baking in saves editor work and is real-time but irreversible, uses CPU while gaming, and a wrong threshold ruins a clip you cannot redo (a replay clip is a one-shot). Processing at export keeps the raw mic and lets the user try settings on the actual clip with preview; costs nothing during play; RNNoise is faster than real time offline (speed not found on a primary page; DFN RTF 0.19 on a laptop CPU is a floor for how cheap this class is).
- Practical for Naddle: yes. Keep the mic on its own audio track untouched (we have 48 kHz stereo i16 frames); the editor runs nnnoiseless/gate/limiter offline on that track on demand and re-encodes only audio. This needs the mic and game audio kept as separate tracks in the replay buffer. If they are already mixed before encode, the editor cannot denoise the mic alone: check the current pipeline.

## What this means for Naddle
- Build one engine: nnnoiseless, `default-features = false`, mono 48 kHz, 480-sample frames, with a 480 ring buffer between our 1024 frames.
- Toggle-first UI: "Noise suppression" on/off, default OFF. Gate, gain, high-pass, limiter under "Advanced", all default off or neutral (gain 0 dB).
- Gate numbers to copy: open -26, close -32, attack 25 (use 5-10), hold 200, release 150 ms. Auto "stay quiet 3 s" sets close = floor+6 dB, open = floor+12 dB (my values).
- Limiter: ceiling -1 dB, release 60 ms, plus a hard clamp. Compressor only if asked (OBS: 10:1, -18 dB, 6/60 ms; default off).
- Chain order: high-pass, gain, suppression, gate, limiter. Feed RNNoise i16-range floats (32768 scale) as OBS does.
- Keep raw mic as its own track; offer suppression in the editor at export as the safe path. Live processing is the fast path only.
- Trap: 10 ms delay from suppression (assumed from OBS; measure) shifts mic against game audio. Delay the other tracks by the same amount or lag compensate.
- Trap: never set the Windows Communications stream category; it pauses other audio and may invite driver NS.
- Trap: show a "mic may already be processed by Sonar/Broadcast/Krisp" hint; do not auto-detect.
- Skip: DeepFilterNet, WebRTC APM, speexdsp, NVIDIA Maxine, Windows Voice Capture DSP (8-22 kHz only), Studio Voice Focus.

Unconfirmed: RNNoise exact delay and CPU cost; model licence of RNNoise weights; DFN binary size; vendor guidance on stacking (Sonar, Broadcast, Krisp, Voicemeeter); Medal behaviour; high-pass defaults in OBS.
