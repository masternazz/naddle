<div align="center">

# Naddle

**Press a key and the last minute of your game is a clip.**

Instant replay for Windows with separate sound tracks and a small editor.<br>
Free, no account, and nothing leaves your PC.

[Download](https://github.com/masternazz/naddle/releases) ·
[Hotkeys](#hotkeys) ·
[Sound tracks](#everyone-gets-their-own-track) ·
[Not tested yet](#before-you-rely-on-it) ·
[Build it](#build-it-yourself)

</div>

https://github.com/user-attachments/assets/8c82f9ab-c515-4180-8dcf-02384087abbe

<div align="center">

Naddle in 100 seconds (voice: elevenlabs.io) · [1080p file](https://github.com/masternazz/naddle/releases/download/v0.4.0-alpha.1/naddle-0.4.0-alpha.1.mp4)

</div>

> [!WARNING]
> This is an alpha and it is not code-signed. It works on the PCs it was tested on. Expect bugs, and read
> [what has not been tested](#before-you-rely-on-it) first.

## Install

1. Download `Naddle-Setup-<version>.exe` from [Releases](https://github.com/masternazz/naddle/releases) and run it.
   It installs for your account only and needs no administrator rights. Running it again updates Naddle (see Add-ons below if you use one).
2. Start a game. Naddle is already recording, and it starts again when you sign in.

Open **Naddle V3** from the Start menu for your clips and settings. On first start Naddle picks a quality for your PC
and shows where clips go and which key saves them; change any of it from there. Uninstalling keeps your clips.

To update, open Settings, Advanced and press **Check for updates**. Naddle never checks by itself. 0.4.0 has no
updater, so install 0.5.0 from Releases once by hand.

Windows may warn you because the files are not signed. If Smart App Control is on, it can block Naddle, and Windows
has no way to allow a single app.

## Hotkeys

| Press | To |
|:--|:--|
| <kbd>Ctrl</kbd> <kbd>Shift</kbd> <kbd>F8</kbd> | Save the last 30 seconds |
| <kbd>Ctrl</kbd> <kbd>Shift</kbd> <kbd>F9</kbd> | Save the last 60 seconds |
| <kbd>Ctrl</kbd> <kbd>Shift</kbd> <kbd>F10</kbd> | Save the last 2 minutes |
| <kbd>Ctrl</kbd> <kbd>Shift</kbd> <kbd>F11</kbd> | Start or stop a long recording (until you press it again or the game closes) |

A short sound tells you the clip was taken. You can turn it down or off, or pick your own WAV file. You can change
the keys, and set the lengths from 5 seconds to 20 minutes. There are optional keys for pausing,
for markers and for recording a whole session.

You can also save a clip by saying a phrase such as "clip that". It is off until you turn it on, uses Windows' own
speech recognition on your PC, and has not been tried with a real microphone yet.

## Cut it

Set where the clip starts and ends with the two big handles, or press I and O while it plays. Take out the boring
middle and turn each track up or down; under More, each track also has a left/right balance and a Mono switch, so a
microphone that only plays in one ear comes out in both. Quick trim in the Library cuts the ends without opening the
editor. A full-quality copy does not re-encode the picture and says how far before your cut it starts. Your original
is never changed; after saving you can move it to the trash.

![The editor with the middle of a clip cut out and a volume for game, voice chat and microphone](docs/images/editor.png)

<table>
<tr>
<td width="50%" valign="top">

### Find it

Clips are sorted by game, with search and favorites. Set a storage limit and the oldest clips go to the Recycle Bin.
Favorites stay.

<img src="docs/images/library.png" alt="The library with clips from three games">

</td>
<td width="50%" valign="top">

### Send it

Pick a size limit, such as 20 MB, and a normal, vertical or square picture. Press Copy and paste the file into the
chat.

<img src="docs/images/share.png" alt="Saving a smaller vertical file with a 20 MB limit">

</td>
</tr>
</table>

## Everyone gets their own track

The game, your voice chat, your music and your microphone are recorded apart, next to a normal mix. So you can turn
down the loud friend later and keep the game as it was.

![The mixer with game, voice chat, music and microphone](docs/images/mixer.png)

You can also set up as many as eight channels of your own, from the game, any programs, an output device or a
microphone. The mixer changes volumes while you play. Your microphone can have noise suppression, a noise gate and
extra volume, all off until you turn them on.

<details>
<summary><b>How the channels and tracks work</b></summary>
<br>

![Sound channel settings with the list of tracks in the clip](docs/images/channels.png)

- Track 1 is always the mix. Your channels follow in the order you set.
- The Voice chat and Music tracks each record the first running program on their list; other programs are left out.
  Settings, Sound shows the programs playing sound now; click one to add it to a list.
- Clips are ordinary MP4 files. Players and editors show the tracks by number, because MP4 tracks have no names here.
- Sound from single programs needs Windows 11, or Windows 10 build 20348 or newer.

</details>

## Add-ons

Overlay and Mic clean-up are built in, each with a switch on the Add-ons page that shows what it costs when on. Voice
clipping is a download: press **Install** on that page and Naddle fetches `naddle-voice.exe` for your version of
Naddle, and **Remove** deletes it again. Your phrases are kept. Update now also updates an installed add-on. After running a newer setup by hand, press Install again on the Add-ons page.
On a test PC (8 cores, 8 GB) Voice clipping took 11 MB and 0.4% of the processor, and Mic clean-up under 1 MB and
under 2%; the Overlay was not measured, because that PC had no game.

Each release carries three files: `Naddle-Setup-<version>.exe`, `naddle-voice.exe` and `SHA256SUMS.txt`.

## How much it uses

| Recorder | Measured |
|:--|:--|
| **Memory** | about 170 MB at 1080p60 |
| **Processor** | about a tenth of one core at 1080p60 |
| **Frame rate** | 0.8% lower in Half-Life 2 at 4K60, and 2.4% with the graphics card near its limit |

Measured on a Ryzen 9 7950X3D with an RTX 3090. The first two are 20-second runs with a generated picture. Memory
grows with quality and replay length: the 4K60 game with 60 seconds kept reached 543 MB. Long replays can stay on disk
instead. Weak PCs have not been measured with a game running. [All measurements](docs/v3/PERFORMANCE.md).

It uses the encoder on your graphics card, whatever the brand, and falls back to the processor.

## Good to know

**Anti-cheat.** Naddle injects nothing, installs no hooks, does not read other programs' memory and draws nothing
inside your game. It uses the normal Windows capture, audio and hotkey functions, and
[a script](scripts/check-anticheat.ps1) checks the source for forbidden calls before each release. The small on-screen
overlay is an ordinary window on top of the game, and it is off until you turn it on. None of this has been tested with
any anti-cheat, so there is no promise.

**Privacy.** No account, no cloud, no upload. When you switch away from the game, the picture goes black and only your
microphone is kept, so your desktop stays out of the clip. You can change that. One small log on your PC holds the times
the recorder started and why it stopped. Naddle only contacts GitHub when you press Check for updates in Settings: a plain
request for the list of releases that names only Naddle's version, while GitHub sees your IP address as with any
website. Install on the Add-ons page also contacts GitHub, and only for the file of the version you run, which is checked
against its checksum. Nothing is installed until you press Update now or Install.

**Which games.** A game installed through Steam, Epic or the Xbox app, or one Windows' Game Bar knows, is found by itself,
even in a window. So is any other app that covers its whole monitor (not a maximized window). When two qualify, a
full-screen known game wins over a windowed or unknown one. Add any other game, or give one game its own quality, on the
Games tab in Settings; pick it from the programs that are running. A profile wins over everything. Programs on the voice chat and
music lists are never picked as the game unless you make a profile for one. HDR games are saved as normal SDR video.

## Before you rely on it

Nobody has tried these yet:

- games with anti-cheat, and a long evening in a modern game
- a real Discord call, and real Sonar, Focusrite and microphone setups (only stand-ins)
- weak PCs with a game running, the RTX 5000, the GTX 970 and Intel Quick Sync
- sleep and resume, switching HDR, or unplugging a device while recording
- a full or slow disk, and two hours in one go
- opening clips in DaVinci Resolve

What was tested, and the known limits, are in [VALIDATION.md](docs/v3/VALIDATION.md). If something breaks,
[open an issue](https://github.com/masternazz/naddle/issues).

## Build it yourself

The recorder is Rust. The window is Tauri and React. You need 64-bit Windows, [Rust](https://rustup.rs), Node.js and the
Visual Studio 2022 Build Tools with **Desktop development with C++**.

```powershell
git clone https://github.com/masternazz/naddle.git
cd naddle/studio
npm ci
cd ..
./scripts/package-v3.ps1
```

`package-v3.ps1` also needs [Inno Setup 6](https://jrsoftware.org/isinfo.php) (6.5 or newer). It finds `ISCC.exe` by itself,
or pass `-Iscc <path>`. `Naddle-Setup-<version>.exe` lands in `out\package`.

<details>
<summary><b>Tests, folders and docs</b></summary>
<br>

```powershell
cd rust
cargo test --workspace --locked
cd ../studio
npm test
```

`npm run dev` in `studio/` shows the interface in a browser with sample data, without the recorder.

| Folder | What is in it |
|:--|:--|
| `rust/` | The recorder `naddle-host`, the diagnostics tool `naddle-doctor`, and their libraries |
| `studio/` | The desktop app |
| `scripts/` | Build, packaging, install and test scripts |
| `docs/v3/` | Documentation |
| `engine/`, `apps/`, `tests/` | V2, the older C++ version |

[Development](docs/v3/DEVELOPMENT.md) · [Performance](docs/v3/PERFORMANCE.md) · [Validation](docs/v3/VALIDATION.md) ·
[V3 design](docs/superpowers/specs/2026-11-11-v3-rust-tauri-successor-design.md) ·
[Sound and editor design](docs/superpowers/specs/2026-12-03-audio-channels-and-editor-design.md) ·
[V2 architecture](docs/ARCHITECTURE.md) · [Contributing](CONTRIBUTING.md) · [Security](SECURITY.md)

</details>

## License

No license has been chosen yet.

<sub>The screenshots show the real app with sample data. PVP SLOP, Forklift GP and Ranked Fishing are not real games. Video
voice: elevenlabs.io.</sub>
