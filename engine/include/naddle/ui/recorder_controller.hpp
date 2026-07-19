#pragma once

#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <naddle/service/ipc.hpp>
#include <naddle/ui/desktop_model.hpp>
#include <string>

namespace naddle::ui {

struct RecorderControllerOptions {
  std::wstring pipe_name{service::default_recorder_pipe_name};
  std::chrono::milliseconds poll_interval{1'000};
  std::chrono::milliseconds request_timeout{500};
  std::size_t command_queue_capacity{16};
};

// Thin asynchronous named-pipe controller. This class never owns or invokes capture components.
class RecorderController final {
 public:
  using Notify = std::function<void()>;

  explicit RecorderController(RecorderControllerOptions options = {});
  ~RecorderController();

  RecorderController(const RecorderController&) = delete;
  RecorderController& operator=(const RecorderController&) = delete;
  RecorderController(RecorderController&&) = delete;
  RecorderController& operator=(RecorderController&&) = delete;

  [[nodiscard]] bool start(Notify notify);
  void stop() noexcept;
  [[nodiscard]] bool submit(DesktopCommand command);
  [[nodiscard]] DesktopControllerSnapshot snapshot() const;
  [[nodiscard]] std::string last_error() const;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace naddle::ui
