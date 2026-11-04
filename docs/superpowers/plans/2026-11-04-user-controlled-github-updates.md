# User-Controlled GitHub Updates Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add GitHub Releases updates where every check, download, upgrade, downgrade, rollback, and install is explicitly approved by the user.

**Architecture:** Studio owns review and confirmation. A separate updater executable queries `masternazz/naddle` GitHub Releases only after the user selects Check for updates. It records a rollback manifest before replacing executable files and preserves `Videos\Naddle` clips and configuration.

**Tech Stack:** C++20, WinHTTP, GitHub Releases REST API, Windows file APIs, CMake, CTest.

**Spec:** `docs/superpowers/specs/2026-11-03-v2-lightweight-recorder-design.md`

## Global Constraints

- Distribution source: `https://github.com/masternazz/naddle/releases`.
- Packages are unsigned. Show that warning plainly; never claim signature verification.
- No background update checks, downloads, installs, downgrade, or rollback.
- User confirmation is required before every state-changing action.
- Never stop Recorder Host until the user confirms the exact selected action.
- Preserve clips and configuration through all update actions.

### Task 1: Version and release-selection model

**Files:** Create `engine/include/naddle/update/release.hpp`, `engine/src/update_release.cpp`, `tests/update_release_tests.cpp`; modify `engine/CMakeLists.txt`, `tests/CMakeLists.txt`.

- [ ] Write tests for strict `major.minor.patch` comparison and `UpdateDirection { none, upgrade, downgrade }`.
- [ ] Implement `compare_versions(installed, selected)` and reject malformed release tags.
- [ ] Build `naddle_update_release_tests`, run it, and commit `feat: model explicit update directions`.

### Task 2: Explicit GitHub Releases query

**Files:** Create `apps/updater/main.cpp`, `apps/updater/CMakeLists.txt`; modify top-level `CMakeLists.txt` and `scripts/package.ps1`.

- [ ] Implement `naddle-updater --check` using WinHTTP only after Studio invokes it from a user click.
- [ ] Query `/repos/masternazz/naddle/releases`; parse only `tag_name`, `html_url`, and a matching `Naddle-<version>.zip` asset.
- [ ] Return local JSON that includes `signed:false` and `This package is unsigned; Windows may show a warning.`
- [ ] Never download during `--check`; add parser fixtures and tests.

### Task 3: Studio review and consent

**Files:** Modify `apps/desktop/main.cpp`, `apps/desktop/panels.cpp`, and `apps/desktop/panels.hpp`.

- [ ] Add an Updates screen with a user-initiated Check button.
- [ ] Separate Check, Download, and Install into distinct buttons.
- [ ] Before upgrade, show installed version, selected version, release-notes URL, unsigned warning, and `Upgrade` confirmation.
- [ ] Before downgrade, show the same information plus `Downgrade`; no action occurs until confirmed.
- [ ] Before rollback, show the recorded previous version and a separate `Rollback` confirmation.

### Task 4: Download and rollback

**Files:** Create `engine/include/naddle/update/rollback.hpp`, `engine/src/update_rollback.cpp`, `tests/update_rollback_tests.cpp`; modify updater and CMake files.

- [ ] Write temporary-directory tests that prove a manifest is saved before replacement and restores the original executable set.
- [ ] Permit download only through `--download <url> --confirm`; use a unique `%TEMP%\NaddleUpdate-*` directory and reject non-HTTPS redirects.
- [ ] Permit install only through `--install <staged-dir> --confirm`; stop Host only then, replace only application binaries, restart Host, and leave `Videos\Naddle` untouched.
- [ ] Permit rollback only through `--rollback --confirm`.

### Task 5: Packaging and verification

**Files:** Modify `scripts/package.ps1`, `README.md`, and `docs/PRIVACY.md`.

- [ ] Package `naddle-updater.exe` and document that it is unsigned and fully user-controlled.
- [ ] Run staged installer smoke test: install, verify Host starts, uninstall, verify autostart is disabled and no Naddle process remains.
- [ ] Run copied-install upgrade, downgrade, and rollback tests using temporary fixture directories only.
- [ ] Run `ctest --preset windows-release --output-on-failure` and commit the final implementation.

## Execution Handoff

Plan complete and saved here. Implement inline task-by-task with the explicit consent gates above.
