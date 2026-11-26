# V3 bug fix and VM test day

> **For agentic workers:** use superpowers:executing-plans, and superpowers:systematic-debugging for
> each bug. Reproduce before fixing. One commit per bug.

**Goal:** Every V3 feature that exists works, is proven in the test VM, and ships as
`0.3.0-alpha.3`.

**Not in scope:** the app window, V2 migration, clip library and installer (plan Tasks 6-10). They
are not built, so they cannot be bug-fixed. They come after this day.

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

## Rough order

Phase 0, then bugs 1-6, then Phase 2 for what those touch, then bugs 7-12, then the full matrix. The
soak runs unattended last. If the day runs out, stop after bug 6 plus the matrix: those are the
ones that lose clips or sound.

## Cannot be proven in the VM

GPU encoding, GPU-specific colour and timing, exclusive full-screen games, anti-cheat behaviour,
real microphones, multi-monitor layouts.
