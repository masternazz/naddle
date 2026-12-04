# Naddle

[![V3 Rust](https://github.com/masternazz/naddle/actions/workflows/v3-rust.yml/badge.svg)](https://github.com/masternazz/naddle/actions/workflows/v3-rust.yml)
[![Windows build (V2)](https://github.com/masternazz/naddle/actions/workflows/windows-build.yml/badge.svg)](https://github.com/masternazz/naddle/actions/workflows/windows-build.yml)

Naddle keeps the last couple of minutes of your game and saves them as a clip when you press a hotkey.
It runs on Windows, and your clips stay on your PC.

![The clip editor: a game clip with its middle cut out, and separate game, voice chat and microphone tracks](docs/images/editor.png)

**Video: Naddle in 100 seconds (voice: elevenlabs.io)**

[![Video: a last-second win in a made-up game, and nobody was recording](docs/images/video.png)](https://github.com/masternazz/naddle/releases/download/v0.4.0-alpha.1/naddle-0.4.0-alpha.1.mp4)

[Download the video](https://github.com/masternazz/naddle/releases/download/v0.4.0-alpha.1/naddle-0.4.0-alpha.1.mp4) (MP4, 24 MB, with sound). The game in it, PVP SLOP, is not real.

**Status: alpha, and not code-signed.** It works on the PCs it was tested on, but expect bugs.
See [what has not been tested](#not-tested-yet) before you rely on it.

## Install

You need 64-bit Windows. Testing was done on Windows 11.

1. Download the newest zip from the [Releases page](https://github.com/masternazz/naddle/releases).
   Releases marked `0.3` and up are this version.
2. Unzip it and run `install.cmd`.
3. Start a game. Naddle is already running and starts again when you sign in.

It installs for your account only and does not ask for administrator rights. Open **Naddle V3** from the Start
menu to see your clips and settings.

Windows does not know these files because they are not signed. SmartScreen may warn you before they run.
If Smart App Control is on, it can block Naddle completely, and Windows has no way to allow a single app.

To remove it, go to Settings > Apps > Installed apps > Naddle V3. Your clips and settings are kept.

## Save a clip

| Keys | What it saves |
|---|---|
| Ctrl+Shift+F8 | the last 30 seconds |
| Ctrl+Shift+F9 | the last 60 seconds |
| Ctrl+Shift+F10 | the last 2 minutes |

Clips go to `Videos\Naddle\clips`, in a folder for each game. You can change the keys, the lengths (5 seconds to
20 minutes) and the folder in Settings. You can also add keys for pausing, for markers, and for starting and
stopping a full recording.

## What it does

**Finds your game.** Naddle records full-screen and borderless games by itself. Add a profile for a windowed game,
or to give one game its own quality settings. When you switch to another window, the picture goes black and only
your microphone is kept, so your desktop does not end up in a clip. You can change that.

**Keeps clips in one place.** The library sorts them by game, with search, favorites and a trash you can restore
from. Set a storage limit and the oldest clips that are not favorites go to the Windows Recycle Bin.

![The clip library with eight clips](docs/images/library.png)

**Edits clips.** Trim the ends, cut out the middle, and set the volume of each sound track. A full-quality copy does
not re-encode the picture. The original file is never changed.

**Makes a smaller file to share.** Choose a size limit, 1080p, 720p or 480p, and a normal, vertical or square
picture. The sound becomes one mixed track. Then press Copy and paste the file where you want it.

![The sharing export with a vertical crop and a 20 MB limit](docs/images/share.png)

**Also:** recording whole sessions, H.264 or HEVC, HDR games saved as normal SDR video, and quality presets up to
your screen's own resolution. It uses the encoder on your graphics card and falls back to the processor.

*The screenshots show the real app with sample data. The game picture is Half-Life 2, recorded with Naddle.*

## Separate sound tracks

By default a clip has the mix on track 1, then your game, your voice chat and your microphone on tracks of their
own. You can turn down a loud friend later without touching the game. Other programs, such as a music player, are
left out.

You can also make your own channels, up to eight, and add music that way. Each one takes its sound from the game, from programs you choose,
from an output device or from a microphone. Track 1 stays the mix, and your channels follow in the order you set.
While you play, the mixer lets you change the volume, stop recording a channel, or keep it out of the mix.

![The replay page with a mixer for game, voice chat, music and microphone](docs/images/replay.png)

![Settings for your own sound channels, with the list of tracks in the clip](docs/images/channels.png)

Clips are ordinary MP4 files with several audio tracks, meant for editors such as DaVinci Resolve where each track
can be edited alone. Importing into Resolve itself has not been tested yet. MP4 tracks have no names here, so
players and editors show them by number.

Sound from single programs needs Windows 11, or Windows 10 build 20348 or newer.

The microphone can be cleaned up with noise suppression, a noise gate and extra volume. These are off until you turn
them on, and you should leave them off if another program already cleans your microphone.

![The Advanced tab with microphone clean-up and sync settings](docs/images/advanced.png)

## How light it is

Measured on a Ryzen 9 7950X3D with an RTX 3090. Your numbers will differ, and weak PCs have not been measured with
a game running.

Recording a generated 1080p60 picture for 20 seconds, with no dropped frames:

| Sound | Processor time for the 20 s | Memory |
|---|---|---|
| Automatic | 1.84 to 1.97 s (about a tenth of one core) | about 170 MB |
| 3 channels | 1.53 s | 185 MB |
| 8 channels | 2.38 s | 242 MB |
| 2 channels with voice clean-up | 1.42 s | 173 MB |

These are short runs, so small differences between rows are noise. Memory grows with the replay length and quality.
In a real game, Half-Life 2 at 4K60 with a 60-second replay in memory, it levelled off at 543 MB. The game's frame
rate dropped by 0.8% at default quality and 2.4% with the graphics card near its limit.

Making a smaller file from a 60-second clip:

| From | To | RTX 3090 | Processor only |
|---|---|---|---|
| 1080p60 | 1080p | 10.5 s | 64 s |
| 1080p60 | 720p, 20 MB limit | 7.7 s | 58.6 s |
| 4K60 | 1080p | 16.7 s | 197 s |

More numbers, including an entry-level card and integrated graphics: [PERFORMANCE.md](docs/v3/PERFORMANCE.md).

## Anti-cheat

Naddle does not inject anything into games, install hooks, read another program's memory, or draw an overlay in the
game. It records through the normal Windows capture and audio interfaces and uses normal Windows hotkeys.
[A script](scripts/check-anticheat.ps1) checks the source for forbidden calls each time a release is packaged.

It has **not been tested with games that use anti-cheat**, so there is no promise about any of them.

## Privacy

There is no account, no cloud and no upload. Recordings, settings and the replay stay on your PC.
The recorder keeps one small local file, `%LOCALAPPDATA%\Naddle\v3\recorder.log`, with the times it started
and why it ended. It never holds window titles, clip names or anything recorded.

## Not tested yet

- Real SteelSeries Sonar, Focusrite and microphone setups (only stand-ins were used)
- A real Discord call
- Importing clips into DaVinci Resolve
- Games with anti-cheat, and long play of a modern game
- PC sleep and resume
- Switching HDR on or off, or unplugging a device, while recording
- A full or slow disk, and a 2-hour soak test
- Weak PCs, the RTX 5000, the GTX 970 and Intel Quick Sync

What has been tested, and the known limits: [VALIDATION.md](docs/v3/VALIDATION.md). If something breaks, please
[open an issue](https://github.com/masternazz/naddle/issues).

## Build from source

You need 64-bit Windows, [Rust](https://rustup.rs) (the version is pinned in `rust/`), Node.js, and the Visual Studio
2022 Build Tools with **Desktop development with C++**.

```powershell
git clone https://github.com/masternazz/naddle.git
cd naddle/studio
npm ci
cd ..
./scripts/package-v3.ps1
```

That builds the recorder and Studio and writes `out\package\Naddle-V3-<version>.zip`.

To run the tests:

```powershell
cd rust
cargo test --workspace --locked
cd ../studio
npm test
```

`npm run dev` in `studio/` shows the interface in a browser with sample data, without the recorder.

## Where things are

| Folder | What is in it |
|---|---|
| `rust/` | V3 recorder: `naddle-host` (background recorder), `naddle-doctor` (diagnostics) and their libraries |
| `studio/` | V3 desktop app, Tauri and React |
| `scripts/` | Build, packaging, install and VM test scripts |
| `docs/v3/` | V3 documentation |
| `engine/`, `apps/`, `tests/` | V2, the older C++ version, built with CMake |

Docs: [development](docs/v3/DEVELOPMENT.md), [performance](docs/v3/PERFORMANCE.md),
[validation](docs/v3/VALIDATION.md), [V3 design](docs/superpowers/specs/2026-11-11-v3-rust-tauri-successor-design.md),
[audio channels and editor design](docs/superpowers/specs/2026-12-03-audio-channels-and-editor-design.md),
[V2 architecture](docs/ARCHITECTURE.md), [contributing](CONTRIBUTING.md), [security](SECURITY.md).

## License

No license has been chosen yet.
