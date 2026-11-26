#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace naddle::update {

enum class UpdateDirection { none, upgrade, downgrade, invalid };

struct ReleaseMetadata {
  std::string version;
  std::string notes_url;
  std::string package_url;
};

// Compares strict major.minor.patch versions. Returns a negative value when left is older, zero
// when equal, positive when newer, and nullopt for tags with prefixes or suffixes.
[[nodiscard]] std::optional<int> compare_versions(std::string_view left,
                                                   std::string_view right) noexcept;
[[nodiscard]] UpdateDirection select_direction(std::string_view installed,
                                               std::string_view selected) noexcept;

// Extracts a release only when its tag is strict major.minor.patch and it has the matching
// Naddle-<version>.zip asset. No network or filesystem action is performed here.
[[nodiscard]] std::optional<ReleaseMetadata> parse_github_release(
    std::string_view response) noexcept;

}  // namespace naddle::update
