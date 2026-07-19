#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <naddle/capture/frame_source.hpp>
#include <optional>
#include <string>

namespace naddle::capture::detail {

// Thread-safe state and queue core kept independent of WGC so backpressure and terminal state
// behavior can be tested deterministically.
class FrameQueue final {
 public:
  explicit FrameQueue(std::size_t capacity);

  void begin_start();
  void mark_running(std::uint64_t adapter_luid, std::string adapter_name);
  void mark_stopped();
  void mark_target_closed(std::string detail);
  void mark_device_lost(std::string detail);
  void mark_failed(std::string detail);

  [[nodiscard]] bool push(GpuFrame frame);
  [[nodiscard]] std::optional<GpuFrame> try_pop();
  [[nodiscard]] std::optional<GpuFrame> wait_pop(std::chrono::milliseconds timeout);
  [[nodiscard]] FrameSourceStats stats() const;
  [[nodiscard]] std::string last_error() const;

 private:
  [[nodiscard]] std::optional<GpuFrame> pop_locked();
  void mark_terminal_locked(FrameSourceState state, std::string detail, bool clear_queue);

  const std::size_t capacity_;
  mutable std::mutex mutex_;
  std::condition_variable changed_;
  std::deque<GpuFrame> queue_;
  FrameSourceStats stats_;
  std::string last_error_;
  std::int64_t cadence_interval_sum_{};
  std::uint64_t cadence_interval_count_{};
};

}  // namespace naddle::capture::detail
