# Naddle V3: what users still ask for, Advanced pages, export limits, gaps (research, 2026-12-03)

Read-only web research. Nothing was built or run. Labels: [src] stated on the linked page, [snip] only seen in a
search summary (page itself would not load), [inf] my inference, "not found" means I looked and saw nothing.
Many first-party pages returned 403 or 404 to the fetch tool (Discord support, help.x.com, TikTok support,
Steam help, Overwolf support, Segra repo page). Reddit was not tried (blocked in the earlier research).
Naddle status comes from `RESEARCH-FEATURES.md`, `VALIDATION.md` and the plan, not from the code.

## 1. What people still ask for or complain about

Ranking is by how many separate first-party threads or issues show it. Nobody publishes vote counts I could
read, so it is a count of sources, not of votes. Segra's issues page showed no reaction counts (all 25 listed
were closed).

| Rank | Ask or complaint | Where it shows up | Naddle |
|---|---|---|---|
| 1 | Instant Replay switches itself off, or settings reset | Many NVIDIA GeForce forum threads, incl. settings not kept after reboot on a recent NVIDIA App update; causes named: protected apps open, Highlights off, no disk space, folder permissions [snip] https://www.nvidia.com/en-us/geforce/forums/geforce-experience/14/445480/fix-for-instant-replay-keeps-turning-off/ and https://www.nvidia.com/en-us/geforce/forums/instant-replay-recording/15/556599/instant-replay-settings-reset/ | Has no auto-off, but low disk and a failed device are untested (VALIDATION). Needs a visible "why is it not recording" status. |
| 2 | Separate audio tracks (game, mic, chat app) | About ten Steam Client Beta threads https://steamcommunity.com/groups/SteamClientBeta/discussions/5/4416424085344521475/ ; Segra #43, #86, #89, #137 https://github.com/Segergren/Segra/issues ; AMD asks for one file not a second .m4a https://community.amd.com/t5/general-discussions/amd-instant-replay-saving-separate-tracked-audio-in-separate-m4a/td-p/631649 ; Medal shipped it 21 Apr 2026 https://medal.tv/changelog | Has it (mix, game, voice, mic). Track names missing in MP4. |
| 3 | Pick fps, resolution, bitrate, codec | Steam beta thread https://steamcommunity.com/groups/SteamClientBeta/discussions/5/6918175214328629749 ; Steam staff said H.264 forced 1080p until HEVC [snip]; Medal exposes 24 to 144 fps, 3M to 100M https://support.medal.tv/support/solutions/articles/48001159618-video-quality-settings-guide | Has presets, output height, HEVC. No fps over 60 verified. |
| 4 | Export fails, or exported clip is choppy or too compressed | Steam beta bug thread, still failing after a patch https://steamcommunity.com/groups/SteamClientBeta/discussions/5/4840897228421677832 ; Medal "uploads keep original quality" fix https://medal.tv/changelog | Trim is stream copy, so no re-encode risk. No re-encode export exists. |
| 5 | Audio missing, delayed or out of sync in clips | AMD forum: delay, no sound until PC restart [snip] https://community.amd.com/t5/general-discussions/amd-radeon-relive-audio-delay/td-p/632673 ; OBS manual options for timestamps https://jp9000.github.io/OBS/settings/advancedsettings.html | Test with a click in plan A3 (20 ms). Real-game sync is unmeasured. |
| 6 | Black or green clips, silent failed saves, wrong footage | AMD forum threads [snip] https://community.amd.com/t5/pc-drivers-software/relive-instant-replay-not-working-properly/td-p/477653 ; Overwolf suggests "Shared Texture Compatibility Mode" for black frames on two-GPU PCs [snip] | Adapter choice is in plan A1. Save errors must reach the user. |
| 7 | Per-game control and disk limits: background recording only for chosen games, one global cap, auto-delete old | Steam thread https://steamcommunity.com/groups/SteamClientBeta/discussions/5/4630357120384084847 ; Segra #261, #92, #163, #173, #270 ; Medal storage usage and Trash (Nov 2026) https://medal.tv/changelog | Auto Game and per-game folder exist. Storage budget: not found in current docs. |
| 8 | Hotkeys beyond keyboard (mouse, controller), tap vs hold | Medal Aug 2026 https://medal.tv/changelog | Keyboard only. Mouse side buttons need Raw Input (earlier doc). |
| 9 | Game stutter or crash when the recorder is on | AMD [snip] https://community.amd.com/t5/pc-drivers-software/relive-instant-replay-causing-game-stutter/m-p/654813/highlight/true ; Segra 1.9.6 fixed high GPU use with display scaling over 100% [snip] https://windowsforum.com/news/segra-1-9-6-fixes-intel-recording-failures-and-high-gpu-usage-with-windows-display-scaling.450240/ | No injection. GPU priority untested. |
| 10 | HDR looks wrong | Segra #247 HDR to SDR profile (closed) | Built and checked on one HDR screen. |
| 11 | Replay should keep one buffer after a save, not restart | Segra #268 (closed) | Not found whether Naddle keeps the buffer after save; check. |
| 12 | Feedback on save (sound, tray status) | Segra #150, #119 | Has save sound and toast. |
| 13 | Game Bar limits: no desktop or Explorer capture, nothing in some full-screen Vulkan/OpenGL games | https://learn.microsoft.com/en-us/gaming/game-bar/known-issues (Vulkan/OpenGL part is [src]; desktop/Explorer part is [snip]) | Display mode records any screen. Exclusive full screen is untested. |

Not found for: SteelSeries Moments, Outplayed, OBS replay buffer with counts. OBS forum threads ask for per-source buffers
and for replays that do not overwrite each other (https://obsproject.com/forum/threads/replay-buffer-saves-over-last-replay.162668/ [snip]);
saved length varies because saves start at a keyframe (https://obsproject.com/forum/threads/replay-length-varies-erratically.182514/ [snip]).
Medal complaint boards (feedback.medal.tv) were not readable. Do not treat the table as a vote result.

## 2. "Advanced" pages

### OBS
Output (Advanced) recording encoder fields, per OBS's own guide https://obsproject.com/kb/advanced-recording-settings-guide :
NVENC: Rate Control (Constant QP, 16 to 23), Keyframe Interval 2, Preset P5, Tuning High Quality, Multipass Mode, Profile,
Look-ahead off, Adaptive Quantization on, B-frames 2. x264: Rate Control CRF, CPU Usage Preset, Profile, Tune.
AMD: Rate Control CQP, Preset, Max B-frames 0. Quick Sync: ICQ, Target Usage, Latency, B-Frames.
More NVENC names (OBS 31): keyint, B-frame count, lookahead depth, "Variable Bitrate with Target Quality" (quality mode with a
bitrate cap), Split Encode (Ada GPUs), Max Bitrate, VBV buffer https://obsproject.com/kb/advanced-nvenc-options
Replay buffer: Maximum Replay Time, Maximum Memory (GUI cap about 75% of RAM [snip], https://obsproject.com/forum/threads/replay-buffer-maximum-memory-supported.167531/).
Advanced page, exact names from a mirror of OBS help text https://github-wiki-see.page/m/Fenrirthviti/obs-studio/wiki/OBS-help-text :
General: Process Priority. Video: Renderer, Color Format, YUV Color Space, YUV Color Range. Audio: Audio Monitoring Device,
Disable Windows audio ducking. Recording: Filename Formatting, Overwrite if file exists, Replay Buffer Filename Prefix/Suffix.
Stream Delay, Automatically Reconnect, Network (Bind to IP, low latency), Sources (browser hardware acceleration),
Hotkeys (disable when main window in focus). Older page (https://jp9000.github.io/OBS/settings/advancedsettings.html) also lists
Use CFR, Allow 61-120 FPS entry, Use Mic QPC timestamps, Force desktop audio to use video timestamps, Scene Buffering Time,
Custom encoder settings. That page is old; some names may have moved.

### NVIDIA App
Only third-party descriptions loaded [snip]: video quality, resolution, fps, bitrate, replay length (slider up to 20 minutes), codec (AV1 added
https://www.nvidia.com/en-us/geforce/news/nvidia-app-beta-update-av1-performance-tuning/ ), Desktop capture toggle, save and temp folder (can only be
changed while Instant Replay is off). Audio and recording settings are shared between Record and Instant Replay. A capture cursor setting: not found.
No official advanced rate-control, keyframe or B-frame options found.

### Medal
Settings > Quality: Resolution (to 4K), FPS 24 to 144, Bitrate 3M to 100M, Video Encoder GPU or CPU, Codec H264/H265/AV1 (AV1 in early access)
https://support.medal.tv/support/solutions/articles/48001159618-video-quality-settings-guide . Settings > Audio Recording (multi-track), Hotkeys
(tap or long press, controller and mouse), per-game Custom Game Settings, Storage usage, Trash 30 days https://medal.tv/changelog . An
"Advanced" tab: not found.

### Steam Game Recording
Settings > Game Recording: record mode (background or manual), background length (per game, default 120 min [snip]), quality (Low, Mid, High),
video height 720/1080/2160, HEVC toggle, bitrate, folder (can move to another drive). Export: mp4, clipboard, custom size, "Filesize" option
https://help.steampowered.com/faqs/view/23B7-49AD-4A28-9590 (page body would not load; details from beta threads above and
https://www.pcgamer.com/software/look-out-shadowplay-steam-now-has-a-built-in-game-recording-feature-that-will-automatically-record-gameplay-videos-you-can-clip-share-and-export [snip]).

### Segra
Encoders H.264/HEVC/AV1 on NVENC, AMF, QSV or x264, up to 4K 144 fps, HDR, per-game overrides (quality, mode, HDR, volume), multiple devices and
tracks, noise suppression, storage limit that auto-deletes, hotkeys, auto-start per game, group clips by game https://github.com/Segergren/Segra (via search
summary; the fetch of the repo page worked only on a second path and listed these; rate-control mode names not shown there).

### Judging each option for a small enthusiast app

| Option | Useful? | Notes |
|---|---|---|
| Rate control CBR/VBR/CQP | Partly | Offer two choices: "Quality (VBR with cap)" and "Fixed bitrate". Show names, not QP. OBS's own guide recommends CQP 16 to 23 for recording, but Naddle's buffer is sized by bitrate, so a cap matters. |
| Keyframe interval | Yes, small | Saves start at a keyframe, so it sets clip length error (OBS thread above). Default 2 s. A 1 s choice trades size for exact length. |
| Encoder preset / tuning / multipass / look-ahead | Noise | OBS defaults suffice. Hide. |
| B-frames | Noise | Live capture default is fine. Hide. |
| Colour format / space / range | Noise | Naddle tags BT.709 limited itself. Keep HDR to SDR switch only. |
| Frame rate over 60 | Yes | Medal 144, Segra 144, OBS gates it behind a checkbox. Unverified in Naddle. |
| Process priority | Mostly noise | OBS says Normal or Above Normal. Not worth a switch. |
| Audio bitrate | Yes, small | Moments lists 192 kbps https://steelseries.com/moments [snip]. Choices 128/192/256. |
| Audio offset / sync | Yes, as one slider | OBS has sync offset per source. A single mic offset helps USB mics. Not found in the others. |
| File name pattern | Yes | OBS has it; Segra asked for no per-game subfolder (#270). Offer a few tokens. |
| Folder per game | Has | Add the on/off switch (Segra #270, #173). |
| Storage limit and auto-clean | Yes, top ask | Must go to Trash, never silent delete (Segra #92, #261; Medal bulk delete spares favourites). |
| Auto start with Windows | Yes | Standard. Likely has; not found in the docs I read. |
| Capture cursor | Yes | V2 had it. The capture API has a cursor switch [inf]; NVIDIA's thread says no official hide option (old). |
| Notification position | Noise | Toast and save sound cover it. |
| GPU choice | Yes | Matters on laptops; plan A1 covers auto pick. A manual override is cheap. |
| Restart replay after save | Check only | Segra #268; keep one rolling buffer, no setting. |

## 3. Sharing limits

Discord: free limit 20 MB since August 2026. Discord's patch notes confirm "10MB to 20MB" and nothing more
https://discord.com/blog/discord-patch-notes-september-8-2026 [src]. The File Attachments FAQ (403 for me, summary only) gives Nitro Basic 50 MB,
Nitro up to 1 GB in one summary [snip] https://support.discord.com/hc/en-us/articles/25444343291031-File-Attachments-FAQ , while the "Account Caps" article
still says 10/50/500 MB and looks stale https://support.discord.com/hc/en-us/articles/33694251638295 . Nitro is therefore conflicting: not confirmed.
Boosted servers: level 2 gives 50 MB, level 3 gives 100 MB for all members; some servers can buy 250 MB [snip, same FAQ]. The API reference says the default is
20 MiB and may be higher by Nitro or boost https://docs.discord.com/developers/reference [snip]. Recommend a "Discord" preset of 20 MB (safe default) with an
editable target, not a hard-coded tier list.

YouTube Shorts (https://support.google.com/youtube/answer/10059070 [src]): up to 3 minutes, vertical upload, max 1080p. File size and codec: not on that page.
YouTube's general encoding page would not load (not found).

X (https://docs.x.com/x-api/media/quickstart/best-practices [src], API page, not the help centre): H264 High profile, YUV 4:2:0, progressive, no open GOP,
AAC-LC audio up to stereo, 30 or 60 fps, aspect 1:3 to 3:1, 32x32 to 1280x1024, at least 5,000 kbps recommended, post video up to 8 GB and 20 min (16 GB and
125 min Premium); DM video 512 MB and 140 s. help.x.com would not load. A search summary says non-subscribers get 140 s and 512 MB [snip]; this conflicts, so
do not rely on it.

TikTok: uploads up to 60 minutes per a TikTok page [snip] https://www.tiktok.com/discover/how-to-turn-on-60-minute-videos . Size, codec, aspect from TikTok's
own help: not found (support.tiktok.com pages were only indexes). Third-party guides say MP4/MOV H.264, 9:16, 1080x1920, but they disagree on size (72 MB to 1 GB),
so I do not state one.

Competitor export presets: Medal, NVIDIA App, SteelSeries Moments: no named size presets found (Medal changelog mentions "aspect ratio and render settings" only
https://medal.tv/changelog ; Moments has Share and Export https://steelseries.com/blog/how-to-clip-and-share-gameplay-using-moments-527 [snip]). Steam
offers quality Low/Mid/High, 720p/1080p, a "Filesize" option, HEVC choice (beta threads above). That "target file size" idea is the closest to a real preset.

## 4. What a clipping app is expected to handle (not listed in Naddle's docs)

| Case | Evidence | Naddle docs |
|---|---|---|
| Alt-Tab / another window in front | NVIDIA App downgrade note: Alt-Tab reset the buffer [snip] https://www.nvidia.com/en-us/geforce/forums/instant-replay-recording/15/556599/instant-replay-settings-reset/ | Auto Game: black and silent while another window is in front (tested). Buffer survives? not stated. |
| Game resolution / window size change | WGC doc: use Recreate on resize; frame has ContentSize, rest is undefined https://learn.microsoft.com/en-us/windows/apps/develop/media-authoring-processing/screen-capture [src] | Tested a resize before (2026-11-26); not listed as a check now. |
| HDR on/off mid-capture | Same doc: pixel format may not be B8G8R8A8 with HD colour [src] | Not run. |
| Sleep / resume, display replug, Explorer restart | Segra 1.9.6 fixed display-scaling and Intel failures [snip]; no first-party sleep note found | In "Not run" list. |
| Disk full / low space | NVIDIA threads: replay off when disk full [snip] | "Not run". Pausing exists (StoragePaused state). |
| Clock change (DST, NTP) | not found | Not listed. Use monotonic time for buffers; names use wall time [inf]. |
| Overlay excluded from clips | WDA_EXCLUDEFROMCAPTURE route in earlier doc | No overlay, so n/a. |
| Capture cursor on/off, yellow capture border | WGC draws a yellow border around captured items [src, same MS page]; whether the border and cursor can be turned off in the current API: not stated on that page | Cursor toggle: V2 had it, V3 not listed. |
| Protected / DRM content | NVIDIA threads: Instant Replay turned off with Netflix or Hulu open [snip]; Game Bar can skip some protected streams [snip] | Focus privacy exists; DRM black frames not listed. |
| Exclusive full screen | Game Bar cannot show over Vulkan/OpenGL full screen [src]; WGC cannot capture true FSE (earlier doc) | Not run. |
| Device unplugged | AMD "no sound until restart" reports [snip] | "Not run". |

## What this means for Naddle

(a) Candidate Advanced options, best first (default, effort):
1. Storage limit with auto-clean to Trash, spare favourites (default off, 20 GB when on, M). Top disk ask in Steam, Segra, Medal.
2. Capture cursor on/off (default on, S). Cheap, V2 had it, NVIDIA users asked how to hide it.
3. Frame rate choice 30/60/120 with a warning above 60 (default 60, S if the pacer allows). Medal and Segra reach 144.
4. Target file size export for chat (default 20 MB Discord, off for saves; M). Steam has a Filesize option; Discord free is 20 MB.
5. File name pattern with date, game, time tokens (default `{game}_{date}_{time}`, S). OBS has it; Segra asked.
6. Folder per game on/off (default on, S). Segra #270.
7. Keyframe interval 1 or 2 s (default 2, S). Sets clip length error; OBS saves start at keyframes.
8. Rate control: "Quality (VBR with cap)" or "Fixed bitrate" (default VBR cap, S; the plan already uses VBR where accepted).
9. GPU choice, auto or a named adapter (default auto, M). Needed on laptops, Overwolf black-frame advice.
10. Audio bitrate 128/192/256 (default 192, S).
11. Start with Windows (default off or on per owner, S). Check it is not already there.
12. Microphone sync offset in ms (default 0, S). One slider, fixes USB mic lag.

(b) Leave out: encoder preset, tuning and multipass (OBS defaults work); B-frames and look-ahead (live capture, no gain); colour format, space, range
(Naddle tags them itself); process priority (OBS says leave Normal); notification position (toast plus sound is enough); custom encoder command line (support cost).

(c) Gaps beyond that:
1. A "why is it not recording" status plus a low-disk and device-lost notice; NVIDIA's top complaint is a silent off state (items 1 and 6 in the table).
2. Run the untested checks that users hit first: sleep and resume, disk full, device unplugged, HDR switch, exclusive full screen.
3. Keep the buffer across Alt-Tab and protected-app windows, and say what happens with DRM windows.
4. Name audio tracks in the MP4, or show the order in the Library; Steam threads ask exactly for this.
5. Confirm saves never reset or shrink the rolling buffer (Segra #268) and use monotonic time against clock changes.

## Unconfirmed
Discord Nitro limit (500 MB vs 1 GB) and boost levels; TikTok size and codec; YouTube Shorts file size; X help-centre limits; Medal "Advanced" tab; NVIDIA
App advanced fields and cursor option; Segra rate-control names and reaction counts; whether WGC border and cursor switches work on every Windows build.
