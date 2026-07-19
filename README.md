# ClipForge

ClipForge is a Windows-first instant replay and game-clipping application. Its
goal is to combine a simple Medal-style workflow with configurable capture,
GPU-vendor independence, and editable multi-track audio.

> Status: planning and capture-engine prototype.

## Product goals

- Capture games, windows, or displays in the background.
- Save the previous 15 seconds to several minutes with a global hotkey.
- Support NVIDIA NVENC, AMD AMF, Intel Quick Sync, and a CPU fallback.
- Allow custom resolution, frame rate, bitrate, codec, and clip duration.
- Keep game, microphone, voice chat, music, and system audio isolated.
- Store clips locally and work without an account or internet connection.
- Continue recording while a saved clip is finalized in the background.

"Any GPU, resolution, or FPS" means ClipForge will expose custom settings,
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
apps/desktop/       Desktop UI (planned)
engine/             Native capture and recording service (planned)
docs/               Product and engineering documentation
tests/              Automated and hardware test tools (planned)
```

See [the roadmap](docs/ROADMAP.md) and [the v1 specification](docs/V1_SPEC.md)
for the planned implementation sequence.

## Supported platform

The first release targets 64-bit Windows 10 and Windows 11. Other operating
systems are not part of v1 because their capture and audio APIs require
separate implementations.

## License

No license has been selected yet. The repository is currently private while
the dependency and distribution strategy is evaluated.
