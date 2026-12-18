# Naddle

Windows-first instant replay / game-clipping app.

> **Status: alpha (0.10.1), usable, unsigned.** V3 is the current version: a Rust recorder in `rust/` and a
> Tauri/React desktop app in `studio/`. V2, the older C++ version, is still in `engine/` and `apps/`.
> Don't claim more than `docs/v3/VALIDATION.md` says was tested.

## V3 (Rust and Studio)

Read `docs/v3/HANDOFF.md` first, then `docs/v3/DEVELOPMENT.md` for commands, versions and packaging.

```powershell
cd rust
cargo fmt --check
cargo clippy --workspace --all-targets --locked -- -D warnings
cargo test --workspace --locked
cd ../studio
npm test
cd ..
./scripts/check-anticheat.ps1
```

`scripts/package-v3.ps1` builds both and writes the release zip. Never add injection, hooks, simulated input or
reading another process's memory, and never draw anything inside a game; `check-anticheat.ps1` fails on them. The
on-screen overlay is an ordinary window of the recorder and follows `docs/v3/OVERLAY.md`.

## V2 build (C++)

Prerequisites: 64-bit Windows 10/11, Visual Studio 2022 with **Desktop development with C++**
and the CMake components.

```powershell
./scripts/build.ps1
./scripts/doctor.ps1
```

CMake presets are `windows-debug` and `windows-release` (base: `windows-base`).
Build output lands under `out/build/windows-<config>/`.

## V2 diagnostics

The `apps/` tree is mostly focused `*-doctor` executables — that is the project's testing
strategy, not an afterthought. Each one probes a single subsystem in isolation:

```powershell
./scripts/doctor.ps1 -Configuration Release
./out/build/windows-release/apps/capture-doctor/Release/naddle-capture-doctor.exe --probe-first-display
./out/build/windows-release/apps/audio-doctor/Release/naddle-audio-doctor.exe --capture loopback --seconds 2
./out/build/windows-release/apps/encode-sample-doctor/Release/naddle-encode-sample-doctor.exe
./out/build/windows-release/apps/desktop/Release/naddle-desktop.exe --diagnostic
```

V3 has one doctor, `naddle-doctor`, with a subcommand for each subsystem.

When adding a subsystem, add its doctor. When debugging one, run its doctor before touching
the engine.

## Privacy invariant

The diagnostics are deliberately non-capturing: captured private frames produce **metadata
only**, and the audio diagnostic **always discards raw samples**. The H.264 sample diagnostic
generates synthetic frames, validates the temporary elementary stream, then removes it.

Do not change a doctor to persist real frames or audio to disk for debugging convenience.
If you need real captured data, gate it behind an explicit opt-in flag and write to a temp
path that the tool cleans up.

## Design constraints

- GPU-vendor independent: NVENC, AMF, Quick Sync, and a CPU fallback. Detect capability and
  fall back safely — never assume an encoder is present.
- Fully local: no account, and it works fully offline. The network is used only when the user presses Check for updates
  or Update now under Settings, Advanced, or Install on the Add-ons page. Never add automatic checks or prompts.
- Audio tracks stay isolated (game / mic / voice chat / music / system).
- Recording continues while a saved clip finalizes in the background.

CI on GitHub (`masternazz/naddle`): `v3-rust.yml` for `rust/`, `windows-build.yml` for V2.
