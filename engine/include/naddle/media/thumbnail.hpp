#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace naddle::media {

struct ThumbnailRequest {
  std::filesystem::path input;
  std::filesystem::path output;
  // The thumbnail is scaled to fit this width, preserving aspect ratio.
  std::uint32_t width{480};
};

enum class ThumbnailError {
  none,
  read_failed,
  no_keyframe,
  decode_failed,
  encode_failed,
};

struct ThumbnailResult {
  bool succeeded{};
  ThumbnailError error{ThumbnailError::none};
  std::string detail;
  std::filesystem::path path;
  std::uint32_t width{};
  std::uint32_t height{};
};

[[nodiscard]] std::string_view to_string(ThumbnailError error) noexcept;

// Decodes the clip's first keyframe and writes a scaled JPEG preview. Only that one frame is
// decoded, so this stays fast on long clips.
[[nodiscard]] ThumbnailResult extract_thumbnail(const ThumbnailRequest& request);

}  // namespace naddle::media
