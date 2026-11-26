# Naddle bug fix, finish and test plan

> **For agentic workers:** use superpowers:executing-plans, superpowers:systematic-debugging for
> each bug and superpowers:test-driven-development for each feature. Reproduce before fixing. One
> commit per bug or task step.

**Goal:** V3 fixed and feature complete (app window, clip library, V2 settings import, installer),
V2 and its desktop window tested and fixed, both proven in the test VM and on the desktop PC's
graphics hardware.

**Scope (owner, 2026-11-26):** everything in this file, including plan Tasks 6-10, the hardware
pass and V2.

**Size:** more than one day is likely. Work in the order below, each block ends in something usable,
and whatever is unfinished at the end of the day is listed as not done. Nothing is marked done
without its check.

## Rules

- All sound, window switching and key presses happen inside VM 159. Nothing plays or takes focus on
  the desktop PC.
- The VM has no GPU. NVIDIA and AMD runs happen on the desktop PC, silent and capture-only, after
  the owner says it is free.
- V3 branch `feat/naddle-v3`. Gates before each commit: `cargo fmt --check`, clippy with
  `-D warnings`, `cargo test --workspace --locked`, Host `--self-test`.
- Push and release only on the owner's go-ahead.

## Phase 0: harness (first)

- [ ] `qm start 159` on the host; confirm `ssh naddle@test-machine` (DHCP, so check the router if the
      address changed).
- [ ] `sh scripts/vm/run-test.sh MaskVideoKeepMic` and `PauseCapture` still pass.
- [ ] Turn the scripts into named scenarios with a pass/fail line each and a non-zero exit on
      failure, so the whole matrix runs with one command. Copy `ffprobe` checks from `run-test.sh`.
- [ ] Take a VM snapshot (`qm snapshot 159 clean`) to roll back to.

## Phase 1: bugs seen by reading the code (confirm each in the VM, then fix)

In priority order.

| # | Suspected bug | Reproduce | Done when |
|---|---|---|---|
| 1 | Closing the game throws the replay away, so the last moments cannot be saved | Auto Game, close the app, press save | The buffer stays saveable until another game arms |
| 2 | Players play only the first audio track, so the microphone is not heard | Save with system and mic sound, open in Media Player | A mixed track comes first; separate tracks remain |
| 3 | A resized window or resolution change is cropped or padded | Resize the captured window | Clip shows the whole new window and decodes |
| 4 | A display or window target that fails once stays faulted forever | Disable and re-enable the display | Host retries and returns to buffering |
| 5 | Saving blocks status, hotkeys and storage checks | Save 120 s, query status during it | Status answers while the file is written |
| 6 | Ctrl+Shift+F9/F10 promise 60/120 s but only 30 s are kept | Default settings, press F10 after 3 min | Buffer covers the longest hotkey |
| 7 | Tray shows no state and no save confirmation | Save, pause, fill the disk | Tooltip shows state; notification on save and failure |
| 8 | Tray icon is lost when Explorer restarts | Restart `explorer.exe` | Icon returns |
| 9 | Unplugged or changed audio device silences that track for good | Remove the VM sound device, add it back | Route reconnects and status says when it is missing |
| 10 | Privacy history grows without limit | Unit test with 100k changes | History trimmed with the replay window |
| 11 | A console window shows, and closing it kills the Host without shutdown | Start from Explorer | No console; Quit only from the tray |
| 12 | Clips are all in one folder with machine names | Save from two apps | Per-game folders, readable names |

## Phase 2: full VM matrix (after the fixes)

Each row is one scenario: check the Host status lines, decode the clip, check picture and sound.

- [ ] Auto Game: waits, arms on full-screen app, arms on profiled windowed app, ignores ordinary
      windows and excluded programs, profile takeover, game closes.
- [ ] Display capture and explicit Window capture, including minimise, restore, resize, close.
- [ ] Privacy: black video, pause, continue; rapid switching 20 times.
- [ ] Manual pause and resume, pause during privacy, pause across a settings reload.
- [ ] Low disk: fill past the reserve, resume, user pause respected, no clip deleted.
- [ ] Saves: each hotkey, two saves back to back, save while paused, save right after start.
- [ ] Crash recovery: kill the Host during a save; leftover becomes `.incomplete`; finished clips
      untouched.
- [ ] Second instance refused; tray Save, Pause, Quit.
- [ ] Bad, missing and future-version `config.json`.
- [ ] Sleep and resume (`qm suspend 159`, `qm resume 159`), VM reboot.
- [ ] 2-hour soak: memory and CPU sampled each minute, flat memory, save every 10 minutes, no sound
      drift (tone onset against a timed marker at start and end).

## Phase 3: hardware pass on the desktop PC (owner says when)

- [ ] NVIDIA: 4K60 record 10 minutes, saves, frame count and drift.
- [ ] AMD encoder: select that adapter, record, decode.
- [ ] One real game in borderless and exclusive full screen.

## Phase 4: ship

- [ ] `docs/v3/VALIDATION.md`: pass, fail or not run for every row, with the build commit.
- [ ] Update the V3 plan's Task 5 note.
- [ ] Static build, zip, self-test the unzipped copy.
- [ ] Ask, then push and publish `v0.3.0-alpha.3` as a pre-release.
- [ ] `qm shutdown 159`; note the result in `private-notes/logs/changes.md`.

## Phase 5: V2 and its desktop window

Branch `feat/naddle-v2-recorder-core` (worktree `naddle-v2-recorder-core`, PR 28). Gates:
`cmake --build --preset windows-release` and CTest.

- [ ] First check that V2 records in the VM at all. It has a processor encoder, but its converter
      may need a graphics video processor. If it cannot, fix that or record it as hardware-only.
- [ ] Get the binaries to run in the VM (static C++ runtime, or the Microsoft redistributable
      installed there; ask before downloading it).
- [ ] Desktop window, every control, driven in the VM with screenshots: first-run setup, Settings
      (frame rate, bitrate, encoder, audio tracks, segment length, clip folder), Profiles (add,
      edit, remove, reload), Clip Library (preview, play, trim, MP4 export, trash and restore),
      update check, minimise and close leaving the recorder running, light and dark theme.
- [ ] Tray menu: save, pause, Lite and Full, microphone, privacy mode, open window, exit.
- [ ] Package: `install.cmd`, restart, autostart, `uninstall.cmd`; clips and settings untouched.
      VM only, never over the owner's installed copy.
- [ ] Left from the first validation: Window mode with a valid target, continue-capture privacy,
      F9 and F10, partial-file cleanup, sleep and resume.
- [ ] Fix `naddle-record-doctor` recording for real on `--help`.
- [ ] Update `docs/VALIDATION_2026-11-25.md`, `HANDOFF.md`; ask before pushing, merging PR 28 or
      releasing.

## Phase 6: finish V3

The steps, files and tests are in `2026-11-11-naddle-v3-rust-tauri-successor.md`. Order matters:

- [ ] Rest of Task 5: markers, audio device selection and change, saving outside the Host lock
      (overlaps bugs 5 and 9).
- [ ] Task 7: Tauri Studio, deny-by-default permissions, design tokens. Check the installed Rust and
      Node tools first; WebView2 ships with Windows 11.
- [ ] Task 8: the Replay control-room screen at 1440, 1024, 768 and 390 wide, keyboard only too.
- [ ] Task 9: clip library, profiles, audio and storage screens. The Host must start writing the
      clip catalog (it does not yet).
- [ ] Task 6: V2 settings import with preview, confirmation and rollback. Built after the screens it
      reports into; test only on copies of V2 files.
- [ ] Task 10: installer, update review screen, packaging, then the staged install test in the VM.
- [ ] After each task: run it in the VM, screenshot the screens, rerun the Phase 2 rows it touches.

## Order

1. Phase 0.
2. Bugs 1-6, with their Phase 2 rows.
3. V2 pass (Phase 5). It can run in a second session while V3 work continues, since the two use
   different folders; they share one VM, so VM runs take turns.
4. Bugs 7-12.
5. Phase 6.
6. Full Phase 2 matrix again on the final builds, soak unattended last.
7. Phase 3 on the desktop PC when the owner says it is free, for V2 and V3.
8. Phase 4: results, packages, ask before publishing.

If time runs short, the last things dropped are bugs 1-6 and the V2 recording checks: those lose
clips or sound.

## Cannot be proven in the VM

GPU encoding, GPU-specific colour and timing, exclusive full-screen games, anti-cheat behaviour,
real microphones, multi-monitor layouts.
