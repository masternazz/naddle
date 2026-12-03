# V3 validation, 2026-12-03

Covers the new engine on `feat/naddle-v3` (not pushed). Numbers are in `PERFORMANCE.md`.

Machines: desktop (Windows 11, Ryzen 9 7950X3D, RTX 3090, AMD integrated graphics), VM 159 `naddle-test` (no
GPU), AI box (Quadro P400; it also has an RTX 5000 and a GTX 970 that were not reached).

## Automated

`cargo fmt`, `clippy -D warnings`, 149 Rust tests, `naddle-host --self-test`, `tsc`, 12 Studio tests.

## Passed with this engine

| Check | Where |
|---|---|
| Synthetic recording: H.264, HEVC, HDR to SDR, disk buffer, session, processor encoder | desktop, AI box |
| Recording with no graphics driver (720p30) | VM |
| Auto Game on a real window; another window in front gives black picture and silent game and voice | VM |
| Real key presses: save, marker, start and stop recording | VM |
| Voice program heard on the mix and voice tracks only | VM, a test tone in place of Discord |
| Recorder killed while recording: playable file recovered with a thumbnail, no buffer files left | VM |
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
| Clips, recordings, recovered and trimmed files play and seek with the right length | Chromium |

## Passed with the engine before it (2026-11-26), not repeated

4K60 for 10 minutes; Balatro and Portal 2 with Auto Game; saving after the game closes; a window resized while
recording; V2 settings import and undo. All on the desktop.

## Not run

- Switching HDR while recording.
- Playing a modern game (only Cyberpunk 2077's menu was recorded), and games with anti-cheat.
- Discord itself, in a call and as the place to paste. A Chromium window stood in for it. A clip over Discord's
  upload limit is refused by Discord.
- A device unplugged while recording.
- The recommended-settings button judged on real PCs.
- A slow or full disk, low disk space, a long recording, the 2-hour soak.
- Sleep and resume, a crash during a save, replugging a display, an Explorer restart, exclusive full screen.
- HEVC on cards other than the RTX 3090, the P400 and the AMD integrated graphics.
- RTX 5000 and GTX 970: `bench --nvidia` takes the first NVIDIA card, and Smart App Control blocked the
  second build that could choose.
- Intel Quick Sync: no Intel graphics to test on.

## Known limits

- **Smart App Control can block Naddle, because it is not signed.** On the AI box it let one build of the doctor
  run and blocked the next. Only code signing fixes this.
- Windows cannot write HEVC in fragments, so a crash loses an HEVC recording (H.264 ones are recovered).
  Settings says so.
- MP4 sound tracks have no names; the order is mix, game, voice, microphone.
- Store apps are recorded with the whole output's sound.
- No update screen.
