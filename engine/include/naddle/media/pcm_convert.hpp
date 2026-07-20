#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <naddle/media/packet.hpp>
#include <vector>

namespace naddle::media {

// The canonical audio format for MP4/AAC export: 16-bit signed little-endian, 48 kHz, stereo.
inline constexpr std::uint32_t export_sample_rate = 48'000;
inline constexpr std::uint16_t export_channel_count = 2;

// Converts an interleaved PCM buffer of any supported format, sample rate, and channel count into
// interleaved 16-bit stereo at 48 kHz, ready for the AAC encoder. Extra channels are downmixed to
// stereo, fewer channels are spread across both, and the sample rate is linearly resampled. Returns
// interleaved int16 samples (two per output frame).
[[nodiscard]] std::vector<std::int16_t> convert_pcm_to_export_format(
    const std::vector<std::byte>& samples, PcmSampleFormat format, std::uint32_t sample_rate,
    std::uint16_t channel_count);

// One source feeding the compatibility mix: export-format samples plus where the source starts
// relative to the clip's zero point.
struct MixSource {
  std::vector<std::int16_t> samples;
  std::chrono::nanoseconds offset{};
  // Linear gain applied while mixing. 1.0 leaves the source unchanged; 0.0 mutes it.
  double gain{1.0};
};

// Converts a decibel adjustment into the linear gain the mixer applies.
[[nodiscard]] double gain_from_decibels(double decibels);

// Sums every source into one interleaved 16-bit stereo 48 kHz buffer beginning at the clip's zero
// point, padding each source by its offset and clamping on overflow. This is the combined track that
// ordinary players and MP4 exports use, so game audio and voice are both audible without the player
// having to pick a track.
[[nodiscard]] std::vector<std::int16_t> mix_export_audio(const std::vector<MixSource>& sources);

// Converts an interleaved 16-bit stereo 48 kHz buffer into muxer packets of roughly the requested
// duration, stamped from start_timestamp onward.
[[nodiscard]] std::vector<EncodedPacket> packetize_export_audio(
    const std::vector<std::int16_t>& samples, TrackId track_id,
    std::chrono::nanoseconds start_timestamp, std::chrono::nanoseconds packet_duration);

}  // namespace naddle::media
