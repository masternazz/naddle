#pragma once

#include <chrono>
#include <filesystem>
#include <string>

namespace naddle::media {

enum class Mp4ExportError {
  none,
  read_failed,
  no_video_track,
  audio_encode_failed,
  write_failed,
};

struct Mp4ExportResult {
  bool succeeded{};
  Mp4ExportError error{Mp4ExportError::none};
  std::string detail;
  std::filesystem::path path;
  std::chrono::nanoseconds duration{};
  bool has_audio{};
};

[[nodiscard]] std::string_view to_string(Mp4ExportError error) noexcept;

// Exports a recorded .mkv clip to a widely compatible .mp4: the H.264 video is remuxed without
// re-encoding, and PCM audio is converted to 48 kHz stereo and encoded to AAC. If the clip has no
// usable audio, a video-only MP4 is written. The result is a standard progressive MP4.
[[nodiscard]] Mp4ExportResult export_clip_to_mp4(const std::filesystem::path& input,
                                                 const std::filesystem::path& output);

}  // namespace naddle::media
