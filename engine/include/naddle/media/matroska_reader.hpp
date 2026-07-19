#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace naddle::media {

// A track parsed from a Matroska segment. Video carries its AVCDecoderConfigurationRecord in
// codec_private; audio carries its PCM format description.
struct ReaderTrack {
  std::uint64_t number{};
  std::uint8_t type{};  // Matroska TrackType: 1 = video, 2 = audio.
  std::string codec_id;
  std::string name;
  std::vector<std::byte> codec_private;
  std::uint32_t pixel_width{};
  std::uint32_t pixel_height{};
  std::uint32_t sample_rate{};
  std::uint16_t channel_count{};
  std::uint16_t bit_depth{};
};

// One SimpleBlock. Video payloads are AVCC (length-prefixed NAL units); audio payloads are raw PCM.
struct ReaderBlock {
  std::uint64_t track_number{};
  std::chrono::nanoseconds timestamp{};
  bool keyframe{};
  std::vector<std::byte> payload;
};

struct MatroskaContents {
  bool ok{};
  std::string error;
  std::uint64_t timestamp_scale_ns{1'000'000};
  std::vector<ReaderTrack> tracks;
  std::vector<ReaderBlock> blocks;
};

// Reads a finalized Matroska segment written by this project's muxer into tracks and ordered
// SimpleBlocks. It accepts the crash-safe subset the muxer emits (one Timestamp per cluster, unlaced
// SimpleBlocks) and reports an error for anything outside it rather than guessing.
[[nodiscard]] MatroskaContents read_matroska_file(
    const std::filesystem::path& path,
    std::uint64_t maximum_bytes = 2ULL * 1024ULL * 1024ULL * 1024ULL);

}  // namespace naddle::media
