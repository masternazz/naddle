# Naddle

[![Windows build](https://github.com/masternazz/naddle/actions/workflows/windows-build.yml/badge.svg)](https://github.com/masternazz/naddle/actions/workflows/windows-build.yml)

Naddle is a Windows-first instant replay and game-clipping application. Its
goal is to combine a simple Medal-style workflow with configurable capture,
GPU-vendor independence, and editable multi-track audio.

> Status: pre-alpha engine development. The native foundation builds and tests;
> live diagnostics enumerate capture/audio targets, acquire Windows Graphics
> Capture frames, measure WASAPI loopback/microphone timing, and exercise the
> replay segment lifecycle without persisting private audio.

## Product goals

- Capture games, windows, or displays in the background.
- Save the previous 15 seconds to several minutes with a global hotkey.
- Support NVIDIA NVENC, AMD AMF, Intel Quick Sync, and a CPU fallback.
- Allow custom resolution, frame rate, bitrate, codec, and clip duration.
- Keep game, microphone, voice chat, music, and system audio isolated.
- Store clips locally and work without an account or internet connection.
- Continue recording while a saved clip is finalized in the background.

"Any GPU, resolution, or FPS" means Naddle will expose custom settings,
detect the machine's capabilities, and fall back safely. Physical encoder,
memory, disk, and game-performance limits still apply.

## Day-one prototype

The first prototype is intentionally narrower than the complete product:

- Windows project and build pipeline
- GPU and encoder capability detection
- Display/window capture proof of concept
- H.264 hardware encoding when supported
- Rolling replay-buffer experiment
- Global save-clip hotkey
- Basic system-audio and microphone plumbing
- Diagnostic logging

It will not yet be a production-ready Medal replacement. The polished clip
library, editor, game-event auto-clipping, cloud sharing, installer, updater,
and broad hardware testing are later milestones.

## Build the current foundation

Prerequisites are 64-bit Windows 10/11 and Visual Studio 2022 with the
**Desktop development with C++** and CMake components.

```powershell
git clone https://github.com/masternazz/naddle.git
cd naddle
./scripts/build.ps1
./scripts/doctor.ps1
```

Run focused hardware diagnostics with:

```powershell
./scripts/doctor.ps1 -Configuration Release
./out/build/windows-release/apps/capture-doctor/Release/naddle-capture-doctor.exe --probe-first-display
./out/build/windows-release/apps/audio-doctor/Release/naddle-audio-doctor.exe --capture loopback --seconds 2
```

The diagnostics enumerate DXGI adapters and capture targets, Media Foundation
H.264/HEVC/AV1 encoders, and Windows audio endpoints. Captured frames currently
produce metadata only, and the audio diagnostic always discards raw samples.

## Planned architecture

```text
Game/window/display -> Direct3D capture -> video encoder --+
                                                           |
Game/app audio -------> WASAPI per-process capture --------+--> segment ring
Microphone -----------> WASAPI input capture --------------+       |
                                                                   | hotkey
                                                                   v
                                                         clip finalizer
                                                                   |
                                                       local clip library
```

The recording engine will run separately from the desktop interface so closing
or restarting the interface does not destroy the active replay buffer.

## Repository layout

```text
apps/doctor/         Hardware capability diagnostic
apps/audio-doctor/   WASAPI endpoint and timing diagnostic
apps/capture-doctor/ Display/window and frame diagnostic
apps/desktop/        Desktop UI (planned)
engine/              Native capture and recording engine
docs/                Product and engineering documentation
scripts/             Repeatable developer build and diagnostic commands
tests/               Automated engine tests
```

See the [full execution plan](docs/EXECUTION_PLAN.md),
[architecture](docs/ARCHITECTURE.md), [replay invariants](docs/REPLAY_BUFFER.md),
[dependency policy](docs/DEPENDENCIES.md), [roadmap](docs/ROADMAP.md), and
[v1 specification](docs/V1_SPEC.md) for the implementation sequence.

## Contributing

Development happens on short feature branches through pull requests. Run
`./scripts/build.ps1 -Configuration Release` before requesting review. See
[CONTRIBUTING.md](CONTRIBUTING.md) for the workflow and privacy requirements.

Current work is tracked in [GitHub Issues](https://github.com/masternazz/naddle/issues)
and grouped by the M0-M7 milestones.

## Supported platform

The first release targets 64-bit Windows 10 and Windows 11. Other operating
systems are not part of v1 because their capture and audio APIs require
separate implementations.

## License

No license has been selected yet. The repository is currently private while
the dependency and distribution strategy is evaluated.
