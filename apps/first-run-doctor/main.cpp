#include <Windows.h>

#include <cstdint>
#include <filesystem>
#include <iostream>
#include <naddle/config/settings.hpp>
#include <naddle/system/capabilities.hpp>
#include <naddle/system/recommendation.hpp>

namespace {

std::uint64_t available_bytes(const std::filesystem::path& path, bool& known) {
  ULARGE_INTEGER available{};
  known = GetDiskFreeSpaceExW(path.c_str(), &available, nullptr, nullptr) != FALSE;
  return known ? available.QuadPart : 0;
}

}  // namespace

int main() {
  const auto storage = std::filesystem::temp_directory_path();
  bool storage_known = false;
  const auto free_bytes = available_bytes(storage, storage_known);
  const auto capabilities = naddle::scan_system_capabilities();

  const auto result = naddle::recommend_first_run_profile(naddle::RecommendationInput{
      .capabilities = capabilities,
      .source_width = static_cast<std::uint32_t>(GetSystemMetrics(SM_CXSCREEN)),
      .source_height = static_cast<std::uint32_t>(GetSystemMetrics(SM_CYSCREEN)),
      .storage_capacity_known = storage_known,
      .storage_bytes_available = free_bytes,
      .storage_directory = storage,
  });

  std::cout << "Naddle first-run recommendation\n"
            << "  recorder ready: " << (result.recorder_supported ? "yes" : "no") << '\n'
            << "  video: " << result.settings.video.width << 'x' << result.settings.video.height
            << " @ " << result.settings.video.frames_per_second << " FPS, "
            << result.settings.video.bitrate_bits_per_second / 1'000'000 << " Mbit/s H.264\n"
            << "  replay buffer: "
            << naddle::format_bytes(result.settings.replay.maximum_buffer_bytes) << '\n'
            << "  free-space reserve: "
            << naddle::format_bytes(result.settings.replay.minimum_free_space_bytes) << '\n';
  for (const auto& note : result.notes) {
    std::cout << "  note: " << note << '\n';
  }

  const auto issues = naddle::validate_settings(result.settings);
  if (naddle::has_validation_errors(issues)) {
    std::cerr << "Recommendation failed shared settings validation.\n";
    return EXIT_FAILURE;
  }
  return result.recorder_supported ? EXIT_SUCCESS : 2;
}
