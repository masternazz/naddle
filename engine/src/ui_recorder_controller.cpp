#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <mutex>
#include <naddle/service/ipc.hpp>
#include <naddle/service/protocol.hpp>
#include <naddle/ui/recorder_controller.hpp>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

namespace naddle::ui {
namespace {

[[nodiscard]] std::string connection_message(const service::IpcResult& result) {
  std::string message;
  switch (result.error) {
    case service::IpcError::server_not_found:
      message = "The recorder is not running. Start naddle-recorder; reconnection is automatic.";
      break;
    case service::IpcError::access_denied:
      message = "Recorder access was denied. Run the recorder and desktop app as the same user.";
      break;
    case service::IpcError::timed_out:
      message = "The recorder did not respond in time. Naddle will keep retrying.";
      break;
    case service::IpcError::protocol_error:
      message = "Recorder protocol mismatch. Restart or update both Naddle components.";
      break;
    case service::IpcError::cancelled:
      message = "The recorder request was cancelled. Naddle will reconnect automatically.";
      break;
    case service::IpcError::transport_error:
    case service::IpcError::already_running:
    case service::IpcError::none:
      message = "Recorder communication failed. Naddle will reconnect automatically.";
      break;
  }
  if (!result.detail.empty()) {
    message += " ";
    message += result.detail;
  }
  return message;
}

[[nodiscard]] RecorderConnection connection_kind(const service::IpcError error) noexcept {
  switch (error) {
    case service::IpcError::server_not_found:
    case service::IpcError::timed_out:
    case service::IpcError::cancelled:
      return RecorderConnection::unavailable;
    case service::IpcError::none:
      return RecorderConnection::connected;
    case service::IpcError::already_running:
    case service::IpcError::access_denied:
    case service::IpcError::transport_error:
    case service::IpcError::protocol_error:
      return RecorderConnection::error;
  }
  return RecorderConnection::error;
}

}  // namespace

class RecorderController::Impl final {
 public:
  explicit Impl(RecorderControllerOptions options)
      : options_(std::move(options)), client_(options_.pipe_name) {}

  ~Impl() {
    stop();
  }

  [[nodiscard]] bool start(Notify notify) {
    std::scoped_lock lifecycle_lock(lifecycle_mutex_);
    if (running_.load(std::memory_order_acquire)) {
      return true;
    }
    if (options_.pipe_name.empty()) {
      last_error_ = "Recorder pipe name cannot be empty.";
      return false;
    }
    if (options_.poll_interval < std::chrono::milliseconds(100) ||
        options_.poll_interval > std::chrono::seconds(60)) {
      last_error_ = "Recorder poll interval must be between 100 ms and 60 seconds.";
      return false;
    }
    if (options_.request_timeout < std::chrono::milliseconds(50) ||
        options_.request_timeout > std::chrono::seconds(10)) {
      last_error_ = "Recorder request timeout must be between 50 ms and 10 seconds.";
      return false;
    }
    if (options_.command_queue_capacity == 0 || options_.command_queue_capacity > 128) {
      last_error_ = "Recorder command queue capacity must be between 1 and 128.";
      return false;
    }

    last_error_.clear();
    notify_ = std::move(notify);
    {
      std::scoped_lock command_lock(command_mutex_);
      commands_.clear();
    }
    publish(DesktopControllerSnapshot{.connection = RecorderConnection::connecting});
    running_.store(true, std::memory_order_release);
    worker_ = std::jthread([this](const std::stop_token stop_token) { run(stop_token); });
    return true;
  }

  void stop() noexcept {
    std::scoped_lock lifecycle_lock(lifecycle_mutex_);
    running_.store(false, std::memory_order_release);
    worker_.request_stop();
    command_changed_.notify_all();
    if (worker_.joinable() && worker_.get_id() != std::this_thread::get_id()) {
      worker_.join();
    }
    notify_ = {};
  }

  [[nodiscard]] bool submit(const DesktopCommand command) {
    if (!is_recorder_command(command) || !running_.load(std::memory_order_acquire)) {
      return false;
    }
    {
      std::scoped_lock command_lock(command_mutex_);
      if (commands_.size() >= options_.command_queue_capacity) {
        return false;
      }
      commands_.push_back(command);
    }
    command_changed_.notify_one();
    return true;
  }

  [[nodiscard]] DesktopControllerSnapshot snapshot() const {
    std::scoped_lock snapshot_lock(snapshot_mutex_);
    return snapshot_;
  }

  [[nodiscard]] std::string last_error() const {
    std::scoped_lock lifecycle_lock(lifecycle_mutex_);
    return last_error_;
  }

 private:
  void run(const std::stop_token stop_token) {
    auto next_poll = std::chrono::steady_clock::now();
    while (!stop_token.stop_requested()) {
      std::optional<DesktopCommand> command;
      {
        std::unique_lock command_lock(command_mutex_);
        command_changed_.wait_until(command_lock, next_poll, [this, &stop_token] {
          return stop_token.stop_requested() || !commands_.empty();
        });
        if (stop_token.stop_requested()) {
          break;
        }
        if (!commands_.empty()) {
          command = commands_.front();
          commands_.pop_front();
        }
      }

      if (command.has_value()) {
        execute(*command);
        poll_status();
        next_poll = std::chrono::steady_clock::now() + options_.poll_interval;
      } else if (std::chrono::steady_clock::now() >= next_poll) {
        poll_status();
        next_poll = std::chrono::steady_clock::now() + options_.poll_interval;
      }
    }
  }

  void poll_status() {
    const service::IpcResult result =
        client_.request(service::make_status_request(next_request_id()), options_.request_timeout);
    if (!result.response.has_value()) {
      publish_transport_failure(result, false);
      return;
    }
    const auto status = service::parse_status_response(*result.response);
    if (!status.has_value()) {
      DesktopControllerSnapshot updated = snapshot();
      updated.connection = RecorderConnection::error;
      updated.recorder_status.reset();
      updated.connection_detail =
          "Recorder returned an invalid status response. Restart or update both components.";
      publish(std::move(updated));
      return;
    }

    DesktopControllerSnapshot updated = snapshot();
    updated.connection = RecorderConnection::connected;
    updated.recorder_status = *status;
    updated.connection_detail.clear();
    publish(std::move(updated));
  }

  void execute(const DesktopCommand command) {
    const std::uint64_t request_id = next_request_id();
    service::Message request = service::make_status_request(request_id);
    switch (command) {
      case DesktopCommand::start_buffering:
        request = service::make_start_buffering(request_id);
        break;
      case DesktopCommand::stop_buffering:
        request = service::make_stop_buffering(request_id);
        break;
      case DesktopCommand::save_30_seconds:
      case DesktopCommand::save_60_seconds:
      case DesktopCommand::save_120_seconds:
        request = service::make_save_clip(request_id, *clip_duration_milliseconds(command));
        break;
      case DesktopCommand::open_status:
      case DesktopCommand::exit_application:
        return;
    }

    const service::IpcResult result = client_.request(request, options_.request_timeout);
    if (!result.response.has_value()) {
      publish_transport_failure(result, true);
      return;
    }
    const auto command_result = service::parse_command_result(*result.response);
    DesktopControllerSnapshot updated = snapshot();
    if (!command_result.has_value()) {
      updated.connection = RecorderConnection::error;
      updated.last_action_error =
          "Recorder returned an invalid command response. Restart or update both components.";
    } else if (command_result->code != service::CommandCode::success) {
      updated.connection = RecorderConnection::connected;
      updated.last_action_error = command_result->detail.empty()
                                      ? "Recorder rejected the command: " +
                                            std::string(service::to_string(command_result->code))
                                      : command_result->detail;
    } else {
      updated.connection = RecorderConnection::connected;
      updated.last_action_error.clear();
    }
    publish(std::move(updated));
  }

  void publish_transport_failure(const service::IpcResult& result, const bool action) {
    DesktopControllerSnapshot updated = snapshot();
    updated.connection = connection_kind(result.error);
    updated.recorder_status.reset();
    updated.connection_detail = connection_message(result);
    if (action) {
      updated.last_action_error = updated.connection_detail;
    }
    publish(std::move(updated));
  }

  void publish(DesktopControllerSnapshot snapshot) {
    {
      std::scoped_lock snapshot_lock(snapshot_mutex_);
      snapshot_ = std::move(snapshot);
    }
    try {
      if (notify_) {
        notify_();
      }
    } catch (...) {
      // UI notifications are best-effort and never terminate recorder reconnect polling.
    }
  }

  [[nodiscard]] std::uint64_t next_request_id() noexcept {
    const std::uint64_t result = request_id_++;
    if (request_id_ == 0) {
      request_id_ = 1;
    }
    return result;
  }

  RecorderControllerOptions options_;
  service::RecorderPipeClient client_;

  mutable std::mutex lifecycle_mutex_;
  std::jthread worker_;
  std::atomic_bool running_{};
  Notify notify_;
  std::string last_error_;

  mutable std::mutex snapshot_mutex_;
  DesktopControllerSnapshot snapshot_;

  std::mutex command_mutex_;
  std::condition_variable command_changed_;
  std::deque<DesktopCommand> commands_;
  std::uint64_t request_id_{1};
};

RecorderController::RecorderController(RecorderControllerOptions options)
    : impl_(std::make_unique<Impl>(std::move(options))) {}

RecorderController::~RecorderController() = default;

bool RecorderController::start(Notify notify) {
  return impl_->start(std::move(notify));
}

void RecorderController::stop() noexcept {
  impl_->stop();
}

bool RecorderController::submit(const DesktopCommand command) {
  return impl_->submit(command);
}

DesktopControllerSnapshot RecorderController::snapshot() const {
  return impl_->snapshot();
}

std::string RecorderController::last_error() const {
  return impl_->last_error();
}

}  // namespace naddle::ui
