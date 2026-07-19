#include <charconv>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <naddle/input/hotkey.hpp>
#include <naddle/input/hotkey_manager.hpp>
#include <string_view>

namespace {

[[nodiscard]] int diagnostic_seconds(const int argument_count, const char* const* arguments) {
  if (argument_count < 2) {
    return 10;
  }
  const std::string_view text(arguments[1]);
  int value = 0;
  const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
  return result.ec == std::errc{} && result.ptr == text.data() + text.size() && value >= 1 &&
                 value <= 60
             ? value
             : 10;
}

}  // namespace

int main(const int argument_count, const char* const* arguments) {
  using namespace std::chrono_literals;

  const auto bindings = naddle::input::default_replay_hotkeys();
  std::cout << "Naddle global replay hotkey diagnostic\n"
            << "Only the shortcuts below are registered; this does not log other keys.\n\n";
  for (const naddle::input::ReplayHotkeyBinding& binding : bindings) {
    std::cout << "  " << naddle::input::format_hotkey(binding.chord) << " -> save previous "
              << binding.replay_duration.count() << " seconds\n";
  }

  naddle::input::HotkeyManager manager({
      .bindings = bindings,
      .event_queue_capacity = 8,
  });
  if (!manager.start()) {
    std::cerr << "\nGlobal hotkey registration failed:\n";
    for (const naddle::input::HotkeyRegistrationError& error : manager.errors()) {
      std::cerr << "  - " << error.message << '\n';
    }
    return EXIT_FAILURE;
  }

  const int seconds = diagnostic_seconds(argument_count, arguments);
  std::cout << "\nPress any registered shortcut during the next " << seconds << " seconds.\n";
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  while (std::chrono::steady_clock::now() < deadline) {
    const auto event = manager.wait_pop(100ms);
    if (event.has_value()) {
      std::cout << "received " << naddle::input::format_hotkey(event->chord) << ": request "
                << event->replay_duration.count() << "-second replay\n";
    }
  }

  manager.stop();
  manager.stop();  // Exercise the public idempotent-stop guarantee.
  const naddle::input::HotkeyManagerStats stats = manager.stats();
  std::cout << "\nReceived " << stats.received << " replay request(s); dropped " << stats.dropped
            << ".\n";
  return EXIT_SUCCESS;
}
