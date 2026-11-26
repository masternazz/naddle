#include <Windows.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <naddle/config/configuration_codec.hpp>
#include <naddle/config/configuration_store.hpp>
#include <naddle/config/profiles.hpp>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

int failures = 0;

void expect(const bool condition, const std::string_view name) {
  if (!condition) {
    std::cerr << "FAILED: " << name << '\n';
    ++failures;
  }
}

[[nodiscard]] naddle::AppSettings settings_with_fps(const std::uint32_t fps) {
  naddle::AppSettings settings;
  settings.video.frames_per_second = fps;
  settings.audio.voice_chat_process = "Discord.exe";
  return settings;
}

[[nodiscard]] naddle::config::ConfigurationDocument sample_document() {
  using naddle::config::GameProfile;
  using naddle::config::ProfileMatchKind;

  naddle::config::ConfigurationDocument document;
  document.settings = settings_with_fps(144);
  document.settings.resource_profile = naddle::ResourceProfile::lite;
  document.settings.focus_privacy_mode =
      naddle::FocusPrivacyMode::black_video_keep_microphone;
  document.settings.excluded_executables = {"launcher.exe", "BROWSER.EXE"};
  document.settings.library_budget_bytes = 20ULL * 1024 * 1024 * 1024;
  document.settings.capture_mode = naddle::CaptureMode::display;
  document.settings.capture_target_id = R"(display:\\?\monitor)"
                                        "\nprimary";
  document.settings.video.width = 2560;
  document.settings.video.height = 1440;
  document.settings.video.encoder = naddle::EncoderPreference::nvidia;
  document.settings.video.codec = naddle::CodecPreference::hevc;
  document.settings.audio.microphone_device_id = "Mic \"Studio\" — Ω";
  document.settings.replay.clip_durations_seconds = {15, 30, 90};
  document.replay_hotkeys = naddle::input::default_replay_hotkeys();
  document.replay_hotkeys.front().chord = {
      .key = naddle::input::HotkeyKey::f7,
      .modifiers = naddle::input::HotkeyModifier::control | naddle::input::HotkeyModifier::shift,
  };
  document.settings.replay.storage_directory = LR"(C:\Naddle Clips\Ω)";

  document.profiles = {
      GameProfile{
          .name = "Any Game executable",
          .match_kind = ProfileMatchKind::filename,
          .executable = L"game.exe",
          .settings = settings_with_fps(90),
      },
      GameProfile{
          .name = "Exact installation",
          .match_kind = ProfileMatchKind::exact_path,
          .executable = LR"(C:\Games\Naddle\Game.exe)",
          .settings = settings_with_fps(120),
      },
  };
  return document;
}

[[nodiscard]] bool has_error_field(const std::vector<naddle::ValidationIssue>& issues,
                                   const std::string_view field) {
  for (const naddle::ValidationIssue& issue : issues) {
    if (issue.severity == naddle::IssueSeverity::error && issue.field == field) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] std::filesystem::path unique_test_directory() {
  return std::filesystem::temp_directory_path() /
         (L"naddle-config-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
          std::to_wstring(GetTickCount64()));
}

[[nodiscard]] std::string legacy_document(const std::string& encoded,
                                          const std::uint32_t format_version) {
  std::string legacy = "NADDLE-CONFIG\t" + std::to_string(format_version) + '\n';
  std::istringstream lines(encoded.substr(encoded.find('\n') + 1));
  std::string line;
  while (std::getline(lines, line)) {
    if ((format_version == 1 &&
         (line.starts_with("hotkeys.") || line.starts_with("hotkey."))) ||
        line.find(".action=") != std::string::npos ||
        line.find(".resource_profile=") != std::string::npos ||
        line.find(".focus_privacy_mode=") != std::string::npos ||
        line.find(".excluded_executables.") != std::string::npos ||
        line.find(".library_budget_bytes=") != std::string::npos) {
      continue;
    }
    if (line.find(".schema_version=") != std::string::npos) {
      line.replace(line.find('=') + 1, std::string::npos, "1");
    }
    legacy += line + '\n';
  }
  return legacy;
}

void codec_tests() {
  const auto document = sample_document();
  const auto encoded = naddle::config::encode_configuration(document);
  expect(static_cast<bool>(encoded), "valid configuration encodes");
  if (!encoded) {
    return;
  }

  const auto decoded = naddle::config::decode_configuration(encoded.text);
  expect(static_cast<bool>(decoded), "encoded configuration decodes");
  if (decoded) {
    const auto encoded_again = naddle::config::encode_configuration(*decoded.document);
    expect(static_cast<bool>(encoded_again), "decoded configuration re-encodes");
    expect(encoded_again.text == encoded.text, "configuration round trip is deterministic");
    expect(decoded.document->settings.excluded_executables ==
               std::vector<std::string>({"launcher.exe", "BROWSER.EXE"}),
           "V2 exclusions round trip");
    expect(decoded.document->settings.audio.microphone_device_id ==
               document.settings.audio.microphone_device_id,
           "quoted Unicode string round trips");
    expect(decoded.document->settings.replay.storage_directory ==
               document.settings.replay.storage_directory,
           "Unicode filesystem path round trips");
    expect(
        decoded.document->replay_hotkeys.size() == document.replay_hotkeys.size() &&
            decoded.document->replay_hotkeys.front().chord == document.replay_hotkeys.front().chord,
        "configurable replay hotkeys round trip");
  }

  const std::string legacy = legacy_document(encoded.text, 1);
  const auto migrated = naddle::config::decode_configuration(legacy);
  expect(static_cast<bool>(migrated), "v1 configuration migrates");
  if (migrated) {
    expect(migrated.document->format_version == naddle::config::current_configuration_format,
           "migration advances the configuration version");
    expect(
        migrated.document->replay_hotkeys.size() == naddle::input::default_replay_hotkeys().size(),
        "v1 migration adds safe default hotkeys");
  }

  for (const std::uint32_t version : {1U, 2U}) {
    const auto previous = naddle::config::decode_configuration(legacy_document(encoded.text, version));
    expect(static_cast<bool>(previous), "prior configuration version migrates");
    if (!previous) {
      continue;
    }
    const auto& settings = previous.document->settings;
    expect(settings.schema_version == naddle::current_settings_schema &&
               settings.resource_profile == naddle::ResourceProfile::lite &&
               settings.focus_privacy_mode ==
                   naddle::FocusPrivacyMode::black_video_keep_microphone &&
               settings.excluded_executables.empty() &&
               settings.library_budget_bytes == 20ULL * 1024 * 1024 * 1024,
           "prior settings migrate to safe lightweight defaults");
    expect(previous.document->profiles[0].settings.schema_version == naddle::current_settings_schema &&
               previous.document->profiles[0].settings.excluded_executables.empty() &&
               previous.document->profiles[0].settings.video.frames_per_second == 90 &&
               settings.video.frames_per_second == 144,
           "migration updates profile schemas and preserves existing settings");
    expect(static_cast<bool>(naddle::config::encode_configuration(*previous.document)),
           "migrated configuration encodes at the current version");
    for (const auto& binding : previous.document->replay_hotkeys) {
      expect(binding.action == naddle::input::HotkeyAction::save_replay,
             "legacy hotkeys remain save actions");
    }
    if (version == 2) {
      expect(previous.document->replay_hotkeys.front().chord == document.replay_hotkeys.front().chord,
             "v2 migration preserves configured hotkeys");
    }
  }

  for (const auto profile : {naddle::ResourceProfile::lite, naddle::ResourceProfile::full}) {
    for (const auto mode : {naddle::FocusPrivacyMode::black_video_keep_microphone,
                            naddle::FocusPrivacyMode::pause_capture,
                            naddle::FocusPrivacyMode::continue_capture}) {
      auto policy_document = document;
      policy_document.settings.resource_profile = profile;
      policy_document.settings.focus_privacy_mode = mode;
      policy_document.settings.library_budget_bytes = 42;
      policy_document.profiles[0].settings = policy_document.settings;
      const auto policy_encoded = naddle::config::encode_configuration(policy_document);
      const auto policy_decoded = naddle::config::decode_configuration(policy_encoded.text);
      expect(policy_decoded && policy_decoded.document->settings.resource_profile == profile &&
                 policy_decoded.document->settings.focus_privacy_mode == mode &&
                 policy_decoded.document->settings.library_budget_bytes == 42 &&
                 policy_decoded.document->profiles[0].settings.resource_profile == profile &&
                 policy_decoded.document->profiles[0].settings.focus_privacy_mode == mode &&
                 policy_decoded.document->profiles[0].settings.library_budget_bytes == 42 &&
                 policy_decoded.document->profiles[0].settings.excluded_executables ==
                     document.settings.excluded_executables,
             "all policy choices and per-profile policy round trip");
    }
  }

  const auto replace_field = [](std::string text, const std::string& key,
                                const std::string& value) {
    const auto start = text.find(key + '=');
    const auto end = text.find('\n', start);
    text.replace(start, end - start, key + '=' + value);
    return text;
  };

  auto marker_document = document;
  marker_document.replay_hotkeys[0].action = naddle::input::HotkeyAction::add_marker;
  marker_document.replay_hotkeys[0].replay_duration = std::chrono::seconds::zero();
  const auto marker_encoded = naddle::config::encode_configuration(marker_document);
  expect(marker_encoded && marker_encoded.text.find("hotkey.0.action=marker\n") != std::string::npos,
         "marker encodes an explicit action");
  const auto marker_decoded = naddle::config::decode_configuration(marker_encoded.text);
  expect(marker_decoded && marker_decoded.document->replay_hotkeys[0].action ==
                              naddle::input::HotkeyAction::add_marker &&
             marker_decoded.document->replay_hotkeys[0].replay_duration ==
                 std::chrono::seconds::zero(),
         "marker action and zero duration round trip");
  expect(!naddle::config::decode_configuration(
             replace_field(marker_encoded.text, "hotkey.0.action", "unknown")),
         "unknown hotkey action rejected");
  expect(!naddle::config::decode_configuration(
             replace_field(marker_encoded.text, "hotkey.0.duration_seconds", "30")),
         "marker with save duration rejected");
  expect(!naddle::config::decode_configuration(
             replace_field(marker_encoded.text, "hotkey.0.action", "save")),
         "save with zero duration rejected");
  auto actionless = encoded.text;
  for (std::size_t index = 0; index < document.replay_hotkeys.size(); ++index) {
    const auto start = actionless.find("hotkey." + std::to_string(index) + ".action=");
    if (start != std::string::npos) {
      actionless.erase(start, actionless.find('\n', start) - start + 1);
    }
  }
  const auto actionless_decoded = naddle::config::decode_configuration(actionless);
  expect(actionless_decoded && actionless_decoded.document->replay_hotkeys[0].action ==
                                  naddle::input::HotkeyAction::save_replay,
         "existing current-format config without actions remains a save binding");
  for (const auto& [key, value] : std::vector<std::pair<std::string, std::string>>{
           {"settings.resource_profile", "automatic"},
           {"settings.resource_profile", "0"},
           {"settings.focus_privacy_mode", "black_video"},
           {"settings.focus_privacy_mode", "1"},
           {"settings.library_budget_bytes", "0"},
           {"settings.library_budget_bytes", "18446744073709551616"},
           {"settings.excluded_executables.count", "18446744073709551615"},
           {"settings.excluded_executables.0", "\"\""},
           {"settings.excluded_executables.0", "\"bad\\x00.exe\""},
           {"settings.excluded_executables.1", "\"LAUNCHER.EXE\""},
           {"settings.schema_version", "0"},
           {"settings.schema_version", "1"},
           {"settings.schema_version", "99"}}) {
    expect(!naddle::config::decode_configuration(replace_field(encoded.text, key, value)),
           "invalid policy or schema value rejected on decode");
  }
  expect(!naddle::config::decode_configuration(
             replace_field(legacy_document(encoded.text, 2), "settings.schema_version", "99")),
         "future settings schema in a prior configuration rejected without migration");
  expect(!naddle::config::decode_configuration(
             legacy_document(encoded.text, 2) + "settings.resource_profile=full\n"),
         "prior configuration cannot smuggle policy fields through migration");
  auto missing_policy = encoded.text;
  const auto policy_start = missing_policy.find("settings.resource_profile=");
  missing_policy.erase(policy_start, missing_policy.find('\n', policy_start) - policy_start + 1);
  expect(!naddle::config::decode_configuration(missing_policy),
         "current format requires policy fields");
  auto invalid_exclusion = document;
  invalid_exclusion.settings.excluded_executables = {std::string("\xFF", 1)};
  expect(!naddle::config::encode_configuration(invalid_exclusion),
         "invalid UTF-8 exclusion rejected on encode");

  std::string unknown = encoded.text + "future.field=1\n";
  const auto unknown_result = naddle::config::decode_configuration(unknown);
  expect(!unknown_result && unknown_result.error->code ==
                                naddle::config::ConfigurationCodecErrorCode::unknown_field,
         "unknown field rejected");

  std::string duplicate = encoded.text + "settings.video.width=1920\n";
  const auto duplicate_result = naddle::config::decode_configuration(duplicate);
  expect(!duplicate_result && duplicate_result.error->code ==
                                  naddle::config::ConfigurationCodecErrorCode::duplicate_field,
         "duplicate field rejected");

  std::string unsupported = encoded.text;
  unsupported.replace(0, std::string("NADDLE-CONFIG\t1").size(), "NADDLE-CONFIG\t99");
  const auto unsupported_result = naddle::config::decode_configuration(unsupported);
  expect(
      !unsupported_result && unsupported_result.error->code ==
                                 naddle::config::ConfigurationCodecErrorCode::unsupported_version,
      "future format version rejected");

  auto invalid = document;
  invalid.settings.video.width = 1921;
  expect(!naddle::config::encode_configuration(invalid),
         "invalid AppSettings rejected before encoding");

  auto duplicate_hotkey = document;
  duplicate_hotkey.replay_hotkeys[1].chord = duplicate_hotkey.replay_hotkeys[0].chord;
  const auto hotkey_issues = naddle::config::validate_configuration(duplicate_hotkey);
  expect(has_error_field(hotkey_issues, "hotkeys[1]"),
         "duplicate configured hotkey is rejected through shared validation");
}

void profile_tests() {
  using naddle::config::ProfileMatchKind;

  const auto document = sample_document();
  expect(!naddle::has_validation_errors(naddle::config::validate_profiles(document.profiles)),
         "sample profiles validate");

  const auto exact = naddle::config::resolve_effective_settings(
      document.settings, document.profiles, LR"(c:\GAMES\naddle\.\GAME.exe)");
  expect(exact.profile_index == 1 && exact.match_kind == ProfileMatchKind::exact_path,
         "case-insensitive exact path wins before filename");
  expect(exact.settings.video.frames_per_second == 120, "exact profile settings applied");

  const auto filename = naddle::config::resolve_effective_settings(
      document.settings, document.profiles, LR"(D:\Portable\GAME.EXE)");
  expect(filename.profile_index == 0 && filename.match_kind == ProfileMatchKind::filename,
         "case-insensitive filename fallback matches");
  expect(filename.settings.video.frames_per_second == 90, "filename profile settings applied");

  const auto defaults = naddle::config::resolve_effective_settings(
      document.settings, document.profiles, LR"(C:\Games\other.exe)");
  expect(!defaults.profile_index.has_value(), "unmatched executable uses defaults");
  expect(defaults.settings.video.frames_per_second == 144, "default settings retained");

  auto duplicate = document.profiles;
  duplicate.push_back(duplicate[0]);
  duplicate.back().name = "Ambiguous duplicate";
  duplicate.back().executable = L"GAME.EXE";
  const auto issues = naddle::config::validate_profiles(duplicate);
  expect(has_error_field(issues, "profiles[2].executable"),
         "case-insensitive duplicate filename rejected");
}

void profile_snapshot_round_trip_tests() {
  for (const auto capture_mode : {naddle::CaptureMode::automatic_game, naddle::CaptureMode::window,
                                   naddle::CaptureMode::display}) {
    for (const auto privacy_mode : {naddle::FocusPrivacyMode::black_video_keep_microphone,
                                     naddle::FocusPrivacyMode::pause_capture,
                                     naddle::FocusPrivacyMode::continue_capture}) {
      auto document = sample_document();
      // Like Studio's Add, start with the complete global snapshot, then give the profile
      // different choices to prove profile fields cannot be confused with global fields.
      auto snapshot = document.settings;
      snapshot.capture_mode = capture_mode;
      snapshot.capture_target_id = capture_mode == naddle::CaptureMode::automatic_game
                                       ? "" : "profile-specific-target";
      snapshot.focus_privacy_mode = privacy_mode;
      snapshot.library_budget_bytes = 7ULL * 1024 * 1024 * 1024;
      snapshot.audio = {.compatibility_mix = false,
                        .game_track = false,
                        .microphone_track = true,
                        .voice_chat_track = true,
                        .music_track = true,
                        .remaining_system_track = true,
                        .microphone_device_id = "Profile microphone Ω",
                        .voice_chat_process = "ProfileVoice.exe",
                        .music_process = "ProfileMusic.exe"};
      snapshot.replay.minimum_free_space_bytes = 3ULL * 1024 * 1024 * 1024;
      document.profiles[0].settings = snapshot;

      const auto encoded = naddle::config::encode_configuration(document);
      expect(static_cast<bool>(encoded), "profile snapshot encodes");
      const auto decoded = naddle::config::decode_configuration(encoded.text);
      expect(static_cast<bool>(decoded), "profile snapshot decodes");
      if (!decoded) continue;
      const auto& actual = decoded.document->profiles[0].settings;
      expect(actual.capture_mode == capture_mode &&
                 actual.capture_target_id == snapshot.capture_target_id &&
                 actual.focus_privacy_mode == privacy_mode &&
                 actual.library_budget_bytes == snapshot.library_budget_bytes &&
                 actual.replay.minimum_free_space_bytes == snapshot.replay.minimum_free_space_bytes,
             "all per-game capture/privacy choices and storage limits round trip");
      expect(actual.audio.compatibility_mix == snapshot.audio.compatibility_mix &&
                 actual.audio.game_track == snapshot.audio.game_track &&
                 actual.audio.microphone_track == snapshot.audio.microphone_track &&
                 actual.audio.voice_chat_track == snapshot.audio.voice_chat_track &&
                 actual.audio.music_track == snapshot.audio.music_track &&
                 actual.audio.remaining_system_track == snapshot.audio.remaining_system_track &&
                 actual.audio.microphone_device_id == snapshot.audio.microphone_device_id &&
                 actual.audio.voice_chat_process == snapshot.audio.voice_chat_process &&
                 actual.audio.music_process == snapshot.audio.music_process,
             "every per-game audio setting round trips");
      expect(decoded.document->settings.capture_mode == document.settings.capture_mode &&
                 decoded.document->settings.capture_target_id == document.settings.capture_target_id &&
                 decoded.document->settings.library_budget_bytes == document.settings.library_budget_bytes &&
                 decoded.document->settings.audio.game_track == document.settings.audio.game_track &&
                 decoded.document->profiles[1].settings.video.frames_per_second == 120,
             "profile snapshot leaves global settings and other profiles intact");
    }
  }
}

void store_tests() {
  const std::filesystem::path directory = unique_test_directory();
  const std::filesystem::path path = directory / L"settings.naddle";
  const naddle::config::ConfigurationStore store(path);

  const auto missing = store.load();
  expect(missing.disposition == naddle::config::ConfigurationLoadDisposition::missing_defaults &&
             missing.can_apply(),
         "missing file recovers to defaults");

  auto document = sample_document();
  expect(store.save(document).saved, "configuration atomically saved");
  auto loaded = store.load();
  expect(loaded.disposition == naddle::config::ConfigurationLoadDisposition::loaded,
         "saved configuration loads");
  expect(loaded.document.settings.video.frames_per_second == 144,
         "loaded configuration contains saved settings");

  document.settings.video.frames_per_second = 165;
  expect(store.save(document).saved, "existing configuration atomically replaced");
  loaded = store.load();
  expect(loaded.document.settings.video.frames_per_second == 165,
         "replacement configuration visible");

  auto invalid = document;
  invalid.settings.video.width = 1;
  expect(!store.save(invalid).saved, "invalid save rejected before replacement");
  loaded = store.load();
  expect(loaded.document.settings.video.frames_per_second == 165,
         "rejected save leaves previous configuration intact");

  auto profile_edit = loaded.document;
  profile_edit.profiles.push_back({.name = "Studio snapshot",
                                  .match_kind = naddle::config::ProfileMatchKind::filename,
                                  .executable = L"studio-game.exe",
                                  .settings = profile_edit.settings});
  expect(store.save(profile_edit).saved, "profile initialized from global settings is saved");
  loaded = store.load();
  expect(loaded.document.profiles.size() == 3 &&
             loaded.document.profiles.back().settings.capture_mode == profile_edit.settings.capture_mode &&
             loaded.document.profiles.back().settings.audio.microphone_device_id ==
                 profile_edit.settings.audio.microphone_device_id &&
             loaded.document.settings.video.frames_per_second == 165 &&
             loaded.document.replay_hotkeys.front().chord == document.replay_hotkeys.front().chord,
         "profile add persists its snapshot and preserves global settings and hotkeys");
  auto invalid_profile = loaded.document;
  invalid_profile.profiles.back().executable = L"GAME.EXE";
  expect(!store.save(invalid_profile).saved, "ambiguous profile cannot replace valid configuration");
  expect(naddle::config::encode_configuration(store.load().document).text ==
             naddle::config::encode_configuration(loaded.document).text,
         "invalid profile save preserves the complete last valid document");
  profile_edit.profiles.erase(profile_edit.profiles.begin() + 2);
  expect(store.save(profile_edit).saved, "profile removal is saved");
  expect(naddle::config::encode_configuration(store.load().document).text ==
             naddle::config::encode_configuration(document).text,
         "profile removal restores the document without changing globals or hotkeys");

  {
    std::ofstream corrupt(path, std::ios::binary | std::ios::trunc);
    corrupt << "not a Naddle configuration\n";
  }
  const auto recovered = store.load();
  expect(recovered.disposition == naddle::config::ConfigurationLoadDisposition::corrupt_defaults &&
             recovered.can_apply(),
         "corrupt file recovers to validated defaults");
  expect(recovered.recovered_corrupt_path.has_value() &&
             std::filesystem::exists(*recovered.recovered_corrupt_path),
         "corrupt file preserved for diagnosis");

  std::error_code cleanup_error;
  std::filesystem::remove_all(directory, cleanup_error);
  expect(!cleanup_error, "temporary configuration test directory cleaned up");
}

}  // namespace

int main() {
  codec_tests();
  profile_tests();
  profile_snapshot_round_trip_tests();
  store_tests();

  if (failures == 0) {
    std::cout << "All Naddle configuration tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " configuration test(s) failed.\n";
  return EXIT_FAILURE;
}
