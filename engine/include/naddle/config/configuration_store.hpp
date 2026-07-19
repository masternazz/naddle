#pragma once

#include <cstdint>
#include <filesystem>
#include <naddle/config/configuration_codec.hpp>
#include <optional>
#include <string>

namespace naddle::config {

enum class ConfigurationLoadDisposition : std::uint8_t {
  loaded,
  missing_defaults,
  corrupt_defaults,
};

enum class ConfigurationStoreErrorCode : std::uint8_t {
  create_directory_failed,
  open_failed,
  read_failed,
  write_failed,
  flush_failed,
  replace_failed,
  recovery_failed,
  invalid_configuration,
  file_too_large,
};

struct ConfigurationStoreError {
  ConfigurationStoreErrorCode code{ConfigurationStoreErrorCode::open_failed};
  std::uint32_t system_error{};
  std::string message;
};

struct ConfigurationLoadResult {
  ConfigurationDocument document;
  ConfigurationLoadDisposition disposition{ConfigurationLoadDisposition::missing_defaults};
  std::optional<std::filesystem::path> recovered_corrupt_path;
  std::optional<ConfigurationCodecError> codec_error;
  std::optional<ConfigurationStoreError> error;

  // A recovered missing/corrupt file still produces validated defaults that are safe to apply.
  [[nodiscard]] bool can_apply() const noexcept {
    return !error.has_value() || disposition == ConfigurationLoadDisposition::corrupt_defaults;
  }
};

struct ConfigurationSaveResult {
  bool saved{};
  std::optional<ConfigurationCodecError> codec_error;
  std::optional<ConfigurationStoreError> error;
};

class ConfigurationStore final {
 public:
  explicit ConfigurationStore(std::filesystem::path path);

  [[nodiscard]] const std::filesystem::path& path() const noexcept;
  [[nodiscard]] ConfigurationLoadResult load() const;
  [[nodiscard]] ConfigurationSaveResult save(const ConfigurationDocument& document) const;

 private:
  std::filesystem::path path_;
};

}  // namespace naddle::config
