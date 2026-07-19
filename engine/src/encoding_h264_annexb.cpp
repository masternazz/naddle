#include <algorithm>
#include <limits>
#include <naddle/encoding/hardware_h264_sample.hpp>

namespace naddle::encoding {
namespace {

constexpr std::byte kZero{0};
constexpr std::byte kOne{1};

void append_start_code(std::vector<std::byte>& output) {
  output.insert(output.end(), {kZero, kZero, kZero, kOne});
}

[[nodiscard]] bool start_code_at(const std::span<const std::byte> bytes, const std::size_t offset,
                                 std::size_t& length) noexcept {
  if (offset + 3 <= bytes.size() && bytes[offset] == kZero && bytes[offset + 1] == kZero &&
      bytes[offset + 2] == kOne) {
    length = 3;
    return true;
  }
  if (offset + 4 <= bytes.size() && bytes[offset] == kZero && bytes[offset + 1] == kZero &&
      bytes[offset + 2] == kZero && bytes[offset + 3] == kOne) {
    length = 4;
    return true;
  }
  return false;
}

[[nodiscard]] std::optional<std::vector<std::byte>> parse_length_prefixed(
    const std::span<const std::byte> sample) {
  std::vector<std::byte> output;
  std::size_t offset = 0;
  while (offset < sample.size()) {
    if (sample.size() - offset < 4) {
      return std::nullopt;
    }
    const auto length =
        (static_cast<std::uint32_t>(std::to_integer<unsigned int>(sample[offset])) << 24U) |
        (static_cast<std::uint32_t>(std::to_integer<unsigned int>(sample[offset + 1])) << 16U) |
        (static_cast<std::uint32_t>(std::to_integer<unsigned int>(sample[offset + 2])) << 8U) |
        static_cast<std::uint32_t>(std::to_integer<unsigned int>(sample[offset + 3]));
    offset += 4;
    if (length == 0 || length > sample.size() - offset) {
      return std::nullopt;
    }
    append_start_code(output);
    output.insert(output.end(), sample.begin() + static_cast<std::ptrdiff_t>(offset),
                  sample.begin() + static_cast<std::ptrdiff_t>(offset + length));
    offset += length;
  }
  return output.empty() ? std::nullopt : std::optional<std::vector<std::byte>>(std::move(output));
}

[[nodiscard]] std::optional<std::vector<std::byte>> parse_avc_configuration(
    const std::span<const std::byte> header) {
  if (header.size() < 7 || header[0] != std::byte{1}) {
    return std::nullopt;
  }

  std::vector<std::byte> output;
  std::size_t offset = 6;
  const auto sps_count = std::to_integer<unsigned int>(header[5]) & 0x1FU;
  if (sps_count == 0) {
    return std::nullopt;
  }

  const auto append_units = [&header, &output, &offset](const unsigned int count) {
    for (unsigned int index = 0; index < count; ++index) {
      if (header.size() - offset < 2) {
        return false;
      }
      const auto length = (std::to_integer<unsigned int>(header[offset]) << 8U) |
                          std::to_integer<unsigned int>(header[offset + 1]);
      offset += 2;
      if (length == 0 || length > header.size() - offset) {
        return false;
      }
      append_start_code(output);
      output.insert(output.end(), header.begin() + static_cast<std::ptrdiff_t>(offset),
                    header.begin() + static_cast<std::ptrdiff_t>(offset + length));
      offset += length;
    }
    return true;
  };

  if (!append_units(sps_count) || offset >= header.size()) {
    return std::nullopt;
  }
  const auto pps_count = std::to_integer<unsigned int>(header[offset++]);
  if (pps_count == 0 || !append_units(pps_count)) {
    return std::nullopt;
  }
  return output;
}

}  // namespace

std::string validate_hardware_h264_sample_options(const HardwareH264SampleOptions& options) {
  if (options.output_path.empty()) {
    return "An output path is required.";
  }
  if (options.width < 16 || options.height < 16 || options.width > 8'192 ||
      options.height > 8'192) {
    return "Width and height must be between 16 and 8192 pixels.";
  }
  if ((options.width % 2U) != 0 || (options.height % 2U) != 0) {
    return "NV12 width and height must both be even.";
  }
  if (options.frames_per_second == 0 || options.frames_per_second > 1'000) {
    return "Frame rate must be between 1 and 1000 FPS.";
  }
  if (options.frame_count == 0 || options.frame_count > 1'000) {
    return "Frame count must be between 1 and 1000.";
  }
  if (options.bitrate < 100'000 || options.bitrate > 1'000'000'000) {
    return "Bitrate must be between 100 Kbit/s and 1 Gbit/s.";
  }
  if (options.event_timeout <= std::chrono::milliseconds::zero() ||
      options.event_timeout > std::chrono::minutes(2)) {
    return "Event timeout must be greater than zero and no more than two minutes.";
  }
  return {};
}

std::optional<std::vector<std::byte>> normalize_h264_sample_to_annex_b(
    const std::span<const std::byte> sample) {
  if (sample.empty()) {
    return std::nullopt;
  }
  std::size_t start_length = 0;
  if (start_code_at(sample, 0, start_length)) {
    const auto inspection = inspect_annex_b_h264(sample);
    if (inspection.nal_unit_count == 0) {
      return std::nullopt;
    }
    return std::vector<std::byte>(sample.begin(), sample.end());
  }
  return parse_length_prefixed(sample);
}

std::optional<std::vector<std::byte>> normalize_h264_sequence_header_to_annex_b(
    const std::span<const std::byte> sequence_header) {
  if (sequence_header.empty()) {
    return std::vector<std::byte>{};
  }
  std::size_t start_length = 0;
  if (start_code_at(sequence_header, 0, start_length)) {
    return std::vector<std::byte>(sequence_header.begin(), sequence_header.end());
  }
  return parse_avc_configuration(sequence_header);
}

AnnexBInspection inspect_annex_b_h264(const std::span<const std::byte> bytes) {
  AnnexBInspection result;
  if (bytes.empty()) {
    result.detail = "The elementary stream is empty.";
    return result;
  }

  std::size_t offset = 0;
  while (offset < bytes.size()) {
    std::size_t start_length = 0;
    while (offset < bytes.size() && !start_code_at(bytes, offset, start_length)) {
      ++offset;
    }
    if (offset == bytes.size()) {
      break;
    }
    const std::size_t nal_start = offset + start_length;
    std::size_t next = nal_start;
    std::size_t ignored_length = 0;
    while (next < bytes.size() && !start_code_at(bytes, next, ignored_length)) {
      ++next;
    }
    if (nal_start >= next) {
      offset = next;
      continue;
    }

    ++result.nal_unit_count;
    const auto nal_type = std::to_integer<unsigned int>(bytes[nal_start]) & 0x1FU;
    switch (nal_type) {
      case 1:
        result.has_non_idr_frame = true;
        ++result.access_unit_count;
        break;
      case 5:
        result.has_idr_frame = true;
        ++result.access_unit_count;
        break;
      case 7:
        result.has_sequence_parameter_set = true;
        break;
      case 8:
        result.has_picture_parameter_set = true;
        break;
      default:
        break;
    }
    offset = next;
  }

  const bool has_frame = result.has_idr_frame || result.has_non_idr_frame;
  result.valid = result.has_sequence_parameter_set && result.has_picture_parameter_set && has_frame;
  if (!result.has_sequence_parameter_set) {
    result.detail = "Annex-B output does not contain an SPS.";
  } else if (!result.has_picture_parameter_set) {
    result.detail = "Annex-B output does not contain a PPS.";
  } else if (!has_frame) {
    result.detail = "Annex-B output does not contain a VCL frame.";
  }
  return result;
}

const char* to_string(const HardwareSampleStatus status) noexcept {
  switch (status) {
    case HardwareSampleStatus::Succeeded:
      return "succeeded";
    case HardwareSampleStatus::InvalidOptions:
      return "invalid_options";
    case HardwareSampleStatus::HardwareUnavailable:
      return "hardware_unavailable";
    case HardwareSampleStatus::UnsupportedConfiguration:
      return "unsupported_configuration";
    case HardwareSampleStatus::TimedOut:
      return "timed_out";
    case HardwareSampleStatus::EncodeFailed:
      return "encode_failed";
    case HardwareSampleStatus::OutputValidationFailed:
      return "output_validation_failed";
    case HardwareSampleStatus::FileWriteFailed:
      return "file_write_failed";
  }
  return "unknown";
}

}  // namespace naddle::encoding
