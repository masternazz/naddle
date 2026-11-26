# V2 validation, 2026-11-25/26

Machine: Windows 11, NVIDIA GeForce RTX 3090 (driver 610.88). Live runs used a temporary
`USERPROFILE`; the test clips were deleted.

## Passed live

| Check | Result |
|---|---|
| Doctors: capability, display frame probe, microphone timing, hardware encoder probe, H.264 sample, record | pass (system loopback doctor saw no packets in its 2 s window) |
| Host `--self-test`, and the same from the packaged folder (save succeeds) | save pass after `688865c`; PASS line and exit 0 after `57843f5` (self-test looked outside game folders) |
| Saved clip: H.264 + mix + isolated tracks decode | pass |
| Profile switch on foreground change | pass at `ba720c5`; a later rerun was inconclusive because the PC was in use |
| Display capture, save with Ctrl+Shift+F8 | pass |
| Storage reserve: pause and resume in Display mode | pass (`d0d8bb2`) |
| Unavailable Window target: retried on later window changes, Host not stuck | pass (`d0d8bb2`) |
| Captured window closes: replay re-arms on the next app | pass after `57843f5` (before: black frames forever) |
| Focus privacy, black video: video black and mix silent only while unfocused | pass |
| Focus privacy, pause: unfocused time is left out of the clip | pass |
| Manual pause (tray) survives a restart | pass after `57843f5` (before the fix one frame was captured) |
| Packaged `naddle-desktop.exe --diagnostic` | exit 0 |

## Fixed, build and CTest 42/42 only

- Incomplete `.mkv.partial` files in game folders are removed after an unclean shutdown.

## Not run

Window mode with a valid target; continue-capture privacy mode; Ctrl+Shift+F9/F10; Studio
clicks; packaged install and uninstall (would replace the installed autostart entry); updater
against a real install; sleep/resume; device loss; exclusive fullscreen games; AMD, Intel and
CPU-only machines.

## Known gaps

- `naddle-record-doctor` ignores `--help`, records for real and leaves the file next to the build
  output, which contradicts the diagnostics privacy rule in `AGENTS.md`.
- Clips are named after the foreground app, which in Display mode may not be what was recorded.
- Packages are unsigned.
