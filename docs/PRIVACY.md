# Privacy and diagnostics

Naddle records your screen, your microphone, and the audio your applications play.
That is inherently sensitive material, so this document states plainly what happens
to it.

## Local data and explicit update networking

Capture, clip, and settings data stays local. Studio's normal user-initiated
update flow retrieves GitHub Releases metadata and selected packages. The updater
makes HTTPS requests only when explicitly invoked; its standalone `--download`
command accepts any HTTPS URL. It does not upload recordings, settings, or
diagnostic reports.

There are no accounts, telemetry, crash-report uploads, or automatic updates.
Clicking Check GitHub Releases (or explicitly invoking updater `--check`)
authorizes metadata retrieval. Download, install/downgrade, and rollback each
require a separate Studio confirmation dialog (or updater `--confirm` argument).
Packages are unsigned; the updater does not perform cryptographic signature
verification. Updates replace approved
application binaries only, preserving configured clips and settings. Copied-install
fixture tests verify byte preservation and rollback, not live recorder stop/start.

## Where your data lives

Default data lives under your user profile in `Videos\Naddle`. Users can select
another absolute clip root; this relocates clip output, not settings or logs:

| Path | Contents |
| --- | --- |
| `clips\` (or selected clip root) | Recorded clips in per-game folders, thumbnails, and exports |
| `clips\trash\` (or selected root's `trash\`) | Clips you deleted from the library |
| `config.naddle` | Your settings |
| `<clip root>\catalog.naddle` | Host clip metadata: title, game, duration, size, timestamps |
| `logs\` | Local diagnostic logs |
| `session.lock` | Present only while the recorder is running |

The selected clip root can be outside the user profile. Update downloads use a
temporary staging folder, and confirmed install/rollback writes application
binaries and a local rollback snapshot in the application directory. The per-user
startup entry created by `--install` lives in the current user's registry hive
and is removed by `--uninstall`. Installation does not require administrator rights.

When free space falls below the configured reserve, the Host pauses all capture.
It resumes after space recovers unless manually paused; an unavailable space
reading leaves the current state unchanged. Storage pressure does not delete
saved clips or automatically enforce the separate library budget.

## Voice Clip capability check

Voice Clip listening is not implemented and remains off by default. Studio displays
a read-only capability result from installed local Windows desktop speech
engine/language metadata. This check does not access a microphone, create a recognizer/listener,
save audio or transcripts, access the network, or download components. Metadata
availability does not validate recognition; any future listener needs separate
consent and microphone/phrase lifecycle design.

## Diagnostic logs

The recorder writes a log for each run to `logs\`. These record what the recorder
did, not what you recorded: pipeline start and stop, encoder selection, clip saves
and failures, and recovery events. They do not contain video, audio, window titles,
or keystrokes.

Only the ten most recent logs are kept, so they cannot grow without bound.

Run the host with `--no-log` to disable logging entirely.

## Sharing a report

`naddle-report` writes a compatibility report to `Videos\Naddle`. It is written to
disk and nothing more; sending it is a manual act you perform, and you can read the
file first. It contains your Windows version, graphics adapters, encoder names,
audio device counts, and the result of a short test recording. It contains no
personal content.

## Crash recovery

A marker file records that the recorder is running. If it is still present at the
next start, the previous session ended unexpectedly, and any partially written clip
files are discarded because they can never be completed. Finished clips are never
touched by recovery.

## Capturing a specific application's audio

Configuring a voice-chat application causes Naddle to capture that application's
audio on its own track and exclude it from the system track. This uses the Windows
Application Loopback API, which is an operating-system capture boundary. Naddle does
not inject code into the target application or read its memory.
