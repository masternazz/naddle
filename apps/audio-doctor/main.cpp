#include <Windows.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <naddle/audio/capture.hpp>
#include <naddle/audio/endpoints.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

namespace {

std::atomic_bool stop_requested{};

BOOL WINAPI handle_console_signal(const DWORD signal) {
  if (signal == CTRL_C_EVENT || signal == CTRL_BREAK_EVENT || signal == CTRL_CLOSE_EVENT) {
    stop_requested.store(true, std::memory_order_relaxed);
    return TRUE;
  }
  return FALSE;
}

struct Options {
  std::optional<naddle::audio::DiagnosticCaptureMode> capture_mode;
  std::optional<std::string> endpoint_id;
  std::chrono::seconds duration{10};
  bool watch{};
};

void print_usage() {
  std::cout << "Usage: naddle_audio_doctor [options]\n"
               "  --capture loopback|microphone  Discard samples while reporting timing\n"
               "  --endpoint ID                 Capture a particular stable endpoint ID\n"
               "  --seconds N                   Diagnostic duration (default: 10)\n"
               "  --watch                       Print endpoint snapshots until Ctrl+C\n"
               "  --help                        Show this help\n";
}

[[nodiscard]] std::optional<Options> parse_options(const int argc, char** argv) {
  Options options;
  for (int index = 1; index < argc; ++index) {
    const std::string_view argument = argv[index];
    if (argument == "--help") {
      print_usage();
      return std::nullopt;
    }
    if (argument == "--watch") {
      options.watch = true;
      continue;
    }
    if (argument == "--capture" && index + 1 < argc) {
      const std::string_view mode = argv[++index];
      if (mode == "loopback") {
        options.capture_mode = naddle::audio::DiagnosticCaptureMode::render_loopback;
      } else if (mode == "microphone" || mode == "mic") {
        options.capture_mode = naddle::audio::DiagnosticCaptureMode::microphone;
      } else {
        std::cerr << "Unknown capture mode: " << mode << '\n';
        return std::nullopt;
      }
      continue;
    }
    if (argument == "--endpoint" && index + 1 < argc) {
      options.endpoint_id = argv[++index];
      continue;
    }
    if (argument == "--seconds" && index + 1 < argc) {
      try {
        const int seconds = std::stoi(argv[++index]);
        if (seconds <= 0) {
          throw std::out_of_range("non-positive duration");
        }
        options.duration = std::chrono::seconds(seconds);
      } catch (const std::exception&) {
        std::cerr << "--seconds requires a positive whole number.\n";
        return std::nullopt;
      }
      continue;
    }
    std::cerr << "Unknown or incomplete option: " << argument << '\n';
    print_usage();
    return std::nullopt;
  }
  return options;
}

void print_snapshot(const naddle::audio::EndpointSnapshot& snapshot) {
  std::cout << "Audio endpoint snapshot " << snapshot.revision << " (" << snapshot.endpoints.size()
            << " devices)\n";
  for (const auto& endpoint : snapshot.endpoints) {
    std::cout << "\n  " << endpoint.name << '\n'
              << "    Direction: " << naddle::audio::to_string(endpoint.direction) << '\n'
              << "    State: " << naddle::audio::to_string(endpoint.state) << '\n'
              << "    ID: " << endpoint.id << '\n';
    if (!endpoint.default_roles.empty()) {
      std::cout << "    Default roles:";
      for (const auto role : endpoint.default_roles) {
        std::cout << ' ' << naddle::audio::to_string(role);
      }
      std::cout << '\n';
    }
    if (endpoint.mix_format) {
      const auto& format = *endpoint.mix_format;
      std::cout << "    Mix format: " << format.sample_rate << " Hz, " << format.channel_count
                << " channels, " << format.bits_per_sample << "-bit "
                << naddle::audio::to_string(format.encoding) << '\n';
    }
  }
  for (const auto& warning : snapshot.warnings) {
    std::cout << "\n  Warning: " << warning << '\n';
  }
  std::cout << std::flush;
}

void print_statistics(const naddle::audio::DiagnosticCaptureStatistics& statistics) {
  const auto milliseconds = [](const std::chrono::nanoseconds value) {
    return std::chrono::duration<double, std::milli>(value).count();
  };
  std::cout << "  packets=" << statistics.timing.packet_count
            << " frames=" << statistics.timing.frame_count
            << " gaps=" << statistics.timing.discontinuity_count
            << " timestamp-errors=" << statistics.timing.timestamp_error_count
            << " drift=" << std::fixed << std::setprecision(3)
            << milliseconds(statistics.timing.drift) << " ms\n";
}

int run_capture(const Options& options) {
  naddle::audio::DiagnosticCaptureSession session(naddle::audio::DiagnosticCaptureConfig{
      .mode = *options.capture_mode,
      .endpoint_id = options.endpoint_id,
  });
  const auto started = session.start();
  if (!started.started) {
    std::cerr << "Capture did not start: " << started.error << '\n';
    return EXIT_FAILURE;
  }

  std::cout << "\nDiagnostic capture started: " << started.mix_format.sample_rate << " Hz, "
            << started.mix_format.channel_count << " channels. Raw audio is discarded.\n";
  const auto deadline = std::chrono::steady_clock::now() + options.duration;
  auto next_report = std::chrono::steady_clock::now();
  while (!stop_requested.load(std::memory_order_relaxed) && session.running() &&
         std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (std::chrono::steady_clock::now() >= next_report) {
      print_statistics(session.statistics());
      next_report += std::chrono::seconds(1);
    }
  }
  session.stop();
  const auto final_statistics = session.statistics();
  std::cout << "Final statistics:\n";
  print_statistics(final_statistics);
  if (!final_statistics.last_error.empty()) {
    std::cerr << "Capture warning: " << final_statistics.last_error << '\n';
  }
  return final_statistics.device_invalidated ? EXIT_FAILURE : EXIT_SUCCESS;
}

int run_watcher() {
  naddle::audio::EndpointWatcher watcher([](const auto& snapshot) { print_snapshot(snapshot); });
  if (!watcher.start()) {
    std::cerr << "Endpoint watcher did not start: " << watcher.last_error() << '\n';
    return EXIT_FAILURE;
  }
  std::cout << "\nWatching audio devices. Press Ctrl+C to stop.\n";
  while (!stop_requested.load(std::memory_order_relaxed)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  watcher.stop();
  return EXIT_SUCCESS;
}

}  // namespace

int main(const int argc, char** argv) {
  const auto options = parse_options(argc, argv);
  if (!options) {
    return argc > 1 && std::string_view(argv[1]) == "--help" ? EXIT_SUCCESS : EXIT_FAILURE;
  }

  SetConsoleCtrlHandler(handle_console_signal, TRUE);
  print_snapshot(naddle::audio::EndpointEnumerator{}.enumerate());
  if (options->watch) {
    return run_watcher();
  }
  if (options->capture_mode) {
    return run_capture(*options);
  }
  return EXIT_SUCCESS;
}
