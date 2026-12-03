# Naddle V3: feature gaps, performance and ideas (research, 2026-12-02)

Read-only research. Nothing was built, run or measured for this document. Code facts come from
reading `rust/` and `studio/` at commit `6b52e1e`; competitor facts come from the sources at the end.
Labels used below: **[code]** read in the source, **[src]** stated by a linked source,
**[inf]** my inference, **[unmeasured]** a cost estimate that nobody has measured on hardware yet.

## Summary

- V3 has a working core: Windows Graphics Capture (WGC), hardware H.264 through Media
  Foundation with a CPU fallback, system and mic loopback, an in-memory replay buffer, Auto Game,
  focus privacy, per-game folders, trim and an on-demand Studio. Compared with Medal and the NVIDIA
  app it lacks: configurable hotkeys, choice of audio device, per-application audio tracks,
  markers, HEVC/AV1, HDR handling, thumbnails, sharing, session recording, updates and code signing.
- **Biggest structural cost:** the whole replay is held in RAM, and the audio is kept as raw PCM.
  At the default settings (120 s, 20 Mbps, two audio routes) that is about **350 MB**. At the
  allowed maximum (1200 s) it is about **3.5 GB** [code, arithmetic, unmeasured]. Users of
  ShadowPlay, Medal and OBS keep asking for a choice between RAM and disk [src].
- **Cheapest large wins:** a pool of encoder input textures in place of allocating one per frame,
  dropping the full-size black texture, AAC in place of PCM in the ring, an event-driven capture loop
  in place of the 1 ms poll, and porting V2's hotkey, mic-device and process-audio code, which
  already exists in C++.
- **Differentiators to build on:** no account, no upload, no injection or overlay hook, never
  deleting clips, and black-video privacy masking. The complaints about Medal are about accounts,
  ads, watermarks, corrupted libraries and resource use [src]. The complaints about ShadowPlay are
  about Instant Replay switching itself off, disk wear and washed-out HDR [src].
- **Reddit could not be read.** WebFetch is refused for reddit.com, and the web searches returned no
  reddit threads. The user-demand evidence below therefore comes from Steam, OBS, AMD, NVIDIA and
  Blizzard forums, GitHub issues, Trustpilot (through search summaries) and vendor documentation.

## Competitor feature matrix (short)

| Capability | Medal | NVIDIA app | AMD Adrenalin | Steam | Outplayed | Moments | OBS | Segra | Naddle V3 |
|---|---|---|---|---|---|---|---|---|---|
| Replay buffer + hotkey | yes | yes (Alt+Shift+F10 default) | yes, up to 20 min | yes (background rec.) | yes | yes | yes, manual setup | yes | yes, fixed keys |
| RAM or disk buffer | user choice | disk temp folder | ? | disk | ? | ? | RAM only (disk PR pending) | ? | RAM only |
| Full-session recording | yes | yes (manual) | yes | yes | full-match mode | ? | yes | yes | no |
| Markers / bookmarks | clip key acts as bookmark during long rec. | no evidence | no evidence | yes, plus game-API markers | manual + event markers | event markers | no | no evidence | API stub, no |
| Auto clips from game events | yes | no evidence | no | game-provided markers only | yes (Overwolf GEP) | yes (GameSense) | no | yes (10 games) | no |
| Separate audio tracks | game/voice split (setting) | mic separate | mic as separate .m4a file | no; requested | ? | ? | 6 tracks | yes, multi-device | mix + system + mic |
| Per-app audio | Discord/voice split | no evidence | no | requested | ? | ? | app capture source | game+Discord option | no (V2 had it) |
| HEVC / AV1 | ? | yes / yes (RTX 40) | yes / RDNA3+ | ? | ? | ? | yes | yes | no, H.264 only |
| HDR | ? | HDR capture; users report washed-out SDR | reported broken | ? | ? | GameSense unsupported with HDR | partial | yes, per game | no; captures 8-bit |
| Editor | trim + multitrack volume (advanced) | basic | basic | clip in player | timeline | trim, montage | no | timeline + waveform | trim (stream copy) |
| Sharing | cloud upload, watermark on free | upload | share | phone/PC transfer | cloud | share | no | Segra.tv, YouTube asked | Show in folder |
| Account needed | yes | optional | no | Steam | Overwolf | SteelSeries GG | no | for upload | no |
| Overlay | in-game | in-game | in-game | Steam overlay | Overwolf overlay | non-invasive | none | ? | none |

`?` means I found no source, which is not proof of absence. Sources for each cell are listed at the end.

## Gap table

Effort: S = up to 2 days, M = up to 2 weeks, L = more. Risk: technical or anti-cheat risk.

| # | Feature | Who has it | Naddle V3 status | User demand (source) | Effort | Risk |
|---|---|---|---|---|---|---|
| 1 | Configurable hotkeys (any key, more actions, pause, marker) | all | Fixed Ctrl+Shift+F8/F9/F10, no pause or marker key [code `hotkeys.rs:24-30`, `windows/hotkeys.rs`] | Medal, Segra and Outplayed all advertise custom keys [src] | S (port V2 `input_hotkey_*`) | low |
| 2 | Mic and output device selection | Medal, Segra, OBS | Default devices only (`eConsole`) [code `audio.rs:99-112`] | Listed in VALIDATION "not in V3 yet"; Segra #86 asks for device names on tracks [src] | S (V2 `audio_endpoints_windows.cpp`, `microphone_device_id`) | low |
| 3 | Per-application audio (game / voice chat / rest) | Medal (voice split), Segra, OBS | Endpoint loopback only. V2 had Application Loopback with include/exclude [code] | Segra #43 "only record the audio from the game" is the top issue; Steam beta users ask for per-app channels; AMD users ask for app-only audio [src] | M | low, needs Win10 20348+ |
| 4 | Markers / bookmarks | Steam, Medal, Outplayed | `add_marker` returns "not built" [code `windows_capture.rs:116-118`] | Medal makes the clip key a bookmark during long recordings; Steam markers praised [src] | S-M | low |
| 5 | RAM-or-disk buffer, longer buffers | Medal (choice), NVIDIA (disk) | RAM only, up to 1200 s allowed [code `config.rs:62`] | Long-running OBS forum requests for a disk buffer; a PR is open [src] | M | SSD wear |
| 6 | HEVC (then AV1) | NVIDIA, AMD, OBS, Segra | H.264 only [code `media_foundation.rs`] | NVIDIA cites about 40% efficiency for AV1 on RTX 40 [src] | M (HEVC) / L (AV1 + muxer) | AV1 MP4 sink support unverified |
| 7 | HDR to SDR tone mapping | few do it well | 8-bit BGRA capture, no HDR detection [code `screen.rs:75`] | Washed-out or overexposed clips with ShadowPlay, ReLive, OBS and Snipping Tool; Segra #247 "HDR -> SDR profile" [src] | M | colour accuracy |
| 8 | Thumbnails (images, not `<video>`) | all | One `<video preload=metadata>` per clip in the grid [code `Library.tsx:63-64`] | expected baseline [inf] | S (V2 `media_thumbnail_windows.cpp`) | low |
| 9 | Save feedback (sound, toast, tray) | all | Tray balloon on save [code `app.rs:72-74`] | Segra #150 sound/visual feedback, #119 tray status [src] | S | low |
| 10 | Full-session recording + clip from session | Medal, Steam, NVIDIA, Segra | none | Steam's background recording called "the new gold standard" [src] | M | disk use |
| 11 | Sharing: clipboard, Windows Share, size-target export | Medal, Steam, Segra | Show in folder only [code `commands.rs:292-301`] | Medal upload problems are a recurring complaint; Segra #148 YouTube upload [src] | S (clipboard) – M (export) | low |
| 12 | Output resolution / fps presets, encoder vendor choice | all | Native size only; `adapter_vendor: None` always [code `recorder.rs:332`, `windows_capture.rs:56`] | V2 had NVIDIA/AMD/Intel/CPU choice [code V2 `settings.hpp:16`] | S | low |
| 13 | Exclusive full-screen detection and warning | Discord (detects and switches) | None. Not tested (VALIDATION) | WGC does not capture true FSE; users told to use borderless [src] | S (warn) | n/a |
| 14 | Game event auto-clips (CS2, Dota 2, LoL) | Medal, Outplayed, Moments, Segra | none | Segra, Outplayed and Moments advertise it; Segra #106 says its AI highlights break [src] | M per game | low with official APIs |
| 15 | Library: storage budget, cleanup to trash, multitrack edit | Medal, Segra | Trash and favorites; no budget [code `library.rs`] | Segra #92 warnings for folder limits, #89 multitrack editing [src] | S-M | must never delete silently |
| 16 | Update check + code signing | all | none (VALIDATION "not in V3 yet") | unsigned builds trigger SmartScreen [src] | S (port V2 updater) + cost | supply chain |
| 17 | In-game overlay | Medal, NVIDIA, AMD, Steam, Outplayed | none | Medal reviewers blame its injection for UE5 crashes [src] | M (non-injected) | **high** if injected |
| 18 | Mic noise suppression | Segra, NVIDIA Broadcast | none | Segra lists it [src] | S-M | CPU |
| 19 | Webcam overlay | Medal, Segra (asked, #256) | none | low for an instant-replay tool [inf] | L | skip |

## V2 features that V3 lacks

All confirmed in `H:\vscode\_archive\naddle-v2-recorder-core` source [code]:

- **Application Loopback audio.** `audio_process_capture_windows.cpp` and `audio_process_routing.cpp`.
  The recorder puts a voice-chat app on its own track and excludes it from the system track
  (`recording_replay_recorder_windows.cpp:384-417`).
- **Configurable hotkeys.** Up to 128 bindings, transactional registration, any key with a modifier,
  and a `add_marker` action (`docs/HOTKEYS.md`, `input/hotkey.hpp:122`).
- **Settings V3 does not have.** Microphone device ID, codec preference H.264/HEVC/AV1 with a
  capability scan (`capabilities_windows.cpp:170-171`), encoder vendor preference, cursor capture
  toggle, Lite/Full resource profile, a list of clip durations, a maximum buffer size in bytes and a
  library budget (`config/settings.hpp`). The `hdr` flag existed but was always false
  (`system_recommendation.cpp:71`).
- **Clip thumbnails** (`media_thumbnail_windows.cpp`) and a library catalog with query and
  reconciliation.
- **GitHub Releases updater.** Every step needs its own confirmation, with rollback
  (`apps/updater`). It was unsigned and had no signature check.
- **First-run hardware recommendation** (`system_recommendation.cpp`).
- **Not lost:** V2's segment ring lived in RAM too. Its closed segments were drained and discarded
  (`recording_replay_recorder_windows.cpp:444-447`), so V2 does not offer a working disk buffer to port.

## Technical routes per gap

**Hotkeys.** Keep `RegisterHotKey`, which needs no hook and is anti-cheat safe. Port V2's rules:
modifier required for letters, F12 reserved, `MOD_NOREPEAT`. Mouse side buttons cannot be
registered; use Raw Input (`RegisterRawInputDevices` with `RIDEV_INPUTSINK`) in place of a
`WH_MOUSE_LL` hook [inf]. Controller combos through `Windows.Gaming.Input` [inf]. Add Pause and
Marker actions; the enum already has `Marker` (`hotkeys.rs:7-11`).

**Device selection.** `IMMDeviceEnumerator::EnumAudioEndpoints(eCapture|eRender, ACTIVE)` and store
the endpoint ID; open with `GetDevice(id)` in place of `GetDefaultAudioEndpoint`
(`audio.rs:99-112`). The 2-second reopen loop (`audio.rs:51-61`) already handles change; it
should follow the chosen ID and fall back to the default with a visible notice.

**Per-application audio.** `ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK)`
with `AUDIOCLIENT_PROCESS_LOOPBACK_PARAMS` (include or exclude one process tree; Windows 10 build
20348+, per V2's `docs/PROCESS_AUDIO.md`). Auto Game already knows the game window, so
`GetWindowThreadProcessId` gives the PID for a **game-only track**. One exclude per stream means
"everything except game and Discord" is impossible in one stream. Plan: game (include),
voice app (include), mic, full system loopback, plus a mix built from game + voice + mic. This also
fixes games that play to a non-default output device [inf]. Add `AvSetMmThreadCharacteristicsW("Capture")`
to the audio threads [inf].

**Markers.** Store `Vec<Duration>` of marker times in `ReplayBuffer` beside the frames, evict them
with the frames, copy them into `ClipJob`, and write a sidecar `clip.json` (or a catalog entry),
since the MF MP4 sink writes no chapters [inf]. Studio shows them on the trim timeline. Option: "a
marker auto-saves N seconds around it once N seconds have passed" (post-roll).

**Disk-backed buffer.** Write encoded packets (already compressed) to one preallocated ring file
per stream, with an in-memory index of time, offset, length and keyframe flag (about 50 bytes per
frame, so about 360 KB for 120 s at 60 fps). `freeze` returns index ranges and the writer reads
them back. Pin ranges that are being saved, as V2's snapshot pins did. RAM then stays flat at any
length; disk writes equal the bitrate (20 Mbps is about 9 GB/hour) [arithmetic]. Make RAM the
default for buffers of 2 minutes or less and disk for longer ones, and show the estimate in Settings
like OBS's estimator [inf].

**HEVC / AV1.** Enumerate `MFVideoFormat_HEVC` or `MFVideoFormat_AV1` with `MFTEnumEx`, filtered by
`MFT_ENUM_ADAPTER_LUID` of the capture device's adapter (today the enumeration is unfiltered,
`media_foundation.rs:58-60`). HEVC in MP4 through the MF sink is standard [inf]. **AV1 in the MF MPEG-4
sink is undocumented** [src, MS docs list no AV1]; plan a small Rust ISO-BMFF muxer, which also
enables fragmented MP4 for session recording and marker metadata. The owner's RTX 3090 has no AV1
encoder (AV1 encode starts with RTX 40 per NVIDIA [src]), so HEVC comes first.

**HDR.** Detect HDR per output with `IDXGIOutput6::GetDesc1().ColorSpace ==
DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020`. Capture with
`DirectXPixelFormat::R16G16B16A16Float` (scRGB, linear, 1.0 = 80 nits [src]). Then either:
(a) **SDR clip (default):** a pixel or compute shader that scales by the SDR white level
(`DisplayConfigGetDeviceInfo` `DISPLAYCONFIG_SDR_WHITE_LEVEL`), applies a tone curve (BT.2390 or
Reinhard) and converts to BT.709 BGRA, then the existing NV12 path; or
(b) **HDR10 clip:** shader to BT.2020 PQ, P010, HEVC Main10, with `MF_MT_VIDEO_PRIMARIES`,
`MF_MT_TRANSFER_FUNCTION` and mastering metadata set. (a) answers the washed-out complaint; (b) is
niche. Microsoft states that applications, not DWM, do HDR tone mapping [src].

**Exclusive full screen.** WGC cannot capture true FSE [src: Discord docs, OBS issue]. Hook-based
capture (as in OBS game capture) brings the anti-cheat risk this design avoids. Route: detect it
(`SHQueryUserNotificationState == QUNS_RUNNING_D3D_FULL_SCREEN`, which Discord uses and which can
give false positives [src]) plus a sudden absence of frames, then tell the user to pick borderless.
Run the untested VALIDATION row on a real FSE game first.

**Overlay and anti-cheat.** Do not inject. If an overlay is wanted, use a top-level layered window
(`WS_EX_LAYERED|TRANSPARENT|TOPMOST|NOACTIVATE`) with
`SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)` so it never appears in clips. It shows over
borderless games only [inf]. A save sound plus a toast covers FSE. Medal reviewers attribute UE5
crashes to its injection [src].

**Game detection.** The current heuristic is foreground + fills monitor, or a profile
(`auto_game.rs:44`). It also arms on full-screen browsers and video players [inf]. Improve it with a
known-games list taken from local launcher data: Steam `libraryfolders.vdf` and
`appmanifest_*.acf` install dirs, Epic `ProgramData\Epic\EpicGamesLauncher\Data\Manifests`, the GOG
registry. Also Windows' own game list in `HKCU\System\GameConfigStore` [inf, unverified layout].
Treat an exe under a launcher library as a game even when windowed.

**Event auto-clips.** Use official, local, read-only APIs only. CS2 and Dota 2 Game State
Integration, where the game POSTs JSON to a localhost listener configured by a
`gamestate_integration_naddle.cfg` [src]. League's Live Client Data API at
`https://127.0.0.1:2999/liveclientdata/eventdata` [src, via community wrappers]. Each event becomes
a marker plus an optional auto-save. Valorant has no public local event API that I found; Overwolf
apps get events through Overwolf's own platform [src].

**Full-session recording.** Packets already pass through the recorder thread, so tee them to a
writer thread that appends to a fragmented MP4 or MKV. No second encode is needed [inf]. While a
session runs, the save key becomes a bookmark, as in Medal [src].

**Sharing / export.** Copy to clipboard as `CF_HDROP` so pasting into Discord or Explorer works.
Use the Windows Share sheet through `IDataTransferManagerInterop::ShowShareUIForWindow`.
Size-target re-encode (for chat upload caps) through MF hardware transcode with the bitrate computed
from duration. Add a 9:16 crop preset. Uploads only when opted in and only to the user's own target
(WebDAV or YouTube) [inf]; this keeps the "fully local" rule by default.

**Multi-monitor.** Display mode records one display; Auto Game records the window on any monitor.
Gaps: the D3D device is always the default adapter (`recorder.rs:326-329`, `adapter_vendor: None`).
On hybrid laptops or multi-GPU systems, create the device on the adapter that drives the target's
monitor (`IDXGIOutput` → adapter LUID) and filter encoders by that LUID [inf].

**Updates and signing.** Port V2's confirm-each-step GitHub updater into Studio's Rust side, and add
a detached ed25519/minisign signature check on the downloaded package. V2 had none. Signing options:
Azure Artifact (Trusted) Signing at about $9.99/month, open to individuals in the US and Canada;
reputation still builds over time [src]. SignPath Foundation's free signing for open-source projects,
which Segra uses [src]; this needs a public OSS repo.

## Performance: where V3 spends resources

| Area | What the code does | Cost (estimate) | Cut |
|---|---|---|---|
| Video ring (RAM) | Every encoded frame kept as `Vec<u8>` in `VecDeque` [code `replay.rs`] | bitrate × retention: 300 MB at defaults, 3 GB at 1200 s [arithmetic, unmeasured] | Disk ring option; cap retention by bytes, not only seconds |
| Audio ring (RAM) | Raw 48 kHz 16-bit stereo PCM per route [code `recorder.rs:509-514`, `audio.rs:184-189`] | 192 KB/s per route; 46 MB at defaults, 460 MB at 1200 s | Encode AAC live (MF AAC encoder, about 24 KB/s, 8× smaller) and store packets; or keep PCM in a disk ring |
| Save spike | `continuous_audio` copies each route, then a mix, then MF copies again [code `mp4.rs:80-101`] | about 3× the audio ring, transient (69 MB at defaults) [arithmetic] | Stream audio in chunks; mix per chunk |
| GPU allocation churn | New NV12 texture + 2 processor views per frame [code `video.rs:243-291`] | 12.4 MB allocated per 4K frame, about 750 MB/s at 4K60 [arithmetic, unmeasured driver cost] | `MFCreateVideoSampleAllocatorEx` pool [src docs], or a ring of N textures sized to the encoder queue; cache the input view for `captured` |
| GPU memory, idle | Captured BGRA + full-size black BGRA + 2-frame WGC pool [code `recorder.rs:333-339`, `screen.rs:73-78`] | about 33 MB each at 4K | Drop `black`: blit with the stream disabled, since the background colour is already black (`video.rs:217-227`) [inf] |
| CPU wakeups | Capture loop sleeps 1 ms; audio threads 10 ms [code `recorder.rs:517`, `audio.rs:46`] | about 1000 wakeups/s idle [inf, unmeasured] | High-resolution waitable timer at the frame interval + MF async `BeginGetEvent`; WGC `FrameArrived` |
| CPU fallback | Scalar BGRA→NV12 in Rust + MS software H.264 at native size [code `nv12.rs`, `software.rs:68-78`] | at 4K, likely below real time [inf] | Downscale before readback (the video processor works even with the CPU encoder on most GPUs), or force 1080p30 for CPU |
| Threads | `#[tokio::main]` multi-thread: one worker per logical core (32 on a 7950X3D) [code `main.rs:48`] | small idle cost [unmeasured] | `flavor = "current_thread"`; blocking work already uses `spawn_blocking` |
| Encoder settings | CBR, low-latency, 2 s GOP [code `encoder.rs:103-119`] | CBR wastes bits on static scenes and starves fast ones [inf] | VBR with a peak cap or quality mode where the driver supports it (V2 defaulted to VBR) |
| GPU contention | No GPU scheduling priority set | encoder frames may drop when the game uses 100% GPU [inf, unverified] | Test `IDXGIDevice::SetGPUThreadPriority`; record encoder lag and dropped frames in status |
| Studio (WebView2) | Separate on-demand process; polls status every 750 ms and rescans clips every 5 s; one `<video>` per clip [code `App.tsx:32-34`, `Library.tsx:63-64`] | WebView2 typically 100+ MB while open [unmeasured]; zero while closed | JPEG thumbnails made by the Host; lazy-load; pause polling while hidden |

Measurement plan (when the PC is free): Process Explorer private bytes for Host and Studio; GPU
Engine counters (3D and VideoEncode) per process; PresentMon frame time of a game with and without
the Host; a 2-hour soak sampling memory. No numbers in this document have been measured.

## Code risks noticed (file:line under `rust/` unless noted)

1. **Hotkey or tray save blocks the Host loop.** `apps/naddle-host/src/app.rs:72` awaits `dispatch`
   (which writes the whole clip) inside `select!`. Foreground watching, health checks and tray
   updates stall for the write. The pipe server still answers. Fix: spawn it and report later.
2. **Saved window handle can capture a different window.** `apps/naddle-host/src/windows_capture.rs:25-29`
   parses `window:0x…` from config. `lifecycle.rs:229-235` retries every 5 s after a fault. Window
   handles are reused after a window closes and across sessions, so a retry can silently record an
   unrelated window. This is a privacy risk. Fix: store the exe path + class and re-resolve; verify
   the PID/exe before capture.
3. **Capture failures are invisible.** `crates/naddle-windows/src/recorder.rs:211-217` stores the
   error, but the Host never calls `Recorder::failure()` (only the doctor does). In Auto Game a lost
   GPU device or encoder error shows as "The game closed" (`lifecycle.rs:236-243`). There is no
   `DXGI_ERROR_DEVICE_REMOVED` handling anywhere.
4. **Tray Pause/Resume can get stuck.** `apps/naddle-host/src/hotkeys.rs:16-18` sends
   `paused = phase != Paused`. In `lifecycle.rs:395-416`, Waiting, StoragePaused and Faulted outrank
   Paused, so the toggle keeps sending `paused: true` and cannot resume or retry. Fix: put the user's
   `paused` flag in `HostStatus`.
5. **RAM is not bounded by bytes.** `crates/naddle-core/src/config.rs:62` allows 1200 s at any
   bitrate (for example 1200 s at 100 Mbps is 15 GB). Validate retention × bitrate against free RAM.
6. **Start runs under the Host lock.** `HostLifecycle::start` → `Recorder::start` waits for device,
   capture and encoder initialization (`recorder.rs:219-221`) while `HostService`'s mutex is held,
   so IPC status and hotkeys wait during every restart or profile switch.
7. **A/V timestamps come from the schedule, not capture time.** `recorder.rs:469-483` stamps video
   with the paced `next` time, while audio uses WASAPI QPC. The offset is up to about 1–2 frames
   [inf, unmeasured]. Use `Direct3D11CaptureFrame::SystemRelativeTime`. Separately, `audio.rs:185-195`
   ignores `AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR`.
8. **No colour tags on the video type.** `crates/naddle-windows/src/encoder.rs:38-60` sets no
   `MF_MT_YUV_MATRIX` or `MF_MT_VIDEO_NOMINAL_RANGE`. Players may guess BT.601 for small sizes
   [inf]. Tag BT.709 limited range.
9. **Studio save timeout.** `studio/src-tauri/src/commands.rs:123-131` waits 60 s. A long clip can
   take longer, so Studio reports failure while the Host still finishes the save.
10. **Trim loads the whole clip.** `crates/naddle-windows/src/trim.rs:13,44` keeps every sample in
    RAM; for a long clip that is gigabytes inside Studio.
11. **Scope added on every poll.** `studio/src-tauri/src/commands.rs:89-91` calls
    `asset_protocol_scope().allow_directory` every 750 ms. Whether Tauri de-duplicates the entry is
    unverified. Move it to startup and to settings changes.
12. **Auto Game arms on any full-monitor window.** `crates/naddle-core/src/auto_game.rs:44`: a
    full-screen browser or video player is treated as a game and recorded. With "Continue" privacy
    that may capture private content [inf].
13. **Default adapter only.** `windows_capture.rs:56` (`adapter_vendor: None`) and the unfiltered
    `media_foundation.rs:58-60`. On multi-GPU or laptop systems capture may cross adapters [inf].
14. **Only two saves at once.** `ReplayBuffer::new(retention, 2)` (`recorder.rs:364`): a third quick
    save is rejected as Busy. The tray message then shows the status detail, which may not explain
    it.

## Recommended build order

**Phase 0 – fixes and cheap performance (no new UI).** Risks 1–8 and 11. A texture pool and cached
views. Drop the black texture. An event-driven loop. Current-thread tokio. Validate RAM against
settings. Then run the untested VALIDATION rows (exclusive full screen, F10, low disk, sleep, soak).

**Phase 1 – parity basics.** Configurable hotkeys (port V2) with Pause and Marker. Mic and output
device selection. A save sound and tray status. JPEG thumbnails. Copy clip to clipboard. Output
resolution/fps presets and an encoder vendor choice. First-run recommendation (port V2).

**Phase 2 – audio.** A game-only track through Application Loopback using Auto Game's PID, a voice
app track, track names in the MP4, per-track volume in trim/export, and optional noise suppression
(for example RNNoise, CPU cost to measure).

**Phase 3 – storage and codecs.** AAC in the ring. A disk ring option with a RAM/disk auto choice.
HEVC. HDR→SDR tone mapping. Markers in clip metadata and on the timeline. Full-session recording
with bookmarks.

**Phase 4 – distribution.** Updater with signature verification, code signing, installer polish,
export presets (size target, 9:16), Windows Share sheet.

**Phase 5 – smart features.** CS2/Dota 2 GSI and LoL event markers and auto-clips, a known-games
list, a non-injected click-through overlay, and AV1 with its own muxer.

## Ideas beyond competitors

- **Extend after saving:** the buffer is still in RAM, so Studio can offer "make this clip 30 s
  longer" for a clip saved minutes ago, if those frames are still held.
- **Merge overlapping saves:** pressing save twice within the window produces one longer clip, not
  two duplicates.
- **Post-roll key:** "save, including the next 10 seconds".
- **Game-agnostic auto-markers:** a local loudness spike on the game track, or a shout on the mic,
  creates a *candidate* marker (never an auto-upload). It is cheap and works in every game.
- **Privacy as a selling point:** window capture already excludes Discord pop-ups and other windows
  drawn over the game. Add "mask while any listed app (password manager, banking) is in front" even
  in Display mode.
- **Impact meter:** Studio shows Naddle's own RAM, GPU encode % and dropped frames live, so the
  "lightweight" claim can be checked by the user.
- **Never-delete storage budget:** when over budget, move the oldest non-favorites to `.trash` and
  tell the user. Nothing is ever deleted automatically.
- **Battery mode:** lower fps or pause on battery (`GetSystemPowerStatus`).
- **Controller save combo** for pad players and Steam Deck-style setups.
- **Disk-wear guard:** show the GB/day the disk ring writes, and suggest RAM for short buffers.

## Open questions for the owner

1. RAM or disk buffer by default, and is about 9 GB/hour of SSD writes acceptable for long buffers?
2. Is the repository (or will it be) public and open source? That decides SignPath's free signing
   versus about $10/month Azure signing.
3. Does "fully local" allow opt-in sharing to your own targets (WebDAV, YouTube), or only clipboard
   and the Windows Share sheet?
4. Do you play with Windows HDR on? This sets HDR's priority. AV1 is moot on the RTX 3090; is
   another GPU in scope?
5. Which games matter for event auto-clips (CS2, Dota 2, LoL, Valorant)?
6. Any overlay at all, or sound + toast only?
7. Keep Ctrl+Shift+F8–F10 as defaults? Medal uses F8; NVIDIA uses Alt+Shift+F10.
8. Should Auto Game ignore full-screen browsers and video players by default?

## Could not verify

- Reddit threads: WebFetch refuses reddit.com and the searches returned none.
- Trustpilot review quotes come through search-result summaries, not pages I opened.
- Whether the MF MPEG-4 sink accepts AV1, and whether the MF sample allocator is the intended pool
  for encoder input (the docs describe the decoder side).
- OBS disk-buffer PR #13558 status (seen only on a third-party mirror).
- NVIDIA per-app audio and Medal's buffer internals beyond their help pages.
- Every performance number above is arithmetic or inference, not a measurement.

## Sources

Competitors and user demand
- Medal recording buffer (RAM or disk): https://support.medal.tv/support/solutions/articles/48001165759-what-is-the-recording-buffer-
- Medal multi-track recording: https://support.medal.tv/support/solutions/articles/48001220541-multi-track-recording
- Medal clip key becomes bookmark: https://support.medal.tv/support/solutions/articles/48001157618-how-to-record-and-make-clips
- Medal settings and account setup: https://support.medal.tv/support/solutions/articles/48001271487-getting-to-know-medal-s-settings , https://support.medal.tv/support/solutions/articles/48001147502
- Medal reviews (resource use, ads, corruption, UE5 injection, account): https://www.trustpilot.com/review/medal.tv?page=7 , https://au.trustpilot.com/review/medal.tv?page=8 (via search summaries)
- Medal watermark, 100–400 MB RAM claim, common complaints (secondary): https://insights.gg/blog/medal-clips-record-find-download
- Alternatives list (GPU Screen Recorder, BuffrX, ReplaySorcery): https://alternativeto.net/software/medal
- NVIDIA app features (Instant Replay, mic track): https://www.nvidia.com/en-us/geforce/news/nvidia-app-download-and-features/
- NVIDIA AV1 recording: https://www.nvidia.com/en-gb/geforce/news/nvidia-app-beta-update-av1-performance-tuning
- Instant Replay switching off: https://bgr.com/2222483/5-solutions-nvidia-instant-replay-issues/ , https://steamcommunity.com/discussions/forum/11/3135044721692899219 , https://us.forums.blizzard.com/en/overwatch/t/nvidia-instant-replay-will-not-work-at-all-in-game/781397
- ShadowPlay temp files and SSD writes: https://forums.tomshardware.com/threads/in-manual-mode-does-shadowplay-write-to-disk-at-all-times-even-when-im-not-recording.1681651/ , https://steamcommunity.com/groups/SteamClientBeta/discussions/5/4416424085344455472
- HDR washed out or overexposed: https://learn.microsoft.com/en-us/answers/questions/4350523/over-exposure-in-screenshots-and-recordings-with-h , https://steamcommunity.com/discussions/forum/1/1771511442682718811 , https://community.amd.com/t5/pc-drivers-software/its-almost-2023-and-relive-still-cant-record-hdr/m-p/577020
- AMD Record & Stream: https://www.amd.com/en/products/software/adrenalin/video-streaming.html ; separate .m4a complaint: https://community.amd.com/t5/general-discussions/amd-instant-replay-saving-separate-tracked-audio-in-separate-m4a/td-p/631649 ; app-only audio request: https://community.amd.com/t5/pc-drivers-software/setting-replays-to-only-record-audio-from-certain-applications/td-p/652668
- Steam Game Recording: https://help.steampowered.com/faqs/view/23B7-49AD-4A28-9590 , https://www.pcgamer.com/games/steams-background-recording-feature-is-the-new-gold-standard-of-game-clipping/ ; per-app audio request: https://steamcommunity.com/groups/SteamClientBeta/discussions/5/6918175214328629749 ; Timeline API: https://partner.steamgames.com/doc/api/ISteamTimeline
- SteelSeries Moments auto-clip: https://support.steelseries.com/hc/en-us/articles/9333320555277-Auto-Clip-Rocket-League-with-SteelSeries-Moments , https://steelseries.com/gg/moments
- Outplayed: https://support.overwolf.com/support/solutions/articles/9000188179 , https://store.epicgames.com/p/outplayed ; Overwolf game events: https://dev.overwolf.com/ow-native/live-game-data-gep/supported-games/league-of-legends
- OBS disk buffer requests: https://obsproject.com/forum/threads/enable-replay-buffer-to-disk-instead-of-ram.64095 , https://obsproject.com/forum/threads/replay-buffer-cache-to-disk-instead-of-ram.53738 ; PR mirror (unverified): https://obs-versions.com/community/pulls/13558
- Segra: https://github.com/Segergren/Segra ; issues: https://github.com/Segergren/Segra/issues ; signing: https://signpath.org/projects/segra.tv/

Windows and game APIs
- WGC and exclusive full screen: https://support.discord.com/hc/en-us/articles/9410427556375 , https://obs-versions.com/community/issues/14021
- HDR in Windows: https://learn.microsoft.com/windows/win32/direct3darticles/high-dynamic-range
- MF sample allocator: https://learn.microsoft.com/en-us/windows/win32/api/mfapi/nf-mfapi-mfcreatevideosampleallocatorex
- MPEG-4 file sink: https://learn.microsoft.com/en-us/windows/win32/medfound/mpeg-4-file-sink ; D3D12 AV1 encode: https://learn.microsoft.com/windows-hardware/drivers/display/video-encoding-d3d12-av1
- Application Loopback (cited by V2 `docs/PROCESS_AUDIO.md`, not reopened here): https://learn.microsoft.com/en-us/samples/microsoft/windows-classic-samples/applicationloopbackaudio-sample/
- CS2/CS:GO GSI: https://developer.valvesoftware.com/wiki/Counter-Strike:_Global_Offensive_Game_State_Integration , https://docs.rs/crate/cs2-gsi/0.1.1
- League Live Client Data: https://developer.riotgames.com/docs/lol
- Code signing options: https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/code-signing-options
