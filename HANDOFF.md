# Naddle V2 handoff

## Where to work

- Repository worktree: `H:\vscode\_archive\naddle-v2-recorder-core`
- Branch: `feat/naddle-v2-recorder-core`
- Base source repository: `H:\vscode\_archive\naddle`
- Do not overwrite the base repository's user-owned uncommitted change in
  `apps/recorder-host/main.cpp`.
- This worktree is clean at handoff.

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
  replay length. It is not implemented yet.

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

## Verification already performed

- Full Release build succeeded.
- Full CTest suite succeeded: 37/37.
- Idle resource gate succeeded on this PC: 9.7 MB working set and 0.031 CPU
  seconds over its short sample.

## Remaining V2 work

1. Add copied-install update, downgrade, and rollback integration tests using
   fixture directories only.
2. Finish Studio editing for persisted per-game profiles.
3. Add the Voice Clip local-capability spike; listening remains unimplemented.
4. Run the authorized multi-GPU/CPU hardware and sleep/resume checklist before
   treating the pre-alpha recorder as broadly usable.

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
