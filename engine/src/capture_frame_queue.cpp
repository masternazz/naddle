#include <algorithm>
#include <naddle/capture/detail/frame_queue.hpp>
#include <utility>

namespace naddle::capture {

FrameSourceTarget frame_source_target(const DisplaySource& display) {
  return FrameSourceTarget{
      .kind = FrameSourceTargetKind::Display,
      .source_id = display.id,
  };
}

FrameSourceTarget frame_source_target(const WindowSource& window) {
  return FrameSourceTarget{
      .kind = FrameSourceTargetKind::Window,
      .source_id = window.id,
  };
}

std::string validate_frame_source_options(const FrameSourceOptions& options) {
  if (options.target.source_id.empty()) {
    return "A capture source ID is required.";
  }
  if (options.queue_capacity == 0 || options.queue_capacity > 64) {
    return "Frame queue capacity must be between 1 and 64.";
  }
  return {};
}

std::string_view to_string(const FramePixelFormat format) noexcept {
  switch (format) {
    case FramePixelFormat::Bgra8Unorm:
      return "bgra8_unorm";
  }
  return "unknown";
}

std::string_view to_string(const FrameSourceState state) noexcept {
  switch (state) {
    case FrameSourceState::Stopped:
      return "stopped";
    case FrameSourceState::Starting:
      return "starting";
    case FrameSourceState::Running:
      return "running";
    case FrameSourceState::TargetClosed:
      return "target_closed";
    case FrameSourceState::DeviceLost:
      return "device_lost";
    case FrameSourceState::Failed:
      return "failed";
  }
  return "unknown";
}

namespace detail {

FrameQueue::FrameQueue(const std::size_t capacity) : capacity_(std::max<std::size_t>(1, capacity)) {}

void FrameQueue::begin_start() {
  {
    std::scoped_lock lock(mutex_);
    queue_.clear();
    stats_ = FrameSourceStats{.state = FrameSourceState::Starting};
    last_error_.clear();
    cadence_interval_sum_ = 0;
    cadence_interval_count_ = 0;
  }
  changed_.notify_all();
}

void FrameQueue::mark_running(const std::uint64_t adapter_luid, std::string adapter_name) {
  {
    std::scoped_lock lock(mutex_);
    if (stats_.state != FrameSourceState::Starting) {
      return;
    }
    stats_.state = FrameSourceState::Running;
    stats_.adapter_luid = adapter_luid;
    stats_.adapter_name = std::move(adapter_name);
  }
  changed_.notify_all();
}

void FrameQueue::mark_stopped() {
  {
    std::scoped_lock lock(mutex_);
    stats_.state = FrameSourceState::Stopped;
    queue_.clear();
    stats_.queued = 0;
  }
  changed_.notify_all();
}

void FrameQueue::mark_terminal_locked(const FrameSourceState state, std::string detail,
                                      const bool clear_queue) {
  stats_.state = state;
  stats_.target_closed = state == FrameSourceState::TargetClosed;
  stats_.device_lost = state == FrameSourceState::DeviceLost;
  last_error_ = std::move(detail);
  if (clear_queue) {
    queue_.clear();
    stats_.queued = 0;
  }
}

void FrameQueue::mark_target_closed(std::string detail) {
  {
    std::scoped_lock lock(mutex_);
    mark_terminal_locked(FrameSourceState::TargetClosed, std::move(detail), false);
  }
  changed_.notify_all();
}

void FrameQueue::mark_device_lost(std::string detail) {
  {
    std::scoped_lock lock(mutex_);
    mark_terminal_locked(FrameSourceState::DeviceLost, std::move(detail), true);
  }
  changed_.notify_all();
}

void FrameQueue::mark_failed(std::string detail) {
  {
    std::scoped_lock lock(mutex_);
    mark_terminal_locked(FrameSourceState::Failed, std::move(detail), true);
  }
  changed_.notify_all();
}

bool FrameQueue::push(GpuFrame frame) {
  {
    std::scoped_lock lock(mutex_);
    if (stats_.state != FrameSourceState::Running || frame.width == 0 || frame.height == 0) {
      return false;
    }

    ++stats_.received;
    frame.sequence = stats_.received;
    if (stats_.received == 1) {
      stats_.first_timestamp_nanoseconds = frame.monotonic_timestamp_nanoseconds;
    }
    if (stats_.received > 1 &&
        frame.monotonic_timestamp_nanoseconds > stats_.last_timestamp_nanoseconds) {
      cadence_interval_sum_ +=
          frame.monotonic_timestamp_nanoseconds - stats_.last_timestamp_nanoseconds;
      ++cadence_interval_count_;
      stats_.average_frame_interval_nanoseconds = static_cast<std::int64_t>(
          cadence_interval_sum_ / static_cast<std::int64_t>(cadence_interval_count_));
      stats_.estimated_frames_per_second =
          stats_.average_frame_interval_nanoseconds > 0
              ? 1'000'000'000.0 /
                    static_cast<double>(stats_.average_frame_interval_nanoseconds)
              : 0.0;
    }
    stats_.last_timestamp_nanoseconds = frame.monotonic_timestamp_nanoseconds;
    stats_.width = frame.width;
    stats_.height = frame.height;
    stats_.pixel_format = frame.pixel_format;
    if (frame.content_size_changed) {
      ++stats_.resize_count;
    }

    if (queue_.size() == capacity_) {
      queue_.pop_front();
      ++stats_.dropped;
    }
    queue_.push_back(std::move(frame));
    stats_.queued = queue_.size();
  }
  changed_.notify_one();
  return true;
}

std::optional<GpuFrame> FrameQueue::pop_locked() {
  if (queue_.empty()) {
    return std::nullopt;
  }
  GpuFrame frame = std::move(queue_.front());
  queue_.pop_front();
  ++stats_.delivered;
  stats_.queued = queue_.size();
  return frame;
}

std::optional<GpuFrame> FrameQueue::try_pop() {
  std::scoped_lock lock(mutex_);
  return pop_locked();
}

std::optional<GpuFrame> FrameQueue::wait_pop(const std::chrono::milliseconds timeout) {
  std::unique_lock lock(mutex_);
  changed_.wait_for(lock, timeout, [this] {
    return !queue_.empty() || (stats_.state != FrameSourceState::Starting &&
                              stats_.state != FrameSourceState::Running);
  });
  return pop_locked();
}

FrameSourceStats FrameQueue::stats() const {
  std::scoped_lock lock(mutex_);
  return stats_;
}

std::string FrameQueue::last_error() const {
  std::scoped_lock lock(mutex_);
  return last_error_;
}

}  // namespace detail
}  // namespace naddle::capture
