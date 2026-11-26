# Naddle roadmap

Status: pre-alpha engine development, not yet a usable recorder. Completed
automated work does not replace the outstanding hardware validation below. Latest live results:
`VALIDATION_2026-11-25.md`.

## Milestone 0: foundation

- Finalize v1 requirements and non-goals.
- Select the capture/encoding dependency strategy and compatible licenses.
- Create the Windows build, formatting, tests, and CI checks.
- Define structured logs and a machine-capability report.

Current status: substantially complete. The native build, tests, CI, structured
diagnostics, dependency boundary, GPU/encoder/audio capability report, live WGC
frame probe, live WASAPI timing probe, and replay metadata ring are present.
Public distribution licensing remains an owner decision.

Exit condition: a fresh checkout builds successfully and reports the machine's
Windows, GPU, encoder, display, and audio-device capabilities.

## Milestone 1: capture spike

- Capture a selected display or window into Direct3D 11 textures.
- Preserve native resolution and timestamps.
- Negotiate an available H.264 hardware encoder.
- Fall back cleanly when hardware encoding is unavailable.
- Write a playable local test recording.

Current status: the end-to-end pipeline is proven. The WGC frame source, the
BGRA-to-NV12 video processor, the asynchronous hardware H.264 stream encoder,
and the Matroska segment muxer produce a validated 4K60 recording through
`naddle-record-doctor`, with a software encoder fallback. A thirty-minute 4K60
soak encoded 108,010 frames at an average of 60.0056 frames per second and saved
nine clips with no failures, holding memory bounded throughout; that run is what
exposed the segment-queue leak since fixed in the replay recorder. The pipeline
has been verified on NVIDIA and, through a tester's compatibility report, on AMD.

The exit condition below is met for frame pacing and stability. Synchronization
over a full thirty minutes has not been measured directly, only that every saved
clip validated.

Exit condition: a 30-minute 1080p60 test recording has stable frame pacing and
remains synchronized on the initial development machine.

## Milestone 2: audio and synchronization

- Capture system output, microphone input, and selected applications.
- Resample sources into a consistent internal format.
- Correct clock drift without abrupt audio changes.
- Write a combined compatibility track and isolated source tracks.
- Handle default-device changes and device disconnection.

Current status: in progress. Shared-mode WASAPI capture records system output
(loopback) and the microphone as separate PCM tracks, rebased onto the video
epoch and muxed into a multi-track recording by `naddle-record-doctor`.
Per-application isolation and mid-recording device-change handling remain.

Exit condition: game, microphone, and voice-chat tracks remain independently
editable and synchronized with the video.

## Milestone 3: instant replay

- Write short, independently managed recording segments.
- Maintain disk-backed rolling buffers for multiple clip lengths.
- Register configurable global hotkeys.
- Freeze referenced segments without stopping capture.
- Finalize clips asynchronously without re-encoding where possible.
- Enforce storage limits and remove only unreferenced segments.

Current status: substantially complete. Encoded access units are cut into
keyframe-aligned segments, each flushed to its own finalized .mkv for crash
survival, with a rolling retention window that evicts old segments. Freezing
the last N seconds re-muxes the covering segments into a validated clip without
re-encoding. A one-second GOP option bounds keyframe spacing so segment cuts
land cleanly. The `ReplayRecorder` runs the whole pipeline on a background
thread with frame pacing that holds a constant output rate on static content,
accumulates system and microphone audio on the same timeline, and freezes the
recent history to a multi-track clip from any thread without interrupting
capture. `naddle-replay-live-doctor` wires the existing global hotkeys to it:
pressing a shortcut saves the last N seconds as a video-plus-audio clip while
recording continues. Asynchronous background finalization of on-disk segments
and per-clip storage caps remain.

Exit condition: repeatedly saving overlapping clips does not interrupt capture
or corrupt earlier clips.

## Milestone 4: desktop experience

- Add a first-run hardware test and recommended profile.
- Add tray controls, capture status, and failure notifications.
- Expose encoder, codec, resolution, FPS, quality, and track settings.
- Add per-game profiles and automatic foreground-game selection.
- Keep the recording service independent from the UI process.

Current status: in progress. `naddle-recorder-host` is the background service:
it runs the named-pipe server, drives the tested recorder coordinator and
runtime dispatcher, and implements the coordinator's ports against the real
ReplayRecorder so start, stop, and save commands capture and freeze clips.
Global replay hotkeys are handled in-process and save clips in per-game folders
under the configured absolute clip root (default `Videos\Naddle\clips`). Recorder
Host owns the tray and its Start, Stop, and Save controls. Studio opens on demand,
connects over the pipe, and exits on minimize/close without stopping the Host;
a `--self-test` mode exercises the full pipe-to-clip path headlessly. Studio
has a Settings window (frame rate, bitrate, encoder,
audio tracks, and segment length, saved through the configuration store) and a
Clip Library window for browsing, previewing, playing, trimming, exporting, and
deleting clips. A missing configuration triggers first-run setup, which probes
the machine and writes a recommended profile. `scripts/package.ps1` produces a
distributable folder and archive with install and uninstall scripts. Settings →
Profiles now supports persisted per-game profile creation, editing, removal,
saved-global snapshots, validation, atomic save, and Host reload requests.
Storage pressure pauses capture below the free-space reserve and resumes after
recovery, respecting manual pause; it does not automatically delete saved clips
or enforce the separate library budget.

The updater has copied-install fixture coverage for confirmed installation and
rollback, rejected unconfirmed operations, and preservation of clips/settings.
Studio's normal user-initiated flow uses GitHub Releases: clicking Check GitHub
Releases (or explicitly invoking updater `--check`) authorizes metadata retrieval.
Download, install/downgrade, and rollback each require a separate Studio
confirmation dialog (or updater `--confirm` argument). The updater makes HTTPS
requests only when explicitly invoked; standalone `--download` accepts any HTTPS
URL. Capture, clips, and settings remain local, with no uploads, telemetry, or
accounts. Packages remain unsigned, with no cryptographic signature verification
or auto-update. Paid code signing and
SmartScreen reputation are intentionally out of scope.

Voice Clip listening is not implemented. The read-only Studio capability gate
reads installed local Windows desktop speech engine/language metadata only; it
does not access a microphone, create a recognizer/listener, save audio/transcripts,
access the network, or download components. Recognition itself is not validated.

Exit condition: a new user can install, configure, and save a first clip without
editing configuration files.

## Milestone 5: local library and editor

- Generate thumbnails and store searchable metadata in SQLite.
- Add playback with track mute, solo, and volume controls.
- Add non-destructive trimming and markers.
- Export or remux to compatible MP4 files.
- Add favorites, tags, folders, and safe delete/restore behavior.

Current status: in progress. A Matroska reader parses finalized clips back into
tracks and blocks, and a non-destructive trim re-muxes a keyframe-aligned
sub-range into a new validated clip without re-encoding, preserving every track.
`naddle-library` lists saved clips with their length, size, and track counts,
trims a clip to a chosen range, exports to a shareable H.264+AAC MP4, and moves
clips to a trash folder for safe delete; the desktop app's Clip Library window
exposes the same actions. A self-contained MP4 muxer remuxes the video without
re-encoding while the audio is converted to 48 kHz stereo AAC. Thumbnails are
generated by decoding the clip's first keyframe, and the library window previews
the selected clip and plays it in the default player. Per-track mixing controls
(mute, solo, volume) remain.

Exit condition: users can find, trim, mix, and export clips entirely offline.

## Milestone 6: compatibility alpha

- Test NVIDIA, AMD, and Intel discrete and integrated GPUs.
- Test DirectX 11, DirectX 12, Vulkan, and OpenGL games.
- Test fullscreen, borderless, windowed, HDR, ultrawide, and multiple monitors.
- Test 30/60/120/144/240 FPS requests where the hardware supports them.
- Test GPU saturation, low disk space, sleep/resume, crashes, and upgrades.
- Validate the unsigned package, installer, and user-confirmed updater; paid code
  signing and SmartScreen reputation remain intentionally out of scope.

Exit condition: private alpha testers can submit a capability report and logs,
and known unsupported configurations fail with an actionable explanation.

## Later milestones

- Game-event and user-configurable automatic clipping
- Webcam overlays and richer editing
- Optional encrypted uploads and share links
- Accounts, device sync, reactions, and social discovery
- macOS and Linux capture-engine implementations
- Public branding and trademark review before announcing the product

These features begin only after local recording is demonstrably reliable.
