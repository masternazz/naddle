#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <naddle/game/foreground.hpp>
#include <optional>
#include <string>
#include <vector>

namespace naddle::game {

struct ForegroundEvent {
  ForegroundApplication application;
  std::int64_t monotonic_timestamp_nanoseconds{};
};

struct ForegroundWatcherOptions {
  std::chrono::milliseconds poll_interval{500};
  std::chrono::milliseconds debounce_interval{250};
  std::size_t event_queue_capacity{16};
};

struct ForegroundWatcherStats {
  std::uint64_t observations{};
  std::uint64_t emitted{};
  std::uint64_t dropped{};
  std::size_t queued{};
  bool running{};
  bool event_hook_active{};
};

// Uses an out-of-context foreground-event hook plus polling fallback. It does not inject code,
// inspect keystrokes, retain focus history, or perform network operations.
class ForegroundWatcher final {
 public:
  explicit ForegroundWatcher(ForegroundWatcherOptions options = {});
  ~ForegroundWatcher();

  ForegroundWatcher(const ForegroundWatcher&) = delete;
  ForegroundWatcher& operator=(const ForegroundWatcher&) = delete;
  ForegroundWatcher(ForegroundWatcher&&) = delete;
  ForegroundWatcher& operator=(ForegroundWatcher&&) = delete;

  [[nodiscard]] bool start();
  void stop() noexcept;

  [[nodiscard]] std::optional<ForegroundEvent> try_pop();
  [[nodiscard]] std::optional<ForegroundEvent> wait_pop(std::chrono::milliseconds timeout);
  [[nodiscard]] ForegroundWatcherStats stats() const;
  [[nodiscard]] std::vector<std::string> errors() const;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace naddle::game
