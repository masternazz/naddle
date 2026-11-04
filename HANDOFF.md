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

## Important review/testing debt

1. Add a direct regression test for an audio packet spanning
   live -> black/pause -> live. The implementation conservatively rejects it,
   and an independent review approved the logic, but the precise packet-boundary
   test was not added.
2. The Host focus-policy wiring needs deterministic tests using fake foreground
   observations/targets. Current focused builds pass but its live Windows loop
   is not unit-testable yet.
3. Repeated focus polling currently enqueues idempotent privacy actions. Coalesce
   the last queued/applied privacy mode before final V2 shipping.
4. Tray ownership is still in `apps/desktop`, not Recorder Host. Move only
   essential tray controls into Host before declaring the Studio/Host split
   complete.

## Remaining V2 work

1. Complete Host-owned native tray: status, save clip, pause/resume, Lite/Full,
   quick audio/privacy toggles, open Studio, and non-stealing notifications.
2. Make desktop Studio strictly on-demand after tray ownership moves; retain
   settings/library/editor screens but no idle process.
3. Finish Basic/Advanced settings: profile, capture target, exclusions,
   encoder/CPU warning, audio/privacy/storage controls, per-game rules.
4. Voice Clip feasibility spike and implementation (local-only custom phrase,
   no audio/transcript retention, authenticated local save request).
5. Updater/rollback/downgrade and installer/first-run flow.
6. Storage-pressure pause/recovery, recoverable cleanup UI, and final end-to-end
   installer/host tests.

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
