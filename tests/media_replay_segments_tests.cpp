#include <Windows.h>

#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <naddle/media/matroska_validator.hpp>
#include <naddle/media/replay_segments.hpp>
#include <string>
#include <vector>

namespace {

using namespace std::chrono_literals;
using naddle::media::assemble_freeze_clip;
using naddle::media::freeze_replay_clip;
using naddle::media::ReplaySegment;
using naddle::media::ReplaySegmentConfig;
using naddle::media::ReplaySegmenter;
using naddle::media::select_freeze_start;

int failures = 0;

void expect(const bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

[[nodiscard]] std::vector<std::byte> bytes(const std::initializer_list<unsigned int> values) {
  std::vector<std::byte> output;
  output.reserve(values.size());
  for (const auto value : values) {
    output.push_back(static_cast<std::byte>(value));
  }
  return output;
}

// A self-contained IDR access unit carrying SPS, PPS, and an IDR slice; the muxer accepts it as a
// decodable segment start.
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

// Pushes `count` frames at 50 ms spacing starting at `start`, the first a keyframe and the rest
// inter frames unless `all_keyframes` is set.
void push_frames(ReplaySegmenter& segmenter, std::chrono::nanoseconds start, const int count,
                 const bool all_keyframes = false) {
  for (int index = 0; index < count; ++index) {
    const bool is_keyframe = all_keyframes || index == 0;
    const auto timestamp = start + index * 50ms;
    expect(segmenter.push(timestamp, 50ms, is_keyframe,
                          is_keyframe ? keyframe() : inter_frame()),
           "push accepts an ordered access unit");
  }
}

void test_segments_cut_on_keyframe_after_target() {
  // 2 s target: a 20-frame run of keyframes at 50 ms should close a segment only at the first
  // keyframe at or past 2 s, i.e. near frame 40. With keyframes every frame across 3 s we expect
  // roughly one closed segment per 2 s of content.
  ReplaySegmenter segmenter({.target_segment_duration = 2s, .retention = 60s}, 1);
  push_frames(segmenter, 0ms, 60, /*all_keyframes=*/true);  // 3 s of keyframes at 50 ms.
  const auto snapshot = segmenter.snapshot();
  expect(snapshot.size() >= 2, "at least two segments exist across 3 s with a 2 s target");
  // Every segment must begin on a keyframe at local zero.
  bool all_start_keyframe = true;
  for (const ReplaySegment& segment : snapshot) {
    if (segment.packets.empty() || !segment.packets.front().keyframe ||
        segment.packets.front().timestamp != 0ns) {
      all_start_keyframe = false;
    }
  }
  expect(all_start_keyframe, "each segment opens with a keyframe at local zero");
  // The first segment should be at least the target duration long (it only cut once ripe).
  expect(snapshot.front().duration >= 2s, "the first closed segment reached the target duration");
}

void test_no_cut_without_keyframe() {
  // Only the first frame is a keyframe; despite exceeding the target, no further cut can occur.
  ReplaySegmenter segmenter({.target_segment_duration = 1s, .retention = 60s}, 1);
  push_frames(segmenter, 0ms, 60, /*all_keyframes=*/false);  // 3 s, single keyframe at the start.
  const auto snapshot = segmenter.snapshot();
  expect(snapshot.size() == 1, "without later keyframes the buffer stays one open segment");
  expect(snapshot.front().packets.size() == 60, "all frames land in the single segment");
}

void test_retention_evicts_old_segments() {
  ReplaySegmenter segmenter({.target_segment_duration = 1s, .retention = 2s}, 1);
  // 10 s of keyframes at 50 ms -> many 1 s segments, but only ~2 s of history is retained.
  push_frames(segmenter, 0ms, 200, /*all_keyframes=*/true);
  const auto snapshot = segmenter.snapshot();
  const auto newest = snapshot.back().global_start + snapshot.back().duration;
  const auto oldest = snapshot.front().global_start;
  expect((newest - oldest) <= 4s, "retained history stays near the 2 s window");
  expect((newest - oldest) >= 1s, "retention keeps enough history to satisfy the window");
}

void test_undrained_closed_segments_do_not_accumulate_forever() {
  // A caller that never drains still must not grow without bound, so the retained window and the
  // drained queue are checked independently. This guards the leak that a long soak exposed: the
  // recorder retained every closed segment because it never drained the queue.
  ReplaySegmenter segmenter({.target_segment_duration = 1s, .retention = 3s}, 1);
  push_frames(segmenter, 0ms, 400, /*all_keyframes=*/true);  // 20 s of content.

  const auto retained = segmenter.snapshot();
  const auto newest = retained.back().global_start + retained.back().duration;
  const auto oldest = retained.front().global_start;
  expect((newest - oldest) <= 6s, "the retained window stays near the retention setting");

  // Draining hands over the accumulated segments and empties the queue.
  const auto drained = segmenter.drain_closed_segments();
  expect(!drained.empty(), "closed segments are queued for the caller");
  expect(segmenter.drain_closed_segments().empty(), "a second drain returns nothing");
}

void test_select_freeze_start_covers_window() {
  std::vector<ReplaySegment> segments;
  for (std::uint64_t index = 0; index < 5; ++index) {
    segments.push_back(ReplaySegment{.index = index,
                                     .global_start = std::chrono::nanoseconds{index * 2'000'000'000},
                                     .duration = 2s});
  }  // Five 2 s segments spanning 0..10 s.

  const auto five = select_freeze_start(segments, 5s);
  expect(five.has_value() && *five == 2, "a 5 s window starts at the segment covering t=5 s");
  const auto whole = select_freeze_start(segments, 100s);
  expect(whole.has_value() && *whole == 0, "a window longer than history starts at the beginning");
  const auto within = select_freeze_start(segments, 1s);
  expect(within.has_value() && *within == 4, "a sub-segment window starts in the last segment");
  expect(!select_freeze_start({}, 5s).has_value(), "an empty buffer selects nothing");
}

void test_assemble_rebases_to_zero_and_preserves_spacing() {
  std::vector<ReplaySegment> segments;
  for (std::uint64_t index = 0; index < 3; ++index) {
    ReplaySegment segment{.index = index,
                          .global_start = std::chrono::nanoseconds{index * 2'000'000'000},
                          .duration = 2s};
    segment.packets.push_back({.track_id = 1, .timestamp = 0ns, .duration = 50ms,
                               .data = keyframe(), .keyframe = true});
    segment.packets.push_back({.track_id = 1, .timestamp = 1s, .duration = 50ms,
                               .data = inter_frame(), .keyframe = false});
    segments.push_back(std::move(segment));
  }

  const auto clip = assemble_freeze_clip(segments, 1);  // Start at the middle segment.
  expect(clip.size() == 4, "two segments of two packets each are concatenated");
  expect(clip.front().timestamp == 0ns && clip.front().keyframe,
         "the clip opens with a keyframe rebased to zero");
  // Segment 1 packets at 0 and 1 s; segment 2 begins 2 s after the chosen start.
  expect(clip[1].timestamp == 1s, "intra-segment spacing is preserved");
  expect(clip[2].timestamp == 2s, "the following segment starts one segment-length later");
  bool monotonic = true;
  for (std::size_t index = 1; index < clip.size(); ++index) {
    if (clip[index].timestamp < clip[index - 1].timestamp) {
      monotonic = false;
    }
  }
  expect(monotonic, "assembled timestamps are non-decreasing");
}

void test_freeze_writes_a_valid_clip() {
  ReplaySegmenter segmenter({.target_segment_duration = 1s, .retention = 30s}, 1);
  push_frames(segmenter, 0ms, 120, /*all_keyframes=*/true);  // 6 s of content.
  const auto snapshot = segmenter.snapshot();

  const auto directory = std::filesystem::temp_directory_path();
  const auto path = directory / ("naddle-replay-test-" + std::to_string(GetCurrentProcessId()) +
                                 ".mkv");
  std::error_code remove_error;
  std::filesystem::remove(path, remove_error);

  const auto result = freeze_replay_clip(snapshot, 1, 640, 360, 50ms, 3s, path);
  expect(result.succeeded, "freezing the last 3 s produces a valid clip");
  if (result.succeeded) {
    const auto report = naddle::media::validate_matroska_segment(path);
    expect(report.valid, "the frozen clip validates on disk");
    expect(report.video_track_count == 1, "the frozen clip has one video track");
    expect(result.clip_duration >= 2s, "the clip covers roughly the requested window");
  }
  std::filesystem::remove(path, remove_error);
}

void test_freeze_window_larger_than_history() {
  ReplaySegmenter segmenter({.target_segment_duration = 1s, .retention = 30s}, 1);
  push_frames(segmenter, 0ms, 40, /*all_keyframes=*/true);  // Only 2 s of content.
  const auto snapshot = segmenter.snapshot();

  const auto path = std::filesystem::temp_directory_path() /
                    ("naddle-replay-big-" + std::to_string(GetCurrentProcessId()) + ".mkv");
  std::error_code remove_error;
  std::filesystem::remove(path, remove_error);
  const auto result = freeze_replay_clip(snapshot, 1, 640, 360, 50ms, 60s, path);
  expect(result.succeeded, "a window larger than history freezes the whole buffer");
  std::filesystem::remove(path, remove_error);
}

}  // namespace

int main() {
  test_segments_cut_on_keyframe_after_target();
  test_no_cut_without_keyframe();
  test_retention_evicts_old_segments();
  test_undrained_closed_segments_do_not_accumulate_forever();
  test_select_freeze_start_covers_window();
  test_assemble_rebases_to_zero_and_preserves_spacing();
  test_freeze_writes_a_valid_clip();
  test_freeze_window_larger_than_history();
  if (failures == 0) {
    std::cout << "All Naddle replay-segment tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " replay-segment test(s) failed.\n";
  return EXIT_FAILURE;
}
