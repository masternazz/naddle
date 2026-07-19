#pragma once

#include <chrono>
#include <filesystem>
#include <string>

namespace naddle::media {

struct ClipTrimRequest {
  std::filesystem::path input;
  std::filesystem::path output;
  // Start of the kept range. The trim snaps back to the nearest keyframe at or before this point so
  // the result stays decodable.
  std::chrono::nanoseconds trim_in{};
  // End of the kept range. Zero or beyond the clip length keeps everything to the end.
  std::chrono::nanoseconds trim_out{};
};

enum class ClipTrimError {
  none,
  read_failed,
  no_video_track,
  missing_parameter_sets,
  empty_selection,
  mux_failed,
  validation_failed,
};

struct ClipTrimResult {
  bool succeeded{};
  ClipTrimError error{ClipTrimError::none};
  std::string detail;
  std::filesystem::path path;
  std::chrono::nanoseconds duration{};
};

[[nodiscard]] std::string_view to_string(ClipTrimError error) noexcept;

// Trims a recorded clip to a sub-range and writes a new validated .mkv without re-encoding: the kept
// SimpleBlocks are rebased to a keyframe-aligned zero, video is returned to Annex-B with the source
// parameter sets restored on the first keyframe, and audio keeps its exact per-packet timing. Every
// track present in the source is preserved.
[[nodiscard]] ClipTrimResult trim_clip(const ClipTrimRequest& request);

}  // namespace naddle::media
