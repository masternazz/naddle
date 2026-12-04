# Privacy and diagnostics

> **This page describes V2 (the C++ recorder).** For V3 see the last section.


Naddle records your screen, your microphone, and the audio your applications play.
That is inherently sensitive material, so this document states plainly what happens
to it.

## Nothing is transmitted

Naddle has no networking. It links no HTTP, socket, or download libraries, and
contains no code that opens a network connection. This is not a policy that could
be changed by a setting; there is nothing present that could send data even if
something asked it to.

There are no accounts, no telemetry, no crash-report uploads, and no update checks.

## Where your data lives

Everything stays under your own user profile, in `Videos\Naddle`:

| Path | Contents |
| --- | --- |
| `clips\` | Recorded clips, thumbnails, and exports |
| `clips\trash\` | Clips you deleted from the library |
| `config.naddle` | Your settings |
| `catalog.naddle` | Clip metadata: title, game, duration, size, timestamps |
| `logs\` | Local diagnostic logs |
| `session.lock` | Present only while the recorder is running |

Naddle never writes outside this folder, except for the per-user startup entry
created by `--install`, which lives in the current user's registry hive and is
removed by `--uninstall`. It never requires administrator rights.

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

## V3 (Rust recorder and Studio)

- Settings, the Host token, the recovery journal and the replay buffer live in `%LOCALAPPDATA%\Naddle\v3\`.
  Clips and thumbnails go to the clip folder, by default `Videos\Naddle\clips`. The folder can be changed in
  Studio, including to a network share.
- The recorder (`rust/`) links no HTTP or socket libraries. It talks to Studio only over a local named pipe
  that other accounts cannot open. There are no accounts, telemetry or update checks.
- Studio is a Tauri app. Its content security policy allows only its own files, local clip files and local IPC,
  and it is allowed to read clips only from the clip folder it was started with or has been switched to.
- The recorder keeps one small log, `%LOCALAPPDATA%\Naddle\v3\recorder.log` (about 16 KB at most). It holds the
  times the recorder started and ended and the reason it ended. It never holds window titles, clip names,
  tokens or anything recorded.
