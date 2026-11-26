#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace naddle::input {

enum class HotkeyKey : std::uint16_t {
  unknown = 0,
  digit0 = '0',
  digit1 = '1',
  digit2 = '2',
  digit3 = '3',
  digit4 = '4',
  digit5 = '5',
  digit6 = '6',
  digit7 = '7',
  digit8 = '8',
  digit9 = '9',
  a = 'A',
  b = 'B',
  c = 'C',
  d = 'D',
  e = 'E',
  f = 'F',
  g = 'G',
  h = 'H',
  i = 'I',
  j = 'J',
  k = 'K',
  l = 'L',
  m = 'M',
  n = 'N',
  o = 'O',
  p = 'P',
  q = 'Q',
  r = 'R',
  s = 'S',
  t = 'T',
  u = 'U',
  v = 'V',
  w = 'W',
  x = 'X',
  y = 'Y',
  z = 'Z',
  f1 = 0x0101,
  f2,
  f3,
  f4,
  f5,
  f6,
  f7,
  f8,
  f9,
  f10,
  f11,
  f12,
  f13,
  f14,
  f15,
  f16,
  f17,
  f18,
  f19,
  f20,
  f21,
  f22,
  f23,
  f24,
  print_screen = 0x0201,
  scroll_lock,
  pause,
  insert,
  home,
  end,
  page_up,
  page_down,
};

enum class HotkeyModifier : std::uint8_t {
  none = 0,
  alt = 1U << 0U,
  control = 1U << 1U,
  shift = 1U << 2U,
  windows = 1U << 3U,
};

[[nodiscard]] constexpr HotkeyModifier operator|(const HotkeyModifier left,
                                                 const HotkeyModifier right) noexcept {
  return static_cast<HotkeyModifier>(static_cast<std::uint8_t>(left) |
                                     static_cast<std::uint8_t>(right));
}

[[nodiscard]] constexpr HotkeyModifier operator&(const HotkeyModifier left,
                                                 const HotkeyModifier right) noexcept {
  return static_cast<HotkeyModifier>(static_cast<std::uint8_t>(left) &
                                     static_cast<std::uint8_t>(right));
}

constexpr HotkeyModifier& operator|=(HotkeyModifier& left, const HotkeyModifier right) noexcept {
  left = left | right;
  return left;
}

[[nodiscard]] constexpr bool has_modifier(const HotkeyModifier value,
                                          const HotkeyModifier modifier) noexcept {
  return (value & modifier) != HotkeyModifier::none;
}

struct HotkeyChord {
  HotkeyKey key{HotkeyKey::unknown};
  HotkeyModifier modifiers{HotkeyModifier::none};

  [[nodiscard]] constexpr bool operator==(const HotkeyChord&) const noexcept = default;
};

enum class HotkeyAction : std::uint8_t { save_replay, add_marker };

struct ReplayHotkeyBinding {
  std::uint32_t action_id{};
  HotkeyChord chord;
  HotkeyAction action{HotkeyAction::save_replay};
  std::chrono::seconds replay_duration{};
};

enum class HotkeyValidationCode : std::uint8_t {
  no_bindings,
  invalid_action_id,
  duplicate_action_id,
  invalid_key,
  unsupported_modifiers,
  unsafe_unmodified_key,
  reserved_key,
  invalid_duration,
  invalid_action,
  duplicate_chord,
  too_many_bindings,
};

struct HotkeyValidationIssue {
  std::size_t binding_index{};
  HotkeyValidationCode code{HotkeyValidationCode::invalid_key};
  std::string message;
};

[[nodiscard]] bool is_supported_key(HotkeyKey key) noexcept;
[[nodiscard]] bool is_function_key(HotkeyKey key) noexcept;
[[nodiscard]] std::string_view key_name(HotkeyKey key) noexcept;
[[nodiscard]] std::string format_hotkey(HotkeyChord chord);
[[nodiscard]] std::vector<HotkeyValidationIssue> validate_replay_hotkeys(
    std::span<const ReplayHotkeyBinding> bindings);
[[nodiscard]] std::vector<ReplayHotkeyBinding> default_replay_hotkeys();

}  // namespace naddle::input
