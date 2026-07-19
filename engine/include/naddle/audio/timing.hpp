#pragma once

#include <chrono>
#include <cstdint>

namespace naddle::audio {

struct PacketTimingObservation {
  std::uint32_t frame_count{};
  std::uint32_t sample_rate{};
  // Monotonic timestamp of the first frame, represented in an arbitrary nanosecond epoch.
  std::chrono::nanoseconds monotonic_timestamp{};
  bool timestamp_valid{true};
  bool discontinuity{};
  bool silent{};
};

struct StreamTimingStatistics {
  std::uint64_t packet_count{};
  std::uint64_t frame_count{};
  std::uint64_t discontinuity_count{};
  std::uint64_t timestamp_error_count{};
  std::uint64_t silent_packet_count{};
  std::uint64_t segment_count{};
  std::chrono::nanoseconds audio_duration{};
  std::chrono::nanoseconds observed_span{};
  std::chrono::nanoseconds expected_span{};
  std::chrono::nanoseconds drift{};
};

// Pure timing logic shared by the capture diagnostic and unit tests. A discontinuity starts a new
// drift segment so a device reset does not permanently poison later measurements.
class StreamTimingTracker final {
 public:
  void observe(const PacketTimingObservation& observation);
  void reset();
  [[nodiscard]] StreamTimingStatistics statistics() const;

 private:
  StreamTimingStatistics statistics_;
  bool have_segment_timestamp_{};
  bool have_previous_packet_{};
  std::chrono::nanoseconds segment_start_timestamp_{};
  std::chrono::nanoseconds latest_timestamp_{};
  std::chrono::nanoseconds segment_expected_span_{};
  std::chrono::nanoseconds previous_packet_duration_{};
};

[[nodiscard]] std::chrono::nanoseconds frames_to_duration(std::uint64_t frame_count,
                                                          std::uint32_t sample_rate);

}  // namespace naddle::audio
