#include <limits>
#include <naddle/audio/timing.hpp>

namespace naddle::audio {

namespace {

[[nodiscard]] std::chrono::nanoseconds add_saturated(const std::chrono::nanoseconds left,
                                                     const std::chrono::nanoseconds right) {
  constexpr auto maximum = std::chrono::nanoseconds::max().count();
  if (right.count() > 0 && left.count() > maximum - right.count()) {
    return std::chrono::nanoseconds::max();
  }
  return left + right;
}

}  // namespace

std::chrono::nanoseconds frames_to_duration(const std::uint64_t frame_count,
                                            const std::uint32_t sample_rate) {
  if (sample_rate == 0 || frame_count == 0) {
    return std::chrono::nanoseconds::zero();
  }

  constexpr std::uint64_t nanoseconds_per_second = 1'000'000'000ULL;
  const std::uint64_t seconds = frame_count / sample_rate;
  const std::uint64_t remaining_frames = frame_count % sample_rate;
  constexpr auto maximum = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
  if (seconds > maximum / nanoseconds_per_second) {
    return std::chrono::nanoseconds::max();
  }

  const std::uint64_t whole_nanoseconds = seconds * nanoseconds_per_second;
  const std::uint64_t partial_nanoseconds = remaining_frames * nanoseconds_per_second / sample_rate;
  if (whole_nanoseconds > maximum - partial_nanoseconds) {
    return std::chrono::nanoseconds::max();
  }
  return std::chrono::nanoseconds(
      static_cast<std::chrono::nanoseconds::rep>(whole_nanoseconds + partial_nanoseconds));
}

void StreamTimingTracker::observe(const PacketTimingObservation& observation) {
  ++statistics_.packet_count;
  statistics_.frame_count += observation.frame_count;
  if (observation.silent) {
    ++statistics_.silent_packet_count;
  }
  if (observation.discontinuity) {
    ++statistics_.discontinuity_count;
  }
  if (!observation.timestamp_valid) {
    ++statistics_.timestamp_error_count;
  }

  const auto packet_duration = frames_to_duration(observation.frame_count, observation.sample_rate);
  statistics_.audio_duration = add_saturated(statistics_.audio_duration, packet_duration);

  const bool restart_segment = observation.discontinuity || !observation.timestamp_valid;
  if (restart_segment) {
    have_segment_timestamp_ = false;
    have_previous_packet_ = false;
    segment_expected_span_ = std::chrono::nanoseconds::zero();
  }

  if (!observation.timestamp_valid) {
    return;
  }

  if (!have_segment_timestamp_) {
    have_segment_timestamp_ = true;
    have_previous_packet_ = true;
    segment_start_timestamp_ = observation.monotonic_timestamp;
    latest_timestamp_ = observation.monotonic_timestamp;
    segment_expected_span_ = std::chrono::nanoseconds::zero();
    previous_packet_duration_ = packet_duration;
    ++statistics_.segment_count;
  } else {
    if (have_previous_packet_) {
      segment_expected_span_ = add_saturated(segment_expected_span_, previous_packet_duration_);
    }
    latest_timestamp_ = observation.monotonic_timestamp;
    previous_packet_duration_ = packet_duration;
  }

  statistics_.observed_span = latest_timestamp_ - segment_start_timestamp_;
  statistics_.expected_span = segment_expected_span_;
  statistics_.drift = statistics_.observed_span - statistics_.expected_span;
}

void StreamTimingTracker::reset() {
  *this = StreamTimingTracker{};
}

StreamTimingStatistics StreamTimingTracker::statistics() const {
  return statistics_;
}

}  // namespace naddle::audio
