#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace naddle::media {

struct H264AccessUnit {
  std::vector<std::byte> avcc_payload;
  std::vector<std::vector<std::byte>> sequence_parameter_sets;
  std::vector<std::vector<std::byte>> picture_parameter_sets;
  bool contains_idr{};
};

struct H264ParseResult {
  H264AccessUnit access_unit;
  std::string error;

  [[nodiscard]] bool succeeded() const;
};

[[nodiscard]] H264ParseResult parse_annex_b_access_unit(
    std::span<const std::byte> annex_b);
[[nodiscard]] std::optional<std::vector<std::byte>> make_avc_decoder_configuration_record(
    const std::vector<std::vector<std::byte>>& sequence_parameter_sets,
    const std::vector<std::vector<std::byte>>& picture_parameter_sets, std::string* error = nullptr);
[[nodiscard]] bool validate_avc_decoder_configuration_record(std::span<const std::byte> codec_private,
                                                             std::string* error = nullptr);
[[nodiscard]] bool avcc_access_unit_contains_idr(std::span<const std::byte> avcc_payload);

}  // namespace naddle::media
