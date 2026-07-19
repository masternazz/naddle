#include <Windows.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <naddle/input/hotkey.hpp>
#include <naddle/input/hotkey_manager.hpp>
#include <naddle/media/matroska_validator.hpp>
#include <naddle/recording/replay_recorder.hpp>
#include <string>
#include <string_view>

namespace {

using namespace std::chrono_literals;

struct DoctorArguments {
  std::chrono::seconds run_for{15};
  // When positive, the doctor freezes once automatically after this delay so the live-freeze path
  // is exercised without a physical keypress. Hotkeys still work for the whole run.
  std::chrono::seconds auto_freeze_after{5};
  std::chrono::seconds window{5};
  std::filesystem::path output_directory;
};

[[nodiscard]] DoctorArguments parse_arguments(const int argument_count,
                                              const char* const* arguments) {
  DoctorArguments parsed;
  for (int index = 1; index < argument_count; ++index) {
    const std::string_view argument = arguments[index];
    if (argument == "--seconds" && index + 1 < argument_count) {
      parsed.run_for = std::chrono::seconds{std::atoi(arguments[++index])};
    } else if (argument == "--auto-freeze-after" && index + 1 < argument_count) {
      parsed.auto_freeze_after = std::chrono::seconds{std::atoi(arguments[++index])};
    } else if (argument == "--window" && index + 1 < argument_count) {
      parsed.window = std::chrono::seconds{std::atoi(arguments[++index])};
    } else if (argument == "--output-dir" && index + 1 < argument_count) {
      parsed.output_directory = arguments[++index];
    } else if (argument == "--no-auto-freeze") {
      parsed.auto_freeze_after = 0s;
    }
  }
  if (parsed.run_for <= 0s || parsed.run_for > 600s) {
    parsed.run_for = 15s;
  }
  if (parsed.window <= 0s || parsed.window > 120s) {
    parsed.window = 5s;
  }
  if (parsed.output_directory.empty()) {
    parsed.output_directory = std::filesystem::current_path();
  }
  return parsed;
}

[[nodiscard]] std::filesystem::path clip_path(const std::filesystem::path& directory,
                                              const std::uint64_t index) {
  return directory / ("naddle-clip-" + std::to_string(GetCurrentProcessId()) + "-" +
                      std::to_string(index) + ".mkv");
}

// Freezes the recent buffer to the next numbered clip and reports the outcome.
void save_clip(naddle::recording::ReplayRecorder& recorder, const std::chrono::seconds window,
               const std::filesystem::path& directory, std::uint64_t& clip_index) {
  const auto path = clip_path(directory, clip_index++);
  const auto result = recorder.freeze_last(window, path);
  if (result.succeeded) {
    const auto report = naddle::media::validate_matroska_segment(path);
    std::cout << "  saved " << result.clip_duration.count() / 1'000'000LL << " ms from "
              << result.segment_count << " segments -> " << path.filename().string() << "  ("
              << report.video_track_count << " video + " << report.audio_track_count
              << " audio tracks)\n";
  } else {
    std::cout << "  freeze failed: " << result.detail << '\n';
  }
}

}  // namespace

int main(const int argument_count, const char* const* arguments) {
  const DoctorArguments doctor = parse_arguments(argument_count, arguments);

  std::cout << "Naddle live instant-replay diagnostic\n";

  naddle::recording::ReplayRecorder recorder({
      .segment_config = {.target_segment_duration = 2s, .retention = 30s},
      .frames_per_second = 60,
  });
  if (!recorder.start()) {
    std::cerr << "The replay recorder failed to start: " << recorder.last_error() << '\n';
    return EXIT_FAILURE;
  }
  {
    const auto stats = recorder.stats();
    std::cout << "recording: " << stats.width << 'x' << stats.height << " on "
              << stats.encoder_name << " (" << (stats.hardware_encoder ? "hardware" : "software")
              << "), " << stats.audio_track_count << " audio track(s)\n";
  }

  const auto bindings = naddle::input::default_replay_hotkeys();
  naddle::input::HotkeyManager hotkeys({.bindings = bindings, .event_queue_capacity = 8});
  const bool hotkeys_ready = hotkeys.start();
  if (hotkeys_ready) {
    std::cout << "hotkeys ready:\n";
    for (const naddle::input::ReplayHotkeyBinding& binding : bindings) {
      std::cout << "  " << naddle::input::format_hotkey(binding.chord) << " -> save last "
                << binding.replay_duration.count() << " s\n";
    }
  } else {
    std::cout << "hotkeys unavailable (another app may hold them); auto-freeze still runs\n";
  }

  std::uint64_t clip_index = 0;
  bool auto_frozen = doctor.auto_freeze_after <= 0s;
  const auto started = std::chrono::steady_clock::now();
  const auto deadline = started + doctor.run_for;
  std::cout << "capturing for " << doctor.run_for.count() << " s; press a hotkey to save a clip\n";

  while (std::chrono::steady_clock::now() < deadline) {
    if (hotkeys_ready) {
      if (const auto event = hotkeys.wait_pop(100ms); event.has_value()) {
        std::cout << "hotkey " << naddle::input::format_hotkey(event->chord) << ":\n";
        save_clip(recorder, event->replay_duration, doctor.output_directory, clip_index);
      }
    } else {
      Sleep(100);
    }
    if (!auto_frozen && std::chrono::steady_clock::now() - started >= doctor.auto_freeze_after) {
      auto_frozen = true;
      std::cout << "auto-freeze (simulating a hotkey while capture keeps running):\n";
      save_clip(recorder, doctor.window, doctor.output_directory, clip_index);
    }
  }

  if (hotkeys_ready) {
    hotkeys.stop();
  }
  const auto final_stats = recorder.stats();
  recorder.stop();

  std::cout << "captured " << final_stats.encoded_frames << " frames; saved " << clip_index
            << " clip(s)\n";
  if (clip_index == 0) {
    std::cerr << "No clips were saved.\n";
    return EXIT_FAILURE;
  }
  std::cout << "The live capture and on-demand freeze pipeline succeeded.\n";
  return EXIT_SUCCESS;
}
