#include <array>
#include <cstdint>
#include <naddle/input/hotkey.hpp>
#include <sstream>
#include <string>
#include <unordered_set>

namespace naddle::input {
namespace {

constexpr std::uint8_t kSupportedModifierMask = static_cast<std::uint8_t>(HotkeyModifier::alt) |
                                                static_cast<std::uint8_t>(HotkeyModifier::control) |
                                                static_cast<std::uint8_t>(HotkeyModifier::shift) |
                                                static_cast<std::uint8_t>(HotkeyModifier::windows);
constexpr std::size_t kMaximumBindings = 128;
constexpr std::chrono::seconds kMinimumReplayDuration{1};
constexpr std::chrono::hours kMaximumReplayDuration{6};

[[nodiscard]] constexpr std::uint16_t key_value(const HotkeyKey key) noexcept {
  return static_cast<std::uint16_t>(key);
}

[[nodiscard]] std::uint32_t chord_identity(const HotkeyChord chord) noexcept {
  return (static_cast<std::uint32_t>(static_cast<std::uint8_t>(chord.modifiers)) << 16U) |
         key_value(chord.key);
}

void append_modifier(std::ostringstream& output, bool& needs_separator,
                     const std::string_view name) {
  if (needs_separator) {
    output << '+';
  }
  output << name;
  needs_separator = true;
}

}  // namespace

bool is_function_key(const HotkeyKey key) noexcept {
  return key_value(key) >= key_value(HotkeyKey::f1) && key_value(key) <= key_value(HotkeyKey::f24);
}

bool is_supported_key(const HotkeyKey key) noexcept {
  const std::uint16_t value = key_value(key);
  if ((value >= key_value(HotkeyKey::digit0) && value <= key_value(HotkeyKey::digit9)) ||
      (value >= key_value(HotkeyKey::a) && value <= key_value(HotkeyKey::z)) ||
      is_function_key(key)) {
    return true;
  }

  switch (key) {
    case HotkeyKey::print_screen:
    case HotkeyKey::scroll_lock:
    case HotkeyKey::pause:
    case HotkeyKey::insert:
    case HotkeyKey::home:
    case HotkeyKey::end:
    case HotkeyKey::page_up:
    case HotkeyKey::page_down:
      return true;
    default:
      return false;
  }
}

std::string_view key_name(const HotkeyKey key) noexcept {
  constexpr std::array<std::string_view, 24> function_names = {
      "F1",  "F2",  "F3",  "F4",  "F5",  "F6",  "F7",  "F8",  "F9",  "F10", "F11", "F12",
      "F13", "F14", "F15", "F16", "F17", "F18", "F19", "F20", "F21", "F22", "F23", "F24",
  };
  if (is_function_key(key)) {
    return function_names[key_value(key) - key_value(HotkeyKey::f1)];
  }

  constexpr std::array<std::string_view, 10> digit_names = {"0", "1", "2", "3", "4",
                                                            "5", "6", "7", "8", "9"};
  const std::uint16_t value = key_value(key);
  if (value >= key_value(HotkeyKey::digit0) && value <= key_value(HotkeyKey::digit9)) {
    return digit_names[value - key_value(HotkeyKey::digit0)];
  }

  constexpr std::array<std::string_view, 26> letter_names = {
      "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M",
      "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z",
  };
  if (value >= key_value(HotkeyKey::a) && value <= key_value(HotkeyKey::z)) {
    return letter_names[value - key_value(HotkeyKey::a)];
  }

  switch (key) {
    case HotkeyKey::print_screen:
      return "Print Screen";
    case HotkeyKey::scroll_lock:
      return "Scroll Lock";
    case HotkeyKey::pause:
      return "Pause";
    case HotkeyKey::insert:
      return "Insert";
    case HotkeyKey::home:
      return "Home";
    case HotkeyKey::end:
      return "End";
    case HotkeyKey::page_up:
      return "Page Up";
    case HotkeyKey::page_down:
      return "Page Down";
    default:
      return "Unknown";
  }
}

std::string format_hotkey(const HotkeyChord chord) {
  std::ostringstream output;
  bool needs_separator = false;
  if (has_modifier(chord.modifiers, HotkeyModifier::control)) {
    append_modifier(output, needs_separator, "Ctrl");
  }
  if (has_modifier(chord.modifiers, HotkeyModifier::alt)) {
    append_modifier(output, needs_separator, "Alt");
  }
  if (has_modifier(chord.modifiers, HotkeyModifier::shift)) {
    append_modifier(output, needs_separator, "Shift");
  }
  if (has_modifier(chord.modifiers, HotkeyModifier::windows)) {
    append_modifier(output, needs_separator, "Win");
  }
  append_modifier(output, needs_separator, key_name(chord.key));
  return output.str();
}

std::vector<HotkeyValidationIssue> validate_replay_hotkeys(
    const std::span<const ReplayHotkeyBinding> bindings) {
  std::vector<HotkeyValidationIssue> issues;
  if (bindings.empty()) {
    issues.push_back(HotkeyValidationIssue{
        .binding_index = 0,
        .code = HotkeyValidationCode::no_bindings,
        .message = "Configure at least one global replay hotkey.",
    });
  }
  if (bindings.size() > kMaximumBindings) {
    issues.push_back(HotkeyValidationIssue{
        .binding_index = 0,
        .code = HotkeyValidationCode::too_many_bindings,
        .message = "At most 128 global replay hotkeys can be configured.",
    });
  }

  std::unordered_set<std::uint32_t> action_ids;
  std::unordered_set<std::uint32_t> chords;
  for (std::size_t index = 0; index < bindings.size(); ++index) {
    const ReplayHotkeyBinding& binding = bindings[index];
    if (binding.action_id == 0) {
      issues.push_back({index, HotkeyValidationCode::invalid_action_id,
                        "Replay hotkey action IDs must be non-zero."});
    } else if (!action_ids.insert(binding.action_id).second) {
      issues.push_back({index, HotkeyValidationCode::duplicate_action_id,
                        "Replay hotkey action IDs must be unique."});
    }

    if (!is_supported_key(binding.chord.key)) {
      issues.push_back({index, HotkeyValidationCode::invalid_key,
                        "Choose a supported letter, number, function, or navigation key."});
    }

    const std::uint8_t modifiers = static_cast<std::uint8_t>(binding.chord.modifiers);
    if ((modifiers & static_cast<std::uint8_t>(~kSupportedModifierMask)) != 0) {
      issues.push_back({index, HotkeyValidationCode::unsupported_modifiers,
                        "The shortcut contains an unsupported modifier."});
    }

    if (binding.chord.modifiers == HotkeyModifier::none && !is_function_key(binding.chord.key)) {
      issues.push_back({index, HotkeyValidationCode::unsafe_unmodified_key,
                        "Letters, numbers, and navigation keys require at least one modifier."});
    }

    // Microsoft reserves F12 for debuggers and RegisterHotKey must never claim it.
    if (binding.chord.key == HotkeyKey::f12) {
      issues.push_back({index, HotkeyValidationCode::reserved_key,
                        "F12 is reserved by Windows; choose another shortcut."});
    }

    switch (binding.action) {
      case HotkeyAction::save_replay:
        if (binding.replay_duration < kMinimumReplayDuration ||
            binding.replay_duration > kMaximumReplayDuration) {
          issues.push_back({index, HotkeyValidationCode::invalid_duration,
                            "Replay duration must be between 1 second and 6 hours."});
        }
        break;
      case HotkeyAction::add_marker:
        if (binding.replay_duration != std::chrono::seconds::zero()) {
          issues.push_back({index, HotkeyValidationCode::invalid_duration,
                            "Marker hotkeys must have zero replay duration."});
        }
        break;
      default:
        issues.push_back({index, HotkeyValidationCode::invalid_action,
                          "Choose a supported hotkey action."});
        break;
    }

    if (!chords.insert(chord_identity(binding.chord)).second) {
      issues.push_back({index, HotkeyValidationCode::duplicate_chord,
                        "Each replay action must use a different shortcut."});
    }
  }
  return issues;
}

std::vector<ReplayHotkeyBinding> default_replay_hotkeys() {
  constexpr HotkeyModifier modifiers = HotkeyModifier::control | HotkeyModifier::shift;
  return {
      {.action_id = 1,
       .chord = {.key = HotkeyKey::f8, .modifiers = modifiers},
       .replay_duration = std::chrono::seconds(30)},
      {.action_id = 2,
       .chord = {.key = HotkeyKey::f9, .modifiers = modifiers},
       .replay_duration = std::chrono::seconds(60)},
      {.action_id = 3,
       .chord = {.key = HotkeyKey::f10, .modifiers = modifiers},
       .replay_duration = std::chrono::seconds(120)},
  };
}

}  // namespace naddle::input
