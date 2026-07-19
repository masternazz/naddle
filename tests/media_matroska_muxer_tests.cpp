#include <Windows.h>

#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <naddle/media/matroska_muxer.hpp>
#include <naddle/media/matroska_validator.hpp>
#include <string>
#include <vector>

namespace {

using namespace std::chrono_literals;

int failures = 0;

void expect(const bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

[[nodiscard]] std::vector<std::byte> bytes(
    const std::initializer_list<unsigned int> values) {
  std::vector<std::byte> output;
  output.reserve(values.size());
  for (const auto value : values) {
    output.push_back(static_cast<std::byte>(value));
  }
  return output;
}

[[nodiscard]] std::vector<std::byte> first_idr() {
  return bytes({
      0, 0, 0, 1, 0x67, 0x42, 0xC0, 0x1E, 0xD9, 0x01, 0x40, 0x7B, 0x20,
      0, 0, 0, 1, 0x68, 0xCE, 0x3C, 0x80,
      0, 0, 0, 1, 0x65, 0x88, 0x84,
  });
}

[[nodiscard]] std::vector<std::byte> predicted_frame() {
  return bytes({0, 0, 0, 1, 0x41, 0x9A, 0x22});
}

[[nodiscard]] naddle::media::MatroskaMuxerConfig config_for(
    const std::filesystem::path& path) {
  return naddle::media::MatroskaMuxerConfig{
      .final_path = path,
      .video = {.id = 1,
                .pixel_width = 640,
                .pixel_height = 360,
                .default_frame_duration = 33'333'333ns},
      .audio_tracks = {
          {.id = 2,
           .name = "Game",
           .format = naddle::media::PcmSampleFormat::signed_16_le,
           .sample_rate = 48'000,
           .channel_count = 2},
          {.id = 3,
           .name = "Microphone",
           .format = naddle::media::PcmSampleFormat::float_32_le,
           .sample_rate = 48'000,
           .channel_count = 1},
      },
      .maximum_segment_bytes = 2ULL * 1024ULL * 1024ULL,
  };
}

[[nodiscard]] bool write_valid_segment(const std::filesystem::path& path) {
  naddle::media::MatroskaSegmentMuxer muxer(config_for(path));
  if (!muxer.start().succeeded) {
    return false;
  }
  const std::vector<std::byte> pcm(1'920, std::byte{0x2A});
  const std::vector<naddle::media::EncodedPacket> packets = {
      {.track_id = 1, .timestamp = 0ns, .duration = 33'333'333ns,
       .data = first_idr(), .keyframe = true},
      {.track_id = 2, .timestamp = 0ns, .duration = 10ms, .data = pcm},
      {.track_id = 3, .timestamp = 0ns, .duration = 10ms, .data = pcm},
      {.track_id = 2, .timestamp = 10ms, .duration = 10ms, .data = pcm},
      {.track_id = 3, .timestamp = 10ms, .duration = 10ms, .data = pcm},
      {.track_id = 1, .timestamp = 33'333'333ns, .duration = 33'333'333ns,
       .data = predicted_frame()},
  };
  for (const auto& packet : packets) {
    if (!muxer.write_packet(packet).succeeded) {
      return false;
    }
  }
  return muxer.finalize().succeeded;
}

[[nodiscard]] std::vector<char> read_file(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void test_valid_deterministic_mux(const std::filesystem::path& root) {
  const auto first = root / "valid-one.mkv";
  const auto second = root / "valid-two.mkv";
  expect(write_valid_segment(first), "valid multi-track segment finalizes");
  expect(write_valid_segment(second), "second deterministic segment finalizes");
  expect(std::filesystem::exists(first) &&
             !std::filesystem::exists(first.wstring() + L".partial"),
         "only ready final path is published");
  expect(read_file(first) == read_file(second), "same packets produce byte-identical segments");

  const auto report = naddle::media::validate_matroska_segment(first);
  expect(report.valid, "published segment independently validates");
  expect(report.video_track_count == 1 && report.audio_track_count == 2,
         "validator sees one H.264 and two distinct PCM tracks");
  expect(report.cluster_count == 6 && report.block_count == 6,
         "validator sees every deterministic cluster and block");
  expect(report.duration_ns == 66'666'666ULL, "finalized Duration covers packet ends");

  naddle::media::MatroskaSegmentMuxer no_overwrite(config_for(first));
  const auto refused = no_overwrite.start();
  expect(!refused.succeeded && refused.error == naddle::media::MuxerError::publish_failed,
         "existing ready segment is never overwritten");
}

void test_failure_retains_partial(const std::filesystem::path& root) {
  const auto path = root / "failed.mkv";
  naddle::media::MatroskaSegmentMuxer muxer(config_for(path));
  expect(muxer.start().succeeded, "failure-case partial starts");
  const auto rejected = muxer.write_packet(
      {.track_id = 2,
       .timestamp = 0ns,
       .duration = 10ms,
       .data = std::vector<std::byte>(1'920)});
  expect(!rejected.succeeded &&
             rejected.error == naddle::media::MuxerError::non_decodable_start,
         "PCM before first IDR is rejected");
  expect(!std::filesystem::exists(path) &&
             std::filesystem::exists(path.wstring() + L".partial"),
         "failed segment is retained only as a partial");
}

void test_timestamp_and_pcm_validation(const std::filesystem::path& root) {
  {
    const auto path = root / "overlap.mkv";
    naddle::media::MatroskaSegmentMuxer muxer(config_for(path));
    expect(muxer.start().succeeded, "overlap-case partial starts");
    expect(muxer.write_packet({.track_id = 1, .timestamp = 0ns,
                               .duration = 33'333'333ns, .data = first_idr(),
                               .keyframe = true}).succeeded,
           "overlap-case initial IDR accepted");
    const auto overlap = muxer.write_packet({.track_id = 1, .timestamp = 10ms,
                                              .duration = 33'333'333ns,
                                              .data = predicted_frame()});
    expect(!overlap.succeeded &&
               overlap.error == naddle::media::MuxerError::timestamp_regression,
           "same-track overlap is rejected");
  }
  {
    const auto path = root / "unaligned-pcm.mkv";
    naddle::media::MatroskaSegmentMuxer muxer(config_for(path));
    expect(muxer.start().succeeded, "unaligned-PCM partial starts");
    expect(muxer.write_packet({.track_id = 1, .timestamp = 0ns,
                               .duration = 33'333'333ns, .data = first_idr(),
                               .keyframe = true}).succeeded,
           "unaligned-PCM initial IDR accepted");
    const auto invalid_pcm = muxer.write_packet(
        {.track_id = 2, .timestamp = 1ms, .duration = 1ms,
         .data = std::vector<std::byte>(3)});
    expect(!invalid_pcm.succeeded &&
               invalid_pcm.error == naddle::media::MuxerError::invalid_packet,
           "PCM data not aligned to channel sample frames is rejected");
  }
}

void test_stale_partial_quarantine(const std::filesystem::path& root) {
  const auto path = root / "stale.mkv";
  const std::filesystem::path partial(path.wstring() + L".partial");
  {
    std::ofstream stale(partial, std::ios::binary);
    stale << "interrupted";
  }
  naddle::media::MatroskaSegmentMuxer muxer(config_for(path));
  expect(muxer.start().succeeded, "new write starts after stale partial");
  expect(std::filesystem::exists(partial.wstring() + L".stale.1"),
         "stale partial is quarantined, not overwritten");
  muxer.abort();
}

void test_truncated_file_rejected(const std::filesystem::path& root) {
  const auto path = root / "truncated.mkv";
  expect(write_valid_segment(path), "source segment for truncation finalizes");
  auto contents = read_file(path);
  contents.pop_back();
  const auto damaged = root / "damaged.mkv";
  {
    std::ofstream output(damaged, std::ios::binary);
    output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
  }
  expect(!naddle::media::validate_matroska_segment(damaged).valid,
         "validator rejects a segment truncated after metadata patching");
}

}  // namespace

int main() {
  const auto root = std::filesystem::temp_directory_path() /
                    (L"naddle-media-tests-" + std::to_wstring(GetCurrentProcessId()));
  std::error_code cleanup_error;
  std::filesystem::remove_all(root, cleanup_error);
  std::filesystem::create_directories(root);

  test_valid_deterministic_mux(root);
  test_failure_retains_partial(root);
  test_timestamp_and_pcm_validation(root);
  test_stale_partial_quarantine(root);
  test_truncated_file_rejected(root);

  std::filesystem::remove_all(root, cleanup_error);
  if (failures == 0) {
    std::cout << "All Naddle Matroska muxer tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " Matroska muxer test(s) failed.\n";
  return EXIT_FAILURE;
}
