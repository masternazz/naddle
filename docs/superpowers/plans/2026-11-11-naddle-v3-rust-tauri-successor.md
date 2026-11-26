# Naddle V3 Rust and Tauri Successor Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace the V2 C++ recorder in place with a local-first Rust Host and an on-demand Tauri control-room Studio, without interrupting or deleting a V2 user’s clips and settings.

**Architecture:** `naddle-host` is the only process permitted to capture, encode, handle hotkeys, own the tray, and mutate replay storage. `naddle-studio` is a Tauri 2 React application whose Rust sidecar communicates with the Host over authenticated per-user named-pipe IPC; the WebView receives sanitized state and has no direct capture, microphone, filesystem, shell, or network privilege. V2 remains installed and recoverable until V3 migration and a Host health handshake complete.

**Tech Stack:** Rust stable (pinned by `rust-toolchain.toml`), Cargo workspace, Tokio, Serde, Windows crate bindings, Windows Graphics Capture, WASAPI, Media Foundation, Tauri 2, React, TypeScript, Vite, Vitest, Playwright, SQLite, GitHub Actions.

## Global Constraints

- Windows 10/11 x86-64 only for the initial V3 release; do not claim untested hardware support.
- Keep existing C++ V2 build/test/package paths operational until the explicit cutover task.
- No account, telemetry, cloud clip storage, automatic update check, auto-download, or auto-install.
- `naddle-host` is the sole capture owner. Studio close/minimize/crash cannot stop a live replay buffer.
- All clip, raw-audio, transcript, settings, and catalog data remains local. Voice-trigger listening is out of scope.
- Tauri capabilities default-deny filesystem, shell, microphone, process, HTTP, and updater access; each permitted command is explicit and tested.
- Updates, migration, install, downgrade, and rollback require their own user action and final confirmation.
- V2 migration copies/version-tags settings and catalog data. It never moves or deletes V2 clips, settings, or catalog files.
- Preserve finished clips on storage pressure; pause/recover capture instead of automatic deletion.
- Use a custom Naddle token system and the approved Replay control-room layout; do not substitute a generic component-library dashboard.

---

## Target workspace layout

```text
rust/
  Cargo.toml                         # workspace manifest
  rust-toolchain.toml                # pinned stable toolchain
  crates/naddle-core/                # domain models, config, policies, migrations
  crates/naddle-ipc/                 # framed protocol and authenticated pipe client/server
  crates/naddle-windows/             # Windows API adapters and recovery journal
  apps/naddle-host/                  # capture owner, tray, hotkeys, IPC server
  apps/naddle-doctor/                # focused hardware diagnostics
  apps/naddle-migrate/               # V2 discovery, preview, copy, rollback metadata
studio/
  package.json                       # React/Vite tooling
  src/                               # control-room UI and component tests
  src-tauri/                         # Tauri Rust bridge, capabilities, packaging
  e2e/                               # Playwright accessibility/layout flows
docs/v3/                             # operational migration and validation guidance
```

### Task 1: Establish an isolated Rust workspace and repeatable quality gates

**Files:**
- Create: `rust/Cargo.toml`, `rust/rust-toolchain.toml`, `rust/.cargo/config.toml`
- Create: `rust/crates/naddle-core/{Cargo.toml,src/lib.rs}`
- Create: `rust/crates/naddle-ipc/{Cargo.toml,src/lib.rs}`
- Create: `rust/crates/naddle-windows/{Cargo.toml,src/lib.rs}`
- Create: `rust/apps/naddle-host/{Cargo.toml,src/main.rs}`
- Create: `rust/apps/naddle-doctor/{Cargo.toml,src/main.rs}`
- Create: `.github/workflows/v3-rust.yml`, `docs/v3/DEVELOPMENT.md`
- Modify: `.gitignore`, `README.md`

**Interfaces:**
- Produces Cargo workspace packages `naddle-core`, `naddle-ipc`, `naddle-windows`, `naddle-host`, and `naddle-doctor`.
- Produces `cargo fmt --check`, `cargo clippy --workspace --all-targets -- -D warnings`, and `cargo test --workspace` as V3 gates.

- [x] **Step 1: Add the failing workspace smoke test.**

```rust
#[test]
fn workspace_identity_is_v3() {
    assert_eq!(naddle_core::PRODUCT_GENERATION, 3);
}
```

- [x] **Step 2: Run the test before implementation.**

Run: `cargo test -p naddle-core workspace_identity_is_v3`

Expected: FAIL because the workspace/package does not exist.

- [x] **Step 3: Add the minimal manifests and identity API.**

```rust
pub const PRODUCT_GENERATION: u32 = 3;
pub const PRODUCT_NAME: &str = "Naddle";
```

Pin the Rust toolchain in `rust-toolchain.toml`; deny warnings in CI; configure target directories under `rust/target` so V2 CMake output remains isolated.

- [x] **Step 4: Add CI that runs format, clippy, tests, and the Windows build.**

Use `windows-latest`, install the pinned toolchain, and execute exactly the local commands documented in `docs/v3/DEVELOPMENT.md`.

- [x] **Step 5: Verify the workspace.**

Run: `cargo fmt --check; cargo clippy --workspace --all-targets -- -D warnings; cargo test --workspace`

Expected: all commands exit 0.

- [x] **Step 6: Commit.**

```powershell
git add rust .github/workflows/v3-rust.yml docs/v3/DEVELOPMENT.md .gitignore README.md
git commit -m "build: scaffold V3 Rust workspace"
```

### Task 2: Define versioned V3 settings, profiles, catalog, and atomic local storage

**Files:**
- Create: `rust/crates/naddle-core/src/{config.rs,profile.rs,catalog.rs,storage.rs,error.rs}`
- Create: `rust/crates/naddle-core/tests/{config_round_trip.rs,profile_resolution.rs,catalog_recovery.rs}`
- Modify: `rust/crates/naddle-core/src/lib.rs`, `rust/crates/naddle-core/Cargo.toml`

**Interfaces:**
- Produces `V3Config`, `GameProfile`, `EffectiveProfile`, `ClipRecord`, and `LocalStore`.
- `LocalStore::load<T: DeserializeOwned>(path) -> Result<T, StoreError>` and `LocalStore::save_atomic<T: Serialize>(path, value) -> Result<(), StoreError>`.
- `resolve_profile(defaults: &RecorderSettings, profiles: &[GameProfile], game: &ExecutableIdentity) -> EffectiveProfile`.

- [x] **Step 1: Write failing tests for a full config/profile round trip and corrupt-file quarantine.**

```rust
#[test]
fn exact_path_profile_beats_filename_profile() {
    let effective = resolve_profile(&defaults(), &profiles(), &exe("C:/Games/Valorant/valorant.exe"));
    assert_eq!(effective.profile_name.as_deref(), Some("Valorant competitive"));
}
```

- [x] **Step 2: Run the focused tests.**

Run: `cargo test -p naddle-core --test profile_resolution --test config_round_trip`

Expected: FAIL because the domain types do not exist.

- [x] **Step 3: Implement serde-versioned documents and atomic write/backup behavior.**

Use a temporary sibling file, flush it, atomically replace the destination, and retain the prior valid document as a single recovery backup. Reject duplicate executable matchers and unsupported schema versions before replacement.

- [x] **Step 4: Add catalog transaction tests.**

Cover add, favorite/tag changes, trash/restore, corrupt catalog quarantine, and preservation of unrelated records.

- [x] **Step 5: Verify.**

Run: `cargo test -p naddle-core; cargo clippy -p naddle-core --all-targets -- -D warnings`

Expected: all tests pass and no lint warnings remain.

- [x] **Step 6: Commit.**

```powershell
git add rust/crates/naddle-core
git commit -m "feat: add V3 local configuration and catalog models"
```

### Task 3: Build authenticated Host IPC and sanitized status projection

**Files:**
- Create: `rust/crates/naddle-ipc/src/{frame.rs,protocol.rs,auth.rs,client.rs,server.rs}`
- Create: `rust/crates/naddle-ipc/tests/{protocol_contract.rs,auth_rejection.rs}`
- Create: `rust/crates/naddle-core/src/status.rs`
- Modify: `rust/crates/naddle-{core,ipc}/src/lib.rs`, `rust/crates/naddle-ipc/Cargo.toml`

**Interfaces:**
- Produces `HostCommand::{GetStatus, SaveReplay, SetPaused, AddMarker, ReloadConfiguration}`.
- Produces `HostStatus { phase, capture_mode, active_profile, storage, audio_routes, revision, detail }` where `phase` is `Idle | WaitingForGame | Buffering | Saving | PrivacyMasking | StoragePaused | Faulted`.
- Produces `AuthenticatedPipeServer::serve_current_user(pipe_name, handler)` and `PipeClient::request(command)`.

- [x] **Step 1: Write rejecting protocol/authentication tests.**

```rust
#[tokio::test]
async fn unauthenticated_client_cannot_save_replay() {
    let reply = test_server().send_without_token(HostCommand::SaveReplay { seconds: 30 }).await;
    assert_eq!(reply.code, ReplyCode::Unauthenticated);
}
```

- [x] **Step 2: Run the focused test and record the expected failure.**

Run: `cargo test -p naddle-ipc unauthenticated_client_cannot_save_replay`

Expected: FAIL because no protocol/server exists.

- [x] **Step 3: Implement length-delimited, versioned messages and per-user authentication.**

Use a generated, user-local token file with restrictive Windows ACLs. Enforce a maximum frame size, protocol version negotiation, monotonically increasing configuration revision, and explicit `ReplyCode` values. Do not serialize raw capture targets, audio samples, or credentials.

- [x] **Step 4: Add contract fixtures for every command and terminal error.**

Test malformed frames, unsupported version, stale revision, command timeout, Host unavailable, and faulted-status read behavior.

- [x] **Step 5: Verify.**

Run: `cargo test -p naddle-ipc; cargo clippy -p naddle-ipc --all-targets -- -D warnings`

Expected: contract and rejection tests pass.

- [x] **Step 6: Commit.**

```powershell
git add rust/crates/naddle-core/src/status.rs rust/crates/naddle-ipc
git commit -m "feat: add authenticated V3 Host IPC"
```

### Task 4: Implement Host lifecycle, tray ownership, hotkeys, and recovery journal

**Files:**
- Create: `rust/apps/naddle-host/src/{app.rs,main.rs,hotkeys.rs,tray.rs,journal.rs,settings_source.rs}`
- Create: `rust/apps/naddle-host/tests/{lifecycle.rs,journal_recovery.rs,hotkey_dispatch.rs}`
- Create: `rust/crates/naddle-windows/src/{tray.rs,hotkeys.rs,startup.rs}`
- Modify: `rust/apps/naddle-host/Cargo.toml`, `rust/crates/naddle-windows/src/lib.rs`

**Interfaces:**
- Produces `HostApp::run()`, `HostLifecycle::{start,stop,reload,shutdown}`, and `RecoveryJournal::{begin,complete,recover}`.
- Produces tray actions `SaveReplay`, `PauseResume`, `OpenStudio`, `Quit` and hotkey actions mapped to `HostCommand` behavior.

- [x] **Step 1: Write failing lifecycle tests with fake capture and tray ports.**

```rust
#[tokio::test]
async fn studio_disconnect_does_not_stop_buffering() {
    let host = running_host(fake_capture());
    host.drop_studio_client().await;
    assert_eq!(host.status().await.phase, RecorderPhase::Buffering);
}
```

- [x] **Step 2: Run the lifecycle test.**

Run: `cargo test -p naddle-host studio_disconnect_does_not_stop_buffering`

Expected: FAIL because Host lifecycle ports are absent.

- [x] **Step 3: Implement the state machine and journal.**

Persist a journal entry before a replay transition that can create incomplete media. On next start, reconcile only incomplete artifacts and retain finished clips. Host reload restarts only the replay pipeline when configuration change classification requires it.

- [x] **Step 4: Implement Windows tray/hotkey adapters behind traits.**

Tray remains inside Host; Studio opening is a detached process launch request. Keep fake ports for deterministic tests and ensure `Quit` performs an orderly journal completion.

- [x] **Step 5: Verify.**

Run: `cargo test -p naddle-host; cargo run -p naddle-host -- --self-test`

Expected: all fake-port tests pass; self-test proves IPC, hotkey dispatch, and orderly shutdown without media persistence.

- [x] **Step 6: Commit.**

```powershell
git add rust/apps/naddle-host rust/crates/naddle-windows
git commit -m "feat: add resilient V3 Host lifecycle"
```

Done 2026-11-26, with these changes:

- `startup.rs` is not created; autostart belongs to `autostart.rs` in Task 6.
- Added `RecorderPhase::Paused`, which Task 8 needs.
- The shipped Host uses a capture port that always reports it cannot record. Task 5 replaces it.
- Task 5 must cover storage-reserve pause, profile resolution and saving outside the lock.
- Pressing a real hotkey and clicking the tray menu are still unverified.

### Task 5: Port capture, replay, audio/privacy, and storage-pressure policy behind Windows adapters

**Files:**
- Create: `rust/crates/naddle-core/src/{replay.rs,privacy.rs,storage_policy.rs,audio_routes.rs}`
- Create: `rust/crates/naddle-windows/src/{capture.rs,wasapi.rs,media_foundation.rs,free_space.rs}`
- Create: `rust/apps/naddle-doctor/src/{main.rs,capture_doctor.rs,audio_doctor.rs,encoder_doctor.rs}`
- Create: `rust/crates/naddle-core/tests/{replay_policy.rs,privacy_policy.rs,storage_policy.rs}`
- Modify: `rust/apps/naddle-{host,doctor}/Cargo.toml`, `rust/crates/naddle-{core,windows}/src/lib.rs`

**Interfaces:**
- Produces `ReplayCoordinator`, `PrivacyPolicy`, `StoragePolicy`, `AudioRouteSet`, and `CapturePort`/`EncoderPort`/`AudioPort` traits.
- `ReplayCoordinator::save_last(Duration) -> Result<ClipJob, ReplayError>` freezes finalized segments without stopping capture.
- `StoragePolicy::decide(free_bytes, reserve_bytes, manually_paused) -> StorageDecision`.

- [x] **Step 1: Write pure policy tests before Windows API work.**

```rust
#[test]
fn privacy_mask_keeps_microphone_and_discards_game_routes() {
    let result = PrivacyPolicy::MaskVideoKeepMic.apply(routes(game(), mic(), voice()));
    assert_eq!(result.enabled_routes(), [AudioRoute::Microphone]);
}
```

- [x] **Step 2: Run policy tests.**

Run: `cargo test -p naddle-core --test privacy_policy --test storage_policy --test replay_policy`

Expected: FAIL before the policy module is implemented.

- [x] **Step 3: Implement deterministic core policy and bounded job queues.**

Require segment timestamps to be monotonic; reject unsafe route transitions; pause capture below reserve; resume only after reserve recovery and only if the user did not manually pause. Finalization, thumbnails, and catalog work use bounded workers separate from capture.

- [x] **Step 4: Implement Windows adapters incrementally.**

Port one diagnostic path at a time: enumerate capture targets, probe WGC frame acquisition, probe WASAPI endpoints/routes, then probe Media Foundation encoders. Each adapter returns typed capability/error values; none writes raw capture data unless the operator invokes the relevant doctor.

- [ ] **Step 5: Wire adapters into Host only after doctor success.**

The Host reports `WaitingForGame`, `PrivacyMasking`, `StoragePaused`, or `Faulted` with remediation detail instead of silently falling back or continuing unsafe capture.

- [ ] **Step 6: Verify.**

Run: `cargo test -p naddle-core -p naddle-host; cargo run -p naddle-doctor -- capture --probe-first-display; cargo run -p naddle-doctor -- audio --list`

Expected: policy tests pass; doctors emit local metadata/capability results and retain no raw media.

- [ ] **Step 7: Commit.**

```powershell
git add rust/crates/naddle-core rust/crates/naddle-windows rust/apps/naddle-host rust/apps/naddle-doctor
git commit -m "feat: add V3 replay and Windows capture adapters"
```

Progress 2026-11-26: V3 records a chosen display or window.

Done: replay, privacy, storage and audio policies; doctors; WGC capture; BGRA to NV12 conversion;
hardware H.264; WASAPI system and microphone capture; MP4 with one AAC track per route that
captured anything; the real `CapturePort`.

Live on one PC (RTX 3090): 6 s at 3840x2160/60 gave 360 frames, keyframes every 2 s, clean decode;
a tone began 0.09 s after it was requested; mean colour within 2 levels of a screenshot; the Host
saved by hotkey, and reported a closed captured window as a fault without crashing.

Added later the same day: Auto Game (a full-screen app, or one with a profile; the captured game
is kept when focus moves), focus privacy inside the recorder, profile settings, and a processor
encoder used when no graphics encoder works (about 33 fps at 3840x2160 on a 7950X3D).

Remaining before Step 5 can be ticked:

- Markers, microphone or output device change, saving outside the Host lock.
- Live checks: manual pause, storage pause, long run, minimised and resized windows, AMD hardware.

Live in a Windows 11 VM without a GPU (processor encoder, software rendering), 2026-11-26: Auto
Game waited, armed on the profiled app, and returned to waiting when it closed. Black-video mode
gave black picture and silent system audio exactly while another app was in front. Pause mode left
that time out. The first pause run produced two frames 15 ms apart at the splice; fixed and rerun.
The start of each VM clip has a short gap while the processor encoder warms up.

### Task 6: Add V2 discovery, previewed migration, in-place autostart switch, and rollback metadata

**Files:**
- Create: `rust/apps/naddle-migrate/{Cargo.toml,src/lib.rs,src/discovery.rs,src/preview.rs,src/apply.rs,src/rollback.rs}`
- Create: `rust/apps/naddle-migrate/tests/{discovery.rs,preview.rs,apply_rollback.rs}`
- Create: `rust/crates/naddle-windows/src/{v2_paths.rs,autostart.rs}`
- Create: `docs/v3/MIGRATION.md`
- Modify: `rust/Cargo.toml`, `rust/crates/naddle-windows/src/lib.rs`

**Interfaces:**
- Produces `MigrationPreview { settings_found, profiles_found, clip_roots, catalog_entries, skipped, writes }`.
- `discover_v2() -> Result<V2Discovery, MigrationError>`, `preview(discovery) -> MigrationPreview`, and `apply(preview, confirmation) -> Result<MigrationReceipt, MigrationError>`.
- `MigrationReceipt` holds V2 autostart backup and V3 rollback metadata.

- [ ] **Step 1: Create copied V2 fixture directories and failing migration tests.**

```rust
#[test]
fn migration_copies_configuration_without_moving_v2_clips() {
    let receipt = migrate_fixture(confirm());
    assert!(receipt.v3_config.exists());
    assert_eq!(read_bytes(v2_clip()), b"finished clip");
}
```

- [ ] **Step 2: Run the fixture tests.**

Run: `cargo test -p naddle-migrate --test apply_rollback`

Expected: FAIL because discovery and migration are absent.

- [ ] **Step 3: Implement discovery and immutable preview.**

Locate only known current-user V2 paths; normalize clip roots; parse configuration/catalog defensively; report corrupt or unsupported files as skipped rather than inventing data. Preview includes every V3 write and never performs mutation.

- [ ] **Step 4: Implement confirmed copy and health-gated autostart switch.**

Write V3 settings atomically, start V3 Host in health-check mode, and replace V2 autostart only after the health handshake and explicit confirmation. Persist rollback metadata before changing autostart.

- [ ] **Step 5: Test failure paths and rollback.**

Cover declined confirmation, corrupt V2 file, failed V3 health check, interrupted copy, autostart restore, and byte-for-byte V2 clip preservation.

- [ ] **Step 6: Commit.**

```powershell
git add rust/apps/naddle-migrate rust/crates/naddle-windows docs/v3/MIGRATION.md
git commit -m "feat: add previewed V2 migration"
```

### Task 7: Scaffold the Tauri Studio with deny-by-default capabilities and the Naddle design system

**Files:**
- Create: `studio/{package.json,vite.config.ts,tsconfig.json,index.html}`
- Create: `studio/src-tauri/{Cargo.toml,build.rs,tauri.conf.json,src/main.rs,src/commands.rs}`
- Create: `studio/src-tauri/capabilities/{studio-core.json,studio-dialog.json}`
- Create: `studio/src/{main.tsx,App.tsx,styles/tokens.css,styles/reset.css,lib/host.ts,lib/contracts.ts}`
- Create: `studio/src/components/{AppShell.tsx,Button.tsx,StatusChip.tsx,EmptyState.tsx}`
- Create: `studio/src/**/*.test.tsx`, `studio/vitest.config.ts`

**Interfaces:**
- Produces `HostApi` with `getStatus()`, `saveReplay(seconds)`, `setPaused(paused)`, `addMarker()`, and `subscribeStatus(listener)`.
- Produces design tokens `--surface-0`, `--surface-1`, `--text-primary`, `--text-muted`, `--accent-ready`, `--space-1` through `--space-8`, and `--control-radius`.
- Capability files allow only Studio’s named Rust commands; no Tauri filesystem/shell/http/microphone plugin is enabled.

- [ ] **Step 1: Write failing component and command-boundary tests.**

```tsx
it("does not render a save action while the Host is unavailable", () => {
  render(<AppShell status={hostUnavailable()} />);
  expect(screen.getByText("Recorder unavailable")).toBeVisible();
  expect(screen.queryByRole("button", { name: "Save replay" })).toBeNull();
});
```

- [ ] **Step 2: Run the frontend test before implementation.**

Run: `npm --prefix studio test -- --run`

Expected: FAIL because Studio files do not exist.

- [ ] **Step 3: Create the Tauri/Rust bridge and narrow capability manifests.**

Tauri command handlers call only `naddle-ipc` through a Studio-side Rust client. Parse each request into typed contracts, enforce current-user endpoint selection, and serialize only sanitized `HostStatus`.

- [ ] **Step 4: Implement tokens and accessible primitives.**

Use CSS variables, 44px minimum interactive targets, visible focus rings, semantic buttons/landmarks, reduced-motion handling, and no dependency on a generic dashboard component library.

- [ ] **Step 5: Verify.**

Run: `npm --prefix studio run lint; npm --prefix studio test -- --run; cargo test --manifest-path studio/src-tauri/Cargo.toml`

Expected: web and Rust bridge tests pass with no disallowed capability/plugin present.

- [ ] **Step 6: Commit.**

```powershell
git add studio
git commit -m "feat: scaffold V3 Tauri Studio securely"
```

### Task 8: Implement the approved Replay control-room Studio screen

**Files:**
- Create: `studio/src/features/replay/{ReplayPage.tsx,ReplayTimeline.tsx,ReplayActions.tsx,RecentClips.tsx,SystemHealth.tsx,replay.test.tsx}`
- Create: `studio/src/components/{SideNav.tsx,LayoutFrame.tsx}`
- Modify: `studio/src/{App.tsx,styles/tokens.css}`, `studio/src/lib/contracts.ts`
- Create: `studio/e2e/replay-control-room.spec.ts`

**Interfaces:**
- `ReplayPage` consumes `HostStatus` and `RecentClip[]`.
- `ReplayTimeline` consumes `{ retainedSeconds, configuredSeconds, phase }` and never renders a fake-live capture frame.
- `ReplayActions` invokes only `HostApi.saveReplay`, `HostApi.setPaused`, and `HostApi.addMarker` after the user click.

- [ ] **Step 1: Write failing control-room tests from the approved mock.**

```tsx
it("shows privacy masking as the primary replay state", () => {
  render(<ReplayPage status={privacyMaskingStatus()} recentClips={[]} />);
  expect(screen.getByText("Privacy masking is active")).toBeVisible();
  expect(screen.getByRole("button", { name: "Save replay" })).toBeDisabled();
});
```

- [ ] **Step 2: Run the focused test.**

Run: `npm --prefix studio test -- --run src/features/replay/replay.test.tsx`

Expected: FAIL before the page exists.

- [ ] **Step 3: Implement the three-column desktop and one-column narrow layout.**

Place Replay/Library/Games/Profiles/Audio routes/Storage/Settings in the side navigation; use a dominant replay surface and timeline in the main panel; show recent clips and compact health facts at right. At narrow widths stack navigation, replay, recent clips, and health without hiding state.

- [ ] **Step 4: Implement explicit state/error variants.**

Cover idle/waiting, buffering, saving, paused, privacy masking, storage paused, faulted, and Host unavailable. Each uses a plain explanation plus one resolution action where applicable; no toast replaces a persistent fault state.

- [ ] **Step 5: Add keyboard, reduced-motion, and viewport tests.**

Run Playwright at 1440x900, 1024x768, 768x1024, and 390x844. Assert focus order, no horizontal overflow, visible labels, 44px controls, and that replay actions are unavailable when Host status disallows them.

- [ ] **Step 6: Commit.**

```powershell
git add studio/src studio/e2e
git commit -m "feat: add V3 replay control-room Studio"
```

### Task 9: Add Library, profiles, audio/storage controls, and local edit jobs

**Files:**
- Create: `studio/src/features/{library,profiles,audio,storage}/**/*.tsx`
- Create: `studio/src/features/{library,profiles,audio,storage}/**/*.test.tsx`
- Create: `rust/crates/naddle-core/src/{library_jobs.rs,clip_editor.rs}`
- Create: `rust/apps/naddle-host/src/{library_service.rs,profile_service.rs}`
- Modify: `rust/crates/naddle-{core,ipc}/src/{lib.rs,protocol.rs}`, `studio/src/lib/{contracts.ts,host.ts}`

**Interfaces:**
- Produces `ListClips`, `UpdateClipMetadata`, `MoveClipToTrash`, `RestoreClip`, `CreateTrimJob`, `ExportMp4`, `ListProfiles`, `SaveProfile`, `RemoveProfile`, `PreviewAudioRoutes`, and `SaveStoragePolicy` IPC commands.
- Each long-running edit returns `JobId`; status arrives as `LibraryJobStatus` events. Capture workers never await a library job.

- [ ] **Step 1: Write failing Host/core policy tests and Studio intent tests.**

```rust
#[tokio::test]
async fn export_job_does_not_block_replay_save() {
    let host = running_host_with_slow_export();
    host.start_export(clip_id()).await.unwrap();
    assert!(host.save_replay(Duration::from_secs(30)).await.is_ok());
}
```

- [ ] **Step 2: Run focused Rust and UI tests.**

Run: `cargo test -p naddle-host export_job_does_not_block_replay_save; npm --prefix studio test -- --run`

Expected: FAIL before job services and screens exist.

- [ ] **Step 3: Implement bounded library jobs and catalog mutation rules.**

Use a bounded queue, cancellation state, and atomic output files. Trash moves are recoverable; finished clips are never silently removed for storage policy. Thumbnails and waveform/scrubber metadata are derived jobs, not capture-thread work.

- [ ] **Step 4: Implement Library and profile UX.**

Library supports per-game collections, search, favorites, tags, duplicate review, trim, MP4 export, and trash/restore. Profiles show global inheritance versus overrides and validate exact-path/filename match ambiguity before save.

- [ ] **Step 5: Implement Audio routes and storage UX.**

Show all configured routes before enabling them, include privacy implications, and require a user save action. Storage screen selects an absolute clip root, shows reserve/health, and explains pause/recovery without offering automatic deletion.

- [ ] **Step 6: Verify and commit.**

Run: `cargo test -p naddle-core -p naddle-host; npm --prefix studio test -- --run; npm --prefix studio run e2e`

```powershell
git add rust studio
git commit -m "feat: add V3 library and recorder controls"
```

### Task 10: Package V3, add explicit update/migration review, and complete validation gates

**Files:**
- Create: `studio/src/features/{onboarding,migration,updates}/**/*.tsx`
- Create: `studio/src/features/{onboarding,migration,updates}/**/*.test.tsx`
- Create: `studio/src-tauri/src/{migration.rs,updates.rs,packaging.rs}`
- Create: `scripts/package-v3.ps1`, `scripts/test-v3.ps1`, `docs/v3/{TESTING.md,OPERATIONS.md}`
- Modify: `.github/workflows/v3-rust.yml`, `README.md`, `docs/ROADMAP.md`

**Interfaces:**
- `MigrationPage` renders `MigrationPreview` and invokes `applyMigration` only after the final confirmation control.
- `UpdateReviewPage` renders `UpdateDirection::{Upgrade,Downgrade,Rollback}`; each operation has its own confirmation state.
- `scripts/test-v3.ps1` runs Rust/Studio tests and refuses staged install smoke when an existing V2/V3 Host or Studio process is detected.

- [ ] **Step 1: Write failing migration/update review tests.**

```tsx
it("cannot enable migration apply until the import summary is acknowledged", async () => {
  render(<MigrationPage preview={fixturePreview()} />);
  expect(screen.getByRole("button", { name: "Import V2 data" })).toBeDisabled();
  await userEvent.click(screen.getByLabelText("I reviewed the files to be copied"));
  expect(screen.getByRole("button", { name: "Import V2 data" })).toBeEnabled();
});
```

- [ ] **Step 2: Run the focused test.**

Run: `npm --prefix studio test -- --run src/features/migration`

Expected: FAIL before the review UI exists.

- [ ] **Step 3: Implement review-only UI and explicit action confirmations.**

Migration first fetches a read-only preview. Update check is user initiated; the check, download, install/downgrade, and rollback have distinct UI transitions and command invocations. The package clearly reports unsigned status until the owner provides signing material.

- [ ] **Step 4: Implement V3 packaging and staged smoke automation.**

Build Host, Studio, doctors, migration tool, and installer into a staged folder. Test install, autostart, Host start, Studio open/close independence, uninstall, autostart removal, V2 preservation, and rollback in a disposable test account or VM.

- [ ] **Step 5: Add final automated and authorized-manual checklists.**

Document NVIDIA/AMD/Intel/CPU-only coverage, capture modes, audio routes, privacy, storage, sleep/resume, migration, update, accessibility keyboard navigation, and screen-size checks. Record hardware results; do not infer support.

- [ ] **Step 6: Verify and commit.**

Run: `powershell -ExecutionPolicy Bypass -File scripts/test-v3.ps1; powershell -ExecutionPolicy Bypass -File scripts/package-v3.ps1`

```powershell
git add studio rust scripts docs/v3 .github/workflows/v3-rust.yml README.md docs/ROADMAP.md
git commit -m "feat: package V3 Rust recorder"
```

## Plan self-review

- **Spec coverage:** Tasks 1–5 establish the Rust Host, policy, IPC, Windows capture, replay, privacy, storage, hotkeys, tray, and recovery. Task 6 covers V2 in-place migration and rollback. Tasks 7–9 cover Tauri capabilities, approved control-room UI, accessibility, profiles, audio/storage, and library jobs. Task 10 covers consented update/migration UX, packaging, and hardware gates.
- **No-placeholder scan:** Every task lists files, produced interfaces, failing verification, implementation boundary, passing verification, and a commit command. “Later” scope from the spec is deliberately excluded rather than deferred inside a task.
- **Type consistency:** `HostStatus`, `HostCommand`, `MigrationPreview`, `MigrationReceipt`, `LibraryJobStatus`, and `HostApi` are introduced before their consumers and retain the same spelling across tasks.

## Execution Handoff

Plan complete and saved to `docs/superpowers/plans/2026-11-11-naddle-v3-rust-tauri-successor.md`. Two execution options:

1. **Subagent-Driven (recommended)** - I dispatch a fresh subagent per task, review between tasks, fast iteration

2. **Inline Execution** - Execute tasks in this session using executing-plans, batch execution with checkpoints for review

Which approach?
