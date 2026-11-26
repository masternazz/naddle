#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <naddle/input/hotkey_manager.hpp>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace naddle::input {
namespace {

constexpr int kFirstRegistrationId = 0x4000;

[[nodiscard]] std::optional<UINT> windows_virtual_key(const HotkeyKey key) noexcept {
  const auto value = static_cast<std::uint16_t>(key);
  const auto first_letter = static_cast<std::uint16_t>(HotkeyKey::a);
  const auto last_letter = static_cast<std::uint16_t>(HotkeyKey::z);
  const auto first_digit = static_cast<std::uint16_t>(HotkeyKey::digit0);
  const auto last_digit = static_cast<std::uint16_t>(HotkeyKey::digit9);
  const auto first_function = static_cast<std::uint16_t>(HotkeyKey::f1);
  const auto last_function = static_cast<std::uint16_t>(HotkeyKey::f24);
  if ((value >= first_letter && value <= last_letter) ||
      (value >= first_digit && value <= last_digit)) {
    return value;
  }
  if (value >= first_function && value <= last_function) {
    return static_cast<UINT>(VK_F1) + value - first_function;
  }

  switch (key) {
    case HotkeyKey::print_screen:
      return VK_SNAPSHOT;
    case HotkeyKey::scroll_lock:
      return VK_SCROLL;
    case HotkeyKey::pause:
      return VK_PAUSE;
    case HotkeyKey::insert:
      return VK_INSERT;
    case HotkeyKey::home:
      return VK_HOME;
    case HotkeyKey::end:
      return VK_END;
    case HotkeyKey::page_up:
      return VK_PRIOR;
    case HotkeyKey::page_down:
      return VK_NEXT;
    default:
      return std::nullopt;
  }
}

[[nodiscard]] UINT windows_modifiers(const HotkeyModifier modifiers) noexcept {
  UINT result = MOD_NOREPEAT;
  if (has_modifier(modifiers, HotkeyModifier::alt)) {
    result |= MOD_ALT;
  }
  if (has_modifier(modifiers, HotkeyModifier::control)) {
    result |= MOD_CONTROL;
  }
  if (has_modifier(modifiers, HotkeyModifier::shift)) {
    result |= MOD_SHIFT;
  }
  if (has_modifier(modifiers, HotkeyModifier::windows)) {
    result |= MOD_WIN;
  }
  return result;
}

[[nodiscard]] HotkeyRegistrationError validation_error(
    const HotkeyValidationIssue& issue, const std::vector<ReplayHotkeyBinding>& bindings) {
  HotkeyRegistrationError result{
      .binding_index = issue.binding_index,
      .code = HotkeyRegistrationErrorCode::invalid_binding,
      .message = issue.message,
  };
  if (issue.binding_index < bindings.size()) {
    result.action_id = bindings[issue.binding_index].action_id;
    result.chord = bindings[issue.binding_index].chord;
  }
  return result;
}

[[nodiscard]] HotkeyRegistrationError registration_error(const std::size_t index,
                                                         const ReplayHotkeyBinding& binding,
                                                         const DWORD system_error) {
  const bool already_in_use = system_error == ERROR_HOTKEY_ALREADY_REGISTERED;
  return HotkeyRegistrationError{
      .binding_index = index,
      .action_id = binding.action_id,
      .chord = binding.chord,
      .code = already_in_use ? HotkeyRegistrationErrorCode::already_in_use
                             : HotkeyRegistrationErrorCode::system_error,
      .system_error = system_error,
      .message = already_in_use
                     ? format_hotkey(binding.chord) +
                           " is already used by another application. Close that application or "
                           "choose a different shortcut."
                     : "Windows could not register " + format_hotkey(binding.chord) + " (error " +
                           std::to_string(system_error) +
                           "). Choose another shortcut and try again.",
  };
}

}  // namespace

class HotkeyManager::Impl final {
 public:
  explicit Impl(HotkeyManagerOptions options)
      : options_(std::move(options)),
        queue_capacity_(std::max<std::size_t>(1, options_.event_queue_capacity)) {}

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
    const auto validation_issues = validate_replay_hotkeys(options_.bindings);
    if (!validation_issues.empty()) {
      errors_.reserve(validation_issues.size());
      for (const HotkeyValidationIssue& issue : validation_issues) {
        errors_.push_back(validation_error(issue, options_.bindings));
      }
      return false;
    }

    {
      std::scoped_lock queue_lock(queue_mutex_);
      events_.clear();
      received_ = 0;
      dropped_ = 0;
    }
    startup_complete_ = false;
    startup_succeeded_ = false;
    thread_id_ = 0;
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

  [[nodiscard]] std::optional<ReplayHotkeyEvent> try_pop() {
    std::scoped_lock queue_lock(queue_mutex_);
    return pop_locked();
  }

  [[nodiscard]] std::optional<ReplayHotkeyEvent> wait_pop(const std::chrono::milliseconds timeout) {
    std::unique_lock queue_lock(queue_mutex_);
    queue_changed_.wait_for(queue_lock, timeout, [this] {
      return !events_.empty() || !running_.load(std::memory_order_acquire);
    });
    return pop_locked();
  }

  [[nodiscard]] HotkeyManagerStats stats() const {
    std::scoped_lock queue_lock(queue_mutex_);
    return HotkeyManagerStats{
        .received = received_,
        .dropped = dropped_,
        .queued = events_.size(),
        .running = running_.load(std::memory_order_acquire),
    };
  }

  [[nodiscard]] std::vector<HotkeyRegistrationError> errors() const {
    std::scoped_lock state_lock(state_mutex_);
    return errors_;
  }

 private:
  void signal_startup(const bool succeeded, std::vector<HotkeyRegistrationError> errors = {}) {
    {
      std::scoped_lock state_lock(state_mutex_);
      startup_succeeded_ = succeeded;
      startup_complete_ = true;
      running_.store(succeeded, std::memory_order_release);
      errors_ = std::move(errors);
    }
    state_changed_.notify_all();
    queue_changed_.notify_all();
  }

  void run(const std::stop_token stop_token) noexcept {
    // Creating the queue before publishing thread_id_ guarantees stop() can wake GetMessage.
    MSG message{};
    PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    {
      std::scoped_lock state_lock(state_mutex_);
      thread_id_ = GetCurrentThreadId();
    }

    std::vector<int> registered_ids;
    std::vector<HotkeyRegistrationError> registration_errors;
    registered_ids.reserve(options_.bindings.size());
    for (std::size_t index = 0; index < options_.bindings.size(); ++index) {
      const ReplayHotkeyBinding& binding = options_.bindings[index];
      const std::optional<UINT> virtual_key = windows_virtual_key(binding.chord.key);
      if (!virtual_key.has_value()) {
        registration_errors.push_back(HotkeyRegistrationError{
            .binding_index = index,
            .action_id = binding.action_id,
            .chord = binding.chord,
            .code = HotkeyRegistrationErrorCode::invalid_binding,
            .message = "The configured shortcut is not supported on Windows.",
        });
        continue;
      }

      const int registration_id = kFirstRegistrationId + static_cast<int>(index);
      if (RegisterHotKey(nullptr, registration_id, windows_modifiers(binding.chord.modifiers),
                         *virtual_key) == FALSE) {
        registration_errors.push_back(registration_error(index, binding, GetLastError()));
      } else {
        registered_ids.push_back(registration_id);
      }
    }

    if (!registration_errors.empty()) {
      unregister_all(registered_ids);
      signal_startup(false, std::move(registration_errors));
      clear_thread_id();
      return;
    }

    signal_startup(true);
    while (!stop_token.stop_requested()) {
      const BOOL message_result = GetMessageW(&message, nullptr, 0, 0);
      if (message_result == 0) {
        break;
      }
      if (message_result == -1) {
        record_message_loop_error(GetLastError());
        break;
      }
      if (message.message == WM_HOTKEY) {
        handle_hotkey(message.wParam);
      }
    }

    unregister_all(registered_ids);
    {
      std::scoped_lock state_lock(state_mutex_);
      running_.store(false, std::memory_order_release);
      thread_id_ = 0;
    }
    queue_changed_.notify_all();
  }

  static void unregister_all(const std::vector<int>& registration_ids) noexcept {
    for (const int registration_id : registration_ids) {
      UnregisterHotKey(nullptr, registration_id);
    }
  }

  void clear_thread_id() {
    std::scoped_lock state_lock(state_mutex_);
    thread_id_ = 0;
  }

  void record_message_loop_error(const DWORD system_error) {
    std::scoped_lock state_lock(state_mutex_);
    errors_.push_back(HotkeyRegistrationError{
        .code = HotkeyRegistrationErrorCode::system_error,
        .system_error = system_error,
        .message = "The Windows hotkey message loop stopped unexpectedly (error " +
                   std::to_string(system_error) + "). Restart Naddle to restore hotkeys.",
    });
  }

  void handle_hotkey(const WPARAM parameter) {
    const std::size_t registration_id = parameter;
    if (registration_id < static_cast<std::size_t>(kFirstRegistrationId)) {
      return;
    }
    const std::size_t binding_index =
        registration_id - static_cast<std::size_t>(kFirstRegistrationId);
    if (binding_index >= options_.bindings.size()) {
      return;
    }

    const ReplayHotkeyBinding& binding = options_.bindings[binding_index];
    const auto timestamp = std::chrono::duration_cast<std::chrono::nanoseconds>(
                               std::chrono::steady_clock::now().time_since_epoch())
                               .count();
    {
      std::scoped_lock queue_lock(queue_mutex_);
      ++received_;
      if (events_.size() == queue_capacity_) {
        events_.pop_front();
        ++dropped_;
      }
      events_.push_back(ReplayHotkeyEvent{
          .action_id = binding.action_id,
          .chord = binding.chord,
          .action = binding.action,
          .replay_duration = binding.replay_duration,
          .monotonic_timestamp_nanoseconds = timestamp,
      });
    }
    queue_changed_.notify_one();
  }

  [[nodiscard]] std::optional<ReplayHotkeyEvent> pop_locked() {
    if (events_.empty()) {
      return std::nullopt;
    }
    ReplayHotkeyEvent event = events_.front();
    events_.pop_front();
    return event;
  }

  HotkeyManagerOptions options_;
  std::size_t queue_capacity_{};

  mutable std::mutex state_mutex_;
  std::condition_variable state_changed_;
  std::jthread worker_;
  std::atomic_bool running_{};
  bool startup_complete_{};
  bool startup_succeeded_{};
  DWORD thread_id_{};
  std::vector<HotkeyRegistrationError> errors_;

  mutable std::mutex queue_mutex_;
  std::condition_variable queue_changed_;
  std::deque<ReplayHotkeyEvent> events_;
  std::uint64_t received_{};
  std::uint64_t dropped_{};
};

HotkeyManager::HotkeyManager(HotkeyManagerOptions options)
    : impl_(std::make_unique<Impl>(std::move(options))) {}

HotkeyManager::~HotkeyManager() = default;

bool HotkeyManager::start() {
  return impl_->start();
}

void HotkeyManager::stop() noexcept {
  impl_->stop();
}

std::optional<ReplayHotkeyEvent> HotkeyManager::try_pop() {
  return impl_->try_pop();
}

std::optional<ReplayHotkeyEvent> HotkeyManager::wait_pop(const std::chrono::milliseconds timeout) {
  return impl_->wait_pop(timeout);
}

HotkeyManagerStats HotkeyManager::stats() const {
  return impl_->stats();
}

std::vector<HotkeyRegistrationError> HotkeyManager::errors() const {
  return impl_->errors();
}

}  // namespace naddle::input
