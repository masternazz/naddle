#include <chrono>
#include <cstdlib>
#include <iostream>
#include <naddle/capture/detail/source_rules.hpp>
#include <naddle/capture/frame_probe.hpp>
#include <naddle/capture/source_enumerator.hpp>
#include <string_view>

namespace {

void print_warnings(const std::vector<std::string>& warnings) {
  for (const std::string& warning : warnings) {
    std::cerr << "warning: " << warning << '\n';
  }
}

}  // namespace

int main(const int argument_count, const char* const* arguments) {
  const naddle::capture::DisplayEnumeration displays = naddle::capture::enumerate_displays();
  const naddle::capture::WindowEnumeration windows = naddle::capture::enumerate_windows();

  std::cout << "Naddle capture source diagnostic\n\nDisplays (" << displays.sources.size()
            << "):\n";
  for (const naddle::capture::DisplaySource& display : displays.sources) {
    std::cout << "  " << naddle::capture::detail::make_display_label(display) << '\n'
              << "    id: " << display.id << '\n'
              << "    device: " << display.device_name << '\n'
              << "    adapter: " << display.adapter_name << '\n'
              << "    primary: " << (display.primary ? "yes" : "no") << '\n';
  }
  print_warnings(displays.warnings);

  std::cout << "\nEligible windows (" << windows.sources.size() << "):\n";
  for (const naddle::capture::WindowSource& window : windows.sources) {
    std::cout << "  " << naddle::capture::detail::make_window_label(window) << '\n'
              << "    id: " << window.id << '\n'
              << "    bounds: " << window.bounds.left << ',' << window.bounds.top << " - "
              << window.bounds.right << ',' << window.bounds.bottom << '\n'
              << "    minimized: " << (window.minimized ? "yes" : "no") << '\n';
  }
  print_warnings(windows.warnings);

  if (argument_count > 1 && std::string_view(arguments[1]) == "--probe-first-display") {
    if (displays.sources.empty()) {
      std::cerr << "\nFrame probe skipped: no active display.\n";
      return EXIT_FAILURE;
    }

    std::cout << "\nProbing the first display with Windows Graphics Capture...\n";
    naddle::capture::FrameProbe probe({
        .target = naddle::capture::capture_target(displays.sources.front()),
        .queue_capacity = 3,
        .capture_cursor = false,
    });
    if (!probe.start()) {
      std::cerr << "Frame probe failed: " << probe.last_error() << '\n';
      return EXIT_FAILURE;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
      const auto sample = probe.wait_pop(std::chrono::milliseconds(100));
      if (sample.has_value() && sample->sequence == 1) {
        std::cout << "  first frame: " << sample->width << 'x' << sample->height << '\n';
      }
    }
    probe.stop();
    const naddle::capture::FrameProbeStats stats = probe.stats();
    std::cout << "  received: " << stats.received << "  dropped: " << stats.dropped << '\n';
    if (stats.received == 0) {
      std::cerr << "Frame probe failed: no frames arrived.\n";
      return EXIT_FAILURE;
    }
  }

  return displays.sources.empty() ? EXIT_FAILURE : EXIT_SUCCESS;
}
