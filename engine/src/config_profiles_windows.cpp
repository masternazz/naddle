#include <Windows.h>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <limits>
#include <naddle/config/profiles.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace naddle::config {
namespace {

[[nodiscard]] std::wstring normalized_path(const std::filesystem::path& path) {
  return path.lexically_normal().native();
}

[[nodiscard]] bool ordinal_case_insensitive_equal(const std::wstring_view left,
                                                  const std::wstring_view right) noexcept {
  if (left.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
      right.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    return false;
  }
  return CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                              static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

[[nodiscard]] bool paths_equal(const std::filesystem::path& left,
                               const std::filesystem::path& right) {
  return ordinal_case_insensitive_equal(normalized_path(left), normalized_path(right));
}

void add_error(std::vector<ValidationIssue>& issues, std::string field, std::string message) {
  issues.push_back(ValidationIssue{
      .severity = IssueSeverity::error,
      .field = std::move(field),
      .message = std::move(message),
  });
}

[[nodiscard]] std::string profile_field(const std::size_t index, const std::string_view field) {
  return "profiles[" + std::to_string(index) + "]." + std::string(field);
}

[[nodiscard]] bool valid_filename_match(const std::filesystem::path& executable) {
  return !executable.empty() && executable == executable.filename() &&
         !executable.has_parent_path();
}

}  // namespace

std::vector<ValidationIssue> validate_profiles(const std::vector<GameProfile>& profiles) {
  std::vector<ValidationIssue> issues;
  if (profiles.size() > 128) {
    add_error(issues, "profiles", "At most 128 game profiles are supported.");
  }
  for (std::size_t index = 0; index < profiles.size(); ++index) {
    const GameProfile& profile = profiles[index];
    if (profile.name.empty()) {
      add_error(issues, profile_field(index, "name"), "Profile name cannot be empty.");
    }

    switch (profile.match_kind) {
      case ProfileMatchKind::exact_path:
        if (!profile.executable.is_absolute() || profile.executable.filename().empty()) {
          add_error(issues, profile_field(index, "executable"),
                    "Exact-path profiles require a full absolute executable path.");
        }
        break;
      case ProfileMatchKind::filename:
        if (!valid_filename_match(profile.executable)) {
          add_error(issues, profile_field(index, "executable"),
                    "Filename profiles require only a filename such as game.exe.");
        }
        break;
      default:
        add_error(issues, profile_field(index, "match_kind"), "Profile match kind is unsupported.");
        break;
    }

    for (ValidationIssue setting_issue : validate_settings(profile.settings)) {
      setting_issue.field = profile_field(index, "settings." + setting_issue.field);
      issues.push_back(std::move(setting_issue));
    }

    for (std::size_t previous = 0; previous < index; ++previous) {
      const GameProfile& candidate = profiles[previous];
      if (candidate.match_kind == profile.match_kind &&
          paths_equal(candidate.executable, profile.executable)) {
        add_error(issues, profile_field(index, "executable"),
                  "Another profile already uses this case-insensitive executable match.");
        break;
      }
    }
  }
  return issues;
}

EffectiveSettings resolve_effective_settings(const AppSettings& defaults,
                                             const std::vector<GameProfile>& profiles,
                                             const std::filesystem::path& running_executable) {
  for (std::size_t index = 0; index < profiles.size(); ++index) {
    const GameProfile& profile = profiles[index];
    if (profile.match_kind == ProfileMatchKind::exact_path &&
        paths_equal(profile.executable, running_executable)) {
      return {.settings = profile.settings,
              .profile_index = index,
              .match_kind = ProfileMatchKind::exact_path};
    }
  }

  const std::filesystem::path filename = running_executable.filename();
  for (std::size_t index = 0; index < profiles.size(); ++index) {
    const GameProfile& profile = profiles[index];
    if (profile.match_kind == ProfileMatchKind::filename &&
        paths_equal(profile.executable, filename)) {
      return {.settings = profile.settings,
              .profile_index = index,
              .match_kind = ProfileMatchKind::filename};
    }
  }

  return {.settings = defaults};
}

std::string_view to_string(const ProfileMatchKind kind) noexcept {
  switch (kind) {
    case ProfileMatchKind::exact_path:
      return "exact_path";
    case ProfileMatchKind::filename:
      return "filename";
  }
  return "unknown";
}

}  // namespace naddle::config
