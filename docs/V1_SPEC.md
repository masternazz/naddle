# ClipForge v1 specification

## Primary workflow

1. ClipForge starts with Windows and remains in the notification area.
2. It detects the active game and selects the matching capture profile.
3. Video and enabled audio sources continuously enter a rolling local buffer.
4. A global hotkey saves the configured amount of recent footage.
5. Recording continues while the clip is finalized in the background.
6. The clip appears in a local library for playback, trimming, mixing, and
   export.

## Capture settings

- Capture target: automatic game, selected window, or selected display
- Resolution: source, scaled preset, or validated custom width and height
- Frame rate: common presets or validated custom integer value
- Encoder: automatic, NVIDIA, AMD, Intel, or CPU
- Codec: H.264 initially; HEVC and AV1 when detected and tested
- Quality: simple quality levels plus advanced rate-control settings
- Clip duration: multiple hotkeys may save different durations
- Cursor, HDR handling, and overlay inclusion controls

Settings that exceed detected capabilities remain explainable: the interface
must state the limiting encoder or resource instead of silently reducing
quality.

## Audio model

- Track 1: combined compatibility mix
- Track 2: captured game
- Track 3: microphone
- Track 4: selected voice-chat application
- Track 5: selected music application
- Track 6: remaining system audio when enabled

Each source has a device/application selector, level meter, mute, gain, and
optional inclusion in the combined track. Track timestamps share the video
timeline and tolerate normal device-clock drift.

## File and buffer behavior

- Recording uses short disk-backed segments with frequent keyframes.
- Saving a clip retains referenced segments before cleanup can remove them.
- A crash-safe working container is preferred during capture.
- Compatible MP4 export/remux happens after capture, never on the real-time
  recording thread.
- Users configure a storage location, maximum temporary size, and maximum
  library size.
- Low disk space pauses capture with a visible notification rather than filling
  the system drive.

## Performance targets

- Target less than 5% average game-performance loss at 1080p60 on a suitable
  modern hardware encoder.
- Saving a clip must not stop the active capture session.
- Maintain audio/video synchronization within approximately 50 milliseconds.
- Avoid GPU-to-CPU frame copies in the primary hardware path.
- Keep UI crashes and restarts isolated from the recording service.

Targets are measured goals, not guarantees for every hardware configuration.

## Privacy and safety

- Local-only operation is the default.
- No account is required for capture or editing.
- Telemetry and diagnostic uploads require explicit consent.
- Logs must not contain recorded audio, video, keystrokes, or authentication
  secrets.
- Normal recording does not require administrator privileges.
- Anti-cheat-sensitive capture hooks are not introduced without a separate
  compatibility and security review.

## V1 non-goals

- Public social feed
- Cloud storage and transcoding
- Mobile applications
- Automatic highlights for every game
- Full nonlinear video editing
- Guaranteed operation above the physical limits of the selected encoder
