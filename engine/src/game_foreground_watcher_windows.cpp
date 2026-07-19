#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <naddle/game/foreground_watcher.hpp>
#include <naddle/game/profile_switch_policy.hpp>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace naddle::game {

class ForegroundWatcher::Impl final {
 public:
  explicit Impl(ForegroundWatcherOptions options)
      : options_(std::move(options)),
        queue_capacity_(std::max<std::size_t>(1, options_.event_queue_capacity)),
        debouncer_(options_.debounce_interval) {}

  ~Impl() {
    stop();
  }

  [[nodiscard]] bool start() {
    std::unique_lock state_lock(state_mutex_);
    if (running_.load(std::memory_order_acquire)) {
      return true;
    }
    if (worker_.joinable()) {
      state_lock.unlock();
      worker_.join();
      state_lock.lock();
    }

    errors_.clear();
    if (options_.poll_interval < std::chrono::milliseconds(50) ||
        options_.poll_interval > std::chrono::seconds(10)) {
      errors_.emplace_back("Foreground poll interval must be between 50 ms and 10 seconds.");
    }
    if (options_.debounce_interval < std::chrono::milliseconds::zero() ||
        options_.debounce_interval > std::chrono::seconds(5)) {
      errors_.emplace_back("Foreground debounce interval must be between 0 and 5 seconds.");
    }
    if (options_.event_queue_capacity == 0 || options_.event_queue_capacity > 1024) {
      errors_.emplace_back("Foreground event queue capacity must be between 1 and 1024.");
    }
    if (!errors_.empty()) {
      return false;
    }

    {
      std::scoped_lock queue_lock(queue_mutex_);
      events_.clear();
      observations_ = 0;
      emitted_ = 0;
      dropped_ = 0;
    }
    debouncer_.reset();
    startup_complete_ = false;
    startup_succeeded_ = false;
    thread_id_ = 0;
    event_hook_active_.store(false, std::memory_order_release);
    worker_ = std::jthread([this](const std::stop_token stop_token) { run(stop_token); });
    state_changed_.wait(state_lock, [this] { return startup_complete_; });
    return startup_succeeded_;
  }

  void stop() noexcept {
    DWORD thread_id = 0;
    {
      std::scoped_lock state_lock(state_mutex_);
      running_.store(false, std::memory_order_release);
      thread_id = thread_id_;
    }
    worker_.request_stop();
    if (thread_id != 0) {
      PostThreadMessageW(thread_id, WM_QUIT, 0, 0);
    }
    queue_changed_.notify_all();
    if (worker_.joinable() && worker_.get_id() != std::this_thread::get_id()) {
      worker_.join();
    }
  }

  [[nodiscard]] std::optional<ForegroundEvent> try_pop() {
    std::scoped_lock queue_lock(queue_mutex_);
    return pop_locked();
  }

  [[nodiscard]] std::optional<ForegroundEvent> wait_pop(const std::chrono::milliseconds timeout) {
    std::unique_lock queue_lock(queue_mutex_);
    queue_changed_.wait_for(queue_lock, timeout, [this] {
      return !events_.empty() || !running_.load(std::memory_order_acquire);
    });
    return pop_locked();
  }

  [[nodiscard]] ForegroundWatcherStats stats() const {
    std::scoped_lock queue_lock(queue_mutex_);
    return {
        .observations = observations_,
        .emitted = emitted_,
        .dropped = dropped_,
        .queued = events_.size(),
        .running = running_.load(std::memory_order_acquire),
        .event_hook_active = event_hook_active_.load(std::memory_order_acquire),
    };
  }

  [[nodiscard]] std::vector<std::string> errors() const {
    std::scoped_lock state_lock(state_mutex_);
    return errors_;
  }

 private:
  static void CALLBACK foreground_event(HWINEVENTHOOK, DWORD event, HWND, LONG, LONG, DWORD,
                                        DWORD) {
    if (event == EVENT_SYSTEM_FOREGROUND && active_watcher_ != nullptr) {
      active_watcher_->sample_and_emit(std::chrono::steady_clock::now());
    }
  }

  void signal_startup(const bool succeeded, std::vector<std::string> errors = {}) {
    {
      std::scoped_lock state_lock(state_mutex_);
      startup_complete_ = true;
      startup_succeeded_ = succeeded;
      running_.store(succeeded, std::memory_order_release);
      errors_ = std::move(errors);
    }
    state_changed_.notify_all();
    queue_changed_.notify_all();
  }

  void run(const std::stop_token stop_token) noexcept {
    MSG message{};
    PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    {
      std::scoped_lock state_lock(state_mutex_);
      thread_id_ = GetCurrentThreadId();
    }

    active_watcher_ = this;
    const HWINEVENTHOOK hook =
        SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, foreground_event,
                        0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    event_hook_active_.store(hook != nullptr, std::memory_order_release);

    constexpr UINT timer_interval_ms = 25;
    const UINT_PTR timer = SetTimer(nullptr, 0, timer_interval_ms, nullptr);
    if (timer == 0) {
      if (hook != nullptr) {
        UnhookWinEvent(hook);
      }
      active_watcher_ = nullptr;
      signal_startup(false, {"Windows could not create the foreground polling timer."});
      clear_thread_state();
      return;
    }

    std::vector<std::string> startup_messages;
    if (hook == nullptr) {
      startup_messages.emplace_back(
          "Foreground event hook is unavailable; polling fallback remains active.");
    }
    next_poll_ = std::chrono::steady_clock::now();
    signal_startup(true, std::move(startup_messages));
    sample_and_emit(std::chrono::steady_clock::now());

    while (!stop_token.stop_requested()) {
      const BOOL result = GetMessageW(&message, nullptr, 0, 0);
      if (result == 0) {
        break;
      }
      if (result == -1) {
        record_error("The Windows foreground message loop stopped unexpectedly.");
        break;
      }
      if (message.message == WM_TIMER && message.wParam == timer) {
        on_timer(std::chrono::steady_clock::now());
      }
    }

    KillTimer(nullptr, timer);
    if (hook != nullptr) {
      UnhookWinEvent(hook);
    }
    active_watcher_ = nullptr;
    event_hook_active_.store(false, std::memory_order_release);
    clear_thread_state();
    queue_changed_.notify_all();
  }

  void on_timer(const std::chrono::steady_clock::time_point now) {
    const auto ready = debouncer_.ready_at();
    if (now >= next_poll_ || (ready.has_value() && now >= *ready)) {
      sample_and_emit(now);
      next_poll_ = now + options_.poll_interval;
    }
  }

  void sample_and_emit(const std::chrono::steady_clock::time_point now) {
    ForegroundInspection inspection = inspect_foreground_application();
    {
      std::scoped_lock queue_lock(queue_mutex_);
      ++observations_;
    }
    debouncer_.observe(std::move(inspection.application), now);
    auto stable = debouncer_.take_ready(now);
    if (!stable.has_value()) {
      return;
    }

    const auto timestamp =
        std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
    {
      std::scoped_lock queue_lock(queue_mutex_);
      ++emitted_;
      if (events_.size() == queue_capacity_) {
        events_.pop_front();
        ++dropped_;
      }
      events_.push_back(
          {.application = std::move(*stable), .monotonic_timestamp_nanoseconds = timestamp});
    }
    queue_changed_.notify_one();
  }

  void record_error(std::string message) {
    std::scoped_lock state_lock(state_mutex_);
    errors_.push_back(std::move(message));
  }

  void clear_thread_state() {
    std::scoped_lock state_lock(state_mutex_);
    thread_id_ = 0;
    running_.store(false, std::memory_order_release);
  }

  [[nodiscard]] std::optional<ForegroundEvent> pop_locked() {
    if (events_.empty()) {
      return std::nullopt;
    }
    ForegroundEvent event = std::move(events_.front());
    events_.pop_front();
    return event;
  }

  ForegroundWatcherOptions options_;
  std::size_t queue_capacity_{};
  ForegroundDebouncer debouncer_;
  std::chrono::steady_clock::time_point next_poll_{};

  mutable std::mutex state_mutex_;
  std::condition_variable state_changed_;
  std::jthread worker_;
  std::atomic_bool running_{};
  std::atomic_bool event_hook_active_{};
  bool startup_complete_{};
  bool startup_succeeded_{};
  DWORD thread_id_{};
  std::vector<std::string> errors_;

  mutable std::mutex queue_mutex_;
  std::condition_variable queue_changed_;
  std::deque<ForegroundEvent> events_;
  std::uint64_t observations_{};
  std::uint64_t emitted_{};
  std::uint64_t dropped_{};

  static thread_local Impl* active_watcher_;
};

thread_local ForegroundWatcher::Impl* ForegroundWatcher::Impl::active_watcher_ = nullptr;

ForegroundWatcher::ForegroundWatcher(ForegroundWatcherOptions options)
    : impl_(std::make_unique<Impl>(std::move(options))) {}

ForegroundWatcher::~ForegroundWatcher() = default;

bool ForegroundWatcher::start() {
  return impl_->start();
}

void ForegroundWatcher::stop() noexcept {
  impl_->stop();
}

std::optional<ForegroundEvent> ForegroundWatcher::try_pop() {
  return impl_->try_pop();
}

std::optional<ForegroundEvent> ForegroundWatcher::wait_pop(
    const std::chrono::milliseconds timeout) {
  return impl_->wait_pop(timeout);
}

ForegroundWatcherStats ForegroundWatcher::stats() const {
  return impl_->stats();
}

std::vector<std::string> ForegroundWatcher::errors() const {
  return impl_->errors();
}

}  // namespace naddle::game
