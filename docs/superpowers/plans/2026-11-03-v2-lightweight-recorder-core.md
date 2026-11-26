# Naddle V2 Lightweight Recorder Core Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make the existing C++ Recorder Host automatically arm lightweight game replay, apply per-game privacy rules, and report recorder health without adding permanent Studio work.

**Architecture:** Keep the existing Recorder Host as the only capture owner. Add pure engine policies for Auto Game eligibility, privacy, marker hotkeys, and storage decisions; the Host translates them into existing coordinator commands. Persist rules in the atomic configuration document and extend IPC with sanitized health only.

**Tech Stack:** C++20, CMake, Win32, Windows Graphics Capture, WASAPI, Media Foundation, named-pipe IPC.

**Spec:** `docs/superpowers/specs/2026-11-03-v2-lightweight-recorder-design.md`

> **Execution update (2026-11-03):** Tasks 1–3 are complete. Task 4 was
> deliberately stopped because `ReplayRecorder` could not accept a selected
> target or apply privacy behavior. Its replacement is
> `2026-11-03-v2-capture-control-engine.md`; complete that plan before
> resuming this plan's Host and health work.

## Global Constraints

- Windows 10/11 only; retain C++20/CMake/Visual Studio 2022.
- Recorder Host is the only always-on capture process; Studio and library work never become host services.
- With no eligible game, create no capture, encoder, or audio resources; target under 100 MB RAM and effectively zero sustained CPU.
- Lite defaults to 30-second 1080p60 replay with system/game audio and microphone; hardware first, explicit CPU fallback.
- Auto Game masks video black while retaining mic by default; excluded applications are never captured.
- Storage pressure pauses capture, sounds, and reports without deleting or moving saved clips automatically.
- Preserve the existing uncommitted `apps/recorder-host/main.cpp` change.

---

## Delivery split

This plan is the independently shippable Recorder Core. The Taste-guided Studio redesign, recycle UI, updater/rollback, installer/signing, complete settings UI, and the optional Voice Clip service get separate plans because they can ship independently of capture safety. They consume the stable settings and sanitized status built here. The Voice Clip plan begins with a local-grammar feasibility spike.

### Task 1: Persist V2 lightweight policy

**Files:**
- Modify: `engine/include/naddle/config/settings.hpp`
- Modify: `engine/include/naddle/config/configuration_codec.hpp`
- Modify: `engine/src/config_configuration_codec.cpp`
- Modify: `engine/src/settings.cpp`
- Test: `tests/config_configuration_tests.cpp`
- Test: `tests/settings_tests.cpp`

**Interfaces:**
- Produces `ResourceProfile { lite, full }`, `FocusPrivacyMode { black_video_keep_microphone, pause_capture, continue_capture }`.
- `AppSettings` gains `resource_profile`, `focus_privacy_mode`, `excluded_executables`, and `library_budget_bytes`.

- [ ] **Step 1: Write failing migration and validation tests**

```cpp
document.settings.resource_profile = naddle::ResourceProfile::lite;
document.settings.focus_privacy_mode =
    naddle::FocusPrivacyMode::black_video_keep_microphone;
document.settings.excluded_executables = {"launcher.exe", "BROWSER.EXE"};
document.settings.library_budget_bytes = 20ULL * 1024 * 1024 * 1024;
const auto decoded = naddle::config::decode_configuration(
    naddle::config::encode_configuration(document).text);
expect(decoded.document->settings.excluded_executables ==
           std::vector<std::string>({"launcher.exe", "BROWSER.EXE"}),
       "V2 exclusions round trip");
```

- [ ] **Step 2: Verify the tests fail**

Run: `cmake --build --preset windows-release --target naddle_config_configuration_tests naddle_settings_tests; ctest --preset windows-release -R "naddle_(config_configuration|settings)_tests" --output-on-failure`

Expected: compilation fails because the V2 fields do not exist.

- [ ] **Step 3: Implement schema versioning and strict validation**

```cpp
enum class ResourceProfile { lite, full };
enum class FocusPrivacyMode {
  black_video_keep_microphone, pause_capture, continue_capture
};

struct AppSettings {
  std::uint32_t schema_version{current_settings_schema};
  ResourceProfile resource_profile{ResourceProfile::lite};
  FocusPrivacyMode focus_privacy_mode{
      FocusPrivacyMode::black_video_keep_microphone};
  std::vector<std::string> excluded_executables;
  std::uint64_t library_budget_bytes{20ULL * 1024 * 1024 * 1024};
  // Existing fields remain unchanged.
};
```

Increment settings/configuration versions. Prior documents receive these defaults. Reject an empty or non-filename exclusion, duplicates under ordinal case-insensitive comparison, and a zero library budget. Encode only stable text values: `lite`, `full`, `black_video_keep_microphone`, `pause_capture`, and `continue_capture`.

- [ ] **Step 4: Run focused tests**

Run: `cmake --build --preset windows-release --target naddle_config_configuration_tests naddle_settings_tests; ctest --preset windows-release -R "naddle_(config_configuration|settings)_tests" --output-on-failure`

Expected: PASS.

- [ ] **Step 5: Commit**

```powershell
git add engine/include/naddle/config/settings.hpp engine/include/naddle/config/configuration_codec.hpp engine/src/config_configuration_codec.cpp engine/src/settings.cpp tests/config_configuration_tests.cpp tests/settings_tests.cpp
git commit -m "feat: persist lightweight recorder policy"
```

### Task 2: Decide Auto Game eligibility and focus privacy in pure engine code

**Files:**
- Create: `engine/include/naddle/game/capture_policy.hpp`
- Create: `engine/src/game_capture_policy.cpp`
- Modify: `engine/CMakeLists.txt`
- Create: `tests/game_capture_policy_tests.cpp`
- Modify: `tests/CMakeLists.txt`

**Interfaces:**
- Produces `CapturePolicyDecision decide_capture_policy(const AppSettings&, const std::optional<ForegroundApplication>&, const std::optional<ActiveCaptureTarget>&)`.
- Produces `CapturePolicyAction { arm, keep_buffering, mask_video, pause, disarm }`.

- [ ] **Step 1: Write failing policy tests**

```cpp
const auto excluded = naddle::game::decide_capture_policy(
    settings, foreground("Browser.EXE"), std::nullopt);
expect(excluded.action == naddle::game::CapturePolicyAction::disarm,
       "excluded executable never arms Auto Game");

const auto unfocused = naddle::game::decide_capture_policy(
    settings, foreground("game.exe"), active_game("game.exe", false));
expect(unfocused.action == naddle::game::CapturePolicyAction::mask_video,
       "focus loss masks video by default");
expect(unfocused.keep_microphone, "default privacy retains microphone");
```

- [ ] **Step 2: Verify the new target fails**

Run: `cmake --build --preset windows-release --target naddle_game_capture_policy_tests`

Expected: target or symbols do not exist.

- [ ] **Step 3: Implement the side-effect-free decision table**

```cpp
enum class CapturePolicyAction { arm, keep_buffering, mask_video, pause, disarm };
struct CapturePolicyDecision {
  CapturePolicyAction action{CapturePolicyAction::disarm};
  bool keep_microphone{};
  std::string_view reason;
};
```

Return `disarm` before capture resources exist when there is no eligible Auto Game or its filename is excluded. Return `mask_video` with microphone retained only after the active game loses focus under the default privacy mode. Preserve explicit Window and Display semantics.

- [ ] **Step 4: Run game tests**

Run: `cmake --build --preset windows-release --target naddle_game_capture_policy_tests naddle_game_detection_tests; ctest --preset windows-release -R "naddle_game_(capture_policy|detection)_tests" --output-on-failure`

Expected: PASS.

- [ ] **Step 5: Commit**

```powershell
git add engine/include/naddle/game/capture_policy.hpp engine/src/game_capture_policy.cpp engine/CMakeLists.txt tests/game_capture_policy_tests.cpp tests/CMakeLists.txt
git commit -m "feat: add Auto Game privacy policy"
```

### Task 3: Add marker hotkeys without another replay buffer

**Files:**
- Modify: `engine/include/naddle/input/hotkey.hpp`
- Modify: `engine/src/input_hotkey_rules.cpp`
- Modify: `engine/src/config_configuration_codec.cpp`
- Modify: `engine/include/naddle/runtime/command_dispatcher.hpp`
- Modify: `engine/src/runtime_command_dispatcher.cpp`
- Test: `tests/input_hotkey_tests.cpp`
- Test: `tests/config_configuration_tests.cpp`
- Test: `tests/runtime_dispatcher_tests.cpp`

**Interfaces:**
- `ReplayHotkeyBinding` gains `HotkeyAction { save_replay, add_marker }`.
- `HotkeyDispatchResult` gains `bool marker_added`; marker events have `job_id == 0`.

- [ ] **Step 1: Write failing marker tests**

```cpp
naddle::input::ReplayHotkeyBinding marker{
    .action_id = 7, .chord = {.key = naddle::input::HotkeyKey::f8},
    .action = naddle::input::HotkeyAction::add_marker};
expect(naddle::input::validate_replay_hotkeys({marker}).empty(),
       "marker hotkey validates");

const auto result = runtime.dispatch_hotkey({.action_id = 7, .at = now});
expect(result.accepted && result.marker_added && result.job_id == 0,
       "marker dispatch does not queue finalization");
```

- [ ] **Step 2: Verify the tests fail**

Run: `cmake --build --preset windows-release --target naddle_input_hotkey_tests naddle_config_configuration_tests naddle_runtime_dispatcher_tests`

Expected: compilation fails naming `HotkeyAction`.

- [ ] **Step 3: Implement action-specific validation and migration**

```cpp
enum class HotkeyAction : std::uint8_t { save_replay, add_marker };
struct ReplayHotkeyBinding {
  std::uint32_t action_id{};
  HotkeyChord chord;
  HotkeyAction action{HotkeyAction::save_replay};
  std::chrono::seconds replay_duration{};
};
```

Save actions require a positive duration; marker actions require zero. Prior configuration binds remain `save_replay`. Encode marker records as `hotkey.N.action=marker`. Dispatch markers through a Host callback introduced in Task 4; do not instantiate a recorder or finalizer.

- [ ] **Step 4: Run focused tests**

Run: `ctest --preset windows-release -R "naddle_(input_hotkey|config_configuration|runtime_dispatcher)_tests" --output-on-failure`

Expected: PASS.

- [ ] **Step 5: Commit**

```powershell
git add engine/include/naddle/input/hotkey.hpp engine/src/input_hotkey_rules.cpp engine/src/config_configuration_codec.cpp engine/include/naddle/runtime/command_dispatcher.hpp engine/src/runtime_command_dispatcher.cpp tests/input_hotkey_tests.cpp tests/config_configuration_tests.cpp tests/runtime_dispatcher_tests.cpp
git commit -m "feat: add replay marker hotkeys"
```

### Task 4: Arm and disarm the real host from policy decisions

**Files:**
- Modify: `apps/recorder-host/main.cpp`
- Modify: `apps/recorder-runtime-doctor/main.cpp`
- Modify: `scripts/doctor.ps1`

**Interfaces:**
- Consumes `CapturePolicyDecision` and `ReplayHotkeyBinding`.
- Produces at most one active `ReplayRecorder`, created only after `arm` or `keep_buffering`.
- Persists markers as atomic metadata records containing only session ID, monotonic offset, and game ID.

- [ ] **Step 1: Add failing deterministic host-doctor assertions**

```cpp
expect(!host.pipeline_exists(), "host starts idle before eligible game");
host.observe_foreground(fake_game("game.exe"));
expect(host.wait_for_buffering(2s), "eligible game arms replay");
const auto before = host.buffer_memory_bytes();
host.dispatch_marker_hotkey();
expect(host.marker_count() == 1 && host.buffer_memory_bytes() == before,
       "marker adds no replay memory");
```

- [ ] **Step 2: Verify the doctor cannot compile against the current host**

Run: `cmake --build --preset windows-release --target naddle_recorder_runtime_doctor`

Expected: missing host test seam.

- [ ] **Step 3: Extract the minimal host lifecycle seam and integrate it**

Move one foreground observation from `profile_watch_loop()` into private `RecorderHost::apply_foreground_observation(...)`; production still gets observations from the Windows watcher and the doctor injects fakes. Create the replay pipeline only on `arm`, stop it for `disarm`, and route `mask_video`/ `pause` through the existing pipeline boundary. Keep the current queued stop-then-start profile transition. Atomically write markers; never load them in the idle watcher.

- [ ] **Step 4: Build and verify the host**

Run: `cmake --build --preset windows-release --target naddle_recorder_host naddle_recorder_runtime_doctor; ctest --preset windows-release -R "naddle_(runtime_dispatcher|game_capture_policy)_tests" --output-on-failure; .\\out\\build\\windows-release\\apps\\recorder-host\\Release\\naddle-recorder-host.exe --self-test`

Expected: tests PASS and self-test reports one valid local clip.

- [ ] **Step 5: Commit**

```powershell
git add apps/recorder-host/main.cpp apps/recorder-runtime-doctor/main.cpp scripts/doctor.ps1
git commit -m "feat: arm replay only for eligible games"
```

### Task 5: Publish sanitized recorder health and prove resource limits

**Files:**
- Modify: `engine/include/naddle/service/protocol.hpp`
- Modify: `engine/src/service_protocol.cpp`
- Modify: `engine/include/naddle/runtime/command_dispatcher.hpp`
- Modify: `engine/src/runtime_command_dispatcher.cpp`
- Modify: `apps/recorder-host/main.cpp`
- Test: `tests/service_protocol_tests.cpp`
- Test: `tests/runtime_dispatcher_tests.cpp`
- Modify: `scripts/doctor.ps1`
- Modify: `docs/ROADMAP.md`
- Modify: `docs/RECORDER.md`

**Interfaces:**
- `RecorderStatus` gains `RecorderHealth { idle, buffering, privacy_masking, storage_paused, cpu_fallback, faulted }`.
- Status contains no target paths, process IDs, device IDs, clip paths, raw media, or technical details.

- [ ] **Step 1: Write failing protocol tests**

```cpp
const naddle::service::RecorderStatus status{
    .state = naddle::service::RecorderState::buffering,
    .health = naddle::service::RecorderHealth::privacy_masking,
    .saved_clip_count = 3};
const auto decoded = round_trip_status(status);
expect(decoded.health == naddle::service::RecorderHealth::privacy_masking,
       "privacy health survives IPC");
```

- [ ] **Step 2: Verify they fail**

Run: `cmake --build --preset windows-release --target naddle_service_protocol_tests naddle_runtime_dispatcher_tests`

Expected: missing `RecorderHealth`.

- [ ] **Step 3: Implement versioned status and the local doctor gate**

Increment `protocol_version` and retain explicit negotiation. Map no-game to `idle`, replay to `buffering`, privacy mode to `privacy_masking`, capacity failure to `storage_paused`, and explicit software encoding to `cpu_fallback`. Add `doctor.ps1 -RecorderCore`: start a uniquely identified 15-second background host only when none is running, sample working set and CPU, query sanitized pipe status, stop only that process, and fail above 100 MB or 0.25 CPU seconds. Persist no media and transmit no diagnostics.

- [ ] **Step 4: Run all validation**

Run: `./scripts/build.ps1 -Configuration Release; ./scripts/doctor.ps1 -Configuration Release -RecorderCore`

Expected: all tests PASS; doctor prints local idle RAM, CPU, and sanitized health. A target miss fails the gate without weakening it.

- [ ] **Step 5: Commit**

```powershell
git add engine/include/naddle/service/protocol.hpp engine/src/service_protocol.cpp engine/include/naddle/runtime/command_dispatcher.hpp engine/src/runtime_command_dispatcher.cpp apps/recorder-host/main.cpp tests/service_protocol_tests.cpp tests/runtime_dispatcher_tests.cpp scripts/doctor.ps1 docs/ROADMAP.md docs/RECORDER.md
git commit -m "feat: measure lightweight recorder health"
```

## Plan self-review

- **Spec coverage:** idle ownership (Task 4), Lite persistence and CPU choice (Task 1), exclusions/privacy (Tasks 1-2 and 4), shared-buffer duration saves and markers (Task 3), non-stealing health (Task 5), and measured memory/CPU proof (Task 5).
- **Separate follow-up plans:** Taste-guided Studio screens, recoverable cleanup UI, updater/rollback, installer/signing, and complete profile/settings UX.
- **Placeholder scan:** no unspecified implementation steps remain.
- **Type consistency:** Tasks 1-3 define types before Tasks 4-5 consume them; only Recorder owns live capture.

