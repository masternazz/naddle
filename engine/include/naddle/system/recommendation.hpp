#pragma once

#include <cstdint>
#include <filesystem>
#include <naddle/config/settings.hpp>
#include <naddle/system/capabilities.hpp>
#include <string>
#include <vector>

namespace naddle {

struct RecommendationInput {
  SystemCapabilities capabilities;
  std::uint32_t source_width{};
  std::uint32_t source_height{};
  bool storage_capacity_known{};
  std::uint64_t storage_bytes_available{};
  std::filesystem::path storage_directory;
};

struct RecommendedProfile {
  AppSettings settings;
  bool recorder_supported{};
  std::vector<std::string> notes;
};

// Produces a deliberately conservative first-run profile. This is guidance, not a capability
// ceiling: validated custom settings remain available after setup.
[[nodiscard]] RecommendedProfile recommend_first_run_profile(const RecommendationInput& input);

}  // namespace naddle
