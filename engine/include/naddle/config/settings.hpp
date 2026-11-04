#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace naddle {

inline constexpr std::uint32_t current_settings_schema = 2;

enum class ResourceProfile { lite, full };
enum class FocusPrivacyMode { black_video_keep_microphone, pause_capture, continue_capture };
enum class CaptureMode { automatic_game, window, display };
enum class EncoderPreference { automatic, nvidia, amd, intel, cpu };
enum class CodecPreference { h264, hevc, av1 };
enum class IssueSeverity { warning, error };

struct VideoSettings {
  std::uint32_t width{};
  std::uint32_t height{};
  std::uint32_t frames_per_second{60};
  std::uint32_t bitrate_bits_per_second{20'000'000};
  EncoderPreference encoder{EncoderPreference::automatic};
  CodecPreference codec{CodecPreference::h264};
  bool capture_cursor{true};
  bool hdr{false};
};

struct AudioSettings {
  bool compatibility_mix{true};
  bool game_track{true};
  bool microphone_track{true};
  bool voice_chat_track{true};
  bool music_track{false};
  bool remaining_system_track{false};
  std::string microphone_device_id;
  std::string voice_chat_process;
  std::string music_process;
};

struct ReplaySettings {
  std::vector<std::uint32_t> clip_durations_seconds{30, 60, 120};
  std::uint32_t segment_duration_seconds{2};
  std::uint64_t maximum_buffer_bytes{8ULL * 1024 * 1024 * 1024};
  std::uint64_t minimum_free_space_bytes{2ULL * 1024 * 1024 * 1024};
  std::filesystem::path storage_directory;
};

struct AppSettings {
  std::uint32_t schema_version{current_settings_schema};
  ResourceProfile resource_profile{ResourceProfile::lite};
  FocusPrivacyMode focus_privacy_mode{FocusPrivacyMode::black_video_keep_microphone};
  std::vector<std::string> excluded_executables;
  std::uint64_t library_budget_bytes{20ULL * 1024 * 1024 * 1024};
  CaptureMode capture_mode{CaptureMode::automatic_game};
  std::string capture_target_id;
  VideoSettings video;
  AudioSettings audio;
  ReplaySettings replay;
};

struct ValidationIssue {
  IssueSeverity severity{IssueSeverity::error};
  std::string field;
  std::string message;
};

[[nodiscard]] std::vector<ValidationIssue> validate_settings(const AppSettings& settings);
[[nodiscard]] bool has_validation_errors(const std::vector<ValidationIssue>& issues);
[[nodiscard]] std::string_view to_string(ResourceProfile profile);
[[nodiscard]] std::string_view to_string(FocusPrivacyMode mode);
[[nodiscard]] std::string_view to_string(CaptureMode mode);
[[nodiscard]] std::string_view to_string(EncoderPreference encoder);
[[nodiscard]] std::string_view to_string(CodecPreference codec);

}  // namespace naddle
