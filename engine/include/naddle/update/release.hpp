#pragma once

#include <optional>
#include <string_view>

namespace naddle::update {

enum class UpdateDirection { none, upgrade, downgrade, invalid };

// Compares strict major.minor.patch versions. Returns a negative value when left is older, zero
// when equal, positive when newer, and nullopt for tags with prefixes or suffixes.
[[nodiscard]] std::optional<int> compare_versions(std::string_view left,
                                                   std::string_view right) noexcept;
[[nodiscard]] UpdateDirection select_direction(std::string_view installed,
                                               std::string_view selected) noexcept;

}  // namespace naddle::update
