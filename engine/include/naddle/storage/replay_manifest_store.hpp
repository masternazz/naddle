#pragma once

#include <cstddef>
#include <filesystem>
#include <naddle/replay/replay_buffer.hpp>
#include <span>
#include <string>
#include <vector>

namespace naddle::storage {

enum class ManifestStoreError {
  none,
  not_found,
  invalid_data,
  too_large,
  input_output,
};

struct ManifestDecodeResult {
  ManifestStoreError error{ManifestStoreError::none};
  replay::ReplayManifest manifest;
  std::string detail;
};

[[nodiscard]] std::vector<std::byte> encode_replay_manifest(const replay::ReplayManifest& manifest);
[[nodiscard]] ManifestDecodeResult decode_replay_manifest(std::span<const std::byte> bytes);

[[nodiscard]] ManifestStoreError save_replay_manifest_atomic(
    const std::filesystem::path& path, const replay::ReplayManifest& manifest);
[[nodiscard]] ManifestDecodeResult load_replay_manifest(const std::filesystem::path& path);

}  // namespace naddle::storage
