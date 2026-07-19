#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <naddle/library/catalog.hpp>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace naddle::library {

inline constexpr std::uint16_t catalog_format_version = 1;
inline constexpr std::size_t maximum_catalog_file_size = 64U * 1024U * 1024U;

enum class CatalogCodecError {
  none,
  invalid_snapshot,
  catalog_too_large,
  truncated,
  bad_magic,
  unsupported_version,
  size_mismatch,
  checksum_mismatch,
  invalid_record,
  duplicate_clip_id,
  invalid_utf8,
};

struct CatalogEncodeResult {
  std::vector<std::byte> bytes;
  CatalogCodecError error{CatalogCodecError::none};
  std::string detail;

  [[nodiscard]] bool succeeded() const;
};

struct CatalogDecodeResult {
  std::optional<CatalogSnapshot> snapshot;
  CatalogCodecError error{CatalogCodecError::none};
  std::string detail;

  [[nodiscard]] bool succeeded() const;
};

[[nodiscard]] CatalogEncodeResult encode_catalog(const CatalogSnapshot& snapshot);
[[nodiscard]] CatalogDecodeResult decode_catalog(std::span<const std::byte> bytes);

enum class CatalogLoadState {
  loaded,
  created_empty,
  quarantined_corrupt,
};

enum class CatalogStoreError {
  none,
  invalid_path,
  validation_failed,
  io_error,
  catalog_too_large,
  quarantine_failed,
  atomic_replace_failed,
};

struct CatalogSaveResult {
  bool saved{};
  CatalogStoreError error{CatalogStoreError::none};
  std::string detail;
};

struct CatalogLoadResult {
  std::optional<CatalogSnapshot> snapshot;
  CatalogLoadState state{CatalogLoadState::loaded};
  CatalogStoreError error{CatalogStoreError::none};
  std::optional<std::filesystem::path> quarantine_path;
  std::string detail;

  [[nodiscard]] bool succeeded() const;
};

class CatalogStore final {
 public:
  explicit CatalogStore(std::filesystem::path catalog_path);

  [[nodiscard]] const std::filesystem::path& path() const;
  [[nodiscard]] CatalogSaveResult save(const CatalogSnapshot& snapshot) const;
  // Missing catalogs become an atomically written empty catalog. Corrupt catalogs are renamed to a
  // unique same-directory quarantine path before a new empty catalog is written.
  [[nodiscard]] CatalogLoadResult load_or_create() const;

 private:
  std::filesystem::path path_;
};

[[nodiscard]] std::string_view to_string(CatalogCodecError error);
[[nodiscard]] std::string_view to_string(CatalogLoadState state);
[[nodiscard]] std::string_view to_string(CatalogStoreError error);

}  // namespace naddle::library
