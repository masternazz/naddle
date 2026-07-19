#include <naddle/media/packet.hpp>

namespace naddle::media {

std::uint16_t pcm_bit_depth(const PcmSampleFormat format) {
  switch (format) {
    case PcmSampleFormat::signed_16_le:
      return 16;
    case PcmSampleFormat::signed_24_le:
      return 24;
    case PcmSampleFormat::signed_32_le:
    case PcmSampleFormat::float_32_le:
      return 32;
    default:
      return 0;
  }
}

std::size_t pcm_bytes_per_sample(const PcmSampleFormat format) {
  return pcm_bit_depth(format) / 8;
}

std::string_view pcm_codec_id(const PcmSampleFormat format) {
  return format == PcmSampleFormat::float_32_le ? "A_PCM/FLOAT/IEEE" : "A_PCM/INT/LIT";
}

std::string_view to_string(const PcmSampleFormat format) {
  switch (format) {
    case PcmSampleFormat::signed_16_le:
      return "signed 16-bit little-endian";
    case PcmSampleFormat::signed_24_le:
      return "signed 24-bit little-endian";
    case PcmSampleFormat::signed_32_le:
      return "signed 32-bit little-endian";
    case PcmSampleFormat::float_32_le:
      return "32-bit IEEE float little-endian";
    default:
      return "unknown";
  }
}

}  // namespace naddle::media
