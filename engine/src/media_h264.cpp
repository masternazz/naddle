#include <naddle/media/h264.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace naddle::media {
namespace {

constexpr std::size_t maximum_h264_access_unit_bytes = 16U * 1024U * 1024U;

struct StartCode {
  std::size_t position{};
  std::size_t length{};
};

[[nodiscard]] std::optional<StartCode> find_start_code(const std::span<const std::byte> bytes,
                                                       const std::size_t from) {
  for (std::size_t index = from; index + 3 <= bytes.size(); ++index) {
    if (bytes[index] != std::byte{0} || bytes[index + 1] != std::byte{0}) {
      continue;
    }
    if (bytes[index + 2] == std::byte{1}) {
      return StartCode{.position = index, .length = 3};
    }
    if (index + 4 <= bytes.size() && bytes[index + 2] == std::byte{0} &&
        bytes[index + 3] == std::byte{1}) {
      return StartCode{.position = index, .length = 4};
    }
  }
  return std::nullopt;
}

void append_u32_be(std::vector<std::byte>& output, const std::uint32_t value) {
  output.push_back(static_cast<std::byte>((value >> 24) & 0xFF));
  output.push_back(static_cast<std::byte>((value >> 16) & 0xFF));
  output.push_back(static_cast<std::byte>((value >> 8) & 0xFF));
  output.push_back(static_cast<std::byte>(value & 0xFF));
}

void assign_error(std::string* error, const std::string_view detail) {
  if (error != nullptr) {
    *error = detail;
  }
}

}  // namespace

bool H264ParseResult::succeeded() const {
  return error.empty();
}

H264ParseResult parse_annex_b_access_unit(const std::span<const std::byte> annex_b) {
  if (annex_b.empty() || annex_b.size() > maximum_h264_access_unit_bytes) {
    return H264ParseResult{.error = "Annex-B access unit is empty or exceeds 16 MiB."};
  }
  const auto first_start = find_start_code(annex_b, 0);
  if (!first_start) {
    return H264ParseResult{.error = "Annex-B access unit has no start code."};
  }
  for (std::size_t index = 0; index < first_start->position; ++index) {
    if (annex_b[index] != std::byte{0}) {
      return H264ParseResult{.error = "Nonzero bytes precede the first Annex-B start code."};
    }
  }

  H264AccessUnit access_unit;
  auto current = first_start;
  while (current) {
    const std::size_t nal_start = current->position + current->length;
    const auto next = find_start_code(annex_b, nal_start);
    std::size_t nal_end = next ? next->position : annex_b.size();
    while (nal_end > nal_start && annex_b[nal_end - 1] == std::byte{0}) {
      --nal_end;
    }
    if (nal_end <= nal_start || nal_end - nal_start > std::numeric_limits<std::uint32_t>::max()) {
      return H264ParseResult{.error = "Annex-B access unit contains an empty or oversized NAL."};
    }

    const auto nal = annex_b.subspan(nal_start, nal_end - nal_start);
    const auto nal_type = std::to_integer<std::uint8_t>(nal.front()) & 0x1F;
    if (nal_type == 0 || nal_type >= 24) {
      return H264ParseResult{.error = "Annex-B access unit contains an unsupported NAL type."};
    }
    append_u32_be(access_unit.avcc_payload, static_cast<std::uint32_t>(nal.size()));
    access_unit.avcc_payload.insert(access_unit.avcc_payload.end(), nal.begin(), nal.end());
    if (nal_type == 7) {
      access_unit.sequence_parameter_sets.emplace_back(nal.begin(), nal.end());
    } else if (nal_type == 8) {
      access_unit.picture_parameter_sets.emplace_back(nal.begin(), nal.end());
    } else if (nal_type == 5) {
      access_unit.contains_idr = true;
    }
    current = next;
  }
  return H264ParseResult{.access_unit = std::move(access_unit)};
}

std::optional<std::vector<std::byte>> make_avc_decoder_configuration_record(
    const std::vector<std::vector<std::byte>>& sequence_parameter_sets,
    const std::vector<std::vector<std::byte>>& picture_parameter_sets, std::string* error) {
  if (sequence_parameter_sets.empty() || sequence_parameter_sets.size() > 31 ||
      picture_parameter_sets.empty() || picture_parameter_sets.size() > 255) {
    assign_error(error, "AVC configuration requires 1-31 SPS and 1-255 PPS NAL units.");
    return std::nullopt;
  }
  const auto& first_sps = sequence_parameter_sets.front();
  if (first_sps.size() < 4 || (std::to_integer<std::uint8_t>(first_sps[0]) & 0x1F) != 7) {
    assign_error(error, "First AVC sequence parameter set is malformed.");
    return std::nullopt;
  }

  std::vector<std::byte> output = {
      std::byte{1}, first_sps[1], first_sps[2], first_sps[3], std::byte{0xFF},
      static_cast<std::byte>(0xE0 | sequence_parameter_sets.size()),
  };
  const auto append_parameter_set = [&output, error](const std::vector<std::byte>& parameter_set,
                                                      const std::uint8_t expected_type) {
    if (parameter_set.empty() || parameter_set.size() > std::numeric_limits<std::uint16_t>::max() ||
        (std::to_integer<std::uint8_t>(parameter_set.front()) & 0x1F) != expected_type) {
      assign_error(error, "AVC parameter set has an invalid type or length.");
      return false;
    }
    const auto length = static_cast<std::uint16_t>(parameter_set.size());
    output.push_back(static_cast<std::byte>((length >> 8) & 0xFF));
    output.push_back(static_cast<std::byte>(length & 0xFF));
    output.insert(output.end(), parameter_set.begin(), parameter_set.end());
    return true;
  };
  for (const auto& sps : sequence_parameter_sets) {
    if (!append_parameter_set(sps, 7)) {
      return std::nullopt;
    }
  }
  output.push_back(static_cast<std::byte>(picture_parameter_sets.size()));
  for (const auto& pps : picture_parameter_sets) {
    if (!append_parameter_set(pps, 8)) {
      return std::nullopt;
    }
  }
  return output;
}

bool validate_avc_decoder_configuration_record(const std::span<const std::byte> codec_private,
                                               std::string* error) {
  if (codec_private.size() < 7 || codec_private[0] != std::byte{1} ||
      (std::to_integer<std::uint8_t>(codec_private[4]) & 0x03) != 0x03) {
    assign_error(error, "AVCDecoderConfigurationRecord header is invalid.");
    return false;
  }
  std::size_t position = 6;
  const std::size_t sps_count = std::to_integer<std::uint8_t>(codec_private[5]) & 0x1F;
  if (sps_count == 0) {
    assign_error(error, "AVCDecoderConfigurationRecord contains no SPS.");
    return false;
  }
  const auto consume_sets = [&codec_private, &position](const std::size_t count,
                                                        const std::uint8_t type) {
    for (std::size_t index = 0; index < count; ++index) {
      if (position + 2 > codec_private.size()) {
        return false;
      }
      const std::size_t size =
          (std::to_integer<std::uint8_t>(codec_private[position]) << 8) |
          std::to_integer<std::uint8_t>(codec_private[position + 1]);
      position += 2;
      if (size == 0 || position + size > codec_private.size() ||
          (std::to_integer<std::uint8_t>(codec_private[position]) & 0x1F) != type) {
        return false;
      }
      position += size;
    }
    return true;
  };
  if (!consume_sets(sps_count, 7) || position >= codec_private.size()) {
    assign_error(error, "AVCDecoderConfigurationRecord SPS data is truncated.");
    return false;
  }
  const std::size_t pps_count = std::to_integer<std::uint8_t>(codec_private[position++]);
  if (pps_count == 0 || !consume_sets(pps_count, 8) || position != codec_private.size()) {
    assign_error(error, "AVCDecoderConfigurationRecord PPS data is invalid or has trailing bytes.");
    return false;
  }
  return true;
}

bool avcc_access_unit_contains_idr(const std::span<const std::byte> avcc_payload) {
  std::size_t position = 0;
  while (position + 4 <= avcc_payload.size()) {
    const std::size_t size =
        (static_cast<std::uint32_t>(
             std::to_integer<std::uint8_t>(avcc_payload[position]))
         << 24) |
        (static_cast<std::uint32_t>(
             std::to_integer<std::uint8_t>(avcc_payload[position + 1]))
         << 16) |
        (static_cast<std::uint32_t>(
             std::to_integer<std::uint8_t>(avcc_payload[position + 2]))
         << 8) |
        static_cast<std::uint32_t>(
            std::to_integer<std::uint8_t>(avcc_payload[position + 3]));
    position += 4;
    if (size == 0 || position + size > avcc_payload.size()) {
      return false;
    }
    if ((std::to_integer<std::uint8_t>(avcc_payload[position]) & 0x1F) == 5) {
      return true;
    }
    position += size;
  }
  return false;
}

}  // namespace naddle::media
