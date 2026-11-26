#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <naddle/media/audio_muxing.hpp>
#include <string>
#include <vector>

namespace {

using namespace std::chrono_literals;
using naddle::media::EncodedPacket;
using naddle::media::append_audio_packet;
using naddle::media::order_packets_for_muxer;
using naddle::media::rebase_audio_track;
using naddle::media::RawAudioPacket;
using naddle::media::slice_audio_for_clip;

int failures = 0;

void expect(const bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

[[nodiscard]] RawAudioPacket raw(const std::chrono::nanoseconds timestamp,
                                 const std::uint32_t frames) {
  // Two 32-bit float channels: eight bytes per frame. Exact contents are irrelevant to rebasing.
  return RawAudioPacket{
      .capture_timestamp = timestamp,
      .frame_count = frames,
      .samples = std::vector<std::byte>(static_cast<std::size_t>(frames) * 8U, std::byte{0}),
  };
}

void test_rebase_shifts_to_video_epoch() {
  std::vector<RawAudioPacket> packets;
  packets.push_back(raw(1'000'000'000ns, 480));
  packets.push_back(raw(1'010'000'000ns, 480));
  const auto result = rebase_audio_track(2, 48'000, std::move(packets), 1'000'000'000ns);

  expect(result.packets.size() == 2, "both packets after the epoch are kept");
  expect(result.dropped_before_epoch == 0, "nothing dropped when all packets follow the epoch");
  expect(result.packets.front().timestamp == 0ns, "first packet rebased to zero");
  expect(result.packets.back().timestamp == 10'000'000ns, "second packet keeps its relative offset");
  expect(result.packets.front().track_id == 2, "track id propagates");
  expect(!result.packets.front().keyframe, "audio packets are never keyframes");
  // 480 frames at 48 kHz is exactly 10 ms.
  expect(result.packets.front().duration == 10'000'000ns, "duration derived from frame count");
}

void test_rebase_drops_packets_before_epoch() {
  std::vector<RawAudioPacket> packets;
  packets.push_back(raw(900'000'000ns, 480));   // Before the first video frame.
  packets.push_back(raw(1'000'000'000ns, 480));  // At the epoch.
  const auto result = rebase_audio_track(2, 48'000, std::move(packets), 1'000'000'000ns);

  expect(result.dropped_before_epoch == 1, "the pre-epoch packet is dropped");
  expect(result.packets.size() == 1, "only the on-epoch packet survives");
  expect(result.packets.front().timestamp == 0ns, "survivor rebased to zero");
}

void test_rebase_skips_empty_and_zero_frame_packets() {
  std::vector<RawAudioPacket> packets;
  packets.push_back(raw(1'000'000'000ns, 0));  // Zero frames.
  RawAudioPacket empty;
  empty.capture_timestamp = 1'005'000'000ns;
  empty.frame_count = 480;  // Frame count set but no samples.
  packets.push_back(std::move(empty));
  packets.push_back(raw(1'010'000'000ns, 240));
  const auto result = rebase_audio_track(2, 48'000, std::move(packets), 1'000'000'000ns);

  expect(result.packets.size() == 1, "empty and zero-frame buffers are skipped");
  expect(result.dropped_before_epoch == 0, "skipped buffers are not counted as pre-epoch drops");
  expect(result.packets.front().data.size() == 240U * 8U, "the real buffer is preserved");
}

void test_rebase_produces_contiguous_non_overlapping_timeline() {
  // Capture timestamps jitter around their nominal 10 ms spacing, as real WASAPI stamps do.
  std::vector<RawAudioPacket> packets;
  packets.push_back(raw(1'000'000'000ns, 480));
  packets.push_back(raw(1'009'600'000ns, 480));   // 0.4 ms early.
  packets.push_back(raw(1'020'300'000ns, 480));   // 0.3 ms late.
  const auto result = rebase_audio_track(2, 48'000, std::move(packets), 1'000'000'000ns);

  expect(result.packets.size() == 3, "all three jittery packets are kept");
  bool contiguous = true;
  for (std::size_t index = 1; index < result.packets.size(); ++index) {
    const auto previous_end =
        result.packets[index - 1].timestamp + result.packets[index - 1].duration;
    if (result.packets[index].timestamp < previous_end) {
      contiguous = false;  // Any overlap would be rejected by the muxer.
    }
  }
  expect(contiguous, "consecutive packets never overlap despite jittery capture stamps");
  expect(result.packets[1].timestamp == 10'000'000ns, "packet two follows packet one exactly");
  expect(result.packets[2].timestamp == 20'000'000ns, "packet three follows packet two exactly");
}

void test_slice_audio_drops_before_clip_zero_and_rebases() {
  std::vector<EncodedPacket> track;
  for (int index = 0; index < 5; ++index) {
    track.push_back(EncodedPacket{.track_id = 2, .timestamp = index * 10'000'000ns,
                                  .duration = 10'000'000ns});
  }  // Global-timeline audio at 0, 10, 20, 30, 40 ms.

  const auto clip = slice_audio_for_clip(track, 20'000'000ns);  // Freeze from t=20 ms.
  expect(clip.size() == 3, "packets before the clip origin are dropped");
  expect(clip.front().timestamp == 0ns, "the first kept packet rebases to zero");
  expect(clip.back().timestamp == 20'000'000ns, "later packets keep their relative spacing");
  expect(clip.front().track_id == 2, "the audio track id is preserved");
}

void test_ordering_places_video_keyframe_first() {
  std::vector<EncodedPacket> packets;
  // Audio at exactly zero must never sort ahead of the video keyframe that shares timestamp zero.
  packets.push_back(EncodedPacket{.track_id = 2, .timestamp = 0ns, .duration = 10'000'000ns});
  packets.push_back(EncodedPacket{.track_id = 1, .timestamp = 0ns, .duration = 16'000'000ns,
                                  .keyframe = true});
  packets.push_back(EncodedPacket{.track_id = 3, .timestamp = 5'000'000ns, .duration = 10'000'000ns});
  packets.push_back(EncodedPacket{.track_id = 1, .timestamp = 16'000'000ns, .duration = 16'000'000ns});
  const auto ordered = order_packets_for_muxer(std::move(packets));

  expect(ordered.front().track_id == 1 && ordered.front().timestamp == 0ns,
         "the video keyframe at zero leads the stream");
  bool non_decreasing = true;
  for (std::size_t index = 1; index < ordered.size(); ++index) {
    if (ordered[index].timestamp < ordered[index - 1].timestamp) {
      non_decreasing = false;
    }
  }
  expect(non_decreasing, "timestamps are globally non-decreasing after ordering");
}

}  // namespace

void test_append_removes_jitter_overlap_but_keeps_gaps() {
  std::vector<EncodedPacket> track;
  const auto packet = [](const std::chrono::nanoseconds at) {
    return EncodedPacket{.track_id = 2, .timestamp = at, .duration = 10ms, .data = {std::byte{0}}};
  };
  append_audio_packet(track, packet(0ms));
  append_audio_packet(track, packet(9'999'000ns));  // capture-clock jitter
  append_audio_packet(track, packet(500ms));        // real silence

  expect(track.size() == 3, "every packet is kept");
  expect(track[1].timestamp == 10ms, "a jittered packet starts where the previous one ends");
  expect(track[2].timestamp == 500ms, "a real gap is preserved");
}

int main() {
  test_rebase_shifts_to_video_epoch();
  test_rebase_drops_packets_before_epoch();
  test_rebase_skips_empty_and_zero_frame_packets();
  test_rebase_produces_contiguous_non_overlapping_timeline();
  test_slice_audio_drops_before_clip_zero_and_rebases();
  test_ordering_places_video_keyframe_first();
  test_append_removes_jitter_overlap_but_keeps_gaps();
  if (failures == 0) {
    std::cout << "All Naddle media audio-muxing tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " media audio-muxing test(s) failed.\n";
  return EXIT_FAILURE;
}
