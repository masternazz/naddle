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

double gain_from_decibels(const double decibels) {
  return std::pow(10.0, decibels / 20.0);
}

std::vector<std::int16_t> mix_export_audio(const std::vector<MixSource>& sources) {
  // Every source is already 48 kHz stereo, so an offset in nanoseconds maps to a whole number of
  // interleaved samples.
  const auto offset_samples = [](const std::chrono::nanoseconds offset) -> std::size_t {
    if (offset <= std::chrono::nanoseconds::zero()) {
      return 0;
    }
    const auto frames = static_cast<std::size_t>(offset.count() *
                                                 static_cast<std::int64_t>(export_sample_rate) /
                                                 1'000'000'000LL);
    return frames * export_channel_count;
  };

  std::size_t total = 0;
  for (const MixSource& source : sources) {
    total = std::max(total, offset_samples(source.offset) + source.samples.size());
  }
  std::vector<std::int32_t> accumulator(total, 0);
  for (const MixSource& source : sources) {
    if (source.gain == 0.0) {
      continue;  // Muted sources contribute nothing.
    }
    const std::size_t base = offset_samples(source.offset);
    for (std::size_t index = 0; index < source.samples.size(); ++index) {
      accumulator[base + index] +=
          static_cast<std::int32_t>(source.samples[index] * source.gain);
    }
  }

  std::vector<std::int16_t> mixed(total);
  for (std::size_t index = 0; index < total; ++index) {
    mixed[index] = static_cast<std::int16_t>(
        std::clamp(accumulator[index], -32'768, 32'767));
  }
  return mixed;
}

std::vector<EncodedPacket> packetize_export_audio(const std::vector<std::int16_t>& samples,
                                                  const TrackId track_id,
                                                  const std::chrono::nanoseconds start_timestamp,
                                                  const std::chrono::nanoseconds packet_duration) {
  std::vector<EncodedPacket> packets;
  if (samples.empty() || packet_duration <= std::chrono::nanoseconds::zero()) {
    return packets;
  }
  const auto frames_per_packet = static_cast<std::size_t>(
      packet_duration.count() * static_cast<std::int64_t>(export_sample_rate) / 1'000'000'000LL);
  if (frames_per_packet == 0) {
    return packets;
  }
  const std::size_t samples_per_packet = frames_per_packet * export_channel_count;

  auto timestamp = start_timestamp;
  for (std::size_t offset = 0; offset < samples.size(); offset += samples_per_packet) {
    const std::size_t count = std::min(samples_per_packet, samples.size() - offset);
    const std::size_t frames = count / export_channel_count;
    if (frames == 0) {
      break;
    }
    // The muxer validates duration against the frame count with this exact rounding.
    const std::uint64_t duration_ns =
        (static_cast<std::uint64_t>(frames) * 1'000'000'000ULL + export_sample_rate / 2) /
        export_sample_rate;

    std::vector<std::byte> data(frames * export_channel_count * sizeof(std::int16_t));
    for (std::size_t index = 0; index < frames * export_channel_count; ++index) {
      const auto value = static_cast<std::uint16_t>(samples[offset + index]);
      data[index * 2] = static_cast<std::byte>(value & 0xFF);
      data[index * 2 + 1] = static_cast<std::byte>((value >> 8) & 0xFF);
    }
    packets.push_back(EncodedPacket{
        .track_id = track_id,
        .timestamp = timestamp,
        .duration = std::chrono::nanoseconds{static_cast<std::int64_t>(duration_ns)},
        .data = std::move(data),
        .keyframe = false,
    });
    timestamp += std::chrono::nanoseconds{static_cast<std::int64_t>(duration_ns)};
  }
  return packets;
}

}  // namespace naddle::media
