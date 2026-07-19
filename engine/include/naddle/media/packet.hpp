#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace naddle::media {

using TrackId = std::uint8_t;

enum class PcmSampleFormat {
  signed_16_le,
  signed_24_le,
  signed_32_le,
  float_32_le,
};

struct H264TrackConfig {
  TrackId id{1};
  std::uint32_t pixel_width{};
  std::uint32_t pixel_height{};
  std::chrono::nanoseconds default_frame_duration{};
  // Optional Annex-B SPS/PPS. If empty, the first keyframe access unit must contain both.
  std::vector<std::byte> parameter_sets_annex_b;
};

struct PcmAudioTrackConfig {
  TrackId id{};
  std::string name;
  PcmSampleFormat format{PcmSampleFormat::signed_16_le};
  std::uint32_t sample_rate{};
  std::uint16_t channel_count{};
};

struct EncodedPacket {
  TrackId track_id{};
  std::chrono::nanoseconds timestamp{};
  std::chrono::nanoseconds duration{};
  std::vector<std::byte> data;
  bool keyframe{};
};

[[nodiscard]] std::uint16_t pcm_bit_depth(PcmSampleFormat format);
[[nodiscard]] std::size_t pcm_bytes_per_sample(PcmSampleFormat format);
[[nodiscard]] std::string_view pcm_codec_id(PcmSampleFormat format);
[[nodiscard]] std::string_view to_string(PcmSampleFormat format);

}  // namespace naddle::media
