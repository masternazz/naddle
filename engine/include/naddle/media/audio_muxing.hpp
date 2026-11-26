#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <naddle/media/packet.hpp>
#include <vector>

namespace naddle::media {

// One captured audio buffer before it is rebased onto the recording timeline. The timestamp is in
// the same monotonic QPC-derived domain as Windows Graphics Capture frame times.
struct RawAudioPacket {
  std::chrono::nanoseconds capture_timestamp{};
  std::uint32_t frame_count{};
  std::vector<std::byte> samples;
};

struct AudioRebaseResult {
  std::vector<EncodedPacket> packets;
  // Buffers that began before the video epoch and cannot legally precede the first video packet.
  std::uint64_t dropped_before_epoch{};
};

// Rebases one track's captured buffers against the video epoch (the first video frame's capture
// timestamp) so audio and video share a zero origin. Buffers beginning before the epoch are dropped
// because the muxer forbids audio ahead of the initial H.264 keyframe. Each packet's duration is
// derived from its frame count and sample rate with the exact rounding the muxer validates, so the
// result is accepted without a duration mismatch. Empty or zero-frame buffers are skipped.
[[nodiscard]] AudioRebaseResult rebase_audio_track(TrackId track_id, std::uint32_t sample_rate,
                                                   std::vector<RawAudioPacket> raw,
                                                   std::chrono::nanoseconds video_epoch);

// Appends a live-captured packet to its track. Capture-clock stamps jitter by a fraction of a buffer
// against exact frame-count durations, which the muxer rejects as overlap, so a packet never starts
// before the previous one ends. Real gaps (silence, privacy drops) are preserved.
void append_audio_packet(std::vector<EncodedPacket>& track_packets, EncodedPacket packet);

// Stable-orders packets from every track into one muxer-ready stream: ascending timestamp, ties
// broken by ascending track id so the video keyframe at timestamp zero always leads. Relative order
// within a track is preserved.
[[nodiscard]] std::vector<EncodedPacket> order_packets_for_muxer(std::vector<EncodedPacket> packets);

// Selects the audio packets at or after clip_zero from a track buffer whose packets already carry
// global-timeline timestamps, and rebases them so clip_zero becomes zero. Packets beginning before
// clip_zero are dropped, so a frozen clip's audio never precedes its opening video keyframe.
[[nodiscard]] std::vector<EncodedPacket> slice_audio_for_clip(
    const std::vector<EncodedPacket>& track_packets, std::chrono::nanoseconds clip_zero);

}  // namespace naddle::media
