#include <algorithm>
#include <bit>
#include <cmath>
#include <naddle/media/pcm_convert.hpp>

namespace naddle::media {
namespace {

// Reads one sample of the given format at byte offset as a normalized float in roughly [-1, 1].
[[nodiscard]] float read_sample(const std::vector<std::byte>& samples, const std::size_t offset,
                                const PcmSampleFormat format) {
  switch (format) {
    case PcmSampleFormat::signed_16_le: {
      const auto low = std::to_integer<std::uint8_t>(samples[offset]);
      const auto high = std::to_integer<std::uint8_t>(samples[offset + 1]);
      const auto value = static_cast<std::int16_t>((high << 8) | low);
      return static_cast<float>(value) / 32'768.0F;
    }
    case PcmSampleFormat::signed_24_le: {
      std::int32_t value = (std::to_integer<std::int32_t>(samples[offset]) << 8) |
                           (std::to_integer<std::int32_t>(samples[offset + 1]) << 16) |
                           (std::to_integer<std::int32_t>(samples[offset + 2]) << 24);
      value >>= 8;  // Sign-extend the 24-bit value.
      return static_cast<float>(value) / 8'388'608.0F;
    }
    case PcmSampleFormat::signed_32_le: {
      std::uint32_t bits = 0;
      for (std::size_t index = 0; index < 4; ++index) {
        bits |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(samples[offset + index]))
                << (index * 8);
      }
      return static_cast<float>(static_cast<std::int32_t>(bits)) / 2'147'483'648.0F;
    }
    case PcmSampleFormat::float_32_le: {
      std::uint32_t bits = 0;
      for (std::size_t index = 0; index < 4; ++index) {
        bits |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(samples[offset + index]))
                << (index * 8);
      }
      return std::bit_cast<float>(bits);
    }
  }
  return 0.0F;
}

[[nodiscard]] std::int16_t to_int16(const float value) {
  const float clamped = std::clamp(value, -1.0F, 1.0F);
  return static_cast<std::int16_t>(std::lround(clamped * 32'767.0F));
}

}  // namespace

std::vector<std::int16_t> convert_pcm_to_export_format(const std::vector<std::byte>& samples,
                                                       const PcmSampleFormat format,
                                                       const std::uint32_t sample_rate,
                                                       const std::uint16_t channel_count) {
  std::vector<std::int16_t> output;
  if (channel_count == 0 || sample_rate == 0) {
    return output;
  }
  const std::size_t bytes_per_sample = pcm_bytes_per_sample(format);
  const std::size_t frame_size = bytes_per_sample * channel_count;
  if (frame_size == 0 || samples.size() < frame_size) {
    return output;
  }
  const std::size_t input_frames = samples.size() / frame_size;

  // Downmix every input frame to a stereo float pair first, then resample that stereo stream.
  std::vector<float> left(input_frames);
  std::vector<float> right(input_frames);
  for (std::size_t frame = 0; frame < input_frames; ++frame) {
    const std::size_t base = frame * frame_size;
    if (channel_count == 1) {
      const float value = read_sample(samples, base, format);
      left[frame] = value;
      right[frame] = value;
    } else {
      // First two channels drive the stereo image; any further channels fold into both sides.
      float left_sum = read_sample(samples, base, format);
      float right_sum = read_sample(samples, base + bytes_per_sample, format);
      for (std::uint16_t channel = 2; channel < channel_count; ++channel) {
        const float extra = read_sample(samples, base + channel * bytes_per_sample, format) * 0.5F;
        left_sum += extra;
        right_sum += extra;
      }
      left[frame] = left_sum;
      right[frame] = right_sum;
    }
  }

  if (sample_rate == export_sample_rate) {
    output.reserve(input_frames * 2);
    for (std::size_t frame = 0; frame < input_frames; ++frame) {
      output.push_back(to_int16(left[frame]));
      output.push_back(to_int16(right[frame]));
    }
    return output;
  }

  // Linear resample the stereo stream to the export rate.
  const double ratio = static_cast<double>(export_sample_rate) / static_cast<double>(sample_rate);
  const auto output_frames = static_cast<std::size_t>(static_cast<double>(input_frames) * ratio);
  output.reserve(output_frames * 2);
  for (std::size_t frame = 0; frame < output_frames; ++frame) {
    const double source = static_cast<double>(frame) / ratio;
    const auto index = static_cast<std::size_t>(source);
    const double fraction = source - static_cast<double>(index);
    const std::size_t next = std::min(index + 1, input_frames - 1);
    const float left_value = static_cast<float>(left[index] * (1.0 - fraction) +
                                                left[next] * fraction);
    const float right_value = static_cast<float>(right[index] * (1.0 - fraction) +
                                                 right[next] * fraction);
    output.push_back(to_int16(left_value));
    output.push_back(to_int16(right_value));
  }
  return output;
}

}  // namespace naddle::media
