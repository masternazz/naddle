#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace naddle::media::detail {

inline void append_big_endian(std::vector<std::byte>& output, const std::uint64_t value,
                              const std::size_t size) {
  for (std::size_t index = size; index > 0; --index) {
    output.push_back(static_cast<std::byte>((value >> ((index - 1) * 8)) & 0xFF));
  }
}

inline void append_id(std::vector<std::byte>& output, const std::uint32_t id) {
  const std::size_t size = id > 0xFFFFFF ? 4 : id > 0xFFFF ? 3 : id > 0xFF ? 2 : 1;
  append_big_endian(output, id, size);
}

[[nodiscard]] inline std::size_t encoded_size_length(const std::uint64_t value) {
  for (std::size_t length = 1; length <= 8; ++length) {
    const std::uint64_t maximum = length == 8 ? (std::uint64_t{1} << 56) - 2
                                              : (std::uint64_t{1} << (length * 7)) - 2;
    if (value <= maximum) {
      return length;
    }
  }
  return 0;
}

inline bool append_size(std::vector<std::byte>& output, const std::uint64_t value) {
  const std::size_t length = encoded_size_length(value);
  if (length == 0) {
    return false;
  }
  const std::uint64_t encoded = value | (std::uint64_t{1} << (length * 7));
  append_big_endian(output, encoded, length);
  return true;
}

inline bool append_fixed_size_8(std::vector<std::byte>& output, const std::uint64_t value) {
  if (value > (std::uint64_t{1} << 56) - 2) {
    return false;
  }
  append_big_endian(output, value | (std::uint64_t{1} << 56), 8);
  return true;
}

[[nodiscard]] inline std::vector<std::byte> element(const std::uint32_t id,
                                                    const std::span<const std::byte> payload) {
  std::vector<std::byte> output;
  append_id(output, id);
  append_size(output, payload.size());
  output.insert(output.end(), payload.begin(), payload.end());
  return output;
}

inline void append_element(std::vector<std::byte>& output, const std::uint32_t id,
                           const std::span<const std::byte> payload) {
  const auto encoded = element(id, payload);
  output.insert(output.end(), encoded.begin(), encoded.end());
}

inline void append_uint_element(std::vector<std::byte>& output, const std::uint32_t id,
                                const std::uint64_t value) {
  std::size_t length = 1;
  while (length < 8 && value >= (std::uint64_t{1} << (length * 8))) {
    ++length;
  }
  std::vector<std::byte> payload;
  append_big_endian(payload, value, length);
  append_element(output, id, payload);
}

inline void append_float64_element(std::vector<std::byte>& output, const std::uint32_t id,
                                   const double value) {
  std::vector<std::byte> payload;
  append_big_endian(payload, std::bit_cast<std::uint64_t>(value), 8);
  append_element(output, id, payload);
}

inline void append_string_element(std::vector<std::byte>& output, const std::uint32_t id,
                                  const std::string_view value) {
  std::vector<std::byte> payload;
  payload.reserve(value.size());
  for (const char character : value) {
    payload.push_back(static_cast<std::byte>(character));
  }
  append_element(output, id, payload);
}

}  // namespace naddle::media::detail
