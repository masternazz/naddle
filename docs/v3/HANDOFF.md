# Naddle handoff (2026-12-04)

Read this first, then `VALIDATION.md` (what is tested) and `RESEARCH-FEATURES.md` (gaps, risks,
build order, open questions).

## Goal

The owner wants V3 to replace Medal and NVIDIA's Instant Replay: reliable, light on RAM, CPU and
GPU, separate audio tracks, and a real Studio app.

## Plan

`docs/superpowers/plans/2026-12-02-v3-lightweight-and-parity.md` (approved by the owner): tasks A1-A7
(engine) and B1-B6 (app), the rules for agents, and the decisions. The lead dispatches helper
agents per task, reviews every diff, merges and verifies. Measured numbers: `docs/v3/PERFORMANCE.md`.

**Status: every task A1-A7 and B1-B6 is built, merged and tested as far as that goes without the owner.**

**0.4.0 (released 2026-12-04 as the pre-release `v0.4.0-alpha.1`)** adds own sound channels (each its own track; record and
in-mix switches live in the mixer), microphone clean-up (noise suppression, gate, gain), an Advanced tab,
a clip editor (trim, cut out the middle, per-channel volume, mute and in-mix), a full-quality copy, and a
sharing export (size limit, 1080/720/480, vertical or square crop, exact cuts). The old Trim is gone; it
wrote the sound tracks in reverse order. Tests: Rust workspace 248 passed; src-tauri 1; Studio 74;
clippy, tsc and `scripts/check-anticheat.ps1` clean. Proven on the test VM: see `VALIDATION.md`.

## Where things are (2026-12-04)

All under `H:\vscode\_archive\`. `main` and `feat/naddle-v3` are pushed and the same.

| Folder | Branch | State |
|---|---|---|
| `naddle-v3-rust-rewrite` | `feat/naddle-v3` | Everything is merged here. `out/package/Naddle-V3-0.4.0.zip` is built from it. |
| `naddle-v3-app`, `naddle-v3-lead` | `feat/naddle-v3-app`, `lead/fixes` | Merged and behind. Fast-forward before reuse, or remove. |
| `naddle-v2-recorder-core` | V2, C++, PR 28 open | `6c2e1f0` |
| `naddle` | base checkout | has an uncommitted `apps/recorder-host/main.cpp`; leave it alone |

GitHub `masternazz/naddle` is private. Pre-releases: v0.1.0-alpha.1/2 (V2), v0.3.0-alpha.1/2/3 and
v0.4.0-alpha.1 (V3).

**Installed on the owner's PC on 2026-12-03** (updated to 0.4.0 the same evening with their yes, `%LOCALAPPDATA%\Programs\Naddle V3`, starts at sign-in,
default settings). V2's start entry is still there, but the owner had already disabled it in Windows, so
`-ReplaceV2` was not used. The installer warns about V2 anyway because it does not look at that switch.

**That installation does not start at sign-in (found 2026-12-04).** It was run from a shell of the Claude desktop
app. That app is an MSIX package, and Windows gives it and everything started from it a private copy of what they
write to the registry and to new folders in AppData. The program files and the Start menu entry are real; the
`Naddle V3` Run value, the entry in Installed apps, and `%LOCALAPPDATA%\Naddle` exist only inside the app, so
Explorer never saw the Run value, and a check from an agent's shell says all is well. A recorder started from such
a shell belongs to the app too and was gone after the app updated itself.

- `install.ps1` now refuses to run there. Install by double-clicking `install.cmd` in File Explorer, or from an
  agent's shell through WMI, which is outside the app:
  `Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{CommandLine='powershell -NoProfile -ExecutionPolicy Bypass -File "<package>\install.ps1"'}`
- Check from outside as well: `Invoke-CimMethod -Namespace root/default -ClassName StdRegProv -MethodName EnumValues
  -Arguments @{hDefKey=[uint32]2147483651; sSubKeyName="<user SID>\Software\Microsoft\Windows\CurrentVersion\Run"}`,
  and event 9707 in `Microsoft-Windows-Shell-Core/Operational`, which lists what Explorer started at sign-in.
- The owner's PC still needs that real installation.

**Video:** `naddle-0.4.0-alpha.1.mp4` is attached to the 0.4.0 release and linked from the README. Its project is
`H:\vscode\_archive\naddle-video` (not a git repo; read the end of `STATUS.md`). The voice was made on the free
ElevenLabs plan, so the video stays non-commercial and its title must keep "elevenlabs.io" wherever it is posted.

## Next steps

1. With the owner, optional: one Discord call while recording, and one evening of normal play. Everything else in
   their list was checked with stand-ins (`VALIDATION.md`).
2. Fix what that finds. Ask before the next release.
3. The README pictures `editor`, `library`, `share` and `replay` still show Half-Life 2 or its name. PVP SLOP, the
   made-up game from the video, can replace it.
4. After that: the 2-hour soak, weak PCs with a real game, and code signing, without which Smart App Control can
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
- `run_history.rs` (Host) writes `recorder.log` beside the settings: each start, and why it ended. An end the user
  did not ask for also shows a Windows message.
- Replay chunks are delete-on-close files in `%LOCALAPPDATA%\Naddle\v3\replay`.

## Build, package, test

- Studio must be built with `npx tauri build --no-bundle` (plain cargo loads the dev URL).
- Installer: `scripts\package-v3.ps1` writes `out\package\Naddle-V3-<version>.zip` (0.4.0 now). Both builds
  link the C runtime statically.
- VM: Proxmox 159 `naddle-test` on the host (`qm start 159`, user `naddle`, last at test-machine,
  key `~/.ssh/test_key`). No GPU. `scripts/vm/` has the capture and install tests.
  It is stopped.
- AI box `test-machine` (`private-notes/services/ai-box.md`): the one approved Windows boot was used on
  2026-12-03. It is back on Debian with its other service healthy. Ask before another; its other service is down meanwhile. Smart App
  Control there blocks some unsigned builds; do not turn it off without asking.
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
- Do not replace the installed V2 copy at `I:\Downloads\Naddle-0.1.0`, or touch real
  `Videos\Naddle` data in tests.
