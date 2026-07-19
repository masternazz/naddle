# Full application execution plan

This plan takes Naddle from the current native foundation to a private Windows
alpha. It deliberately finishes reliable local recording before editor, cloud,
or social work.

## Dependency graph

```text
M0 Foundation
  |-- M1 Video capture diagnostic --+
  |-- M2 Audio diagnostic ----------+--> M3 Encoding + replay prototype
                                            |
                                            v
                                  M4 Background recorder
                                   |                 |
                                   v                 v
                           M5 Desktop UI      M6 Library/editor
                                   \                 /
                                    +------v--------+
                                         M7 Alpha
```

M1 and M2 run in parallel. M5 can prototype visual structure while M4 is being
implemented, but it cannot own capture state. M6 begins only after M3 produces
stable media and metadata contracts.

## M0: foundation

Deliverables:

- Native C++20/CMake build with warnings-as-errors Release configuration
- Windows CI and diagnostic artifact
- Shared structured errors and sanitized logging
- Hardware encoder, GPU, and audio capability report
- Dependency and distribution boundary
- Contribution, security, review, and issue workflow

Exit gate: fresh checkout builds locally and in CI; diagnostics expose no
captured media or secrets; dependency additions require explicit review.

## M1: video capture diagnostic

Deliverables:

- Stable display and top-level-window target IDs
- D3D11 device creation on the selected adapter
- Windows Graphics Capture display/window sessions
- Timestamped bounded frame queue
- Size/color/cadence/dropped-frame metrics
- Safe target-close, resize, device-loss, and stop behavior

Exit gate: a selected target runs for 30 minutes with bounded memory, stable
frame timestamps, and no leaked session. Encoding is intentionally outside this
gate.

## M2: audio diagnostic

Deliverables:

- Stable named render/capture endpoint model and device notifications
- WASAPI endpoint loopback and selected microphone capture
- Per-process capture experiment for game/voice/music isolation
- Shared monotonic recording clock and drift measurement
- Bounded packet queues, discontinuity metrics, and clean restart

Exit gate: output and microphone packets stay synchronized for 30 minutes;
device disconnect/default change produces an actionable state; raw audio is not
persisted by the diagnostic.

## M3: encoding and replay prototype

Deliverables:

- Explicit adapter/codec/format negotiation
- GPU-resident H.264 hardware path with HEVC/AV1 capability gates
- CPU fallback contract and performance warning
- Combined compatibility mix plus isolated audio tracks
- Crash-tolerant short Matroska segments and timeline manifest
- Reference-counted disk-backed replay ring
- Overlapping hotkey snapshots and asynchronous finalization
- Free-space reserve, age/size retention, and crash recovery

Exit gate: repeated overlapping saves never stop capture; saved media is
playable and synchronized; cleanup cannot delete writing or referenced segments;
unsupported settings are never silently substituted.

## M4: background recorder

Deliverables:

- Non-privileged per-user recorder process
- Versioned authenticated local IPC contract
- Atomic versioned settings and per-game profiles
- Global multi-duration replay hotkeys
- Foreground game/target switching with safe fallbacks
- Recorder lifecycle, sleep/resume, storage, and failure notifications

Exit gate: the recorder survives UI restarts, game changes, audio-device changes,
and sleep/resume while preserving clear state and bounded shutdown.

## M5: desktop experience

Deliverables:

- Accessible WinUI 3 desktop and tray shell
- First-run hardware test and recommended conservative profile
- Live recorder, target, timing, storage, and last-clip status
- Capability-aware advanced video/audio/storage settings
- Per-game profile management
- Actionable error and recovery views

Exit gate: a new user can install, configure, start buffering, save a clip, and
understand any failure without editing files or opening a console.

## M6: clip library and editor

Deliverables:

- Reconciled SQLite clip catalog with schema migrations
- Thumbnails, search, tags, favorites, and recoverable deletion
- Playback with isolated-track mute/solo/volume
- Non-destructive trim and mix metadata
- MP4 remux/export with cancellation and safe temporary files

Exit gate: users can find, inspect, trim, mix, export, and recover clips fully
offline while original media remains unchanged.

## M7: private alpha

Deliverables:

- GPU/game/display/audio compatibility matrix and automated soak tests
- Performance budgets for frame loss, A/V drift, memory, disk, and game impact
- Inspectable sanitized diagnostic bundle and opt-in crash reporting
- Signed per-user installer and verified rollback-capable updates
- Privacy statement, data controls, release notes, and known limitations

Exit gate: private testers can install, update, record, edit, export, diagnose,
and uninstall without data loss across the supported matrix.

## Parallel agent workflow

Work runs in integration batches:

1. Assign agents non-overlapping subsystem files and explicit acceptance tests.
2. Keep shared build files owned by the integration lane to prevent conflicts.
3. Format, review, and build every returned lane locally with warnings as errors.
4. Run deterministic tests before hardware diagnostics.
5. Commit one coherent integration batch and require a green cloud build.
6. Reassign completed agents to the next unblocked milestone.

No agent may silently weaken an invariant, add an unreviewed dependency, upload
captured data, or bypass a failing test to move a milestone forward.

## V1 boundary

The private alpha is the v1 engineering target. Automatic game-event highlights,
web uploads, share links, accounts, device sync, public feeds, reactions, mobile
apps, and macOS/Linux capture engines are post-alpha products. They do not block
a high-quality local Windows recorder.
