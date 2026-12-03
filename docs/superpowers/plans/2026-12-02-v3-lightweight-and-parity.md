# V3: lightweight engine and feature parity

**Done 2026-12-03** except testing with the owner (`docs/v3/VALIDATION.md`). Approved by the owner on 2026-12-02. Background and reasons: `docs/v3/RESEARCH-FEATURES.md` (risk
numbers below refer to its "Code risks" list). An agent reads only its own task, the rules, and the
files the task names.

## Decisions

- Buffer storage: **Auto** (RAM for short replays, disk for long ones or PCs with little memory), with
  an override. Disk and RAM both hold encoded packets only.
- The owner plays with Windows HDR on: HDR to SDR tone mapping is in wave 3.
- H.264 stays the default codec (it plays everywhere, including Discord); HEVC is a choice.
- Out of scope: accounts, uploads, injected overlay, webcam, AV1, event auto-clips, updater, signing.
- Must work on integrated graphics, old GPUs and no GPU. Never assume an encoder exists.

## Rules for every agent

- Work only in the folder you are given. No pushes, no branch switches, no downloads except crates
  already in `Cargo.lock`. Ask the lead before adding a dependency.
- Never capture the screen or audio, play sound, inject keys or take focus on this PC. Use unit tests,
  synthetic frames and `naddle-doctor bench`. Never touch `Videos\Naddle`, `%LOCALAPPDATA%\Naddle*`
  or `I:\Downloads\Naddle-0.1.0`.
- Match the code around you: small files, plain names, short comments that say why, a `SAFETY:`
  comment on each unsafe block. No speculative options, traits with one user, or wrapper layers.
- Non-trivial logic goes in `naddle-core` (pure, tested) when it can. Test behaviour, not wiring.
- New settings use `#[serde(default)]` so old `config.json` files load; schema version stays 1.
- Set `CARGO_BUILD_JOBS=8`. Before finishing run, and fix until clean:
  `cargo fmt --all`, `cargo clippy --workspace --all-targets -- -D warnings`, `cargo test --workspace`
  in `rust/`; and if Studio changed, `npx tsc --noEmit` and `npx vitest run` in `studio/`, and
  `cargo clippy --all-targets -- -D warnings` in `studio/src-tauri/`.
- Commit once, plain message, no AI attribution or co-author line.
- Reply in at most 15 lines: what changed, numbers measured, what you did not verify, open problems.

## Line A: engine (`rust/crates/naddle-windows`, in order)

**A1. Bench and GPU pipeline.**
- `naddle-doctor bench <seconds> [--size WxH] [--fps N] [--cpu|--amd|--nvidia]`: generated moving
  frames on the GPU through the real converter, encoder, replay buffer and MP4 writer, no capture and
  no audio device. Prints encoder name, adapter, frames encoded and dropped, process CPU seconds, peak
  private bytes and file size, then deletes the file. Must work in an SSH session with no display.
  Reuse `recorder::run` (a generated `SourceHandle`, not a second pipeline).
- Record a baseline with it before changing anything else.
- Replace the NV12 texture and views allocated per frame (`video.rs`) with a fixed ring that never hands
  out a texture the encoder still holds. Remove the full-size black texture.
- Replace the 1 ms poll in `recorder.rs` and the unneeded wakeups with waits (high-resolution waitable
  timer plus command wakeups). Pacing must stay exact.
- Create the device on the adapter that owns the captured monitor, and pick an encoder on that same
  adapter (risk 13). Fall back: same adapter hardware, then any hardware, then processor.
- Tag BT.709 limited range (risk 8). Use VBR with a peak cap where the encoder accepts it.

**A2. Output size and weak PCs.**
- `RecorderOptions.output_height: Option<u32>`: scale down on the GPU, keep the aspect ratio, even
  dimensions, never scale up.
- The processor encoder also scales and converts to NV12 on the GPU before readback, with the present
  scalar path as the fallback. Without an explicit choice it is capped at 1080p30.

**A3. Compressed audio in the buffer.**
- `naddle-core`: an assembler that puts each route's PCM on one 1024-sample grid, fills gaps and silent
  devices with silence once a short lateness limit passes, and makes the mixed track. Pure and tested.
- `naddle-windows`: live AAC-LC encoders (Media Foundation), one per route plus the mix. The buffer
  stores AAC packets; saving copies them into the MP4 without re-encoding. Remove the PCM paths that
  this replaces. Keep privacy rules exactly as they are. Correct for encoder delay: audio in a saved
  clip must line up with video to within 20 ms, proven by a test with a generated click.
- Use device events for WASAPI in place of the 10 ms sleep, where the device supports them.

**A4. Devices and per-program audio.**
- Open a chosen endpoint by ID; fall back to the default, with a notice, if it is gone; return when it
  comes back.
- Process loopback (`ActivateAudioInterfaceAsync`, Windows 10 build 20348+) for `Game` (the game's
  process tree) and `VoiceChat` (first running program from a list). Port the idea from V2
  (`..\naddle-v2-recorder-core\engine\src\audio_process_capture_windows.cpp`). On older Windows fall
  back to whole-output audio with a notice.
- With separate audio on, tracks are: mix (first), game, voice, microphone. Off: mix, system, microphone.
- Track names in the MP4 if Media Foundation allows it.

**A5. Disk buffer.** `ReplayBuffer` packets may live in one preallocated ring file (index in RAM, ranges
pinned while a clip is written, file opened delete-on-close in the Naddle data folder). Auto picks RAM when
the estimate is at most 512 MB and at most one eighth of installed memory, else disk. RAM is always
bounded by bytes (risk 5). If the disk write fails or falls behind, say so and keep recording in bounded RAM.

**A6. HEVC and HDR.** HEVC hardware encoding as a choice with fallback to H.264. On an HDR screen capture
half-float and tone map to SDR BT.709 in a shader, using the Windows SDR white level; switching HDR during
capture must not stop it. SDR screens keep the present path and cost.

**A7. Session recording.** Start/stop writing the same packets to a fragmented or crash-tolerant file
without a second encode. Works beside the replay buffer.

## Line B: app (`naddle-core` config, Host, Studio)

**B1. Settings and hotkeys.**
- `RecorderSettings`: `output_height: Option<u32>` (None, 1440, 1080, 720, 480), `codec` (`H264`,
  `Hevc`), `microphone_device: Option<String>`, `output_device: Option<String>`, `separate_audio: bool`
  (default true), `voice_programs: Vec<String>` (default Discord, TeamSpeak, Mumble, Vesktop executables),
  `buffer` (`Auto`, `Memory`, `Disk`). `V3Config`: `hotkeys`, `save_sound: bool` (default true).
  Validation for each. Settings whose engine part is not there yet are stored but not shown in Studio.
- Hotkeys: any key with Ctrl/Alt/Shift/Win, F-keys and a few safe keys alone; text form such as
  `Ctrl+Shift+F8`; parsed and tested in `naddle-core`. Actions: save N seconds, pause/resume, marker.
  Defaults stay Ctrl+Shift+F8/F9/F10. Applied live on settings reload. A key another program holds is
  reported in status and Studio. Studio: a press-the-keys recorder, add and remove.
- A window saved as a target keeps its executable, so after a restart a reused handle is refused (the rest of
  risk 2). Old values without one need choosing again.

**B2. Presets and first run.** Studio quality presets (Low 720p30 5 Mbps, Medium 1080p60 12, High
1440p60 20, Native) plus custom; "Recommended for this PC" from memory, adapter and encoder facts;
estimate of RAM or disk use beside the replay length. Auto Game ignores browsers and video players by
default (risk 12).

**B3. Device and audio settings** (after A4): pickers for microphone and output, separate-audio switch.

**B4. Library.** JPEG thumbnails made once by the Host after a save and lazily for older clips, in place
of one `<video>` per card; pause polling while hidden; copy clip to clipboard as a file (`CF_HDROP`);
save sound; risks 9, 10 and 11.

**B5. Markers** (after A3): hotkey adds a marker to the buffer; markers are evicted with their frames, saved
beside the clip, shown on the trim timeline.

**B6. Wave 3 settings** (after A5 to A7): buffer storage, codec, session record button and hotkey.

## Checks by the lead

After each wave: review the diff, merge the app branch, full checks, self-test, `bench` numbers against the
baseline. Then the AI box (Windows: RTX 5000, GTX 970, P400; owner approved the reboot), the Proxmox VM
(no GPU), and the AMD integrated graphics in the owner's PC by `bench --amd`. No Intel graphics is
available, so Quick Sync stays untested and must be said so.
