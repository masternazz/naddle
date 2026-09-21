# Naddle

Windows-first instant replay / game-clipping app. C++ with CMake presets, Visual Studio 2022.

> **Status: pre-alpha engine development — not a usable recorder yet.** The foundation builds
> and tests: native core, desktop/tray controller, secure IPC, settings/profiles/hotkeys,
> replay lifecycle, durable clip catalog. Live diagnostics acquire Windows Graphics Capture
> frames, measure WASAPI timing, and produce a validated hardware-only H.264 elementary stream
> on supported GPUs. Don't describe it as shipping software.

## Build

Prerequisites: 64-bit Windows 10/11, Visual Studio 2022 with **Desktop development with C++**
and the CMake components.

```powershell
./scripts/build.ps1
./scripts/doctor.ps1
```

CMake presets are `windows-debug` and `windows-release` (base: `windows-base`).
Build output lands under `out/build/windows-<config>/`.

## Diagnostics

The `apps/` tree is mostly focused `*-doctor` executables — that is the project's testing
strategy, not an afterthought. Each one probes a single subsystem in isolation:

```powershell
./scripts/doctor.ps1 -Configuration Release
./out/build/windows-release/apps/capture-doctor/Release/naddle-capture-doctor.exe --probe-first-display
./out/build/windows-release/apps/audio-doctor/Release/naddle-audio-doctor.exe --capture loopback --seconds 2
./out/build/windows-release/apps/encode-sample-doctor/Release/naddle-encode-sample-doctor.exe
./out/build/windows-release/apps/desktop/Release/naddle-desktop.exe --diagnostic
```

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
- Fully local: no account, no internet dependency.
- Audio tracks stay isolated (game / mic / voice chat / music / system).
- Recording continues while a saved clip finalizes in the background.

CI: `windows-build.yml` on GitHub (`masternazz/naddle`).
