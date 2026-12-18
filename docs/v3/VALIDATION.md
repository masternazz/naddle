# V3 validation, 2026-12-03

Covers the new engine on `feat/naddle-v3` (not pushed). Numbers are in `PERFORMANCE.md`.

Machines: desktop (Windows 11, Ryzen 9 7950X3D, RTX 3090, AMD integrated graphics), VM 159 `naddle-test` (no
GPU), AI box (Quadro P400; it also has an RTX 5000 and a GTX 970 that were not reached).

## Automated

`clippy -D warnings`, `tsc`, `scripts/check-anticheat.ps1`. Rust workspace 248 passed, 7 ignored; src-tauri 1;
Studio 74.

## 0.4.0 on the test VM (159), 2026-12-03

Run with `scripts/vm/editor-test.ps1` and `mixer-test.ps1` (with `studio-common.ps1`), on the VM only.

- Live record and in-mix switches; noise suppression saved without losing the replay.
- Start with Windows adds and removes its registry value.
- Storage limit kept the favorite and moved two old clips (the VM's bin holds just under 6 GB, so Windows
  dropped the older of the two).
- Editor playback, mute and in-mix while playing, cut, full-quality copy.
- Vertical sharing export: a 20 s clip cut to 6.3 s, 406x720, 2.2 MB, one sound track with only the channel
  left in the mix.
- Sharing speed, 60 s clip, RTX 3090: 1080p60 to 1080p 10.5 s; 1080p60 to 720p with 20 MB 7.7 s; 4K60 to
  1080p 16.7 s. Processor only: 64 s, 58.6 s, 197 s.
- Fixed in the final review and checked: PC sleep no longer fills memory or adds silence (rule tested, real
  sleep not run); sound stopped after 4.45 days of capture (fixed); a damaged favorites list no longer
  unprotects favorites; recorded sessions are written evenly so Windows reads them to the end; cuts in sessions
  start on real keyframes; previews are refused when the disk is too full or a track would pass 4 GB; cancelling
  an export keeps the previews.

## Passed with this engine

| Check | Where |
|---|---|
| Synthetic recording: H.264, HEVC, HDR to SDR, disk buffer, session, processor encoder | desktop, AI box |
| Recording with no graphics driver (720p30) | VM |
| Auto Game on a real window; another window in front gives black picture and silent game and voice | VM |
| Real key presses: save, marker, start and stop recording | VM |
| Voice program heard on the mix and voice tracks only | VM, a test tone in place of Discord |
| Recorder killed while recording: playable file recovered with a thumbnail, no buffer files left | VM |
| The recorder starts at sign-in after two reboots in a row, and `recorder.log` lists each start (2026-12-04) | VM |
| Recorder started while Explorer hangs, and Explorer restarted: tray icon there afterwards; a second copy closes; settings from a newer version show a message with the reason (2026-12-04) | VM |
| Installer refuses inside a Store (MSIX) app and is allowed outside it (its check only, 2026-12-04) | desktop |
| Markers saved beside clips and recordings | VM |
| Install over a V2 autostart entry, reinstall while running, Studio opens, uninstall | VM |
| Half-Life 2 at 4K60 on the owner's HDR screen, borderless and exclusive full screen, H.264 and HEVC: every frame present, no gap over 16.7 ms; save, marker and recording by key presses sent by script; saving after three minutes from disk | desktop, played by script |
| HDR to SDR: a recorded frame against the game's own screenshot is within about 1 level of 255, and 252 becomes 248 at the highlight roll-off | desktop, LG 4K HDR screen |
| Game sound on its own track | desktop, real devices |
| Cyberpunk 2077 with its own HDR output (scRGB, 4K), start-up and main menu: natural colours, one frame missed in 47 s, while loading | desktop |
| A spoken voice on the microphone track and the mix only | desktop, computer speech through a virtual cable |
| A voice program built like Discord (Chromium, sound from a child process) on the voice track and the mix only | desktop, a Chromium window |
| The save sound plays | desktop, measured from the Host's own output |
| Studio: save, Library, Copy; the clip pastes as a complete MP4 file into a Chromium page | desktop |
| Clips, recordings, recovered and edited files play and seek with the right length | Chromium |

## Passed with the engine before it (2026-11-26), not repeated

4K60 for 10 minutes; Balatro and Portal 2 with Auto Game; saving after the game closes; a window resized while
recording; V2 settings import and undo. All on the desktop.

## Not tested

- Real Sonar, Focusrite and microphone (only stand-ins).
- Real sleep and resume.
- Importing into DaVinci Resolve.
- A real Discord call (a Chromium window stood in for it).
- Games with anti-cheat, and long play of a modern game.
- HDR switch, or unplugging a device, while recording.
- A full or slow disk, and the 2-hour soak.
- Weak PCs.
- RTX 5000 and GTX 970: `bench --nvidia` takes the first NVIDIA card, and Smart App Control blocked the
  second build that could choose. Intel Quick Sync: no Intel graphics to test on.
- HEVC on cards other than the RTX 3090, the P400 and the AMD integrated graphics.
- A crash during a save, replugging a display, an Explorer restart, exclusive full screen.
- Pasting a clip into Discord itself, and the recommended-settings button judged on real PCs.

## Known limits

- **Smart App Control can block Naddle, because it is not signed.** On the AI box it let one build of the doctor
  run and blocked the next. Only code signing fixes this.
- Copies of the same program in one sign-in: the channel follows the one with the lowest process number.
- Opening a long session reads the whole file once (slow on a hard disk).
- Own channels silenced by old 0.3.0 switches are repaired the next time the channel list is edited.
- Windows cannot write HEVC in fragments, so a crash loses an HEVC recording (H.264 ones are recovered).
  Settings says so.
- MP4 sound tracks have no names, so players show them by number; each channel is its own track.
- Store apps are recorded with the whole output's sound.

## Release package 0.4.0-alpha.1, 2026-12-04

- Merged lead/fixes and fix/security. Recordings on slow PCs now keep their end and stay in sync with the sound.
- Package built without a user name or build path in the programs; same nine files as before.
- On VM 159 with this package: all 17 installer checks pass; after a reboot and sign-in the recorder starts
  from the Run entry and `recorder.log` shows the start; uninstall removes everything and keeps settings.

## 0.5.0, 2026-12-07

Automated: `cargo fmt --check`, `clippy -D warnings`, the Rust workspace and src-tauri tests (2), `tsc`, Studio
(86) and `scripts/check-anticheat.ps1` all pass.

On VM 159 with `Naddle-Setup-0.5.0.exe` (`scripts/vm/*-test.ps1`, on the VM only):

- Setup, 29 checks: install, upgrade over the zip install and with Naddle running, the sign-in choice kept,
  uninstall. A VM that once had Naddle installed from an elevated shell asked for administrator rights on
  uninstall; from a clean state it does not.
- Updater, 18 checks against a fake GitHub on localhost: nothing is asked before Check for updates; a test
  version is offered with its notes as plain text; a wrong checksum is refused and nothing is installed; Update
  now installs it and Naddle opens again on the new version; up to date says so. The real GitHub is not used.
- Tray and one window, 12 checks; the overlay over Notepad, 10 checks.
- Fixed on the way: Studio was taller than a 1280x800 screen and covered the taskbar; it now opens maximized
  when it does not fit.

Covered by tests only, not by ear or on a real PC: Mono and balance in the editor (a left-only test microphone
comes out in both ears in the copy, the sharing export and the mix), the save sound and choosing a WAV file.
The save sound can be heard in the next clip when a channel records System sound or an output device.

## 0.5.1, 2026-12-07

All automated checks pass (Studio 88). On VM 159 with `Naddle-Setup-0.5.1.exe`: setup 29, updater 18 (0.5.1 to a
stand-in 0.5.2), tray and window 13, overlay 10, and the long-recording key 4 (`record-test.ps1`): from settings
without a recording key the key is added, Ctrl+Shift+F11 over Notepad shows "REC 0:04" on the overlay, a second press
saves the recording, and the settings file is not rewritten. A frame of that recording shows only the Notepad window,
without the overlay. Not tried with a real game.

## 0.5.2, 2026-12-07

Over Valorant the panel flashed and closed: a log of the window in front showed Windows never let it take the focus,
while the save keys worked (two clips saved). All automated checks pass (Studio 88). On VM 159 with
`Naddle-Setup-0.5.2.exe`: setup 29, updater 18 (0.5.2 to a stand-in 0.5.3), tray and window 13, overlay 10, recording
key 4, and the panel 6 (`panel-test.ps1`): the panel opens and stays open over Notepad with a quick and a held key
press, also with Notepad borderless over the whole screen; over a stand-in game that locks the foreground it stays
shut, the game keeps the focus and the dot shows the message. The new behaviour has not been seen in Valorant itself
yet.

## Voice clipping, 2026-12-08

Covered by automated tests only: phrase matching, naming, which grammars are live while waiting and while naming, the
retry schedule, and the Host saving and renaming clips from stand-in voice events. Not tried with a real microphone,
in a game, or with the Windows recognizer hearing anything; `naddle-doctor voice` only lists the recognizers.

## Separate tracks with one output device, 2026-12-08

On VM 159 with `Naddle-Setup-0.5.2.exe` and default sound settings (`scripts/vm/stems-test.ps1`): the VM has one
output device, and three stand-in programs play on it at once, a game with a profile (440 Hz), `Discord.exe`
(1000 Hz) and `Spotify.exe` (2500 Hz). In the saved 30 s clip, measured per track with a narrow band-pass:

| Track | 440 Hz | 1000 Hz | 2500 Hz |
|---|---|---|---|
| Mix | -15 dB | -15 dB | not there |
| Game | -15 dB | not there | not there |
| Voice chat | not there | -15 dB | not there |
| Microphone | silent (no microphone) | | |

"Not there" is 31 dB or more below the tone, the filter's leak from the other tones. Game and voice are split by
program, not by device. Other programs (here the music player) are on no track and not in the mix; they need their
own channel or System sound.

## 0.5.3, 2026-12-08

Voice clipping (contributed) with the review fixes: a microphone that fails right after starting backs off instead of
restarting every 5 s, trigger ids are unique across listeners, unread speech results are released, and it cannot be
turned on without a phrase. All automated checks pass (Studio 93). On VM 159 with `Naddle-Setup-0.5.3.exe`: setup 29,
updater 18 (0.5.3 to a stand-in 0.5.4), tray and window 13, overlay 10, recording key 4, panel 6. The overlay's save
message first failed twice because the earlier one-device sound test had left the VM's settings with only one save
key; on clean settings it passes, and that test now puts the settings back. Voice clipping itself is still covered by
automated tests only.

## 0.6.0, 2026-12-08

Library: rename (F2), cards with the length and the time in words, play sessions, edits under their original,
clips opened from Recent clips, the saved message and Show clip, double-click and arrow keys, picking several clips,
Empty trash to the Windows Recycle Bin, Newest or Biggest. All automated checks pass (Studio 126). On VM 159 with
`Naddle-Setup-0.6.0.exe`: setup 29, updater 18 (0.6.0 to a stand-in 0.6.1), overlay 10, recording key 4, panel 6,
editor, and the Library 10 (`library-test.ps1`): three clips saved with the key, one renamed with F2 and found by
search, two moved to the trash and from there to the Recycle Bin, and posted clicks on the saved message opened that
clip, in a new Studio and in one already open. The first VM run found that Studio went blank when the viewer closed
(after a rename, an arrow key or another pick): the viewer's scroll effect returned `scrollIntoView`'s result, which
WebView2's Chromium now gives as a promise, and React called it on unmount. Fixed, with a test that returns a promise.
Tray and window passed 13 on the first build; on the final one it passed 12 of 13 in each of three runs, a different
"in front" check each time (Windows focus timing on the VM; the code that brings Studio forward did not change). The
panel needed a fresh VM session for 6 of 6. Not tried with a real game or by the owner yet.

## 0.7.0, 2026-12-14

Sound: a Music track in Automatic with separate tracks (`music_programs`, `Spotify.exe` to start), the programs
playing sound now offered wherever programs are listed, and the note on what separate tracks leave out. All automated
checks pass (Rust 328, Studio 132). On VM 159 with `Naddle-Setup-0.7.0.exe`: setup 29, updater 18 (0.7.0 to a
stand-in 0.7.1), overlay 10, recording key 4, panel 6, editor, the Library 10, and one output device
(`stems-test.ps1`, default sound settings, 8 of 8): a game with a profile (440 Hz), `Discord.exe` (1000 Hz) and
`Spotify.exe` (2500 Hz) playing at once. In the saved 30 s clip, measured per track with a narrow band-pass:

| Track | 440 Hz | 1000 Hz | 2500 Hz |
|---|---|---|---|
| Mix | -15.3 dB | -15.4 dB | -15.4 dB |
| Game | -15.3 dB | -48.5 dB | -66.1 dB |
| Voice chat | -41.5 dB | -15.4 dB | -57.9 dB |
| Music | -51.1 dB | -49.9 dB | -15.4 dB |
| Microphone | silent (no microphone) | | |

`naddle-doctor audio --playing` listed `game.exe`, `Discord.exe` and `Spotify.exe`, and not Naddle; Studio's Sound
page showed "Playing sound now" and offered `game.exe`, and not Naddle. Tray and window passed 12 of 13, failing "again, behind another window: in front", the same Windows focus
timing on the VM as in 0.6.0 (the code that brings Studio forward did not change). Not tried with a real game, a real
music player or by the owner yet.

## 0.8.0, 2026-12-14

Trim editor: Start here and End here (I, O, [ and ]), two large handles, one row per track with More, the shortcuts on
the buttons, Quick trim in the Library viewer, Move the original to trash after saving, the remembered Save as, size
limit and height, and the note on how far before the cut a full quality copy starts. Sound follow-ups from 0.7: the
voice chat and music lists offer no program that is on either list or is a game with a profile, the note says only the
first running program of each list is recorded, and a V2 import with the music track off has no Music track. All
automated checks pass (Rust 334, Studio 149). On VM 159 with `Naddle-Setup-0.8.0.exe`: setup 29, updater 18 (0.8.0
to a stand-in 0.8.1), overlay 10, recording key 4, panel 6, editor (new button names and More), the Library 10, one
output device 8 (`stems-test.ps1`; the levels matched 0.7.0's to 0.1 dB, and Studio offered none of the stand-ins
again), and the trim editor 8 (`trim-test.ps1`): a 31.5 s clip trimmed with Shift+Right, I and O to 0:05-0:20 saved
as a 16.0 s full quality copy ("The picture is not re-encoded, so it starts 1.0 s before your cut."), the original
moved to the trash from the editor, and Quick trim took 5 s off the new clip's end (11.0 s). Lengths by ffprobe on
the lead PC. The first full run failed both new checks for reasons in the test scripts, not in Naddle: a UI
Automation focus did not give the page the keyboard, so I and O never arrived, and a notification left by an earlier
test kept the front, so the stand-in game never came forward and no clip was saved. Both scripts now click first, as
a person would, and passed. Tray and window passed 12 of 13, failing "again, behind another window: in front", the
same Windows focus timing on the VM as in 0.6.0 and 0.7.0. Not tried with a real game or by the owner yet.

## 0.9.0, 2026-12-14

Settings: five tabs (Basics, Keys & overlay, Sound, Games, Advanced) with the Profiles page as the Games tab, games
picked from the programs with a window open, Browse for the clip folder, Save, Discard or Stay when leaving Settings
with unsaved changes, the restart note only when saving restarts the buffer, and a first-start card after Naddle sets
the quality recommended for the PC. Also: the Library's arrow keys no longer act while Quick trim has the focus. All
automated checks pass (Rust 336, Studio 179). On VM 159 with `Naddle-Setup-0.9.0.exe`: setup 29, updater 18 (0.9.0 to
a stand-in 0.9.1), tray and window 13 (12 in the last full run, failing "in front" once, the VM's focus timing
seen since 0.6.0; 13 on a rerun), overlay 10, recording key 4, panel 6, editor, the Library 10, one output device 8, the trim
editor 9 (`trim-test.ps1` now also reads the remembered Save as back: full quality copy, then smaller file for
sharing; Quick trim then cut the smaller file, about 15 s, to 10.0 s), the mixer check (Start with Windows on Basics,
noise suppression on Sound, saved), and Settings 30 (`settings-test.ps1`, on a fresh data folder, three runs in a row): the card showed,
the VM's quality was set to Low with `welcome_pending` false and the same values in Settings, not Custom; no card on
the next start; the five tabs in order; the restart note came with a changed Keep the last and went when it was put
back; leaving asked Save your settings? and Stay, Discard (file unchanged) and Save (file written) did what they say;
Running now offered the stand-in game and pressing it added its profile; Browse opened the Windows folder picker over
Studio, and a folder pasted into it came back into the field. The first full run found problems in the new and changed checks,
all in the scripts (a number field is a Spinner to UI Automation, the mixer is on Replay, the folder picker is a child
of Studio's window), and one in Studio: Browse sat inside the clip folder's label, so a screen reader heard "Clip
folder (full path) Browse"; it now sits beside the field. The final review then moved the focus to Stay when the leave question opens, so the question scrolls into view
on a long tab, and made the card say "picked for this PC" only when it was. The last full run, on the setup built after
that, passed everything above except one tray focus miss and the folder picker step: the picker's autocomplete took
keys from a typed path, so the check now pastes it and empties the box before picking. Not tried
with a real game or by the owner yet.

## 0.10.0, 2026-12-16

Add-ons: a page with Overlay and Mic clean-up built in and Voice clipping as a download, the recorder running
`naddle-voice.exe` and starting it again after a back-off, Install and Remove, Update now bringing an installed add-on
with it, and a one-time note on the Replay page. Also: a Settings save no longer undoes the quality picked on first
start, the leave question's Save checks what the Save button checks, and a few notes and headings say things more
exactly. All automated checks pass (Rust 345, Studio 203). On VM 159 with `Naddle-Setup-0.10.0.exe`: setup 29, updater
18 (0.10.0 to a stand-in 0.10.1), tray and window 12 of 13 (one of the two "again ... in front" checks missed in every
run, a different one from run to run, and each passed in at least two runs; the VM's focus timing seen since 0.6.0,
and Studio's single-instance code did not change), overlay 10, recording key 4, panel 6, editor, the Library 10, one
output device 8, the trim editor 9, the mixer check, Settings 30, and Add-ons 30 (`addons-test.ps1`): the setup alone
installed no add-on; a download whose checksum did not match was refused with a message, and nothing was installed or
switched on; Install put the served file in the program folder with its SHA-256, turned Voice clipping on, and the
add-on ran from there; GitHub (a local stand-in) was asked only for the release list, `SHA256SUMS.txt` and the add-on;
no voice problem showed on the card while it listened; stopping the add-on showed "Voice clipping stopped. It starts
again in 5 s.", a new one ran within 15 s, and the recorder kept running; killing the recorder ended the add-on
within 5 s, and both ran again when the recorder was started; Remove stopped it, deleted the file, turned
Voice clipping off and kept the phrases, with the recorder still running; after Install again, Update now to the
stand-in 0.10.1 replaced the add-on with that release's copy.

Costs, measured on the VM (8 cores of an Intel Xeon E5-2697 v3, 8 GB) and shown on the cards: Voice clipping 11 MB of
private memory and 0.3 to 0.4% of the whole processor while listening; Mic clean-up under 1 MB, and a difference of
-1.4 to +1.4% processor across six benchmark pairs, shown as under 2%; the download is 0.6 MB. The Overlay was not
measured, because the VM has no game for it to draw over.

The runs found problems only in the test scripts, none in Naddle. The Add-ons check overwrote its version variable,
because PowerShell names ignore case. The add-on built beside the setup was installed by every setup run, which is by
design: the setup takes `naddle-voice.exe` from its own folder. The overlay check's panel key clashed with a recording
key left from an earlier run, so the recorder set the settings aside as damaged, which is right, and the check now
clears the clash. The tray check typed into the Run box before it was up and its autocomplete ate keys; it now pastes.
The final review then made the README say that only Update now brings a newer add-on (after a setup run by hand,
Install again is needed) and made a voice start error show one tray message rather than one on every retry; on the
setup built after that, setup 29, updater 18 and Add-ons 30 passed again.
Not tested: a spoken phrase saving a clip (nobody spoke into the VM's microphone), and Naddle with a real game or by
the owner.

## 0.10.1, 2026-12-17

Auto Game picks the game. A chat or music program that went full screen (a stream watched full screen in Discord, a
music app's full-screen player) was recorded instead of the game, with the overlay over it, and a game in a window was
not found. Now Discord and the programs on the voice chat and music lists, launchers (Steam, the Riot, EA, Epic,
Ubisoft, GOG, Battle.net, Rockstar and Minecraft launchers, Playnite) and common tools sold on Steam are never the game
unless they have a profile; a program installed as a game (a Steam library, an Xbox games folder, an Epic install) or
one Windows' Game Bar has seen as a game counts even in a window, but not its crash reporters, anti-cheat helpers or
installers; a maximized window with a title bar no longer counts as full screen; a better match takes over from the
first pick (a profile over everything, then a known game that fills its monitor, then one that is either); and for 60 s
after a game closes only a full-screen known game or one with a profile replaces its kept replay. The recorder prints
the file name of the program it starts recording. All automated checks pass (Rust 371, Studio 203). On VM 159 with
`Naddle-Setup-0.10.1.exe`: setup 29, updater 18 (0.10.1 to a stand-in 0.10.2), overlay 10, recording key 4, panel 6,
Add-ons 30, and the new game check 6 (`gamepick-test.ps1`, with stand-in programs: a full-screen `Discord.exe` was not
recorded, a windowed program in a Steam library folder was, a full-screen one in a Steam library took over from it,
and neither the windowed one nor Discord took it back). Earlier on the same build: tray and window 12 of 13 (the known
focus timing), the Library 10, one output device 8, the trim editor 9, Settings 30 and the mixer check. On a real PC,
read-only: the Steam, EA, Riot and Titanfall 2 games installed there were all found as games, and Discord, the music
app, Steam, the browser and the launchers were not. The overlay check had failed because the VM had saved 43 Notepad
windows that Notepad reopened and brought forward one after the other; the checks now close Notepad with no windows
saved. Not tested: a real game on the VM, and Naddle with a real game by the owner.
