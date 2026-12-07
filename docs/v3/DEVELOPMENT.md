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

Auto Game, the default, records a full-screen app or one that has a profile. To record a screen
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
cargo run -p naddle-doctor -- encoder
cargo run -p naddle-doctor -- overlay <new file.png>
cargo run -p naddle-doctor -- save-sound <new file.wav>
```

They report metadata only. The frame probe drops its one frame unread and no audio stream is
opened. A listed encoder has not been test-encoded.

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
