#pragma once

#include <cstddef>
#include <filesystem>
#include <naddle/config/settings.hpp>
#include <optional>
#include <string>
#include <vector>

namespace naddle::config {

enum class ProfileMatchKind : std::uint8_t {
  exact_path,
  filename,
};

struct GameProfile {
  std::string name;
  ProfileMatchKind match_kind{ProfileMatchKind::filename};
  std::filesystem::path executable;
  AppSettings settings;
};

struct EffectiveSettings {
  AppSettings settings;
  std::optional<std::size_t> profile_index;
  std::optional<ProfileMatchKind> match_kind;
};

[[nodiscard]] std::vector<ValidationIssue> validate_profiles(
    const std::vector<GameProfile>& profiles);

// Exact full paths are considered before filename-only matches, independent of profile order.
// Windows path comparisons are ordinal and case-insensitive; paths are normalized lexically but
// are not resolved through the filesystem.
[[nodiscard]] EffectiveSettings resolve_effective_settings(
    const AppSettings& defaults, const std::vector<GameProfile>& profiles,
    const std::filesystem::path& running_executable);

[[nodiscard]] std::string_view to_string(ProfileMatchKind kind) noexcept;

}  // namespace naddle::config
