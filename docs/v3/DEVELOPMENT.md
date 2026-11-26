# V3 development

V3 is the Rust successor in `rust/`. It does not capture anything yet; V2 (CMake, repository
root) is still the recorder.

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
its files in `%LOCALAPPDATA%\Naddle\v3`. It cannot record yet. V2 uses the same hotkeys, so run
only one of them.

## Doctors

```powershell
cargo run -p naddle-doctor -- capture --probe-first-display
cargo run -p naddle-doctor -- audio --list
cargo run -p naddle-doctor -- encoder
```

They report metadata only. The frame probe drops its one frame unread and no audio stream is
opened. A listed encoder has not been test-encoded.
