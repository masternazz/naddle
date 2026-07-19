#pragma once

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

}  // namespace naddle::media
