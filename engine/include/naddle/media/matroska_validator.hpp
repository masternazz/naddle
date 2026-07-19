#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace naddle::media {

struct MatroskaValidationReport {
  bool valid{};
  std::string detail;
  std::size_t video_track_count{};
  std::size_t audio_track_count{};
  std::size_t cluster_count{};
  std::size_t block_count{};
  std::uint64_t duration_ns{};
};

[[nodiscard]] MatroskaValidationReport validate_matroska_segment(
    const std::filesystem::path& path, std::uint64_t maximum_file_bytes = 512ULL * 1024ULL * 1024ULL);

}  // namespace naddle::media
