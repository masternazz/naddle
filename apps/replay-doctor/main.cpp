#include <Windows.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <naddle/capture/frame_source.hpp>
#include <naddle/capture/source_enumerator.hpp>
#include <naddle/encoding/h264_stream_encoder.hpp>
#include <naddle/media/matroska_validator.hpp>
#include <naddle/media/replay_segments.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace std::chrono_literals;

struct DoctorArguments {
  std::chrono::seconds duration{10};
  std::chrono::seconds window{5};
  std::filesystem::path output_path;
};

[[nodiscard]] DoctorArguments parse_arguments(const int argument_count,
                                              const char* const* arguments) {
  DoctorArguments parsed;
  for (int index = 1; index < argument_count; ++index) {
    const std::string_view argument = arguments[index];
    if (argument == "--seconds" && index + 1 < argument_count) {
      parsed.duration = std::chrono::seconds{std::atoi(arguments[++index])};
    } else if (argument == "--window" && index + 1 < argument_count) {
      parsed.window = std::chrono::seconds{std::atoi(arguments[++index])};
    } else if (argument == "--output" && index + 1 < argument_count) {
      parsed.output_path = arguments[++index];
    }
  }
  if (parsed.duration <= 0s || parsed.duration > 300s) {
    parsed.duration = 10s;
  }
  if (parsed.window <= 0s || parsed.window > parsed.duration) {
    parsed.window = std::min<std::chrono::seconds>(5s, parsed.duration);
  }
  if (parsed.output_path.empty()) {
    parsed.output_path = std::filesystem::current_path() /
                         ("naddle-replay-" + std::to_string(GetCurrentProcessId()) + ".mkv");
  }
  return parsed;
}

[[nodiscard]] std::uint32_t even_floor(const std::uint32_t value) {
  return value - value % 2U;
}

}  // namespace

int main(const int argument_count, const char* const* arguments) {
  const DoctorArguments doctor = parse_arguments(argument_count, arguments);

  std::cout << "Naddle instant-replay diagnostic\n";

  const naddle::capture::DisplayEnumeration displays = naddle::capture::enumerate_displays();
  if (displays.sources.empty()) {
    std::cerr << "No active display is available to record.\n";
    return EXIT_FAILURE;
  }
  const naddle::capture::DisplaySource* selected = &displays.sources.front();
  for (const naddle::capture::DisplaySource& display : displays.sources) {
    if (display.primary) {
      selected = &display;
    }
  }

  naddle::capture::FrameSource source({
      .target = naddle::capture::frame_source_target(*selected),
      .queue_capacity = 8,
      .capture_cursor = true,
  });
  if (!source.start()) {
    std::cerr << "Frame capture failed to start: " << source.last_error() << '\n';
    return EXIT_FAILURE;
  }

  auto first_frame = source.wait_pop(2000ms);
  if (!first_frame.has_value()) {
    std::cerr << "No frame arrived from Windows Graphics Capture: " << source.last_error() << '\n';
    source.stop();
    return EXIT_FAILURE;
  }
  const std::uint32_t width = even_floor(first_frame->width);
  const std::uint32_t height = even_floor(first_frame->height);
  constexpr std::uint32_t frames_per_second = 60;
  // A one-second GOP gives keyframes frequently enough to cut two-second segments cleanly.
  naddle::encoding::H264StreamEncoder encoder({
      .width = width,
      .height = height,
      .frames_per_second = frames_per_second,
      .bitrate = 12'000'000,
      .keyframe_interval = frames_per_second,
      .device = source.device(),
  });
  if (!encoder.start()) {
    std::cerr << "The stream encoder failed to start: " << encoder.last_error() << '\n';
    source.stop();
    return EXIT_FAILURE;
  }
  std::cout << "display: " << selected->adapter_name << "  " << width << 'x' << height << '\n'
            << "encoder: " << encoder.stats().encoder_name << '\n';

  const std::chrono::nanoseconds video_epoch{first_frame->monotonic_timestamp_nanoseconds};
  const std::chrono::nanoseconds frame_duration{1'000'000'000LL / frames_per_second};

  naddle::media::ReplaySegmenter segmenter({.target_segment_duration = 2s, .retention = 30s}, 1);
  const auto segment_directory =
      std::filesystem::temp_directory_path() /
      ("naddle-replay-segments-" + std::to_string(GetCurrentProcessId()));
  std::error_code directory_error;
  std::filesystem::create_directories(segment_directory, directory_error);
  std::uint64_t segment_files = 0;

  // Feeds newly encoded access units into the segmenter and flushes any closed segment to its own
  // finalized .mkv on disk for crash survival.
  const auto ingest = [&]() -> bool {
    for (const auto& unit : encoder.take_output()) {
      if (!segmenter.push(unit.timestamp, unit.duration, unit.keyframe, unit.annex_b)) {
        std::cerr << "The segmenter rejected an access unit: " << segmenter.last_error() << '\n';
        return false;
      }
    }
    for (const naddle::media::ReplaySegment& segment : segmenter.drain_closed_segments()) {
      const auto segment_path =
          segment_directory / ("segment-" + std::to_string(segment.index) + ".mkv");
      const auto written = naddle::media::write_replay_segment(segment, 1, width, height,
                                                               frame_duration, segment_path);
      if (written.succeeded) {
        ++segment_files;
      }
    }
    return true;
  };

  const auto deadline = std::chrono::steady_clock::now() + doctor.duration;
  std::uint64_t encoded_frames = 0;
  auto frame = std::move(first_frame);
  while (true) {
    if (frame.has_value()) {
      if (!encoder.encode(*frame->texture.Get(),
                          std::chrono::nanoseconds{frame->monotonic_timestamp_nanoseconds})) {
        std::cerr << "Encoding a captured frame failed: " << encoder.last_error() << '\n';
        source.stop();
        return EXIT_FAILURE;
      }
      ++encoded_frames;
      if (!ingest()) {
        source.stop();
        return EXIT_FAILURE;
      }
    }
    if (std::chrono::steady_clock::now() >= deadline) {
      break;
    }
    frame = source.wait_pop(250ms);
  }
  source.stop();
  if (!encoder.drain()) {
    std::cerr << "Draining the encoder failed: " << encoder.last_error() << '\n';
    return EXIT_FAILURE;
  }
  if (!ingest()) {
    return EXIT_FAILURE;
  }

  const auto snapshot = segmenter.snapshot();
  std::cout << "captured: " << encoded_frames << " frames, " << snapshot.size()
            << " retained segments, " << segment_files << " flushed to disk\n";

  const auto freeze = naddle::media::freeze_replay_clip(
      snapshot, 1, width, height, frame_duration, doctor.window, doctor.output_path);
  std::cout << "freeze last " << doctor.window.count() << " s: "
            << (freeze.succeeded ? "ok" : "FAILED") << " (" << freeze.detail << ")\n";
  if (!freeze.succeeded) {
    return EXIT_FAILURE;
  }

  const auto report = naddle::media::validate_matroska_segment(doctor.output_path);
  std::cout << "clip: " << report.cluster_count << " clusters, " << report.block_count << " blocks, "
            << report.duration_ns / 1'000'000ULL << " ms from " << freeze.segment_count
            << " segments\n"
            << "clip file: " << doctor.output_path.string() << '\n';

  // Clean the throwaway on-disk segment directory; the frozen clip is the deliverable.
  std::error_code cleanup_error;
  std::filesystem::remove_all(segment_directory, cleanup_error);

  if (!report.valid) {
    std::cerr << "The frozen replay clip did not validate.\n";
    return EXIT_FAILURE;
  }
  std::cout << "The instant-replay capture, segment, and freeze pipeline succeeded.\n";
  return EXIT_SUCCESS;
}
