#include <Windows.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <naddle/input/hotkey.hpp>
#include <naddle/input/hotkey_manager.hpp>
#include <psapi.h>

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
  // When positive, keep freezing on this interval. Long runs with repeated saves are how a soak
  // test surfaces drift, leaks, and degradation that a short run cannot.
  std::chrono::seconds freeze_every{0};
  std::chrono::seconds window{5};
  std::filesystem::path output_directory;
  bool delete_clips{};
};

// Current working-set size in mebibytes, so a soak run can show whether memory grows over time.
[[nodiscard]] double working_set_mib() {
  PROCESS_MEMORY_COUNTERS counters{};
  counters.cb = sizeof(counters);
  if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)) == FALSE) {
    return 0.0;
  }
  return static_cast<double>(counters.WorkingSetSize) / (1024.0 * 1024.0);
}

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
    } else if (argument == "--freeze-every" && index + 1 < argument_count) {
      parsed.freeze_every = std::chrono::seconds{std::atoi(arguments[++index])};
    } else if (argument == "--delete-clips") {
      parsed.delete_clips = true;
    }
  }
  // Generous upper bound so soak runs of an hour or more are allowed, while still rejecting
  // nonsense values.
  if (parsed.run_for <= 0s || parsed.run_for > 24h) {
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
bool save_clip(naddle::recording::ReplayRecorder& recorder, const std::chrono::seconds window,
               const std::filesystem::path& directory, std::uint64_t& clip_index,
               const bool delete_after) {
  const auto path = clip_path(directory, clip_index++);
  const auto result = recorder.freeze_last(window, path);
  if (!result.succeeded) {
    std::cout << "  freeze FAILED: " << result.detail << '\n';
    return false;
  }
  const auto report = naddle::media::validate_matroska_segment(path);
  std::cout << "  saved " << result.clip_duration.count() / 1'000'000LL << " ms from "
            << result.segment_count << " segments -> " << path.filename().string() << "  ("
            << report.video_track_count << "V+" << report.audio_track_count << "A, "
            << (report.valid ? "valid" : "INVALID") << ")\n";
  if (delete_after) {
    std::error_code error;
    std::filesystem::remove(path, error);  // Soak runs would otherwise fill the disk.
  }
  return report.valid;
}

}  // namespace

int main(const int argument_count, const char* const* arguments) {
  // Long runs are usually watched through a redirected log, which buffers heavily by default and
  // would show nothing until the process exits.
  std::cout << std::unitbuf;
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
  std::uint64_t failed_clips = 0;
  bool auto_frozen = doctor.auto_freeze_after <= 0s;
  const auto started = std::chrono::steady_clock::now();
  const auto deadline = started + doctor.run_for;
  const double starting_memory = working_set_mib();
  auto next_repeat = started + doctor.freeze_every;
  auto next_health = started + 60s;
  std::cout << "capturing for " << doctor.run_for.count() << " s; press a hotkey to save a clip\n";

  while (std::chrono::steady_clock::now() < deadline) {
    if (hotkeys_ready) {
      if (const auto event = hotkeys.wait_pop(100ms); event.has_value()) {
        std::cout << "hotkey " << naddle::input::format_hotkey(event->chord) << ":\n";
        if (!save_clip(recorder, event->replay_duration, doctor.output_directory, clip_index,
                       doctor.delete_clips)) {
          ++failed_clips;
        }
      }
    } else {
      Sleep(100);
    }
    const auto now = std::chrono::steady_clock::now();
    if (!auto_frozen && now - started >= doctor.auto_freeze_after) {
      auto_frozen = true;
      std::cout << "auto-freeze (simulating a hotkey while capture keeps running):\n";
      if (!save_clip(recorder, doctor.window, doctor.output_directory, clip_index,
                     doctor.delete_clips)) {
        ++failed_clips;
      }
    }
    if (doctor.freeze_every > 0s && now >= next_repeat) {
      next_repeat = now + doctor.freeze_every;
      std::cout << "scheduled freeze at " << std::chrono::duration_cast<std::chrono::seconds>(
                                                 now - started)
                                                 .count()
                << " s:\n";
      if (!save_clip(recorder, doctor.window, doctor.output_directory, clip_index,
                     doctor.delete_clips)) {
        ++failed_clips;
      }
    }
    // A periodic health line is what makes drift or leaks visible across a long run.
    if (now >= next_health) {
      next_health = now + 60s;
      const auto elapsed =
          std::chrono::duration_cast<std::chrono::seconds>(now - started).count();
      const auto stats = recorder.stats();
      const double memory = working_set_mib();
      const double fps = elapsed > 0 ? static_cast<double>(stats.encoded_frames) /
                                           static_cast<double>(elapsed)
                                     : 0.0;
      std::cout << "  [" << elapsed << "s] frames " << stats.encoded_frames << " (avg " << fps
                << " fps), segments " << stats.retained_segments << ", memory " << memory
                << " MiB (started " << starting_memory << ")\n";
    }
  }

  if (hotkeys_ready) {
    hotkeys.stop();
  }
  const auto final_stats = recorder.stats();
  recorder.stop();

  const auto total_seconds =
      std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started)
          .count();
  const double ending_memory = working_set_mib();
  std::cout << "\n--- summary ---\n"
            << "ran for " << total_seconds << " s\n"
            << "frames encoded: " << final_stats.encoded_frames << " (avg "
            << (total_seconds > 0
                    ? static_cast<double>(final_stats.encoded_frames) / total_seconds
                    : 0.0)
            << " fps)\n"
            << "clips saved: " << clip_index << ", failed: " << failed_clips << '\n'
            << "memory: " << starting_memory << " -> " << ending_memory << " MiB (growth "
            << ending_memory - starting_memory << " MiB)\n";
  if (clip_index == 0) {
    std::cerr << "No clips were saved.\n";
    return EXIT_FAILURE;
  }
  if (failed_clips != 0) {
    std::cerr << failed_clips << " clip(s) failed during the run.\n";
    return EXIT_FAILURE;
  }
  std::cout << "The live capture and on-demand freeze pipeline succeeded.\n";
  return EXIT_SUCCESS;
}
