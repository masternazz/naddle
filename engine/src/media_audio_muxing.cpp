#include <algorithm>
#include <naddle/media/audio_muxing.hpp>
#include <utility>

namespace naddle::media {

AudioRebaseResult rebase_audio_track(const TrackId track_id, const std::uint32_t sample_rate,
                                     std::vector<RawAudioPacket> raw,
                                     const std::chrono::nanoseconds video_epoch) {
  AudioRebaseResult result;
  if (sample_rate == 0) {
    return result;
  }
  result.packets.reserve(raw.size());
  // Shared-mode WASAPI capture is a continuous PCM stream, so once a track is anchored its packets
  // are laid end to end by accumulated duration. Per-packet QPC stamps drift by fractions of a
  // buffer against their exact frame-count durations, which the muxer would reject as overlap; a
  // contiguous timeline both avoids that and reflects the real gapless audio.
  bool anchored = false;
  std::chrono::nanoseconds next_timestamp{};
  for (RawAudioPacket& packet : raw) {
    if (packet.frame_count == 0 || packet.samples.empty()) {
      continue;
    }
    if (!anchored) {
      const auto rebased = packet.capture_timestamp - video_epoch;
      if (rebased < std::chrono::nanoseconds::zero()) {
        ++result.dropped_before_epoch;
        continue;
      }
      next_timestamp = rebased;
      anchored = true;
    }
    // Match the muxer's expected-duration rounding exactly so the packet is not rejected.
    const std::uint64_t expected_ns =
        (static_cast<std::uint64_t>(packet.frame_count) * 1'000'000'000ULL + sample_rate / 2) /
        sample_rate;
    const std::chrono::nanoseconds duration{static_cast<std::int64_t>(expected_ns)};
    result.packets.push_back(EncodedPacket{
        .track_id = track_id,
        .timestamp = next_timestamp,
        .duration = duration,
        .data = std::move(packet.samples),
        .keyframe = false,
    });
    next_timestamp += duration;
  }
  return result;
}

void append_audio_packet(std::vector<EncodedPacket>& track_packets, EncodedPacket packet) {
  if (!track_packets.empty()) {
    const EncodedPacket& previous = track_packets.back();
    packet.timestamp = std::max(packet.timestamp, previous.timestamp + previous.duration);
  }
  track_packets.push_back(std::move(packet));
}

std::vector<EncodedPacket> slice_audio_for_clip(const std::vector<EncodedPacket>& track_packets,
                                                const std::chrono::nanoseconds clip_zero) {
  std::vector<EncodedPacket> clip;
  clip.reserve(track_packets.size());
  for (const EncodedPacket& packet : track_packets) {
    if (packet.timestamp < clip_zero) {
      continue;
    }
    EncodedPacket shifted = packet;
    shifted.timestamp = packet.timestamp - clip_zero;
    clip.push_back(std::move(shifted));
  }
  return clip;
}

std::vector<EncodedPacket> order_packets_for_muxer(std::vector<EncodedPacket> packets) {
  std::stable_sort(packets.begin(), packets.end(),
                   [](const EncodedPacket& left, const EncodedPacket& right) {
                     if (left.timestamp != right.timestamp) {
                       return left.timestamp < right.timestamp;
                     }
                     return left.track_id < right.track_id;
                   });
  return packets;
}

}  // namespace naddle::media
