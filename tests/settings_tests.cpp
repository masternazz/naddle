#include <cstdlib>
#include <iostream>
#include <naddle/config/settings.hpp>
#include <string_view>

namespace {

int failures = 0;

void expect(const bool condition, const std::string_view name) {
  if (!condition) {
    std::cerr << "FAILED: " << name << '\n';
    ++failures;
  }
}

bool has_field(const std::vector<naddle::ValidationIssue>& issues, const std::string_view field,
               const naddle::IssueSeverity severity) {
  for (const auto& issue : issues) {
    if (issue.field == field && issue.severity == severity) {
      return true;
    }
  }
  return false;
}

}  // namespace

int main() {
  naddle::AppSettings valid;
  valid.audio.voice_chat_process = "Discord.exe";
  expect(!naddle::has_validation_errors(naddle::validate_settings(valid)),
         "default settings are valid");

  expect(valid.resource_profile == naddle::ResourceProfile::lite &&
             valid.focus_privacy_mode ==
                 naddle::FocusPrivacyMode::black_video_keep_microphone &&
             valid.excluded_executables.empty() &&
             valid.library_budget_bytes == 20ULL * 1024 * 1024 * 1024,
         "lightweight policy has safe defaults");

  auto policy = valid;
  policy.resource_profile = naddle::ResourceProfile::full;
  policy.focus_privacy_mode = naddle::FocusPrivacyMode::continue_capture;
  policy.excluded_executables = {"launcher.exe", "BROWSER.EXE", "Ωgame.exe"};
  expect(!naddle::has_validation_errors(naddle::validate_settings(policy)),
         "explicit policy and Unicode executable filenames validate");

  for (const std::string filename : {"", ".", "..", "C:\\game.exe", "dir/game.exe",
                                     "dir\\game.exe", "game.exe:stream", "*.exe", "game?.exe",
                                     "bad<name.exe", "bad>name.exe", "bad|name.exe", "bad\"name.exe",
                                     "game.exe.", "game.exe ", "bad\nname.exe", "NUL.exe"}) {
    auto invalid = valid;
    invalid.excluded_executables = {filename};
    expect(has_field(naddle::validate_settings(invalid), "excluded_executables",
                     naddle::IssueSeverity::error),
           "non-filename executable exclusion rejected");
  }
  for (const auto& duplicates : std::vector<std::vector<std::string>>{
           {"game.exe", "GAME.EXE"}, {"Ωgame.exe", "ωGAME.EXE"}}) {
    auto invalid = valid;
    invalid.excluded_executables = duplicates;
    expect(has_field(naddle::validate_settings(invalid), "excluded_executables",
                     naddle::IssueSeverity::error),
           "ordinal case-insensitive duplicate exclusion rejected");
  }
  auto invalid_policy = valid;
  invalid_policy.resource_profile = static_cast<naddle::ResourceProfile>(99);
  invalid_policy.focus_privacy_mode = static_cast<naddle::FocusPrivacyMode>(99);
  invalid_policy.library_budget_bytes = 0;
  const auto policy_issues = naddle::validate_settings(invalid_policy);
  expect(has_field(policy_issues, "resource_profile", naddle::IssueSeverity::error),
         "invalid resource profile rejected");
  expect(has_field(policy_issues, "focus_privacy_mode", naddle::IssueSeverity::error),
         "invalid focus privacy mode rejected");
  expect(has_field(policy_issues, "library_budget_bytes", naddle::IssueSeverity::error),
         "zero library budget rejected");

  auto odd_resolution = valid;
  odd_resolution.video.width = 1921;
  odd_resolution.video.height = 1080;
  const auto odd_issues = naddle::validate_settings(odd_resolution);
  expect(has_field(odd_issues, "video.resolution", naddle::IssueSeverity::error),
         "odd resolution rejected");

  auto high_fps = valid;
  high_fps.video.frames_per_second = 500;
  const auto fps_issues = naddle::validate_settings(high_fps);
  expect(!naddle::has_validation_errors(fps_issues), "custom 500 FPS remains selectable");
  expect(has_field(fps_issues, "video.frames_per_second", naddle::IssueSeverity::warning),
         "custom 500 FPS warns about capacity");

  auto small_buffer = valid;
  small_buffer.video.bitrate_bits_per_second = 100'000'000;
  small_buffer.replay.clip_durations_seconds = {120};
  small_buffer.replay.maximum_buffer_bytes = 100 * 1024 * 1024;
  const auto buffer_issues = naddle::validate_settings(small_buffer);
  expect(has_field(buffer_issues, "replay.maximum_buffer_bytes", naddle::IssueSeverity::error),
         "undersized replay buffer rejected");

  auto duplicate_durations = valid;
  duplicate_durations.replay.clip_durations_seconds = {30, 30};
  const auto duration_issues = naddle::validate_settings(duplicate_durations);
  expect(has_field(duration_issues, "replay.clip_durations_seconds", naddle::IssueSeverity::error),
         "duplicate replay duration rejected");

  auto silent = valid;
  silent.audio = {};
  silent.audio.compatibility_mix = false;
  silent.audio.game_track = false;
  silent.audio.microphone_track = false;
  silent.audio.voice_chat_track = false;
  const auto silent_issues = naddle::validate_settings(silent);
  expect(!naddle::has_validation_errors(silent_issues), "silent capture remains selectable");
  expect(has_field(silent_issues, "audio", naddle::IssueSeverity::warning),
         "silent capture warns user");

  if (failures == 0) {
    std::cout << "All Naddle settings tests passed.\n";
    return EXIT_SUCCESS;
  }
  return EXIT_FAILURE;
}
