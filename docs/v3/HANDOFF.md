# Naddle handoff (2026-12-02)

Read this first, then `VALIDATION.md` (what is tested) and `RESEARCH-FEATURES.md` (gaps, risks,
build order, open questions).

## Goal

The owner wants V3 to replace Medal and NVIDIA's Instant Replay: reliable, light on RAM, CPU and
GPU, separate audio tracks, and a real Studio app.

## Plan

`docs/superpowers/plans/2026-12-02-v3-lightweight-and-parity.md` (approved by the owner): tasks A1-A7
(engine) and B1-B6 (app), the rules for agents, and the decisions. The lead dispatches helper
agents per task, reviews every diff, merges and verifies. Measured numbers: `docs/v3/PERFORMANCE.md`.

## Where things are (paused 2026-12-02, evening)

All under `H:scode\_archive\`. Nothing since `6b52e1e` is pushed.

| Folder | Branch | State |
|---|---|---|
| `naddle-v3-rust-rewrite` | `feat/naddle-v3` | A1-A3, B1, B2, B4 merged at `f9f4edd`, checks passed. **Uncommitted, unfinished A4** (devices, per-program audio): `audio_plan.rs`, `process_audio.rs`, edits in `audio.rs`, `recorder.rs`, `mp4.rs`, Host, doctor. Not known to compile. |
| `naddle-v3-app` | `feat/naddle-v3-app` | B3 (audio device settings) committed at `7ed2399`, **not reviewed or merged**. **Uncommitted, unfinished B5** (markers): `replay.rs`, `library.rs`, `recorder.rs`. |
| `naddle-v3-lead` | `lead/fixes` | Lead's fixes, committed, **not merged**: recording without a graphics driver works again (A1 broke it), missed frames are counted, fastest processor encoding. |
| `naddle-v2-recorder-core` | V2, C++, PR 28 open | `6c2e1f0` |
| `naddle` | base checkout | has an uncommitted `apps/recorder-host/main.cpp`; leave it alone |

GitHub `masternazz/naddle` is private. Pre-releases: v0.1.0-alpha.1/2 (V2), v0.3.0-alpha.1/2/3 (V3).

## Next steps

1. Finish A4 in `naddle-v3-rust-rewrite` and B5 in `naddle-v3-app` from the uncommitted edits (read the
   diff first). B5's remaining list: marker command and `add_marker`, sidecar JSON in `.markers`, companion
   files moved together on trash/restore, trim shifts markers, the hidden marker hotkey option back in
   Settings, ticks on the trim timeline.
2. Review B3, then merge `lead/fixes` and the app branch. Both A4 and B5 edit `recorder.rs`.
3. Without any graphics driver (VM 159, software renderer) 1080p30 reaches about half its frames, 720p30
   holds. Cap that case at 720p30. The processor time is about 27 s per 15 s whatever the size, so look for
   something other than the encoder; the generated test picture is also drawn on the processor there.
4. Wave 3: A5 disk buffer, A6 HEVC and HDR, A7 session recording, B6 settings.
5. Test on the AI box (below), the VM, and then a real game on the owner's PC with the owner present.

## Also still open

- Not tried on real hardware: real window capture with the new engine, focus privacy, real audio devices,
  hotkeys by real key press, the save sound, pasting a copied clip into Discord, the recommendation button.
- Game FPS cost was never measured (PresentMon download needs permission).
- Not run: see `VALIDATION.md` "Not run". It predates the new engine.
- Intel Quick Sync: no Intel graphics is available to test on.

## Build, package, test

- Studio must be built with `npx tauri build --no-bundle` (plain cargo loads the dev URL).
- Installer: `scripts\package-v3.ps1` writes `out\package\Naddle-V3-0.3.0.zip`. Both builds link the
  C runtime statically.
- VM: Proxmox 159 `naddle-test` on the host (`qm start 159`, user `naddle`, last at test-machine,
  key `~/.ssh/test_key`). No GPU. `scripts/vm/` has the capture and install tests.
  It is stopped.
- AI box `test-machine` (`private-notes/services/ai-box.md`): the owner approved **one** boot into Windows for
  tests (RTX 5000, GTX 970, P400; use `naddle-doctor bench`, which needs no display). its other service is down meanwhile;
  return to Debian and check its services. Not done yet. Smart App Control there may block unsigned programs;
  do not turn it off without asking.
- Studio without the app: `npm run dev` in `studio/` shows it with demo data.
- Desktop test scripts were in a session temp folder and may be gone. Recreate as needed: launch
  with throwaway `LOCALAPPDATA` and `USERPROFILE`; the Host window class is `NaddleV3HostWindow`
  (a hidden top-level window).

## Rules

- No AI attribution in commits, PRs or releases.
- Ask before pushing, merging, releasing or downloading.
- No capture, focus stealing, key injection or sound on the desktop PC without a go-ahead, and not
  while the owner is gaming. Do not click security prompts for the owner.
- Do not replace the installed V2 copy at `I:\Downloads\Naddle-0.1.0`, or touch real
  `Videos\Naddle` data in tests.
