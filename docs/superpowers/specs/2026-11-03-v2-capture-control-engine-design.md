# Naddle v2 capture control engine design

## Purpose

This is the missing engine layer between the V2 Auto Game policy and the
Windows capture pipeline. It makes target selection and privacy behavior real
inside `ReplayRecorder`, rather than pretending that Recorder Host can alter a
running capture session it does not own.

It preserves the lightweight design: one capture source, one video encoder,
and at most the audio tracks the user enabled. No second replay buffer,
desktop compositor, recorder process, or permanent media service is added.

## User-visible rules

1. Auto Game starts a replay only for an eligible foreground application. An
   explicitly excluded executable is never selected.
2. Auto Game always retains the selected game target. If the foreground changes
   to an excluded or non-game application, Naddle does not retarget to it.
3. By default, loss of focus changes the replay to a black video frame while
   preserving microphone audio only. System/game and voice-chat tracks are
   muted for this interval, so desktop audio cannot leak into a saved clip.
4. Advanced settings can instead pause all capture, or continue capture. These
   choices affect Auto Game only. An explicitly selected window or display
   continues according to its target settings and never inherits Auto Game
   focus masking.
5. A lost or closed explicit target is a safe paused/error state. The host
   gives a tray notification; it must not fall back to primary-display capture.

## Recorder contract

`ReplayRecorderOptions` gains an immutable `CaptureSourceRequest` selected
before `start()`:

```cpp
enum class ReplayCaptureTargetKind : std::uint8_t { display, window };

struct ReplayCaptureTarget {
  ReplayCaptureTargetKind kind;
  std::string source_id;  // stable display ID or freshly enumerated window ID
};

enum class ReplayPrivacyMode : std::uint8_t {
  live,
  black_video_microphone_only,
  pause_all,
};
```

The target is resolved when the recorder opens its `FrameSource`. Displays use
their stable Windows source ID. Window IDs are session-lifetime values, so the
Host must re-enumerate and resolve a window immediately before it starts or
restarts the buffer. A missing target fails `start()` with a useful error and
never substitutes the primary display.

While running, Recorder Host sends a small thread-safe command:

```cpp
bool ReplayRecorder::set_privacy_mode(ReplayPrivacyMode mode);
```

The command is idempotent and returns false only after stop/fatal failure. It
does not recreate the encoder, capture target, replay segmenter, or audio
sessions. Profile or target changes remain explicit controlled buffer restarts.

`ReplayRecorderStats` gains the selected target kind/ID, current privacy mode,
and a capture-health value (`running`, `target_lost`, `capture_failed`,
`encoder_failed`, `stopped`). IPC exposes only those sanitized values.

## Frame and audio behavior

The existing `FrameSource` remains the sole Windows Graphics Capture source;
it already resolves display and window IDs. The recorder stops choosing the
primary display internally and passes the configured target to it.

The capture loop keeps its fixed output cadence:

| State | Video sent to encoder | Audio retained in replay |
|---|---|---|
| `live` | latest captured texture | enabled system, voice-chat, and microphone tracks |
| `black_video_microphone_only` | reusable opaque black GPU texture at the encode size | microphone track only |
| `pause_all` | no frames | no audio samples |

The black texture is allocated once on the encoder/capture D3D11 device after
the first source frame. It is cleared without CPU readback and is encoded at
the normal frame rate, so the replay timeline remains continuous. Audio rings
still drain and trim normally, but filter samples by the active privacy mode;
muted tracks must not be muxed if a clip crosses a privacy boundary.

In `pause_all`, replay time advances only when capture resumes. The current
partial segment is safely finalized/discarded at the boundary so clip files
cannot claim an audio/video duration that was never recorded. The status is
`paused`, not healthy active recording.

## Lifecycle and failure handling

- Target selection, profile changes, and explicit capture-mode changes restart
  the buffer in the Host's existing controlled restart path. Recorder itself
  owns opening and closing sources, encoder, and audio sessions.
- A Windows Graphics Capture failure or closed target stops the affected
  recorder safely, preserves any already-valid replay segments, sets health,
  and reports one actionable error. It never changes source to another display
  or app.
- In Auto Game, a game becoming foreground again requests `live`; it does not
  restart the buffer. The prior selected target remains in use.
- `stop()` remains the only operation that tears down capture, encoder, and
  audio. Transient privacy commands must be cheap enough for focus polling.

## Host mapping

`CapturePolicyDecision` maps to recorder commands as follows:

| Policy action | Host action |
|---|---|
| `arm` | enumerate/resolve the selected game's window target and start recorder |
| `keep_buffering` | leave recorder state unchanged |
| `mask_video` | `set_privacy_mode(black_video_microphone_only)` |
| `pause` | `set_privacy_mode(pause_all)` |
| `disarm` | orderly `stop()`; no implicit replacement target |

Explicit Window and Display modes bypass the Auto Game focus-policy mapper.
They use their configured capture target until the user changes it, stops
recording, or Windows reports that the target is gone.

## Test strategy

Pure tests cover target request validation and policy-to-command mapping.
Recorder tests use a fake frame source and fake audio rings to prove that each
privacy state sends the correct video/audio units and that live-to-black-to-live
does not recreate the encoder or segmenter. Windows integration tests verify
that a configured display/window source is passed to `FrameSource`, and that a
missing target never silently captures the primary display. A target-loss test
verifies safe stop, health state, and retained valid pre-failure segments.

## Non-goals

This layer does not implement the Studio UI, persistent thumbnails, game-event
highlighting, automatic encoder fallback, or Voice Clips. It deliberately does
not implement dynamic retargeting while a replay buffer is live; a target
change is a deliberate restart so privacy and clip labelling remain honest.
