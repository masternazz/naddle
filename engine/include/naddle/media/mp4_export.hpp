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

// An adjustment applied to one named audio track while exporting.
struct AudioTrackMix {
  std::string track_name;
  bool muted{};
  double gain_db{};
};

struct Mp4ExportOptions {
  // When empty the clip's existing compatibility mix is exported unchanged. When any adjustment is
  // given, the isolated source tracks are remixed instead so mutes and gains take effect.
  std::vector<AudioTrackMix> audio_mix;
};

[[nodiscard]] std::string_view to_string(Mp4ExportError error) noexcept;

// Exports a recorded .mkv clip to a widely compatible .mp4: the H.264 video is remuxed without
// re-encoding, and PCM audio is converted to 48 kHz stereo and encoded to AAC. If the clip has no
// usable audio, a video-only MP4 is written. The result is a standard progressive MP4.
[[nodiscard]] Mp4ExportResult export_clip_to_mp4(const std::filesystem::path& input,
                                                 const std::filesystem::path& output,
                                                 const Mp4ExportOptions& options = {});

}  // namespace naddle::media
