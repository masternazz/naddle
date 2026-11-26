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
