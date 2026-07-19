#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <naddle/media/packet.hpp>

namespace naddle::media {

inline constexpr std::size_t maximum_video_packet_bytes = 16U * 1024U * 1024U;
inline constexpr std::size_t maximum_audio_packet_bytes = 4U * 1024U * 1024U;
inline constexpr std::uint64_t default_maximum_segment_bytes = 512ULL * 1024ULL * 1024ULL;
inline constexpr auto maximum_segment_duration = std::chrono::hours{24};

enum class MuxerState {
  idle,
  writing,
  finalized,
  failed,
  aborted,
};

enum class MuxerError {
  none,
  invalid_configuration,
  invalid_state,
  invalid_packet,
  missing_parameter_sets,
  non_decodable_start,
  timestamp_regression,
  segment_limit_exceeded,
  io_error,
  validation_failed,
  publish_failed,
};

struct MuxerResult {
  bool succeeded{};
  MuxerError error{MuxerError::none};
  std::string detail;
  std::filesystem::path path;
};

struct MatroskaMuxerConfig {
  std::filesystem::path final_path;
  H264TrackConfig video;
  std::vector<PcmAudioTrackConfig> audio_tracks;
  std::uint64_t maximum_segment_bytes{default_maximum_segment_bytes};
};

class MatroskaSegmentMuxer final {
 public:
  explicit MatroskaSegmentMuxer(MatroskaMuxerConfig config);
  ~MatroskaSegmentMuxer();

  MatroskaSegmentMuxer(const MatroskaSegmentMuxer&) = delete;
  MatroskaSegmentMuxer& operator=(const MatroskaSegmentMuxer&) = delete;
  MatroskaSegmentMuxer(MatroskaSegmentMuxer&&) = delete;
  MatroskaSegmentMuxer& operator=(MatroskaSegmentMuxer&&) = delete;

  [[nodiscard]] MuxerResult start();
  [[nodiscard]] MuxerResult write_packet(const EncodedPacket& packet);
  [[nodiscard]] MuxerResult finalize();
  void abort();

  [[nodiscard]] MuxerState state() const;
  [[nodiscard]] const std::filesystem::path& final_path() const;
  [[nodiscard]] const std::filesystem::path& partial_path() const;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

[[nodiscard]] std::string_view to_string(MuxerState state);
[[nodiscard]] std::string_view to_string(MuxerError error);

}  // namespace naddle::media
