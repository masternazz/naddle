# Naddle V2 capture-control engine implementation plan

> **For agentic workers:** use `subagent-driven-development` task-by-task.
> Tasks 1–3 of `2026-11-03-v2-lightweight-recorder-core.md` are complete.
> This plan replaces its blocked host-only Task 4.

**Goal:** Give `ReplayRecorder` a configurable Windows capture target and safe
live privacy controls, so Auto Game can black-frame while retaining microphone
audio without exposing desktop video or system audio.

**Architecture:** Keep one `FrameSource`, encoder, segmenter, and set of
optional audio sessions inside `ReplayRecorder`. A portable control model
decides frame/audio behavior and maps QPC timestamps into active replay time.
The Windows recorder applies it to GPU textures and PCM packets. Recorder Host
only resolves policy and sends lifecycle/privacy commands.

**Design:** `docs/superpowers/specs/2026-11-03-v2-capture-control-engine-design.md`

## Constraints

- A missing or closed configured target must never fall back to primary display.
- Black privacy means black video + microphone only; system/game and voice-chat
  audio is discarded.
- Privacy transitions create no extra encoder, capture source, replay buffer,
  or Recorder process.
- Explicit Window/Display capture bypasses Auto Game focus masking.
- Paused time creates neither a false clip duration nor a catch-up frame burst.

## Task 1: Define portable capture-control semantics

**Files:**

- Create `engine/include/naddle/recording/capture_control.hpp`
- Create `engine/src/recording_capture_control.cpp`
- Modify `engine/CMakeLists.txt` and `tests/CMakeLists.txt`
- Create `tests/recording_capture_control_tests.cpp`

**Interfaces:**

- `ReplayCaptureTarget { capture::FrameSourceTarget target; }`
- `ReplayPrivacyMode { live, black_video_microphone_only, pause_all }`
- `ReplayCaptureHealth { stopped, running, target_lost, capture_failed, encoder_failed }`
- `PrivacyOutputPlan` chooses live/black/no frame and permits microphone,
  system, and voice audio independently.
- `ReplayTimelineClock` maps QPC times to replay times while excluding pauses.

- [ ] Write failing tests for live, black, and pause plans; idempotent changes;
  and live → pause → live timestamps. Resuming must not encode historical
  frames or add paused duration to replay time.
- [ ] Build `naddle_recording_capture_control_tests`; confirm it fails because
  the target does not exist.
- [ ] Implement these pure types with no D3D/WASAPI dependencies. Validate an
  ID is nonempty. Synchronize the privacy mode for the recorder worker.
- [ ] Run focused CTest; commit `feat: define replay capture controls`.

## Task 2: Honor explicit targets and report recorder health

**Files:**

- Modify `engine/include/naddle/recording/replay_recorder.hpp`
- Modify `engine/src/recording_replay_recorder_windows.cpp`
- Modify `tests/recording_capture_control_tests.cpp`
- Modify `docs/RECORDER.md`

**Interfaces:**

- `ReplayRecorderOptions` accepts a `ReplayCaptureTarget` selected before
  `start()`.
- `ReplayRecorderStats` exposes selected target kind/ID, privacy mode, and
  coarse capture health.
- `ReplayRecorder::set_privacy_mode(ReplayPrivacyMode)` is safe while running
  and returns false once stopped or fatally failed.

- [ ] Add failing contract tests: target ID/kind is retained, an empty ID is
  rejected, status contains no process ID/window title/device path, and
  `FrameSourceState::TargetClosed` maps to `target_lost`.
- [ ] Build the focused target; confirm the new contract is absent.
- [ ] Replace primary-display selection in `open_capture()` with the requested
  target. Let `FrameSource` resolve it fresh; retain detailed failures locally
  but expose only health through stats. Poll frame-source state, stop safely on
  closed/device-lost/failed, and never choose another source.
- [ ] Run `naddle_recording_capture_control_tests` and
  `naddle_recording_encode_dimensions_tests`; commit
  `feat: configure replay capture targets`.

## Task 3: Apply black-frame, audio privacy, and true pause

**Files:**

- Modify `engine/src/recording_replay_recorder_windows.cpp`
- Modify `tests/recording_capture_control_tests.cpp`
- Modify `tests/media_audio_muxing_tests.cpp`
- Modify `docs/RECORDER.md`

**Implementation rules:**

- [ ] Add failing tests for live → black → live: black ticks choose the black
  texture, mic packets stay, system/voice packets are discarded, and old system
  audio cannot return after a privacy boundary.
- [ ] Add tests for live → pause → live: no packets are retained while paused,
  resumed timestamps are continuous replay time, and the encoder is not
  recreated. Add a muxing test for a clip that spans black privacy.
- [ ] Build focused tests and confirm the existing held-frame/all-audio behavior
  fails them.
- [ ] Allocate one opaque black D3D11 texture after the first source frame.
  Encode it at normal cadence only in black mode, with no CPU readback.
- [ ] Always drain all audio sessions. Discard denied packets while advancing
  source timing, so no stale WASAPI packet leaks across a privacy boundary.
  Use the shared timeline clock for both audio and video. Pause emits/retains
  neither and rebases on resume; it must not start/stop audio sessions.
- [ ] Run `naddle_recording_capture_control_tests` and
  `naddle_media_audio_muxing_tests`; commit
  `feat: protect replay privacy transitions`.

## Task 4: Replace blocked host-only wiring

**Files:**

- Modify `apps/recorder-host/main.cpp`
- Modify `apps/recorder-runtime-doctor/main.cpp`
- Modify `tests/game_capture_policy_tests.cpp`
- Modify `tests/runtime_dispatcher_tests.cpp`

**Mapping:** Auto Game `arm` resolves a fresh game-window target and starts a
recorder. `mask_video`/`pause` call `set_privacy_mode`; `keep_buffering` does
nothing; `disarm` stops orderly. Explicit targets bypass focus actions.

- [ ] Add failing doctor checks: only an eligible game creates a recorder;
  excluded/non-game foreground after arming yields black/mic-only state; an
  explicit target survives focus changes; a missing game target fails visibly.
- [ ] Confirm current Host lacks the needed seam.
- [ ] Extract one injectable foreground-observation seam from
  `profile_watch_loop()`. Production keeps the Windows watcher; the doctor uses
  fakes. Preserve controlled stop-then-start for profile/target changes and
  never create a second recorder pipeline.
- [ ] Build host and doctor, run policy/dispatcher tests, and execute Host
  `--self-test`; commit `feat: apply Auto Game capture privacy`.

## Task 5: Publish sanitized health and resource gate

**Files:**

- Modify `engine/include/naddle/service/protocol.hpp`
- Modify `engine/src/service_protocol.cpp`
- Modify `engine/include/naddle/runtime/command_dispatcher.hpp`
- Modify `engine/src/runtime_command_dispatcher.cpp`
- Modify `apps/recorder-host/main.cpp`, `scripts/doctor.ps1`, and `docs/ROADMAP.md`
- Modify `tests/service_protocol_tests.cpp` and `tests/runtime_dispatcher_tests.cpp`

- [ ] Add failing protocol tests for `idle`, `buffering`, `privacy_masking`,
  `storage_paused`, `cpu_fallback`, and `faulted`; reject raw target IDs,
  titles, paths, process IDs, and internal error text.
- [ ] Implement a versioned, negotiated coarse status. Map real recorder health
  and privacy into it only.
- [ ] Add `doctor.ps1 -RecorderCore`: when no host is running, start a uniquely
  identified idle host, sample working set/CPU and sanitized status, then stop
  only that process. Fail over 100 MB idle or 0.25 CPU-seconds without media.
- [ ] Run the full Release build and recorder doctor; commit
  `feat: report lightweight recorder health`.

## Final review

Tasks 1–3 establish capture behavior before Host controls it. Task 4 is the
repaired replacement for the blocked work. Task 5 follows only after real
recorder state exists, so IPC cannot report a fictional privacy state. Full
tests, host self-test, and idle resource gate are required before completion.
