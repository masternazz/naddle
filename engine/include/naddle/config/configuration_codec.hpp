#pragma once

#include <cstddef>
#include <cstdint>
#include <naddle/config/profiles.hpp>
#include <naddle/input/hotkey.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace naddle::config {

inline constexpr std::uint32_t current_configuration_format = 2;

struct ConfigurationDocument {
  std::uint32_t format_version{current_configuration_format};
  AppSettings settings;
  std::vector<input::ReplayHotkeyBinding> replay_hotkeys{input::default_replay_hotkeys()};
  std::vector<GameProfile> profiles;
};

enum class ConfigurationCodecErrorCode : std::uint8_t {
  invalid_utf8,
  invalid_header,
  malformed_line,
  duplicate_field,
  missing_field,
  unknown_field,
  invalid_value,
  unsupported_version,
  validation_failed,
  input_too_large,
};

struct ConfigurationCodecError {
  ConfigurationCodecErrorCode code{ConfigurationCodecErrorCode::invalid_value};
  std::size_t line{};
  std::string field;
  std::string message;
};

struct ConfigurationDecodeResult {
  std::optional<ConfigurationDocument> document;
  std::optional<ConfigurationCodecError> error;

  [[nodiscard]] explicit operator bool() const noexcept {
    return document.has_value();
  }
};

struct ConfigurationEncodeResult {
  std::string text;
  std::optional<ConfigurationCodecError> error;

  [[nodiscard]] explicit operator bool() const noexcept {
    return !error.has_value();
  }
};

[[nodiscard]] std::vector<ValidationIssue> validate_configuration(
    const ConfigurationDocument& document);
[[nodiscard]] ConfigurationEncodeResult encode_configuration(const ConfigurationDocument& document);
[[nodiscard]] ConfigurationDecodeResult decode_configuration(std::string_view text);

}  // namespace naddle::config
