# V3 validation, 2026-11-26

Desktop: Windows 11, Ryzen 9 7950X3D, RTX 3090. VM: Proxmox 159 `naddle-test` (no GPU).

## Automated

`cargo fmt`, `clippy -D warnings`, 80 Rust tests, `naddle-host --self-test`, `tsc`, 8 Studio tests.

## Passed

| Check | Where |
|---|---|
| NVIDIA 4K60 for 10 minutes, 60.00 fps, no gaps, level memory | desktop |
| AMD encoder 4K 60 s, about 57.6 fps at 19 Mbps | desktop |
| Auto Game with Balatro and Portal 2, saves by hotkey and button | desktop |
| Save after the game closes | desktop (Balatro) |
| Profiled window resized twice while recording: whole picture, no stretching | desktop |
| Studio: start, pause, resume, library, playback, trim, favorite, show in folder, trash, restore | desktop |
| Studio: settings and a profile saved and applied live | desktop |
| V2 settings import and undo; V2 file unchanged | desktop, throwaway folders |
| Install over a V2 autostart entry, reinstall while running, Studio opens, uninstall | VM |

## Not run

- Tray tooltip and save notification, and the icon returning after an Explorer restart.
- Audio device unplugged or changed during recording.
- Retry of a failed screen after replugging a display (unit test only).
- F10 hotkey (F8 and F9 run).
- Low disk, crash during save, sleep and resume, and the 2-hour soak on this build.
- Exclusive full screen. Whether Portal 2 ran exclusive was not checked.

## Not in V3 yet

Markers, audio device selection, per-application audio tracks, an update screen, code signing.
