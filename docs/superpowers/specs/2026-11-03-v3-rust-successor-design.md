# Naddle v3 Rust successor design

## Purpose and boundary

Naddle v3 is a clean Rust successor to the existing C++ implementation. It is
not a wrapper around the C++ recorder and does not retain the C++ engine as a
runtime dependency. V3 is Windows-only and aims for full Naddle feature parity
with the approved lightweight product architecture: a compact, always-on
instant-replay recorder and an on-demand full Studio application.

V4, not V3, introduces cross-platform capture and UI backends. The v3 design
must keep portable domain boundaries where they are useful, but it must not add
cross-platform abstractions that compromise Windows reliability or Lite-mode
resource limits.

## Product processes

### Naddle Recorder

Naddle Recorder is a compact Rust process that starts with Windows and is the
only always-on Naddle process. It owns the following responsibilities:

- notification-area icon, essential tray actions, sounds, and non-stealing
  notifications;
- global hotkeys and recorder status;
- low-cost foreground-game detection, capture target selection, and profile
  selection;
- game/window/display capture, system/game and microphone audio, privacy
  masking, encoder selection, replay segments, and asynchronous clip saving;
- versioned settings, recovery metadata, authenticated local IPC, and update
  availability checks.

Recorder uses direct Windows APIs through Rust bindings: Windows Graphics
Capture, Direct3D, WASAPI, Media Foundation, Win32 tray and input APIs, and
named-pipe IPC. It does not embed a web runtime.

With no eligible game active, Recorder must not allocate capture/encoder/audio
acquisition resources, generate thumbnails, index the clip library, or launch
Studio services. It retains only the resources needed for tray behavior,
hotkeys, foreground detection, settings, IPC, and lightweight update checks.

### Naddle Studio

Naddle Studio is a separate Rust process, launched on demand from the tray. It
contains the full local library, clip previews, thumbnails, track controls,
trimming, export, profile editing, diagnostics, updates UI, and advanced
settings. Studio communicates with Recorder exclusively over local IPC and
never owns live capture state.

Minimizing or closing Studio exits its process and releases its memory. That
must not interrupt Recorder's capture, replay buffer, pending finalization, or
saved-clip operations.

Studio uses native Windows control semantics, menus, dialogs, keyboard
navigation, and accessibility behavior. Its media surfaces use a custom
rendered workspace where that adds value: clip grids, video preview, timeline,
waveforms, and isolated-track controls.

## Recording behavior and profiles

V3 preserves Lite and Full recording profiles in a single installation.

**Lite** is the default: a 30-second 1080p60 replay buffer with game/system
audio plus microphone audio. It prefers hardware encoders. CPU-only computers
are supported through a conservative CPU preset whose performance impact is
made clear to the user.

**Full** enables richer defaults and optional processing for suitable hardware.
Both profiles expose Basic settings for common outcomes and Advanced settings
for explicit control of target, resolution, frame rate, bitrate, codec,
encoder, audio, storage, and privacy behavior. Naddle never silently switches
encoder or quality level.

Profile changes take effect immediately. Recorder completes the current
segment, restarts its replay buffer under the new configuration, and reports a
new state without restarting either process.

Auto Game is the default capture target. Explicit Window and Display targets
remain available. When the selected Auto Game target loses focus, Recorder
writes black video while retaining microphone audio by default. Advanced
settings offer pause-and-resume and continue-capture alternatives.

When the replay-buffer quota or configured low-disk reserve is reached,
Recorder pauses capture, plays a compact sound, and shows a non-stealing tray
notification. It never deletes saved clips automatically or brings a window in
front of the game.

## Studio experience

Studio defaults to a true-black, flat media workspace with an optional light
theme. It is an editing environment rather than an analytics dashboard:

- the home view shows actual saved clips, previews, durations, and recorder
  state, with the primary action required for the user's current task;
- a clip detail view provides video preview, waveform, independent tracks,
  non-destructive trim controls, export, and safe delete/restore;
- settings are organized by result: Capture, Audio, Storage, Privacy, Profiles,
  and Updates. Basic choices lead; Advanced controls are clearly grouped;
- neutral chrome, flat surfaces, and restrained color keep attention on media,
  recording state, and track data.

Studio must not use glass effects, glow, neon treatment, decorative metrics,
or heavy idle animation. It uses native accessibility semantics and keyboard
operation throughout.

## Upgrade, migration, and rollback

V3 detects an existing V2 installation at first launch and offers an explicit
import. It copies settings and profiles into V3's versioned configuration and
imports existing clip-catalog entries where possible. Source clip files are
never modified in place.

Before V2-to-V3 migration, the updater stores a rollback record containing the
prior app version and a compatible settings snapshot. Upgrade and import must
be recoverable after interruption. V2 remains usable until the user confirms a
successful V3 launch.

Naddle's updater is a separate process from Recorder and Studio. It verifies
signed release metadata and packages, never replaces a running capture process,
and defaults to the Stable channel. Beta/Preview participation is opt-in.
Updates are notification-driven: Naddle checks availability, presents an
unobtrusive prompt, and downloads only after the user selects Download and
Install. It does not perform background downloads by default.

Downgrade is a supported updater action. It restores the previous app version
and compatible settings snapshot. Clip media stays in stable, documented
formats, so downgrade cannot destroy a library.

## Architecture boundaries

```text
                    +-------------------------------+
                    |  Naddle Studio (on demand)     |
                    |  library, editor, settings, UI |
                    +---------------+---------------+
                                    | authenticated local IPC
                                    v
+----------------------------- Naddle Recorder -----------------------------+
| tray / hotkeys / notifications | game detection | versioned settings       |
| capture + system/mic audio + privacy | encoding + bounded replay segments |
| asynchronous clip finalization | status | update availability              |
+--------------------------+--------------------------+---------------------+
                           |                          |
                   encoded local segments       stable clip catalog
```

Only Recorder may create, control, or stop live capture and replay resources.
Studio requests operations and observes state through IPC. Library scans,
thumbnails, exports, and similar Studio work remain low-priority or deferred
when Recorder requires system resources.

## Quality gates

V3 must demonstrate parity and resource discipline through automated tests,
hardware diagnostics, and release exercises:

1. With no eligible game, Recorder meets the approved idle memory and CPU
   budget and does not create capture/encoder/audio resources.
2. Lite 1080p60 buffering has bounded memory, stable frame pacing, valid clips,
   and explicit CPU-fallback warning behavior.
3. Automated tests cover all capture targets, audio tracks, replay saves,
   profile transitions, privacy transitions, clip-library recovery, trimming,
   export, and authenticated IPC.
4. Opening, closing, or minimizing Studio never interrupts recording,
   finalization, or replay-buffer retention.
5. V2 import, normal upgrade, interrupted upgrade, failed first launch, and
   downgrade are tested with copied real-world configuration and clip layouts.
6. Release packages are signed, signature-verified before install, and tested
   through install, update, rollback, and uninstall flows.

## Explicitly deferred to v4

Linux and macOS capture/audio/encoder backends, platform-specific Studio shells,
and all multi-OS packaging work begin only after v3 establishes reliable Windows
parity. Cloud sharing, accounts, social features, and automatic event highlights
remain outside the v3 scope.
