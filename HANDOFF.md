# Naddle V2 handoff

## Where to work

- Repository worktree: `H:\vscode\_archive\naddle-v2-recorder-core`
- Branch: `feat/naddle-v2-recorder-core`
- Base source repository: `H:\vscode\_archive\naddle`
- Do not overwrite the base repository's user-owned uncommitted change in
  `apps/recorder-host/main.cpp`.
- Status: pre-alpha engine development, not yet a usable recorder. Automated
  completion work does not replace real-machine hardware validation.

## Approved product decisions

- Windows-only V2 C++ recorder; V3 is a later clean Rust Windows successor.
- Lite is default: short replay, hardware encoding preferred, explicit CPU
  encoding available.
- Auto Game records eligible foreground apps. Explicit Window/Display choices
  override Auto Game exclusions.
- When Auto Game loses focus, default behavior is black video and microphone
  only; system/game and voice-chat audio must not leak. Advanced alternatives:
  pause everything or continue capture.
- One always-on Recorder Host; Studio opens on demand and must unload when
  minimized or closed.
- Voice Clips are opt-in, local-only, custom phrase, one action: save default
  replay length. This remains a future listener design; only the local capability
  gate is implemented, and Studio cannot enable listening.

## Implemented and committed

### Recorder core

- V2 settings/policy persistence: `f9969b0`.
- Auto Game policy and exclusions: `f436933`.
- Marker hotkeys, sharing the existing replay buffer: `78b6012`.
- Capture control types/timeline: `14e43e3`, `01cca56`.
- Explicit window/display targets, health, and target-loss shutdown: `fe3ef75`,
  `b7da89a`.
- Privacy implementation: black GPU frames, mic-only masking, pause timeline,
  and conservative packet rejection at every privacy boundary:
  `8a1e7e5`, `d43863f`, `ef2a123`.

### Host and Studio

- Host resolves explicit/display/Auto Game targets just before start: `cb5114c`.
- Host arms after an eligible game appears: `9b6951a`.
- Host maps Auto Game focus policy to recorder privacy modes: `90ef682`.
- Sanitized local health states: `46207fb`.
- Studio (current desktop executable) now exits on minimize/close: `1e5ae94`.
- Idle resource gate: `321df54` (`scripts/doctor.ps1 -Configuration Release -RecorderCore`).
- Recorder Host owns the tray; Studio opens on demand and exits on minimize/close.
- Studio Settings → Profiles manages persisted per-game profiles: add, edit,
  remove, copy saved global settings into an independent snapshot, validate,
  atomically save, and request Host reload: `2e41129`.
- Voice Clip capability gate: `d2880be`. It reads installed local Windows
  desktop speech engine/language metadata only. It does not access a microphone,
  create a recognizer/listener, save audio/transcripts, access the network, or
  download components. Available metadata does not validate recognition.

### Updates and storage

- Studio's normal user-initiated update flow uses GitHub Releases. Clicking
  Check GitHub Releases (or explicitly invoking updater `--check`) authorizes
  metadata retrieval; download, install/downgrade, and rollback each require a
  separate Studio confirmation dialog (or updater `--confirm` argument).
  The updater makes HTTPS requests only when explicitly invoked; standalone
  `--download` accepts any HTTPS URL. Capture, clips, and settings stay local;
  there are no uploads, telemetry, or accounts. Packages are unsigned, with no
  cryptographic signature verification or auto-update.
- Copied-install updater fixture coverage: `8b5571e`. Unconfirmed operations and
  invalid fixture roots fail without changing bytes; confirmed install snapshots
  and replaces only the five approved binaries, and rollback restores them.
  Fixtures verify clips/settings remain unchanged. Recorder stop/start is a
  no-op in the test variant, so this does not validate live process transitions.
- Default data lives under `Videos\Naddle`; users can select another absolute
  clip root, with clips saved in per-game folders. Updates do not replace or
  delete configured clips or settings.
- Storage pressure pauses all capture below the configured free-space reserve
  and resumes when the reserve is restored, respecting manual pause. An unknown
  free-space reading leaves the current state unchanged. This does not delete
  saved clips or enforce the separate library budget by automatic cleanup.

## Verification already performed

- Tasks 1 and 2 each completed a full Release build and Release CTest: 41/41,
  as recorded in their reports below.
- Task 3 completed a full Debug build and Debug CTest: 42/42, plus focused
  capability and portable-fallback checks, as recorded in its report below.
- These totals describe those task runs, not a fresh Release run after Task 3.
- Native profile-editor clicks, live Host reload, Voice Clip Settings layout,
  and real updater process stop/start remain unverified by these task runs.
- Reports: `.superpowers/sdd/2026-11-10-v2-completion/task-{1,2,3}-report.md`.

## Live run, 2026-11-25/26

See `docs/VALIDATION_2026-11-25.md`. Live runs found that profile switching stopped replay and
that clip saving failed; both are fixed and rerun. Recovery, privacy, pause and storage checks were also run live.
The base checkout's uncommitted `main.cpp` change is superseded by `ba720c5`.

## Remaining V2 work

1. Run the authorized multi-GPU/CPU hardware and sleep/resume checklist before
   treating the pre-alpha recorder as broadly usable.
2. Validate native Studio interactions and real update/install/uninstall flows
   in an authorized test environment; fixture success is not hardware validation.
3. Voice Clip listening is not implemented. A future local listener requires
   separate consent and microphone/phrase lifecycle design.
4. Paid code signing and SmartScreen reputation are intentionally out of scope;
   packages remain unsigned.

## Key design and plan files

- `docs/superpowers/specs/2026-11-03-v2-lightweight-recorder-design.md`
- `docs/superpowers/specs/2026-11-03-v2-capture-control-engine-design.md`
- `docs/superpowers/specs/2026-11-03-v3-rust-successor-design.md`
- `docs/superpowers/plans/2026-11-03-v2-lightweight-recorder-core.md`
- `docs/superpowers/plans/2026-11-03-v2-capture-control-engine.md`

## Suggested next command

```powershell
cd H:\vscode\_archive\naddle-v2-recorder-core
cmake --build --preset windows-release
ctest --preset windows-release --output-on-failure
```
