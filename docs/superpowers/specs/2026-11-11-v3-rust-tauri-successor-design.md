# Naddle V3 Rust and Tauri successor design

## Purpose

Replace the V2 C++ application in place with a Windows-first Rust recorder that
keeps capture reliable while delivering a polished, control-room Studio inspired
by instant-replay tools such as Medal. V3 is local-first: the PC owns clips,
settings, and decisions. It does not add accounts, telemetry, cloud storage, or
automatic updates.

## Product principles

- **Replay is the product.** Saving the last moments is always faster and more
  obvious than configuring the recorder.
- **Host owns capture.** UI closure, a webview failure, a library scan, or an
  export can never stop the active replay buffer.
- **Control without dashboard noise.** Studio is information-dense only where
  it answers a real recording question. One dominant replay surface appears on
  the home screen; secondary controls are grouped by outcome and progressively
  disclosed.
- **Local and explicit.** Capture data stays local. Every update operation and
  future network connector is a separate user action with a visible explanation.
- **State must explain itself.** A user can tell whether the Host is buffering,
  paused, privacy-masking, waiting for a game, storage-paused, or faulted, and
  what action resolves the condition.

## Architecture

### Processes

`naddle-host` is a native Rust background process. It exclusively owns Windows
Graphics Capture, audio capture/routing, Media Foundation encoding, replay
segments, hotkeys, storage policy, recovery journal, and tray actions. It runs
without Studio.

`naddle-studio` is an on-demand Tauri 2 desktop process. React and TypeScript
render Studio; Rust commands expose a narrow local IPC client, native file
dialogs, and update/migration workflow. Closing or minimizing Studio exits it;
the Host remains active.

`naddle-core` contains platform-independent domain types and pure policies.
`naddle-windows` isolates Windows APIs and implements Host ports. The workspace
also contains focused doctor binaries for hardware diagnostics and a migration
tool used only by the installer/setup flow.

### Studio capability boundary

Tauri capabilities deny filesystem, shell, microphone, process, arbitrary HTTP,
and updater access by default. The Studio webview receives sanitized Host events
and can invoke only named commands such as `get_status`, `save_replay`,
`set_paused`, `list_clips`, `update_profile`, and `begin_update_review`.
Commands validate their payloads and forward authenticated requests to the
per-user Host IPC endpoint. Capture targets, audio samples, and raw device IDs
never enter frontend state or logs.

### UI system

Studio uses a custom Naddle token system rather than stock component-library
screens: deep blue-black surfaces, cool neutral text, one restrained green
ready/save accent, 8px spacing increments, 8px control radius, and visible
keyboard focus. The approved home screen is a three-column control room:

1. navigation for Replay, Library, Games, Profiles, Audio routes, Storage, and
   Settings;
2. a dominant replay panel with capture context, rolling timeline, and Save
   replay/Pause capture/Add marker actions;
3. recent clips followed by compact health facts.

The UI uses meaningful state transitions only: a button press response, a small
timeline update, and a local result message. It has no decorative telemetry,
infinite scrolling, noisy card grids, autoplaying animation, or gaming-themed
visual effects that obscure status. The desktop layout collapses to one column
without hiding capture status or making controls smaller than 44 logical pixels.

## V3 feature boundary

### Initial release

- Hotkey and tray-driven instant replay, marker saves, pause/resume, and
  explicitly selected replay duration.
- Auto Game, explicit Window, and Display capture with per-game profile matching.
- Independent game, microphone, voice-chat, music, and system audio routes;
  capture route state is visible before recording begins.
- Focus-loss privacy modes, privacy-safe replay boundaries, storage reserve
  pause/recovery, sleep/resume recovery, and clear fault remediation.
- Local clip library: per-game collections, search, favorites, tags, duplicate
  detection, thumbnail scrubber, trim, MP4 export, and recoverable trash.
- Basic and Advanced profile controls. A profile shows inherited global values
  and explicit overrides instead of hiding a full duplicated settings document.
- First-run hardware recommendation and opt-in doctors.
- User-controlled GitHub Release update review, download, upgrade, downgrade,
  and rollback. Package signing is independent from this design and may be
  added only when the owner obtains a certificate.

### Later, separate proposals

- Explicit local export/share connectors with a per-connector privacy review.
- Voice-trigger listening only after a dedicated microphone/phrase/cooldown
  consent design. No listener ships in the initial V3 release.
- Cloud sync, social feeds, accounts, automatic AI highlights, and background
  uploads are out of scope.

## In-place V2 replacement

The installer places V3 beside the V2 installation. On first launch it locates
the V2 configuration, profile document, clip roots, and catalog metadata using
known per-user paths. The migration screen presents an immutable summary:
settings/profile count, discovered roots, catalog entries, skipped/corrupt data,
and the precise files that will be written. Migration requires a user confirmation.

V3 copies and version-tags imported settings; it does not move or delete V2
clips, settings, or catalog files. It validates the new configuration, performs
a Host health handshake, and only then offers to replace the V2 autostart entry.
V2’s autostart configuration and rollback metadata remain until the user keeps
V3 or the documented rollback period ends. If migration or handshake fails, V2
remains the active recorder and Studio shows a recoverable diagnostic.

## Data and reliability flow

1. Windows adapters push frames and audio packets into bounded Host queues.
2. The replay coordinator applies privacy and profile policies before encoding,
   then writes finalized rolling segments beneath the configured clip root.
3. Save requests atomically freeze eligible segments into a clip job. Finalizing,
   thumbnailing, catalog updates, and exports use bounded background workers and
   cannot stall capture.
4. The Host persists a recovery journal before state transitions that can leave
   partial media. Startup validates that journal and quarantines only incomplete
   artifacts.
5. Host status is projected into a small sanitized IPC model. Studio subscribes
   while open; it never polls capture frames or owns capture lifecycle.

All persistent documents use versioned schemas, atomic replace, backups suitable
for rollback, and migration fixtures. Low storage pauses capture before data loss;
it never silently deletes finished clips.

## Error and consent model

- Every destructive or external operation names its target, consequence, and
  recovery option immediately before confirmation.
- Download, install, downgrade, and rollback are four separate actions. A check
  is explicit when the user selects it; no operation runs on a timer.
- Unsupported hardware yields a readable reason and a safe fallback choice; it
  never claims a codec, device, or capture route is usable before probing it.
- A Host disconnect leaves Studio read-only with restart/help options; it does
  not fabricate recorder state.
- Raw media, audio samples, target titles, and secrets are excluded from normal
  logs and reports. Diagnostic capture must be explicitly authorized and write
  only to disposable local paths.

## Testing and release gates

- Unit tests for all policy, profile, privacy, storage, migration, update, and
  error-state transitions.
- Contract tests for versioned Host IPC messages and Tauri command payloads.
- Tauri component and end-to-end tests for keyboard navigation, focus order,
  disabled/error states, screen-reader labels, and 1440/1024/768/390 layouts.
- Windows doctor tests for graphics capture, WASAPI routes, Media Foundation
  encoding, hotkeys, tray lifecycle, autostart, sleep/resume, and recovery.
- Fixture tests proving migration, install, downgrade, and rollback leave clips
  and settings bytes intact outside their explicit target.
- Authorized manual coverage on NVIDIA, AMD, Intel, and CPU-only systems;
  capture modes; audio routes; focus privacy; storage pressure; sleep/resume;
  install/uninstall; and real Studio interaction.

## Phased delivery

1. Establish the Rust workspace, core models, IPC, Host lifecycle, and doctors.
2. Ship a capture/replay parity slice with migration and user-controlled install.
3. Ship the Replay control-room Studio and profile/audio/storage UX.
4. Ship the local library/editor with bounded background work.
5. Complete compatibility, accessibility, migration, and real-hardware gates
   before making V3 the default installation path.

## Acceptance criteria

1. Closing Studio does not affect a running V3 Host or its replay buffer.
2. A V2 user can preview, approve, complete, or safely abandon in-place
   migration without losing clips or settings.
3. Studio exposes only allowlisted local IPC commands through Tauri capabilities.
4. Replay save, privacy mask, low-storage pause, device loss, and Host recovery
   each produce clear, test-covered user state.
5. The UI remains keyboard-accessible and usable at the defined desktop and
   small-screen widths.
6. Every automated gate passes and hardware support claims cite an authorized
   test result rather than inference.
