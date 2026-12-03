# Naddle handoff (2026-12-02)

Read this first, then `VALIDATION.md` (what is tested) and `RESEARCH-FEATURES.md` (gaps, risks,
build order, open questions).

## Goal

The owner wants V3 to replace Medal and NVIDIA's Instant Replay: reliable, light on RAM, CPU and
GPU, separate audio tracks, and a real Studio app.

## Where things are

All under `H:\vscode\_archive\`:

| Folder | What | State |
|---|---|---|
| `naddle-v3-rust-rewrite` | V3: `rust/` host, `studio/` Tauri + React. Branch `feat/naddle-v3` | pushed at `6b52e1e`; newer work uncommitted |
| `naddle-v2-recorder-core` | V2, C++. PR 28 open | `6c2e1f0` |
| `naddle` | base checkout | has an uncommitted `apps/recorder-host/main.cpp`; leave it alone |

GitHub `masternazz/naddle` is private. Pre-releases: v0.1.0-alpha.1/2 (V2), v0.3.0-alpha.1/2/3 (V3).
alpha.3 has the installer zip; its CI passed.

## Work in progress (uncommitted)

The owner approved this order: **four bug fixes, then custom hotkeys, mic/output device choice,
separate game and voice audio.**

The four fixes are written:

1. A reused window handle is no longer captured: `window_owner` plus `check_owner` in
   `windows_capture.rs`.
2. Hotkey and tray actions run in a `JoinSet`, so a save no longer blocks the main loop (`app.rs`).
3. A failed capture shows "Capture failed: ..." and is retried, instead of "The game closed"
   (`CapturePort::failure`, `broke` in `lifecycle.rs`).
4. `HostStatus.paused` carries the user's choice, so tray and Studio Pause cannot get stuck.

**Not verified yet.** `tsc` and the 8 Studio tests passed. Rust did not compile on the first try
(missing `failure` in `self_test.rs`; since added). The rerun was stopped by the owner, so Rust
lint, tests, release build and self-test still need to run:

```
cd rust; cargo fmt; cargo clippy --workspace --all-targets -- -D warnings; cargo test --workspace
cargo build --release --workspace; target\release\naddle-host.exe --self-test
cd ..\studio; npx tsc --noEmit; npx vitest run; cd src-tauri; cargo clippy --all-targets -- -D warnings
```

No new tests cover fixes 1 and 2. Commit after they pass; push only when asked.
`docs/v3/RESEARCH-FEATURES.md` is also uncommitted. Its findings were not independently checked.

## Also still open

- Never measured: CPU, GPU and game FPS cost. The owner asked how long a comparison against NVIDIA
  would take (estimate 30 to 45 minutes, off the PC; PresentMon download needs permission).
- Not run: see `VALIDATION.md` "Not run".
- V2 desktop window pass (Phase 5 of `docs/superpowers/plans/2026-11-27-v3-bugfix-and-vm-test.md`).
- Open product questions: end of `RESEARCH-FEATURES.md`.

## Build, package, test

- Studio must be built with `npx tauri build --no-bundle` (plain cargo loads the dev URL).
- Installer: `scripts\package-v3.ps1` writes `out\package\Naddle-V3-0.3.0.zip`. Both builds link the
  C runtime statically.
- VM: Proxmox 159 `naddle-test` on the host (`qm start 159`, user `naddle`, last at test-machine,
  key `~/.ssh/test_key`). No GPU. `scripts/vm/` has the capture and install tests.
  It is stopped.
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
