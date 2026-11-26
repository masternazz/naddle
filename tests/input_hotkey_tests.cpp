#include <chrono>
#include <cstdlib>
#include <iostream>
#include <naddle/input/hotkey.hpp>
#include <span>
#include <string_view>
#include <vector>

namespace {

int failures = 0;

void expect(const bool condition, const std::string_view name) {
  if (!condition) {
    std::cerr << "FAILED: " << name << '\n';
    ++failures;
  }
}

void expect_equal(const std::string_view actual, const std::string_view expected,
                  const std::string_view name) {
  if (actual != expected) {
    std::cerr << "FAILED: " << name << "\n  expected: " << expected << "\n  actual:   " << actual
              << '\n';
    ++failures;
  }
}

[[nodiscard]] bool contains_code(const std::vector<naddle::input::HotkeyValidationIssue>& issues,
                                 const naddle::input::HotkeyValidationCode code) {
  for (const naddle::input::HotkeyValidationIssue& issue : issues) {
    if (issue.code == code) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] naddle::input::ReplayHotkeyBinding valid_binding() {
  using naddle::input::HotkeyKey;
  using naddle::input::HotkeyModifier;
  return {
      .action_id = 42,
      .chord = {.key = HotkeyKey::f8, .modifiers = HotkeyModifier::control | HotkeyModifier::shift},
      .replay_duration = std::chrono::seconds(30),
  };
}

}  // namespace

int main() {
  using naddle::input::HotkeyKey;
  using naddle::input::HotkeyModifier;
  using naddle::input::HotkeyValidationCode;

  const auto defaults = naddle::input::default_replay_hotkeys();
  expect(defaults.size() == 3, "three default replay durations");
  expect(defaults[0].replay_duration == std::chrono::seconds(30), "30-second default");
  expect(defaults[1].replay_duration == std::chrono::seconds(60), "60-second default");
  expect(defaults[2].replay_duration == std::chrono::seconds(120), "120-second default");
  expect(naddle::input::validate_replay_hotkeys(defaults).empty(), "defaults validate");
  expect(defaults[0].action == naddle::input::HotkeyAction::save_replay,
         "existing defaults remain save actions");

  naddle::input::ReplayHotkeyBinding marker{
      .action_id = 7,
      .chord = {.key = HotkeyKey::f8},
      .action = naddle::input::HotkeyAction::add_marker,
  };
  expect(naddle::input::validate_replay_hotkeys(std::span(&marker, 1)).empty(),
         "marker hotkey validates with zero duration");
  for (const auto duration : {std::chrono::seconds(-1), std::chrono::seconds(1)}) {
    marker.replay_duration = duration;
    expect(contains_code(naddle::input::validate_replay_hotkeys(std::span(&marker, 1)),
                         HotkeyValidationCode::invalid_duration),
           "marker rejects nonzero duration");
  }
  marker.action = static_cast<naddle::input::HotkeyAction>(99);
  expect(contains_code(naddle::input::validate_replay_hotkeys(std::span(&marker, 1)),
                       HotkeyValidationCode::invalid_action),
         "unknown binding action rejected");

  expect(
      contains_code(naddle::input::validate_replay_hotkeys({}), HotkeyValidationCode::no_bindings),
      "empty bindings rejected");

  const naddle::input::HotkeyChord formatted_chord{
      .key = HotkeyKey::f9,
      .modifiers = HotkeyModifier::alt | HotkeyModifier::control | HotkeyModifier::shift |
                   HotkeyModifier::windows,
  };
  expect_equal(naddle::input::format_hotkey(formatted_chord), "Ctrl+Alt+Shift+Win+F9",
               "stable shortcut formatting");
  expect_equal(naddle::input::key_name(HotkeyKey::print_screen), "Print Screen",
               "special key name");

  auto binding = valid_binding();
  binding.chord = {.key = HotkeyKey::a, .modifiers = HotkeyModifier::none};
  auto issues = naddle::input::validate_replay_hotkeys(std::span(&binding, 1));
  expect(contains_code(issues, HotkeyValidationCode::unsafe_unmodified_key),
         "unmodified letter rejected");

  binding = valid_binding();
  binding.chord.key = HotkeyKey::f12;
  issues = naddle::input::validate_replay_hotkeys(std::span(&binding, 1));
  expect(contains_code(issues, HotkeyValidationCode::reserved_key), "reserved F12 rejected");

  binding = valid_binding();
  binding.replay_duration = std::chrono::seconds::zero();
  issues = naddle::input::validate_replay_hotkeys(std::span(&binding, 1));
  expect(contains_code(issues, HotkeyValidationCode::invalid_duration), "zero duration rejected");

  binding = valid_binding();
  binding.chord.modifiers = static_cast<HotkeyModifier>(0x80);
  issues = naddle::input::validate_replay_hotkeys(std::span(&binding, 1));
  expect(contains_code(issues, HotkeyValidationCode::unsupported_modifiers),
         "unknown modifier rejected");

  std::vector duplicate_id = {valid_binding(), valid_binding()};
  duplicate_id[1].chord.key = HotkeyKey::f9;
  issues = naddle::input::validate_replay_hotkeys(duplicate_id);
  expect(contains_code(issues, HotkeyValidationCode::duplicate_action_id),
         "duplicate action ID rejected");

  std::vector duplicate_chord = {valid_binding(), valid_binding()};
  duplicate_chord[1].action_id = 43;
  issues = naddle::input::validate_replay_hotkeys(duplicate_chord);
  expect(contains_code(issues, HotkeyValidationCode::duplicate_chord),
         "duplicate shortcut rejected");

  binding = valid_binding();
  binding.chord = {.key = HotkeyKey::f8, .modifiers = HotkeyModifier::none};
  expect(naddle::input::validate_replay_hotkeys(std::span(&binding, 1)).empty(),
         "unmodified function key allowed");

  if (failures == 0) {
    std::cout << "All Naddle input hotkey tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " input hotkey test(s) failed.\n";
  return EXIT_FAILURE;
}
