#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <naddle/config/profiles.hpp>
#include <naddle/game/foreground.hpp>
#include <naddle/game/profile_switch_policy.hpp>
#include <optional>
#include <string_view>
#include <vector>

namespace {

int failures = 0;

void expect(const bool condition, const std::string_view name) {
  if (!condition) {
    std::cerr << "FAILED: " << name << '\n';
    ++failures;
  }
}

[[nodiscard]] naddle::game::ForegroundWindowTraits eligible_traits() {
  return {
      .bounds = {.left = 0, .top = 0, .right = 1920, .bottom = 1080},
      .has_window = true,
      .visible = true,
      .executable_available = true,
  };
}

[[nodiscard]] naddle::game::ForegroundApplication application(const std::uint64_t window,
                                                              const std::uint32_t process,
                                                              const wchar_t* path) {
  return {
      .executable_path = path,
      .executable_filename = std::filesystem::path(path).filename().string(),
      .window_bounds = {.left = 0, .top = 0, .right = 1920, .bottom = 1080},
      .native_window_handle = window,
      .process_id = process,
  };
}

[[nodiscard]] naddle::AppSettings settings_with_fps(const std::uint32_t fps) {
  naddle::AppSettings settings;
  settings.video.frames_per_second = fps;
  settings.audio.voice_chat_process = "Discord.exe";
  return settings;
}

void eligibility_tests() {
  using naddle::game::foreground_ignore_reason;
  using naddle::game::ForegroundIgnoreReason;

  expect(foreground_ignore_reason(eligible_traits()) == ForegroundIgnoreReason::none,
         "normal application is eligible");
  auto traits = eligible_traits();
  traits.naddle_process = true;
  expect(foreground_ignore_reason(traits) == ForegroundIgnoreReason::naddle_process,
         "Naddle window ignored");
  traits = eligible_traits();
  traits.system_process = true;
  expect(foreground_ignore_reason(traits) == ForegroundIgnoreReason::system_process,
         "system window ignored");
  traits = eligible_traits();
  traits.tool_window = true;
  expect(foreground_ignore_reason(traits) == ForegroundIgnoreReason::tool_window,
         "tool window ignored");
  traits = eligible_traits();
  traits.has_owner = true;
  expect(foreground_ignore_reason(traits) == ForegroundIgnoreReason::owned_popup,
         "non-app owned popup ignored");
  traits.app_window = true;
  expect(foreground_ignore_reason(traits) == ForegroundIgnoreReason::none,
         "owned app window remains eligible");
}

void debounce_tests() {
  using namespace std::chrono_literals;
  using Clock = std::chrono::steady_clock;

  naddle::game::ForegroundDebouncer debouncer(250ms);
  const Clock::time_point start{};
  const auto app_a = application(1, 10, LR"(C:\Games\a.exe)");
  const auto app_b = application(2, 20, LR"(C:\Games\b.exe)");

  debouncer.observe(app_a, start);
  debouncer.observe(app_b, start + 100ms);
  expect(!debouncer.take_ready(start + 349ms).has_value(),
         "rapid focus change restarts debounce interval");
  const auto ready_b = debouncer.take_ready(start + 350ms);
  expect(ready_b.has_value() && ready_b->process_id == 20,
         "stable replacement emitted after full debounce");

  debouncer.observe(app_b, start + 500ms);
  expect(!debouncer.take_ready(start + 1s).has_value(),
         "already emitted application is not repeated");

  debouncer.observe(app_a, start + 2s);
  debouncer.observe(std::nullopt, start + 2100ms);
  expect(!debouncer.take_ready(start + 3s).has_value(),
         "ignored foreground surface cancels pending switch");
}

void switch_policy_tests() {
  using namespace std::chrono_literals;
  using naddle::config::GameProfile;
  using naddle::config::ProfileMatchKind;
  using naddle::game::ProfileSwitchAction;

  const naddle::AppSettings fallback = settings_with_fps(60);
  const std::vector<GameProfile> profiles = {
      {.name = "Any game",
       .match_kind = ProfileMatchKind::filename,
       .executable = L"game.exe",
       .settings = settings_with_fps(90)},
      {.name = "Exact game",
       .match_kind = ProfileMatchKind::exact_path,
       .executable = LR"(C:\Games\Game.exe)",
       .settings = settings_with_fps(120)},
  };
  const std::chrono::steady_clock::time_point now{};

  auto decision = naddle::game::decide_profile_switch({
      .fallback_settings = fallback,
      .profiles = profiles,
      .foreground_executable = LR"(c:\games\GAME.EXE)",
      .applied = {.initialized = false},
      .now = now,
  });
  expect(decision.action == ProfileSwitchAction::apply_profile && decision.profile_index == 1,
         "exact-path profile selected before filename");
  expect(decision.effective_settings.video.frames_per_second == 120,
         "matched profile settings returned");

  decision = naddle::game::decide_profile_switch({
      .fallback_settings = fallback,
      .profiles = profiles,
      .foreground_executable = LR"(D:\Portable\game.exe)",
      .applied = {.initialized = true, .profile_index = 1},
      .now = now,
      .finalization_protected_until = now + 750ms,
  });
  expect(decision.action == ProfileSwitchAction::deferred_finalization &&
             decision.profile_index == 0 && decision.retry_after == 750ms,
         "profile switch deferred during protected finalization");

  decision = naddle::game::decide_profile_switch({
      .fallback_settings = fallback,
      .profiles = profiles,
      .foreground_executable = LR"(D:\Other\editor.exe)",
      .applied = {.initialized = true, .profile_index = 1},
      .now = now + 1s,
      .finalization_protected_until = now + 750ms,
  });
  expect(
      decision.action == ProfileSwitchAction::apply_fallback && !decision.profile_index.has_value(),
      "unmatched app explicitly applies fallback after protection");
  expect(decision.effective_settings.video.frames_per_second == 60,
         "fallback settings returned explicitly");

  decision = naddle::game::decide_profile_switch({
      .fallback_settings = fallback,
      .profiles = profiles,
      .foreground_executable = LR"(D:\Other\editor.exe)",
      .applied = {.initialized = true, .profile_index = std::nullopt},
      .now = now,
  });
  expect(decision.action == ProfileSwitchAction::no_change,
         "already active fallback does not switch again");
}

}  // namespace

int main() {
  eligibility_tests();
  debounce_tests();
  switch_policy_tests();

  if (failures == 0) {
    std::cout << "All Naddle game-detection tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " game-detection test(s) failed.\n";
  return EXIT_FAILURE;
}
