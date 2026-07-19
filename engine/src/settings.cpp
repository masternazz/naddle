#include <algorithm>
#include <limits>
#include <naddle/config/settings.hpp>
#include <set>

namespace naddle {
namespace {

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
