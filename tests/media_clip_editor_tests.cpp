#include <Windows.h>

#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <naddle/media/clip_editor.hpp>
#include <naddle/media/matroska_muxer.hpp>
#include <naddle/media/matroska_reader.hpp>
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

[[nodiscard]] std::vector<std::byte> bytes(const std::initializer_list<unsigned int> values) {
  std::vector<std::byte> output;
  for (const auto value : values) {
    output.push_back(static_cast<std::byte>(value));
  }
  return output;
}

[[nodiscard]] std::vector<std::byte> keyframe() {
  return bytes({
      0, 0, 0, 1, 0x67, 0x42, 0xC0, 0x1E, 0xD9, 0x01, 0x40, 0x7B, 0x20,
      0, 0, 0, 1, 0x68, 0xCE, 0x3C, 0x80,
      0, 0, 0, 1, 0x65, 0x88, 0x84,
  });
}

[[nodiscard]] std::vector<std::byte> inter_frame() {
  return bytes({0, 0, 0, 1, 0x41, 0x9A, 0x22});
}

// Writes a two-second clip with one video track (a keyframe every 500 ms) and one stereo audio
// track, returning its path. Frames are 40 ms apart.
[[nodiscard]] bool write_source(const std::filesystem::path& path) {
  naddle::media::MatroskaSegmentMuxer muxer({
      .final_path = path,
      .video = {.id = 1, .pixel_width = 640, .pixel_height = 360,
                .default_frame_duration = 40'000'000ns},
      .audio_tracks = {{.id = 2,
                        .name = "System",
                        .format = naddle::media::PcmSampleFormat::signed_16_le,
                        .sample_rate = 48'000,
                        .channel_count = 2}},
  });
  if (!muxer.start().succeeded) {
    return false;
  }
  const std::vector<std::byte> audio(1'920 * 2 * 2, std::byte{0});  // 40 ms of stereo 16-bit at 48k.
  for (int index = 0; index < 50; ++index) {  // 50 frames * 40 ms = 2 s.
    const auto timestamp = std::chrono::nanoseconds{index * 40'000'000LL};
    const bool key = index % 12 == 0;  // ~ every 480 ms.
    if (!muxer.write_packet({.track_id = 1, .timestamp = timestamp, .duration = 40'000'000ns,
                             .data = key ? keyframe() : inter_frame(), .keyframe = key})
             .succeeded) {
      return false;
    }
    if (!muxer.write_packet({.track_id = 2, .timestamp = timestamp, .duration = 40'000'000ns,
                             .data = audio, .keyframe = false})
             .succeeded) {
      return false;
    }
  }
  return muxer.finalize().succeeded;
}

void test_reader_round_trips_tracks_and_blocks() {
  const auto path = std::filesystem::temp_directory_path() /
                    ("naddle-reader-" + std::to_string(GetCurrentProcessId()) + ".mkv");
  std::error_code error;
  std::filesystem::remove(path, error);
  expect(write_source(path), "the source clip is written");

  const auto contents = naddle::media::read_matroska_file(path);
  expect(contents.ok, "the reader parses the clip");
  expect(contents.tracks.size() == 2, "both tracks are read");
  expect(contents.blocks.size() == 100, "all video and audio blocks are read");
  bool has_video = false;
  bool has_audio = false;
  for (const auto& track : contents.tracks) {
    has_video = has_video || track.type == 1;
    has_audio = has_audio || (track.type == 2 && track.sample_rate == 48'000 &&
                              track.channel_count == 2);
  }
  expect(has_video && has_audio, "video and audio track descriptions survive the round trip");
  std::filesystem::remove(path, error);
}

void test_trim_produces_a_shorter_valid_clip() {
  const auto source = std::filesystem::temp_directory_path() /
                      ("naddle-trim-src-" + std::to_string(GetCurrentProcessId()) + ".mkv");
  const auto output = std::filesystem::temp_directory_path() /
                      ("naddle-trim-out-" + std::to_string(GetCurrentProcessId()) + ".mkv");
  std::error_code error;
  std::filesystem::remove(source, error);
  std::filesystem::remove(output, error);
  expect(write_source(source), "the source clip is written");

  // Keep the second half; the trim should snap back to the keyframe covering t=1s.
  const auto result = naddle::media::trim_clip({.input = source,
                                                .output = output,
                                                .trim_in = 1'000'000'000ns,
                                                .trim_out = 2'000'000'000ns});
  expect(result.succeeded, "the trim succeeds");
  if (result.succeeded) {
    const auto report = naddle::media::validate_matroska_segment(output);
    expect(report.valid, "the trimmed clip validates");
    expect(report.video_track_count == 1 && report.audio_track_count == 1,
           "the trimmed clip keeps both tracks");
    expect(report.duration_ns > 0 && report.duration_ns < 1'300'000'000ULL,
           "the trimmed clip is about half the original length");
    const auto trimmed = naddle::media::read_matroska_file(output);
    expect(trimmed.ok && !trimmed.blocks.empty(), "the trimmed clip is itself readable");
    expect(trimmed.blocks.front().keyframe, "the trimmed clip starts on a keyframe");
  }
  std::filesystem::remove(source, error);
  std::filesystem::remove(output, error);
}

void test_trim_whole_clip_when_range_covers_everything() {
  const auto source = std::filesystem::temp_directory_path() /
                      ("naddle-trim-full-src-" + std::to_string(GetCurrentProcessId()) + ".mkv");
  const auto output = std::filesystem::temp_directory_path() /
                      ("naddle-trim-full-out-" + std::to_string(GetCurrentProcessId()) + ".mkv");
  std::error_code error;
  std::filesystem::remove(source, error);
  std::filesystem::remove(output, error);
  expect(write_source(source), "the source clip is written");

  const auto result =
      naddle::media::trim_clip({.input = source, .output = output, .trim_in = 0ns, .trim_out = 0ns});
  expect(result.succeeded, "a zero range trims the whole clip");
  std::filesystem::remove(source, error);
  std::filesystem::remove(output, error);
}

}  // namespace

int main() {
  test_reader_round_trips_tracks_and_blocks();
  test_trim_produces_a_shorter_valid_clip();
  test_trim_whole_clip_when_range_covers_everything();
  if (failures == 0) {
    std::cout << "All Naddle clip-editor tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " clip-editor test(s) failed.\n";
  return EXIT_FAILURE;
}
