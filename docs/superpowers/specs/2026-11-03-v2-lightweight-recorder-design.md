# Naddle v2 lightweight recorder design

## Purpose

Naddle v2 is a Windows instant-replay recorder that retains the local,
power-user capability of the current project without behaving like a large
always-on application. It uses a small recorder host for the work that must
remain active and launches the rich application only on demand.

The product must feel comparable to a lightweight Medal-style instant-replay
workflow: it starts with Windows, detects the active game, retains a short
replay buffer, and saves a clip from a hotkey. It remains completely local and
does not require an account or network connection.

## Product shape

Naddle ships as one install with two independently selectable recording
profiles and an on-demand Studio application.

### Recorder profiles

**Lite** is the default. Its initial preset is a 30-second, 1080p60 replay
buffer with game/system audio and microphone audio. It prefers hardware
encoding but supports CPU-only computers through a conservative CPU preset.
The UI must make the higher system-use trade-off visible before or while CPU
encoding is in use.

**Full** exposes richer defaults and optional processing appropriate for more
capable computers. Both profiles retain a Basic and an Advanced settings view:
Advanced settings expose explicit target, resolution, frame rate, bitrate,
codec, encoder, audio, disk, and privacy controls. Naddle never silently
substitutes an encoder or quality level.

Changing profiles takes effect immediately. The Recorder Host completes the
current segment, restarts the replay buffer with the selected settings, and
reports the new state. It does not require restarting Studio or Windows.

### Recorder Host

The Recorder Host starts with Windows and remains the only always-on Naddle
process. It owns:

- global hotkeys, tray icon, compact menu, sounds, and notifications;
- low-cost foreground-game detection, target selection, and profile choice;
- capture, system/game audio, microphone audio, privacy masking, encoding,
  replay segments, and asynchronous clip saving;
- a small persisted settings snapshot and authenticated local IPC endpoint.

Until it identifies an eligible active game, the host must not create a capture
session or encoder, read microphone samples, generate thumbnails, index the
library, or launch Studio services. It retains only the resources needed for
the tray, hotkeys, foreground detection, settings, and local IPC.

The tray exposes only essential actions: capture status, save clip,
pause/resume, Lite/Full profile selection, audio/microphone quick toggles,
privacy behavior, and an action to open Studio. Advanced settings belong in
Studio.

### Studio

Studio is a distinct, on-demand process. It provides the clip library, search,
preview, thumbnail generation, track controls, trimming, export, profile
editing, diagnostics, and advanced settings. It communicates with the Recorder
Host using existing local IPC and does not own capture state.

Closing or minimizing Studio exits the Studio process and releases its memory.
The Recorder Host continues buffering and saving clips without interruption.

Studio follows an app-screen design system rather than a generic dashboard:
actual clips, preview frames, recorder state, storage limits, and the user's
next action are the primary content. It defaults to a restrained true-black
media workspace with an optional light theme. Native Windows controls retain
their familiar accessibility and keyboard behavior, while the clip grid,
preview, waveform, timeline, and track controls use a custom media surface.
The design uses quiet neutral chrome and flat surfaces; color is reserved for
recording state, failures, and track data. Glass effects, glow, neon treatment,
decorative KPI tiles, and idle visual animation are explicitly excluded.

## Capture and privacy behavior

Auto Game is the default capture target. It detects an eligible foreground game
and selects an applicable profile. Window and Display capture remain explicit
user-selectable alternatives.

When the selected game loses focus in Auto Game mode, Naddle writes black video
frames by default while preserving microphone audio. This retains voice-chat
context without capturing the desktop or browser. Advanced settings offer
pause-and-resume and continue-capture alternatives. The selected behavior must
be shown in the tray and Studio.

Saved clips are finalized asynchronously; capture takes priority over catalog
updates, thumbnail generation, cleanup, and other deferred work.

## Resource and failure contract

The design has measurable targets, not only qualitative goals:

- With no eligible game focused, the Recorder Host targets less than 100 MB of
  system RAM and effectively zero sustained CPU use.
- Lite buffering at 1080p60 targets less than 300 MB of system RAM. Encoded
  replay segments are disk- and GPU-backed where available; raw video frames
  must not accumulate in RAM.
- Studio memory is released when the user minimizes or closes it; its exit must
  not stop the replay buffer.

If a drive reaches the configured replay-buffer quota or low-space reserve, the
host pauses capture, plays a small sound, and presents a non-stealing tray
notification. It must never delete saved clips automatically or steal focus
from a game. Capture resumes only after the condition is cleared or the user
changes settings.

Encoder errors, target loss, audio-device changes, and unsupported settings
follow the same rule: maintain a safe state, report an actionable tray status,
and never silently degrade quality. CPU fallback is an explicit user choice
when hardware encoding is unavailable or insufficient.

## Architecture

```text
                    +-------------------------+
                    |       Studio (on demand) |
                    | library / editor / setup |
                    +------------+------------+
                                 | authenticated local IPC
                                 v
+---------------------------- Recorder Host ----------------------------+
| tray + hotkeys | game detection | settings snapshot | status alerts   |
| capture + audio + privacy | encode + segment replay | save clips      |
+--------------------------+--------------------------+----------------+
                           |                          |
                   encoded disk segments        local clip catalog
```

The host and Studio have a strict ownership boundary: only the host creates or
controls live capture and replay state. Studio requests commands and observes
status through the IPC contract. Optional Studio work must be scheduled at low
priority and canceled or deferred when capture health requires resources.

## Acceptance criteria

1. A fresh install defaults to Lite, starts the Recorder Host with Windows, and
   can save a 30-second 1080p60 replay with system/game audio and microphone.
2. On a CPU-only computer, the user can select a conservative CPU preset and
   receives an accurate performance warning.
3. With no eligible game active, capture/encoding/audio acquisition and all
   Studio-only background work are absent; the idle budget is met.
4. Auto Game mode writes black frames rather than desktop content when the
   selected game loses focus, while microphone audio remains present.
5. Disk pressure pauses capture with a sound and non-stealing tray notification
   without deleting saved clips.
6. Opening then minimizing or closing Studio releases its process while the
   recorder continues creating valid clips.
7. Switching Lite and Full profiles restarts only the replay buffer and leaves
   the host, tray state, and Studio connection usable.
8. Automated tests cover lifecycle ownership, profile transitions, privacy
   transitions, storage pause/recovery, and IPC behavior. Hardware diagnostics
   measure the RAM and CPU budgets on representative GPU and CPU-only systems.

## Explicitly deferred

Cloud sharing, accounts, social features, automatic game-event highlights,
mobile clients, and non-Windows capture engines remain outside v2. They cannot
introduce persistent services into the lightweight Recorder Host.
