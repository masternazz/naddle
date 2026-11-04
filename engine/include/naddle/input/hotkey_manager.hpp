#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <naddle/input/hotkey.hpp>
#include <optional>
#include <string>
#include <vector>

namespace naddle::input {

enum class HotkeyRegistrationErrorCode : std::uint8_t {
  invalid_binding,
  already_in_use,
  system_error,
};

struct HotkeyRegistrationError {
  std::size_t binding_index{};
  std::uint32_t action_id{};
  HotkeyChord chord;
  HotkeyRegistrationErrorCode code{HotkeyRegistrationErrorCode::system_error};
  std::uint32_t system_error{};
  std::string message;
};

struct ReplayHotkeyEvent {
  std::uint32_t action_id{};
  HotkeyChord chord;
  HotkeyAction action{HotkeyAction::save_replay};
  std::chrono::seconds replay_duration{};
  std::int64_t monotonic_timestamp_nanoseconds{};
};

struct HotkeyManagerStats {
  std::uint64_t received{};
  std::uint64_t dropped{};
  std::size_t queued{};
  bool running{};
};

struct HotkeyManagerOptions {
  std::vector<ReplayHotkeyBinding> bindings;
  std::size_t event_queue_capacity{32};
};

// Registers only the configured chords with RegisterHotKey on a dedicated message thread. It
// never installs a keyboard hook and therefore cannot observe arbitrary key presses.
class HotkeyManager final {
 public:
  explicit HotkeyManager(HotkeyManagerOptions options);
  ~HotkeyManager();

  HotkeyManager(const HotkeyManager&) = delete;
  HotkeyManager& operator=(const HotkeyManager&) = delete;
  HotkeyManager(HotkeyManager&&) = delete;
  HotkeyManager& operator=(HotkeyManager&&) = delete;

  [[nodiscard]] bool start();
  void stop() noexcept;

  [[nodiscard]] std::optional<ReplayHotkeyEvent> try_pop();
  [[nodiscard]] std::optional<ReplayHotkeyEvent> wait_pop(std::chrono::milliseconds timeout);
  [[nodiscard]] HotkeyManagerStats stats() const;
  [[nodiscard]] std::vector<HotkeyRegistrationError> errors() const;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace naddle::input
