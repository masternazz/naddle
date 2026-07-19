#include <Windows.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <naddle/config/configuration_codec.hpp>
#include <naddle/config/configuration_store.hpp>
#include <naddle/config/profiles.hpp>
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

  std::string legacy = "NADDLE-CONFIG\t1\n";
  std::size_t legacy_position = encoded.text.find('\n') + 1;
  while (legacy_position < encoded.text.size()) {
    const auto end = encoded.text.find('\n', legacy_position);
    const auto line_end = end == std::string::npos ? encoded.text.size() : end;
    const std::string_view line(encoded.text.data() + legacy_position, line_end - legacy_position);
    if (!line.starts_with("hotkeys.") && !line.starts_with("hotkey.")) {
      legacy.append(line);
      legacy.push_back('\n');
    }
    if (end == std::string::npos) {
      break;
    }
    legacy_position = end + 1;
  }
  const auto migrated = naddle::config::decode_configuration(legacy);
  expect(static_cast<bool>(migrated), "v1 configuration migrates");
  if (migrated) {
    expect(migrated.document->format_version == naddle::config::current_configuration_format,
           "migration advances the configuration version");
    expect(
        migrated.document->replay_hotkeys.size() == naddle::input::default_replay_hotkeys().size(),
        "v1 migration adds safe default hotkeys");
  }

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
  store_tests();

  if (failures == 0) {
    std::cout << "All Naddle configuration tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " configuration test(s) failed.\n";
  return EXIT_FAILURE;
}
