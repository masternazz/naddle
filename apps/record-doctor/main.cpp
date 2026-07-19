#include <Windows.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <naddle/audio/pcm_capture.hpp>
#include <naddle/capture/frame_source.hpp>
#include <naddle/capture/source_enumerator.hpp>
#include <naddle/encoding/h264_stream_encoder.hpp>
#include <naddle/media/audio_muxing.hpp>
#include <naddle/media/matroska_muxer.hpp>
#include <naddle/media/matroska_validator.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace std::chrono_literals;

struct DoctorArguments {
  std::chrono::seconds duration{5};
  std::filesystem::path output_path;
  naddle::encoding::StreamEncoderPreference preference{
      naddle::encoding::StreamEncoderPreference::PreferHardware};
};

// An audio source that started successfully, its muxer track configuration, and the packets it has
// contributed to the recording after rebasing onto the video timeline.
struct PreparedAudioTrack {
  naddle::media::PcmAudioTrackConfig config;
  std::vector<naddle::media::EncodedPacket> packets;
};

// Starts one WASAPI source and, on success, reports the muxer track configuration to use for it.
// A source that cannot start is reported as absent so the doctor can continue without it.
[[nodiscard]] bool start_audio_source(naddle::audio::PcmCaptureSession& session,
                                      const naddle::media::TrackId track_id, const std::string& name,
                                      naddle::media::PcmAudioTrackConfig& config) {
  const naddle::audio::PcmCaptureStartResult result = session.start();
  if (!result.started) {
    std::cout << "audio " << name << ": unavailable (" << result.error << ")\n";
    return false;
  }
  config = naddle::media::PcmAudioTrackConfig{
      .id = track_id,
      .name = name,
      .format = result.sample_format,
      .sample_rate = result.mix_format.sample_rate,
      .channel_count = result.mix_format.channel_count,
  };
  std::cout << "audio " << name << ": " << result.mix_format.sample_rate << " Hz, "
            << result.mix_format.channel_count << " ch\n";
  return true;
}

// Drains a stopped session and rebases its buffers onto the video epoch for muxing.
[[nodiscard]] std::vector<naddle::media::EncodedPacket> collect_audio(
    naddle::audio::PcmCaptureSession& session, const naddle::media::PcmAudioTrackConfig& config,
    const std::chrono::nanoseconds video_epoch, const std::string& name) {
  std::vector<naddle::media::RawAudioPacket> raw;
  for (naddle::audio::PcmCapturedPacket& packet : session.take_packets()) {
    raw.push_back(naddle::media::RawAudioPacket{
        .capture_timestamp = packet.monotonic_timestamp,
        .frame_count = packet.frame_count,
        .samples = std::move(packet.samples),
    });
  }
  auto rebased =
      naddle::media::rebase_audio_track(config.id, config.sample_rate, std::move(raw), video_epoch);
  std::cout << "audio " << name << ": " << rebased.packets.size() << " packets muxed";
  if (rebased.dropped_before_epoch != 0) {
    std::cout << " (" << rebased.dropped_before_epoch << " dropped before video start)";
  }
  std::cout << '\n';
  return std::move(rebased.packets);
}

[[nodiscard]] DoctorArguments parse_arguments(const int argument_count,
                                              const char* const* arguments) {
  DoctorArguments parsed;
  for (int index = 1; index < argument_count; ++index) {
    const std::string_view argument = arguments[index];
    if (argument == "--seconds" && index + 1 < argument_count) {
      parsed.duration = std::chrono::seconds{std::atoi(arguments[++index])};
    } else if (argument == "--output" && index + 1 < argument_count) {
      parsed.output_path = arguments[++index];
    } else if (argument == "--software") {
      parsed.preference = naddle::encoding::StreamEncoderPreference::RequireSoftware;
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
      .preference = doctor.preference,
  });
  if (!encoder.start()) {
    std::cerr << "The stream encoder failed to start: " << encoder.last_error() << '\n';
    source.stop();
    return EXIT_FAILURE;
  }
  {
    const auto stats = encoder.stats();
    std::cout << "encoder: " << stats.encoder_name << " on " << stats.adapter_name << " ("
              << (stats.hardware ? "hardware" : "software") << ")\n";
  }

  // The video epoch is the first encoded frame's capture timestamp; the encoder rebases video to it,
  // and audio must share the same origin to stay synchronized.
  const std::chrono::nanoseconds video_epoch{first_frame->monotonic_timestamp_nanoseconds};

  naddle::audio::PcmCaptureSession system_audio(
      {.mode = naddle::audio::PcmCaptureMode::render_loopback});
  naddle::media::PcmAudioTrackConfig system_config;
  const bool system_ready = start_audio_source(system_audio, 2, "system", system_config);

  naddle::audio::PcmCaptureSession microphone_audio(
      {.mode = naddle::audio::PcmCaptureMode::microphone});
  naddle::media::PcmAudioTrackConfig microphone_config;
  const bool microphone_ready = start_audio_source(microphone_audio, 3, "microphone",
                                                   microphone_config);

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
  system_audio.stop();
  microphone_audio.stop();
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

  // Gather every track's packets into one stream, then order it so the video keyframe at zero leads
  // and all timestamps rise monotonically, satisfying the muxer's cross-track ordering rules.
  std::vector<naddle::media::EncodedPacket> stream;
  for (const naddle::encoding::EncodedVideoAccessUnit& unit : access_units) {
    stream.push_back({
        .track_id = 1,
        .timestamp = unit.timestamp,
        .duration = unit.duration,
        .data = unit.annex_b,
        .keyframe = unit.keyframe,
    });
  }
  std::vector<naddle::media::PcmAudioTrackConfig> audio_tracks;
  if (system_ready) {
    audio_tracks.push_back(system_config);
    for (auto& packet : collect_audio(system_audio, system_config, video_epoch, "system")) {
      stream.push_back(std::move(packet));
    }
  }
  if (microphone_ready) {
    audio_tracks.push_back(microphone_config);
    for (auto& packet :
         collect_audio(microphone_audio, microphone_config, video_epoch, "microphone")) {
      stream.push_back(std::move(packet));
    }
  }
  stream = naddle::media::order_packets_for_muxer(std::move(stream));

  naddle::media::MatroskaSegmentMuxer muxer({
      .final_path = doctor.output_path,
      .video =
          {
              .id = 1,
              .pixel_width = width,
              .pixel_height = height,
              .default_frame_duration = std::chrono::nanoseconds{1'000'000'000ULL / 60ULL},
          },
      .audio_tracks = std::move(audio_tracks),
  });
  auto muxer_result = muxer.start();
  if (!muxer_result.succeeded) {
    std::cerr << "The Matroska muxer failed to start: " << muxer_result.detail << '\n';
    return EXIT_FAILURE;
  }
  for (const naddle::media::EncodedPacket& packet : stream) {
    muxer_result = muxer.write_packet(packet);
    if (!muxer_result.succeeded) {
      std::cerr << "Writing a packet failed: " << muxer_result.detail << '\n';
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
            << "  audio tracks: " << report.audio_track_count
            << "  clusters: " << report.cluster_count << "  blocks: " << report.block_count
            << "\n  duration: " << report.duration_ns / 1'000'000ULL << " ms\n"
            << "recording: " << doctor.output_path.string() << '\n';
  if (!report.valid) {
    return EXIT_FAILURE;
  }
  std::cout << "The end-to-end capture, encode, and mux pipeline succeeded.\n";
  return EXIT_SUCCESS;
}
