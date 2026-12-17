# V3 development

V3 is the Rust version in `rust/` with its desktop app in `studio/`, and it is the current version (alpha); V2 (CMake, repository root) is the older one.

Run from `rust/`. The toolchain is pinned by `rust-toolchain.toml`.

```powershell
cargo fmt --check
cargo clippy --workspace --all-targets --locked -- -D warnings
cargo test --workspace --locked
cargo build --workspace --release --locked
```

Design: `docs/superpowers/specs/2026-11-11-v3-rust-tauri-successor-design.md`.
Plan: `docs/superpowers/plans/2026-11-11-naddle-v3-rust-tauri-successor.md`.

## Host

`cargo run -p naddle-host -- --self-test` checks the pipe, hotkey dispatch and shutdown without
writing media. Without the flag the Host shows a tray icon, claims Ctrl+Shift+F8 to F10 and keeps
its files in `%LOCALAPPDATA%\Naddle\v3`. V2 uses the same hotkeys, so run only one of them.

Auto Game, the default, records a game installed through Steam, Epic or the Xbox app, or one Windows' Game Bar knows,
even in a window. It also records any other app that covers its whole monitor (not a maximized window), or any program with
a profile. When two qualify, a full-screen known game wins over a windowed or unknown one, and a profile over everything.
Programs on the voice chat and music lists are never picked unless they have a profile. To record a screen
instead, set `defaults.capture` in `config.json` to a display ID from the capture doctor, for
example `{"Display": "display:\\\\.\\DISPLAY2"}`. `record --cpu` in the doctor tests the processor
encoder.

The on-screen overlay (`OVERLAY.md`) is off by default. Its settings are this part of `config.json`, which Studio writes under Settings;
without `panel_hotkey` there is no panel. `"hide_overlay": true` in the `overrides` of a profile switches it off there.

```json
"overlay": {"enabled": true, "dot": true, "messages": true, "corner": "TopRight", "panel_hotkey": "Ctrl+Shift+F7"}
```

## Doctors

```powershell
cargo run -p naddle-doctor -- capture --probe-first-display
cargo run -p naddle-doctor -- audio --list
cargo run -p naddle-doctor -- audio --playing
cargo run -p naddle-doctor -- encoder
cargo run -p naddle-doctor -- overlay <new file.png>
cargo run -p naddle-doctor -- save-sound <new file.wav>
cargo run -p naddle-doctor -- voice
```

They report metadata only. The frame probe drops its one frame unread and no audio stream is
opened. A listed encoder has not been test-encoded.

`audio --playing` lists the programs Windows has sound open for (the list Studio's Sound page offers), by file name.

`voice` lists the installed Windows speech recognizers (SAPI 5) for voice clipping. It does not open the microphone.

`overlay` draws the overlay's dot, messages and panel at 100 and 150 %, on a dark and a bright picture, into a PNG. It
shows nothing on the screen.

`save-sound` writes the sound a saved clip plays to a WAV file (volume 70 % unless a number from 0 to 100 follows). It
plays nothing.

`record --capture-screen-and-audio <seconds>` records the primary display, system sound and the
microphone, then deletes the file. `--keep <new file.mp4>` keeps it.

`bench <seconds>` runs the real pipeline on a generated picture and tone. It captures nothing, plays nothing and
needs no display, so it works over SSH. Options: `--size WxH`, `--fps N`, `--height N`, `--no-audio`, `--disk`,
`--hevc`, `--hdr`, `--session`, `--channels N` (up to 8), `--voice`, and `--cpu`, `--amd` or `--nvidia`.
Results: `PERFORMANCE.md`.

## Versions and packaging

The Naddle version is in `rust/Cargo.toml` (the packaging script reads it), the `naddle-*` path dependencies in
`rust/`, `studio/package.json` and its lock, `studio/src-tauri/Cargo.toml` and `tauri.conf.json`. Change all of
them together, then refresh both `Cargo.lock` files with an offline build. `scripts\package-v3.ps1` builds with
`--locked` and writes `out\package\Naddle-Setup-<version>.exe`: an Inno Setup 6.5+ installer (`scripts/setup/naddle.iss`, per user,
no administrator rights). The script finds `ISCC.exe` itself (parameter `-Iscc`, `$env:ISCC`, registry, usual folders).
It fails on an Inno warning, and on a user name or build path in the programs or in the setup.

The setup closes the running Naddle in the install folder (WM_CLOSE, then a forced end after 15 seconds), keeps the
Run value `Naddle V3` as the person left it, can turn off V2's sign-in entry (restored on uninstall), and refuses to
run when started from a packaged (Store) app, whose registry writes stay private. Silent: `/VERYSILENT
/SUPPRESSMSGBOXES /NORESTART /TASKS=autostart,desktopicon,v2off`. Test it in the VM with `scripts/vm/install-test.ps1`.
`/REOPEN` opens Naddle when a silent setup is done; the updater passes it.

## Updates

Naddle touches the network only when the user presses a button under Settings, Advanced, Updates: "Check for updates"
reads `https://api.github.com/repos/masternazz/naddle/releases` (a plain GET with `User-Agent: Naddle/<version>`), and
"Update now" downloads the setup. There is no automatic check, no tray message and nothing kept between checks. The
box shows the running version and the switch "Include test versions (alpha, beta)", on by default
(`updates.test_versions` in `config.json`; an older file's `updates.check` is ignored). After a check it says "You have
the newest version", or shows the new version, its notes as plain text and Update now; errors are shown in plain words.

- Version choice (`naddle-core` `update.rs`): drafts are skipped; the tag without its `v` is compared by semver rules, so
  `0.5.0-alpha.1` < `0.5.0-alpha.2` < `0.5.0` < `0.5.1-alpha.1`; a pre-release tag, or a release marked pre-release on
  GitHub, is a test version. The highest one above the running version wins. The running version is the program's
  version (`0.5.0`), not the tag it was released as, so `v0.5.0-alpha.2` is not offered to someone on 0.5.0: give every
  release its own program version.
- Update now (Studio): reads the list again, takes that release's `Naddle-Setup-<version>.exe` (the tag's version, or
  the program version the packaging script uses) and `SHA256SUMS.txt`, downloads the setup into a new folder under
  `%TEMP%` (GitHub's redirect to its download host is followed, never from https to http), checks its size against the
  list and its SHA-256 against the line for that file, and stops with a message if anything is missing or does not
  match. Then it starts the setup with `/SILENT /SUPPRESSMSGBOXES /NORESTART /REOPEN` and quits. The setup closes the
  recorder, installs, starts the recorder and opens Studio again.
- Testing: `NADDLE_UPDATE_URL` replaces the list's address, and only while it is set `http://localhost` and
  `http://127.0.0.1` are allowed besides https. `cargo test` covers the version choice, the checksum file and a download
  from a local server; `cargo test -p naddle-windows -- --ignored real_github` asks the real GitHub.
  `scripts/vm/update-test.ps1` presses the Settings buttons in the VM against a fake GitHub on localhost (its header
  says how to run it).
- Security: the setup is not signed, and the checksum comes from the same release. It catches a broken or cut-off
  download, not a compromised GitHub account, which could replace both files. Code signing (and checking the signature
  before starting the setup) is the real fix.

### Making a release

1. Set the new version everywhere (above) and run `scripts\package-v3.ps1`. It writes `out\package\Naddle-Setup-<version>.exe`,
   `out\package\naddle-voice.exe` and `out\package\SHA256SUMS.txt`.
2. Tag the commit `v<version>`, with `-alpha.N` or `-beta.N` for a test version: `v0.5.0-alpha.1`.
3. Make the GitHub release from that tag, attach the three files (`Naddle-Setup-<version>.exe`, `naddle-voice.exe`, `SHA256SUMS.txt`), and tick "Set as a pre-release" for a test version.
   Publish it; drafts are not offered. Without the setup and `SHA256SUMS.txt` Update now refuses to install.
   The setup does not include add-ons. `naddle-voice.exe` is downloaded only from the Add-ons page, or by the updater when it is installed.
