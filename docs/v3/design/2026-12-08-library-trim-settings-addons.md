# Library, trim editor, settings and add-ons (0.6, 0.8 and 0.9)

Status: approved design, 2026-12-08. Evidence and file references: `2026-12-08-ux-feature-audit.md` in this folder.

## Goal

Make what Naddle already does easier to use before adding more. The owner sends clips in Discord and named three
problems: finding clips later, clunky trimming, and confusing settings. Optional features become add-ons that stay off
until installed, each showing what it costs when on, so the base app stays small and light.

Rules for all three releases:

- Fully local. The network is used only when the user presses Check for updates, Update now, or an add-on's Install.
- Nothing is deleted for good: clean-up goes to Naddle's trash, and emptying the trash goes to the Windows Recycle Bin.
- No injection, hooks, simulated input, other-process memory, or drawing inside a game (`scripts/check-anticheat.ps1`).
- Flat design, plain words. Claim only what `VALIDATION.md` records.
- One release per part, each with its full VM run, so each can be tried before the next starts.

Not added, on purpose: cloud upload, accounts, Discord webhooks, AI highlights, game-memory event clips, tags, a
montage editor with effects, webcam, themes, settings search, automatic update checks, telemetry.

## 0.6: Library

**Telling clips apart**

- Rename in the clip viewer: a name field, F2 to edit, Enter to save, Esc to cancel. A new Studio command calls the
  existing `naddle_core::rename_clip`. Names keep the existing rules (no reserved names, no path characters); the
  thumbnail, markers and info files move with the clip. Search matches the new name.
- Cards show the name without the game when the folder already says it, the length (`0:30`, `12:04`) and a readable
  time: "Today 21:14", "Yesterday 21:14", "Mon 21:14", then the date.
- Length: written once into the clip's info file at save, edit or first scan (`thumbnail.rs` already reads the
  duration) and returned in `ClipFile`.
- Thumbnail at the last marker, else about 3 s before the end, for unedited replays. Bump the thumbnail version so old
  ones are made again once.
- Sessions: a header row per play session, "Tuesday 8 Dec · Valorant · 21:02-23:40 · 14 clips". A session is clips of
  one game less than 30 minutes apart. Computed in the front end from `modifiedMs` and `game`; nothing to set up.
- Edits record `edited_from` in their info file. The Library shows an "Edited" tag and lists edits under their original.

**Moving around**

- Every "open clip" opens that clip in the Library: Recent clips, the "Clip saved" balloon, and "Show clip" after an
  edit. The balloon opens exactly the clip it announced: the recorder passes it in its status to an open Studio, or
  starts Studio with a `--clip` argument.
- Double-click a card to edit, arrow keys between cards, the viewer opens in view, markers are clickable and seek.
- Studio opens on the Library when there are clips.

**Cleaning up**

- Ctrl-click and Shift-click selection, a Select button, Move to trash, and "Select clips older than..., except
  favorites" for the current filter.
- Empty trash: shows the count and size, then moves the files to the Windows Recycle Bin (reuse the move the storage
  limit uses).
- Sort: Newest (default) or Biggest.

**Ride-along fixes**

- The editor timeline scrubs while dragging (ruler, lane and playhead).
- The empty Library shows the real save key.

**Tests**: unit tests for session grouping, the readable time, rename (including the files that move with it and a
name clash), the thumbnail position, trash and empty trash. Studio tests for selection, rename and the open-clip paths.
New VM check `library-test.ps1`: save three clips, rename one and find it by search, select two and move them to the
trash, empty the trash and find them in the Recycle Bin, open a clip from the balloon. Then the full VM run.

## 0.8: Trim editor

The editor opens for the common case: cut the start and end, maybe turn a track down.

- One kept part with two large handles. Dragging anywhere on the timeline scrubs.
- Start here / End here buttons, keys `I` / `O` and `[` / `]`. Space plays and pauses; arrows step.
- One row per track: name, volume, mute. Mono, balance, Clean up voice and In mix go behind a per-track More toggle.
- The hint paragraph goes; shortcuts are shown on buttons ("Split (S)"). Split and Remove part stay in the toolbar.
- Quick trim in the Library viewer: a two-handle bar and Save trimmed, all tracks unchanged. Uses the same request
  builder and export as the editor.
- After saving: Show clip opens the new clip in the Library; Move the original to trash sits next to it.
- The Save-as choice, size limit and height are remembered between edits.
- A full-quality copy that must start at a keyframe says by how much: "starts 1.4 s before your cut".

**Tests**: unit tests for the handles, the keys, remembered choices and moving the original to trash. VM check
`trim-test.ps1`: trim a clip with the keys, check the new file's length, move the original to trash, quick trim from
the Library.

## 0.9: Settings and add-ons

**Settings in five tabs**

| Tab | Contents |
|---|---|
| Basics | What to record, replay length, quality preset, clip folder with Browse, storage limit, Start with Windows |
| Keys & overlay | All hotkeys, overlay switch, panel key |
| Sound | Automatic or own channels, microphone, mic clean-up, save sound |
| Games | Today's Profiles page; games are picked from running programs (typing an .exe name stays possible) |
| Advanced | Encoder, codec, bitrate, keyframes, sync, cursor, updates |

- Leaving with unsaved changes asks: Save, Discard, Stay.
- The restart note shows only when a changed setting needs it.
- First start: one card, shown once: "Naddle is recording. <save key> saves the last <n> s. Clips go to <folder>.
  Quality: <preset>, picked for this PC." Each part has a Change button. "Recommended for this PC" runs once on its own.
- That first-start step sets a real preset, which also ends the "Custom" a fresh install shows under Quality preset.

**Add-ons page** (next to Library and Settings)

- Built-in cards: Overlay and Mic clean-up, each with an on/off switch and its measured cost when on.
- Download cards, starting with Voice clipping: what it does, download size, measured cost when on (memory, CPU, and
  what it was measured on), version, Install / Remove.
- Install, only when pressed: download the add-on from the same GitHub release as the installed Naddle version, check
  it against that release's `SHA256SUMS.txt` (the updater's code), refuse a mismatch or another version, place it in
  the program folder, turn it on. Nothing else is fetched.
- Remove: stop it, delete its files, hide its settings. Its settings stay in the config so a reinstall keeps them.
- Update: Naddle's own update also replaces installed add-ons from the new release, so versions never drift. An add-on
  from another version is not started; its card says Install again.
- Running: an add-on is its own program. The recorder starts it while it is installed and on, and stops it otherwise.
  Voice clipping becomes `naddle-voice.exe`: it listens and sends "save the last n seconds" and "rename this clip"
  through the recorder's command pipe (`naddle-ipc`; a rename command is added, with the same checks as Studio's). If it
  crashes, the recorder keeps recording and the card says so; it is restarted with the existing back-off.
- Existing voice clipping users (0.5.3): a one-time note, "Voice clipping is now an add-on. Install it to keep using
  it." Their phrases are kept.
- The setup and the release gain one file per add-on, listed in `SHA256SUMS.txt`. The setup does not include add-ons.

**Tests**: unit tests for the add-on list, checksum and version checks, install and remove against a fake GitHub on
localhost (as `update-test.ps1` does), the voice program's commands, and the settings guard. VM check
`addons-test.ps1`: install voice clipping and see the recorder start it, remove it and see its files gone with the
recorder still running, a damaged download refused with nothing installed, and Naddle's update replacing the add-on.
Measure each add-on's memory and CPU on the VM for its card.

## Order and done

0.6, then 0.7 (sound: the music track, `2026-12-14-sound-music-track.md`), 0.8 and 0.9, each its own branch, pull request and pre-release. A release is done when all automated checks pass,
its new VM check and the full VM run pass, `VALIDATION.md`, `HANDOFF.md` and the release notes say what was tested, and
the owner has tried it.
