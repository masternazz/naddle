#include <Windows.h>
#include <mmsystem.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <naddle/audio/process_capture.hpp>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using namespace std::chrono_literals;

std::atomic_bool stop_requested{};

BOOL WINAPI handle_console_signal(const DWORD signal) {
  if (signal == CTRL_C_EVENT || signal == CTRL_BREAK_EVENT || signal == CTRL_CLOSE_EVENT) {
    stop_requested.store(true, std::memory_order_relaxed);
    return TRUE;
  }
  return FALSE;
}

struct Options {
  std::vector<std::uint32_t> process_ids;
  std::chrono::seconds duration{5};
  bool exclude{};
  bool remaining{};
  bool self_test{};
};

void print_usage() {
  std::cout
      << "Usage: naddle-process-audio-doctor [options]\n"
         "  --pid N       Capture a process tree; repeat for multiple isolated tracks\n"
         "  --exclude     Capture everything except the specified process tree (one PID only)\n"
         "  --remaining   Also capture a complementary remaining-system track\n"
         "  --seconds N   Diagnostic duration (default: 5)\n"
         "  --help        Show this help\n\n"
         "With no --pid, the doctor captures itself and plays a Windows sound alias as a live "
         "probe. Captured audio samples are always discarded.\n";
}

[[nodiscard]] std::optional<std::uint32_t> parse_positive_u32(const std::string_view input) {
  try {
    std::size_t consumed = 0;
    const unsigned long value = std::stoul(std::string(input), &consumed, 10);
    if (consumed != input.size() || value == 0 ||
        value > std::numeric_limits<std::uint32_t>::max()) {
      return std::nullopt;
    }
    return static_cast<std::uint32_t>(value);
  } catch (const std::exception&) {
    return std::nullopt;
  }
}

[[nodiscard]] std::optional<Options> parse_options(const int argc, char** argv) {
  Options options;
  for (int index = 1; index < argc; ++index) {
    const std::string_view argument = argv[index];
    if (argument == "--help") {
      print_usage();
      return std::nullopt;
    }
    if (argument == "--exclude") {
      options.exclude = true;
      continue;
    }
    if (argument == "--remaining") {
      options.remaining = true;
      continue;
    }
    if ((argument == "--pid" || argument == "--seconds") && index + 1 >= argc) {
      std::cerr << argument << " requires a value.\n";
      return std::nullopt;
    }
    if (argument == "--pid") {
      const auto process_id = parse_positive_u32(argv[++index]);
      if (!process_id) {
        std::cerr << "--pid requires an integer from 1 through 4294967295.\n";
        return std::nullopt;
      }
      options.process_ids.push_back(*process_id);
      continue;
    }
    if (argument == "--seconds") {
      const auto seconds = parse_positive_u32(argv[++index]);
      if (!seconds || *seconds > 86'400) {
        std::cerr << "--seconds requires an integer from 1 through 86400.\n";
        return std::nullopt;
      }
      options.duration = std::chrono::seconds(*seconds);
      continue;
    }
    std::cerr << "Unknown option: " << argument << '\n';
    print_usage();
    return std::nullopt;
  }

  if (options.exclude && options.process_ids.size() > 1) {
    std::cerr << "--exclude accepts one process tree because Windows cannot exclude a union of "
                 "several trees.\n";
    return std::nullopt;
  }
  if (options.exclude && options.remaining) {
    std::cerr << "--exclude and --remaining are mutually exclusive.\n";
    return std::nullopt;
  }
  if (options.process_ids.empty()) {
    options.process_ids.push_back(GetCurrentProcessId());
    options.self_test = true;
  }
  return options;
}

void print_statuses(const naddle::audio::ProcessCaptureSession& session) {
  for (const auto& status : session.track_statuses()) {
    std::cout << "  track=" << status.target.track_id
              << " pid=" << status.target.root_process_id
              << " mode=" << naddle::audio::to_string(status.target.mode)
              << " state=" << naddle::audio::to_string(status.state)
              << " packets=" << status.packet_count << " frames=" << status.frame_count
              << " silent=" << status.silent_packet_count
              << " gaps=" << status.discontinuity_count
              << " timestamp-errors=" << status.timestamp_error_count
              << " queue-overflows=" << status.queue_overflow_count << '\n';
    if (!status.error.empty()) {
      std::cout << "    error: " << status.error << '\n';
    }
  }
}

[[nodiscard]] bool is_failure(const naddle::audio::ProcessCaptureState state) {
  return state == naddle::audio::ProcessCaptureState::unsupported ||
         state == naddle::audio::ProcessCaptureState::access_denied ||
         state == naddle::audio::ProcessCaptureState::faulted;
}

int run(const Options& options) {
  naddle::audio::ProcessCaptureConfig config;
  config.packet_queue_capacity = 128;
  if (options.remaining) {
    std::vector<naddle::audio::IsolatedProcessTrack> isolated;
    for (std::size_t index = 0; index < options.process_ids.size(); ++index) {
      isolated.push_back(naddle::audio::IsolatedProcessTrack{
          .track_id = static_cast<std::uint32_t>(index + 1),
          .root_process_id = options.process_ids[index],
      });
    }
    const auto remaining_track_id = static_cast<std::uint32_t>(isolated.size() + 1);
    const auto plan = naddle::audio::plan_process_audio_routes(isolated, remaining_track_id);
    if (!plan.valid()) {
      std::cerr << "Process audio routing plan is " << naddle::audio::to_string(plan.state) << ": "
                << plan.error << '\n';
      return EXIT_FAILURE;
    }
    config.targets = plan.process_targets;
  } else {
    for (std::size_t index = 0; index < options.process_ids.size(); ++index) {
      config.targets.push_back(naddle::audio::ProcessCaptureTarget{
          .track_id = static_cast<std::uint32_t>(index + 1),
          .root_process_id = options.process_ids[index],
          .mode = options.exclude ? naddle::audio::ProcessLoopbackMode::exclude_process_tree
                                  : naddle::audio::ProcessLoopbackMode::include_process_tree,
      });
    }
  }

  naddle::audio::ProcessCaptureSession session(std::move(config));
  const auto started = session.start();
  std::cout << "Application Loopback supported: "
            << (naddle::audio::application_loopback_supported() ? "yes" : "no") << '\n';
  if (!started.started) {
    std::cerr << "Process audio capture did not start: " << started.error << '\n';
    print_statuses(session);
    return EXIT_FAILURE;
  }

  std::cout << "Process audio capture started. Raw audio is discarded; only bounded packet "
               "metadata is retained.\n";
  if (options.self_test &&
      !PlaySoundW(L"SystemAsterisk", nullptr, SND_ALIAS | SND_ASYNC | SND_LOOP | SND_NODEFAULT)) {
    std::cout << "Self-test sound alias was unavailable; silence is still a valid capture result.\n";
  }

  const auto deadline = std::chrono::steady_clock::now() + options.duration;
  auto next_report = std::chrono::steady_clock::now() + 1s;
  std::uint64_t metadata_packets_discarded = 0;
  while (!stop_requested.load(std::memory_order_relaxed) && session.running() &&
         std::chrono::steady_clock::now() < deadline) {
    if (session.wait_pop_packet(50ms)) {
      ++metadata_packets_discarded;
    }
    if (std::chrono::steady_clock::now() >= next_report) {
      print_statuses(session);
      next_report += 1s;
    }
  }

  if (options.self_test) {
    PlaySoundW(nullptr, nullptr, 0);
  }
  session.stop();
  std::cout << "Final process audio status (consumed metadata packets="
            << metadata_packets_discarded << ", queue-dropped=" << session.dropped_packet_count()
            << "):\n";
  const auto statuses = session.track_statuses();
  print_statuses(session);
  for (const auto& status : statuses) {
    if (is_failure(status.state)) {
      return EXIT_FAILURE;
    }
  }
  return EXIT_SUCCESS;
}

}  // namespace

int main(const int argc, char** argv) {
  const auto options = parse_options(argc, argv);
  if (!options) {
    return argc > 1 && std::string_view(argv[1]) == "--help" ? EXIT_SUCCESS : EXIT_FAILURE;
  }
  SetConsoleCtrlHandler(handle_console_signal, TRUE);
  return run(*options);
}
