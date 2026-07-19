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
- [x] Display and eligible top-level-window enumeration
- [x] Windows Graphics Capture/D3D11 frame metadata probe
- [x] Named WASAPI endpoints, loopback, and microphone timing probe
- [x] Thread-safe reference-counted replay segment metadata ring

## Next implementation slice

- [x] Enumerate capturable displays and top-level windows
- [x] Create a D3D11 device on the selected physical adapter
- [x] Acquire a Windows Graphics Capture session for a selected target
- [x] Deliver timestamped frame metadata to a bounded in-process queue
- [x] Report resolution, color format, frame cadence, and dropped-frame count
- [x] Stop cleanly and recreate the frame pool when content size changes

## Parallel audio slice

- [x] Enumerate friendly names and stable IDs for render and capture devices
- [x] Capture the default output with WASAPI loopback
- [x] Capture one selected microphone
- [x] Timestamp both streams against a shared monotonic clock
- [x] Report sample rate, channel layout, discontinuities, and clock drift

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
