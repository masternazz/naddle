# Audio channels, mic clean-up, Advanced tab and clip editor: build plan

> **For agentic workers:** use superpowers:subagent-driven-development. Read only: this header, the rules, your
> own task, and the files it names. The spec (`docs/superpowers/specs/2026-12-03-audio-channels-and-editor-design.md`)
> decides anything the task does not.

**Goal:** see the spec. **Architecture:** `naddle-core` holds all pure logic (channel plan, mixing, voice DSP, edit
maths), `naddle-windows` the Media Foundation and WASAPI work, the Host applies settings live, Studio has the UI.

## Rules for every agent

- Work only in the folder you are given and on its current branch. No pushes, branch switches or stashes. The one
  approved new crate is `nnnoiseless` 0.5.2 (`default-features = false`), in task V1 only.
- Never capture the screen or any real audio device, play sound, inject keys, open windows or take focus on this
  PC. Use unit tests, generated tones and frames, and `naddle-doctor bench`. Never touch `Videos\Naddle`,
  `%LOCALAPPDATA%\Naddle*`, `%LOCALAPPDATA%\Programs\Naddle V3` or the registry. A Naddle that is already running
  belongs to the owner: do not stop it.
- Anti-cheat rules in the spec are absolute.
- Match the code around you: small files, plain names, short comments that say why, a `SAFETY:` comment on each
  unsafe block. No speculative options, one-user traits or wrapper layers. Delete what you replace.
- Write the test first for logic. Tests check behaviour, not wiring.
- New settings use `#[serde(default)]`. Rust field names appear unchanged in `studio/src/lib/contracts.ts`.
- UI words are plain English for gamers. Flat design, existing CSS variables, 44 px targets, keyboard usable.
- Set `CARGO_BUILD_JOBS=8`. Before finishing, run until clean: in `rust/` `cargo fmt --all`,
  `cargo clippy --workspace --all-targets -- -D warnings`, `cargo test --workspace`; if you touched Studio, in
  `studio/` `npx tsc --noEmit` and `npx vitest run`, and in `studio/src-tauri/`
  `cargo clippy --all-targets -- -D warnings`.
- Commit once, plain message, no AI attribution and no co-author line.
- Reply in at most 15 lines: what changed, numbers measured, what you did not verify, open problems.

## Shared types (fixed; every task uses exactly these)

```rust
// naddle-core/src/channels.rs  (task C1 creates it)
pub const MAX_CHANNELS: usize = 8;
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Serialize, Deserialize)]
pub struct ChannelId(pub u8);               // position in the list; replaces the AudioRoute enum everywhere
pub enum ChannelSource { Game, Programs(Vec<String>), Output(Option<String>), Input(Option<String>) }
pub struct AudioChannel {                   // a setting
    pub name: String,
    pub source: ChannelSource,
    pub record: bool,                       // default true
    pub in_mix: bool,                       // default true
    pub volume_percent: u16,                // default 100, 0..=200
    pub delay_ms: i16,                      // default 0, -500..=500
    pub voice: bool,                        // default false; Studio sets it for input devices
}
// RecorderSettings gains: channels: Vec<AudioChannel>  (empty = Automatic), voice: VoiceSettings
// AudioPlan becomes { channels: Vec<PlannedChannel>, process_audio_unsupported: bool }
pub struct PlannedChannel { pub id: ChannelId, pub name: String, pub source: AudioSource, pub record: bool,
    pub in_mix: bool, pub volume_percent: u16, pub delay_ms: i16, pub voice: bool }
// HostStatus.audio_routes is replaced by: channels: Vec<ChannelStatus>
pub struct ChannelStatus { pub name: String, pub record: bool, pub level_percent: u8 }  // 0 = -60 dBFS, 100 = 0 dBFS

// naddle-core/src/voice.rs  (task V1 creates it)
pub struct VoiceSettings { pub noise_suppression: bool, pub gate: bool, pub gate_open_db: i8, pub gain_db: i8 }
// defaults false, false, -45, 0; ranges gate_open_db -80..=-10, gain_db -20..=30
pub struct VoiceChain;   // new(&VoiceSettings), process(&mut self, pcm: &mut [i16]) (interleaved stereo 48 kHz,
                         // same length out), delay_samples(&self) -> usize, is_active(&VoiceSettings) -> bool
pub fn gate_for_floor(quiet_stereo_pcm: &[i16]) -> i8

// naddle-core/src/library.rs: the marker file grows; path and version are unchanged, new fields default
pub struct ClipTrack { pub name: String, pub in_mix: bool, pub volume_percent: u16 }  // channels only, file order
pub struct ClipInfo { pub markers: Vec<Duration>, pub tracks: Vec<ClipTrack> }        // write_info / read_info

// naddle-core/src/edit.rs  (task E1 creates it)
pub struct KeepRange { pub start: f64, pub end: f64 }                                  // seconds
pub struct TrackEdit { pub volume_percent: u16, pub in_mix: bool, pub muted: bool, pub clean_voice: bool }
pub enum Shape { Original, Vertical { center_percent: u8 }, Square { center_percent: u8 } }
pub enum EditOutput { Copy, Share { height: u32, shape: Shape, max_megabytes: Option<u32> } }
pub struct EditRequest { pub keep: Vec<KeepRange>, pub tracks: Vec<TrackEdit>, pub output: EditOutput }
// naddle-windows
pub struct ClipDetails { pub seconds: f64, pub keyframes: Vec<f64>, pub has_mix: bool, pub tracks: Vec<ClipTrack> }
pub fn clip_details(clip: &Path) -> Result<ClipDetails, CapabilityError>
pub struct TrackPreview { pub file: PathBuf, pub peaks: Vec<u8> }                      // 20 peaks a second, 0..=100
pub fn track_preview(clip: &Path, track: usize, clean_voice: bool, folder: &Path) -> Result<TrackPreview, CapabilityError>
pub fn export_edit(clip: &Path, target: &Path, request: &EditRequest, progress: &dyn Fn(f32), cancel: &AtomicBool)
    -> Result<Vec<KeepRange>, CapabilityError>   // the parts really kept, so markers can be moved
```

`tracks[i]` always means channel `i` (the mix is never in these lists). A clip without names gets "Track 1" or so.

## Tasks

Engine runs in `naddle-v3-rust-rewrite`, editor and voice in `naddle-v3-lead`, Studio in `naddle-v3-app`.

### C1. Channels in the engine and Host (engine folder)

Files: new `naddle-core/src/channels.rs`; `audio_plan.rs`, `assembler.rs`, `privacy.rs`, `quality.rs`, `config.rs`,
`status.rs`, `library.rs`; `naddle-windows` `audio.rs`, `process_audio.rs`, `aac.rs`, `recorder.rs`, `mp4.rs`,
`session.rs`, `test_clip.rs`; Host `lifecycle.rs`, `windows_capture.rs`; `naddle-doctor`.
- `plan_audio`: an empty list gives today's plan (names Game, Voice chat, System, Microphone; the mic has `voice`).
  With channels: `Game` uses the game's process; if there is none or Windows cannot isolate it, the default output,
  with the existing notice when unsupported. `Programs` uses `Program(list)`; unsupported Windows gives that
  channel a notice and silence, not the whole output. `microphone`, `system_audio` overrides from a profile turn off
  all input / all other channels. Validate: at most 8, names not empty and unique, ranges.
- `AudioSource::Output/Input` decide the device direction; nothing may look at which channel it is to do so.
- Every planned channel has an assembler lane and encoder from the start. Only `record` channels open a stream.
  New `Recorder::set_channels(&[PlannedChannel])` applies record (opens or drops the stream), in_mix, volume and
  delay live; it must never block or drop video frames, so open streams off the capture thread. Host `reload` uses
  it when nothing else changed (extend `pipeline_settings`).
- Mix: gain in the sum with smooth change over one frame (no click), saturating. Mix exists when there are 2 or more
  channels, even if one is in it. Delay shifts the channel's timestamps.
- Files: track order and silent tracks exactly as in the spec, for replay clips and sessions. A track is left out
  only if its channel is off now and the clip holds no live sound of it.
- Levels: a per-channel peak that falls by itself, so several readers agree; computed from samples already in hand.
- Privacy keeps `voice` channels only. Notices are keyed per channel, with the channel's name in the text.
- Write `ClipInfo` for every saved clip and session; trash, restore and trim carry it along. Old marker files load.
- Tests: plan (each source, unsupported Windows, limits, profile overrides), mix gains and exclusion, live change
  without restart, order with a silent and an off channel, an 8-channel MP4 and session read back with 9 sound
  tracks, delay, old config and old marker file load. Bench: no drops with 8 synthetic channels at 1080p60; report
  CPU and memory for 3 and 8 channels.
- Keep Studio compiling (contracts and the one place that shows `audio_routes`), no new UI.

### V1. Voice chain (editor folder)

Files: new `naddle-core/src/voice.rs`, `naddle-core/Cargo.toml`.
- As in the spec and `RESEARCH-MIC.md` sections 2 and 3: gate attack 5 ms, hold 200 ms, release 150 ms, closes 6 dB below
  the open level; limiter ceiling -1 dB, release 60 ms, then a hard clamp. Level is judged on the louder side of
  the two channels. Suppression works in mono and writes the same sound to both sides. Any packet length must work,
  with no allocation per call after the first.
- `delay_samples` is the measured delay of the whole chain (test it with correlation, do not assume 480).
- `gate_for_floor`: loudest 20 ms RMS of the quiet recording, ignoring the top 5% of blocks, plus 8 dB, clamped.
- Tests: speech-like bursts pass and steady noise drops by at least 10 dB with suppression; gate opens, holds and
  closes without a step larger than a click limit; gain with limiter never exceeds -1 dB; chunk sizes 1 to 4096 give
  identical output; inactive settings change nothing. Report CPU: percent of one core for real time, release build.

### M1. Voice clean-up and Advanced options in the engine (engine folder, after C1 and V1)

- Run `VoiceChain` in the stream thread of `voice` channels, subtract its delay from the timestamp, and apply changed
  settings live without reopening the device.
- `naddle_windows::measure_noise(device: Option<&str>, voice: &VoiceSettings) -> Result<i8, CapabilityError>`: 3 s of
  the input through the chain with the gate off, then `gate_for_floor`. Memory only. (Do not run it; the lead will.)
- Settings with defaults as in the spec: `RecorderSettings.show_cursor: bool`, `rate_control: RateControl { Variable,
  Steady }`, `keyframe_seconds: u32`; `V3Config.storage_limit_gb: Option<u32>` (5..=100000).
- `naddle-core::clips_to_recycle(clips: &[ClipFile], newest: &Path, limit_bytes: u64) -> Vec<PathBuf>`: oldest first,
  never favorites, trash or the clip just saved. `naddle_windows::recycle(path)` uses `IFileOperation` with a progress
  sink whose `PreDeleteItem` aborts unless `TSF_DELETE_RECYCLE_IF_POSSIBLE` is set, so nothing is ever deleted for good.
  The Host runs this after a save, off the main loop; companion files follow. Say in a notice how many were moved.
- `naddle_windows::starts_with_windows() -> bool` and `set_starts_with_windows(host: &Path, on: bool)`, using the same
  Run value as `scripts/v3/install.ps1` (`Naddle V3`) and respecting Windows' own `StartupApproved` switch. Make the
  path of the registry key a parameter so that tests use a throwaway key under `HKCU\Software\NaddleTest-<pid>`, which
  is the one registry exception, and remove it again.
- A tray message when the phase becomes `Faulted` or `StoragePaused` by itself; once per occurrence.
- `scripts/check-anticheat.ps1` as in the spec, over `rust` and `studio/src-tauri`, with the only allowed `OpenProcess`
  access being `PROCESS_QUERY_LIMITED_INFORMATION`. Call it from `scripts/package-v3.ps1` before building.

### S1. Mixer and channel settings (Studio folder, beside C1)

- Settings gets tabs General, Sound, Advanced (Advanced is filled by S2; hide it until then). Split the page into one file
  per tab. Unsaved edits survive changing tabs.
- Sound: choose Automatic (today's controls) or "My own channels". The list: name, source (game, programs, output
  device, input device), "This is my microphone", move up and down, remove, add; a note with the resulting track order.
- `suggestChannels(devices)`: pure and tested. Sonar (Gaming, Chat, Media, Aux outputs, Microphone input), Voicemeeter
  (its Input, AUX Input, VAIO3 Input outputs), Wave Link. The offer names what it found. Otherwise start from Game,
  Voice chat (programs), Microphone. Never match the Sonar "Microphone" output device.
- Mixer on the Replay page as in the spec, for both modes: in Automatic it shows levels only. Changes save at once
  (debounced 250 ms) through the existing settings command. Levels poll at 10 Hz only while the page is visible and
  something is recording, through a light command `channel_levels` that only asks the Host for its status.
- `estimateMb` counts channels the way `naddle-core` does. Demo data for `npm run dev`. Tests for the pure parts and for
  saving a toggle.

### S2. Advanced tab (Studio folder, after S1; needs M1's contracts)

- Everything in spec section 3, grouped as Microphone, Sync, Recording, Storage, Windows. "Measure my room" with a 3-second
  countdown, and the note about Sonar, NVIDIA Broadcast and Krisp. Commands `measure_noise`, `get_autostart`,
  `set_autostart`. Simple words, the technical name in the note.

### E1. Editor engine: details, previews, full quality copy (editor folder, after V1 and C1 are merged there)

- `naddle-core/src/edit.rs`: request validation (ranges sorted, inside the clip, at least 0.1 s, not overlapping),
  alignment to keyframes (parts that meet after alignment are joined, so nothing plays twice), moving markers.
- `naddle-windows/src/edit/`: `details.rs`, `preview.rs`, `sound.rs` (decode, volume, mix, clean, encode), `copy.rs`.
  `trim.rs` is folded in and removed, with its tests kept as tests of `export_edit`.
- `Copy`: several ranges, no re-encoding of video, all sound re-made and sample-exact against the kept video; a request
  that changes no sound and keeps one range still copies the sound packets. A source without a mix track (one channel)
  stays without one. Writes to `.partial` and renames. Cancel or failure leaves no file.
- Long files: memory stays bounded (no whole decoded track in memory); sessions are fragmented MP4 and must work.
- Tests with generated clips: tones per track prove order, volume, in_mix, mute, clean-up; clicks in picture and sound prove
  sync within 20 ms after three cuts; cancel; old clip without info; HEVC source if the PC can make one.

### E2. Editor page (Studio folder, after S2; needs E1's contracts)

- Commands `clip_details`, `track_preview`, `export_edit` (progress through a Tauri `Channel`), `cancel_edit`. Preview files go to
  `%LOCALAPPDATA%\Naddle\v3\edit`, which Studio empties when the editor closes and at start, and which joins the asset scope.
- `Editor.tsx` plus small files: `timeline.ts` (pure: split, remove, undo, next kept time, aligned starts) with tests,
  `preview.ts` (muted video, one audio element per track into Web Audio gains, kept in sync within 40 ms, removed parts
  skipped), `Waveform.tsx` (canvas). Keys: Space, S split, Delete remove, Ctrl+Z, arrows. Markers are shown.
- Replaces the Trim box in the Library. Leaving with unsaved edits asks first. Audio elements load one after another, so a
  long session opens at once.

### E3. Sharing export (editor folder, after E1)

- `edit/share.rs`: decode with the source reader on the GPU, scale and crop with the existing video processor, encode with
  the existing hardware encoder, fall back to the processor encoder. Exact cuts, mix only, H.264, never scaled up, even sizes,
  frame rate of the source but at most 60.
- `naddle-core`: `share_quality(seconds, width, height, fps, max_megabytes) -> ShareQuality { bits_per_second, height }`,
  lowering the height when the bits would be too few. If the file is still over the limit, encode again with a lower rate,
  at most 3 times, then fail with a clear message. 1 MB is 1,000,000 bytes for the limit, which is safe for both meanings.
- Tests: size limit held for a hard (noise) and an easy clip, shapes and sizes, exact cut within one frame, sync within
  20 ms, cancel. Report speed for a 60 s 1080p60 and 4K60 generated clip.

### L. Lead

Review each diff, merge, run all checks, then: bench against the baseline; tone tests through the owner's virtual cable and
real Studio only with their go-ahead; package; docs (`HANDOFF`, `VALIDATION`, `PERFORMANCE`, `DEVELOPMENT`). Ask before
updating the installed copy, pushing or releasing.
