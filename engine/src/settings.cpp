#include <Windows.h>

#include <algorithm>
#include <limits>
#include <naddle/config/settings.hpp>
#include <optional>
#include <set>

namespace naddle {
namespace {

struct OrdinalIgnoreCaseLess {
  bool operator()(const std::wstring& left, const std::wstring& right) const {
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                                static_cast<int>(right.size()), TRUE) == CSTR_LESS_THAN;
  }
};

[[nodiscard]] std::optional<std::wstring> executable_filename(const std::string& name) {
  if (name.empty() || name.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
      name.back() == '.' || name.back() == ' ' ||
      name.find_first_of("<>:\"/\\|?*") != std::string::npos ||
      std::ranges::any_of(name, [](const unsigned char character) { return character < 0x20U; })) {
    return std::nullopt;
  }
  const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(),
                                        static_cast<int>(name.size()), nullptr, 0);
  if (length <= 0 || length > 255) {
    return std::nullopt;
  }
  std::wstring filename(static_cast<std::size_t>(length), L'\0');
  if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()),
                          filename.data(), length) != length) {
    return std::nullopt;
  }

  // Windows device names remain reserved even when followed by a file extension.
  const auto stem = filename.substr(0, filename.find(L'.'));
  for (const std::wstring_view reserved : {L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"}) {
    if (CompareStringOrdinal(stem.data(), static_cast<int>(stem.size()), reserved.data(),
                             static_cast<int>(reserved.size()), TRUE) == CSTR_EQUAL) {
      return std::nullopt;
    }
  }
  if (stem.size() == 4) {
    const auto prefix = stem.substr(0, 3);
    const bool port = CompareStringOrdinal(prefix.data(), 3, L"COM", 3, TRUE) == CSTR_EQUAL ||
                      CompareStringOrdinal(prefix.data(), 3, L"LPT", 3, TRUE) == CSTR_EQUAL;
    const wchar_t digit = stem.back();
    if (port && ((digit >= L'1' && digit <= L'9') || digit == L'¹' || digit == L'²' || digit == L'³')) {
      return std::nullopt;
    }
  }
  return filename;
}

void add_error(std::vector<ValidationIssue>& issues, std::string field, std::string message) {
  issues.push_back(ValidationIssue{
      .severity = IssueSeverity::error,
      .field = std::move(field),
      .message = std::move(message),
  });
}

void add_warning(std::vector<ValidationIssue>& issues, std::string field, std::string message) {
  issues.push_back(ValidationIssue{
      .severity = IssueSeverity::warning,
      .field = std::move(field),
      .message = std::move(message),
  });
}

}  // namespace

std::vector<ValidationIssue> validate_settings(const AppSettings& settings) {
  std::vector<ValidationIssue> issues;

  if (settings.schema_version != current_settings_schema) {
    add_error(issues, "schema_version", "Settings must be migrated before they can be applied.");
  }

  if (settings.resource_profile != ResourceProfile::lite &&
      settings.resource_profile != ResourceProfile::full) {
    add_error(issues, "resource_profile", "Resource profile is unsupported.");
  }
  if (settings.focus_privacy_mode != FocusPrivacyMode::black_video_keep_microphone &&
      settings.focus_privacy_mode != FocusPrivacyMode::pause_capture &&
      settings.focus_privacy_mode != FocusPrivacyMode::continue_capture) {
    add_error(issues, "focus_privacy_mode", "Focus privacy mode is unsupported.");
  }
  if (settings.library_budget_bytes == 0) {
    add_error(issues, "library_budget_bytes", "Library budget must be greater than zero.");
  }
  std::set<std::wstring, OrdinalIgnoreCaseLess> excluded_names;
  for (const auto& name : settings.excluded_executables) {
    const auto filename = executable_filename(name);
    if (!filename) {
      add_error(issues, "excluded_executables", "Every exclusion must be a valid executable filename.");
    } else if (!excluded_names.insert(*filename).second) {
      add_error(issues, "excluded_executables", "Executable exclusions must be unique ignoring case.");
    }
  }

  const bool native_resolution = settings.video.width == 0 && settings.video.height == 0;
  const bool partial_resolution = (settings.video.width == 0) != (settings.video.height == 0);
  if (partial_resolution) {
    add_error(issues, "video.resolution",
              "Width and height must both be zero for source resolution or both be set.");
  } else if (!native_resolution) {
    if (settings.video.width < 16 || settings.video.height < 16 || settings.video.width > 16'384 ||
        settings.video.height > 16'384) {
      add_error(issues, "video.resolution", "Custom resolution must be between 16 and 16384.");
    }
    if (settings.video.width % 2 != 0 || settings.video.height % 2 != 0) {
      add_error(issues, "video.resolution",
                "Custom width and height must be even for supported video encoders.");
    }
  }

  if (settings.video.frames_per_second < 1 || settings.video.frames_per_second > 1000) {
    add_error(issues, "video.frames_per_second", "Frame rate must be between 1 and 1000 FPS.");
  } else if (settings.video.frames_per_second > 240) {
    add_warning(issues, "video.frames_per_second",
                "Frame rates above 240 FPS require exceptional encoder and storage capacity.");
  }

  if (settings.video.bitrate_bits_per_second < 100'000 ||
      settings.video.bitrate_bits_per_second > 1'000'000'000) {
    add_error(issues, "video.bitrate_bits_per_second",
              "Bitrate must be between 100 Kbit/s and 1 Gbit/s.");
  }

  if (settings.capture_mode != CaptureMode::automatic_game && settings.capture_target_id.empty()) {
    add_error(issues, "capture_target_id", "A window or display target must be selected.");
  }

  if (settings.replay.clip_durations_seconds.empty() ||
      settings.replay.clip_durations_seconds.size() > 8) {
    add_error(issues, "replay.clip_durations_seconds",
              "Configure between one and eight replay durations.");
  }

  std::set<std::uint32_t> unique_durations;
  std::uint32_t longest_duration = 0;
  for (const std::uint32_t duration : settings.replay.clip_durations_seconds) {
    if (duration < 1 || duration > 3600) {
      add_error(issues, "replay.clip_durations_seconds",
                "Every replay duration must be between 1 and 3600 seconds.");
    }
    if (!unique_durations.insert(duration).second) {
      add_error(issues, "replay.clip_durations_seconds", "Replay durations must be unique.");
    }
    longest_duration = std::max(longest_duration, duration);
  }

  if (settings.replay.segment_duration_seconds < 1 ||
      settings.replay.segment_duration_seconds > 10) {
    add_error(issues, "replay.segment_duration_seconds",
              "Segment duration must be between 1 and 10 seconds.");
  }

  const auto bytes_per_second = settings.video.bitrate_bits_per_second / 8ULL;
  const auto required_video_bytes = bytes_per_second * longest_duration;
  if (longest_duration > 0 && settings.replay.maximum_buffer_bytes < required_video_bytes) {
    add_error(issues, "replay.maximum_buffer_bytes",
              "Buffer size cannot hold the longest clip duration at the selected bitrate.");
  }

  constexpr std::uint64_t minimum_reserve = 256ULL * 1024 * 1024;
  if (settings.replay.minimum_free_space_bytes < minimum_reserve) {
    add_error(issues, "replay.minimum_free_space_bytes",
              "Free-space reserve must be at least 256 MiB.");
  }

  const std::uint32_t enabled_tracks =
      static_cast<std::uint32_t>(settings.audio.compatibility_mix) +
      static_cast<std::uint32_t>(settings.audio.game_track) +
      static_cast<std::uint32_t>(settings.audio.microphone_track) +
      static_cast<std::uint32_t>(settings.audio.voice_chat_track) +
      static_cast<std::uint32_t>(settings.audio.music_track) +
      static_cast<std::uint32_t>(settings.audio.remaining_system_track);
  if (enabled_tracks == 0) {
    add_warning(issues, "audio", "All audio tracks are disabled; saved clips will be silent.");
  }
  if (settings.audio.voice_chat_track && settings.audio.voice_chat_process.empty()) {
    add_warning(issues, "audio.voice_chat_process",
                "Voice-chat isolation is enabled but no process is selected.");
  }
  if (settings.audio.music_track && settings.audio.music_process.empty()) {
    add_warning(issues, "audio.music_process",
                "Music isolation is enabled but no process is selected.");
  }

  return issues;
}

bool has_validation_errors(const std::vector<ValidationIssue>& issues) {
  return std::ranges::any_of(
      issues, [](const ValidationIssue& issue) { return issue.severity == IssueSeverity::error; });
}

std::string_view to_string(const ResourceProfile profile) {
  switch (profile) {
    case ResourceProfile::lite:
      return "lite";
    case ResourceProfile::full:
      return "full";
  }
  return "unknown";
}

std::string_view to_string(const FocusPrivacyMode mode) {
  switch (mode) {
    case FocusPrivacyMode::black_video_keep_microphone:
      return "black_video_keep_microphone";
    case FocusPrivacyMode::pause_capture:
      return "pause_capture";
    case FocusPrivacyMode::continue_capture:
      return "continue_capture";
  }
  return "unknown";
}

std::string_view to_string(const CaptureMode mode) {
  switch (mode) {
    case CaptureMode::automatic_game:
      return "automatic_game";
    case CaptureMode::window:
      return "window";
    case CaptureMode::display:
      return "display";
  }
  return "unknown";
}

std::string_view to_string(const EncoderPreference encoder) {
  switch (encoder) {
    case EncoderPreference::automatic:
      return "automatic";
    case EncoderPreference::nvidia:
      return "nvidia";
    case EncoderPreference::amd:
      return "amd";
    case EncoderPreference::intel:
      return "intel";
    case EncoderPreference::cpu:
      return "cpu";
  }
  return "unknown";
}

std::string_view to_string(const CodecPreference codec) {
  switch (codec) {
    case CodecPreference::h264:
      return "h264";
    case CodecPreference::hevc:
      return "hevc";
    case CodecPreference::av1:
      return "av1";
  }
  return "unknown";
}

}  // namespace naddle
