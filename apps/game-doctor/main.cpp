#include <chrono>
#include <cstdlib>
#include <iostream>
#include <naddle/game/foreground.hpp>
#include <naddle/game/foreground_watcher.hpp>

int main() {
  using namespace std::chrono_literals;

  std::cout << "Naddle foreground game-detection diagnostic\n"
            << "No window titles, key input, or focus history are collected.\n\n";
  const naddle::game::ForegroundInspection current = naddle::game::inspect_foreground_application();
  if (current.application.has_value()) {
    std::cout << "Current executable: " << current.application->executable_filename << '\n'
              << "Fullscreen: " << (current.application->fullscreen ? "yes" : "no") << '\n';
  } else {
    std::cout << "Current foreground ignored: " << naddle::game::to_string(current.ignore_reason)
              << '\n';
  }

  naddle::game::ForegroundWatcher watcher({
      .poll_interval = 200ms,
      .debounce_interval = 150ms,
      .event_queue_capacity = 8,
  });
  if (!watcher.start()) {
    std::cerr << "Watcher failed to start.\n";
    for (const std::string& error : watcher.errors()) {
      std::cerr << "  - " << error << '\n';
    }
    return EXIT_FAILURE;
  }

  std::cout << "Watching stable foreground applications for two seconds...\n";
  const auto deadline = std::chrono::steady_clock::now() + 2s;
  while (std::chrono::steady_clock::now() < deadline) {
    const auto event = watcher.wait_pop(100ms);
    if (event.has_value()) {
      std::cout << "  stable application: " << event->application.executable_filename
                << (event->application.fullscreen ? " (fullscreen)" : "") << '\n';
    }
  }
  watcher.stop();
  watcher.stop();
  const naddle::game::ForegroundWatcherStats stats = watcher.stats();
  std::cout << "Observations: " << stats.observations << ", emitted: " << stats.emitted
            << ", dropped: " << stats.dropped << '\n';
  for (const std::string& warning : watcher.errors()) {
    std::cout << "Warning: " << warning << '\n';
  }
  return EXIT_SUCCESS;
}
