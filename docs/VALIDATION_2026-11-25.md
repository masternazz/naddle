# V2 validation, 2026-11-25/26

Machine: Windows 11, NVIDIA GeForce RTX 3090 (driver 610.88). Live runs used a temporary
`USERPROFILE`; the test clips were deleted.

## Passed live

| Check | Result |
|---|---|
| Doctors: capability, display frame probe, microphone timing, hardware encoder probe, H.264 sample, record | pass (system loopback doctor saw no packets in its 2 s window) |
| Profile switch on foreground change | pass after fix `ba720c5` (before: replay stayed off) |
| Host `--self-test` save, 3 runs | pass after fix `688865c` (before: every observed save rejected) |
| Saved clip: H.264 + mix + system (96 kHz 8ch) + microphone decode, non-silent | pass |

## Fixed, build and CTest 42/42 only, NOT yet run live

- Replay re-arms after the captured window closes or the device is lost.
- A failed start no longer leaves the Host stuck in the faulted state.
- Manual pause survives a pipeline restart.
- Storage reserve is enforced in Display and Window modes.
- Incomplete `.mkv.partial` files in game folders are removed after an unclean shutdown.
- Mixed audio track keeps silent and privacy gaps at their real position.

## Not run

Display, Window and Auto Game matrix; focus privacy; storage pressure; manual hotkeys; Studio
clicks; packaged install and uninstall; updater against a real install; sleep/resume; AMD,
Intel and CPU-only machines.

## Known gaps

- `naddle-record-doctor` ignores `--help`, records for real and leaves the file next to the build
  output, which contradicts the diagnostics privacy rule in `AGENTS.md`.
- Packages are unsigned.
