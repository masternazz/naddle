# Day-one implementation plan

The day-one goal is a measurable capture foundation, not a visually complete
application.

## Completed foundation

- [x] Private GitHub repository and collaborator workflow
- [x] Product scope, v1 specification, architecture, and roadmap
- [x] C++20/CMake Windows project
- [x] MSVC warning policy and Debug/Release presets
- [x] GPU, Media Foundation encoder, and audio-endpoint capability report
- [x] Basic unit-test target
- [x] Windows continuous-integration workflow

## Next implementation slice

- [ ] Enumerate capturable displays and top-level windows
- [ ] Create a D3D11 device on the selected physical adapter
- [ ] Acquire Windows Graphics Capture permission and the selected target
- [ ] Deliver timestamped frames to a bounded in-process queue
- [ ] Report resolution, color format, frame cadence, and dropped-frame count
- [ ] Stop and restart cleanly when the target closes or changes size

## Parallel audio slice

- [ ] Enumerate friendly names and stable IDs for render and capture devices
- [ ] Capture the default output with WASAPI loopback
- [ ] Capture one selected microphone
- [ ] Timestamp both streams against a shared monotonic clock
- [ ] Report sample rate, channel layout, discontinuities, and clock drift

## Day-one exit criteria

The work is successful when a developer can clone the repository, run the build
script, select a window or display in a diagnostic program, observe stable frame
and audio timing for ten minutes, and stop without a crash or leaked capture
session.

Encoding, muxing, the persistent replay ring, and a polished interface follow
this diagnostic milestone. Treating them as separate steps makes timing bugs
observable before compressed files obscure their source.

## Work rules

- Use feature branches and pull requests.
- Keep capture, audio, timing, and storage changes separable.
- Include hardware and Windows version in every manual-test report.
- Never upload real private recordings as test fixtures.
- Record unexpected API behavior in an issue instead of adding silent fallback.
