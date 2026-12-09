# Naddle V3: UX and feature audit (2026-12-08)

Read-only audit of `release/0.5.3` (4298be9) to feed a brainstorm. Nothing was built or run. File:line refer to
that commit. Sizes: S = up to a day, M = a few days, L = more.

**Weighting.** The owner sends clips to Discord after saving (not TikTok, not a pro editor). Their own pain points:
(1) finding clips later: the Library gets messy and clips are hard to tell apart, (2) trimming is clunky, (3) settings
are confusing. Getting clips into Discord was not one of them. Most of this document is about those three.

**Outside evidence (brief).** `docs/v3/RESEARCH-FEATURES.md` and `RESEARCH-AUDIO-EDITOR.md` already cover the
competitors. Reddit is still unreadable to the fetcher. New this time:
- Medal organizes its library with filters and hashtags, and added a date scrollbar "for finding clips by date"
  after users asked; Ctrl+A bulk-selects up to 50 clips
  ([filter](https://support.medal.tv/support/solutions/articles/48001158191-how-to-filter-clips),
  [manage](https://support.medal.tv/support/solutions/articles/48001158190-how-to-manage-and-delete-clips-on-medal)).
- Medal's own blog said its old editor felt "outdated and slow"
  ([blog](https://blog.medal.tv/posts/the-new-and-improved-medal-video-editor)). One user on Medal's feedback board
  had 300+ GB of clips because every trim made a new file (search summary of feedback.medal.tv, one report).
- Outplayed groups clips by session and match, and Moments by game and tag
  ([Overwolf](https://support.overwolf.com/support/solutions/articles/9000188179-what-is-outplayed-),
  [Moments](https://steelseries.com/gg/moments)).
- NVIDIA complaints are mostly about Instant Replay turning itself off and blurry recordings, not about the gallery
  ([BGR](https://bgr.com/2222483/5-solutions-nvidia-instant-replay-issues/)).

---

## 1. Walkthrough as a new user

### Install and first start
1. Setup runs, starts the recorder and offers "Open Naddle" (`scripts/setup/naddle.iss:81-83`). Good.
2. Studio opens on **Replay** (`App.tsx:18`), which shows the state, a buffer bar, length choices, a mixer and
   "Recent clips". Fine for the first minute. After that, people open Studio to find a clip, not to look at the
   buffer.
3. **Quality looks wrong at once.** The defaults are native height, 60 fps and 20 Mbps (`config.rs:138-148`), but
   the presets are Native at 30 Mbps and so on (`GeneralTab.tsx:13-18`). So a fresh install shows **"Custom"**
   (`presetOf`, `GeneralTab.tsx:21-28`) before the user has changed anything. "Recommended for this PC" exists
   (`GeneralTab.tsx:265`) but is never run, so a laptop with integrated graphics starts at native 60 fps.
4. Nothing on the first screen tells the user where clips go or that the keys are Ctrl+Shift+F8/F9/F10/F11. The key
   line is a long grey note (`Replay.tsx:92`).

### First clip
5. In a game, Ctrl+Shift+F9 plays a sound and the tray shows a balloon. **Clicking the balloon opens Studio on the
   Replay page, not on the clip** (`tray.rs:454`, `TrayAction::OpenStudio`).
6. In "Recent clips" a click goes to the Library **with nothing selected** (`Replay.tsx:108`), so the user hunts for
   the clip they just clicked.

### Finding it later (pain point 1)
7. Every clip is named `<game> <yyyy-mm-dd hh-mm-ss>` (`lifecycle.rs:874-877`). On a card that shows the game twice
   (name and subtitle, `Library.tsx:127-131`), and the 220 px card cuts the name off (`styles.css:107,111`). Ten
   Valorant clips look identical apart from the picture.
8. **No rename in Studio.** `naddle_core::rename_clip` exists (`library.rs:352`) but only voice naming uses it
   (`app.rs:554`). Studio has no command for it (`host.ts:6-53`). Search (`Library.tsx:9-18`) is therefore almost
   useless: it can only match the game and a timestamp.
9. **Cards show no length.** `ClipFile` has no duration (`library.rs:218-262`), so a 10 s clip and a 20 min
   recording look the same.
10. **The thumbnail is taken at one third of the clip** (`thumbnail.rs:98`). An instant replay ends at the moment
    the key was pressed, so the action is usually near the end. The picture often shows the boring walk-up.
11. Only one sort (newest first) and no grouping. Dates show as "3 h ago", then a bare date after 24 h
    (`format.ts:14-21`). There is no "Today / Yesterday / that evening's session".
12. The viewer appears above the grid (`Library.tsx:115`). Clicking a card far down shows the player off-screen.
    There is no double-click to edit and no arrow keys between cards.
13. Markers show as plain text, "Markers: 0:12, 0:40" (`Library.tsx:150`), and cannot be clicked.
14. Edited copies are new files named "… edited" and "… shared" (`edit_commands.rs:173-181`), next to the original
    and not linked to it. Each trim adds one more look-alike card, which is the Medal 300 GB complaint.
15. **Trash is a dead end.** The Trash shelf only offers Restore (`Library.tsx:154-158`). Trashed clips never count
    toward the storage limit (`storage_limit.rs:12,15`), and nothing empties them. They pile up in `.trash` until the
    user finds that folder in Explorer.
16. No multi-select, so cleaning up 40 clips is 80 clicks.
17. The empty Library says "Save a replay with Ctrl+Shift+F8" even if the keys were changed (`Library.tsx:119`).

### Trimming (pain point 2)
18. Getting there takes two clicks: select the card, then press Edit (`Library.tsx:164`).
19. The editor opens in full multitrack mode: video, a Save as panel, toolbar, a hint paragraph, then a timeline
    with **six controls under every track** (Volume, In mix, Mute, Clean up voice, Stereo/Mono, Balance,
    `Editor.tsx:294-329`). With four tracks the trim lane is a small strip in a tall page.
20. **No scrubbing.** The ruler, lane and strips seek only on pointer-down (`Timeline.tsx:76,83,92,111`). Dragging the
    playhead does nothing, so finding the moment means click, click, click or arrow keys at 0.1 s.
21. **No "start here / end here".** The most common trim, cutting the start to the current frame, needs a drag on a
    thin handle or S plus Delete on the left part (`Editor.tsx:196-216`). There are no I/O or [ ] keys and no buttons.
22. A full-quality copy starts up to one keyframe early (2 s by default). The UI says so in a note and with thin lines
    (`Editor.tsx:400-403`), but never as a number ("starts 1.4 s before your cut").
23. The Save-as choice, size limit and height reset each time (`Editor.tsx:38-42`).
24. After saving, "Show clip" opens Explorer (`Editor.tsx:455`) instead of the new clip in Library. There is no
    "keep only the trimmed one" option either, so the original stays and the Library grows.

### Settings (pain point 3)
25. Settings is split oddly across four places:
    - **General** (`GeneralTab.tsx:212-361`): source, privacy, replay, buffer, preset, encoder, codec, storage
      folder, reserve, never-record, hotkeys, voice clipping, overlay, V2 import.
    - **Sound** (`SoundTab.tsx`): Automatic or own channels, with the save sound in the middle of that choice
      (`SoundTab.tsx:94`).
    - **Advanced** (`AdvancedTab.tsx`): microphone clean-up (`:82`), sync, cursor, bitrate mode, keyframes,
      **storage limit** (`:161`), updates (`:182`) and **Start with Windows** (`:185`).
    - **Profiles** (`Profiles.tsx`), a top-level page with its own Save (`:129`).

    The two Storage sections are on different tabs. Start with Windows and the storage limit are basic settings
    filed under Advanced. Hotkeys, the most-changed setting, come after five other sections.
26. **Settings has no unsaved-changes guard.** Switching to Library throws edits away without asking. Only the editor
    asks (`App.tsx:79-82`).
27. Users have to type .exe names in four places: Never record (`GeneralTab.tsx:334`), voice programs
    (`SoundTab.tsx:129`), program channels (`ChannelList.tsx:55`) and the profile program (`Profiles.tsx:51`). Most
    people don't know them (`VALORANT-Win64-Shipping.exe`).
28. The clip folder is a bare text field, "full path" (`GeneralTab.tsx:321`), with no Browse.
29. A hotkey that clashes with another Naddle hotkey is only rejected on Save, as an error in the bottom line
    (`config.rs:318-330`). It is not marked next to the key.
30. Jargon a gamer won't know: "In mix" (Mixer and editor), "Keep it in: Memory / Disk", "Auto Game",
    "Keyframe every", "Variable / Steady". The Advanced ones are fine; "In mix" is on the main page.
31. "Changing capture or quality restarts the buffer" (`Settings.tsx:62`) is shown always, even when nothing like
    that changed.

---

## 2. UX fixes (ranked by value for effort)

| # | What | Why | Size | Where |
|---|---|---|---|---|
| 1 | **Rename in Library**: a name field in the viewer, F2 and Enter | Without it clips can't be told apart, and search is dead. The core function already exists | S | new `rename_clip` command in `commands.rs` (through `checked`), `host.ts`, `Library.tsx` Viewer |
| 2 | **Readable cards**: drop the game from the shown name when the folder says it, show length, show "Today 21:14" | Clips become distinguishable at a glance | S (length: S-M, see D1) | `Library.tsx:123-134`, `format.ts` |
| 3 | **Thumbnail near the end**: last marker, else about 3 s before the end, for unedited replays | The picture shows the play, not the walk-up | S | `thumbnail.rs:98` (bump a thumbnail version so old ones regenerate) |
| 4 | **Every "open clip" opens that clip**: Recent clips, the balloon click and the editor's after-save button select it in Library | Fewer dead ends right after saving | S | `Replay.tsx:108`, `Editor.tsx:455`, `tray.rs:454` plus a `--clip`/`--latest` argument in Studio `main.rs` |
| 5 | **Scrub and set ends at the playhead**: drag on the ruler and strips to scrub; "Start here" and "End here" buttons, keys I and O (or [ and ]) | The most common trim becomes one key press | S | `Timeline.tsx` (pointer-move while down), `Editor.tsx` keys and toolbar, `timeline.ts` (`setEdge` on the part under the playhead) |
| 6 | **After a trim, offer "Move the original to trash"** next to Show and Copy | Stops the duplicate pile-up | S | `Editor.tsx:451-459` |
| 7 | **Empty trash**, to the Windows Recycle Bin, with a count and size | Trash currently grows forever and is excluded from the limit | S | `Library.tsx` Trash shelf, reuse the Recycle Bin move the storage limit uses |
| 8 | **Defaults match a preset, and the first start applies "Recommended for this PC"** once | No "Custom" on a fresh install, and weak PCs start light | S | `config.rs:138-148` or `GeneralTab.tsx:13-18`; first-start flag beside `record_key_offered` |
| 9 | **Unsaved-changes guard for Settings and Profiles**, reusing the editor's `leave()` dialog | Edits are lost silently today | S | `App.tsx:79-82`, `useConfig.ts` reports `changed` |
| 10 | **Open Studio on Library** when there are clips; the nav pill already shows the recorder state | People open Studio to find clips | S | `App.tsx:18` |
| 11 | **Library basics**: open the viewer in place or scroll it into view, double-click to edit, arrow keys between cards, clickable markers | The things people expect from any file grid | S | `Library.tsx:115,125,150` |
| 12 | **Mark duplicate keys inline**, next to "In use by another program" | The user sees the problem before Save fails | S | `GeneralTab.tsx` `KeysInput` gets the other own chords |
| 13 | Show the real save key in the empty Library; show the restart note only when capture or quality changed | Small honesty fixes | S | `Library.tsx:119`, `Settings.tsx:62` |
| 14 | **Remember editor choices** (copy or share, MB, height) in localStorage | Repeat trims stop resetting | S | `Editor.tsx:38-42` |
| 15 | Say how early a full-quality cut starts as a number | The keyframe note is abstract today | S | `Editor.tsx:400-403` using `earlyStarts` |

---

## 3. Feature deepening (make what exists better)

**D1. Library you can find things in** (pain 1, highest value). Together with fixes 1-4:
- **Group by day, then by play session**: a header row such as "Tuesday 8 Dec · Valorant · 21:02-23:40 · 14 clips",
  where a session is clips of one game less than about 30 min apart. Front end only, using `modifiedMs` and `game`.
  This is the Outplayed idea without match APIs. S, `Library.tsx`.
- **Duration on cards**: `thumbnail.rs` already reads `MF_PD_DURATION`. Write it beside the thumbnail, or into the
  info file at save time, and return it in `ClipFile`. S-M, `library.rs` scan and `thumbnail.rs`.
- **Link edits to their original**: record `edited_from` in the info file. The Library shows an "Edited" tag and can
  fold edits under their original. S-M, `library.rs` `ClipInfo` and `edit_commands.rs`.
- Sort by "Biggest" next to "Newest", for clean-up. S.

**D2. A trim-first editor** (pain 2). Most edits are "cut the start and end, maybe turn the friend down". Open the
editor in that shape:
- One kept part, two big handles, scrubbing, Start here / End here (fix 5), and Save. Split, Remove part and zoom stay
  in the toolbar but are not needed.
- Track controls fold into one row per track (name, volume, mute). Mono, balance, Clean up voice and In mix go behind
  a "More" toggle per track. This removes four of the six controls per track (`Editor.tsx:294-329`).
- Move the keyboard hint paragraph (`Editor.tsx:390`) into button tooltips and the shortcuts into labels ("Split (S)").
- Optional, M: **Quick trim inside the Library viewer**: a two-handle bar under the player and "Save trimmed", for
  the 80% case without leaving Library. Reuses `buildRequest` and `exportEdit` with all tracks unchanged.

**D3. Settings a gamer can read** (pain 3). Regroup without adding anything:
- **General**: what to record, replay length, quality preset (with Recommended), the clip folder with Browse, Start
  with Windows and the storage limit. These are the basics.
- **Keys and overlay**: hotkeys first, then the overlay, then voice clipping (also a trigger).
- **Sound**: the mode, devices and channels, then microphone clean-up and sync (moved from Advanced), and the save
  sound last.
- **Advanced**: encoder, codec, buffer place, bitrate mode, keyframes, cursor, reserve space, never-record, Updates and
  V2 import.
- **Games**: Profiles as a Settings tab sharing the one Save. One fewer top-level page, and Profiles were already
  half settings.

  M, mostly moving JSX. `Settings.tsx`, `GeneralTab.tsx`, `SoundTab.tsx`, `AdvancedTab.tsx`, `Profiles.tsx`,
  `App.tsx:11`.
- **Program picker**: a "Choose a running program" dropdown beside each .exe field, listing processes that have a
  window or an audio session. The text field stays for anything not running. S-M: one read-only Tauri command (list
  processes; no other-process memory, so within the anti-cheat rule). Used in four places (walkthrough item 27).
- **"Add a profile for this game"** on the Replay page when a game is being recorded, filling the program field from
  what Auto Game already detected. S, `Replay.tsx` and the status detail.

---

## 4. New features worth adding (at most 6)

| Feature | User problem | Why it is not slop | Size | Risks | Where |
|---|---|---|---|---|---|
| **N1. Select many and clean up**: Ctrl and Shift click, a Select button, "Move to trash", plus "Select all not-favorite clips older than…" for the current filter | Cleaning a messy Library one clip at a time | Every file manager has it, and Medal users rely on Ctrl+A. Front end over the existing `trash` | S-M | Must never delete for good: trash only, with a count shown | `Library.tsx`, the `trash` command in a loop |
| **N2. Open last clip** in the tray menu, plus an optional hotkey | "Where did the clip I just took go?" | One menu item, no new window, uses fix 4's argument | S | none | `tray_view.rs`, `tray.rs`, Studio `--latest` |
| **N3. First-start card** (shown once, closable): "Naddle is recording. Ctrl+Shift+F9 saves the last minute. Clips go to <folder>. Quality: <preset> for this PC." with Change buttons | A new user doesn't know the keys, the folder or the quality choice | It replaces reading Settings. It is shown once, then gone | S | none; keep it to one screen with no steps | `Replay.tsx` or `App.tsx`, a flag in the config |
| **N4. Marker names with a quick label**: after a marker hotkey, the marker can be named later in the editor or viewer, and the Library search finds named markers | Long recordings are hard to search | Extends markers and search, which exist; local text in the info file | S-M | Keep it as plain text, not a tag system | `library.rs` `ClipInfo.markers`, `Library.tsx` |
| **N5. "Keep only this part" on a recording** (session clips): mark spans in a long recording and save each as its own clip in one go | The 20-minute recording nobody opens again | Reuses split and export; finds clips without AI | M | Export time on weak PCs: run copies one after another with progress | `Editor.tsx` (export each part as its own request), `edit_commands.rs` |
| **N6. Merge back-to-back saves** (two presses within the window make one longer clip) | Panic double presses make two overlapping, near-identical clips | Fewer duplicates by default; the buffer already holds the frames | M | Recorder logic; the second press must not delay the first save's feedback | `lifecycle.rs` save path; from `RESEARCH-FEATURES.md` "Ideas beyond competitors" |

### Don't add

- **Cloud upload, share links, accounts, or Discord bots and webhooks**: they break "fully local, network only on
  Check for updates". Copy to clipboard already covers Discord.
- **AI highlights or auto-clipping by machine learning**: CPU and GPU cost on weak PCs, a model download, and
  unreliable results (Segra #106 in the research). Markers and voice clipping cover it locally.
- **Game-event auto clips through Overwolf or the game's memory**: they need injection or third-party platforms,
  against the anti-cheat rule. Official local APIs (CS2 GSI) only if the owner asks for one game.
- **Montage editor, text, stickers, transitions, music, filters**: that is the pro-editor scope the owner ruled out,
  and it bloats Studio. Trim, mix and export are the job.
- **Hashtag and tag system**: rename, search and session grouping solve finding with less UI. Tags are one more
  thing to keep up.
- **Webcam overlay or recording**: a new capture path and privacy risk for a replay tool.
- **Automatic update checks, "what's new" pop-ups, telemetry, crash upload**: forbidden by the owner's rule, and
  they feel like ads.
- **Settings search**: with four tabs after D3 it is a band-aid for bad grouping.
- **Themes and accent colours**: the flat design is the identity, and themes are maintenance for nothing.
- **Vertical auto-reframe or TikTok presets**: the owner shares to Discord, and the manual 9:16 crop already exists.
- **A drawn-in-game overlay** (anything beyond the current ordinary window): this is the anti-cheat line.
