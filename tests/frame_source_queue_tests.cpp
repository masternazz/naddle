#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <naddle/capture/detail/frame_queue.hpp>
#include <naddle/capture/frame_source.hpp>
#include <naddle/capture/source.hpp>
#include <string>

namespace {

int failures = 0;

void expect(const bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

template <typename Actual, typename Expected>
void expect_equal(const Actual& actual, const Expected& expected, const std::string& message) {
  expect(actual == expected, message);
}

[[nodiscard]] naddle::capture::GpuFrame frame(const std::int64_t timestamp,
                                              const std::uint32_t width = 1920,
                                              const std::uint32_t height = 1080,
                                              const bool resized = false) {
  return {
      .width = width,
      .height = height,
      .monotonic_timestamp_nanoseconds = timestamp,
      .content_size_changed = resized,
  };
}

void test_options_and_targets() {
  naddle::capture::FrameSourceOptions options;
  expect(!naddle::capture::validate_frame_source_options(options).empty(),
         "empty source ID is rejected");
  options.target.source_id = "display:test";
  expect(naddle::capture::validate_frame_source_options(options).empty(),
         "default queue capacity is valid");
  options.queue_capacity = 0;
  expect(!naddle::capture::validate_frame_source_options(options).empty(),
         "zero queue capacity is rejected");
  options.queue_capacity = 65;
  expect(!naddle::capture::validate_frame_source_options(options).empty(),
         "excessive queue capacity is rejected");

  const naddle::capture::DisplaySource display{.id = "display:stable"};
  const auto display_target = naddle::capture::frame_source_target(display);
  expect_equal(display_target.kind, naddle::capture::FrameSourceTargetKind::Display,
               "display target kind retained");
  expect_equal(display_target.source_id, display.id, "display source ID retained");

  const naddle::capture::WindowSource window{.id = "window:session"};
  const auto window_target = naddle::capture::frame_source_target(window);
  expect_equal(window_target.kind, naddle::capture::FrameSourceTargetKind::Window,
               "window target kind retained");
  expect_equal(window_target.source_id, window.id, "window source ID retained");
}

void test_oldest_drop_and_cadence() {
  naddle::capture::detail::FrameQueue queue{2};
  queue.begin_start();
  expect_equal(queue.stats().state, naddle::capture::FrameSourceState::Starting,
               "queue enters starting state");
  queue.mark_running(0x1234, "Test adapter");

  expect(queue.push(frame(1'000'000'000)), "first frame accepted");
  expect(queue.push(frame(1'010'000'000)), "second frame accepted");
  expect(queue.push(frame(1'020'000'000, 1280, 720, true)), "resized frame accepted");
  expect(queue.push(frame(1'030'000'000, 1280, 720)), "fourth frame accepted");

  const auto stats = queue.stats();
  expect_equal(stats.state, naddle::capture::FrameSourceState::Running, "queue remains running");
  expect_equal(stats.received, std::uint64_t{4}, "received frames counted");
  expect_equal(stats.dropped, std::uint64_t{2}, "oldest frames dropped at capacity");
  expect_equal(stats.queued, std::size_t{2}, "queue remains bounded");
  expect_equal(stats.width, std::uint32_t{1280}, "latest width reported");
  expect_equal(stats.height, std::uint32_t{720}, "latest height reported");
  expect_equal(stats.resize_count, std::uint64_t{1}, "resize counted");
  expect_equal(stats.average_frame_interval_nanoseconds, std::int64_t{10'000'000},
               "average cadence interval calculated");
  expect(std::abs(stats.estimated_frames_per_second - 100.0) < 0.001,
         "estimated cadence calculated");
  expect_equal(stats.adapter_luid, std::uint64_t{0x1234}, "adapter LUID retained");

  const auto third = queue.try_pop();
  const auto fourth = queue.wait_pop(std::chrono::milliseconds{1});
  expect(third.has_value() && third->sequence == 3, "oldest retained sequence is third frame");
  expect(fourth.has_value() && fourth->sequence == 4, "newest sequence is fourth frame");
  expect_equal(queue.stats().delivered, std::uint64_t{2}, "delivered frames counted");
}

void test_terminal_states_and_restart() {
  naddle::capture::detail::FrameQueue queue{3};
  queue.begin_start();
  queue.mark_running(7, "Adapter");
  expect(queue.push(frame(100)), "frame accepted before target closes");
  queue.mark_target_closed("target closed");
  auto stats = queue.stats();
  expect_equal(stats.state, naddle::capture::FrameSourceState::TargetClosed,
               "target-closed state reported");
  expect(stats.target_closed, "target-closed flag reported");
  expect(!queue.push(frame(200)), "frames rejected after target closes");
  expect_equal(queue.last_error(), std::string{"target closed"}, "terminal detail retained");
  expect(queue.try_pop().has_value(), "already-copied frame can drain after target closes");

  queue.mark_stopped();
  queue.mark_stopped();
  stats = queue.stats();
  expect_equal(stats.state, naddle::capture::FrameSourceState::Stopped,
               "stop is idempotent");
  expect(stats.target_closed, "target-close reason survives stop");

  queue.begin_start();
  queue.mark_running(8, "Replacement");
  expect(!queue.stats().target_closed, "restart resets terminal flags");
  expect(queue.push(frame(300)), "frame accepted after restart");
  queue.mark_device_lost("device removed");
  stats = queue.stats();
  expect_equal(stats.state, naddle::capture::FrameSourceState::DeviceLost,
               "device-lost state reported");
  expect(stats.device_lost, "device-lost flag reported");
  expect_equal(stats.queued, std::size_t{0}, "device loss releases queued GPU frames");
}

void test_names() {
  expect_equal(naddle::capture::to_string(naddle::capture::FramePixelFormat::Bgra8Unorm),
               std::string_view{"bgra8_unorm"}, "pixel format name");
  expect_equal(naddle::capture::to_string(naddle::capture::FrameSourceState::TargetClosed),
               std::string_view{"target_closed"}, "target-closed state name");
  expect_equal(naddle::capture::to_string(naddle::capture::FrameSourceState::DeviceLost),
               std::string_view{"device_lost"}, "device-lost state name");
}

}  // namespace

int main() {
  test_options_and_targets();
  test_oldest_drop_and_cadence();
  test_terminal_states_and_restart();
  test_names();

  if (failures == 0) {
    std::cout << "All Naddle frame source queue tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " frame source queue test(s) failed.\n";
  return EXIT_FAILURE;
}
