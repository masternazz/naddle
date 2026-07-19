#include <chrono>
#include <cstdlib>
#include <iostream>
#include <naddle/audio/timing.hpp>
#include <string_view>

namespace {

using namespace std::chrono_literals;

int failures = 0;

template <typename Actual, typename Expected>
void expect_equal(const Actual& actual, const Expected& expected, const std::string_view name) {
  if (actual == expected) {
    return;
  }
  std::cerr << "FAILED: " << name << '\n';
  ++failures;
}

void duration_conversion_is_exact_for_common_rates() {
  expect_equal(naddle::audio::frames_to_duration(480, 48'000), 10ms, "480 frames at 48 kHz");
  expect_equal(naddle::audio::frames_to_duration(441, 44'100), 10ms, "441 frames at 44.1 kHz");
  expect_equal(naddle::audio::frames_to_duration(100, 0), 0ns, "zero sample rate");
}

void clean_packets_report_drift() {
  naddle::audio::StreamTimingTracker tracker;
  tracker.observe({.frame_count = 480, .sample_rate = 48'000, .monotonic_timestamp = 1s});
  tracker.observe({.frame_count = 480, .sample_rate = 48'000, .monotonic_timestamp = 1s + 10ms});
  tracker.observe(
      {.frame_count = 480, .sample_rate = 48'000, .monotonic_timestamp = 1s + 20ms + 100us});

  const auto statistics = tracker.statistics();
  expect_equal(statistics.packet_count, std::uint64_t{3}, "packet count");
  expect_equal(statistics.frame_count, std::uint64_t{1'440}, "frame count");
  expect_equal(statistics.audio_duration, 30ms, "audio duration");
  expect_equal(statistics.expected_span, 20ms, "expected packet span");
  expect_equal(statistics.observed_span, 20ms + 100us, "observed packet span");
  expect_equal(statistics.drift, 100us, "positive drift");
}

void discontinuity_starts_a_clean_segment() {
  naddle::audio::StreamTimingTracker tracker;
  tracker.observe({.frame_count = 480, .sample_rate = 48'000, .monotonic_timestamp = 0ns});
  tracker.observe({.frame_count = 480,
                   .sample_rate = 48'000,
                   .monotonic_timestamp = 5s,
                   .discontinuity = true});
  tracker.observe({.frame_count = 480,
                   .sample_rate = 48'000,
                   .monotonic_timestamp = 5s + 10ms,
                   .silent = true});

  const auto statistics = tracker.statistics();
  expect_equal(statistics.discontinuity_count, std::uint64_t{1}, "discontinuity count");
  expect_equal(statistics.silent_packet_count, std::uint64_t{1}, "silent packet count");
  expect_equal(statistics.segment_count, std::uint64_t{2}, "timing segment count");
  expect_equal(statistics.drift, 0ns, "post-discontinuity drift");
}

void invalid_timestamp_is_counted_and_ignored() {
  naddle::audio::StreamTimingTracker tracker;
  tracker.observe({.frame_count = 480,
                   .sample_rate = 48'000,
                   .monotonic_timestamp = 100s,
                   .timestamp_valid = false});
  tracker.observe({.frame_count = 480, .sample_rate = 48'000, .monotonic_timestamp = 10s});

  const auto statistics = tracker.statistics();
  expect_equal(statistics.timestamp_error_count, std::uint64_t{1}, "timestamp error count");
  expect_equal(statistics.segment_count, std::uint64_t{1}, "segment after invalid timestamp");
  expect_equal(statistics.observed_span, 0ns, "invalid timestamp does not affect span");
}

}  // namespace

int main() {
  duration_conversion_is_exact_for_common_rates();
  clean_packets_report_drift();
  discontinuity_starts_a_clean_segment();
  invalid_timestamp_is_counted_and_ignored();

  if (failures == 0) {
    std::cout << "All Naddle audio timing tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " audio timing test(s) failed.\n";
  return EXIT_FAILURE;
}
