# Naddle

[![Windows build](https://github.com/masternazz/naddle/actions/workflows/windows-build.yml/badge.svg)](https://github.com/masternazz/naddle/actions/workflows/windows-build.yml)

Naddle is a Windows-first instant replay and game-clipping application. Its
goal is to combine a simple Medal-style workflow with configurable capture,
GPU-vendor independence, and editable multi-track audio.

> Status: pre-alpha engine development, not yet a usable recorder. The native
> foundation, desktop/tray controller, secure IPC, settings/profiles/hotkeys,
> replay lifecycle, and durable clip catalog build and test. Live diagnostics
> acquire Windows Graphics Capture frames, measure WASAPI timing, and produce a
> validated hardware-only H.264 elementary stream on supported GPUs.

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

## Implemented foundation

The repository now includes:

- Windows project and build pipeline
- GPU and encoder capability detection
- Display/window capture proof of concept
- Real GPU-backed H.264 sample encoding when supported, with no silent software fallback
- Rolling replay-buffer experiment
- Persistent configurable global replay hotkeys
- Basic system-audio and microphone plumbing
- Recorder Host-owned tray controls, on-demand Studio, and secure per-user named-pipe commands
- Atomic settings and clip-catalog recovery
- Sanitized diagnostic logging
- User-selected clip roots with per-game clip folders
- Persisted per-game profiles managed through Studio Settings → Profiles
- Storage-pressure pause/resume at the configured free-space reserve, respecting manual pause
- Explicit GitHub Release checks, downloads, install/downgrade confirmation, and rollback snapshots
- Copied-install updater fixture tests that preserve clips/settings and restore approved binaries
- Read-only local Voice Clip capability gate in Studio Settings

It will not yet be a production-ready Medal replacement. Broad hardware
validation, game-event auto-clipping, cloud sharing, and Voice Clip listening
remain later milestones. Voice Clip listening is not implemented: the capability
check reads installed local Windows desktop speech engine/language metadata only.
It does not access a microphone, create a recognizer/listener, save audio or
transcripts, access the network, or download components. Available metadata does
not validate recognition.

Packages are unsigned, with no cryptographic signature verification or auto-update.
Studio's normal user-initiated update flow uses GitHub Releases. Clicking
Check GitHub Releases (or explicitly invoking updater `--check`) authorizes
metadata retrieval. Download, install/downgrade, and rollback each require a
separate Studio confirmation dialog (or updater `--confirm` argument).
The updater makes HTTPS requests only when explicitly invoked; standalone
`--download` accepts any HTTPS URL. Capture, clips, and settings remain local,
with no uploads, telemetry, or accounts.

Default data lives under `Videos\Naddle`, with clips under `clips\`; users can
select another absolute clip root. Updates do not replace or delete configured
clips or settings. Low free space pauses capture and restoration of the reserve
resumes it unless manually paused; an unavailable free-space reading leaves the
state unchanged. Storage pressure does not automatically delete saved clips or
enforce the separate library budget.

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
./out/build/windows-release/apps/encode-sample-doctor/Release/naddle-encode-sample-doctor.exe
./out/build/windows-release/apps/desktop/Release/naddle-desktop.exe --diagnostic
```

The diagnostics enumerate DXGI adapters and capture targets, Media Foundation
H.264/HEVC/AV1 encoders, and Windows audio endpoints. The H.264 sample diagnostic
generates synthetic GPU frames, validates the temporary elementary stream, and
removes it. Captured private frames currently produce metadata only, and the
audio diagnostic always discards raw samples.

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

Recorder Host owns capture and tray controls. Studio opens on demand and exits
on minimize or close, leaving the Host and replay buffer running.

## Repository layout

```text
apps/doctor/         Hardware capability diagnostic
apps/audio-doctor/   WASAPI endpoint and timing diagnostic
apps/capture-doctor/ Display/window and frame diagnostic
apps/desktop/        Native desktop/tray recorder controller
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
