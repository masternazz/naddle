# Naddle V3: audio channels and basic clip editor (research, 2026-12-03)

Read-only web research. Nothing was built, run, captured or downloaded. Only official or vendor pages,
source code and Microsoft Learn are used as proof. A forum post is marked **[forum]** and is anecdote,
not proof. **[inf]** is my own inference. "Not found" means I looked and saw nothing.
Several vendor pages (SteelSeries support, VB-Audio forum, Elgato help) returned 403 to the fetcher, so
those facts come from search summaries of the page and are marked **[snippet]**.

## 1. OBS

- Application Audio Capture (BETA) needs Windows 10 2004 or later, or Windows 11, and OBS 28+. Each app gets
  its own source. Some apps cannot be captured; the official workaround is a virtual cable (VB-Cable) and an
  Audio Input Capture source. The guide says to disable global Desktop Audio to avoid echo.
  https://obsproject.com/kb/application-audio-capture-guide
- OBS code opens it with `ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK)` and uses
  **include-tree only** (`PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE`); there is no exclude mode. The
  PID comes from a window found by title, class or exe. No explicit build check, only a null check on the
  function pointer. Capture stops with "window disappeared" when the window closes.
  https://raw.githubusercontent.com/obsproject/obs-studio/master/plugins/win-wasapi/win-wasapi.cpp
- Tracks: sources are assigned to tracks in Advanced Audio Properties; the tracks to record are enabled in
  Settings, Output. The guide's example uses tracks 1-6 (it does not call 6 a maximum). Advanced mode needed
  for multitrack: **[forum]**.
  https://obsproject.com/kb/multiple-audio-track-recording-guide
- What people are told about track 1: the OBS guide says "all standard video players will only play back one
  audio track at a time", so if you do not edit, send every source to track 1. Forum advice: make track 1 the
  combined mix, tracks 2+ the single sources. **[forum]** (same guide; replay thread
  https://obsproject.com/forum/threads/how-to-record-separate-audio-tracks-on-replay-buffer.149532/ )
- Replay buffer: in the OBS source, the replay buffer attaches one audio encoder per bit set in `RecTracks`
  (the same track mask as recording); FLV gets only one track.
  https://raw.githubusercontent.com/obsproject/obs-studio/master/frontend/utility/AdvancedOutput.cpp
  The OBS KB pages say nothing specific about the replay buffer and tracks (not found).
- Not found: an official statement of the track limit as 6 (the code loops to `MAX_AUDIO_MIXES`, whose value
  I could not read in that file).

## 2. Other tools (one small table)

| Tool | Which sources you pick | Per-track in the editor | Other editor features |
|---|---|---|---|
| Medal | Settings > Audio > Recording Mode "Specific Apps": pick apps, set each app volume; optional "Game Audio & Discord Audio Only" | Mute per track in any editor; **volume only in the Advanced editor**; "Detach Audio" puts tracks on the timeline | Trim, split, text, 9:16 "Mobile" aspect ratio; export 720p/1080p/1440p/2160p, 30/60/120-144 fps, 10-25 Mbps |
| SteelSeries Moments | Audio devices, chat devices, microphones, each on its own track (GG 27.0) [snippet] | Independent volume and mute per source | Non-destructive trim, save as new clip (GG 63) |
| NVIDIA App | Only old GeForce Experience pages found: "Separate Tracks" = system plus microphone [snippet]. NVIDIA App audio/editor pages: not found | not found | not found |
| Outplayed | Not found on a current official page. Overwolf dev forum and a log mention separate tracks; Medal's marketing says there are none | not found | Has an editor (support page); details not found |
| Elgato Wave Link | Not a recorder. Wave Link 2 makes mixes plus per-channel virtual outputs (e.g. "Wave Link Music") that OBS records as separate tracks. Wave Link 2 is end of life; Wave Link 3 not verified | n/a | n/a |

Sources: Medal https://support.medal.tv/support/solutions/articles/48001220541-multi-track-recording and
https://support.medal.tv/support/solutions/articles/48001275437-medal-s-advanced-video-editor ;
Moments https://techblog.steelseries.com/2022/11/16/GG-notes-27.0.0.html and
https://techblog.steelseries.com/2024/05/30/GG-notes-63.0.0.html ;
NVIDIA (old) https://www.nvidia.com/en-gb/geforce/news/gfecnt/geforce-experience-3-8-beta-multi-track-audio/ ;
Wave Link https://help.elgato.com/hc/en-us/articles/360044696952-Wave-Link-2-OBS-Studio-Multi-Track-Recording [snippet].

Medal's own page warns that clips with several tracks may play with missing audio in Windows Media Player,
File Explorer, Movies & TV and Instagram; its fixes are "multi-track off", VLC, or re-upload to Medal.
Medal's editor shows each source as a track you can mute or turn down. Naddle can copy that idea.

## 3. Voicemeeter and Sonar

- Voicemeeter virtual **playback** endpoints (apps send here): Standard "Voicemeeter Input" (strip 3); Banana
  adds "Voicemeeter Aux Input" (strips 4-5 on the page); Potato adds "Voicemeeter VAIO3 Input" (strips 6-8).
  Virtual **recording** endpoints carry B buses (mixes), not single strips: "Voicemeeter Out B1" (Standard
  "BUS B"), Banana adds B2, Potato B3. Vendor says old "Voicemeeter output / AUX output / VAIO3 output" are now
  "Out B1 / B2 / B3". A licensed VAIO Extension adds "Voicemeeter In 1-5" and "Out A1-A5".
  https://voicemeeter.com/quick-tips-voicemeeter-virtual-inputs-and-outputs-windows-10-and-up/ ,
  https://voicemeeter.com/?p=235725 . The page's spelling is inconsistent ("Out B2 Input"); read real names
  from the system.
- So: a recording endpoint carries a mix (B1/B2/B3), while a playback endpoint (Input, Aux Input, VAIO3 Input)
  is where one strip's audio enters. Whether a B bus holds one strip alone depends on the user's routing.
- **Not found (primary):** whether WASAPI loopback of a render device like "Voicemeeter AUX Input" captures
  only that strip. Microsoft says loopback of a render endpoint is the stream played by that endpoint, shared
  mode only (https://learn.microsoft.com/en-us/windows/win32/coreaudio/loopback-recording), so [inf] it should
  see just what was sent to that endpoint. Forum posts agree in practice. **[forum]** one user got sound only
  from "Voicemeeter AUX Input", not the main input
  (https://obsproject.com/forum/threads/obs-ignoring-voicemeeter-global-desktop-audio-devices.184813/).
- Known problem **[forum]**: Voicemeeter's VAIO driver has a setting "Enable Loopback Streaming", off by
  default, that several users needed so other programs can capture VAIO devices; reboot after
  (same thread). No official VB-Audio text found; the manual PDFs were over the 10 MB fetch limit.
- Sonar: playback devices Chat, Game, Media, Aux (names vary; third parties show "Sonar - Gaming"), plus a
  Microphone input. Media and Aux can be turned off, which removes their Windows devices; turning Sonar off
  deletes all virtual devices. Sonar sets Game as default output and Chat for communication apps. SteelSeries
  says they work with OBS, Discord, Teams. [snippet]
  https://support.steelseries.com/hc/en-us/articles/16955010049933-Why-do-I-have-so-many-Virtual-devices-in-Windows
- Moments' own notes tell users to pair it with Sonar's virtual devices (GG 27.0 link above).

## 4. Windows process loopback

- Struct `AUDIOCLIENT_PROCESS_LOOPBACK_PARAMS`: a PID plus include or exclude. The render streams of that
  process **and its child processes** are included or excluded. Minimum: **Windows 10 build 20348**.
  https://learn.microsoft.com/en-us/windows/win32/api/audioclientactivationparams/ns-audioclientactivationparams-audioclient_process_loopback_params
- Microsoft's sample README: needs build 20348+; capture is not tied to one endpoint (no per-endpoint
  IAudioClient needed); a process with no render streams gives silence.
  https://github.com/microsoft/Windows-classic-samples/tree/main/Samples/ApplicationLoopback
  (Windows 10 2004 is what OBS and its KB list as the working floor; that conflicts with 20348 in the docs.
  I could not reconcile the two.)
- Several at once, one per program: **not stated** in Learn or the sample README (not found). OBS creates one
  source per application, each its own capture, so it works in practice for OBS [inf from code].
- Exclude mode exists in the API, but OBS only uses include. One stream can exclude only one tree.
- Format: OBS asks for 32-bit float at its own rate; the process loopback client has no device format.

## 5. Several AAC tracks in one MP4

- Players: Medal lists Windows Media Player, File Explorer, Movies & TV and Instagram as not choosing the
  right default track (Medal link above). OBS KB: standard players play one track at a time.
- YouTube: its help page covers only separate "dub" audio uploads, not multi-track MP4 (nothing on what it
  does with extra tracks; not found). https://support.google.com/youtube/answer/13338784
  The "first track only" claim is a forum comment. **[forum]**
- Discord, CapCut: not found.
- Premiere: Adobe forum users report it sometimes shows only the first track of an OBS multitrack MP4, with
  version-dependent behavior and an off-by-one-frame bug; check Preferences "Default Audio Tracks = Use File".
  **[forum]** https://community.adobe.com/t5/premiere-pro-discussions/how-to-import-obs-mp4-multitrack-audio-clip/m-p/15211538
- DaVinci Resolve: the 18.6 manual (mirror) says Clip Attributes > Audio defines which embedded channels become
  timeline tracks; whether every MP4 audio stream shows up in free Resolve: not confirmed. Old forum report
  that only the first track showed. **[forum]**
- Browser: `HTMLMediaElement.audioTracks` is off by default in Chrome and Edge (caniuse: "disabled by default",
  Chrome 45+, Edge 79+). MDN data: needs `#enable-experimental-web-platform-features`.
  https://caniuse.com/audiotracks , https://raw.githubusercontent.com/mdn/browser-compat-data/main/api/HTMLMediaElement.json
  WebView2 can pass that flag, but Microsoft says not to use flags in production apps.
  https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/webview-features-flags
  So **do not rely on audioTracks**.
- Workable preview [inf]: the Host writes one audio file per track beside (or cut out of) the clip. The editor
  plays the muted `<video>` (or the video-only stream) and one `<audio>`/Web Audio buffer per track, each
  through a GainNode, kept in sync to `video.currentTime`. Or the Host sends decoded PCM chunks. Per-track
  volume then costs nothing at preview time.
- Libraries: mediabunny (MP4 read/write, WebCodecs, trim, zero dependencies) is **MPL-2.0**; its page does not
  say how it handles several audio tracks. https://github.com/Vanilagy/mediabunny
  mp4box.js is **BSD-3-Clause**; parses tracks, extracts samples per track id, and the "all" build can write.
  https://github.com/gpac/mp4box.js
- Naddle's writer: Microsoft's MP4 sink makes AAC and H.264 sample entries, and says it "only supports single
  video track" (audio stream count not stated, so several audio streams are **not confirmed**, test first). It
  does not support edit lists. https://learn.microsoft.com/en-us/windows/win32/medfound/mpeg-4-file-sink

## 6. Changing only the audio on export

- ffmpeg defines stream copy as copying one elementary stream's packets without decoding, filtering or
  encoding, "no quality loss"; options apply per stream ("last matching c option"), so video copy plus audio
  re-encode is the normal pattern. The exact command line was not in the page excerpt I could read.
  https://ffmpeg.org/ffmpeg.html . Mixing is done by a filter graph (`amix` is named there).
- Cut points: with input `-ss`, ffmpeg "will seek to the closest seek point before position", and with stream
  copy the extra part is kept, not discarded. So in copy mode a cut lands on a keyframe; the clip starts early.
- Naddle saves with a 2 s GOP (previous research), so a copy cut is accurate to about 2 s [inf].
- "Smart cut": no primary source found. [inf] it means re-encoding only the frames from the cut to the next
  keyframe and copying the rest. It needs a matching encoder setup (same SPS/PPS, profile), so the saved
  stream and the re-encode must share parameters. Skip it at first.
- Because the MF sink has no edit lists, a stream-copy trim that starts mid-GOP cannot hide leading frames
  with an edit; the cut must start on a keyframe or the leading frames must be dropped or re-encoded.

## What this means for Naddle

- **Channels, smallest useful set:** a list of named channels, each = one render/capture device **or** one
  program (process loopback include-tree). Per channel: on/off, and "keep out of main mix". Always write
  track 1 = the main mix, then one track per enabled channel. Default channels: Game, Voice, Mic.
- **Virtual-device users:** offer "device loopback" for any render endpoint (Voicemeeter AUX, Sonar Game,
  VB-Cable) and plain capture for recording endpoints (B1 is a mix, say so in the UI).
- Trap: Voicemeeter VAIO "Enable Loopback Streaming" may need turning on; show "no audio heard" per channel
  rather than failing the whole recording.
- Trap: process loopback needs build 20348 by Microsoft, but OBS lists 2004; test the real floor and fall back
  to device loopback. Include-tree only is the proven path; one exclude per stream.
- Trap: several process-loopback streams at once is unconfirmed in docs; test two and three programs.
- Trap: many players play only track 1 (Medal lists Explorer, WMP, Movies & TV); track 1 must be the mix,
  and the multi-track file must still sound right when shared as-is. Do not rely on Discord or YouTube using
  anything but track 1 (not confirmed either way).
- **Editor, smallest useful set:** trim (keyframe-aligned, stream copy, nothing re-encoded), per-track mute
  and volume, export that copies video and re-encodes audio into a new mix on track 1 (plus original tracks
  if wanted). Add text, crop, 9:16 and size presets only later (they force a video re-encode).
- Preview: one audio file or buffer per track with Web Audio gain, not `audioTracks`. Check the MF MP4 sink
  with two audio streams before promising a multi-track file; otherwise write tracks with a small muxer
  (mp4box.js is BSD-3, mediabunny is MPL-2.0).
- Trap: licences. mediabunny is MPL-2.0 (publish changes to its files); mp4box.js BSD-3-Clause.
