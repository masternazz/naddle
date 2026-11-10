# Naddle validation guide

Naddle is pre-alpha. Automated tests and package checks establish repeatable
behavior; they do not authorize unattended recording or replace real-machine
testing. Run the hardware checklist only on a machine the operator has
authorized for capture testing. Review the configured clip root before each run,
and delete test clips manually when finished.

## Automated release gate

Run these from the repository root before producing a test package:

```powershell
cmake --build --preset windows-release
ctest --preset windows-release --output-on-failure
.\scripts\package.ps1 -SkipBuild
```

Packages are unsigned. Do not bypass Windows security warnings. The Studio
update flow is user initiated: checking GitHub Releases is an explicit action,
and download, install/downgrade, and rollback each require a separate
confirmation.

## Authorized hardware checklist

Record the Windows version, build, driver version, capture mode, encoder chosen,
and pass/fail result for every run. Preserve no recordings, audio, or transcripts
outside the selected test clip root.

- Test NVIDIA, AMD, and Intel hardware when those systems are available, plus a
  CPU-only configuration. Do not mark an untested vendor as supported.
- For each available system, test Display, explicit Window, and Auto Game
  capture in windowed, borderless, and fullscreen games where practical.
- Test system/game audio, microphone, and selected voice-chat routes. Confirm
  routes stay separate and that no unwanted route is present in the clip.
- Test focus privacy: move away from an eligible game and verify the configured
  black-video/microphone-only, pause, or continue behavior. Confirm game,
  system, and voice-chat audio do not leak in the privacy state.
- Fill the configured clip root until free space crosses the reserve. Verify
  capture pauses, manual pause remains respected, recovery resumes only after
  space is restored, and saved clips are not automatically deleted.
- Test sleep and resume, device loss/reconnect where possible, Host restart,
  and Studio minimize/close while recording. Confirm the Host retains tray and
  capture ownership when Studio exits.
- Create/save clips with global hotkeys and one per-game profile. Confirm clips
  use the selected root and game folder, settings survive restart, and unrelated
  settings remain unchanged.
- Open Settings → Voice Clip. Confirm it stays disabled/read-only: the current
  local capability check must not start a listener, access the microphone, send
  data, or download a component.

## Staged installer smoke test

Run this only after verifying no `naddle-desktop.exe` or
`naddle-recorder-host.exe` process is running. Use a disposable, authorized
Windows test account or VM when possible.

1. Run `install.cmd` from the staged package; verify Host starts and the current
   user's autostart entry is present.
2. Open Studio from the tray, then minimize/close it; verify Host remains.
3. Run `uninstall.cmd`; verify Host and Studio are gone and the autostart entry
   is removed.
4. Confirm the selected clip root and configuration remain intact. Do not claim
   uninstall removes clips or settings.

Stop and record the result if a security prompt, unsupported hardware, or an
unexpected capture/privacy behavior appears. Do not disable Windows protections
to complete this checklist.
