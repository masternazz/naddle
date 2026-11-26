# Naddle V2 Completion Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Close the remaining automated V2 gaps: safe updater verification, discoverable per-game configuration, local-only Voice Clip capability gating, and accurate project documentation.

**Architecture:** Keep Recorder Host as the only always-on capture owner. Put pure policy and file behavior behind engine tests; Studio only edits persisted settings and sends authenticated IPC requests. Voice Clip remains a separate, opt-in process and must be unavailable rather than silently falling back to cloud recognition.

**Tech Stack:** C++20, CMake/CTest, Win32, Windows Speech Recognition capability APIs, named-pipe IPC.

**Spec:** `docs/superpowers/specs/2026-11-03-v2-lightweight-recorder-design.md`

## Global Constraints

- Windows 10/11 only; C++20 and Visual Studio 2022 remain the supported toolchain.
- All clip, recognition, configuration, and update data remains local.
- No update check, download, extraction, install, downgrade, or rollback may occur without the corresponding user action and confirmation.
- Clips and settings under the configured clip root and `Videos\Naddle` must not be deleted or replaced by updates.
- Voice Clip is off by default; recognition audio and transcripts are never persisted.
- Hardware acceptance checks run only on a machine the user authorizes for capture testing.

### Task 1: Add copied-install updater integration tests

**Files:**
- Create: `tests/update_install_integration_tests.cpp`
- Modify: `tests/CMakeLists.txt`
- Modify: `apps/updater/main.cpp`

**Interfaces:**
- Produces `naddle-updater --install <staged-dir> --confirm` and `--rollback --confirm` fixture-safe execution using an explicit `--application-dir <directory>` test-only argument.
- Tests use directories created below `%TEMP%\naddle-update-tests-*`; they never target a real install.

- [ ] Write a fixture that creates `installed` and `staged` directories containing the five allowed application executables as small byte files.
- [ ] Verify `--install` without `--confirm` fails before any fixture bytes change.
- [ ] Verify confirmed install replaces only allowed application executables, creates `.naddle-rollback\rollback.manifest`, and leaves a fixture `Videos\Naddle\clip.mkv` unchanged.
- [ ] Verify confirmed rollback restores the original executable bytes and still leaves the fixture clip unchanged.
- [ ] Build `naddle_update_install_integration_tests`, run it, and commit `test: cover copied-install update rollback`.

### Task 2: Expose persisted per-game profiles in Studio

**Files:**
- Modify: `apps/desktop/panels.cpp`
- Modify: `apps/desktop/panels.hpp`
- Modify: `tests/config_configuration_tests.cpp`
- Modify: `docs/CONFIGURATION.md`

**Interfaces:**
- Consumes `naddle::config::GameProfile` and `ConfigurationDocument::profiles`.
- Produces a Studio Profiles window that can list, add, edit, and remove exact executable/path profiles while preserving all unrelated global settings.

- [ ] Write configuration round-trip coverage for a profile carrying capture mode, privacy mode, storage budget, and audio settings.
- [ ] Add a Profiles button to Studio and a native window containing a profile list plus Add, Save, and Remove controls.
- [ ] Validate executable names/paths through `validate_profiles` before saving; show its existing local error result instead of persisting an invalid rule.
- [ ] Save through `ConfigurationStore`, request Host settings reload, and verify existing profile tests plus configuration tests.
- [ ] Commit `feat: manage per-game profiles in Studio`.

### Task 3: Voice Clip local capability spike

**Files:**
- Create: `engine/include/naddle/voice/capability.hpp`
- Create: `engine/src/voice_capability_windows.cpp`
- Create: `tests/voice_capability_tests.cpp`
- Modify: `engine/CMakeLists.txt`, `tests/CMakeLists.txt`, `apps/desktop/panels.cpp`

**Interfaces:**
- Produces `VoiceCapability { available, unavailable, detail }` and `probe_voice_capability()`.
- Studio displays Voice Clip as disabled unless Windows reports locally installed speech recognition support; it does not create a listener or send audio anywhere.

- [ ] Write tests for deterministic formatting of available/unavailable capability results.
- [ ] Implement a Windows-only probe that reports the absence of local recognition support as unavailable without network access or package installation.
- [ ] Add an opt-in-only Studio setting with a local-only explanation, unavailable reason, and no listener startup code.
- [ ] Build the capability test, run the full Debug suite, and commit `feat: gate voice clips on local capability`.

### Task 4: Reconcile documentation and packaging claims

**Files:**
- Modify: `HANDOFF.md`, `README.md`, `docs/PRIVACY.md`, `docs/ROADMAP.md`

- [ ] Replace outdated statements that say tray ownership, Studio on-demand behavior, updater, storage pressure, or clip storage selection are unfinished.
- [ ] State that Voice Clip listening itself is not implemented; only local capability gating is available.
- [ ] State that packages are unsigned and all update operations require explicit action/confirmation.
- [ ] Run `rg -n "tray ownership|updater|not implemented|per-game|Voice Clip" HANDOFF.md README.md docs` and correct contradictory claims.
- [ ] Commit `docs: reconcile V2 completion status`.

### Task 5: Final verification and authorized hardware checklist

**Files:**
- Modify: `docs/TESTING.md`

- [ ] Document the operator checklist for authorized hardware validation: one NVIDIA/AMD/Intel system where available, one CPU-only configuration, display/window/Auto Game capture, microphone and voice-chat routes, focus privacy, storage pause/recovery, sleep/resume, and uninstall.
- [ ] Run `cmake --build --preset windows-release`, `ctest --preset windows-release --output-on-failure`, and `scripts/package.ps1 -SkipBuild`.
- [ ] Run the staged installer smoke test only when no existing Naddle process is present; verify Host start, uninstall, autostart removal, and no remaining process.
- [ ] Commit `docs: add V2 hardware validation checklist`.

## Execution Handoff

Plan saved at `docs/superpowers/plans/2026-11-10-v2-completion.md`. Execute inline in this session with explicit confirmation gates preserved.
