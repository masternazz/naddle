# Architecture

## Design priorities

1. Do not interrupt the game when a clip is saved.
2. Keep video frames on the GPU through capture and encoding when possible.
3. Give every media sample a common monotonic timeline.
4. Isolate UI failures from the recorder and active replay buffer.
5. Detect unsupported configurations and explain them before recording.

## Process model

```text
Naddle Desktop
  settings, clip library, editor, tray UI
             |
        versioned IPC
             |
Naddle Recorder Service (per-user, not a privileged Windows service)
  capture coordinator
  video pipeline
  audio pipeline
  replay segment store
  clip finalizer
             |
       local files + SQLite
```

The recorder is a normal per-user background process. Calling it a service in
the codebase does not mean it runs as `LocalSystem` or requires administrator
privileges.

## Video path

The first safe capture path uses Windows Graphics Capture for displays and
windows. DXGI desktop duplication remains a fallback. A later game-specific
path may be considered only after anti-cheat and maintenance risks are reviewed.

Captured frames enter D3D11 textures and remain GPU-resident while they are
scaled, color-converted, and handed to the encoder. Encoder selection is based
on an explicit capability scan rather than GPU branding alone:

1. User-selected compatible hardware encoder
2. Primary-adapter hardware encoder
3. Other compatible hardware encoder
4. CPU encoder with a visible performance warning

H.264 is the compatibility default. HEVC and AV1 are optional when both encode
and playback/export requirements are satisfied.

## Audio path

WASAPI captures endpoint loopback, microphones, and supported per-process audio.
Every source is converted to the internal sample format and timestamped against
the shared recording clock. Drift correction happens gradually outside the
real-time callback.

The muxed output contains a compatibility mix plus isolated tracks. A source can
be excluded from the compatibility mix without being removed from its isolated
track.

## Replay storage

The recorder writes short crash-tolerant Matroska segments with predictable
keyframe boundaries. The segment store tracks an ordered timeline and reference
count for every segment.

Saving a clip creates a snapshot of segment references. Capture immediately
continues into new segments while the finalizer joins or remuxes the snapshot.
Cleanup can delete only expired segments with no active references.

RAM-only buffering is not the default because high-resolution, high-frame-rate
video can consume several gigabytes. A later hybrid mode may keep a small active
segment in memory and completed segments on a user-selected disk.

## Error model

Subsystems return structured errors containing an error code, user-facing
summary, technical detail, affected device, and whether retry is safe. Capture
must never silently change resolution, FPS, codec, or included audio tracks.

## Dependency policy

Each dependency needs a documented purpose, pinned version, license assessment,
update owner, and removal strategy. The open-source versus closed-source product
decision must be made before linking components whose licenses impose source
distribution requirements.
