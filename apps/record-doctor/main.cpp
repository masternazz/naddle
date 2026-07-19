#include <Windows.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <naddle/capture/frame_source.hpp>
#include <naddle/capture/source_enumerator.hpp>
#include <naddle/encoding/h264_stream_encoder.hpp>
#include <naddle/media/matroska_muxer.hpp>
#include <naddle/media/matroska_validator.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace std::chrono_literals;

struct DoctorArguments {
  std::chrono::seconds duration{5};
  std::filesystem::path output_path;
};

[[nodiscard]] DoctorArguments parse_arguments(const int argument_count,
                                              const char* const* arguments) {
  DoctorArguments parsed;
  for (int index = 1; index < argument_count; ++index) {
    const std::string_view argument = arguments[index];
    if (argument == "--seconds" && index + 1 < argument_count) {
      parsed.duration = std::chrono::seconds{std::atoi(arguments[++index])};
    } else if (argument == "--output" && index + 1 < argument_count) {
      parsed.output_path = arguments[++index];
    }
  }
  if (parsed.duration <= 0s || parsed.duration > 300s) {
    parsed.duration = 5s;
  }
  if (parsed.output_path.empty()) {
    parsed.output_path = std::filesystem::current_path() /
                         ("naddle-record-" + std::to_string(GetCurrentProcessId()) + ".mkv");
  }
  return parsed;
}

[[nodiscard]] std::uint32_t even_floor(const std::uint32_t value) {
  return value - value % 2U;
}

}  // namespace

int main(const int argument_count, const char* const* arguments) {
  const DoctorArguments doctor = parse_arguments(argument_count, arguments);

  std::cout << "Naddle end-to-end recording diagnostic\n";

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
  std::cout << "display: " << selected->id << " (" << selected->adapter_name << ")\n";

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
    std::cerr << "No frame arrived from Windows Graphics Capture: " << source.last_error()
              << '\n';
    source.stop();
    return EXIT_FAILURE;
  }
  const std::uint32_t width = even_floor(first_frame->width);
  const std::uint32_t height = even_floor(first_frame->height);
  std::cout << "capture: " << first_frame->width << 'x' << first_frame->height << " -> encode "
            << width << 'x' << height << '\n';

  naddle::encoding::H264StreamEncoder encoder({
      .width = width,
      .height = height,
      .frames_per_second = 60,
      .bitrate = 12'000'000,
      .device = source.device(),
  });
  if (!encoder.start()) {
    std::cerr << "The stream encoder failed to start: " << encoder.last_error() << '\n';
    source.stop();
    return EXIT_FAILURE;
  }
  {
    const auto stats = encoder.stats();
    std::cout << "encoder: " << stats.encoder_name << " on " << stats.adapter_name << '\n';
  }

  const auto capture_deadline = std::chrono::steady_clock::now() + doctor.duration;
  std::uint64_t encoded_frames = 0;
  bool encode_failed = false;
  auto frame = std::move(first_frame);
  while (true) {
    if (frame.has_value()) {
      if (!encoder.encode(*frame->texture.Get(),
                          std::chrono::nanoseconds{frame->monotonic_timestamp_nanoseconds})) {
        std::cerr << "Encoding a captured frame failed: " << encoder.last_error() << '\n';
        encode_failed = true;
        break;
      }
      ++encoded_frames;
    }
    if (std::chrono::steady_clock::now() >= capture_deadline) {
      break;
    }
    frame = source.wait_pop(250ms);
  }
  source.stop();
  if (encode_failed) {
    return EXIT_FAILURE;
  }
  if (!encoder.drain()) {
    std::cerr << "Draining the encoder failed: " << encoder.last_error() << '\n';
    return EXIT_FAILURE;
  }

  const auto access_units = encoder.take_output();
  const auto encoder_stats = encoder.stats();
  encoder.stop();
  std::cout << "encoded: " << encoded_frames << " frames -> " << access_units.size()
            << " access units, " << encoder_stats.encoded_bytes << " bytes\n";
  if (access_units.empty()) {
    std::cerr << "The encoder produced no output.\n";
    return EXIT_FAILURE;
  }

  naddle::media::MatroskaSegmentMuxer muxer({
      .final_path = doctor.output_path,
      .video =
          {
              .id = 1,
              .pixel_width = width,
              .pixel_height = height,
              .default_frame_duration = std::chrono::nanoseconds{1'000'000'000ULL / 60ULL},
          },
      .audio_tracks = {},
  });
  auto muxer_result = muxer.start();
  if (!muxer_result.succeeded) {
    std::cerr << "The Matroska muxer failed to start: " << muxer_result.detail << '\n';
    return EXIT_FAILURE;
  }
  for (const naddle::encoding::EncodedVideoAccessUnit& unit : access_units) {
    muxer_result = muxer.write_packet({
        .track_id = 1,
        .timestamp = unit.timestamp,
        .duration = unit.duration,
        .data = unit.annex_b,
        .keyframe = unit.keyframe,
    });
    if (!muxer_result.succeeded) {
      std::cerr << "Writing a video packet failed: " << muxer_result.detail << '\n';
      muxer.abort();
      return EXIT_FAILURE;
    }
  }
  muxer_result = muxer.finalize();
  if (!muxer_result.succeeded) {
    std::cerr << "Finalizing the recording failed: " << muxer_result.detail << '\n';
    return EXIT_FAILURE;
  }

  const naddle::media::MatroskaValidationReport report =
      naddle::media::validate_matroska_segment(doctor.output_path);
  std::cout << "validation: " << (report.valid ? "valid" : "INVALID") << " (" << report.detail
            << ")\n"
            << "  video tracks: " << report.video_track_count
            << "  clusters: " << report.cluster_count << "  blocks: " << report.block_count
            << "\n  duration: " << report.duration_ns / 1'000'000ULL << " ms\n"
            << "recording: " << doctor.output_path.string() << '\n';
  if (!report.valid) {
    return EXIT_FAILURE;
  }
  std::cout << "The end-to-end capture, encode, and mux pipeline succeeded.\n";
  return EXIT_SUCCESS;
}
