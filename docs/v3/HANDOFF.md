# Naddle handoff (2026-12-16)

Read this first, then `VALIDATION.md` (what is tested) and `RESEARCH-FEATURES.md` (gaps, risks,
build order, open questions).

## Goal

The owner wants V3 to replace Medal and NVIDIA's Instant Replay: reliable, light on RAM, CPU and
GPU, separate audio tracks, and a real Studio app.

## Plan

`docs/superpowers/plans/2026-12-02-v3-lightweight-and-parity.md` (approved by the owner): tasks A1-A7
(engine) and B1-B6 (app), the rules for agents, and the decisions. The lead
reviews every diff, merges and verifies. Measured numbers: `docs/v3/PERFORMANCE.md`.

**Status: every task A1-A7 and B1-B6 is built, merged and tested as far as that goes without the owner.**

**0.4.0 (released 2026-12-04 as the pre-release `v0.4.0-alpha.1`)** adds own sound channels (each its own track; record and
in-mix switches live in the mixer), microphone clean-up (noise suppression, gate, gain), an Advanced tab,
a clip editor (trim, cut out the middle, per-channel volume, mute and in-mix), a full-quality copy, and a
sharing export (size limit, 1080/720/480, vertical or square crop, exact cuts). The old Trim is gone; it
wrote the sound tracks in reverse order. Tests: Rust workspace 248 passed; src-tauri 1; Studio 74;
clippy, tsc and `scripts/check-anticheat.ps1` clean. Proven on the test VM: see `VALIDATION.md`.

## Where things are (2026-12-04)

All in the maintainer's local archive. `main` and `feat/naddle-v3` are pushed and the same.

| Folder | Branch | State |
|---|---|---|
| `naddle-v3-rust-rewrite` | `feat/naddle-v3` | Everything is merged here. `out/package/Naddle-V3-0.4.0.zip` is built from it. |
| `naddle-v3-app`, `naddle-v3-lead` | `feat/naddle-v3-app`, `lead/fixes` | Merged and behind. Fast-forward before reuse, or remove. |
| `naddle-v2-recorder-core` | V2, C++, PR 28 open | `6c2e1f0` |
| `naddle` | base checkout | has an uncommitted `apps/recorder-host/main.cpp`; leave it alone |

GitHub `masternazz/naddle` is public (since 2026-12-04). Pre-releases: v0.1.0-alpha.1/2 (V2), v0.3.0-alpha.1/2/3 and
v0.4.0-alpha.1, v0.5.0-alpha.1 (V3, the first with a setup and an updater), v0.5.1-alpha.1 (the long-recording key), v0.5.2-alpha.1 (the panel says when a game keeps the focus), v0.5.3-alpha.1 (voice clipping, off by default), v0.6.0-alpha.1 (the Library), v0.7.0-alpha.1 (the Music track), v0.8.0-alpha.1 (the trim editor), v0.9.0-alpha.1 (Settings in five tabs), v0.10.0-alpha.1 (Add-ons, with Voice clipping as a download) and v0.10.1-alpha.1 (Auto Game finds windowed games and skips chat, music and launchers).

**Installed on the owner's PC on 2026-12-03** (updated to 0.4.0 the same evening with their yes, `%LOCALAPPDATA%\Programs\Naddle V3`, starts at sign-in,
default settings). V2's start entry is still there, but the owner had already disabled it in Windows, so
`-ReplaceV2` was not used. The installer warns about V2 anyway because it does not look at that switch.

**That installation does not start at sign-in (found 2026-12-04).** It was run from a shell of a desktop
app. That app is an MSIX package, and Windows gives it and everything started from it a private copy of what they
write to the registry and to new folders in AppData. The program files and the Start menu entry are real; the
`Naddle V3` Run value, the entry in Installed apps, and `%LOCALAPPDATA%\Naddle` exist only inside the app, so
Explorer never saw the Run value, and a check from an agent's shell says all is well. A recorder started from such
a shell belongs to the app too and was gone after the app updated itself.

- The setup refuses to run there (it checks for a package identity). Run `Naddle-Setup-<version>.exe` by double-clicking
  it in File Explorer, or from an agent's shell through WMI, which is outside the app:
  `Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{CommandLine='"<path>\Naddle-Setup-<version>.exe"'}`
- Check from outside as well: `Invoke-CimMethod -Namespace root/default -ClassName StdRegProv -MethodName EnumValues
  -Arguments @{hDefKey=[uint32]2147483651; sSubKeyName="<user SID>\Software\Microsoft\Windows\CurrentVersion\Run"}`,
  and event 9707 in `Microsoft-Windows-Shell-Core/Operational`, which lists what Explorer started at sign-in.
- The owner's PC still needs that real installation.

**Video:** `naddle-0.4.0-alpha.1.mp4` is attached to the 0.4.0 release and linked from the README. Its project is
the maintainer's local `naddle-video` folder (not a git repo; read the end of `STATUS.md`). The voice was made on the free
ElevenLabs plan, so the video stays non-commercial and its title must keep "elevenlabs.io" wherever it is posted.

**On-screen overlay (2026-12-04, branch `feat/overlay`, off by default).** `OVERLAY.md` says what it does, how it is
built and what it cannot do. Its drawing, its keys, its sliders and its settings have tests, some of them with the real
windows on a desktop that is never shown. Nobody has seen it over a game yet: the focus, the mouse, two displays with
different scaling and the recording behind the open panel still need the VM or the owner.

**Updater (2026-12-07, branch `feat/updater`).** Only under Settings, Advanced, Updates, and only on a button press: Check
for updates asks GitHub (test versions included by default), and Update now downloads the setup, checks it against the
release's `SHA256SUMS.txt` and runs it silently, and Naddle opens again. No automatic checks or prompts, by the owner's
choice. How it works, the release steps and its limits: `DEVELOPMENT.md`, Updates. The whole flow passes in the VM against a
fake GitHub (`scripts/vm/update-test.ps1`). 0.4.0 has no updater, so its users install 0.5.0 by hand once. Each
release needs a higher program version: a test release with the same version is never offered.

**Editor Mono and balance, save sound (2026-12-07).** Recording is unchanged. In the editor each track has Stereo /
Mono and a balance; Mono uses `naddle_core::Downmix`, which keeps a one-sided microphone at its level in both ears.
They apply to the copy, the sharing export and the rebuilt mix. The save sound is Naddle's own (170 ms, made in
code, played from memory, so it is heard with Windows sounds off) or the user's WAV, with a volume. Only tests cover
these; the owner has not heard them yet.

## Next steps

1. With the owner, optional: one Discord call while recording, and one evening of normal play. Everything else in
   their list was checked with stand-ins (`VALIDATION.md`).
2. Fix what that finds. Ask before the next release.
3. After that: the 2-hour soak, weak PCs with a real game, and code signing, without which Smart App Control can
   block Naddle.

How the real-game test ran: Half-Life 2 started as `hl2.exe -game <temporary folder>` with a copied `gameinfo.txt`
whose write path is that folder, so the owner's saves and settings were not touched; Steam must be running. Keys
were sent only while the game was in front. Studio was driven through UI Automation, because this WebView2 ignores
its remote debugging port. `timedemo` gives the frame rate without extra tools.

## Where to look in the code

- `naddle-core`: `audio_plan.rs` (which tracks), `buffer_plan.rs` (memory or disk), `payload.rs` (disk chunks),
  `quality.rs` (presets and size estimates).
- `naddle-windows`: `recorder.rs` (the loop), `video.rs` and `tonemap.rs` (GPU conversion), `hdr.rs`,
  `process_audio.rs`, `session.rs`, `trim.rs`, `mp4.rs`.
- Overlay: `overlay.rs` (its windows, on the tray thread), `overlay_paint.rs` (how they look) and `foreground.rs` (the
  game counts as in front while the panel is open). The Host decides when there is one: `HostLifecycle::overlay`.
- `run_history.rs` (Host) writes `recorder.log` beside the settings: each start, and why it ended. An end the user
  did not ask for also shows a Windows message.
- Replay chunks are delete-on-close files in `%LOCALAPPDATA%\Naddle\v3\replay`.

## Build, package, test

- Studio must be built with `npx tauri build --no-bundle` (plain cargo loads the dev URL).
- Installer: `scripts\package-v3.ps1` writes `out\package\Naddle-Setup-<version>.exe` (Inno Setup, see `DEVELOPMENT.md`).
  Both builds link the C runtime statically. It replaced the zip with `install.ps1`, and is not yet proven in the VM.
- VM: a Windows test VM without a GPU. `scripts/vm/` has the capture and install tests; they need `NADDLE_VM` and
  `NADDLE_VM_KEY`. The address and the key are in the owner's private notes. It is stopped.
- AI box (RTX 5000): the one approved Windows boot was used on 2026-12-03. Ask before another; its other services
  are down meanwhile. Smart App Control there blocks some unsigned builds; do not turn it off without asking.
- Studio without the app: `npm run dev` in `studio/` shows it with demo data.
- Desktop test scripts were in a session temp folder and may be gone. Recreate as needed: launch
  with throwaway `LOCALAPPDATA` and `USERPROFILE`; the Host window class is `NaddleV3HostWindow`
  (a hidden top-level window).

## Rules

- No AI attribution in commits, PRs or releases.
- Ask before pushing, merging, releasing or downloading.
- No capture, focus stealing, key injection or sound on the desktop PC without a go-ahead, and not
  while the owner is gaming. Do not click security prompts for the owner.
- The owner's installed V3 may be recording: ask before closing or updating it.
- Do not replace the installed V2 copy, or touch real
  `Videos\Naddle` data in tests.

**Add-ons (0.10.0, 2026-12).** Voice clipping is an add-on, the program `rust/apps/naddle-voice`. It talks JSON lines
on stdin and stdout with the types `naddle_core::addons::{VOICE_PROGRAM, VoiceStart, VoiceRequest, VoiceLine}` and exits
when stdin closes; `--version` prints the version. The recorder runs it as a child in `naddle-host/src/voice_child.rs`:
`ChildVoice`, `Restarts` (back-off 5 s, 30 s, 60 s, reset after 60 s stable) and `program_stamp` (size and modified time).
The messages are `NOT_INSTALLED`, `OTHER_VERSION` and, from `version_verdict`, "it did not answer in time". The child is
stopped only with `Child::kill`. `program_version` lives in `naddle_windows::program_version` (`program.rs`), bounded to
2 s and shared by the host and Studio. `app.rs` `apply_voice_clip` is keyed on the config plus the add-on's stamp, and
`version_verdict` caches only a version that was read, so a slow first run (a virus scan) is tried again. The updater
(`update.rs`) has `download_addon(running, name, progress)`, which fetches from the release whose program version equals
the running one, and `download_setup(running, wanted, addons, progress)`, which also fetches installed add-ons beside
the setup; one bad add-on fails the whole update. Both check `SHA256SUMS.txt` and GitHub's size. The setup
(`scripts/setup/naddle.iss`) takes `{src}\naddle-voice.exe` as `external skipifsourcedoesntexist`, has an
`[UninstallDelete]`, and `FindOurs` also closes `naddle-voice.exe`. `package-v3.ps1` stages and checks four programs and
writes two lines to `SHA256SUMS.txt`. Studio has the commands `addons`, `install_addon` and `remove_addon`,
`pages/AddOns.tsx` and `lib/addons.ts`, whose COSTS and VOICE_SIZE `scripts/vm/addons-test.ps1` measured (Overlay was
not, the VM has no game). `V3Config.addons_note_pending` drives the one-time note on the Replay page, and Settings, Keys
and overlay hides the phrases without the add-on. Deliberate change from
`design/2026-12-08-library-trim-settings-addons.md`: the recorder talks to the add-on in lines over the child's
stdin/stdout, not over its command pipe, and there is no new rename command.

**Settings (0.9.0, 2026-12).** Settings has five tabs on one `useConfig` draft (`Settings.tsx`, `TABS`, `openAt`):
`settings/BasicsTab.tsx` (what to record, replay length and buffer, quality preset, clip folder with Browse, free-space
pause, storage limit, Start with Windows, which still applies at once outside the draft), `KeysTab.tsx` (hotkeys,
overlay and panel key, voice clipping), `SoundTab.tsx` (now with the microphone clean-up), `GamesTab.tsx` (the old
Profiles page on the shared draft: Add a game from `api.runningPrograms`, Type a name instead, Never record) and
`AdvancedTab.tsx` (encoder, video format, recording, sync, updates, V2 import). The preset table is `lib/quality.ts`.
`lib/restart.ts` `needsRestart` mirrors `pipeline_settings` and the `restart` test in `lifecycle.rs`; change both
together. It counts any change to a game's settings, so the note may show once when that game is not being recorded.
Leaving Settings with unsaved changes asks Save, Discard or Stay: Settings reports `changed` and its `save` (which now
returns whether it worked) to `App.tsx` (`settingsDirty`, `settingsSave`, `askSettings`); the status-driven show-clip
goes through `leaveRef` so it asks too. First start: `V3Config::welcome_pending` is true only in `V3Config::new` (a
missing field reads false, so people with a saved config never see it, though someone who never saved one has no file and
gets it on upgrade; V2 import clears it). `pages/Welcome.tsx` `firstStart` sets
the preset `api.recommendedQuality` gives, re-reading the file before it saves, and the card shows the save key, clip
folder and quality with Change buttons that open Settings on a tab. `naddle_windows::running_programs` lists the
programs with a visible window (titles never read; owners asked with `PROCESS_QUERY_LIMITED_INFORMATION` only) and
`naddle_windows::pick_folder` shows the Windows folder picker on its own STA thread, owned by Studio's window. VM
check: `scripts/vm/settings-test.ps1`. In UI Automation a number field is a Spinner, the folder picker is a child of
Studio's window, and its visible Folder box is not reachable, so the check types the path.

**Trim editor (0.8.0, 2026-12).** The editor opens for cutting the ends: Start here / End here (`I`/`O`, `[`/`]`;
`startAt`/`endAt` in `timeline.ts` drop everything on the far side of the playhead), two 44 px handles, one row per
track (name, volume, Mute; More holds In mix, Clean up voice, mono and balance) and the shortcuts on the buttons
instead of a hint line. Quick trim in the Library viewer (`library/QuickTrim.tsx`) uses the editor's `Timeline`,
`buildRequest` and `exportEdit` with every track unchanged (`unchangedTracks`) and a full quality copy. After saving,
`AfterSave` offers Show clip and Move the original to trash (`api.trash`, then the new clip in the Library; disabled
while the editor has unsaved changes, since it still needs the original). The Save as choice, size limit and height
are `edit_choices` in `config.json` (`naddle_core::EditChoices`, written by the Studio command `save_edit_choices`,
which does not ask the recorder to reload; Settings takes `edit_choices` from a fresh read when it saves). A full
quality copy's note says how far before the cut it starts (`copyNote`, from the keyframes `clip_details` gives).
Sound follow-ups: the voice chat and music lists offer no program on either list and no game with a profile (a game
recorded without a profile is not known to Studio), the separate-tracks note says only the first running program of
each list is recorded, and a V2 import maps `music_track` (off: no Music track; on with `music_process`: that
program). VM check: `scripts/vm/trim-test.ps1`. In the VM scripts a UI Automation focus does not give the page the
keyboard and a script cannot bring a window to the front on its own; a real click does both.

**Music track (0.7.0, 2026-12).** Automatic with separate tracks records Game, Voice chat, Music and Microphone. Music
is the first running program of `music_programs` (`Spotify.exe` to start; a 0.6 settings file gets it from the serde
default), recorded like Voice chat by process loopback; a list without a program has no Music track. Wherever Studio
edits a list of programs (`ProgramPicker`: voice chat, music, a program channel) it offers the programs Windows lists
with sound open, from `naddle_windows::playing_programs()` (the audio sessions of every active output, named with
`QueryFullProcessImageNameW`, without Naddle and the system sounds). Several programs mixed into one track, and
"everything else" as a track (Windows has no capture for it), are not built. Doctor: `naddle-doctor audio --playing`.
VM check: `scripts/vm/stems-test.ps1`.

**Library (0.6.0, 2026-12).** Clips are renamed in the viewer (F2), cards show the name without the game, the length
and the time in words, clips are grouped by play session (one game, less than 30 minutes apart, worked out in Studio),
and edits are listed under their original (`edited_from` in the info file). Every "open clip" opens it in the
Library: Recent clips, Show clip after an edit, and a click on the saved message, which starts Studio with
`--clip <file>`; a copy that is already open finds the request in the recorder's status (`show_clip`, a new id per click). Several clips can
be picked and moved to the trash; Empty trash moves them to the Windows Recycle Bin. Thumbnails show the last marker
or the moment before the save key (version 2, made again once). VM check: `scripts/vm/library-test.ps1`.

**Long-recording key (0.5.1, 2026-12-07).** Ctrl+Shift+F11 starts and stops a session recording of whatever source Settings
uses (F12 is reserved by Windows). Older settings get it once when loaded, if no key records yet and the chord is free
(`record_key_offered`); it is written only with the next normal save. While a game or chosen window is recorded, the
overlay dot shows "REC 12:34". On Auto Game with no game the key says why nothing is recorded. VM check:
`scripts/vm/record-test.ps1`.

**Panel over games that keep the focus (0.5.2, 2026-12-07).** Over Valorant Windows refuses the panel the focus, so it
closed at once and looked like a flash. Now it stays shut and the dot says the game keeps the focus and the keys still
work. Naddle does not try to force the focus. VM check: `scripts/vm/panel-test.ps1` (stand-in game `locked-game.ps1`).

**Voice clipping (2026-12-08, contributed, off by default).** Settings, General: spoken phrases such as "clip that"
save the last N seconds, and with auto-naming on, what is said next names the clip. It uses Windows' own offline
recognizer, SAPI 5 (`SpInprocRecognizer`, `naddle_windows::speech`), which Microsoft has deprecated. While the feature
is on, the microphone is listened to for the trigger phrases only; dictation is switched on just while a clip is
being named (ended by the stop phrase, the character limit or the timeout) and is never loaded without auto-naming.
The engine's voice learning (`AdaptationOn` and the persisted adaptation properties) is set to 0; if Windows refuses,
the status line says so. The listener starts the engine on its own thread and, after a failure, tries again after
5 s, 30 s, then every minute, so a microphone plugged in later is picked up. Tests only; see `VALIDATION.md`.
