#include <algorithm>
#include <cctype>
#include <cstdint>
#include <naddle/system/recommendation.hpp>
#include <string>
#include <string_view>

namespace naddle {
namespace {

constexpr std::uint64_t mib = 1024ULL * 1024ULL;
constexpr std::uint64_t gib = 1024ULL * mib;

[[nodiscard]] std::string ascii_lower(std::string value) {
  std::ranges::transform(value, value.begin(), [](const unsigned char character) {
    return static_cast<char>(std::tolower(character));
  });
  return value;
}

[[nodiscard]] bool has_hardware_h264(const SystemCapabilities& capabilities) {
  return std::ranges::any_of(capabilities.video_encoders, [](const VideoEncoder& encoder) {
    const auto codec = ascii_lower(encoder.codec);
    return encoder.hardware && (codec == "h.264" || codec == "h264" || codec == "avc");
  });
}

[[nodiscard]] std::uint64_t largest_hardware_vram(const SystemCapabilities& capabilities) {
  std::uint64_t largest = 0;
  for (const auto& adapter : capabilities.graphics_adapters) {
    if (!adapter.software) {
      largest = std::max(largest, adapter.dedicated_video_memory);
    }
  }
  return largest;
}

struct Dimensions {
  std::uint32_t width{};
  std::uint32_t height{};
};

[[nodiscard]] Dimensions fit_source(const std::uint32_t source_width,
                                    const std::uint32_t source_height,
                                    const std::uint32_t maximum_width,
                                    const std::uint32_t maximum_height) {
  if (source_width < 16 || source_height < 16) {
    return {.width = maximum_width, .height = maximum_height};
  }

  std::uint64_t width = std::min(source_width, maximum_width);
  std::uint64_t height = static_cast<std::uint64_t>(source_height) * width / source_width;
  if (height > maximum_height) {
    height = maximum_height;
    width = static_cast<std::uint64_t>(source_width) * height / source_height;
  }

  width = std::max<std::uint64_t>(16, width & ~1ULL);
  height = std::max<std::uint64_t>(16, height & ~1ULL);
  return {.width = static_cast<std::uint32_t>(width), .height = static_cast<std::uint32_t>(height)};
}

}  // namespace

RecommendedProfile recommend_first_run_profile(const RecommendationInput& input) {
  RecommendedProfile result;
  auto& settings = result.settings;
  settings.capture_mode = CaptureMode::automatic_game;
  settings.video.codec = CodecPreference::h264;
  settings.video.encoder = EncoderPreference::automatic;
  settings.video.hdr = false;
  settings.replay.storage_directory = input.storage_directory;

  const bool h264_available = has_hardware_h264(input.capabilities);
  const auto video_memory = largest_hardware_vram(input.capabilities);

  std::uint32_t maximum_width = 1280;
  std::uint32_t maximum_height = 720;
  settings.video.frames_per_second = 30;
  settings.video.bitrate_bits_per_second = 8'000'000;

  if (h264_available && video_memory >= 6 * gib) {
    maximum_width = 2560;
    maximum_height = 1440;
    settings.video.frames_per_second = 60;
    settings.video.bitrate_bits_per_second = 24'000'000;
    result.notes.emplace_back("Recommended 1440p60 ceiling from the detected hardware profile.");
  } else if (h264_available && video_memory >= 2 * gib) {
    maximum_width = 1920;
    maximum_height = 1080;
    settings.video.frames_per_second = 60;
    settings.video.bitrate_bits_per_second = 16'000'000;
    result.notes.emplace_back("Recommended 1080p60 ceiling from the detected hardware profile.");
  } else {
    result.notes.emplace_back("Using a conservative 720p30 starting profile.");
  }

  const auto dimensions =
      fit_source(input.source_width, input.source_height, maximum_width, maximum_height);
  settings.video.width = dimensions.width;
  settings.video.height = dimensions.height;

  settings.audio.compatibility_mix = input.capabilities.audio.active_outputs > 0;
  settings.audio.game_track = input.capabilities.audio.active_outputs > 0;
  settings.audio.microphone_track = input.capabilities.audio.active_inputs > 0;
  settings.audio.voice_chat_track = false;
  if (input.capabilities.audio.active_outputs == 0) {
    result.notes.emplace_back(
        "No active audio output was detected; audio capture starts disabled.");
  }
  if (input.capabilities.audio.active_inputs == 0) {
    result.notes.emplace_back(
        "No active microphone was detected; the microphone track is disabled.");
  }

  constexpr std::uint64_t desired_buffer = 8 * gib;
  constexpr std::uint64_t reserve = 2 * gib;
  const std::uint64_t longest_clip_bytes =
      static_cast<std::uint64_t>(settings.video.bitrate_bits_per_second) / 8ULL * 120ULL;
  settings.replay.minimum_free_space_bytes = reserve;
  settings.replay.maximum_buffer_bytes = desired_buffer;

  bool storage_supported = true;
  if (input.storage_capacity_known) {
    const auto usable = input.storage_bytes_available > reserve
                            ? input.storage_bytes_available - reserve
                            : std::uint64_t{0};
    if (usable < longest_clip_bytes) {
      storage_supported = false;
      settings.replay.maximum_buffer_bytes = longest_clip_bytes;
      result.notes.emplace_back(
          "The selected storage location cannot hold the longest default replay and reserve.");
    } else {
      settings.replay.maximum_buffer_bytes = std::min(desired_buffer, usable);
      if (settings.replay.maximum_buffer_bytes < desired_buffer) {
        result.notes.emplace_back("Replay buffer size was reduced to preserve free disk space.");
      }
    }
  } else {
    result.notes.emplace_back("Storage capacity is unknown and must be checked before recording.");
  }

  if (!h264_available) {
    result.notes.emplace_back(
        "No hardware H.264 encoder was detected; recording is unavailable without an explicit "
        "fallback.");
  }
  if (input.capabilities.graphics_adapters.empty()) {
    result.notes.emplace_back("No graphics adapter was detected.");
  }

  result.recorder_supported = h264_available && !input.capabilities.graphics_adapters.empty() &&
                              input.capabilities.audio.active_outputs > 0 && storage_supported;
  return result;
}

}  // namespace naddle
